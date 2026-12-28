#pragma once

#include <string>
#include <lvgl.h>
#include "business/reader/book_bookmarks.h"
#include "business/reader/book_reader_prefs.h"

struct BookInformationView {
    lv_obj_t* rows[2] = {}; // 顶部与底部信息容器
    lv_obj_t* labels[kBookInformationCount] = {}; // 每项信息的独立文字控件
};

/** @brief 创建共享信息控件，由所属页面统一释放。 */
void CreateBookInformationLabels(BookInformationView& view);

/** @brief 按固定左中右基准排布信息，同组不换行，空间不足时优先缩略章节名。 */
void UpdateBookInformationView(BookInformationView& view, uint32_t positions, const char* const* text,
                               const lv_font_t* font, int inset, int gap, bool bottom_align_top = false);

/** @brief 重绘阻塞期间 tick 仍走：复位长按计时，避免恢复后一次判定就 LONG_PRESSED */
void ResetPointerLongPress();

/** @brief 同步底栏时钟定时器 */
void SyncFooterClockTimer();

/** @brief 停止底栏时钟定时器 */
void StopFooterClockTimer();

/** @brief 刷新正文底栏 */
void UpdateReadFooter();

/** @brief Monoleaf: what stands around a page of a book; empty when it is not known. */
struct PageInformation {
    std::string title, percent, pages;
    BookSourcePosition at;  // where the page begins
};

/** @brief Monoleaf: shown while the book that is being opened does not know its own. Empty: nothing any more. */
void ShowOpeningInformation(PageInformation information);

/** @brief Monoleaf: what stands around the page of the open book. */
PageInformation ReadPageInformation();

/** @brief 渲染目录列表 */
void RenderTocList();
