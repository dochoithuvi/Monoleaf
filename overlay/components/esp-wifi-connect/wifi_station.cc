#include "wifi_station.h"
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <mutex>
#include <memory>
#include <cstdlib>
#include <new>
#include <atomic>

#include <freertos/FreeRTOS.h>
#include <freertos/event_groups.h>
#include <esp_log.h>
#include <esp_wifi.h>
#include <nvs.h>
#include "nvs_flash.h"
#include <esp_netif.h>
#include <esp_system.h>
#include "config.h"
#include "ssid_manager.h"
#include "wifi_scan_lease.h"

#define TAG "WifiStation"
#define WIFI_EVENT_CONNECTED BIT0
#define MAX_RECONNECT_COUNT 5
// esp_timer 单位为微秒；扫不到已存 AP 时隔多久再扫（勿写成 10*1000=10ms）
constexpr uint64_t kScanRetryUs = 10ULL * 1000 * 1000;
// Monoleaf: a saved network that is out of range used to be scanned for every
// 10 s for as long as the station stayed up (the status bar showed "scanning"
// and redrew each time). Back off 10 -> 20 -> 40 s and stop after four misses;
// the next caller that waits for the network (WaitForConnected) or a station
// resume starts a fresh round.
constexpr int kScanGiveUpMisses = 4;
static std::atomic<int> s_scan_misses{0};
static std::atomic<bool> s_scan_gave_up{false};

static void ResetBackgroundScan() {
    s_scan_misses.store(0);
    s_scan_gave_up.store(false);
}

// Returns the delay before the next background scan, or 0 to stop scanning.
static uint64_t NextBackgroundScanUs() {
    const int misses = s_scan_misses.fetch_add(1) + 1;
    if (misses >= kScanGiveUpMisses) {
        s_scan_gave_up.store(true);
        ESP_LOGI("WifiStation", "background scan stopped after %d misses; resumes when a feature waits for Wi-Fi", misses);
        return 0;
    }
    const uint64_t delay = kScanRetryUs << (misses - 1);
    ESP_LOGI("WifiStation", "background scan miss=%d next_s=%u", misses, static_cast<unsigned>(delay / 1000000ULL));
    return delay;
}
// Boot Start and policy Pause run on different tasks. Never stop the driver
// halfway through netif/driver/event/timer initialization.
static std::recursive_mutex s_lifecycle_mu;

static void ApplyApSelection(wifi_config_t& config) {
    config.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    config.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    config.sta.bssid_set = false;
    memset(config.sta.bssid, 0, sizeof(config.sta.bssid));
    config.sta.channel = 0;
}

static esp_err_t ApplyWifiProfile() {
    const auto error=esp_wifi_set_ps(WIFI_PS_NONE);
    return error==ESP_OK ? esp_wifi_set_protocol(WIFI_IF_STA,WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N) : error;
}

static esp_err_t NetifInitOnce()
{
    esp_err_t err = esp_netif_init();
    return (err == ESP_ERR_INVALID_STATE) ? ESP_OK : err;
}

WifiStation& WifiStation::GetInstance() {
    static WifiStation instance;
    return instance;
}

WifiStation::WifiStation() {
    // Create the event group
    event_group_ = xEventGroupCreate();

    // 读取配置
    max_tx_power_ = 0;
    remember_bssid_ = 0;
    nvs_handle_t nvs;
    const esp_err_t err = nvs_open("wifi", NVS_READONLY, &nvs);
    if (err == ESP_OK) {
        nvs_get_i8(nvs, "max_tx_power", &max_tx_power_);
        nvs_get_u8(nvs, "remember_bssid", &remember_bssid_);
        int32_t enabled = 1;
        nvs_get_i32(nvs, "user_enabled", &enabled);
        user_enabled_.store(enabled != 0);
        nvs_close(nvs);
    } else if (err != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGE(TAG, "Failed to open NVS: %d", err);
    }
    if (BOARD_WIFI_MAX_TX_POWER > 0) {
        max_tx_power_ = BOARD_WIFI_MAX_TX_POWER;
    }
}

WifiStation::~WifiStation() {
    vEventGroupDelete(event_group_);
}

void WifiStation::AddAuth(const std::string &&ssid, const std::string &&password) {
    auto& ssid_manager = SsidManager::GetInstance();
    ssid_manager.AddSsid(ssid, password);
}

