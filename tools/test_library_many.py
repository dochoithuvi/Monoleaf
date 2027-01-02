"""A library of up to 5,000 books: same order, groups and search results as before, each from keys that are made once."""
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1] / "overlay/main"
library = (ROOT / "ui/home/monoleaf_library.cc").read_text(encoding="utf-8")


def cut(start, end):
    return library[library.index(start):library.index(end, library.index(start))]


assert "constexpr int kMaxBooks = 5000;" in library
# The list is kept once when it is long, and the memory of a prepared one is free for a book opened from Home.
create = library[library.index("lv_obj_t* MonoleafLibrary_Create() {"):]
assert "if (s_ready.books.size() > kLightBooks) s.all = std::move(s_ready.books);" in create
home = (ROOT / "ui/home/home_minimal.cc").read_text(encoding="utf-8")
assert re.search(r"OpenPendingAsync\(void\*\) \{\s*MonoleafLibrary_MakeRoomForBook\(\);", home)
# More books on the card than in the list is said, and not only cut off.
assert "result->more = limits.more;" in library and "LangString_LIBRARY_MORE_FMT" in cut("static void TellMoreBooks()", "static void LogCoversSeen()")

source = r'''
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <map>
#include <mutex>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>
#include "monoleaf_library_groups.h"
#define ESP_LOGI(...) ((void)0)
#define SD_PATH_BOOKS "/sdcard/metalio/e-ink/books"
struct Book { std::string path, title, author; bool indexed = true; bool checked = false; int progress_x10 = -2; };
static int64_t esp_timer_get_time() { return 0; }
enum class BookFormat { kTxt, kEpub };
static BookFormat DetectFormatByPath(const char* p) { const std::string s = p; return s.ends_with(".epub") ? BookFormat::kEpub : BookFormat::kTxt; }
struct BookSession { struct ProgressPeek { int progress_x10 = 0; }; };
static bool BookProgressCacheTryGet(const char* p, BookSession::ProgressPeek& o) { o.progress_x10 = 300; return std::hash<std::string>{}(p) % 50 == 0; }
static bool IsReading(int x) { return x > 0 && x < 995; }
static struct { bool screen = true; std::vector<Book*> books; std::vector<Book> all; std::vector<ml_library::Group> groups;
    std::string query, group_key; int filter = 0, reading_count = 0, shown_books = 0, shown_reading = 0; } s;
static bool GroupList() { return s.filter != 0 && s.group_key.empty(); }
static bool GroupsPending() { return false; }
LOWER
SORT
GROUPFOR
KEY
FILTER
}
// As 1.9.5 did it.
namespace before {
static std::string SearchKey(const std::string& text) { return ::SearchKey(text); }
static void SortBooks(const std::vector<std::string>& recent, std::vector<Book>& books) {
    auto rank = [&](const std::string& path) { return std::find(recent.begin(), recent.end(), path) - recent.begin(); };
    std::sort(books.begin(), books.end(), [&](const Book& a, const Book& b) {
        const long ra = rank(a.path), rb = rank(b.path);
        if (ra != rb) return ra < rb;
        return Lower(a.title) < Lower(b.title);
    });
}
static void AddGroup(std::vector<ml_library::Group>& groups, ml_library::Group group) {
    auto it = std::find_if(groups.begin(), groups.end(), [&](const auto& g) { return g.key == group.key; });
    if (it == groups.end()) { group.count = 1; groups.push_back(std::move(group)); return; }
    ++it->count;
    if (!group.cover_path.empty() && (it->cover_path.empty() || group.cover_sort_key < it->cover_sort_key)) {
        it->cover_path = group.cover_path; it->cover_sort_key = group.cover_sort_key;
    }
}
static void Filter(std::vector<std::string>& paths, std::vector<ml_library::Group>& groups) {
    const auto query = SearchKey(s.query);
    std::vector<std::pair<std::string, std::string>> found;
    for (const auto& b : s.all) {
        const auto title = SearchKey(b.title), author = SearchKey(b.author), path = SearchKey(b.path);
        if (!query.empty() && title.find(query) == std::string::npos && author.find(query) == std::string::npos &&
            path.find(query) == std::string::npos) continue;
        if (s.filter) {
            auto group = GroupFor(b);
            if (GroupList()) {
                if (b.path.ends_with(".epub")) group.cover_path = b.path, group.cover_sort_key = title;
                AddGroup(groups, group);
                continue;
            }
            if (group.key != s.group_key) continue;
        }
        found.push_back({title, b.path});
    }
    std::sort(groups.begin(), groups.end(), [](const auto& a, const auto& b) {
        if ((a.key == "U") != (b.key == "U")) return b.key == "U";
        return ml_library::Fold(a.label) < ml_library::Fold(b.label);
    });
    if (s.filter) std::stable_sort(found.begin(), found.end(), [](auto& a, auto& b) { return a.first < b.first; });
    for (auto& f : found) paths.push_back(f.second);
}
}
static std::mt19937 rng(5);
static int Pick(int n) { return static_cast<int>(rng() % n); }
static std::vector<Book> Card(int n) {
    static const char* words[] = {"The", "the", "Đất", "rừng", "Phương", "NAM", "Élan", "война", "и", "мир", "三体", "Ähre", "Kafka", "on", "Shore", "\xff"};
    std::vector<Book> books;
    for (int i = 0; i < n; ++i) {
        std::string title = words[Pick(16)];
        for (int k = Pick(3); k > 0; --k) title += std::string(" ") + words[Pick(16)];  // many equal titles
        std::string folder = Pick(3) ? "/Dir" + std::to_string(Pick(n / 20 + 1)) : Pick(2) ? "/dir1" : "";
        std::string author = Pick(9) ? std::string(words[Pick(16)]) + " Author" + std::to_string(Pick(n / 2 + 1)) : Pick(2) ? "" : "unknown";
        if (!Pick(4)) author = "  " + Lower(author);
        books.push_back({SD_PATH_BOOKS + folder + "/" + title + std::to_string(i) + (Pick(12) ? ".epub" : ".txt"), title, author});
    }
    return books;
}
static bool Same(const std::vector<Book>& a, const std::vector<Book>& b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](auto& x, auto& y) { return x.path == y.path && x.title == y.title && x.author == y.author; });
}
static int Check() {
    std::vector<std::string> paths;
    std::vector<ml_library::Group> groups;
    before::Filter(paths, groups);
    ApplyFilter();
    assert(s.groups.size() == groups.size() && s.books.size() == paths.size());
    for (size_t i = 0; i < groups.size(); ++i)
        assert(s.groups[i].key == groups[i].key && s.groups[i].label == groups[i].label && s.groups[i].count == groups[i].count &&
               s.groups[i].cover_path == groups[i].cover_path);
    for (size_t i = 0; i < paths.size(); ++i) assert(s.books[i]->path == paths[i]);
    return static_cast<int>(groups.size() + paths.size());
}
int main() {
    for (int n : {0, 1, 2, 15, 16, 17, 40, 300, 2000, 2800, 5000}) {
        auto books = Card(n);
        std::vector<std::string> recent{"/gone.epub"};
        for (int i = 0; i < std::min(n, 12); ++i) recent.push_back(books[Pick(n)].path);  // some twice
        auto old = books;
        before::SortBooks(recent, old);
        SortBooks(recent, books);
        assert(Same(books, old));
        s.all = books;
        int found = 0;
        for (const char* query : {"", "the", "dat", "author1", "dir1", "мир", "三", "nowhere"}) {
            s.query = query;
            for (s.filter = 0; s.filter < 3; ++s.filter) {
                s.group_key.clear();
                found += Check();
                if (!s.filter || s.groups.empty()) continue;
                const auto groups = s.groups;
                for (size_t k : {size_t(0), groups.size() / 2, groups.size() - 1}) { s.group_key = groups[k].key; Check(); }
            }
        }
        assert(found >= n);
    }
    for (const char* text : {"Đất rừng", "ưỹ", "ÀỸ", "\u1eff\u0300x", "Ö", "中\xe4", "\xc3"}) (void)SearchKey(text);
    assert(SearchKey("ĐẤT Ưỹ ÀỸ Ö") == "dat uy ay Ö");
}
'''
filter_ = cut("static void ApplyFilter(){", "    if(s.one){\n        // The chosen list is bold;")
source = (source.replace("LOWER", cut("static std::string Lower(", "// What the walk may not go on for."))
          .replace("SORT", cut("static void SortBooks(", "// The books on the card with"))
          .replace("GROUPFOR", cut("static ml_library::Group GroupFor(", "\n"))
          .replace("KEY", cut("static std::string SearchKey(", "static void ApplyFilter(){"))
          .replace("FILTER", filter_, 1))
with tempfile.TemporaryDirectory() as tmp:
    (Path(tmp) / "t.cc").write_text("constexpr const char* kTag=\"\";\n" + source, encoding="utf-8")
    subprocess.run(["c++", "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-unused-but-set-variable", "-Wno-unused-variable",
                    "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-I", str(ROOT / "business/reader"),
                    str(Path(tmp) / "t.cc"), "-o", str(Path(tmp) / "t")], check=True)
    subprocess.run([str(Path(tmp) / "t")], check=True)
print("PASS library of many books: order, groups, covers of groups and search as in 1.9.5, up to 5,000 books")
