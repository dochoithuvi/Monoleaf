/**
 * @file monoleaf_library.cc
 * @brief Monoleaf: library list screen.
 *
 * The list is read from metalio/e-ink/books on the Storage task (recently read first, then by title) and shown four
 * books per page. Page keys and the ‹ › buttons turn pages; tapping a book opens it.
 */
#include "ui/home/monoleaf_library.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>
#include "business/reader/epub_document.h"
#include "business/reader/book_cover_sidecar.h"
#include "business/reader/list_thumbnail_cache.h"
#include "infra/image/raster_image.h"
#include "ui/common/drawing/rendering/epd_content_policy.h"
#include <memory>
#include <new>
#include <string>
#include <vector>
#include <esp_log.h>
#include <esp_timer.h>
#include "boards/common/storage/sd_access.h"
#include "business/reader/book_home_snapshot.h"
#include "business/reader/book_library.h"
#include "business/reader/monoleaf_library_groups.h"
#include "business/reader/book_progress_cache.h"
#include "business/reader/book_session.h"
#include "infra/storage/sd_paths.h"
#include "sysmgmt/tasks/task_executor.h"
#include "ui/apps/book/book_screen.h"
#include "ui/common/drawing/font/font_awesome.h"
#include "ui/common/drawing/ui_theme.h"
#include "ui/common/runtime/haptic_feedback.h"
#include "ui/common/runtime/input/vk_key_handler.h"
#include "ui/common/runtime/lvgl/ui_dispatch.h"
#include "ui/common/runtime/screen_common_nav.h"
#include "ui/common/widgets/screen_common.h"
#include "ui/common/widgets/screen_keyboard.h"
#include "ui/home/monoleaf_ui.h"

LV_FONT_DECLARE(font_awesome_30_1);

static constexpr const char* kTag = "MlLibrary";
static constexpr const char* kScreenName = "ml_library";
static constexpr int kPerPage = 4;
static constexpr int kMaxBooks = 2000;

namespace {

struct Book {
    std::string path;
    std::string title;
    std::string author;
    bool indexed = false;
    // Screen-local progress survives eviction from the shared 64-book cache.
    int progress_x10 = -2;
};

struct RowUi {
    lv_obj_t* row = nullptr;
    lv_obj_t* cover = nullptr;
    lv_obj_t* author = nullptr;
    lv_obj_t* title = nullptr;
    lv_obj_t* sub = nullptr;
    lv_obj_t* progress = nullptr;
    lv_obj_t* status = nullptr;      // "45%", "Xong", "Mới"
    lv_obj_t* resume = nullptr;      // "Tiếp tục" pill (first book only)
    int shown = -3;
};

struct LibraryUi {
    lv_obj_t* screen = nullptr;
    lv_obj_t* subtitle = nullptr;
    lv_obj_t* page_label = nullptr;
    lv_obj_t* empty = nullptr;
    RowUi rows[kPerPage];
    std::vector<Book> books;
    std::vector<Book> all;
    std::string query, draft;
    lv_obj_t* tabs[3] = {};
    lv_obj_t* search_panel = nullptr;
    lv_obj_t* search_keyboard = nullptr;
    lv_obj_t* search_text = nullptr;
    int filter = 0;
    std::vector<ml_library::Group> groups;
    std::string group_key, group_label;
    int group_page = 0;
    lv_obj_t* group_back = nullptr;
    bool indexing = false;
    size_t index_pos = 0;
    std::string latest;   // most recently read book
    int page = 0;
    bool loaded = false;
    int reading_count = 0;
    int shown_books = -1, shown_reading = -1;
    lv_timer_t* timer = nullptr;
};

}  // namespace

static LibraryUi s;
static std::atomic<uint32_t> s_generation{0};
static std::atomic<uint32_t> s_cover_epoch{0};
static std::atomic<bool> s_progress_loading{false};
static std::string s_pending_open;

/* ---------- Scanning (Storage task) ---------- */

static std::string Lower(std::string text) {
    for (auto& ch : text) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return text;
}

static void Walk(const std::string& dir, int depth, std::vector<Book>& out) {
    if (depth > 6 || SdAccessIsQuiescing() || static_cast<int>(out.size()) >= kMaxBooks) {
        return;
    }
    DIR* d = opendir(dir.c_str());
    if (d == nullptr) {
        return;
    }
    while (dirent* entry = readdir(d)) {
        const char* name = entry->d_name;
        if (SdAccessIsQuiescing() || static_cast<int>(out.size()) >= kMaxBooks) break;
        if (name[0] == '.' || name[0] == '
            out.push_back({full, TitleFromPath(full.c_str())});
        }
    }
    closedir(d);
}

struct ScanResult {
    uint32_t generation = 0;
    std::vector<Book> books;
};

static void ApplyScan(void* user_data);
static void ApplyFilter();
static void EnsureIndex();
static bool GroupList(){return s.filter!=0 && s.group_key.empty();}
static bool GroupsPending(){return s.filter!=0 && std::any_of(s.all.begin(),s.all.end(),[](const Book& b){return !b.indexed;});}
static ml_library::Group GroupFor(const Book& b){return s.filter==1?ml_library::AuthorGroup(b.author):ml_library::CollectionGroup(b.path,SD_PATH_BOOKS);}
static void LeaveGroup();

static void StartScan() {
    const uint32_t generation = s_generation.load();
    std::vector<std::string> recent;
    BookHomeSnapshotLoadRecentAbsPaths(recent);
    const bool scheduled = TaskExecutor::Schedule(
        [generation, recent]() {
            auto result = std::unique_ptr<ScanResult>(new (std::nothrow) ScanResult);
            if (!result) {
                return;
            }
            result->generation = generation;
            {
                SdAccessTransaction transaction;
                if (transaction && !SdAccessIsQuiescing()) {
                    Walk(SD_PATH_BOOKS, 0, result->books);
                }
            }
            auto rank = [&recent](const std::string& path) {
                auto it = std::find(recent.begin(), recent.end(), path);
                return it == recent.end() ? static_cast<long>(recent.size()) : static_cast<long>(it - recent.begin());
            };
            std::sort(result->books.begin(), result->books.end(), [&](const Book& a, const Book& b) {
                const long ra = rank(a.path), rb = rank(b.path);
                if (ra != rb) {
                    return ra < rb;
                }
                return Lower(a.title) < Lower(b.title);
            });
            ScanResult* raw = result.release();
            if (!ScreenLvAsync(ApplyScan, raw)) {
                delete raw;
            }
        },
        TaskDomain::Storage);
    if (!scheduled) {
        ESP_LOGW(kTag, "scan could not be scheduled");
    }
}

/* ---------- Progress ---------- */

static void LoadMissingProgress(const std::vector<std::string>& paths) {
    if (paths.empty() || s_progress_loading.exchange(true)) {
        return;
    }
    const bool scheduled = TaskExecutor::Schedule(
        [paths]() {
            struct Guard {
                ~Guard() {
                    s_progress_loading.store(false);
                }
            } guard;
            SdAccessTransaction transaction;
            if (!transaction || SdAccessIsQuiescing()) {
                return;
            }
            for (const auto& path : paths) {
                BookProgressCacheUpsert(path.c_str(), BookSession::PeekProgress(path.c_str()));
            }
        },
        TaskDomain::Storage);
    if (!scheduled) {
        s_progress_loading.store(false);
    }
}

static void SetRowProgress(RowUi& row, int x10, bool known) {
    const int state = known ? x10 : -2;
    if (row.shown == state) {
        return;
    }
    row.shown = state;
    char sub[48];
    char status[16];
    if (!known) {
        std::snprintf(sub, sizeof(sub), "...");
        status[0] = '\0';
    } else if (x10 <= 0) {
        std::snprintf(sub, sizeof(sub), "Unread");
        status[0]='\0';
    } else if (x10 >= 995) {
        std::snprintf(sub, sizeof(sub), "Finished");
        std::snprintf(status, sizeof(status), "100%%");
    } else {
        std::snprintf(sub, sizeof(sub), "Read %d%%", x10 / 10);
        std::snprintf(status, sizeof(status), "%d%%", x10 / 10);
    }
    lv_label_set_text(row.sub, sub);
    if(row.progress) {
        MlProgressSet(row.progress,known?std::clamp(x10,0,1000):0);
        lv_obj_set_flag(lv_obj_get_parent(lv_obj_get_parent(row.progress)),LV_OBJ_FLAG_HIDDEN,!known||x10<=0);
        lv_obj_set_flag(row.sub,LV_OBJ_FLAG_HIDDEN,known&&x10>0);
    }
    if (row.status != nullptr) {
        lv_label_set_text(row.status, status);
    }
}

static bool IsReading(int x10) {
    return x10 > 0 && x10 < 995;
}

// Only the UI task changes these counters; no per-tick full-library scan.
static void RefreshSubtitle() {
    if (!s.subtitle || !s.loaded) return;
    if(GroupList()) return;
    const int books = static_cast<int>(s.books.size());
    if (books == s.shown_books && s.reading_count == s.shown_reading) return;
    s.shown_books = books;
    s.shown_reading = s.reading_count;
    char text[64];
    std::snprintf(text, sizeof(text), "%d books · %d reading", books, s.reading_count);
    if(s.group_key.empty()) lv_label_set_text(s.subtitle,text);
    else lv_label_set_text(s.subtitle,(s.group_label+" · "+text).c_str());
}