void WifiStation::Stop() {
    std::lock_guard<std::recursive_mutex> lock(s_lifecycle_mu);
    if (station_netif_ == nullptr) {
        return;
    }
    // Publish unavailable before stopping the radio. A caller may still have
    // observed the old bit, so queries must also handle driver errors below.
    xEventGroupClearBits(event_group_, WIFI_EVENT_CONNECTED);
    lp_paused_ = true;
    fast_reconnect_on_start_ = false;
    scanning_ = false;
    if (timer_handle_ != nullptr) {
        esp_timer_stop(timer_handle_);
        esp_timer_delete(timer_handle_);
        timer_handle_ = nullptr;
    }

    esp_wifi_scan_stop();
    
    // 取消注册事件处理程序
    if (instance_any_id_ != nullptr) {
        ESP_ERROR_CHECK(esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, instance_any_id_));
        instance_any_id_ = nullptr;
    }
    if (instance_got_ip_ != nullptr) {
        ESP_ERROR_CHECK(esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, instance_got_ip_));
        instance_got_ip_ = nullptr;
    }

    // Reset the WiFi stack
    const auto stopped=esp_wifi_stop();
    if (stopped!=ESP_ERR_WIFI_NOT_STARTED && stopped!=ESP_ERR_WIFI_NOT_INIT) ESP_ERROR_CHECK(stopped);
    const auto deinit=esp_wifi_deinit();
    if (deinit!=ESP_ERR_WIFI_NOT_INIT) ESP_ERROR_CHECK(deinit);

    if (station_netif_ != nullptr) {
        esp_netif_destroy_default_wifi(station_netif_);
        station_netif_ = nullptr;
    }

    // Clear event group bits to prevent WaitForConnected from returning prematurely on restart
    xEventGroupClearBits(event_group_, WIFI_EVENT_CONNECTED);
    lp_paused_ = false;
}

esp_err_t WifiStation::SetUserEnabled(bool enabled) {
    std::lock_guard<std::recursive_mutex> lock(s_lifecycle_mu);
    if (user_enabled_.load() == enabled) return ESP_OK;
    nvs_handle_t handle;
    esp_err_t saved = nvs_open("wifi", NVS_READWRITE, &handle);
    if (saved != ESP_OK) return saved;
    saved = nvs_set_i32(handle, "user_enabled", enabled ? 1 : 0);
    if (saved == ESP_OK) saved = nvs_commit(handle);
    nvs_close(handle);
    if (saved != ESP_OK) return saved;
    user_enabled_.store(enabled);
    if (enabled) {
        if (station_netif_ != nullptr) return ResumeFromLp();
        wifi_mode_t mode = WIFI_MODE_NULL;
        if (esp_wifi_get_mode(&mode) == ESP_OK) return esp_wifi_start();
        return Start();
    }
    if (timer_handle_ != nullptr) esp_timer_stop(timer_handle_);
    scanning_ = false;
    lp_paused_ = station_netif_ != nullptr;
    xEventGroupClearBits(event_group_, WIFI_EVENT_CONNECTED);
    esp_wifi_scan_stop();
    const esp_err_t err = esp_wifi_stop();
    return err == ESP_ERR_WIFI_NOT_INIT || err == ESP_ERR_WIFI_NOT_STARTED ? ESP_OK : err;
}

void WifiStation::PauseForLp() {
    std::lock_guard<std::recursive_mutex> lock(s_lifecycle_mu);
    if (lp_paused_) {
        return;
    }
    // 未持有 STA（如网络页已 Stop）时勿 stop 他人射频
    if (station_netif_ == nullptr) {
        return;
    }
    wifi_mode_t mode = WIFI_MODE_NULL;
    const bool driver_ready = esp_wifi_get_mode(&mode) == ESP_OK;
    // STA 的后台超时或省电请求不得停止正在运行的热点。
    if (driver_ready && (mode & WIFI_MODE_AP) != 0) return;
    lp_paused_ = true;
    if (timer_handle_ != nullptr) {
        esp_timer_stop(timer_handle_);
    }
    esp_wifi_scan_stop();
    scanning_ = false;
    xEventGroupClearBits(event_group_, WIFI_EVENT_CONNECTED);
    if (driver_ready) {
        esp_err_t err = esp_wifi_stop();
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "LP pause wifi stop: %s", esp_err_to_name(err));
        }
    }
    ESP_LOGI(TAG, "STA paused for LP (radio off, netif kept)");
}

