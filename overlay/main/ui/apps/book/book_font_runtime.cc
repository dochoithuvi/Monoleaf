#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <utility>
#include <vector>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include "sysmgmt/power/policy/power_policy.h"
#include "sysmgmt/tasks/task_executor.h"
#include "infra/tasks/task_create.h"
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/task.h>
#include <sys/stat.h>
#include <lvgl.h>
#include <strings.h>
#include "ui/common/drawing/ui_profile.h"
#include "ui/common/drawing/rendering/epd_reader_aa.h"
#include "ui/apps/book/book_font_runtime.h"
#include "boards/common/storage/sd_access.h"
#include "infra/storage/sd_paths.h"
#include "business/reader/reader.h"
#include "business/reader/reader_letters.h"
#include "business/reader/text_encoding.h"
#include "business/reader/vertical_text.h"
#include "ui/common/drawing/font/epdfont.h"
#include "ui/common/drawing/font/ui_fonts.h"
#include "ui/common/drawing/font/monoleaf_letter_file.h"
#include "ui/common/drawing/font/ttf_runtime.h"
#include "ui/apps/book/book_screen_priv.h"
#include "ui/apps/book/book_nav.h"
#include "ui/apps/book/monoleaf_font_pool.h"
#include "ui/apps/book/settings/book_settings_sheet.h"
#include "ui/apps/book/settings/book_ttf_panel.h"
#include "infra/diagnostics/firmware_memory.h"
#include "infra/monoleaf_picture_first.h"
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
    unsigned fallbacks = 0;  // MlReaderFallbackChoice() before they were added

    void Set(const char* name, int size_px, unsigned choice) {
        std::snprintf(file, sizeof(file), "%s", name);
        size = size_px;
        fallbacks = choice;
    }
};
static FontName s_ttf_name, s_retired_name;

// Monoleaf 1.7.6: while the Fonts sheet is open, its next choices are opened and the letters of the page drawn with them
// before a finger asks for one of them (see monoleaf_font_pool.h).
static font_pool::Pool<TtfRuntime> s_spare_fonts;
static std::atomic<unsigned> s_spare_mount{0};             // the card they were opened from
static std::mutex s_spare_letters_mutex;
static std::vector<uint32_t> s_spare_letters;              // of the page on the screen
static bool s_spare_waiting = false;                       // UI task: what is wanted next is asked for in a moment
// The six cards in view, the size below and the one above, and one more (6 until 1.9.3, when a ready font took 0.7 MB).
static constexpr size_t kMaxSpareFonts = 9;
// A spare font keeps only the memory its letters need, see TtfRuntimeTrim(), and takes up to 2 MB more while it is opened. Below this much free PSRAM no
// other one is opened: the memory belongs to the pages.
static constexpr size_t kSpareFontFreeBytes = 5 * 1024 * 1024;
static constexpr size_t kSpareFontFreeInternalBytes = 72 * 1024;  // its task and queue are there, about 1 KB each

// Monoleaf 1.9.4: when the spare fonts are ready, the letters of some more choices are drawn for the card (ChoicesAhead() in
// monoleaf_font_pool.h, monoleaf_letter_file.h). Each of them is opened, and closed again, just once.
static constexpr size_t kMostFontsAhead = 14;
static constexpr int kAheadPauseMs = 1000;                 // after the spare fonts, for the finger that is on its way
static std::mutex s_ahead_mutex;
static std::vector<font_pool::Key> s_ahead;                // for the task that gets to it first
static std::shared_ptr<std::atomic<bool>> s_ahead_stop;    // of the task that draws them
static std::atomic<int> s_font_tasks{0};                   // OpenSpareFonts, until the last file is closed

// Monoleaf 1.7.8: the reading font while no book is open. The one of the book that was left stays, or Home opens it, so
// that the next book does not wait for its file and for each of its letters. Its files are closed.
static font_pool::Pool<TtfRuntime> s_ready_fonts;
static std::atomic<unsigned> s_ready_choice{0};  // FontName::fallbacks of the font in it
static unsigned s_ready_mount = 0;               // UI task: the card it was last asked for
static std::mutex s_last_letters_mutex;
static std::vector<uint32_t> s_last_letters;     // of the page that was read last

