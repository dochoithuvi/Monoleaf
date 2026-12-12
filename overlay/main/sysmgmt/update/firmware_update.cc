#include <cstring>
#include <string>
#include <vector>
#include <esp_log.h>
#include <esp_https_ota.h>
#include <esp_crt_bundle.h>
#include <esp_app_desc.h>
#include <cJSON.h>
#include "firmware_update.h"
#include "assets/lang_config.h"
#include "assets/lang_screen.h"
#include "boards/common/board/board.h"
#include "boards/common/storage/SdCardManager.hpp"
#include "sysmgmt/system_state.h"
#include "sysmgmt/tasks/task_executor.h"
#include "sysmgmt/update/update_presentation.h"
#include "sysmgmt/power/standby_presentation.h"
#include "sysmgmt/system_control.h"
#include "ui/common/drawing/display.h"

static constexpr const char* TAG = "MonoleafOTA";

static constexpr const char* GITHUB_API_URL = "https://api.github.com/repos/dochoithuvi/Monoleaf/releases/latest";
static constexpr const char* GITHUB_REPO = "dochoithuvi/Monoleaf";

struct FirmwareUpdate {
    static FirmwareUpdate& GetInstance() {
        static FirmwareUpdate instance;
        return instance;
    }

    void Initialize(bool (*prepare_update)(), void (*resume_conversation)()) {
        prepare_update_ = prepare_update;
        resume_conversation_ = resume_conversation;
    }

    bool CheckForUpdate(std::function<void(bool, const char*, const char*)> callback) {
        if (busy_.load()) {
            return false;
        }
        if (!Board::GetInstance().IsNetworkReady()) {
            ESP_LOGW(TAG, "Network not ready for OTA check");
            return false;
        }

        busy_.store(true);
        return TaskExecutor::Schedule([this, callback]() {
            CheckUpdateTask(callback);
            busy_.store(false);
        }, TaskDomain::Network);
    }

    void CheckUpdateTask(std::function<void(bool, const char*, const char*)> callback) {
        PowerNeedHold network(PowerNeed::OtaDownload);
        
        esp_http_client_config_t config = {
            .url = GITHUB_API_URL,
            .crt_bundle_attach = esp_crt_bundle_attach,
            .timeout_ms = 10000,
            .user_agent = "Monoleaf/1.0",
        };

        esp_http_client_handle_t client = esp_http_client_init(&config);
        if (!client) {
            ESP_LOGE(TAG, "Failed to init HTTP client");
            callback(false, nullptr, nullptr);
            return;
        }

        std::string response;
        esp_http_client_set_header(client, "Accept", "application/vnd.github.v3+json");
        
        esp_err_t err = esp_http_client_open(client, 0);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Failed to open HTTP connection: %s", esp_err_to_name(err));
            esp_http_client_cleanup(client);
            callback(false, nullptr, nullptr);
            return;
        }

        int content_length = esp_http_client_fetch_headers(client);
        char buffer[1024];
        while (true) {
            int len = esp_http_client_read(client, buffer, sizeof(buffer) - 1);
            if (len <= 0) break;
            buffer[len] = '\0';
            response.append(buffer);
        }
        esp_http_client_close(client);
        esp_http_client_cleanup(client);

        const char* current_version = esp_app_get_description()->version;
        const char* new_version = nullptr;
        const char* download_url = nullptr;

        cJSON* json = cJSON_Parse(response.c_str());
        if (json) {
            cJSON* tag_name = cJSON_GetObjectItem(json, "tag_name");
            if (tag_name && cJSON_IsString(tag_name)) {
                new_version = tag_name->valuestring;
            }

            cJSON* assets = cJSON_GetObjectItem(json, "assets");
            if (assets && cJSON_IsArray(assets)) {
                int asset_count = cJSON_GetArraySize(assets);
                for (int i = 0; i < asset_count; i++) {
                    cJSON* asset = cJSON_GetArrayItem(assets, i);
                    cJSON* name = cJSON_GetObjectItem(asset, "name");
                    cJSON* url = cJSON_GetObjectItem(asset, "browser_download_url");
                    if (name && url && cJSON_IsString(name) && cJSON_IsString(url)) {
                        if (strstr(name->valuestring, "monoleaf-full-") && strstr(name->valuestring, ".bin")) {
                            download_url = url->valuestring;
                            break;
                        }
                    }
                }
            }
            cJSON_Delete(json);
        }

        bool has_update = false;
        if (new_version && download_url && IsNewerVersion(current_version, new_version)) {
            has_update = true;
        }

