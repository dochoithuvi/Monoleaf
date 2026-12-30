/**
 * @file monoleaf_font_fallback.cc
 * @brief Monoleaf 1.5.2: pick and attach the reader's fallback fonts (see monoleaf_font_fallback.h).
 */
#include "ui/home/monoleaf_font_fallback.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <strings.h>
#include <utility>
#include <dirent.h>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <vector>
#include <esp_log.h>
#include <esp_timer.h>
#include "boards/common/storage/sd_access.h"
#include "business/reader/sfnt_coverage.h"
#include "infra/storage/sd_paths.h"
#include "sysmgmt/tasks/task_executor.h"
#include "ui/common/drawing/font/ttf_runtime.h"

static constexpr const char* kTag = "MlFallback";
static constexpr const char* kLatinFont = "Readerly_R-Regular.ttf";  // installed by MlInstallBundledFonts
// Fonts whose letters are remembered. A card with more had the others read again at every look at the folder, more than a
// second each time; 24 bytes a font since 1.7.8, without its name.
static constexpr size_t kMaxScannedFonts = 256;
static constexpr size_t kMaxPicks = 32;                    // reading fonts remembered (1.5.8)
static constexpr int64_t kRefreshDelayUs = 8 * 1000 * 1000;  // background check after a book opens
static constexpr int64_t kListingValidUs = 120 * 1000 * 1000;  // a listing of fonts_ttf is used again this long
static constexpr const char* kCacheFile = SD_PATH_BOOK_CACHE "/ml_font_fallback.tsv";
static constexpr const char* kCacheTemp = SD_PATH_BOOK_CACHE "/ml_font_fallback.tmp";

namespace {

struct ScannedFont {
    uint64_t name = 0;  // hash of the file name
    uint32_t size = 0;
    uint8_t coverage = 0;
    bool listed = false;  // seen by the listing that is running
    time_t modified = 0;

    bool SameAs(const ScannedFont& other) const {
        return name == other.name && size == other.size && coverage == other.coverage && modified == other.modified;
    }
};

uint64_t NameHash(const std::string& name) {  // FNV-1a
    uint64_t hash = 14695981039346656037ull;
    for (const char c : name) hash = (hash ^ static_cast<uint8_t>(c)) * 1099511628211ull;
    return hash;
}

std::mutex s_mutex;
std::vector<ScannedFont> s_scanned;  // coverage per file, kept while name, size and date stay the same

bool HasFontExtension(const char* name) {
    const char* dot = std::strrchr(name, '.');
    return dot && (strcasecmp(dot, ".ttf") == 0 || strcasecmp(dot, ".otf") == 0);
}

bool Contains(const std::string& text, const char* word) {
    const size_t n = std::strlen(word);
    for (size_t i = 0; i + n <= text.size(); ++i) {
        if (strncasecmp(text.c_str() + i, word, n) == 0) {
            return true;
        }
    }
    return false;
}

const char* BaseName(const char* path) {
    const char* slash = std::strrchr(path, '/');
    return slash ? slash + 1 : path;
}

// 1 serif, -1 sans, 0 unknown. Readerly (the default) is a serif.
int Style(const std::string& name) {
    if (Contains(name, "Sans") || Contains(name, "Gothic") || Contains(name, "Goth")) return -1;
    if (Contains(name, "Serif") || Contains(name, "Mincho") || Contains(name, "Ming") || Contains(name, "Readerly"))
        return 1;
    return 0;
}

// Higher is better: the regular weight, the same style as the reading font, and for Japanese a Japanese font
// rather than a Chinese one that happens to have kana.
int Score(const std::string& name, unsigned group, int primary_style) {
    int score = 0;
    if (Contains(name, "Regular") || Contains(name, "Book") || Contains(name, "-R.")) score += 2;
    static const char* const kOtherWeights[] = {"Bold", "Black", "Heavy", "Light", "Thin", "Medium",
                                                "Semi", "Demi", "Italic", "Oblique", "Extra", "Ultra"};
    for (const char* weight : kOtherWeights) {
        if (Contains(name, weight)) {
            score -= 3;
            break;
        }
    }
    const int style = Style(name);
    if (primary_style != 0 && style == primary_style) score += 1;
    if (group == sfnt::kJapanese && (Contains(name, "JP") || Contains(name, "Japan") || Contains(name, "Mincho") ||
                                     Contains(name, "Gothic"))) {
        score += 4;
    }
    return score;
}

// Coverage lookup against a table the caller owns (s_scanned under s_mutex, or a background copy).
unsigned CachedCoverage(std::vector<ScannedFont>& table, const std::string& name, const struct stat& info) {
    const uint64_t key = NameHash(name);
    const auto size = static_cast<uint32_t>(info.st_size);  // FAT32: below 4 GB
    ScannedFont* known = nullptr;
    for (auto& font : table) {
        if (font.name == key) {
            known = &font;
            break;
        }
    }
    if (known && known->size == size && known->modified == info.st_mtime) {
        known->listed = true;
        return known->coverage;
    }
    const std::string path = std::string(SD_PATH_FONT_SRC) + "/" + name;
    ScannedFont font;
    font.name = key;
    font.size = size;
    font.modified = info.st_mtime;
    font.coverage = static_cast<uint8_t>(sfnt::FileCoverage(path.c_str()));
    font.listed = true;
    if (known) {
        *known = font;
    } else if (table.size() < kMaxScannedFonts) {
        table.push_back(font);
    }
    return font.coverage;
}

// Monoleaf 1.5.8: the chosen fallbacks per reading font, kept on the card so that opening a book only stats the
// reading font instead of listing fonts_ttf and reading font tables on the UI thread.
struct Pick {
    std::string primary;
    off_t size = 0;
    time_t modified = 0;
    unsigned primary_coverage = 0;
    std::string best[4];  // Latin, Thai, Japanese, Bengali

