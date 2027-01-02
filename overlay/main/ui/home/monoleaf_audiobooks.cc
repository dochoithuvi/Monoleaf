#include "monoleaf_audiobooks.h"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <memory>
#include <iterator>
#include <new>
#include <string>
#include <unordered_map>
#include <vector>
#include <esp_timer.h>
#include "assets/lang_config.h"
#include "boards/common/storage/sd_access.h"
#include "business/app_store/app_audio_player.h"
#include "business/reader/monoleaf_audio.h"
#include "business/reader/list_thumbnail_cache.h"
#include "infra/image/raster_image.h"
#include "infra/storage/sd_paths.h"
#include "sysmgmt/tasks/task_executor.h"
#include "ui/common/drawing/rendering/epd_content_policy.h"
#include "ui/common/drawing/ui_theme.h"
#include "ui/common/runtime/haptic_feedback.h"
#include "ui/common/runtime/input/vk_key_handler.h"
#include "ui/common/runtime/lvgl/ui_dispatch.h"
#include "ui/common/runtime/screen_common_nav.h"
#include "ui/common/widgets/screen_common.h"
#include "ui/home/home_minimal.h"
#include "ui/home/monoleaf_library.h"
#include "ui/home/monoleaf_one_book.h"
#include "ui/home/monoleaf_ui.h"

