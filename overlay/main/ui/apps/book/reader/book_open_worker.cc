
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <string>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/task.h>
#include <lvgl.h>
#include <unistd.h>
#include "sysmgmt/power/policy/power_policy.h"
#include "infra/tasks/task_create.h"
#include "assets/lang_screen.h"
#include "ui/common/drawing/ui_theme.h"
#include "ui/apps/book/shelf/book_shelf_ops.h"
#include "ui/apps/book/reader/book_open_worker.h"
#include "assets/lang_config.h"
#include "assets/lang_reader.h"
#include "boards/common/storage/sd_access.h"
#include "infra/storage/sd_data_layout.h"
#include "infra/storage/sd_paths.h"
#include "business/reader/book_cover_sidecar.h"
#include "business/reader/monoleaf_epub_jobs.h"
#include "business/reader/monoleaf_kept_book.h"
#include "sysmgmt/tasks/task_executor.h"
#include "business/reader/reader.h"
#include "ui/common/drawing/adapter/lv_adapter_display.h"
#include "ui/apps/book/book_font_runtime.h"
#include "ui/apps/book/book_geom.h"
#include "ui/apps/book/book_nav.h"
#include "ui/apps/book/reader/monoleaf_bookmark_export.h"
#include "ui/apps/book/reader/monoleaf_dictionary_card.h"
#include "ui/apps/book/reader/monoleaf_kosync_reader.h"
#include "ui/apps/book/reader/monoleaf_opening_page.h"
#include "ui/apps/book/book_screen.h"
#include "ui/home/home_minimal.h"
#include "ui/apps/book/book_screen_priv.h"
#include "ui/apps/book/book_text_util.h"
#include "ui/apps/book/reader/book_auto_turn.h"
#include "ui/apps/book/reader/book_layout_debounce.h"
#include "ui/apps/book/reader/book_layout_worker.h"
#include "ui/apps/book/reader/book_reader_body.h"
#include "ui/apps/book/reader/book_reader_overlay.h"
#include "ui/apps/book/settings/book_font_multi.h"
#include "ui/apps/book/settings/book_settings_sheet.h"
#include "business/reader/book_tap_zones.h"
#include "ui/apps/book/shelf/book_bookshelf.h"
#include "ui/apps/book/shelf/book_home.h"
#include "ui/common/widgets/screen_common.h"
#include "ui/common/runtime/modal.h"
#include "ui/common/runtime/input/vk_key_handler.h"
#include "ui/common/runtime/screen_common_nav.h"
#include "ui/common/runtime/lvgl/ui_dispatch.h"

struct OpenProgressMsg {
    uint32_t token = 0;
    int percent = 0;
};

struct OpenWorkerArg : ScreenUiCompletion {
    uint32_t token = 0;
    bool ok = false;
    BookInfo info; // 接纳时拷贝，后台结束后释放字符串再交付结果
    OpeningPageRequest last_page;  // Monoleaf: shown before the book is there
};

static std::unique_ptr<OpenWorkerArg> s_deferred_open; // 仅在UI任务持有，待机后恢复呈现

static void AsyncOpenDone(void* user_data);

// Monoleaf 1.5.8: at book open the first page goes before background work. The page job starts in the same UI
// callback (it used to wait for the next UI poll), and the Home cover prewarm, which reads the card and decodes an
// image, waits until that page is published (or 3 s at most).
// 1.8.4: ... and is on its way to the panel. KOReader sync waits as well: asking for the position took up to 0.25 s of the
// UI task in the logs, and its connection had a share of both cores while the first page was made.
// 1.8.8: ... and is seen. The cover for Home was read and decoded while the panel drew the page, which then took 0.82 s and not
// 0.69 s (log of 1.8.7), and reading the book for the cover took 0.6 s and not 0.04 s.
static constexpr bool kOpenFastFirstPage = true;
static constexpr uint32_t kPostOpenLookMs = 20;
struct PostOpenWork {
    bool pending = false;
    bool published = false;
    uint32_t token = 0;
    std::string path, title, author;
    lv_timer_t* fallback = nullptr;
};
static PostOpenWork s_post_open;  // UI task only
static void RunPostOpenWork();