esp_err_t WifiStation::ResumeFromLp() {
    std::lock_guard<std::recursive_mutex> lock(s_lifecycle_mu);
    if (!IsUserEnabled()) return ESP_ERR_INVALID_STATE;
    if (!lp_paused_) {
        return ESP_OK;
    }
    wifi_mode_t mode = WIFI_MODE_NULL;
    if (esp_wifi_get_mode(&mode) != ESP_OK) {
        ESP_LOGW(TAG, "LP resume skipped (wifi not init)");
        lp_paused_ = false;
        return ESP_ERR_INVALID_STATE;
    }
    // 传输热点是纯 AP，此时没有 STA 口，set_protocol 会 INVALID_ARG 并重启
    if ((mode & WIFI_MODE_STA) == 0) {
        ESP_LOGW(TAG, "LP resume skipped (no STA, mode=%d)", static_cast<int>(mode));
        return ESP_ERR_INVALID_STATE;
    }
    reconnect_count_ = 0;
    ResetBackgroundScan();
    // 须先清 pause：esp_wifi_start 可能同步抛 STA_START，否则扫网被丢掉
    lp_paused_ = false;
    fast_reconnect_on_start_ = !ssid_.empty();
    esp_err_t err = ApplyWifiProfile();
    if (err==ESP_OK) err=esp_wifi_start();
    if (err != ESP_OK) {
        lp_paused_ = true;
        fast_reconnect_on_start_ = false;
        ESP_LOGE(TAG, "LP resume wifi start: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "STA resumed from LP");
    return ESP_OK;
}

void WifiStation::OnScanBegin(std::function<void()> on_scan_begin) {
    on_scan_begin_ = on_scan_begin;
}

void WifiStation::OnConnect(std::function<void(const std::string& ssid)> on_connect) {
    on_connect_ = on_connect;
}

void WifiStation::OnConnected(std::function<void(const std::string& ssid)> on_connected) {
    on_connected_ = on_connected;
}

esp_err_t WifiStation::Start() {
    std::lock_guard<std::recursive_mutex> lock(s_lifecycle_mu);
    if (!IsUserEnabled()) return ESP_ERR_INVALID_STATE;
    if (station_netif_ != nullptr) {
        if (lp_paused_) {
            return ResumeFromLp();
        } else {
            ESP_LOGW(TAG, "Start skipped (already inited)");
        }
        return ESP_OK;
    }

    // Initialize the TCP/IP stack
    const auto netif_error=NetifInitOnce();
    if (netif_error!=ESP_OK) return netif_error;
    if (!event_group_) return ESP_ERR_NO_MEM;
    station_netif_ = esp_netif_create_default_wifi_sta();
    if (!station_netif_) return ESP_ERR_NO_MEM;

    // Initialize the WiFi stack in station mode
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    // Keep the IDF default TX/RX aggregation settings.
    cfg.nvs_enable = false;
    // Monoleaf: every connection wrote some sixty lines about modulation and block acknowledgement, a third of the log on the
    // card. What a report needs is said here: the address, each lost connection and its reason.
    esp_log_level_set("wifi", ESP_LOG_ERROR);
    const esp_err_t error = esp_wifi_init(&cfg);
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "operation=start stage=driver_init code=%d", static_cast<int>(error));
        esp_netif_destroy_default_wifi(station_netif_);
        station_netif_ = nullptr;
        return error;
    }

    auto fail=[this](esp_err_t code) {
        ESP_LOGE(TAG,"operation=start stage=configure code=%d",static_cast<int>(code));
        Stop();
        return code;
    };
    auto configured=esp_event_handler_instance_register(WIFI_EVENT,ESP_EVENT_ANY_ID,
        &WifiStation::WifiEventHandler,this,&instance_any_id_);
    if(configured!=ESP_OK) return fail(configured);
    configured=esp_event_handler_instance_register(IP_EVENT,IP_EVENT_STA_GOT_IP,
        &WifiStation::IpEventHandler,this,&instance_got_ip_);
    if(configured!=ESP_OK) return fail(configured);
    configured=esp_wifi_set_mode(WIFI_MODE_STA);
    if(configured!=ESP_OK) return fail(configured);
    configured=ApplyWifiProfile();
    if(configured!=ESP_OK) return fail(configured);

    // Setup the timer to scan WiFi
    esp_timer_create_args_t timer_args = {
        .callback = [](void* arg) {
            auto* self = static_cast<WifiStation*>(arg);
            if (!self->IsUserEnabled() || self->lp_paused_ || self->timer_handle_ == nullptr) {
                return;
            }
            self->scanning_ = true;
            esp_wifi_scan_start(nullptr, false);
            // Retries keep the same status; redrawing the status bar every
            // retry made the e-ink panel refresh while reading.
            if (self->on_scan_begin_ && s_scan_misses.load() == 0) {
                self->on_scan_begin_();
            }
        },
        .arg = this,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "WiFiScanTimer",
        .skip_unhandled_events = true
    };
    configured=esp_timer_create(&timer_args,&timer_handle_);
    if(configured!=ESP_OK) return fail(configured);
    ResetBackgroundScan();
    lp_paused_=false;
    configured=esp_wifi_start();
    if(configured!=ESP_OK) return fail(configured);
    return ESP_OK;
}

