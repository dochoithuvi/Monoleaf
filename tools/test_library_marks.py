"""1.8.2: "Mark as read" and "Mark as unread" in the Library, and the names of books outside of it.

The real reading session is compiled on the host, as in test_page_first.py: marking a book as read keeps the place in it, the
reading time and everything else in its record; unread starts it again. Then the names that Home and the sleep screen show.
"""
import re
import subprocess
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
ROOT = REPO / "overlay/main"
READER = ROOT / "business/reader"
host = (REPO / "tools/test_page_first.py").read_text()
space = {"ROOT": ROOT}
exec(host[host.index("STUBS = {"):host.index("PROGRAM = ")], space)
exec(host[host.index("SOURCES = ("):host.index(")\n", host.index("SOURCES = (")) + 2], space)
STUBS = dict(space["STUBS"])


def put(name, old, new):
    assert STUBS[name].count(old) == 1, (name, old)
    STUBS[name] = STUBS[name].replace(old, new)


put("infra/storage/file_write.h", "inline bool WriteFileAtomic(const char*,const void*,size_t){return true;}", r"""
#include <cerrno>
#include <cstdio>
inline bool card_full=false;inline int writes=0;
inline bool WriteFileAtomic(const char* path,const void* data,size_t n){
    if(card_full){errno=ENOSPC;return false;}
    ++writes;FILE* f=std::fopen(path,"wb");return f&&std::fwrite(data,1,n,f)==n&&!std::fclose(f);}""")
put("infra/storage/sd_data_layout.h", "inline std::string SdDataBookPath(const char*, const char*) { return {}; }",
    'inline std::string SdDataBookPath(const char* book, const char* suffix) { return std::string(book) + suffix; }')
put("infra/storage/sd_data_layout.h",
    "inline bool SdDataPrepareBookRecord(const char*, uint64_t, bool, bool, bool&) { return true; }", r"""
#include <cstdio>
// The file on the card is not the one of the record: the same book with a new date, or another one.
inline bool other_book = false; inline int prepared = 0;
inline bool SdDataPrepareBookRecord(const char* book, uint64_t, bool, bool, bool& same) {
    ++prepared; same = !other_book; if (!same) std::remove((std::string(book) + ".pos").c_str()); return true; }""")
put("infra/storage/sd_data_layout.h",
    "inline bool SdDataRecoverMovedBookRecord(const char*, std::string&, bool = false) { return false; }", r"""
// The record of a book that was moved on a computer, found by its content.
inline std::string old_name;
inline bool SdDataRecoverMovedBookRecord(const char* book, std::string& former, bool renamed = false) {
    if (old_name.empty() || !renamed) return false;
    former = old_name; old_name.clear();
    return !std::rename((former + ".pos").c_str(), (std::string(book) + ".pos").c_str()); }""")
put("sysmgmt/tasks/task_executor.h", "static bool Schedule(std::function<void()>, TaskDomain) { return true; }",
    "inline static std::vector<std::function<void()>> jobs; static bool Schedule(std::function<void()> f, TaskDomain) { jobs.push_back(std::move(f)); return true; }")
put("sysmgmt/tasks/task_executor.h", "#include <functional>", "#include <functional>\n#include <vector>")
put("book_library.h", "inline BookFormat DetectFormatByPath(const char*) { return BookFormat::kEpub; }",
    "inline BookFormat DetectFormatByPath(const char* p) { const std::string s = p; return s.ends_with(\".epub\") ? BookFormat::kEpub : "
    "s.ends_with(\".txt\") ? BookFormat::kTxt : BookFormat::kUnknown; }")
STUBS["book_progress_cache.h"] = ("#pragma once\n#include <map>\n#include <string>\n#include \"book_session.h\"\n"
                                  "inline std::map<std::string, int> cached;\n"
                                  "inline void BookProgressCacheUpsert(const char* p, const BookSession::ProgressPeek& v) { cached[p] = v.progress_x10; }\n"
                                  "inline void BookProgressCacheErase(const char*) {}\n")
