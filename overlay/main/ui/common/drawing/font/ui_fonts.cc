#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <new>
#include <string>
#include <strings.h>
#include <utility>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include "ui_fonts.h"
#include "ui_fonts_monoleaf.h"
#include "infra/monoleaf_config.h"
#include "fontpack_lvgl.h"
#include "font_loader.h"
#include "ttf_runtime.h"
#include "assets/lang_config.h"
#include "boards/common/storage/sd_access.h"
#include "infra/storage/settings.h"
#include "infra/storage/sd_paths.h"
#include "sysmgmt/tasks/task_executor.h"
#include "ui/common/drawing/adapter/lv_adapter_display.h"
#include "ui/common/drawing/display.h"
#include "ui/common/drawing/ui_profile.h"
#include "ui/common/widgets/screen_common.h"

struct UiFontSpec {
    int size; // 字号，像素
    bool emphasis; // 使用强调字重
    uint8_t font_slot = 0;
    bool monoleaf_title = false;
};

static constexpr UiFontSpec kUiFontSpecs[] = {
    {GetUiResourceProfile().ui_font_size, false}, {GetUiResourceProfile().ui_font_size, false},
    {GetUiResourceProfile().ui_font_size, true}, {GetUiResourceProfile().ui_font_size, true},
    {GetUiResourceProfile().ui_large_font_size, false}, {GetUiResourceProfile().ui_large_font_size, true},
    {GetUiResourceProfile().ui_caption_font_size, true, 1}, {GetUiResourceProfile().ui_caption_font_size, false, 1},
    // Monoleaf book-title styles. The selected face is loaded at these sizes;
    // the built-in font remains the fallback view.
    {GetUiResourceProfile().ui_font_size, true, 0, true}, {34, true, 2, true},
    {42, true, 3, true}, {56, true, 4, true},
};
static constexpr unsigned kUiRoleCount = 8;
static constexpr unsigned kUiFontCount = sizeof(kUiFontSpecs) / sizeof(kUiFontSpecs[0]);
static_assert(kUiRoleCount == static_cast<unsigned>(UiFontRole::Caption) + 1);

struct UiFontResource {
    char file[SD_FILE_NAME_CAPACITY] = {}; // fonts_ttf 内的文件名
    unsigned generation = 0; // 字体加载时的 SD 挂载代次，发布后保持不变
    TtfRuntime* fonts[5] = {}; // 正文、辅助及 Monoleaf 标题字号
    lv_font_t preview{}; // 预览控件引用的稳定字体对象

    ~UiFontResource() {
        TtfRuntimeClose(fonts[4]);
        TtfRuntimeClose(fonts[3]);
        TtfRuntimeClose(fonts[2]);
        if (fonts[1] != fonts[0]) {
            TtfRuntimeClose(fonts[1]);
        }
        TtfRuntimeClose(fonts[0]);
    }
};

static std::mutex s_font_mutex;
static UiFontResourcePtr s_current;
static char s_system_font[SD_FILE_NAME_CAPACITY] = {};
static char s_requested_font[SD_FILE_NAME_CAPACITY] = {};
static uint32_t s_revision = 0;
static std::atomic<bool> s_other_font{false};  // Monoleaf: a font from the card is in use; else its lock is not needed
static bool s_use_builtin = false; // 流式字体恢复前使用内置字形，保留原资源及当前选择
static bool s_restore_failed = false;
static uint32_t s_restore_failure_revision = 0;
static std::atomic<bool> s_restore_enabled{false};
static std::atomic<bool> s_restore_busy{false};
static std::atomic<bool> s_restore_interrupted{false};
static int64_t s_restore_retry_at = 0;