static void RefreshProgress() {
    if(GroupList()){if(s.timer)lv_timer_pause(s.timer);return;}
    std::vector<std::string> missing;
    for (int i = 0; i < kPerPage; ++i) {
        const int index = s.page * kPerPage + i;
        if (index >= static_cast<int>(s.books.size()) || !s.rows[i].row) continue;
        auto& book = s.books[index];
        BookSession::ProgressPeek peek;
        if (BookProgressCacheTryGet(book.path.c_str(), peek)) {
            if (book.progress_x10 != peek.progress_x10) {
                s.reading_count += int(IsReading(peek.progress_x10)) - int(IsReading(book.progress_x10));
                book.progress_x10 = peek.progress_x10;
                // Preserve the known progress when search/sort rebuilds the list.
                for (auto& entry : s.all) {
                    if (entry.path == book.path) {
                        entry.progress_x10 = book.progress_x10;
                        break;
                    }
                }
            }
        }
        if (book.progress_x10 == -2) {
            SetRowProgress(s.rows[i], -1, false);
            missing.push_back(book.path);
        } else {
            SetRowProgress(s.rows[i], book.progress_x10, true);
        }
    }
    RefreshSubtitle();
    // Poll only while visible rows are waiting for Storage. When all are
    // resolved, the library has no progress polling timer wakeups.
    if (s.timer) {
        if (missing.empty()) lv_timer_pause(s.timer);
        else lv_timer_resume(s.timer);
    }
    LoadMissingProgress(missing);
}

/* ---------- Rows and pages ---------- */

static int PageCount() {
    const auto count=GroupList()?s.groups.size():s.books.size();
    return std::max(1, static_cast<int>((count + kPerPage - 1) / kPerPage));
}