    bool SameAs(const Pick& other) const {
        return primary == other.primary && size == other.size && modified == other.modified &&
               primary_coverage == other.primary_coverage && std::equal(best, best + 4, other.best);
    }
};

std::vector<Pick> s_picks;  // newest last
bool s_cache_loaded = false;
bool s_cache_dirty = false;
std::mutex s_file_mutex;  // one writer of the cache file at a time, without holding s_mutex
std::mutex s_refresh_mutex;
std::string s_refresh_path;  // reading font to check again in the background; empty: only save what is new
esp_timer_handle_t s_refresh_timer = nullptr;
std::atomic<bool> s_refresh_queued{false};

bool SafeField(const std::string& text) {
    return text.find_first_of("\t\r\n") == std::string::npos;
}

std::vector<std::string> SplitTabs(char* line) {
    std::vector<std::string> fields;
    line[std::strcspn(line, "\r\n")] = '\0';
    char* start = line;
    for (char* p = line;; ++p) {
        if (*p == '\t' || *p == '\0') {
            const bool last = *p == '\0';
            *p = '\0';
            fields.emplace_back(start);
            if (last) {
                break;
            }
            start = p + 1;
        }
    }
    return fields;
}

// Caller holds s_mutex and an admitted SdAccessTransaction.
void LoadCacheLocked() {
    if (s_cache_loaded) {
        return;
    }
    s_cache_loaded = true;
    FILE* file = std::fopen(kCacheFile, "r");
    if (!file) {
        return;
    }
    char line[1280];
    while (std::fgets(line, sizeof(line), file)) {
        std::vector<std::string> f = SplitTabs(line);
        // "C" and "H", written before 1.9.3, say nothing about Bengali: those fonts are looked at once more.
        if (f.size() == 5 && f[0] == "K") {
            ScannedFont font;
            font.name = std::strtoull(f[1].c_str(), nullptr, 16);
            font.size = static_cast<uint32_t>(std::strtoull(f[2].c_str(), nullptr, 10));
            font.modified = static_cast<time_t>(std::strtoll(f[3].c_str(), nullptr, 10));
            font.coverage = static_cast<uint8_t>(std::strtoul(f[4].c_str(), nullptr, 10));
            bool known = false;
            for (const auto& old : s_scanned) {
                known = known || old.name == font.name;
            }
            if (!known && s_scanned.size() < kMaxScannedFonts) {
                s_scanned.push_back(font);
            }
        } else if ((f.size() == 8 || f.size() == 9) && f[0] == "P" && HasFontExtension(f[1].c_str()) && s_picks.size() < kMaxPicks) {
            Pick pick;
            pick.primary = f[1];
            pick.size = static_cast<off_t>(std::strtoll(f[2].c_str(), nullptr, 10));
            pick.modified = static_cast<time_t>(std::strtoll(f[3].c_str(), nullptr, 10));
            pick.primary_coverage = static_cast<unsigned>(std::strtoul(f[4].c_str(), nullptr, 10));
            pick.best[0] = f[5];
            pick.best[1] = f[6];
            pick.best[2] = f[7];
            pick.best[3] = f.size() == 9 ? f[8] : std::string();  // before 1.9.3: none, until the check after a book opens
            s_picks.push_back(pick);
        }
    }
    std::fclose(file);
    ESP_LOGI(kTag, "operation=cache_load picks=%u fonts=%u", static_cast<unsigned>(s_picks.size()),
             static_cast<unsigned>(s_scanned.size()));
}

// Caller holds s_mutex. Returns the file text, or an empty string when nothing changed.
std::string CacheTextLocked() {
    if (!s_cache_dirty) {
        return {};
    }
    s_cache_dirty = false;
    std::string text = "# Monoleaf reader fallback fonts, rebuilt automatically\n";
    char number[64];
    for (const auto& pick : s_picks) {
        std::snprintf(number, sizeof(number), "\t%lld\t%lld\t%u", static_cast<long long>(pick.size),
                      static_cast<long long>(pick.modified), pick.primary_coverage);
        text += "P\t" + pick.primary + number + "\t" + pick.best[0] + "\t" + pick.best[1] + "\t" + pick.best[2] + "\t" + pick.best[3] + "\n";
    }
    for (const auto& font : s_scanned) {
        std::snprintf(number, sizeof(number), "K\t%016llx\t%lu\t%lld\t%u\n", static_cast<unsigned long long>(font.name),
                      static_cast<unsigned long>(font.size), static_cast<long long>(font.modified), font.coverage);
        text += number;
    }
    return text;
}

// Caller holds an admitted SdAccessTransaction, and not s_mutex.
void WriteCacheFile(const std::string& text) {
    if (text.empty()) {
        return;
    }
    std::lock_guard<std::mutex> lock(s_file_mutex);
    FILE* file = std::fopen(kCacheTemp, "w");
    bool ok = file && std::fwrite(text.data(), 1, text.size(), file) == text.size();
    if (file) {
        ok = std::fclose(file) == 0 && ok;
    }
    if (ok) {
        std::remove(kCacheFile);
        ok = std::rename(kCacheTemp, kCacheFile) == 0;
    } else {
        std::remove(kCacheTemp);
    }
    if (!ok) {
        ESP_LOGW(kTag, "operation=cache_save result=failed");
        std::lock_guard<std::mutex> again(s_mutex);
        s_cache_dirty = true;
    }
}

const Pick* FindPickLocked(const std::string& primary, const struct stat& info) {
    for (const auto& pick : s_picks) {
        if (pick.primary == primary && pick.size == info.st_size && pick.modified == info.st_mtime) {
            return &pick;
        }
    }
    return nullptr;
}

// Returns true when the stored pick changed.
bool StorePickLocked(const Pick& pick) {
    if (!SafeField(pick.primary) || !std::all_of(pick.best, pick.best + 4, SafeField)) {
        return false;
    }
    for (auto it = s_picks.begin(); it != s_picks.end(); ++it) {
        if (it->primary == pick.primary) {
            if (it->SameAs(pick)) {
                return false;
            }
            s_picks.erase(it);
            break;
        }
    }
    if (s_picks.size() >= kMaxPicks) {
        s_picks.erase(s_picks.begin());
    }
    s_picks.push_back(pick);
    s_cache_dirty = true;
    return true;
}

std::atomic<bool> s_listing_old{false};  // fonts were added or deleted since the last listing began
std::atomic<unsigned> s_choice{0};       // see MlReaderFallbackChoice()

constexpr unsigned kGroups[] = {sfnt::kLatin, sfnt::kThai, sfnt::kJapanese, sfnt::kBengali};

// Monoleaf 1.7.6: what one listing of fonts_ttf found. Listing the folder takes a while, and the answer is the same for
// every reading font, so the fonts of the Fonts sheet share one. Kept are only the best two for each style of reading
// font and each kind of letters: two, because a font is not its own fallback.
struct Listing {
    struct Candidate {
        std::string name;  // empty: none
        int score = 0;

