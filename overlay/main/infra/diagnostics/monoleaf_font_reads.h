#pragma once

#include <atomic>
#include <cstdint>

/**
 * @file monoleaf_font_reads.h
 * @brief Monoleaf: how much of drawing a page is waiting for font files on the card; only for the page log.
 */
namespace font_reads {

inline std::atomic<uint32_t> blocks{0};  // parts of font files read from the card since start
inline std::atomic<uint32_t> us{0};      // time that took

}  // namespace font_reads