static const std::array<const lv_font_t*, kUiFontCount>& BuiltinFonts() {
    static const auto fonts = [] {
        std::array<const lv_font_t*, kUiFontCount> result{};
        for (unsigned i = 0; i < result.size(); ++i) {
            const auto& spec = kUiFontSpecs[i];
            const uint16_t key = spec.emphasis ? static_cast<uint16_t>(spec.size | 0x8000u) : spec.size;
            if (spec.monoleaf_title && spec.size >= 34) {
                GlyphInfo sample{};
                if (get_glyph(0x1EC7u, key, 4, &sample)) result[i] = fontpack_lv_font_get(key, 4);
            }
            if (!result[i] && spec.emphasis) result[i] = fontpack_lv_font_get(key, 2);
            if(!result[i])result[i]=fontpack_lv_font_get(spec.size,2);
            if (!result[i]) {
                result[i] = fontpack_lv_font_ui();
            }
        }
        return result;
    }();
    return fonts;
}

void UiFontWarmLetters() {
    if (s_other_font.load(std::memory_order_acquire)) {
        return;  // the interface has a font from the card, which keeps its letters itself
    }
    const int64_t started_us = esp_timer_get_time();
    const auto& fonts = BuiltinFonts();
    unsigned letters = 0;
    for (unsigned i = 0; i < kUiFontCount; ++i) {
        // Not the large sizes of a few titles: all of them together would push each other out.
        if (kUiFontSpecs[i].size >= 34 || std::find(fonts.begin(), fonts.begin() + i, fonts[i]) != fonts.begin() + i) {
            continue;
        }
        for (uint32_t letter = ' '; letter < 0x7F; ++letter) {
            lv_font_glyph_dsc_t glyph{};
            fonts[i]->get_glyph_dsc(fonts[i], &glyph, letter, 0);
            if (++letters % 32 == 0) {
                vTaskDelay(1);
            }
        }
    }
    ESP_LOGI("UiFont", "operation=warm letters=%u ms=%lld", letters,
             static_cast<long long>((esp_timer_get_time() - started_us) / 1000));
}

static const lv_font_t* FontSource(unsigned index, UiFontResourcePtr& owner) {
    if (s_other_font.load(std::memory_order_acquire)) {
        std::lock_guard<std::mutex> lock(s_font_mutex);
        owner = s_use_builtin ? UiFontResourcePtr{} : s_current;
    }
    const auto* selected = owner ? TtfRuntimeFont(owner->fonts[kUiFontSpecs[index].font_slot]) : nullptr;
    return selected ? selected : BuiltinFonts()[index];
}

static bool ViewGlyphMetrics(const lv_font_t* view, lv_font_glyph_dsc_t* output, uint32_t letter, uint32_t next) {
    const auto index = static_cast<const UiFontSpec*>(view->dsc) - kUiFontSpecs;
    UiFontResourcePtr owner;
    const auto* source = FontSource(index, owner);
    if (!source->get_glyph_dsc(source, output, letter, next)) {
        return false;
    }
    const bool custom = owner && source != BuiltinFonts()[index];
    if (!kUiFontSpecs[index].monoleaf_title || custom) {
        if (output->box_h > view->line_height) {
            return false;
        }
        output->ofs_y = std::clamp<int>(output->ofs_y, -view->base_line,
                                        view->line_height - view->base_line - output->box_h);
    }
    if (custom && kUiFontSpecs[index].emphasis && output->box_w > 0) {
        if (output->box_w == UINT16_MAX) {
            return false;
        }
        ++output->box_w;
        output->format = LV_FONT_GLYPH_FORMAT_A8;
    }
    return true;
}

