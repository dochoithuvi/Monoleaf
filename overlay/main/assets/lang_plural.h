#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

const char* LangCurrent();
uint32_t LangRevision();

extern const char* LangString_LIBRARY_BOOK_COUNT_ONE;
extern const char* LangString_LIBRARY_BOOK_COUNT_OTHER;

inline void LangFormatBookCount(uint32_t count, char* out, size_t size) {
    if (out == nullptr || size == 0) {
        return;
    }
    const char* language = LangCurrent();
    if (language != nullptr && std::strcmp(language, "pl-PL") == 0) {
        const uint32_t last = count % 10;
        const uint32_t last_two = count % 100;
        const char* noun = count == 1 ? "książka" :
            (last >= 2 && last <= 4 && (last_two < 12 || last_two > 14) ? "książki" : "książek");
        std::snprintf(out, size, "%u %s", static_cast<unsigned>(count), noun);
        return;
    }
    const bool singular = count == 1 || (count == 0 && language != nullptr && std::strcmp(language, "fr-FR") == 0);
    const char* noun = singular ? LangString_LIBRARY_BOOK_COUNT_ONE : LangString_LIBRARY_BOOK_COUNT_OTHER;
    std::snprintf(out, size, "%u %s", static_cast<unsigned>(count), noun);
}
