// Monoleaf 1.5.8: the reader's fallback choice is listed once, saved in the book cache, and reused by the next start
// without listing fonts_ttf on the UI thread. Built with stubs (tools/stubs_font_fallback) by test_font_fallback.py.
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <string>
#include <vector>
#include "esp_timer.h"
#include "sysmgmt/tasks/task_executor.h"
#include "ui/common/drawing/font/ttf_runtime.h"
#include "ui/home/monoleaf_font_fallback.h"

namespace sfnt {
int g_coverage_reads = 0;
}
static std::vector<std::string> g_added;
static std::deque<std::function<void()>> g_jobs;
static esp_timer_cb_t g_timer_cb = nullptr;
static bool g_timer_armed = false;
static int64_t g_now = 0;

const uint8_t* const kMlThaiFallbackFont = reinterpret_cast<const uint8_t*>("x");
const size_t kMlThaiFallbackFontSize = 1;
bool SdAccessIsQuiescing() { return false; }
unsigned SdAccessMountGeneration() { return 1; }
int64_t esp_timer_get_time() { return g_now += 1000; }
esp_err_t esp_timer_create(const esp_timer_create_args_t* args, esp_timer_handle_t* out) {
    g_timer_cb = args->callback;
    *out = reinterpret_cast<esp_timer_handle_t>(0x1);
    return ESP_OK;
}
esp_err_t esp_timer_start_once(esp_timer_handle_t, uint64_t) {
    g_timer_armed = true;
    return ESP_OK;
}
bool TaskExecutor::Schedule(std::function<void()> callback, TaskDomain) {
    g_jobs.push_back(std::move(callback));
    return true;
}
bool TtfRuntimeAddFallback(TtfRuntime*, const char* path) {
    const char* slash = std::strrchr(path, '/');
    g_added.push_back(slash ? slash + 1 : path);
    return true;
}
bool TtfRuntimeAddFallbackMemory(TtfRuntime*, const uint8_t*, size_t) {
    g_added.push_back("builtin");
    return true;
}
size_t TtfRuntimeMaxFallbacks() { return 3; }

static void RunBackground() {
    if (g_timer_armed) {
        g_timer_armed = false;
        g_timer_cb(nullptr);
    }
    while (!g_jobs.empty()) {
        auto job = std::move(g_jobs.front());
        g_jobs.pop_front();
        job();
    }
}