static const void* ViewGlyphBitmap(lv_font_glyph_dsc_t* glyph, lv_draw_buf_t* output) {
    const auto index = static_cast<const UiFontSpec*>(glyph->resolved_font->dsc) - kUiFontSpecs;
    UiFontResourcePtr owner;
    const auto* source = FontSource(index, owner);
    auto original = *glyph;
    original.resolved_font = source;
    const bool expand = owner && source != BuiltinFonts()[index] && kUiFontSpecs[index].emphasis && original.box_w > 0;
    if (expand) {
        --original.box_w;
    }
    const auto* bitmap = source->get_glyph_bitmap(&original, output);
    if (!bitmap || !expand || !output || bitmap != output || output->header.cf != LV_COLOR_FORMAT_A8) {
        return bitmap;
    }
    const unsigned width = output->header.w;
    const unsigned old_stride = output->header.stride;
    const unsigned stride = lv_draw_buf_width_to_stride(width + 1, LV_COLOR_FORMAT_A8);
    if (static_cast<size_t>(stride) * output->header.h > output->data_size) {
        return nullptr;
    }
    // 从末行向前扩展，避免对齐后的新步长覆盖尚未处理的像素。
    for (int y = output->header.h - 1; y >= 0; --y) {
        auto* row = output->data + y * stride;
        std::memmove(row, output->data + y * old_stride, width);
        row[width] = row[width - 1];
        for (unsigned x = width - 1; x > 0; --x) {
            row[x] = std::max(row[x], row[x - 1]);
        }
    }
    output->header.w = width + 1;
    output->header.stride = stride;
    lv_draw_buf_flush_cache(output, nullptr);
    return output;
}

static std::array<lv_font_t, kUiFontCount>& FontViews() {
    static auto views = [] {
        std::array<lv_font_t, kUiFontCount> result{};
        for (unsigned i = 0; i < result.size(); ++i) {
            result[i] = *BuiltinFonts()[i];
            result[i].dsc = &kUiFontSpecs[i];
            result[i].get_glyph_dsc = ViewGlyphMetrics;
            result[i].get_glyph_bitmap = ViewGlyphBitmap;
            result[i].static_bitmap = kUiFontSpecs[i].monoleaf_title ? BuiltinFonts()[i]->static_bitmap : 0;
        }
        return result;
    }();
    return views;
}

static bool ValidFontFile(const char* file) {
    if (!file || std::strlen(file) >= sizeof(s_system_font) || std::strchr(file, '/') || std::strchr(file, '\\')) {
        return false;
    }
    const char* extension = std::strrchr(file, '.');
    return !file[0] || (extension && (strcasecmp(extension, ".ttf") == 0 || strcasecmp(extension, ".otf") == 0));
}

static bool UpdateFontView(unsigned index, const UiFontResourcePtr& resource) {
    auto& views = FontViews();
    const auto& spec = kUiFontSpecs[index];
    const auto* selected = resource ? TtfRuntimeFont(resource->fonts[spec.font_slot]) : nullptr;
    views[index].fallback = selected ? BuiltinFonts()[index] : BuiltinFonts()[index]->fallback;
    if (spec.monoleaf_title) {
        views[index].static_bitmap = selected ? 0 : BuiltinFonts()[index]->static_bitmap;
    }
    return selected != nullptr;
}

static void UpdateFontViews(const UiFontResourcePtr& resource) {
    bool other = false;
    for (unsigned i = 0; i < kUiFontCount; ++i) other |= UpdateFontView(i, resource);
    s_other_font.store(other, std::memory_order_release);
}