struct BookFontRuntimeFontReload {
    char file[SD_FILE_NAME_CAPACITY]{};                    // 本次加载的文件名
    char path[SD_FILE_PATH_CAPACITY]{};                    // 工作任务独占的路径快照
    char base_file[SD_FILE_NAME_CAPACITY]{};               // 接受请求时的偏好名
    int size = 0, base_size = 0;                           // 请求字号和原偏好字号
    unsigned fallbacks = 0;                                // Monoleaf: FontName::fallbacks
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
            const size_t n = ReaderNextLetter(reinterpret_cast<const uint8_t*>(item.text.data()), item.text.size(),
                                              offset, &cp);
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

// The letters a page most likely has: those of the last one, and the Latin ones.
static std::vector<uint32_t> LettersOfNextPage() {
    std::vector<uint32_t> letters;
    {
        std::lock_guard<std::mutex> lock(s_last_letters_mutex);
        letters = s_last_letters;
    }
    for (uint32_t cp = ' '; cp < 0x7F; ++cp) {
        letters.push_back(cp);
    }
    for (const uint32_t cp : {0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D, 0x2026}) {
        letters.push_back(cp);
    }
    std::sort(letters.begin(), letters.end());
    letters.erase(std::unique(letters.begin(), letters.end()), letters.end());
    return letters;
}

// Letters are written while nobody waits for the card. What cannot be written now waits for the next time.
static void WriteLetters() {
    picture_first::WaitSeen();
    letter_file::WriteKept([] {
        return s_spare_fonts.Busy() || SdAccessIsQuiescing() || picture_first::Showing() || Book_State().reader.opening.load();
    });
}

struct SpareFontWork {
    std::vector<uint32_t> letters;
    int opened = 0;
    bool for_book = false;   // the reading font for the next book, not a choice of the Fonts sheet
    bool open_file = false;  // its file could not be closed
    font_pool::Key last;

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
        last = key;
        auto* font = TtfRuntimeOpen(path, key.size, for_book ? TtfRuntimeUse::Reader : TtfRuntimeUse::ReaderSpare);
        if (font) {
            MlAttachReaderFallbacks(font, path, /*spare=*/!for_book);
            ++opened;
        }
        return font;
    }
    bool warm(TtfRuntime* font, const std::atomic<bool>& stop) {
        if (for_book) {
            letters = LettersOfNextPage();
        } else {
            std::lock_guard<std::mutex> lock(s_spare_letters_mutex);
            letters = s_spare_letters;
        }
        TtfRuntimePrewarm(font, letters.data(), letters.size(), &stop);
        if (stop.load()) {
            return false;
        }
        TtfRuntimeKeepLetters(font);
        if (!for_book) {
            TtfRuntimeTrim(font);
        }
        open_file = !TtfRuntimePark(font);
        return true;  // also when a letter could not be drawn: the reader finds that out by itself
    }
    void close(TtfRuntime* font) {
        TtfRuntimeKeepLetters(font);
        TtfRuntimeClose(font);
    }
};

static void StopFontsAhead() {
    std::lock_guard<std::mutex> lock(s_ahead_mutex);
    s_ahead.clear();
    if (s_ahead_stop) {
        s_ahead_stop->store(true);
        s_ahead_stop.reset();
    }
}

