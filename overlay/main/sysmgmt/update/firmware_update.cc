#include "infra/monoleaf_version.h"
#include <algorithm>
#include <memory>
#include "infra/diagnostics/firmware_memory.h"
#include <cerrno>
#include <cstring>
#include <ctime>
#include <cJSON.h>
#include <climits>
#include <utility>
#include <new>
#include <sys/stat.h>
#include <unistd.h>
#include <esp_app_desc.h>
#include <esp_partition.h>
#include <cstdio>
#include <esp_log.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <wifi_station.h>
#include <ssid_manager.h>
#include "business/network/wifi_setup.h"
#include "business/network/network_settings.h"
#include "boards/common/board/dual_network_board.h"
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include "firmware_update.h"
#include "infra/monoleaf_config.h"
#include "assets/lang_config.h"
#include "assets/lang_screen.h"
#include "boards/common/board/board.h"
#include "boards/common/bus/flash_access.h"
#include "boards/common/input/input.h"
#include "boards/common/storage/SdCardManager.hpp"
#include "business/conversation/activation_polling.h"
#include "business/app_store/app_network.h"
#include "business/app_store/app_files.h"
#include "sysmgmt/audio/audio_runtime.h"
#include "infra/network/endpoints/api_endpoints.h"
#include "infra/ota/firmware_image.h"
#include "infra/network/device_config_client.h"
#include "infra/ota/firmware_ignore.h"
#include "infra/storage/sd_paths.h"
#include "infra/storage/settings.h"
#include "sysmgmt/system_control.h"
#include "sysmgmt/system_state.h"
#include "sysmgmt/tasks/task_executor.h"
#include "sysmgmt/power/policy/power_policy.h"
#include "ui/common/drawing/display.h"
#include "sysmgmt/update/update_notice.h"
#include "sysmgmt/update/update_presentation.h"
#include "sysmgmt/power/standby_presentation.h"
#include "sysmgmt/system_notice.h"

static constexpr const char* TAG = "FirmwareUpdate";

struct FirmwareCheckOccupancy {
    std::atomic<bool>& checking;  // 查询所有者的占用状态
    ~FirmwareCheckOccupancy() {
        checking.store(false, std::memory_order_release);
    }
};

static bool ReadVersionSegment(const std::string& version, size_t& position, unsigned& value) {
    const size_t begin = position;
    value = 0;
    while (position < version.size() && version[position] >= '0' && version[position] <= '9') {
        const unsigned digit = unsigned(version[position++] - '0');
        if (value > (unsigned(INT_MAX) - digit) / 10) {
            return false;
        }
        value = value * 10 + digit;
    }
    if (position == begin || (position < version.size() && version[position] != '.')) {
        return false;
    }
    if (position < version.size()) {
        ++position;
        if (position == version.size()) {
            return false;
        }
    }
    return true;
}

static bool IsValidFirmwareVersion(const std::string& version) {
    size_t position = 0;
    unsigned value = 0;
    if (version.empty()) {
        return false;
    }
    while (position < version.size()) {
        if (!ReadVersionSegment(version, position, value)) {
            return false;
        }
    }
    return true;
}

static bool FirmwareVersionIsNewer(const std::string& current, const std::string& next, bool& newer) {
    newer = false;
    if (!IsValidFirmwareVersion(current) || !IsValidFirmwareVersion(next)) {
        return false;
    }
    size_t current_position = 0;
    size_t next_position = 0;
    while (current_position < current.size() && next_position < next.size()) {
        unsigned current_value = 0;
        unsigned next_value = 0;
        ReadVersionSegment(current, current_position, current_value);
        ReadVersionSegment(next, next_position, next_value);
        if (current_value != next_value) {
            newer = next_value > current_value;
            return true;
        }
    }
    // 保持已有规则：公共段相等时，段数更多的版本较新。
    newer = next_position < next.size();
    return true;
}

FirmwareUpdate& FirmwareUpdate::GetInstance() {
    static FirmwareUpdate instance;
    return instance;
}

void FirmwareUpdate::Initialize(bool (*prepare_update)(), void (*resume_conversation)()) {
    prepare_update_ = prepare_update;
    resume_conversation_ = resume_conversation;
}

bool FirmwareUpdate::VersionChecked() const {
    return version_checked_.load(std::memory_order_acquire);
}

#if METALIO_MINIMAL_UI
/* ---------- Monoleaf: cập nhật từ GitHub Releases thay cho máy chủ Cloud Zao ---------- */
static constexpr const char* kMonoleafReleasesApi =
    "https://api.github.com/repos/dochoithuvi/Monoleaf/releases?per_page=3";