int main(int argc, char** argv) {
    assert(argc == 2);
    const std::string phase = argv[1];
    const std::string primary = std::string(TEST_ROOT) + "/fonts_ttf/Bookerly-Regular.ttf";
    auto* font = reinterpret_cast<TtfRuntime*>(0x10);
    if (phase == "first") {
        // First ever open: listed on the spot (as before), then saved by the background check.
        g_added.clear();
        MlAttachReaderFallbacks(font, primary.c_str());
        assert((g_added == std::vector<std::string>{"builtin", "MiSans-Normal.ttf"}));
        const int reads = sfnt::g_coverage_reads;
        assert(reads == 2);  // the reading font and the Japanese font, not the macOS side file
        RunBackground();
        assert(sfnt::g_coverage_reads == reads);  // the check reuses the coverage already read
        FILE* cache = std::fopen(TEST_ROOT "/cache/ml_font_fallback.tsv", "r");
        assert(cache);
        std::fclose(cache);
        // Second open in the same start: no listing, same fonts.
        g_added.clear();
        MlAttachReaderFallbacks(font, primary.c_str());
        assert((g_added == std::vector<std::string>{"builtin", "MiSans-Normal.ttf"}));
        assert(sfnt::g_coverage_reads == reads);
        // The other fonts of the sheet use the same listing: nothing is listed, a new choice is only saved.
        std::remove(TEST_ROOT "/fonts_ttf/._MiSans-Normal.ttf");
        FILE* thai = std::fopen(TEST_ROOT "/fonts_ttf/Unlisted.ttf", "wb");
        std::fputc(2, thai);
        std::fclose(thai);
        const std::string other = std::string(TEST_ROOT) + "/fonts_ttf/MiSans-Normal.ttf";
        g_added.clear();
        MlAttachReaderFallbacks(font, other.c_str());
        assert((g_added == std::vector<std::string>{"builtin"}) && g_timer_armed);
        RunBackground();
        assert(sfnt::g_coverage_reads == reads);
        MlAttachReaderFallbacks(font, other.c_str());
        assert(!g_timer_armed);  // known, saved and listed a moment ago
        // The fonts on the card changed: listed again.
        MlForgetFontListing();
        g_added.clear();
        MlAttachReaderFallbacks(font, primary.c_str());
        RunBackground();
        assert(sfnt::g_coverage_reads == reads + 1);
        g_added.clear();
        MlAttachReaderFallbacks(font, primary.c_str());
        assert((g_added == std::vector<std::string>{"Unlisted.ttf", "MiSans-Normal.ttf"}));
        std::remove(TEST_ROOT "/fonts_ttf/Unlisted.ttf");
        MlForgetFontListing();
        MlAttachReaderFallbacks(font, primary.c_str());
        RunBackground();
    } else if (phase == "restart") {
        // Next start: the choice comes from the saved file; no font tables are read before the book opens.
        g_added.clear();
        MlAttachReaderFallbacks(font, primary.c_str());
        assert((g_added == std::vector<std::string>{"builtin", "MiSans-Normal.ttf"}));
        assert(sfnt::g_coverage_reads == 0);
        // A font that is only made ready next to it: neither listed later nor put in the place of the reading font.
        RunBackground();
        g_now += 200 * 1000 * 1000;  // the listing is old by now
        const int read_before = sfnt::g_coverage_reads;
        const std::string spare = std::string(TEST_ROOT) + "/fonts_ttf/MiSans-Normal.ttf";
        MlAttachReaderFallbacks(font, spare.c_str(), true);
        assert(!g_timer_armed && g_jobs.empty());  // known already: nothing to do at all
        FILE* added = std::fopen(TEST_ROOT "/fonts_ttf/Spare.ttf", "wb");
        std::fputc(1, added);
        std::fclose(added);
        MlAttachReaderFallbacks(font, (std::string(TEST_ROOT) + "/fonts_ttf/Spare.ttf").c_str(), true);
        assert(g_timer_armed && sfnt::g_coverage_reads > read_before);  // a new one: listed once, then saved
        const int read_after = sfnt::g_coverage_reads;
        g_now += 200 * 1000 * 1000;
        std::remove(TEST_ROOT "/cache/ml_font_fallback.tsv");
        RunBackground();
        FILE* saved = std::fopen(TEST_ROOT "/cache/ml_font_fallback.tsv", "r");
        assert(saved && sfnt::g_coverage_reads == read_after);
        char saved_text[4096] = {};
        assert(std::fread(saved_text, 1, sizeof(saved_text) - 1, saved) > 0 && std::strstr(saved_text, "P\tSpare.ttf"));
        std::fclose(saved);
        std::remove(TEST_ROOT "/fonts_ttf/Spare.ttf");
        // The reading font's own check still comes, also when the spare font was there first.
        MlAttachReaderFallbacks(font, primary.c_str());
        MlAttachReaderFallbacks(font, spare.c_str(), true);
        assert(g_timer_armed);
        sfnt::g_coverage_reads = 0;
        // A Thai font copied in meanwhile is found by the background check and used from the next open.
        FILE* thai = std::fopen(TEST_ROOT "/fonts_ttf/Sarabun-Regular.ttf", "wb");
        std::fputc(2, thai);
        std::fclose(thai);
        RunBackground();
        assert(sfnt::g_coverage_reads == 1);  // only the new file
        g_added.clear();
        MlAttachReaderFallbacks(font, primary.c_str());
        assert((g_added == std::vector<std::string>{"Sarabun-Regular.ttf", "MiSans-Normal.ttf"}));
    } else if (phase == "prewarm") {
        // Start-up prewarm: the storage worker chooses before any book opens.
        MlPrewarmReaderFallbacks(primary.c_str());
        assert(g_jobs.size() == 1 && !g_timer_armed);
        RunBackground();
        const int reads = sfnt::g_coverage_reads;
        g_added.clear();
        MlAttachReaderFallbacks(font, primary.c_str());
        assert(sfnt::g_coverage_reads == reads);
        assert((g_added == std::vector<std::string>{"Sarabun-Regular.ttf", "MiSans-Normal.ttf"}));
    } else {
        return 2;
    }
    std::printf("phase %s ok\n", phase.c_str());
    return 0;
}