put("book_home_snapshot.h", "template <class... T> void BookHomeSnapshotUpdateFinishedCount(T&&...) {}",
    "inline int finished_books = 0, recent_changes = 0; inline void BookHomeSnapshotUpdateFinishedCount(bool a, bool b) { finished_books += int(b) - int(a); }")
put("book_home_snapshot.h", "template <class... T> void BookHomeSnapshotNoteOpenedBook(T&&...) {}",
    "template <class... T> void BookHomeSnapshotNoteOpenedBook(T&&...) { ++recent_changes; }")
put("epub_document.h", "std::vector<std::string> files;", "inline static std::vector<std::string> pages; std::vector<std::string> files = pages;")

PROGRAM = r'''
#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <iostream>
#include <utime.h>
#include "book_session.cc"
std::string SdDataBookWorkPath(const char* name, unsigned id) { return std::string(FOLDER) + "/" + name + std::to_string(id); }
ReaderHyphPatterns ReaderBuiltinHyphPatterns(const char*) { return {}; }
bool BookSession::LoadStructureCache(uint32_t) { return false; }
bool BookSession::SaveStructureCache(uint32_t) const { return true; }
KeptBook::KeptBook() : text(ChapterMemoMemory()) {}
void KeepBook(std::unique_ptr<KeptBook>) {}
std::unique_ptr<KeptBook> TakeKeptBook(const std::string&, uint64_t, int64_t) { return nullptr; }
static lv_font_t font;

static void Write(const std::string& path, const std::string& text) { FILE* f = std::fopen(path.c_str(), "wb"); std::fwrite(text.data(), 1, text.size(), f); std::fclose(f); }
static BookSessionProgressBlob Read(const std::string& book) {
    BookSessionProgressBlob blob{}; size_t n = 0;
    assert(ReadSavedProgress((book + ".pos").c_str(), blob, n, true) == SdBookRecordStatus::Ok && n == sizeof(blob));
    return blob;
}
static void Run() { while (!TaskExecutor::jobs.empty()) { auto jobs = std::move(TaskExecutor::jobs); TaskExecutor::jobs.clear(); for (auto& job : jobs) job(); } }
static std::unique_ptr<BookSession> Open(const std::string& path) {
    auto s = std::make_unique<BookSession>();
    s->SetFont(&font, &font); s->SetViewport(420, 700); s->SetLineSpacing(20, 4);
    BookInfo info; info.path = path; info.format = DetectFormatByPath(path.c_str());
    assert(s->Open(info));
    return s;
}
static BookSessionProgressBlob Halfway(const std::string& book, BookFormat format, BookSourcePosition at) {
    struct stat st{}; assert(!stat(book.c_str(), &st));
    BookSessionProgressBlob b{}; std::memcpy(b.magic, "POS5", 4);
    b.chapter = at.chapter; b.page = 4; b.pct_x10 = 437; b.reading_seconds = 5400; b.day_id = 20261220; b.daily_seconds = 600;
    b.last_read_at_ms = 1766300000000; b.beijing_day = 20443; b.beijing_seconds = 300; b.source = at;
    if (format == BookFormat::kTxt) { b.anchor_magic = 0x31585442; b.txt_anchor = at.offset; b.txt_para = 1; }
    b.file_size = st.st_size; b.mtime = st.st_mtime; b.format = static_cast<uint32_t>(format); b.parser_version = BookSession::kSourcePositionVersion;
    b.checksum = ProgressChecksum(b);
    return b;
}
static void Save(const std::string& book, const BookSessionProgressBlob& b) { Write(book + ".pos", std::string(reinterpret_cast<const char*>(&b), sizeof(b))); }
static bool Same(BookSessionProgressBlob a, BookSessionProgressBlob b) {  // all but the share that was read
    a.pct_x10 = b.pct_x10; a.checksum = b.checksum; return !std::memcmp(&a, &b, sizeof(a));
}
static bool At(const BookSession& s, uint32_t chapter, uint32_t block) {
    const auto anchor = s.CaptureLayoutAnchor(); return anchor.source_chapter == chapter && anchor.source_block == block;
}

static bool AtStart(const BookSession& s) {  // block 0 is the page itself, 1 its first paragraph
    const auto anchor = s.CaptureLayoutAnchor();
    return anchor.valid && anchor.source_chapter == 0 && (anchor.txt || anchor.source_block <= 1) && anchor.source_offset == 0 && anchor.txt_byte_off == 0;
}

int main() {
    for (int c = 0; c < 3; ++c) {
        std::string html = "<html><body>";
        for (int i = 0; i < 40; ++i) html += "<p>Đoạn " + std::to_string(c) + "." + std::to_string(i) + " với vài chữ để đọc.</p>";
        EpubDocument::pages.push_back(html + "</body></html>");
    }
    const std::string folder = FOLDER, epub = folder + "/a.epub", text = folder + "/b.txt";
    std::string lines; for (int i = 0; i < 500; ++i) lines += "Line " + std::to_string(i) + "\n";
    Write(epub, "book"); Write(text, lines);
    int before = 5;

    // Read halfway, then marked: only the share changes. The recent books and the reading time are not touched.
    const auto half = Halfway(epub, BookFormat::kEpub, {1, 12, 0});
    Save(epub, half);
    assert(BookSession::SetFinished(epub.c_str(), true, before) && before == 437);
    auto now = Read(epub);
    assert(now.pct_x10 == 1000 && Same(now, half) && finished_books == 1 && cached[epub] == 1000 && recent_changes == 0 && prepared == 0);
    assert(BookSession::PeekProgress(epub.c_str()).progress_x10 == 1000 && BookSession::PeekProgress(epub.c_str()).reading_seconds == 5400);
    { auto s = Open(epub); assert(At(*s, 1, 12) && s->ReadingSeconds() == 5400); s->Close(); }
    Run(); now = Read(epub); assert(now.source.chapter == 1 && now.source.block == 12 && now.reading_seconds == 5400);

    // Unread: from the first page, with the same reading time.
    Save(epub, half); assert(BookSession::SetFinished(epub.c_str(), true, before) && BookSession::SetFinished(epub.c_str(), false, before) && before == 1000);
    now = Read(epub); assert(now.pct_x10 == 0 && now.reading_seconds == 5400 && now.last_read_at_ms == half.last_read_at_ms && cached[epub] == 0);
    { auto s = Open(epub); assert(AtStart(*s)); s->Close(); }
    Run();

    // A book that was never opened, of both kinds: opens at its start, without a full look at the file first.
    for (const auto& book : {epub, text}) {
        std::remove((book + ".pos").c_str()); before = 5; finished_books = prepared = 0;
        assert(BookSession::SetFinished(book.c_str(), true, before) && before == -1 && finished_books == 1 && prepared == 0);
        assert(BookSession::PeekProgress(book.c_str()).progress_x10 == 1000);
        auto s = Open(book); assert(AtStart(*s) && s->ReadingSeconds() == 0); s->Close(); Run();
    }
    // TXT keeps its place by the byte.
    const auto line = static_cast<uint32_t>(lines.find("Line 300")); const auto txt = Halfway(text, BookFormat::kTxt, {0, 0, line});
    Save(text, txt); assert(BookSession::SetFinished(text.c_str(), true, before) && Same(Read(text), txt));
    { auto s = Open(text); assert(s->CaptureLayoutAnchor().txt_byte_off == line); s->Close(); } Run();

    // While the book is open, and while its last position is on the way to the card, the record is not touched.
    Save(epub, half);
    { auto s = Open(epub); writes = 0; assert(!BookSession::SetFinished(epub.c_str(), true, before) && errno == EBUSY && before == -1);
      assert(s->SaveProgress()); s->Close(); assert(!BookSession::SetFinished(epub.c_str(), true, before) && errno == EBUSY && writes == 0); }
    Run(); assert(BookSession::SetFinished(epub.c_str(), true, before));

    // A full card changes nothing, also not what the Library shows. Nor does a record that cannot be read, or an old one
    // whose percentage may be the only trace of the place.
    Save(epub, half); cached[epub] = 437; finished_books = 0; card_full = true;
    assert(!BookSession::SetFinished(epub.c_str(), true, before) && cached[epub] == 437 && finished_books == 0); card_full = false;
    Write(epub + ".pos", "POS5 broken"); assert(!BookSession::SetFinished(epub.c_str(), true, before) && cached[epub] == 437);
    auto old = half; std::memcpy(old.magic, "POS3", 4); Write(epub + ".pos", std::string(reinterpret_cast<const char*>(&old), 28));
    assert(!BookSession::SetFinished(epub.c_str(), true, before) && errno == ENOTSUP);
    assert(BookSession::SetFinished(epub.c_str(), false, before) && before == 437 && Read(epub).reading_seconds == 5400);
    { auto s = Open(epub); assert(AtStart(*s)); s->Close(); } Run();
    assert(!BookSession::SetFinished((folder + "/missing.epub").c_str(), true, before) && !BookSession::SetFinished("x.jpg", true, before) && !BookSession::SetFinished(nullptr, true, before));

    // The file has another date: the same book keeps its place, another one gets a record of its own.
    Save(epub, half); utimbuf later{half.mtime + 100, half.mtime + 100}; utime(epub.c_str(), &later); prepared = 0;
    assert(BookSession::SetFinished(epub.c_str(), true, before) && prepared == 1 && before == 437);
    now = Read(epub); assert(now.mtime == half.mtime + 100 && now.source.block == 12 && now.reading_seconds == 5400);
    { auto s = Open(epub); assert(At(*s, 1, 12)); s->Close(); } Run();
    prepared = 0; Save(epub, half); other_book = true; assert(BookSession::SetFinished(epub.c_str(), true, before) && before == -1);
    now = Read(epub); assert(now.reading_seconds == 0 && now.source.block == 0 && now.pct_x10 == 1000); other_book = false;

    // Moved on a computer and marked before it is opened: the place and the reading time come along.
    const auto moved = Halfway(epub, BookFormat::kEpub, {1, 12, 0}); std::remove((epub + ".pos").c_str());
    old_name = folder + "/old.epub"; Save(old_name, moved);
    assert(BookSession::SetFinished(epub.c_str(), true, before) && before == 437 && Same(Read(epub), moved));
}
'''
with tempfile.TemporaryDirectory() as tmp:
    d = Path(tmp)
    for name, text in STUBS.items():
        (d / name).parent.mkdir(parents=True, exist_ok=True)
        (d / name).write_text(text)
    for name in space["SOURCES"]:
        (d / name).write_text((READER / name).read_text())
    header = (d / "book_session.h").read_text()
    (d / "book_session.h").write_text(re.sub(r"^private:$", "public:", header, flags=re.M))
    (d / "test.cc").write_text(f'#define FOLDER "{d}"\n' + PROGRAM)
    flags = ["g++", "-std=c++20", "-O1", "-g1", "-w", "-fsanitize=address,undefined", "-fno-sanitize=nonnull-attribute",
             "-fno-sanitize-recover=all", "-I", str(d)]
    parts = ("test", "book_session_nav", "book_disk_cache", "html_content", "hyphenation_store")
    jobs = [subprocess.Popen([*flags, "-c", str(d / f"{part}.cc"), "-o", str(d / f"{part}.o")]) for part in parts]
    assert all([job.wait() == 0 for job in jobs])
    subprocess.run([*flags, *(str(d / f"{part}.o") for part in parts), "-o", str(d / "test")], check=True)
    subprocess.run([str(d / "test")], check=True)

