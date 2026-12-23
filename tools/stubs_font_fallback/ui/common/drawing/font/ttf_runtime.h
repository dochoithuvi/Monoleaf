#pragma once
#include <cstddef>
#include <cstdint>
struct TtfRuntime;
bool TtfRuntimeAddFallback(TtfRuntime* font, const char* path);
bool TtfRuntimeAddFallbackMemory(TtfRuntime* font, const uint8_t* data, size_t size);
size_t TtfRuntimeMaxFallbacks();