static bool PublishFont(const UiFontResourcePtr& resource, uint32_t revision, bool restore) {
    if (!resource) {
        return false;
    }
    auto* adapter = LVAdapterDisplay::Instance();
    if (!adapter) {
        ESP_LOGE("UiFont", "operation=publish result=ui_unavailable");
        return false;
    }
    DisplayLockGuard ui_lock(adapter);
    if (!ui_lock) {
        return false;
    }
    UiFontResourcePtr previous;
    bool applied = false;
    bool reused = false;
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(s_font_mutex);
        const bool available = !resource->file[0] ||
            (resource->generation == SdAccessMountGeneration() && !SdAccessIsQuiescing());
        if (available && (!restore || revision == s_revision)) {
            reused = s_current == resource;
            changed = !reused || s_use_builtin;
            if (!reused) {
                previous = std::move(s_current);
                s_current = resource;
                std::snprintf(s_system_font, sizeof(s_system_font), "%s", resource->file);
                std::snprintf(s_requested_font, sizeof(s_requested_font), "%s", resource->file);
                ++s_revision;
            }
            s_use_builtin = false;
            s_restore_failed = false;
            UpdateFontViews(resource);
            applied = true;
        }
    }
    if (applied) {
        s_restore_enabled.store(true, std::memory_order_release);
        // 字体视图地址保持稳定，显式通知原有控件重新测量文字及布局。
        if (changed) {
            lv_obj_report_style_change(nullptr);
            lv_obj_invalidate(lv_screen_active());
        }
        ESP_LOGI("UiFont", "operation=%s result=ready source=%s reused=%d", restore ? "restore" : "apply",
                 resource->file[0] ? "sd_ttf" : "builtin", reused ? 1 : 0);
        ScreenShowToast(LangString_SETTINGS_SYSTEM_FONT_APPLIED_SUCCESSFULLY);
    }
    return applied;
}

static bool DropUnavailableFont(uint32_t revision, unsigned generation) {
    const auto status = SdAccessStatus();
    if ((status && status.stage != StorageStage::Mount) || SdAccessIsQuiescing() ||
        generation != SdAccessMountGeneration()) {
        return false;
    }
    auto* adapter = LVAdapterDisplay::Instance();
    if (!adapter) {
        return false;
    }
    DisplayLockGuard ui_lock(adapter);
    if (!ui_lock) {
        return false;
    }
    UiFontResourcePtr previous;
    {
        std::lock_guard<std::mutex> lock(s_font_mutex);
        if (revision != s_revision || !s_requested_font[0] ||
            (s_current && s_current->generation == generation)) {
            return false;
        }
        previous = std::move(s_current);
        s_system_font[0] = '\0';
        s_use_builtin = false;
        s_restore_failed = true;
        s_restore_failure_revision = revision;
        UpdateFontViews({});
    }
    lv_obj_report_style_change(nullptr);
    lv_obj_invalidate(lv_screen_active());
    ESP_LOGW("UiFont", "operation=restore result=builtin_fallback");
    return true;
}

static void RefreshFontSource(unsigned generation) {
    bool changed = false;
    bool failed = false;
    const bool paused = SdAccessIsQuiescing();
    {
        std::lock_guard<std::mutex> lock(s_font_mutex);
        const bool use_builtin = s_current && s_current->file[0] &&
            (paused || s_current->generation != generation);
        changed = s_use_builtin != use_builtin;
        if (changed) {
            s_use_builtin = use_builtin;
            UpdateFontViews(use_builtin ? UiFontResourcePtr{} : s_current);
        }
        failed = s_restore_failed && s_restore_failure_revision == s_revision;
    }
    if (changed) {
        // 在本帧测量和绘制前统一切换，避免旧字体量得出字宽却读不到位图。
        lv_obj_report_style_change(nullptr);
        lv_obj_invalidate(lv_screen_active());
    }
    if (failed && !paused) {
        ScreenDialogAction actions[] = {{LangString_SETTINGS_OK, {}}};
        if (ScreenShowChoiceDialog(lv_screen_active(), LangString_SETTINGS_FONT_RESTORE_FAILED,
                actions, 1)) {
            std::lock_guard<std::mutex> lock(s_font_mutex);
            s_restore_failed = false;
        }
    }
}

const lv_font_t* UiFont(UiFontRole role) {
    const auto index = static_cast<unsigned>(role);
    return &FontViews()[index < kUiRoleCount ? index : 0];
}

const lv_font_t* UiFontForSize(uint16_t size_px, bool emphasis) {
    for (unsigned i = kUiRoleCount; i < kUiFontCount; ++i) {
        const auto& spec = kUiFontSpecs[i];
        if (spec.size != size_px || spec.emphasis != emphasis) continue;
        return &FontViews()[i];
    }
    return nullptr;
}

