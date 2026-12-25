#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <vector>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include "sysmgmt/power/policy/power_policy.h"
#include "infra/tasks/task_create.h"
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/task.h>
#include <lvgl.h>
#include <strings.h>
#include "ui/common/drawing/ui_profile.h"
#include "ui/common/drawing/rendering/epd_reader_aa.h"
#include "ui/apps/book/book_font_runtime.h"
#include "boards/common/storage/sd_access.h"
#include "infra/storage/sd_paths.h"
#include "business/reader/reader.h"
#include "business/reader/text_encoding.h"
#include "business/reader/vertical_text.h"
#include "ui/common/drawing/font/epdfont.h"
#include "ui/common/drawing/font/ui_fonts.h"
#include "ui/common/drawing/font/ttf_runtime.h"
#include "ui/apps/book/book_screen_priv.h"
#include "ui/apps/book/book_nav.h"
#include "ui/apps/book/monoleaf_font_pool.h"
#include "ui/apps/book/settings/book_settings_sheet.h"
#include "ui/apps/book/settings/book_ttf_panel.h"
#include "infra/diagnostics/firmware_memory.h"
#include "business/reader/book_reader_prefs.h"
#include "ui/home/monoleaf_font_fallback.h"

epdfont_t* s_epdfont = nullptr;
static TtfRuntime* s_ttf_font = nullptr;                       // 直接加载的正文矢量字体
static TtfRuntime* s_retired_ttf = nullptr;                    // 新正文接入前保留旧标签引用的字体
static epdfont_t* s_retired_ef = nullptr;                      // 新正文接入前保留旧标签引用的字库
static char s_prepared_file[SD_FILE_NAME_CAPACITY] = {};       // 等待旧编排退出后应用的源文件名
static int s_prepared_size = 0;                                // 待应用字体的像素字号
static char s_prepared_base_file[SD_FILE_NAME_CAPACITY] = {};  // 接收选择时的字体偏好，用于识别后续选择
static int s_prepared_base_size = 0;                           // 接收选择时的字体字号
static uint32_t s_font_request = 0;                            // UI 字体选择代次

// Monoleaf 1.7.6: which font s_ttf_font and s_retired_ttf are, for keeping a font that was just left.
struct FontName {
    char file[SD_FILE_NAME_CAPACITY]{};
    int size = 0;

    void Set(const char* name, int size_px) {
        std::snprintf(file, sizeof(file), "%s", name);
        size = size_px;
    }
};
static FontName s_ttf_name, s_retired_name;

// Monoleaf 1.7.6: while the Fonts sheet is open, its next choices are opened and the letters of the page drawn with them
// before a finger asks for one of them (see monoleaf_font_pool.h).
static font_pool::Pool<TtfRuntime> s_spare_fonts;
static std::atomic<unsigned> s_spare_mount{0};             // the card they were opened from
static std::mutex s_spare_letters_mutex;
static std::vector<uint32_t> s_spare_letters;              // of the page on the screen
static constexpr size_t kMaxSpareFonts = 8;
// A spare font takes about 0.7 MB when it is ready and up to 2 MB more while it is opened. Below this much free PSRAM no
// other one is opened: the memory belongs to the pages.
static constexpr size_t kSpareFontFreeBytes = 9 * 1024 * 1024 / 2;
static constexpr size_t kSpareFontFreeInternalBytes = 72 * 1024;  // its task and queue are there, about 1 KB each

