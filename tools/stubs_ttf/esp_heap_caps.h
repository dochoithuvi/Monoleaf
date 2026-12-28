#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_8BIT 2
#define MALLOC_CAP_INTERNAL 4
#define MALLOC_CAP_DMA 8
inline std::atomic<size_t> stub_psram_free{12u << 20};
inline void* heap_caps_malloc(size_t n, uint32_t) { return std::malloc(n); }
inline void* heap_caps_realloc(void* p, size_t n, uint32_t) { return std::realloc(p, n); }
inline void heap_caps_free(void* p) { std::free(p); }
inline size_t heap_caps_get_free_size(uint32_t) { return stub_psram_free.load(); }