const lv_font_t* UiFontCompact(const lv_font_t* preferred) {
    for (auto role : {UiFontRole::Emphasis, UiFontRole::TitleEmphasis, UiFontRole::LargeEmphasis,
                     UiFontRole::CaptionEmphasis}) {
        if (preferred == UiFont(role)) {
            return UiFont(UiFontRole::CaptionEmphasis);
        }
    }
    return UiFont(UiFontRole::Caption);
}

UiFontResourcePtr UiFontLoadFile(const char* file, bool preview_only, int* error) try {
    if (error) {
        *error = 0;
    }
    if (!ValidFontFile(file)) {
        if (error) {
            *error = 0x03;
        }
        return {};
    }
    const unsigned generation = SdAccessMountGeneration();
    {
        std::lock_guard<std::mutex> lock(s_font_mutex);
        if (s_current && std::strcmp(s_current->file, file) == 0) {
            if (!file[0] || s_current->generation == generation) {
                return s_current;
            }
        }
    }
    auto resource = std::make_shared<UiFontResource>();
    std::snprintf(resource->file, sizeof(resource->file), "%s", file);
    if (!file[0]) {
        resource->preview = *BuiltinFonts()[0];
        return resource;
    }
    SdAccessTransaction transaction;
    if (!transaction) {
        if (error) {
            *error = -1;
        }
        return {};
    }
    resource->generation = SdAccessMountGeneration();
    char path[SD_FILE_PATH_CAPACITY];
    std::snprintf(path, sizeof(path), "%s/%s", SD_PATH_FONT_SRC, file);
    resource->fonts[0] = TtfRuntimeOpen(path, GetUiResourceProfile().ui_font_size, TtfRuntimeUse::SystemUi, error);
    if (!resource->fonts[0]) {
        return {};
    }
    resource->fonts[1] = preview_only || GetUiResourceProfile().ui_font_size == GetUiResourceProfile().ui_caption_font_size
        ? resource->fonts[0] : TtfRuntimeOpen(path, GetUiResourceProfile().ui_caption_font_size, TtfRuntimeUse::SystemUi, error);
    if (!resource->fonts[1]) {
        return {};
    }
    if (!preview_only) {
        // Title faces are optional: tight PSRAM must not block the system-font apply.
        for (unsigned i = kUiRoleCount; i < kUiFontCount; ++i) {
            const auto& spec = kUiFontSpecs[i];
            if (spec.font_slot < 2 || resource->fonts[spec.font_slot]) continue;
            int extra_error = 0;
            resource->fonts[spec.font_slot] = TtfRuntimeOpen(path, spec.size, TtfRuntimeUse::SystemUi, &extra_error);
            if (!resource->fonts[spec.font_slot]) {
                ESP_LOGW("UiFont", "operation=load stage=title_font result=unavailable size=%d error=%d",
                         spec.size, extra_error);
            }
        }
    }
    if (SdAccessIsQuiescing() || resource->generation != SdAccessMountGeneration()) {
        if (error) {
            *error = -1;
        }
        return {};
    }
    resource->preview = *TtfRuntimeFont(resource->fonts[0]);
    resource->preview.line_height = BuiltinFonts()[0]->line_height;
    resource->preview.base_line = BuiltinFonts()[0]->base_line;
    resource->preview.fallback = BuiltinFonts()[0];
    return resource;
} catch (const std::bad_alloc&) {
    ESP_LOGE("UiFont", "operation=load result=no_memory");
    if (error) {
        *error = 0x40;
    }
    return {};
}

const lv_font_t* UiFontPreview(const UiFontResourcePtr& resource) {
    return resource && (!resource->file[0] || resource->generation == SdAccessMountGeneration())
        ? &resource->preview : nullptr;
}

bool UiFontSetFile(const UiFontResourcePtr& resource) {
    return PublishFont(resource, 0, false);
}

