#include "monoleaf_audio.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>
#include <mutex>
#include "boards/common/storage/sd_access.h"
#include "business/reader/book_home_snapshot.h"
#include "infra/image/image_decode.h"
#include "infra/storage/sd_paths.h"
#include "infra/storage/settings.h"
#include "sysmgmt/tasks/task_executor.h"

namespace {
constexpr char kAudioRoot[]=SD_APP_ROOT "/audiobooks";
constexpr char kPrefix[]=SD_APP_ROOT "/";
constexpr size_t kLimit=512;
constexpr size_t kRecent=4;
std::mutex mu;
bool loaded=false, dirty=false;
std::vector<std::string> recent;
std::string progress_path;
int progress=-1;

bool Valid(const std::string& p) {
    if(p.compare(0,sizeof(kPrefix)-1,kPrefix)!=0)return false;
    const auto* rel=p.c_str()+sizeof(kPrefix)-1;
    if(!SdIsValidRelativePath(rel,240))return false;
    return p.compare(0,sizeof(SD_PATH_BOOKS),SD_PATH_BOOKS "/")==0 || MlAudioIsPath(p);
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
    if(prefs.ReadFailed())return;
    recent=std::move(next);
    progress_path=MlAudioIsPath(pp)?std::move(pp):std::string();
    progress=std::clamp(value,-1,1000);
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
    if(prefs.Commit()&&ok)dirty=false;
}
void Walk(const std::string& dir,int depth,std::vector<std::string>& out){
    if(depth>5||out.size()>=kLimit||SdAccessIsQuiescing())return;
    auto* d=opendir(dir.c_str());if(!d)return;
    while(auto* e=readdir(d)){
        if(out.size()>=kLimit||SdAccessIsQuiescing())break;
        if(e->d_name[0]=='.'||!SdIsValidFileName(e->d_name))continue;
        std::string path=dir+"/"+e->d_name;
        if(path.size()>sizeof(kPrefix)-1+240)continue;
        struct stat st{};if(stat(path.c_str(),&st)!=0)continue;
        if(S_ISDIR(st.st_mode))Walk(path,depth+1,out);
        else if(S_ISREG(st.st_mode)&&MlAudioIsPath(path))out.push_back(std::move(path));
    }
    closedir(d);
}
}
bool MlAudioIsPath(const std::string& path){
    if(path.compare(0,sizeof(kAudioRoot)-1,kAudioRoot)!=0||path.size()<=sizeof(kAudioRoot)||
       path[sizeof(kAudioRoot)-1]!='/'||!SdIsValidRelativePath(path.c_str()+sizeof(kPrefix)-1,240))return false;
    const auto n=path.size();
    return n>=4&&path[n-4]=='.'&&std::tolower(static_cast<unsigned char>(path[n-3]))=='m'&&
        std::tolower(static_cast<unsigned char>(path[n-2]))=='p'&&path[n-1]=='3';
}
std::string MlAudioChapter(const std::string& path){
    auto name=Leaf(path);if(MlAudioIsPath(path))name.resize(name.size()-4);return name;
}
std::string MlAudioTitle(const std::string& path){
    auto folder=Parent(path);return folder==kAudioRoot?MlAudioChapter(path):Leaf(folder);
}
bool MlAudioDecodeCover(const std::string& path,int w,int h,RasterImage& out){
    if(!MlAudioIsPath(path))return false;
    const auto folder=Parent(path);
    const auto stem=folder==kAudioRoot?path.substr(0,path.size()-4):folder+"/cover";
    return DecodeImageFileToL8((stem+".jpg").c_str(),w,h,out)||
           DecodeImageFileToL8((stem+".png").c_str(),w,h,out);
}
std::vector<std::string> MlAudioScan(const std::string& folder){
    std::vector<std::string> out;
    SdAccessTransaction transaction;
    if(!transaction||SdAccessIsQuiescing())return out;
    const auto root=folder.empty()?std::string(kAudioRoot):folder;
    if(root==kAudioRoot||(root.compare(0,sizeof(kAudioRoot),std::string(kAudioRoot)+"/")==0&&
       SdIsValidRelativePath(root.c_str()+sizeof(kPrefix)-1,240)))Walk(root,0,out);
    std::sort(out.begin(),out.end());return out;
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
            recent.erase(std::remove(recent.begin(),recent.end(),path),recent.end());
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
    if(!MlAudioIsPath(path))return;
    {
        std::lock_guard<std::mutex> lock(mu);LoadLocked();if(!loaded)return;
        const int value=duration?int(std::min(position,duration)*1000/duration):-1;
        if(progress_path==path&&progress==value&&!dirty)return;
        progress_path=path;progress=value;dirty=true;
    }
    TaskExecutor::Schedule(Persist,TaskDomain::Storage);
}
int MlAudioProgress(const std::string& path){
    std::lock_guard<std::mutex> lock(mu);LoadLocked();
    return progress_path==path?progress:-1;
}
