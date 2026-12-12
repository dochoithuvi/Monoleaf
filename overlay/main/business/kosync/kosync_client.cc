#include "kosync_client.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <esp_log.h>
#include <esp_http_client.h>
#include <esp_crt_bundle.h>
#include <mbedtls/md5.h>
#include <cJSON.h>
#include "sysmgmt/tasks/task_executor.h"
#include "boards/common/storage/SdCardManager.hpp"
#include "boards/common/board/board.h"
#include "business/reader/book_home_snapshot.h"
#include "business/reader/book_progress_cache.h"
#include "business/reader/book_session.h"

static constexpr const char* TAG = "KosyncClient";

namespace kosync {

Client::Client() = default;

Client::~Client() {
    Cancel();
}

void Client::SetConfig(const AuthConfig& config) {
    config_ = config;
    configured_ = !config.server.empty() && !config.username.empty() && !config.password.empty();
    ESP_LOGI(TAG, "Kosync config set: server=%s, user=%s, configured=%d",
             config_.server.c_str(), config_.username.c_str(), configured_);
}

bool Client::IsConfigured() const {
    return configured_;
}

std::string Client::ComputeMD5(const std::string& input) {
    unsigned char digest[16];
    char output[33];
    mbedtls_md5(reinterpret_cast<const unsigned char*>(input.c_str()), input.length(), digest);
    for (int i = 0; i < 16; ++i) {
        sprintf(output + i * 2, "%02x", digest[i]);
    }
    return std::string(output);
}

std::string Client::BuildAuthHeader() const {
    return "x-auth-user: " + config_.username + "\r\n" +
           "x-auth-key: " + ComputeMD5(config_.password) + "\r\n";
}

bool Client::HttpGet(const std::string& path, std::string& response, int& status_code) {
    std::string url = config_.server + path;
    esp_http_client_config_t config = {
        .url = url.c_str(),
        .method = HTTP_METHOD_GET,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 15000,
    };
    
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) return false;
    
    esp_http_client_set_header(client, "Accept", "application/vnd.koreader.v1+json");
    esp_http_client_set_header(client, "x-auth-user", config_.username.c_str());
    esp_http_client_set_header(client, "x-auth-key", ComputeMD5(config_.password).c_str());
    
    esp_err_t err = esp_http_client_open(client, 0);
    if (err != ESP_OK) {
        esp_http_client_cleanup(client);
        return false;
    }
    
    esp_http_client_fetch_headers(client);
    status_code = esp_http_client_get_status_code(client);
    
    char buffer[1024];
    while (true) {
        int len = esp_http_client_read(client, buffer, sizeof(buffer) - 1);
        if (len <= 0) break;
        buffer[len] = '\0';
        response.append(buffer);
    }
    
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    return true;
}

bool Client::HttpPut(const std::string& path, const std::string& body, std::string& response, int& status_code) {
    std::string url = config_.server + path;
    esp_http_client_config_t config = {
        .url = url.c_str(),
        .method = HTTP_METHOD_PUT,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 15000,
    };
    
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) return false;
    
    esp_http_client_set_header(client, "Accept", "application/vnd.koreader.v1+json");
    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_header(client, "x-auth-user", config_.username.c_str());
    esp_http_client_set_header(client, "x-auth-key", ComputeMD5(config_.password).c_str());
    
    esp_err_t err = esp_http_client_open(client, body.length());
    if (err != ESP_OK) {
        esp_http_client_cleanup(client);
        return false;
    }
    
    int written = esp_http_client_write(client, body.c_str(), body.length());
    if (written != static_cast<int>(body.length())) {
        esp_http_client_cleanup(client);
        return false;
    }
    
    esp_http_client_fetch_headers(client);
    status_code = esp_http_client_get_status_code(client);
    
    char buffer[1024];
    while (true) {
        int len = esp_http_client_read(client, buffer, sizeof(buffer) - 1);
        if (len <= 0) break;
        buffer[len] = '\0';
        response.append(buffer);
    }
    
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    return true;
}

bool Client::HttpPost(const std::string& path, const std::string& body, std::string& response, int& status_code) {
    std::string url = config_.server + path;
    esp_http_client_config_t config = {
        .url = url.c_str(),
        .method = HTTP_METHOD_POST,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 15000,
    };
    
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) return false;
    
    esp_http_client_set_header(client, "Accept", "application/vnd.koreader.v1+json");
    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_header(client, "x-auth-user", config_.username.c_str());
    esp_http_client_set_header(client, "x-auth-key", ComputeMD5(config_.password).c_str());
    
    esp_err_t err = esp_http_client_open(client, body.length());
    if (err != ESP_OK) {
        esp_http_client_cleanup(client);
        return false;
    }
    
    int written = esp_http_client_write(client, body.c_str(), body.length());
    if (written != static_cast<int>(body.length())) {
        esp_http_client_cleanup(client);
        return false;
    }
    
    esp_http_client_fetch_headers(client);
    status_code = esp_http_client_get_status_code(client);
    
    char buffer[1024];
    while (true) {
        int len = esp_http_client_read(client, buffer, sizeof(buffer) - 1);
        if (len <= 0) break;
        buffer[len] = '\0';
        response.append(buffer);
    }
    
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    return true;
}

