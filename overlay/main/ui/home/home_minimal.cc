/** Monoleaf Atelier: native portrait Home; asynchronous cover and metadata. */
#include "ui/home/home_minimal.h"
#include "atelier_binding.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <new>
#include <string>
#include <vector>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <unistd.h>
#include <utility>
#include <mutex>
#include "ui/common/widgets/screen_frontlight.h"
#include <sys/stat.h>
#include <esp_log.h>
#include <esp_timer.h>
#include "assets/lang_config.h"
#include "config.h"
#include "boards/common/storage/sd_access.h"
#include "business/reader/book_cover_sidecar.h"
#include "business/reader/monoleaf_cover_memo.h"
#include "business/reader/book_home_snapshot.h"
#include "business/reader/book_library.h"
#include "business/reader/epub_document.h"
#include "infra/monoleaf_status_prefs.h"
#include "business/reader/monoleaf_picture_copy.h"
#include "infra/monoleaf_version.h"
#include "infra/storage/settings.h"
#include "ui/common/runtime/input/vk_key_handler.h"
#include "ui/common/runtime/input/binding_dispatch.h"
#include "business/reader/book_progress_cache.h"
#include "business/reader/book_session.h"
#include "business/reader/list_thumbnail_cache.h"
#include "business/reader/monoleaf_epub_import.h"
#include "infra/image/image_decode.h"
#include "infra/image/raster_image.h"
#include "sysmgmt/tasks/task_executor.h"
#include "sysmgmt/update/firmware_update.h"
#include "ui/application_ui.h"
#include "ui/apps/book/book_screen.h"
#include "ui/apps/book/reader/monoleaf_book_ready.h"
#include "ui/apps/settings/settings_common.h"
#include "ui/apps/settings/settings_screen.h"
#include "ui/common/drawing/adapter/lv_adapter_display.h"
#include "ui/common/drawing/adapter/monoleaf_frame_hold.h"
#include "ui/common/drawing/font/font_awesome.h"
#include "ui/common/drawing/font/ui_fonts_monoleaf.h"
#include "ui/common/drawing/rendering/epd_content_policy.h"
#include "ui/common/drawing/ui_theme.h"
#include "ui/common/runtime/haptic_feedback.h"
#include "ui/common/runtime/lvgl/ui_dispatch.h"
#include "ui/common/runtime/screen_common_nav.h"
#include "ui/common/widgets/screen_common.h"
#include "ui/home/monoleaf_fonts.h"
#include "ui/home/monoleaf_font_fallback.h"
#include "business/reader/book_reader_prefs.h"
#include "infra/storage/sd_data_layout.h"
#include "infra/storage/sd_paths.h"
#include "ui/home/monoleaf_ui.h"
#include "ui/home/monoleaf_one_book.h"
#include "ui/home/monoleaf_kept_covers.h"
#include "ui/home/monoleaf_audiobooks.h"
#include "ui/home/monoleaf_library.h"
#include "ui/common/runtime/page_lifecycle.h"
#include "business/reader/monoleaf_audio.h"

LV_FONT_DECLARE(font_awesome_30_1);

static constexpr const char* kTag = "HomeMinimal";
static constexpr uint32_t kRefreshMs = 1000;                 // kiểm tra tiến độ trong bộ nhớ đệm
static constexpr int64_t kProgressRetryUs = 5 * 1000000LL;   // thử lại khi thẻ nhớ bận

namespace {

struct HomeUi {
    lv_obj_t* root = nullptr;
    std::string path;                 // sách đang đọc (gần nhất)
    lv_obj_t* cover = nullptr;        // khung bìa
    lv_obj_t* fill = nullptr;         // phần đen của thanh tiến độ
    lv_obj_t* percent = nullptr;      // "70%"
    lv_obj_t* read_time = nullptr;
    lv_obj_t* streak = nullptr;
    lv_obj_t* streak_number = nullptr;
    lv_obj_t* streak_caption = nullptr;
    int shown_streak = -2;
    lv_obj_t* notice = nullptr;       // "Update 1.6.5": hidden unless there is a new release
    unsigned shown_notice = 0;
    int64_t streak_refresh_us = 0;    // "Đã đọc 3 giờ 12 phút"
    lv_obj_t* title = nullptr;
    lv_coord_t title_width = 0, title_height_limit = 0;
    lv_obj_t* author = nullptr;
    lv_obj_t* keys[3] = {};
    lv_obj_t* key_labels[3] = {};
    lv_obj_t* fallback = nullptr;
    bool cover_ready = false;
    int cover_w = 0, cover_h = 0;
    int64_t cover_retry_us = 0;
    lv_coord_t track_height = 0;
    bool minimal = false;
    bool one = false;                 // One book style
    lv_obj_t* clock = nullptr;        // One book: the status bar with its clock is hidden
    lv_obj_t* page_edges[one_book::kEdges] = {};
    int cover_shown_w = 0, cover_shown_h = 0;  // the cover as drawn, or the plain title card
    std::string recent_paths[3];
    lv_obj_t* recent_covers[3] = {};
    lv_obj_t* recent_fallbacks[3] = {};
    lv_obj_t* recent_names[3] = {};
    bool recent_shown[3] = {};
    int recent_cover_w = 0, recent_cover_h = 0;
    int shown_x10 = -2;
    uint32_t shown_minutes = UINT32_MAX;
    lv_timer_t* timer = nullptr;
};

}  // namespace

static HomeUi s;
static std::atomic<uint32_t> s_recent_epoch{0};
static std::atomic<uint32_t> s_recent_pending_mask{0};
static std::atomic<int64_t> s_recent_retry_us{0};
static std::atomic<uint32_t> s_recent_cover_ready_mask{0};
static std::atomic<unsigned> s_recent_retry_count[3] = {0, 0, 0};
static constexpr unsigned kMaxRecentCoverRetries = 3;
static constexpr int64_t kRecentCoverRetryBaseUs = 1000000LL;
static void LoadRecentCovers(int w, int h);
static void WarmRecentCovers(const std::string& open_path);
bool HomeMinimal_IsClassic(){return BookHomeSnapshotHomeStyle()==HomeStyle::Classic;}
// Laid out for the portrait panel only; a turned screen keeps the scalable Minimal layout.
bool HomeMinimal_IsOneBook(){return BookHomeSnapshotHomeStyle()==HomeStyle::OneBook&&LV_HOR_RES<LV_VER_RES;}
static std::atomic<bool> s_loading{false};
static std::atomic<int64_t> s_retry_at{0};
static std::atomic<uint32_t> s_cover_gen{0}; // latest cover request, survives screen changes
// Monoleaf: while a book opens no cover is decoded. A decode that was ended says nothing about the cover: it is not
// remembered as one that cannot be read, and Home or the page after the first one of the book asks again.
static std::atomic<bool> s_covers_paused{false};
static std::atomic<uint32_t> s_cover_pauses{0};
struct CoverPause{
    const uint32_t pauses=s_cover_pauses.load();  // before the other one: HomeMinimal_PauseCovers sets them the other way round
    const bool at_start=s_covers_paused.load();
    bool Hit()const{return at_start||s_covers_paused.load()||pauses!=s_cover_pauses.load();}
};
void HomeMinimal_PauseCovers(){s_covers_paused.store(true);s_cover_pauses.fetch_add(1);}
static std::string s_pending_hero;
static unsigned s_pending_mount=0;
static int64_t s_pending_until=0;
// Monoleaf 1.6.1: the request a pending path stands for, and the newest request whose task has ended (with or
// without a result reaching the screen). A finished request no longer holds back the next one.
static uint32_t s_pending_gen=0;
static std::atomic<uint32_t> s_hero_finished{0};
static unsigned s_fonts_checked_generation = 0;

const char* HomeMinimal_Text(const char* /*vi*/, const char* en, const char* /*zh*/) {
    return en;
}

bool HomeMinimal_AppAllowed(int ui_app_id) {
    const auto id = static_cast<UiAppId>(ui_app_id);
    return id == UiAppId::Book || id == UiAppId::Cloud || id == UiAppId::Settings;
}

/** false at power-on, until the screen takes results of workers. Any task. */
static bool ScreenIsUp(){
    auto* display=LVAdapterDisplay::Instance();
    return display&&display->IsReady();
}
/** The book Home opens with. */
static std::string LatestPath(){
    std::vector<std::string> activity;BookHomeSnapshotLoadRecentAbsPaths(activity);
    MlActivityRecent(activity);
    return activity.empty()?BookHomeSnapshotLoadLatestAbsPath():activity.front();
}
/** The book's own title and author from memory; the file's name when nothing is known yet. UI task. */
static std::string KnownTitle(const std::string& path,std::string* author=nullptr){
    std::string title,by;
    if(!MonoleafLibrary_KnownBook(path,title,by))title=TitleFromPath(path.c_str());
    if(author)*author=by;
    return title;
}
/** The frame of the cover on the Minimal Home, for the size of that page. */
static void ReadingCoverFrame(int width,int height,int& w,int& h){w=368*width/684;h=522*height/1216;}
/** A recent book's cover there. */
static void RecentCoverFrame(int width,int height,int& w,int& h){w=140*width/684;h=200*height/1216;}

/* ---------- Điều hướng (luôn chạy sau sự kiện chạm) ---------- */

static std::string s_pending_open;

static lv_obj_t* CreatePendingBook() {
    std::string path;
    path.swap(s_pending_open);
    if(MlAudioIsPath(path))return MonoleafAudioPlayer_CreateForPath(path);
    return path.empty() ? BookScreen::CreateLatest() : BookScreen::CreateForPath(path);
}

static void OpenPendingAsync(void*) {
    MonoleafLibrary_MakeRoomForBook();  // the book comes first
    ScreenNavigateTo(CreatePendingBook);
}

static void OnContinueClicked(lv_event_t*) {
    s_pending_open = s.path;
    if (lv_async_call(OpenPendingAsync, nullptr) != LV_RESULT_OK) {
        s_pending_open.clear();
    }
}

static void OnLibraryClicked(lv_event_t*) {
    MlOpenTab(MlTab::Library);
}

static void OnImportClicked(lv_event_t*) {
    MlOpenTab(MlTab::Transfer);
}

/* ---------- Ảnh bìa thật (nạp trên luồng Storage, dùng chung bộ nhớ đệm bìa với kệ sách) ---------- */

struct CoverResult {
    uint32_t gen = 0;
    RasterImage image;
    std::string title, author, path;
    unsigned mount = 0;
    size_t bytes = 0;    // the book file this belongs to
    int64_t mtime = 0;
    bool unchanged = false;  // the cover that is kept is still the one of this file
    bool final = false;  // Monoleaf 1.5.8: a cover, or a book known to have none; no retry needed
};

// One shared hero-sized image, owned only by UI callbacks. No LVGL calls
// in Storage jobs. Image widgets retain their own shared ownership.
struct HeroCache {
    std::string path, title, author;
    unsigned mount=0;
    size_t bytes=0;
    int64_t mtime=0;
    std::shared_ptr<RasterImage> image;
};
static HeroCache s_hero;

// The saved cover file beside the book, decoded at the frame size. Never opens the book itself.
static bool LoadSavedCover(const std::string& path, int max_w, int max_h, RasterImage& out) {
    char sidecar[SD_FILE_PATH_CAPACITY];
    if (!BookCoverSidecarPath(path.c_str(), sidecar, sizeof(sidecar)) || access(sidecar, R_OK) != 0) return false;
    if (DecodeImageFileToL8(sidecar, max_w, max_h, out) && !out.empty()) {
        if (BookCoverLooksReal(out.width, out.height)) return true;
        DeleteBookCoverSidecar(path.c_str());  // saved by a version that took a line for a cover
    }
    out.Reset();
    return false;
}