const char* UiFontFile() {
    return s_system_font;
}

void UiFontRestore() try {
    Settings settings("display");
    auto file = settings.GetString("system_font");
#if METALIO_MINIMAL_UI
    // Migrate only the previous bundled default once; preserve other user fonts.
    Settings marker("monoleaf", true);
    if (!marker.GetBool("atelier_ui_v2", false) && !settings.ReadFailed()) {
        if (file == "BeVietnamPro-Regular.ttf" || file == "BeVietnamPro-Medium.ttf") {
            Settings display("display", true);
            if (display.SetString("system_font", "") && display.Commit()) file.clear();
        }
        if (file != "BeVietnamPro-Regular.ttf" && file != "BeVietnamPro-Medium.ttf") {
            marker.SetBool("atelier_ui_v2", true); marker.Commit();
        }
    }
#endif
    if (!ValidFontFile(file.c_str())) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(s_font_mutex);
        std::snprintf(s_requested_font, sizeof(s_requested_font), "%s", file.c_str());
        ++s_revision;
    }
    s_restore_enabled.store(true, std::memory_order_release);
} catch (const std::bad_alloc&) {
    ESP_LOGE("UiFont", "operation=restore stage=preferences result=no_memory");
}

void UiFontPoll() try {
    if (!s_restore_enabled.load(std::memory_order_acquire)) {
        return;
    }
    static unsigned attempted_generation = UINT32_MAX;
    static uint32_t attempted_revision = UINT32_MAX;
    const unsigned generation = SdAccessMountGeneration();
    RefreshFontSource(generation);
    if (s_restore_interrupted.exchange(false, std::memory_order_acq_rel)) {
        attempted_generation = UINT32_MAX;
    }
    char file[SD_FILE_NAME_CAPACITY];
    uint32_t revision;
    {
        std::lock_guard<std::mutex> lock(s_font_mutex);
        if (!s_requested_font[0] || (s_current && std::strcmp(s_current->file, s_requested_font) == 0 &&
                                     s_current->generation == generation)) {
            return;
        }
        std::snprintf(file, sizeof(file), "%s", s_requested_font);
        revision = s_revision;
    }
    if (SdAccessIsQuiescing()) {
        return;
    }
    if (s_restore_busy.load(std::memory_order_acquire) || esp_timer_get_time() < s_restore_retry_at ||
        (attempted_generation == generation && attempted_revision == revision)) {
        return;
    }
    const auto status = SdAccessStatus();
    if (status) {
        if (status.stage == StorageStage::Mount) {
            if (DropUnavailableFont(revision, generation)) {
                attempted_generation = generation;
                attempted_revision = revision;
            }
        }
        return;
    }
    s_restore_busy.store(true, std::memory_order_release);
    if (!TaskExecutor::Schedule([file = std::string(file), revision, generation] {
            bool completed = false;
            try {
                auto resource = UiFontLoadFile(file.c_str());
                if (resource) {
                    completed = PublishFont(resource, revision, true);
                } else {
                    completed = DropUnavailableFont(revision, generation);
                }
            } catch (const std::bad_alloc&) {
                ESP_LOGE("UiFont", "operation=restore stage=publish result=no_memory");
                completed = DropUnavailableFont(revision, generation);
            }
            s_restore_interrupted.store(!completed, std::memory_order_release);
            s_restore_busy.store(false, std::memory_order_release);
        }, TaskDomain::Storage)) {
        s_restore_busy.store(false, std::memory_order_release);
        s_restore_retry_at = esp_timer_get_time() + 5000000;
        return;
    }
    attempted_generation = generation;
    attempted_revision = revision;
} catch (const std::bad_alloc&) {
    s_restore_busy.store(false, std::memory_order_release);
    s_restore_retry_at = esp_timer_get_time() + 5000000;
    ESP_LOGE("UiFont", "operation=restore stage=schedule result=no_memory");
}