        if (callback) {
            ScreenLvAsync([=](void*) {
                callback(has_update, new_version ? new_version : "", download_url ? download_url : "");
            });
        }
    }

    bool StartUpdate(const char* url, const char* current_version, const char* new_version) {
        if (busy_.load() || !url || !prepare_update_) {
            return false;
        }

        busy_.store(true);
        return TaskExecutor::Schedule([this, url, current_version, new_version]() {
            PerformUpdate(url, current_version, new_version);
        }, TaskDomain::Network);
    }

    void PerformUpdate(const char* url, const char* current_version, const char* new_version) {
        struct Completion {
            FirmwareUpdate& owner;
            ~Completion() { owner.FinishUpgrade(); }
        } completion{*this};

        PowerNeedHold download(PowerNeed::OtaDownload);
        if (!PrepareExecution()) {
            return;
        }

        InputSamplingPause touch_pause;
        if (!OtaUpgradeScreen::Show(current_version, new_version)) {
            ESP_LOGW(TAG, "OTA upgrade UI show incomplete; continuing with keys locked");
        }
        OtaUpgradeScreen::SetProgress(0);

        UiShowSystemAlert(LangString_OTA_UPGRADE, LangString_UPGRADING, "download");
        vTaskDelay(pdMS_TO_TICKS(800));

        AudioRuntime::GetInstance().StopIfRunning();
        vTaskDelay(pdMS_TO_TICKS(500));

        if (!Board::GetInstance().EnsureNetworkReady()) {
            ESP_LOGE(TAG, "Firmware upgrade aborted: network not ready");
            OtaUpgradeScreen::Dismiss();
            UiShowSystemAlert(LangString_ERROR, LangString_UPGRADE_FAILED, "circle_xmark");
            vTaskDelay(pdMS_TO_TICKS(3000));
            return;
        }

        esp_http_client_config_t config = {
            .url = url,
            .crt_bundle_attach = esp_crt_bundle_attach,
            .timeout_ms = 30000,
            .buffer_size = 8192,
        };

        esp_https_ota_config_t ota_config = {
            .http_config = &config,
        };

        esp_https_ota_handle_t ota_handle = nullptr;
        esp_err_t err = esp_https_ota_begin(&ota_config, &ota_handle);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "esp_https_ota_begin failed: %s", esp_err_to_name(err));
            OtaUpgradeScreen::Dismiss();
            UiShowSystemAlert(LangString_ERROR, LangString_UPGRADE_FAILED, "circle_xmark");
            vTaskDelay(pdMS_TO_TICKS(3000));
            return;
        }

        esp_app_desc_t app_desc;
        err = esp_https_ota_get_img_desc(ota_handle, &app_desc);
        if (err == ESP_OK) {
            ESP_LOGI(TAG, "New firmware version: %s", app_desc.version);
        }

        while (true) {
            err = esp_https_ota_perform(ota_handle);
            if (err != ESP_ERR_HTTPS_OTA_IN_PROGRESS) {
                break;
            }
            int progress = esp_https_ota_get_image_len_read(ota_handle) * 100 / 
                          std::max(1, esp_https_ota_get_image_size(ota_handle));
            OtaUpgradeScreen::SetProgress(progress);
        }

        if (err != ESP_OK) {
            ESP_LOGE(TAG, "esp_https_ota_perform failed: %s", esp_err_to_name(err));
            esp_https_ota_finish(ota_handle);
            OtaUpgradeScreen::Dismiss();
            UiShowSystemAlert(LangString_ERROR, LangString_UPGRADE_FAILED, "circle_xmark");
            vTaskDelay(pdMS_TO_TICKS(3000));
            return;
        }

        err = esp_https_ota_finish(ota_handle);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "esp_https_ota_finish failed: %s", esp_err_to_name(err));
            OtaUpgradeScreen::Dismiss();
            UiShowSystemAlert(LangString_ERROR, LangString_UPGRADE_FAILED, "circle_xmark");
            vTaskDelay(pdMS_TO_TICKS(3000));
            return;
        }

        ESP_LOGI(TAG, "Firmware upgrade successful, rebooting...");
        OtaUpgradeScreen::SetProgress(100);
        OtaUpgradeScreen::SetHint(LangString_OTA_SUCCESS_REBOOT);
        vTaskDelay(pdMS_TO_TICKS(1200));

        restore_conversation_ = false;
        SystemRequestReboot();
    }

    void FinishUpgrade() {
        if (SystemState::GetInstance().Phase() == SystemPhase::Updating) {
            SystemState::GetInstance().EndUpdate();
        }
        const bool resume = restore_conversation_;
        restore_conversation_ = false;
        busy_.store(false);
        if (resume && resume_conversation_) {
            resume_conversation_();
        }
    }

    bool TrySdCard() {
        if (!SdCardManager::GetInstance().IsMounted()) {
            return false;
        }

        struct stat st{};
        if (stat(SD_PATH_OTA_FIRMWARE, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0) {
            return false;
        }

        ESP_LOGI(TAG, "SD firmware found: %s (%ld bytes)", SD_PATH_OTA_FIRMWARE, static_cast<long>(st.st_size));

        if (prepare_update_ == nullptr || !busy_.compare_exchange_strong(idle, true)) {
            return false;
        }

        struct Completion {
            FirmwareUpdate& owner;
            ~Completion() { owner.FinishUpgrade(); }
        } completion{*this};

        const esp_app_desc_t* app_desc = esp_app_get_description();
        const std::string current_version = (app_desc != nullptr && app_desc->version[0] != '\0') ? app_desc->version : "\u2014";

        const auto choice = OtaConfirmDialog::ShowBlocking(current_version.c_str(), "", OtaConfirmDialog::Mode::Sd);
        if (choice != OtaConfirmDialog::Choice::Upgrade) {
            ESP_LOGI(TAG, "SD firmware upgrade cancelled; keep %s for next boot", SD_PATH_OTA_FIRMWARE);
            return false;
        }

        PowerNeedHold download(PowerNeed::OtaDownload);
        if (!PrepareExecution()) {
            return false;
        }

        InputSamplingPause touch_pause;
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
            SD_PATH_OTA_FIRMWARE, [](int progress, size_t) { OtaUpgradeScreen::SetProgress(progress); });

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

        ESP_LOGI(TAG, "SD firmware upgrade successful, rebooting...");
        OtaUpgradeScreen::SetProgress(100);
        OtaUpgradeScreen::SetHint(LangString_OTA_SUCCESS_REBOOT);
        vTaskDelay(pdMS_TO_TICKS(1200));
        remove_sd_fw();
        restore_conversation_ = false;
        SystemRequestReboot();
        return true;
    }

    void PrepareBoot() {
        FirmwareImage::MarkCurrentVersionValid();
    }