// One book: the page edges beside the cover, redrawn only when their number or the cover's size changes.
static void RefreshPageEdges(){
    if(!s.one||!s.page_edges[0])return;
    const int shown=MlAudioIsPath(s.path)?0:one_book::PageEdges(s.shown_x10);
    for(int i=0;i<one_book::kEdges;++i){
        const auto box=one_book::PageEdge(i,s.cover_shown_w,s.cover_shown_h);
        lv_obj_set_pos(s.page_edges[i],box.x,box.y);
        lv_obj_set_size(s.page_edges[i],box.w,box.h);
        lv_obj_set_flag(s.page_edges[i],LV_OBJ_FLAG_HIDDEN,i>=shown);
    }
}
// The title on the plain card that stands in for a missing cover.
static void SetOneBookCardTitle(const std::string& title){
    if(!s.fallback||s.cover_ready)return;
    const lv_coord_t width=one_book::kCoverW-2*one_book::kCardPad, limit=one_book::kCoverH-260;
    const auto letter=lv_obj_get_style_text_letter_space(s.fallback,LV_PART_MAIN);
    const auto gap=lv_obj_get_style_text_line_space(s.fallback,LV_PART_MAIN);
    const lv_font_t* font=MlFont(MlText::Page);
    lv_point_t measured{};
    lv_text_get_size(&measured,title.c_str(),font,letter,gap,width,LV_TEXT_FLAG_NONE);
    if(measured.y>limit){
        font=MlFont(MlText::Hero);
        lv_text_get_size(&measured,title.c_str(),font,letter,gap,width,LV_TEXT_FLAG_NONE);
    }
    lv_obj_set_style_text_font(s.fallback,font,0);
    lv_obj_set_height(s.fallback,std::clamp<lv_coord_t>(measured.y,1,limit));
    lv_label_set_text(s.fallback,title.c_str());
}
// Below the title: the author and the percentage. The line about a new release takes the place of the author while it shows.
static void PlaceOneBookDetails(){
    if(!s.one||!s.title)return;
    const bool caption=!lv_obj_has_flag(s.title,LV_OBJ_FLAG_HIDDEN);
    const int y=one_book::DetailY(caption?static_cast<int>(lv_obj_get_style_height(s.title,LV_PART_MAIN)):0);
    const bool notice=s.notice&&!lv_obj_has_flag(s.notice,LV_OBJ_FLAG_HIDDEN);
    if(s.percent)lv_obj_set_y(s.percent,y);
    if(s.notice)lv_obj_set_y(s.notice,y);
    if(!s.author)return;
    if(caption){
        lv_obj_set_pos(s.author,one_book::kMargin,
                       y+(one_book::kDetailH-static_cast<int>(lv_obj_get_style_height(s.author,LV_PART_MAIN)))/2);
        lv_obj_set_width(s.author,one_book::kTitleW-one_book::kPercentW);
    }
    lv_obj_set_flag(s.author,LV_OBJ_FLAG_HIDDEN,caption&&notice);
}
// The size in which the whole title is seen, beginning with that of Classic. Only a title too long for all of them is cut.
static void SetOneBookTitle(const std::string& title){
    if(!s.title)return;
    static constexpr struct{MlText text;int lines;} kSizes[]={
        {MlText::Page,1},{MlText::Hero,2},{MlText::Title,2},{MlText::BodyBold,3}};
    const auto letter=lv_obj_get_style_text_letter_space(s.title,LV_PART_MAIN);
    const auto gap=lv_obj_get_style_text_line_space(s.title,LV_PART_MAIN);
    const lv_font_t* font=nullptr;
    lv_point_t measured{};
    int limit=1;
    for(const auto& size:kSizes){
        font=MlFont(size.text);
        limit=std::min<int>(one_book::kTitleMaxH,size.lines*font->line_height+(size.lines-1)*gap);
        lv_text_get_size(&measured,title.c_str(),font,letter,gap,one_book::kTitleW,LV_TEXT_FLAG_NONE);
        if(measured.y<=limit)break;
    }
    lv_obj_set_style_text_font(s.title,font,0);
    lv_obj_set_height(s.title,std::clamp<int>(measured.y,1,std::max(1,limit)));
    lv_label_set_text(s.title,title.c_str());
    PlaceOneBookDetails();
}
// A cover arrived: the card, with its title and author, gives way to the cover and the caption below it.
static void ShowOneBookCover(){
    if(!s.one)return;
    if(s.title)lv_obj_clear_flag(s.title,LV_OBJ_FLAG_HIDDEN);
    PlaceOneBookDetails();
    RefreshPageEdges();
}
struct CoverPin {
    std::string path;
    std::shared_ptr<RasterImage> image;
};
static CoverPin s_standby_pin, s_poweroff_pin;
static std::shared_ptr<RasterImage> SmallCoverInMemory(const std::string& path);
static bool HeroMatches(const std::string& path) {
    return s_hero.image && s_hero.path==path && s_hero.mount==SdAccessMountGeneration();
}
// Every standby mounts the card again. The cover kept for the same path is shown at once, also asleep and switched off;
// Home compares it with the card after that.
static bool HeroKept(const std::string& path) {
    return s_hero.image && s_hero.path==path;
}
// Of a cover's box only the label for "no cover" stays.
static void RemoveCoverImage(lv_obj_t* box) {
    while(box&&lv_obj_get_child_count(box)>1)lv_obj_delete(lv_obj_get_child(box,-1));
}
static void FreeCoverImage(lv_event_t* e) {
    delete static_cast<std::shared_ptr<RasterImage>*>(lv_event_get_user_data(e));
}
static bool AttachHeroImage(lv_obj_t* parent,const std::shared_ptr<RasterImage>& cached,int max_w,int max_h,bool enlarge=false) {
    if(!parent||!cached||max_w<=0||max_h<=0||cached->width<=0||cached->height<=0)return false;
    // The current book must fill its available frame even when an EPUB embeds
    // a small cover or the shared hero was warmed at a smaller resolution.
    // Keep the previous no-upscale policy for recent/standby/power-off covers.
    const int scale_limit=enlarge||parent==s.cover?4096:256;
    int scale=std::max(1,std::min({scale_limit,max_w*256/cached->width,max_h*256/cached->height}));
    // LVGL scales an image by picking single source pixels (image anti-aliasing is off at this colour depth).
    // A cover that has to shrink is averaged down once instead; one that has to grow is interpolated below.
    std::shared_ptr<RasterImage> shown=cached;
    if(scale<256){
        try{
            auto reduced=std::make_shared<RasterImage>();
            if(ScaleRasterToFit(*cached,max_w,max_h,*reduced)&&!reduced->empty()){shown=std::move(reduced);scale=256;}
        }catch(const std::bad_alloc&){}
    }
    auto* hold=new(std::nothrow) std::shared_ptr<RasterImage>(std::move(shown));
    if(!hold)return false;
    const auto& image=**hold;
    if (parent==s.cover && !s.one && image.width>=96 && image.height>=96) {
        const int w=image.width*scale/256, h=image.height*scale/256;
        // Flat bands below the book instead of a blurred full-area shadow. They begin where the cover ends.
        for (int layer=3; layer>=1; --layer) {
            auto* shadow=MlBox(parent,true);
            lv_obj_set_size(shadow,w-4+2*layer,3*layer);
            lv_obj_set_style_bg_opa(shadow,static_cast<lv_opa_t>(66-14*layer),0);
            lv_obj_set_style_radius(shadow,layer,0);
            lv_obj_align(shadow,LV_ALIGN_CENTER,2,(h+1)/2+(3*layer+1)/2);
            EpdSetContentRole(shadow,EpdContentRole::ApplicationImage);
        }
    }
    auto* obj=lv_image_create(parent);
    lv_image_set_src(obj,&image.dsc);
    lv_obj_add_event_cb(obj,FreeCoverImage,LV_EVENT_DELETE,hold);
    lv_image_set_scale(obj,scale);
    lv_image_set_antialias(obj,scale!=256);
    EpdSetContentRole(obj,EpdContentRole::Cover);
    lv_obj_clear_flag(obj,LV_OBJ_FLAG_CLICKABLE);
    lv_obj_center(obj);
    if(parent==s.cover)lv_obj_set_style_border_width(parent,0,0);  // the frame is only for the card without a cover
    if(parent==s.cover&&s.one){
        // One book: the cover stands on the bottom line, at the left. LVGL scales around the image centre, so the
        // widget is moved by half of what the scale adds.
        const int w=image.width*scale/256, h=image.height*scale/256;
        lv_obj_align(obj,LV_ALIGN_BOTTOM_LEFT,(w-image.width)/2,(image.height-h)/2);
        s.cover_shown_w=w;s.cover_shown_h=h;
    }
    return true;
}
bool HomeMinimal_AttachCachedCover(lv_obj_t* parent,const std::string& path,int max_w,int max_h) {
    return HeroMatches(path) && AttachHeroImage(parent,s_hero.image,max_w,max_h);
}
// The cover of a book that is in memory, for a page that cannot read the card. Reading on after a standby mounts the card
// again without Home looking at it, so asking for the same mount left the second sleep without a cover.
static std::shared_ptr<RasterImage> CoverInMemory(const std::string& path) {
    if(HeroKept(path))return s_hero.image;
    return SmallCoverInMemory(path);
}
void HomeMinimal_ClearStandbyCover(){s_standby_pin={};}
void HomeMinimal_ClearPowerOffCover(){s_poweroff_pin={};}
bool HomeMinimal_AttachStandbyCover(lv_obj_t* parent,const std::string& path,int max_w,int max_h) {
    HomeMinimal_ClearStandbyCover();
    const auto image=CoverInMemory(path);
    if(!AttachHeroImage(parent,image,max_w,max_h))return false;
    try{s_standby_pin={path,image};}catch(const std::bad_alloc&){}
    return true;
}
// The cover for a screen of its own, only one that is sharp enough for it.
static CoverPin SleepCoverInMemory(int max_w) {
    auto path=BookHomeSnapshotLoadLatestAbsPath();
    auto image=CoverInMemory(path);
    if(!image||image->width*3<max_w){  // an audiobook was played last, or only the small picture of Home is left
        path=LatestPath();
        image=CoverInMemory(path);
    }
    if(!image||image->width*3<max_w)return {};
    return {std::move(path),std::move(image)};
}
bool HomeMinimal_AttachSleepCover(lv_obj_t* parent,int max_w,int max_h,bool powered_off) {
    if(!powered_off)HomeMinimal_ClearStandbyCover();
    // Switched off, it is the cover that the device slept with; the power transaction clears that pin.
    const bool pinned=powered_off&&s_poweroff_pin.image&&s_poweroff_pin.image->width*3>=max_w;
    auto cover=pinned?s_poweroff_pin:SleepCoverInMemory(max_w);
    const auto& image=cover.image;
    if(!image)return false;
    // 1.8.8: the panel is filled and the cover cut evenly at two sides, unless more than kMlFillMaxCutPermille of a side
    // would go (a square cover); that one stays whole, as large as the panel allows.
    bool filled=false;
    if(MlFillsFrame(image->width,image->height,max_w,max_h)){
        try{
            auto fill=std::make_shared<RasterImage>();
            filled=MlFitToScreen(*image,max_w,max_h,*fill)&&AttachHeroImage(parent,fill,max_w,max_h,true);
        }catch(const std::bad_alloc&){filled=false;}
    }
    if(!filled&&!AttachHeroImage(parent,image,max_w,max_h,true))return false;
    ESP_LOGI(kTag,"sleep cover %dx%d filled=%d off=%d",image->width,image->height,filled?1:0,powered_off?1:0);
    if(!powered_off)s_standby_pin=std::move(cover);
    return true;
}
void HomeMinimal_PinPowerOffCover(bool from_standby){
    HomeMinimal_ClearPowerOffCover();
    try{
        const auto path=BookHomeSnapshotLoadLatestAbsPath();
        const bool alone=MonoleafSleepScreen()==MlSleepScreen::Cover;  // the cover of Home may be of another book
        if(from_standby && s_standby_pin.image && (alone || s_standby_pin.path==path))
            s_poweroff_pin=s_standby_pin;
        else if(auto cover=alone?SleepCoverInMemory(LV_HOR_RES):CoverPin{};cover.image)s_poweroff_pin=std::move(cover);
        else if(auto image=CoverInMemory(path))s_poweroff_pin={path,std::move(image)};
    }catch(const std::bad_alloc&){HomeMinimal_ClearPowerOffCover();}
}
bool HomeMinimal_AttachPoweredOffCover(lv_obj_t* parent,const std::string& path,int max_w,int max_h){
    // Retain ownership across display retries; the power transaction clears the pin.
    const auto& pin=s_poweroff_pin;
    if(pin.image&&pin.path==path&&AttachHeroImage(parent,pin.image,max_w,max_h))return true;
    return AttachHeroImage(parent,CoverInMemory(path),max_w,max_h);
}
void HomeMinimal_BookNames(const std::string& path,std::string& title,std::string& author){
    title=KnownTitle(path,&author);
    if(s_hero.path!=path)return;
    // The title that came with the cover may be the name of the file; the Library's never is.
    if(!s_hero.title.empty()&&title==TitleFromPath(path.c_str()))title=s_hero.title;
    if(author.empty())author=s_hero.author;
}
// Prefer the existing large, high-quality title font. Only fall back for long
// titles that would overflow two lines or the available Home geometry.
static void SetHomeTitle(const std::string& title) {
    if(s.one){
        SetOneBookTitle(title);
        SetOneBookCardTitle(title);
        return;
    }
    if (!s.title || s.title_width <= 0 || s.title_height_limit <= 0) return;
    const auto letter=lv_obj_get_style_text_letter_space(s.title,LV_PART_MAIN);
    const auto gap=lv_obj_get_style_text_line_space(s.title,LV_PART_MAIN);
    const lv_font_t* font=MlFont(s.minimal?MlText::Title:MlText::Page);
    lv_point_t measured{};
    const auto measure=[&] {
        lv_text_get_size(&measured,title.c_str(),font,letter,gap,s.title_width,LV_TEXT_FLAG_NONE);
        return std::min<lv_coord_t>(s.title_height_limit,
            2*static_cast<lv_coord_t>(font->line_height)+std::max<lv_coord_t>(0,gap));
    };
    auto limit=measure();
    if(measured.y>limit) {
        font=MlFont(s.minimal?MlText::BodyBold:MlText::Hero);
        limit=measure();
    }
    lv_obj_set_style_text_font(s.title,font,0);
    lv_obj_set_height(s.title,std::clamp<lv_coord_t>(measured.y,1,limit));
    lv_label_set_text(s.title,title.c_str());
}
static bool ShowCachedHero() {
    if(!HeroKept(s.path)||!s.cover||s.cover_ready)return s.cover_ready;
    if(s.title&&!s_hero.title.empty())SetHomeTitle(s_hero.title);
    if(s.author&&!s_hero.author.empty())lv_label_set_text(s.author,s_hero.author.c_str());
    if(!AttachHeroImage(s.cover,s_hero.image,s.cover_w,s.cover_h))return false;
    if(s.fallback)lv_obj_add_flag(s.fallback,LV_OBJ_FLAG_HIDDEN);
    s.cover_ready=true;
    ShowOneBookCover();
    ESP_LOGI(kTag,"hero shown");
    if(s.timer)lv_timer_ready(s.timer);  // the Library's covers are next
    return true;
}
static void ApplyCover(void* user_data) {
    std::unique_ptr<CoverResult> result(static_cast<CoverResult*>(user_data));
    if(result->gen!=s_cover_gen.load())return;
    s_pending_hero.clear();
    if(result->mount!=SdAccessMountGeneration()){
        ESP_LOGI(kTag,"hero apply gen=%u card remounted (%u -> %u), asking again",static_cast<unsigned>(result->gen),
                 result->mount,SdAccessMountGeneration());
        // Kept for a sleep or power-off before the next look; HeroMatches stays false, so Home still compares it.
        if(!result->image.empty()&&!HeroKept(result->path)){
            try{
                s_hero={result->path,result->title,result->author,result->mount,result->bytes,result->mtime,
                        std::make_shared<RasterImage>(std::move(result->image))};
            }catch(const std::bad_alloc&){}
        }
        // The card was (re)mounted while this cover was decoding, as at power-on: ask again now
        // instead of waiting for the next timer retry.
        if(s.root&&result->path==s.path&&!(s.cover_ready&&HeroMatches(s.path)))s.cover_retry_us=0;
        return;
    }
    const bool current=s.root&&result->path==s.path;
    if(current){
        // A book known to have no readable cover is not asked for again while this Home is shown.
        s.cover_retry_us=result->final?INT64_MAX:esp_timer_get_time()+10*1000000LL;
        if(s.title&&!result->title.empty())SetHomeTitle(result->title);
        if(s.author&&!result->author.empty())lv_label_set_text(s.author,result->author.c_str());
    }
    if(result->unchanged){
        if(HeroKept(result->path))s_hero.mount=result->mount;
        if(current)ShowCachedHero();
        return;
    }
    if(result->image.empty())return;
    try{
        s_hero={result->path,result->title,result->author,result->mount,result->bytes,result->mtime,
                std::make_shared<RasterImage>(std::move(result->image))};
    }catch(const std::bad_alloc&){return;}
    if(!current)return;
    if(s.cover_ready){  // the file was replaced: the cover that was kept gives way to its new one
        RemoveCoverImage(s.cover);
        s.cover_ready=false;
    }
    ShowCachedHero();
}
// At power-on the cover is often decoded before the screen takes results of workers. It is kept here and shown with
// the first picture of Home; it used to be thrown away and decoded again five seconds later.
static std::atomic<CoverResult*> s_early_cover{nullptr};
static void KeepEarlyCover(CoverResult* result){delete s_early_cover.exchange(result);}
/** UI task. */
static bool ApplyEarlyCover(){
    auto* result=s_early_cover.exchange(nullptr);
    if(result)ApplyCover(result);
    return result!=nullptr;
}
bool HomeMinimal_TakeFirstCover(int max_ms){
    const int64_t until=esp_timer_get_time()+max_ms*1000LL;
    while(s.root&&!s.path.empty()&&!s.cover_ready&&!ApplyEarlyCover()){
        // Nothing to wait for: no cover was asked for, or its task ended without one.
        if(s_pending_hero.empty()||s_hero_finished.load()>=s_pending_gen||esp_timer_get_time()>=until){
            ApplyEarlyCover();  // it may have come between the two looks
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return s.cover_ready;
}
// The book's own title and author, read after its cover is already on the screen. Kept with the cached cover even
// when a newer request was made meanwhile; labels change only when the text does.
struct HeroDetails {
    std::string path, title, author;
    unsigned mount = 0;
};
static void ApplyHeroDetails(void* user_data) {
    std::unique_ptr<HeroDetails> details(static_cast<HeroDetails*>(user_data));
    if(details->mount!=SdAccessMountGeneration())return;
    if(HeroMatches(details->path)){
        if(!details->title.empty())s_hero.title=details->title;
        if(!details->author.empty())s_hero.author=details->author;
    }
    if(!s.root||details->path!=s.path)return;
    if(s.title&&!details->title.empty()&&details->title!=lv_label_get_text(s.title))SetHomeTitle(details->title);
    if(s.author&&!details->author.empty()&&details->author!=lv_label_get_text(s.author))
        lv_label_set_text(s.author,details->author.c_str());
}
static void LoadHeroDetails(const std::string& path,unsigned mount){
    auto details=std::unique_ptr<HeroDetails>(new(std::nothrow) HeroDetails);
    if(!details)return;
    const int64_t started=esp_timer_get_time();
    {
        SdAccessTransaction transaction;
        if(!transaction||SdAccessIsQuiescing()||mount!=SdAccessMountGeneration())return;
        details->path=path;details->mount=mount;
        // The names kept for the Library are read much faster than the book is opened.
        struct stat st{};
        if(stat(path.c_str(),&st)!=0||
           !MonoleafLibrary_ReadKnownBook(path,static_cast<size_t>(st.st_size),details->title,details->author)){
            EpubDocument epub;
            if(!epub.Open(path.c_str(),false))return;
            details->title=epub.Title();details->author=epub.Author();
            epub.Close();
        }
    }
    ESP_LOGI(kTag,"hero details ok ms=%lld",static_cast<long long>((esp_timer_get_time()-started)/1000));
    // At power-on the screen may not take results yet.
    for(int i=0;i<100&&!ScreenIsUp();++i)vTaskDelay(pdMS_TO_TICKS(20));
    auto* raw=details.release();
    if(!ScreenLvAsync(ApplyHeroDetails,raw))delete raw;
}
// Warm the next Home/standby after the reader has presented its first page.
// Reuse the existing on-card cover sidecar, rather than introducing a second
// persistent cache format. Never decode the book on the UI thread.
static void RequestHero(const std::string& path,int max_w,int max_h,
                        const std::string& title={},const std::string& author={}){
    if(path.empty()||max_w<=0||max_h<=0||HeroMatches(path))return;
    // The sleep screen that is a cover needs it as large as the panel. Home scales the same picture down.
    // 1.8.8: wider than the panel, so that a 2:3 cover fills it without being enlarged (811 x 1216); within what the PNG
    // decoder gives at most.
    if(MonoleafSleepScreen()==MlSleepScreen::Cover){max_w=kMlPictureCopyW;max_h=kMlPictureCopyH;}
    const auto mount=SdAccessMountGeneration();
    const auto now=esp_timer_get_time();
    if(s_pending_hero==path&&s_pending_mount==mount&&now<s_pending_until&&
       s_hero_finished.load()<s_pending_gen){
        ESP_LOGI(kTag,"hero request skipped reason=pending left=%lldms",static_cast<long long>((s_pending_until-now)/1000));
        return;
    }
    const auto gen=s_cover_gen.fetch_add(1)+1;
    ESP_LOGI(kTag,"hero request gen=%u mount=%u %dx%d",static_cast<unsigned>(gen),mount,max_w,max_h);
    s_pending_hero=path;s_pending_mount=mount;s_pending_until=now+10*1000000LL;s_pending_gen=gen;
    const bool kept=HeroKept(path);
    const size_t kept_bytes=kept?s_hero.bytes:0;
    const int64_t kept_mtime=kept?s_hero.mtime:0;
    // Image domain, as the stock reading home does for its covers: the Storage queue is busy at power-on
    // (font install, card scan, library index), which left Home without its cover until the reader warmed it.
    const bool scheduled=TaskExecutor::Schedule([gen,path,max_w,max_h,mount,title,author,kept,kept_bytes,kept_mtime,queued=now]{
        // Every way out of this task marks the request finished, so Home can ask again on its next retry.
        struct Finished{uint32_t gen;~Finished(){
            uint32_t seen=s_hero_finished.load();
            while(seen<gen&&!s_hero_finished.compare_exchange_weak(seen,gen)){}
        }} finished{gen};
        if(gen!=s_cover_gen.load()){ESP_LOGI(kTag,"hero task gen=%u dropped (newer request)",static_cast<unsigned>(gen));return;}
        const CoverPause pause;
        const int64_t started=esp_timer_get_time();
        const char* outcome="no_cover";
        auto result=std::unique_ptr<CoverResult>(new(std::nothrow) CoverResult);
        if(!result)return;
        result->gen=gen;result->path=path;result->mount=mount;
        int64_t card_wait_us=0;
        bool details_later=false;
        {
            const int64_t card_begin=esp_timer_get_time();
            SdAccessTransaction transaction;
            card_wait_us=esp_timer_get_time()-card_begin;
            struct stat st{};
            if(!transaction)outcome="card_unavailable";
            else if(SdAccessIsQuiescing())outcome="card_quiescing";
            else if(mount!=SdAccessMountGeneration())outcome="card_remounted";
            else if(stat(path.c_str(),&st)!=0)outcome="book_missing";
            else{
                result->bytes=static_cast<size_t>(st.st_size);result->mtime=st.st_mtime;
                if(kept&&kept_bytes==result->bytes&&kept_mtime==result->mtime){
                    outcome="unchanged";
                    result->unchanged=result->final=true;
                }else if(MlAudioIsPath(path)){
                    result->title=MlAudioTitle(path);result->author=MlAudioSubtitle(path);
                    MlAudioDecodeCover(path,max_w,max_h,result->image);
                }else{
                BookInfo info;
                info.path=path;info.title=title.empty()?TitleFromPath(path.c_str()):title;info.author=author;
                info.format=DetectFormatByPath(path.c_str());
                info.file_size=static_cast<size_t>(st.st_size);info.mtime=st.st_mtime;
                result->title=info.title;result->author=info.author;
                GetListThumbnail(path.c_str(),max_w,max_h,info.file_size,info.mtime,result->image);
                // Monoleaf 1.5.8: a cover this book does not have, or one already saved at its full size, is not
                // decoded again (it was decoded at every start, twice when it failed).
                MlCoverMemoEntry memo;
                const bool remembered=result->image.empty()&&
                    MlCoverMemoFind(path,static_cast<uint64_t>(st.st_size),st.st_mtime,memo);
                bool known_missing=(remembered&&MlCoverMemoSkipDecode(memo))||
                    (result->image.empty()&&ListThumbnailUnavailable(path.c_str(),info.file_size,info.mtime));
                if(result->image.empty()&&!known_missing&&
                   (BookCoverSidecarAdequate(path.c_str(),max_w,max_h)||
                    (remembered&&memo.kind=='s'&&
                     BookCoverSidecarAdequate(path.c_str(),std::min(max_w,memo.w),std::min(max_h,memo.h))))){
                    if(LoadSavedCover(path,max_w,max_h,result->image))outcome="saved";
                }
                bool decoded=false;
                // A saved cover is shown at once; opening the book for its title and author comes after it.
                details_later=info.format==BookFormat::kEpub&&author.empty()&&!result->image.empty();
                if(details_later&&title.empty())result->title.clear();
                if(info.format==BookFormat::kEpub&&result->image.empty()&&!pause.Hit()){
                    EpubDocument epub;
                    if(epub.Open(path.c_str(),false)){
                        if(!epub.Title().empty())result->title=epub.Title();
                        if(!epub.Author().empty())result->author=epub.Author();
                        if(result->image.empty()&&!known_missing){
                            decoded=true;
                            epub.DecodeCoverImageToL8(max_w,max_h,result->image,&s_covers_paused);
                            if(!result->image.empty()){
                                if(gen==s_cover_gen.load())SaveBookCoverSidecarFromL8(path.c_str(),result->image);
                                MlCoverMemoNoteDecoded(path,static_cast<uint64_t>(st.st_size),st.st_mtime,
                                                       result->image.width,result->image.height,max_w,max_h);
                            }else if(!pause.Hit()){
                                MlCoverMemoNoteFailed(path,static_cast<uint64_t>(st.st_size),st.st_mtime,
                                                      epub.CoverHref().empty());
                                known_missing=MlCoverMemoFind(path,static_cast<uint64_t>(st.st_size),st.st_mtime,memo)&&
                                              MlCoverMemoSkipDecode(memo);
                            }
                        }
                        epub.Close();
                    }
                }
                if(result->image.empty()){
                    if(decoded||known_missing||info.format==BookFormat::kEpub){
                        // The saved cover beside the book, even when smaller than the frame (Home scales it up),
                        // without opening the book a second time.
                        if(LoadSavedCover(path,max_w,max_h,result->image))outcome="saved";
                    }else if(!pause.Hit()){
                        // The shared loader keeps the memo for other formats itself.
                        BookCoverLoader_LoadBookDetailCover(info,max_w,max_h,result->image,ThumbnailFit::Contain);
                        if(result->image.empty())
                            known_missing=ListThumbnailUnavailable(path.c_str(),info.file_size,info.mtime)||
                                (MlCoverMemoFind(path,static_cast<uint64_t>(st.st_size),st.st_mtime,memo)&&
                                 MlCoverMemoSkipDecode(memo));
                    }
                }
                if(known_missing&&result->image.empty()){
                    outcome="no_cover_known";
                    result->final=true;
                }
                if(!result->image.empty()&&gen==s_cover_gen.load())
                    CacheListThumbnail(path.c_str(),max_w,max_h,info.file_size,info.mtime,result->image);
                }
            }
        }
        if(!result->image.empty()){if(std::strcmp(outcome,"saved")!=0)outcome="ok";result->final=true;}
        else if(!result->final&&pause.Hit())outcome="paused";
        ESP_LOGI(kTag,"hero cover %s %dx%d wait=%lldms card=%lldms decode=%lldms",outcome,result->image.width,
                 result->image.height,static_cast<long long>((started-queued)/1000),
                 static_cast<long long>(card_wait_us/1000),static_cast<long long>((esp_timer_get_time()-started)/1000));
        if(gen!=s_cover_gen.load()){ESP_LOGI(kTag,"hero result gen=%u dropped (newer request)",static_cast<unsigned>(gen));return;}
        auto& cover=result->image;
        AtelierBindCover(cover.pixels.data(),cover.pixels.size(),cover.width,cover.height);
        auto* raw=result.release();
        if(!ScreenIsUp()||!ScreenLvAsync(ApplyCover,raw))KeepEarlyCover(raw);
        if(details_later&&!pause.Hit())LoadHeroDetails(path,mount);
    },TaskDomain::Image);
    if(!scheduled){s_pending_hero.clear();s_pending_until=0;ESP_LOGW(kTag,"hero request not scheduled");}
}
void HomeMinimal_PrewarmCover(const std::string& path,const std::string& title,const std::string& author){
    s_covers_paused.store(false);
    MonoleafLibrary_NoteBook(path,title,author);
    if(HomeMinimal_IsOneBook())RequestHero(path,one_book::kCoverW,one_book::kCoverH,title,author);
    else RequestHero(path,416,592,title,author);
    WarmRecentCovers(path);
}
void HomeMinimal_OnReaderAwake(const std::string& path,const std::string& title,const std::string& author){
    if(!CoverInMemory(path)&&!MlCoverMemoKnownMissing(path))HomeMinimal_PrewarmCover(path,title,author);
}
void HomeMinimal_PrepareFirstCover(){
    if(BookHomeSnapshotHomeNeverChosen())return;
    int w=416,h=592;  // Classic: as after reading
    const auto style=BookHomeSnapshotHomeStyle();
    if(style==HomeStyle::OneBook){
        w=one_book::kCoverW;h=one_book::kCoverH;
    }else if(style!=HomeStyle::Classic){
        ReadingCoverFrame(DISPLAY_CONTENT_W,DISPLAY_CONTENT_H,w,h);
        w-=4;h-=4;
    }
    RequestHero(LatestPath(),w,h);
}
static void LoadCovers(int max_w,int max_h){
    ApplyEarlyCover();
    if(s.path.empty()||(ShowCachedHero()&&HeroMatches(s.path))||esp_timer_get_time()<s.cover_retry_us)return;
    if(!HeroKept(s.path)&&MlCoverMemoKnownMissing(s.path)){
        s.cover_retry_us=INT64_MAX;  // Monoleaf 1.5.8: shows the title card
        ESP_LOGI(kTag,"hero request skipped reason=known_missing mount=%u",SdAccessMountGeneration());
        return;
    }
    s.cover_retry_us=esp_timer_get_time()+5*1000000LL;
    RequestHero(s.path,max_w,max_h);
}

/* ---------- Tự nhập .epub từ khắp thẻ nhớ ---------- */

static int s_imported_count = 0;
static int s_imported_fonts = 0;

static void ShowImportedToast(void*) {
    static char text[120];
    if (s_imported_count > 0 && s_imported_fonts > 0) {
        std::snprintf(text, sizeof(text), LangString_HOME_IMPORT_BOOKS_FONTS_FMT, s_imported_count, s_imported_fonts);
    } else if (s_imported_fonts > 0) {
        std::snprintf(text, sizeof(text), LangString_HOME_IMPORT_FONTS_FMT, s_imported_fonts);
    } else {
        std::snprintf(text, sizeof(text), LangString_HOME_IMPORT_BOOKS_FMT, s_imported_count);
    }
    ScreenShowToast(text);
}

static void OnImported(int books, int fonts) {
    // Luồng Storage → chuyển về luồng giao diện.
    s_imported_count = books;
    s_imported_fonts = fonts;
    if (!ScreenLvAsync(ShowImportedToast)) {
        ESP_LOGW(kTag, "imported %d books, %d fonts (toast not queued)", books, fonts);
    }
}

/* ---------- Tiến độ và thống kê ---------- */

static void SetProgress(int progress_x10, uint32_t seconds) {
    if (s.percent == nullptr) {
        return;
    }
    if (progress_x10 != s.shown_x10) {
        const auto percent=[](int n){return n<0?-1:std::clamp(n/10,0,100);};
        const auto fill_height=[&](int n){
            return static_cast<lv_coord_t>(static_cast<int64_t>(s.track_height)*std::clamp(n,0,1000)/1000);
        };
        const int previous=s.shown_x10;
        s.shown_x10=progress_x10;
        // Invalidate only when the visible percentage or fill geometry changes.
        if(percent(previous)!=percent(progress_x10)) {
            char text[12];
            if(progress_x10<0)std::snprintf(text,sizeof(text),"--");
            else std::snprintf(text,sizeof(text),"%d%%",percent(progress_x10));
            lv_label_set_text(s.percent,text);
        }
        const auto filled=fill_height(progress_x10);
        if(s.fill && filled!=fill_height(previous)) {
            if(s.minimal){lv_obj_set_width(s.fill,std::max<lv_coord_t>(1,filled));lv_obj_set_pos(s.fill,0,0);}
            else{lv_obj_set_height(s.fill,std::max<lv_coord_t>(1,filled));lv_obj_set_pos(s.fill,0,s.track_height-filled);}
            if(filled)lv_obj_clear_flag(s.fill,LV_OBJ_FLAG_HIDDEN);
            else lv_obj_add_flag(s.fill,LV_OBJ_FLAG_HIDDEN);
        }
        if(s.one&&one_book::PageEdges(previous)!=one_book::PageEdges(progress_x10))RefreshPageEdges();
    }
    // The displayed duration has minute precision; seconds alone cannot change it.
    const uint32_t minutes=seconds/60;
    if (minutes != s.shown_minutes && s.read_time != nullptr) {
        s.shown_minutes = minutes;
        char duration[32];
        char text[48];
        MlFormatDuration(seconds, duration, sizeof(duration));
        if(MlAudioIsPath(s.path))std::snprintf(text,sizeof(text),"%s",LangString_HOME_AUDIOBOOK);
        else if(seconds<60)std::snprintf(text,sizeof(text),"%s",LangString_HOME_UNREAD);
        else std::snprintf(text,sizeof(text),LangString_HOME_READ_DURATION_FMT,duration);
        lv_label_set_text(s.read_time, text);
    }
}

/** @brief Cập nhật tiến độ từ bộ nhớ đệm; sách chưa có thì nạp trên luồng Storage. */
static void RefreshProgress() {
    if (s.path.empty()) {
        return;
    }
    if(MlAudioIsPath(s.path)){SetProgress(MlAudioProgress(s.path),0);return;}
    BookSession::ProgressPeek peek;
    if (BookProgressCacheTryGet(s.path.c_str(), peek)) {
        SetProgress(peek.progress_x10, peek.reading_seconds);
        return;
    }
    if (esp_timer_get_time() < s_retry_at.load() || s_loading.exchange(true)) {
        return;
    }
    const std::string path = s.path;
    const bool scheduled = TaskExecutor::Schedule(
        [path]() {
            struct Guard {
                ~Guard() {
                    s_retry_at.store(esp_timer_get_time() + kProgressRetryUs);
                    s_loading.store(false);
                }
            } guard;
            SdAccessTransaction transaction;
            if (!transaction || SdAccessIsQuiescing()) {
                return;
            }
            BookProgressCacheUpsert(path.c_str(), BookSession::PeekProgress(path.c_str()));
        },
        TaskDomain::Storage);
    if (!scheduled) {
        s_retry_at.store(esp_timer_get_time() + kProgressRetryUs);
        s_loading.store(false);
        ESP_LOGE(kTag, "progress task scheduling failed");
    }
}

static void RefreshStreak() {
    if(!s.streak||(!s.one&&MlAudioIsPath(s.path)))return;
    const auto now=esp_timer_get_time();
    if(now<s.streak_refresh_us)return;
    s.streak_refresh_us=now+60*1000000LL;
    const int days=BookHomeSnapshotReadingStreak();
    if(days==s.shown_streak)return;
    s.shown_streak=days;
    if(days<=0){
        lv_obj_add_flag(s.streak,LV_OBJ_FLAG_HIDDEN);
        return;
    }
    const bool capped=days>=static_cast<int>(kBookHomeSnapshotDayCount);
    char number[24];
    std::snprintf(number,sizeof(number),capped?LangString_HOME_DAYS_CAP_FMT:LangString_HOME_DAYS_FMT,days);
    lv_label_set_text(s.streak_number,number);
    lv_label_set_text(s.streak_caption,capped?LangString_HOME_STREAK_OF:LangString_HOME_STREAK);
    lv_obj_clear_flag(s.streak,LV_OBJ_FLAG_HIDDEN);
}

// Same form as the status bar clock, and nothing while the time is not set. The label is touched once a minute only.
static void RefreshClock() {
    if(!s.clock)return;
    char text[8]="";
    const time_t now=time(nullptr);
    struct tm local={};
    if(localtime_r(&now,&local)&&local.tm_year>=2025-1900)strftime(text,sizeof(text),"%H:%M",&local);
    if(std::strcmp(lv_label_get_text(s.clock),text)!=0)lv_label_set_text(s.clock,text);
}

// A new release is only mentioned here, in one line, until its page was opened once. Never a dialog over a book.
static std::atomic<bool> s_quiet{false};  // Home is what is shown; any other page stops the daily look
static void AddNotice(lv_obj_t* parent,int x,int y,int w,int h,lv_align_t align,int inset){
    s.notice=MlWordButton(parent,"",[](lv_event_t*){
        lv_async_call([](void*){ScreenNavigateTo(SettingsScreen::CreateSoftwareUpdate);},nullptr);
    });
    lv_obj_set_pos(s.notice,x,y);lv_obj_set_size(s.notice,w,h);
    auto* label=lv_obj_get_child(s.notice,0);
    lv_obj_set_style_text_font(label,MlFont(MlText::MetaBold),0);
    lv_obj_align(label,align,inset,0);
    lv_obj_add_flag(s.notice,LV_OBJ_FLAG_HIDDEN);
}
static void RefreshNotice(){
    if(!s.notice)return;
    auto& firmware=FirmwareUpdate::GetInstance();
    const unsigned revision=firmware.NoticeRevision();
    if(revision==s.shown_notice)return;
    s.shown_notice=revision;
    const auto notice=firmware.Notice();
    const bool show=!notice.version.empty()&&!notice.opened;
    if(show){
        const auto text=LangString_HOME_UPDATE_PREFIX+MonoleafDisplayVersion(notice.version.c_str())+(s.one?LangString_HOME_UPDATE_AVAILABLE:LangString_HOME_UPDATE_OPEN);
        lv_label_set_text(lv_obj_get_child(s.notice,0),text.c_str());
    }
    lv_obj_set_flag(s.notice,LV_OBJ_FLAG_HIDDEN,!show);
    PlaceOneBookDetails();
}

static void OnTimer(lv_timer_t*) {
    if (s.root == nullptr || lv_obj_get_screen(s.root) != lv_screen_active()) {
        s_quiet.store(false);
        return;
    }
    s_quiet.store(true);
    if(s.notice)FirmwareUpdate::GetInstance().PollNotice([]{return s_quiet.load();});
    RefreshProgress();
    RefreshStreak();
    RefreshClock();
    RefreshNotice();
    ApplyEarlyCover();
    if(!(s.cover_ready&&HeroMatches(s.path))&&esp_timer_get_time()>=s.cover_retry_us)LoadCovers(s.cover_w,s.cover_h);
    if(s_recent_retry_us.load()&&esp_timer_get_time()>=s_recent_retry_us.load())LoadRecentCovers(s.recent_cover_w,s.recent_cover_h);
    // The covers of Home itself come first.
    if((s.cover_ready||s_hero_finished.load()>=s_pending_gen)&&!s_recent_pending_mask.load()&&
       !MonoleafBookGetReady(s.path))MonoleafLibrary_GetReady();
}

void HomeMinimal_GetReadyNext() {
    if (s.root != nullptr && s.timer != nullptr) lv_timer_ready(s.timer);
}

/* ---------- Dựng giao diện ---------- */

// Native panel coordinates; calibrated provisionally from the front photo.
// Unequal spacing is intentional: two gray bezel keys sit on the right.
static constexpr int kKeyCenter[3] = {70, 439, 614};
static const char* const* const kActionNames[] = {&LangString_HOME_ACTION_CONTINUE, &LangString_NAV_LIBRARY, &LangString_NAV_SETTINGS, &LangString_NAV_IMPORT};
static const char* const* const kKeyCaptions[] = {&LangString_HOME_KEY_RESUME, &LangString_HOME_KEY_LIBRARY,
                                               &LangString_HOME_KEY_SETTINGS, &LangString_NAV_IMPORT};
static constexpr int kDefaultKeys = (1 << 2) | (2 << 4);
static std::atomic<int> s_keymap{kDefaultKeys};
static std::atomic<bool> s_keymap_loaded{false};
static std::atomic<bool> s_keymap_saving{false};
static int KeyAction(int i) { return (s_keymap.load() >> (2*i)) & 3; }
static void RunHomeAction(int action) {
    switch (action) {
        case 0: if (s.path.empty()) MlOpenTab(MlTab::Library); else OnContinueClicked(nullptr); break;
        case 1: MlOpenTab(MlTab::Library); break;
        case 2: MlOpenTab(MlTab::Settings); break;
        case 3: MlOpenTab(MlTab::Transfer); break;
    }
}
static void OnHomeKeyClick(lv_event_t* e) {
    RunHomeAction(KeyAction(static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)))));
}
static void DrawHomeKey(lv_event_t* e) {
    int i = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    lv_area_t a;
    lv_obj_get_coords(lv_event_get_current_target_obj(e), &a);
    auto* layer = lv_event_get_layer(e);
    const int edge = std::min<int>(44, lv_area_get_width(&a)-6);
    const int x = (a.x1+a.x2-edge)/2, y = (a.y1+a.y2-edge)/2;
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = UiColorForeground(); d.width = 3;
    d.round_start = true; d.round_end = true;
    auto line = [&](int x1,int y1,int x2,int y2) {
        d.p1 = {x+edge*x1/32,y+edge*y1/32};
        d.p2 = {x+edge*x2/32,y+edge*y2/32};
        lv_draw_line(layer,&d);
    };
    auto box = [&](int x1,int y1,int x2,int y2) {
        line(x1,y1,x2,y1); line(x2,y1,x2,y2); line(x2,y2,x1,y2); line(x1,y2,x1,y1);
    };
    switch (KeyAction(i)) {
        case 0:
            line(2,5,9,4); line(9,4,16,8); line(16,8,23,4); line(23,4,30,5);
            line(2,5,2,26); line(30,5,30,26); line(2,26,9,25); line(9,25,16,29);
            line(16,29,23,25); line(23,25,30,26); line(16,8,16,29); break;
        case 1:
            box(3,5,9,28); box(12,3,18,28); line(21,6,26,4); line(26,4,31,26);
            line(31,26,26,28); line(26,28,21,6); break;
        case 2: {
            constexpr int p[][2]={{12,2},{20,2},{21,6},{25,7},{29,5},{32,12},{28,15},{28,18},{32,21},{28,28},{24,26},{21,27},{20,31},{12,31},{11,27},{7,26},{3,28},{0,21},{4,18},{4,14},{0,11},{4,5},{8,7},{11,6},{12,2}};
            for(unsigned j=1;j<sizeof(p)/sizeof(p[0]);++j) line(p[j-1][0],p[j-1][1],p[j][0],p[j][1]);
            constexpr int c[][2]={{16,11},{20,13},{21,17},{19,21},{14,22},{11,18},{11,14},{16,11}};
            for(unsigned j=1;j<sizeof(c)/sizeof(c[0]);++j) line(c[j-1][0],c[j-1][1],c[j][0],c[j][1]);
            break;
        }
        case 3: line(16,2,16,21); line(7,13,16,22); line(16,22,25,13);
            line(3,20,3,29); line(3,29,29,29); line(29,29,29,20); break;
    }
}
static void RefreshHomeKeys(void*) {
    for(int i=0;i<3;++i) {
        if(s.keys[i] && lv_obj_is_valid(s.keys[i])) lv_obj_invalidate(s.keys[i]);
        if(s.key_labels[i] && lv_obj_is_valid(s.key_labels[i]))
            lv_label_set_text(s.key_labels[i],*kKeyCaptions[KeyAction(i)]);
    }
}
// Three small MRU covers, independently owned; no full library scan or SD I/O on UI.
struct RecentCoverResult {
    uint32_t epoch=0; unsigned mount=0; int slot=0;
    std::string path;
    int w=0,h=0;
    size_t bytes=0;          // the book file, and
    int64_t mtime=0;
    bool unchanged = false;  // the kept cover is still the one of this file
    bool definitely_missing = false;
    RasterImage image;
    std::string title;       // the book's own; empty when it is not known
};
// The three on Home and the one that the next book pushes out of the big frame: about 110 KB.
static kept_covers::Store<RasterImage,4> s_kept_recents;
static std::shared_ptr<RasterImage> SmallCoverInMemory(const std::string& path){
    int w=0,h=0;
    RecentCoverFrame(DISPLAY_CONTENT_W,DISPLAY_CONTENT_H,w,h);
    const auto* kept=s_kept_recents.Find(path,w,h);
    return kept?kept->image:nullptr;
}
static bool RecentCoverReady(int slot) {
    return slot >= 0 && slot < 3 &&
           (s_recent_cover_ready_mask.load() & (1u << slot));
}
static void ScheduleRecentCoverRetry(int slot, uint32_t epoch, bool definitely_missing) {
    if (slot < 0 || slot >= 3 || epoch != s_recent_epoch.load() ||
        !s.root || !s.minimal || definitely_missing || RecentCoverReady(slot)) return;
    const unsigned retries = s_recent_retry_count[slot].load();
    if (retries >= kMaxRecentCoverRetries) return;
    const unsigned next = retries + 1;
    s_recent_retry_count[slot].store(next);
    const int64_t delay = kRecentCoverRetryBaseUs << (next - 1);
    s_recent_retry_us.store(esp_timer_get_time() + delay);
}
static void ScheduleRecentCoverRetry(const RecentCoverResult& result) {
    ScheduleRecentCoverRetry(result.slot, result.epoch, result.definitely_missing);
}
static bool ShowRecentCover(int i,const std::shared_ptr<RasterImage>& image){
    auto* cover=s.recent_covers[i];
    if(!cover)return false;
    RemoveCoverImage(cover);
    const bool shown=AttachHeroImage(cover,image,s.recent_cover_w,s.recent_cover_h);
    s.recent_shown[i]=shown;
    lv_obj_set_flag(s.recent_fallbacks[i],LV_OBJ_FLAG_HIDDEN,shown);
    return shown;
}
static void ApplyRecentCover(void* arg){
    std::unique_ptr<RecentCoverResult> result(static_cast<RecentCoverResult*>(arg));
    const int i=result->slot;
    if(i<0||i>=3)return;
    const bool same_epoch=result->epoch==s_recent_epoch.load();
    const bool on_home=same_epoch&&s.root&&s.minimal&&s.recent_covers[i];
    if(same_epoch)s_recent_pending_mask.fetch_and(~(1u<<i));
    if(on_home&&s.recent_names[i]&&!result->title.empty()&&result->title!=lv_label_get_text(s.recent_names[i]))
        lv_label_set_text(s.recent_names[i],result->title.c_str());
    if(result->definitely_missing){
        s_kept_recents.Forget(result->path);
        if(same_epoch)s_recent_retry_count[i].store(kMaxRecentCoverRetries);
        if(on_home&&s.recent_shown[i]){
            RemoveCoverImage(s.recent_covers[i]);
            s.recent_shown[i]=false;
            lv_obj_clear_flag(s.recent_fallbacks[i],LV_OBJ_FLAG_HIDDEN);
        }
        return;
    }
    if(result->mount!=SdAccessMountGeneration()||(result->image.empty()&&!result->unchanged)){
        ScheduleRecentCoverRetry(*result);
        return;
    }
    if(result->unchanged){
        if(on_home&&s.recent_shown[i]){
            s_recent_cover_ready_mask.fetch_or(1u<<i);
            s_recent_retry_count[i].store(0);
        }
        return;
    }
    try{
        auto image=std::make_shared<RasterImage>(std::move(result->image));
        // Kept also when Home was left meanwhile: the next one has it.
        s_kept_recents.Put(result->path,result->w,result->h,result->bytes,result->mtime,image);
        if(!on_home)return;
        if(ShowRecentCover(i,image)){
            s_recent_cover_ready_mask.fetch_or(1u<<i);
            s_recent_retry_count[i].store(0);
        }else{
            ScheduleRecentCoverRetry(*result);
        }
    }catch(const std::bad_alloc&){
        ScheduleRecentCoverRetry(*result);
    }
}
static bool LoadRecentCoverFromMemo(const std::string& path, const struct stat& st, int w, int h,
                                    RasterImage& out, bool& definitely_missing) {
    MlCoverMemoEntry memo;
    if (!MlCoverMemoFind(path, static_cast<uint64_t>(st.st_size), st.st_mtime, memo)) return false;
    if (memo.kind == 'n' || MlCoverMemoSkipDecode(memo)) {
        LoadSavedCover(path, w, h, out);
        definitely_missing = out.empty();
        return true;
    }
    if (memo.kind == 's') {
        return BookCoverSidecarAdequate(path.c_str(), std::min(w, memo.w), std::min(h, memo.h)) &&
               LoadSavedCover(path, w, h, out);
    }
    return false;
}

