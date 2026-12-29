#pragma once
/**
 * @file monoleaf_one_book.h
 * @brief Geometry of the "One book" interface (Home and Library), in native 684 x 1216 panel coordinates.
 *        Pure arithmetic without LVGL, so tools/test_one_book.py checks it on the host.
 */
#include <algorithm>

namespace one_book {

inline constexpr int kPanelW = 684, kPanelH = 1216, kMargin = 36;

// Home: the time and the reading streak, one cover, the page edges still to read beside it, the title in up to three lines, the author, and the words of the front keys.
inline constexpr int kClockY = 20, kClockW = 160;
inline constexpr int kCoverW = 548, kCoverH = 822, kCoverY = 78;
inline constexpr int kCaptionY = 908, kPercentW = 140;
// The whole title: one line in the size that Classic begins with, or two smaller ones, or three in the size of the text.
inline constexpr int kTitleW = kPanelW - 2 * kMargin, kTitleMaxH = 129;
inline constexpr int kDetailH = 59, kNoticeH = 70;  // the line of the author, or "Update 1.6.5 available", and the percentage
/** @brief Top of the line below a title that is `title_h` high; 0 while the title is on the card and not here. */
inline int DetailY(int title_h) { return kCaptionY + std::clamp(title_h, 0, kTitleMaxH); }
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
inline constexpr int kWordW = 130;  // Search, Refresh, Import
inline constexpr int kPageLabelW = 300, kArrowW = 84, kArrowGap = 56;
/** @brief Places n words on one line: the first at the left margin, the last at the right one, equal space between. */
inline int SpreadWords(const int* widths, int n, int* x) {
    int sum = 0;
    for (int i = 0; i < n; ++i) sum += widths[i];
    const int gap = std::max(0, kPanelW - 2 * kMargin - sum) / (n - 1);
    for (int i = 0, at = kMargin; i < n; at += widths[i] + gap, ++i) x[i] = at;
    x[n - 1] = kPanelW - kMargin - widths[n - 1];
    return gap;
}
/** @brief Left edge of the previous (0) and next (1) arrow, either side of "1 / 6". */
inline int ArrowX(int i) {
    return i ? kPanelW / 2 + kArrowGap : kPanelW / 2 - kArrowGap - kArrowW;
}

inline Box Tile(int i) {
    return {kMargin + (i % kGridCols) * (kTileW + kTileGapX), kGridY + (i / kGridCols) * (kTileH + kTileGapY), kTileW,
            kTileH};
}
inline Box GroupRow(int i) {
    return {kMargin, kGridY + i * kGroupRowH, kPanelW - 2 * kMargin, kGroupRowH};
}

// Library as a list (Settings > Home & library): title and author, the progress at the right. Nine rows on the
// places of GroupRow() here; seven below the taller header of the other two styles.
inline constexpr int kListStatusW = 110, kListRows = 7, kListRowH = 106, kListLineGap = 4;
/** @brief Row height below a header, `space` high with the pager already taken off. */
inline int ListRowHeight(int space) {
    return std::min(kListRowH, space / kListRows);
}
/** @brief Offset of the title (0) and the author (1) from the middle of the row, for their line heights. */
inline int ListLineY(int line, int title_h, int author_h) {
    return line ? (title_h + kListLineGap) / 2 : -(author_h + kListLineGap) / 2;
}

// Audiobooks: the same words and pager as the Library, with seven taller rows and the cover at the right.
inline constexpr int kAudioRows = 7, kAudioRowH = 132, kAudioArtW = 88, kAudioArtH = 116;
inline Box AudioRow(int i) {
    return {kMargin, kGridY + i * kAudioRowH, kPanelW - 2 * kMargin, kAudioRowH};
}

// Home: one word above each front key, on the line where the Library has its own words. The outer two start at the
// margins; their touch areas run on to the edge of the panel.
inline Box KeyWord(int i) {
    constexpr int x[] = {0, 359, 519, kPanelW};
    return {x[i], kPagerY, i == 0 ? 226 : x[i + 1] - x[i], kPagerH};
}

}  // namespace one_book