static void OnPostOpenTimer(lv_timer_t*) {
    const bool drawing = s_reader_paint.seq.load() != s_reader_paint.done.load() || TextPictureNotSeen();
    if (!Book_State().reader.standby_paused && !(s_post_open.published && drawing)) {
        RunPostOpenWork();
    }
}

static UiModal s_window_modal;

static void AsyncOpenProgress(void* user_data) {
    auto* msg = static_cast<OpenProgressMsg*>(user_data);
    auto& st = Book_State();
    if (msg->token == st.reader.open_token.load() && st.reader.opening.load() && !st.reader.standby_paused &&
        st.reader.content != nullptr) {
        ShowOpenProgress(msg->percent);
    }
    delete msg;
}

static void OnOpenProgress(int percent, void* user) {
    auto* msg = new (std::nothrow) OpenProgressMsg{};
    if (!msg) {
        return;
    }
    msg->token = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(user));
    msg->percent = percent;
    if (!ScreenLvAsync(AsyncOpenProgress, msg)) {
        delete msg;
    }
}

static void AsyncOpenDone(void* user_data) {
    std::unique_ptr<OpenWorkerArg> msg(static_cast<OpenWorkerArg*>(user_data));
    auto& st = Book_State();
    st.reader.opening.store(false);
    ESP_LOGI(TAG, "AsyncOpenDone begin ok=%d", msg->ok ? 1 : 0);

    if (msg->token != st.reader.open_token.load() || st.reader.deferred_cleanup || st.reader.content == nullptr) {
        FinishDeferredCleanup();
        return;
    }

    if (!msg->ok || !st.reader.session || !st.reader.session->IsOpen()) {
        if (st.reader.read_chrome == BookUiState::ReadChrome::kSettings) {
            HideReadChrome();  // Monoleaf: the sheet came with the kept page
        }
        EndReadingTimeTracking();
        ReleaseBookFont();
        ShowLayoutPicture("failed");
        const auto error = st.reader.session ? st.reader.session->Error() : BookReadError::kInvalidData;
        const char* message = LangString_BOOK_OPEN_FAILED_DATA;
        switch (error) {
            case BookReadError::kFileIo:
                message = LangString_BOOK_OPEN_FAILED_IO;
                break;
            case BookReadError::kNoMemory:
                message = LangString_BOOK_OPEN_FAILED_MEMORY;
                break;
            case BookReadError::kCacheIo:
                message = LangString_BOOK_OPEN_FAILED_CACHE;
                break;
            case BookReadError::kUnsupported:
                message = LangString_BOOK_OPEN_FAILED_UNSUPPORTED;
                break;
            case BookReadError::kCancelled:
                message = LangString_BOOK_OPEN_CANCELLED;
                break;
            default:
                break;
        }
        Book_ShowMessage(st.reader.content, message);
        return;
    }

    // 文档元数据回写书库，下次详情秒开可见 OPF 书名/作者
    if (st.shelf.selected >= 0 && st.shelf.selected < static_cast<int>(st.shelf.books.size()) &&
        st.shelf.books[static_cast<size_t>(st.shelf.selected)].path == st.reader.session->Info().path) {
        auto& bi = st.shelf.books[static_cast<size_t>(st.shelf.selected)];
        if (!st.reader.session->Title().empty()) {
            bi.title = st.reader.session->Title();
        }
        if (!st.reader.session->Author().empty()) {
            bi.author = st.reader.session->Author();
        }
    }

    const bool show_settings = st.reader.settings_resume_after_open;
    const bool sheet_shown = show_settings && OpeningSheetShown();
    st.reader.settings_resume_after_open = false;
    if (!sheet_shown) {
        st.reader.read_chrome = BookUiState::ReadChrome::kReading;
    }
    if (st.reader.session) {
        st.reader.session->SetFont(BookLayoutFont(), BookFont());
    }
    RenderReaderPage();
    if (kOpenFastFirstPage) {
        // Create the first page job now instead of on the next UI poll; gates inside still apply.
        PollReaderPageWork();
    }
    if (sheet_shown) {
        OpeningSheetReady();
        SettingsSheetAfterOpen();
    } else if (show_settings) {
        ShowReadSettingsSheet(false);
    }
    BeginReadingTimeTracking();
    if (kOpenFastFirstPage) {
        s_post_open.pending = true;
        s_post_open.published = false;
        s_post_open.token = st.reader.open_token.load();
        s_post_open.path = st.reader.session->Info().path;
        s_post_open.title = st.reader.session->Title();
        s_post_open.author = st.reader.session->Author();
        if (s_post_open.fallback == nullptr) {
            s_post_open.fallback = lv_timer_create(OnPostOpenTimer, 3000, nullptr);
        } else {
            lv_timer_set_period(s_post_open.fallback, 3000);
            lv_timer_reset(s_post_open.fallback);
        }
    } else {
        HomeMinimal_PrewarmCover(st.reader.session->Info().path,st.reader.session->Title(),st.reader.session->Author());
    }
    MonoleafKosyncOnBookOpened();  // Monoleaf: KOReader sync
}

