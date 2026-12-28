#include "sdkconfig.h"
#include "sd_log_writer.h"
#include "infra/tasks/task_create.h"
#include "boards/common/bus/flash_access.h"
#include "infra/storage/settings.h"
#include "infra/storage/sd_paths.h"
#include "usb_virtual_disk.h"

#if CONFIG_DISPLAY_BACKEND_EPDIY || CONFIG_DISPLAY_BACKEND_SSD1677
#endif

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <mutex>
#include <esp_attr.h>
#include <esp_core_dump.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_partition.h>
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/task.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

// Monoleaf: in PSRAM and large enough for a whole start-up, which overflowed the 4 KB of internal RAM used before the
// card was ready. The hook below is itself in flash, so it never runs while the cache is off.
static constexpr size_t kRingCap = 32 * 1024;
static constexpr size_t kFlushBatch = 4 * 1024;  // a panel refresh waits for the file lock: never write more in one go
static constexpr size_t kMaxFile = 256 * 1024;
EXT_RAM_BSS_ATTR static char s_ring[kRingCap];
static size_t s_tail = 0, s_used = 0;
static portMUX_TYPE s_ring_mux = portMUX_INITIALIZER_UNLOCKED;
static std::mutex s_file_mu;
static bool s_crash_checked = false;
static bool s_crash_erase_pending = false;  // 当前 SD 副本已持久化，等待日志任务安全擦除 Flash
static size_t s_write_pos = 0;
static bool s_position_known = false;  // write position found at the first mount since power-on
static bool s_ready = false;  // all file operations/mount transitions share s_file_mu
static std::atomic<bool> s_enabled{true};  // until SdLogWriter_Start() reads the setting
static std::atomic<bool> s_persist{false};
static std::atomic<bool> s_started{false};
static std::atomic<bool> s_clearing{false};
static std::atomic<unsigned> s_dropped{0};
static vprintf_like_t s_previous = nullptr;
static std::atomic<bool> s_capturing{false};

// Monoleaf: the text on its way to the serial port. The port takes 115200 baud, 9 ms for a line of 100 letters, and the task
// that wrote the line waited for it: after every tap, while a book was opened, and for half a second of every start. A task
// of the lowest priority hands it to the port now, never more than fits there. The card gets the same lines as before.
static constexpr size_t kPortCap = 8 * 1024;
static constexpr size_t kPortChunk = 96;  // what the port sends in one tick of 10 ms; it holds 128
EXT_RAM_BSS_ATTR static char s_port_ring[kPortCap];
static size_t s_port_tail = 0, s_port_used = 0;  // with s_ring_mux, like the ring for the card
static std::atomic<TaskHandle_t> s_port_task{nullptr};  // none: every task writes to the port itself, as before

// Caller holds s_ring_mux. What does not fit takes the place of the oldest text; returns how much of that is gone.
static size_t RingPut(char* ring, size_t cap, size_t& tail, size_t& used, const char* text, size_t len) {
    const size_t drop = len > cap - used ? len - (cap - used) : 0;
    tail = (tail + drop) % cap;
    used -= drop;
    const size_t head = (tail + used) % cap;
    const size_t first = std::min(len, cap - head);
    memcpy(ring + head, text, first);
    memcpy(ring, text + first, len - first);
    used += len;
    return drop;
}

// Caller holds s_ring_mux.
static size_t RingTake(const char* ring, size_t cap, size_t& tail, size_t& used, char* out, size_t len) {
    len = std::min(len, used);
    const size_t first = std::min(len, cap - tail);
    memcpy(out, ring + tail, first);
    memcpy(out + first, ring, len - first);
    tail = (tail + len) % cap;
    used -= len;
    return len;
}

static size_t TakeForPort(char* out) {
    portENTER_CRITICAL(&s_ring_mux);
    const size_t n = RingTake(s_port_ring, kPortCap, s_port_tail, s_port_used, out, kPortChunk);
    portEXIT_CRITICAL(&s_ring_mux);
    return n;
}

static void PortWriter(void*) {
    char chunk[kPortChunk];
    for (;;) {
        const size_t n = TakeForPort(chunk);
        if (n == 0) {
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            continue;
        }
        fwrite(chunk, 1, n, stdout);
        fflush(stdout);
        vTaskDelay(1);
    }
}

