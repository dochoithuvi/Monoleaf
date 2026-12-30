
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <utility>
#include <dirent.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/task.h>
#include <lvgl.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include "ui/apps/book/settings/book_font_multi.h"
#include "assets/lang_config.h"
#include "boards/common/storage/sd_access.h"
#include "boards/common/storage/sd_directory_page.h"
#include "infra/storage/sd_paths.h"
#include "sysmgmt/power/policy/power_policy.h"
#include "ui/common/drawing/adapter/epd_refresh.h"
#include "ui/common/drawing/adapter/lv_adapter_display.h"
#include "ui/common/drawing/adapter/monoleaf_frame_hold.h"
#include "ui/common/drawing/font/epdfont.h"
#include "ui/apps/book/book_font_runtime.h"
#include "ui/home/monoleaf_font_fallback.h"
#include "ui/apps/book/book_geom.h"
#include "ui/apps/book/book_nav.h"
#include "ui/apps/book/book_screen_priv.h"
#include "ui/apps/book/reader/book_layout_debounce.h"
#include "ui/apps/book/reader/book_reader_body.h"
#include "ui/apps/book/reader/book_reader_overlay.h"
#include "business/reader/book_reader_prefs.h"
#include "ui/apps/book/settings/book_settings_sheet.h"
#include "ui/apps/book/settings/book_ttf_panel.h"
#include "ui/common/widgets/screen_common.h"

static SdDirectoryPage s_font_directory;
static lv_timer_t* s_font_scan_timer = nullptr;

// Monoleaf: the last list read from the card. The sheet shows it at once and the folders are read again behind it, so an
// unchanged list is one picture. Without it the first picture waits a moment for the folders.
struct FontListMemo {
    std::vector<ReadFontEntry> entries;
    std::string asked;   // the font whose page was looked for
    int page = 0, pages = 1;
    unsigned mount = 0;  // the card it was read from
    bool valid = false;
};
static FontListMemo s_font_memo;
static bool s_font_waiting = false;    // a page was asked for and has not arrived
static bool s_font_preparing = false;  // reading the list for a sheet that is not open yet
static bool s_font_hold = false;       // the first picture is waiting for the list
static std::string s_font_asked;       // what the running request looks for
// The first picture waits this long for the list. Drawing it without the list would stop the reading for 0.6 s.
static constexpr uint32_t kFontListHoldMs = 700;
static constexpr uint32_t kFontPollMs = 25, kFontCountPollMs = 100;

static bool FontMemoUsable() {
    return s_font_memo.valid && s_font_memo.mount == SdAccessMountGeneration();
}

static bool SameFontList(const std::vector<ReadFontEntry>& a, const std::vector<ReadFontEntry>& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](const auto& x, const auto& y) {
               return x.file == y.file && x.size_px == y.size_px;
           });
}

static void KeepFontList(const std::vector<ReadFontEntry>& entries, int page) try {
    const int known = FontMemoUsable() ? s_font_memo.pages : 1;  // right until the folders are counted again
    s_font_memo.valid = false;
    s_font_memo.entries = entries;
    s_font_memo.asked = s_font_asked;
    s_font_memo.page = page;
    s_font_memo.pages = std::max({s_font_directory.Pages(), page + 1, known});
    s_font_memo.mount = SdAccessMountGeneration();
    s_font_memo.valid = true;
} catch (const std::bad_alloc&) {
    s_font_memo = {};
}

void ForgetReadFontList() {
    s_font_memo = {};
    MlForgetFontListing();
}

// The folder and name of the font in use, for finding its page; empty when the list starts at its first page.
static std::string CurrentFontPath() {
    const char* file = BookReaderPrefsFontFile();
    return file && SdIsValidFileName(file)
               ? std::string(IsTtfFileName(file) ? SD_PATH_FONT_SRC : SD_PATH_FONTS) + "/" + file
               : std::string();
}