// Compatibility is derived from the actual on-device data partitions, not a version guess.
// A mismatched or unreadable resource/font partition must use the web installer.
static std::string PartitionHash(const char* label, uint32_t address, uint32_t size) {
    const auto* part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, label);
    if (!part || part->address != address || part->size != size) return {};
    uint8_t hash[32];
    FlashAccessGuard guard;
    if (guard.status()!=ESP_OK || esp_partition_get_sha256(part, hash) != ESP_OK) return {};
    char hex[65] = {};
    for (size_t i=0;i<32;++i) std::snprintf(hex+2*i,3,"%02x",unsigned(hash[i]));
    return hex;
}
static bool HexDigest(const char* value) {
    if (!value || std::strlen(value)!=64) return false;
    for (const char* p=value;*p;++p)
        if (!((*p>='0'&&*p<='9')||(*p>='a'&&*p<='f'))) return false;
    return true;
}

FirmwareCheckResult FirmwareUpdate::QueryVersion(const std::function<bool()>& still_needed, bool may_connect) try {
    FirmwareCheckResult result;
    result.current = esp_app_get_description()->version;
    auto cancelled = [&] {
        return busy_.load(std::memory_order_acquire) || StandbyPresentation::IsActive() ||
               SystemState::GetInstance().Phase() == SystemPhase::Restarting || (still_needed && !still_needed());
    };
    if (cancelled()) {
        result.status = FirmwareCheckStatus::Deferred;
        return result;
    }
    FirmwareMemoryDemand metadata_budget(256 * 1024);
    PowerNeedHold network_hold(PowerNeed::OtaDownload);
    auto& board = Board::GetInstance();
    // Only an explicit on-device check may enable the user's Wi-Fi switch.
    // Boot checks must never turn it on or interfere with local file transfer.
    if (!board.IsNetworkReady()) {
        if (!still_needed || !may_connect) { result.status=FirmwareCheckStatus::Deferred; return result; }
        if (NetworkSettingsCurrentType()!=NetworkType::WIFI || board.IsWifiConfigMode()) {
            result.notes="Connect to Wi-Fi before checking for updates."; return result;
        }
        if (SsidManager::GetInstance().GetSsidList().empty()) {
            result.notes="No saved Wi-Fi. Add a network in Settings > Connections > Wi-Fi, then retry."; return result;
        }
        const int64_t close_deadline=esp_timer_get_time()+3000000;
        while (!WifiSetupIsClosed() && !cancelled() && esp_timer_get_time()<close_deadline)
            vTaskDelay(pdMS_TO_TICKS(50));
        wifi_mode_t mode=WIFI_MODE_NULL;
        if (!WifiSetupIsClosed() || NetworkSwitchBusy(NetworkWifiGetSwitchState()) ||
            (esp_wifi_get_mode(&mode)==ESP_OK && (mode & WIFI_MODE_AP)!=0)) {
            result.notes="Wi-Fi is busy. Close file transfer or network setup and retry."; return result;
        }
        if (cancelled()) { result.status=FirmwareCheckStatus::Deferred; return result; }
        auto& wifi=WifiStation::GetInstance();
        if (!wifi.IsUserEnabled()) {
            if (!Display::WaitPanelIdle(2000) || wifi.SetUserEnabled(true)!=ESP_OK) {
                result.notes="Could not enable Wi-Fi. Please retry."; return result;
            }
        }
        const int64_t deadline=esp_timer_get_time()+20000000;
        while (!board.IsNetworkReady() && !cancelled() && esp_timer_get_time()<deadline) {
            if (!wifi.IsUserEnabled()) break;
            board.EnsureNetworkReady(1000);
            if (!board.IsNetworkReady()) vTaskDelay(pdMS_TO_TICKS(100));
        }
        if (cancelled()) { result.status=FirmwareCheckStatus::Deferred; return result; }
        if (!board.IsNetworkReady()) {
            result.notes="Could not connect to a saved Wi-Fi network. Check Wi-Fi settings and retry."; return result;
        }
    }
    if (cancelled()) { result.status=FirmwareCheckStatus::Deferred; return result; }
    auto* network = board.GetNetwork();
    if (network == nullptr) {
        return result;
    }
    auto http = network->CreateHttp(0);
    if (!http) {
        return result;
    }
    const int64_t http_deadline=esp_timer_get_time()+30000000;
    http->SetTimeout(15000);
    http->SetRequestDeadline(http_deadline);
    http->SetReceiveBufferSize(16*1024);
    http->SetHeader("User-Agent", "Monoleaf-Metalio-E-Ink4-Plus");
    http->SetHeader("Accept", "application/vnd.github+json");
    if (!http->Open("GET", kMonoleafReleasesApi)) {
        ESP_LOGW(TAG, "operation=query_github result=open_failed");
        return result;
    }
    const int status = http->GetStatusCode();
    // Bound both memory and elapsed time, even if the server sends chunked data.
    constexpr size_t kMetadataLimit=96*1024;
    const size_t declared=http->GetBodyLength();
    std::string body;
    if(status!=200 || declared>kMetadataLimit){
        http->Close();
        result.notes=status==403 || status==429?"Update service is rate limited. Try again later.":"Update service unavailable or response too large.";
        return result;
    }
    body.reserve(declared ? declared : 4096);
    char chunk[1024];
    for(;;){
        if(cancelled() || esp_timer_get_time()>=http_deadline){
            http->Close();
            if(cancelled())result.status=FirmwareCheckStatus::Deferred;
            else result.notes="Update check timed out. Try again.";
            return result;
        }
        const int n=http->Read(chunk,sizeof(chunk));
        if(n<0 || static_cast<size_t>(n)>sizeof(chunk) ||
           static_cast<size_t>(n)>kMetadataLimit-body.size()){
            http->Close();
            result.notes="Incomplete or oversized update response. Try again.";
            return result;
        }
        if(!n)break;
        body.append(chunk,static_cast<size_t>(n));
    }
    http->Close();
    http.reset();
    if(declared && body.size()!=declared){
        result.notes="Incomplete update response. Try again.";
        return result;
    }
    if (cancelled()) {
        result.status = FirmwareCheckStatus::Deferred;
        return result;
    }
    if (status != 200) {
        ESP_LOGW(TAG, "operation=query_github status=%d", status);
        return result;
    }
    std::string expected, latest_full, latest_notes;
    bool partition_checked = false;
    std::unique_ptr<cJSON,decltype(&cJSON_Delete)> parsed(cJSON_ParseWithOpts(body.c_str(),nullptr,true), &cJSON_Delete);
    std::string().swap(body);
    cJSON* root=parsed.get();
    if (root == nullptr || !cJSON_IsArray(root)) {
        ESP_LOGW(TAG, "operation=query_github result=bad_json");
        return result;
    }
    const cJSON* release = nullptr;
    cJSON_ArrayForEach(release, root) {
        const cJSON* draft = cJSON_GetObjectItemCaseSensitive(release, "draft");
        const cJSON* tag = cJSON_GetObjectItemCaseSensitive(release, "tag_name");
        const cJSON* assets = cJSON_GetObjectItemCaseSensitive(release, "assets");
        if (cJSON_IsTrue(draft) || !cJSON_IsString(tag) || !cJSON_IsArray(assets)) continue;
        std::string version = tag->valuestring;
        if (!version.empty() && (version[0]=='v' || version[0]=='V')) version.erase(0,1);
        // Monoleaf channel: plain vX.Y.Z tags from 1.1.0, plus legacy/bridge "-atelier-test" tags.
        // Anything else (other suffixes, foreign tags) is ignored.
        const std::string suffix="-atelier-test";
        if (version.size()>suffix.size() && version.compare(version.size()-suffix.size(),suffix.size(),suffix)==0)
            version.resize(version.size()-suffix.size());
        if (version.empty() || version.find_first_not_of("0123456789.")!=std::string::npos ||
            std::count(version.begin(),version.end(),'.')!=2) continue;
        bool newer=false;
        if (!FirmwareVersionIsNewer(result.current,version,newer) || !newer) continue;
        const auto* notes = cJSON_GetObjectItemCaseSensitive(release,"body");
        const auto release_notes = [&]() -> std::string {
            if (!cJSON_IsString(notes)) return {};
            const char* raw=notes->valuestring;
            size_t n=std::min<size_t>(std::strlen(raw),600);
            while(n && (static_cast<unsigned char>(raw[n]) & 0xc0)==0x80) --n;
            return std::string(raw,n);
        };
        const std::string full_name=std::string("monoleaf-full-")+tag->valuestring+".bin";
        const cJSON* full_asset=nullptr;
        cJSON_ArrayForEach(full_asset,assets) {
            const auto* name=cJSON_GetObjectItemCaseSensitive(full_asset,"name");
            const auto* state=cJSON_GetObjectItemCaseSensitive(full_asset,"state");
            const auto* size=cJSON_GetObjectItemCaseSensitive(full_asset,"size");
            const auto* digest=cJSON_GetObjectItemCaseSensitive(full_asset,"digest");
            if(cJSON_IsString(name)&&full_name==name->valuestring&&cJSON_IsString(state)&&
               std::strcmp(state->valuestring,"uploaded")==0&&cJSON_IsNumber(size)&&size->valuedouble>0x80000&&
               size->valuedouble<=0x1000000&&cJSON_IsString(digest)&&
               std::strncmp(digest->valuestring,"sha256:",7)==0&&HexDigest(digest->valuestring+7)){
                bool is_newer=false;
                if(latest_full.empty()||(FirmwareVersionIsNewer(latest_full,version,is_newer)&&is_newer)){
                    latest_full=version;latest_notes=release_notes();
                }
                break;
            }
        }
        if (!result.version.empty() && (!FirmwareVersionIsNewer(result.version,version,newer)||!newer)) continue;
        const cJSON* asset = nullptr;
        cJSON_ArrayForEach(asset, assets) {
            const auto* name = cJSON_GetObjectItemCaseSensitive(asset,"name");
            const auto* link = cJSON_GetObjectItemCaseSensitive(asset,"browser_download_url");
            const auto* digest = cJSON_GetObjectItemCaseSensitive(asset,"digest");
            const auto* size = cJSON_GetObjectItemCaseSensitive(asset,"size");
            const auto* state = cJSON_GetObjectItemCaseSensitive(asset,"state");
            if (!cJSON_IsString(name)||std::strncmp(name->valuestring,"Monoleaf-ota-",13)!=0||!cJSON_IsString(link)||
                !cJSON_IsString(digest)||std::strncmp(digest->valuestring,"sha256:",7)!=0||
                !HexDigest(digest->valuestring+7)||!cJSON_IsNumber(size)||size->valuedouble<=0||
                size->valuedouble>0x500000||!cJSON_IsString(state)||std::strcmp(state->valuestring,"uploaded")) continue;
            // Only read flash if a newer, structurally valid OTA package exists.
            if (!partition_checked) {
                partition_checked = true;
                const auto fonts = PartitionHash("font_data",0xae4000,0x500000);
                const auto resources = PartitionHash("resources",0xa80000,0x64000);
                if (!fonts.empty() && !resources.empty()) expected = "Monoleaf-ota-" + fonts + "-" + resources + ".bin";
            }
            if (expected.empty() || expected!=name->valuestring || cancelled()) continue;
            const std::string canonical=std::string("https://github.com/dochoithuvi/Monoleaf/releases/download/")+tag->valuestring+"/"+expected;
            if (canonical!=link->valuestring) continue;
            result.version=version;
            result.notes=release_notes();
            result.url=canonical+"#sha256="+(digest->valuestring+7);
            break;
        }
    }
    parsed.reset();
    if (cancelled()) { result.status=FirmwareCheckStatus::Deferred; return result; }
    bool full_newer=false;
    if(!latest_full.empty() && (result.version.empty() ||
       (FirmwareVersionIsNewer(result.version,latest_full,full_newer)&&full_newer))){
        result.version=latest_full;
        result.notes=latest_notes;
        result.url.clear();
        result.status=FirmwareCheckStatus::Current; // newer release exists, but requires USB installer
        return result;
    }
    if (partition_checked && expected.empty()) return result;
    if (result.url.empty()) {
        result.status = FirmwareCheckStatus::Current;  // chưa có bản phát hành nào
        return result;
    }
    bool newer = false;
    if (!FirmwareVersionIsNewer(result.current, result.version, newer)) {
        ESP_LOGW(TAG, "operation=query_github result=bad_version current=%s latest=%s", result.current.c_str(),
                 result.version.c_str());
        return result;
    }
    result.status = newer ? FirmwareCheckStatus::Available : FirmwareCheckStatus::Current;
    ESP_LOGI(TAG, "operation=query_github current=%s latest=%s newer=%d", result.current.c_str(),
             result.version.c_str(), int(newer));
    return result;
} catch (const std::bad_alloc&) {
    ESP_LOGE(TAG, "operation=query_github result=no_memory");
    return {};
}
#else
FirmwareCheckResult FirmwareUpdate::QueryVersion(const std::function<bool()>& still_needed, bool may_connect) try {
    FirmwareCheckResult result;
    result.current = esp_app_get_description()->version;
    auto cancelled = [&] {
        return busy_.load(std::memory_order_acquire) || StandbyPresentation::IsActive() ||
               SystemState::GetInstance().Phase() == SystemPhase::Restarting ||
               ActivationPolling::GetInstance().IsPaused() || (still_needed && !still_needed());
    };
    if (cancelled()) {
        result.status = FirmwareCheckStatus::Deferred;
        return result;
    }
    if (!ApiHasDefaultOtaUrl()) {
        result.status = FirmwareCheckStatus::Current;
        return result;
    }
    ActivationPollGuard poll_guard;
    if (!poll_guard) {
        result.status = FirmwareCheckStatus::Deferred;
        return result;
    }
    PowerNeedHold network(PowerNeed::OtaDownload);
    DeviceConfigClient client(cancelled);
    const esp_err_t err = client.QueryFirmware();
    if (cancelled()) {
        result.status = FirmwareCheckStatus::Deferred;
        return result;
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "operation=query_firmware code=%d", int(err));
        return result;
    }
    result.version = client.GetFirmwareVersion();
    result.url = client.GetFirmwareUrl();
    if (result.version.empty() && result.url.empty()) {
        result.status = FirmwareCheckStatus::Current;
        return result;
    }
    bool newer = false;
    if (!FirmwareVersionIsNewer(result.current, result.version, newer) || result.url.empty()) {
        ESP_LOGE(TAG, "operation=query_firmware result=invalid_metadata");
        return result;
    }
    result.status = newer ? FirmwareCheckStatus::Available : FirmwareCheckStatus::Current;
    return result;
} catch (const std::bad_alloc&) {
    ESP_LOGE(TAG, "operation=query_firmware result=no_memory");
    return {};
}
#endif

