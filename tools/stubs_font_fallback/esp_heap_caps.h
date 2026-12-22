#pragma once
#include <cstddef>
#include <cstdint>
#define MALLOC_CAP_SPIRAM (1u << 10)
size_t heap_caps_get_largest_free_block(uint32_t caps);