// Worker, with the card. `epoch` 0: for the next Home, not for the one on screen.
static void ReadRecentCover(const std::string& path,const struct stat& st,bool kept,size_t kept_bytes,int64_t kept_mtime,
                            uint32_t epoch,RecentCoverResult& result){
    const int w=result.w,h=result.h;
    const auto wanted=[epoch]{return epoch==0||epoch==s_recent_epoch.load();};
    result.bytes=static_cast<size_t>(st.st_size);result.mtime=st.st_mtime;
    if(epoch&&!MlAudioIsPath(path)){
        std::string author;
        MonoleafLibrary_ReadKnownBook(path,result.bytes,result.title,author);
    }
    if(kept&&kept_bytes==result.bytes&&kept_mtime==result.mtime){result.unchanged=true;return;}
    if(MlAudioIsPath(path)){
        const bool decoded=MlAudioDecodeCover(path,w,h,result.image);
        if(!decoded&&!SdAccessIsQuiescing())result.definitely_missing=true;
        return;
    }
    BookInfo info;info.path=path;info.title=TitleFromPath(path.c_str());info.format=DetectFormatByPath(path.c_str());
    info.file_size=result.bytes;info.mtime=st.st_mtime;
    if(!GetListThumbnail(path.c_str(),w,h,info.file_size,info.mtime,result.image)){
        if(LoadRecentCoverFromMemo(path,st,w,h,result.image,result.definitely_missing)){
            if(!result.image.empty()&&wanted())
                CacheListThumbnail(path.c_str(),w,h,info.file_size,info.mtime,result.image);
        }else if(BookCoverLoader_LoadBookDetailCover(info,w,h,result.image,ThumbnailFit::Contain)&&!result.image.empty()&&wanted()){
            CacheListThumbnail(path.c_str(),w,h,info.file_size,info.mtime,result.image);
        }
    }
    result.definitely_missing=result.image.empty()&&
        (result.definitely_missing||ListThumbnailUnavailable(path.c_str(),info.file_size,info.mtime));
}