static void DrawFontsAhead() {
    std::vector<font_pool::Key> keys;
    const auto stop = std::make_shared<std::atomic<bool>>(false);
    {
        std::lock_guard<std::mutex> lock(s_ahead_mutex);
        if (s_ahead.empty()) {
            return;
        }
        keys.swap(s_ahead);
        s_ahead_stop = stop;
    }
    for (int ms = 0; ms < kAheadPauseMs && !stop->load(); ms += 50) {
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    PowerCpuWorkHold cpu_work;
    const int64_t started_us = esp_timer_get_time();
    int drawn = 0;
    SpareFontWork work;
    const auto letters = LettersOfNextPage();
    for (const auto& key : keys) {
        if (stop->load() || SdAccessIsQuiescing()) {
            break;
        }
        {
            SdAccessTransaction transaction;
            char path[SD_FILE_PATH_CAPACITY];
            FontPath(path, sizeof(path), key.file.c_str(), key.size);
            struct stat info{};
            if (!transaction || stat(path, &info) != 0 || info.st_mtime == 0 ||
                letter_file::Exists({path, static_cast<uint64_t>(info.st_size), static_cast<int64_t>(info.st_mtime), key.size})) {
                continue;
            }
        }
        TtfRuntime* font = work.open(key);
        if (!font) {
            break;  // no room now
        }
        TtfRuntimePrewarm(font, letters.data(), letters.size(), stop.get());
        drawn += stop->load() ? 0 : 1;
        work.close(font);  // also keeps what it has when it was stopped
        if (!stop->load()) {
            WriteLetters();
        }
    }
    if (drawn != 0) {
        ESP_LOGI(TAG, "operation=fonts_ahead drawn=%d of=%u duration_ms=%lld", drawn, static_cast<unsigned>(keys.size()),
                 static_cast<long long>((esp_timer_get_time() - started_us) / 1000));
    }
}

static void OpenSpareFonts(void* open) {
    if (open) {  // and not only what comes after them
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
    try {
        WriteLetters();
        DrawFontsAhead();
    } catch (const std::bad_alloc&) {
        ESP_LOGW(TAG, "operation=fonts_ahead result=no_memory");
    }
    s_font_tasks.fetch_sub(1);
    vTaskDeleteWithCaps(nullptr);
}

void ReleaseSpareBookFonts() {
    StopFontsAhead();
    s_spare_fonts.Drop(TtfRuntimeClose);
    s_ready_fonts.Drop(TtfRuntimeClose);
}

bool SpareBookFontsBusy() {
    return s_spare_fonts.Busy() || s_ready_fonts.Busy() || s_font_tasks.load() != 0;
}

bool WantReadyBookFont() {
    BookReaderPrefsEnsureLoaded();
    const int size = BookReaderPrefsFontSize();
    if (s_ttf_font || s_reload || size <= 0) {
        return false;
    }
    const unsigned choice = MlReaderFallbackChoice(), mount = SdAccessMountGeneration();
    if (choice != s_ready_choice.load() || mount != s_ready_mount) {
        s_ready_fonts.Drop(TtfRuntimeClose);
        s_ready_choice.store(choice);
        s_ready_mount = mount;
    }
    try {
        return s_ready_fonts.Want({font_pool::Key{BookReaderPrefsFontFile(), size}});
    } catch (const std::bad_alloc&) {
        return false;
    }
}

void AbandonReadyBookFont() {
    s_ready_fonts.Abandon();
}

void OpenReadyBookFont() {
    const int64_t started_us = esp_timer_get_time();
    SpareFontWork work;
    work.for_book = true;
    try {
        s_ready_fonts.Work(work);
        if (work.open_file) {
            // It would keep the card from being taken out, for as long as Home is shown.
            SdAccessTransaction transaction;
            TtfRuntimeClose(s_ready_fonts.Visit(work.last, TtfRuntimePark));
        }
    } catch (const std::bad_alloc&) {
        s_ready_fonts.Abandon();
        ESP_LOGW(TAG, "operation=ready_font result=no_memory");
    }
    const int64_t ready_us = esp_timer_get_time();
    try {
        WriteLetters();
    } catch (const std::bad_alloc&) {
        // they wait for the next time
    }
    ESP_LOGI(TAG, "operation=ready_font opened=%d ready=%u letters=%u duration_ms=%lld psram=%u", work.opened,
             static_cast<unsigned>(s_ready_fonts.Size()), static_cast<unsigned>(work.letters.size()),
             static_cast<long long>((ready_us - started_us) / 1000),
             static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
}

// The reading font, if it was kept and still is what would be opened. Reads the card.
static TtfRuntime* TakeReadyFont(const char* file, int size) {
    TtfRuntime* font = s_ready_fonts.Take({file, size}, [] { vTaskDelay(1); });
    if (!font) {
        return nullptr;
    }
    SdAccessTransaction transaction;
    if (!transaction || s_ready_choice.load() != MlReaderFallbackChoice() || !TtfRuntimeIsCurrent(font)) {
        TtfRuntimeClose(font);
        return nullptr;
    }
    TtfRuntimeAdopt(font);
    char path[SD_FILE_PATH_CAPACITY];
    FontPath(path, sizeof(path), file, size);
    MlCheckReaderFallbacks(path);
    return font;
}

bool SpareBookFontsComing() {
    return s_spare_waiting || s_spare_fonts.Busy();
}

void PollSpareBookFonts(bool shown, bool idle) {
    static bool settled = false;
    static int shown_scroll = 0, shown_size = 0;
    static unsigned shown_revision = 0;
    static std::string shown_file, left_file;  // the font in use, and the one before it
    static int size_step = 0;                  // the last change was one of the size, up or down
    const auto& settings = Book_State().settings;
    // Fonts from a card that was taken out are not used again.
    if (!s_spare_fonts.Empty() && s_spare_mount.load() != SdAccessMountGeneration()) {
        shown = false;
    }
    if (!shown || !idle) {
        StopFontsAhead();
    }
    if (!shown) {
        settled = s_spare_waiting = false;
        size_step = 0;
        shown_file.clear();
        left_file.clear();
        if (s_spare_fonts.Empty()) {
            return;
        }
    } else {
        if (!idle) {
            settled = false;
            s_spare_waiting = true;
            return;
        }
        const int scroll = settings.reader_scroll[1], size = BookReaderPrefsFontSize();
        const unsigned revision = settings.font_list_revision;
        if (settled && scroll == shown_scroll && size == shown_size && revision == shown_revision) {
            return;
        }
        settled = true;
        s_spare_waiting = false;
        shown_scroll = scroll;
        shown_revision = revision;
    }
    StopFontsAhead();  // the list was scrolled: what was drawn for the card belongs to the choices before
    bool open = false;
    try {
        std::vector<font_pool::Key> keys, ahead;
        if (shown) {
            const std::string current = BookReaderPrefsFontFile();
            const int size = BookReaderPrefsFontSize();
            if (shown_file.empty()) {
                shown_file = current;
            } else if (shown_file != current) {
                left_file = std::exchange(shown_file, current);
                size_step = 0;
            } else if (shown_size != size) {
                size_step = size - shown_size;
            }
            shown_size = size;
            const auto& limits = GetUiResourceProfile();
            auto files = ReadingSheetNextFonts();
            files.erase(std::remove_if(files.begin(), files.end(),
                                       [](const std::string& file) { return !IsTtfFileName(file.c_str()); }),
                        files.end());
            keys = font_pool::NextChoices(current, size, limits.reader_font_min, limits.reader_font_max, files,
                                          BookFontSizeForChoice(), left_file, size_step, kMaxSpareFonts);
            ahead = font_pool::ChoicesAhead(keys, current, size, limits.reader_font_min, limits.reader_font_max, files,
                                            BookFontSizeForChoice(), size_step, kMostFontsAhead);
            auto letters = LettersOnScreen();
            {
                std::lock_guard<std::mutex> lock(s_spare_letters_mutex);
                s_spare_letters.swap(letters);
            }
            s_spare_mount.store(SdAccessMountGeneration());
        }
        open = s_spare_fonts.Want(std::move(keys));
        {
            std::lock_guard<std::mutex> lock(s_ahead_mutex);
            s_ahead.swap(ahead);
            if (!open && (s_ahead.empty() || s_spare_fonts.Busy())) {
                return;  // the task that is running draws them
            }
        }
    } catch (const std::bad_alloc&) {
        ReleaseSpareBookFonts();
        return;
    }
    static bool opens = true;
    s_font_tasks.fetch_add(1);
    if (FirmwareCreateTask(OpenSpareFonts, "book_spare", 12 * 1024, open ? &opens : nullptr, 1, nullptr, tskNO_AFFINITY,
                           MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        s_font_tasks.fetch_sub(1);
        if (open) {
            s_spare_fonts.Abandon();
            ReleaseSpareBookFonts();
        } else {
            StopFontsAhead();
        }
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
        // Why a font was not ready, for the log.
        const char* state = "none";
        const size_t pool = s_spare_fonts.Size();
        try {
            job.fallbacks = MlReaderFallbackChoice();
            if (job.size > 0 && !job.unchanged) {
                state = job.initial ? "book" : s_spare_fonts.StateOf({job.file, job.size});
                job.ttf = job.initial ? TakeReadyFont(job.file, job.size) : TakeSpareFont(job.file, job.size);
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
        ESP_LOGI(TAG, "operation=font_load result=%d duration_ms=%lld spare=%d was=%s of=%u letters=%u letters_ms=%lld", job.ok ? 1 : 0,
                 static_cast<long long>((now_us - job.started_us) / 1000), spare ? 1 : 0, state, static_cast<unsigned>(pool),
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
            s_ttf_name.Set(BookReaderPrefsFontFile(), BookReaderPrefsFontSize(), MlReaderFallbackChoice());
            s_ttf_font = TakeReadyFont(s_ttf_name.file, s_ttf_name.size);
            if (s_ttf_font) {
                return;
            }
            s_ttf_font = TtfRuntimeOpen(path, BookReaderPrefsFontSize());
            if (s_ttf_font) {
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
    const unsigned fallbacks = MlReaderFallbackChoice();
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
        s_ttf_name.Set(BookReaderPrefsFontFile(), BookReaderPrefsFontSize(), fallbacks);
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
    StopFontsAhead();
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

static void CloseFontLater(TtfRuntime* font);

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
            CloseFontLater(s_ttf_font);
            if (s_epdfont) {
                epdfont_close(s_epdfont);
            }
        } else {
            s_retired_ttf = s_ttf_font;
            s_retired_name = s_ttf_name;
            s_retired_ef = s_epdfont;
        }
        s_ttf_font = job->ttf;
        s_ttf_name.Set(job->file, job->size, job->fallbacks);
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

static void CloseRetiredFont(void (*close)(TtfRuntime*)) {
    if (!KeepRetiredFont()) {
        close(s_retired_ttf);
    }
    if (s_retired_ef) {
        epdfont_close(s_retired_ef);
    }
    s_retired_ttf = nullptr;
    s_retired_ef = nullptr;
}

// The page in the new font is on its way to the panel: the UI task must not wait for the file of the old one.
void ReleaseRetiredBookFont() {
    CloseRetiredFont(CloseFontLater);
}

static void CloseFonts(void (*close)(TtfRuntime*)) {
    StopFontsAhead();
    s_spare_fonts.Drop(close);
    CloseRetiredFont(close);
    close(s_ttf_font);
    s_ttf_font = nullptr;
    if (s_epdfont == nullptr) {
        return;
    }
    epdfont_close(s_epdfont);
    s_epdfont = nullptr;
}

void ReleaseBookFont(bool cancel_prepared) {
    if (cancel_prepared) {
        ClearPreparedFont();
    }
    CloseFonts(TtfRuntimeClose);
    s_ready_fonts.Drop(TtfRuntimeClose);
}

// Closing a font waits for its drawing task and for the card, and both may be busy with what leaving a book starts: its
// position is saved and its file looked up for the sync. Nothing draws with the font any more, so the next screen does
// not have to wait for that. The card is not taken away before the font is closed.
static void CloseFontLater(TtfRuntime* font) {
    if (!font) {
        return;
    }
    try {
        auto access = std::make_shared<SdAccessDeferredTransaction>();
        if (*access && TaskExecutor::Schedule(
                           [font, access] {
                               SdAccessTransaction transaction(*access);
                               TtfRuntimeKeepLetters(font);
                               TtfRuntimeClose(font);
                           },
                           TaskDomain::Cleanup)) {
            return;
        }
    } catch (const std::bad_alloc&) {
        // closed right here, as below
    }
    TtfRuntimeClose(font);
}

// The font of the book that is left stays for the next one, with the letters it has. Its file is closed in the background.
static void KeepFontForNextBook(TtfRuntime* font) {
    if (!font) {
        return;
    }
    bool kept = false;
    std::shared_ptr<SdAccessDeferredTransaction> access;
    try {
        access = std::make_shared<SdAccessDeferredTransaction>();
        const font_pool::Key key{s_ttf_name.file, s_ttf_name.size};
        if (*access) {
            s_ready_fonts.Drop(CloseFontLater);
            if (s_ready_fonts.Want({key})) {
                s_ready_fonts.Abandon();  // there is nothing to open
            }
            s_ready_choice.store(s_ttf_name.fallbacks);
            s_ready_mount = SdAccessMountGeneration();
            kept = s_ready_fonts.Give(key, font);
        }
        if (kept && TaskExecutor::Schedule(
                        [key, access] {
                            SdAccessTransaction transaction(*access);
                            TtfRuntimeClose(s_ready_fonts.Visit(key, TtfRuntimePark));
                        },
                        TaskDomain::Cleanup)) {
            return;
        }
    } catch (const std::bad_alloc&) {
        // not kept, as below
    }
    if (kept) {
        s_ready_fonts.Drop(CloseFontLater);
    } else {
        CloseFontLater(font);
    }
}

void ReleaseBookFontForLeave() {
    ClearPreparedFont();
    TtfRuntime* font = std::exchange(s_ttf_font, nullptr);
    CloseFonts(CloseFontLater);  // first the others, which may use the same file
    KeepFontForNextBook(font);
}

bool PrewarmPageFont(const Page* page, const std::atomic<bool>* cancelled) {
    if (page == nullptr) {
        return true;
    }
    if (s_ttf_font) {
        static bool allocation_error_logged = false;
        try {
            std::vector<uint32_t> codepoints = PageLetters(*page);
            if (!TtfRuntimePrewarm(s_ttf_font, codepoints.data(), codepoints.size(), cancelled)) {
                return false;
            }
            allocation_error_logged = false;
            if (codepoints.size() > 1) {
                std::lock_guard<std::mutex> lock(s_last_letters_mutex);
                s_last_letters = std::move(codepoints);
            }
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
