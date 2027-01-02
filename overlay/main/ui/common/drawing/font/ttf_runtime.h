#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <lvgl.h>

struct TtfRuntime;

enum class TtfRuntimeUse {
    Reader, // 阅读正文，保留分页步进及大容量位图缓存
    SystemUi, // 系统界面，紧凑缓存且不长期占用 SD 文件句柄
    ReaderSpare, // Monoleaf: a reading font that may be chosen next: smaller caches until TtfRuntimeAdopt
};

/** @brief 打开按需渲染的 TTF/OTF 字体；失败返回空指针。 */
TtfRuntime* TtfRuntimeOpen(const char* path, int size_px, TtfRuntimeUse use = TtfRuntimeUse::Reader, int* error = nullptr);

/** @brief 关闭字体文件并释放字形缓存和后台任务。 */
void TtfRuntimeClose(TtfRuntime* font);

/** @brief 获取生命周期与运行时字体一致的 LVGL 字体对象。 */
const lv_font_t* TtfRuntimeFont(const TtfRuntime* font);

/** @brief 获取仅供分页测宽的字体视图；步进缓存不可用时回退正文字体。 */
const lv_font_t* TtfRuntimeLayoutFont(const TtfRuntime* font);

/**
 * @brief Monoleaf: add a fallback font file for characters the main font lacks (Thai, Japanese, Latin…).
 *        Fallbacks are searched in the order they were added, at the same pixel size and baseline.
 *        Call right after TtfRuntimeOpen, before the font is shared; at most TtfRuntimeMaxFallbacks().
 */
bool TtfRuntimeAddFallback(TtfRuntime* font, const char* path);

/** @brief Monoleaf: same as TtfRuntimeAddFallback, for a font kept in flash (data must outlive the runtime). */
bool TtfRuntimeAddFallbackMemory(TtfRuntime* font, const uint8_t* data, size_t size);

/** @brief Monoleaf: number of fallback fonts a runtime can hold. */
size_t TtfRuntimeMaxFallbacks();

/** @brief Monoleaf: a spare font is in use now: give it the caches of a reading font, keeping what it has. */
void TtfRuntimeAdopt(TtfRuntime* font);

/** @brief Monoleaf: a font that is only kept ready gives back the memory its letters do not need, until TtfRuntimeAdopt. */
void TtfRuntimeTrim(TtfRuntime* font);

/**
 * @brief Monoleaf: leaves the letters that were drawn for the card, see monoleaf_letter_file.h; the next time this font is opened
 *        they are read instead. Does nothing when there are only a few new ones. letter_file::WriteKept() writes them.
 */
void TtfRuntimeKeepLetters(TtfRuntime* font);

/**
 * @brief Monoleaf: close the files of a font that is only kept ready. They are opened again when they are read.
 * @return false when a file stays open, because another font reads the same one
 */
bool TtfRuntimePark(TtfRuntime* font);

/** @brief Monoleaf: the files of the font are still those on the card, and it is the same card. Reads the card. */
bool TtfRuntimeIsCurrent(TtfRuntime* font);

/** @brief 批量预热当前页的码点，复用有容量上限的字形缓存；缺字不视为错误。 */
bool TtfRuntimePrewarm(TtfRuntime* font, const uint32_t* codepoints, size_t count,
                       const std::atomic<bool>* cancelled = nullptr);