bool WifiStation::WaitForConnected(int timeout_ms) {
    if (!IsUserEnabled()) return false;
    // Someone needs the network now: start a new scan round if the background
    // retries had stopped.
    bool gave_up = true;
    if (!lp_paused_ && timer_handle_ != nullptr && !IsConnected() &&
        s_scan_gave_up.compare_exchange_strong(gave_up, false)) {
        s_scan_misses.store(0);
        ESP_LOGI(TAG, "background scan restarted for a network request");
        esp_timer_stop(timer_handle_);
        esp_timer_start_once(timer_handle_, 1000);
    }
    auto bits = xEventGroupWaitBits(event_group_, WIFI_EVENT_CONNECTED, pdFALSE, pdFALSE, timeout_ms / portTICK_PERIOD_MS);
    return IsUserEnabled() && !lp_paused_ && (bits & WIFI_EVENT_CONNECTED) != 0;
}

void WifiStation::HandleScanResult() {
    // A congested scan or heap pressure must not dereference a null buffer.
    const auto retry=[this](){
        connect_queue_.clear();
        esp_wifi_clear_ap_list();
        if(timer_handle_ && IsUserEnabled() && !lp_paused_){
            const uint64_t next=NextBackgroundScanUs();
            if(next) esp_timer_start_once(timer_handle_,next);
            else if(on_scan_begin_) on_scan_begin_();
        }
    };
    uint16_t ap_num=0;
    if(esp_wifi_scan_get_ap_num(&ap_num)!=ESP_OK || ap_num==0){retry();return;}
    ap_num=std::min<uint16_t>(ap_num,64);
    std::unique_ptr<wifi_ap_record_t,decltype(&std::free)> owned(
        static_cast<wifi_ap_record_t*>(std::malloc(ap_num*sizeof(wifi_ap_record_t))),&std::free);
    if(!owned){retry();return;}
    auto* ap_records=owned.get();
    if(esp_wifi_scan_get_ap_records(&ap_num,ap_records)!=ESP_OK){retry();return;}
    connect_queue_.clear();
    // sort by rssi descending
    std::sort(ap_records, ap_records + ap_num, [](const wifi_ap_record_t& a, const wifi_ap_record_t& b) {
        return a.rssi > b.rssi;
    });

    try {
    auto& ssid_manager = SsidManager::GetInstance();
    auto ssid_list = ssid_manager.GetSsidList();
    for (int i = 0; i < ap_num; i++) {
        auto ap_record = ap_records[i];
        auto it = std::find_if(ssid_list.begin(), ssid_list.end(), [ap_record](const SsidItem& item) {
            return strcmp((char *)ap_record.ssid, item.ssid.c_str()) == 0;
        });
        if (it != ssid_list.end()) {
            ESP_LOGI(TAG, "Found AP: %s, BSSID: %02x:%02x:%02x:%02x:%02x:%02x, RSSI: %d, Channel: %d, Authmode: %d",
                (char *)ap_record.ssid, 
                ap_record.bssid[0], ap_record.bssid[1], ap_record.bssid[2],
                ap_record.bssid[3], ap_record.bssid[4], ap_record.bssid[5],
                ap_record.rssi, ap_record.primary, ap_record.authmode);
            WifiApRecord record = {
                .ssid = it->ssid,
                .password = it->password,
                .channel = ap_record.primary,
                .authmode = ap_record.authmode
            };
            memcpy(record.bssid, ap_record.bssid, 6);
            connect_queue_.push_back(record);
        }
    }
    } catch(const std::bad_alloc&){retry();return;}
    owned.reset();

    if (connect_queue_.empty()) {
        if (timer_handle_ != nullptr && !lp_paused_) {
            const uint64_t next = NextBackgroundScanUs();
            if (next) {
                esp_timer_start_once(timer_handle_, next);
            } else if (on_scan_begin_) {
                on_scan_begin_();  // status bar: drop the scanning state
            }
        }
        return;
    }

    StartConnect();
}