struct LibraryCoverResult {
    uint32_t epoch = 0;
    int row = 0;
    bool group_cover = false;
    RasterImage image;
    std::string title, author;
};
static void FreeLibraryCover(lv_event_t* e) {
    delete static_cast<RasterImage*>(lv_event_get_user_data(e));
}
static void ApplyLibraryCover(void* data) {
    std::unique_ptr<LibraryCoverResult> r(static_cast<LibraryCoverResult*>(data));
    if(!s.screen || r->epoch!=s_cover_epoch.load() || r->row<0 || r->row>=kPerPage) return;
    auto& row=s.rows[r->row];
    const size_t idx=static_cast<size_t>(s.page*kPerPage+r->row);
    if(r->group_cover) {
        if(!GroupList() || idx>=s.groups.size())return;
        // Only replace the thumbnail, never the group name or book count.
    } else {
        if(GroupList() || idx>=s.books.size())return;
        if(!r->title.empty()){lv_label_set_text(row.title,r->title.c_str());s.books[idx].title=r->title;}
        if(!r->author.empty()){lv_label_set_text(row.author,r->author.c_str());s.books[idx].author=r->author;}
        for(auto& book:s.all)if(book.path==s.books[idx].path){
            if(!r->title.empty())book.title=r->title;
            if(!r->author.empty())book.author=r->author;
            break;
        }
    }
    if(r->image.empty() || !row.cover) return;
    auto* img=new(std::nothrow) RasterImage(std::move(r->image));
    if(!img) return;
    img->BindDsc();
    lv_obj_clean(row.cover);
    auto* obj=lv_image_create(row.cover);
    lv_image_set_src(obj,&img->dsc);
    lv_obj_add_event_cb(obj,FreeLibraryCover,LV_EVENT_DELETE,img);
    EpdSetContentRole(obj,EpdContentRole::Cover);
    lv_obj_clear_flag(obj,LV_OBJ_FLAG_CLICKABLE);
    lv_obj_center(obj);
}
static void LoadVisibleCovers() {
    const bool group_covers=GroupList();
    const uint32_t epoch=s_cover_epoch.load();
    const int w=MlD(73)-4, h=MlD(86)-4;
    std::vector<std::string> paths;
    for(int i=0;i<kPerPage;++i) {
        const size_t idx=static_cast<size_t>(s.page*kPerPage+i);
        if(group_covers) {
            if(idx>=s.groups.size())break;
            paths.push_back(s.groups[idx].cover_path);
        } else {
            if(idx>=s.books.size())break;
            paths.push_back(s.books[idx].path);
        }
    }
    if(std::none_of(paths.begin(),paths.end(),[](const std::string& path){return !path.empty();})) return;
    TaskExecutor::Schedule([paths,epoch,w,h,group_covers] {
        for(int i=0;i<static_cast<int>(paths.size());++i) {
            if(epoch!=s_cover_epoch.load()) return;
            if(paths[i].empty())continue; // Retain the placeholder and row index.
            auto result=std::unique_ptr<LibraryCoverResult>(new(std::nothrow) LibraryCoverResult);
            if(!result) return;
            result->epoch=epoch; result->row=i;result->group_cover=group_covers;
            {
                SdAccessTransaction transaction;
                if(!transaction || SdAccessIsQuiescing()) return;
                struct stat st{};
                if(stat(paths[i].c_str(),&st)!=0) continue;
                BookInfo info;
                info.path=paths[i];info.title=TitleFromPath(info.path.c_str());
                info.format=DetectFormatByPath(info.path.c_str());
                info.file_size=static_cast<size_t>(st.st_size);info.mtime=st.st_mtime;
                if(!group_covers){
                    result->title=info.title;
                    EpubDocument epub;
                    if(epub.Open(info.path.c_str(),false)){
                        result->title=epub.Title();result->author=epub.Author();epub.Close();
                    }
                }
                if(epoch!=s_cover_epoch.load()) return;
                if(!GetListThumbnail(info.path.c_str(),w,h,info.file_size,info.mtime,result->image)) {
                    if(BookCoverLoader_LoadBookDetailCover(info,w,h,result->image)&&!result->image.empty())
                        CacheListThumbnail(info.path.c_str(),w,h,info.file_size,info.mtime,result->image);
                }
            }
            if(epoch!=s_cover_epoch.load()) return;
            auto* raw=result.release();
            if(!ScreenLvAsync(ApplyLibraryCover,raw)) delete raw;
        }
    },TaskDomain::Storage);
}
static void ShowPage() {
    if (s.screen == nullptr) {
        return;
    }
    s.page = std::clamp(s.page, 0, PageCount() - 1);
    s_cover_epoch.fetch_add(1);
    if(GroupList()) {
        for(int i=0;i<kPerPage;++i){
            auto& row=s.rows[i];const size_t idx=s.page*kPerPage+i;
            lv_obj_set_flag(row.row,LV_OBJ_FLAG_HIDDEN,idx>=s.groups.size());
            if(idx>=s.groups.size())continue;
            const auto& group=s.groups[idx];
            lv_obj_clean(row.cover);
            auto* icon=MlLabel(row.cover,s.filter==1?"A":"Folder",MlText::Title);lv_obj_center(icon);
            lv_label_set_text(row.title,group.label.c_str());
            lv_label_set_text(row.author,(std::to_string(group.count)+(group.count==1?" book":" books")).c_str());
            lv_obj_add_flag(row.sub,LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(lv_obj_get_parent(lv_obj_get_parent(row.progress)),LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(row.resume,LV_OBJ_FLAG_HIDDEN);
            row.shown=-3;
        }
        if(s.empty)lv_obj_set_flag(s.empty,LV_OBJ_FLAG_HIDDEN,!s.loaded||!s.groups.empty());
        if(s.subtitle){auto label=GroupsPending()?std::string(s.filter==1?"Indexing authors…":"Indexing books…"):std::to_string(s.groups.size())+(s.filter==1?" authors":" collections");lv_label_set_text(s.subtitle,label.c_str());}
        char text[32];std::snprintf(text,sizeof(text),"Page %d / %d",s.page+1,PageCount());
        lv_label_set_text(s.page_label,s.loaded?text:"Reading SD card...");
        if(s.timer)lv_timer_pause(s.timer);
        LoadVisibleCovers();
        return;
    }
    for (int i = 0; i < kPerPage; ++i) {
        RowUi& row = s.rows[i];
        const int index = s.page * kPerPage + i;
        if (index >= static_cast<int>(s.books.size())) {
            lv_obj_add_flag(row.row, LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_remove_flag(row.row, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clean(row.cover);
        auto* placeholder=MlLabel(row.cover,"EPUB",MlText::MetaBold);
        lv_obj_center(placeholder);
        lv_label_set_text(row.author, s.books[index].author.c_str());
        lv_label_set_text(row.title, s.books[index].title.c_str());
        lv_obj_add_flag(row.resume, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(row.status, LV_OBJ_FLAG_HIDDEN);
        row.shown = -3;
    }
    if (s.empty != nullptr) {
        if (s.loaded && s.books.empty()) {
            lv_obj_remove_flag(s.empty, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s.empty, LV_OBJ_FLAG_HIDDEN);
        }
    }
    char text[32];
    std::snprintf(text, sizeof(text), "Page %d / %d", s.page + 1, PageCount());
    lv_label_set_text(s.page_label, s.loaded ? text : "Reading SD card...");
    RefreshProgress();
    LoadVisibleCovers();
}

static void ApplyScan(void* user_data) {
    std::unique_ptr<ScanResult> result(static_cast<ScanResult*>(user_data));
    if (result->generation != s_generation.load() || s.screen == nullptr) {
        return;
    }
    s.all = std::move(result->books);
    s.loaded = true;
    ApplyFilter();
    if(s.filter!=0||!s.query.empty())EnsureIndex();
    ESP_LOGI(kTag, "books=%u", static_cast<unsigned>(s.books.size()));
}

// Vietnamese search ignores case and common accents. Original metadata is
// never modified. Author indexing happens in bounded Storage jobs on demand.
static std::string SearchKey(const std::string& text) {
    std::string out;
    for(size_t i=0;i<text.size();) {
        const auto lead=static_cast<unsigned char>(text[i]);
        uint32_t cp=lead;size_t n=1;
        if((lead&0xe0)==0xc0){cp=lead&31;n=2;}
        else if((lead&0xf0)==0xe0){cp=lead&15;n=3;}
        else if((lead&0xf8)==0xf0){cp=lead&7;n=4;}
        if(i+n>text.size())break;
        for(size_t j=1;j<n;++j)cp=(cp<<6)|(static_cast<unsigned char>(text[i+j])&63);
        if(cp<128){out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(cp))));}
        else if(cp>=0x300&&cp<=0x36f){} // combining marks
        else {
            const char32_t* groups[]={U"àáảãạăằắẳẵặâầấẩẫậÀÁẢÃẠĂẰẮẲẴẶÂẦẤẨẪẬ",U"èéẻẽẹêềếểễệÈÉẺẼẸÊỀẾỂỄỆ",U"ìíỉĩịÌÍỈĨỊ",U"òóỏõọôồốổỗộơờớởỡợÒÓỎÕỌÔỒỐỔỖỘƠỜỚỞỠỢ",U"ùúủũụưừứửữựÙÚỦŨỤƯỪỨỬỮỰ",U"ỳýỷỹỵỲÝỶỸỴ",U"đĐ"};
            const char latin[]="aeiouyd";bool found=false;
            for(int k=0;k<7&&!found;++k)for(auto* p=groups[k];*p;++p)if(*p==cp){out.push_back(latin[k]);found=true;break;}
            if(!found)out.append(text,i,n);
        }
        i+=n;
    }
    return out;
}
static void ApplyFilter(){
    if(!s.screen)return;
    s.books.clear();s.groups.clear();s.reading_count=0;
    s.shown_books=-1;s.shown_reading=-1;
    const bool group_list=GroupList();
    const bool pending=GroupsPending();
    const std::string query=SearchKey(s.query);
    for(auto& b:s.all) {
        if(!query.empty()&&SearchKey(b.title).find(query)==std::string::npos&&
           SearchKey(b.author).find(query)==std::string::npos&&SearchKey(b.path).find(query)==std::string::npos)
            continue;
        if(s.filter!=0){
            if(pending)continue; // Never classify unindexed EPUBs as unknown.
            auto group=GroupFor(b);
            if(group_list){
                if(DetectFormatByPath(b.path.c_str())==BookFormat::kEpub){
                    group.cover_path=b.path;
                    group.cover_sort_key=SearchKey(b.title);
                }
                ml_library::AddGroup(s.groups,std::move(group));continue;
            }
            if(group.key!=s.group_key)continue;
        }
        BookSession::ProgressPeek peek;
        if(BookProgressCacheTryGet(b.path.c_str(),peek)) b.progress_x10=peek.progress_x10;
        if(IsReading(b.progress_x10)) ++s.reading_count;
        s.books.push_back(b);
    }
    if(group_list)ml_library::SortGroups(s.groups);
    else if(s.filter!=0)std::stable_sort(s.books.begin(),s.books.end(),[](const Book& a,const Book& b){
        return SearchKey(a.title)<SearchKey(b.title);
    });
    for(int i=0;i<3;++i)if(s.tabs[i]){
        lv_obj_set_style_border_width(s.tabs[i],i==s.filter?3:0,0);
        lv_obj_set_style_border_side(s.tabs[i],LV_BORDER_SIDE_BOTTOM,0);
    }
    if(s.group_back)lv_obj_set_flag(s.group_back,LV_OBJ_FLAG_HIDDEN,s.group_key.empty());
    if(s.empty)lv_label_set_text(s.empty,pending?"Reading book metadata…":
        (!s.query.empty()?"No matching books.":(s.filter==2?"No collections. Create folders on the SD card.":"No books. Tap Import to get started.")));
    s.page=0;ShowPage();
}
static void LeaveGroup(){
    if(s.group_key.empty())return;
    s.group_key.clear();s.group_label.clear();
    ApplyFilter();
    s.page=std::clamp(s.group_page,0,PageCount()-1);
    if(s.page)ShowPage();
}
struct IndexBatch{uint32_t generation;size_t start;std::vector<Book> books;bool ok=false;};
static void IndexNext();
static void ApplyIndex(void* arg){
    std::unique_ptr<IndexBatch> batch(static_cast<IndexBatch*>(arg));
    if(!s.screen||batch->generation!=s_generation.load())return;
    if(!batch->ok){s.indexing=false;ScreenShowToast("SD card not ready. Tap the group tab to retry.");return;}
    for(size_t i=0;i<batch->books.size();++i){
        const size_t idx=batch->start+i;
        if(idx<s.all.size()&&s.all[idx].path==batch->books[i].path) {
            // The asynchronous metadata batch may predate a progress result.
            batch->books[i].progress_x10=s.all[idx].progress_x10;
            s.all[idx]=std::move(batch->books[i]);
        }
    }
    s.index_pos=batch->start+batch->books.size();
    IndexNext();
}
static void IndexNext(){
    if(!s.screen||!s.indexing)return;
    while(s.index_pos<s.all.size()&&s.all[s.index_pos].indexed)++s.index_pos;
    if(s.index_pos>=s.all.size()){s.indexing=false;if(s.filter!=0||!s.query.empty())ApplyFilter();return;}
    const size_t start=s.index_pos,end=std::min(start+size_t(12),s.all.size());
    std::vector<Book> books(s.all.begin()+start,s.all.begin()+end);
    const auto generation=s_generation.load();
    if(!TaskExecutor::Schedule([generation,start,books=std::move(books)]() mutable {
        if(generation!=s_generation.load())return;
        auto batch=std::unique_ptr<IndexBatch>(new(std::nothrow) IndexBatch{generation,start,std::move(books),false});
        if(!batch)return;
        {
            SdAccessTransaction transaction;
            if(transaction&&!SdAccessIsQuiescing()){
                batch->ok=true;
                for(auto& b:batch->books){
                    if(generation!=s_generation.load())return;
                    if(!b.indexed&&DetectFormatByPath(b.path.c_str())==BookFormat::kEpub){
                        EpubDocument doc;
                        if(doc.Open(b.path.c_str(),false)){
                            if(!doc.Title().empty())b.title=doc.Title();
                            b.author=doc.Author();doc.Close();
                        }
                    }
                    b.indexed=true;
                }
            }
        }
        auto* raw=batch.release();if(!ScreenLvAsync(ApplyIndex,raw))delete raw;
    },TaskDomain::Storage)){s.indexing=false;ScreenShowToast("Busy. Try again.");}
}
static void EnsureIndex(){
    if(!s.loaded||s.indexing||std::none_of(s.all.begin(),s.all.end(),[](const Book& b){return !b.indexed;}))return;
    s.indexing=true;s.index_pos=0;IndexNext();
}
static void OnFilter(lv_event_t* e){
    s.filter=static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    s.group_key.clear();s.group_label.clear();s.group_page=0;
    ApplyFilter();
    if(s.filter!=0)EnsureIndex();
}
static void CloseSearch(){
    if(s.search_keyboard&&lv_obj_is_valid(s.search_keyboard))lv_obj_delete(s.search_keyboard);
    if(s.search_panel&&lv_obj_is_valid(s.search_panel))lv_obj_delete(s.search_panel);
    s.search_keyboard=nullptr;s.search_panel=nullptr;s.search_text=nullptr;
}
static void ApplySearch(void*){
    if(!s.screen||!s.search_panel)return;
    s.query=s.draft;CloseSearch();s.group_key.clear();s.group_label.clear();s.group_page=0;ApplyFilter();
    if(!s.query.empty())EnsureIndex();
}
static void SearchKeyboard(ScreenKeyboardEvent event,const char* text,void*){
    if(!s.search_text)return;
    if(event==ScreenKeyboardEvent::kConfirm){lv_async_call(ApplySearch,nullptr);return;}
    if(event==ScreenKeyboardEvent::kClear)s.draft.clear();
    if(event==ScreenKeyboardEvent::kInsert&&text&&s.draft.size()<120)s.draft+=text;
    if(event==ScreenKeyboardEvent::kBackspace&&!s.draft.empty()){
        size_t n=s.draft.size()-1;while(n>0&&(static_cast<unsigned char>(s.draft[n])&0xc0)==0x80)--n;s.draft.resize(n);
    }
    lv_label_set_text(s.search_text,(s.draft+"|").c_str());
}
static void OnSearch(lv_event_t*){
    if(!s.screen||s.search_panel)return;
    s.draft=s.query;
    auto* panel=MlBox(s.screen,false);s.search_panel=panel;
    lv_obj_set_size(panel,LV_HOR_RES,LV_VER_RES);lv_obj_add_flag(panel,LV_OBJ_FLAG_CLICKABLE);
    auto* col=MlColumn(panel,16);lv_obj_set_pos(col,MlD(18),MlD(28));lv_obj_set_width(col,LV_HOR_RES-2*MlD(18));
    MlLabel(col,"Find books",MlText::Page);
    MlLabel(col,"Title or author",MlText::Meta);
    s.search_text=MlLabel(col,(s.draft+"|").c_str(),MlText::Body,LV_HOR_RES-2*MlD(18),LV_LABEL_LONG_WRAP);
    auto* row=MlRow(col,10);
    MlPillButton(row,"Find",true,44,[](lv_event_t*){lv_async_call(ApplySearch,nullptr);});
    MlPillButton(row,"Cancel",false,44,[](lv_event_t*){lv_async_call([](void*){CloseSearch();},nullptr);});
    s.search_keyboard=ScreenKeyboardCreate(s.screen,SearchKeyboard);
    if(s.search_keyboard){ScreenKeyboardReset(s.search_keyboard);lv_obj_move_foreground(s.search_keyboard);}
}
static lv_obj_t* CreatePendingBook() {
    std::string path;
    path.swap(s_pending_open);
    return BookScreen::CreateForPath(path);
}

static void OpenPendingAsync(void*) {
    if (!s_pending_open.empty()) {
        ScreenNavigateTo(CreatePendingBook);
    }
}

static void OnRowClicked(lv_event_t* e) {
    const int index = s.page * kPerPage + static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    if(GroupList()){
        if(index<0||index>=static_cast<int>(s.groups.size()))return;
        s.group_page=s.page;s.group_key=s.groups[index].key;s.group_label=s.groups[index].label;
        ApplyFilter();return;
    }
    if (index < 0 || index >= static_cast<int>(s.books.size())) {
        return;
    }
    s_pending_open = s.books[index].path;
    if (lv_async_call(OpenPendingAsync, nullptr) != LV_RESULT_OK) {
        s_pending_open.clear();
    }
}

static bool TurnPage(int delta) {
    const int next = std::clamp(s.page + delta, 0, PageCount() - 1);
    if (next != s.page) {
        s.page = next;
        ShowPage();
    }
    return true;
}

static void OnPrev(lv_event_t*) {
    TurnPage(-1);
}

static void OnNext(lv_event_t*) {
    TurnPage(1);
}

static void OnTransfer(lv_event_t*) {
    MlOpenTab(MlTab::Transfer);
}

static bool OnKey(const char* key) {
    if (key == nullptr) {
        return false;
    }
    if(s.search_panel){if(std::strcmp(key,"vk_home")==0)CloseSearch();return true;}
    if(std::strcmp(key,"vk_home")==0&&!s.group_key.empty()){LeaveGroup();return true;}
    if (std::strcmp(key, "vk_next") == 0) {
        return TurnPage(1);
    }
    if (std::strcmp(key, "vk_prev") == 0) {
        return TurnPage(-1);
    }
    return false;
}

static bool OnPageKey(const char* key, bool long_press) {
    if (long_press) {
        return true;
    }
    return OnKey(key);
}

static void OnTimer(lv_timer_t*) {
    if (s.screen != nullptr && s.screen == lv_screen_active() && s.loaded) {
        RefreshProgress();
    }
}

static lv_obj_t* RoundIconButton(lv_obj_t* parent, const char* symbol, lv_event_cb_t cb) {
    auto* button = MlBox(parent, false);
    lv_obj_set_size(button, MlD(44), MlD(40));
    lv_obj_set_style_radius(button, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_color(button, UiColorForeground(), 0);
    lv_obj_set_style_border_width(button, std::max<lv_coord_t>(2, MlD(1)), 0);
    lv_obj_add_flag(button, LV_OBJ_FLAG_CLICKABLE);
    HapticAttachClick(button);
    lv_obj_add_event_cb(button, cb, LV_EVENT_CLICKED, nullptr);
    auto* icon = lv_label_create(button);
    lv_obj_set_style_text_font(icon, &font_awesome_30_1, 0);
    lv_obj_set_style_text_color(icon, UiColorForeground(), 0);
    lv_label_set_text(icon, symbol);
    lv_obj_center(icon);
    return button;
}

lv_obj_t* MonoleafLibrary_Create() {
    s_generation.fetch_add(1);
    s_cover_epoch.fetch_add(1);
    if (s.timer != nullptr) {
        lv_timer_delete(s.timer);
    }
    s = LibraryUi{};
    std::vector<std::string> recent;
    BookHomeSnapshotLoadRecentAbsPaths(recent);
    s.latest = recent.empty() ? std::string() : recent.front();

    lv_obj_t* scr = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(scr, UiColorBackground(), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    s.screen = scr;
    lv_obj_add_event_cb(
        scr,
        [](lv_event_t* e) {
            if (lv_event_get_target(e) == s.screen) {
                s_generation.fetch_add(1);
                s_cover_epoch.fetch_add(1);
                if (s.timer != nullptr) {
                    lv_timer_delete(s.timer);
                }
                s = LibraryUi{};
            }
        },
        LV_EVENT_DELETE, nullptr);
    ScreenSetIsHome(false);
    EpdStatusBar status = ScreenCreateStatusBar(scr);

    auto* root = MlBox(scr, false);
    lv_obj_set_pos(root, 0, status.height);
    lv_obj_set_size(root, LV_HOR_RES, LV_VER_RES - status.height);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(root, MlD(16), 0);
    lv_obj_set_style_pad_row(root, MlD(6), 0);

    MlAtelierArt(root,true,0);
    // Editorial header.
    auto* header = MlRow(root, 0);
    lv_obj_set_size(header, LV_PCT(100), MlD(50));
    lv_obj_set_flex_align(header, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    MlLabel(header, "Library", MlText::Page);
    auto* actions=MlRow(header,6);
    MlPillButton(actions,"Find",false,36,OnSearch);
    MlPillButton(actions,"+",false,36,OnTransfer);
    auto* titles = MlRow(root, 4);
    lv_obj_set_width(titles,LV_PCT(100));
    lv_obj_set_style_pad_left(titles, MlD(4), 0);
    s.group_back=MlPillButton(titles,"‹ Back",false,28,[](lv_event_t*){LeaveGroup();});
    lv_obj_add_flag(s.group_back,LV_OBJ_FLAG_HIDDEN);
    s.subtitle = MlLabel(titles, "", MlText::Meta);
    lv_obj_set_width(s.subtitle,0);lv_obj_set_flex_grow(s.subtitle,1);lv_label_set_long_mode(s.subtitle,LV_LABEL_LONG_DOT);
    auto* tabs=MlRow(root,8);
    lv_obj_set_size(tabs,LV_PCT(100),MlD(34));
    lv_obj_set_flex_align(tabs,LV_FLEX_ALIGN_SPACE_BETWEEN,LV_FLEX_ALIGN_CENTER,LV_FLEX_ALIGN_CENTER);
    const char* names[]={"Recent","Authors","Collections"};
    for(int i=0;i<3;++i){
        auto* tab=MlBox(tabs,false);s.tabs[i]=tab;
        lv_obj_set_style_bg_opa(tab,LV_OPA_TRANSP,0);
        lv_obj_set_size(tab,MlD(i==2?116:94),MlD(34));
        lv_obj_set_style_border_color(tab,UiColorForeground(),0);
        auto* label=MlLabel(tab,names[i],MlText::Body);lv_obj_center(label);
        lv_obj_add_flag(tab,LV_OBJ_FLAG_CLICKABLE);HapticAttachClick(tab);
        lv_obj_add_event_cb(tab,OnFilter,LV_EVENT_CLICKED,reinterpret_cast<void*>(static_cast<intptr_t>(i)));
    }

    const lv_coord_t inner_w = LV_HOR_RES - 2 * MlD(16);
    auto* card = MlColumn(root, 0);
    lv_obj_set_width(card, LV_PCT(100));
    lv_obj_set_style_pad_hor(card, 0, 0);
    lv_obj_set_style_pad_ver(card, MlD(2), 0);
    lv_obj_set_style_margin_top(card, MlD(8), 0);
    const lv_coord_t cover_w = MlD(73);
    const lv_coord_t right_w = MlD(45);
    const lv_coord_t text_w = inner_w - cover_w - MlD(10);
    for (int i = 0; i < kPerPage; ++i) {
        RowUi& row = s.rows[i];
        row.row = MlRow(card, 10);
        lv_obj_set_size(row.row, LV_PCT(100), MlD(94));
        // White space separates books.
        lv_obj_add_flag(row.row, LV_OBJ_FLAG_CLICKABLE);
        HapticAttachClick(row.row);
        lv_obj_add_event_cb(row.row, OnRowClicked, LV_EVENT_CLICKED, reinterpret_cast<void*>(static_cast<intptr_t>(i)));
        row.cover = MlBox(row.row, false);
        lv_obj_set_size(row.cover,cover_w,MlD(86));
        lv_obj_set_style_border_color(row.cover,UiColorForeground(),0);
        lv_obj_set_style_border_width(row.cover,0,0);
        lv_obj_set_style_bg_opa(row.cover,LV_OPA_TRANSP,0);
        auto* text = MlColumn(row.row, 3);
        lv_obj_set_width(text, text_w);
        // Explicit line budgets: long titles may use two lines, author and
        // progress one line each. LVGL ellipsizes within the fixed height.
        row.title = MlLabel(text, "", MlText::Title, text_w, LV_LABEL_LONG_DOT);
        lv_obj_set_height(row.title, LV_SIZE_CONTENT);
        lv_obj_set_style_max_height(row.title, 2 * lv_font_get_line_height(MlFont(MlText::Title)),0);
        row.author = MlLabel(text, "", MlText::Meta, text_w, LV_LABEL_LONG_DOT);
        lv_obj_set_height(row.author, lv_font_get_line_height(MlFont(MlText::Meta)));
        row.sub = MlLabel(text, "", MlText::Meta, text_w, LV_LABEL_LONG_DOT);
        lv_obj_set_height(row.sub, lv_font_get_line_height(MlFont(MlText::Meta)));
        auto* progress_row=MlRow(text,6);
        lv_obj_set_size(progress_row,text_w,lv_font_get_line_height(MlFont(MlText::Meta)));
        row.progress=MlProgress(progress_row,text_w-right_w-MlD(6),4,0);
        row.status=MlLabel(progress_row,"",MlText::Meta,right_w);
        lv_obj_set_style_text_align(row.status,LV_TEXT_ALIGN_RIGHT,0);
        row.resume=MlLabel(text,"Read",MlText::MetaBold,right_w);
        lv_obj_add_flag(row.resume, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(row.row, LV_OBJ_FLAG_HIDDEN);
    }
    s.empty = MlLabel(card, "No books. Copy EPUB files to the SD card or tap Import.",
                      MlText::Body, inner_w, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_pad_ver(s.empty, MlD(14), 0);
    lv_obj_add_flag(s.empty, LV_OBJ_FLAG_HIDDEN);

    // Pager: ‹  Trang 1 / 4  ›
    auto* pager = MlRow(root, 12);
    lv_obj_set_width(pager, LV_PCT(100));
    lv_obj_set_flex_align(pager, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    RoundIconButton(pager, FONT_AWESOME_ANGLE_LEFT, OnPrev);
    s.page_label = MlLabel(pager, "", MlText::MetaBold);
    RoundIconButton(pager, FONT_AWESOME_ANGLE_RIGHT, OnNext);

    // Invisible UI: no persistent Home shortcut bar on library.

    VkKeyScreenDesc desc;
    desc.factory = MonoleafLibrary_Create;
    desc.on_key = OnKey;
    desc.on_page_key = OnPageKey;
    VkKey_AttachScreen(scr, kScreenName, desc);

    s.timer = lv_timer_create(OnTimer, 1000, nullptr);
    ApplyFilter();
    StartScan();
    return scr;
}
) continue;
        std::string full = dir + "/" + name;
        auto type = entry->d_type;
        // FAT/VFS implementations can return DT_UNKNOWN. Resolve it only when needed.
        if (type == DT_UNKNOWN) {
            struct stat st{};
            if (stat(full.c_str(), &st) != 0) continue;
            if (S_ISDIR(st.st_mode)) type = DT_DIR;
            else if (S_ISREG(st.st_mode)) type = DT_REG;
        }
        if (type == DT_DIR) {
            Walk(full, depth + 1, out);
        } else if (type == DT_REG && DetectFormatByPath(full.c_str()) != BookFormat::kUnknown) {
            out.push_back({full, TitleFromPath(full.c_str())});
        }
    }
    closedir(d);
}

struct ScanResult {
    uint32_t generation = 0;
    std::vector<Book> books;
};

static void ApplyScan(void* user_data);
static void ApplyFilter();
static void EnsureIndex();
static bool GroupList(){return s.filter!=0 && s.group_key.empty();}
static bool GroupsPending(){return s.filter!=0 && std::any_of(s.all.begin(),s.all.end(),[](const Book& b){return !b.indexed;});}
static ml_library::Group GroupFor(const Book& b){return s.filter==1?ml_library::AuthorGroup(b.author):ml_library::CollectionGroup(b.path,SD_PATH_BOOKS);}
static void LeaveGroup();

static void StartScan() {
    const uint32_t generation = s_generation.load();
    std::vector<std::string> recent;
    BookHomeSnapshotLoadRecentAbsPaths(recent);
    const bool scheduled = TaskExecutor::Schedule(
        [generation, recent]() {
            auto result = std::unique_ptr<ScanResult>(new (std::nothrow) ScanResult);
            if (!result) {
                return;
            }
            result->generation = generation;
            {
                SdAccessTransaction transaction;
                if (transaction && !SdAccessIsQuiescing()) {
                    Walk(SD_PATH_BOOKS, 0, result->books);
                }
            }
            auto rank = [&recent](const std::string& path) {
                auto it = std::find(recent.begin(), recent.end(), path);
                return it == recent.end() ? static_cast<long>(recent.size()) : static_cast<long>(it - recent.begin());
            };
            std::sort(result->books.begin(), result->books.end(), [&](const Book& a, const Book& b) {
                const long ra = rank(a.path), rb = rank(b.path);
                if (ra != rb) {
                    return ra < rb;
                }
                return Lower(a.title) < Lower(b.title);
            });
            ScanResult* raw = result.release();
            if (!ScreenLvAsync(ApplyScan, raw)) {
                delete raw;
            }
        },
        TaskDomain::Storage);
    if (!scheduled) {
        ESP_LOGW(kTag, "scan could not be scheduled");
    }
}

/* ---------- Progress ---------- */

static void LoadMissingProgress(const std::vector<std::string>& paths) {
    if (paths.empty() || s_progress_loading.exchange(true)) {
        return;
    }
    const bool scheduled = TaskExecutor::Schedule(
        [paths]() {
            struct Guard {
                ~Guard() {
                    s_progress_loading.store(false);
                }
            } guard;
            SdAccessTransaction transaction;
            if (!transaction || SdAccessIsQuiescing()) {
                return;
            }
            for (const auto& path : paths) {
                BookProgressCacheUpsert(path.c_str(), BookSession::PeekProgress(path.c_str()));
            }
        },
        TaskDomain::Storage);
    if (!scheduled) {
        s_progress_loading.store(false);
    }
}

static void SetRowProgress(RowUi& row, int x10, bool known) {
    const int state = known ? x10 : -2;
    if (row.shown == state) {
        return;
    }
    row.shown = state;
    char sub[48];
    char status[16];
    if (!known) {
        std::snprintf(sub, sizeof(sub), "...");
        status[0] = '\0';
    } else if (x10 <= 0) {
        std::snprintf(sub, sizeof(sub), "Unread");
        status[0]='\0';
    } else if (x10 >= 995) {
        std::snprintf(sub, sizeof(sub), "Finished");
        std::snprintf(status, sizeof(status), "100%%");
    } else {
        std::snprintf(sub, sizeof(sub), "Read %d%%", x10 / 10);
        std::snprintf(status, sizeof(status), "%d%%", x10 / 10);
    }
    lv_label_set_text(row.sub, sub);
    if(row.progress) {
        MlProgressSet(row.progress,known?std::clamp(x10,0,1000):0);
        lv_obj_set_flag(lv_obj_get_parent(lv_obj_get_parent(row.progress)),LV_OBJ_FLAG_HIDDEN,!known||x10<=0);
        lv_obj_set_flag(row.sub,LV_OBJ_FLAG_HIDDEN,known&&x10>0);
    }
    if (row.status != nullptr) {
        lv_label_set_text(row.status, status);
    }
}

static bool IsReading(int x10) {
    return x10 > 0 && x10 < 995;
}

// Only the UI task changes these counters; no per-tick full-library scan.
static void RefreshSubtitle() {
    if (!s.subtitle || !s.loaded) return;
    if(GroupList()) return;
    const int books = static_cast<int>(s.books.size());
    if (books == s.shown_books && s.reading_count == s.shown_reading) return;
    s.shown_books = books;
    s.shown_reading = s.reading_count;
    char text[64];
    std::snprintf(text, sizeof(text), "%d books · %d reading", books, s.reading_count);
    if(s.group_key.empty()) lv_label_set_text(s.subtitle,text);
    else lv_label_set_text(s.subtitle,(s.group_label+" · "+text).c_str());
}

static void RefreshProgress() {
    if(GroupList()){if(s.timer)lv_timer_pause(s.timer);return;}
    std::vector<std::string> missing;
    for (int i = 0; i < kPerPage; ++i) {
        const int index = s.page * kPerPage + i;
        if (index >= static_cast<int>(s.books.size()) || !s.rows[i].row) continue;
        auto& book = s.books[index];
        BookSession::ProgressPeek peek;
        if (BookProgressCacheTryGet(book.path.c_str(), peek)) {
            if (book.progress_x10 != peek.progress_x10) {
                s.reading_count += int(IsReading(peek.progress_x10)) - int(IsReading(book.progress_x10));
                book.progress_x10 = peek.progress_x10;
                // Preserve the known progress when search/sort rebuilds the list.
                for (auto& entry : s.all) {
                    if (entry.path == book.path) {
                        entry.progress_x10 = book.progress_x10;
                        break;
                    }
                }
            }
        }
        if (book.progress_x10 == -2) {
            SetRowProgress(s.rows[i], -1, false);
            missing.push_back(book.path);
        } else {
            SetRowProgress(s.rows[i], book.progress_x10, true);
        }
    }
    RefreshSubtitle();
    // Poll only while visible rows are waiting for Storage. When all are
    // resolved, the library has no progress polling timer wakeups.
    if (s.timer) {
        if (missing.empty()) lv_timer_pause(s.timer);
        else lv_timer_resume(s.timer);
    }
    LoadMissingProgress(missing);
}

/* ---------- Rows and pages ---------- */

static int PageCount() {
    const auto count=GroupList()?s.groups.size():s.books.size();
    return std::max(1, static_cast<int>((count + kPerPage - 1) / kPerPage));
}

struct LibraryCoverResult {
    uint32_t epoch = 0;
    int row = 0;
    bool group_cover = false;
    RasterImage image;
    std::string title, author;
};
static void FreeLibraryCover(lv_event_t* e) {
    delete static_cast<RasterImage*>(lv_event_get_user_data(e));
}
static void ApplyLibraryCover(void* data) {
    std::unique_ptr<LibraryCoverResult> r(static_cast<LibraryCoverResult*>(data));
    if(!s.screen || r->epoch!=s_cover_epoch.load() || r->row<0 || r->row>=kPerPage) return;
    auto& row=s.rows[r->row];
    const size_t idx=static_cast<size_t>(s.page*kPerPage+r->row);
    if(r->group_cover) {
        if(!GroupList() || idx>=s.groups.size())return;
        // Only replace the thumbnail, never the group name or book count.
    } else {
        if(GroupList() || idx>=s.books.size())return;
        if(!r->title.empty()){lv_label_set_text(row.title,r->title.c_str());s.books[idx].title=r->title;}
        if(!r->author.empty()){lv_label_set_text(row.author,r->author.c_str());s.books[idx].author=r->author;}
        for(auto& book:s.all)if(book.path==s.books[idx].path){
            if(!r->title.empty())book.title=r->title;
            if(!r->author.empty())book.author=r->author;
            break;
        }
    }
    if(r->image.empty() || !row.cover) return;
    auto* img=new(std::nothrow) RasterImage(std::move(r->image));
    if(!img) return;
    img->BindDsc();
    lv_obj_clean(row.cover);
    auto* obj=lv_image_create(row.cover);
    lv_image_set_src(obj,&img->dsc);
    lv_obj_add_event_cb(obj,FreeLibraryCover,LV_EVENT_DELETE,img);
    EpdSetContentRole(obj,EpdContentRole::Cover);
    lv_obj_clear_flag(obj,LV_OBJ_FLAG_CLICKABLE);
    lv_obj_center(obj);
}
static void LoadVisibleCovers() {
    const bool group_covers=GroupList();
    const uint32_t epoch=s_cover_epoch.load();
    const int w=MlD(73)-4, h=MlD(86)-4;
    std::vector<std::string> paths;
    for(int i=0;i<kPerPage;++i) {
        const size_t idx=static_cast<size_t>(s.page*kPerPage+i);
        if(group_covers) {
            if(idx>=s.groups.size())break;
            paths.push_back(s.groups[idx].cover_path);
        } else {
            if(idx>=s.books.size())break;
            paths.push_back(s.books[idx].path);
        }
    }
    if(std::none_of(paths.begin(),paths.end(),[](const std::string& path){return !path.empty();})) return;
    TaskExecutor::Schedule([paths,epoch,w,h,group_covers] {
        for(int i=0;i<static_cast<int>(paths.size());++i) {
            if(epoch!=s_cover_epoch.load()) return;
            if(paths[i].empty())continue; // Retain the placeholder and row index.
            auto result=std::unique_ptr<LibraryCoverResult>(new(std::nothrow) LibraryCoverResult);
            if(!result) return;
            result->epoch=epoch; result->row=i;result->group_cover=group_covers;
            {
                SdAccessTransaction transaction;
                if(!transaction || SdAccessIsQuiescing()) return;
                struct stat st{};
                if(stat(paths[i].c_str(),&st)!=0) continue;
                BookInfo info;
                info.path=paths[i];info.title=TitleFromPath(info.path.c_str());
                info.format=DetectFormatByPath(info.path.c_str());
                info.file_size=static_cast<size_t>(st.st_size);info.mtime=st.st_mtime;
                if(!group_covers){
                    result->title=info.title;
                    EpubDocument epub;
                    if(epub.Open(info.path.c_str(),false)){
                        result->title=epub.Title();result->author=epub.Author();epub.Close();
                    }
                }
                if(epoch!=s_cover_epoch.load()) return;
                if(!GetListThumbnail(info.path.c_str(),w,h,info.file_size,info.mtime,result->image)) {
                    if(BookCoverLoader_LoadBookDetailCover(info,w,h,result->image)&&!result->image.empty())
                        CacheListThumbnail(info.path.c_str(),w,h,info.file_size,info.mtime,result->image);
                }
            }
            if(epoch!=s_cover_epoch.load()) return;
            auto* raw=result.release();
            if(!ScreenLvAsync(ApplyLibraryCover,raw)) delete raw;
        }
    },TaskDomain::Storage);
}
static void ShowPage() {
    if (s.screen == nullptr) {
        return;
    }
    s.page = std::clamp(s.page, 0, PageCount() - 1);
    s_cover_epoch.fetch_add(1);
    if(GroupList()) {
        for(int i=0;i<kPerPage;++i){
            auto& row=s.rows[i];const size_t idx=s.page*kPerPage+i;
            lv_obj_set_flag(row.row,LV_OBJ_FLAG_HIDDEN,idx>=s.groups.size());
            if(idx>=s.groups.size())continue;
            const auto& group=s.groups[idx];
            lv_obj_clean(row.cover);
            auto* icon=MlLabel(row.cover,s.filter==1?"A":"Folder",MlText::Title);lv_obj_center(icon);
            lv_label_set_text(row.title,group.label.c_str());
            lv_label_set_text(row.author,(std::to_string(group.count)+(group.count==1?" book":" books")).c_str());
            lv_obj_add_flag(row.sub,LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(lv_obj_get_parent(lv_obj_get_parent(row.progress)),LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(row.resume,LV_OBJ_FLAG_HIDDEN);
            row.shown=-3;
        }
        if(s.empty)lv_obj_set_flag(s.empty,LV_OBJ_FLAG_HIDDEN,!s.loaded||!s.groups.empty());
        if(s.subtitle){auto label=GroupsPending()?std::string(s.filter==1?"Indexing authors…":"Indexing books…"):std::to_string(s.groups.size())+(s.filter==1?" authors":" collections");lv_label_set_text(s.subtitle,label.c_str());}
        char text[32];std::snprintf(text,sizeof(text),"Page %d / %d",s.page+1,PageCount());
        lv_label_set_text(s.page_label,s.loaded?text:"Reading SD card...");
        if(s.timer)lv_timer_pause(s.timer);
        LoadVisibleCovers();
        return;
    }
    for (int i = 0; i < kPerPage; ++i) {
        RowUi& row = s.rows[i];
        const int index = s.page * kPerPage + i;
        if (index >= static_cast<int>(s.books.size())) {
            lv_obj_add_flag(row.row, LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_remove_flag(row.row, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clean(row.cover);
        auto* placeholder=MlLabel(row.cover,"EPUB",MlText::MetaBold);
        lv_obj_center(placeholder);
        lv_label_set_text(row.author, s.books[index].author.c_str());
        lv_label_set_text(row.title, s.books[index].title.c_str());
        lv_obj_add_flag(row.resume, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(row.status, LV_OBJ_FLAG_HIDDEN);
        row.shown = -3;
    }
    if (s.empty != nullptr) {
        if (s.loaded && s.books.empty()) {
            lv_obj_remove_flag(s.empty, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s.empty, LV_OBJ_FLAG_HIDDEN);
        }
    }
    char text[32];
    std::snprintf(text, sizeof(text), "Page %d / %d", s.page + 1, PageCount());
    lv_label_set_text(s.page_label, s.loaded ? text : "Reading SD card...");
    RefreshProgress();
    LoadVisibleCovers();
}

static void ApplyScan(void* user_data) {
    std::unique_ptr<ScanResult> result(static_cast<ScanResult*>(user_data));
    if (result->generation != s_generation.load() || s.screen == nullptr) {
        return;
    }
    s.all = std::move(result->books);
    s.loaded = true;
    ApplyFilter();
    if(s.filter!=0||!s.query.empty())EnsureIndex();
    ESP_LOGI(kTag, "books=%u", static_cast<unsigned>(s.books.size()));
}

// Vietnamese search ignores case and common accents. Original metadata is
// never modified. Author indexing happens in bounded Storage jobs on demand.
static std::string SearchKey(const std::string& text) {
    std::string out;
    for(size_t i=0;i<text.size();) {
        const auto lead=static_cast<unsigned char>(text[i]);
        uint32_t cp=lead;size_t n=1;
        if((lead&0xe0)==0xc0){cp=lead&31;n=2;}
        else if((lead&0xf0)==0xe0){cp=lead&15;n=3;}
        else if((lead&0xf8)==0xf0){cp=lead&7;n=4;}
        if(i+n>text.size())break;
        for(size_t j=1;j<n;++j)cp=(cp<<6)|(static_cast<unsigned char>(text[i+j])&63);
        if(cp<128){out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(cp))));}
        else if(cp>=0x300&&cp<=0x36f){} // combining marks
        else {
            const char32_t* groups[]={U"àáảãạăằắẳẵặâầấẩẫậÀÁẢÃẠĂẰẮẲẴẶÂẦẤẨẪẬ",U"èéẻẽẹêềếểễệÈÉẺẼẸÊỀẾỂỄỆ",U"ìíỉĩịÌÍỈĨỊ",U"òóỏõọôồốổỗộơờớởỡợÒÓỎÕỌÔỒỐỔỖỘƠỜỚỞỠỢ",U"ùúủũụưừứửữựÙÚỦŨỤƯỪỨỬỮỰ",U"ỳýỷỹỵỲÝỶỸỴ",U"đĐ"};
            const char latin[]="aeiouyd";bool found=false;
            for(int k=0;k<7&&!found;++k)for(auto* p=groups[k];*p;++p)if(*p==cp){out.push_back(latin[k]);found=true;break;}
            if(!found)out.append(text,i,n);
        }
        i+=n;
    }
    return out;
}
static void ApplyFilter(){
    if(!s.screen)return;
    s.books.clear();s.groups.clear();s.reading_count=0;
    s.shown_books=-1;s.shown_reading=-1;
    const bool group_list=GroupList();
    const bool pending=GroupsPending();
    const std::string query=SearchKey(s.query);
    for(auto& b:s.all) {
        if(!query.empty()&&SearchKey(b.title).find(query)==std::string::npos&&
           SearchKey(b.author).find(query)==std::string::npos&&SearchKey(b.path).find(query)==std::string::npos)
            continue;
        if(s.filter!=0){
            if(pending)continue; // Never classify unindexed EPUBs as unknown.
            auto group=GroupFor(b);
            if(group_list){
                if(DetectFormatByPath(b.path.c_str())==BookFormat::kEpub){
                    group.cover_path=b.path;
                    group.cover_sort_key=SearchKey(b.title);
                }
                ml_library::AddGroup(s.groups,std::move(group));continue;
            }
            if(group.key!=s.group_key)continue;
        }
        BookSession::ProgressPeek peek;
        if(BookProgressCacheTryGet(b.path.c_str(),peek)) b.progress_x10=peek.progress_x10;
        if(IsReading(b.progress_x10)) ++s.reading_count;
        s.books.push_back(b);
    }
    if(group_list)ml_library::SortGroups(s.groups);
    else if(s.filter!=0)std::stable_sort(s.books.begin(),s.books.end(),[](const Book& a,const Book& b){
        return SearchKey(a.title)<SearchKey(b.title);
    });
    for(int i=0;i<3;++i)if(s.tabs[i]){
        lv_obj_set_style_border_width(s.tabs[i],i==s.filter?3:0,0);
        lv_obj_set_style_border_side(s.tabs[i],LV_BORDER_SIDE_BOTTOM,0);
    }
    if(s.group_back)lv_obj_set_flag(s.group_back,LV_OBJ_FLAG_HIDDEN,s.group_key.empty());
    if(s.empty)lv_label_set_text(s.empty,pending?"Reading book metadata…":
        (!s.query.empty()?"No matching books.":(s.filter==2?"No collections. Create folders on the SD card.":"No books. Tap Import to get started.")));
    s.page=0;ShowPage();
}
static void LeaveGroup(){
    if(s.group_key.empty())return;
    s.group_key.clear();s.group_label.clear();
    ApplyFilter();
    s.page=std::clamp(s.group_page,0,PageCount()-1);
    if(s.page)ShowPage();
}
struct IndexBatch{uint32_t generation;size_t start;std::vector<Book> books;bool ok=false;};
static void IndexNext();
static void ApplyIndex(void* arg){
    std::unique_ptr<IndexBatch> batch(static_cast<IndexBatch*>(arg));
    if(!s.screen||batch->generation!=s_generation.load())return;
    if(!batch->ok){s.indexing=false;ScreenShowToast("SD card not ready. Tap the group tab to retry.");return;}
    for(size_t i=0;i<batch->books.size();++i){
        const size_t idx=batch->start+i;
        if(idx<s.all.size()&&s.all[idx].path==batch->books[i].path) {
            // The asynchronous metadata batch may predate a progress result.
            batch->books[i].progress_x10=s.all[idx].progress_x10;
            s.all[idx]=std::move(batch->books[i]);
        }
    }
    s.index_pos=batch->start+batch->books.size();
    IndexNext();
}
static void IndexNext(){
    if(!s.screen||!s.indexing)return;
    while(s.index_pos<s.all.size()&&s.all[s.index_pos].indexed)++s.index_pos;
    if(s.index_pos>=s.all.size()){s.indexing=false;if(s.filter!=0||!s.query.empty())ApplyFilter();return;}
    const size_t start=s.index_pos,end=std::min(start+size_t(12),s.all.size());
    std::vector<Book> books(s.all.begin()+start,s.all.begin()+end);
    const auto generation=s_generation.load();
    if(!TaskExecutor::Schedule([generation,start,books=std::move(books)]() mutable {
        if(generation!=s_generation.load())return;
        auto batch=std::unique_ptr<IndexBatch>(new(std::nothrow) IndexBatch{generation,start,std::move(books),false});
        if(!batch)return;
        {
            SdAccessTransaction transaction;
            if(transaction&&!SdAccessIsQuiescing()){
                batch->ok=true;
                for(auto& b:batch->books){
                    if(generation!=s_generation.load())return;
                    if(!b.indexed&&DetectFormatByPath(b.path.c_str())==BookFormat::kEpub){
                        EpubDocument doc;
                        if(doc.Open(b.path.c_str(),false)){
                            if(!doc.Title().empty())b.title=doc.Title();
                            b.author=doc.Author();doc.Close();
                        }
                    }
                    b.indexed=true;
                }
            }
        }
        auto* raw=batch.release();if(!ScreenLvAsync(ApplyIndex,raw))delete raw;
    },TaskDomain::Storage)){s.indexing=false;ScreenShowToast("Busy. Try again.");}
}
static void EnsureIndex(){
    if(!s.loaded||s.indexing||std::none_of(s.all.begin(),s.all.end(),[](const Book& b){return !b.indexed;}))return;
    s.indexing=true;s.index_pos=0;IndexNext();
}
static void OnFilter(lv_event_t* e){
    s.filter=static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    s.group_key.clear();s.group_label.clear();s.group_page=0;
    ApplyFilter();
    if(s.filter!=0)EnsureIndex();
}
static void CloseSearch(){
    if(s.search_keyboard&&lv_obj_is_valid(s.search_keyboard))lv_obj_delete(s.search_keyboard);
    if(s.search_panel&&lv_obj_is_valid(s.search_panel))lv_obj_delete(s.search_panel);
    s.search_keyboard=nullptr;s.search_panel=nullptr;s.search_text=nullptr;
}
static void ApplySearch(void*){
    if(!s.screen||!s.search_panel)return;
    s.query=s.draft;CloseSearch();s.group_key.clear();s.group_label.clear();s.group_page=0;ApplyFilter();
    if(!s.query.empty())EnsureIndex();
}
static void SearchKeyboard(ScreenKeyboardEvent event,const char* text,void*){
    if(!s.search_text)return;
    if(event==ScreenKeyboardEvent::kConfirm){lv_async_call(ApplySearch,nullptr);return;}
    if(event==ScreenKeyboardEvent::kClear)s.draft.clear();
    if(event==ScreenKeyboardEvent::kInsert&&text&&s.draft.size()<120)s.draft+=text;
    if(event==ScreenKeyboardEvent::kBackspace&&!s.draft.empty()){
        size_t n=s.draft.size()-1;while(n>0&&(static_cast<unsigned char>(s.draft[n])&0xc0)==0x80)--n;s.draft.resize(n);
    }
    lv_label_set_text(s.search_text,(s.draft+"|").c_str());
}
static void OnSearch(lv_event_t*){
    if(!s.screen||s.search_panel)return;
    s.draft=s.query;
    auto* panel=MlBox(s.screen,false);s.search_panel=panel;
    lv_obj_set_size(panel,LV_HOR_RES,LV_VER_RES);lv_obj_add_flag(panel,LV_OBJ_FLAG_CLICKABLE);
    auto* col=MlColumn(panel,16);lv_obj_set_pos(col,MlD(18),MlD(28));lv_obj_set_width(col,LV_HOR_RES-2*MlD(18));
    MlLabel(col,"Find books",MlText::Page);
    MlLabel(col,"Title or author",MlText::Meta);
    s.search_text=MlLabel(col,(s.draft+"|").c_str(),MlText::Body,LV_HOR_RES-2*MlD(18),LV_LABEL_LONG_WRAP);
    auto* row=MlRow(col,10);
    MlPillButton(row,"Find",true,44,[](lv_event_t*){lv_async_call(ApplySearch,nullptr);});
    MlPillButton(row,"Cancel",false,44,[](lv_event_t*){lv_async_call([](void*){CloseSearch();},nullptr);});
    s.search_keyboard=ScreenKeyboardCreate(s.screen,SearchKeyboard);
    if(s.search_keyboard){ScreenKeyboardReset(s.search_keyboard);lv_obj_move_foreground(s.search_keyboard);}
}
static lv_obj_t* CreatePendingBook() {
    std::string path;
    path.swap(s_pending_open);
    return BookScreen::CreateForPath(path);
}

static void OpenPendingAsync(void*) {
    if (!s_pending_open.empty()) {
        ScreenNavigateTo(CreatePendingBook);
    }
}

static void OnRowClicked(lv_event_t* e) {
    const int index = s.page * kPerPage + static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    if(GroupList()){
        if(index<0||index>=static_cast<int>(s.groups.size()))return;
        s.group_page=s.page;s.group_key=s.groups[index].key;s.group_label=s.groups[index].label;
        ApplyFilter();return;
    }
    if (index < 0 || index >= static_cast<int>(s.books.size())) {
        return;
    }
    s_pending_open = s.books[index].path;
    if (lv_async_call(OpenPendingAsync, nullptr) != LV_RESULT_OK) {
        s_pending_open.clear();
    }
}

static bool TurnPage(int delta) {
    const int next = std::clamp(s.page + delta, 0, PageCount() - 1);
    if (next != s.page) {
        s.page = next;
        ShowPage();
    }
    return true;
}

static void OnPrev(lv_event_t*) {
    TurnPage(-1);
}

static void OnNext(lv_event_t*) {
    TurnPage(1);
}

static void OnTransfer(lv_event_t*) {
    MlOpenTab(MlTab::Transfer);
}

static bool OnKey(const char* key) {
    if (key == nullptr) {
        return false;
    }
    if(s.search_panel){if(std::strcmp(key,"vk_home")==0)CloseSearch();return true;}
    if(std::strcmp(key,"vk_home")==0&&!s.group_key.empty()){LeaveGroup();return true;}
    if (std::strcmp(key, "vk_next") == 0) {
        return TurnPage(1);
    }
    if (std::strcmp(key, "vk_prev") == 0) {
        return TurnPage(-1);
    }
    return false;
}

static bool OnPageKey(const char* key, bool long_press) {
    if (long_press) {
        return true;
    }
    return OnKey(key);
}

static void OnTimer(lv_timer_t*) {
    if (s.screen != nullptr && s.screen == lv_screen_active() && s.loaded) {
        RefreshProgress();
    }
}

static lv_obj_t* RoundIconButton(lv_obj_t* parent, const char* symbol, lv_event_cb_t cb) {
    auto* button = MlBox(parent, false);
    lv_obj_set_size(button, MlD(44), MlD(40));
    lv_obj_set_style_radius(button, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_color(button, UiColorForeground(), 0);
    lv_obj_set_style_border_width(button, std::max<lv_coord_t>(2, MlD(1)), 0);
    lv_obj_add_flag(button, LV_OBJ_FLAG_CLICKABLE);
    HapticAttachClick(button);
    lv_obj_add_event_cb(button, cb, LV_EVENT_CLICKED, nullptr);
    auto* icon = lv_label_create(button);
    lv_obj_set_style_text_font(icon, &font_awesome_30_1, 0);
    lv_obj_set_style_text_color(icon, UiColorForeground(), 0);
    lv_label_set_text(icon, symbol);
    lv_obj_center(icon);
    return button;
}

lv_obj_t* MonoleafLibrary_Create() {
    s_generation.fetch_add(1);
    s_cover_epoch.fetch_add(1);
    if (s.timer != nullptr) {
        lv_timer_delete(s.timer);
    }
    s = LibraryUi{};
    std::vector<std::string> recent;
    BookHomeSnapshotLoadRecentAbsPaths(recent);
    s.latest = recent.empty() ? std::string() : recent.front();

    lv_obj_t* scr = lv_obj_create(nullptr);
    lv_obj_set_style_bg_color(scr, UiColorBackground(), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    s.screen = scr;
    lv_obj_add_event_cb(
        scr,
        [](lv_event_t* e) {
            if (lv_event_get_target(e) == s.screen) {
                s_generation.fetch_add(1);
                s_cover_epoch.fetch_add(1);
                if (s.timer != nullptr) {
                    lv_timer_delete(s.timer);
                }
                s = LibraryUi{};
            }
        },
        LV_EVENT_DELETE, nullptr);
    ScreenSetIsHome(false);
    EpdStatusBar status = ScreenCreateStatusBar(scr);

    auto* root = MlBox(scr, false);
    lv_obj_set_pos(root, 0, status.height);
    lv_obj_set_size(root, LV_HOR_RES, LV_VER_RES - status.height);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(root, MlD(16), 0);
    lv_obj_set_style_pad_row(root, MlD(6), 0);

    MlAtelierArt(root,true,0);
    // Editorial header.
    auto* header = MlRow(root, 0);
    lv_obj_set_size(header, LV_PCT(100), MlD(50));
    lv_obj_set_flex_align(header, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    MlLabel(header, "Library", MlText::Page);
    auto* actions=MlRow(header,6);
    MlPillButton(actions,"Find",false,36,OnSearch);
    MlPillButton(actions,"+",false,36,OnTransfer);
    auto* titles = MlRow(root, 4);
    lv_obj_set_width(titles,LV_PCT(100));
    lv_obj_set_style_pad_left(titles, MlD(4), 0);
    s.group_back=MlPillButton(titles,"‹ Back",false,28,[](lv_event_t*){LeaveGroup();});
    lv_obj_add_flag(s.group_back,LV_OBJ_FLAG_HIDDEN);
    s.subtitle = MlLabel(titles, "", MlText::Meta);
    lv_obj_set_width(s.subtitle,0);lv_obj_set_flex_grow(s.subtitle,1);lv_label_set_long_mode(s.subtitle,LV_LABEL_LONG_DOT);
    auto* tabs=MlRow(root,8);
    lv_obj_set_size(tabs,LV_PCT(100),MlD(34));
    lv_obj_set_flex_align(tabs,LV_FLEX_ALIGN_SPACE_BETWEEN,LV_FLEX_ALIGN_CENTER,LV_FLEX_ALIGN_CENTER);
    const char* names[]={"Recent","Authors","Collections"};
    for(int i=0;i<3;++i){
        auto* tab=MlBox(tabs,false);s.tabs[i]=tab;
        lv_obj_set_style_bg_opa(tab,LV_OPA_TRANSP,0);
        lv_obj_set_size(tab,MlD(i==2?116:94),MlD(34));
        lv_obj_set_style_border_color(tab,UiColorForeground(),0);
        auto* label=MlLabel(tab,names[i],MlText::Body);lv_obj_center(label);
        lv_obj_add_flag(tab,LV_OBJ_FLAG_CLICKABLE);HapticAttachClick(tab);
        lv_obj_add_event_cb(tab,OnFilter,LV_EVENT_CLICKED,reinterpret_cast<void*>(static_cast<intptr_t>(i)));
    }

    const lv_coord_t inner_w = LV_HOR_RES - 2 * MlD(16);
    auto* card = MlColumn(root, 0);
    lv_obj_set_width(card, LV_PCT(100));
    lv_obj_set_style_pad_hor(card, 0, 0);
    lv_obj_set_style_pad_ver(card, MlD(2), 0);
    lv_obj_set_style_margin_top(card, MlD(8), 0);
    const lv_coord_t cover_w = MlD(73);
    const lv_coord_t right_w = MlD(45);
    const lv_coord_t text_w = inner_w - cover_w - MlD(10);
    for (int i = 0; i < kPerPage; ++i) {
        RowUi& row = s.rows[i];
        row.row = MlRow(card, 10);
        lv_obj_set_size(row.row, LV_PCT(100), MlD(94));
        // White space separates books.
        lv_obj_add_flag(row.row, LV_OBJ_FLAG_CLICKABLE);
        HapticAttachClick(row.row);
        lv_obj_add_event_cb(row.row, OnRowClicked, LV_EVENT_CLICKED, reinterpret_cast<void*>(static_cast<intptr_t>(i)));
        row.cover = MlBox(row.row, false);
        lv_obj_set_size(row.cover,cover_w,MlD(86));
        lv_obj_set_style_border_color(row.cover,UiColorForeground(),0);
        lv_obj_set_style_border_width(row.cover,0,0);
        lv_obj_set_style_bg_opa(row.cover,LV_OPA_TRANSP,0);
        auto* text = MlColumn(row.row, 3);
        lv_obj_set_width(text, text_w);
        // Explicit line budgets: long titles may use two lines, author and
        // progress one line each. LVGL ellipsizes within the fixed height.
        row.title = MlLabel(text, "", MlText::Title, text_w, LV_LABEL_LONG_DOT);
        lv_obj_set_height(row.title, LV_SIZE_CONTENT);
        lv_obj_set_style_max_height(row.title, 2 * lv_font_get_line_height(MlFont(MlText::Title)),0);
        row.author = MlLabel(text, "", MlText::Meta, text_w, LV_LABEL_LONG_DOT);
        lv_obj_set_height(row.author, lv_font_get_line_height(MlFont(MlText::Meta)));
        row.sub = MlLabel(text, "", MlText::Meta, text_w, LV_LABEL_LONG_DOT);
        lv_obj_set_height(row.sub, lv_font_get_line_height(MlFont(MlText::Meta)));
        auto* progress_row=MlRow(text,6);
        lv_obj_set_size(progress_row,text_w,lv_font_get_line_height(MlFont(MlText::Meta)));
        row.progress=MlProgress(progress_row,text_w-right_w-MlD(6),4,0);
        row.status=MlLabel(progress_row,"",MlText::Meta,right_w);
        lv_obj_set_style_text_align(row.status,LV_TEXT_ALIGN_RIGHT,0);
        row.resume=MlLabel(text,"Read",MlText::MetaBold,right_w);
        lv_obj_add_flag(row.resume, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(row.row, LV_OBJ_FLAG_HIDDEN);
    }
    s.empty = MlLabel(card, "No books. Copy EPUB files to the SD card or tap Import.",
                      MlText::Body, inner_w, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_pad_ver(s.empty, MlD(14), 0);
    lv_obj_add_flag(s.empty, LV_OBJ_FLAG_HIDDEN);

    // Pager: ‹  Trang 1 / 4  ›
    auto* pager = MlRow(root, 12);
    lv_obj_set_width(pager, LV_PCT(100));
    lv_obj_set_flex_align(pager, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    RoundIconButton(pager, FONT_AWESOME_ANGLE_LEFT, OnPrev);
    s.page_label = MlLabel(pager, "", MlText::MetaBold);
    RoundIconButton(pager, FONT_AWESOME_ANGLE_RIGHT, OnNext);

    // Invisible UI: no persistent Home shortcut bar on library.

    VkKeyScreenDesc desc;
    desc.factory = MonoleafLibrary_Create;
    desc.on_key = OnKey;
    desc.on_page_key = OnPageKey;
    VkKey_AttachScreen(scr, kScreenName, desc);

    s.timer = lv_timer_create(OnTimer, 1000, nullptr);
    ApplyFilter();
    StartScan();
    return scr;
}