// The page with the font in use is kept, or it is known that this font is not in the folders (the built-in one).
static bool FontMemoHasCurrent() {
    const char* file = BookReaderPrefsFontFile();
    return FontMemoUsable() &&
           (std::any_of(s_font_memo.entries.begin(), s_font_memo.entries.end(),
                        [file](const auto& entry) { return entry.file == file; }) ||
            (s_font_memo.page == 0 && s_font_memo.asked == CurrentFontPath()));
}

bool ReadFontListKept() {
    return FontMemoHasCurrent();
}

void ReadFontListShown() {
    if (s_font_hold && !Book_State().settings.font_scan_loading) {
        s_font_hold = false;
        frame_hold::End();
        frame_hold::SetWhole(true);
    }
}

static bool FontDirectoryFilter(const char* path, bool directory) {
    const bool source = std::strncmp(path, SD_PATH_FONT_SRC "/", std::strlen(SD_PATH_FONT_SRC) + 1) == 0;
    const char* relative = path + std::strlen(source ? SD_PATH_FONT_SRC : SD_PATH_FONTS) + 1;
    if (directory || !SdIsValidFileName(relative)) {
        return false;
    }
    const char* extension = std::strrchr(relative, '.');
    return source ? IsTtfFileName(relative) : extension && !strcasecmp(extension, ".ef");
}

static void FontDirectoryMetadata(SdDirectoryPage::Entry& entry) {
    const char* name = std::strrchr(entry.path.c_str(), '/');
    if (IsTtfFileName(name ? name + 1 : entry.path.c_str())) {
        return;
    }
    FILE* fp = std::fopen(entry.path.c_str(), "rb");
    epdfont_header_t header{};
    const bool valid = fp && std::fread(&header, 1, sizeof(header), fp) == sizeof(header) &&
                       !std::memcmp(header.magic, EPDFONT_MAGIC, 8) && header.version == EPDFONT_VERSION;
    if (fp) {
        std::fclose(fp);
    }
    entry.metric = valid ? header.line_height : 0;
    if (!valid) {
        ESP_LOGW(TAG, "font page header unavailable");
    }
}

static void ReadFontScanTick(lv_timer_t*);

static void StopFontTimer() {
    if (s_font_scan_timer) {
        lv_timer_del(s_font_scan_timer);
    }
    s_font_scan_timer = nullptr;
}

static bool FontEntriesFrom(const SdDirectoryPage::Result& result, std::vector<ReadFontEntry>& entries) try {
    entries.reserve(result.entries.size());
    for (const auto& item : result.entries) {
        ReadFontEntry entry;
        const char* root = item.path.compare(0, std::strlen(SD_PATH_FONT_SRC) + 1, SD_PATH_FONT_SRC "/") == 0
                               ? SD_PATH_FONT_SRC
                               : SD_PATH_FONTS;
        entry.file = item.path.substr(std::strlen(root) + 1);
        if (!SdIsValidFileName(entry.file.c_str())) {
            continue;
        }
        entry.size_px = item.metric;
        entries.push_back(std::move(entry));
    }
    return true;
} catch (const std::bad_alloc&) {
    ESP_LOGE(TAG, "font list allocation failed");
    return false;
}

// Monoleaf: the list is read as soon as a book or the reading menu is open, while the reader looks at it.
static void FontPrepareTick() {
    auto& st = Book_State();
    if (st.reader.standby_paused || !st.reader.read_scr || SdAccessIsQuiescing()) {
        CancelReadFontScan();
        return;
    }
    SdDirectoryPage::Result result;
    if (s_font_waiting && s_font_directory.Poll(result)) {
        s_font_waiting = false;
        std::vector<ReadFontEntry> entries;
        if (!result.ok || !FontEntriesFrom(result, entries)) {
            CancelReadFontScan();
            return;
        }
        KeepFontList(entries, result.page);
    }
    if (!s_font_waiting && s_font_directory.Counted()) {
        s_font_memo.pages = s_font_directory.Pages();
        s_font_preparing = false;
        StopFontTimer();
    }
}

