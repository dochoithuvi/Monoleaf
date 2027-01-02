#include <lvgl.h>
#include <esp_log.h>
#include <esp_timer.h>
#include "infra/monoleaf_config.h"
#include "sdkconfig.h"
#include "config.h"
#include "assets/lang_config.h"
#include "assets/lang_app_store.h"
#include "ui/common/drawing/adapter/lv_adapter_display.h"
#include "ui/common/drawing/adapter/monoleaf_wake_frame.h"
#include "ui/apps/app_store/app_store_screen.h"
#include "ui/apps/assistant/assistant_screen.h"
#include "ui/apps/cloud/cloud_screen.h"
#include "ui/apps/settings/settings_screen.h"
#include "ui/apps/workbuddy/workbuddy_screen.h"
#include "ui/application_ui.h"
#include "ui/common/runtime/display_ui.h"
#include "ui/common/widgets/touch_missing_screen.h"
#include "ui/common/widgets/storage_error_text.h"
#include "business/diagnostics/aging_test.h"
#include "business/haptics/haptic_preferences.h"
#include "business/reader/book_home_snapshot.h"
#include "business/reader/book_reader_prefs.h"
#include "business/reader/book_tap_zones.h"
#include "business/wallpaper/wallpaper_active.h"
#include "ui/common/drawing/font/ui_fonts.h"
#include "ui/common/drawing/ui_theme.h"
#include "ui/home/monoleaf_font_fallback.h"
#include "ui/home/monoleaf_ui.h"
#include "business/conversation/conversation_presentation.h"
#include "ui/apps/settings/settings_test/settings_test_screens.h"
#include "boards/common/board/board.h"
#include "boards/common/bluetooth/ble_page_turner.h"
#include "ui/common/runtime/input/pager_key_handler.h"
#include "ui/common/runtime/screen_common_nav.h"
#include "ui/common/runtime/page_lifecycle.h"
#include "ui/apps/book/book_nav.h"
#include "ui/apps/book/book_screen.h"
#include "ui/common/widgets/screen_frontlight.h"
#include "ui/apps/settings/network/network_screen.h"
#include "ui/apps/standby/standby_screen.h"
#include "ui/apps/checklist/checklist_screen.h"
#include "ui/apps/files/files_screen.h"
#include "ui/apps/telephony/phone_screen.h"
#include "ui/apps/sms/sms_incoming_notify.h"
#include "ui/apps/wallpaper/wallpaper_screen.h"
#include "business/transfer/drop_notice.h"
#include "ui/common/runtime/lvgl/ui_dispatch.h"
#include "ui/common/widgets/screen_common.h"
#include <cstring>
#include <freertos/FreeRTOS.h>
#include "business/sms/sms_modem.h"
#include "ui/home/home_screen.h"
#include "ui/home/home_minimal.h"
#include "ui/home/monoleaf_first_home.h"
#include "ui/home/monoleaf_first_language.h"
#include "ui/common/runtime/haptic_feedback.h"
#include "ui/common/runtime/input/input_dispatch.h"
#include "ui/common/runtime/lvgl/ui_dispatch.h"
#include "sysmgmt/power/standby_presentation.h"
#include "sysmgmt/power/policy/power_policy.h"
#include "business/telephony/phone_call.h"

static constexpr const char* TAG = "ApplicationUi";
static constexpr int kFirstCoverMs = 500;  // usually none: the cover is being decoded since the settings were read

struct UiApplicationEntry {
    UiAppId id; // 内置应用标识
    const char* icon_path; // 首页展示图标
    const char* const* name; // 语言资源槽，动态名称由查询入口处理
    lv_obj_t* (*create)(); // 创建应用首屏
};

