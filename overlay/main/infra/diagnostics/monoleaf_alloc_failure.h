#pragma once

#include <atomic>
#include <cstdint>

/**
 * @file monoleaf_alloc_failure.h
 * @brief Monoleaf: what the last allocation that failed had asked for. Without it the log cannot tell a full PSRAM from a full
 *        internal heap. Written by the heap's callback in firmware_memory.cc, read by the system monitor.
 */
namespace alloc_failure {
inline std::atomic<uint32_t> bytes{0};
inline std::atomic<uint32_t> caps{0};  // MALLOC_CAP_*
}  // namespace alloc_failure