static void FontScanRound() {
    auto& st = Book_State();
    SdDirectoryPage::Result result;
    const bool received = s_font_directory.Poll(result);
    if (!received && st.settings.font_multi && st.settings.font_scan_loading && !st.settings.font_loading_shown &&
        esp_timer_get_time() - st.settings.font_requested_us >= int64_t{kFontListHoldMs} * 1000) {
        st.settings.font_loading_shown = true;
        RequestSettingsSheetPaint();
    }
    if (received) {
        s_font_waiting = false;
        if (result.ok && result.entries.empty() && result.page > 0) {
            st.settings.font_list_page = result.page - 1;
            ++st.settings.font_list_revision;
            StartReadFontScan();
            if (!st.settings.font_scan_loading) {
                RequestSettingsSheetPaint();
            }
            return;
        }
        std::vector<ReadFontEntry> entries;
        const bool ok = result.ok && FontEntriesFrom(result, entries);
        // The kept list is already on the screen: only a difference is worth another picture.
        const bool same = ok && !st.settings.font_scan_loading && !st.settings.font_scan_failed &&
                          st.settings.font_list_page == result.page &&
                          SameFontList(entries, st.settings.font_entries);
        if (ok) {
            KeepFontList(entries, result.page);
        } else {
            ForgetReadFontList();
        }
        if (!same) {
            ++st.settings.font_list_revision;
            st.settings.font_list_page = result.page;
            st.settings.font_entries.swap(entries);
            st.settings.font_scan_loading = false;
            st.settings.font_scan_failed = !ok;
            st.settings.font_scan_error =
                result.ok && !ok ? StorageError{StorageErrorCode::NoMemory, StorageStage::DirectoryRead, ENOMEM}
                                 : result.error;
            RequestSettingsSheetPaint();
        }
        ESP_LOGI(TAG, "perf fonts read ms=%d entries=%u changed=%d",
                 static_cast<int>((esp_timer_get_time() - st.settings.font_requested_us) / 1000),
                 static_cast<unsigned>(st.settings.font_entries.size()), same ? 0 : 1);
        if (!ok) {
            StopFontTimer();
            return;
        }
        if (s_font_scan_timer) {
            lv_timer_set_period(s_font_scan_timer, kFontCountPollMs);
        }
    }
    if (s_font_directory.Counted() && !s_font_waiting) {
        s_font_memo.pages = s_font_directory.Pages();
        if (!ReadingSheetFontPagesShown()) {
            RequestSettingsSheetPaint();
        }
        StopFontTimer();
    }
}

static void ReadFontScanTick(lv_timer_t*) {
    if (s_font_preparing) {
        FontPrepareTick();
        return;
    }
    auto& st = Book_State();
    if (st.reader.standby_paused || !st.reader.read_scr ||
        st.reader.read_chrome != BookUiState::ReadChrome::kSettings || st.settings.reader_tab != 1 ||
        !st.settings.settings_sheet || SdAccessIsQuiescing()) {
        CancelReadFontScan();
        return;
    }
    if (st.ttf.ttf_mode == BookUiState::TtfMode::kNone) {
        FontScanRound();
    }
}