// No logging, allocations, filesystem access, or blocking mutex in this hook.
static int CaptureLog(const char* fmt, va_list args) {
    const TaskHandle_t port = s_port_task.load(std::memory_order_acquire);
    const bool keep = s_enabled.load(std::memory_order_relaxed) && !s_clearing.load(std::memory_order_relaxed);
    if ((keep || port) && !xPortInIsrContext()) {
        char line[256];
        timeval tv{};
        gettimeofday(&tv, nullptr);
        tm time{};
        localtime_r(&tv.tv_sec, &time);
        int prefix =
            snprintf(line, sizeof(line), "%04d-%02d-%02d %02d:%02d:%02d.%03d ", time.tm_year + 1900, time.tm_mon + 1,
                     time.tm_mday, time.tm_hour, time.tm_min, time.tm_sec, int(tv.tv_usec / 1000));
        if (prefix > 0 && static_cast<size_t>(prefix) < sizeof(line) - 2) {
            va_list copy;
            va_copy(copy, args);
            int n = vsnprintf(line + prefix, sizeof(line) - prefix, fmt, copy);
            va_end(copy);
            bool wake = false;
            if (n > 0) {
                size_t len = strnlen(line, sizeof(line) - 2);
                // The card gets a line for every call. The port gets only what was said, because a line may take several
                // calls; one that was too long here ends here too.
                size_t said = len == static_cast<size_t>(prefix) + n ? len : 0;
                if (line[len - 1] != '\n') {
                    line[len++] = '\n';
                }
                said = (said ? said : len) - prefix;
                portENTER_CRITICAL(&s_ring_mux);
                if (keep && !s_clearing.load(std::memory_order_relaxed)) {
                    if (const size_t lost = RingPut(s_ring, kRingCap, s_tail, s_used, line, len)) {
                        s_dropped.fetch_add(lost, std::memory_order_relaxed);
                    }
                }
                if (port) {
                    wake = s_port_used == 0;
                    RingPut(s_port_ring, kPortCap, s_port_tail, s_port_used, line + prefix, said);
                }
                portEXIT_CRITICAL(&s_ring_mux);
            }
            if (port) {
                if (wake) {
                    xTaskNotifyGive(port);
                }
                return n;
            }
        }
    }
    return s_previous ? s_previous(fmt, args) : vprintf(fmt, args);
}

// Caller holds s_file_mu across ring drain and the entire fopen/write/close.
static bool FlushLocked(size_t limit = kRingCap) {
    if (!s_ready) {
        return false;
    }
    portENTER_CRITICAL(&s_ring_mux);
    size_t remaining = s_used < limit ? s_used : limit;  // concurrent producers cannot prolong it
    portEXIT_CRITICAL(&s_ring_mux);
    if (!remaining) {
        return true;
    }
    if (!SdEnsureDirectory(SD_PATH_LOGS)) {
        return false;
    }
    struct stat st{};
    bool exists = stat(SD_PATH_RUNTIME_LOG, &st) == 0 && S_ISREG(st.st_mode);
    if (!exists) {
        s_write_pos = 0;
    }
    FILE* fp = fopen(SD_PATH_RUNTIME_LOG, exists ? "r+b" : "w+b");
    if (!fp) {
        return false;
    }
    bool ok = true;
    char chunk[512];
    while (remaining) {
        portENTER_CRITICAL(&s_ring_mux);
        const size_t n = RingTake(s_ring, kRingCap, s_tail, s_used, chunk, std::min(sizeof(chunk), remaining));
        portEXIT_CRITICAL(&s_ring_mux);
        if (!n) {
            break;
        }
        remaining -= n;
        size_t off = 0;
        while (off < n) {
            if (s_write_pos >= kMaxFile) {
                s_write_pos = 0;
            }
            size_t take = n - off < kMaxFile - s_write_pos ? n - off : kMaxFile - s_write_pos;
            if (fseek(fp, static_cast<long>(s_write_pos), SEEK_SET) != 0) {
                ok = false;
                break;
            }
            size_t written = fwrite(chunk + off, 1, take, fp);
            s_write_pos += written;
            off += written;
            if (written != take) {
                ok = false;
                break;
            }
        }
        if (!ok) {
            s_dropped.fetch_add(n - off, std::memory_order_relaxed);
            break;
        }
    }
    if (fflush(fp) != 0) {
        ok = false;
    }
    if (fclose(fp) != 0) {
        ok = false;
    }
    return ok;
}

