#pragma once

#include "bengali_letters.h"
#include "text_encoding.h"

/**
 * @brief Monoleaf 1.9.3: the next letter of a line of a book, as it is measured and drawn: a character, or a whole Bengali
 * cluster under its own number (bengali_letters.h). Layout, line measuring, drawing and finding a word under a finger all
 * take their letters from here, so that they agree on them.
 * @return its bytes; 0 at the end
 */
inline size_t ReaderNextLetter(const uint8_t* text, size_t size, size_t at, uint32_t* cp) {
    if (bengali::At(text, size, at)) {
        return bengali::Next(text, size, at, cp);
    }
    const size_t n = at < size ? Utf8Next(text + at, size - at, cp) : 0;
    if (n != 0 && *cp >= bengali::kFirst) {
        *cp = 0xFFFD;  // a private character of the book must not pass for a cluster
    }
    return n;
}