bool FirmwareUpdate::RequestVersionCheck(std::function<bool()> still_needed,
                                         std::function<void(FirmwareCheckResult)> completed) {
    return StartCheck(std::move(still_needed), std::move(completed), true);
}

bool FirmwareUpdate::StartCheck(std::function<bool()> still_needed, std::function<void(FirmwareCheckResult)> completed,
                                bool may_connect) try {
    bool idle = false;
    if (!completed || !checking_.compare_exchange_strong(idle, true)) {
        return false;
    }
    if (!TaskExecutor::Schedule(
            [this, may_connect, still_needed = std::move(still_needed), completed = std::move(completed)]() {
                FirmwareCheckOccupancy occupancy{checking_};
                auto result = QueryVersion(still_needed, may_connect);
                StoreNotice(result);
                completed(std::move(result));
            },
            TaskDomain::Network)) {
        checking_.store(false, std::memory_order_release);
        return false;
    }
    return true;
} catch (const std::bad_alloc&) {
    checking_.store(false, std::memory_order_release);
    ESP_LOGE(TAG, "operation=request_firmware_check result=no_memory");
    return false;
}

/* ---------- The quiet notice of a new release ---------- */
void FirmwareUpdate::LoadNotice() {
    if (notice_loaded_) return;
    notice_loaded_ = true;
    Settings stored("ml_update", false);
    notice_.version = stored.GetString("version");
    notice_.opened = stored.GetBool("opened");
    notice_checked_ = stored.GetInt("checked");
    bool newer = false;
    // Installed meanwhile, by whichever way: nothing left to say.
    if (!FirmwareVersionIsNewer(esp_app_get_description()->version, notice_.version, newer) || !newer) notice_ = {};
}

