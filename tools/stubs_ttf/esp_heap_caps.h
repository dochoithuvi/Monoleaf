#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <malloc.h>
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_8BIT 2
#define MALLOC_CAP_INTERNAL 4
#define MALLOC_CAP_DMA 8
inline std::atomic<size_t> stub_psram_free{12u << 20};
inline std::atomic<size_t> stub_psram_used{0};  // by heap_caps_malloc and heap_caps_realloc
inline void* StubCounted(void* p) {
    stub_psram_used += p ? malloc_usable_size(p) : 0;
    return p;
}
inline void* heap_caps_malloc(size_t n, uint32_t) { return StubCounted(std::malloc(n)); }
inline void* heap_caps_realloc(void* p, size_t n, uint32_t) {
    stub_psram_used -= p ? malloc_usable_size(p) : 0;
    return StubCounted(std::realloc(p, n));
}
inline void heap_caps_free(void* p) {
    stub_psram_used -= p ? malloc_usable_size(p) : 0;
    std::free(p);
}
inline size_t heap_caps_get_free_size(uint32_t) { return stub_psram_free.load(); }
