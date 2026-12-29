/**
 * @file monoleaf_opds.cc
 * @brief OPDS catalogs (NVS), feed requests and downloads into the Library.
 */
#include "business/reader/monoleaf_opds.h"
#include "business/reader/monoleaf_opds_defaults.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <sys/stat.h>
#include <unistd.h>

#include <esp_app_desc.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_random.h>

#include "boards/common/board/board.h"
#include "boards/common/storage/SdCardManager.hpp"
#include "business/reader/book_library.h"
#include "boards/common/storage/sd_access.h"
#include "infra/storage/sd_paths.h"
#include "infra/storage/settings.h"
#include "sysmgmt/power/policy/power_policy.h"
#include "sysmgmt/tasks/task_executor.h"

static constexpr const char* kTag = "MlOpds";
static constexpr const char* kNamespace = "ml_opds";
static constexpr int kNetworkWaitMs = 12000;
static constexpr int kRequestTimeoutMs = 20000;
static constexpr int kMaxRedirects = 5;
static constexpr size_t kMaxFeedBytes = 2 * 1024 * 1024;
static constexpr uint64_t kMaxBookBytes = 400ull * 1024 * 1024;
static constexpr size_t kCopyBuffer = 8 * 1024;

namespace {

// Two independent lanes: browsing (feeds, search) and one download. Leaving a page
// cancels browsing; a download keeps going until it finishes or is cancelled.
enum Lane { kBrowse = 0, kDownload = 1 };
std::atomic<bool> s_cancel[2] = {false, false};
std::atomic<bool> s_downloading{false};
std::mutex s_active_mutex;
Http* s_active[2] = {nullptr, nullptr};  // requests in flight, for cancellation

struct ActiveRequest {
    ActiveRequest(Lane lane, Http* http) : lane_(lane) {
        std::lock_guard<std::mutex> lock(s_active_mutex);
        s_active[lane_] = http;
    }
    ~ActiveRequest() {
        std::lock_guard<std::mutex> lock(s_active_mutex);
        s_active[lane_] = nullptr;
    }
    Lane lane_;
};

void CancelLane(Lane lane) {
    s_cancel[lane].store(true);
    std::lock_guard<std::mutex> lock(s_active_mutex);
    if (s_active[lane] != nullptr) {
        s_active[lane]->Cancel();
    }
}

std::string Key(const char* prefix, int index) {
    char key[8];
    std::snprintf(key, sizeof(key), "%s%d", prefix, index);
    return key;
}

std::string UserAgent() {
    const esp_app_desc_t* app = esp_app_get_description();
    return std::string("Monoleaf/") + (app ? app->version : "1") + " (Metalio E-Ink 4 Plus; OPDS 1.2)";
}

/** One open response; follows redirects and keeps credentials on the catalog's origin. */
struct Response {
    std::unique_ptr<Http> http;
    int status = 0;
    std::string url;  // final URL
    std::string error;
};

Response Open(Lane lane, const OpdsCatalog& catalog, std::string url, const char* accept) {
    Response r;
    auto& board = Board::GetInstance();
    if (board.IsWifiConfigMode() || !board.EnsureNetworkReady(kNetworkWaitMs)) {
        r.error = "Wi-Fi is not connected. Connect in Settings › Connections › Wi-Fi and try again.";
        return r;
    }
    auto* network = board.GetNetwork();
    if (network == nullptr) {
        r.error = "Wi-Fi is not available.";
        return r;
    }
    const std::string catalog_origin = ml_opds::UrlOrigin(catalog.url);
    const bool has_login = !catalog.username.empty() || !catalog.password.empty();
    std::string digest;      // answer to a Digest challenge (Calibre over plain HTTP)
    bool digest_tried = false;
    for (int hop = 0; hop <= kMaxRedirects; ++hop) {
        if (s_cancel[lane].load()) {
            r.error = "Cancelled.";
            return r;
        }
        if (url.rfind("http://", 0) != 0 && url.rfind("https://", 0) != 0) {
            r.error = "Only http:// and https:// addresses are supported.";
            return r;
        }
        auto http = network->CreateHttp(0);
        if (!http) {
            r.error = "Could not start a network request.";
            return r;
        }
        http->SetTimeout(kRequestTimeoutMs);
        http->SetHeader("Accept", accept);
        http->SetHeader("User-Agent", UserAgent());
        const bool same_origin = ml_opds::UrlOrigin(url) == catalog_origin;
        if (has_login && same_origin) {
            http->SetHeader("Authorization", !digest.empty() ? digest :
                                             "Basic " + ml_opds::Base64(catalog.username + ":" + catalog.password));
        }
        bool opened = false;
        {
            ActiveRequest active(lane, http.get());
            opened = http->Open("GET", url);
        }
        if (!opened) {
            r.error = s_cancel[lane].load() ? "Cancelled." : "Could not reach the server. Check the address and that it is on this network.";
            return r;
        }
        const int status = http->GetStatusCode();
        if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
            const std::string location = http->GetResponseHeader("Location");
            http->Close();
            if (location.empty()) {
                r.error = "The server redirected without an address.";
                return r;
            }
            url = ml_opds::ResolveUrl(url, location);
            digest.clear();  // the answer was for the old address; the new one may ask again
            digest_tried = false;
            ESP_LOGI(kTag, "operation=open redirect status=%d", status);
            continue;
        }
        if (status == 401 && has_login && same_origin && !digest_tried) {
            char cnonce[17];
            std::snprintf(cnonce, sizeof(cnonce), "%08lx%08lx", static_cast<unsigned long>(esp_random()),
                          static_cast<unsigned long>(esp_random()));
            digest = ml_opds::DigestAuthorization(http->GetResponseHeader("WWW-Authenticate"), catalog.username,
                                                  catalog.password, "GET", url, cnonce);
            http->Close();
            digest_tried = true;
            if (!digest.empty()) {
                --hop;  // same request again, now answering the challenge
                continue;
            }
            r.status = status;
            r.url = url;
            r.error = "Sign-in failed. Check the username and password.";
            return r;
        }
        r.status = status;
        r.url = url;
        if (status == 401 || (status == 403 && has_login)) {
            r.error = has_login ? "Sign-in failed. Check the username and password." :
                                  "This catalog needs a username and password.";
        } else if (status == 403) {
            // Not always a missing login: some servers refuse everything that is not a web browser.
            r.error = "The server refused this request (403). It may need a username and password.";
        } else if (status == 404) {
            r.error = "Not found on the server (404). Check the address.";
        } else if (status < 200 || status >= 300) {
            char text[48];
            std::snprintf(text, sizeof(text), "The server answered with an error (%d).", status);
            r.error = text;
        }
        if (!r.error.empty()) {
            http->Close();
            return r;
        }
        r.http = std::move(http);
        return r;
    }
    r.error = "Too many redirects.";
    return r;
}