namespace {
constexpr int kListRows=5;
constexpr int kMaxRows=std::max(kListRows,one_book::kAudioRows);
struct List {
    lv_obj_t *screen=nullptr,*rows[kMaxRows]{},*label[kMaxRows]{},*meta[kMaxRows]{},*art[kMaxRows]{},*image[kMaxRows]{},*status=nullptr,
        *page_label=nullptr,*arrows[2]{};  // One book only
    lv_timer_t* retry=nullptr;
    unsigned mount=0;
    bool scanning=false,ready=false;
    int retries=0;
    std::vector<std::string> paths;
    std::vector<int> tracks;  // MP3 files of each book
    int page=0;
    bool one=false;           // "One book" style
    int per=kListRows,art_w=0,art_h=0;
} list;
struct Player {
    lv_obj_t *screen=nullptr,*cover=nullptr,*placeholder=nullptr,*title=nullptr,*chapter=nullptr,*status=nullptr,
        *progress=nullptr,*play=nullptr,*volume=nullptr,*timer_text=nullptr,*speed_text=nullptr,
        *elapsed=nullptr,*total=nullptr,*prev=nullptr,*next=nullptr,*rewind=nullptr,*forward=nullptr;
    int cover_w=0,cover_h=0;
    lv_timer_t* tick=nullptr;
    std::string path;
    std::vector<std::string> chapters;
    std::shared_ptr<AppAudioPlayer> audio;
    unsigned mount=0;
    bool paused=false, have_status=false, scrubbing=false, seek_waiting=false;
    uint64_t seek_preview=0;
    uint32_t drawn_state=UINT32_MAX;
    unsigned speed=100;
    int64_t stop_at=0, last_draw=0, last_save=0;
    uint64_t pos=0,duration=0;
    uint32_t volume_value=50;
    int timer_minutes=0;
} player;
std::shared_ptr<AppAudioPlayer> retiring;
std::atomic<unsigned> list_gen{0}, cover_gen{0}, player_gen{0};
std::string pending,last_path;
unsigned last_speed=100;
void Back(lv_event_t*){lv_async_call([](void*){ScreenNavigateBack();},nullptr);}
lv_obj_t* Screen(){
    auto* scr=lv_obj_create(nullptr);lv_obj_clear_flag(scr,LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(scr,UiColorBackground(),0);lv_obj_set_style_bg_opa(scr,LV_OPA_COVER,0);
    ScreenSetIsHome(false);return scr;
}
lv_obj_t* Column(lv_obj_t* scr){
    auto status=ScreenCreateStatusBar(scr);
    auto* root=MlBox(scr,false);lv_obj_set_pos(root,0,status.height);
    lv_obj_set_size(root,LV_HOR_RES,LV_VER_RES-status.height);
    lv_obj_set_flex_flow(root,LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(root,MlD(16),0);lv_obj_set_style_pad_row(root,MlD(8),0);
    return root;
}
void Center(lv_obj_t* label){lv_obj_set_style_text_align(label,LV_TEXT_ALIGN_CENTER,0);}
void RefreshList();
struct CoverLoad{unsigned generation,mount;int row;RasterImage cover;};
bool PlaceCover(int i,RasterImage&& cover){
    auto* image=new(std::nothrow) RasterImage(std::move(cover));if(!image)return false;
    if(list.image[i])lv_obj_delete(list.image[i]);
    auto* obj=lv_image_create(list.art[i]);list.image[i]=obj;
    lv_image_set_src(obj,&image->dsc);lv_obj_align(obj,LV_ALIGN_RIGHT_MID,0,0);
    lv_obj_clear_flag(obj,LV_OBJ_FLAG_CLICKABLE);EpdSetContentRole(obj,EpdContentRole::Cover);
    lv_obj_add_event_cb(obj,[](lv_event_t* e){delete static_cast<RasterImage*>(lv_event_get_user_data(e));},LV_EVENT_DELETE,image);
    return true;
}
// Covers still in memory are part of the first picture of a page; the others come from the card after it.
struct WantedCover{std::string path;bool shown=false;size_t bytes=0;int64_t version=0;};
void LoadCovers(){
    const auto generation=cover_gen.fetch_add(1)+1;
    const auto mount=list.mount;
    const int w=list.art_w,h=list.art_h;
    std::vector<WantedCover> visible;
    for(int i=0;i<list.per;++i){
        if(list.image[i]){lv_obj_delete(list.image[i]);list.image[i]=nullptr;}
        const size_t index=list.page*list.per+i;
        if(index>=list.paths.size())continue;
        WantedCover wanted{list.paths[index]};
        RasterImage kept;
        wanted.shown=GetListThumbnailNow(wanted.path.c_str(),w,h,kept,ThumbnailFit::Contain,wanted.bytes,wanted.version)&&
                     PlaceCover(i,std::move(kept));
        visible.push_back(std::move(wanted));
    }
    if(visible.empty())return;
    TaskExecutor::Schedule([generation,mount,visible=std::move(visible),w,h]{
        for(size_t i=0;i<visible.size();++i){
            if(cover_gen.load()!=generation||mount!=SdAccessMountGeneration()||SdAccessIsQuiescing())return;
            auto r=std::unique_ptr<CoverLoad>(new(std::nothrow) CoverLoad);
            if(!r)return;
            r->generation=generation;r->mount=mount;r->row=int(i);
            {
                SdAccessTransaction transaction;
                const auto& wanted=visible[i];
                if(!transaction||(wanted.shown&&MlAudioCoverCurrent(wanted.path,wanted.bytes,wanted.version))||
                   !MlAudioDecodeCover(wanted.path,w,h,r->cover))continue;
            }
            auto* raw=r.release();
            if(!ScreenLvAsync([](void* data){
                std::unique_ptr<CoverLoad> result(static_cast<CoverLoad*>(data));
                if(!list.screen||result->generation!=cover_gen.load()||result->mount!=SdAccessMountGeneration())return;
                PlaceCover(result->row,std::move(result->cover));
            },raw))delete raw;
        }
    },TaskDomain::Storage);
}
// "Nam Cao · 12 chapters · 34%": only what is known.
std::string RowMeta(size_t index){
    const auto& path=list.paths[index];
    auto text=MlAudioShelf(path);
    const auto add=[&](const std::string& part){if(!text.empty())text+=" · ";text+=part;};
    const int tracks=index<list.tracks.size()?list.tracks[index]:1;
    if(tracks>1){
        char count[64];std::snprintf(count,sizeof(count),LangString_LISTEN_CHAPTERS_FMT,tracks);
        add(count);
    }
    const int progress=MlAudioProgress(path);
    if(progress>=0)add((tracks>1?MlAudioChapter(path)+" ":std::string())+std::to_string(progress/10)+"%");
    return text;
}
void ShowList(){
    if(!list.screen)return;
    const int pages=std::max(1,int((list.paths.size()+list.per-1)/list.per));
    list.page=std::clamp(list.page,0,pages-1);
    for(int i=0;i<list.per;++i){
        const size_t index=list.page*list.per+i;
        lv_obj_set_flag(list.rows[i],LV_OBJ_FLAG_HIDDEN,index>=list.paths.size());
        if(index>=list.paths.size())continue;
        lv_label_set_text(list.label[i],MlAudioTitle(list.paths[index]).c_str());
        const auto meta=RowMeta(index);
        lv_label_set_text(list.meta[i],meta.c_str());
        // A book without anything more to say is just its name, in the middle of the row.
        lv_obj_set_flag(list.meta[i],LV_OBJ_FLAG_HIDDEN,meta.empty());
    }
    char number[40];std::snprintf(number,sizeof(number),"%d / %d",list.page+1,pages);
    const char* problem=list.scanning?LangString_LISTEN_SEARCHING:!list.ready?LangString_LISTEN_NO_CARD:
        list.paths.empty()?LangString_LISTEN_EMPTY:nullptr;
    if(list.one){
        lv_label_set_text(list.status,problem?problem:"");
        lv_label_set_text(list.page_label,!problem&&pages>1?number:"");
        lv_obj_set_flag(list.arrows[0],LV_OBJ_FLAG_HIDDEN,problem||list.page==0);
        lv_obj_set_flag(list.arrows[1],LV_OBJ_FLAG_HIDDEN,problem||list.page+1>=pages);
    }else lv_label_set_text(list.status,problem?problem:number);
    LoadCovers();
}
void TurnList(int delta){
    const int pages=std::max(1,int((list.paths.size()+list.per-1)/list.per));
    const int next=std::clamp(list.page+delta,0,pages-1);
    if(!list.screen||next==list.page)return;
    list.page=next;ShowList();
}
void OpenBooks(lv_event_t*){lv_async_call([](void*){ScreenNavigateReplace(MonoleafLibrary_Create);},nullptr);}
void Rescan(lv_event_t*){MlAudioForgetCovers();list.retries=0;list.scanning=false;RefreshList();}
lv_obj_t* PendingPlayer(){
    auto path=std::move(pending);pending.clear();
    if(path.empty())path=last_path;
    return MonoleafAudioPlayer_CreateForPath(path);
}
void OpenRow(lv_event_t* e){
    const size_t index=list.page*list.per+reinterpret_cast<intptr_t>(lv_event_get_user_data(e));
    if(!list.ready||list.mount!=SdAccessMountGeneration()||index>=list.paths.size())return;
    pending=list.paths[index];
    lv_async_call([](void*){ScreenNavigateTo(PendingPlayer);},nullptr);
}
void UpdateText(lv_obj_t* label,const char* s){
    if(label&&std::strcmp(lv_label_get_text(label),s)!=0)lv_label_set_text(label,s);
}
void ButtonText(lv_obj_t* btn,const char* s){if(btn)UpdateText(lv_obj_get_child(btn,0),s);}
void Enabled(lv_obj_t* obj,bool enabled){
    if(!obj||lv_obj_has_state(obj,LV_STATE_DISABLED)==!enabled)return;
    if(enabled)lv_obj_remove_state(obj,LV_STATE_DISABLED);
    else lv_obj_add_state(obj,LV_STATE_DISABLED);
}
void FormatTime(uint64_t ms,char* b,size_t n){
    auto seconds=ms/1000;
    if(seconds>=3600)std::snprintf(b,n,"%llu:%02llu:%02llu",(unsigned long long)(seconds/3600),
        (unsigned long long)(seconds/60%60),(unsigned long long)(seconds%60));
    else std::snprintf(b,n,"%llu:%02llu",(unsigned long long)(seconds/60),(unsigned long long)(seconds%60));
}
void Timeline(uint64_t position,bool move_thumb=true){
    char a[24],b[24];FormatTime(position,a,sizeof(a));
    if(player.duration)FormatTime(player.duration,b,sizeof(b));else std::strcpy(b,"--:--");
    UpdateText(player.elapsed,a);UpdateText(player.total,b);
    if(move_thumb&&player.progress){
        const int value=player.duration?int(std::min(position,player.duration)*1000/player.duration):0;
        if(lv_slider_get_value(player.progress)!=value)lv_slider_set_value(player.progress,value,LV_ANIM_OFF);
    }
    Enabled(player.progress,player.duration>0);
    Enabled(player.rewind,player.duration>0);Enabled(player.forward,player.duration>0);
}
bool ReadProgress(){
    if(!player.audio||AppAudioIsSeeking(player.audio))return false;
    xz_app_audio_status_t st{};st.struct_size=sizeof(st);
    if(AppAudioGetStatus(player.audio,&st)!=XZ_APP_OK||!st.duration_ms)return false;
    if(st.state==XZ_APP_AUDIO_PLAYING||st.state==XZ_APP_AUDIO_PAUSED||st.state==XZ_APP_AUDIO_ENDED){
        player.pos=st.position_ms;player.duration=st.duration_ms;player.have_status=true;
        return true;
    }
    return false;
}
void SaveProgress(){
    ReadProgress();
    if(player.have_status&&player.duration)MlAudioSaveProgress(player.path,player.pos,player.duration);
}
void Stop(){
    SaveProgress();
    if(player.audio){AppAudioStop(player.audio);retiring=std::move(player.audio);}
    player.paused=false;player.have_status=false;player.stop_at=0;player.seek_waiting=false;
}
void SpeedLabel(){
    char label[64];std::snprintf(label,sizeof(label),LangString_LISTEN_SPEED_FMT,player.speed/100,player.speed%100);
    ButtonText(player.speed_text,label);
}
void VolumeLabel(){
    char line[64];std::snprintf(line,sizeof(line),LangString_LISTEN_VOLUME_FMT,unsigned(player.volume_value));UpdateText(player.volume,line);
}
void Tick(lv_timer_t*){
    if(!player.screen||player.screen!=lv_screen_active())return;
    const auto now=esp_timer_get_time();
    // Standby/USB handover may temporarily quiesce or remount the same SD.
    // Do not destroy the paused session and its position solely for a new mount
    // generation. The audio worker validates the actual file on reopen.
    if(SdAccessIsQuiescing())return;
    if(player.stop_at&&now>=player.stop_at){
        Stop();player.timer_minutes=0;ButtonText(player.timer_text,LangString_LISTEN_TIMER_OFF);
        UpdateText(player.status,LangString_LISTEN_TIMER_ENDED);ButtonText(player.play,LangString_LISTEN_PLAY);return;
    }
    if(!player.audio)return;
    xz_app_audio_status_t st{};st.struct_size=sizeof(st);
    if(AppAudioGetStatus(player.audio,&st)!=XZ_APP_OK)return;
    const bool seeking=AppAudioIsSeeking(player.audio);
    const bool terminal=st.state==XZ_APP_AUDIO_ENDED||st.state==XZ_APP_AUDIO_ERROR;
    const bool seek_done=player.seek_waiting&&!seeking;
    if(st.duration_ms&&!seeking){
        player.duration=st.duration_ms;
        if(st.state==XZ_APP_AUDIO_PLAYING||st.state==XZ_APP_AUDIO_PAUSED||st.state==XZ_APP_AUDIO_ENDED||
            (seek_done&&st.state==XZ_APP_AUDIO_LOADING)){
            player.pos=st.position_ms;player.have_status=true;
        }
    }
    if(seek_done)player.seek_waiting=false;
    if(!player.scrubbing&&!seeking&&!terminal&&player.have_status&&now-player.last_save>=60000000){
        SaveProgress();player.last_save=now;
    }
    player.volume_value=st.volume;
    if(!terminal&&!seek_done&&st.state==player.drawn_state&&now-player.last_draw<3000000)return;
    player.last_draw=now;player.drawn_state=st.state;
    if(!player.scrubbing&&!seeking)Timeline(player.pos);
    const char* msg=terminal?(st.state==XZ_APP_AUDIO_ERROR?LangString_LISTEN_ERROR:LangString_LISTEN_CHAPTER_DONE):
        seeking?LangString_LISTEN_SEEKING:st.state==XZ_APP_AUDIO_LOADING?LangString_LISTEN_LOADING:player.paused?LangString_LISTEN_PAUSED:LangString_LISTEN_PLAYING;
    UpdateText(player.status,msg);VolumeLabel();
    ButtonText(player.play,terminal?LangString_LISTEN_PLAY:player.paused?LangString_LISTEN_PLAY:LangString_LISTEN_PAUSE);
    if(terminal&&!AppAudioBusy(player.audio)){
        SaveProgress();player.audio.reset();player.have_status=false;player.stop_at=0;player.paused=false;
        player.seek_waiting=false;
    }
}
void Play(lv_event_t*){
    if(player.audio&&AppAudioBusy(player.audio)){
        xz_app_audio_status_t state{};state.struct_size=sizeof(state);
        if(AppAudioGetStatus(player.audio,&state)==XZ_APP_OK &&
           (state.state==XZ_APP_AUDIO_ERROR||state.state==XZ_APP_AUDIO_ENDED||state.state==XZ_APP_AUDIO_STOPPED)){
            UpdateText(player.status,LangString_LISTEN_RELEASING);return;
        }
        const bool pause=!player.paused;
        if(!pause&&(SdAccessIsQuiescing()||SdAccessStatus())){
            UpdateText(player.status,LangString_LISTEN_NO_CARD_PLAY);return;
        }
        if(AppAudioPause(player.audio,pause)==XZ_APP_OK){
            player.paused=pause;
            if(pause){SaveProgress();UpdateText(player.status,LangString_LISTEN_PAUSED);}
            else {player.mount=SdAccessMountGeneration();UpdateText(player.status,LangString_LISTEN_RESUMING);}
            ButtonText(player.play,pause?LangString_LISTEN_PLAY:LangString_LISTEN_PAUSE);
        }
        return;
    }
    if(!MlAudioIsPath(player.path)||SdAccessIsQuiescing()||SdAccessStatus()){
        UpdateText(player.status,LangString_LISTEN_NO_CARD_PLAY);return;
    }
    player.mount=SdAccessMountGeneration();
    if(AppAudioBusy(retiring)){UpdateText(player.status,LangString_LISTEN_RELEASING);return;}
    retiring.reset();
    try {
        player.audio=AppAudioCreate(AppStoreItem{});
        if(!player.audio){UpdateText(player.status,LangString_LISTEN_NO_MEMORY);return;}
        AppAudioSetForeground(player.audio,true);
        const auto relative=MlAudioPlaybackPath(player.path);
        const auto start=player.duration&&player.pos>=player.duration?0:player.pos;
        if(AppAudioConfigureAudiobook(player.audio,player.speed,static_cast<uint32_t>(std::min<uint64_t>(start,UINT32_MAX-1)))!=XZ_APP_OK){
            player.audio.reset();UpdateText(player.status,LangString_LISTEN_UNAVAILABLE);return;
        }
        xz_app_audio_config_t cfg{};cfg.struct_size=sizeof(cfg);cfg.source=XZ_APP_AUDIO_SD;
        cfg.format=XZ_APP_AUDIO_MP3;cfg.path=relative.c_str();
        if(AppAudioPlay(player.audio,&cfg)!=XZ_APP_OK){player.audio.reset();UpdateText(player.status,LangString_LISTEN_UNAVAILABLE);return;}
        player.paused=false;player.seek_waiting=start>0;player.pos=start;
        if(player.timer_minutes)player.stop_at=esp_timer_get_time()+int64_t(player.timer_minutes)*60000000;
        player.last_draw=0;player.last_save=esp_timer_get_time();player.drawn_state=UINT32_MAX;
        ButtonText(player.play,LangString_LISTEN_PAUSE);UpdateText(player.status,start?LangString_LISTEN_RESUMING:LangString_LISTEN_OPENING);
    }catch(const std::bad_alloc&){Stop();UpdateText(player.status,LangString_LISTEN_NO_MEMORY);}
}
void SeekTo(uint64_t target){
    if(!player.duration)return;
    target=std::min(target,player.duration>100?player.duration-100:0);
    if(player.audio&&AppAudioBusy(player.audio)){
        if(AppAudioSeek(player.audio,static_cast<uint32_t>(std::min<uint64_t>(target,UINT32_MAX-1)))!=XZ_APP_OK)return;
        player.seek_waiting=true;player.seek_preview=target;
        UpdateText(player.status,LangString_LISTEN_SEEKING);Timeline(target);
    }else{
        player.pos=target;player.have_status=true;Timeline(target);
        UpdateText(player.status,LangString_LISTEN_READY);
    }
}
void Scrub(lv_event_t* e){
    if(!player.duration)return;
    const auto code=lv_event_get_code(e);
    const auto value=lv_slider_get_value(player.progress);
    if(code==LV_EVENT_PRESSED){player.scrubbing=true;return;}
    if(code==LV_EVENT_VALUE_CHANGED&&player.scrubbing){
        Timeline(player.duration*value/1000,false);return;
    }
    if(code==LV_EVENT_RELEASED&&player.scrubbing){
        player.scrubbing=false;SeekTo(player.duration*value/1000);
    }else if(code==LV_EVENT_PRESS_LOST){
        player.scrubbing=false;Timeline(player.seek_waiting?player.seek_preview:player.pos);
    }
}
void Skip(lv_event_t* e){
    if(!player.duration)return;
    const auto delta=static_cast<int64_t>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)))*1000;
    if(!player.seek_waiting)ReadProgress();
    const auto base=player.seek_waiting?player.seek_preview:player.pos;
    SeekTo(static_cast<uint64_t>(std::clamp<int64_t>(int64_t(base)+delta,0,int64_t(player.duration))));
}
void Speed(lv_event_t*){
    static constexpr unsigned choices[]={75,100,125,150,175,200};
    auto it=std::find(std::begin(choices),std::end(choices),player.speed);
    const unsigned next=(it==std::end(choices)||it+1==std::end(choices))?choices[0]:*(it+1);
    if(player.audio&&AppAudioBusy(player.audio)&&AppAudioSetSpeed(player.audio,next)!=XZ_APP_OK)return;
    player.speed=last_speed=next;SpeedLabel();
}
void Chapter(lv_event_t* e){
    const int delta=static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    auto it=std::find(player.chapters.begin(),player.chapters.end(),player.path);
    if(it==player.chapters.end())return;
    const int index=int(it-player.chapters.begin())+delta;
    if(index<0||index>=int(player.chapters.size()))return;
    pending=player.chapters[index];Stop();
    lv_async_call([](void*){ScreenNavigateReplace(PendingPlayer);},nullptr);
}
void Volume(lv_event_t* e){
    const int delta=static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    const auto vol=std::clamp(AppAudioGetVolume()+delta,0,100);
    if(AppAudioSetVolume(vol)==XZ_APP_OK){player.volume_value=vol;VolumeLabel();}
}
void Timer(lv_event_t*){
    player.timer_minutes=player.timer_minutes==0?15:player.timer_minutes==15?30:player.timer_minutes==30?60:0;
    player.stop_at=player.timer_minutes&&player.audio?esp_timer_get_time()+int64_t(player.timer_minutes)*60000000:0;
    char b[64];std::snprintf(b,sizeof(b),LangString_LISTEN_TIMER_FMT,player.timer_minutes);
    ButtonText(player.timer_text,player.timer_minutes?b:LangString_LISTEN_TIMER_OFF);
}
struct ListLoad{unsigned generation,mount;bool ready=false;std::vector<std::string> paths;std::vector<int> tracks;};
void RefreshList(){
    if(!list.screen||list.scanning)return;
    const auto generation=list_gen.fetch_add(1)+1;
    list.scanning=true;list.ready=false;list.paths.clear();list.tracks.clear();list.page=0;ShowList();
    if(!TaskExecutor::Schedule([generation]{
        auto result=std::unique_ptr<ListLoad>(new(std::nothrow) ListLoad);
        if(!result)return;
        result->generation=generation;result->mount=SdAccessMountGeneration();
        const auto tracks=MlAudioScan({},&result->ready);
        if(result->ready){
            result->paths=MlAudioLibrary(tracks);
            std::unordered_map<std::string,int> count;
            for(const auto& track:tracks)++count[MlAudioBookKey(track)];
            for(const auto& book:result->paths)result->tracks.push_back(count[MlAudioBookKey(book)]);
        }
        if(generation!=list_gen.load())return;
        auto* raw=result.release();
        if(!ScreenLvAsync([](void* p){
            std::unique_ptr<ListLoad> r(static_cast<ListLoad*>(p));
            if(list.screen&&r->generation==list_gen.load()){
                list.scanning=false;
                list.ready=r->ready&&r->mount==SdAccessMountGeneration();
                list.mount=r->mount;
                if(list.ready){list.paths=std::move(r->paths);list.tracks=std::move(r->tracks);list.retries=0;}
                ShowList();
            }
        },raw))delete raw;
    },TaskDomain::Storage)){
        list.scanning=false;ShowList();
    }
}
struct PlayerLoad{unsigned generation,mount;std::vector<std::string> chapters;RasterImage cover;};
void ApplyPlayer(void* data){
    std::unique_ptr<PlayerLoad> result(static_cast<PlayerLoad*>(data));
    if(!player.screen||result->generation!=player_gen.load()||result->mount!=SdAccessMountGeneration())return;
    player.chapters=std::move(result->chapters);
    auto it=std::find(player.chapters.begin(),player.chapters.end(),player.path);
    if(it!=player.chapters.end()){
        const size_t n=it-player.chapters.begin();
        Enabled(player.prev,n>0);Enabled(player.next,n+1<player.chapters.size());
        if(player.chapters.size()>1){
            char b[80];std::snprintf(b,sizeof(b),LangString_LISTEN_CHAPTER_FMT,(unsigned)(n+1),(unsigned)player.chapters.size());
            const auto sub=MlAudioSubtitle(player.path);
            UpdateText(player.chapter,(sub==LangString_HOME_AUDIOBOOK?std::string(b):std::string(b)+" · "+sub).c_str());
        }
    }
    if(result->cover.empty())return;
    auto* image=new(std::nothrow) RasterImage(std::move(result->cover));if(!image)return;
    const int scale=std::max(1,std::min({1024,player.cover_w*256/int(image->width),player.cover_h*256/int(image->height)}));
    const int fit_w=std::max(1,int(image->width)*scale/256),fit_h=std::max(1,int(image->height)*scale/256);
    lv_obj_set_size(player.cover,fit_w+4,fit_h+4);
    lv_obj_center(player.cover);
    auto* obj=lv_image_create(player.cover);lv_image_set_src(obj,&image->dsc);lv_image_set_scale(obj,scale);lv_obj_center(obj);
    lv_obj_clear_flag(obj,LV_OBJ_FLAG_CLICKABLE);EpdSetContentRole(obj,EpdContentRole::Cover);
    lv_obj_add_event_cb(obj,[](lv_event_t* e){delete static_cast<RasterImage*>(lv_event_get_user_data(e));},LV_EVENT_DELETE,image);
    lv_obj_add_flag(player.placeholder,LV_OBJ_FLAG_HIDDEN);
}
// A row: name, one line of detail, and the cover at the right once there is one. No cover leaves only the name,
// and nothing moves when a cover arrives.
void MakeRow(lv_obj_t* parent,int i,int w,int h,int art_w){
    auto* row=MlBox(parent,false);list.rows[i]=row;lv_obj_set_size(row,w,h);
    lv_obj_set_style_border_width(row,1,0);lv_obj_set_style_border_color(row,UiColorForeground(),0);
    lv_obj_set_style_border_side(row,LV_BORDER_SIDE_BOTTOM,0);
    const int text_w=w-art_w-MlD(12);
    auto* text=MlColumn(row,3);lv_obj_set_width(text,text_w);lv_obj_align(text,LV_ALIGN_LEFT_MID,0,0);
    list.label[i]=MlLabel(text,"",MlText::Title,text_w,LV_LABEL_LONG_DOT);
    lv_obj_set_height(list.label[i],lv_font_get_line_height(MlFont(MlText::Title)));
    list.meta[i]=MlLabel(text,"",MlText::Meta,text_w,LV_LABEL_LONG_DOT);
    lv_obj_set_height(list.meta[i],lv_font_get_line_height(MlFont(MlText::Meta)));
    auto* art=MlBox(row,false);list.art[i]=art;lv_obj_set_size(art,art_w,h-6);lv_obj_align(art,LV_ALIGN_RIGHT_MID,0,0);
    lv_obj_set_style_bg_opa(art,LV_OPA_TRANSP,0);
    lv_obj_add_flag(row,LV_OBJ_FLAG_CLICKABLE);HapticAttachClick(row);
    lv_obj_add_event_cb(row,OpenRow,LV_EVENT_CLICKED,reinterpret_cast<void*>(intptr_t(i)));
    lv_obj_add_flag(row,LV_OBJ_FLAG_HIDDEN);
}
void BuildClassicList(lv_obj_t* scr){
    auto* root=Column(scr);
    auto* header=MlRow(root,8);MlPillButton(header,"‹",false,32,Back);MlLabel(header,LangString_NAV_LIBRARY,MlText::Page);
    auto* mode=MlRow(root,6);MlPillButton(mode,LangString_LIBRARY_BOOKS,false,30,OpenBooks);
    MlPillButton(mode,LangString_LIBRARY_AUDIOBOOKS,true,30,nullptr);
    auto* toolbar=MlRow(root,8);
    MlLabel(toolbar,LangString_LISTEN_OFFLINE,MlText::Caps);
    MlPillButton(toolbar,LangString_LISTEN_REFRESH,false,28,Rescan);
    const auto w=LV_HOR_RES-2*MlD(16);
    list.per=kListRows;list.art_w=MlD(42);list.art_h=MlD(58);
    for(int i=0;i<list.per;++i)MakeRow(root,i,w,MlD(66),list.art_w);
    list.status=MlLabel(root,"",MlText::Meta,w,LV_LABEL_LONG_WRAP);
    auto* pager=MlRow(root,12);
    MlPillButton(pager,"‹",false,44,[](lv_event_t*){TurnList(-1);});
    MlPillButton(pager,"›",false,44,[](lv_event_t*){TurnList(1);});
}
// Same page as the One book Library: its words, line and pager, so changing between the two moves nothing.
void BuildOneBookList(lv_obj_t* scr){
    using namespace one_book;
    const auto status=ScreenCreateStatusBar(scr);
    if(status.bar)lv_obj_add_flag(status.bar,LV_OBJ_FLAG_HIDDEN);
    if(status.overlay)lv_obj_add_flag(status.overlay,LV_OBJ_FLAG_HIDDEN);
    auto* root=MlBox(scr,false);lv_obj_set_size(root,LV_HOR_RES,LV_VER_RES);
    const auto word=[&](const char* text,lv_event_cb_t cb,int x,int y,int w,int h,lv_align_t align,intptr_t arg=0){
        auto* box=MlWordButton(root,text,cb,arg);
        lv_obj_set_pos(box,x,y);lv_obj_set_size(box,w,h);lv_obj_align(lv_obj_get_child(box,0),align,0,0);
        return box;
    };
    constexpr int right=kPanelW-kMargin-kWordW;
    MonoleafLibrary_OneBookWords(root,3,[](lv_event_t* e){
        const auto word=reinterpret_cast<intptr_t>(lv_event_get_user_data(e));
        if(word==3)return;
        MonoleafLibrary_OpenList(static_cast<int>(word));
        OpenBooks(nullptr);
    },nullptr);
    list.per=kAudioRows;list.art_w=kAudioArtW;list.art_h=kAudioArtH;
    for(int i=0;i<list.per;++i){
        const Box place=AudioRow(i);
        MakeRow(root,i,place.w,place.h,kAudioArtW);
        lv_obj_set_pos(list.rows[i],place.x,place.y);
    }
    list.status=MlLabel(root,"",MlText::Body,kPanelW-2*kMargin,LV_LABEL_LONG_WRAP);
    lv_obj_set_pos(list.status,kMargin,kGridY+20);
    word(LangString_LISTEN_REFRESH,Rescan,kMargin,kPagerY,ArrowX(0)-kMargin,kPagerH,LV_ALIGN_LEFT_MID);
    word(LangString_NAV_IMPORT,[](lv_event_t*){MlOpenTab(MlTab::Transfer);},right,kPagerY,kWordW,kPagerH,LV_ALIGN_RIGHT_MID);
    const auto line=lv_font_get_line_height(MlFont(MlText::Body));
    list.page_label=MlLabel(root,"",MlText::Body,kPageLabelW);lv_obj_set_height(list.page_label,line);
    lv_obj_set_pos(list.page_label,(kPanelW-kPageLabelW)/2,kPagerY+(kPagerH-line)/2);Center(list.page_label);
    for(int i=0;i<2;++i)
        list.arrows[i]=word(i?"›":"‹",[](lv_event_t* e){TurnList(static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e))));},
                            ArrowX(i),kPagerY,kArrowW,kPagerH,LV_ALIGN_CENTER,i?1:-1);
}
bool OnListKey(const char* key){
    if(!key)return false;
    const int delta=!std::strcmp(key,"vk_next")?1:!std::strcmp(key,"vk_prev")?-1:0;
    if(delta)TurnList(delta);
    return delta!=0;
}
}
lv_obj_t* MonoleafAudiobooks_Create(){
    list_gen.fetch_add(1);list=List{};
    list.one=HomeMinimal_IsOneBook();
    auto* scr=Screen();list.screen=scr;
    if(list.one)BuildOneBookList(scr);else BuildClassicList(scr);
    lv_obj_add_event_cb(scr,[](lv_event_t* e){if(lv_event_get_target(e)==list.screen){
        list_gen.fetch_add(1);cover_gen.fetch_add(1);
        if(list.retry)lv_timer_delete(list.retry);
        list=List{};
    }},LV_EVENT_DELETE,nullptr);
    VkKeyScreenDesc desc;desc.factory=MonoleafAudiobooks_Create;desc.on_key=OnListKey;
    desc.on_page_key=[](const char* key,bool long_press){return long_press||OnListKey(key);};
    VkKey_AttachScreen(scr,"ml_audiobooks",desc);
    list.retry=lv_timer_create([](lv_timer_t*){
        if(!list.screen||list.screen!=lv_screen_active()||list.scanning||SdAccessIsQuiescing())return;
        if(list.ready&&list.mount!=SdAccessMountGeneration()){list.retries=0;RefreshList();}
        else if(!list.ready&&list.retries<3){++list.retries;RefreshList();}
    },2000,nullptr);
    RefreshList();
    return scr;
}
lv_obj_t* MonoleafAudioPlayer_CreateForPath(const std::string& path){
    Stop();if(player.tick)lv_timer_delete(player.tick);
    const auto gen=player_gen.fetch_add(1)+1;player=Player{};
    player.path=path;last_path=path;player.mount=SdAccessMountGeneration();
    auto* scr=Screen();player.screen=scr;
    auto bar=ScreenCreateStatusBar(scr);
    auto* viewport=MlBox(scr,false);lv_obj_set_pos(viewport,0,bar.height);
    const int viewport_h=LV_VER_RES-bar.height;
    lv_obj_set_size(viewport,LV_HOR_RES,viewport_h);
    const int body_h=std::max(viewport_h,int(MlD(540)));
    if(body_h>viewport_h){lv_obj_add_flag(viewport,LV_OBJ_FLAG_SCROLLABLE);lv_obj_set_scroll_dir(viewport,LV_DIR_VER);}
    auto* root=MlBox(viewport,false);lv_obj_set_size(root,LV_HOR_RES,body_h);
    const int w=LV_HOR_RES-2*MlD(16),x=MlD(16);
    auto* header=MlRow(root,8);lv_obj_set_pos(header,x,MlD(4));
    MlPillButton(header,"‹",false,32,Back);MlLabel(header,LangString_LISTEN_NOW,MlText::Page);
    // The cover occupies the space between the header and a fixed bottom
    // control deck. No forced 3:4 crop or oversized empty border.
    const int panel_y=body_h-MlD(196),title_y=panel_y-MlD(62),art_y=MlD(46);
    const int cover_h=std::max<int>(MlD(90),title_y-art_y-MlD(8));
    const int cover_w=w-2*MlD(12);
    player.cover_w=cover_w-4;player.cover_h=cover_h-4;
    auto* artrow=MlBox(root,false);lv_obj_set_pos(artrow,x,art_y);lv_obj_set_size(artrow,w,cover_h);
    player.cover=MlBox(artrow,false);lv_obj_set_size(player.cover,std::min(cover_w,cover_h*2/3),cover_h);
    lv_obj_center(player.cover);
    lv_obj_set_style_border_width(player.cover,1,0);lv_obj_set_style_border_color(player.cover,UiColorForeground(),0);
    player.placeholder=MlLabel(player.cover,LangString_HOME_AUDIOBOOK,MlText::Caps);lv_obj_center(player.placeholder);
    player.title=MlLabel(root,MlAudioTitle(path).c_str(),MlText::Title,w,LV_LABEL_LONG_DOT);
    lv_obj_set_pos(player.title,x,title_y);lv_obj_set_height(player.title,MlD(41));Center(player.title);
    player.chapter=MlLabel(root,MlAudioSubtitle(path).c_str(),MlText::Meta,w,LV_LABEL_LONG_DOT);
    lv_obj_set_height(player.chapter,MlD(19));
    lv_obj_set_pos(player.chapter,x,title_y+MlD(42));Center(player.chapter);

    auto* controls=MlBox(root,false);lv_obj_set_pos(controls,x,panel_y);lv_obj_set_size(controls,w,MlD(190));
    player.status=MlLabel(controls,LangString_LISTEN_READY,MlText::Meta,w);Center(player.status);
    player.progress=lv_slider_create(controls);lv_obj_remove_style_all(player.progress);
    lv_obj_set_pos(player.progress,MlD(7),MlD(27));lv_obj_set_size(player.progress,w-2*MlD(7),MlD(5));
    lv_slider_set_range(player.progress,0,1000);lv_slider_set_value(player.progress,0,LV_ANIM_OFF);
    lv_obj_set_style_bg_color(player.progress,UiColorForeground(),LV_PART_MAIN);
    lv_obj_set_style_bg_opa(player.progress,LV_OPA_30,LV_PART_MAIN);
    lv_obj_set_style_radius(player.progress,LV_RADIUS_CIRCLE,LV_PART_MAIN);
    lv_obj_set_style_bg_color(player.progress,UiColorForeground(),LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(player.progress,LV_OPA_COVER,LV_PART_INDICATOR);
    lv_obj_set_style_radius(player.progress,LV_RADIUS_CIRCLE,LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(player.progress,UiColorBackground(),LV_PART_KNOB);
    lv_obj_set_style_bg_opa(player.progress,LV_OPA_COVER,LV_PART_KNOB);
    lv_obj_set_style_border_color(player.progress,UiColorForeground(),LV_PART_KNOB);
    lv_obj_set_style_border_width(player.progress,2,LV_PART_KNOB);
    lv_obj_set_style_radius(player.progress,LV_RADIUS_CIRCLE,LV_PART_KNOB);
    lv_obj_set_style_pad_all(player.progress,MlD(4),LV_PART_KNOB);
    lv_obj_set_ext_click_area(player.progress,MlD(10));
    lv_obj_clear_flag(player.progress,LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(player.progress,LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    for(auto code:{LV_EVENT_PRESSED,LV_EVENT_VALUE_CHANGED,LV_EVENT_RELEASED,LV_EVENT_PRESS_LOST})
        lv_obj_add_event_cb(player.progress,Scrub,code,nullptr);
    player.elapsed=MlLabel(controls,"0:00",MlText::Meta,w/2);
    lv_obj_set_pos(player.elapsed,0,MlD(39));
    player.total=MlLabel(controls,"--:--",MlText::Meta,w/2);
    lv_obj_set_style_text_align(player.total,LV_TEXT_ALIGN_RIGHT,0);
    lv_obj_set_pos(player.total,w/2,MlD(39));
    auto* actions=MlRow(controls,4);lv_obj_set_pos(actions,0,MlD(61));lv_obj_set_width(actions,w);
    lv_obj_set_flex_align(actions,LV_FLEX_ALIGN_CENTER,LV_FLEX_ALIGN_CENTER,LV_FLEX_ALIGN_CENTER);
    auto fixed=[&](const char* label,bool fill,int width,lv_event_cb_t cb,intptr_t data){
        auto* btn=MlPillButton(actions,label,fill,44,cb,reinterpret_cast<void*>(data));
        lv_obj_set_width(btn,MlD(width));lv_obj_set_style_pad_hor(btn,0,0);return btn;
    };
    auto chapter_icon=[&](bool next){
        auto* btn=fixed("",false,45,Chapter,next?1:-1);
        auto* glyph=MlBox(btn,false);
        lv_obj_set_size(glyph,30,26);lv_obj_set_style_bg_opa(glyph,LV_OPA_TRANSP,0);lv_obj_center(glyph);
        // Stroke-only skip previous/next shapes, independent of font coverage.
        static const lv_point_precise_t previous[]={{21,1},{5,12},{21,23},{21,1}};
        static const lv_point_precise_t following[]={{3,1},{19,12},{3,23},{3,1}};
        static const lv_point_precise_t bar[]={{0,0},{0,22}};
        auto* triangle=lv_line_create(glyph);
        lv_line_set_points(triangle,next?following:previous,4);
        lv_obj_set_style_line_width(triangle,3,0);lv_obj_set_style_line_color(triangle,UiColorForeground(),0);
        lv_obj_set_pos(triangle,3,1);lv_obj_clear_flag(triangle,LV_OBJ_FLAG_CLICKABLE);
        auto* line=lv_line_create(glyph);lv_line_set_points(line,bar,2);
        lv_obj_set_style_line_width(line,3,0);lv_obj_set_style_line_color(line,UiColorForeground(),0);
        lv_obj_set_pos(line,next?26:2,2);lv_obj_clear_flag(line,LV_OBJ_FLAG_CLICKABLE);
        return btn;
    };
    player.prev=chapter_icon(false);
    player.rewind=fixed("-15s",false,52,Skip,-15);
    player.play=fixed(LangString_LISTEN_PLAY,true,106,Play,0);
    player.forward=fixed("+30s",false,52,Skip,30);
    player.next=chapter_icon(true);
    Enabled(player.prev,false);Enabled(player.next,false);
    auto* utility=MlRow(controls,10);lv_obj_set_pos(utility,0,MlD(113));lv_obj_set_width(utility,w);
    lv_obj_set_flex_align(utility,LV_FLEX_ALIGN_CENTER,LV_FLEX_ALIGN_CENTER,LV_FLEX_ALIGN_CENTER);
    player.speed_text=MlPillButton(utility,"",false,35,Speed);
    player.timer_text=MlPillButton(utility,LangString_LISTEN_TIMER_OFF,false,35,Timer);
    lv_obj_set_width(player.speed_text,(w-MlD(10))/2);
    lv_obj_set_width(player.timer_text,(w-MlD(10))/2);
    auto* volume=MlRow(controls,8);lv_obj_set_width(volume,w);lv_obj_set_pos(volume,0,MlD(156));
    lv_obj_set_flex_align(volume,LV_FLEX_ALIGN_CENTER,LV_FLEX_ALIGN_CENTER,LV_FLEX_ALIGN_CENTER);
    auto* minus=MlPillButton(volume,"−",false,32,Volume,reinterpret_cast<void*>(intptr_t(-5)));lv_obj_set_width(minus,MlD(51));
    player.volume=MlLabel(volume,"",MlText::MetaBold,MlD(140));Center(player.volume);
    auto* plus=MlPillButton(volume,"+",false,32,Volume,reinterpret_cast<void*>(intptr_t(5)));lv_obj_set_width(plus,MlD(51));
    player.speed=last_speed;SpeedLabel();
    player.volume_value=std::clamp(AppAudioGetVolume(),0,100);VolumeLabel();
    if(MlAudioResume(path,player.pos,player.duration)&&player.pos){player.have_status=true;UpdateText(player.status,LangString_LISTEN_RESUME);}
    Timeline(player.pos);
    if(MlAudioIsPath(path))MlActivityNote(path);
    player.tick=lv_timer_create(Tick,500,nullptr);
    // Unload only stops playback. Delete owns final cleanup; the unload
    // callback is registered for SCREEN_UNLOADED and never receives DELETE.
    lv_obj_add_event_cb(scr,[](lv_event_t* e){
        if(lv_event_get_target(e)!=player.screen)return;
        Stop();
    },LV_EVENT_SCREEN_UNLOADED,nullptr);
    lv_obj_add_event_cb(scr,[](lv_event_t* e){
        if(lv_event_get_target(e)!=player.screen)return;
        Stop();
        if(player.tick) {
            lv_timer_delete(player.tick);
        }
        player_gen.fetch_add(1);
        player=Player{};
    },LV_EVENT_DELETE,nullptr);
    VkKeyScreenDesc desc;desc.factory=PendingPlayer;VkKey_AttachScreen(scr,"ml_audio_player",desc);
    const auto mount=player.mount;
    TaskExecutor::Schedule([gen,mount,path,cover_w,cover_h]{
        auto r=std::unique_ptr<PlayerLoad>(new(std::nothrow) PlayerLoad);
        if(!r||gen!=player_gen.load())return;
        r->generation=gen;r->mount=mount;
        if(MlAudioIsPath(path)){
            r->chapters=MlAudioChapters(path);
            SdAccessTransaction transaction;if(transaction&&!SdAccessIsQuiescing())MlAudioDecodeCover(path,cover_w-4,cover_h-4,r->cover);
        }
        if(gen!=player_gen.load())return;
        auto* raw=r.release();if(!ScreenLvAsync(ApplyPlayer,raw))delete raw;
    },TaskDomain::Storage);
    return scr;
}