bool DeleteReadFontFile(const std::string& file, std::string& err_out) {
    err_out.clear();
    if (!SdIsValidFileName(file.c_str()) || file.size() < 4 ||
        (!IsTtfFileName(file.c_str()) && strcasecmp(file.c_str() + file.size() - 3, ".ef") != 0)) {
        err_out = LangString_BOOK_FONT_NAME_INVALID;
        return false;
    }
    SdAccessTransaction transaction;
    if (!transaction) {
        err_out = LangString_BOOK_DELETE_FAILED;
        return false;
    }
    char path[SD_FILE_PATH_CAPACITY];
    std::snprintf(path, sizeof(path), "%s/%s", IsTtfFileName(file.c_str()) ? SD_PATH_FONT_SRC : SD_PATH_FONTS,
                  file.c_str());
    if (unlink(path) != 0 && errno != ENOENT) {
        err_out = LangString_BOOK_DELETE_FAILED;
        ESP_LOGE(TAG, "font unlink failed errno=%d", errno);
        return false;
    }
    if (unlink((std::string(path) + ".tmp").c_str()) != 0 && errno != ENOENT) {
        ESP_LOGW(TAG, "font temporary file cleanup failed errno=%d", errno);
    }
    ESP_LOGI(TAG, "font deleted kind=%s", IsTtfFileName(file.c_str()) ? "vector" : "bitmap");
    return true;
}

void PrepareReadFontList() {
    const auto& st = Book_State();
    if (s_font_scan_timer || st.reader.standby_paused || SdAccessIsQuiescing() || FontMemoHasCurrent()) {
        return;
    }
    s_font_asked = CurrentFontPath();
    s_font_directory.Request({SD_PATH_FONTS, SD_PATH_FONT_SRC}, FontDirectoryFilter, 0, kReadFontPageSize, false,
                             FontDirectoryMetadata, false, {}, false, s_font_asked);
    s_font_scan_timer = lv_timer_create(ReadFontScanTick, kFontPollMs, nullptr);
    s_font_preparing = s_font_waiting = s_font_scan_timer != nullptr;
    if (!s_font_scan_timer) {
        s_font_directory.Cancel();
    }
}

void StartReadFontScan(bool locate_current) {
    auto& settings = Book_State().settings;
    ++settings.font_list_revision;
    settings.font_requested_us = esp_timer_get_time();
    settings.font_loading_shown = false;
    settings.font_scan_failed = false;
    std::string locate_path;
    if (locate_current) {
        settings.font_list_page = 0;
        locate_path = CurrentFontPath();
    }
    // Monoleaf: show the kept list when it holds the page that is asked for.
    const bool kept = locate_current ? FontMemoHasCurrent()
                                     : FontMemoUsable() && s_font_memo.page == settings.font_list_page;
    settings.font_scan_loading = !kept;
    if (kept) {
        settings.font_list_page = s_font_memo.page;
        settings.font_entries = s_font_memo.entries;
    }
    // The list that is being prepared for this sheet is taken over instead of being started again.
    const bool adopt = s_font_preparing && s_font_waiting && locate_current && s_font_asked == locate_path;
    s_font_preparing = false;
    s_font_waiting = true;
    s_font_asked = locate_path;
    if (!adopt) {
        s_font_directory.Request({SD_PATH_FONTS, SD_PATH_FONT_SRC}, FontDirectoryFilter, settings.font_list_page,
                                 kReadFontPageSize, false, FontDirectoryMetadata, false, {}, false, locate_path);
    }
    if (!s_font_scan_timer) {
        s_font_scan_timer = lv_timer_create(ReadFontScanTick, kFontPollMs, nullptr);
    } else {
        lv_timer_set_period(s_font_scan_timer, kFontPollMs);
    }
    if (!s_font_scan_timer) {
        s_font_directory.Cancel();
        s_font_waiting = false;
    } else {
        // The first round starts the reading task now, not one timer period later; a cached page is there at once.
        FontScanRound();
    }
    s_font_hold = s_font_scan_timer && settings.font_scan_loading;
    if (s_font_hold) {
        frame_hold::Begin(kFontListHoldMs);
    }
    if (!s_font_scan_timer && settings.font_scan_loading) {
        settings.font_scan_loading = false;
        settings.font_scan_failed = true;
        ESP_LOGE(TAG, "font page timer creation failed");
    }
}

void CancelReadFontScan() {
    s_font_directory.Cancel();
    StopFontTimer();
    s_font_waiting = s_font_preparing = false;
    if (s_font_hold) {
        s_font_hold = false;
        frame_hold::End();
    }
    Book_State().settings.font_scan_loading = false;
    Book_State().settings.font_scan_failed = false;
}