/** Read a whole small body with an upper bound. */
bool ReadBody(Lane lane, Http& http, std::string& out, std::string& error) {
    out.clear();
    const size_t declared = http.GetBodyLength();
    if (declared > kMaxFeedBytes) {
        error = "This catalog page is too large to show.";
        return false;
    }
    if (declared > 0) {
        out.reserve(declared);
    }
    char buffer[2048];
    for (;;) {
        if (s_cancel[lane].load()) {
            error = "Cancelled.";
            return false;
        }
        int n = 0;
        {
            ActiveRequest active(lane, &http);
            n = http.Read(buffer, sizeof(buffer));
        }
        if (n < 0) {
            error = s_cancel[lane].load() ? "Cancelled." : "The connection was interrupted.";
            return false;
        }
        if (n == 0) {
            break;
        }
        if (out.size() + static_cast<size_t>(n) > kMaxFeedBytes) {
            error = "This catalog page is too large to show.";
            return false;
        }
        out.append(buffer, static_cast<size_t>(n));
    }
    if (declared > 0 && out.size() != declared) {
        error = "The connection was interrupted.";
        return false;
    }
    return true;
}

constexpr const char* kAcceptFeed =
    "application/atom+xml;profile=opds-catalog, application/atom+xml;q=0.9, application/xml;q=0.8, */*;q=0.5";

