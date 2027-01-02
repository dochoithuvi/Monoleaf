#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

const char* LangCurrent();
uint32_t LangRevision();

extern const char* LangString_LIBRARY_BOOK_COUNT_ONE;
extern const char* LangString_LIBRARY_BOOK_COUNT_OTHER;

inline bool LangIs(const char* code) {
    const char* language = LangCurrent();
    return language != nullptr && std::strcmp(language, code) == 0;
}

// Chinese and Japanese write the year before the month and the month before the day.
inline bool LangYearFirst() {
    return LangIs("zh-Hans") || LangIs("ja-JP");
}

/** @brief "January 2027", with the name of the month in the language of the screens. */
inline void LangFormatMonthYear(const char* month, int year, char* out, size_t size) {
    if (LangYearFirst()) {
        std::snprintf(out, size, "%d年%s", year, month);
    } else if (LangIs("hu-HU")) {
        std::snprintf(out, size, "%d. %s", year, month);
    } else if (LangIs("vi-VN")) {
        std::snprintf(out, size, "%s, %d", month, year);
    } else {
        std::snprintf(out, size, "%s %d", month, year);
    }
}

/** @brief "Sunday, 31/1", the month first where the year comes first. */
inline void LangFormatDay(const char* weekday, int day, int month, char* out, size_t size) {
    if (LangYearFirst()) {
        std::snprintf(out, size, "%d月%d日 %s", month, day, weekday);
    } else if (LangIs("hu-HU")) {
        std::snprintf(out, size, "%02d. %02d., %s", month, day, weekday);
    } else {
        std::snprintf(out, size, "%s, %d/%d", weekday, day, month);
    }
}

inline void LangFormatBookCount(uint32_t count, char* out, size_t size) {
    if (out == nullptr || size == 0) {
        return;
    }
    if (LangIs("pl-PL")) {
        const uint32_t last = count % 10;
        const uint32_t last_two = count % 100;
        const char* noun = count == 1 ? "książka" :
            (last >= 2 && last <= 4 && (last_two < 12 || last_two > 14) ? "książki" : "książek");
        std::snprintf(out, size, "%u %s", static_cast<unsigned>(count), noun);
        return;
    }
    if (LangIs("ru-RU") || LangIs("uk-UA")) {
        const uint32_t last = count % 10;
        const uint32_t last_two = count % 100;
        const char* noun = last_two >= 11 && last_two <= 14 ? "книг" :
            last == 1 ? "книга" : last >= 2 && last <= 4 ? "книги" : "книг";
        std::snprintf(out, size, "%u %s", static_cast<unsigned>(count), noun);
        return;
    }
    if (LangIs("cs-CZ") && count >= 2 && count <= 4) {
        std::snprintf(out, size, "%u knihy", static_cast<unsigned>(count));
        return;
    }
    const bool singular = count == 1 || (count == 0 && (LangIs("fr-FR") || LangIs("pt-BR")));
    const char* noun = singular ? LangString_LIBRARY_BOOK_COUNT_ONE : LangString_LIBRARY_BOOK_COUNT_OTHER;
    std::snprintf(out, size, "%u %s", static_cast<unsigned>(count), noun);
}
