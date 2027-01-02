#include <atomic>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <memory>
#include <new>
#include <string>
#include <utility>
#include <esp_app_desc.h>
#include <esp_chip_info.h>
#include <esp_flash.h>
#include <esp_log.h>
#include <esp_mac.h>
#include <esp_psram.h>
#include <freertos/FreeRTOS.h>
#include <lvgl.h>
#include "infra/storage/file_size.h"
#include "sysmgmt/update/firmware_update.h"
#include "ui/apps/settings/settings_tabs.h"
#include "assets/lang_config.h"
#include "assets/lang_screen.h"
#include "boards/common/board/board.h"
#include "ui/apps/settings/settings_common.h"
#include "ui/common/drawing/adapter/lv_adapter_display.h"
#include "ui/common/drawing/display.h"
#include "ui/common/drawing/font/ui_fonts.h"
#include "ui/common/runtime/haptic_feedback.h"
#include "sysmgmt/update/update_presentation.h"
#include "ui/common/drawing/ui_theme.h"
#include "infra/monoleaf_config.h"
#include "infra/monoleaf_version.h"
#include "ui/common/widgets/screen_common.h"
#include "ui/common/widgets/screen_text.h"
#include "ui/home/monoleaf_ui.h"

static constexpr const char* TAG = "SettingsAbout";

static std::atomic<bool> s_tab_alive{false};
static std::atomic<uint32_t> s_check_gen{0};
static std::atomic<bool> s_check_busy{false};
static bool s_about_prompt = false;  // LVGL task / lock only.
#if METALIO_MINIMAL_UI
static lv_obj_t* s_update_status=nullptr;
static lv_obj_t* s_update_version=nullptr;
static lv_obj_t* s_update_notes=nullptr;
static lv_obj_t* s_update_check=nullptr;
static lv_obj_t* s_update_install=nullptr;
static FirmwareCheckResult s_update_offer;
static void UpdatePageStatus(const char* text) {
    if(s_update_status && lv_obj_is_valid(s_update_status) && text) lv_label_set_text(s_update_status,text);
}
static void UpdatePageBusy(bool busy) {
    if(s_update_check) lv_obj_set_state(s_update_check,LV_STATE_DISABLED,busy);
    if(s_update_install) lv_obj_set_state(s_update_install,LV_STATE_DISABLED,busy);
}
#endif

struct SettingsAboutTabSettingsAboutInfoItem {
    const char* label;
    char value[96];
    bool firmware_row = false;
};

struct SettingsAboutTabCheckResultMsg {
    uint32_t gen = 0;            // 页面请求代次
    FirmwareCheckResult result;  // 领域查询结果，不截断下载地址
};

