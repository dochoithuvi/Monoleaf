"""microSD: a card that is inserted late, swapped or unreadable must be found or explained, not silently ignored.

Runs the real Mount/RetryMount bodies against a simulated card and bus.
"""
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1] / "overlay/main"
read = lambda name: (root / name).read_text()
manager = read("boards/common/storage/SdCardManager.cc")
application = read("sysmgmt/application.cc")
power = read("boards/common/power/topology/eink4_plus_power_hw.cc")
library = read("ui/home/monoleaf_library.cc")

assert "tick % 10 == 0 && !StandbyPresentation::IsActive()) {\n        RetrySdCard();" in application
assert "TaskDomain::Storage" in application[application.index("static void RetrySdCard"):application.index("void Application::DispatchClockTick")]
restore = power[power.index("esp_err_t power_hw_sd_restore"):]
restore = restore[:restore.index("\n}\n")]
assert "\n    s_sd_parked = false;" in restore and "if (mounted) {" not in restore
assert "problem ? problem : kNoBooks" in library

mount = manager[manager.index("bool SdCardManager::Mount() {"):manager.index("bool SdCardManager::Unmount() {")]
report = manager[manager.index("static void ReportMountFailure("):manager.index("SdCardManager& SdCardManager::GetInstance()")]
source = r'''
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#define TAG "sd"
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define SDMMC_D1_PIN 21
#define SDMMC_CLK_PIN 24
#define SDMMC_CMD_PIN 25
#define SDMMC_D0_PIN 20
#define SDMMC_FREQ_PROBING 400
#define SDMMC_HOST_DEFAULT() sdmmc_host_t{}
typedef int esp_err_t;
enum { ESP_OK = 0, ESP_FAIL = -1, ESP_ERR_NO_MEM = 0x101, ESP_ERR_TIMEOUT = 0x107, ESP_ERR_INVALID_CRC = 0x109 };
static const char* esp_err_to_name(int) { return ""; }
struct sdmmc_card_t {}; struct sdmmc_host_t {}; struct sdmmc_slot_config_t { int width; };
struct esp_vfs_fat_sdmmc_mount_config_t { bool format_if_mount_failed; int max_files; int allocation_unit_size; };
enum class StorageErrorCode { None, NotReady, Busy, UsbOwned, Timeout, NoMemory, Io };
enum class StorageStage { None, Access, Mount };
struct StorageError { StorageErrorCode code = StorageErrorCode::None; StorageStage stage = StorageStage::None; int system_error = 0, platform_error = 0; };
static StorageError status; static unsigned generation_now = 1; static bool quiescing = false;
static void SdAccessSetMounted(bool on, StorageError e = {}) { status = on ? StorageError{} : e; ++generation_now; }
static StorageError SdAccessStatus() { return status; }
static unsigned SdAccessMountGeneration() { return generation_now; }
static bool SdAccessIsQuiescing() { return quiescing; }
struct SdAccessTransition { explicit operator bool() const { return true; } };
static constexpr uint32_t kSdInitFallbackKhz = 100;
static int s_slot_width = 4;
static void SdDataPrepare() {} static bool SdEnsureAppLayout() { return true; }
static void SdLogWriter_OnSdMounted() {} static void sdmmc_card_print_info(FILE*, sdmmc_card_t*) {}
struct SdCardManager {
    static constexpr const char* kMountPoint = "/sd";
    std::atomic<sdmmc_card_t*> card_{nullptr}; std::atomic<bool> mounted_{false}, io_error_{false}, data_error_{false};
    uint32_t init_freq_khz_ = 0; bool raw_owned_ = false; int unmounts = 0;
    bool PrepareDmaBuffer(sdmmc_host_t&) { return true; }
    void ReleaseDmaBuffer() {} void ReleaseRawCard() {} void PreparePinsForMount() {}
    static sdmmc_slot_config_t MakeSlotConfig() { return {s_slot_width}; }
    bool Unmount() { ++unmounts; mounted_ = false; card_ = nullptr; SdAccessSetMounted(false); return true; }
    bool Mount(); bool RetryMount();
};
static SdCardManager sd;
enum class Card { None, Good, ExFat, Bad4Bit, NoAnswer4Bit } slot_card = Card::None;
static bool card_alive = true; static int tries = 0; static sdmmc_card_t the_card;
static int sdmmc_get_status(sdmmc_card_t*) { return card_alive ? ESP_OK : ESP_ERR_TIMEOUT; }
static int esp_vfs_fat_sdmmc_mount(const char*, sdmmc_host_t*, sdmmc_slot_config_t* slot, esp_vfs_fat_sdmmc_mount_config_t*, sdmmc_card_t** out) {
    ++tries;
    if (slot_card == Card::None || (slot_card == Card::NoAnswer4Bit && slot->width == 4)) return ESP_ERR_TIMEOUT;
    if (slot_card == Card::Bad4Bit && slot->width == 4) { sd.io_error_ = true; sd.data_error_ = true; return ESP_FAIL; }
    if (slot_card == Card::ExFat) return ESP_FAIL;
    SdAccessSetMounted(true); *out = &the_card; return ESP_OK;
}
''' + report + mount + r'''
static void Reset(Card card) { if (sd.mounted_) sd.Unmount(); slot_card = card; s_slot_width = 4; tries = 0; sd.io_error_ = false; }
int main() {
    // Started without a card: no flood of mount generations, and the width that works stays 4-bit.
    Reset(Card::None);
    assert(!sd.Mount() && tries == 4 && s_slot_width == 4 && status.code == StorageErrorCode::Timeout);
    const auto settled = generation_now;
    for (int i = 0; i < 5; ++i) assert(!sd.RetryMount());
    assert(generation_now == settled && s_slot_width == 4);
    // Card inserted later.
    slot_card = Card::Good;
    assert(sd.RetryMount() && sd.mounted_ && status.code == StorageErrorCode::None);
    tries = 0; assert(!sd.RetryMount() && tries == 0);  // nothing to do while it works
    // One read error, card still there: keep it. Card pulled: drop it and find the new one.
    sd.data_error_ = true; assert(!sd.RetryMount() && sd.mounted_ && sd.unmounts == 0);
    sd.data_error_ = true; card_alive = false; assert(sd.RetryMount() && sd.unmounts == 1 && sd.mounted_); card_alive = true;
    // exFAT: one attempt, reported as a format problem.
    Reset(Card::ExFat); assert(!sd.Mount() && tries == 1 && status.platform_error == ESP_FAIL);
    // Blocks unreadable in 4-bit mode: goes on to 1-bit, without an error message for the search itself.
    Reset(Card::Bad4Bit); assert(sd.Mount() && s_slot_width == 1 && !sd.io_error_ && !sd.data_error_);
    Reset(Card::NoAnswer4Bit); assert(sd.Mount() && s_slot_width == 1);
    // Hands off while asleep or while USB owns the card.
    Reset(Card::Good); quiescing = true; assert(!sd.RetryMount() && tries == 0); quiescing = false;
    sd.raw_owned_ = true; assert(!sd.RetryMount() && tries == 0); sd.raw_owned_ = false;
    status = {StorageErrorCode::UsbOwned}; assert(!sd.RetryMount() && tries == 0);
    puts("PASS microSD: late insert, swap, exFAT message, 1-bit fallback on read errors, sleep and USB guards");
}
'''
with tempfile.TemporaryDirectory() as temp:
    cc, exe = Path(temp) / "sd.cc", Path(temp) / "sd"
    cc.write_text(source)
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wno-unused-variable", str(cc), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