        bool Before(const Candidate& other) const {
            return other.name.empty() || score > other.score || (score == other.score && name < other.name);
        }
    };
    Candidate best[3][4][2];  // [Style() + 1][group]
    unsigned mount = 0;
    int64_t at_us = -kListingValidUs;

    bool Recent() const {
        return !s_listing_old.load() && mount == SdAccessMountGeneration() && esp_timer_get_time() - at_us < kListingValidUs;
    }

    void Add(const std::string& name, unsigned coverage) {
        for (int style = 0; style < 3; ++style) {
            for (int g = 0; g < 4; ++g) {
                if (!(coverage & kGroups[g])) {
                    continue;
                }
                Candidate font{name, Score(name, kGroups[g], style - 1)};
                if (g == 0 && name == kLatinFont) {
                    font.score += 10;  // the bundled reading font matches the rest of the reader
                }
                auto& top = best[style][g];
                if (font.Before(top[0])) {
                    top[1] = std::move(top[0]);
                    top[0] = std::move(font);
                } else if (font.Before(top[1])) {
                    top[1] = std::move(font);
                }
            }
        }
    }
};
Listing s_listing;                     // under s_mutex
std::atomic<bool> s_listed{false};     // the folder was looked through since the start
std::atomic<unsigned> s_own_mount{0};  // the card was mounted again by waking up, not by a hand or a computer

// Lists fonts_ttf. Caller holds an admitted SdAccessTransaction and owns `table`. Returns false when the card started to
// go away meanwhile.
bool ListFonts(std::vector<ScannedFont>& table, Listing& out) {
    out = Listing{};
    out.mount = SdAccessMountGeneration();
    s_listing_old.store(false);
    for (auto& font : table) {
        font.listed = false;
    }
    DIR* dir = opendir(SD_PATH_FONT_SRC);
    if (!dir) {
        return true;
    }
    bool complete = true;
    struct stat info{};
    while (dirent* entry = readdir(dir)) {
        const char* name = entry->d_name;
        if (SdAccessIsQuiescing()) {
            complete = false;
            break;
        }
        if (entry->d_type == DT_DIR || name[0] == '.' || !HasFontExtension(name)) {
            continue;
        }
        const std::string path = std::string(SD_PATH_FONT_SRC) + "/" + name;
        if (stat(path.c_str(), &info) != 0 || !S_ISREG(info.st_mode)) {
            continue;
        }
        out.Add(name, CachedCoverage(table, name, info));
    }
    closedir(dir);
    if (complete) {
        out.at_us = esp_timer_get_time();
        s_listed.store(true);
        // Fonts that are gone make room for new ones.
        table.erase(std::remove_if(table.begin(), table.end(), [](const auto& font) { return !font.listed; }), table.end());
    }
    return complete;
}

// Chooses the fallbacks for one reading font among the listed ones.
void ChooseFonts(std::vector<ScannedFont>& table, const Listing& listing, const char* primary_path,
                 const struct stat* primary_info, Pick& out) {
    const std::string primary_name = BaseName(primary_path);
    out = Pick{};
    out.primary = primary_name;
    if (primary_info) {
        out.size = primary_info->st_size;
        out.modified = primary_info->st_mtime;
        // A cmap this check cannot read counts as covering nothing: FreeType still asks the reading font first,
        // so an unneeded fallback only costs memory.
        out.primary_coverage = CachedCoverage(table, primary_name, *primary_info);
    }
    const auto& best = listing.best[Style(primary_name) + 1];
    for (int g = 0; g < 4; ++g) {
        if (!(out.primary_coverage & kGroups[g])) {
            out.best[g] = best[g][best[g][0].name == primary_name ? 1 : 0].name;
        }
    }
}

// Storage worker: list fonts_ttf again for this reading font, without holding s_mutex during card reads, so a
// book opened meanwhile is not kept waiting. A new or removed font is used from the next book open.
void RefreshPick(const std::string& primary_path) {
    const int64_t started = esp_timer_get_time();
    std::string text;
    bool changed = false;
    SdAccessTransaction transaction;
    if (!transaction || SdAccessIsQuiescing()) {
        return;
    }
    std::vector<ScannedFont> table;
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        LoadCacheLocked();
        table = s_scanned;
    }
    struct stat info{};
    if (stat(primary_path.c_str(), &info) != 0) {
        return;  // no reading font file: nothing to remember
    }
    Pick pick;
    Listing listing;
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        listing = s_listing;
    }
    if (!listing.Recent() && !ListFonts(table, listing)) {
        return;
    }
    ChooseFonts(table, listing, primary_path.c_str(), &info, pick);
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        s_listing = listing;
        if (table.size() != s_scanned.size() ||
            !std::equal(table.begin(), table.end(), s_scanned.begin(), [](const auto& a, const auto& b) { return a.SameAs(b); })) {
            s_scanned = std::move(table);
            s_cache_dirty = true;
        }
        changed = StorePickLocked(pick);
        if (changed) {
            s_choice.fetch_add(1);
        }
        text = CacheTextLocked();
    }
    WriteCacheFile(text);
    ESP_LOGI(kTag, "operation=refresh font=%s changed=%d saved=%d ms=%lld", pick.primary.c_str(), changed ? 1 : 0,
             text.empty() ? 0 : 1, static_cast<long long>((esp_timer_get_time() - started) / 1000));
}