static void CollectInfoItems(SettingsAboutTabSettingsAboutInfoItem* items, int* count) {
    const auto* app_desc = esp_app_get_description();
    esp_chip_info_t chip_info;
    esp_chip_info(&chip_info);

    int idx = 0;

    items[idx].label = LangString_SETTINGS_ABOUT_MODEL;
    std::snprintf(items[idx].value, sizeof(items[idx].value), "%s", BOARD_NAME);
    ++idx;

    items[idx].label = LangString_SETTINGS_ABOUT_CHIP;
    const char* chip_model = LangString_COMMON_UNKNOWN;
    switch (chip_info.model) {
        case CHIP_ESP32S3:
            chip_model = "ESP32-S3";
            break;
        case CHIP_ESP32S31:
            chip_model = "ESP32-S31";
            break;
        default:
            break;
    }
    std::snprintf(items[idx].value, sizeof(items[idx].value), "%s", chip_model);
    ++idx;

    items[idx].label = LangString_SETTINGS_ABOUT_CORES;
    std::snprintf(items[idx].value, sizeof(items[idx].value), LangString_SETTINGS_ABOUT_CORES_FMT,
                  static_cast<unsigned>(chip_info.cores));
    ++idx;

    items[idx].label = LangString_SETTINGS_ABOUT_FW;
    items[idx].firmware_row = true;
    std::snprintf(items[idx].value, sizeof(items[idx].value), LangString_SETTINGS_ABOUT_FW_VER_FMT, MonoleafDisplayVersion(app_desc->version).c_str());
    ++idx;

    items[idx].label = LangString_SETTINGS_ABOUT_BUILD;
    std::tm build_date{};
    char date[16];
    const bool parsed = strptime(app_desc->date, "%b %d %Y", &build_date) &&
                        std::strftime(date, sizeof(date), "%Y-%m-%d", &build_date);
    std::snprintf(items[idx].value, sizeof(items[idx].value), "%s %s", parsed ? date : app_desc->date, app_desc->time);
    ++idx;

    items[idx].label = LangString_SETTINGS_ABOUT_MAC;
    {
        uint8_t mac[6] = {};
        esp_read_mac(mac, ESP_MAC_WIFI_STA);
        std::snprintf(items[idx].value, sizeof(items[idx].value), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1],
                      mac[2], mac[3], mac[4], mac[5]);
    }
    ++idx;

    items[idx].label = LangString_SETTINGS_ABOUT_FLASH;
    {
        uint32_t flash_size = 0;
        esp_flash_get_size(nullptr, &flash_size);
        FormatFileSize(items[idx].value, sizeof(items[idx].value), flash_size, FileSizeStyle::Bytes);
    }
    ++idx;

    items[idx].label = LangString_SETTINGS_ABOUT_PSRAM;
    {
        const size_t psram_total = esp_psram_get_size();
        if (psram_total == 0) {
            std::snprintf(items[idx].value, sizeof(items[idx].value), "%s", LangString_SETTINGS_ABOUT_NONE);
        } else {
            FormatFileSize(items[idx].value, sizeof(items[idx].value), psram_total, FileSizeStyle::Bytes);
        }
    }
    ++idx;

    *count = idx;
}

static void SetStatusTip(const char* text) {
#if METALIO_MINIMAL_UI
    if(s_update_status){UpdatePageStatus(text);return;}
#endif
    auto* display = Board::GetInstance().GetDisplay();
    if (display != nullptr && text != nullptr) {
        display->SetStatus(text);
    }
#if METALIO_MINIMAL_UI
    if (text != nullptr) {
        ScreenShowToast(text);  // Monoleaf: the status bar is easy to miss on E-Ink
    }
#endif
}

