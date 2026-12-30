#pragma once
#include <cstdint>
#include <mutex>
#include <esp_heap_caps.h>
// The budget rules of infra/diagnostics/firmware_memory.h without its registry of caches.
inline constexpr size_t kFirmwarePsramReserveBytes = 1024 * 1024;
inline std::mutex firmware_psram_budget_mutex, firmware_internal_budget_mutex;
inline void* FirmwareAllocatePsram(size_t n) { return heap_caps_malloc(n, 0); }
inline bool FirmwarePsramCanAllocate(size_t bytes) {
    return heap_caps_get_free_size(0) > kFirmwarePsramReserveBytes + bytes;
}
inline size_t FirmwarePsramCacheBudget(size_t) {
    const size_t free = heap_caps_get_free_size(0);
    return free > kFirmwarePsramReserveBytes ? free / 2 : 0;
}
struct FirmwareMemoryDemand {
    explicit FirmwareMemoryDemand(size_t, bool = true) {}
    ~FirmwareMemoryDemand() {}
};
struct FirmwarePrefetchScope {
    explicit FirmwarePrefetchScope(size_t, bool = true) {}
    bool Valid() const { return true; }
};
struct FirmwareCacheReclaimer {
    FirmwareCacheReclaimer(void (*callback)(void*), void* context) : callback(callback), context(context) {}
    void (*callback)(void*);
    void* context;
};
