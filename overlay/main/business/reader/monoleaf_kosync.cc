/**
 * @file monoleaf_kosync.cc
 * @brief Monoleaf: KOReader progress sync client.
 */
#include "business/reader/monoleaf_kosync.h"
#include "business/reader/monoleaf_clippings.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <sys/stat.h>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <vector>
#include <cJSON.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <mbedtls/md.h>
#include "boards/common/board/board.h"
#include "boards/common/storage/sd_access.h"
#include "infra/storage/sd_file_commit.h"
#include "infra/storage/sd_paths.h"
#include "infra/storage/settings.h"
#include "sysmgmt/power/policy/power_policy.h"
#include "sysmgmt/tasks/task_executor.h"

static constexpr const char* kTag = "Kosync";
static constexpr const char* kNamespace = "kosync";
static constexpr const char* kDeviceName = "Metalio E-Ink 4 Plus";
static constexpr int kNetworkWaitMs = 10000;
static constexpr int64_t kRequestLimitUs = 20LL * 1000 * 1000;  // one request, DNS lookup aside: a TLS connect has no limit of its own
static constexpr size_t kMaxWaitingPushes = 8;
static constexpr size_t kMaxLeft = 32;
static constexpr int64_t kRetryGapUs = 60LL * 1000 * 1000;  // doubles while uploads keep failing
static constexpr int64_t kMaxRetryGapUs = 15 * kRetryGapUs;
static constexpr int64_t kValidTime = 1577836800;  // 2020-01-01: an earlier clock was never set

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

namespace {
std::mutex s_config_mutex;
std::optional<KosyncConfig> s_config;  // what NVS holds; empty until read, and after a save that failed
}  // namespace

bool KosyncConfigLoaded() {
    std::lock_guard<std::mutex> lock(s_config_mutex);
    return s_config.has_value();
}

KosyncConfig KosyncLoadConfig() {
    std::lock_guard<std::mutex> lock(s_config_mutex);
    if (s_config) return *s_config;
    KosyncConfig config;
    Settings settings(kNamespace, false);
    config.enabled = settings.GetBool("enabled", false);
    config.server = settings.GetString("server", config.server);
    config.username = settings.GetString("user", "");
    config.userkey = settings.GetString("key", "");
    config.match_filename = settings.GetBool("match_fn", false);
    config.send_bookmarks = settings.GetBool("send_bmk", false);
    if (!settings.ReadFailed()) s_config = config;
    return config;
}

bool KosyncSaveConfig(const KosyncConfig& config) {
    std::lock_guard<std::mutex> lock(s_config_mutex);
    s_config.reset();
    Settings settings(kNamespace, true);
    bool ok = settings.SetBool("enabled", config.enabled);
    ok = settings.SetString("server", config.server) && ok;
    ok = settings.SetString("user", config.username) && ok;
    ok = settings.SetString("key", config.userkey) && ok;
    ok = settings.SetBool("match_fn", config.match_filename) && ok;
    ok = settings.SetBool("send_bmk", config.send_bookmarks) && ok;
    if (!settings.Commit() || !ok) return false;
    s_config = config;
    return true;
}

bool KosyncReady(const KosyncConfig& config) {
    return config.enabled && !config.server.empty() && !config.username.empty() && !config.userkey.empty();
}

bool KosyncServerTakesBookmarks(const std::string& server) { return clippings::IsCrossPoint(server); }

