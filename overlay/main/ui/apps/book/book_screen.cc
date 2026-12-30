
#include <atomic>
#include <cerrno>
#include <new>
#include <string>
#include <utility>
#include <vector>
#include <esp_log.h>
#include <lvgl.h>
#include <unistd.h>
#include "sysmgmt/tasks/task_executor.h"
#include "ui/apps/book/book_screen.h"
#include "assets/lang_config.h"
#include "boards/common/storage/SdCardManager.hpp"
#include "boards/common/storage/sd_access.h"
#include "business/reader/book_home_snapshot.h"
#include "business/reader/book_library.h"
#include "business/reader/monoleaf_last_page.h"
#include "business/reader/reader.h"
#include "infra/monoleaf_picture_first.h"
#include "infra/storage/settings.h"
#include "ui/apps/book/book_font_runtime.h"
#include "ui/apps/book/book_geom.h"
#include "ui/apps/book/book_nav.h"
#include "ui/apps/book/book_screen_priv.h"
#include "ui/apps/book/book_text_util.h"
#include "ui/apps/book/book_vk.h"
#include "ui/apps/book/reader/book_layout_debounce.h"
#include "ui/apps/book/reader/monoleaf_kosync_reader.h"
#include "ui/apps/book/reader/monoleaf_opening_page.h"
#include "ui/apps/book/reader/book_reader_body.h"
#include "ui/apps/book/reader/book_reader_orient.h"
#include "ui/apps/book/reader/book_reader_overlay.h"
#include "ui/apps/book/reader/book_toc_footer.h"
#include "ui/apps/book/settings/book_font_multi.h"
#include "ui/apps/book/settings/book_settings_sheet.h"
#include "ui/apps/book/settings/book_ttf_panel.h"
#include "ui/apps/book/shelf/book_bookshelf.h"
#include "ui/apps/book/shelf/book_home.h"
#include "ui/apps/book/shelf/book_shelf_ops.h"
#include "ui/home/home_screen.h"
#include "ui/common/widgets/screen_common.h"
#include "ui/common/runtime/input/vk_key_handler.h"
#include "ui/common/drawing/ui_theme.h"
#include "ui/common/runtime/screen_common_nav.h"
#include "ui/common/runtime/lvgl/ui_dispatch.h"

ScreenPaintCoalesce s_reader_paint{};
ScreenPaintCoalesce s_shelf_check_paint{};
ScreenPaintCoalesce s_toc_paint{};
ScreenPaintCoalesce s_settings_sheet_paint{};  // 设置卡：连点只记状态，抬起后一次刷控件

BookUiState::BookUiState() {}

static BookUiState s_ui_state;

BookUiState& Book_State() {
    return s_ui_state;
}

static std::string s_boot_resume_path;

void PrepareBookEntry(BookUiState::NavRoot root) {
    auto& st = Book_State();
    CancelShelfDirectory();
    ReleaseReaderSessionForLeave();
    st.shelf.shelf_multi = false;
    st.shelf.shelf_selected.clear();
    st.shelf.multi_bar = nullptr;
    st.shelf.shelf_back_btn = nullptr;
    st.shelf.shelf_manage_btn = nullptr;
    st.shelf.reading_layout = root == BookUiState::NavRoot::kShelf && UiThemeIsReading();
    st.shelf.back_root = root;
    CancelListCoverFill();
    st.shelf.recent_covers.clear();
    st.shelf.shelf_covers.clear();

    ScreenPaintCoalesceReset(&s_shelf_check_paint);
    ScreenSetIsHome(false);
}

lv_obj_t* BookScreen::Create() {
    auto& st = Book_State();
    if (UiThemeIsReading()) {
        st.shelf.list_page = 0;
        st.shelf.shelf_dir = kDefaultBooksDir;
        st.shelf.shelf_query.clear();
        return CreateBookshelfScreen();
    }
    PrepareBookEntry(BookUiState::NavRoot::kHome);

    // One canonical Monoleaf Home, after reader cleanup and resume.
    return HomeScreen::Create();

}

lv_obj_t* BookScreen::CreateLatest() {
    return CreateRecent(BookHomeSnapshotLoadLatestAbsPath());
}

lv_obj_t* BookScreen::CreateRecent(const std::string& path) {
    if (path.empty() || !SdCardManager::GetInstance().IsMounted()) {
        return Create();
    }
    PrepareBookEntry(BookUiState::NavRoot::kHome);
    auto& shelf = Book_State().shelf;
    shelf.books.clear();
    try {
        auto& book = shelf.books.emplace_back();
        book.path = path;
        book.title = TitleFromPath(path.c_str());
        book.format = DetectFormatByPath(path.c_str());
    } catch (const std::bad_alloc&) {
        shelf.books.clear();
        ESP_LOGE(TAG, "operation=open_recent stage=prepare_book result=no_memory");
        return Create();
    }
    shelf.selected = 0;
    return CreateReaderScreen(shelf.books.front());
}

