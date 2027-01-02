"""Compile the actual pure C++ library grouping helpers on the host."""
from pathlib import Path
import subprocess
import tempfile

root=Path(__file__).resolve().parents[1]
library = (root / "overlay/main/ui/home/monoleaf_library.cc").read_text()
# Catch accidental whole-file duplication before the expensive firmware build.
for signature in ("static void Walk(", "static void ShowPage() {",
                  "static void ApplyFilter(){", "lv_obj_t* MonoleafLibrary_Create() {"):
    assert library.count(signature) == 1, f"unexpected definition count: {signature}"
assert library.rstrip().endswith("return scr;\n}"), "unexpected library source tail"
walk = library[library.index("struct WalkLimits {"):library.index("struct ScanResult")]
# Verify both group tabs use the shared asynchronous cover path.
assert "const bool group_covers=GroupList();" in library
assert "if(!GroupList() || idx>=s.groups.size())return;" in library
assert "if(DetectFormatByPath(b.path.c_str())==BookFormat::kEpub){" in library
assert "if(s.filter==1)LoadVisibleCovers();" not in library
source=r'''
#include "monoleaf_library_groups.h"
#include <atomic>
#include <cassert>
#include <dirent.h>
#include <sys/stat.h>
#include <fstream>
#include <map>
#include <filesystem>
static constexpr int kMaxBooks=5000;
static constexpr size_t kLightBooks=2000, kScanFreeBytes=3*1024*1024;
#define MALLOC_CAP_SPIRAM 1
static size_t psram=9*1024*1024;
static size_t heap_caps_get_free_size(int){return psram;}
struct Book { std::string path, title; };
enum class BookFormat { kUnknown, kEpub };
static bool quiescing=false;
static bool SdAccessIsQuiescing(){return quiescing;}
static BookFormat DetectFormatByPath(const char* p){
    return std::filesystem::path(p).extension()==".epub"?BookFormat::kEpub:BookFormat::kUnknown;
}
static std::string TitleFromPath(const char* p){return std::filesystem::path(p).stem().string();}
''' + walk + r'''
int main(int argc,char** argv){
    assert(argc==2);
    const auto dir=std::filesystem::path(argv[1])/"books";
    std::filesystem::create_directories(dir/"Fiction"/"Mystery");
    std::filesystem::create_directories(dir/"$hidden");
    std::filesystem::create_directories(dir/".hidden");
    for(const auto& f:{dir/"root.epub",dir/"Fiction"/"Mystery"/"nested.epub",dir/"$hidden"/"ignored.epub",dir/".hidden"/"ignored.epub",dir/"notes.txt"})std::ofstream(f).put('x');
    std::vector<Book> scanned;
    std::atomic<uint32_t> current{7};
    WalkLimits limits{current,7};
    Walk(dir.string(),0,scanned,limits);
    assert(scanned.size()==2&&!limits.more);
    assert(std::any_of(scanned.begin(),scanned.end(),[](const Book& b){return b.title=="nested";}));
    // Once the cap is reached, no further books can be added.
    std::vector<Book> full(kMaxBooks);
    Walk(dir.string(),0,full,limits);
    assert(full.size()==static_cast<size_t>(kMaxBooks)&&limits.more);
    // The last book that fits is not "more".
    full.resize(kMaxBooks-2);limits.more=false;
    Walk(dir.string(),0,full,limits);
    assert(full.size()==static_cast<size_t>(kMaxBooks)&&!limits.more);
    // With little PSRAM a long list ends early, and a list of up to 2,000 books never does.
    psram=2*1024*1024;
    std::vector<Book> tight(kLightBooks-1);
    Walk(dir.string(),0,tight,limits);
    assert(tight.size()>=kLightBooks&&tight.size()<=kLightBooks+1);
    tight.resize(2048);limits.more=false;
    Walk(dir.string(),0,tight,limits);
    assert(tight.size()==2048&&limits.more);
    psram=9*1024*1024;limits.more=false;
    // Nobody waits for the list any more: the card is left to others.
    current=8;
    Walk(dir.string(),0,scanned,limits);
    assert(scanned.size()==2&&!limits.more);
    current=7;quiescing=true;
    Walk(dir.string(),0,scanned,limits);
    assert(scanned.size()==2);
    using namespace ml_library;
    // Each list of groups has its own index.
    std::map<std::vector<Group>*,std::unordered_map<std::string,size_t>> indexes;
    auto AddGroup=[&](std::vector<Group>& groups,Group group){ml_library::AddGroup(groups,std::move(group),indexes[&groups]);};
    std::vector<Group> authors;
    for(auto name:{"Jane Austen"," jane  AUSTEN ","","  ","Unknown Author","Nguyễn Nhật Ánh","Nguyen Nhat Anh"})
        AddGroup(authors,AuthorGroup(name));
    SortGroups(authors);
    assert(authors.size()==4);
    assert(authors.front().key=="A:jane austen"&&authors.front().count==2);
    assert(authors.back().label=="Unknown authors"&&authors.back().count==3);
    // Cover selection must match title order, not scan order, and be isolated per author.
    std::vector<Group> covers;
    auto add_cover=[&](const char* author,const char* path,const char* title){
        auto group=AuthorGroup(author);
        group.cover_path=path;
        group.cover_sort_key=title;
        AddGroup(covers,std::move(group));
    };
    add_cover("Jane Austen","","");
    add_cover("Jane Austen","/books/Z.epub","z");
    add_cover(" jane AUSTEN ","/books/A.epub","a");
    add_cover("Jane Austen","/other/A.epub","a");
    add_cover("Jane Austen","","");
    add_cover("Other","/books/B.epub","b");
    add_cover("","/books/U.epub","u");
    add_cover("Unknown Author","/books/C.epub","c");
    add_cover("No EPUB","","");
    assert(covers.size()==4);
    assert(covers[0].count==5&&covers[0].cover_path=="/books/A.epub");
    assert(covers[1].cover_path=="/books/B.epub");
    assert(covers[2].key=="U"&&covers[2].count==2&&covers[2].cover_path=="/books/C.epub");
    assert(covers[3].cover_path.empty());
    std::vector<Group> folders;
    for(auto path:{"/sd/books/a.epub","/sd/books/Fiction/a.epub","/sd/books/Fiction/b.epub","/sd/books/Fiction/Mystery/c.epub","/sd/books/Other/Mystery/d.epub"})
        AddGroup(folders,CollectionGroup(path,"/sd/books"));
    SortGroups(folders);
    assert(folders.size()==4&&folders[0].label=="Fiction"&&folders[0].count==2);
    assert(folders[1].label=="Fiction/Mystery"&&folders[2].label=="Other/Mystery");
    assert(folders.back().label=="Uncollected");
    assert(CollectionGroup("/sd/books2/a.epub","/sd/books").key=="U");
    assert(ImportFolder("/sd/Fiction/Mystery/a.epub","/sd")=="Fiction/Mystery");
    assert(ImportFolder("/sd/a.epub","/sd").empty());
    // Collections use the same representative selection as Authors, with
    // distinct folder identities and no candidate from non-EPUB books.
    std::vector<Group> collection_covers;
    auto add_collection=[&](const char* path,const char* key,bool epub){
        auto group=CollectionGroup(path,"/sd/books");
        if(epub){group.cover_path=path;group.cover_sort_key=key;}
        AddGroup(collection_covers,std::move(group));
    };
    add_collection("/sd/books/Fiction/0.txt","0",false);
    add_collection("/sd/books/Fiction/z.epub","z",true);
    add_collection("/sd/books/Fiction/a.epub","a",true);
    add_collection("/sd/books/Fiction/tie.epub","a",true);
    add_collection("/sd/books/Fiction/Mystery/b.epub","b",true);
    add_collection("/sd/books/Other/Mystery/c.epub","c",true);
    add_collection("/sd/books/root.epub","root",true);
    add_collection("/sd/books/root2.epub","aaa",true);
    add_collection("/sd/books/Notes/n.txt","n",false);
    assert(collection_covers.size()==5);
    assert(collection_covers[0].count==4&&collection_covers[0].cover_path=="/sd/books/Fiction/a.epub");
    assert(collection_covers[1].cover_path=="/sd/books/Fiction/Mystery/b.epub");
    assert(collection_covers[2].cover_path=="/sd/books/Other/Mystery/c.epub");
    assert(collection_covers[3].key=="U"&&collection_covers[3].cover_path=="/sd/books/root2.epub");
    assert(collection_covers[4].cover_path.empty());
}
'''
with tempfile.TemporaryDirectory() as d:
    cpp=Path(d)/"test.cc"; exe=Path(d)/"test"
    cpp.write_text(source)
    subprocess.run(["g++","-std=c++17","-Wall","-Wextra","-Werror","-I",str(root/"overlay/main/business/reader"),str(cpp),"-o",str(exe)],check=True)
    subprocess.run([str(exe),d],check=True)
print("PASS: source integrity, real directory scan, authors, unknown grouping, nested collections, representative EPUB covers and import paths")