void WifiStation::StartConnect() {
    if (!IsUserEnabled() || lp_paused_ || connect_queue_.empty()) return;
    wifi_mode_t mode = WIFI_MODE_NULL;
    if (esp_wifi_get_mode(&mode) != ESP_OK || (mode & WIFI_MODE_STA) == 0) return;
    auto ap_record = connect_queue_.front();
    connect_queue_.erase(connect_queue_.begin());
    ssid_ = ap_record.ssid;
    password_ = ap_record.password;
    scanning_ = false;

    if (on_connect_) {
        on_connect_(ssid_);
    }

    wifi_config_t wifi_config = {};
    memcpy(wifi_config.sta.ssid, ap_record.ssid.data(),
           std::min(ap_record.ssid.size(), sizeof(wifi_config.sta.ssid)));
    memcpy(wifi_config.sta.password, ap_record.password.data(),
           std::min(ap_record.password.size(), sizeof(wifi_config.sta.password)));
    ApplyApSelection(wifi_config);
    // 回调执行期间可能已切换为 AP，驱动返回模式或停止错误时结束本次连接。
    if (lp_paused_) return;
    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &wifi_config);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "STA config skipped: %s", esp_err_to_name(err));
        return;
    }

    reconnect_count_ = 0;
    if (lp_paused_) return;
    err = esp_wifi_connect();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "STA connect skipped: %s", esp_err_to_name(err));
    }
}

bool WifiStation::TryGetApInfo(wifi_ap_record_t& ap_info) {
    ap_info = {};
    if (!IsConnected()) {
        return false;
    }
    wifi_ap_record_t current = {};
    // The connected bit is a hint, not a lock on the driver's lifecycle.
    // STOP_STATE/NOT_STARTED/NOT_INIT/NOT_CONNECT are normal during transitions.
    const esp_err_t err = esp_wifi_sta_get_ap_info(&current);
    if (err != ESP_OK || !IsConnected()) {
        return false;
    }
    ap_info = current;
    return true;
}

int8_t WifiStation::GetRssi() {
    wifi_ap_record_t ap_info = {};
    return TryGetApInfo(ap_info) ? ap_info.rssi : kRssiUnavailable;
}

uint8_t WifiStation::GetChannel() {
    wifi_ap_record_t ap_info = {};
    return TryGetApInfo(ap_info) ? ap_info.primary : kChannelUnavailable;
}

bool WifiStation::IsConnected() {
    return IsUserEnabled() && !lp_paused_ && (xEventGroupGetBits(event_group_) & WIFI_EVENT_CONNECTED);
}

bool WifiStation::IsLinkInProgress() {
    if (!IsUserEnabled() || lp_paused_ || station_netif_ == nullptr || s_scan_gave_up.load()) {
        return false;
    }
    return !IsConnected();
}

bool WifiStation::IsScanning() {
    return IsLinkInProgress() && scanning_;
}

