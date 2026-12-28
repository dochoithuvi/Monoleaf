#include "infra/monoleaf_config.h"
#include <new>
#include <esp_log.h>
#include <esp_app_desc.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <ssid_manager.h>
#include "infra/tasks/task_create.h"
#include "ui/common/widgets/weather_view.h"
#include "ui/application_ui.h"
#include "application.h"
#include "assets/lang_config.h"
#include "assets/lang_screen.h"
#include "boards/common/board/board.h"
#include "sysmgmt/storage/user_config.h"
#include "boards/common/storage/SdCardManager.hpp"
#include "boards/common/storage/sd_log_writer.h"
#include "business/checklist/checklist_service.h"
#include "business/diagnostics/aging_test.h"
#include "business/conversation/activation_polling.h"
#include "business/conversation/assistant_chat_store.h"
#include "business/conversation/chat_cloud.h"
#include "business/conversation/conversation_controller.h"
#include "business/mcp_tool/mcp_tools.h"
#include "business/sms/sms_modem.h"
#include "business/telephony/phone_call.h"
#include "config.h"
#include "sdkconfig.h"
#include "business/weather/weather_cache.h"
#include "business/yunxin_binding/yunxin_binding.h"
#include "sysmgmt/audio/audio_runtime.h"
#include "infra/diagnostics/firmware_memory.h"
#include "infra/network/endpoints/api_endpoints.h"
#include "infra/platform/system_info.h"
#include "infra/network/time/ntp_server.h"
#include "sysmgmt/time/network_time.h"
#include "sysmgmt/system_control.h"
#include "sysmgmt/system_state.h"
#include "sysmgmt/tasks/task_executor.h"
#include "sysmgmt/update/bt_chip_update.h"
#include "sysmgmt/update/firmware_update.h"
#include "ui/common/drawing/a2ui/a2ui_img_cache.h"
#include "ui/common/drawing/display.h"
#include "ui/common/drawing/font/fontpack_lvgl.h"
#include "ui/common/drawing/font/ui_fonts.h"
#include "business/reader/book_reader_prefs.h"
#include "business/reader/book_tap_zones.h"
#include "ui/common/widgets/screen_common.h"
#include "boards/common/storage/sd_access.h"
#include "sysmgmt/power/standby_presentation.h"
#include "ui/common/runtime/lvgl/ui_dispatch.h"
#include "sysmgmt/system_notice.h"

static constexpr const char* TAG = "Application";
static constexpr EventBits_t kClock = 1;
static constexpr EventBits_t kConversation = 2;

bool Application::InitializeRuntime() {
    event_group_ = xEventGroupCreate();
    if (event_group_ == nullptr) {
        ESP_LOGE(TAG, "operation=start stage=event_group result=no_memory");
        return false;
    }
    const esp_timer_create_args_t args = {
        .callback =
            [](void* context) {
                auto* app = static_cast<Application*>(context);
                xEventGroupSetBits(app->event_group_, kClock);
            },
        .arg = this,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "system_tick",
        .skip_unhandled_events = true,
    };
    const auto result = esp_timer_create(&args, &clock_timer_handle_);
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "operation=start stage=clock_create code=%d", static_cast<int>(result));
        vEventGroupDelete(event_group_);
        event_group_ = nullptr;
        return false;
    }
#if METALIO_MINIMAL_UI  // Monoleaf: no assistant session to close before a restart or an update
    SystemControlInitialize([] {});
    FirmwareUpdate::GetInstance().Initialize([] { return false; }, [] {});
#else
    if (!ConversationController::GetInstance().Initialize([] {
            auto& app = Application::GetInstance();
            if (app.event_group_) {
                xEventGroupSetBits(app.event_group_, kConversation);
            }
        })) {
        esp_timer_delete(clock_timer_handle_);
        clock_timer_handle_ = nullptr;
        vEventGroupDelete(event_group_);
        event_group_ = nullptr;
        return false;
    }
    SystemControlInitialize([] { ConversationController::GetInstance().CloseForSystem(); });
    FirmwareUpdate::GetInstance().Initialize([] { return ConversationController::GetInstance().CloseForSystem(); },
                                             [] { ConversationController::GetInstance().StartSession(); });
#endif
    return true;
}

bool Application::StartDispatcher() {
    if (FirmwareCreateTask([](void* context) { static_cast<Application*>(context)->MainEventLoop(); }, "main_event_loop", 3072,
                    this, 3, &dispatcher_, tskNO_AFFINITY, 0) != pdPASS) {
        ESP_LOGE(TAG, "operation=start stage=dispatcher result=no_memory");
        return false;
    }
    const auto result = esp_timer_start_periodic(clock_timer_handle_, 1000000);
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "operation=start stage=clock_start code=%d", static_cast<int>(result));
        vTaskDelete(dispatcher_);
        dispatcher_ = nullptr;
        return false;
    }
    return true;
}

