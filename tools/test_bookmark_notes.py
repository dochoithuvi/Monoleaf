"""The Markdown file with the bookmarks of a book: format, names, safe writing. The real code on a folder of the host."""
from pathlib import Path
import os
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1] / "overlay/main"
STUBS = {
    "esp_log.h": "#pragma once\n#define ESP_LOGW(tag, ...) ((void)(tag), ++warnings)\ninline int warnings = 0;\n",
    "boards/common/storage/sd_access.h": "#pragma once\ninline bool card = true;\n"
        "struct SdAccessTransaction { explicit operator bool() const { return card; } };\n",
    "infra/storage/sd_paths.h": "#pragma once\n#include <sys/stat.h>\n#define SD_PATH_BOOKS SD_MOUNT_POINT \"/metalio/e-ink/books\"\n"
        "inline int SdEnsureDir(const char* p) { struct stat s; return !stat(p, &s) || !mkdir(p, 0777); }\n",
    "infra/storage/sd_file_commit.h": "#pragma once\n#include <cstdio>\n#include <string>\nenum class SdCommitResult { Ok, Failed };\n"
        "inline bool commit_ok = true;\n"
        "inline SdCommitResult SdCommitFile(const std::string& a, const std::string& b, bool overwrite) {\n"
        "    return overwrite && commit_ok && !std::rename(a.c_str(), b.c_str()) ? SdCommitResult::Ok : SdCommitResult::Failed; }\n",
    "sysmgmt/tasks/task_executor.h": "#pragma once\n#include <functional>\nenum class TaskDomain { Storage };\n"
        "struct TaskExecutor { static bool Schedule(std::function<void()> f, TaskDomain) { f(); return true; } };\n",
}
PROGRAM = r'''
#include "business/reader/monoleaf_bookmark_notes.cc"
#include <cassert>
using namespace book_notes;
int main() {
    const std::string books = SD_PATH_BOOKS;
    // One file per book, also for two books of the same name in two folders.
    assert(FileName(books + "/Truyện Kiều.epub", books) == "Truyện Kiều.epub.md");
    assert(FileName(books + "/Series/1.epub", books) == "Series - 1.epub.md");
    std::string a, b;
    for (int i = 0; i < 100; ++i) a += "ề";
    b = a + "2";
    a += "1";
    const auto x = FileName(books + "/" + a, books), y = FileName(books + "/" + b, books);
    assert(x != y && x.size() < 240 && x.compare(0, 198, a, 0, 198) == 0 && x[198] == '~');  // no half character
    assert(Utf8Head("ề", 2).empty() && Utf8Head("aề", 4) == "aề");

    BookNotes book{books + "/B.epub", "Một\ncuốn", "Tác giả", {
        {1, 0, 0, 5, "", "no clock, no page"},
        {2, 2, 4, 1700000000, "Chương 3", "dòng một\ndòng \"hai\""},
        {3, 2, 6, 1700000060, "Chương 3", "same chapter"}}};
    BookNotesSave(book);
    // One is removed: the file is written anew. A failed write keeps the last good one and leaves nothing behind.
    book.notes.erase(book.notes.begin());
    commit_ok = false; BookNotesSave(book); commit_ok = true;
    assert(warnings == 1);
    card = false; BookNotesSave(book); card = true;
    assert(warnings == 2);
    BookNotes other = book;
    other.path = books + "/C.epub"; BookNotesSave(other);
    other.notes.erase(other.notes.begin()); BookNotesSave(other);
    // The last one is removed: no empty file stays, and removing it again is no failure.
    other.path = books + "/D.epub"; BookNotesSave(other);
    other.notes.clear(); BookNotesSave(other); BookNotesSave(other);
    BookNotesSave({});  // there was no memory for the text
    assert(warnings == 2);
}
'''
with tempfile.TemporaryDirectory() as tmp:
    d = Path(tmp)
    for name, text in STUBS.items():
        (d / name).parent.mkdir(parents=True, exist_ok=True)
        (d / name).write_text(text)
    card = d / "card"
    card.mkdir()
    (d / "test.cc").write_text(PROGRAM)
    subprocess.run(["g++", "-std=c++20", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-Wall", "-Wextra", "-Werror",
                    f'-DSD_MOUNT_POINT="{card}"', "-I", str(d), "-I", str(ROOT), str(d / "test.cc"), "-o", str(d / "test")], check=True)
    subprocess.run([str(d / "test")], check=True, env={**os.environ, "TZ": "Asia/Ho_Chi_Minh"})
    assert sorted(p.name for p in (card / "Bookmarks").iterdir()) == ["B.epub.md", "C.epub.md"]
    assert (card / "Bookmarks/B.epub.md").read_text() == (
        "# Một cuốn\n\nTác giả\n\n"
        "## Chapter 1\n\n> no clock, no page\n\n"
        "## Chương 3\n\nPage 5 · 2023-11-15 05:13\n\n> dòng một\n> dòng \"hai\"\n\n"
        "Page 7 · 2023-11-15 05:14\n\n> same chapter\n")
    assert (card / "Bookmarks/C.epub.md").read_text().count("> ") == 1

# After the bookmark is saved, from the list as it is then; a failed save writes nothing.
sheet = (ROOT / "ui/apps/book/settings/book_settings_sheet.cc").read_text()
apply = sheet.split("static void ApplyBookmarkSave", 1)[1].split("\n}\n", 1)[0]
assert apply.count("BookNotesSave(") == sheet.count("BookNotesSave(") == 1
assert "if (result->request->ok) {" in apply.split("BookNotesSave(", 1)[0]
# The switch is on the Sync page only, below the server, and hidden for every other server.
page = (ROOT / "ui/apps/settings/settings_kosync_tab.cc").read_text()
assert "LV_OBJ_FLAG_HIDDEN, !KosyncServerTakesBookmarks(config.server)" in page
where = [p.name for p in ROOT.rglob("*.cc") if "Send bookmarks to CrossPoint Sync" in p.read_text(errors="replace")]
assert where == ["settings_kosync_tab.cc"], where
client = (ROOT / "business/reader/monoleaf_kosync.cc").read_text()
assert 'settings.GetBool("send_bmk", false)' in client
print("PASS bookmarks as Markdown: format, names, failed writes; the CrossPoint switch is on the Sync page only")
