#include "monoleaf_audiobooks.h"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <vector>
#include <esp_timer.h>
#include "boards/common/storage/sd_access.h"
#include "business/app_store/app_audio_player.h"
#include "business/reader/monoleaf_audio.h"
#include "infra/image/raster_image.h"
#include "infra/storage/sd_paths.h"
#include "sysmgmt/tasks/task_executor.h"
#include "ui/common/drawing/rendering/epd_content_policy.h"
#include "ui/common/drawing/ui_theme.h"
#include "ui/common/runtime/input/vk_key_handler.h"
#include "ui/common/runtime/lvgl/ui_dispatch.h"
#include "ui/common/runtime/screen_common_nav.h"
#include "ui/common/widgets/screen_common.h"
#include "ui/home/monoleaf_library.h"
#include "ui/home/monoleaf_ui.h"

namespace {
constexpr int kPage=5;
struct List {
    lv_obj_t *screen=nullptr,*rows[kPage]{},*label[kPage]{},*meta[kPage]{},*art[kPage]{},*icon[kPage]{},*image[kPage]{},*status=nullptr;
    lv_timer_t* retry=nullptr;
    unsigned mount=0;
    bool scanning=false,ready=false;
    int retries=0;
    std::vector<std::string> paths;
    int page=0;
} list;
struct Player {
    lv_obj_t *screen=nullptr,*cover=nullptr,*placeholder=nullptr,*title=nullptr,*chapter=nullptr,*status=nullptr,
        *progress=nullptr,*play=nullptr,*volume=nullptr,*timer_text=nullptr;
    lv_timer_t* tick=nullptr;
    std::string path;
    std::vector<std::string> chapters;
    std::shared_ptr<AppAudioPlayer> audio;
    unsigned mount=0;
    bool paused=false, have_status=false;
    int64_t stop_at=0, last_draw=0;
    uint64_t pos=0,duration=0;
    uint32_t volume_value=50;
    int timer_minutes=0;
} player;
std::shared_ptr<AppAudioPlayer> retiring;
std::atomic<unsigned> list_gen{0}, cover_gen{0}, player_gen{0};
std::string pending,last_path;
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
void LoadCovers(){
    const auto generation=cover_gen.fetch_add(1)+1;
    const auto mount=list.mount;
    std::vector<std::string> visible;
    for(int i=0;i<kPage;++i){
        if(list.image[i]){lv_obj_delete(list.image[i]);list.image[i]=nullptr;}
        lv_obj_clear_flag(list.icon[i],LV_OBJ_FLAG_HIDDEN);
        const size_t index=list.page*kPage+i;
        if(index<list.paths.size())visible.push_back(list.paths[index]);
    }
    if(visible.empty())return;
    const int w=MlD(42)-4,h=MlD(52)-4;
    TaskExecutor::Schedule([generation,mount,visible=std::move(visible),w,h]{
        for(size_t i=0;i<visible.size();++i){
            if(cover_gen.load()!=generation||mount!=SdAccessMountGeneration()||SdAccessIsQuiescing())return;
            auto r=std::unique_ptr<CoverLoad>(new(std::nothrow) CoverLoad);
            if(!r)return;
            r->generation=generation;r->mount=mount;r->row=int(i);
            {
                SdAccessTransaction transaction;
                if(!transaction||!MlAudioDecodeCover(visible[i],w,h,r->cover))continue;
            }
            auto* raw=r.release();
            if(!ScreenLvAsync([](void* data){
                std::unique_ptr<CoverLoad> result(static_cast<CoverLoad*>(data));
                if(!list.screen||result->generation!=cover_gen.load()||result->mount!=SdAccessMountGeneration())return;
                auto* image=new(std::nothrow) RasterImage(std::move(result->cover));if(!image)return;
                const int i=result->row;
                auto* obj=lv_image_create(list.art[i]);list.image[i]=obj;
                lv_image_set_src(obj,&image->dsc);lv_obj_center(obj);
                lv_obj_clear_flag(obj,LV_OBJ_FLAG_CLICKABLE);EpdSetContentRole(obj,EpdContentRole::Cover);
                lv_obj_add_event_cb(obj,[](lv_event_t* e){delete static_cast<RasterImage*>(lv_event_get_user_data(e));},LV_EVENT_DELETE,image);
                lv_obj_add_flag(list.icon[i],LV_OBJ_FLAG_HIDDEN);
            },raw))delete raw;
        }
    },TaskDomain::Storage);
}
void ShowList(){
    if(!list.screen)return;
    const int pages=std::max(1,int((list.paths.size()+kPage-1)/kPage));
    list.page=std::clamp(list.page,0,pages-1);
    for(int i=0;i<kPage;++i){
        const size_t index=list.page*kPage+i;
        lv_obj_set_flag(list.rows[i],LV_OBJ_FLAG_HIDDEN,index>=list.paths.size());
        if(index<list.paths.size()){
            const auto& path=list.paths[index];
            lv_label_set_text(list.label[i],MlAudioTitle(path).c_str());
            lv_label_set_text(list.meta[i],MlAudioSubtitle(path).c_str());
        }
    }
    char msg[40];std::snprintf(msg,sizeof(msg),"%d / %d",list.page+1,pages);
    lv_label_set_text(list.status,list.scanning?"Scanning storage…":!list.ready?"Storage unavailable. Tap Refresh.":list.paths.empty()?"Copy MP3 to audiobooks or metalio/e-ink/audiobooks":msg);
    LoadCovers();
}
lv_obj_t* PendingPlayer(){
    auto path=std::move(pending);pending.clear();
    if(path.empty())path=last_path;
    return MonoleafAudioPlayer_CreateForPath(path);
}
void OpenRow(lv_event_t* e){
    const size_t index=list.page*kPage+reinterpret_cast<intptr_t>(lv_event_get_user_data(e));
    if(!list.ready||list.mount!=SdAccessMountGeneration()||index>=list.paths.size())return;
    pending=list.paths[index];
    lv_async_call([](void*){ScreenNavigateTo(PendingPlayer);},nullptr);
}
void SaveProgress(){
    if(player.have_status)MlAudioSaveProgress(player.path,player.pos,player.duration);
}
void Stop(){
    SaveProgress();
    if(player.audio){AppAudioStop(player.audio);retiring=std::move(player.audio);}
    player.paused=false;player.have_status=false;player.stop_at=0;
}
void UpdateText(lv_obj_t* label,const char* s){
    if(label&&std::strcmp(lv_label_get_text(label),s)!=0)lv_label_set_text(label,s);
}
void ButtonText(lv_obj_t* btn,const char* s){if(btn)UpdateText(lv_obj_get_child(btn,0),s);}
void FormatTime(uint64_t ms,char* b,size_t n){
    auto seconds=ms/1000;
    std::snprintf(b,n,"%llu:%02llu",static_cast<unsigned long long>(seconds/60),static_cast<unsigned long long>(seconds%60));
}
void Tick(lv_timer_t*){
    if(!player.screen||player.screen!=lv_screen_active())return;
    const auto now=esp_timer_get_time();
    if(player.audio&&(SdAccessIsQuiescing()||player.mount!=SdAccessMountGeneration())){
        Stop();UpdateText(player.status,"Storage changed. Reopen this chapter.");ButtonText(player.play,"Play");return;
    }
    if(player.stop_at&&now>=player.stop_at){
        Stop();UpdateText(player.status,"Sleep timer ended");ButtonText(player.play,"Play");return;
    }
    if(!player.audio)return;
    xz_app_audio_status_t st{};st.struct_size=sizeof(st);
    if(AppAudioGetStatus(player.audio,&st)!=XZ_APP_OK)return;
    player.volume_value=st.volume;
    if(st.state==XZ_APP_AUDIO_PLAYING||st.state==XZ_APP_AUDIO_PAUSED||st.state==XZ_APP_AUDIO_ENDED){
        player.pos=st.position_ms;player.duration=st.duration_ms;player.have_status=true;
    }
    const bool terminal=st.state==XZ_APP_AUDIO_ENDED||st.state==XZ_APP_AUDIO_ERROR;
    if(!terminal&&now-player.last_draw<5000000)return;
    player.last_draw=now;
    char a[24],b[24],line[80];FormatTime(st.position_ms,a,sizeof(a));FormatTime(st.duration_ms,b,sizeof(b));
    if(!st.duration_ms)std::strcpy(b,"--:--");
    std::snprintf(line,sizeof(line),"%s  /  %s",a,b);
    UpdateText(player.status,st.state==XZ_APP_AUDIO_ERROR?"Cannot play. Check audio output / file.":line);
    MlProgressSet(player.progress,st.duration_ms?int(std::min(st.position_ms,st.duration_ms)*1000/st.duration_ms):0);
    std::snprintf(line,sizeof(line),"Volume %u%%",unsigned(st.volume));UpdateText(player.volume,line);
    ButtonText(player.play,terminal?"Play":player.paused?"Resume":"Pause");
    if(terminal&&!AppAudioBusy(player.audio)){
        SaveProgress();
        player.audio.reset();
        player.have_status=false;
        player.stop_at=0;
        player.paused=false;
    }
}
void Play(lv_event_t*){
    if(!MlAudioIsPath(player.path)||SdAccessIsQuiescing()||player.mount!=SdAccessMountGeneration()){
        UpdateText(player.status,"Storage unavailable. Reopen the chapter.");return;
    }
    if(player.audio&&AppAudioBusy(player.audio)){
        const bool pause=!player.paused;
        if(AppAudioPause(player.audio,pause)==XZ_APP_OK){player.paused=pause;ButtonText(player.play,pause?"Resume":"Pause");}
        return;
    }
    if(AppAudioBusy(retiring)){UpdateText(player.status,"Audio is releasing. Tap Play again.");return;}
    retiring.reset();
    try {
        player.audio=AppAudioCreate(AppStoreItem{});
        if(!player.audio){UpdateText(player.status,"Not enough memory");return;}
        AppAudioSetForeground(player.audio,true);
        const auto relative=MlAudioPlaybackPath(player.path);
        xz_app_audio_config_t cfg{};cfg.struct_size=sizeof(cfg);cfg.source=XZ_APP_AUDIO_SD;
        cfg.format=XZ_APP_AUDIO_MP3;cfg.path=relative.c_str();
        if(AppAudioPlay(player.audio,&cfg)!=XZ_APP_OK){player.audio.reset();UpdateText(player.status,"Audio unavailable");return;}
        player.paused=false;player.have_status=false;player.pos=player.duration=0;
        if(player.timer_minutes)player.stop_at=esp_timer_get_time()+int64_t(player.timer_minutes)*60000000;
        player.last_draw=0;
        ButtonText(player.play,"Pause");UpdateText(player.status,"Opening chapter…");
    }catch(const std::bad_alloc&){Stop();UpdateText(player.status,"Not enough memory");}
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
    const auto vol=std::clamp(int(player.volume_value)+delta,0,100);
    if(AppAudioSetVolume(vol)==XZ_APP_OK){
        player.volume_value=vol;char line[32];std::snprintf(line,sizeof(line),"Volume %d%%",vol);UpdateText(player.volume,line);
    }
}
void Timer(lv_event_t*){
    player.timer_minutes=player.timer_minutes==0?30:player.timer_minutes==30?60:0;
    player.stop_at=player.timer_minutes&&player.audio?esp_timer_get_time()+int64_t(player.timer_minutes)*60000000:0;
    ButtonText(player.timer_text,player.timer_minutes==30?"Timer 30m":player.timer_minutes==60?"Timer 60m":"Timer off");
}
struct ListLoad{unsigned generation,mount;bool ready=false;std::vector<std::string> paths;};
void RefreshList(){
    if(!list.screen||list.scanning)return;
    const auto generation=list_gen.fetch_add(1)+1;
    list.scanning=true;list.ready=false;list.paths.clear();list.page=0;ShowList();
    if(!TaskExecutor::Schedule([generation]{
        auto result=std::unique_ptr<ListLoad>(new(std::nothrow) ListLoad);
        if(!result)return;
        result->generation=generation;result->mount=SdAccessMountGeneration();
        const auto tracks=MlAudioScan({},&result->ready);
        if(result->ready)result->paths=MlAudioLibrary(tracks);
        if(generation!=list_gen.load())return;
        auto* raw=result.release();
        if(!ScreenLvAsync([](void* p){
            std::unique_ptr<ListLoad> r(static_cast<ListLoad*>(p));
            if(list.screen&&r->generation==list_gen.load()){
                list.scanning=false;
                list.ready=r->ready&&r->mount==SdAccessMountGeneration();
                list.mount=r->mount;
                if(list.ready){list.paths=std::move(r->paths);list.retries=0;}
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
    if(result->cover.empty())return;
    auto* image=new(std::nothrow) RasterImage(std::move(result->cover));if(!image)return;
    auto* obj=lv_image_create(player.cover);lv_image_set_src(obj,&image->dsc);lv_obj_center(obj);
    lv_obj_clear_flag(obj,LV_OBJ_FLAG_CLICKABLE);EpdSetContentRole(obj,EpdContentRole::Cover);
    lv_obj_add_event_cb(obj,[](lv_event_t* e){delete static_cast<RasterImage*>(lv_event_get_user_data(e));},LV_EVENT_DELETE,image);
    lv_obj_add_flag(player.placeholder,LV_OBJ_FLAG_HIDDEN);
}
}
lv_obj_t* MonoleafAudiobooks_Create(){
    list_gen.fetch_add(1);list=List{};
    auto* scr=Screen();list.screen=scr;auto* root=Column(scr);
    auto* header=MlRow(root,8);MlPillButton(header,"‹",false,32,Back);MlLabel(header,"Library",MlText::Page);
    auto* mode=MlRow(root,6);MlPillButton(mode,"Books",false,30,[](lv_event_t*){
        lv_async_call([](void*){ScreenNavigateReplace(MonoleafLibrary_Create);},nullptr);});
    MlPillButton(mode,"Audiobooks",true,30,nullptr);
    auto* toolbar=MlRow(root,8);
    MlLabel(toolbar,"OFFLINE / MP3",MlText::Caps);
    MlPillButton(toolbar,"Refresh",false,28,[](lv_event_t*){list.retries=0;list.scanning=false;RefreshList();});
    const auto w=LV_HOR_RES-2*MlD(16);
    for(int i=0;i<kPage;++i){
        auto* row=MlBox(root,false);list.rows[i]=row;lv_obj_set_size(row,w,MlD(66));
        lv_obj_set_style_border_width(row,1,0);lv_obj_set_style_border_color(row,UiColorForeground(),0);
        lv_obj_set_style_border_side(row,LV_BORDER_SIDE_BOTTOM,0);
        auto* art=MlBox(row,false);list.art[i]=art;lv_obj_set_size(art,MlD(42),MlD(52));lv_obj_set_pos(art,0,MlD(5));
        lv_obj_set_style_border_width(art,1,0);lv_obj_set_style_border_color(art,UiColorForeground(),0);
        auto* icon=MlLabel(art,"MP3",MlText::Caps);list.icon[i]=icon;lv_obj_center(icon);
        list.label[i]=MlLabel(row,"",MlText::Title,w-MlD(54),LV_LABEL_LONG_DOT);lv_obj_set_pos(list.label[i],MlD(54),MlD(5));
        list.meta[i]=MlLabel(row,"",MlText::Meta,w-MlD(54));lv_obj_set_pos(list.meta[i],MlD(54),MlD(34));
        lv_obj_add_flag(row,LV_OBJ_FLAG_CLICKABLE);lv_obj_add_event_cb(row,OpenRow,LV_EVENT_CLICKED,reinterpret_cast<void*>(intptr_t(i)));
        lv_obj_add_flag(row,LV_OBJ_FLAG_HIDDEN);
    }
    list.status=MlLabel(root,"Scanning storage…",MlText::Meta,w,LV_LABEL_LONG_WRAP);
    auto* pager=MlRow(root,12);MlPillButton(pager,"‹",false,32,[](lv_event_t*){--list.page;ShowList();});
    MlPillButton(pager,"›",false,32,[](lv_event_t*){++list.page;ShowList();});
    lv_obj_add_event_cb(scr,[](lv_event_t* e){if(lv_event_get_target(e)==list.screen){
        list_gen.fetch_add(1);cover_gen.fetch_add(1);
        if(list.retry)lv_timer_delete(list.retry);
        list=List{};
    }},LV_EVENT_DELETE,nullptr);
    VkKeyScreenDesc desc;desc.factory=MonoleafAudiobooks_Create;VkKey_AttachScreen(scr,"ml_audiobooks",desc);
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
    auto* scr=Screen();player.screen=scr;auto* root=Column(scr);
    const auto w=LV_HOR_RES-2*MlD(16);
    auto* header=MlRow(root,8);MlPillButton(header,"‹",false,32,Back);MlLabel(header,"Now listening",MlText::Page);
    const int cover_h=std::min<int>(MlD(245),LV_VER_RES*36/100),cover_w=std::min<int>(w,cover_h*3/4);
    auto* artrow=MlRow(root,0);lv_obj_set_size(artrow,w,cover_h);
    lv_obj_set_flex_align(artrow,LV_FLEX_ALIGN_CENTER,LV_FLEX_ALIGN_CENTER,LV_FLEX_ALIGN_CENTER);
    player.cover=MlBox(artrow,false);lv_obj_set_size(player.cover,cover_w,cover_h);
    lv_obj_set_style_border_width(player.cover,1,0);lv_obj_set_style_border_color(player.cover,UiColorForeground(),0);
    player.placeholder=MlLabel(player.cover,"AUDIOBOOK",MlText::Caps);lv_obj_center(player.placeholder);
    player.title=MlLabel(root,MlAudioTitle(path).c_str(),MlText::Title,w,LV_LABEL_LONG_DOT);Center(player.title);
    player.chapter=MlLabel(root,MlAudioSubtitle(path).c_str(),MlText::Meta,w);Center(player.chapter);
    player.progress=MlProgress(root,w,4,0);
    player.status=MlLabel(root,"Play chapter from beginning",MlText::Meta,w,LV_LABEL_LONG_WRAP);Center(player.status);
    auto* actions=MlRow(root,8);lv_obj_set_width(actions,w);
    lv_obj_set_flex_align(actions,LV_FLEX_ALIGN_CENTER,LV_FLEX_ALIGN_CENTER,LV_FLEX_ALIGN_CENTER);
    MlPillButton(actions,"Prev",false,38,Chapter,reinterpret_cast<void*>(intptr_t(-1)));
    player.play=MlPillButton(actions,"Play",true,38,Play);lv_obj_set_width(player.play,MlD(104));
    MlPillButton(actions,"Next",false,38,Chapter,reinterpret_cast<void*>(intptr_t(1)));
    auto* volume=MlRow(root,8);lv_obj_set_width(volume,w);lv_obj_set_flex_align(volume,LV_FLEX_ALIGN_CENTER,LV_FLEX_ALIGN_CENTER,LV_FLEX_ALIGN_CENTER);
    MlPillButton(volume,"−",false,30,Volume,reinterpret_cast<void*>(intptr_t(-5)));
    player.volume=MlLabel(volume,"Volume",MlText::MetaBold,MlD(100));Center(player.volume);
    MlPillButton(volume,"+",false,30,Volume,reinterpret_cast<void*>(intptr_t(5)));
    player.timer_text=MlPillButton(root,"Timer off",false,30,Timer);
    if(MlAudioIsPath(path))MlActivityNote(path);
    player.tick=lv_timer_create(Tick,1000,nullptr);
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

