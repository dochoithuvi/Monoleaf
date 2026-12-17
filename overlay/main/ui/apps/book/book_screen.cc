
#include <atomic>
#include <cerrno>
#include <string>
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
#include "business/reader/reader.h"
#include "infra/storage/settings.h"
#include "ui/apps/book/book_font_runtime.h"
#include "ui/apps/book/book_geom.h"
#include "ui/apps/book/book_nav.h"
#include "ui/apps/book/book_screen_priv.h"
#include "ui/apps/book/book_text_util.h"
#include "ui/apps/book/book_vk.h"
#include "ui/apps/book/reader/book_layout_debounce.h"
#include "ui/apps/book/reader/book_reader_body.h"
#include "ui/apps/book/reader/book_reader_orient.h"
#include "ui/apps/book/reader/book_reader_overlay.h"
#include "ui/apps/book/reader/book_toc_footer.h"
#include "ui/apps/book/settings/book_font_multi.h"
#include "ui/apps/book/settings/book_settings_sheet.h"
#include "ui/apps/book/settings/book_ttf_panel.h"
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

static BookUiState s_ui_state;

BookUiState& Book_State() {
    return s_ui_state;
}

static std::string s_boot_resume_path;

static lv_obj_t* CreateBookHome(bool continue_latest, const std::string& resume_path = {}) {
    auto& st = Book_State();
    CancelShelfDirectory();
    ReleaseReaderSessionForLeave();
    st.shelf.shelf_multi = false;
    st.shelf.shelf_selected.clear();
    st.shelf.shelf_suppress_click_until_us = 0;
    st.shelf.shelf_suppress_click_idx = -1;
    st.shelf.multi_bar = nullptr;
    st.shelf.back_root = BookUiState::NavRoot::kHome;
    CancelListCoverFill();
    st.shelf.recent_covers.clear();
    st.shelf.shelf_covers.clear();

    ScreenSetIsHome(false);

    if (continue_latest && !ReaderWorkersBusy() && !st.reader.deferred_cleanup &&
        SdCardManager::GetInstance().IsMounted()) {
        const std::string latest = resume_path.empty() ? BookHomeSnapshotLoadLatestAbsPath() : resume_path;
        if (!latest.empty()) {
            BookInfo info;
            info.path = latest;
            info.title = TitleFromPath(latest.c_str());
            info.format = DetectFormatByPath(latest.c_str());
            st.shelf.books = {info};
            for (size_t i = 0; i < st.shelf.books.size(); ++i) {
                if (st.shelf.books[i].path == latest) {
                    st.shelf.selected = static_cast<int>(i);
                    return CreateReaderScreen(st.shelf.books[i]);
                }
            }
        }
    }

    // One canonical Monoleaf Home, after reader cleanup and resume.
    return HomeScreen::Create();

}

lv_obj_t* BookScreen::Create() {
    return CreateBookHome(false);
}

lv_obj_t* BookScreen::CreateLatest() {
    return CreateBookHome(true);
}

lv_obj_t* BookScreen::CreateForPath(const std::string& path) {
    return CreateBookHome(true, path);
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
    return CreateBookHome(true, path);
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
    std::string path;
    SdAccessPermit permit;
    if (st.reader.read_scr && st.reader.read_scr == lv_screen_active() && !st.reader.deferred_cleanup &&
        st.reader.session && st.reader.session->IsOpen()) {
        EndReadingTimeTracking();
        if (!st.reader.session->SaveProgress()) {
            ESP_LOGE("BookBoot", "shutdown progress enqueue failed; retaining last saved position");
        }
        path = st.reader.session->Info().path;
    }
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