#if !CONFIG_PRODUCT_GLOBAL
static const char* kWorkBuddyName = "workbuddy";
#endif
#if METALIO_MINIMAL_UI
// Monoleaf opens only these three apps (HomeMinimal_AppAllowed); leaving the stock
// apps out of this table lets the linker drop them from the firmware.
static const UiApplicationEntry kApplications[] = {
    {UiAppId::Book, "A:ic_app_home_book.spng", &LangString_HOME_APP_BOOK, BookScreen::Create},
    {UiAppId::Cloud, "A:ic_app_home_cloud.spng", &LangString_HOME_APP_CLOUD, CloudScreen::Create},
    {UiAppId::Settings, "A:ic_app_home_setting.spng", &LangString_HOME_APP_SETTINGS, SettingsScreen::Create},
};
#else
static const UiApplicationEntry kApplications[] = {
    {UiAppId::Checklist, "A:ic_app_home_task.spng", &LangString_HOME_APP_TASK, ChecklistScreen::Create},
    {UiAppId::Assistant, "A:ic_app_home_teacher.spng", nullptr, AssistantScreen::Create},
    {UiAppId::Book, "A:ic_app_home_book.spng", &LangString_HOME_APP_BOOK, BookScreen::Create},
    {UiAppId::Wallpaper, "A:ic_app_home_wallpaper.spng", &LangString_HOME_APP_WALLPAPER, WallpaperScreen::Create},
    {UiAppId::Cloud, "A:ic_app_home_cloud.spng", &LangString_HOME_APP_CLOUD, CloudScreen::Create},
    {UiAppId::Settings, "A:ic_app_home_setting.spng", &LangString_HOME_APP_SETTINGS, SettingsScreen::Create},
    #if !CONFIG_PRODUCT_GLOBAL
    {UiAppId::WorkBuddy, "A:ic_app_home_workbuddy.spng", &kWorkBuddyName, WorkBuddyScreen::Create},
    #endif
    {UiAppId::Store, "A:ic_app_home_cloud.spng", &LangString_STORE_TITLE, AppStoreScreen::Create},
    {UiAppId::Files, "A:ic_app_home_files.spng", &LangString_HOME_APP_FILES, FilesScreen::Create},
    #if BOARD_HAS_CELLULAR_VOICE && !CONFIG_PRODUCT_GLOBAL
    {UiAppId::Phone, "A:ic_app_home_phone.spng", &LangString_HOME_APP_PHONE, PhoneScreen::Create},
    {UiAppId::Sms, "A:ic_app_home_sms.spng", &LangString_HOME_APP_SMS, PhoneScreen::CreateSms},
    #endif
};
#endif
static bool s_cellular_hardware = false; // 首次建屏传入的硬件能力，运行期不变
static lv_obj_t* s_pending_origin = nullptr; // 请求来源，仅用于比较，不解引用
static UiAppId s_pending_app = UiAppId::None; // 等待待机硬件及唤醒首帧完成的应用请求

static const UiApplicationEntry* FindApplication(UiAppId id) {
    if ((id == UiAppId::Phone || id == UiAppId::Sms) && !s_cellular_hardware) {
        return nullptr;
    }
    for (const auto& entry : kApplications) {
        if (entry.id == id) {
            return &entry;
        }
    }
    return nullptr;
}

static void OpenNetworkSettings() {
    if (ScreenIsHome() && Board::GetInstance().GetNetworkStatus().kind == NetworkKind::Wifi &&
        !Board::GetInstance().IsNetworkReady()) {
        ScreenNavigateTo(NetworkScreen::Create);
    }
}

UiAppInfo UiGetAppInfo(UiAppId id) {
    const auto* entry = FindApplication(id);
    if (entry == nullptr) {
        return {};
    }
#if METALIO_MINIMAL_UI
    const char* name = *entry->name;
#else
    const char* name = id == UiAppId::Assistant ? AssistantScreen::DisplayName(true) : *entry->name;
#endif
    return {entry->icon_path, name};
}

bool UiOpenApp(UiAppId id) {
#if METALIO_MINIMAL_UI
    if (!HomeMinimal_AppAllowed(static_cast<int>(id))) {
        ESP_LOGI(TAG, "operation=open_app result=removed_in_minimal_ui id=%u", static_cast<unsigned>(id));
        return false;
    }
#endif
    const auto* entry = FindApplication(id);
    if (entry == nullptr) {
        ESP_LOGW(TAG, "operation=open_app result=unknown id=%u", static_cast<unsigned>(id));
        return false;
    }
    if (StandbyPresentation::IsActive() || StandbyPresentation::IsResuming()) {
        s_pending_app = id;
        s_pending_origin = lv_screen_active();
        if (StandbyPresentation::IsActive()) {
            StandbyPresentation::RequestWake();
        }
        return true;
    }
    s_pending_app = UiAppId::None;
    if (UiInputNavigationBlocked()) {
        return false;
    }
    ScreenNavigateTo(entry->create);
    return true;
}

static void PollApplicationNavigation() {
    if (s_pending_app != UiAppId::None) {
        if (s_pending_origin != lv_screen_active()) {
            s_pending_app = UiAppId::None;
        } else if (!StandbyPresentation::IsActive() && !StandbyPresentation::IsResuming()) {
            UiOpenApp(s_pending_app);
        }
    }
}

