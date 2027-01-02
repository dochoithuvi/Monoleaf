"""1.2.0 OPDS: entry point, credentials, safe replace and E-Ink friendly progress."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1] / "overlay/main"
client = (ROOT / "business/reader/monoleaf_opds.cc").read_text()
ui = (ROOT / "ui/home/monoleaf_opds_ui.cc").read_text()
landing = (ROOT / "ui/home/monoleaf_ui.cc").read_text()
home = (ROOT / "ui/home/home_minimal.cc").read_text()

# Library > Import > OPDS only; nothing new on Home.
assert 'LangString_IMPORT_OPDS' in landing and "ScreenNavigateTo(MonoleafOpds_Create)" in landing
assert "for(int i=0;i<4;++i)" in landing
assert "Opds" not in home and "opds" not in home

# Credentials: optional, sent only to the catalog's own origin; Digest for Calibre.
assert "ml_opds::UrlOrigin(url) == catalog_origin" in client
assert "has_login && same_origin" in client
assert "DigestAuthorization(http->GetResponseHeader(\"WWW-Authenticate\")" in client
assert "Username (optional)" in ui and "Password (optional)" in ui
# Plain HTTP is accepted (and is the default scheme for typed addresses).
assert 'url = "http://" + url;' in client

# Downloads: temporary file, size and EPUB (ZIP) checks, replace by name without losing both copies.
assert '"/.opds-download.part"' in client
assert 'std::memcmp(head, "PK\\x03\\x04", 4) != 0' in client
assert "written != length" in client
assert "std::rename(result.path.c_str(), backup.c_str())" in client
assert "std::rename(backup.c_str(), result.path.c_str());" in client  # rollback
assert "InvalidateBookLibraryCache();" in client
assert "text/html" in client  # login pages are never saved as books

# Browsing and downloading are separate lanes: leaving a page never cancels a download.
assert "OpdsCancel();  // a running download continues" in ui
assert "void OpdsCancelDownload()" in client and "CancelLane(kDownload)" in client

# Progress touches one label at most every 5 %.
assert "permille - last_permille >= 50" in ui
assert "RenderEntryRow(s.rows[i], entries[index]);" in ui.split("void ApplyProgress", 1)[1].split("struct DownloadDone", 1)[0]
# Results from an older request are ignored.
assert "result->generation != s_generation.load()" in ui
# Back from the list of catalogs is a step back: a new Import page would lead to this one again.
back = ui.split("void Back() {", 1)[1].split("\n}\n", 1)[0].split("if (s.loading)", 1)[0]
assert "ScreenNavigateBack();" in back and "MlOpenTab(" not in ui
print("PASS OPDS wiring")

# 1.2.1: no "|" cursor characters, password Show/Hide, saved books open on tap.
for name in ("ui/home/monoleaf_opds_ui.cc", "ui/home/monoleaf_library.cc", "ui/apps/settings/settings_kosync_tab.cc"):
    text = (ROOT / name).read_text()
    assert '+ "|"' not in text and '+"|"' not in text and "push_back('|')" not in text, name
assert "s.show_password = !s.show_password;" in ui
assert "show_password" in (ROOT / "ui/apps/settings/settings_kosync_tab.cc").read_text()
assert "BookScreen::CreateForPath(path)" in ui and "OnRowLongPress" in ui
assert 'TileCaption(lock,LangString_QUICK_TOUCH,w,caption_lane);' in (ROOT / "ui/common/widgets/screen_frontlight.cc").read_text()
print("PASS 1.2.1 input and OPDS refinements")

# 1.3.6: migrate only once; never overwrite an unread catalog list or
# recreate a user's deleted defaults on every screen open.
assert 'settings.GetInt("defaults_rev", 0)' in client
assert 'revision < kOpdsDefaultsRevision && !settings.ReadFailed()' in client
assert 'if (seed)' in client and 'OpdsMigrateCatalogs(out, revision)' in client
assert 'if (ok) ok = settings.SetInt("defaults_rev", kOpdsDefaultsRevision)' in client
print("PASS one-time default catalog migration guards")

# Out of memory in a worker: the screen still gets an answer and later downloads are not blocked.
import subprocess
import tempfile

feed_job = client[client.index("struct FeedJob {"):client.index("bool OpdsFetchFeed(")].rsplit("}  // namespace", 1)[0]
download_job = client[client.index("struct DownloadJob {"):client.index("bool OpdsDownload(const")].rsplit("}  // namespace", 1)[0]
source = r'''
#include <atomic>
#include <cassert>
#include <cstdint>
#include <functional>
#include <memory>
#include <new>
#include <string>
#define ESP_LOGE(...) ((void)0)
#define ESP_LOGW(tag, ...) (++warned, (void)tag)
static int warned = 0; static const char* kTag = "t";
struct OpdsCatalog {}; struct OpdsPage { bool ok = false; std::string error, url; };
struct OpdsDownloadResult { bool ok = false; std::string error; bool cancelled = false; };
namespace ml_opds { struct Entry {};
static std::string ParseOpenSearch(const std::string&, const std::string&) { return "t"; }
static std::string BuildSearchUrl(const std::string& s, const std::string& t) { return s + t; } }
enum { kBrowse }; enum class PowerNeed { OtaDownload }; struct PowerNeedHold { PowerNeedHold(PowerNeed) {} ~PowerNeedHold() {} };
struct Http { void Close() {} }; struct Response { std::unique_ptr<Http> http; std::string url; };
static Response Open(int, const OpdsCatalog&, const std::string&, const char*) { return {}; }
static bool ReadBody(int, Http&, std::string&, std::string&) { return true; }
static bool no_memory = true;
static OpdsPage FetchPage(const OpdsCatalog&, const std::string& url) { if (no_memory) throw std::bad_alloc(); return {true, "", url}; }
static OpdsDownloadResult DownloadNow(const OpdsCatalog&, const ml_opds::Entry&, const std::function<void(int, uint64_t)>&) {
    if (no_memory) { throw std::bad_alloc(); } return {true, "", false}; }
static std::atomic<bool> s_downloading{false};
''' + feed_job + download_job + r'''
int main() {
    int answers = 0; OpdsPage page; OpdsDownloadResult got;
    auto keep = [&](OpdsPage p) { ++answers; page = std::move(p); };
    FeedJob{{}, "u", {}, {}, {}, keep}(); assert(answers == 1 && !page.ok && !page.error.empty());
    s_downloading = true;
    DownloadJob{{}, {}, {}, [&](OpdsDownloadResult r) { ++answers; got = std::move(r); }}();
    assert(answers == 2 && !got.ok && !got.error.empty() && !s_downloading && warned == 1);  // the log says why
    no_memory = false;
    FeedJob{{}, "u", {}, {}, {}, keep}(); assert(page.ok && page.url == "u");
    FeedJob{{}, "u", "s=", {}, "x", keep}(); assert(page.ok && page.url == "s=x");
    FeedJob{{}, "u", {}, {}, "x", keep}(); assert(!page.ok && !page.error.empty() && answers == 5);
}
'''
with tempfile.TemporaryDirectory() as temp:
    cc, exe = Path(temp) / "opds.cc", Path(temp) / "opds"
    cc.write_text(source)
    subprocess.run(["g++", "-std=c++17", "-Wall", str(cc), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
redirect = client[client.index("url = ml_opds::ResolveUrl(url, location);"):]
assert "digest.clear();" in redirect[:250] and "digest_tried = false;" in redirect[:250]
print("PASS OPDS jobs always answer; a redirect may be challenged again")
