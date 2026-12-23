#pragma once
/**
 * @file monoleaf_one_book.h
 * @brief Geometry of the "One book" interface (Home and Library), in native 684 x 1216 panel coordinates.
 *        Pure arithmetic without LVGL, so tools/test_one_book.py checks it on the host.
 */
#include <algorithm>

namespace one_book {

inline constexpr int kPanelW = 684, kPanelH = 1216, kMargin = 36;

// Home: the time, one cover, the page edges still to read beside it, two lines of text and the button captions.
inline constexpr int kCoverW = 548, kCoverH = 822, kCoverY = 92;
inline constexpr int kCaptionY = 932, kAuthorY = 996, kPercentW = 140;
// The time above the cover, and at the bottom what each front button does, over the button itself.
inline constexpr int kClockY = 24, kClockH = 52;
inline constexpr int kKeyW = 132, kKeyIconY = 1082, kKeyIconH = 56, kKeyTextY = 1142, kKeyTextH = 40;
inline constexpr int kCardPad = 56;
inline constexpr int kEdges = 12, kEdgePitch = 5, kEdgeW = 2, kEdgeGap = 4, kEdgeInset = 6;

/** @brief Page edges to show: the book gets thinner while it is read. Unread or unknown = all, finished = none. */
inline int PageEdges(int progress_x10) {
    if (progress_x10 >= 995) return 0;
    const int left = 1000 - std::clamp(progress_x10, 0, 1000);
    return std::clamp((left * kEdges + 500) / 1000, 1, kEdges);
}

struct Box {
    int x, y, w, h;
};
/** @brief Edge i beside a cover drawn w x h; covers stand on the bottom line of the frame, at its left side. */
inline Box PageEdge(int i, int w, int h) {
    const int inset = kEdgeInset + i;
    return {kMargin + w + kEdgeGap + i * kEdgePitch, kCoverY + kCoverH - h + inset, kEdgeW, std::max(1, h - 2 * inset)};
}

// Library: nine covers to a page, or nine names (authors, collections).
inline constexpr int kGridCols = 3, kGridRows = 3, kPerPage = kGridCols * kGridRows;
inline constexpr int kTileW = 188, kTileH = 282, kTileGapX = 24, kTileGapY = 30, kGridY = 136;
inline constexpr int kTabsY = 30, kTabsH = 84, kGroupRowH = 102;
inline constexpr int kPagerY = 1108, kPagerH = 88;
inline constexpr int kWordW = 130, kWordGap = 34;  // Search, Audio, Import; space after a list name
inline constexpr int kPageLabelW = 300, kArrowW = 84, kArrowGap = 56;
/** @brief Left edge of the previous (0) and next (1) arrow, either side of "1 / 6". */
inline int ArrowX(int i) {
    return i ? kPanelW / 2 + kArrowGap : kPanelW / 2 - kArrowGap - kArrowW;
}

/** @brief Caption box of a front button centred at @p center; it may touch the panel edge but not leave it. */
inline Box KeyCaption(int center) {
    return {std::clamp(center - kKeyW / 2, 0, kPanelW - kKeyW), kKeyIconY, kKeyW, kKeyTextY + kKeyTextH - kKeyIconY};
}

inline Box Tile(int i) {
    return {kMargin + (i % kGridCols) * (kTileW + kTileGapX), kGridY + (i / kGridCols) * (kTileH + kTileGapY), kTileW,
            kTileH};
}
inline Box GroupRow(int i) {
    return {kMargin, kGridY + i * kGroupRowH, kPanelW - 2 * kMargin, kGroupRowH};
}

}  // namespace one_book