struct BookFontRuntimeFontReload {
    char file[SD_FILE_NAME_CAPACITY]{};                    // 本次加载的文件名
    char path[SD_FILE_PATH_CAPACITY]{};                    // 工作任务独占的路径快照
    char base_file[SD_FILE_NAME_CAPACITY]{};               // 接受请求时的偏好名
    int size = 0, base_size = 0;                           // 请求字号和原偏好字号
    uint32_t token = 0;                                    // 请求代次
    int64_t started_us = 0;                                // 从请求入队到加载完成
    bool selected = false, unchanged = false, ok = false;  // 待应用选择、无需重开和加载结果
    bool initial = false;                                 // 首次打开书本，失败时保留回退字体
    TtfRuntime* ttf = nullptr;                             // 尚未发布的矢量字体
    epdfont_t* ef = nullptr;                               // 尚未发布的位图字体
    std::vector<uint32_t> letters;                         // Monoleaf: of the page on the screen, drawn right away
    std::atomic<bool> cancelled{false};                    // Monoleaf: another font was chosen meanwhile
    std::atomic<bool> done{false};                         // 工作任务完成后交由 UI 接入

    ~BookFontRuntimeFontReload() {
        TtfRuntimeClose(ttf);
        if (ef) {
            epdfont_close(ef);
        }
    }
};

static std::unique_ptr<BookFontRuntimeFontReload> s_reload;

static void FontPath(char* path, size_t capacity, const char* file, int size) {
    std::snprintf(path, capacity, "%s/%s", size > 0 ? SD_PATH_FONT_SRC : SD_PATH_FONTS, file);
}

// Every letter of a page once, in the form it is drawn. Throws std::bad_alloc.
static std::vector<uint32_t> PageLetters(const Page& page) {
    std::vector<uint32_t> codepoints;
    codepoints.reserve(512);
    const auto& session = Book_State().reader.session;
    const bool vertical = session && session->VerticalWriting();
    for (const auto& item : page.items) {
        if (item.kind != ContentKind::kText) {
            continue;
        }
        for (size_t offset = 0; offset < item.text.size();) {
            uint32_t cp = 0;
            const size_t n = Utf8Next(reinterpret_cast<const uint8_t*>(item.text.data()) + offset,
                                      item.text.size() - offset, &cp);
            if (n == 0) {
                break;
            }
            offset += n;
            if (cp == '\t') {
                cp = ' ';
            }
            if (cp >= 0x20) {
                codepoints.push_back(vertical ? VerticalGlyph(cp) : cp);
            }
        }
    }
    std::sort(codepoints.begin(), codepoints.end());
    codepoints.erase(std::unique(codepoints.begin(), codepoints.end()), codepoints.end());
    return codepoints;
}

// UI task. The letters a new font needs first: those of the page, and those that every layout measures.
static std::vector<uint32_t> LettersOnScreen() {
    std::vector<uint32_t> letters;
    const auto& session = Book_State().reader.session;
    const Page* page = session && session->IsOpen() && !session->IsPageImagesMode() ? session->CurrentPageData() : nullptr;
    if (page) {
        letters = PageLetters(*page);
        for (const uint32_t cp : {' ', '-', '0', 'a'}) {
            const auto at = std::lower_bound(letters.begin(), letters.end(), cp);
            if (at == letters.end() || *at != cp) {
                letters.insert(at, cp);
            }
        }
    }
    return letters;
}

struct SpareFontWork {
    std::vector<uint32_t> letters;
    int opened = 0;

    TtfRuntime* open(const font_pool::Key& key) {
        if (heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) < kSpareFontFreeBytes ||
            heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) < kSpareFontFreeInternalBytes) {
            return nullptr;
        }
        char path[SD_FILE_PATH_CAPACITY];
        FontPath(path, sizeof(path), key.file.c_str(), key.size);
        SdAccessTransaction transaction;
        if (!transaction) {
            return nullptr;
        }
        auto* font = TtfRuntimeOpen(path, key.size, TtfRuntimeUse::ReaderSpare);
        if (font) {
            MlAttachReaderFallbacks(font, path, /*spare=*/true);
            ++opened;
        }
        return font;
    }
    bool warm(TtfRuntime* font, const std::atomic<bool>& stop) {
        {
            std::lock_guard<std::mutex> lock(s_spare_letters_mutex);
            letters = s_spare_letters;
        }
        TtfRuntimePrewarm(font, letters.data(), letters.size(), &stop);
        if (stop.load()) {
            return false;
        }
        TtfRuntimePark(font);
        return true;  // also when a letter could not be drawn: the reader finds that out by itself
    }
    void close(TtfRuntime* font) { TtfRuntimeClose(font); }
};

