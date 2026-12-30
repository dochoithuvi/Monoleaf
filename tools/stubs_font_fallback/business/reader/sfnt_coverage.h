#pragma once
// Test stub: coverage is the first byte of the file; calls are counted.
#include <cstdio>
namespace sfnt {
enum : unsigned { kLatin = 1u << 0, kThai = 1u << 1, kJapanese = 1u << 2, kBengali = 1u << 3 };
extern int g_coverage_reads;
inline unsigned FileCoverage(const char* path) {
    ++g_coverage_reads;
    FILE* f = std::fopen(path, "rb");
    if (!f) return 0;
    const int c = std::fgetc(f);
    std::fclose(f);
    return c < 0 ? 0 : static_cast<unsigned>(c);
}
}