void LeaveReadFontList() {
    if (!s_font_preparing || s_font_asked != CurrentFontPath()) {
        CancelReadFontScan();
    }
}

int CurrentFontIndex() {
    auto& st = Book_State();
    const char* cur = BookReaderPrefsFontFile();
    for (int i = 0; i < static_cast<int>(st.settings.font_entries.size()); ++i) {
        if (st.settings.font_entries[static_cast<size_t>(i)].file == cur) {
            return i;
        }
    }
    return -1;
}

int FontListPageCount() {
    const int pages = s_font_directory.Pages();
    // Monoleaf: until the folders are counted again the kept count is shown.
    return s_font_directory.Counted() || !FontMemoUsable() ? pages : std::max(pages, s_font_memo.pages);
}

// ---------- TTF 导入转换面板（覆盖设置卡；转换 worker 独立，UI 只轮询） ----------

void FormatFontListName(const std::string& file, char* out, size_t out_len) {
    if (!out || !out_len) {
        return;
    }
    std::string stem = file;
    const size_t dot = stem.rfind('.');
    if (dot != std::string::npos) {
        stem.resize(dot);
    }
    if (stem.empty()) {
        stem = file;
    }
    const size_t bytes = SdUtf8PrefixLength(stem.c_str(), out_len - 1);
    std::memcpy(out, stem.data(), bytes);
    out[bytes] = '\0';
}

void ExitFontMultiMode(bool paint) {
    auto& st = Book_State();
    st.settings.font_multi = false;
    st.settings.font_suppress_click_until_us = 0;
    st.settings.font_suppress_click_idx = -1;
    st.settings.font_suppress_next_click = false;
    st.settings.font_selected.clear();
    if (paint) {
        RequestSettingsSheetPaint();
    } else {
        RefreshFontMultiFooter();
    }
}

void EnterFontMultiModeSelect(int idx) {
    auto& st = Book_State();
    st.settings.font_multi = true;
    st.settings.font_selected.clear();
    ToggleFontItemSelected(idx);
    RequestSettingsSheetPaint();
}

void RefreshFontMultiFooter() {
    auto& st = Book_State();
    if (st.settings.font_multi) {
        if (st.settings.sheet_font_multi_bar != nullptr && lv_obj_is_valid(st.settings.sheet_font_multi_bar)) {
            lv_obj_clear_flag(st.settings.sheet_font_multi_bar, LV_OBJ_FLAG_HIDDEN);
        }
        if (st.settings.sheet_font_title != nullptr && lv_obj_is_valid(st.settings.sheet_font_title)) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), LangString_BOOK_SELECTED_FMT, FontSelectedCount());
            lv_label_set_text(st.settings.sheet_font_title, buf);
            lv_obj_set_style_text_opa(st.settings.sheet_font_title, LV_OPA_COVER, 0);
        }
    } else {
        if (st.settings.sheet_font_multi_bar != nullptr && lv_obj_is_valid(st.settings.sheet_font_multi_bar)) {
            lv_obj_add_flag(st.settings.sheet_font_multi_bar, LV_OBJ_FLAG_HIDDEN);
        }
        if (st.settings.sheet_font_title != nullptr && lv_obj_is_valid(st.settings.sheet_font_title)) {
            lv_label_set_text(st.settings.sheet_font_title, LangString_BOOK_FONT_TITLE);
            lv_obj_set_style_text_opa(st.settings.sheet_font_title, LV_OPA_70, 0);
        }
    }
}

bool FontItemSelected(int idx) {
    const auto& settings = Book_State().settings;
    if (idx < 0 || idx >= static_cast<int>(settings.font_entries.size())) {
        return false;
    }
    const auto& file = settings.font_entries[idx].file;
    return std::find(settings.font_selected.begin(), settings.font_selected.end(), file) !=
           settings.font_selected.end();
}