// Static event handler functions
void WifiStation::WifiEventHandler(void* arg, esp_event_base_t /*event_base*/, int32_t event_id, void* event_data) {
    auto* this_ = static_cast<WifiStation*>(arg);
    wifi_mode_t mode = WIFI_MODE_NULL;
    if (!this_->IsUserEnabled() || this_->lp_paused_ || esp_wifi_get_mode(&mode) != ESP_OK || (mode & WIFI_MODE_STA) == 0) {
        if (event_id == WIFI_EVENT_STA_DISCONNECTED) {
            xEventGroupClearBits(this_->event_group_, WIFI_EVENT_CONNECTED);
        }
        return;
    }
    if (event_id == WIFI_EVENT_STA_START) {
        if (this_->max_tx_power_ != 0) {
            esp_wifi_set_max_tx_power(this_->max_tx_power_);
        }
        if (this_->fast_reconnect_on_start_) {
            this_->fast_reconnect_on_start_ = false;
            wifi_config_t cfg = {};
            if (esp_wifi_get_config(WIFI_IF_STA, &cfg) == ESP_OK && cfg.sta.ssid[0] != '\0') {
                ApplyApSelection(cfg);
                if (this_->lp_paused_ || esp_wifi_set_config(WIFI_IF_STA, &cfg) != ESP_OK) return;
                this_->reconnect_count_ = 0;
                this_->scanning_ = false;
                if (this_->on_connect_ && !this_->ssid_.empty()) {
                    this_->on_connect_(this_->ssid_);
                }
                esp_wifi_connect();
                return;
            }
        }
        this_->scanning_ = true;
        esp_wifi_scan_start(nullptr, false);
        if (this_->on_scan_begin_) {
            this_->on_scan_begin_();
        }
    } else if (event_id == WIFI_EVENT_SCAN_DONE) {
        // 已连上：外部被动扫网（如指纹定位）勿抢表、勿 StartConnect
        if (this_->IsConnected()) {
            return;
        }
        // 租约持有中：把 AP 表留给持有方；稍后再扫，避免重连扫网断档
        if (WifiScanLease::IsHeld()) {
            if (this_->timer_handle_ != nullptr && !this_->lp_paused_) {
                esp_timer_start_once(this_->timer_handle_, kScanRetryUs);
            }
            return;
        }
        this_->HandleScanResult();
    } else if (event_id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(this_->event_group_, WIFI_EVENT_CONNECTED);
        if (const auto* lost = static_cast<const wifi_event_sta_disconnected_t*>(event_data)) {
            ESP_LOGW(TAG, "disconnected reason=%d rssi=%d", static_cast<int>(lost->reason), static_cast<int>(lost->rssi));
        }
        if (this_->reconnect_count_ < MAX_RECONNECT_COUNT) {
            this_->scanning_ = false;
            if (this_->on_connect_ && !this_->ssid_.empty()) {
                this_->on_connect_(this_->ssid_);
            }
            esp_wifi_connect();
            this_->reconnect_count_++;
            ESP_LOGI(TAG, "Reconnecting %s (attempt %d / %d)", this_->ssid_.c_str(), this_->reconnect_count_, MAX_RECONNECT_COUNT);
            return;
        }

        if (!this_->connect_queue_.empty()) {
            this_->StartConnect();
            return;
        }
        
        ESP_LOGI(TAG, "No more AP to connect, wait for next scan");
        if (this_->timer_handle_ != nullptr && !this_->lp_paused_) {
            const uint64_t next = NextBackgroundScanUs();
            if (next) {
                esp_timer_start_once(this_->timer_handle_, next);
            } else if (this_->on_scan_begin_) {
                this_->on_scan_begin_();
            }
        }
    }
}

void WifiStation::IpEventHandler(void* arg, esp_event_base_t /*event_base*/, int32_t /*event_id*/, void* event_data) {
    auto* this_ = static_cast<WifiStation*>(arg);
    if (!this_->IsUserEnabled() || this_->lp_paused_) return;
    auto* event = static_cast<ip_event_got_ip_t*>(event_data);

    char ip_address[16];
    esp_ip4addr_ntoa(&event->ip_info.ip, ip_address, sizeof(ip_address));
    this_->ip_address_ = ip_address;
    ESP_LOGI(TAG, "Got IP: %s", this_->ip_address_.c_str());
    
    xEventGroupSetBits(this_->event_group_, WIFI_EVENT_CONNECTED);
    this_->scanning_ = false;
    if (this_->on_connected_) {
        this_->on_connected_(this_->ssid_);
    }
    this_->connect_queue_.clear();
    this_->reconnect_count_ = 0;
    ResetBackgroundScan();
}