void BookRunPostOpenWork() {
    if (!s_post_open.pending || s_post_open.published) {
        return;
    }
    s_post_open.published = true;
    if (s_post_open.fallback) {
        lv_timer_set_period(s_post_open.fallback, kPostOpenLookMs);  // the page is drawn first
    } else {
        RunPostOpenWork();
    }
}

// 打开路径统一补旁路封面，供书架/详情/目录取用（失败不阻断阅读）
// Monoleaf: after the first page. Decoding a cover took card and processor from it.
static void SaveCoverOfOpenBook(const std::string& path, BookFormat format) {
    if (format != BookFormat::kEbook && format != BookFormat::kEpub) {
        return;
    }
    TaskExecutor::Schedule(
        [path, format] {
            char sidecar[SD_FILE_PATH_CAPACITY];
            if (!BookCoverSidecarPath(path.c_str(), sidecar, sizeof(sidecar)) || access(sidecar, R_OK) == 0) {
                return;
            }
            if (format == BookFormat::kEpub) {
                MonoleafSaveEpubCoverSidecar(path.c_str());
            } else {
                SaveBookCoverSidecar(path.c_str());
            }
        },
        TaskDomain::Storage);
}

// Monoleaf: the digest of the whole file, for a book that was opened for the first time. It reads for a second or more, so
// it starts when the reader has settled, and ends as soon as this book is left.
static constexpr uint32_t kCompleteRecordAfterMs = 4000;
static lv_timer_t* s_complete_record = nullptr;
static uint32_t s_complete_token = 0;

static void CompleteRecordLater() {
    s_complete_token = Book_State().reader.open_token.load();
    if (s_complete_record) {
        lv_timer_reset(s_complete_record);
        return;
    }
    s_complete_record = lv_timer_create(
        [](lv_timer_t* timer) {
            s_complete_record = nullptr;
            lv_timer_delete(timer);
            const auto& reader = Book_State().reader;
            if (s_complete_token != reader.open_token.load() || !reader.session || !reader.session->IsOpen() ||
                reader.standby_paused) {
                return;
            }
            TaskExecutor::Schedule(
                [path = reader.session->Info().path, token = s_complete_token] {
                    SdDataCompleteBookRecord(path.c_str(),
                                             [token] { return token != Book_State().reader.open_token.load(); });
                },
                TaskDomain::Image);
        },
        kCompleteRecordAfterMs, nullptr);
}

