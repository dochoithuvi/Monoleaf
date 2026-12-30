// Monoleaf: picks the hyphenation patterns for a book.
//
// Built-in languages come from hyphenation_tries.cc (flash). Any other hypher trie can be copied to the SD card as
// metalio/e-ink/hyphenation/<code>.bin (for example de.bin); it is read once into PSRAM and kept for the rest of
// the session, so layout copies of the reading session can share the pointer safely.

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string_view>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include "hyphenation.h"
#include "infra/storage/sd_paths.h"

namespace {

constexpr const char* TAG = "Hyphenation";
constexpr size_t kMaxExternal = 5;          // distinct SD languages kept per session: three are choices of the settings
constexpr long kMaxExternalBytes = 512 * 1024;  // the largest hypher trie (Hungarian) is about 350 KB

struct External {
    char code[3] = {0, 0, 0};
    uint8_t* data = nullptr;  // nullptr while the file is missing or invalid
    size_t size = 0;
    int64_t tried_us = 0;     // time of the last attempt to read the file
};

std::mutex s_mutex;
External s_external[kMaxExternal];

ReaderHyphPatterns LoadExternal(const char code[3]) {
    ReaderHyphPatterns p;
    std::lock_guard<std::mutex> lock(s_mutex);
    External* slot = nullptr;
    for (auto& e : s_external) {
        if (e.code[0] == code[0] && e.code[1] == code[1]) {
            slot = &e;
            break;
        }
    }
    for (size_t i = 0; slot == nullptr && i < kMaxExternal; ++i) {
        if (s_external[i].code[0] == 0) {
            slot = &s_external[i];
        }
    }
    if (slot == nullptr) {
        // The settings ask for each of their languages. Those without a file must not keep out the one of a book.
        for (auto& e : s_external) {
            if (e.data == nullptr && (slot == nullptr || e.tried_us < slot->tried_us)) {
                slot = &e;
            }
        }
        if (slot != nullptr) {
            *slot = {};
        }
    }
    if (slot == nullptr) {
        return p;  // table full: keep using the languages already loaded
    }
    const int64_t now = esp_timer_get_time();
    // A missing file is looked up again at most every 30 s, not on every page of every layout pass.
    if (slot->data == nullptr && (slot->code[0] == 0 || now - slot->tried_us > 30 * 1000 * 1000)) {
        slot->code[0] = code[0];
        slot->code[1] = code[1];
        slot->tried_us = now;
        char path[96];
        std::snprintf(path, sizeof(path), SD_APP_ROOT "/hyphenation/%c%c.bin", code[0], code[1]);
        FILE* f = std::fopen(path, "rb");
        if (f != nullptr) {
            long size = -1;
            if (std::fseek(f, 0, SEEK_END) == 0) {
                size = std::ftell(f);
            }
            if (size >= 5 && size <= kMaxExternalBytes && std::fseek(f, 0, SEEK_SET) == 0) {
                auto* buf = static_cast<uint8_t*>(
                    heap_caps_malloc(static_cast<size_t>(size), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
                if (buf != nullptr && std::fread(buf, 1, static_cast<size_t>(size), f) == static_cast<size_t>(size)) {
                    const uint32_t root = (static_cast<uint32_t>(buf[0]) << 24) |
                                          (static_cast<uint32_t>(buf[1]) << 16) |
                                          (static_cast<uint32_t>(buf[2]) << 8) | buf[3];
                    if (root < static_cast<uint32_t>(size)) {
                        slot->data = buf;  // kept for the session: layout copies share this pointer
                        slot->size = static_cast<size_t>(size);
                        buf = nullptr;
                    }
                }
                if (buf != nullptr) {
                    heap_caps_free(buf);
                }
            }
            std::fclose(f);
        }
        ESP_LOGI(TAG, "external %c%c %s (%u bytes)", code[0], code[1], slot->data ? "loaded" : "unavailable",
                 static_cast<unsigned>(slot->size));
    }
    if (slot->data != nullptr) {
        p.data = slot->data;
        p.size = slot->size;
        p.code[0] = code[0];
        p.code[1] = code[1];
        ReaderHyphBounds(p.code, &p.left_min, &p.right_min);
    }
    return p;
}

}  // namespace

ReaderHyphPatterns ReaderHyphPatternsFor(const char* override_code, std::string_view book_language) {
    char code[3] = {0, 0, 0};
    if (override_code != nullptr && override_code[0] != 0 && override_code[1] != 0) {
        code[0] = override_code[0];
        code[1] = override_code[1];
    } else {
        ReaderHyphLanguageCode(book_language, code);
    }
    if (code[0] == 0) {
        return {};
    }
    ReaderHyphPatterns p = ReaderBuiltinHyphPatterns(code);
    if (p.valid()) {
        return p;
    }
    return LoadExternal(code);
}