static void AsyncApplyCheckResult(void* p) try {
    std::unique_ptr<SettingsAboutTabCheckResultMsg> msg(static_cast<SettingsAboutTabCheckResultMsg*>(p));
    if (msg == nullptr) {
        return;
    }
    const uint32_t gen = msg->gen;
    const bool alive = s_tab_alive.load(std::memory_order_acquire);
    const bool current = (gen == s_check_gen.load(std::memory_order_acquire));

    if (!alive || !current) {
        return;
    }

#if METALIO_MINIMAL_UI
    if(s_update_status){
        s_update_offer=std::move(msg->result);
        const bool available=s_update_offer.status==FirmwareCheckStatus::Available && !s_update_offer.url.empty();
        const bool installer=s_update_offer.status==FirmwareCheckStatus::Current && !s_update_offer.version.empty();
        if(available || installer){
            const std::string version=std::string("monoleaf. ")+MonoleafDisplayVersion(s_update_offer.version.c_str());
            lv_label_set_text(s_update_version,version.c_str());
            UpdatePageStatus(available?LangString_SETTINGS_UPDATE_AVAILABLE:LangString_SETTINGS_UPDATE_USB_REQUIRED);
            lv_label_set_text(s_update_notes,s_update_offer.notes.empty()?LangString_SETTINGS_UPDATE_NO_NOTES:s_update_offer.notes.c_str());
            lv_obj_clear_flag(s_update_notes,LV_OBJ_FLAG_HIDDEN);
        }else{
            lv_label_set_text(s_update_version,LangString_SETTINGS_UPDATE_NOT_SELECTED);
            UpdatePageStatus(s_update_offer.status==FirmwareCheckStatus::Current?LangString_OTA_ALREADY_LATEST:
                (s_update_offer.status_text?*s_update_offer.status_text:LangString_OTA_CHECK_FAILED));
            lv_obj_add_flag(s_update_notes,LV_OBJ_FLAG_HIDDEN);
        }
        lv_obj_set_flag(s_update_install,LV_OBJ_FLAG_HIDDEN,!available);
        s_check_busy.store(false,std::memory_order_release);
        UpdatePageBusy(false);
        return;
    }
#endif
    if (msg->result.status != FirmwareCheckStatus::Available) {
        SetStatusTip(msg->result.status != FirmwareCheckStatus::Current ? LangString_OTA_CHECK_FAILED
                                                                        : LangString_OTA_ALREADY_LATEST);
        s_check_busy.store(false, std::memory_order_release);
        return;
    }

    // 显示新版本确认框，升级交由工作任务执行。
    std::string url = std::move(msg->result.url);
    std::string cur = std::move(msg->result.current);
    std::string next = std::move(msg->result.version);

    const bool shown = OtaConfirmDialog::ShowAsync(
        cur.c_str(), next.c_str(), OtaConfirmDialog::Mode::About,
        [url = std::move(url), cur, next, gen](OtaConfirmDialog::Choice choice) {
            if (gen != s_check_gen.load(std::memory_order_acquire)) {
                return;
            }
            s_about_prompt = false;
            s_check_busy.store(false, std::memory_order_release);
            if (choice == OtaConfirmDialog::Choice::Upgrade && s_tab_alive.load(std::memory_order_acquire) &&
                !FirmwareUpdate::GetInstance().RequestFromUrl(url, cur, next)) {
                SetStatusTip(LangString_UPGRADE_FAILED);
            }
        });

    s_about_prompt = shown;
    if (!shown) {
        SetStatusTip(LangString_OTA_CHECK_FAILED);
        s_check_busy.store(false, std::memory_order_release);
    }
} catch (const std::bad_alloc&) {
    s_check_busy.store(false, std::memory_order_release);
    ESP_LOGE(TAG, "operation=present_firmware_check result=no_memory");
#if METALIO_MINIMAL_UI
    UpdatePageBusy(false);
#endif
    SetStatusTip(LangString_OTA_CHECK_FAILED);
}

static void PostCheckResult(uint32_t gen, FirmwareCheckResult result) {
    auto* msg = new (std::nothrow) SettingsAboutTabCheckResultMsg{gen, std::move(result)};
    auto* adapter = LVAdapterDisplay::Instance();
    bool posted = false;
    if (adapter != nullptr && adapter->IsReady() && adapter->LockUi(-1)) {
        if (s_tab_alive.load(std::memory_order_acquire) && gen == s_check_gen.load(std::memory_order_acquire)) {
            posted = msg != nullptr && lv_async_call(AsyncApplyCheckResult, msg) == LV_RESULT_OK;
            if (!posted) {
                s_check_busy.store(false, std::memory_order_release);
                SetStatusTip(LangString_OTA_CHECK_FAILED);
#if METALIO_MINIMAL_UI
                UpdatePageBusy(false);
#endif
                ESP_LOGE(TAG, "operation=present_firmware_check result=dispatch_failed");
            }
        }
        adapter->UnlockUi();
    }
    if (!posted) {
        delete msg;
    }
}