// 调用方先持共享 Flash 门闩；只在 SDK 操作期间排空 I2C，不跨 SD I/O 持锁。
template <typename Operation>
static esp_err_t WithCoredumpFlashOperation(Operation operation) {
    FlashAccessGuard guard;
    if (guard.status() != ESP_OK) {
        return guard.status();
    }
    return operation();
}

// 持 Flash 和文件锁发布同步关闭后的完整副本；擦除交给日志任务。
static bool ExportCrashLocked() {
    #if CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH
    if (!s_ready || s_crash_checked) {
        return false;
    }
    if (s_crash_erase_pending) {
        return true;
    }
    esp_err_t checked = WithCoredumpFlashOperation([]() { return esp_core_dump_image_check(); });
    if (checked != ESP_OK) {
        s_crash_checked =
            checked == ESP_ERR_NOT_FOUND || checked == ESP_ERR_INVALID_SIZE || checked == ESP_ERR_INVALID_CRC;
        return false;
    }
    size_t address = 0, size = 0;
    const auto* part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_COREDUMP, nullptr);
    if (!part || WithCoredumpFlashOperation([&]() { return esp_core_dump_image_get(&address, &size); }) != ESP_OK ||
        address < part->address || !size || size > part->size || address - part->address > part->size - size ||
        !SdEnsureDirectory(SD_PATH_LOGS)) {
        return false;
    }
    FILE* fp = fopen(SD_PATH_COREDUMP ".tmp", "wb");
    if (!fp) {
        return false;
    }
    bool ok = true;
    uint8_t chunk[1024];
    for (size_t off = 0; off < size; off += sizeof(chunk)) {
        size_t n = size - off < sizeof(chunk) ? size - off : sizeof(chunk);
        if (WithCoredumpFlashOperation(
                [&]() { return esp_partition_read(part, address - part->address + off, chunk, n); }) != ESP_OK ||
            fwrite(chunk, 1, n, fp) != n) {
            ok = false;
            break;
        }
    }
    if (fflush(fp) != 0) {
        ok = false;
    }
    if (ok && fsync(fileno(fp)) != 0) {
        ok = false;
    }
    if (fclose(fp) != 0) {
        ok = false;
    }
    // FatFS rename cannot replace an existing destination. Keep its old image
    // until the new durable temporary file can be published; rollback on failure.
    bool backed_up = false;
    if (ok) {
        struct stat old{};
        if (stat(SD_PATH_COREDUMP, &old) == 0) {
            remove(SD_PATH_COREDUMP ".previous");
            backed_up = rename(SD_PATH_COREDUMP, SD_PATH_COREDUMP ".previous") == 0;
            if (!backed_up) {
                ok = false;
            }
        }
    }
    if (ok && rename(SD_PATH_COREDUMP ".tmp", SD_PATH_COREDUMP) != 0) {
        ok = false;
        if (backed_up) {
            rename(SD_PATH_COREDUMP ".previous", SD_PATH_COREDUMP);
        }
    }
    if (!ok) {
        remove(SD_PATH_COREDUMP ".tmp");
        return false;
    }
    s_crash_erase_pending = true;
    ESP_LOGI("SdLog", "crash saved bytes=%u; flash erase pending", unsigned(size));
    return true;
    #else
    return false;
    #endif
}

static bool ExportCrash() {
    #if CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH
    {
        std::lock_guard<std::mutex> lock(s_file_mu);
        if (!s_ready || s_crash_checked) {
            return false;
        }
        if (s_crash_erase_pending) {
            return true;
        }
    }
    FlashCacheGuard flash_guard;
    std::lock_guard<std::mutex> lock(s_file_mu);
    return ExportCrashLocked();
    #else
    return ExportCrashLocked();
    #endif
}

static void EraseExportedCrash() {
    #if CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH
    esp_err_t erased;
    {
        FlashCacheGuard flash_guard;
        // 共享 Flash 门闩串行化 file/I2C 交叉；擦除期间阻止清空副本或切换 SD。
        std::lock_guard<std::mutex> lock(s_file_mu);
        if (!s_ready || !s_crash_erase_pending) {
            return;
        }
        erased = WithCoredumpFlashOperation([]() { return esp_core_dump_image_erase(); });
        if (erased == ESP_OK) {
            s_crash_erase_pending = false;
            s_crash_checked = true;
        }
    }
    ESP_LOGI("SdLog", "crash flash erase=%d", int(erased));
    #endif
}