bool KosyncSendsBookmarks(const KosyncConfig& config) {
    return config.send_bookmarks && KosyncReady(config) && KosyncServerTakesBookmarks(config.server);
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

std::string clippings::Sha256Hex(const std::string& data) {
    unsigned char digest[32];
    const auto* algorithm = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    if (algorithm == nullptr ||
        mbedtls_md(algorithm, reinterpret_cast<const unsigned char*>(data.data()), data.size(), digest) != 0) {
        return {};
    }
    std::string hex;
    for (const unsigned char byte : digest) {
        char text[3];
        std::snprintf(text, sizeof(text), "%02x", byte);
        hex += text;
    }
    return hex;
}

static std::string TrimServer(std::string server) {
    while (!server.empty() && (server.back() == '/' || server.back() == ' ')) {
        server.pop_back();
    }
    return server;
}

// The request of the running pull, so that closing the book can end it early. A pull that is no longer the latest
// one (s_pull_generation) is not started and its answer is not used.
static std::mutex s_lane_mutex;
static uint32_t s_pull_generation = 0;
static Http* s_pull_http = nullptr;

namespace {
struct ActivePull {
    ActivePull(uint32_t generation, Http* http) : pull_(generation != 0) {
        if (!pull_) return;
        std::lock_guard<std::mutex> lock(s_lane_mutex);
        current = generation == s_pull_generation;
        if (current) s_pull_http = http;
    }
    ~ActivePull() {
        if (!pull_) return;
        std::lock_guard<std::mutex> lock(s_lane_mutex);
        s_pull_http = nullptr;
    }
    ActivePull(const ActivePull&) = delete;
    ActivePull& operator=(const ActivePull&) = delete;
    bool current = true;

private:
    const bool pull_;
};
}  // namespace

/**
 * @param pull_generation nonzero for a pull that KosyncCancelPull() or a newer pull may end early.
 * @return HTTP status, 0 or less when the request could not be made.
 */
static int Request(const KosyncConfig& config, const char* method, const std::string& path, std::string body,
                   std::string* response, bool* network_unavailable = nullptr, bool only_if_connected = false,
                   uint32_t pull_generation = 0) {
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
    ActivePull active(pull_generation, http.get());
    if (!active.current) {
        ESP_LOGI(kTag, "operation=request method=%s result=superseded", method);
        return 0;
    }
    http->SetTimeout(12000);
    http->SetRequestDeadline(esp_timer_get_time() + kRequestLimitUs);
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
    // Without the path: it names the book's document id, and people share these logs.
    ESP_LOGI(kTag, "operation=request method=%s status=%d", method, status);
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

/* ---------- Positions the reader went back from ---------- */

// Some servers keep the furthest position and ignore a lower one, so after going back from 40% to 10% they still
// answer 40%. The position left behind is remembered per book: a server that still answers it has nothing new.
namespace {
struct LeftPosition {
    std::string document;  // first 12 characters of the document id
    int permille = 0;
};
std::mutex s_left_mutex;
std::vector<LeftPosition> s_left;  // newest last
bool s_left_loaded = false;

std::string LeftKey(const std::string& hash) { return hash.substr(0, 12); }

/** Storage worker only (NVS). Call with s_left_mutex held. */
bool LoadLeft() {
    if (s_left_loaded) return true;
    Settings settings(kNamespace, false);
    const std::string saved = settings.GetString("left", "");
    if (settings.ReadFailed()) return false;  // never overwrite what could not be read
    size_t at = 0;
    while (at < saved.size() && s_left.size() < kMaxLeft) {
        const size_t end = std::min(saved.find(';', at), saved.size());
        const size_t colon = saved.find(':', at);
        if (colon != std::string::npos && colon < end && colon > at) {
            const int permille = std::atoi(saved.c_str() + colon + 1);
            if (permille > 0 && permille <= 1000) s_left.push_back({saved.substr(at, colon - at), permille});
        }
        at = end + 1;
    }
    s_left_loaded = true;
    return true;
}

int LeftPermille(const std::string& hash) {
    std::lock_guard<std::mutex> lock(s_left_mutex);
    for (const auto& item : s_left) {
        if (item.document == LeftKey(hash)) return item.permille;
    }
    return -1;
}

/** Storage worker only. Writes NVS only when the remembered position of this book changes. */
void UpdateLeft(const std::string& hash, int permille, int highest) {
    std::lock_guard<std::mutex> lock(s_left_mutex);
    if (hash.empty() || !LoadLeft()) return;
    const std::string key = LeftKey(hash);
    const auto it = std::find_if(s_left.begin(), s_left.end(), [&key](const auto& item) { return item.document == key; });
    const int before = it != s_left.end() ? it->permille : -1;
    // The server may still hold an earlier, higher one: keep it until the reader is past it again.
    const int left = highest < 0 ? -1 : std::max(before, highest);
    const int after = permille < left ? left : -1;
    if (after == before) return;
    if (it != s_left.end()) s_left.erase(it);
    if (after > 0) {
        if (s_left.size() >= kMaxLeft) s_left.erase(s_left.begin());
        s_left.push_back({key, after});
    }
    std::string text;
    for (const auto& item : s_left) text += item.document + ":" + std::to_string(item.permille) + ";";
    Settings settings(kNamespace, true);
    if (!settings.SetString("left", text) || !settings.Commit()) {
        ESP_LOGW(kTag, "operation=save_left result=failed");
    }
}
}  // namespace

void KosyncNotePosition(const std::string& book_path, int permille, int highest) {
    const KosyncConfig config = KosyncLoadConfig();
    if (!KosyncReady(config) || book_path.empty()) return;
    TaskExecutor::Schedule([config, book_path, permille, highest] {
        UpdateLeft(KosyncDocumentId(config, book_path), permille, highest);
    }, TaskDomain::Storage);
}

/* ---------- One lane for pulls and pushes ---------- */

// The network worker has room for only a few jobs and is shared, while a request on a bad connection takes many
// seconds. So sync never has more than one job there: it carries the latest pull and, per book, the latest position
// to upload. An upload that failed for want of a connection stays here and goes out with the next one; s_unsent
// has it for the time after a restart.
namespace {
struct PullJob {
    uint32_t generation = 0;
    std::string path, hash;
    std::function<void(bool, const KosyncRemote&)> done;
};
struct PushJob {
    std::string path, hash;
    int permille = 0, chapter = -1;
    int64_t time = 0;             // when the reader was there
    bool match_filename = false;  // how the document id was made
    bool only_if_connected = false;
    bool waiting = false;         // failed: not again before RetryWaiting()
    bool ask_first = false;       // kept for a while: another device may have read on since
    std::function<void(bool)> done;  // called once, at the first outcome
};

/** The hash is the same for two copies of a book and is all that is known of an upload kept from before a restart. */
bool SameBook(const std::string& path, const std::string& hash, const PushJob& push) {
    return push.path == path || (!hash.empty() && push.hash == hash);
}
// All guarded by s_lane_mutex.
std::unique_ptr<PullJob> s_pull;
std::vector<PushJob> s_pushes;
bool s_lane_scheduled = false;
int64_t s_retry_at_us = 0;
int64_t s_retry_gap_us = kRetryGapUs;
std::string s_push_path;
int64_t s_push_time = 0;

/** The bookmarks of a book, for CrossPoint Sync. What of them is new to the server is found out when they are sent. */
struct NotesJob {
    std::shared_ptr<const BookNotes> book;
    bool waiting = false;  // no connection: not again before RetryWaiting()
};
constexpr size_t kMaxWaitingNotes = 3;
std::vector<NotesJob> s_notes;  // guarded by s_lane_mutex

// The same uploads in flash (NVS), so that switching the device off does not lose them: the server would still answer
// an older position of another device then, and the next open went back to it.
std::mutex s_unsent_mutex;
std::vector<PushJob> s_unsent;  // oldest first
bool s_unsent_loaded = false;

/** Storage worker only (NVS). Call with s_unsent_mutex held. */
bool WriteUnsent() {
    std::string text;
    for (const auto& item : s_unsent) {
        text += item.hash + ":" + std::to_string(item.permille) + ":" + std::to_string(item.chapter) + ":" +
                std::to_string(item.time) + ":" + (item.match_filename ? "1" : "0") + ";";
    }
    Settings settings(kNamespace, true);
    const bool ok = settings.SetString("unsent", text) && settings.Commit();
    if (!ok) ESP_LOGW(kTag, "operation=save_unsent result=failed");
    return ok;
}

/** Storage worker only (NVS). Uploads kept from before a restart wait for the next connection, like all others. */
bool LoadUnsent() {
    std::lock_guard<std::mutex> lock(s_unsent_mutex);
    if (s_unsent_loaded) return true;
    Settings settings(kNamespace, false);
    const std::string saved = settings.GetString("unsent", "");
    if (settings.ReadFailed()) return false;  // never overwrite what could not be read
    s_unsent_loaded = true;
    for (size_t at = 0; at < saved.size() && s_unsent.size() < kMaxWaitingPushes;) {
        const size_t end = std::min(saved.find(';', at), saved.size());
        const std::string entry = saved.substr(at, end - at);
        at = end + 1;
        // hash:permille:chapter:time:filename
        constexpr size_t kHash = 32;
        if (entry.size() <= kHash || entry.find_first_not_of("0123456789abcdef") != kHash) continue;
        long long fields[4] = {-1, -1, -1, -1};
        const char* from = entry.c_str() + kHash;
        for (auto& field : fields) {
            if (*from != ':') break;
            char* rest = nullptr;
            field = std::strtoll(from + 1, &rest, 10);
            from = rest;
        }
        if (*from != '\0' || fields[0] < 0 || fields[0] > 1000 || fields[1] < -1 || fields[1] > INT32_MAX ||
            fields[2] <= 0 || fields[3] < 0 || fields[3] > 1) {
            continue;
        }
        PushJob push;
        push.hash = entry.substr(0, kHash);
        push.permille = static_cast<int>(fields[0]);
        push.chapter = static_cast<int>(fields[1]);
        push.time = fields[2];
        push.match_filename = fields[3] == 1;
        push.waiting = push.ask_first = true;
        s_unsent.push_back(push);
        std::lock_guard<std::mutex> lane(s_lane_mutex);
        if (s_pushes.size() < kMaxWaitingPushes &&
            std::none_of(s_pushes.begin(), s_pushes.end(), [&push](const auto& item) { return item.hash == push.hash; })) {
            s_pushes.push_back(std::move(push));
        }
    }
    if (!s_unsent.empty()) ESP_LOGI(kTag, "operation=load_unsent count=%u", static_cast<unsigned>(s_unsent.size()));
    return true;
}

/** Storage worker only (NVS). */
void KeepUnsent(const PushJob& push) {
    if (push.hash.empty() || !LoadUnsent()) return;
    std::lock_guard<std::mutex> lock(s_unsent_mutex);
    const auto it = std::find_if(s_unsent.begin(), s_unsent.end(),
                                 [&push](const auto& item) { return item.hash == push.hash; });
    if (it != s_unsent.end()) {
        if (it->time > push.time || (it->time == push.time && it->permille == push.permille)) return;
        s_unsent.erase(it);
    } else if (s_unsent.size() >= kMaxWaitingPushes) {
        s_unsent.erase(s_unsent.begin());
    }
    PushJob kept;
    kept.hash = push.hash;
    kept.permille = push.permille;
    kept.chapter = push.chapter;
    kept.time = push.time;
    kept.match_filename = push.match_filename;
    s_unsent.push_back(std::move(kept));
    WriteUnsent();
}

/** The server has this position, or a newer one, or will never take it. Any worker; writes only when it was kept. */
void DropUnsent(const std::string& hash, int64_t time) {
    {
        std::lock_guard<std::mutex> lock(s_unsent_mutex);
        if (std::none_of(s_unsent.begin(), s_unsent.end(),
                         [&](const auto& item) { return item.hash == hash && item.time <= time; })) {
            return;
        }
    }
    TaskExecutor::Schedule([hash, time] {
        std::lock_guard<std::mutex> lock(s_unsent_mutex);
        const auto it = std::find_if(s_unsent.begin(), s_unsent.end(),
                                     [&](const auto& item) { return item.hash == hash && item.time <= time; });
        if (it == s_unsent.end()) return;
        s_unsent.erase(it);
        WriteUnsent();
    }, TaskDomain::Storage);
}

void Finish(std::function<void(bool)>& done, bool ok) {
    if (!done) return;
    auto call = std::move(done);
    done = nullptr;
    call(ok);
}
void Finish(const std::unique_ptr<PullJob>& pull, bool ok, const KosyncRemote& remote) {
    if (pull && pull->done) pull->done(ok, remote);
}

/** Call with s_lane_mutex held. The connection works again: the waiting uploads may use it, never wake it. */
void RetryWaiting() {
    for (auto& push : s_pushes) {
        if (push.waiting) {
            push.waiting = false;
            push.only_if_connected = true;
        }
    }
    for (auto& notes : s_notes) notes.waiting = false;
}

/** What the server has for a document. @return the HTTP status, 0 or less when it could not be asked. */
int AskServer(const KosyncConfig& config, const std::string& hash, KosyncRemote& remote, int64_t& remote_time,
              bool only_if_connected, uint32_t pull_generation) {
    std::string body;
    remote_time = 0;
    const int status = Request(config, "GET", "/syncs/progress/" + hash, "", &body, &remote.network_unavailable,
                               only_if_connected, pull_generation);
    if (status == 200) {
        cJSON* root = cJSON_Parse(body.c_str());
        const cJSON* pct = root ? cJSON_GetObjectItemCaseSensitive(root, "percentage") : nullptr;
        if (cJSON_IsNumber(pct) && std::isfinite(pct->valuedouble) &&
            pct->valuedouble >= 0.0 && pct->valuedouble <= 1.0) {
            remote.found = true;
            remote.permille = std::clamp(static_cast<int>(std::lround(pct->valuedouble * 1000.0)), 0, 1000);
            const cJSON* device = cJSON_GetObjectItemCaseSensitive(root, "device");
            const cJSON* device_id = cJSON_GetObjectItemCaseSensitive(root, "device_id");
            const cJSON* timestamp = cJSON_GetObjectItemCaseSensitive(root, "timestamp");
            if (cJSON_IsString(device)) {
                remote.device = device->valuestring;
            }
            remote.same_device = cJSON_IsString(device_id) &&
                                 Board::GetInstance().GetUuid() == device_id->valuestring;
            if (cJSON_IsNumber(timestamp) && timestamp->valuedouble > 0 && timestamp->valuedouble < 1e11) {
                remote_time = static_cast<int64_t>(timestamp->valuedouble);
            }
        }
        cJSON_Delete(root);
    }
    return status;
}

void RunPull(const KosyncConfig& config, const std::unique_ptr<PullJob>& pull) {
    KosyncRemote remote;
    int64_t remote_time = 0;
    const int status = AskServer(config, pull->hash, remote, remote_time, false, pull->generation);
    bool ok = status == 200;
    std::string dropped;
    int64_t dropped_time = 0;
    if (remote.found) {
        const int left = LeftPermille(pull->hash);
        remote.outdated = left == remote.permille;
        if (remote.same_device && remote.permille < left) {
            // This server did take the lower position; what other devices save from now on is news.
            const std::string hash = pull->hash;
            TaskExecutor::Schedule([hash] { UpdateLeft(hash, 0, -1); }, TaskDomain::Storage);
        }
        std::lock_guard<std::mutex> lock(s_lane_mutex);
        const auto it = std::find_if(s_pushes.begin(), s_pushes.end(),
                                     [&pull](const auto& push) { return SameBook(pull->path, pull->hash, push); });
        // Only a kept upload: one not tried yet goes before the pull, or belongs to a book closed meanwhile.
        if (it != s_pushes.end() && it->waiting && !remote.same_device && !remote.outdated) {
            if (it->time > kValidTime && remote_time > 0 && it->time > remote_time) {
                remote.outdated = true;  // read here later than there: the upload that follows is the newer one
            } else {
                dropped = it->hash;      // must not replace the newer position of another device
                dropped_time = it->time;
                s_pushes.erase(it);
            }
        }
    }
    if (ok) {
        // Asked just now: what still waits for this book goes out as it is.
        std::lock_guard<std::mutex> lock(s_lane_mutex);
        for (auto& push : s_pushes) {
            if (SameBook(pull->path, pull->hash, push)) push.ask_first = false;
        }
    }
    if (!dropped.empty()) DropUnsent(dropped, dropped_time);
    {
        std::lock_guard<std::mutex> lock(s_lane_mutex);
        if (pull->generation != s_pull_generation) ok = false;
        if (status > 0) RetryWaiting();
    }
    Finish(pull, ok, ok || remote.network_unavailable ? remote : KosyncRemote{});
}

/** @return false when there is no usable connection: leave the rest for later. */
bool RunPush(const KosyncConfig& config, PushJob push) {
    int status = -1;
    if (push.ask_first) {
        // Read here some time ago: what another device saved since is newer and stays.
        KosyncRemote remote;
        int64_t remote_time = 0;
        status = AskServer(config, push.hash, remote, remote_time, push.only_if_connected, 0);
        if (remote.found && !remote.same_device && push.time > kValidTime && remote_time > push.time) {
            ESP_LOGI(kTag, "operation=push result=dropped reason=newer_elsewhere");
            DropUnsent(push.hash, push.time);
            Finish(push.done, false);
            return true;
        }
    }
    const bool reachable = !push.ask_first || status > 0;
    status = -1;
    cJSON* root = reachable ? cJSON_CreateObject() : nullptr;
    char* json = nullptr;
    if (root != nullptr) {
        char progress[64];
        if (push.chapter >= 0) {
            std::snprintf(progress, sizeof(progress), "/body/DocFragment[%d]/body", push.chapter + 1);
        } else {
            std::snprintf(progress, sizeof(progress), "%d", push.permille);
        }
        cJSON_AddStringToObject(root, "document", push.hash.c_str());
        cJSON_AddStringToObject(root, "progress", progress);
        cJSON_AddNumberToObject(root, "percentage", push.permille / 1000.0);
        cJSON_AddStringToObject(root, "device", kDeviceName);
        cJSON_AddStringToObject(root, "device_id", Board::GetInstance().GetUuid().c_str());
        json = cJSON_PrintUnformatted(root);
        cJSON_Delete(root);
    }
    if (json != nullptr) {
        std::string body(json);
        cJSON_free(json);
        status = Request(config, "PUT", "/syncs/progress", std::move(body), nullptr, nullptr, push.only_if_connected);
    }
    const bool ok = status >= 200 && status < 300;
    const bool later = status <= 0 || status == 429 || status >= 500;  // another answer will not change by itself
    auto done = std::move(push.done);
    push.done = nullptr;
    if (!later) {
        DropUnsent(push.hash, push.time);
    } else {
        TaskExecutor::Schedule([push] { KeepUnsent(push); }, TaskDomain::Storage);
    }
    {
        std::lock_guard<std::mutex> lock(s_lane_mutex);
        if (ok) {
            s_push_path = push.path;
            s_push_time = static_cast<int64_t>(std::time(nullptr));
            s_retry_gap_us = kRetryGapUs;
            RetryWaiting();
        } else if (later) {
            s_retry_at_us = esp_timer_get_time() + s_retry_gap_us;
            s_retry_gap_us = std::min(s_retry_gap_us * 2, kMaxRetryGapUs);
            const bool newer = std::any_of(s_pushes.begin(), s_pushes.end(),
                                           [&push](const auto& item) { return SameBook(push.path, push.hash, item); });
            if (!newer && s_pushes.size() < kMaxWaitingPushes) {
                push.waiting = push.ask_first = true;
                s_pushes.push_back(std::move(push));
            }
        }
    }
    Finish(done, ok);
    return status > 0;
}

/* The list of what CrossPoint Sync got, one small file per book. It is read and written on the lane only, so a list is
 * never planned from an older state than the last request left behind. */

constexpr const char* kSentFolder = SD_PATH_SETTINGS "/crosspoint";

std::vector<clippings::Row> LoadSent(const std::string& path, const std::string& account) {
    std::string text;
    if (FILE* file = std::fopen(path.c_str(), "rb")) {
        char part[256];
        while (const size_t n = std::fread(part, 1, sizeof(part), file)) {
            text.append(part, n);
            if (text.size() > 128 * 1024) break;
        }
        std::fclose(file);
    }
    return clippings::Read(text, account);
}

bool SaveSent(const std::string& path, const std::string& account, const std::vector<clippings::Row>& rows) {
    SdAccessTransaction transaction;
    if (!transaction || !SdEnsureDir(SD_PATH_SETTINGS) || !SdEnsureDir(kSentFolder)) return false;
    const std::string temporary = path + ".tmp";
    FILE* file = std::fopen(temporary.c_str(), "wb");
    if (file == nullptr) return false;
    const std::string text = clippings::Write(rows, account);
    bool ok = std::fwrite(text.data(), 1, text.size(), file) == text.size();
    ok = std::fclose(file) == 0 && ok;
    ok = ok && SdCommitFile(temporary, path, true) == SdCommitResult::Ok;
    if (!ok) std::remove(temporary.c_str());
    return ok;
}

/** The server has no place for bookmarks: do not ask again. */
void StopSendingBookmarks(const std::string& server) {
    TaskExecutor::Schedule([server] {
        KosyncConfig config = KosyncLoadConfig();
        if (!config.send_bookmarks || config.server != server) return;
        config.send_bookmarks = false;
        KosyncSaveConfig(config);
    }, TaskDomain::Storage);
}

/** The answer of the server to content it does not accept: the same content will never do. */
bool ContentRefused(int status, const std::string& answer) {
    if (status != 403) return false;
    cJSON* root = cJSON_Parse(answer.c_str());
    if (root == nullptr) return false;
    const cJSON* code = cJSON_GetObjectItemCaseSensitive(root, "code");
    const bool refused = cJSON_IsNumber(code) && code->valuedouble == 2003;
    cJSON_Delete(root);
    return refused;
}

/** @return false when there is no usable connection: keep the job for later. */
bool RunNotes(const KosyncConfig& config, const BookNotes& book) {
    if (!KosyncNetworkConnected()) return false;
    const std::string hash = KosyncDocumentId(config, book.path);
    if (hash.empty()) return true;
    const std::string account = KosyncMd5Hex(TrimServer(config.server) + "\n" + config.username);
    const std::string path = std::string(kSentFolder) + "/" + hash + ".txt";
    std::vector<clippings::Row> rows;
    {
        SdAccessTransaction transaction;
        if (!transaction) return true;  // without the list nothing is known of what was sent; the next open asks again
        rows = LoadSent(path, account);
    }
    if (!clippings::Plan(book, rows, static_cast<int64_t>(std::time(nullptr)))) return true;
    // Written down before the first request: if the power goes in the middle of it, the removal of a bookmark still knows
    // what the server may have, and a bookmark from a time without a clock keeps its name.
    bool fresh = false;
    for (auto& row : rows) {
        if (row.state != clippings::State::New) continue;
        row.state = clippings::State::Tried;
        fresh = true;
    }
    if (fresh && !SaveSent(path, account, rows)) {
        ESP_LOGW(kTag, "operation=save_sent result=failed");
        return true;
    }
    bool reachable = true, changed = false;
    size_t from = 0;
    std::vector<size_t> sent;
    for (;;) {
        std::string body = clippings::Batch(book, rows, from, sent);
        if (body.empty()) break;
        from = sent.back() + 1;
        std::string answer;
        const int status = Request(config, "PUT", "/api/v1/clippings/" + hash, std::move(body), &answer, nullptr, true);
        if (status == 404) {
            ESP_LOGI(kTag, "operation=send_bookmarks result=not_supported");
            StopSendingBookmarks(config.server);
            break;
        }
        if (ContentRefused(status, answer)) {
            ESP_LOGW(kTag, "operation=send_bookmarks result=refused count=%u", static_cast<unsigned>(sent.size()));
            for (const size_t at : sent) {
                rows[at].state = rows[at].state == clippings::State::Removed ? clippings::State::RefusedRemoval
                                                                             : clippings::State::Refused;
            }
            changed = true;
            continue;  // the others may be fine
        }
        const bool ok = status >= 200 && status < 300;
        const bool later = status <= 0 || status == 429 || status >= 500;
        for (const size_t at : sent) {
            if (!ok) break;
            rows[at].state = rows[at].state == clippings::State::Removed ? clippings::State::New  // told: forget it
                                                                         : clippings::State::Sent;
            changed = true;
        }
        if (!ok) {
            ESP_LOGW(kTag, "operation=send_bookmarks result=failed status=%d", status);
            reachable = !later;  // another answer will not change by itself: the next open of the book tries again
            break;
        }
    }
    if (changed) {
        rows.erase(std::remove_if(rows.begin(), rows.end(), [](const auto& row) { return row.state == clippings::State::New; }),
                   rows.end());
        if (!SaveSent(path, account, rows)) ESP_LOGW(kTag, "operation=save_sent result=failed");
    }
    return reachable;
}

/** Every upload not tried yet waits for the next connection. */
void PostponePushes() {
    std::vector<std::function<void(bool)>> failed;
    {
        std::lock_guard<std::mutex> lock(s_lane_mutex);
        for (auto& push : s_pushes) {
            push.waiting = push.ask_first = true;
            if (push.done) failed.push_back(std::move(push.done));
            push.done = nullptr;
        }
    }
    for (auto& done : failed) Finish(done, false);
}

void RunLane() {
    // Also on an exception (out of memory): the next request must be able to schedule the lane again.
    struct Release {
        bool armed = true;
        ~Release() {
            if (!armed) return;
            std::lock_guard<std::mutex> lock(s_lane_mutex);
            s_lane_scheduled = false;
        }
    } release;
    for (;;) {
        std::unique_ptr<PullJob> pull;
        PushJob push;
        NotesJob notes;
        {
            std::lock_guard<std::mutex> lock(s_lane_mutex);
            // First an untried upload of the book to pull: the answer must already know it.
            auto it = !s_pull ? s_pushes.end() : std::find_if(s_pushes.begin(), s_pushes.end(), [](const auto& item) {
                return !item.waiting && SameBook(s_pull->path, s_pull->hash, item);
            });
            if (it == s_pushes.end()) pull = std::move(s_pull);
            if (!pull) {
                // Then those that may wake Wi-Fi, before those that only use it while it is on.
                for (int pass = 0; pass < 2 && it == s_pushes.end(); ++pass) {
                    it = std::find_if(s_pushes.begin(), s_pushes.end(), [pass](const auto& item) {
                        return !item.waiting && item.only_if_connected == (pass == 1);
                    });
                }
                if (it != s_pushes.end()) {
                    push = std::move(*it);
                    s_pushes.erase(it);
                } else {
                    // Last the bookmarks: the uploads before them have shown whether there is a connection.
                    const auto next = std::find_if(s_notes.begin(), s_notes.end(),
                                                   [](const auto& item) { return !item.waiting; });
                    if (next == s_notes.end()) {
                        s_lane_scheduled = false;
                        release.armed = false;
                        return;
                    }
                    notes = std::move(*next);
                    s_notes.erase(next);
                }
            }
        }
        const KosyncConfig config = KosyncLoadConfig();
        const bool ready = KosyncReady(config);
        if (notes.book) {
            bool done = true;
            try {
                done = !KosyncSendsBookmarks(config) || RunNotes(config, *notes.book);
            } catch (const std::bad_alloc&) {
                ESP_LOGE(kTag, "operation=send_bookmarks result=no_memory");
            }
            if (!done) {
                std::lock_guard<std::mutex> lock(s_lane_mutex);
                const auto newer = std::any_of(s_notes.begin(), s_notes.end(), [&notes](const auto& item) {
                    return item.book->path == notes.book->path;
                });
                if (!newer && s_notes.size() < kMaxWaitingNotes) s_notes.push_back({std::move(notes.book), true});
            }
        } else if (pull) {
            bool ran = false;
            try {
                if (ready) {
                    RunPull(config, pull);
                    ran = true;
                }
            } catch (const std::bad_alloc&) {
                ESP_LOGE(kTag, "operation=pull result=no_memory");
            }
            if (!ran) Finish(pull, false, KosyncRemote{});
        } else if (!ready || push.match_filename != config.match_filename) {
            DropUnsent(push.hash, push.time);
            Finish(push.done, false);  // sync was turned off or set up differently since
        } else if (!RunPush(config, std::move(push))) {
            PostponePushes();
        }
    }
}

/** Make sure the lane runs. When the network worker has no room, the pull fails and the uploads wait. */
void KickLane() {
    {
        std::lock_guard<std::mutex> lock(s_lane_mutex);
        if (s_lane_scheduled) return;
        s_lane_scheduled = true;
    }
    if (TaskExecutor::Schedule(RunLane, TaskDomain::Network)) return;
    std::unique_ptr<PullJob> pull;
    {
        std::lock_guard<std::mutex> lock(s_lane_mutex);
        s_lane_scheduled = false;
        pull = std::move(s_pull);
        s_retry_at_us = esp_timer_get_time() + s_retry_gap_us;
    }
    Finish(pull, false, KosyncRemote{});
    PostponePushes();
}

/** Call with s_lane_mutex held. */
uint32_t EndPull(std::unique_ptr<PullJob>& dropped) {
    if (++s_pull_generation == 0) ++s_pull_generation;  // 0 means "not a pull"
    dropped = std::move(s_pull);
    if (s_pull_http != nullptr) s_pull_http->Cancel();  // thread-safe signal; the worker still owns the request
    return s_pull_generation;
}
}  // namespace

bool KosyncRequestPull(const std::string& book_path, std::function<void(bool, const KosyncRemote&)> done) {
    const KosyncConfig config = KosyncLoadConfig();
    if (!KosyncReady(config)) {
        return false;
    }
    std::unique_ptr<PullJob> dropped;
    uint32_t generation;
    {
        std::lock_guard<std::mutex> lock(s_lane_mutex);
        generation = EndPull(dropped);
    }
    Finish(dropped, false, KosyncRemote{});
    return TaskExecutor::Schedule([config, book_path, generation, done = std::move(done)] {
        auto pull = std::make_unique<PullJob>();
        pull->generation = generation;
        pull->path = book_path;
        pull->done = done;
        const auto current = [generation] { return generation == s_pull_generation; };
        {
            std::unique_lock<std::mutex> lock(s_lane_mutex);
            if (!current()) {
                lock.unlock();
                Finish(pull, false, KosyncRemote{});
                return;
            }
        }
        pull->hash = KosyncDocumentId(config, book_path);
        {
            std::lock_guard<std::mutex> lock(s_left_mutex);
            LoadLeft();
        }
        LoadUnsent();  // before the answer: it may be older than what was read here
        {
            std::lock_guard<std::mutex> lock(s_lane_mutex);
            if (!pull->hash.empty() && current()) s_pull = std::move(pull);
        }
        if (pull) {
            Finish(pull, false, KosyncRemote{});
            return;
        }
        KickLane();
    }, TaskDomain::Storage);
}

void KosyncCancelPull() {
    std::unique_ptr<PullJob> dropped;
    {
        std::lock_guard<std::mutex> lock(s_lane_mutex);
        EndPull(dropped);
    }
    Finish(dropped, false, KosyncRemote{});
}

int64_t KosyncLastPushTime(const std::string& path) {
    std::lock_guard<std::mutex> lock(s_lane_mutex);
    return path == s_push_path ? s_push_time : 0;
}

bool KosyncRequestPush(const std::string& book_path, int permille, int chapter_index,
                       std::function<void(bool)> done, bool only_if_connected, bool power_off) {
    const KosyncConfig config = KosyncLoadConfig();
    if (!KosyncReady(config) || book_path.empty()) return false;
    PushJob push;
    push.path = book_path;
    push.permille = std::clamp(permille, 0, 1000);
    push.chapter = chapter_index;
    push.time = static_cast<int64_t>(std::time(nullptr));
    push.match_filename = config.match_filename;
    push.only_if_connected = only_if_connected;
    push.done = std::move(done);
    return TaskExecutor::Schedule([config, push, power_off]() mutable {
        push.hash = KosyncDocumentId(config, push.path);
        if (push.hash.empty()) {
            Finish(push.done, false);
            return;
        }
        // The upload has to wait for Wi-Fi, or may not end before the power does.
        if (power_off || !KosyncNetworkConnected()) KeepUnsent(push);
        std::function<void(bool)> replaced;
        {
            std::lock_guard<std::mutex> lock(s_lane_mutex);
            auto it = std::find_if(s_pushes.begin(), s_pushes.end(),
                                   [&push](const auto& item) { return SameBook(push.path, push.hash, item); });
            if (it == s_pushes.end() && s_pushes.size() >= kMaxWaitingPushes) it = s_pushes.begin();
            if (it != s_pushes.end()) {
                replaced = std::move(it->done);
                s_pushes.erase(it);
            }
            s_pushes.push_back(std::move(push));
        }
        Finish(replaced, false);
        KickLane();
    }, TaskDomain::Storage);
}

void KosyncSendBookmarks(BookNotes book) {
    if (book.path.empty() || !KosyncSendsBookmarks(KosyncLoadConfig())) return;
    try {
        NotesJob job{std::make_shared<const BookNotes>(std::move(book)), false};
        std::lock_guard<std::mutex> lock(s_lane_mutex);
        const auto same = std::find_if(s_notes.begin(), s_notes.end(),
                                       [&job](const auto& item) { return item.book->path == job.book->path; });
        if (same != s_notes.end()) {
            s_notes.erase(same);
        } else if (s_notes.size() >= kMaxWaitingNotes) {
            s_notes.erase(s_notes.begin());
        }
        s_notes.push_back(std::move(job));
    } catch (const std::bad_alloc&) {
        ESP_LOGW(kTag, "operation=send_bookmarks result=no_memory");
        return;
    }
    KickLane();
}

void KosyncRetryPushes() {
    const auto waits = [](const auto& item) { return item.waiting; };
    {
        std::lock_guard<std::mutex> lock(s_lane_mutex);
        if (s_lane_scheduled || esp_timer_get_time() < s_retry_at_us ||
            (std::none_of(s_pushes.begin(), s_pushes.end(), waits) &&
             std::none_of(s_notes.begin(), s_notes.end(), waits))) {
            return;
        }
        RetryWaiting();
    }
    KickLane();
}