OpdsPage FetchPage(const OpdsCatalog& catalog, const std::string& url) {
    OpdsPage page;
    PowerNeedHold network_hold(PowerNeed::OtaDownload);
    const Lane lane = kBrowse;
    Response r = Open(lane, catalog, url, kAcceptFeed);
    page.url = r.url.empty() ? url : r.url;
    if (!r.http) {
        page.error = r.error;
        return page;
    }
    std::string body;
    std::string error;
    const bool read = ReadBody(lane, *r.http, body, error);
    r.http->Close();
    if (!read) {
        page.error = error;
        return page;
    }
    if (!ml_opds::ParseFeed(body, page.url, page.feed, &error)) {
        page.error = error;
        return page;
    }
    page.ok = true;
    ESP_LOGI(kTag, "operation=feed entries=%u bytes=%u", static_cast<unsigned>(page.feed.entries.size()),
             static_cast<unsigned>(body.size()));
    return page;
}

bool Exists(const std::string& path) {
    struct stat st {};
    return stat(path.c_str(), &st) == 0;
}

}  // namespace

/* ---------- catalogs ---------- */

std::vector<OpdsCatalog> OpdsLoadCatalogs() {
    std::vector<OpdsCatalog> out;
    bool seed = false;
    int revision = 0;
    {
        Settings settings(kNamespace, false);
        const int count = std::clamp<int>(settings.GetInt("count", 0), 0, kOpdsMaxCatalogs);
        revision = settings.GetInt("defaults_rev", 0);
        for (int i = 0; i < count; ++i) {
            OpdsCatalog c;
            c.name = settings.GetString(Key("n", i));
            c.url = settings.GetString(Key("u", i));
            c.username = settings.GetString(Key("l", i));
            c.password = settings.GetString(Key("p", i));
            if (!c.url.empty()) out.push_back(std::move(c));
        }
        // Never seed over a failed NVS read or overwrite user catalogs.
        seed = revision < kOpdsDefaultsRevision && !settings.ReadFailed();
    }
    if (seed) {
        OpdsMigrateCatalogs(out, revision);
        if (!OpdsSaveCatalogs(out)) ESP_LOGW(kTag, "Default catalog migration not saved");
    }
    return out;
}

bool OpdsSaveCatalogs(const std::vector<OpdsCatalog>& catalogs) {
    Settings settings(kNamespace, true);
    const int count = std::min<int>(catalogs.size(), kOpdsMaxCatalogs);
    bool ok = settings.SetInt("count", count);
    for (int i = 0; i < kOpdsMaxCatalogs; ++i) {
        if (i < count) {
            ok = settings.SetString(Key("n", i), catalogs[i].name) && ok;
            ok = settings.SetString(Key("u", i), catalogs[i].url) && ok;
            ok = settings.SetString(Key("l", i), catalogs[i].username) && ok;
            ok = settings.SetString(Key("p", i), catalogs[i].password) && ok;
        } else {
            for (const char* prefix : {"n", "u", "l", "p"}) {
                ok = settings.EraseKey(Key(prefix, i)) && ok;
            }
        }
    }
    // A successfully saved empty list is intentional; deleted presets stay
    // deleted. Mark migration only after all catalog writes succeeded.
    if (ok) ok = settings.SetInt("defaults_rev", kOpdsDefaultsRevision);
    return settings.Commit() && ok;
}