FirmwareNotice FirmwareUpdate::Notice() {
    std::lock_guard<std::mutex> lock(notice_mutex_);
    LoadNotice();
    return notice_;
}

void FirmwareUpdate::MarkNoticeOpened() {
    std::lock_guard<std::mutex> lock(notice_mutex_);
    LoadNotice();
    if (notice_.version.empty() || notice_.opened) return;
    notice_.opened = true;
    notice_revision_.fetch_add(1, std::memory_order_acq_rel);
    Settings stored("ml_update", true);
    if (!stored.SetBool("opened", true) || !stored.Commit()) ESP_LOGW(TAG, "operation=store_notice result=failed");
}

void FirmwareUpdate::StoreNotice(const FirmwareCheckResult& result) {
    const int64_t uptime = esp_timer_get_time();
    if (result.status == FirmwareCheckStatus::Deferred || result.status == FirmwareCheckStatus::Failed) {
        notice_not_before_.store(uptime + (result.status == FirmwareCheckStatus::Failed
                                               ? update_notice::kFailedUs : update_notice::kInterruptedUs));
        return;
    }
    // Also a release that needs the USB installer: the page says so. No version: the running one is the latest.
    std::lock_guard<std::mutex> lock(notice_mutex_);
    LoadNotice();
    const int64_t clock = std::time(nullptr);
    const bool clock_set = clock >= update_notice::kClockSet;
    if (clock_set) notice_checked_ = clock;
    // With a clock the calendar day decides, so a device that stays on looks again on the next morning.
    notice_not_before_.store(clock_set ? 0 : uptime + update_notice::kDay * 1000000);
    const bool changed = notice_.version != result.version;
    if (changed) {
        notice_ = {result.version, false};
        notice_revision_.fetch_add(1, std::memory_order_acq_rel);
    }
    Settings stored("ml_update", true);
    bool saved = stored.SetInt("checked", static_cast<int32_t>(notice_checked_));
    if (changed) saved = stored.SetString("version", notice_.version) && stored.SetBool("opened", false) && saved;
    if (!saved || !stored.Commit()) ESP_LOGW(TAG, "operation=store_notice result=failed");
}