private:
    FirmwareUpdate() = default;
    bool busy_{false};
    bool idle{false};
    bool restore_conversation_{false};
    bool (*prepare_update_)() = nullptr;
    void (*resume_conversation_)() = nullptr;

    static bool IsNewerVersion(const char* current, const char* next) {
        if (!current || !next) return false;
        size_t cp = 0, np = 0;
        while (cp < strlen(current) && np < strlen(next)) {
            unsigned cv = 0, nv = 0;
            while (cp < strlen(current) && current[cp] >= '0' && current[cp] <= '9') {
                cv = cv * 10 + (current[cp++] - '0');
            }
            while (np < strlen(next) && next[np] >= '0' && next[np] <= '9') {
                nv = nv * 10 + (next[np++] - '0');
            }
            if (cv != nv) return nv > cv;
            if (cp < strlen(current) && current[cp] == '.') cp++;
            if (np < strlen(next) && next[np] == '.') np++;
        }
        return np < strlen(next);
    }

    bool PrepareExecution() {
        restore_conversation_ = prepare_update_();
        auto& audio = AudioRuntime::GetInstance();
        audio.StopIfRunning();
        const auto deadline = esp_timer_get_time() + 30000000;
        while (audio.HasWork()) {
            if (esp_timer_get_time() >= deadline) {
                ESP_LOGW(TAG, "prepare_upgrade: audio busy timeout");
                return false;
            }
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        if (!SystemState::GetInstance().BeginUpdate()) {
            ESP_LOGW(TAG, "prepare_upgrade: lifecycle changed");
            return false;
        }
        return true;
    }
};

bool FirmwareUpdate::RequestManual(const std::string& url) {
    return GetInstance().StartUpdate(url.c_str(), esp_app_get_description()->version, "Manual");
}

void FirmwareUpdate::Initialize(bool (*prepare_update)(), void (*resume_conversation)()) {
    GetInstance().Initialize(prepare_update, resume_conversation);
}

bool FirmwareUpdate::CheckVersion() {
    return false; // Not used in Monoleaf
}

bool FirmwareUpdate::RequestVersionCheck(std::function<bool()> still_needed, std::function<void(FirmwareCheckResult)> completed) {
    return false; // Not used in Monoleaf
}