// Storage worker: keep what was found out about the fonts, without looking at them again.
void SaveCache() {
    std::string text;
    SdAccessTransaction transaction;
    if (!transaction || SdAccessIsQuiescing()) {
        return;  // still marked as new: saved with the next check
    }
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        text = CacheTextLocked();
    }
    WriteCacheFile(text);
}

void QueueRefreshNow() {
    std::string path;
    {
        std::lock_guard<std::mutex> lock(s_refresh_mutex);
        path = s_refresh_path;
    }
    if (!TaskExecutor::Schedule([path] {
            s_refresh_queued.store(false);
            path.empty() ? SaveCache() : RefreshPick(path);
        }, TaskDomain::Storage)) {
        s_refresh_queued.store(false);
    }
}

// Checks the pick again a few seconds after a book opens, once the open has stopped using the card.
// Without a font it only saves; a check that is already waiting does that too.
void ScheduleRefresh(const char* primary_path, int64_t delay_us) {
    {
        std::lock_guard<std::mutex> lock(s_refresh_mutex);
        if (primary_path || !s_refresh_queued.load()) {
            s_refresh_path = primary_path ? primary_path : "";
        }
        if (!s_refresh_timer) {
            esp_timer_create_args_t args{};
            args.callback = [](void*) { QueueRefreshNow(); };
            args.name = "ml_fallback";
            if (esp_timer_create(&args, &s_refresh_timer) != ESP_OK) {
                s_refresh_timer = nullptr;
            }
        }
    }
    if (s_refresh_queued.exchange(true)) {
        return;  // one check already waiting; it reads the newest path
    }
    if (delay_us <= 0 || !s_refresh_timer || esp_timer_start_once(s_refresh_timer, delay_us) != ESP_OK) {
        QueueRefreshNow();
    }
}

}  // namespace