int FontSelectedCount() {
    return static_cast<int>(Book_State().settings.font_selected.size());
}

void ToggleFontItemSelected(int idx) try {
    auto& settings = Book_State().settings;
    if (settings.font_scan_loading || idx < 0 || idx >= static_cast<int>(settings.font_entries.size())) {
        return;
    }
    const auto& file = settings.font_entries[idx].file;
    const auto found = std::find(settings.font_selected.begin(), settings.font_selected.end(), file);
    if (found == settings.font_selected.end()) {
        settings.font_selected.push_back(file);
    } else {
        settings.font_selected.erase(found);
    }
} catch (const std::bad_alloc&) {
    ESP_LOGW(TAG, "font selection allocation failed; selection unchanged");
}

void OnFontMultiCancel(lv_event_t* e) {
    lv_event_stop_bubbling(e);
    if (Book_State().reader.opening.load()) {
        return;
    }
    ExitFontMultiMode(true);
}

void OnFontMultiSelectAll(lv_event_t* e) {
    lv_event_stop_bubbling(e);
    auto& st = Book_State();
    if (!st.settings.font_multi || st.settings.font_entries.empty() || st.reader.opening.load()) {
        return;
    }

    if (st.settings.font_scan_loading) {
        return;
    }
    const int n = static_cast<int>(st.settings.font_entries.size());
    bool clear = n > 0;
    for (int i = 0; i < n; ++i) {
        clear = clear && FontItemSelected(i);
    }
    for (int i = 0; i < n; ++i) {
        if (FontItemSelected(i) == clear) {
            ToggleFontItemSelected(i);
        }
    }
    RequestSettingsSheetPaint();
}

static void DeleteSelectedFonts() {
    auto& st = Book_State();
    if (!st.settings.font_multi || ReaderWorkersBusy()) {
        return;
    }

    if (FontSelectedCount() <= 0) {
        return;
    }

    const std::string cur = BookReaderPrefsFontFile();
    if (st.settings.font_scan_loading) {
        return;
    }
    const bool touch_cur = std::find(st.settings.font_selected.begin(), st.settings.font_selected.end(), cur) !=
                           st.settings.font_selected.end();
    PowerNeedHold awake(PowerNeed::StandbyInhibit);
    std::vector<std::string> selected;
    try {
        selected = st.settings.font_selected;
    } catch (const std::bad_alloc&) {
        ESP_LOGW(TAG, "font delete snapshot allocation failed; selection retained");
        return;
    }

    // 先卸当前 epdfont 并立刻把 session/正文绑到安全字体，再 unlink。
    // 只 Release 不重绑：正文 style 仍握已释放的 lv_font → InstrFetchProhibited。
    // 漫画中只保存字体选择，实际加载的字库可能与偏好不同，删除前统一解绑。
    if (touch_cur || ReaderPageImagesHint()) {
        const auto fallback = std::find_if(
            st.settings.font_entries.begin(), st.settings.font_entries.end(), [&](const ReadFontEntry& entry) {
                return !FontItemSelected(static_cast<int>(&entry - st.settings.font_entries.data()));
            });
        const char* file =
            fallback == st.settings.font_entries.end() ? kBookReaderDefaultFontFile : fallback->file.c_str();
        BookReaderPrefsSetFontFile(file, IsTtfFileName(file) ? 40 : 0);
        ReleaseBookFont();
        if (st.reader.session && st.reader.session->IsOpen()) {
            BindSessionLayoutPrefs(*st.reader.session);
            const bool keep_sheet = (st.reader.read_chrome == BookUiState::ReadChrome::kSettings);
            RenderReaderPage();
            if (keep_sheet) {
                EnsureSettingsSheetAfterLayout();
            }
        }
    }

    ReleaseSpareBookFonts();  // Monoleaf: none of the files is open when it is deleted
    for (const auto& file : selected) {
        std::string err;
        if (!DeleteReadFontFile(file, err)) {
            ScreenShowToast(LangString_BOOK_DELETE_FAILED);
        }
    }

    const bool need_layout = touch_cur;

    st.settings.font_multi = false;
    st.settings.font_suppress_click_until_us = 0;
    st.settings.font_suppress_click_idx = -1;
    st.settings.font_suppress_next_click = false;
    st.settings.font_selected.clear();
    s_font_directory.Cancel();
    ForgetReadFontList();
    st.settings.font_list_page = 0;
    StartReadFontScan();
    // 空列表需重建空态；否则原地刷行
    if (st.settings.font_entries.empty() || !SettingsSheetWidgetsReady()) {
        RebuildSettingsSheet();
    } else {
        RequestSettingsSheetPaint();
    }
    if (need_layout) {
        ScheduleLayoutApply(true);
    }
}