static void RunPostOpenWork() {
    s_post_open.pending = false;
    if (s_post_open.fallback) {
        lv_timer_delete(s_post_open.fallback);
        s_post_open.fallback = nullptr;
    }
    const auto& st = Book_State();
    if (s_post_open.token != st.reader.open_token.load() || !st.reader.session || !st.reader.session->IsOpen()) {
        return;
    }
    HomeMinimal_PrewarmCover(s_post_open.path, s_post_open.title, s_post_open.author);
    SaveCoverOfOpenBook(s_post_open.path, st.reader.session->Info().format);
    CompleteRecordLater();
    MonoleafKosyncAskForPosition();
    MonoleafExportBookmarks();
    DictionaryLookForFiles();
    PrepareReadFontList();  // once for each card; the Fonts sheet then opens with it
}

static void ApplyOpenCompletion(ScreenUiCompletion* completion) {
    std::unique_ptr<OpenWorkerArg> result(static_cast<OpenWorkerArg*>(completion));
    auto& state = Book_State();
    state.reader.opening.store(false);
    BookRequestUiWork();
    if (state.reader.standby_paused && !state.reader.deferred_cleanup && state.reader.content &&
        result->token == state.reader.open_token.load()) {
        s_deferred_open = std::move(result);
        return;
    }
    AsyncOpenDone(result.release());
}

void OpenBookWorker(void* arg) {
    {
        PowerCpuWorkHold cpu_work;
        auto* ctx = static_cast<OpenWorkerArg*>(arg);
        auto& st = Book_State();
        bool ok = false;
        const int64_t perf_started_us = esp_timer_get_time();
        try {

            const uint32_t token_now = st.reader.open_token.load();
            ESP_LOGI(TAG, "book_open worker start token=%u fmt=%d ", static_cast<unsigned>(ctx->token),
                     static_cast<int>(ctx->info.format));

            if (st.reader.session == nullptr) {
                ESP_LOGE(TAG, "book_open skip: session null");
            } else if (ctx->token != token_now) {
                ESP_LOGW(TAG, "book_open skip: token stale %u!=%u", static_cast<unsigned>(ctx->token),
                         static_cast<unsigned>(token_now));
            } else {
                SdAccessPermit permit;
                OpeningPageLoad(ctx->last_page);
                st.reader.session->SetOpenProgress(OnOpenProgress, reinterpret_cast<void*>(static_cast<uintptr_t>(ctx->token)));
                ok = st.reader.session->Open(ctx->info);
                st.reader.session->SetOpenProgress(nullptr, nullptr);
            }

        } catch (const std::bad_alloc&) {
            ok = false;
            if (st.reader.session) {
                st.reader.session->SetOpenProgress(nullptr, nullptr);
            }
            ESP_LOGE(TAG, "operation=open_book stage=execute result=no_memory");
        }

        ESP_LOGI(TAG, "book_open worker done ok=%d perf ms=%d", ok ? 1 : 0,
                 static_cast<int>((esp_timer_get_time() - perf_started_us) / 1000));

        ctx->ok = ok;
        ctx->info = {};
        ScreenCompleteWork(ctx, true);
    }
    vTaskDeleteWithCaps(nullptr);
}

void LeaveReaderToLibraryAsync(void* /*user_data*/) {
    if (Book_State().reader.read_scr != lv_screen_active()) {
        return;
    }
    // 切页落地后由目标页入口或系统导航释放会话，导航取消时保留可用正文。
    CancelBookDetails();
    if (Book_State().shelf.back_root == BookUiState::NavRoot::kShelf) {
        ScreenNavigateReplace(CreateBookshelfScreen);
    } else {
        BackToReadingHomeAsync(nullptr);
    }
}