void Application::FinishStartup(bool completed) {
    SystemState::GetInstance().SetStartupBusy(false);
    if (!completed) {
        SystemState::GetInstance().FailStartup();
    }
}

void Application::MainEventLoop() {
    for (;;) {
        const auto bits = xEventGroupWaitBits(event_group_, kClock | kConversation, pdTRUE, pdFALSE, portMAX_DELAY);
#if !METALIO_MINIMAL_UI
        ConversationController::GetInstance().Poll();
#endif
        if (bits & kClock) {
            DispatchClockTick();
        }
#if !METALIO_MINIMAL_UI
        AudioRuntime::GetInstance().RetryPendingReleases();
#endif
        SystemControlPoll();
    }
}

void Application::BootStandbyCheckpoint() {
    SystemState::GetInstance().SetStartupBusy(true);
    if (StandbyPresentation::IsActive() || SystemState::GetInstance().Phase() == SystemPhase::Updating ||
        SystemState::GetInstance().Phase() == SystemPhase::Restarting) {
        SystemState::GetInstance().SetStartupBusy(false);
        ESP_LOGI(TAG, "boot paused for standby (SD/network initialization deferred)");
        while (StandbyPresentation::IsActive() || SystemState::GetInstance().Phase() == SystemPhase::Updating ||
               SystemState::GetInstance().Phase() == SystemPhase::Restarting) {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        SystemState::GetInstance().SetStartupBusy(true);
    }
}

bool Application::Start() try {
    SdLogWriter_BeginCapture();
    UiInitializeApplications();
    bool expected = false;
    if (!started_.compare_exchange_strong(expected, true)) {
        ESP_LOGE(TAG, "operation=start result=already_started");
        return false;
    }
    struct StartupGuard {
        Application& owner;
        bool completed = false;
        ~StartupGuard() {
            owner.FinishStartup(completed);
        }
    } startup{*this};
    if (!InitializeRuntime()) {
        return false;
    }
    BootStandbyCheckpoint();
    BoardConfigurePreferences([] {
        UserConfigInitialize();
#if !METALIO_MINIMAL_UI
        ChatCloudInitializeFromNvs();
#endif
        LangInitFromNvs();
        NtpServer::GetInstance().Initialize();
        UiLoadApplicationPreferences();
    });
    auto& board = Board::GetInstance();
    // SD 运行日志使用公共存储路径，默认开启。
    // 挂载且开启时，Flash coredump 导出成功后擦除原槽。
    SdLogWriter_Start();
    // The 470 SD logger exports crashes on its existing internal-stack worker.

    SystemState::GetInstance().PublishDevice(kDeviceStateStarting);
#if !METALIO_MINIMAL_UI  // Monoleaf: nothing uses a camera, so do not spend start time looking for one
    // 在本地启动阶段检测摄像头，不依赖联网或云端初始化。
    board.GetCamera();
#endif

    /* Setup the display */
    auto display = board.GetDisplay();
    if (display == nullptr) {
        ESP_LOGE(TAG, "operation=start stage=display result=unavailable");
        return false;
    }

    // 在内部 DRAM 栈初始化字库映射并预热系统界面字体角色。
    fontpack_lv_ensure_ready();
    UiFont();

    // A2UI 图片会话缓存使用公共 SD 布局并在启动时清空；无卡时仅支持 HTTP。
#if !METALIO_MINIMAL_UI
    {
        esp_err_t cache_err = a2ui_img_cache_init();
        if (cache_err != ESP_OK) {
            ESP_LOGW(TAG, "a2ui_img_cache_init: %s (HTTP-only images)", esp_err_to_name(cache_err));
        }
    }

    // 会话 JSON 使用公共 SD 布局并在启动时清空；无卡时不保存历史。
    {
        esp_err_t chat_err = assistant_chat_store_init();
        if (chat_err != ESP_OK) {
            ESP_LOGW(TAG, "assistant_chat_store_init: %s (RAM-only chat)", esp_err_to_name(chat_err));
        }
    }
#endif

    // Print board name/version info
    display->SetChatMessage("system", SystemInfo::GetUserAgent().c_str());

    if (!StartDispatcher()) {
        display->SetStatus(LangString_ERROR);
        return false;
    }
    FirmwareUpdate::GetInstance().PrepareBoot();
    BootStandbyCheckpoint();
    FirmwareUpdate::GetInstance().TrySdCard();
    BootStandbyCheckpoint();

#if BOARD_HAS_CELLULAR_VOICE && !CONFIG_PRODUCT_GLOBAL
    // 须在模组启动前注册，首次联网即可接收来电
    PhoneCallInit();
    SmsModemInit();
#endif
    /* 有已存 WiFi：等保网时长；失败不 SoftAP。无 SSID 跳过联网，到设置→网络机上配网 */
    board.StartNetwork();
    BootStandbyCheckpoint();

    // Update the status bar immediately to show the network state
    display->UpdateStatusBar(true);

    BootStandbyCheckpoint();

#if METALIO_MINIMAL_UI
    // Monoleaf: hỏi GitHub Releases của Monoleaf (không phải máy chủ Cloud Zao), không kích hoạt AI.
    // Có bản mới thì hiện hộp thoại hỏi; lỗi mạng thì im lặng. Vẫn cập nhật được bằng thẻ nhớ hoặc USB.
    // No check and no dialog at boot: Home looks once a day while Wi-Fi is on and shows one line (FirmwareUpdate::PollNotice).
    TimeServiceSyncNetwork();
    BootStandbyCheckpoint();
#else
    auto& conversation = ConversationController::GetInstance();
    auto& firmware = FirmwareUpdate::GetInstance();
    firmware.CheckVersion();
    BootStandbyCheckpoint();
    if (firmware.VersionChecked()) {
        conversation.RefreshConfiguration();
        TimeServiceSyncNetwork();
    }
    BootStandbyCheckpoint();
#endif
#if !METALIO_MINIMAL_UI
    InitializeDeviceMcpTools(
        board,
        {SystemRequestReboot, [](const std::string& url) { return FirmwareUpdate::GetInstance().RequestManual(url); }},
        [](const std::string& payload) { ConversationController::GetInstance().SendMcpMessage(payload); });

    AudioRuntime::GetInstance().StopIfUnused();
#endif

    SystemState::GetInstance().PublishDevice(kDeviceStateIdle);
    UiRestoreIdleStatus();
    // Core readiness must not wait for optional weather/checklist HTTP requests.
    SystemState::GetInstance().MarkReady();
    ESP_LOGI(TAG, "Boot core ready; activation polling and PTT enabled");
    {
        // Monoleaf 1.5.8 trace: tie each runtime log to the exact image (needed to decode callback addresses).
        char elf[17]{};
        esp_app_get_elf_sha256(elf, sizeof(elf));
        ESP_LOGI(TAG, "Monoleaf build version=%s elf=%s", esp_app_get_description()->version, elf);
    }
    FirmwareMemoryCheckpoint("boot-complete");
#if !METALIO_MINIMAL_UI
    conversation.OnSystemReady();
    BtChipUpdate::RequestOnBoot();
#endif

    ESP_LOGI(TAG, "Boot background warmup begin");
    BootStandbyCheckpoint();
    // 天气：每天开机拉一次，写入 NVS；当天后续走缓存
#if !METALIO_MINIMAL_UI
    WeatherEnsureCached();
    WeatherView_Refresh();
    // 开机未连上：勿 EnsureNetworkReady 再空等（会硬占网续扫）
    // 配网 SoftAP / 4G 未真正上网时 IsNetworkReady=false，一律跳过联网任务
    if (board.IsNetworkReady() && !board.IsWifiConfigMode()) {
        if (ApiHasHost()) {
            ChecklistSyncCache();
        } else {
            ESP_LOGI(TAG, "skip boot checklist: cloud endpoints blank");
        }
    } else {
        ESP_LOGW(TAG, "skip boot checklist: network not ready");
    }
#endif

    ESP_LOGI(TAG, "Boot background warmup complete");
    startup.completed = true;
    return true;
} catch (const std::bad_alloc&) {
    ESP_LOGE(TAG, "operation=start result=no_memory");
    return false;
}

// Monoleaf: the card used to be mounted only during start-up, so one inserted or swapped later stayed unseen until a
// restart. While no card is mounted (or the mounted one stopped answering), look for one: every 10 seconds for the
// first minute, then once a minute, because each search powers the bus and costs a worker stack.
static void RetrySdCard() {
    static constexpr unsigned kEagerSearches = 6;
    static std::atomic<bool> queued{false};
    static std::atomic<unsigned> failures{0};
    static unsigned skipped = 0;
    const auto& card = SdCardManager::GetInstance();
    if (card.IsMounted() && !card.HasIoError()) {
        failures.store(0);
        return;
    }
    if (failures.load() >= kEagerSearches && ++skipped % 6 != 0) {
        return;
    }
    if (queued.exchange(true)) {
        return;
    }
    if (!TaskExecutor::Schedule(
            [] {
                struct Completion {
                    ~Completion() { queued.store(false); }  // also when the job runs out of memory
                } completion;
                static bool format_reported = false;
                if (SdCardManager::GetInstance().RetryMount()) {
                    failures.store(0);
                    format_reported = false;
                    UserConfigRetry();
                    UiReportSdCard(true);
                    return;
                }
                if (!SdCardManager::GetInstance().IsMounted()) {
                    failures.fetch_add(1);
                }
                const auto status = SdAccessStatus();
                if (!format_reported && status.stage == StorageStage::Mount && status.platform_error == ESP_FAIL) {
                    format_reported = true;
                    UiReportSdCard(false);
                }
            },
            TaskDomain::Storage)) {
        queued.store(false);
    }
}

void Application::DispatchClockTick() {
#if !METALIO_MINIMAL_UI
    AgingTestPoll();
#endif
    const int tick = clock_ticks_.fetch_add(1) + 1;
    if (!status_work_queued_.exchange(true)) {
        if (!ScreenLvAsync(
                [](void* context) {
                    auto* app = static_cast<Application*>(context);
                    static bool sd_error_notified = false;
                    if (!sd_error_notified && SdCardManager::GetInstance().HasIoError() && !StandbyPresentation::IsActive()) {
                        ScreenShowToast(LangString_STORAGE_IO_ERROR);
                        sd_error_notified = true;
                    }
                    if (auto* display = Board::GetInstance().GetDisplay()) {
                        display->UpdateStatusBar();
                    }
                    app->status_work_queued_.store(false, std::memory_order_release);
                },
                this, false)) {
            status_work_queued_.store(false);
        }
    }
    if (SystemState::GetInstance().IsReady() && tick % 10 == 0 && !StandbyPresentation::IsActive()) {
        RetrySdCard();
    }
    if (SystemState::GetInstance().IsReady() && tick % 30 == 0 && !StandbyPresentation::IsActive() &&
        !storage_retry_queued_.exchange(true)) {
        if (!TaskExecutor::Schedule(
                [this]() {
                    struct Completion {
                        std::atomic<bool>& queued;
                        ~Completion() {
                            queued.store(false, std::memory_order_release);
                        }
                    } completion{storage_retry_queued_};
                    SsidManager::GetInstance().RetryStorage();
                    UserConfigRetry();
                },
                TaskDomain::Storage)) {
            storage_retry_queued_.store(false);
        }
    }
    // 定期触发补校与失败重试，校时服务统一判断开关、网络及重试间隔。
    if (SystemState::GetInstance().IsReady() && tick % 10 == 0 && !StandbyPresentation::IsActive()) {
        TimeServiceSyncNetwork();
    }
#if !METALIO_MINIMAL_UI  // Monoleaf: no reading sync with the stock cloud and no activation of the assistant
    if (SystemState::GetInstance().Phase() == SystemPhase::Running &&
        !StandbyPresentation::IsActive()) {
        UiTryStartBootReadingSync();
    }
    auto& conversation = ConversationController::GetInstance();
    auto& firmware = FirmwareUpdate::GetInstance();
    auto& polling = ActivationPolling::GetInstance();

    const bool due = (YunxinBinding::Enabled() ? YunxinBinding::IsDue() : tick % 10 == 0) || polling.HasCheckRequest();
    if (SystemState::GetInstance().IsReady() && !conversation.IsConfigured() && due &&
        !StandbyPresentation::IsActive() &&
        !polling.IsPaused() && !firmware.IsBusy() && !activation_work_queued_.exchange(true)) {
        if (!TaskExecutor::Schedule(
                [this] {
                    struct Completion {
                        std::atomic<bool>& queued;
                        ~Completion() {
                            queued.store(false, std::memory_order_release);
                        }
                    } completion{activation_work_queued_};
                    try {
                        auto& board = Board::GetInstance();
                        auto& polling = ActivationPolling::GetInstance();
                        auto& firmware = FirmwareUpdate::GetInstance();
                        if (StandbyPresentation::IsActive() || polling.IsPaused() || firmware.IsBusy() ||
                            !board.IsNetworkReady() || board.IsWifiConfigMode()) {
                            return;
                        }
                        polling.TakeCheckRequest();
                        if (!firmware.VersionChecked() && !firmware.CheckVersion()) {
                            polling.RequestCheck();
                            return;
                        }
                        if (!firmware.IsBusy() && !StandbyPresentation::IsActive() && !polling.IsPaused()) {
                            ConversationController::GetInstance().RefreshConfiguration();
                        }
                    } catch (const std::bad_alloc&) {
                        ESP_LOGE(TAG, "operation=cloud_refresh result=no_memory");
                    }
                },
                TaskDomain::Network)) {
            activation_work_queued_.store(false, std::memory_order_release);
        }
    }
#endif
}