void OnFontMultiRemove(lv_event_t* e) {
    lv_event_stop_bubbling(e);
    if (FontSelectedCount() > 0 && !ReaderWorkersBusy()) {
        ScreenConfirmDelete(lv_screen_active(), DeleteSelectedFonts);
    }
}

void OnSheetFontLongPressed(lv_event_t* e) {
    if (Book_State().settings.font_scan_loading || !ReadingSheetFontRowsShown()) {
        return;
    }
    lv_event_stop_bubbling(e);
    if (Book_State().reader.opening.load()) {
        return;
    }
    lv_obj_t* target = static_cast<lv_obj_t*>(lv_event_get_target(e));
    const int idx = static_cast<int>(reinterpret_cast<intptr_t>(lv_obj_get_user_data(target)));
    auto& st = Book_State();
    if (idx < 0 || idx >= static_cast<int>(st.settings.font_entries.size())) {
        return;
    }
    if (!st.settings.font_multi) {
        st.settings.font_suppress_click_idx = idx;
        st.settings.font_suppress_click_until_us = esp_timer_get_time() + kFontSuppressRowClickUs;
        st.settings.font_suppress_next_click = true;
        EnterFontMultiModeSelect(idx);
        return;
    }
    ToggleFontItemSelected(idx);
    RequestSettingsSheetPaint();
}

void OnSheetFontSelect(lv_event_t* e) {
    if (Book_State().settings.font_scan_loading || !ReadingSheetFontRowsShown()) {
        return;
    }
    lv_event_stop_bubbling(e);
    if (Book_State().reader.opening.load()) {
        return;
    }
    lv_obj_t* target = static_cast<lv_obj_t*>(lv_event_get_target(e));
    const int idx = static_cast<int>(reinterpret_cast<intptr_t>(lv_obj_get_user_data(target)));
    auto& st = Book_State();
    if (idx < 0 || idx >= static_cast<int>(st.settings.font_entries.size())) {
        return;
    }
    // 长按进多选后松手常冒 CLICKED；设置卡刷屏可能超过短时间窗，故优先吃掉下一次同项点击
    if (st.settings.font_suppress_next_click && idx == st.settings.font_suppress_click_idx) {
        st.settings.font_suppress_next_click = false;
        return;
    }
    if (idx == st.settings.font_suppress_click_idx && esp_timer_get_time() < st.settings.font_suppress_click_until_us) {
        return;
    }
    if (st.settings.font_multi) {
        ToggleFontItemSelected(idx);
        RequestSettingsSheetPaint();
        return;
    }
    const auto& selected = st.settings.font_entries[static_cast<size_t>(idx)];
    const char* file = selected.file.c_str();
    if (!PrepareBookFont(file, IsTtfFileName(file) ? BookFontSizeForChoice() : 0)) {
        return;
    }
    // Monoleaf: the sheet marks the font once it is in use, together with the text in it.
    HoldLayoutPicture();
    ScheduleLayoutApply(true, kLayoutNowMs);
}
