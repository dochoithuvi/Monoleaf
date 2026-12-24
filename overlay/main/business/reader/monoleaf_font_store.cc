/**
 * @file monoleaf_font_store.cc
 * @brief List of downloadable fonts and their download to the memory card.
 */
#include "business/reader/monoleaf_font_store.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <memory>
#include <mutex>
#include <new>
#include <sys/stat.h>
#include <unistd.h>

#include <esp_app_desc.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <psa/crypto.h>

#include "boards/common/board/board.h"
#include "boards/common/storage/SdCardManager.hpp"
#include "boards/common/storage/sd_access.h"
#include "infra/storage/sd_paths.h"
#include "sysmgmt/power/policy/power_policy.h"
#include "sysmgmt/tasks/task_executor.h"

static constexpr const char* kTag = "MlFonts";
// Fonts are added here without a firmware update. Every file is checked against the SHA-256 of the list.
static constexpr const char* kBase = "https://raw.githubusercontent.com/dochoithuvi/Monoleaf/main/fonts/library/";
static constexpr int kNetworkWaitMs = 12000;
static constexpr int kRequestTimeoutMs = 20000;
static constexpr size_t kMaxCatalogBytes = 64 * 1024;
static constexpr size_t kCopyBuffer = 8 * 1024;

namespace {

enum Lane { kList = 0, kDownload = 1 };
std::atomic<bool> s_cancel[2] = {false, false};
std::atomic<bool> s_installing{false};
std::mutex s_active_mutex;
Http* s_active[2] = {nullptr, nullptr};  // requests in flight, for cancellation

struct ActiveRequest {
    ActiveRequest(Lane lane, Http* http) : lane_(lane) {
        std::lock_guard<std::mutex> lock(s_active_mutex);
        s_active[lane_] = http;
    }
    ~ActiveRequest() {
        std::lock_guard<std::mutex> lock(s_active_mutex);
        s_active[lane_] = nullptr;
    }
    Lane lane_;
};

void CancelLane(Lane lane) {
    s_cancel[lane].store(true);
    std::lock_guard<std::mutex> lock(s_active_mutex);
    if (s_active[lane] != nullptr) {
        s_active[lane]->Cancel();
    }
}

std::unique_ptr<Http> Open(Lane lane, const std::string& name, std::string& error) {
    auto& board = Board::GetInstance();
    if (board.IsWifiConfigMode() || !board.EnsureNetworkReady(kNetworkWaitMs) || board.GetNetwork() == nullptr) {
        error = "Wi-Fi is not connected. Connect in Settings › Connections › Wi-Fi and try again.";
        return {};
    }
    auto http = board.GetNetwork()->CreateHttp(0);
    if (!http) {
        error = "Could not start a network request.";
        return {};
    }
    const esp_app_desc_t* app = esp_app_get_description();
    http->SetTimeout(kRequestTimeoutMs);
    http->SetHeader("User-Agent", std::string("Monoleaf/") + (app ? app->version : "1"));
    bool opened = false;
    {
        ActiveRequest active(lane, http.get());
        // Checked after the request can be cancelled: a cancel before this point is not lost.
        opened = !s_cancel[lane].load() && http->Open("GET", kBase + name);
    }
    if (!opened) {
        error = "Could not reach GitHub. Check the Wi-Fi connection and try again.";
        return {};
    }
    const int status = http->GetStatusCode();
    if (status != 200) {
        http->Close();
        ESP_LOGW(kTag, "operation=open status=%d", status);
        error = status == 404 ? "The fonts are not available right now. Try again later." :
                                "GitHub answered with an error. Try again later.";
        return {};
    }
    return http;
}

int Read(Lane lane, Http& http, char* buffer, size_t size) {
    ActiveRequest active(lane, &http);
    return s_cancel[lane].load() ? -1 : http.Read(buffer, size);
}

std::string PathOf(const ml_fonts::File& file) {
    return std::string(SD_PATH_FONT_SRC) + "/" + file.name;
}

bool SameSize(const ml_fonts::File& file) {
    struct stat info{};
    return stat(PathOf(file).c_str(), &info) == 0 && S_ISREG(info.st_mode) &&
           static_cast<uint64_t>(info.st_size) == file.size;
}

class Sha256 {
public:
    Sha256() : ok_(psa_hash_setup(&operation_, PSA_ALG_SHA_256) == PSA_SUCCESS) {}
    ~Sha256() {
        psa_hash_abort(&operation_);
    }
    void Add(const char* data, size_t size) {
        ok_ = ok_ && psa_hash_update(&operation_, reinterpret_cast<const uint8_t*>(data), size) == PSA_SUCCESS;
    }
    bool Matches(const std::string& expected) {
        uint8_t hash[32];
        size_t length = 0;
        if (!ok_ || psa_hash_finish(&operation_, hash, sizeof(hash), &length) != PSA_SUCCESS ||
            length != sizeof(hash)) {
            return false;
        }
        char hex[65];
        for (unsigned i = 0; i < sizeof(hash); ++i) {
            std::snprintf(hex + i * 2, 3, "%02x", hash[i]);
        }
        return expected == hex;
    }

private:
    psa_hash_operation_t operation_ = PSA_HASH_OPERATION_INIT;
    bool ok_;
};

/** The card already has exactly this file (a font copied by hand counts too). */
bool AlreadySaved(const ml_fonts::File& file, char* buffer) {
    if (!SameSize(file)) {
        return false;
    }
    std::FILE* in = std::fopen(PathOf(file).c_str(), "rb");
    if (in == nullptr) {
        return false;
    }
    Sha256 hash;
    size_t n = 0;
    while (!s_cancel[kDownload].load() && (n = std::fread(buffer, 1, kCopyBuffer, in)) > 0) {
        hash.Add(buffer, n);
    }
    std::fclose(in);
    return hash.Matches(file.sha256);
}

FontStorePage FetchNow() {
    FontStorePage page;
    auto http = Open(kList, "catalog.txt", page.error);
    if (!http) {
        return page;
    }
    std::string text;
    char buffer[1024];
    int n = 0;
    while ((n = Read(kList, *http, buffer, sizeof(buffer))) > 0 && text.size() + n <= kMaxCatalogBytes) {
        text.append(buffer, n);
    }
    http->Close();
    if (n != 0) {
        page.error = n < 0 ? "The connection was interrupted." : "The font list could not be read.";
        return page;
    }
    if (!ml_fonts::ParseCatalog(text, page.families) || page.families.empty()) {
        page.families.clear();
        page.error = "The font list could not be read. A newer Monoleaf may be needed.";
        return page;
    }
    const bool card = SdCardManager::GetInstance().IsMounted();
    for (const auto& family : page.families) {
        page.installed.push_back(card && std::all_of(family.files.begin(), family.files.end(), SameSize));
    }
    page.ok = true;
    return page;
}

/** Download one file next to its final name, check it, then put it in place. */
bool SaveFile(const ml_fonts::File& file, char* buffer, const std::function<void(uint32_t)>& progress,
              std::string& error) {
    auto http = Open(kDownload, file.name, error);
    if (!http) {
        return false;
    }
    const std::string path = PathOf(file);
    const std::string part = std::string(SD_PATH_FONT_SRC) + "/.font-download.part";  // hidden: never listed as a font
    std::FILE* out = std::fopen(part.c_str(), "wb");
    if (out == nullptr) {
        http->Close();
        ESP_LOGW(kTag, "operation=save stage=open errno=%d", errno);
        error = "Could not write to the memory card.";
        return false;
    }
    Sha256 hash;
    uint32_t written = 0;
    int n = 0;
    while ((n = Read(kDownload, *http, buffer, kCopyBuffer)) > 0) {
        if (static_cast<uint32_t>(n) > file.size - written) {
            error = "The font on GitHub does not match the list. Try again later.";
            break;
        }
        if (std::fwrite(buffer, 1, n, out) != static_cast<size_t>(n)) {
            error = "The memory card is full or not writable.";
            break;
        }
        hash.Add(buffer, n);
        written += n;
        progress(written);
    }
    http->Close();
    if (error.empty() && (std::fflush(out) != 0 || fsync(fileno(out)) != 0)) {
        error = "The memory card is full or not writable.";
    }
    std::fclose(out);
    if (error.empty() && (n < 0 || written != file.size)) {
        error = "The connection was interrupted. Try again.";
    }
    if (error.empty() && !hash.Matches(file.sha256)) {
        error = "The downloaded font is damaged. Try again.";
    }
    // The card is not handed to USB or unmounted between these steps.
    SdAccessTransaction commit;
    if (error.empty() && !commit) {
        error = "The memory card is in use. Try again.";
    }
    // FAT cannot rename over a file. The old one goes only now, when its complete replacement is on the card.
    if (error.empty() && std::remove(path.c_str()) != 0 && errno != ENOENT) {
        error = "This font is in use and could not be replaced.";
    }
    if (error.empty() && std::rename(part.c_str(), path.c_str()) != 0) {
        ESP_LOGW(kTag, "operation=save stage=commit errno=%d", errno);
        error = "Could not save the font on the memory card.";
    }
    if (!error.empty()) {
        std::remove(part.c_str());
        return false;
    }
    return true;
}

FontStoreResult InstallNow(const ml_fonts::Family& family, const std::function<void(int)>& progress) {
    FontStoreResult result;
    PowerNeedHold network_hold(PowerNeed::OtaDownload);
    if (!SdCardManager::GetInstance().IsMounted()) {
        result.error = "The memory card is not available.";
        return result;
    }
    // PSRAM first: the card driver copies through its own internal buffer, and the connection needs the internal RAM.
    std::unique_ptr<char, decltype(&heap_caps_free)> buffer(
        static_cast<char*>(heap_caps_malloc(kCopyBuffer, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)), heap_caps_free);
    if (!buffer) {
        buffer.reset(static_cast<char*>(heap_caps_malloc(kCopyBuffer, MALLOC_CAP_DEFAULT)));
    }
    if (!buffer) {
        result.error = "Not enough memory to download.";
        return result;
    }
    mkdir(SD_APP_ROOT, 0775);
    mkdir(SD_PATH_FONT_SRC, 0775);
    const uint64_t total = std::max<uint32_t>(1, family.Bytes());
    uint64_t before = 0;
    const auto report = [&](uint32_t bytes) { progress(static_cast<int>((before + bytes) * 1000 / total)); };
    for (const auto& file : family.files) {
        if (!AlreadySaved(file, buffer.get()) &&
            (s_cancel[kDownload].load() || !SaveFile(file, buffer.get(), report, result.error))) {
            result.cancelled = s_cancel[kDownload].load();
            ESP_LOGI(kTag, "operation=install result=%s", result.cancelled ? "cancelled" : "failed");
            return result;
        }
        before += file.size;
        report(0);
    }
    result.ok = true;
    ESP_LOGI(kTag, "operation=install result=ok files=%u bytes=%lu", static_cast<unsigned>(family.files.size()),
             static_cast<unsigned long>(total));
    return result;
}

// Named callbacks (see monoleaf_opds.cc): short RTTI names in std::function.
struct FetchJob {
    std::function<void(FontStorePage)> done;
    void operator()() {
        FontStorePage page;
        try {
            page = FetchNow();
        } catch (const std::bad_alloc&) {
            page = FontStorePage{};
            page.error = "Not enough memory. Try again.";
        }
        done(std::move(page));
    }
};

struct InstallJob {
    ml_fonts::Family family;
    std::function<void(int)> progress;
    std::function<void(FontStoreResult)> done;
    void operator()() {
        FontStoreResult result;
        try {
            result = InstallNow(family, progress);
        } catch (const std::bad_alloc&) {
            result = FontStoreResult{};
            result.error = "Not enough memory. Try again.";
        }
        s_installing.store(false);
        done(std::move(result));
    }
};

}  // namespace

bool FontStoreFetch(std::function<void(FontStorePage)> done) {
    s_cancel[kList].store(false);
    return TaskExecutor::Schedule(FetchJob{std::move(done)}, TaskDomain::NetworkIo);
}

bool FontStoreInstall(const ml_fonts::Family& family, std::function<void(int permille)> progress,
                      std::function<void(FontStoreResult)> done) {
    if (s_installing.exchange(true)) {
        return false;
    }
    s_cancel[kDownload].store(false);
    const bool scheduled =
        TaskExecutor::Schedule(InstallJob{family, std::move(progress), std::move(done)}, TaskDomain::Transfer);
    if (!scheduled) {
        s_installing.store(false);
    }
    return scheduled;
}

void FontStoreCancelFetch() {
    CancelLane(kList);
}

void FontStoreCancelInstall() {
    CancelLane(kDownload);
}

bool FontStoreBusy() {
    return s_installing.load();
}