lv_obj_t* BookScreen::CreateForPath(const std::string& path) {
    return CreateRecent(path);
}

bool BookScreen::BootResumeWaiting() {
    return !Settings("reader_boot").GetString("book").empty();
}

bool BookScreen::LoadBootResume() {
    Settings settings("reader_boot", true);
    s_boot_resume_path = settings.GetString("book");
    if (s_boot_resume_path.empty()) {
        return false;
    }
    settings.EraseKey("book");
    if (!settings.Commit() || !settings.GetString("book").empty()) {
        ESP_LOGE("BookBoot", "boot resume consumption failed; opening home");
        s_boot_resume_path.clear();
        return false;
    }
    return true;
}

lv_obj_t* BookScreen::CreateBootResume() {
    std::string path = std::move(s_boot_resume_path);
    s_boot_resume_path.clear();
    if (path.empty()) {
        ESP_LOGD("BookBoot", "resume skipped reason=no_record");
        return HomeScreen::Create();
    }
    SdAccessTransaction transaction;
    const char* reason = nullptr;
    int file_error = 0;
    if (!SdCardManager::GetInstance().IsMounted()) {
        reason = "sd_unmounted";
    } else if (!transaction) {
        reason = "transaction_rejected";
    } else if (access(path.c_str(), R_OK) != 0) {
        file_error = errno;
        reason = file_error == ENOENT ? "file_missing" : "file_access";
    }
    if (reason) {
        ESP_LOGW("BookBoot", "resume unavailable reason=%s errno=%d; opening home", reason, file_error);
        return HomeScreen::Create();
    }
    ESP_LOGI("BookBoot", "restoring reader");
    return CreateRecent(path);
}

bool BookScreen::PreparePowerOff() {
    static std::atomic<int> saved{0};  // 0 未投递，1 写入中，2 已完成
    auto& st = Book_State();
    if (!st.reader.powering_off) {
        st.reader.powering_off = true;
        OnEnterStandby();
    }
    if (ReaderWorkersBusy()) {
        return false;
    }
    if (saved.load(std::memory_order_acquire) == 2) {
        return true;
    }
    if (saved.load(std::memory_order_acquire) == 1) {
        return false;
    }
    picture_first::Cancel();
    std::string path;
    SdAccessPermit permit;
    if (st.reader.read_scr && st.reader.read_scr == lv_screen_active() && !st.reader.deferred_cleanup &&
        st.reader.session && st.reader.session->IsOpen()) {
        EndReadingTimeTracking();
        MonoleafKosyncOnPowerOff();  // Monoleaf: KOReader sync, only while Wi-Fi is still connected
        if (!st.reader.session->SaveProgress()) {
            ESP_LOGE("BookBoot", "shutdown progress enqueue failed; retaining last saved position");
        }
        ReaderPageKeep(true);  // Monoleaf: the book is opened again with this page
        path = st.reader.session->Info().path;
    }
    BookHomeSnapshotSaveReadingSeconds();
    // Storage 串行队列先完成此前提交的 .pos 写入，再持久化具体书籍的恢复记录。
    saved.store(1, std::memory_order_release);
    if (!TaskExecutor::Schedule(
            [path = std::move(path)] {
                Settings settings("reader_boot", true);
                const bool written = path.empty() ? settings.EraseKey("book") : settings.SetString("book", path);
                const bool ok = written && settings.Commit() && settings.GetString("book") == path;
                if (!ok) {
                    ESP_LOGE("BookBoot", "shutdown resume record failed");
                } else {
                    ESP_LOGI("BookBoot", "shutdown resume saved reader=%d", !path.empty());
                }
                {
                    SdAccessPermit permit;
                    SaveLastPage();  // Monoleaf: also of a book that was closed a moment ago
                }
                saved.store(2, std::memory_order_release);
            },
            TaskDomain::Storage)) {
        saved.store(2, std::memory_order_release);
        ESP_LOGE("BookBoot", "shutdown resume scheduling failed");
    }
    return false;
}

bool BookScreen::FontEdgeGesture(bool open) {
    auto& reader=Book_State().reader;
    if(!reader.read_scr || reader.read_scr!=lv_screen_active() || reader.standby_paused ||
       reader.read_chrome!=BookUiState::ReadChrome::kReading || reader.opening.load() ||
       !reader.session || !reader.session->IsOpen()) return false;
    if(open) OpenReadFontSettings();
    return true;
}