static void OpenSpareFonts(void*) {
    {
        PowerCpuWorkHold cpu_work;
        const int64_t started_us = esp_timer_get_time();
        SpareFontWork work;
        try {
            s_spare_fonts.Work(work);
        } catch (const std::bad_alloc&) {
            s_spare_fonts.Abandon();
            ESP_LOGW(TAG, "operation=spare_fonts result=no_memory");
        }
        ESP_LOGI(TAG, "operation=spare_fonts opened=%d ready=%u duration_ms=%lld psram=%u", work.opened,
                 static_cast<unsigned>(s_spare_fonts.Size()),
                 static_cast<long long>((esp_timer_get_time() - started_us) / 1000),
                 static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
    }
    vTaskDeleteWithCaps(nullptr);
}

void ReleaseSpareBookFonts() {
    s_spare_fonts.Drop(TtfRuntimeClose);
}

bool SpareBookFontsBusy() {
    return s_spare_fonts.Busy();
}

void PollSpareBookFonts(bool shown, bool idle) {
    static bool settled = false;
    static int shown_scroll = 0, shown_size = 0;
    static unsigned shown_revision = 0;
    const auto& settings = Book_State().settings;
    // Fonts from a card that was taken out are not used again.
    if (!s_spare_fonts.Empty() && s_spare_mount.load() != SdAccessMountGeneration()) {
        shown = false;
    }
    if (!shown) {
        settled = false;
        if (s_spare_fonts.Empty()) {
            return;
        }
    } else {
        if (!idle) {
            settled = false;
            return;
        }
        const int scroll = settings.reader_scroll[1], size = BookReaderPrefsFontSize();
        const unsigned revision = settings.font_list_revision;
        if (settled && scroll == shown_scroll && size == shown_size && revision == shown_revision) {
            return;
        }
        settled = true;
        shown_scroll = scroll;
        shown_size = size;
        shown_revision = revision;
    }
    try {
        std::vector<font_pool::Key> keys;
        if (shown) {
            const std::string current = BookReaderPrefsFontFile();
            const auto& limits = GetUiResourceProfile();
            if (shown_size > 0) {  // [+] and [-]
                for (const int size : {shown_size + 1, shown_size - 1}) {
                    if (size >= limits.reader_font_min && size <= limits.reader_font_max) {
                        keys.push_back({current, size});
                    }
                }
            }
            for (auto& file : ReadingSheetNextFonts()) {
                if (keys.size() < kMaxSpareFonts && file != current && IsTtfFileName(file.c_str())) {
                    keys.push_back({std::move(file), BookFontSizeForChoice()});
                }
            }
            auto letters = LettersOnScreen();
            {
                std::lock_guard<std::mutex> lock(s_spare_letters_mutex);
                s_spare_letters.swap(letters);
            }
            s_spare_mount.store(SdAccessMountGeneration());
        }
        if (!s_spare_fonts.Want(std::move(keys))) {
            return;
        }
    } catch (const std::bad_alloc&) {
        ReleaseSpareBookFonts();
        return;
    }
    if (FirmwareCreateTask(OpenSpareFonts, "book_spare", 12 * 1024, nullptr, 1, nullptr, tskNO_AFFINITY,
                           MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        s_spare_fonts.Abandon();
        ReleaseSpareBookFonts();
    }
}

// The font a finger chose, if it is ready. Whatever else is being opened stops at its next letter.
static TtfRuntime* TakeSpareFont(const char* file, int size) {
    TtfRuntime* font = s_spare_fonts.Take({file, size}, [] { vTaskDelay(1); });
    if (font && s_spare_mount.load() != SdAccessMountGeneration()) {
        TtfRuntimeClose(font);
        return nullptr;
    }
    TtfRuntimeAdopt(font);
    return font;
}

int BookFontSizeForChoice() {
    return std::max(20, BookReaderPrefsFontSize() > 0 ? BookReaderPrefsFontSize() : 40);
}

static void LoadFont(void* data) {
    {
        PowerCpuWorkHold cpu_work;
        auto& job = *static_cast<BookFontRuntimeFontReload*>(data);
        bool spare = false;
        int64_t opened_us = 0;
        try {
            if (job.size > 0 && !job.unchanged) {
                job.ttf = TakeSpareFont(job.file, job.size);
                spare = job.ok = job.ttf != nullptr;
            }
            if (!spare) {
                SdAccessTransaction transaction;
                if (transaction) {
                    if (job.unchanged) {
                        job.ok = true;
                    } else if (job.size > 0) {
                        job.ttf = TtfRuntimeOpen(job.path, job.size);
                        if (job.ttf) {
                            MlAttachReaderFallbacks(job.ttf, job.path);  // Monoleaf: Thai, Japanese, Latin
                            job.ok = true;
                        } else if (job.initial) {
                            // Keep the bitmap fallback when the preferred TTF is unavailable on initial load.
                            job.ef = epdfont_open(kBookFontPath);
                            if (!job.ef) {
                                job.ef = epdfont_open(kBookFontPathAlt);
                            }
                            job.ok = job.ef != nullptr || Book_ItemFont() != nullptr;
                        } else {
                            job.ok = false;
                        }
                    } else {
                        job.ef = epdfont_open(job.path);
                        const bool defaults = std::strcmp(job.file, kBookReaderDefaultFontFile) == 0;
                        if (!job.ef && (!job.selected || defaults)) {
                            job.ef = epdfont_open(kBookFontPath);
                        }
                        if (!job.ef && (!job.selected || defaults)) {
                            job.ef = epdfont_open(kBookFontPathAlt);
                        }
                        job.ok = job.ef != nullptr || (defaults && Book_ItemFont() != nullptr);
                    }
                }
            }
            opened_us = esp_timer_get_time();
            // Layout and drawing ask for the same letters one by one; here each is loaded once for both.
            if (job.ttf && !job.letters.empty()) {
                TtfRuntimePrewarm(job.ttf, job.letters.data(), job.letters.size(), &job.cancelled);
            }
        } catch (const std::bad_alloc&) {
            job.ok = false;
            ESP_LOGE("BookFont", "operation=load stage=execute result=no_memory");
        }
        const int64_t now_us = esp_timer_get_time();
        ESP_LOGI(TAG, "operation=font_load result=%d duration_ms=%lld spare=%d letters=%u letters_ms=%lld", job.ok ? 1 : 0,
                 static_cast<long long>((now_us - job.started_us) / 1000), spare ? 1 : 0,
                 static_cast<unsigned>(job.letters.size()),
                 static_cast<long long>(opened_us ? (now_us - opened_us) / 1000 : 0));
        job.done.store(true, std::memory_order_release);
        BookRequestUiWork();
    }
    vTaskDeleteWithCaps(nullptr);
}

static void ClearPreparedFont() {
    s_prepared_file[0] = s_prepared_base_file[0] = '\0';
    s_prepared_size = s_prepared_base_size = 0;
}

// 书库及阅读内容的大号字体。
const lv_font_t* Book_ListFont() {
    return UiFont(UiFontRole::Large);
}

// 书库列表的正文角色字体
const lv_font_t* Book_ItemFont() {
    return UiFont();
}

// 正文字体由 NVS 选择，支持 TTF/OTF 和 .ef。
const lv_font_t* BookFont() {
    if (s_ttf_font) {
        return TtfRuntimeFont(s_ttf_font);
    }
    const lv_font_t* f = epdfont_get_lv_font(s_epdfont);
    return f != nullptr ? f : UiFont();
}

const lv_font_t* BookLayoutFont() {
    return s_ttf_font ? TtfRuntimeLayoutFont(s_ttf_font) : BookFont();
}

// Waking up and reopening after a settings change need the font at once: with a stand-in font the open chapter
// would be laid out again when the real one arrived.
void EnsureBookFont() {
    BookReaderPrefsEnsureLoaded();
    if (s_epdfont != nullptr || s_ttf_font != nullptr) {
        return;
    }
    char path[SD_FILE_PATH_CAPACITY];
    if (BookReaderPrefsFontFullPath(path, sizeof(path)) != nullptr) {
        if (BookReaderPrefsFontSize() > 0) {
            s_ttf_font = TtfRuntimeOpen(path, BookReaderPrefsFontSize());
            if (s_ttf_font) {
                s_ttf_name.Set(BookReaderPrefsFontFile(), BookReaderPrefsFontSize());
                MlAttachReaderFallbacks(s_ttf_font, path);  // Monoleaf: Thai, Japanese, Latin
                return;
            }
        } else {
            s_epdfont = epdfont_open(path);
        }
    }
    if (s_epdfont == nullptr) {
        s_epdfont = epdfont_open(kBookFontPath);
    }
    if (s_epdfont == nullptr) {
        s_epdfont = epdfont_open(kBookFontPathAlt);
    }
    if (s_epdfont == nullptr) {
        ESP_LOGW(TAG, "bitmap font unavailable; using embedded font");
    } else {
        ESP_LOGI(TAG, "bitmap font loaded glyphs=%u bpp=%u", static_cast<unsigned>(epdfont_glyph_count(s_epdfont)),
                 epdfont_get_bpp(s_epdfont));
    }
}

void BeginBookFontLoad() {
    BookReaderPrefsEnsureLoaded();
    if (s_epdfont == nullptr && s_ttf_font == nullptr && !BookFontReloadBusy()) {
        StartBookFontReload();
    }
}

bool PrepareBookFont(const char* filename, int size_px) {
    if (!SdIsValidFileName(filename) || (size_px != 0 && (size_px < GetUiResourceProfile().reader_font_min ||
                                                          size_px > GetUiResourceProfile().reader_font_max))) {
        return false;
    }
    const char* extension = std::strrchr(filename, '.');
    const bool vector = extension && (strcasecmp(extension, ".ttf") == 0 || strcasecmp(extension, ".otf") == 0);
    if (!extension || (vector ? size_px == 0 : strcasecmp(extension, ".ef") != 0 || size_px != 0)) {
        return false;
    }
    if (!s_prepared_file[0] && !s_reload && size_px == BookReaderPrefsFontSize() &&
        std::strcmp(filename, BookReaderPrefsFontFile()) == 0) {
        return false;
    }
    ++s_font_request;
    if (s_reload) {
        s_reload->cancelled.store(true);  // that font is not used any more
    }
    std::snprintf(s_prepared_file, sizeof(s_prepared_file), "%s", filename);
    s_prepared_size = size_px;
    std::snprintf(s_prepared_base_file, sizeof(s_prepared_base_file), "%s", BookReaderPrefsFontFile());
    s_prepared_base_size = BookReaderPrefsFontSize();
    return true;
}

bool ReloadBookFont() {
    TtfRuntime* prepared = nullptr;
    epdfont_t* prepared_ef = nullptr;
    if (s_prepared_file[0] != '\0' && (s_prepared_base_size != BookReaderPrefsFontSize() ||
                                       std::strcmp(s_prepared_base_file, BookReaderPrefsFontFile()) != 0)) {
        ClearPreparedFont();
    }
    if (s_prepared_file[0] != '\0') {
        char path[SD_FILE_PATH_CAPACITY];
        std::snprintf(path, sizeof(path), "%s/%s", s_prepared_size > 0 ? SD_PATH_FONT_SRC : SD_PATH_FONTS,
                      s_prepared_file);
        if (s_prepared_size > 0) {
            prepared = TtfRuntimeOpen(path, s_prepared_size);
            if (prepared) {
                MlAttachReaderFallbacks(prepared, path);  // Monoleaf: Thai, Japanese, Latin
            }
        } else {
            prepared_ef = epdfont_open(path);
        }
        const bool defaults = s_prepared_size == 0 && std::strcmp(s_prepared_file, kBookReaderDefaultFontFile) == 0;
        if (!prepared_ef && defaults) {
            prepared_ef = epdfont_open(kBookFontPathAlt);
        }
        if (!prepared && !prepared_ef && !defaults) {
            ESP_LOGE(TAG, "font reload failed kind=%s size=%d", s_prepared_size > 0 ? "vector" : "bitmap",
                     s_prepared_size);
            ClearPreparedFont();
            return false;
        }
        BookReaderPrefsSetFontFile(s_prepared_file, s_prepared_size);
        ClearPreparedFont();
        const auto& session = Book_State().reader.session;
        if (session && session->IsPageImagesMode()) {
            TtfRuntimeClose(prepared);
            if (prepared_ef) {
                epdfont_close(prepared_ef);
            }
            return true;
        }
    }
    ReleaseBookFont();
    if (prepared) {
        s_ttf_font = prepared;
        s_ttf_name.Set(BookReaderPrefsFontFile(), BookReaderPrefsFontSize());
    } else if (prepared_ef) {
        s_epdfont = prepared_ef;
    } else {
        EnsureBookFont();
    }
    return true;
}

bool StartBookFontReload() {
    if (s_reload) {
        return false;
    }
    if (s_prepared_file[0] && (s_prepared_base_size != BookReaderPrefsFontSize() ||
                               std::strcmp(s_prepared_base_file, BookReaderPrefsFontFile()) != 0)) {
        ClearPreparedFont();
    }
    auto job = std::unique_ptr<BookFontRuntimeFontReload>(new (std::nothrow) BookFontRuntimeFontReload);
    if (!job) {
        ESP_LOGE("BookFont", "font request allocation failed");
        return false;
    }
    job->selected = s_prepared_file[0] != '\0';
    job->initial = !job->selected && !s_ttf_font && !s_epdfont;
    job->size = job->selected ? s_prepared_size : BookReaderPrefsFontSize();
    job->base_size = BookReaderPrefsFontSize();
    job->token = s_font_request;
    job->started_us = esp_timer_get_time();
    std::snprintf(job->file, sizeof(job->file), "%s", job->selected ? s_prepared_file : BookReaderPrefsFontFile());
    std::snprintf(job->base_file, sizeof(job->base_file), "%s", BookReaderPrefsFontFile());
    FontPath(job->path, sizeof(job->path), job->file, job->size);
    job->unchanged =
        job->selected && s_ttf_font && job->size == job->base_size && std::strcmp(job->file, job->base_file) == 0;
    if (!job->initial && !job->unchanged && job->size > 0) {
        try {
            job->letters = LettersOnScreen();
        } catch (const std::bad_alloc&) {
            job->letters.clear();
        }
    }
    s_reload = std::move(job);
    if (FirmwareCreateTask(LoadFont, "book_font", 12 * 1024, s_reload.get(), 2, nullptr, tskNO_AFFINITY,
                            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        s_reload.reset();
        ESP_LOGE("BookFont", "font load task creation failed");
        return false;
    }
    return true;
}

BookFontReloadResult PollBookFontReload(bool apply) {
    if (!s_reload || !s_reload->done.load(std::memory_order_acquire)) {
        return BookFontReloadResult::kPending;
    }
    auto job = std::move(s_reload);
    const auto& state = Book_State();
    const bool initial_active = job->initial && state.reader.content && state.reader.session &&
                                !state.reader.deferred_cleanup && !state.reader.standby_paused;
    if ((!apply && !initial_active) || job->token != s_font_request || job->base_size != BookReaderPrefsFontSize() ||
        std::strcmp(job->base_file, BookReaderPrefsFontFile()) != 0) {
        return BookFontReloadResult::kDiscarded;
    }
    if (!job->ok) {
        ESP_LOGE("BookFont", "font load failed kind=%s size=%d", job->size > 0 ? "vector" : "bitmap", job->size);
        ClearPreparedFont();
        return BookFontReloadResult::kFailed;
    }
    if (job->selected) {
        BookReaderPrefsSetFontFile(job->file, job->size);
    }
    ClearPreparedFont();
    if (job->unchanged) {
        return BookFontReloadResult::kDiscarded;
    }
    const auto& session = Book_State().reader.session;
    if (!(session && session->IsPageImagesMode())) {
        if (s_retired_ttf || s_retired_ef) {
            TtfRuntimeClose(s_ttf_font);
            if (s_epdfont) {
                epdfont_close(s_epdfont);
            }
        } else {
            s_retired_ttf = s_ttf_font;
            s_retired_name = s_ttf_name;
            s_retired_ef = s_epdfont;
        }
        s_ttf_font = job->ttf;
        s_ttf_name.Set(job->file, job->size);
        s_epdfont = job->ef;
        job->ttf = nullptr;
        job->ef = nullptr;
    }
    return BookFontReloadResult::kApplied;
}

bool BookFontReloadBusy() {
    return s_reload != nullptr;
}

// Monoleaf: the font that was just left may be chosen again while the Fonts sheet is open.
static bool KeepRetiredFont() {
    try {
        return s_spare_mount.load() == SdAccessMountGeneration() &&
               s_spare_fonts.Give({s_retired_name.file, s_retired_name.size}, s_retired_ttf);
    } catch (const std::bad_alloc&) {
        return false;
    }
}

void ReleaseRetiredBookFont() {
    if (!KeepRetiredFont()) {
        TtfRuntimeClose(s_retired_ttf);
    }
    if (s_retired_ef) {
        epdfont_close(s_retired_ef);
    }
    s_retired_ttf = nullptr;
    s_retired_ef = nullptr;
}

void ReleaseBookFont(bool cancel_prepared) {
    if (cancel_prepared) {
        ClearPreparedFont();
    }
    ReleaseSpareBookFonts();
    ReleaseRetiredBookFont();
    TtfRuntimeClose(s_ttf_font);
    s_ttf_font = nullptr;
    if (s_epdfont == nullptr) {
        return;
    }
    epdfont_close(s_epdfont);
    s_epdfont = nullptr;
}

bool PrewarmPageFont(const Page* page, const std::atomic<bool>* cancelled) {
    if (page == nullptr) {
        return true;
    }
    if (s_ttf_font) {
        static bool allocation_error_logged = false;
        try {
            const std::vector<uint32_t> codepoints = PageLetters(*page);
            if (!TtfRuntimePrewarm(s_ttf_font, codepoints.data(), codepoints.size(), cancelled)) {
                return false;
            }
            allocation_error_logged = false;
        } catch (const std::bad_alloc&) {
            if (!allocation_error_logged) {
                ESP_LOGW(TAG, "TTF page prewarm allocation failed; using on-demand glyphs");
            }
            allocation_error_logged = true;
        }
        return !cancelled || !cancelled->load();
    }
    if (!s_epdfont) {
        return true;
    }
    std::string blob;
    blob.reserve(2048);
    for (const auto& item : page->items) {
        if (item.kind == ContentKind::kText) {
            blob.append(item.text);
            blob.push_back('\n');
        }
    }
    if (!blob.empty()) {
        epdfont_prewarm_utf8(s_epdfont, blob.c_str(), blob.size());
    }
    return !cancelled || !cancelled->load();
}

void BookReaderPrefsSyncGlyphAa(int text_visible) {
    const int prev = EpdReaderAaEnabled() ? 1 : 0;
    const int on = text_visible && BookReaderPrefsAntialias() ? 1 : 0;
    EpdSetReaderAaEnabled(on != 0);
    if (prev != on) {
        ESP_LOGI(TAG, "glyph aa=%d (%s)", on, on ? "gray4" : "bw");
    }
}