# ---- The names of books, from the titles and authors kept for the Library.
library = (ROOT / "ui/home/monoleaf_library.cc").read_text()
home = (ROOT / "ui/home/home_minimal.cc").read_text()
standby = (ROOT / "ui/apps/standby/standby_classic.cc").read_text()
names = library[library.index("struct MetaEntry {"):library.index("static std::atomic<uint32_t> s_cover_epoch{0};")]
names = names.replace("}  // namespace\n", "", 1)
source = r'''
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <future>
#include <chrono>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#include <sys/stat.h>
#include <unistd.h>
#define SD_PATH_BOOK_CACHE FOLDER
#define ESP_LOGW(...) ((void)0)
constexpr int kMaxBooks=5000;
static int64_t esp_timer_get_time(){return 0;}
struct SdAccessTransaction{explicit operator bool()const{return true;}}; static bool SdAccessIsQuiescing(){return false;}
static int writes=0;
static bool WriteFileAtomic(const char* p,const uint8_t* d,size_t n){++writes;FILE* f=fopen(p,"wb");fwrite(d,1,n,f);return !fclose(f);}
static std::string TitleFromPath(const char* p){std::string s=p;s=s.substr(s.rfind('/')+1);return s.substr(0,s.rfind('.'));}
enum class TaskDomain{Storage};static std::vector<std::function<void()>> jobs;
struct TaskExecutor{static bool Schedule(std::function<void()> f,TaskDomain){jobs.push_back(std::move(f));return true;}};
static void Run(){auto now=std::move(jobs);jobs.clear();for(auto& f:now)f();}
''' + names + r'''
int main(){
    const std::string a=std::string(FOLDER)+"/a.epub",b=std::string(FOLDER)+"/b.epub";
    for(auto& p:{a,b}){FILE* f=fopen(p.c_str(),"wb");fputs("12345",f);fclose(f);}
    FILE* f=fopen(kMetaFile,"wb");fprintf(f,"5\t%s\tTiêu đề\tTác giả\n",a.c_str());fclose(f);
    std::string title="?",author="?";
    // After power-on nothing is in memory: the file's name is shown, until a worker has read the card.
    assert(!MonoleafLibrary_KnownBook(a,title,author)&&title=="?");
    assert(MonoleafLibrary_ReadKnownBook(a,5,title,author)&&title=="Tiêu đề"&&author=="Tác giả");
    title.clear();assert(MonoleafLibrary_KnownBook(a,title,author)&&title=="Tiêu đề");
    assert(!MonoleafLibrary_ReadKnownBook(a,6,title,author));  // another file under the same name
    // The screen never waits for a worker that is reading or writing the card.
    {std::lock_guard<std::mutex> card(s_meta_io_mutex);
     auto look=std::async(std::launch::async,[&]{std::string t,u;return MonoleafLibrary_KnownBook(a,t,u);});
     assert(look.wait_for(std::chrono::seconds(20))==std::future_status::ready&&look.get());}
    // The reader: a known book writes nothing, a new one once, the name of the file never.
    MonoleafLibrary_NoteBook(a,"Tiêu đề","Tác giả");assert(jobs.empty());
    MonoleafLibrary_NoteBook(b,"b","");MonoleafLibrary_NoteBook(b,"","x");assert(jobs.empty());
    MonoleafLibrary_NoteBook(b,"Book\tB","Someone");Run();assert(writes==1&&MonoleafLibrary_KnownBook(b,title,author)&&title=="Book B");
    MonoleafLibrary_NoteBook(b,"Book\tB","Someone");assert(jobs.empty());
    s_meta.clear();s_meta_loaded=false;MonoleafLibrary_NoteBook(b,"Book\tB","Someone");Run();  // after power-on: read, not written
    assert(writes==1&&MonoleafLibrary_KnownBook(a,title,author)&&MonoleafLibrary_KnownBook(b,title,author));
    // The file is written as a whole: seldom for a long list, and it is read back as it was.
    assert(BatchesPerSave()==8);
    for(int i=0;i<4800;++i)MetaStore(FOLDER+std::string("/many")+std::to_string(i),100+i,"Title "+std::to_string(i),"By");
    assert(BatchesPerSave()==50);MetaSave();assert(writes==2);MetaSave();assert(writes==2);
    s_meta.clear();s_meta_loaded=false;
    assert(MonoleafLibrary_ReadKnownBook(FOLDER+std::string("/many4799"),4899,title,author)&&title=="Title 4799"&&s_meta.size()==4802);
    writes=1;
    // The names of the others are there but cannot be read: they are not written over.
    s_meta.clear();s_meta_loaded=false;remove(kMetaFile);mkdir(kMetaFile,0700);MonoleafLibrary_NoteBook(b,"New","X");
    if(FILE* dir=fopen(kMetaFile,"r"))fclose(dir);else{Run();assert(writes==1&&s_meta.empty());}
}
'''
with tempfile.TemporaryDirectory() as tmp:
    cc = Path(tmp) / "names.cc"
    cc.write_text(f'#define FOLDER "{tmp}"\n' + source)
    subprocess.run(["c++", "-std=c++20", "-Wall", "-Wextra", "-Werror", "-pthread", "-fsanitize=address,undefined", str(cc), "-o",
                    str(Path(tmp) / "names")], check=True)
    subprocess.run([str(Path(tmp) / "names")], check=True)