std::string OpdsNormalizeUrl(std::string url) {
    while (!url.empty() && (url.back() == ' ' || url.back() == '\n')) {
        url.pop_back();
    }
    size_t lead = 0;
    while (lead < url.size() && url[lead] == ' ') {
        ++lead;
    }
    url.erase(0, lead);
    if (!url.empty() && url.find("://") == std::string::npos) {
        url = "http://" + url;  // home servers: plain HTTP on the LAN is the common case
    }
    return url;
}

std::string OpdsCatalogLabel(const OpdsCatalog& catalog) {
    if (!catalog.name.empty()) {
        return catalog.name;
    }
    std::string origin = ml_opds::UrlOrigin(catalog.url);
    const size_t scheme = origin.find("://");
    return scheme == std::string::npos ? catalog.url : origin.substr(scheme + 3);
}

/* ---------- feeds ---------- */

namespace {

// Named jobs instead of lambdas: std::function keeps RTTI names, and lambda names
// nested in these signatures are long. Short names keep the OTA app small.
struct FeedJob {
    OpdsCatalog catalog;
    std::string url;
    std::string search;       // template, or empty
    std::string description;  // OpenSearch document, or empty
    std::string terms;        // non-empty: this is a search
    std::function<void(OpdsPage)> done;

    void operator()() {
        OpdsPage page;
        try {
            page = Fetch();
        } catch (const std::bad_alloc&) {
            // Without an answer the screen would stay on "Loading…".
            ESP_LOGE(kTag, "operation=browse result=no_memory");
            page = OpdsPage{};
            page.error = "Not enough memory. Try again.";
        }
        done(std::move(page));
    }

    OpdsPage Fetch() {
        if (terms.empty()) {
            return FetchPage(catalog, url);
        }
        if (search.empty() && !description.empty()) {
            PowerNeedHold network_hold(PowerNeed::OtaDownload);
            Response r = Open(kBrowse, catalog, description, "application/opensearchdescription+xml, */*;q=0.5");
            if (r.http) {
                std::string body, error;
                if (ReadBody(kBrowse, *r.http, body, error)) {
                    search = ml_opds::ParseOpenSearch(body, r.url);
                }
                r.http->Close();
            }
        }
        if (search.empty()) {
            OpdsPage page;
            page.error = "This catalog does not offer search.";
            return page;
        }
        return FetchPage(catalog, ml_opds::BuildSearchUrl(search, terms));
    }
};

}  // namespace

bool OpdsFetchFeed(const OpdsCatalog& catalog, const std::string& url, std::function<void(OpdsPage)> done) {
    s_cancel[kBrowse].store(false);
    return TaskExecutor::Schedule(FeedJob{catalog, url, {}, {}, {}, std::move(done)}, TaskDomain::NetworkIo);
}

bool OpdsSearch(const OpdsCatalog& catalog, const ml_opds::Feed& feed, const std::string& terms,
                std::function<void(OpdsPage)> done) {
    if (terms.empty()) {
        return false;
    }
    s_cancel[kBrowse].store(false);
    return TaskExecutor::Schedule(
        FeedJob{catalog, {}, feed.search_template, feed.search_description, terms, std::move(done)},
        TaskDomain::NetworkIo);
}

/* ---------- downloads ---------- */