// Monoleaf: shown at once when the device starts into the last book. The power-off picture used to stay until the book was
// laid out, a few seconds in which nothing told that the device was on.
static lv_obj_t* CreateOpeningPage() {
    auto* screen = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(screen, UiColorBackground(), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_clear_flag(screen, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_align(MlLabel(screen, kMlWordmark, MlText::Hero), LV_ALIGN_CENTER, 0, -MlD(18));
    lv_obj_align(MlLabel(screen, LangString_APP_OPENING_BOOK, MlText::Body), LV_ALIGN_CENTER, 0, MlD(18));
    return screen;
}

static lv_obj_t* CreateStartupPage(bool touch_ready, bool defer_restore, bool cellular_hardware,
                                   DisplayUiScreenFactory& pending) {
    s_cellular_hardware = cellular_hardware;
    pending = nullptr;
    if (!touch_ready) {
        return TouchMissingScreen::Create();
    }
#if !METALIO_MINIMAL_UI
    if (AgingTestLoadBootState()) {
        if (defer_restore) {
            pending = SettingsTestAgingScreen::CreateBootResume;
            return lv_obj_create(nullptr);
        }
        return SettingsTestAgingScreen::CreateBootResume();
    }
#endif
    if (defer_restore && BookScreen::LoadBootResume()) {
        pending = BookScreen::CreateBootResume;
        return CreateOpeningPage();
    }
    if (LangNeverChosen()) {
        return MonoleafCreateFirstLanguage();  // goes on to the next page by itself
    }
    if (MonoleafFirstHomeDue()) {
        return MonoleafCreateFirstHome();
    }
    lv_obj_t* home = HomeScreen::Create();
    // Monoleaf: the first picture is the whole page. Without its cover a second refresh would bring it.
    const int64_t from = esp_timer_get_time();
    const bool cover = HomeMinimal_TakeFirstCover(kFirstCoverMs);
    ESP_LOGI(TAG, "first home cover=%d waited=%dms", cover, static_cast<int>((esp_timer_get_time() - from) / 1000));
    return home;
}

static bool IsPageWaveVisible() {
#if METALIO_MINIMAL_UI
    return false;  // no voice apps in Monoleaf
#else
    return ConversationPresentation::IsPttWaveVisible() || WorkBuddyScreen::IsPttWaveVisible();
#endif
}

static void PrepareApplicationNavigation() {
#if !METALIO_MINIMAL_UI
    AppStoreScreen::PrepareNavigation();
#endif
    ReleaseReaderForSystemHome();
}

#if BOARD_HAS_CELLULAR_VOICE && !CONFIG_PRODUCT_GLOBAL
// 在通话工作任务中调用：重置无操作计时并投递到 UI 线程打开电话页，电话页自行切到来电视图
static void OnIncomingCall() {
    PowerPolicy::GetInstance().NotifyUserActivity();
    const uint32_t call_id = PhoneCallGetSnapshot().call_id;
    if (!ScreenLvAsyncUrgent([](void* context) {
            const auto call = PhoneCallGetSnapshot();
            if (call.call_id != static_cast<uint32_t>(reinterpret_cast<uintptr_t>(context)) ||
                !call.incoming || call.phase != PhoneCallPhase::Incoming) {
                return;
            }
            if (!PhoneScreen::IsActive() && !UiOpenApp(UiAppId::Phone)) {
                ESP_LOGW(TAG, "operation=incoming_call stage=open_app result=blocked");
            }
        }, reinterpret_cast<void*>(static_cast<uintptr_t>(call_id)))) {
        ESP_LOGW(TAG, "operation=incoming_call stage=schedule result=unavailable");
    }
}
#endif

// Monoleaf Drop: show "Received: ..." on the reader once a book has been saved.
static portMUX_TYPE s_drop_notice_mux = portMUX_INITIALIZER_UNLOCKED;
static char s_drop_notice_text[96] = {};

static void ShowDropNotice(void*) {
    char text[sizeof(s_drop_notice_text)];
    portENTER_CRITICAL(&s_drop_notice_mux);
    std::memcpy(text, s_drop_notice_text, sizeof(text));
    portEXIT_CRITICAL(&s_drop_notice_mux);
    ScreenShowToast(text);
}

static void QueueDropNotice(const char* text) {
    char copy[sizeof(s_drop_notice_text)] = {};
    std::strncpy(copy, text != nullptr ? text : "", sizeof(copy) - 1);
    portENTER_CRITICAL(&s_drop_notice_mux);
    std::memcpy(s_drop_notice_text, copy, sizeof(copy));
    portEXIT_CRITICAL(&s_drop_notice_mux);
    if (!ScreenLvAsync(ShowDropNotice, nullptr, true)) {
        ESP_LOGW("ApplicationUi", "drop notice skipped: UI queue full");
    }
}

void UiInitializeApplications() {
    ApTransferSetReceivedHook(QueueDropNotice);
    ScreenSetReaderFontGesture(BookScreen::FontEdgeGesture);
    DisplayUiConfigure({CreateStartupPage, BookScreen::PreparePowerOff, IsPageWaveVisible});
    ScreenConfigureNavigation({HomeScreen::Create, PrepareApplicationNavigation, StandbyPresentation::IsActive,
                               OpenNetworkSettings, PollApplicationNavigation});
#if BOARD_HAS_CELLULAR_VOICE && !CONFIG_PRODUCT_GLOBAL
    PhoneCallSetIncomingListener(OnIncomingCall);
    SmsSetIncomingUiNotify([](const char* number, const char* text) { SmsIncomingNotifyShow(number, text); });
#endif
}


void UiLoadApplicationPreferences() {
    // 板级挂载与 JSON 导入已完成；须在显示和触摸线程创建前预读 Flash。
    HomeScreen::LoadCardStyle();
    UiFontRestore();
    BookReaderPrefsEnsureLoaded();
    UiDecorativeArtHidden();  // read here once: the power-off task draws the sleep screen and cannot read flash
    BookTapZonesEnsureLoaded();
    HapticIsEnabled();
    Wallpaper_HydrateFromNvsNow();
    BookHomeSnapshotHydrateFromNvs();
    if (!BookScreen::BootResumeWaiting()) {  // else the book comes first; Home gets its cover after that
        HomeMinimal_PrepareFirstCover();
    }
    BlePageTurnerInit(PagerKey_Receive);
}

void UiRollbackPowerOff() {
    if (StandbyPresentation::IsActive()) {
        StandbyPresentation::FinishWake();
    }
    if (auto* display = LVAdapterDisplay::Instance()) {
        display->CancelPowerOff();
    }
    ScreenLoadReplace(HomeScreen::Create());
}

void UiPrepareStandbyOverlay() {
    UiPageLifecycle::NotifyPower(UiPagePowerEvent::PrepareOverlay);
    if (auto* display = LVAdapterDisplay::Instance()) {
        display->PrepareWallpaperOverlay();
    }
}

void UiShowCoveredPage(int64_t key_us) {
    EpdShowWakeFrame(key_us);
}

void UiPauseStandbyApplications() {
    UiPageLifecycle::NotifyPower(UiPagePowerEvent::PauseApplications);
}

void UiPauseStandbyViews() {
    UiPageLifecycle::NotifyPower(UiPagePowerEvent::PauseViews);
    if (auto* display = LVAdapterDisplay::Instance()) {
        display->PauseStandbyBackgroundWork();
    }
}

void UiResumeStandbyCalibration() {
    UiPageLifecycle::NotifyPower(UiPagePowerEvent::ResumeCalibration);
}

void UiResumeStandbyApplications() {
    UiPageLifecycle::NotifyPower(UiPagePowerEvent::ResumeApplications);
}

void UiResumeStandbyViews() {
    UiPageLifecycle::NotifyPower(UiPagePowerEvent::ResumeViews);
    if (auto* display = LVAdapterDisplay::Instance()) {
        display->ResumeStandbyBackgroundWork();
    }
}

void UiPauseWallpaperDecode(bool paused) {
    UiPageLifecycle::NotifyPower(paused ? UiPagePowerEvent::PauseImages : UiPagePowerEvent::ResumeImages);
}

void UiFinishStandbyResume() {
    MlCardBackAfterSleep();
    UiPageLifecycle::NotifyPower(UiPagePowerEvent::FinishResume);
}

void UiStopTransferForStandby() {
    UiPageLifecycle::NotifyPower(UiPagePowerEvent::StopTransfers);
}

void UiReportSdCard(bool ready) {
    if (!ready) {
        ScreenLvAsync([](void*) {
            if (const char* problem = StorageCardProblemText()) {
                ScreenShowToast(problem);
            }
        });
        return;
    }
    ScreenLvAsync([](void*) {
        ScreenShowToast(LangString_APP_SD_READY);
        if (ScreenIsHome()) {
            ScreenGoHome();
        }
    });
}
