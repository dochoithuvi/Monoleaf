#pragma once

#include <atomic>
#include <functional>
#include <lvgl.h>
#include "monoleaf_word_hints.h"
#include "reader_types.h"

/**
 * @brief 计算整页阅读方格或点阵背景像素
 * @note 方格和完整灰点均分整页，间距取整误差不超过 1 像素；方格底线内收 1 像素。
 */
uint8_t ReadingBackgroundPixel(int mode, int x, int y, int width, int height);

/** @brief Monoleaf: what the short meanings above rare words are written with; style.hint_room is kept free for them. */
struct PageHints {
    const ml_hints::List* list = nullptr;
    const lv_font_t* font = nullptr;
};

/**
 * @brief 将已分页的正文页画成 L8 位图（白 0xFF / 黑 0x00）
 * @note 按行绘制（PageItem 已是折行结果）；插图保留空位，由现有图片加载流程填充。
 * @param page_h 完整阅读视口高度；内部按实际占用裁剪输出，保留完整视口的行布局
 * @param image_tops 按页内插图顺序返回插图顶部坐标，可为空
 * @param cancelled 可选取消标记；取消后返回 false，调用方不得发布输出
 * @param underline_mode kBookReaderUnderline* 同名取值（0/1/2），本头不依赖 book UI
 */
bool RasterPageTextToL8(const Page& page, const lv_font_t* font, int spacing_percent, lv_coord_t para_gap, int page_w,
                        int page_h, int underline_mode, RasterImage& out, bool antialias = false,
                        std::vector<int>* image_tops = nullptr, const TextStyle& style = {},
                        const std::atomic<bool>* cancelled = nullptr, const PageHints& hints = {});

/**
 * @brief 将竖排正文画成 L8 位图，按文字方向排列各列
 * @param cancelled 可选取消标记；取消后返回 false，调用方不得发布输出
 * @param right_to_left 为真时列从右往左排列；下划线始终位于列右侧
 */
bool RasterPageVerticalTextToL8(const Page& page, const lv_font_t* font, int spacing_percent, lv_coord_t para_gap,
                                int page_w, int page_h, int rule_mode, RasterImage& out, bool antialias = false,
                                bool right_to_left = false, const TextStyle& style = {},
                                const std::atomic<bool>* cancelled = nullptr);

/**
 * @brief 按完整视口的共享行单元及插图占位计算已用高度，供裁剪短页输出
 * @return 返回已用高度；页面不适配当前布局或没有内容时返回 0
 */
int EstimatePageTextHeight(const Page& page, const lv_font_t* font, int spacing_percent, lv_coord_t para_gap, int max_h,
                           int line_gap = -1, int above = 0);

/**
 * @brief Monoleaf: how many items, from the first one, start above `visible_h`.
 * @note The rows are those of RasterPageTextToL8 for the whole page, so these items alone give the same pixels there.
 */
size_t PageItemsAbove(const Page& page, const lv_font_t* font, int spacing_percent, lv_coord_t para_gap, int page_h,
                      int visible_h, int line_gap = -1, int above = 0);

/**
 * @brief Monoleaf: the word drawn at (x, y) of the picture that RasterPageTextToL8 makes from the same arguments.
 * @param neighbour copies the page before (-1) or after (1); asked only when a word may go over the edge of the page
 * @return false on a space, a margin, a picture or a sign that is no word. Reads the font, never the drawing buffer.
 */
bool TextWordAt(const Page& page, const lv_font_t* font, int spacing_percent, lv_coord_t para_gap, int page_w, int page_h,
                int x, int y, TextWordHit& out, const TextStyle& style = {},
                const std::function<bool(int, Page&)>& neighbour = {});

/** @brief 页内是否仅有文本（可走页光栅） */
bool PageIsTextOnly(const Page& page);