static void Writer(void*) {
    bool start_reported = false;
    for (;;) {
        bool flushed = false;
        // NVS takes the Flash gate; acquire it before entering the file lock domain.
        if (s_persist.exchange(false)) {
            Settings settings("display", true);
            settings.SetBool("sd_log", s_enabled.load());
        }
        const bool erase_crash = ExportCrash();
        {
            std::lock_guard<std::mutex> lock(s_file_mu);
            if (s_enabled.load()) {
                flushed = FlushLocked(kFlushBatch);
            }
        }
        // Monoleaf: the ring overflows before the card is ready; say how much of the start is missing.
        if (flushed && !start_reported) {
            start_reported = true;
            if (const unsigned lost = s_dropped.load()) ESP_LOGW("SdLog", "start of log lost bytes=%u", lost);
        }
        if (erase_crash) {
            EraseExportedCrash();
        }
        portENTER_CRITICAL(&s_ring_mux);
        const bool behind = flushed && s_used >= kFlushBatch;
        portEXIT_CRITICAL(&s_ring_mux);
        vTaskDelay(pdMS_TO_TICKS(behind ? 50 : 500));
    }
}

void SdLogWriter_BeginCapture() {
    if (!s_capturing.exchange(true)) {
        TaskHandle_t port = nullptr;
        if (FirmwareCreateTask(PortWriter, "log_port", 3072, nullptr, tskIDLE_PRIORITY + 1, &port, 0,
                               MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS) {
            s_port_task.store(port, std::memory_order_release);
        }
        s_previous = esp_log_set_vprintf(CaptureLog);
    }
}

void SdLogWriter_Start() {
    bool expected = false;
    if (!s_started.compare_exchange_strong(expected, true)) {
        return;
    }
    {
        Settings settings("display", false);
        s_enabled.store(settings.GetBool("sd_log", true));
    }
    if (!s_enabled.load()) {
        // Switched off: the lines kept since power-on are not written later either.
        portENTER_CRITICAL(&s_ring_mux);
        s_tail = s_used = 0;
        portEXIT_CRITICAL(&s_ring_mux);
    }
    // 日志任务优先级高于缩略图解码，避免持有 s_file_mu 时延迟刷屏。
    if (FirmwareCreateTask(Writer, "sd_log", 4096, nullptr, 6, nullptr, 0,
                                        MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) != pdPASS) {
        s_started.store(false);
        ESP_LOGE("SdLog", "writer task allocation failed");
        return;
    }
    SdLogWriter_BeginCapture();
}

void SdLogWriter_LockForDisplayRefresh() {
    s_file_mu.lock();
}

void SdLogWriter_UnlockForDisplayRefresh() {
    s_file_mu.unlock();
}

bool SdLogWriter_IsEnabled() {
    return s_enabled.load();
}

void SdLogWriter_SetEnabled(bool enabled) {
    s_enabled.store(enabled);
    s_persist.store(true);  // serial persistence avoids out-of-order NVS tasks
}

void SdLogWriter_OnSdMounted() {
    std::lock_guard<std::mutex> lock(s_file_mu);
    s_crash_erase_pending = false;
    // Keep logging suspended for the entire gadget lifetime, including APP mounts
    // caused by host eject. Resume only after the USB worker fully stops.
    auto& usb = UsbVirtualDisk::GetInstance();
    s_ready = !usb.IsGadgetActive() && !usb.IsBusy();
    if (s_ready) {
        struct stat st{};
        // Monoleaf: the card is remounted after every standby wake. Once the file was full, resetting to
        // offset 0 at each mount overwrote everything written since power-on, so start-up never survived.
        const bool have = stat(SD_PATH_RUNTIME_LOG, &st) == 0 && st.st_size > 0;
        if (!s_position_known || !have) {
            s_write_pos = have && size_t(st.st_size) < kMaxFile ? size_t(st.st_size) : 0;
            s_position_known = true;
        }
        remove(SD_PATH_RUNTIME_LOG ".previous");  // retire backup from earlier firmware
    }
}

void SdLogWriter_OnSdUnmounting() {
    std::lock_guard<std::mutex> lock(s_file_mu);
    // Waits for an in-progress flush/snapshot to close its FILE before VFS switches.
    s_ready = false;
    s_crash_erase_pending = false;
}

bool SdLogWriter_Clear() {
    // This lock also excludes flush, snapshot, crash export and USB unmount.
    std::lock_guard<std::mutex> lock(s_file_mu);
    auto& usb = UsbVirtualDisk::GetInstance();
    if (!s_ready || usb.IsGadgetActive() || usb.IsBusy()) {
        return false;
    }
    s_crash_erase_pending = false;
    s_clearing.store(true);
    portENTER_CRITICAL(&s_ring_mux);
    s_tail = s_used = 0;
    portEXIT_CRITICAL(&s_ring_mux);

    bool ok = SdEnsureDirectory(SD_VENDOR_ROOT) && SdEnsureDirectory(SD_APP_ROOT) && SdEnsureDirectory(SD_PATH_LOGS);
    if (ok) {
        FILE* file = fopen(SD_PATH_RUNTIME_LOG, "wb");
        if (file) {
            s_write_pos = 0;
            if (fclose(file) != 0) {
                ok = false;
            }
        } else {
            ok = false;
        }
        // Attempt every removal even if another file operation failed. Missing
        // files are already clear. Never touch the Flash coredump partition.
        for (const char* path : {SD_PATH_COREDUMP, SD_PATH_COREDUMP ".tmp", SD_PATH_COREDUMP ".previous",
                                 SD_PATH_RUNTIME_LOG ".previous"}) {
            if (unlink(path) != 0 && errno != ENOENT) {
                ok = false;
            }
        }
    }
    s_clearing.store(false);
    return ok;
}

SdLogSnapshot::~SdLogSnapshot() {
    heap_caps_free(data);
}

SdLogSnapshotResult SdLogWriter_Snapshot(SdLogSnapshot& out) {
    std::lock_guard<std::mutex> lock(s_file_mu);
    if (!s_ready) {
        return SdLogSnapshotResult::Unavailable;
    }
    if (out.data) {
        return SdLogSnapshotResult::IoError;
    }
    if (!FlushLocked()) {
        return SdLogSnapshotResult::IoError;
    }
    struct stat st{};
    if (stat(SD_PATH_RUNTIME_LOG, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0) {
        return SdLogSnapshotResult::NoFile;
    }
    // Same physical file order as 397's single-file circular logger.
    size_t total = size_t(st.st_size) < kMaxFile ? size_t(st.st_size) : kMaxFile;
    auto* data = static_cast<uint8_t*>(heap_caps_malloc(total, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!data) {
        return SdLogSnapshotResult::NoMemory;
    }
    FILE* fp = fopen(SD_PATH_RUNTIME_LOG, "rb");
    bool ok = fp && fread(data, 1, total, fp) == total && !ferror(fp);
    if (fp && fclose(fp) != 0) {
        ok = false;
    }
    if (!ok) {
        heap_caps_free(data);
        return SdLogSnapshotResult::IoError;
    }
    out.data = data;
    out.size = total;
    ESP_LOGI("SdLog", "snapshot bytes=%u ring_dropped_bytes=%u", static_cast<unsigned>(total), s_dropped.load());
    return SdLogSnapshotResult::Ok;
}

SdLogSnapshotResult SdLogWriter_CrashSnapshot(SdLogSnapshot& out) {
    ExportCrash();
    std::lock_guard<std::mutex> lock(s_file_mu);
    if (!s_ready) {
        return SdLogSnapshotResult::Unavailable;
    }
    if (out.data) {
        return SdLogSnapshotResult::IoError;
    }
    #if CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH
    if (!s_crash_checked && !s_crash_erase_pending) {
        return SdLogSnapshotResult::IoError;
    }
    #endif
    struct stat st{};
    if (stat(SD_PATH_COREDUMP, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0) {
        return SdLogSnapshotResult::NoFile;
    }
    if (st.st_size > 64 * 1024) {
        return SdLogSnapshotResult::IoError;
    }
    auto* data = static_cast<uint8_t*>(heap_caps_malloc(st.st_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!data) {
        return SdLogSnapshotResult::NoMemory;
    }
    FILE* fp = fopen(SD_PATH_COREDUMP, "rb");
    bool ok = fp && fread(data, 1, st.st_size, fp) == size_t(st.st_size) && !ferror(fp);
    if (fp && fclose(fp) != 0) {
        ok = false;
    }
    if (!ok) {
        heap_caps_free(data);
        return SdLogSnapshotResult::IoError;
    }
    out.data = data;
    out.size = st.st_size;
    return SdLogSnapshotResult::Ok;
}
