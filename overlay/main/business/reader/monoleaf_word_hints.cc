/**
 * @file monoleaf_word_hints.cc
 * @brief The lists of the word hints: found on the card, and one of them kept in memory.
 */
#include "monoleaf_word_hints.h"
#include <atomic>
#include <cstdio>
#include <mutex>
#include <new>
#include <sys/stat.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include "boards/common/storage/sd_access.h"
#include "business/reader/monoleaf_font_store.h"
#include "infra/diagnostics/firmware_memory.h"

namespace ml_hints {
namespace {

constexpr const char* kTag = "WordHints";

struct Kept {
    std::unique_ptr<uint8_t, decltype(&heap_caps_free)> data{nullptr, heap_caps_free};
    List list;
};

std::mutex s_mutex;                  // for the three below; held while a list is read, so that it is read once
std::shared_ptr<const Kept> s_kept;
int s_language = -1;                 // of s_kept
bool s_tried[kLists] = {};           // could not be used; tried again after LookForLists
std::atomic<unsigned> s_on_card{0};

std::string PathOf(int language) {
    return std::string(DictionaryFolder()) + "/" + kListFiles[language];
}

std::shared_ptr<const Kept> Read(int language) {
    const int64_t started = esp_timer_get_time();
    const char* result = "ok";
    std::shared_ptr<Kept> kept;
    size_t size = 0;
    {
        const SdAccessTransaction transaction;
        if (!transaction) {
            return {};
        }
        std::unique_ptr<std::FILE, int (*)(std::FILE*)> file(std::fopen(PathOf(language).c_str(), "rb"), std::fclose);
        struct stat info{};
        if (!file || fstat(fileno(file.get()), &info) != 0) {
            s_tried[language] = true;
            return {};
        }
        size = info.st_size > 0 ? static_cast<size_t>(info.st_size) : 0;
        if (size < kHeaderBytes || size > kMaxFileBytes) {
            result = "size";
        } else {
            kept = std::make_shared<Kept>();
            {
                std::lock_guard<std::mutex> budget(firmware_psram_budget_mutex);
                if (FirmwarePsramCanAllocate(size)) {
                    kept->data.reset(static_cast<uint8_t*>(heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)));
                }
            }
            constexpr size_t kPart = 64 * 1024;
            size_t at = 0;
            while (kept->data && at < size) {
                const size_t n = std::fread(kept->data.get() + at, 1, std::min(kPart, size - at), file.get());
                if (n == 0) {
                    break;
                }
                at += n;
            }
            result = !kept->data ? "no_memory" : at != size ? "read" : "ok";
        }
    }
    if (std::strcmp(result, "ok") == 0 && !kept->list.Open(kept->data.get(), size)) {
        result = "damaged";
    }
    ESP_LOGI(kTag, "operation=read list=%s result=%s words=%u bytes=%u ms=%lld", kListFiles[language], result,
             kept ? static_cast<unsigned>(kept->list.Words()) : 0u, static_cast<unsigned>(size),
             static_cast<long long>((esp_timer_get_time() - started) / 1000));
    if (std::strcmp(result, "ok") == 0) {
        return kept;
    }
    s_tried[language] = true;
    return {};
}

}  // namespace

std::shared_ptr<const List> UseList(int language) try {
    language = std::clamp(language, 0, kLists - 1);
    std::lock_guard<std::mutex> lock(s_mutex);
    for (int turn = 0; turn < kLists; ++turn) {
        const int one = InTurn(language, turn);
        if (s_kept && s_language == one) {
            return {s_kept, &s_kept->list};
        }
        if (s_tried[one]) {
            continue;
        }
        if (one == language && (s_on_card.load() >> one & 1u) != 0) {
            s_kept.reset();  // room for the new one; a page that is being drawn still has it
        }
        if (auto kept = Read(one)) {
            s_kept = std::move(kept);
            s_language = one;
            return {s_kept, &s_kept->list};
        }
    }
    return {};
} catch (const std::bad_alloc&) {
    return {};
}

void DropList() {
    std::lock_guard<std::mutex> lock(s_mutex);
    s_kept.reset();
    s_language = -1;
}

void LookForLists() {
    unsigned found = 0;
    {
        const SdAccessTransaction transaction;  // given back before the lock: Read asks for them in the other order
        if (!transaction) {
            return;
        }
        for (int i = 0; i < kLists; ++i) {
            struct stat info{};
            found |= stat(PathOf(i).c_str(), &info) == 0 && S_ISREG(info.st_mode) ? 1u << i : 0u;
        }
    }
    s_on_card.store(found);
    std::lock_guard<std::mutex> lock(s_mutex);
    std::fill(std::begin(s_tried), std::end(s_tried), false);
}

unsigned ListsOnCard() {
    return s_on_card.load();
}

}  // namespace ml_hints
