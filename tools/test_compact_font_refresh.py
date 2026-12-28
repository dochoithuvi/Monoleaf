from pathlib import Path
import re
root = Path(__file__).resolve().parents[1] / "overlay/main"
board = (root / "boards/metalio-e-ink4-plus/config.h").read_text()
assert re.search(r"BOARD_DISPLAY_FULL_REFRESH_OPTIONS\s+\{5, 10, 15, 20\}", board)
assert re.search(r"BOARD_DISPLAY_PARTIALS_PER_FULL\s+10\b", board)
refresh = (root / "ui/common/drawing/adapter/epdiy/epd_refresh.cc").read_text()
assert 'settings.GetInt("full_refresh_n", BOARD_DISPLAY_PARTIALS_PER_FULL)' in refresh
assert 'settings.SetInt("full_refresh_n", full_refresh_count.load())' in refresh
priv = (root / "ui/apps/book/book_screen_priv.h").read_text()
size = int(re.search(r"kReadFontPageSize\s*=\s*(\d+)", priv).group(1))
assert size == 64  # one batch must hold every family whole: see the library check below
for columns in (3, 6):
    rows = (size + columns - 1) // columns
    coords = {(i % columns, i // columns) for i in range(size)}
    assert len(coords) == size and max(y for x, y in coords) < rows
sheet = (root / "ui/apps/book/settings/book_settings_sheet.cc").read_text()
assert "const int i = order[slot];" in sheet
assert "static_cast<intptr_t>(i)" in sheet
assert "MlFontOpenFamily" not in sheet
assert "slot % columns" in sheet and "slot / columns" in sheet
settings = (root / "ui/apps/settings/settings_screen.cc").read_text()
assert "for(int count:kEpdFullRefreshOptions)" in settings
assert "EpdSetFullRefreshCount(value)" in settings
print("PASS refresh option/default/persistence wiring and compact font-grid source checks")

# Quality defaults retain periodic GC and physical error recovery.
assert re.search(r"BOARD_REFRESH_PROFILE_DEFAULT\s+0\b", board)
assert re.search(r"BOARD_READER_AA_DEFAULT\s+1\b", board)
assert re.search(r"BOARD_READER_AA_STRENGTH_DEFAULT\s+2\b", board)
assert "d153q_refresh" in refresh
assert "MonoleafRestoreUiQuality();" in refresh
assert "page_refresh_due || (!typing && partials_before >= refresh_limit)" in refresh  # 1.5.6: postponed while typing
assert "epd_refresh_route::Select(promote || reset_gray, analysis.writes_gray" in refresh
assert "Drive::Gc ? MODE_GC16" in refresh and "Drive::Gl ? MODE_GL16 : MODE_DU" in refresh
assert "my_waveform_fast_du()" in refresh
assert "profile >= 2 || ota_progress" in refresh
assert "state_unknown" in refresh
print("PASS Clear with AA, pixel-aware DU/GL, periodic GC and recovery preserved")

# Files of one family share a card, whatever names their download gave them; the page buttons are finger-sized.
import subprocess
import tempfile
naming = sheet[sheet.index("static std::pair<std::string,std::string> MlFontName("):sheet.index('// File-style family name -> readable label')]
with tempfile.TemporaryDirectory() as tmp:
    (Path(tmp) / "n.cc").write_text("""
#include <cassert>
#include <cctype>
#include <cstring>
#include <string>
#include <utility>
static bool IsTtfFileName(const char* n){const auto l=strlen(n);return l>4&&(!strcmp(n+l-4,".ttf")||!strcmp(n+l-4,".otf"));}
""" + naming + """
static void Is(const char* file,const char* family,const char* style){const auto n=MlFontName(file);assert(n.first==family&&n.second==style);}
int main(){
    Is("/x/Bitter-VariableFont_wght.ttf","Bitter","Regular");Is("Bitter-Italic-VariableFont_wght.ttf","Bitter","Italic");
    Is("Lora[wght].ttf","Lora","Regular");Is("Lora-Italic[wght].ttf","Lora","Italic");Is("Literata-Bold (2).ttf","Literata","Bold (2)");
    Is("Be Vietnam Pro Regular.ttf","Be Vietnam Pro","Regular");Is("Readerly_BI.ttf","Readerly","Bold Italic");
    Is("Source (Test).ttf","Source (Test)","Regular");Is("[odd].ttf","[odd]","Regular");Is(" (2).ttf"," (2)","Regular");Is("A ().ttf","A ()","Regular");
    Is("Old (2).ef","Old (2)","");
}
""")
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", str(Path(tmp) / "n.cc"), "-o", tmp + "/n"], check=True)
    subprocess.run([tmp + "/n"], check=True)
assert "UiSy(batch_count > 1 && !landscape ? 54 : 34)" in sheet and "std::max<int>(UiSx(76),pager_h)" in sheet

# "Get fonts" and "Dictionaries": the list and files in fonts/library, and the real downloader on a host with a fake
# server and card. The dictionaries of the test are made up.
import hashlib
import struct
import subprocess
import tempfile

repo = root.parents[1]
library = repo / "fonts/library"
catalog = (library / "catalog.txt").read_text(encoding="utf-8")
listed = [line.split("|") for line in catalog.splitlines() if line.startswith("file|")]
assert len(listed) + 8 <= size  # room for the bundled fonts and a few of the owner's own
for _, name, length, digest in listed:
    data = (library / name).read_bytes()
    assert len(data) == int(length) and hashlib.sha256(data).hexdigest() == digest, name
    assert (library / (name.rsplit("-", 1)[0] + "-OFL.txt")).is_file(), name
assert {p.name for p in library.glob("*.ttf")} == {line[1] for line in listed}
# The dictionaries that are offered: whole sets, each with its licence, also inside the set.
sets = repo / "dictionaries/library"
offered = [line.split("|") for line in (sets / "catalog.txt").read_text(encoding="utf-8").splitlines() if line.startswith("file|")]
for _, name, length, digest in offered:
    data = (sets / name).read_bytes()
    assert len(data) == int(length) and hashlib.sha256(data).hexdigest() == digest, name
stems = {name.split(".")[0] for _, name, _, _ in offered}
assert {p.name for p in sets.iterdir()} == {line[1] for line in offered} | {f"{stem}-LICENSE.txt" for stem in stems} | {"catalog.txt"}
for _, name, _, _ in offered:
    if name.endswith((".dict", ".hints")):
        assert (sets / f"{name.split('.')[0]}-LICENSE.txt").read_bytes().rstrip() in (sets / name).read_bytes(), name
# The lists of word hints have the names that the reader looks for.
hints = (root / "business/reader/monoleaf_word_hints.h").read_text().split("kListFiles[] = {", 1)[1].split("}", 1)[0]
assert {line[1] for line in offered if line[1].endswith(".hints")} == {part.strip(' "') for part in hints.split(",")}
nav = (root / "ui/apps/book/book_nav.cc").read_text()
assert "ScreenNavigateTo(MonoleafFontStore_Create, ResumeReadingSettings);" in nav
assert "OpenReadingFontStore();" in sheet
assert "ScreenNavigateTo(MonoleafFontStore_Create);" in (root / "ui/apps/settings/settings_font_tab.cc").read_text()

fakes = {
    "esp_app_desc.h": '#pragma once\nstruct esp_app_desc_t{const char* version;};inline const esp_app_desc_t* esp_app_get_description(){static esp_app_desc_t d{"1"};return &d;}\n',
    "esp_heap_caps.h": '#pragma once\n#include <cstdlib>\n#define MALLOC_CAP_DMA 1\n#define MALLOC_CAP_INTERNAL 2\n#define MALLOC_CAP_DEFAULT 4\n#define MALLOC_CAP_SPIRAM 8\n#define MALLOC_CAP_8BIT 16\ninline void* heap_caps_malloc(size_t n,int){return malloc(n);}inline void heap_caps_free(void* p){free(p);}\n',
    "esp_log.h": '#pragma once\n#define ESP_LOGI(t,...) ((void)(t))\n#define ESP_LOGW(t,...) ((void)(t))\n',
    "psa/crypto.h": r"""#pragma once
#include <cstdint>
#include <cstring>
#include <string>
using psa_status_t=int;constexpr int PSA_SUCCESS=0,PSA_ALG_SHA_256=1;
struct psa_hash_operation_t{uint32_t h[8];std::string rest;uint64_t n;};
#define PSA_HASH_OPERATION_INIT {}
namespace sim{inline int open_hashes=0;}
inline void Block(uint32_t* h,const uint8_t* p){
    static uint32_t k[64];static bool made=false;
    if(!made){made=true;int f=0;for(int c=2;f<64;++c){bool prime=true;for(int d=2;d*d<=c;++d)prime=prime&&c%d;
        if(prime){long double r=__builtin_cbrtl(c);k[f++]=uint32_t((r-(long)r)*4294967296.0L);}}}
    uint32_t w[64];auto rr=[](uint32_t x,int s){return x>>s|x<<(32-s);};
    for(int i=0;i<16;++i)w[i]=uint32_t(p[i*4])<<24|p[i*4+1]<<16|p[i*4+2]<<8|p[i*4+3];
    for(int i=16;i<64;++i)w[i]=w[i-16]+(rr(w[i-15],7)^rr(w[i-15],18)^w[i-15]>>3)+w[i-7]+(rr(w[i-2],17)^rr(w[i-2],19)^w[i-2]>>10);
    uint32_t a[8];memcpy(a,h,32);
    for(int i=0;i<64;++i){uint32_t t=a[7]+(rr(a[4],6)^rr(a[4],11)^rr(a[4],25))+((a[4]&a[5])^(~a[4]&a[6]))+k[i]+w[i];
        uint32_t u=(rr(a[0],2)^rr(a[0],13)^rr(a[0],22))+((a[0]&a[1])^(a[0]&a[2])^(a[1]&a[2]));
        memmove(a+1,a,28);a[4]+=t;a[0]=t+u;}
    for(int i=0;i<8;++i)h[i]+=a[i];
}
inline int psa_hash_setup(psa_hash_operation_t* o,int){const uint32_t s[8]={0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};memcpy(o->h,s,32);o->rest.clear();o->n=0;++sim::open_hashes;return 0;}
inline int psa_hash_update(psa_hash_operation_t* o,const uint8_t* d,size_t n){o->n+=n;o->rest.append((const char*)d,n);size_t i=0;for(;i+64<=o->rest.size();i+=64)Block(o->h,(const uint8_t*)o->rest.data()+i);o->rest.erase(0,i);return 0;}
inline int psa_hash_finish(psa_hash_operation_t* o,uint8_t* out,size_t,size_t* len){uint64_t bits=o->n*8;std::string& r=o->rest;r+=char(0x80);while(r.size()%64!=56)r+=char(0);for(int i=7;i>=0;--i)r+=char(bits>>(i*8));for(size_t i=0;i<r.size();i+=64)Block(o->h,(const uint8_t*)r.data()+i);for(int i=0;i<32;++i)out[i]=o->h[i/4]>>(24-i%4*8);*len=32;return 0;}
inline int psa_hash_abort(psa_hash_operation_t*){--sim::open_hashes;return 0;}
""",
    "boards/common/board/board.h": r"""#pragma once
#include <cstring>
#include <fstream>
#include <functional>
#include <memory>
#include <sstream>
#include <string>
namespace sim{
inline std::string library,asked;inline bool online=true;inline int status=200,requests=0;
inline size_t cut=std::string::npos;inline bool damage=false;inline std::function<void()> reading;inline std::string catalog;
}
class Http{public:std::string body;size_t at=0;bool cancelled=false;
    void SetTimeout(int){}void SetHeader(const std::string&,const std::string&){}
    bool Open(const std::string&,const std::string& url){
        const std::string main="https://raw.githubusercontent.com/dochoithuvi/Monoleaf/main/";
        const std::string base=main+(url.compare(main.size(),5,"fonts")==0?"fonts/library/":"dictionaries/library/");
        if(url.compare(0,base.size(),base)!=0)abort();
        ++sim::requests;const std::string name=url.substr(base.size());sim::asked+=name+" ";
        if(name=="catalog.txt"&&!sim::catalog.empty())body=sim::catalog;
        else{std::ifstream f(sim::library+"/"+name,std::ios::binary);std::stringstream s;s<<f.rdbuf();body=s.str();}
        if(sim::damage&&name!="catalog.txt")body[body.size()/2]^=1;
        return sim::online;}
    int GetStatusCode(){return sim::status;}void Close(){}void Cancel(){cancelled=true;}
    int Read(char* out,size_t n){if(at>=20000&&sim::reading){auto f=std::move(sim::reading);sim::reading=nullptr;f();return -1;}
        if(cancelled||at>=sim::cut)return -1;
        n=std::min({n,body.size()-at,size_t(1460)});memcpy(out,body.data()+at,n);at+=n;return int(n);}
};
struct Network{std::unique_ptr<Http> CreateHttp(int){return std::make_unique<Http>();}};
struct Board{Network net;static Board& GetInstance(){static Board b;return b;}bool IsWifiConfigMode(){return false;}bool EnsureNetworkReady(int){return true;}Network* GetNetwork(){return &net;}};
""",
    "boards/common/storage/SdCardManager.hpp": '#pragma once\nnamespace sim{inline bool card=true;}struct SdCardManager{static SdCardManager& GetInstance(){static SdCardManager m;return m;}bool IsMounted(){return sim::card;}};\n',
    "boards/common/storage/sd_access.h": '#pragma once\nnamespace sim{inline bool taken=false;}struct SdAccessTransaction{~SdAccessTransaction(){}explicit operator bool()const{return !sim::taken;}};\n',
    "infra/storage/sd_paths.h": '#pragma once\n#define SD_MOUNT_POINT "card"\n#define SD_APP_ROOT SD_MOUNT_POINT "/app"\n#define SD_PATH_FONT_SRC SD_APP_ROOT "/fonts_ttf"\n',
    "sysmgmt/power/policy/power_policy.h": '#pragma once\nenum class PowerNeed{OtaDownload};struct PowerNeedHold{explicit PowerNeedHold(PowerNeed){}~PowerNeedHold(){}};\n',
    "sysmgmt/tasks/task_executor.h": '#pragma once\n#include <functional>\nenum class TaskDomain{NetworkIo,Transfer};namespace sim{inline bool room=true;}struct TaskExecutor{static bool Schedule(std::function<void()> f,TaskDomain){if(!sim::room)return false;f();return true;}};\n',
}
store = (root / "business/reader/monoleaf_font_store.cc").read_text()
program = store + r"""
#include <cassert>
#include <iostream>
#include <set>
#include <dirent.h>
static std::set<std::string> Card(){std::set<std::string> out;if(DIR* d=opendir(SD_PATH_FONT_SRC)){while(auto* e=readdir(d))if(std::string(e->d_name).size()>2)out.insert(e->d_name);closedir(d);}return out;}
static FontStorePage List(){FontStorePage p;assert(FontStoreFetch(Shelf::kFonts,"",[&](FontStorePage r){p=std::move(r);}));return p;}
static std::vector<int> steps;
static FontStoreResult Get(const ml_fonts::Family& f){FontStoreResult r;steps.clear();assert(FontStoreInstall(Shelf::kFonts,f,[](int p){steps.push_back(p);},[&](FontStoreResult x){r=x;}));assert(!FontStoreBusy()&&sim::open_hashes==0);return r;}
static std::string Words(){std::string s;const std::string dir=DictionaryFolder();if(DIR* d=opendir(dir.c_str())){std::set<std::string> n;while(auto* e=readdir(d))if(e->d_name[0]!='.'||std::string(e->d_name).size()>2)n.insert(e->d_name);closedir(d);for(auto& i:n)s+=i+" ";}return s;}
static FontStorePage Sets(const std::string& chosen=""){FontStorePage p;assert(FontStoreFetch(Shelf::kDictionaries,chosen,[&](FontStorePage r){p=std::move(r);}));assert(p.installed.size()==p.families.size());return p;}
static FontStoreResult GetSet(const ml_fonts::Family& f){FontStoreResult r;assert(FontStoreInstall(Shelf::kDictionaries,f,[](int){},[&](FontStoreResult x){r=x;}));assert(!FontStoreBusy()&&sim::open_hashes==0);return r;}
static std::string Say(const std::string& chosen,const std::string& word){StarDict d;d.Use(StarDict::Find(DictionaryFolder(),nullptr,chosen));DictionaryEntry e;return d.Lookup(word,e)==DictionaryResult::kFound?e.text:"-";}
static void Dictionaries(const std::string& served){
    sim::library=served+"/one";sim::requests=0;
    // The list: only whole sets, the .ifo last; a font is not a dictionary and the other way round.
    std::vector<ml_fonts::Family> f;const std::string h(64,'a');
    const auto one=[&](std::initializer_list<const char*> names,const char* size="5"){std::string l="monoleaf-dictionaries 1\nfamily|D|n\n";for(auto* n:names)l+=std::string("file|")+n+"|"+size+"|"+h+"\n";
        assert(ml_fonts::ParseCatalog(l,f,Shelf::kDictionaries)&&f.size()<2);return f.size()==1;};
    assert(one({"a_b-1.dict","a_b-1.idx","a_b-1.ifo"})&&f[0].set=="a_b-1"&&f[0].Bytes()==15&&one({"a.dict","a.idx","a.ifo"},"67108864")&&!one({"a.dict","a.idx","a.ifo"},"67108865"));
    assert(!one({"a.ifo","a.idx","a.dict"})&&!one({"a.dict","a.idx"})&&!one({"a.dict","b.idx","a.ifo"})&&!one({"a.dict","a.idx","a.ifo","a.ifo"})&&!one({}));
    for(const char* bad:{"a.dict.dz","a.idx.gz","a.ttf",".dict","../a.dict","x/a.dict","a..dict","a b.dict","-a.dict","adict"})assert(!one({bad,"a.idx","a.ifo"}));
    assert(!ml_fonts::ParseCatalog("monoleaf-fonts 1\n",f,Shelf::kDictionaries)&&!ml_fonts::ParseCatalog("monoleaf-dictionaries 1\n",f));
    // Nothing on the card yet.
    auto list=Sets();assert(list.ok&&!list.offline&&list.families.size()==2&&list.used.empty()&&!list.installed[0]&&!list.installed[1]);
    const auto big=list.families[0],small=list.families[1];assert(big.set=="Big"&&small.set=="Small");
    sim::online=false;list=Sets();assert(!list.ok&&!list.error.empty());sim::online=true;
    // Cut off or cancelled before the end: there is no set that can be used.
    sim::reading=[]{FontStoreCancelInstall();};auto r=GetSet(big);assert(r.cancelled&&Words().empty()&&Say("","w100")=="-");
    sim::damage=true;assert(!GetSet(big).ok&&Words().empty());sim::damage=false;
    {auto part=big;part.files.resize(1);r=GetSet(part);assert(r.ok&&Words()=="Big.dict "&&Sets().used.empty()&&!Sets().installed[0]);}
    // The rest only.
    sim::asked.clear();assert(GetSet(big).ok&&sim::asked=="Big.idx Big.ifo "&&Words()=="Big.dict Big.idx Big.ifo "&&Say("","w100")=="one 100");
    list=Sets();assert(list.used=="Big"&&list.installed[0]&&!list.installed[1]);
    // Two sets: the chosen one; the first by name when it is not there any more.
    assert(GetSet(small).ok&&Say("Small","cat")=="small"&&Say("Small","w100")=="-"&&Say("Big","w100")=="one 100"&&Say("Gone","w100")=="one 100");
    assert(Sets().used=="Big"&&Sets("Small").used=="Small"&&Sets("Gone").used=="Big"&&Sets("../x").used=="Big");
    // Sets copied by hand can be chosen as well, also without the network; damaged ones are not shown.
    mkdir((std::string(DictionaryFolder())+"/My set").c_str(),0775);
    for(const char* e:{".dict",".idx",".ifo"}){std::ifstream in(served+"/one/Small"+e,std::ios::binary);std::ofstream o(std::string(DictionaryFolder())+"/My set/own"+e,std::ios::binary);o<<in.rdbuf();}
    {std::ofstream o(std::string(DictionaryFolder())+"/bad.ifo");o<<"x";}
    list=Sets("My set/own");assert(list.families.size()==3&&list.used=="My set/own"&&list.families[2].set==list.used&&list.families[2].name=="Small words"&&list.installed[2]&&list.families[2].Bytes()>0);
    sim::online=false;list=Sets("My set/own");assert(list.ok&&list.offline&&list.families.size()==3&&list.used=="My set/own"&&list.families[0].set=="Big");sim::online=true;
    assert(Say("My set/own","cat")=="small");
    sim::card=false;list=Sets();assert(list.ok&&list.families.size()==2&&list.used.empty()&&!list.installed[0]);sim::card=true;
    sim::taken=true;assert(Sets().used.empty());sim::taken=false;
    // A new edition under the same name: until its last file is there, the old and the new are never used together.
    sim::library=served+"/two";list=Sets();const auto next=list.families[0];assert(next.set=="Big"&&!list.installed[0]&&list.families.size()==3);
    {auto wrong=next;wrong.files[0].sha256=h;assert(!GetSet(wrong).ok&&Say("Big","w100")=="one 100");}
    sim::taken=true;assert(!GetSet(next).ok);sim::taken=false;assert(Say("Big","w100")=="one 100");
    {auto part=next;part.files[1].sha256=h;assert(!GetSet(part).ok&&Words().find("Big.ifo")==std::string::npos&&Say("Big","w100")=="-");}
    assert(GetSet(next).ok&&Say("Big","w100")=="second 100"&&Sets("Big").installed[0]&&Words().find("part")==std::string::npos);
    std::cout<<"PASS Dictionaries: list, whole sets only, choice, own sets, offline, new edition\n";
}
// The published sets, read by the code of the device: common words of a book, and no more than a few reads for each.
static void Published(const std::string& served){
    sim::library=served;auto list=Sets("English-Vietnamese");assert(list.ok&&list.families.size()>=3&&list.used=="English-Vietnamese");
    const char* const sets[]={"English-Vietnamese","English-Spanish","WordNet"};
    for(int i=0;i<3;++i)assert(list.families[i].set==sets[i]&&list.installed[i]);
    for(const char* set:sets){
        StarDict d;d.Use(StarDict::Find(DictionaryFolder(),nullptr,set));DictionaryEntry e;
        for(const char* w:{"house","Houses","went","better","children","running","happily","ephemeral","well-known","May","thought","women","told","leaves","sat","colour","ma'am","new","white","table","eat","problem","off","machines"}){
            assert(d.Lookup(w,e)==DictionaryResult::kFound&&!e.text.empty()&&e.text.size()<=StarDict::kMaxTextBytes+5&&d.IndexReads()<=24);}
        assert(d.Lookup("went",e)==DictionaryResult::kFound&&e.word=="went"&&e.text.size()>300);  // with the entry of go
        assert(d.Lookup("xqzzt",e)==DictionaryResult::kNoEntry&&d.Lookup("00-database-info",e)==DictionaryResult::kFound);
    }
    std::cout<<"PASS the published dictionaries\n";
}
int main(int,char** argv){
    sim::library=argv[1];
    // What is not understood is skipped, with the whole family it belongs to; nothing can leave the font folder.
    std::vector<ml_fonts::Family> f;const std::string h(64,'a');
    assert(!ml_fonts::ParseCatalog("",f)&&!ml_fonts::ParseCatalog("<html>404",f)&&!ml_fonts::ParseCatalog("monoleaf-fonts 2\n",f));
    const auto one=[&](const std::string& l){assert(ml_fonts::ParseCatalog("monoleaf-fonts 1\r\nnew|x\r\nfamily|A|n|later\r\nfile|A-Bold.ttf|5|"+h+"\r\n"+l,f));return f.size();};
    assert(one("")==1&&f[0].Bytes()==5&&f[0].note=="n"&&one("file|B.otf|7|"+h)==1&&f[0].files.size()==2);
    for(const char* bad:{"../A.ttf","a/b.ttf",".A.ttf","A.ttf.exe",".ttf","A B.ttf","-A.ttf","A:.ttf"})assert(one(std::string("file|")+bad+"|5|"+h)==0);
    for(const char* bad:{"","0","-1","9999999999999999999999","8388609","5x"})assert(one(std::string("file|B.ttf|")+bad+"|"+h)==0);
    assert(one("file|B.ttf|5|"+h.substr(1))==0&&one("file|B.ttf|5|"+h.substr(1)+"G")==0&&one("family||x\nfile|C.ttf|5|"+h)==1);
    // The published list.
    auto list=List();assert(list.ok&&list.families.size()>=9);for(auto i:list.installed)assert(!i);
    const auto a=list.families[0],b=list.families[1];
    // Offline, refused, no list, no card, no room: told, nothing written.
    sim::online=false;assert(!List().ok&&!Get(a).ok);sim::online=true;
    sim::status=404;assert(!List().ok&&!Get(a).error.empty());sim::status=200;
    sim::catalog="<html>";assert(!List().ok);sim::catalog=std::string(70000,'x');assert(!List().ok);sim::catalog.clear();
    sim::card=false;assert(!Get(a).ok);sim::card=true;
    sim::room=false;assert(!FontStoreInstall(Shelf::kFonts,a,[](int){},[](FontStoreResult){})&&!FontStoreBusy());sim::room=true;
    assert(Card().empty());
    // Damaged or cut off: no file under its real name, no rest left behind.
    sim::damage=true;auto r=Get(a);assert(!r.ok&&r.error.find("damaged")!=std::string::npos&&Card().empty());sim::damage=false;
    sim::cut=50000;r=Get(a);assert(!r.ok&&!r.cancelled&&Card().empty());sim::cut=std::string::npos;
    // Cancelled in the second file: the first stays, and the next try asks only for the rest.
    {ml_fonts::Family first=a;first.files.resize(1);assert(Get(first).ok);}
    sim::reading=[]{FontStoreCancelInstall();};r=Get(a);assert(!r.ok&&r.cancelled&&Card().size()==1);
    assert(!List().installed[0]);sim::requests=0;r=Get(a);assert(r.ok&&sim::requests==3&&Card().size()==4);
    assert(steps.back()==1000&&std::is_sorted(steps.begin(),steps.end())&&steps.front()>200);
    list=List();assert(list.installed[0]&&!list.installed[1]);
    // An older file of the same name is replaced, a correct one is not asked for again.
    {std::FILE* o=std::fopen(PathOf(Shelf::kFonts,b.files[0]).c_str(),"wb");std::fputs("old",o);std::fclose(o);}
    // The card goes to USB just before the new file is put in place: the old one is still there.
    sim::taken=true;r=Get(b);assert(!r.ok&&r.error.find("in use")!=std::string::npos);sim::taken=false;
    {char old[4]={};std::FILE* o=std::fopen(PathOf(Shelf::kFonts,b.files[0]).c_str(),"rb");assert(o&&std::fread(old,1,3,o)==3&&std::string(old)=="old");std::fclose(o);}
    assert(Get(b).ok&&List().installed[1]&&Card().size()==8);sim::requests=0;assert(Get(b).ok&&sim::requests==0);
    // Same length, other content.
    {std::FILE* o=std::fopen(PathOf(Shelf::kFonts,b.files[1]).c_str(),"r+b");std::fputs("old",o);std::fclose(o);}
    assert(Get(b).ok&&sim::requests==1);
    std::cout<<"PASS Get fonts: list, checks, cancel, resume and replace\n";
    Dictionaries(argv[2]);
    // As if they had been downloaded: the same folder, only linked.
    for(const auto& n:{"English-Vietnamese","English-Spanish","WordNet"})for(const char* e:{".dict",".idx",".ifo"})assert(symlink((std::string(argv[3])+"/"+n+e).c_str(),(std::string(DictionaryFolder())+"/"+n+e).c_str())==0);
    Published(argv[3]);
}
"""


def dictionary(folder, stem, book, words):
    index, text = b"", b""
    for word, meaning in sorted(words):
        index += word.encode() + b"\0" + struct.pack(">II", len(text), len(meaning))
        text += meaning.encode()
    info = f"StarDict's dict ifo file\nversion=2.4.2\nbookname={book}\nwordcount={len(words)}\nidxfilesize={len(index)}\nsametypesequence=m\n"
    lines = [f"family|{book}|Test"]
    for extension, data in ((".dict", text), (".idx", index), (".ifo", info.encode())):
        (folder / (stem + extension)).write_bytes(data)
        lines.append(f"file|{stem}{extension}|{len(data)}|{hashlib.sha256(data).hexdigest()}")
    return lines


with tempfile.TemporaryDirectory() as temp:
    temp = Path(temp)
    (temp / "card").mkdir()
    for edition, text in (("one", "one"), ("two", "second")):
        served = temp / "served" / edition
        served.mkdir(parents=True)
        lines = ["monoleaf-dictionaries 1"]
        lines += dictionary(served, "Big", "Big words", [(f"w{i}", f"{text} {i}") for i in range(4000)])
        lines += dictionary(served, "Small", "Small words", [("cat", "small")])
        (served / "catalog.txt").write_text("\n".join(lines) + "\n")
    for name, content in fakes.items():
        path = temp / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content)
    (temp / "store.cc").write_text(program)
    subprocess.run(["g++", "-std=c++17", "-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                    "-Wall", "-Wextra", "-Werror", "-Wno-ignored-attributes", "-I", str(temp), "-I", str(root), str(temp / "store.cc"),
                    str(root / "business/reader/monoleaf_stardict.cc"),
                    "-o", str(temp / "store")], check=True)
    subprocess.run([str(temp / "store"), str(library), str(temp / "served"), str(sets)], cwd=temp, check=True)

# One dictionary is in use: the choice is stored once, by the UI task, and a book that is open uses it at once.
page = (root / "ui/home/monoleaf_font_store_ui.cc").read_text()
use = page.split("void UseDictionary(", 1)[1].split("\n}\n", 1)[0]
assert use.index("if (MonoleafDictionary() != set)") < use.index("MonoleafSetDictionary(set);") < use.index("DictionaryLookForFiles();")
assert page.count("UseDictionary(event->set);") == 1 and page.count("UseDictionary(family.set);") == 1
card = (root / "ui/apps/book/reader/monoleaf_dictionary_card.cc").read_text()
assert "Schedule([chosen = MonoleafDictionary()] {" in card and "StarDict::Find(DictionaryFolder(), &refused, chosen)" in card
assert "MonoleafDictionary" not in store and "Settings" not in store.split("namespace {", 1)[1].replace("Connect in Settings", "")
settings = (root / "ui/apps/settings/settings_screen.cc").read_text()
assert "ScreenNavigateTo(MonoleafDictionaryStore_Create);" in settings.split("static void BuildHomePage(", 1)[1].split("\n}\n", 1)[0]