static void OnFirmwareRowClicked(lv_event_t* e) {
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) {
        return;
    }
    lv_event_stop_bubbling(e);
    if (!s_tab_alive.load(std::memory_order_acquire)) {
        return;
    }
    if (FirmwareUpdate::GetInstance().IsBusy() || s_check_busy.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    if (OtaConfirmDialog::IsActive()) {
        s_check_busy.store(false, std::memory_order_release);
        return;
    }

    const uint32_t gen = s_check_gen.fetch_add(1, std::memory_order_acq_rel) + 1;
    SetStatusTip(LangString_CHECKING_NEW_VERSION);
#if METALIO_MINIMAL_UI
    if(s_update_status){
        s_update_offer={};
        lv_obj_add_flag(s_update_install,LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_update_notes,LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(s_update_version,LangString_SETTINGS_UPDATE_CHECKING);
        UpdatePageStatus(Board::GetInstance().IsNetworkReady()?LangString_CHECKING_NEW_VERSION:LangString_SETTINGS_UPDATE_CONNECTING);
        UpdatePageBusy(true);
    }
#endif
    if (!FirmwareUpdate::GetInstance().RequestVersionCheck(
            [gen] {
                return s_tab_alive.load(std::memory_order_acquire) &&
                       gen == s_check_gen.load(std::memory_order_acquire);
            },
            [gen](FirmwareCheckResult result) { PostCheckResult(gen, std::move(result)); })) {
        SetStatusTip(LangString_OTA_CHECK_FAILED);
        s_check_busy.store(false, std::memory_order_release);
#if METALIO_MINIMAL_UI
        UpdatePageBusy(false);
#endif
    }
}

#if METALIO_MINIMAL_UI
static void InstallCheckedUpdate(lv_event_t*) {
    if(!s_update_status || s_update_offer.status!=FirmwareCheckStatus::Available ||
       s_update_offer.url.empty() || FirmwareUpdate::GetInstance().IsBusy() || s_check_busy.exchange(true,std::memory_order_acq_rel)) return;
    const auto gen=s_check_gen.load(std::memory_order_acquire);
    UpdatePageBusy(true);
    const bool shown=OtaConfirmDialog::ShowAsync(MonoleafDisplayVersion(s_update_offer.current.c_str()).c_str(),
        MonoleafDisplayVersion(s_update_offer.version.c_str()).c_str(),
        OtaConfirmDialog::Mode::About,[gen](OtaConfirmDialog::Choice choice){
            if(gen!=s_check_gen.load(std::memory_order_acquire)) return;
            s_about_prompt=false;
            s_check_busy.store(false,std::memory_order_release);
            UpdatePageBusy(false);
            if(choice!=OtaConfirmDialog::Choice::Upgrade || !s_update_status) return;
            if(FirmwareUpdate::GetInstance().RequestFromUrl(s_update_offer.url,s_update_offer.current,s_update_offer.version)){
                // The full-screen updater owns interaction while busy.
                // On failure the user can retry from this page without reopening it.
                UpdatePageStatus(LangString_SETTINGS_UPDATE_REQUESTED);
            }else UpdatePageStatus(LangString_SETTINGS_UPDATE_START_FAILED);
        });
    s_about_prompt=shown;
    if(!shown){
        s_check_busy.store(false,std::memory_order_release);
        UpdatePageBusy(false);
        UpdatePageStatus(LangString_SETTINGS_UPDATE_CONFIRM_FAILED);
    }
}

void SettingsSoftwareUpdate_Build(lv_obj_t* page){
    s_check_gen.fetch_add(1,std::memory_order_acq_rel);
    s_check_busy.store(false,std::memory_order_release);
    s_tab_alive.store(true,std::memory_order_release);
    s_update_offer={};
    auto* hero=MlBox(page,false);
    lv_obj_add_event_cb(hero,[](lv_event_t*){SettingsAboutTab_Reset();},LV_EVENT_DELETE,nullptr);
    lv_obj_set_size(hero,LV_PCT(100),MlD(108));
    MlAtelierArt(hero,true,0);
    auto* brand=MlLabel(hero,kMlWordmark,MlText::Hero);
    lv_obj_set_pos(brand,MlD(12),MlD(12));
    // Releases are plain X.Y.Z; anything else is a build made for a test.
    const bool release=std::strspn(esp_app_get_description()->version,"0123456789.")==std::strlen(esp_app_get_description()->version);
    auto* edition=MlLabel(hero,release?LangString_SETTINGS_UPDATE_STABLE:LangString_SETTINGS_UPDATE_TEST_BUILD,MlText::Meta);
    lv_obj_set_pos(edition,MlD(12),MlD(45));
    auto* info=SettingsCreateListGroup(page);
    SettingsCreateListRow(info,LangString_SETTINGS_UPDATE_CURRENT_VERSION,MonoleafDisplayVersion(esp_app_get_description()->version).c_str(),nullptr);
    auto* card=MlCard(page,12);
    s_update_status=MlLabel(card,LangString_SETTINGS_UPDATE_CHECK_PROMPT,MlText::Key,LV_PCT(100),LV_LABEL_LONG_WRAP);
    s_update_version=MlLabel(card,LangString_SETTINGS_UPDATE_NOT_SELECTED,MlText::Title,LV_PCT(100),LV_LABEL_LONG_WRAP);
    s_update_notes=MlLabel(card,"",MlText::Body,LV_PCT(100),LV_LABEL_LONG_WRAP);
    lv_obj_add_flag(s_update_notes,LV_OBJ_FLAG_HIDDEN);
    s_update_install=MlPillButton(page,LangString_SETTINGS_UPDATE_INSTALL,true,44,InstallCheckedUpdate);
    lv_obj_set_width(s_update_install,LV_PCT(100));
    lv_obj_add_flag(s_update_install,LV_OBJ_FLAG_HIDDEN);
    s_update_check=MlPillButton(page,LangString_SETTINGS_UPDATE_CHECK,false,44,OnFirmwareRowClicked);
    lv_obj_set_width(s_update_check,LV_PCT(100));
    MlLabel(page,LangString_SETTINGS_UPDATE_HINT,MlText::Meta,LV_PCT(100),LV_LABEL_LONG_WRAP);
    // Already known from the daily look: say so, and fetch its details at once when that needs no Wi-Fi change.
    auto& firmware=FirmwareUpdate::GetInstance();
    const auto notice=firmware.Notice();
    if(notice.version.empty())return;
    lv_label_set_text(s_update_version,("monoleaf. "+MonoleafDisplayVersion(notice.version.c_str())).c_str());
    UpdatePageStatus(LangString_SETTINGS_UPDATE_NOTICE);
    firmware.MarkNoticeOpened();
    if(Board::GetInstance().IsNetworkReady()&&!firmware.IsBusy()&&!firmware.IsChecking())
        lv_obj_send_event(s_update_check,LV_EVENT_CLICKED,nullptr);
}
#endif

static lv_obj_t* CreateInfoRow(lv_obj_t* parent, const SettingsAboutTabSettingsAboutInfoItem& item, bool with_divider) {
    auto* row = SettingsCreateListRow(parent, item.label, item.value,
                                      METALIO_MINIMAL_UI ? nullptr : (item.firmware_row ? OnFirmwareRowClicked : nullptr));
    if (!with_divider) {
        lv_obj_set_style_border_width(row, 0, 0);
    }
    return row;
}

void SettingsAboutTab_Build(lv_obj_t* page) {
    s_check_gen.fetch_add(1);
    s_check_busy.store(false, std::memory_order_release);
    s_tab_alive.store(true, std::memory_order_release);

    SettingsAboutTabSettingsAboutInfoItem items[8];
    int count = 0;
    CollectInfoItems(items, &count);

    auto* section = SettingsCreateSection(page, LangString_SETTINGS_DEVICE_INFORMATION);
    lv_obj_t* list = SettingsCreateListGroup(section);
    lv_obj_add_event_cb(list, [](lv_event_t*) { SettingsAboutTab_Reset(); }, LV_EVENT_DELETE, nullptr);

    for (int i = 0; i < count; ++i) {
        CreateInfoRow(list, items[i], i + 1 < count);
    }

}

void SettingsAboutTab_Reset() {
#if METALIO_MINIMAL_UI
    s_update_status=s_update_version=s_update_notes=s_update_check=s_update_install=nullptr;
    s_update_offer={};
#endif
    s_tab_alive.store(false, std::memory_order_release);
    s_check_gen.fetch_add(1, std::memory_order_acq_rel);
    s_check_busy.store(false, std::memory_order_release);
    if (s_about_prompt) {
        OtaConfirmDialog::Dismiss();
        s_about_prompt = false;
    }
}