# ---- Where they are used.
rows = library[library.index("static void ListenToRow("):]
assert rows.count("ListenToRow(") == 4 and rows.count("OnRowClicked") == 1 and rows.count("OnRowLongPressed") == 1
assert "OnRowClicked, LV_EVENT_SHORT_CLICKED" in rows and "OnRowLongPressed, LV_EVENT_LONG_PRESSED" in rows
mark = library[library.index("static void MarkBook("):library.index("static void OnRowLongPressed(")]
assert mark.index("TaskExecutor::Schedule(") < mark.index("BookSession::SetFinished(") < mark.index("KosyncNotePosition(path, 0, 1000)")
assert "KosyncRequestPush" not in library  # the place on the sync server stays that of the last reading
press = library[library.index("static void OnRowLongPressed("):library.index("static bool TurnPage(")]
assert "GroupList()" in press and "s.search_panel" in press
reading = home[home.index("static void BuildReadingHome("):home.index("void HomeMinimal_OnStyleChanged")]
assert "TitleFromPath(" not in reading and reading.count("KnownTitle(") == 4
prewarm = home[home.index("void HomeMinimal_PrewarmCover("):home.index("void HomeMinimal_OnReaderAwake(")]
assert "MonoleafLibrary_NoteBook(path,title,author);" in prewarm
sleep = standby[standby.index("static void StandbyMinimal_BuildUi("):standby.index("void UiPinPowerOffCover()")]
assert "TitleFromPath(" not in sleep and sleep.index("HomeMinimal_BookNames(path, title, author);") < sleep.index("author_label")
awake = (ROOT / "ui/apps/book/book_vk.cc").read_text()
assert awake.index("standby_paused = st.reader.standby_detached = false;") < awake.index("HomeMinimal_OnReaderAwake(")
# The cover on the Minimal Home: no frame around it, and the bands under it begin below its last row.
attach = home[home.index("static bool AttachHeroImage("):home.index("bool HomeMinimal_AttachCachedCover(")]
assert "if(parent==s.cover)lv_obj_set_style_border_width(parent,0,0);" in attach
assert "lv_obj_align(shadow,LV_ALIGN_CENTER,2,(h+1)/2+(3*layer+1)/2);" in attach
for box in (518, 519, 522):
    for h in range(96, 520):
        for layer in (1, 2, 3):
            top = int((box - 3 * layer) / 2) + (h + 1) // 2 + (3 * layer + 1) // 2
            end = (box - h) // 2 + h  # the first row below the cover
            assert 0 <= top - end <= 2, (box, h, layer, top, end)
print("library marks ok")