void FirmwareUpdate::PollNotice(std::function<bool()> still_quiet) {
    const int64_t uptime = esp_timer_get_time();
    if (!still_quiet || uptime < notice_not_before_.load() || uptime < update_notice::kSettleUs || IsBusy() ||
        IsChecking() || !Board::GetInstance().IsNetworkReady()) return;
    {
        std::lock_guard<std::mutex> lock(notice_mutex_);
        LoadNotice();
        if (!update_notice::Due(update_notice::DayOf(notice_checked_), update_notice::DayOf(std::time(nullptr)), uptime,
                                notice_not_before_.load())) return;
    }
    notice_not_before_.store(uptime + update_notice::kInterruptedUs);  // also when the queue has no room
    StartCheck(std::move(still_quiet), [](FirmwareCheckResult) {}, false);
}

bool FirmwareUpdate::CheckVersion() try {
    bool idle = false;
    if (prepare_update_ == nullptr || !Board::GetInstance().IsNetworkReady() ||
        !checking_.compare_exchange_strong(idle, true)) {
        return false;
    }
    FirmwareCheckOccupancy occupancy{checking_};
    const bool background = SystemState::GetInstance().IsReady();
    if (!background) {
        SystemState::GetInstance().PublishDevice(kDeviceStateActivating);
        Board::GetInstance().GetDisplay()->SetStatus(LangString_CHECKING_NEW_VERSION);
    }
    const auto offer = QueryVersion({});
    if (offer.status == FirmwareCheckStatus::Deferred) {
        return false;
    }
    if (offer.status == FirmwareCheckStatus::Failed) {
#if METALIO_MINIMAL_UI
        ESP_LOGW(TAG, "operation=boot_check result=failed (silent)");  // khởi động không báo lỗi mạng/GitHub
        return false;  // Monoleaf: thử lại sau (application.cc kiểm tra lại mỗi 2 phút khi có Wi-Fi)
#else
        UiShowSystemAlert(LangString_ERROR, LangString_SERVER_ERROR, "cloud_slash");
#endif
    } else if (offer.status == FirmwareCheckStatus::Available && !FirmwareIgnoreIsIgnored(offer.version)) {
        const auto choice =
            OtaConfirmDialog::ShowBlocking(offer.current.c_str(), offer.version.c_str(), OtaConfirmDialog::Mode::Boot);
        if (choice == OtaConfirmDialog::Choice::Failed) {
            ESP_LOGW(TAG, "operation=confirm_firmware result=unavailable");
            return false;
        }
        if (choice == OtaConfirmDialog::Choice::Upgrade) {
            if (background) {
                if (!RequestFromUrl(offer.url, offer.current, offer.version)) {
                    ESP_LOGE(TAG, "operation=request_upgrade result=not_accepted");
                }
            } else {
                bool idle_upgrade = false;
                if (busy_.compare_exchange_strong(idle_upgrade, true)) {
                    UpgradeFromUrl(offer.url, offer.current, offer.version);
                }
            }
        } else if (choice == OtaConfirmDialog::Choice::IgnorePersist) {
            FirmwareIgnoreSet(offer.version);
        }
    }
    version_checked_.store(true, std::memory_order_release);
    return true;
} catch (const std::bad_alloc&) {
    ESP_LOGE(TAG, "operation=check_firmware result=no_memory");
    return false;
}

