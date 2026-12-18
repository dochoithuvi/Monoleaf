#pragma once

#include <algorithm>

// Pure integer geometry, shared by the LVGL renderer and native regression tests.
namespace book_sheet_glyphs {

enum class SheetGlyph { Contents, Fonts, Bookmark, Settings };
using Mask = const char* [16];

inline constexpr Mask kSheetContentsMask = {
    "................",
    "###.############",
    "###.############",
    "###.............",
    "................",
    "................",
    "###.############",
    "###.############",
    "###.............",
    "................",
    "................",
    "###.############",
    "###.############",
    "###.............",
    "................",
    "................",
};

inline constexpr Mask kSheetFontMask = {
    "...##...........",
    "..####..........",
    "..####..........",
    "..##.##.........",
    ".##..##.........",
    ".##..##....####.",
    ".##...##..##..##",
    "##....##......##",
    "########...#####",
    "########..##..##",
    "##....##.##...##",
    "##....##.##...##",
    "##....##..##.###",
    "##....##...#####",
    "##....##........",
    "................",
};

inline constexpr Mask kSheetBookmarkMask = {
    ".##############.",
    ".##############.",
    ".##..........##.",
    ".##..........##.",
    ".##..........##.",
    ".##..........##.",
    ".##..........##.",
    ".##..........##.",
    ".##..........##.",
    ".##..........##.",
    ".##..........##.",
    ".##....##....##.",
    ".##...####...##.",
    ".##..##..##..##.",
    ".#####....#####.",
    ".###........###.",
};

inline constexpr Mask kSheetSettingsMask = {
    "...###..........",
    "..#####.........",
    "################",
    "################",
    "..#####.........",
    "...###..........",
    "..........###...",
    ".........#####..",
    "################",
    "################",
    ".........#####..",
    "..........###...",
    "......#####.....",
    "################",
    "################",
    ".......###......",
};

inline const Mask& MaskFor(SheetGlyph glyph) {
    switch (glyph) {
        case SheetGlyph::Contents: return kSheetContentsMask;
        case SheetGlyph::Fonts: return kSheetFontMask;
        case SheetGlyph::Bookmark: return kSheetBookmarkMask;
        case SheetGlyph::Settings: return kSheetSettingsMask;
    }
    return kSheetContentsMask;
}

inline bool SameRun(const char* row, int first, int end) {
    if ((first > 0 && row[first - 1] == '#') ||
        (end < 16 && row[end] == '#')) {
        return false;
    }
    for (int x = first; x < end; ++x) {
        if (row[x] != '#') return false;
    }
    return true;
}

// Merge identical adjacent horizontal runs into one rectangle. No heap
// allocation or floating-point transforms; the result is pixel-exact.
template <typename Emit>
void ForEachMaskRect(const Mask& rows, int size, Emit emit) {
    if (size <= 0) return;
    for (int y = 0; y < 16; ++y) {
        for (int x = 0; x < 16;) {
            if (rows[y][x] != '#') { ++x; continue; }
            const int first = x;
            while (x < 16 && rows[y][x] == '#') ++x;
            if (y > 0 && SameRun(rows[y - 1], first, x)) continue;
            int bottom = y + 1;
            while (bottom < 16 && SameRun(rows[bottom], first, x)) ++bottom;
            const int x0 = first * size / 16, x1 = x * size / 16;
            const int y0 = y * size / 16, y1 = bottom * size / 16;
            if (x1 > x0 && y1 > y0) emit(x0, y0, x1 - x0, y1 - y0);
        }
    }
}

struct ToolbarGeometry {
    int cell;
    int chip_width;
    int edge;
};

// All sizes are physical pixels. Fit inside the actual button, including
// the vertical border inset, rather than subtracting oversized fixed gaps.
inline ToolbarGeometry FitToolbar(int tab_width, int nav_height,
                                  int desired_cell, int desired_edge,
                                  int extra_width, int outer_gap, int inner_gap) {
    const int button_height = std::max(1, nav_height - 4);
    const int cell = std::max(1, std::min({desired_cell, button_height - outer_gap, tab_width}));
    const int chip_width = std::min(tab_width, cell + extra_width);
    const int edge = std::max(1, std::min({desired_edge, cell - inner_gap, chip_width - inner_gap}));
    return {cell, chip_width, edge};
}

}  // namespace book_sheet_glyphs