void OpenShelfBookAsync(void* user_data) {
    const int index = static_cast<int>(reinterpret_cast<intptr_t>(user_data));
    auto& st = Book_State();
    if (st.shelf.list_scr != lv_screen_active() || st.shelf.directory_loading || index < 0 ||
        index >= static_cast<int>(st.shelf.books.size())) {
        return;
    }
    const char* screen = VkKey_ActiveScreen();
    if (screen != nullptr && std::strcmp(screen, kScreenBookshelf) == 0) {
        st.shelf.back_root = BookUiState::NavRoot::kShelf;
    } else {
        st.shelf.back_root = BookUiState::NavRoot::kHome;
    }
    StartReadAsync(user_data);
}

void OpenBookshelfAsync(void* /*user_data*/) {
    Book_State().shelf.list_page = 0;
    ScreenNavigateReplace(CreateBookshelfScreen);
}

void BackToReadingHomeAsync(void* /*user_data*/) {
    const auto& st = Book_State();
    if (lv_screen_active() != st.shelf.list_scr && lv_screen_active() != st.reader.read_scr) {
        return;
    }
    ScreenRequestHome();  // Monoleaf: one canonical Home
}

void OnContinueReadingClicked(lv_event_t* e) {
    auto& st = Book_State();
    const int index = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    if (ReaderWorkersBusy()) {
        WarnReaderWorkersBusy("home continue CTA");
        return;
    }
    if (index < 0 || index >= static_cast<int>(st.shelf.books.size())) {
        ESP_LOGW(TAG, "home continue CTA bad index=%d books=%u", index, static_cast<unsigned>(st.shelf.books.size()));
        return;
    }
    ESP_LOGI(TAG, "home continue CTA idx=%d ", index);
    st.shelf.back_root = BookUiState::NavRoot::kHome;
    st.shelf.selected = index;
    if (lv_async_call(StartReadAsync, reinterpret_cast<void*>(static_cast<intptr_t>(index))) != LV_RESULT_OK) {
        ESP_LOGW(TAG, "operation=navigate stage=enqueue result=full");
        ScreenShowToast(LangString_COMMON_MEMORY_RETRY);
    }
}

void OnOpenShelfClicked(lv_event_t* /*e*/) {
    auto& st = Book_State();
    if (st.reader.opening.load()) {
        return;
    }
    if (lv_async_call(OpenBookshelfAsync, nullptr) != LV_RESULT_OK) {
        ESP_LOGW(TAG, "operation=navigate stage=enqueue result=full");
        ScreenShowToast(LangString_COMMON_MEMORY_RETRY);
    }
}

// Monoleaf 1.4.5: a single static "Opening..." line, drawn once. No bar and no percentage:
// each progress step cost a panel refresh that competed with the open worker for time.
void ShowOpenProgress(int percent) {
    (void)percent;
    auto& st = Book_State();
    if (st.reader.content == nullptr || OpeningPageShown()) {
        return;
    }
    if (st.reader.open_pct_lbl != nullptr && lv_obj_is_valid(st.reader.open_pct_lbl)) {
        return;  // already on screen; percentage updates are ignored on purpose
    }
    st.reader.open_bar = nullptr;
    st.reader.open_pct_lbl = nullptr;
    lv_obj_clean(st.reader.content);
    // 打开进度 UI 用书库边距；避免阅读页边距档位导致 Book_ContentWidth 溢出
    ApplyOverlayListContentPads(0);
    lv_obj_set_style_layout(st.reader.content, LV_LAYOUT_NONE, 0);
    Book_DisableScroll(st.reader.content);

    lv_obj_t* panel = lv_obj_create(st.reader.content);
    s_window_modal.Bind(panel, nullptr, nullptr, UiModalPolicy::Locked);
    lv_obj_remove_style_all(panel);
    lv_obj_set_size(panel, Book_ContentWidth(), LV_SIZE_CONTENT);
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_CLICKABLE);
    Book_DisableScroll(panel);
    lv_obj_center(panel);

    lv_obj_t* title = lv_label_create(panel);
    lv_label_set_text(title, LangString_BOOK_OPENING);
    lv_obj_set_style_text_font(title, Book_ListFont(), 0);
    lv_obj_set_style_text_color(title, UiColorForeground(), 0);
    lv_obj_clear_flag(title, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_center(title);
    st.reader.open_pct_lbl = title;  // marks the opening view as built
}

