/**
 * @file monoleaf_fonts.cc
 * @brief Monoleaf: bundled Atelier UI and reader fonts.
 */
#include "ui/home/monoleaf_fonts.h"

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <esp_log.h>
#include "boards/common/storage/sd_access.h"
#include "business/reader/book_reader_prefs.h"
#include "infra/storage/sd_paths.h"
#include "infra/storage/settings.h"
#include "infra/storage/file_write.h"
#include "ui/common/drawing/font/font_loader.h"
#include "ui/common/drawing/font/fontpack_lvgl.h"
#include "ui/common/drawing/font/ui_fonts.h"
#include "ui/common/drawing/font/ui_fonts_monoleaf.h"

static constexpr const char* kTag = "MlFonts";
static constexpr uint16_t kBold = 0x8000;
static constexpr size_t kResourceOffset = 0x400000;  // see tools/build_font_data.py
static constexpr const char* kReaderFont = "Readerly_R-Regular.ttf";
static constexpr const char* kOldReaderFont = "misans_40_2.ef";

namespace {
struct Spec {
    uint16_t px;
    bool bold;
    UiFontRole fallback;
};
constexpr Spec kSpecs[] = {
    {23, true, UiFontRole::CaptionEmphasis},  // Caps
    {25, false, UiFontRole::Caption},         // Meta
    {25, true, UiFontRole::CaptionEmphasis},  // MetaBold
    {30, false, UiFontRole::Body},            // Body
    {30, true, UiFontRole::Emphasis},         // BodyBold
    {34, true, UiFontRole::TitleEmphasis},    // Title
    {34, false, UiFontRole::Body},            // Key
    {42, true, UiFontRole::LargeEmphasis},    // Hero
    {42, false, UiFontRole::Large},           // HeroLight
    {56, true, UiFontRole::LargeEmphasis},    // Page
    {200, true, UiFontRole::LargeEmphasis},   // Huge
};
}  // namespace

bool MlFontsBundled() {
    static int state = -1;
    if (state < 0) {
        if (!font_loader_is_ready()) {
            return false;  // not decided yet
        }
        GlyphInfo glyph{};
        state = get_glyph(0x1EC7u /* ệ */, 30 | kBold, 2, &glyph) ? 1 : 0;
        ESP_LOGI(kTag, "Monoleaf UI fontpack %s", state ? "present" : "missing (old font_data)");
    }
    return state == 1;
}

const lv_font_t* MlFont(MlText style) {
    const auto index = static_cast<size_t>(style);
    if (index >= sizeof(kSpecs) / sizeof(kSpecs[0])) {
        return UiFont();
    }
    const Spec& spec = kSpecs[index];
    if (MlFontsBundled()) {
        const bool title_style = style == MlText::BodyBold || style == MlText::Title ||
                                 style == MlText::Hero || style == MlText::Page;
        if (title_style) {
            // These styles also measure book titles. Stable views let a font
            // change update existing labels without rebuilding their layout.
            if (const lv_font_t* font = UiFontForSize(spec.px, spec.bold)) return font;
        }
        const auto key = spec.bold ? (spec.px | kBold) : spec.px;
        GlyphInfo sample{};
        if (spec.px >= 34 && get_glyph(0x1EC7u, key, 4, &sample)) {
            if (const lv_font_t* font = fontpack_lv_font_get(key, 4)) return font;
        }
        if (const lv_font_t* font = fontpack_lv_font_get(key, 2)) {
            return font;
        }
    }
    return UiFont(spec.fallback);
}

static bool MakeDirs(const std::string& path) {
    for (size_t pos = std::strlen(SD_MOUNT_POINT) + 1; (pos = path.find('/', pos)) != std::string::npos; ++pos) {
        const std::string dir = path.substr(0, pos);
        if (mkdir(dir.c_str(), 0775) != 0 && errno != EEXIST) {
            return false;
        }
    }
    return true;
}

static bool WriteFile(const std::string& path, const uint8_t* data, size_t size) {
    if (!MakeDirs(path)) {
        return false;
    }
    // Reuse upstream's serialized, flushed commit with backup/restore rather
    // than deleting the installed font before the replacement is committed.
    return WriteFileAtomic(path.c_str(), data, size);
}

int MlInstallBundledFonts() {
    const uint8_t* base = font_loader_mmap_base();
    const size_t size = font_loader_mmap_size();
    if (base == nullptr || size < kResourceOffset + 8) {
        return 0;
    }
    const uint8_t* table = base + kResourceOffset;
    if (std::memcmp(table, "MLRS", 4) != 0) {
        return 0;
    }
    uint16_t version = 0, count = 0;
    std::memcpy(&version, table + 4, 2);
    std::memcpy(&count, table + 6, 2);
    if (version != 1 || count > 32 ||
        8 + static_cast<size_t>(count) * 64 > size - kResourceOffset) {
        return 0;
    }
    SdAccessTransaction transaction;
    if (!transaction || SdAccessIsQuiescing()) {
        return 0;
    }
    int written = 0;
    for (uint16_t i = 0; i < count; ++i) {
        const uint8_t* entry = table + 8 + 64 * i;
        char name[57] = {};
        std::memcpy(name, entry, 56);
        uint32_t offset = 0, length = 0;
        std::memcpy(&offset, entry + 56, 4);
        std::memcpy(&length, entry + 60, 4);
        if (name[0] == '\0' || std::strstr(name, "..") != nullptr || name[0] == '/' ||
            offset < 8 + static_cast<size_t>(count) * 64 || length == 0 ||
            offset > size - kResourceOffset || length > size - kResourceOffset - offset) {
            continue;
        }
        const std::string path = std::string(SD_APP_ROOT) + "/" + name;
        struct stat st{};
        if (stat(path.c_str(), &st) == 0 && static_cast<uint32_t>(st.st_size) == length) {
            continue;
        }
        if (WriteFile(path, table + offset, length)) {
            ++written;
            ESP_LOGI(kTag, "installed %s (%u bytes)", path.c_str(), static_cast<unsigned>(length));
        } else {
            ESP_LOGW(kTag, "could not write %s errno=%d", path.c_str(), errno);
        }
    }

    // Switch the reader to Readerly R once, if it still uses the old default font.
    Settings flags("monoleaf", true);
    if (!flags.GetBool("reader_atel_v2", false)) {
        struct stat st{};
        const std::string font_path = std::string(SD_PATH_FONT_SRC) + "/" + kReaderFont;
        if (stat(font_path.c_str(), &st) == 0) {
            const char* current = BookReaderPrefsFontFile();
            if (current == nullptr || current[0] == '\0' || std::strcmp(current, kOldReaderFont) == 0 || std::strcmp(current, "bevietnampro_40_2.ef") == 0 || std::strcmp(current,"BeVietnamPro-Regular.ttf")==0 || std::strcmp(current,"BeVietnamPro-Medium.ttf")==0) {
                BookReaderPrefsSetFontFile(kReaderFont, 36);
                ESP_LOGI(kTag, "reader font switched to %s", kReaderFont);
            }
            flags.SetBool("reader_atel_v2", true);
            flags.Commit();
        }
    }
    return written;
}