void FirmwareUpdate::FinishUpgrade() {
    if (SystemState::GetInstance().Phase() == SystemPhase::Updating) {
        SystemState::GetInstance().EndUpdate();
    }
    const bool resume = restore_conversation_;
    restore_conversation_ = false;
    busy_.store(false, std::memory_order_release);
    if (resume && resume_conversation_) {
        resume_conversation_();
    }
}

bool FirmwareUpdate::RequestManual(const std::string& url) {
    return RequestFromUrl(url, esp_app_get_description()->version, LangString_OTA_MANUAL);
}

bool FirmwareUpdate::RequestFromUrl(const std::string& url, const std::string& current, const std::string& next) try {
    bool idle = false;
    if (url.empty() || prepare_update_ == nullptr || SystemState::GetInstance().Phase() == SystemPhase::Restarting ||
        !busy_.compare_exchange_strong(idle, true)) {
        return false;
    }
    if (!TaskExecutor::Schedule([this, url, current, next] { UpgradeFromUrl(url, current, next); })) {
        busy_.store(false, std::memory_order_release);
        return false;
    }
    return true;
} catch (const std::bad_alloc&) {
    busy_.store(false, std::memory_order_release);
    ESP_LOGE(TAG, "operation=request_upgrade result=no_memory");
    return false;
}

