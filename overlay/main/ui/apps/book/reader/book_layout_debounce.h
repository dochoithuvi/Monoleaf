#pragma once

#include <cstdint>

/** @brief 即时应用排版预览（可重载字体） */
void ApplyReaderLayoutLive(bool reload_font);

/** @brief 取消排版防抖定时器 */
void CancelLayoutDebounce();

/** @brief 提交尚未应用的排版设置，当前章节由既有排版任务重建 */
void FlushLayoutDebounce();

/** @brief Monoleaf: how long after the last touch a change is laid out: at once for a typeface, see StepPace for - and +. */
inline constexpr uint32_t kLayoutNowMs = 1;

/** @brief Monoleaf: the same for a tap on - or +. Asked once for each, and before its HoldLayoutPicture(). */
uint32_t LayoutStepDelay();

/** @brief 防抖调度排版应用 */
void ScheduleLayoutApply(bool reload_font, uint32_t delay_ms = 0);

/**
 * @brief Monoleaf: the text is about to change in view of the reader. The screen waits a moment for it, so the sheet and
 *        the text come in one picture instead of two.
 */
void HoldLayoutPicture();

/**
 * @brief Monoleaf 1.7.8: a book is being opened, and ShowLayoutPicture() tells how long that took. When the book was kept in
 *        memory the "Opening" page is not drawn first: the panel would still be busy with it when the text is ready.
 */
void HoldOpeningPicture(bool kept);

/** @brief Monoleaf: the open sheet no longer covers rows that were not drawn: draw the page if some are missing. */
void DrawUncoveredText();

/** @brief Monoleaf: the text is ready, or will not come. */
void ShowLayoutPicture(const char* why);

/**
 * @brief Monoleaf: the page was just drawn anew and is not on its way to the panel yet. The layout of the rest of the
 *        chapter and the fonts that are made ready wait for it: they ask the same font and memory for their letters.
 */
bool TextPictureUnderWay();
/** @brief UI task: the same until the panel has shown it. The work that would share the card and the processors with the
 *         panel waits for this one; it ends by itself. */
bool TextPictureNotSeen();

/** @brief 排版提示是否忙碌 */
bool IsLayoutHintBusy();

/** @brief 标记排版提示忙碌 */
void MarkLayoutHintBusy();

/** @brief 标记排版提示完成 */
void MarkLayoutHintDone();

/** @brief 确保排版提示定时器存在 */
void EnsureLayoutHintTimer();

/** @brief 停止排版提示定时器 */
void StopLayoutHintTimer();
