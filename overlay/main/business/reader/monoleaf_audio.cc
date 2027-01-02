#include "monoleaf_audio.h"
#include "assets/lang_config.h"
#include "monoleaf_audio_art.h"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <unordered_set>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>
#include <mutex>
#include "boards/common/storage/sd_access.h"
#include "business/reader/book_home_snapshot.h"
#include "business/reader/list_thumbnail_cache.h"
#include "infra/image/image_decode.h"
#include "infra/storage/sd_paths.h"
#include "infra/storage/settings.h"
#include "sysmgmt/tasks/task_executor.h"

namespace {
constexpr char kAudioRoot[]=SD_APP_ROOT "/audiobooks";
constexpr char kPrefix[]=SD_APP_ROOT "/";
constexpr char kCardAudioRoot[]=SD_MOUNT_POINT "/audiobooks";
constexpr size_t kLimit=512;
constexpr size_t kRecent=4;
std::mutex mu;
bool loaded=false, dirty=false;
std::vector<std::string> recent;
std::string progress_path;
int progress=-1;
int32_t progress_pos=0,progress_duration=0;

bool Valid(const std::string& p) {
    if(MlAudioIsPath(p))return true;
    if(p.compare(0,sizeof(kPrefix)-1,kPrefix)!=0)return false;
    const auto* rel=p.c_str()+sizeof(kPrefix)-1;
    if(!SdIsValidRelativePath(rel,240))return false;
    return p.compare(0,sizeof(SD_PATH_BOOKS),SD_PATH_BOOKS "/")==0;
}
std::string Leaf(const std::string& p){return p.substr(p.find_last_of('/')+1);}
std::string Parent(const std::string& p){return p.substr(0,p.find_last_of('/'));}
void LoadLocked(){
    if(loaded)return;
    Settings prefs("ml_audio",false);
    std::vector<std::string> next;
    for(size_t i=0;i<kRecent;++i){
        auto p=prefs.GetString("r"+std::to_string(i));
        if(Valid(p)&&std::find(next.begin(),next.end(),p)==next.end())next.push_back(std::move(p));
    }
    auto pp=prefs.GetString("progress_path");
    int value=prefs.GetInt("progress",-1);
    const auto pos=prefs.GetInt("pos_ms",0),duration=prefs.GetInt("dur_ms",0);
    if(prefs.ReadFailed())return;
    recent=std::move(next);
    progress_path=MlAudioIsPath(pp)?std::move(pp):std::string();
    progress=std::clamp(value,-1,1000);
    progress_duration=std::max<int32_t>(0,duration);
    progress_pos=std::clamp<int32_t>(pos,0,progress_duration);
    loaded=true;
}
void Persist(){
    std::lock_guard<std::mutex> lock(mu);
    if(!loaded||!dirty)return;
    Settings prefs("ml_audio",true);
    bool ok=true;
    for(size_t i=0;i<kRecent;++i)
        ok=prefs.SetString("r"+std::to_string(i),i<recent.size()?recent[i]:"")&&ok;
    ok=prefs.SetString("progress_path",progress_path)&&ok;
    ok=prefs.SetInt("progress",progress)&&ok;
    ok=prefs.SetInt("pos_ms",progress_pos)&&ok;
    ok=prefs.SetInt("dur_ms",progress_duration)&&ok;
    if(prefs.Commit()&&ok)dirty=false;
}
std::string AudioRoot(const std::string& path){
    for(const char* root:{kAudioRoot,kCardAudioRoot}){
        const std::string prefix=std::string(root)+"/";
        if(path.compare(0,prefix.size(),prefix)==0)return root;
    }
    return {};
}
// Best image file directly in a folder, or nothing. Names only: no file is opened.
std::string FolderCover(const std::string& dir){
    auto* d=opendir(dir.c_str());
    if(!d)return {};
    std::string best;int best_rank=-1;
    while(auto* e=readdir(d)){
        if(SdAccessIsQuiescing()){best.clear();break;}
        const int rank=ml_audio_art::CoverRank(e->d_name);
        if(rank<0||!SdIsValidFileName(e->d_name))continue;
        if(best_rank<0||rank<best_rank||(rank==best_rank&&best.compare(e->d_name)>0)){best=e->d_name;best_rank=rank;}
    }
    closedir(d);
    return best.empty()?best:dir+"/"+best;
}
std::string Fold(std::string text){
    for(char& c:text)if(c>='A'&&c<='Z')c=char(c-'A'+'a');
    return text;
}
// Numeric runs sort by value without integer overflow (2 before 10).
bool NaturalLess(const std::string& a,const std::string& b){
    size_t i=0,j=0;
    while(i<a.size()&&j<b.size()){
        if(a[i]>='0'&&a[i]<='9'&&b[j]>='0'&&b[j]<='9'){
            size_t x=i,y=j;
            while(x<a.size()&&a[x]>='0'&&a[x]<='9')++x;
            while(y<b.size()&&b[y]>='0'&&b[y]<='9')++y;
            size_t u=i,v=j;
            while(u<x&&a[u]=='0')++u;
            while(v<y&&b[v]=='0')++v;
            if(x-u!=y-v)return x-u<y-v;
            int cmp=a.compare(u,x-u,b,v,y-v);
            if(cmp)return cmp<0;
            i=x;j=y;continue;
        }
        unsigned char x=a[i++],y=b[j++];
        if(x>='A'&&x<='Z')x+=32;
        if(y>='A'&&y<='Z')y+=32;
        if(x!=y)return x<y;
    }
    if(i==a.size()&&j!=b.size())return true;
    if(j==b.size()&&i!=a.size())return false;
    return a<b;
}
bool Walk(const std::string& dir,int depth,std::vector<std::string>& out){
    if(SdAccessIsQuiescing())return false;
    if(depth>8||out.size()>=kLimit)return true;
    auto* d=opendir(dir.c_str());
    if(!d)return errno==ENOENT&&depth==0;
    bool ok=true;
    while(out.size()<kLimit){
        if(SdAccessIsQuiescing()){ok=false;break;}
        errno=0;
        auto* e=readdir(d);
        if(!e){if(errno)ok=false;break;}
        if(e->d_name[0]=='.'||!SdIsValidFileName(e->d_name))continue;
        std::string path=dir+"/"+e->d_name;
        if(path.size()>sizeof(SD_MOUNT_POINT)+240+sizeof("/metalio/e-ink"))continue;
        struct stat st{};
        if(stat(path.c_str(),&st)!=0){ok=false;continue;}
        if(S_ISDIR(st.st_mode))ok=Walk(path,depth+1,out)&&ok;
        else if(S_ISREG(st.st_mode)&&MlAudioIsPath(path))out.push_back(std::move(path));
    }
    closedir(d);return ok;
}
}
std::string MlAudioPlaybackPath(const std::string& path){
    const auto root=AudioRoot(path);
    if(root.empty())return {};
    return root==kAudioRoot?path.substr(sizeof(SD_APP_ROOT)):path.substr(sizeof(SD_MOUNT_POINT)-1);
}
bool MlAudioIsPath(const std::string& path){
    const auto relative=MlAudioPlaybackPath(path);
    if(relative.empty()||relative.size()>240||!SdIsValidRelativePath(relative.c_str()+(relative[0]=='/'),240))return false;
    size_t pos=relative[0]=='/';
    while(pos<relative.size()){
        auto end=relative.find('/',pos);
        if(!SdIsValidFileName(relative.substr(pos,end-pos).c_str()))return false;
        if(end==std::string::npos)break;
        pos=end+1;
    }
    return path.size()>4&&Fold(path.substr(path.size()-4))==".mp3";
}
std::string MlAudioChapter(const std::string& path){
    auto name=Leaf(path);if(MlAudioIsPath(path))name.resize(name.size()-4);return name;
}
std::string MlAudioBookKey(const std::string& path){
    const auto root=AudioRoot(path);
    if(root.empty())return path;
    // The folder that holds the chapters is the book, so Author/Book works too; "CD 1", "Part 2" are parts of it.
    auto key=Parent(path);
    if(key.size()<=root.size())return path;
    while(ml_audio_art::IsPartFolder(Leaf(key))){
        auto above=Parent(key);
        if(above.size()<=root.size())break;
        key=std::move(above);
    }
    return key;
}
std::string MlAudioShelf(const std::string& path){
    const auto root=AudioRoot(path);
    const auto key=MlAudioBookKey(path);
    if(root.empty()||key==path)return {};
    auto above=Parent(key);
    if(above.size()>root.size()&&ml_audio_art::IsVolumeFolder(Leaf(key)))above=Parent(above);  // the title names the series
    return above.size()<=root.size()?std::string():Leaf(above);
}
std::string MlAudioTitle(const std::string& path){
    auto key=MlAudioBookKey(path);
    if(key==path)return MlAudioChapter(path);
    const auto above=Parent(key);
    if(ml_audio_art::IsVolumeFolder(Leaf(key))&&above.size()>AudioRoot(path).size())return Leaf(above)+" · "+Leaf(key);
    return Leaf(key);
}
std::string MlAudioSubtitle(const std::string& path){
    const auto chapter=MlAudioChapter(path);
    return Fold(chapter)==Fold(MlAudioTitle(path))?std::string(LangString_HOME_AUDIOBOOK):chapter;
}
namespace {
bool Passing(ImageDecodeError e){return e==ImageDecodeError::kNoMemory||e==ImageDecodeError::kFileIo||e==ImageDecodeError::kCancelled;}
// `retry`: nothing was found, but that may be different next time (little memory, card on its way out).
bool DecodeCover(const std::string& path,int w,int h,RasterImage& out,bool& retry){
    const auto file_cover=[&](const std::string& file){
        ImageDecodeError error{};
        if(DecodeImageFileToL8(file.c_str(),w,h,out,nullptr,nullptr,&error))return true;
        if(Passing(error))retry=true;
        return false;
    };
    const auto key=MlAudioBookKey(path);
    const auto stem=path.substr(0,path.size()-4);
    const auto folder=Parent(path);
    // 1. A picture in the book's folder (cover, folder, front, or any other name), then in the part's folder.
    if(key!=path){
        auto file=FolderCover(key);
        if(!file.empty()&&file_cover(file))return true;
        if(folder!=key&&!(file=FolderCover(folder)).empty()&&file_cover(file))return true;
    }
    // 2. A picture with the name of the track.
    for(const char* ext:{".jpg",".jpeg",".png"}){
        struct stat st{};
        if(stat((stem+ext).c_str(),&st)==0&&S_ISREG(st.st_mode)&&file_cover(stem+ext))return true;
    }
    // 3. The cover most audiobooks already carry inside the MP3, so that nothing has to be copied by hand.
    if(SdAccessIsQuiescing())return false;
    ml_audio_art::Picture picture;
    {
        struct Close{void operator()(FILE* f)const{std::fclose(f);}};
        std::unique_ptr<FILE,Close> file(std::fopen(path.c_str(),"rb"));
        if(!file){retry=true;return false;}
        if(!ml_audio_art::ReadPicture(file.get(),picture,SdAccessIsQuiescing)){
            if(picture.no_memory||std::ferror(file.get()))retry=true;
            return false;
        }
    }
    ImageDecodeError error{};
    if(DecodeImageToL8(picture.data(),picture.length(),w,h,out,nullptr,nullptr,&error))return true;
    if(Passing(error))retry=true;
    return false;
}
std::atomic<int> cover_round{0};
// Books known to have no cover, by hash. Apart from the picture cache, which Library shares and which keeps few entries.
constexpr size_t kNoCover=256;
std::mutex no_cover_mu;
std::vector<uint64_t> no_cover;
size_t no_cover_next=0;
uint64_t CoverKey(const std::string& path,size_t bytes,int64_t version){
    uint64_t h=14695981039346656037ull;
    const auto mix=[&h](const void* data,size_t n){for(auto* p=static_cast<const uint8_t*>(data);n--;++p)h=(h^*p)*1099511628211ull;};
    const unsigned mount=SdAccessMountGeneration();
    mix(path.data(),path.size());mix(&bytes,sizeof(bytes));mix(&version,sizeof(version));mix(&mount,sizeof(mount));
    return h;
}
bool KnownNoCover(uint64_t key){
    std::lock_guard<std::mutex> lock(no_cover_mu);
    return std::find(no_cover.begin(),no_cover.end(),key)!=no_cover.end();
}
void NoteNoCover(uint64_t key){
    std::lock_guard<std::mutex> lock(no_cover_mu);
    if(no_cover.size()<kNoCover){if(no_cover.capacity()<kNoCover)no_cover.reserve(kNoCover);no_cover.push_back(key);return;}
    no_cover[no_cover_next]=key;no_cover_next=(no_cover_next+1)%kNoCover;
}
}
void MlAudioForgetCovers(){cover_round.fetch_add(1);}
static int64_t CoverVersion(const struct stat& st){return static_cast<int64_t>(st.st_mtime)+cover_round.load();}
bool MlAudioCoverCurrent(const std::string& path,size_t bytes,int64_t version){
    struct stat st{};
    return !SdAccessIsQuiescing()&&stat(path.c_str(),&st)==0&&static_cast<size_t>(st.st_size)==bytes&&CoverVersion(st)==version;
}
bool MlAudioDecodeCover(const std::string& path,int w,int h,RasterImage& out){
    if(!MlAudioIsPath(path)||SdAccessIsQuiescing())return false;
    struct stat st{};
    if(stat(path.c_str(),&st)!=0)return false;
    // Kept in memory until the card is mounted again or the list is refreshed: a page seen before costs one stat for
    // each book, also when the book has no cover.
    const auto bytes=static_cast<size_t>(st.st_size);
    const auto version=CoverVersion(st);
    if(GetListThumbnail(path.c_str(),w,h,bytes,version,out)&&!out.empty())return true;
    const auto key=CoverKey(path,bytes,version);
    if(KnownNoCover(key))return false;
    bool retry=false;
    const bool found=DecodeCover(path,w,h,out,retry);
    if(SdAccessIsQuiescing())return found;
    if(found)CacheListThumbnail(path.c_str(),w,h,bytes,version,out);
    else if(!retry)NoteNoCover(key);
    return found;
}
std::vector<std::string> MlAudioScan(const std::string& folder,bool* ready){
    std::vector<std::string> out;
    if(ready)*ready=false;
    SdAccessTransaction transaction;
    if(!transaction||SdAccessIsQuiescing())return out;
    const auto mount=SdAccessMountGeneration();
    bool ok=true;
    if(folder.empty()){
        ok=Walk(kAudioRoot,0,out);
        ok=Walk(kCardAudioRoot,0,out)&&ok;
    }else if(folder==kAudioRoot||folder==kCardAudioRoot||
             (!AudioRoot(folder).empty()&&SdIsValidRelativePath(folder.c_str()+sizeof(SD_MOUNT_POINT),512))){
        ok=Walk(folder,0,out);
    }else return out;
    if(!ok||SdAccessIsQuiescing()||mount!=SdAccessMountGeneration())return {};
    std::sort(out.begin(),out.end(),NaturalLess);
    if(ready)*ready=true;
    return out;
}
std::vector<std::string> MlAudioLibrary(const std::vector<std::string>& tracks){
    std::vector<std::string> books;
    std::unordered_set<std::string> keys;
    // Tracks are already sorted; keep one representative for each book.
    for(const auto& track:tracks)if(keys.insert(MlAudioBookKey(track)).second)books.push_back(track);
    std::vector<std::string> history;
    MlActivityRecent(history);
    for(auto h=history.rbegin();h!=history.rend();++h){
        const auto& track=*h;
        if(!MlAudioIsPath(track)||std::find(tracks.begin(),tracks.end(),track)==tracks.end())continue;
        auto it=std::find_if(books.begin(),books.end(),[&](const auto& book){return MlAudioBookKey(book)==MlAudioBookKey(track);});
        // Last listened to comes first, with the chapter to continue.
        if(it!=books.end()){*it=track;std::rotate(books.begin(),it,it+1);}
    }
    return books;
}
std::vector<std::string> MlAudioChapters(const std::string& path){
    const auto key=MlAudioBookKey(path);
    if(key==path)return {path};
    auto chapters=MlAudioScan(key);
    // Another book in a folder of its own below this one is not a chapter.
    chapters.erase(std::remove_if(chapters.begin(),chapters.end(),[&](const auto& c){return MlAudioBookKey(c)!=key;}),chapters.end());
    return chapters;
}
void MlActivityNote(const std::string& path){
    if(!Valid(path))return;
    std::vector<std::string> books;
    if(MlAudioIsPath(path))BookHomeSnapshotLoadRecentAbsPaths(books);
    bool save=false;
    {
        std::lock_guard<std::mutex> lock(mu);LoadLocked();if(!loaded)return;
        // Book-only users retain the existing reader snapshot without extra writes.
        if(recent.empty()&&!MlAudioIsPath(path))return;
        if(recent.empty())recent=std::move(books);
        if(recent.empty()||recent.front()!=path){
            recent.erase(std::remove_if(recent.begin(),recent.end(),[&](const auto& old){
                return old==path||(MlAudioIsPath(old)&&MlAudioIsPath(path)&&MlAudioBookKey(old)==MlAudioBookKey(path));
            }),recent.end());
            recent.insert(recent.begin(),path);
            if(recent.size()>kRecent)recent.resize(kRecent);
            dirty=true;
        }
        save=dirty;
    }
    if(save)TaskExecutor::Schedule(Persist,TaskDomain::Storage);
}
void MlActivityRecent(std::vector<std::string>& books){
    std::lock_guard<std::mutex> lock(mu);LoadLocked();
    if(recent.empty())return;
    std::vector<std::string> mixed;
    for(const auto& p:recent)
        if(MlAudioIsPath(p)||std::find(books.begin(),books.end(),p)!=books.end())mixed.push_back(p);
    for(const auto& p:books)
        if(std::find(mixed.begin(),mixed.end(),p)==mixed.end())mixed.push_back(p);
    if(mixed.size()>kRecent)mixed.resize(kRecent);
    books=std::move(mixed);
}
void MlAudioSaveProgress(const std::string& path,uint64_t position,uint64_t duration){
    if(!MlAudioIsPath(path)||!duration)return;
    {
        std::lock_guard<std::mutex> lock(mu);LoadLocked();if(!loaded)return;
        const int value=duration?int(std::min(position,duration)*1000/duration):-1;
        const int32_t dur=static_cast<int32_t>(std::min<uint64_t>(duration,INT32_MAX));
        const int32_t pos=static_cast<int32_t>(std::min<uint64_t>(position,dur));
        if(progress_path==path&&progress==value&&progress_pos==pos&&progress_duration==dur&&!dirty)return;
        progress_path=path;progress=value;progress_pos=pos;progress_duration=dur;dirty=true;
    }
    TaskExecutor::Schedule(Persist,TaskDomain::Storage);
}
int MlAudioProgress(const std::string& path){
    std::lock_guard<std::mutex> lock(mu);LoadLocked();
    return progress_path==path?progress:-1;
}

bool MlAudioResume(const std::string& path,uint64_t& position,uint64_t& duration){
    std::lock_guard<std::mutex> lock(mu);LoadLocked();
    if(progress_path!=path||progress_duration<=0)return false;
    duration=progress_duration;
    position=progress_pos>=progress_duration-1000?0:progress_pos;
    return true;
}
