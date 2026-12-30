"""Host regression of the actual external-move and powered-off cover selection logic.

The SD metadata and display are stubbed; the test exercises real directory/stat/rename
operations on temporary files. It does not qualify FAT storage or panel power-off.
"""
from pathlib import Path
import tempfile
import subprocess

root = Path(__file__).resolve().parents[1]
sd = (root / "overlay/main/infra/storage/sd_data_layout.cc").read_text()
reader = (root / "overlay/main/business/reader/book_session.cc").read_text()
home = (root / "overlay/main/ui/home/home_minimal.cc").read_text()
power = (root / "overlay/main/sysmgmt/power/power_lifecycle.cc").read_text()
standby = (root / "overlay/main/ui/apps/standby/standby_classic.cc").read_text()
assert reader.count("SdDataRecoverMovedBookRecord(") == 3  # the open, the peek and the marks of the Library
assert 'ui/home/' not in power
assert "HomeMinimal_PinPowerOffCover(StandbyPresentation::IsActive())" in standby
assert power.index("UiPinPowerOffCover(") < power.index(": power_hw_prepare_power_off();")
assert "HomeMinimal_AttachPoweredOffCover(cover, path" in standby
assert "HomeMinimal_ClearStandbyCover();" in standby

# The reader waits for the record of a new book, so the book is not read to its end for it.
prepare = sd[sd.index("bool SdDataPrepareBookRecord("):]
prepare = prepare[:prepare.index("\n}\n")]
assert "{SdDataNewBookKey(), relative, fingerprint, size, source_stat.st_mtime, {}}" in prepare
assert prepare.count("SdDataFullFingerprint(") == 1
worker = (root / "overlay/main/ui/apps/book/reader/book_open_worker.cc").read_text()
later = worker[worker.index("static void RunPostOpenWork() {"):]
assert later.index("SaveCoverOfOpenBook(") < later.index("CompleteRecordLater();")
opening = worker[worker.index("void OpenBookWorker("):worker.index("void QueueReaderOpen() {")]
assert "SaveBookCoverSidecar" not in opening and "SaveEpubCoverSidecar" not in opening

def chunk(text, first, last):
    return text[text.index(first):text.index(last, text.index(first))]

