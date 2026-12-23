/**
 * @file monoleaf_kosync.cc
 * @brief Monoleaf: KOReader progress sync client.
 */
#include "business/reader/monoleaf_kosync.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <sys/stat.h>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <cJSON.h>
#include <esp_log.h>
#include "boards/common/board/board.h"
#include "boards/common/storage/sd_access.h"
#include "infra/storage/settings.h"
#include "sysmgmt/power/policy/power_policy.h"
#include "sysmgmt/tasks/task_executor.h"

static constexpr const char* kTag = "Kosync";
static constexpr const char* kNamespace = "kosync";
static constexpr const char* kDeviceName = "Metalio E-Ink 4 Plus";
static constexpr int kNetworkWaitMs = 10000;

/* ---------- MD5 (RFC 1321), small and dependency-free ---------- */

namespace {
struct Md5 {
    uint32_t a = 0x67452301, b = 0xefcdab89, c = 0x98badcfe, d = 0x10325476;
    uint64_t bytes = 0;
    uint8_t block[64] = {};
    size_t used = 0;

    static uint32_t Rol(uint32_t x, int s) { return (x << s) | (x >> (32 - s)); }

    void Transform(const uint8_t* p) {
        static const uint32_t K[64] = {
            0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
            0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
            0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
            0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
            0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
            0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
            0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
            0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
        static const int S[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
                                  5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20,
                                  4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                                  6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
        uint32_t m[16];
        for (int i = 0; i < 16; ++i) {
            m[i] = uint32_t(p[i * 4]) | uint32_t(p[i * 4 + 1]) << 8 | uint32_t(p[i * 4 + 2]) << 16 |
                   uint32_t(p[i * 4 + 3]) << 24;
        }
        uint32_t A = a, B = b, C = c, D = d;
        for (int i = 0; i < 64; ++i) {
            uint32_t f;
            int g;
            if (i < 16) {
                f = (B & C) | (~B & D);
                g = i;
            } else if (i < 32) {
                f = (D & B) | (~D & C);
                g = (5 * i + 1) % 16;
            } else if (i < 48) {
                f = B ^ C ^ D;
                g = (3 * i + 5) % 16;
            } else {
                f = C ^ (B | ~D);
                g = (7 * i) % 16;
            }
            f = f + A + K[i] + m[g];
            A = D;
            D = C;
            C = B;
            B = B + Rol(f, S[i]);
        }
        a += A;
        b += B;
        c += C;
        d += D;
    }

    void Update(const void* data, size_t len) {
        const auto* p = static_cast<const uint8_t*>(data);
        bytes += len;
        while (len > 0) {
            const size_t n = std::min(len, sizeof(block) - used);
            std::memcpy(block + used, p, n);
            used += n;
            p += n;
            len -= n;
            if (used == sizeof(block)) {
                Transform(block);
                used = 0;
            }
        }
    }

    std::string HexDigest() {
        const uint64_t bits = bytes * 8;
        const uint8_t pad = 0x80;
        Update(&pad, 1);
        const uint8_t zero = 0;
        while (used != 56) {
            Update(&zero, 1);
        }
        uint8_t len[8];
        for (int i = 0; i < 8; ++i) {
            len[i] = uint8_t(bits >> (8 * i));
        }
        Update(len, 8);
        char out[33];
        const uint32_t words[4] = {a, b, c, d};
        for (int w = 0; w < 4; ++w) {
            for (int i = 0; i < 4; ++i) {
                std::snprintf(out + w * 8 + i * 2, 3, "%02x", unsigned((words[w] >> (8 * i)) & 0xff));
            }
        }
        return std::string(out, 32);
    }
};
}  // namespace

std::string KosyncMd5Hex(const std::string& text) {
    Md5 md5;
    md5.Update(text.data(), text.size());
    return md5.HexDigest();
}

/* ---------- Configuration ---------- */

KosyncConfig KosyncLoadConfig() {
    KosyncConfig config;
    Settings settings(kNamespace, false);
    config.enabled = settings.GetBool("enabled", false);
    config.server = settings.GetString("server", config.server);
    config.username = settings.GetString("user", "");
    config.userkey = settings.GetString("key", "");
    config.match_filename = settings.GetBool("match_fn", false);
    return config;
}

bool KosyncSaveConfig(const KosyncConfig& config) {
    Settings settings(kNamespace, true);
    bool ok = settings.SetBool("enabled", config.enabled);
    ok = settings.SetString("server", config.server) && ok;
    ok = settings.SetString("user", config.username) && ok;
    ok = settings.SetString("key", config.userkey) && ok;
    ok = settings.SetBool("match_fn", config.match_filename) && ok;
    return settings.Commit() && ok;
}

bool KosyncReady(const KosyncConfig& config) {
    return config.enabled && !config.server.empty() && !config.username.empty() && !config.userkey.empty();
}

/* ---------- Book identity: KOReader "binary" partial MD5 ---------- */

static std::mutex s_hash_mutex;
struct BookHash {
    int64_t size = 0;
    int64_t mtime = 0;
    std::string hash;
};
static std::map<std::string, BookHash> s_hash_cache;  // path -> document hash of that version of the file

static std::string PartialMd5(const std::string& path) {
    SdAccessTransaction transaction;
    struct stat st{};
    const bool readable = transaction && stat(path.c_str(), &st) == 0;
    {
        // A book replaced under the same name has another hash. With the card busy the last known one still serves.
        std::lock_guard<std::mutex> lock(s_hash_mutex);
        auto it = s_hash_cache.find(path);
        if (it != s_hash_cache.end() &&
            (!readable || (it->second.size == static_cast<int64_t>(st.st_size) &&
                           it->second.mtime == static_cast<int64_t>(st.st_mtime)))) {
            return it->second.hash;
        }
    }
    if (!readable) {
        return {};
    }
    FILE* f = std::fopen(path.c_str(), "rb");
    if (f == nullptr) {
        return {};
    }
    Md5 md5;
    std::unique_ptr<uint8_t[]> buffer(new (std::nothrow) uint8_t[1024]);
    if (!buffer) {
        std::fclose(f);
        return {};
    }
    // KOReader util.partialMD5: for i = -1, 10: seek(bit.lshift(1024, 2i)), read up to 1024 bytes, stop at EOF.
    // LuaJIT masks the shift count to 5 bits, so i = -1 gives lshift(1024, 30) = 0 in 32-bit arithmetic.
    for (int i = -1; i <= 10; ++i) {
        const long offset = i < 0 ? 0L : (1024L << (2 * i));
        if (std::fseek(f, offset, SEEK_SET) != 0) {
            break;
        }
        const size_t n = std::fread(buffer.get(), 1, 1024, f);
        if (n == 0) {
            break;
        }
        md5.Update(buffer.get(), n);
    }
    std::fclose(f);
    std::string hash = md5.HexDigest();
    std::lock_guard<std::mutex> lock(s_hash_mutex);
    if (s_hash_cache.size() > 64) {
        s_hash_cache.clear();
    }
    s_hash_cache[path] = {static_cast<int64_t>(st.st_size), static_cast<int64_t>(st.st_mtime), hash};
    return hash;
}

// KOReader kosync "Filename" method: md5 of the base name (with extension), not of the path,
// so the same book in different folders or on another device still matches.
std::string KosyncDocumentId(const KosyncConfig& config, const std::string& book_path) {
    if (!config.match_filename) {
        return PartialMd5(book_path);
    }
    const size_t slash = book_path.find_last_of('/');
    const std::string name = slash == std::string::npos ? book_path : book_path.substr(slash + 1);
    return name.empty() ? std::string() : KosyncMd5Hex(name);
}

/* ---------- HTTP ---------- */

static std::string TrimServer(std::string server) {
    while (!server.empty() && (server.back() == '/' || server.back() == ' ')) {
        server.pop_back();
    }
    return server;
}

/** @return HTTP status, 0 when the request could not be made. */
static int Request(const KosyncConfig& config, const char* method, const std::string& path, std::string body,
                   std::string* response, bool* network_unavailable = nullptr, bool only_if_connected = false) {
    if(network_unavailable) *network_unavailable=false;
    auto& board = Board::GetInstance();
    if (only_if_connected && (board.IsWifiConfigMode() || !board.IsNetworkReady())) {
        if(network_unavailable) *network_unavailable=true;
        ESP_LOGD(kTag, "operation=request method=%s result=skipped_offline", method);
        return 0;
    }
    PowerNeedHold network_hold(PowerNeed::OtaDownload);
    if (board.IsWifiConfigMode() || !board.EnsureNetworkReady(kNetworkWaitMs)) {
        if(network_unavailable) *network_unavailable=true;
        ESP_LOGW(kTag, "operation=request result=no_network");
        return 0;
    }
    auto* network = board.GetNetwork();
    if (network == nullptr) {
        return 0;
    }
    auto http = network->CreateHttp(0);
    if (!http) {
        return 0;
    }
    http->SetTimeout(12000);
    http->SetHeader("Accept", "application/vnd.koreader.v1+json");
    http->SetHeader("User-Agent", "Monoleaf-Metalio-E-Ink4-Plus");
    http->SetHeader("x-auth-user", config.username);
    http->SetHeader("x-auth-key", config.userkey);
    if (!body.empty()) {
        http->SetHeader("Content-Type", "application/json");
        http->SetContent(std::move(body));
    }
    const std::string url = TrimServer(config.server) + path;
    if (!http->Open(method, url)) {
        ESP_LOGW(kTag, "operation=request method=%s result=open_failed", method);
        return 0;
    }
    const int status = http->GetStatusCode();
    if (response != nullptr) {
        *response = http->ReadAll();
    }
    http->Close();
    ESP_LOGI(kTag, "operation=request method=%s path=%s status=%d", method, path.c_str(), status);
    return status;
}

bool KosyncNetworkConnected() {
    auto& board = Board::GetInstance();
    return !board.IsWifiConfigMode() && board.IsNetworkReady();
}

bool KosyncRequestAuth(const KosyncConfig& config, std::function<void(bool ok, int status)> done) {
    return TaskExecutor::Schedule(
        [config, done = std::move(done)]() {
            const int status = Request(config, "GET", "/users/auth", "", nullptr);
            if (done) {
                done(status == 200, status);
            }
        },
        TaskDomain::Network);
}

bool KosyncRequestPull(const std::string& book_path, std::function<void(bool, const KosyncRemote&)> done) {
    const KosyncConfig config = KosyncLoadConfig();
    if (!KosyncReady(config)) {
        return false;
    }
    return TaskExecutor::Schedule(
        [config, book_path, done = std::move(done)]() {
            const std::string hash = KosyncDocumentId(config, book_path);
            if (hash.empty()) {
                if (done) {
                    done(false, KosyncRemote{});
                }
                return;
            }
            const bool queued=TaskExecutor::Schedule(
                [config, hash, done]() {
                    KosyncRemote remote;
                    std::string body;
                    const int status = Request(config, "GET", "/syncs/progress/" + hash, "", &body, &remote.network_unavailable);
                    bool ok = status == 200;
                    if (ok) {
                        cJSON* root = cJSON_Parse(body.c_str());
                        const cJSON* pct = root ? cJSON_GetObjectItemCaseSensitive(root, "percentage") : nullptr;
                        if (cJSON_IsNumber(pct) && std::isfinite(pct->valuedouble) &&
                            pct->valuedouble >= 0.0 && pct->valuedouble <= 1.0) {
                            remote.found = true;
                            remote.permille = std::clamp(static_cast<int>(std::lround(pct->valuedouble * 1000.0)), 0, 1000);
                            const cJSON* device = cJSON_GetObjectItemCaseSensitive(root, "device");
                            const cJSON* device_id = cJSON_GetObjectItemCaseSensitive(root, "device_id");
                            if (cJSON_IsString(device)) {
                                remote.device = device->valuestring;
                            }
                            remote.same_device = cJSON_IsString(device_id) &&
                                                 Board::GetInstance().GetUuid() == device_id->valuestring;
                        }
                        cJSON_Delete(root);
                    }
                    if (done) {
                        done(ok, remote);
                    }
                },
                TaskDomain::Network);
            if(!queued&&done)done(false,KosyncRemote{});
        },
        TaskDomain::Storage);
}

namespace {
std::mutex s_push_mutex;
std::string s_push_path;
int64_t s_push_time=0;
}
int64_t KosyncLastPushTime(const std::string& path) {
    std::lock_guard<std::mutex> lock(s_push_mutex);
    return path==s_push_path?s_push_time:0;
}
bool KosyncRequestPush(const std::string& book_path,int permille,int chapter_index,
                       std::function<void(bool)> done,bool only_if_connected) {
    const KosyncConfig config=KosyncLoadConfig();
    if(!KosyncReady(config)||book_path.empty())return false;
    permille=std::clamp(permille,0,1000);
    return TaskExecutor::Schedule([config,book_path,permille,chapter_index,done,only_if_connected]{
        const std::string hash=KosyncDocumentId(config,book_path);
        if(hash.empty()){if(done)done(false);return;}
        const bool queued=TaskExecutor::Schedule([config,hash,book_path,permille,chapter_index,done,only_if_connected]{
            cJSON* root=cJSON_CreateObject();
            if(!root){if(done)done(false);return;}
            char progress[64];
            if(chapter_index>=0)std::snprintf(progress,sizeof(progress),"/body/DocFragment[%d]/body",chapter_index+1);
            else std::snprintf(progress,sizeof(progress),"%d",permille);
            cJSON_AddStringToObject(root,"document",hash.c_str());
            cJSON_AddStringToObject(root,"progress",progress);
            cJSON_AddNumberToObject(root,"percentage",permille/1000.0);
            cJSON_AddStringToObject(root,"device",kDeviceName);
            cJSON_AddStringToObject(root,"device_id",Board::GetInstance().GetUuid().c_str());
            char* json=cJSON_PrintUnformatted(root);cJSON_Delete(root);
            if(!json){if(done)done(false);return;}
            std::string body(json);cJSON_free(json);
            const int status=Request(config,"PUT","/syncs/progress",std::move(body),nullptr,nullptr,only_if_connected);
            const bool ok=status>=200&&status<300;
            if(ok){
                std::lock_guard<std::mutex> lock(s_push_mutex);
                s_push_path=book_path;s_push_time=static_cast<int64_t>(std::time(nullptr));
            }
            if(done)done(ok);
        },TaskDomain::Network);
        if(!queued&&done)done(false);
    },TaskDomain::Storage);
}
