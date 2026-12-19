/**
 * @file monoleaf_font_fallback.cc
 * @brief Monoleaf 1.5.2: pick and attach the reader's fallback fonts (see monoleaf_font_fallback.h).
 */
#include "ui/home/monoleaf_font_fallback.h"

#include <cctype>
#include <cstring>
#include <ctime>
#include <strings.h>
#include <dirent.h>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <vector>
#include <esp_log.h>
#include "boards/common/storage/sd_access.h"
#include "business/reader/sfnt_coverage.h"
#include "infra/storage/sd_paths.h"
#include "ui/common/drawing/font/ttf_runtime.h"

static constexpr const char* kTag = "MlFallback";
static constexpr const char* kLatinFont = "Readerly_R-Regular.ttf";  // installed by MlInstallBundledFonts
static constexpr size_t kMaxScannedFonts = 64;

namespace {

struct ScannedFont {
    std::string name;
    off_t size = 0;
    time_t modified = 0;
    unsigned coverage = 0;
};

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

unsigned CachedCoverage(const std::string& name, const struct stat& info) {
    for (const auto& font : s_scanned) {
        if (font.name == name && font.size == info.st_size && font.modified == info.st_mtime) {
            return font.coverage;
        }
    }
    const std::string path = std::string(SD_PATH_FONT_SRC) + "/" + name;
    ScannedFont font{name, info.st_size, info.st_mtime, sfnt::FileCoverage(path.c_str())};
    for (auto& old : s_scanned) {
        if (old.name == name) {
            old = font;
            return font.coverage;
        }
    }
    if (s_scanned.size() < kMaxScannedFonts) {
        s_scanned.push_back(font);
    }
    return font.coverage;
}

}  // namespace

int MlAttachReaderFallbacks(TtfRuntime* font, const char* primary_path) {
    if (!font || !primary_path) {
        return 0;
    }
    std::lock_guard<std::mutex> lock(s_mutex);
    const std::string primary_name = BaseName(primary_path);
    const int primary_style = Style(primary_name);
    std::string best[3];  // Latin, Thai, Japanese
    int best_score[3] = {};
    unsigned primary = 0;
    {
        SdAccessTransaction transaction;
        if (transaction && !SdAccessIsQuiescing()) {
            struct stat info{};
            // A cmap this check cannot read counts as covering nothing: FreeType still asks the reading font first,
            // so an unneeded fallback only costs memory.
            primary = stat(primary_path, &info) == 0 ? CachedCoverage(primary_name, info) : 0;
            if (DIR* dir = opendir(SD_PATH_FONT_SRC)) {
                size_t seen = 0;
                while (dirent* entry = readdir(dir)) {
                    const char* name = entry->d_name;
                    if (entry->d_type == DT_DIR || name[0] == '.' || !HasFontExtension(name) ||
                        primary_name == name || ++seen > kMaxScannedFonts || SdAccessIsQuiescing()) {
                        continue;
                    }
                    const std::string path = std::string(SD_PATH_FONT_SRC) + "/" + name;
                    if (stat(path.c_str(), &info) != 0 || !S_ISREG(info.st_mode)) {
                        continue;
                    }
                    const unsigned coverage = CachedCoverage(name, info);
                    static constexpr unsigned kGroups[] = {sfnt::kLatin, sfnt::kThai, sfnt::kJapanese};
                    for (int g = 0; g < 3; ++g) {
                        if (!(coverage & kGroups[g]) || (primary & kGroups[g])) {
                            continue;
                        }
                        int score = Score(name, kGroups[g], primary_style);
                        if (g == 0 && std::strcmp(name, kLatinFont) == 0) {
                            score += 10;  // the bundled reading font matches the rest of the reader
                        }
                        if (best[g].empty() || score > best_score[g] || (score == best_score[g] && best[g] > name)) {
                            best[g] = name;
                            best_score[g] = score;
                        }
                    }
                }
                closedir(dir);
            }
        } else {
            primary = sfnt::kLatin | sfnt::kJapanese;  // card busy: only the built-in Thai font
        }
    }

    int added = 0;
    const auto add_file = [&](const std::string& name, const char* what) {
        if (name.empty() || added >= static_cast<int>(TtfRuntimeMaxFallbacks())) {
            return false;
        }
        const std::string path = std::string(SD_PATH_FONT_SRC) + "/" + name;
        if (!TtfRuntimeAddFallback(font, path.c_str())) {
            ESP_LOGW(kTag, "operation=attach kind=%s file=%s result=open_failed", what, name.c_str());
            return false;
        }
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
    return added;
}