source = r'''
#include <algorithm>
#include <cassert>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>
namespace fs=std::filesystem;
static std::string books,state;
#define SD_PATH_BOOKS books.c_str()
#define SD_PATH_BOOK_STATE state.c_str()
#define ESP_LOGI(...)
#define ESP_LOGW(...)
static std::mutex s_book_records;
static bool quiescing=false;
static unsigned card=1;
static unsigned SdAccessMountGeneration(){return card;}
static int64_t esp_timer_get_time(){return 0;}
struct SdAccessTransaction { explicit operator bool() const{return !quiescing;} };
static bool SdAccessIsQuiescing(){return quiescing;}
static const char* kReadingSuffixes[]={".pos",".bmk"};
static const char* kRecoveryTails[]={"",".tmp",".backup",".previous",".tmp.previous"};
static bool SdIsValidFileName(const char* n){return *n && std::strchr(n,'/')==nullptr;}
static unsigned key_calls=0;
static std::string SdDataKey(const std::string& str){
    ++key_calls;
    // Stable in this host process; firmware uses SHA-256. We test the matching
    // policy and actual sample reads, not the cryptographic implementation.
    std::ostringstream out;
    out<<std::hex<<std::setw(64)<<std::setfill('0')<<std::hash<std::string>{}(str);
    return out.str();
}
enum class SdBookRecordStatus:uint8_t {Missing,Invalid,Ok};
struct SdBookRecord {
    std::string key,relative_path,fingerprint;
    uint64_t file_size=0; int64_t mtime=0; std::string full_fingerprint;
};
static constexpr char kSdBookProgressFile[]="/reading.pos";
static void vTaskDelay(int){}
static bool SdDataEnsureParent(const std::string& path){std::error_code ec;fs::create_directories(fs::path(path).parent_path(),ec);return !ec;}
bool SdDataRecoverMovedBookRecord(const char*,std::string&,bool=false);
static void SdDataNoteSize(uint64_t);
static void SdDataNoteDigest(const SdBookRecord&);
static unsigned records_read=0;
static bool SdDataWriteBookMetadata(const std::string& dir,const SdBookRecord& r){
    SdDataNoteSize(r.file_size);
    SdDataNoteDigest(r);
    std::ofstream out(dir+"/meta");
    out<<std::quoted(r.key)<<' '<<std::quoted(r.relative_path)<<' '<<std::quoted(r.fingerprint)
       <<' '<<r.file_size<<' '<<r.mtime<<' '<<std::quoted(r.full_fingerprint);
    return bool(out);
}
static SdBookRecordStatus SdDataReadBookRecord(const std::string& dir,SdBookRecord& r){
    ++records_read;
    std::ifstream in(dir+"/meta");
    if(!in)return SdBookRecordStatus::Missing;
    return (in>>std::quoted(r.key)>>std::quoted(r.relative_path)>>std::quoted(r.fingerprint)
           >>r.file_size>>r.mtime>>std::quoted(r.full_fingerprint))?SdBookRecordStatus::Ok:SdBookRecordStatus::Invalid;
}
''' + chunk(sd,"struct SdDataKnownSizes {","static bool SdDataExists(") + chunk(sd, "static bool SdDataExists(", "static bool SdDataEnds(") + chunk(sd,"static bool SdDataRelative(","static std::string SdDataHex(") + chunk(sd,"static std::string SdDataRecordDirectory(","static std::string SdDataRecordFile(") + chunk(sd,"static bool SdDataIsCover(","static const char* SdDataBookRoot(") + chunk(sd,"static std::string SdDataStoredPath(","static bool SdDataEnsureParent(") + chunk(sd,"static std::string SdDataBookFingerprint(","// Full verification") + r'''
// Host stub verifies all content; firmware uses streaming SHA-256.
static unsigned full_reads=0;
static std::string SdDataFullFingerprint(const char* path,uint64_t size,const std::function<bool()>& stop={}){
    ++full_reads;if(stop&&stop())return {};
    if(size<=3072||size>8*1024*1024||quiescing)return {};
    std::ifstream f(path,std::ios::binary);
    std::string bytes((std::istreambuf_iterator<char>(f)),{});
    return bytes.size()==size?SdDataKey(bytes):std::string{};
}
''' + chunk(sd,"bool SdDataRecoverMovedBookRecord(","bool SdDataPrepareBookRecord(") + r'''
static void Write(const std::string& path,const std::string& data){
    fs::create_directories(fs::path(path).parent_path());
    std::ofstream out(path,std::ios::binary);out<<data;assert(out.good());
}
static std::string Read(const std::string& path){
    std::ifstream in(path,std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in),{});
}
static std::string Book(const std::string& rel){return books+"/"+rel;}
static bool IsNew(const std::string& rel){return SdDataBookIsNew(Book(rel).c_str());}
static std::string Record(const std::string& rel){return SdDataRecordDirectory(rel,SdDataKey(rel));}
static void MakeOld(const std::string& rel,const std::string& content,bool keep=false){
    Write(Book(rel),content);
    const auto record=Record(rel);
    fs::create_directories(record);
    SdBookRecord r{"identity",rel,SdDataBookFingerprint(Book(rel).c_str(),content.size()),content.size(),0};
    assert(SdDataWriteBookMetadata(record,r));
    Write(record+"/reading.pos","progress");
    Write(record+"/bookmarks.bmk","bookmark");
    Write(record+"/reading.pos.previous","backup");
    if(!keep)fs::remove(Book(rel));
}
static void Reset(const std::string& base){
    fs::remove_all(base);fs::create_directories(base);
    books=base+"/books";state=base+"/settings/books";
    fs::create_directories(books);fs::create_directories(state);
}
struct lv_obj_t{};
struct RasterImage{int id;int width=0,height=0;};
struct Hero{std::string path;unsigned mount=0;std::shared_ptr<RasterImage> image;std::string title,author;};
static Hero s_hero;
static unsigned mount_generation=0;
static std::string latest;
static std::shared_ptr<RasterImage> attached;
static std::string BookHomeSnapshotLoadLatestAbsPath(){return latest;}
static bool HeroMatches(const std::string& path){
    return s_hero.image && s_hero.path==path && s_hero.mount==mount_generation;
}
static bool HeroKept(const std::string& path){return s_hero.image && s_hero.path==path;}
static std::string small_path;static std::shared_ptr<RasterImage> small;
// What the Library knows, and the name of the file otherwise.
static std::string known_title,known_author;
static std::string TitleFromPath(const char* path){return std::string("file ")+path;}
static std::string KnownTitle(const std::string& path,std::string* author){*author=known_author;return known_title.empty()?TitleFromPath(path.c_str()):known_title;}
static std::string home_book;static std::string LatestPath(){return home_book;}
static bool enlarged=false;
enum class MlSleepScreen{Monoleaf,Cover,Picture};static MlSleepScreen sleep_screen=MlSleepScreen::Monoleaf;
static MlSleepScreen MonoleafSleepScreen(){return sleep_screen;}
static constexpr int LV_HOR_RES=684;
static bool HomeMinimal_AttachSleepCover(lv_obj_t*,int,int,bool powered_off=false);  // as in home_minimal.h
// 1.8.8: the sleep cover fills the panel when it is of a shape close to it; the real rules are in test_picture_copy.py.
static bool MlFillsFrame(int w,int h,int max_w,int max_h){
    if(w<=0||h<=0||max_w<=0||max_h<=0)return false;
    const int64_t wide=int64_t(w)*max_h,tall=int64_t(h)*max_w;
    return wide>=tall?(wide-tall)*1000<=130*2*wide:(tall-wide)*1000<=130*2*tall;}
static bool fill_fails=false;
static bool MlFitToScreen(const RasterImage& source,int max_w,int max_h,RasterImage& out){
    if(fill_fails)return false;out=source;out.id=source.id+1000;out.width=max_w;out.height=max_h;return true;}
static bool AttachHeroImage(lv_obj_t*,const std::shared_ptr<RasterImage>& p,int,int,bool enlarge=false){
    enlarged=enlarge;
    attached=p;return bool(p);
}
''' + chunk(home,"struct CoverPin {","static bool HeroMatches(") + r'''
static std::shared_ptr<RasterImage> SmallCoverInMemory(const std::string& path){return small_path==path?small:nullptr;}
''' + chunk(home,"bool HomeMinimal_AttachCachedCover(","// Prefer the existing large, high-quality title font.") + r'''
int main(int argc,char** argv){
    assert(argc==2);const std::string base=std::string(argv[1])+"/test";
    const std::string content(4096,'v');std::string former;
    Reset(base);MakeOld("a/book.epub",content);Write(Book("Collection/book.epub"),content);
    assert(SdDataRecoverMovedBookRecord(Book("Collection/book.epub").c_str(),former));
    assert(former==Book("a/book.epub"));
    const auto dst=Record("Collection/book.epub");
    assert(!fs::exists(Record("a/book.epub")));
    assert(Read(dst+"/reading.pos")=="progress" && Read(dst+"/bookmarks.bmk")=="bookmark" &&
           Read(dst+"/reading.pos.previous")=="backup");
    SdBookRecord metadata;assert(SdDataReadBookRecord(dst,metadata)==SdBookRecordStatus::Ok);
    assert(metadata.relative_path=="Collection/book.epub");
    assert(!SdDataRecoverMovedBookRecord(Book("Collection/book.epub").c_str(),former));
    // Existing destination must never be overwritten, even when empty/incomplete.
    Reset(base);MakeOld("a/book.epub",content);Write(Book("b/book.epub"),content);
    fs::create_directories(Record("b/book.epub"));Write(Record("b/book.epub")+"/reading.pos","new-progress");
    assert(!SdDataRecoverMovedBookRecord(Book("b/book.epub").c_str(),former));
    assert(Read(Record("b/book.epub")+"/reading.pos")=="new-progress" && fs::exists(Record("a/book.epub")));
    // Old live file = a copy. Same-size different content and ambiguous identity also must not move.
    Reset(base);MakeOld("a/book.epub",content,true);Write(Book("b/book.epub"),content);
    assert(!SdDataRecoverMovedBookRecord(Book("b/book.epub").c_str(),former));
    Reset(base);MakeOld("a/book.epub",content);Write(Book("b/book.epub"),std::string(4096,'x'));
    assert(!SdDataRecoverMovedBookRecord(Book("b/book.epub").c_str(),former));
    Reset(base);MakeOld("a/book.epub",content);MakeOld("c/book.epub",content);Write(Book("b/book.epub"),content);
    assert(!SdDataRecoverMovedBookRecord(Book("b/book.epub").c_str(),former));
    assert(fs::exists(Record("a/book.epub"))&&fs::exists(Record("c/book.epub")));
    // All legacy sidecar recovery tails protect existing destination data.
    Reset(base);MakeOld("a/book.epub",content);Write(Book("b/book.epub"),content);
    Write(Book("b/book.epub")+".bmk.previous","legacy");
    assert(!SdDataRecoverMovedBookRecord(Book("b/book.epub").c_str(),former));
    Reset(base);MakeOld("a/book.epub",content);Write(Book("b/book.epub"),content);
    quiescing=true;assert(!SdDataRecoverMovedBookRecord(Book("b/book.epub").c_str(),former));quiescing=false;
    // Bounded per-name scan: a large ambiguous directory leaves all records untouched.
    for(int i=0;i<65;i++)fs::create_directories(fs::path(Record("a/book.epub")).parent_path()/("extra"+std::to_string(i)));
    assert(!SdDataRecoverMovedBookRecord(Book("b/book.epub").c_str(),former));
    // No book state folder: common unread-book path exits without creating anything.
    Reset(base);Write(Book("never.epub"),content);
    const auto before_keys=key_calls;
    assert(!SdDataRecoverMovedBookRecord(Book("never.epub").c_str(),former));
    assert(fs::is_empty(state) && key_calls==before_keys);
    // Renamed small books have complete sampled identity; library probes stay cheap.
    Reset(base);MakeOld("a/old.epub","small");Write(Book("b/new.epub"),"small");
    assert(!SdDataRecoverMovedBookRecord(Book("b/new.epub").c_str(),former));
    assert(SdDataRecoverMovedBookRecord(Book("b/new.epub").c_str(),former,true));
    assert(Read(Record("b/new.epub")+"/bookmarks.bmk")=="bookmark");
    // Legacy large records without a full digest cannot be attached across names.
    Reset(base);MakeOld("a/old.epub",content);Write(Book("b/new.epub"),content);
    assert(!SdDataRecoverMovedBookRecord(Book("b/new.epub").c_str(),former,true));
    SdBookRecord verified;assert(SdDataReadBookRecord(Record("a/old.epub"),verified)==SdBookRecordStatus::Ok);
    verified.full_fingerprint=SdDataFullFingerprint(Book("b/new.epub").c_str(),content.size());
    assert(SdDataWriteBookMetadata(Record("a/old.epub"),verified));
    assert(SdDataRecoverMovedBookRecord(Book("b/new.epub").c_str(),former,true));
    // Full digest protects a sampled collision in a different name.
    Reset(base);const std::string big(8192,'v');MakeOld("a/old.epub",big);
    Write(Book("b/new.epub"),big);
    assert(SdDataReadBookRecord(Record("a/old.epub"),verified)==SdBookRecordStatus::Ok);
    verified.full_fingerprint=SdDataFullFingerprint(Book("b/new.epub").c_str(),big.size());
    assert(SdDataWriteBookMetadata(Record("a/old.epub"),verified));
    auto collision=big;collision[2000]='x';Write(Book("b/new.epub"),collision);
    assert(!SdDataRecoverMovedBookRecord(Book("b/new.epub").c_str(),former,true));
    // What an open looks at: the records of other names only when one of them is of a book of this length.
    Reset(base);++card;MakeOld("a/old.epub",content);MakeOld("a/other.epub","small");Write(Book("b/new.epub"),std::string(5000,'n'));
    records_read=0;assert(!SdDataRecoverMovedBookRecord(Book("b/new.epub").c_str(),former,true)&&records_read==2);
    ++card;SdDataLearnBookSizes();assert(s_known_sizes.whole&&s_known_sizes.sizes.size()==2);
    records_read=0;SdDataLearnBookSizes();assert(records_read==0);  // once for a card
    assert(!SdDataRecoverMovedBookRecord(Book("b/new.epub").c_str(),former,true)&&records_read==0);
    // The length of a record written since counts too, and a record of this length is still found.
    MakeOld("c/later.epub",std::string(5000,'n'));
    assert(SdDataReadBookRecord(Record("c/later.epub"),verified)==SdBookRecordStatus::Ok);
    verified.full_fingerprint=SdDataFullFingerprint(Book("b/new.epub").c_str(),5000);
    assert(SdDataWriteBookMetadata(Record("c/later.epub"),verified));
    assert(SdDataRecoverMovedBookRecord(Book("b/new.epub").c_str(),former,true)&&former==Book("c/later.epub"));
    // Another card: nothing is known about it, so everything is looked at again.
    ++card;assert(!SdDataNoRecordOfSize(1));SdDataLearnBookSizes();assert(SdDataNoRecordOfSize(1));
    quiescing=true;++card;SdDataLearnBookSizes();assert(!SdDataNoRecordOfSize(1));quiescing=false;

    // The digest of the whole file comes after the open, and only for the file and the record that were read.
    Reset(base);++card;MakeOld("a/first.epub",content,true);
    const auto complete=[&](const std::function<bool()>& stop){return SdDataCompleteBookRecord(Book("a/first.epub").c_str(),stop);};
    const auto digest=[&]{SdBookRecord r;assert(SdDataReadBookRecord(Record("a/first.epub"),r)==SdBookRecordStatus::Ok);return r.full_fingerprint;};
    assert(!complete({})&&digest().empty());  // the date of the file is not the one of the record
    const auto date=[&]{struct stat st{};assert(!::stat(Book("a/first.epub").c_str(),&st));
        SdBookRecord r;SdDataReadBookRecord(Record("a/first.epub"),r);r.mtime=st.st_mtime;assert(SdDataWriteBookMetadata(Record("a/first.epub"),r));};
    date();
    assert(!complete([]{return true;})&&digest().empty());  // the book was left
    // Meanwhile the record changed: it stays as it is.
    assert(!complete([&]{SdBookRecord r;SdDataReadBookRecord(Record("a/first.epub"),r);r.key="another";
        return !SdDataWriteBookMetadata(Record("a/first.epub"),r);})&&digest().empty());
    assert(complete([]{return false;})&&digest()==SdDataFullFingerprint(Book("a/first.epub").c_str(),content.size()));
    assert(Read(Record("a/first.epub")+"/reading.pos")=="progress");
    full_reads=0;assert(complete({})&&full_reads==0);  // once for a book
    quiescing=true;assert(!complete({}));quiescing=false;
    assert(!SdDataCompleteBookRecord(Book("none.epub").c_str(),{}));

    // 1.8.8: a book that was left before its digest was made gets it later, on a quiet Home. Renamed or moved after that,
    // it keeps its place and bookmarks. Without it the record cannot be told from another book of the same length.
    const auto brief=[&](const std::string& rel){
        Write(Book(rel),content);struct stat st{};assert(!::stat(Book(rel).c_str(),&st));
        fs::create_directories(Record(rel));
        assert(SdDataWriteBookMetadata(Record(rel),{"brief",rel,SdDataBookFingerprint(Book(rel).c_str(),content.size()),
                                                    content.size(),static_cast<int64_t>(st.st_mtime),{}}));
        Write(Record(rel)+"/reading.pos","place");};
    Reset(base);++card;brief("a/brief.epub");assert(SdDataHasUndigestedBooks());
    fs::create_directories(books+"/b");fs::rename(Book("a/brief.epub"),Book("b/brief renamed.epub"));
    assert(!SdDataRecoverMovedBookRecord(Book("b/brief renamed.epub").c_str(),former,true));  // what 1.8.7 did
    Reset(base);++card;brief("a/brief.epub");
    SdDataCompleteBookRecords([]{return true;});assert(SdDataHasUndigestedBooks());  // a book is opened: later
    quiescing=true;SdDataCompleteBookRecords({});quiescing=false;assert(SdDataHasUndigestedBooks());
    SdDataCompleteBookRecords([]{return false;});assert(!SdDataHasUndigestedBooks());
    {SdBookRecord r;assert(SdDataReadBookRecord(Record("a/brief.epub"),r)==SdBookRecordStatus::Ok&&!r.full_fingerprint.empty());}
    fs::create_directories(books+"/b");fs::rename(Book("a/brief.epub"),Book("b/brief renamed.epub"));
    assert(SdDataRecoverMovedBookRecord(Book("b/brief renamed.epub").c_str(),former,true)&&former==Book("a/brief.epub"));
    assert(Read(Record("b/brief renamed.epub")+"/reading.pos")=="place");
    // A book that is gone, or whose record already has it, leaves the list; a small one never was in it.
    Reset(base);++card;brief("a/gone.epub");fs::remove(Book("a/gone.epub"));
    full_reads=0;SdDataCompleteBookRecords({});assert(!SdDataHasUndigestedBooks()&&full_reads==0);
    Reset(base);++card;Write(Book("a/small.epub"),"tiny");fs::create_directories(Record("a/small.epub"));
    assert(SdDataWriteBookMetadata(Record("a/small.epub"),{"s","a/small.epub","f",4,0,{}})&&!SdDataHasUndigestedBooks());
    // Learnt from the records of a card as well, after a start.
    Reset(base);++card;brief("a/learnt.epub");++card;assert(!SdDataHasUndigestedBooks());
    SdDataLearnBookSizes();assert(SdDataHasUndigestedBooks());

    // A book nothing was ever saved for: one look at the folders instead of one for each name a file of it could have.
    Reset(base);Write(Book("a/New one.epub"),content);Write(Book("a/other.epub"),content);Write(Book("a/other.epub.pos"),"x");
    assert(IsNew("a/New one.epub")&&!IsNew("a/other.epub"));
    fs::remove_all(state);assert(IsNew("a/New one.epub"));fs::create_directories(state);  // a card that was never used
    // Its record, also one without anything in it.
    fs::create_directories(Record("a/New one.epub"));assert(!IsNew("a/New one.epub"));
    // Every older place and name, whatever the capital letters: these are the names the import looks for.
    const auto id=SdDataKey("a/New one.epub");
    for(const std::string stem:{Book("a/New one.epub"),Book("a/NEW ONE.EPUB"),state+"/"+id,state+"/"+id.substr(0,1)+"/"+id})
        for(const auto* suffix:kReadingSuffixes)for(const auto* tail:kRecoveryTails){
            Reset(base);Write(Book("a/New one.epub"),content);assert(IsNew("a/New one.epub"));
            Write(stem+suffix+tail,"x");assert(!IsNew("a/New one.epub"));
        }
    // Something that only looks like one of them.
    Reset(base);Write(Book("a/New one.epub"),content);Write(Book("a/New one.epub.pos.txt"),"x");Write(Book("a/New one.epub2.pos"),"x");
    Write(state+"/"+id.substr(0,1)+"/"+id+"0.bmk","x");assert(IsNew("a/New one.epub"));
    // Letters whose capitals are not compared here: any such file sends it the usual way.
    Write(Book("b/Sách.epub"),content);assert(IsNew("b/Sách.epub"));
    Write(Book("b/SÁCH.epub.bmk.previous"),"x");assert(!IsNew("b/Sách.epub"));
    quiescing=true;assert(!IsNew("a/New one.epub"));quiescing=false;assert(!SdDataBookIsNew("/elsewhere/book.epub"));
    for(int i=0;i<4100;++i)std::ofstream(Book("a/f"+std::to_string(i)));assert(!IsNew("a/New one.epub"));  // bounded

    // A standby frame is retained across the SD generation changes. Matching stays strict for pages that go on to look at
    // the card; asleep and switched off, the cover kept for the same book is shown.
    lv_obj_t obj;latest="book";mount_generation=1;
    s_hero={latest,1,std::make_shared<RasterImage>(RasterImage{42})};
    assert(HomeMinimal_AttachStandbyCover(&obj,latest,84,116));
    ++mount_generation;
    assert(!HomeMinimal_AttachCachedCover(&obj,latest,84,116));
    HomeMinimal_PinPowerOffCover(true);HomeMinimal_ClearStandbyCover();++mount_generation;
    assert(HomeMinimal_AttachPoweredOffCover(&obj,latest,84,116)&&attached->id==42);
    assert(HomeMinimal_AttachPoweredOffCover(&obj,latest,84,116)); // repeated display attempt
    HomeMinimal_ClearPowerOffCover();
    // Reading goes on after the wake and the device sleeps again: the card was mounted anew and Home never compared the
    // cover. The second sleep used to show "EPUB".
    assert(!HeroMatches(latest)&&HomeMinimal_AttachStandbyCover(&obj,latest,84,116)&&attached->id==42);
    HomeMinimal_ClearStandbyCover();
    // Another book than the one of the big cover: its small one, else nothing.
    assert(!HomeMinimal_AttachStandbyCover(&obj,"other",84,116));
    small_path="other";small=std::make_shared<RasterImage>(RasterImage{7});
    assert(HomeMinimal_AttachStandbyCover(&obj,"other",84,116)&&attached->id==7);
    latest="other";HomeMinimal_PinPowerOffCover(true);HomeMinimal_ClearStandbyCover();small.reset();++mount_generation;
    assert(HomeMinimal_AttachPoweredOffCover(&obj,latest,84,116)&&attached->id==7);
    latest="book";HomeMinimal_ClearPowerOffCover();
    s_hero.mount=mount_generation;
    HomeMinimal_PinPowerOffCover(false);++mount_generation;
    assert(!HomeMinimal_AttachPoweredOffCover(&obj,"different",84,116));
    assert(HomeMinimal_AttachPoweredOffCover(&obj,latest,84,116)); // wrong path does not consume pin
    s_hero.mount=mount_generation;HomeMinimal_PinPowerOffCover(false);++mount_generation;
    assert(HomeMinimal_AttachPoweredOffCover(&obj,latest,84,116));
    HomeMinimal_PinPowerOffCover(false);assert(HomeMinimal_AttachPoweredOffCover(&obj,latest,84,116));
    s_hero.image.reset();HomeMinimal_PinPowerOffCover(false);assert(!HomeMinimal_AttachPoweredOffCover(&obj,latest,84,116));
    // The sleep screen that is a cover: only one that is sharp enough, enlarged, and kept for the power-off screen as well.
    home_book=latest="book";s_hero.mount=mount_generation;s_hero.image=std::make_shared<RasterImage>(RasterImage{50,684,1000});
    // 1.8.8: it fills the panel, cut evenly; when that cannot be made, whole as before; a square one stays whole.
    ++mount_generation;assert(HomeMinimal_AttachSleepCover(&obj,684,1216)&&attached->id==1050&&enlarged);
    fill_fails=true;assert(HomeMinimal_AttachSleepCover(&obj,684,1216)&&attached->id==50&&enlarged);fill_fails=false;
    {auto keep=s_hero.image;s_hero.image=std::make_shared<RasterImage>(RasterImage{54,862,862});
     assert(HomeMinimal_AttachSleepCover(&obj,684,1216)&&attached->id==54);s_hero.image=keep;}
    assert(HomeMinimal_AttachSleepCover(&obj,684,1216)&&attached->id==1050);
    HomeMinimal_PinPowerOffCover(true);++mount_generation;assert(HomeMinimal_AttachPoweredOffCover(&obj,latest,84,116)&&attached->id==50&&!enlarged);
    HomeMinimal_ClearStandbyCover();HomeMinimal_ClearPowerOffCover();
    s_hero.image=std::make_shared<RasterImage>(RasterImage{51,228,300});assert(HomeMinimal_AttachSleepCover(&obj,684,1216));
    s_hero.image=std::make_shared<RasterImage>(RasterImage{52,140,200});assert(!HomeMinimal_AttachSleepCover(&obj,684,1216));
    // The book read last is not the one Home shows (an audiobook was played since): the cover of Home.
    s_hero.image=std::make_shared<RasterImage>(RasterImage{53,600,900});latest="other";small_path="other";
    small=std::make_shared<RasterImage>(RasterImage{8,140,200});
    assert(HomeMinimal_AttachSleepCover(&obj,684,1216)&&attached->id==1053);
    home_book="other";assert(!HomeMinimal_AttachSleepCover(&obj,684,1216));
    small.reset();latest=home_book="book";HomeMinimal_ClearStandbyCover();s_hero.image.reset();
    assert(!HomeMinimal_AttachSleepCover(&obj,684,1216));
    // 1.9.0: with Book cover chosen, that screen stays when the device switches itself off after sleeping: the same
    // picture, whatever became of the covers in memory, also after a failed try, and only until the pin is cleared.
    sleep_screen=MlSleepScreen::Cover;
    const auto cover=[](int id){return std::make_shared<RasterImage>(RasterImage{id,684,1000});};
    s_hero.path=latest=home_book="book";s_hero.image=cover(60);
    assert(HomeMinimal_AttachSleepCover(&obj,684,1216)&&attached->id==1060);
    HomeMinimal_PinPowerOffCover(true);HomeMinimal_ClearStandbyCover();++mount_generation;s_hero.image=cover(61);
    for(int i=0;i<2;++i)assert(HomeMinimal_AttachSleepCover(&obj,684,1216,true)&&attached->id==1060);
    s_hero.image.reset();assert(HomeMinimal_AttachSleepCover(&obj,684,1216,true)&&attached->id==1060);
    HomeMinimal_ClearPowerOffCover();assert(!HomeMinimal_AttachSleepCover(&obj,684,1216,true));
    // Slept with the cover of Home, because an audiobook was played last: that one stays.
    latest="audio";s_hero.image=cover(62);assert(HomeMinimal_AttachSleepCover(&obj,684,1216)&&attached->id==1062);
    HomeMinimal_PinPowerOffCover(true);s_hero.image.reset();
    assert(HomeMinimal_AttachSleepCover(&obj,684,1216,true)&&attached->id==1062);HomeMinimal_ClearStandbyCover();
    // Switched off by hand, without sleeping first. The pin of an earlier sleep is not made or used.
    latest="book";s_hero.image=cover(63);HomeMinimal_PinPowerOffCover(false);s_hero.image.reset();
    assert(!s_standby_pin.image&&HomeMinimal_AttachSleepCover(&obj,684,1216,true)&&attached->id==1063&&!s_standby_pin.image);
    // Only a small cover, or none: no screen of its own, and the card of Monoleaf shows the small one.
    small_path="book";small=std::make_shared<RasterImage>(RasterImage{9,140,200});HomeMinimal_PinPowerOffCover(false);
    assert(!HomeMinimal_AttachSleepCover(&obj,684,1216,true)&&HomeMinimal_AttachPoweredOffCover(&obj,latest,84,116)&&attached->id==9);
    small.reset();HomeMinimal_PinPowerOffCover(false);assert(!HomeMinimal_AttachSleepCover(&obj,684,1216,true));
    HomeMinimal_ClearPowerOffCover();s_hero.path="book";sleep_screen=MlSleepScreen::Monoleaf;
    // Names: the Library's, then those that came with the cover, then the name of the file.
    std::string title,author;s_hero.title="Cover title";s_hero.author="Cover author";
    HomeMinimal_BookNames("book",title,author);assert(title=="Cover title"&&author=="Cover author");
    known_title="Real title";known_author="Real author";
    HomeMinimal_BookNames("book",title,author);assert(title=="Real title"&&author=="Real author");
    known_title.clear();known_author.clear();HomeMinimal_BookNames("other",title,author);assert(title=="file other"&&author.empty());
    std::cout<<"PASS: external move, bookmarks/recovery tails, existing-record protection, duplicate/ambiguous/content mismatch, bounded scan, SD quiesce, digest and lengths of the records; shutdown cover snapshots and stale-cache protection\n";
}
'''
# ESP-IDF's header provides logging macros; our host stub no-ops them.
with tempfile.TemporaryDirectory() as temp:
    path = Path(temp)
    cpp = path / "test.cc"
    exe = path / "test"
    cpp.write_text(source)
    subprocess.run(["g++","-std=c++17","-O2",str(cpp),"-o",str(exe)],check=True)
    subprocess.run([str(exe),temp],check=True)