static void LoadRecentCovers(int w,int h){
    const auto retry_us=s_recent_retry_us.load();
    if(retry_us&&esp_timer_get_time()<retry_us)return;
    s_recent_retry_us.store(0);
    const auto epoch=s_recent_epoch.load();
    const auto mount=SdAccessMountGeneration();
    for(int i=0;i<3;++i){
        const auto path=s.recent_paths[i];
        if(path.empty())continue;
        const uint32_t bit=1u<<i;
        if(RecentCoverReady(i)||s_recent_retry_count[i].load()>=kMaxRecentCoverRetries){
            s_recent_pending_mask.fetch_and(~bit);
            continue;
        }
        if(s_recent_pending_mask.load()&bit)continue;
        // A kept cover is part of the first picture of Home; the card is only asked whether the book is still the same.
        const auto* cover=s_kept_recents.Find(path,w,h);
        const bool kept=cover&&(s.recent_shown[i]||ShowRecentCover(i,cover->image));
        const size_t kept_bytes=kept?cover->bytes:0;
        const int64_t kept_mtime=kept?cover->mtime:0;
        s_recent_pending_mask.fetch_or(bit);
        const bool scheduled=TaskExecutor::Schedule([epoch,mount,i,path,w,h,kept,kept_bytes,kept_mtime]{
            struct Guard {
                uint32_t epoch;
                int slot;
                bool handed_off = false;
                bool definitely_missing = false;
                ~Guard() {
                    if(!handed_off&&epoch==s_recent_epoch.load()){
                        s_recent_pending_mask.fetch_and(~(1u<<slot));
                        if(definitely_missing){
                            s_recent_retry_count[slot].store(kMaxRecentCoverRetries);
                        }else{
                            ScheduleRecentCoverRetry(slot,epoch,false);
                        }
                    }
                }
            } guard{epoch,i};
            if(epoch!=s_recent_epoch.load()||mount!=SdAccessMountGeneration())return;
            auto result=std::unique_ptr<RecentCoverResult>(new(std::nothrow) RecentCoverResult);
            if(!result)return;
            result->epoch=epoch;result->mount=mount;result->slot=i;
            result->path=path;result->w=w;result->h=h;
            {
                SdAccessTransaction transaction;
                struct stat st{};
                if(!transaction||SdAccessIsQuiescing()||mount!=SdAccessMountGeneration())return;
                if(stat(path.c_str(),&st)!=0){
                    if(errno==ENOENT||errno==ENOTDIR)guard.definitely_missing=true;
                    return;
                }
                ReadRecentCover(path,st,kept,kept_bytes,kept_mtime,epoch,*result);
            }
            if(epoch!=s_recent_epoch.load())return;
            guard.definitely_missing=result->definitely_missing;
            auto* raw=result.release();
            if(!ScreenLvAsync(ApplyRecentCover,raw))delete raw;
            else guard.handed_off=true;
        },TaskDomain::Storage);
        if(!scheduled){
            s_recent_pending_mask.fetch_and(~bit);
            ScheduleRecentCoverRetry(i,epoch,false);
            ESP_LOGW(kTag,"recent cover task scheduling failed slot=%d",i);
        }
    }
}
// The book that is open pushes the one before it down to the recent books: its small cover is made ready now, after
// the first page is shown, instead of when Home is on screen again.
static void WarmRecentCovers(const std::string& open_path){
    if(HomeMinimal_IsClassic()||BookHomeSnapshotHomeStyle()==HomeStyle::OneBook)return;
    int w=0,h=0;
    RecentCoverFrame(DISPLAY_CONTENT_W,DISPLAY_CONTENT_H,w,h);
    std::vector<std::string> recent,missing;
    BookHomeSnapshotLoadRecentAbsPaths(recent);
    MlActivityRecent(recent);
    int n=0;
    for(const auto& path:recent){
        if(path.empty()||path==open_path)continue;
        if(n++==3)break;
        if(!s_kept_recents.Find(path,w,h)&&!MlCoverMemoKnownMissing(path))missing.push_back(path);
    }
    if(missing.empty())return;
    const auto mount=SdAccessMountGeneration();
    TaskExecutor::Schedule([missing=std::move(missing),mount,w,h]{
        const CoverPause pause;
        for(const auto& path:missing){
            if(pause.Hit())return;
            auto result=std::unique_ptr<RecentCoverResult>(new(std::nothrow) RecentCoverResult);
            if(!result)return;
            result->mount=mount;result->path=path;result->w=w;result->h=h;
            {
                SdAccessTransaction transaction;
                struct stat st{};
                if(!transaction||SdAccessIsQuiescing()||mount!=SdAccessMountGeneration())return;
                if(stat(path.c_str(),&st)!=0)continue;
                ReadRecentCover(path,st,false,0,0,0,*result);
            }
            if(result->image.empty())continue;
            auto* raw=result.release();
            if(!ScreenLvAsync(ApplyRecentCover,raw))delete raw;
        }
    },TaskDomain::Image);
}
static void OnRecentClicked(lv_event_t* e){
    const int i=static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    if(i<0||i>=3||s.recent_paths[i].empty())return;
    s_pending_open=s.recent_paths[i];
    if(lv_async_call(OpenPendingAsync,nullptr)!=LV_RESULT_OK)s_pending_open.clear();
}
static void BuildReadingHome(lv_obj_t* root,lv_coord_t width,lv_coord_t height,int& cover_w,int& cover_h){
    s.minimal=true;
    const auto X=[width](int v){return static_cast<lv_coord_t>(v*width/684);};
    const auto Y=[height](int v){return static_cast<lv_coord_t>(v*height/1216);};
    const auto pos=[&](lv_obj_t* o,int x,int y){lv_obj_set_pos(o,X(x),Y(y));};
    const auto center=[&](lv_obj_t* o){lv_obj_set_style_text_align(o,LV_TEXT_ALIGN_CENTER,0);};
    auto* brand=MlLabel(root,kMlWordmark,MlText::Hero);pos(brand,36,20);
    auto* menu=MlBox(root,false);lv_obj_set_size(menu,X(86),Y(68));pos(menu,562,8);
    lv_obj_add_flag(menu,LV_OBJ_FLAG_CLICKABLE);HapticAttachClick(menu);
    lv_obj_add_event_cb(menu,[](lv_event_t*){ScreenFrontlightShow();},LV_EVENT_CLICKED,nullptr);
    AddNotice(root,X(280),Y(8),X(272),Y(68),LV_ALIGN_RIGHT_MID,0);
    // Draw a true chevron (no font fallback dependency).
    static const lv_point_precise_t arrow[]={{0,0},{12,12},{24,0}};
    auto* chevron=lv_line_create(menu);lv_line_set_points(chevron,arrow,3);
    lv_obj_set_style_line_color(chevron,UiColorForeground(),0);lv_obj_set_style_line_width(chevron,3,0);
    lv_obj_set_style_line_rounded(chevron,true,0);lv_obj_center(chevron);lv_obj_clear_flag(chevron,LV_OBJ_FLAG_CLICKABLE);
    auto* top_rule=MlBox(root,true);lv_obj_set_size(top_rule,X(612),1);pos(top_rule,36,88);
    auto* heading=MlLabel(root,s.path.empty()?LangString_HOME_YOUR_LIBRARY:MlAudioIsPath(s.path)?LangString_HOME_CONTINUE_LISTENING:LangString_HOME_CURRENTLY_READING,MlText::Caps,X(612));pos(heading,36,110);center(heading);
    ReadingCoverFrame(width,height,cover_w,cover_h);
    s.cover=MlBox(root,false);lv_obj_set_size(s.cover,cover_w,cover_h);pos(s.cover,158,145);
    lv_obj_set_style_border_color(s.cover,UiColorForeground(),0);lv_obj_set_style_border_width(s.cover,1,0);
    lv_obj_add_flag(s.cover,LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    std::string by;
    auto fallback=s.path.empty()?std::string(LangString_HOME_ADD_FIRST_BOOK):MlAudioIsPath(s.path)?MlAudioTitle(s.path):KnownTitle(s.path,&by);
    s.fallback=MlLabel(s.cover,fallback.c_str(),MlText::Title,cover_w-X(32),LV_LABEL_LONG_WRAP);
    center(s.fallback);lv_obj_set_height(s.fallback,cover_h-Y(60));lv_obj_align(s.fallback,LV_ALIGN_CENTER,0,Y(18));
    lv_obj_add_flag(s.cover,LV_OBJ_FLAG_CLICKABLE);HapticAttachClick(s.cover);
    lv_obj_add_event_cb(s.cover,s.path.empty()?OnLibraryClicked:OnContinueClicked,LV_EVENT_CLICKED,nullptr);
    s.title_width=X(612);s.title_height_limit=Y(84);
    s.title=MlLabel(root,"",MlText::Title,s.title_width,LV_LABEL_LONG_DOT);pos(s.title,36,685);center(s.title);
    SetHomeTitle(s.path.empty()?LangString_HOME_QUIET_READING:fallback);
    s.author=MlLabel(root,by.c_str(),MlText::Meta,X(612),LV_LABEL_LONG_DOT);pos(s.author,36,775);center(s.author);
    if(MlAudioIsPath(s.path))lv_label_set_text(s.author,MlAudioSubtitle(s.path).c_str());
    if(!s.path.empty()){
        auto* track=MlBox(root,false);s.track_height=X(430);
        lv_obj_set_size(track,s.track_height,Y(5));pos(track,90,825);
        lv_obj_set_style_bg_color(track,lv_color_hex(0xb0b0b0),0);EpdSetContentRole(track,EpdContentRole::ApplicationImage);
        s.fill=MlBox(track,true);lv_obj_set_size(s.fill,1,Y(5));lv_obj_add_flag(s.fill,LV_OBJ_FLAG_HIDDEN);
        s.percent=MlLabel(root,"--",MlText::MetaBold,X(86));pos(s.percent,540,810);
    }
    auto* divider=MlBox(root,true);lv_obj_set_size(divider,X(612),1);pos(divider,36,854);
    auto* recent=MlLabel(root,LangString_HOME_RECENT_BOOKS,MlText::Caps,X(360));pos(recent,36,867);
    auto* all=MlBox(root,false);lv_obj_set_size(all,X(190),Y(48));pos(all,458,856);  // below the line
    auto* all_text=MlLabel(all,LangString_HOME_ALL_BOOKS,MlText::MetaBold);lv_obj_align(all_text,LV_ALIGN_RIGHT_MID,0,0);
    lv_obj_add_flag(all,LV_OBJ_FLAG_CLICKABLE);HapticAttachClick(all);
    lv_obj_add_event_cb(all,OnLibraryClicked,LV_EVENT_CLICKED,nullptr);
    std::vector<std::string> recent_paths;BookHomeSnapshotLoadRecentAbsPaths(recent_paths);
    MlActivityRecent(recent_paths);
    int n=0;
    for(const auto& path:recent_paths){
        if(path.empty()||path==s.path||n>=3)continue;
        if(std::find(s.recent_paths,s.recent_paths+n,path)!=s.recent_paths+n)continue;
        const int i=n++;s.recent_paths[i]=path;
        const int x=36+i*210;
        auto* card=MlBox(root,false);lv_obj_set_size(card,X(192),Y(284));pos(card,x,922);
        auto* thumb=MlBox(card,false);s.recent_covers[i]=thumb;
        lv_obj_set_size(thumb,X(144),Y(204));lv_obj_align(thumb,LV_ALIGN_TOP_MID,0,0);
        lv_obj_set_style_border_width(thumb,1,0);lv_obj_set_style_border_color(thumb,UiColorForeground(),0);
        auto* placeholder=MlLabel(thumb,MlAudioIsPath(path)?LangString_HOME_AUDIO_SHORT:LangString_HOME_BOOK_SHORT,MlText::Caps);s.recent_fallbacks[i]=placeholder;lv_obj_center(placeholder);
        const auto name=MlAudioIsPath(path)?std::string(LangString_LIBRARY_AUDIO)+" · "+MlAudioTitle(path):KnownTitle(path);
        auto* label=s.recent_names[i]=MlLabel(card,name.c_str(),MlText::Meta,X(192),LV_LABEL_LONG_DOT);
        lv_obj_set_height(label,Y(60));lv_obj_set_pos(label,0,Y(214));center(label);
        lv_obj_add_flag(card,LV_OBJ_FLAG_CLICKABLE);HapticAttachClick(card);
        lv_obj_add_event_cb(card,OnRecentClicked,LV_EVENT_CLICKED,reinterpret_cast<void*>(static_cast<intptr_t>(i)));
    }
    RecentCoverFrame(width,height,s.recent_cover_w,s.recent_cover_h);
    if(!n){
        auto* empty=MlLabel(root,LangString_HOME_RECENT_EMPTY,MlText::Meta,X(612),LV_LABEL_LONG_WRAP);
        pos(empty,36,937);center(empty);
        if(s.path.empty()){
            auto* add=MlPillButton(root,LangString_HOME_IMPORT_BOOKS,false,40,[](lv_event_t*){MlOpenTab(MlTab::Transfer);});
            lv_obj_set_width(add,X(280));pos(add,202,1020);
        }
    }else LoadRecentCovers(s.recent_cover_w,s.recent_cover_h);
}
// One book: the time, the current cover as large as the panel allows, how much is left of it, and three words that do
// the same as the front keys under them. Quick settings open with a swipe down from the top.
static void BuildOneBook(lv_obj_t* root,int& cover_w,int& cover_h){
    using namespace one_book;
    s.one=true;
    cover_w=kCoverW+4;cover_h=kCoverH+4;  // HomeMinimal_Build takes 4 px off for the frame of the other styles
    s.cover_shown_w=kCoverW;s.cover_shown_h=kCoverH;
    const bool audio=MlAudioIsPath(s.path);
    std::string by;
    const auto title=s.path.empty()?std::string(LangString_HOME_ADD_FIRST_BOOK):audio?MlAudioTitle(s.path):KnownTitle(s.path,&by);
    s.cover=MlBox(root,false);
    lv_obj_set_size(s.cover,kCoverW,kCoverH);lv_obj_set_pos(s.cover,kMargin,kCoverY);
    lv_obj_set_style_border_color(s.cover,UiColorForeground(),0);lv_obj_set_style_border_width(s.cover,3,0);
    lv_obj_add_flag(s.cover,LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    s.fallback=MlLabel(s.cover,"",MlText::Page,kCoverW-2*kCardPad,LV_LABEL_LONG_DOT);
    lv_obj_set_pos(s.fallback,kCardPad-3,84);  // inside the card's 3 px border
    lv_obj_add_flag(s.cover,LV_OBJ_FLAG_CLICKABLE);HapticAttachClick(s.cover);
    lv_obj_add_event_cb(s.cover,s.path.empty()?OnImportClicked:OnContinueClicked,LV_EVENT_CLICKED,nullptr);
    s.title=MlLabel(root,"",MlText::Page,kTitleW,LV_LABEL_LONG_DOT);
    lv_obj_set_pos(s.title,kMargin,kCaptionY);lv_obj_add_flag(s.title,LV_OBJ_FLAG_HIDDEN);
    s.author=MlLabel(root,s.path.empty()?LangString_HOME_TAP_IMPORT:audio?MlAudioSubtitle(s.path).c_str():by.c_str(),MlText::Body,
                     kCoverW-2*kCardPad,LV_LABEL_LONG_DOT);
    const auto line=lv_font_get_line_height(MlFont(MlText::Body));
    lv_obj_set_height(s.author,line);
    lv_obj_set_pos(s.author,kMargin+kCardPad,kCoverY+kCoverH-kCardPad-line);
    SetHomeTitle(title);
    s.clock=MlLabel(root,"",MlText::Body,kClockW);
    lv_obj_set_height(s.clock,line);lv_obj_set_pos(s.clock,kMargin,kClockY);
    RefreshClock();
    // As in Classic, at the right of the clock's line; hidden while there is no streak.
    s.streak=MlRow(root,4);
    lv_obj_set_height(s.streak,line);lv_obj_align(s.streak,LV_ALIGN_TOP_RIGHT,-kMargin,kClockY);
    s.streak_number=MlLabel(s.streak,"",MlText::MetaBold);
    s.streak_caption=MlLabel(s.streak,LangString_HOME_STREAK,MlText::Meta);
    lv_obj_add_flag(s.streak,LV_OBJ_FLAG_HIDDEN);
    AddNotice(root,0,DetailY(0),kPanelW-kMargin-kPercentW,kNoticeH,LV_ALIGN_LEFT_MID,kMargin);
    for(int i=0;i<3;++i){
        const Box place=KeyWord(i);
        auto* word=MlBox(root,false);
        lv_obj_set_pos(word,place.x,place.y);lv_obj_set_size(word,place.w,place.h);
        lv_obj_set_style_bg_opa(word,LV_OPA_TRANSP,0);
        s.key_labels[i]=MlLabel(word,*kKeyCaptions[KeyAction(i)],MlText::Body);  // follows RefreshHomeKeys
        lv_obj_align(s.key_labels[i],i==0?LV_ALIGN_LEFT_MID:i==1?LV_ALIGN_CENTER:LV_ALIGN_RIGHT_MID,
                     i==0?kMargin:i==1?0:-kMargin,0);
        lv_obj_add_flag(word,LV_OBJ_FLAG_CLICKABLE);HapticAttachClick(word);
        lv_obj_add_event_cb(word,OnHomeKeyClick,LV_EVENT_CLICKED,reinterpret_cast<void*>(static_cast<intptr_t>(i)));
    }
    if(s.path.empty())return;
    s.percent=MlLabel(root,"--",MlText::HeroLight,kPercentW);
    lv_obj_set_pos(s.percent,kPanelW-kMargin-kPercentW,DetailY(0));
    lv_obj_set_style_text_align(s.percent,LV_TEXT_ALIGN_RIGHT,0);
    for(auto*& edge:s.page_edges)edge=MlBox(root,true);
    RefreshPageEdges();
}
static void BuildAtelier(lv_obj_t* root,lv_coord_t width,lv_coord_t height,int& cover_w,int& cover_h) {
    const auto X=[width](int v){return static_cast<lv_coord_t>(v*width/684);};
    const auto Y=[height](int v){return static_cast<lv_coord_t>(v*height/1150);};
    const auto pos=[&](lv_obj_t* o,int x,int y){lv_obj_set_pos(o,X(x),Y(y));};
    // Fixed composition in native portrait coordinates, below the real status bar.
    MlAtelierArt(root,false,Y(740));
    MlAtelierSun(root,X(232),Y(32));
    auto* wordmark=MlLabel(root,kMlWordmark,MlText::Hero);
    pos(wordmark,38,8);
    cover_w=X(420); cover_h=Y(596);
    s.cover=MlBox(root,false);
    lv_obj_set_size(s.cover,cover_w,cover_h); pos(s.cover,38,91);
    lv_obj_add_flag(s.cover,LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    lv_obj_set_style_bg_opa(s.cover, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s.cover,0,0);
    std::string by;
    auto title=s.path.empty()?std::string(kMlWordmark):MlAudioIsPath(s.path)?MlAudioTitle(s.path):KnownTitle(s.path,&by);
    s.fallback=MlLabel(s.cover,title.c_str(),MlText::Hero,cover_w-X(36),LV_LABEL_LONG_WRAP);
    lv_obj_set_pos(s.fallback,X(18),Y(40)); lv_obj_set_height(s.fallback,cover_h-Y(80));
    lv_obj_set_style_bg_color(s.fallback, UiColorBackground(), 0);
    lv_obj_set_style_bg_opa(s.fallback, LV_OPA_COVER, 0);
    lv_obj_add_flag(s.cover,LV_OBJ_FLAG_CLICKABLE); HapticAttachClick(s.cover);
    lv_obj_add_event_cb(s.cover,s.path.empty()?OnLibraryClicked:OnContinueClicked,LV_EVENT_CLICKED,nullptr);
    auto* track=MlBox(root,false); s.track_height=Y(305);
    lv_obj_set_size(track,X(6),s.track_height); pos(track,491,356);
    lv_obj_set_style_bg_color(track,lv_color_hex(0xb0b0b0),0);
    lv_obj_set_style_radius(track, LV_RADIUS_CIRCLE, 0);
    EpdSetContentRole(track,EpdContentRole::ApplicationImage);
    s.fill=MlBox(track,true); lv_obj_set_size(s.fill,X(6),1); lv_obj_set_style_radius(s.fill,LV_RADIUS_CIRCLE,0); lv_obj_add_flag(s.fill,LV_OBJ_FLAG_HIDDEN);
    auto* state=MlLabel(root,s.path.empty()?LangString_NAV_LIBRARY:MlAudioIsPath(s.path)?LangString_HOME_LISTENING:LangString_HOME_READING,MlText::Meta,X(160));
    pos(state,514,382); lv_obj_set_style_text_letter_space(state,1,0);
    auto* progress_rule=MlBox(root,true);lv_obj_set_size(progress_rule,X(28),2);pos(progress_rule,514,421);
    s.percent=MlLabel(root,"--",MlText::HeroLight,X(154)); pos(s.percent,514,448);
    s.read_time=MlLabel(root,"",MlText::Meta,X(152),LV_LABEL_LONG_WRAP); pos(s.read_time,514,532);
    s.author=MlLabel(root,"",MlText::Meta,X(608),LV_LABEL_LONG_DOT); pos(s.author,38,719);
    AddNotice(root,X(470),Y(634),X(214),Y(76),LV_ALIGN_LEFT_MID,X(24));
    lv_obj_set_style_text_letter_space(s.author,2,0);
    if(MlAudioIsPath(s.path))lv_label_set_text(s.author,MlAudioSubtitle(s.path).c_str());
    // Flow with the actual title height: a short title must not reserve two lines.
    // The bounded two-line title keeps the content clear of the fixed front keys.
    auto* book_info=MlColumn(root,4);
    lv_obj_set_width(book_info,X(608));
    pos(book_info,38,763);
    s.title_width=X(608);
    s.title_height_limit=Y(150);
    s.title=MlLabel(book_info,"",MlText::Page,s.title_width,LV_LABEL_LONG_DOT);
    SetHomeTitle(s.path.empty()?LangString_HOME_YOUR_FIRST_BOOK:title);
    auto* divider=MlBox(book_info,true);
    lv_obj_set_size(divider,X(30),2);
    MlLabel(book_info,s.path.empty()?LangString_HOME_ADD_BOOK_STARTED:MlAudioIsPath(s.path)?LangString_HOME_TAP_LISTEN:LangString_HOME_TAP_CONTINUE,MlText::Meta,X(608),LV_LABEL_LONG_WRAP);
    s.streak=MlRow(book_info,4);
    s.streak_number=MlLabel(s.streak,"",MlText::MetaBold);
    s.streak_caption=MlLabel(s.streak,LangString_HOME_STREAK,MlText::Meta);
    lv_obj_add_flag(s.streak,LV_OBJ_FLAG_HIDDEN);
    for(int i=0;i<3;++i) {
        auto* key=MlBox(root,false); s.keys[i]=key;
        const int kw=96;
        lv_obj_set_size(key,X(kw),Y(64)); pos(key,kKeyCenter[i]-kw/2,1018);
        lv_obj_set_style_bg_opa(key,LV_OPA_TRANSP,0);
        lv_obj_add_flag(key,LV_OBJ_FLAG_CLICKABLE); HapticAttachClick(key);
        auto* arg=reinterpret_cast<void*>(static_cast<intptr_t>(i));
        lv_obj_add_event_cb(key,DrawHomeKey,LV_EVENT_DRAW_MAIN,arg);
        lv_obj_add_event_cb(key,OnHomeKeyClick,LV_EVENT_CLICKED,arg);
        // Latest approved reference shows captions. Keep the icon centers
        // on the hardware axes; clamp caption bounds at the screen edges.
        constexpr int label_w=132;
        const int label_x=kKeyCenter[i]-label_w/2;
        auto* label=MlLabel(root,*kKeyCaptions[KeyAction(i)],MlText::Meta,X(label_w),LV_LABEL_LONG_DOT);
        s.key_labels[i]=label;
        pos(label,label_x,1088);
        lv_obj_set_style_text_align(label,LV_TEXT_ALIGN_CENTER,0);
        lv_obj_add_flag(label,LV_OBJ_FLAG_CLICKABLE);
        HapticAttachClick(label);
        lv_obj_add_event_cb(label,OnHomeKeyClick,LV_EVENT_CLICKED,arg);
    }
}
bool HomeMinimal_HandleBottomKey(int index) {
    if(index<0||index>2||!s.root||lv_obj_get_screen(s.root)!=lv_screen_active()) return false;
    RunHomeAction(KeyAction(index)); return true;
}

// Only the Home short-press assignments are overridden. Existing upstream
// bindings retain control of side keys, long presses and all other screens.
static int s_key_draft=kDefaultKeys;
static lv_obj_t* s_key_section=nullptr;
static lv_obj_t* s_key_labels[3]={};
static lv_timer_t* s_key_save=nullptr;  // a choice that is not stored yet
static void RefreshDraft() {
    for(int i=0;i<3;++i) if(s_key_labels[i]) lv_label_set_text(s_key_labels[i],*kActionNames[(s_key_draft>>(2*i))&3]);
}
static void DraftFromStored() {
    if(s_key_save||s_keymap_saving.load()) return;  // the draft is newer
    s_key_draft=s_keymap.load(); RefreshDraft();
}
// Home and Settings > Buttons need it; the second one can be opened from a book before Home was ever built.
static void LoadKeymap() {
    if(s_keymap_loaded.load()) return;
    TaskExecutor::Schedule([] {
        Settings prefs("monoleaf",false);
        s_keymap.store(std::clamp<int>(prefs.GetInt("atelier_keys",kDefaultKeys),0,63));
        s_keymap_loaded.store(true);
        ScreenLvAsync([](void*) {RefreshHomeKeys(nullptr);DraftFromStored();});
    },TaskDomain::Storage);
}
static void KeysNotSaved() {
    if(!s_key_save) {s_key_draft=s_keymap.load();RefreshDraft();}
    ScreenShowToast(LangString_HOME_SAVE_KEYS_FAILED);
}
static void SaveKeyDraft(lv_timer_t*) {
    if(s_keymap_saving.exchange(true)) return;  // one is being stored: the timer comes back
    if(s_key_save) lv_timer_delete(s_key_save);
    s_key_save=nullptr;
    const int draft=s_key_draft;
    if(draft==s_keymap.load()) {s_keymap_saving.store(false);return;}
    if(!TaskExecutor::Schedule([draft] {
        struct Completion{~Completion(){s_keymap_saving.store(false);}} completion;
        Settings prefs("monoleaf",true);
        const bool ok=prefs.SetInt("atelier_keys",draft)&&prefs.Commit();
        if(ok) s_keymap.store(draft);
        ScreenLvAsync([](void* arg){
            RefreshHomeKeys(nullptr);
            if(!arg) KeysNotSaved();
        },reinterpret_cast<void*>(static_cast<intptr_t>(ok)));
    },TaskDomain::Storage)) {s_keymap_saving.store(false);KeysNotSaved();}
}
static void KeyCycle(lv_event_t* e) {
    if(!s_keymap_loaded.load()) {ScreenShowToast(LangString_COMMON_BUSY_RETRY);return;}
    DraftFromStored();
    const int i=static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    const int next=(((s_key_draft>>(2*i))&3)+1)&3;
    s_key_draft=(s_key_draft&~(3<<(2*i)))|(next<<(2*i)); RefreshDraft();
    // Going through the choices is one write to NVS, when the taps have stopped or the page is left.
    if(s_key_save) lv_timer_reset(s_key_save);
    else s_key_save=lv_timer_create(SaveKeyDraft,1000,nullptr);
    if(!s_key_save) SaveKeyDraft(nullptr);
}
// Settings > Buttons: what the three front keys open on Home.
void HomeMinimal_BuildKeyRows(lv_obj_t* page) {
    LoadKeymap();
    DraftFromStored();
    auto* section=SettingsCreateSection(page,LangString_SETTINGS_FRONT_KEYS_HOME);
    s_key_section=section;
    auto* group=SettingsCreateListGroup(section);
    const char* keys[]={LangString_SETTINGS_KEY_HOME_KEY,LangString_SETTINGS_KEY_BOTTOM_PREVIOUS_KEY,
        LangString_SETTINGS_KEY_BOTTOM_NEXT_KEY};
    for(int i=0;i<3;++i) {
        auto* row=SettingsCreateListRow(group,keys[i],*kActionNames[(s_key_draft>>(2*i))&3],KeyCycle,i,false);
        s_key_labels[i]=lv_obj_get_child(row,1);
    }
    SettingsCreateSectionHint(section,LangString_SETTINGS_FRONT_KEYS_HINT);
    lv_obj_add_event_cb(section,[](lv_event_t* e){
        if(lv_event_get_target_obj(e)!=s_key_section) return;
        s_key_section=nullptr;
        for(auto& label:s_key_labels) label=nullptr;
        if(s_key_save) SaveKeyDraft(nullptr);
    },LV_EVENT_DELETE,nullptr);
}

// 1.8.8: the digest of the whole file for books opened only briefly (see SdDataCompleteBookRecords). It reads up to 8 MB
// of a book, so it waits for a quiet Home and stops when a book is opened or the card is put away. Cleanup queue: neither
// the covers (Image) nor the settings (Storage) wait for it.
static void CompleteBookRecordsSoon(){
    const uint32_t pauses=s_cover_pauses.load();
    TaskExecutor::Schedule([pauses]{
        const auto stop=[pauses]{return pauses!=s_cover_pauses.load()||s_covers_paused.load();};
        // 1.9.0: which books the card has a record of. This was read on the Storage queue right after each wake, and the
        // Library, which lists its books on that queue, waited for it. Once for a card; it returns at once after that.
        if(stop())return;
        SdDataLearnBookSizes();
        SdDataCompleteBookRecords(stop);
    },TaskDomain::Cleanup);
}
static lv_timer_t* s_records_timer=nullptr;
static void CompleteBookRecordsLater(){
    if(s_records_timer){lv_timer_reset(s_records_timer);return;}
    s_records_timer=lv_timer_create([](lv_timer_t* timer){
        s_records_timer=nullptr;
        lv_timer_delete(timer);
        CompleteBookRecordsSoon();
    },5000,nullptr);
}
static void InstallFontsOnce() {
    const unsigned generation = SdAccessMountGeneration();
    if (generation != 0 && generation == s_fonts_checked_generation) {
        return;
    }
    s_fonts_checked_generation = generation;
    // Monoleaf 1.5.8: also choose the reading font's fallbacks here, off the UI thread, so the first book open
    // after start-up does not list fonts_ttf and read font tables while the reader waits.
    char reading_font[SD_FILE_PATH_CAPACITY] = {};
    if (BookReaderPrefsFontSize() <= 0 || !BookReaderPrefsFontFullPath(reading_font, sizeof(reading_font))) {
        reading_font[0] = '\0';
    }
    const std::string reading_path = reading_font;
    if (!TaskExecutor::Schedule(
            [reading_path] {
                MlInstallBundledFonts();
                if (!reading_path.empty()) {
                    MlPrewarmReaderFallbacks(reading_path.c_str());
                }
            },
            TaskDomain::Storage)) {
        s_fonts_checked_generation = 0;
    }
}

// Once after a start, when Home had the time to be drawn: the first page of the settings then has its letters in memory.
static void WarmLettersOnce() {
    static bool asked = false;
    if (std::exchange(asked, true)) {
        return;
    }
    auto* timer = lv_timer_create([](lv_timer_t*) { TaskExecutor::Schedule(UiFontWarmLetters, TaskDomain::Image); }, 1000,
                                  nullptr);
    if (timer) {
        lv_timer_set_repeat_count(timer, 1);
    }
}

static UiPageLifecycle s_page;  // tells when the device goes to sleep

void HomeMinimal_Build(lv_obj_t* screen, lv_coord_t status_height) {
    HomeMinimal_Stop();
    s_covers_paused.store(false);
    CompleteBookRecordsLater();
    BindingDispatchSetHomeShortcutHandler(HomeMinimal_HandleBottomKey);
    const lv_coord_t width = LV_HOR_RES;
    const lv_coord_t height = LV_VER_RES - status_height;
    s.root = MlBox(screen, false);
    lv_obj_set_pos(s.root, 0, status_height);
    lv_obj_set_size(s.root, width, height);

    lv_obj_add_event_cb(
        s.root,
        [](lv_event_t* e) {
            if (lv_event_get_target(e) == s.root) {
                HomeMinimal_Stop();
            }
        },
        LV_EVENT_DELETE, nullptr);

    UiPageHooks hooks;
    hooks.power = [](UiPagePowerEvent event) {
        if (event == UiPagePowerEvent::PauseImages || event == UiPagePowerEvent::PauseApplications) {
            MonoleafLibrary_StopGettingReady();
        } else if (event == UiPagePowerEvent::FinishResume && s.timer) {
            lv_timer_ready(s.timer);  // awake: get ready again without waiting for the next second
        }
    };
    s_page.Bind(s.root, hooks);

    s.path = LatestPath();

    int cover_w=0,cover_h=0;
    if(HomeMinimal_IsOneBook())BuildOneBook(s.root,cover_w,cover_h);
    else if(status_height==0)BuildReadingHome(s.root,width,height,cover_w,cover_h);
    else BuildAtelier(s.root,width,height,cover_w,cover_h);
    s.cover_w=cover_w-4;s.cover_h=cover_h-4;
    LoadCovers(s.cover_w,s.cover_h);
    RefreshProgress();
    RefreshStreak();
    RefreshNotice();
    LoadKeymap();
    InstallFontsOnce();
    WarmLettersOnce();
    // Mỗi lần về trang chủ (tối đa 15 giây một lần, và ngay khi thẻ vừa gắn lại / vừa rút khỏi máy tính):
    // tìm .epub và phông chữ ở mọi thư mục trên thẻ và đưa vào đúng chỗ.
    MonoleafScheduleEpubImport(15000, OnImported);
    s.timer = lv_timer_create(OnTimer, kRefreshMs, nullptr);
    if(s.cover_ready)lv_timer_ready(s.timer);  // nothing to wait for before the Library's covers
    frame_hold::SetWhole(s.path.empty()||s.cover_ready);
    ESP_LOGI(kTag, "built has_recent=%d", !s.path.empty());
}

void HomeMinimal_OnStyleChanged() {
    // The styles show the cover at different sizes: the shared cover is decoded again instead of being stretched.
    s_hero=HeroCache{};
    s_pending_hero.clear();
    s_cover_gen.fetch_add(1);
}

void HomeMinimal_OnSleepScreenChanged() {
    if(MonoleafSleepScreen()!=MlSleepScreen::Cover)return;  // a cover that is larger than Home needs is no harm
    const auto path=LatestPath();
    if(path.empty())return;
    std::string author;
    const auto title=KnownTitle(path,&author);
    HomeMinimal_OnStyleChanged();
    s_covers_paused.store(false);
    RequestHero(path,DISPLAY_WIDTH,DISPLAY_HEIGHT,title,author);
}

void HomeMinimal_Stop() {
    s_recent_epoch.fetch_add(1);
    s_recent_pending_mask.store(0);
    s_recent_retry_us.store(0);
    s_recent_cover_ready_mask.store(0);
    for(int i=0;i<3;++i)s_recent_retry_count[i].store(0);
    BindingDispatchSetHomeShortcutHandler(nullptr);
    s_quiet.store(false);
    MonoleafLibrary_StopGettingReady();
    if (s.timer != nullptr) {
        lv_timer_delete(s.timer);
    }
    s = HomeUi{};
}

bool HomeMinimal_OnVkKey(const char* key) {
    if(!key)return false;
    if(!std::strcmp(key,"vk_home"))return HomeMinimal_HandleBottomKey(0);
    if(!std::strcmp(key,"vk_prev"))return HomeMinimal_HandleBottomKey(1);
    if(!std::strcmp(key,"vk_next"))return HomeMinimal_HandleBottomKey(2);
    return false;
}

bool HomeMinimal_OnPageKey(const char* key, bool long_press) {
    if (long_press) {
        return true;
    }
    return HomeMinimal_OnVkKey(key);
}