namespace {

OpdsDownloadResult DownloadNow(const OpdsCatalog& catalog, const ml_opds::Entry& entry,
                               const std::function<void(int, uint64_t)>& progress) {
    OpdsDownloadResult result;
    PowerNeedHold network_hold(PowerNeed::OtaDownload);
    if (!SdCardManager::GetInstance().IsMounted()) {
        result.error = "The memory card is not available.";
        return result;
    }
    const char* accept = entry.format == ml_opds::Format::Text ? "text/plain, */*;q=0.5" :
                                                                 "application/epub+zip, */*;q=0.5";
    const Lane lane = kDownload;
    Response r = Open(lane, catalog, entry.acq_href, accept);
    if (!r.http) {
        result.cancelled = s_cancel[lane].load();
        result.error = r.error;
        return result;
    }
    Http& http = *r.http;
    const std::string type = http.GetResponseHeader("Content-Type");
    ESP_LOGI(kTag, "operation=download status=%d type=%s length=%u", r.status, type.c_str(),
             static_cast<unsigned>(http.GetBodyLength()));
    if (type.find("atom+xml") != std::string::npos || type.find("opds") != std::string::npos) {
        http.Close();
        result.error = "This link opens a catalog page, not a book file.";
        return result;
    }
    if (entry.format == ml_opds::Format::Epub && (type.find("text/html") != std::string::npos ||
                                                  type.find("application/xhtml") != std::string::npos)) {
        http.Close();
        result.error = "The server sent a web page instead of the book (sign-in or a confirmation page).";
        return result;
    }
    const uint64_t length = http.GetBodyLength();
    if (length > kMaxBookBytes) {
        http.Close();
        result.error = "This book is too large for the device.";
        return result;
    }
    result.file_name = ml_opds::DownloadFileName(http.GetResponseHeader("Content-Disposition"), r.url, entry.title,
                                                 entry.author, entry.format);
    mkdir(SD_APP_ROOT, 0775);
    mkdir(SD_PATH_BOOKS, 0775);
    const std::string folder = SD_PATH_BOOKS;
    result.path = folder + "/" + result.file_name;
    const std::string part = folder + "/.opds-download.part";
    if (result.path.size() + 8 >= SD_FILE_PATH_CAPACITY) {
        http.Close();
        result.error = "The file name is too long for the memory card.";
        return result;
    }

    // PSRAM first: the card driver copies through its own internal buffer, and the connection needs the internal RAM.
    std::unique_ptr<char, decltype(&heap_caps_free)> buffer(
        static_cast<char*>(heap_caps_malloc(kCopyBuffer, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)), heap_caps_free);
    if (!buffer) {
        buffer.reset(static_cast<char*>(heap_caps_malloc(kCopyBuffer, MALLOC_CAP_DEFAULT)));
    }
    if (!buffer) {
        http.Close();
        result.error = "Not enough memory to download.";
        return result;
    }
    std::FILE* file = std::fopen(part.c_str(), "wb");
    if (file == nullptr) {
        http.Close();
        result.error = "Could not write to the memory card.";
        ESP_LOGW(kTag, "operation=download stage=open errno=%d", errno);
        return result;
    }
    uint64_t written = 0;
    uint64_t reported = 0;
    unsigned char head[4] = {};
    bool failed = false;
    for (;;) {
        if (s_cancel[lane].load()) {
            result.cancelled = true;
            result.error = "Download cancelled.";
            failed = true;
            break;
        }
        int n = 0;
        {
            ActiveRequest active(lane, &http);
            n = http.Read(buffer.get(), kCopyBuffer);
        }
        if (n < 0) {
            result.cancelled = s_cancel[lane].load();
            result.error = result.cancelled ? "Download cancelled." : "The connection was interrupted.";
            failed = true;
            break;
        }
        if (n == 0) {
            break;
        }
        if (written < sizeof(head)) {
            std::memcpy(head + written, buffer.get(), std::min<size_t>(sizeof(head) - written, static_cast<size_t>(n)));
        }
        if (written + static_cast<uint64_t>(n) > kMaxBookBytes ||
            std::fwrite(buffer.get(), 1, static_cast<size_t>(n), file) != static_cast<size_t>(n)) {
            result.error = written + n > kMaxBookBytes ? "This book is too large for the device." :
                                                         "The memory card is full or not writable.";
            failed = true;
            break;
        }
        written += static_cast<uint64_t>(n);
        if (progress && (written - reported >= 32 * 1024 || (length && written == length))) {
            reported = written;
            progress(length ? static_cast<int>(std::min<uint64_t>(1000, written * 1000 / length)) : -1, written);
        }
    }
    http.Close();
    if (!failed && (std::fflush(file) != 0 || fsync(fileno(file)) != 0)) {
        result.error = "The memory card is full or not writable.";
        failed = true;
    }
    std::fclose(file);
    if (!failed && length && written != length) {
        result.error = "The download was incomplete. Try again.";
        failed = true;
    }
    if (!failed && written == 0) {
        result.error = "The server sent an empty file.";
        failed = true;
    }
    // An EPUB is a ZIP: reject error pages saved under a book name.
    if (!failed && entry.format == ml_opds::Format::Epub && std::memcmp(head, "PK\x03\x04", 4) != 0) {
        result.error = "The server did not send an EPUB file.";
        failed = true;
    }
    if (failed) {
        std::remove(part.c_str());
        return result;
    }

    // Replace a book with the same name without ever losing both copies. The card is not handed to USB or unmounted
    // between these steps.
    SdAccessTransaction commit;
    if (!commit) {
        std::remove(part.c_str());
        result.error = "The memory card is in use. Try again.";
        return result;
    }
    const std::string backup = folder + "/.opds-replaced.old";
    std::remove(backup.c_str());
    result.replaced = Exists(result.path);
    if (result.replaced && std::rename(result.path.c_str(), backup.c_str()) != 0) {
        std::remove(part.c_str());
        result.error = "The existing book is in use and could not be replaced.";
        return result;
    }
    if (std::rename(part.c_str(), result.path.c_str()) != 0) {
        ESP_LOGW(kTag, "operation=download stage=commit errno=%d", errno);
        if (result.replaced) {
            std::rename(backup.c_str(), result.path.c_str());
        }
        std::remove(part.c_str());
        result.error = "Could not save the book on the memory card.";
        return result;
    }
    if (result.replaced) {
        std::remove(backup.c_str());
    }
    InvalidateBookLibraryCache();
    result.ok = true;
    ESP_LOGI(kTag, "operation=download result=ok bytes=%llu replaced=%d", static_cast<unsigned long long>(written),
             result.replaced);
    return result;
}

struct DownloadJob {
    OpdsCatalog catalog;
    ml_opds::Entry entry;
    std::function<void(int, uint64_t)> progress;
    std::function<void(OpdsDownloadResult)> done;