bool FirmwareUpdate::TrySdCard() try {
    if (!SdCardManager::GetInstance().IsMounted()) {
        return false;
    }

    struct stat st{};
    if (stat(SD_PATH_OTA_FIRMWARE, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0) {
        return false;
    }

    ESP_LOGI(TAG, "SD firmware found: %s (%ld bytes)", SD_PATH_OTA_FIRMWARE, static_cast<long>(st.st_size));

    bool idle = false;
    if (prepare_update_ == nullptr || !busy_.compare_exchange_strong(idle, true)) {
        return false;
    }
    struct Completion {
        FirmwareUpdate& owner;
        ~Completion() {
            owner.FinishUpgrade();
        }
    } completion{*this};
    const esp_app_desc_t* app_desc = esp_app_get_description();
    const std::string current_version = (app_desc != nullptr && app_desc->version[0] != '\0') ? app_desc->version : "—";

    // Sd 模式：立刻升级 / 取消；文案仅「SD卡发现新固件 + 当前版本」
    const auto choice = OtaConfirmDialog::ShowBlocking(current_version.c_str(), "", OtaConfirmDialog::Mode::Sd);
    if (choice != OtaConfirmDialog::Choice::Upgrade) {
        ESP_LOGI(TAG, "SD firmware upgrade cancelled; keep %s for next boot", SD_PATH_OTA_FIRMWARE);
        return false;
    }

    FirmwareMemoryDemand memory_hold(256 * 1024);
    PowerNeedHold download(PowerNeed::OtaDownload);
    if (!PrepareExecution()) {
        return false;
    }

    InputSamplingPause touch_pause;
    // 进度页不传最新版本（空串隐藏「最新版本」行）
    if (!OtaUpgradeScreen::Show(current_version.c_str(), "")) {
        ESP_LOGW(TAG, "SD OTA upgrade UI show incomplete; continuing with keys locked");
    }
    OtaUpgradeScreen::SetProgress(0);
    UiShowSystemAlert(LangString_OTA_UPGRADE, LangString_UPGRADING, "download");
    vTaskDelay(pdMS_TO_TICKS(800));

    AudioRuntime::GetInstance().StopIfRunning();
    vTaskDelay(pdMS_TO_TICKS(500));

    FirmwareImage image;
    const bool ok = image.StartUpgradeFromFile(
        SD_PATH_OTA_FIRMWARE, [](int progress, size_t /*speed*/) { OtaUpgradeScreen::SetProgress(progress); });

    auto remove_sd_fw = []() {
        if (unlink(SD_PATH_OTA_FIRMWARE) != 0) {
            ESP_LOGW(TAG, "failed to remove %s: errno=%d", SD_PATH_OTA_FIRMWARE, errno);
        } else {
            ESP_LOGI(TAG, "removed %s", SD_PATH_OTA_FIRMWARE);
        }
    };

    if (!ok) {
        ESP_LOGE(TAG, "SD firmware upgrade failed");
        OtaUpgradeScreen::SetHint(LangString_UPGRADE_FAILED);
        vTaskDelay(pdMS_TO_TICKS(3000));
        OtaUpgradeScreen::Dismiss();
        return false;
    }

    FirmwareIgnoreClear();
    ESP_LOGI(TAG, "SD firmware upgrade successful, rebooting...");
    OtaUpgradeScreen::SetProgress(100);
    OtaUpgradeScreen::SetHint(LangString_OTA_SUCCESS_REBOOT);
    vTaskDelay(pdMS_TO_TICKS(1200));
    remove_sd_fw();
    restore_conversation_ = false;
    SystemRequestReboot();
    return true;
} catch (const std::bad_alloc&) {
    OtaUpgradeScreen::Dismiss();
    ESP_LOGE(TAG, "operation=sd_upgrade result=no_memory");
    return false;
}

bool FirmwareUpdate::UpgradeFromUrl(const std::string& url, const std::string& current_version,
                                    const std::string& new_version) try {
    struct Completion {
        FirmwareUpdate& owner;
        ~Completion() {
            owner.FinishUpgrade();
        }
    } completion{*this};
    std::string cur = current_version.empty() ? "—" : current_version;
    std::string next = new_version.empty() ? "—" : new_version;

    // Close audio channel if it's open
    PowerNeedHold download(PowerNeed::OtaDownload);
    if (!PrepareExecution()) {
        return false;
    }

    InputSamplingPause touch_pause;
    // 全屏升级页：锁键 + 版本/进度；须在非 LVGL 线程调用
    if (!OtaUpgradeScreen::Show(MonoleafDisplayVersion(cur.c_str()).c_str(), MonoleafDisplayVersion(next.c_str()).c_str())) {
        ESP_LOGW(TAG, "OTA upgrade UI show incomplete; continuing with keys locked");
    }
    OtaUpgradeScreen::SetProgress(0);

    // 顶栏文案 + 提示音；进度改由全屏页展示（墨水屏 SetChatMessage 在非百问页无效）
    UiShowSystemAlert(LangString_OTA_UPGRADE, LangString_UPGRADING, "download");
    vTaskDelay(pdMS_TO_TICKS(800));  // 给墨水首帧局刷时间

    AudioRuntime::GetInstance().StopIfRunning();
    vTaskDelay(pdMS_TO_TICKS(500));

    if (!Board::GetInstance().EnsureNetworkReady()) {
        ESP_LOGE(TAG, "Firmware upgrade aborted: network not ready");
        OtaUpgradeScreen::Dismiss();
        UiShowSystemAlert(LangString_ERROR, LangString_UPGRADE_FAILED, "circle_xmark");
        vTaskDelay(pdMS_TO_TICKS(3000));
        return false;
    }

    FirmwareImage image;
    bool upgrade_success =
        image.StartUpgradeFromUrl(url, [](int progress, size_t /*speed*/) { OtaUpgradeScreen::SetProgress(progress); });

    if (!upgrade_success) {
        ESP_LOGE(TAG, "Firmware upgrade failed, continuing operation...");
        OtaUpgradeScreen::Dismiss();
        UiShowSystemAlert(LangString_ERROR, LangString_UPGRADE_FAILED, "circle_xmark");
        vTaskDelay(pdMS_TO_TICKS(3000));
        return false;
    }

    FirmwareIgnoreClear();
    ESP_LOGI(TAG, "Firmware upgrade successful, rebooting...");
    OtaUpgradeScreen::SetProgress(100);
    OtaUpgradeScreen::SetHint(LangString_OTA_SUCCESS_REBOOT);
    vTaskDelay(pdMS_TO_TICKS(1200));  // 让 100% 有机会上屏
    // 成功路径直接重启，无需 Dismiss（复位后自然清空）
    restore_conversation_ = false;
    SystemRequestReboot();
    return true;
} catch (const std::bad_alloc&) {
    OtaUpgradeScreen::Dismiss();
    ESP_LOGE(TAG, "operation=url_upgrade result=no_memory");
    return false;
}

void FirmwareUpdate::PrepareBoot() {
    FirmwareImage::MarkCurrentVersionValid();
}

bool FirmwareUpdate::PrepareExecution() {
    restore_conversation_ = prepare_update_();
    auto& audio = AudioRuntime::GetInstance();
    audio.StopIfRunning();
    const auto deadline = esp_timer_get_time() + 30000000;
    while (audio.HasWork()) {
        if (esp_timer_get_time() >= deadline) {
            ESP_LOGW(TAG, "operation=prepare_upgrade stage=audio result=busy");
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (!SystemState::GetInstance().BeginUpdate()) {
        ESP_LOGW(TAG, "operation=prepare_upgrade result=lifecycle_changed");
        return false;
    }
    // 先关闭 ELF 文件和网络准入，再等待前台取消及后台事务收尾。
    if (AppNetworkBusy() || AppFilesBusy()) {
        ESP_LOGI(TAG, "operation=prepare_upgrade stage=app_io result=draining");
    }
    const auto app_deadline = esp_timer_get_time() + 65000000;
    while (AppNetworkBusy() || AppFilesBusy()) {
        if (esp_timer_get_time() >= app_deadline) {
            ESP_LOGW(TAG, "operation=prepare_upgrade stage=app_io result=busy");
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return true;
}