void MlPrewarmReaderFallbacks(const char* primary_path) {
    if (!primary_path || !HasFontExtension(primary_path)) {
        return;
    }
    // Asleep in between: the fonts are those of before. The check after a book opens notices a card that was changed then.
    if (s_listed.load() && !s_listing_old.load() && s_own_mount.load() == SdAccessMountGeneration()) {
        return;
    }
    ScheduleRefresh(primary_path, 0);
}

void MlCardBackAfterSleep() {
    s_own_mount.store(SdAccessMountGeneration());
}

void MlForgetFontListing() {
    s_listing_old.store(true);
    s_choice.fetch_add(1);
}

unsigned MlReaderFallbackChoice() {
    return s_choice.load();
}

void MlCheckReaderFallbacks(const char* primary_path) {
    bool check = false;
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        check = s_cache_dirty || !s_listing.Recent();
    }
    if (check) {
        ScheduleRefresh(primary_path, kRefreshDelayUs);  // saves a new pick and notices fonts added since
    }
}

int MlAttachReaderFallbacks(TtfRuntime* font, const char* primary_path, bool spare) {
    if (!font || !primary_path) {
        return 0;
    }
    const int64_t started = esp_timer_get_time();
    std::string text;
    Pick pick;
    const char* source = "busy";
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        SdAccessTransaction transaction;
        if (transaction && !SdAccessIsQuiescing()) {
            LoadCacheLocked();
            struct stat info{};
            const bool have_primary = stat(primary_path, &info) == 0;
            const Pick* cached = have_primary ? FindPickLocked(BaseName(primary_path), info) : nullptr;
            if (cached) {
                pick = *cached;
                source = "cache";
            } else {
                // First open of this reading font (or it changed): list the card now, as before 1.5.8.
                bool complete = s_listing.Recent();
                source = complete ? "listed" : "scan";
                if (!complete) {
                    complete = ListFonts(s_scanned, s_listing);
                }
                ChooseFonts(s_scanned, s_listing, primary_path, have_primary ? &info : nullptr, pick);
                s_cache_dirty = true;  // coverage read for new files is worth keeping too
                if (have_primary && complete) {
                    StorePickLocked(pick);
                }
            }
        } else {
            pick.primary_coverage = sfnt::kLatin | sfnt::kJapanese;  // card busy: only the built-in Thai font
            s_choice.fetch_add(1);                                   // this font is not one to keep
        }
    }
    const unsigned primary = pick.primary_coverage;
    const std::string* best = pick.best;
    int added = 0;
    std::string attached[4];
    const auto add_file = [&](const std::string& name, const char* what) {
        if (!name.empty() && std::find(attached, attached + 4, name) != attached + 4) {
            return true;  // one font may be the best for two kinds of letters
        }
        if (name.empty() || added >= static_cast<int>(TtfRuntimeMaxFallbacks())) {
            return false;
        }
        const std::string path = std::string(SD_PATH_FONT_SRC) + "/" + name;
        if (!TtfRuntimeAddFallback(font, path.c_str())) {
            ESP_LOGW(kTag, "operation=attach kind=%s file=%s result=open_failed", what, name.c_str());
            return false;
        }
        *std::find_if(attached, attached + 4, [](const std::string& other) { return other.empty(); }) = name;
        ++added;
        ESP_LOGI(kTag, "operation=attach kind=%s file=%s", what, name.c_str());
        return true;
    };
    add_file(best[0], "latin");
    if (!(primary & sfnt::kThai) && !add_file(best[1], "thai") &&
        added < static_cast<int>(TtfRuntimeMaxFallbacks())) {
        if (TtfRuntimeAddFallbackMemory(font, kMlThaiFallbackFont, kMlThaiFallbackFontSize)) {
            ++added;
            ESP_LOGI(kTag, "operation=attach kind=thai file=builtin");
        } else {
            ESP_LOGW(kTag, "operation=attach kind=thai file=builtin result=open_failed");
        }
    }
    add_file(best[2], "japanese");
    add_file(best[3], "bengali");
    ESP_LOGI(kTag, "operation=pick source=%s added=%d ms=%lld", source, added,
             static_cast<long long>((esp_timer_get_time() - started) / 1000));
    if (std::strcmp(source, "busy") == 0) {
        return added;
    }
    if (!spare) {
        MlCheckReaderFallbacks(primary_path);
        return added;
    }
    // Up to six of these are opened each time the Fonts sheet is shown. Listing the card again for the last of them
    // took over a second of the card, next to a page turn or a jump, and told nothing about the reading font.
    bool save = false;
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        save = s_cache_dirty;
    }
    if (save) {
        ScheduleRefresh(nullptr, kRefreshDelayUs);
    }
    return added;
}
