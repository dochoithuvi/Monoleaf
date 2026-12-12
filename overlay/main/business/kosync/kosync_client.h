#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace kosync {

struct BookProgress {
    std::string document_hash;  // 32-hex MD5
    std::string progress;       // XPointer or page number
    float percentage = 0.0f;    // 0.0 - 1.0
    std::string position;       // Rich position JSON
    int64_t timestamp = 0;      // Unix seconds
    std::string device_id;
    std::string device_name;
};

struct BookMetadata {
    std::string document_hash;
    std::string filename;
    std::string title;
    std::string authors;
    std::string language;
};

struct SyncResult {
    bool success = false;
    std::string error;
    std::vector<BookProgress> server_progress;  // Progress from server
    std::vector<BookMetadata> server_books;     // Books from server
};

struct AuthConfig {
    std::string server;      // e.g., "https://sync.example.com"
    std::string username;
    std::string password;    // MD5 will be computed
};

class Client {
public:
    using ProgressCallback = std::function<void(int, const char*)>;
    using ResultCallback = std::function<void(const SyncResult&)>;

    Client();
    ~Client();

    // Set server configuration
    void SetConfig(const AuthConfig& config);
    
    // Check if configured
    bool IsConfigured() const;

    // Authentication
    bool Authenticate(ProgressCallback progress_cb, ResultCallback result_cb);
    
    // Sync progress (bidirectional)
    void SyncProgress(const std::vector<BookProgress>& local_changes,
                      ProgressCallback progress_cb,
                      ResultCallback result_cb);

    // Get all progress from server
    void GetAllProgress(ProgressCallback progress_cb, ResultCallback result_cb);

    // Cancel any ongoing operation
    void Cancel();

private:
    AuthConfig config_;
    bool configured_ = false;
    bool cancelled_ = false;
    std::string auth_token_;

    // Internal HTTP methods
    bool HttpGet(const std::string& path, std::string& response, int& status_code);
    bool HttpPut(const std::string& path, const std::string& body, std::string& response, int& status_code);
    bool HttpPost(const std::string& path, const std::string& body, std::string& response, int& status_code);
    
    std::string BuildAuthHeader() const;
    std::string ComputeMD5(const std::string& input);
};

} // namespace kosync