    void operator()() {
        OpdsDownloadResult result;
        try {
            result = DownloadNow(catalog, entry, progress);
        } catch (const std::bad_alloc&) {
            // Without this the flag below would block every later download until a restart.
            ESP_LOGE(kTag, "operation=download result=no_memory");
            result = OpdsDownloadResult{};
            result.error = "Not enough memory. Try again.";
        }
        if (!result.ok && !result.cancelled) {
            ESP_LOGW(kTag, "operation=download result=failed reason=%s", result.error.c_str());  // our own words, no address
        }
        s_downloading.store(false);
        done(std::move(result));
    }
};

}  // namespace

bool OpdsDownload(const OpdsCatalog& catalog, const ml_opds::Entry& entry,
                  std::function<void(int permille, uint64_t bytes)> progress,
                  std::function<void(OpdsDownloadResult)> done) {
    if (entry.acq_href.empty() || entry.format == ml_opds::Format::None) {
        return false;
    }
    if (s_downloading.exchange(true)) {
        return false;
    }
    s_cancel[kDownload].store(false);
    const bool scheduled =
        TaskExecutor::Schedule(DownloadJob{catalog, entry, std::move(progress), std::move(done)}, TaskDomain::Transfer);
    if (!scheduled) {
        s_downloading.store(false);
    }
    return scheduled;
}

void OpdsCancel() {
    CancelLane(kBrowse);
}

void OpdsCancelDownload() {
    CancelLane(kDownload);
}

bool OpdsDownloadBusy() {
    return s_downloading.load();
}