bool Client::Authenticate(ProgressCallback progress_cb, ResultCallback result_cb) {
    if (!configured_) {
        SyncResult result;
        result.success = false;
        result.error = "Not configured";
        if (result_cb) result_cb(result);
        return false;
    }
    
    cancelled_ = false;
    if (progress_cb) progress_cb(10, "Authenticating...");
    
    std::string response;
    int status_code = 0;
    bool ok = HttpGet("/users/auth", response, status_code);
    
    if (!ok || status_code != 200) {
        SyncResult result;
        result.success = false;
        result.error = ok ? ("Auth failed: " + std::to_string(status_code)) : "Network error";
        if (result_cb) result_cb(result);
        return false;
    }
    
    cJSON* json = cJSON_Parse(response.c_str());
    if (!json) {
        SyncResult result;
        result.success = false;
        result.error = "Invalid auth response";
        if (result_cb) result_cb(result);
        return false;
    }
    
    cJSON* authorized = cJSON_GetObjectItem(json, "authorized");
    cJSON_Delete(json);
    
    if (!authorized || strcmp(authorized->valuestring, "OK") != 0) {
        SyncResult result;
        result.success = false;
        result.error = "Authentication failed";
        if (result_cb) result_cb(result);
        return false;
    }
    
    if (progress_cb) progress_cb(100, "Authenticated");
    
    SyncResult result;
    result.success = true;
    if (result_cb) result_cb(result);
    return true;
}

void Client::SyncProgress(const std::vector<BookProgress>& local_changes,
                          ProgressCallback progress_cb,
                          ResultCallback result_cb) {
    if (!configured_ || cancelled_) {
        SyncResult result;
        result.success = false;
        result.error = cancelled_ ? "Cancelled" : "Not configured";
        if (result_cb) result_cb(result);
        return;
    }
    
    cancelled_ = false;
    if (progress_cb) progress_cb(20, "Pushing progress...");
    
    // Push local changes
    for (const auto& change : local_changes) {
        if (cancelled_) break;
        
        cJSON* body = cJSON_CreateObject();
        cJSON_AddStringToObject(body, "document", change.document_hash.c_str());
        cJSON_AddStringToObject(body, "progress", change.progress.c_str());
        cJSON_AddNumberToObject(body, "percentage", change.percentage);
        if (!change.position.empty()) {
            cJSON_AddStringToObject(body, "position", change.position.c_str());
        }
        cJSON_AddStringToObject(body, "device", change.device_name.c_str());
        cJSON_AddStringToObject(body, "device_id", change.device_id.c_str());
        
        char* json_str = cJSON_PrintUnformatted(body);
        cJSON_Delete(body);
        
        std::string response;
        int status_code = 0;
        bool ok = HttpPut("/syncs/progress", json_str, response, status_code);
        free(json_str);
        
        if (!ok || (status_code != 200 && status_code != 202)) {
            SyncResult result;
            result.success = false;
            result.error = ok ? ("Push failed: " + std::to_string(status_code)) : "Network error";
            if (result_cb) result_cb(result);
            return;
        }
    }
    
    if (cancelled_) {
        SyncResult result;
        result.success = false;
        result.error = "Cancelled";
        if (result_cb) result_cb(result);
        return;
    }
    
    if (progress_cb) progress_cb(60, "Pulling progress...");
    
    // Pull latest progress from server
    std::string response;
    int status_code = 0;
    bool ok = HttpGet("/syncs/progress", response, status_code);
    
    SyncResult result;
    result.success = ok && status_code == 200;
    
    if (result.success) {
        cJSON* json = cJSON_Parse(response.c_str());
        if (json) {
            // This is a single document response - for full sync we'd need a different endpoint
            // For now, just return success
            cJSON_Delete(json);
        }
    } else {
        result.error = ok ? ("Pull failed: " + std::to_string(status_code)) : "Network error";
    }
    
    if (progress_cb) progress_cb(100, "Sync complete");
    if (result_cb) result_cb(result);
}

void Client::GetAllProgress(ProgressCallback progress_cb, ResultCallback result_cb) {
    // Kosync doesn't have a "get all" endpoint in standard implementation
    // This would need server-side support
    SyncResult result;
    result.success = false;
    result.error = "Not implemented - requires server support";
    if (result_cb) result_cb(result);
}

void Client::Cancel() {
    cancelled_ = true;
}

} // namespace kosync