void StartOpenWorker(int book_index) try {
    auto& st = Book_State();
    if (st.reader.standby_paused) {
        return;
    }
    if (st.reader.opening.load()) {
        ESP_LOGW(TAG, "StartOpenWorker ignored: already opening token=%u req_idx=%d ",
                 static_cast<unsigned>(st.reader.open_token.load()), book_index);
        return;
    }
    if (book_index < 0 || book_index >= static_cast<int>(st.shelf.books.size()) || !st.reader.session) {
        ESP_LOGE(TAG, "StartOpenWorker bad state idx=%d books=%u session=%d", book_index,
                 static_cast<unsigned>(st.shelf.books.size()), st.reader.session ? 1 : 0);
        Book_ShowMessage(st.reader.content, LangString_BOOK_OPEN_FAILED);
        return;
    }

    const uint32_t token = st.reader.open_token.fetch_add(1) + 1;
    st.reader.opening.store(true);
    st.reader.deferred_cleanup = false;
    st.reader.opening_format = st.shelf.books[static_cast<size_t>(book_index)].format;
    ShowOpenProgress(0);

    auto ctx = std::make_unique<OpenWorkerArg>();
    ctx->apply = ApplyOpenCompletion;
    ctx->token = token;
    ctx->info = st.shelf.books[static_cast<size_t>(book_index)];
    ctx->last_page = OpeningPageTakeRequest();
    ESP_LOGI(TAG, "StartOpenWorker token=%u fmt=%d ", static_cast<unsigned>(token), static_cast<int>(ctx->info.format));
    BaseType_t created =
        FirmwareCreateTask(OpenBookWorker, "book_open", kOpenWorkerStack, ctx.get(), tskIDLE_PRIORITY + 2,
                                        nullptr, 0, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (created != pdPASS) {
        const size_t free_int = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
        const size_t free_spiram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
        ESP_LOGE(TAG, "book_open task failed: int free=%u spiram=%u stack=%u", static_cast<unsigned>(free_int),
                 static_cast<unsigned>(free_spiram), static_cast<unsigned>(kOpenWorkerStack));
        st.reader.opening.store(false);
        Book_ShowMessage(st.reader.content, LangString_BOOK_OPEN_FAILED_TASK);
    } else {
        ctx.release();
    }
} catch (const std::bad_alloc&) {
    Book_State().reader.opening.store(false);
    ESP_LOGE(TAG, "operation=open_book stage=submit result=no_memory");
    Book_ShowMessage(Book_State().reader.content, LangString_BOOK_OPEN_FAILED_TASK);
}

static bool s_open_queued = false;  // UI task: a new reader page still waits for its book

void QueueReaderOpen() {
    const auto& shelf = Book_State().shelf;
    const bool known = shelf.selected >= 0 && shelf.selected < static_cast<int>(shelf.books.size());
    const std::string path = known ? shelf.books[static_cast<size_t>(shelf.selected)].path : std::string();
    HomeMinimal_PauseCovers();  // the book is waited for, they are not
    HoldOpeningPicture(IsKeptBook(path));
    OpeningPageBegin(path);
    s_open_queued = true;
    StartOpenWorkerWhenFontReady();
    if (s_open_queued) {
        OpeningPageLoadNow();  // the book has to wait for its font, its last page does not
    }
}

void ResumeQueuedReaderOpen() {
    const auto& reader = Book_State().reader;
    if (s_open_queued && reader.content && reader.session && !reader.deferred_cleanup) {
        EnsureBookFont();
        StartOpenWorkerWhenFontReady();
    }
}

void StartOpenWorkerWhenFontReady() {
    auto& st = Book_State();
    if (!s_open_queued || !st.reader.content || !st.reader.session || st.reader.session->IsOpen() || st.reader.opening.load() ||
        st.reader.deferred_cleanup || st.reader.standby_paused || BookFontReloadBusy()) {
        return;
    }
    s_open_queued = false;
    st.reader.session->SetFont(BookLayoutFont(), BookFont());
    StartOpenWorker(st.shelf.selected);
}

void StartReadAsync(void* user_data) {
    const int index = static_cast<int>(reinterpret_cast<intptr_t>(user_data));
    auto& st = Book_State();
    if (index < 0 || index >= static_cast<int>(st.shelf.books.size())) {
        return;
    }
    // 编排/打开 worker 仍握旧 session：勿 CreateReaderScreen 拆掉
    if (ReaderWorkersBusy()) {
        WarnReaderWorkersBusy("start read");
        return;
    }
    st.shelf.selected = index;
    ESP_LOGI(TAG, "start read idx=%d ", index);
    ScreenNavigateReplace([] {
        auto& shelf = Book_State().shelf;
        if (shelf.directory_loading || shelf.shelf_multi) {
            return lv_screen_active();
        }
        if (shelf.selected < 0 || shelf.selected >= static_cast<int>(shelf.books.size())) {
            return BookScreen::Create();
        }
        // 确认切入正文后再停止目录计数和封面回填，导航取消时保留书架翻页能力。
        CancelListCoverFill();
        CancelShelfDirectory();
        return CreateReaderScreen(shelf.books[static_cast<size_t>(shelf.selected)]);
    });
}

void DispatchTapZoneAction(BookTapZoneAction action) {
    if (action == BookTapZoneAction::kPrev || action == BookTapZoneAction::kNext) {
        ReaderAutoTurnManualInput();
    }
    auto& st = Book_State();
    if (OpeningPageShown()) {
        OpeningPageRemember(action);  // Monoleaf: the page is there, its book in a moment
        return;
    }
    if (st.reader.opening.load() || !st.reader.session || !st.reader.session->IsOpen()) {
        return;
    }
    if (st.reader.read_chrome != BookUiState::ReadChrome::kReading) {
        return;
    }
    switch (action) {
        case BookTapZoneAction::kPrev:
            QueueReaderPageTurn(-1);
            break;
        case BookTapZoneAction::kNext:
            QueueReaderPageTurn(1);
            break;
        case BookTapZoneAction::kMenu:
            ShowReadSettingsSheet();
            break;
        case BookTapZoneAction::kBack:
            // 与 vk_home 同路：勿在 CLICKED 栈里同步拆 session
            BookLvAsync(LeaveReaderToLibraryAsync);
            break;
        case BookTapZoneAction::kToc:
            OpenReadToc();
            break;
        case BookTapZoneAction::kBookmarks:
            OpenReadBookmarks();
            break;
        case BookTapZoneAction::kFontSettings:
            OpenReadFontSettings();
            break;
        case BookTapZoneAction::kSettings:
            OpenReadSettings();
            break;
        case BookTapZoneAction::kFullRefresh:
            if (auto* disp = LVAdapterDisplay::Instance()) {
                disp->RequestNextFullRefresh();
            }
            if (st.reader.read_scr != nullptr && lv_obj_is_valid(st.reader.read_scr)) {
                lv_obj_invalidate(st.reader.read_scr);
            } else if (st.reader.content != nullptr && lv_obj_is_valid(st.reader.content)) {
                lv_obj_invalidate(st.reader.content);
            }
            break;
        case BookTapZoneAction::kNone:
        default:
            break;
    }
}

void BookApplyDeferredOpenResult() {
    if (!s_deferred_open) {
        return;
    }
    auto& state = Book_State();
    if (state.reader.standby_paused && !state.reader.deferred_cleanup && state.reader.content &&
        s_deferred_open->token == state.reader.open_token.load()) {
        return;
    }
    auto result = std::move(s_deferred_open);
    AsyncOpenDone(result.release());
}
