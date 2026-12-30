#pragma once

#include <algorithm>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>
#include "lvgl.h"
#include "book_read_error.h"
#include "infra/image/image_decode.h"
#include "config.h"
#include "monoleaf_text_styles.h"

enum class BookFormat : uint8_t {
    kUnknown = 0,
    kTxt,
    kEpub,
    kEbook,
};

enum class ContentKind : uint8_t {
    kText = 0,
    kImage,
};

struct BookInfo {
    std::string path;   // 书籍的绝对路径
    std::string title;  // 显示名（文件名或 OPF 标题）
    std::string author;
    BookFormat format = BookFormat::kUnknown;
    size_t file_size = 0;
    int64_t mtime = 0;  // 文件修改时间（秒），书库列表按最新优先排序
};

// 章节/正文中的一段内容：纯文本或图片（EPUB 内路径 / 外部文件路径）
struct ContentBlock {
    ContentKind kind = ContentKind::kText;
    std::string text;                       // kText
    std::string image_href;                 // kImage：相对 EPUB 根或绝对文件路径
    int image_width = 0, image_height = 0;  // kImage：已知原图尺寸，未知为 0
    bool chapter_title = false;             // 章名段：分页后加粗居中；可含「第N章」换行接章节名
    bool continuation = false;              // 同一段正文的后续片段
    bool continues = false;                 // 此片段之后同一段正文还有内容
    std::vector<TextStyleRun> styles;       // Monoleaf: italic and bold, by byte of `text`; none before the first run
};

using ContentBlockSink = std::function<bool(ContentBlock&&)>;  // 同步消费正文，返回 false 停止读取

// 一页上的一个绘制单元
struct PageItem {
    uint32_t source_chapter = 0; // 原始正文编号，不随目录分组改变
    uint64_t source_progress = 0; // 原文累计内容位置，不依赖分页参数
    uint32_t source_block = UINT32_MAX;
    uint32_t source_begin = 0, source_end = 0;
    ContentKind kind = ContentKind::kText;
    std::string text;
    std::string image_href;
    lv_coord_t image_w = 0;
    lv_coord_t image_h = 0;
    // 段首行：渲染侧 pad_left 两字宽（不依赖源文空格/U+3000 字形）
    bool para_indent = false;
    // 段前加间距（段首行，含不缩进的章名）；渲染侧非页首时插入垂直 spacer
    bool para_gap_before = false;
    // 章名行：加粗居中；「第N章」与章节名可分行；误识别也不丢句
    bool chapter_title = false;
    bool justify = false;  // 容量折行的正文续行或续列，允许按对齐设置拉伸；段末和章名不拉伸
    bool hyphenated = false; // 行末包含排版添加的连字符，不属于源正文
    bool centered = false; // 居中显示正文占位文字，不使用章名样式
    std::vector<TextStyleRun> styles; // Monoleaf: italic and bold, by byte of `text`; empty for plain text
};

struct Page {
    std::vector<PageItem> items;
};

// Monoleaf: a word found on a page, without the punctuation around it and whole when a line cuts it.
struct TextWordHit {
    struct Line {
        int x0 = 0, x1 = 0;          // the part of the word in one line, [x0, x1)
        int below = 0, bottom = 0;   // first row under its letters, and the end of the line's cell
    };
    std::string word;
    uint32_t source_chapter = 0, source_block = UINT32_MAX;
    uint32_t source_begin = 0, source_end = 0;  // as in PageItem: bytes of the block, for text that has them
    std::vector<Line> lines;                    // one, or one more for each line the word goes over
};

inline constexpr int kReaderWordGapMin = -4, kReaderWordGapMax = 24;  // Monoleaf: pixels of the Word spacing setting
inline constexpr int kReaderWeightMax = 6;  // Monoleaf: steps of the Weight setting

struct TextStyle {
    bool inline_images = true; // 显示书籍内图片，关闭时在源位置显示插图占位文字
    bool justify = true; // 正文续行两端对齐，关闭时横排左对齐、竖排顶端对齐
    int line_gap = -1;                                   // 行间首选留白像素，负数沿用相对行距
    int letter_gap = 0;                                  // 每字额外步进像素
    int word_gap = 0;                                    // Monoleaf: more (or fewer) pixels for a space between words
    int indent_chars = 2;                                // 首行缩进字数
    int underline_offset = 0;                            // 装饰线相对默认位置的像素偏移
    int aa_strength = BOARD_READER_AA_STRENGTH_DEFAULT;  // 抗锯齿强度：0 弱、1 中、2 强
    int weight = 0;  // Monoleaf: how much thicker the letters are drawn, 0..kReaderWeightMax; no effect on the layout
    bool hyphenation = false; // Liang hyphenation by language; legacy split for words longer than a line.
    char hyphenation_code[3] = {0, 0, 0}; // Monoleaf: forced pattern language ("" = the book's language)
    int hints = 0;      // Monoleaf: how many rare words get their meaning above them, 0..ml_hints::kMostHints
    int hint_room = 0;  // Monoleaf: pixels kept free for it above each line; from BookSession::HintRoom, never a setting
};

// 阅读排版默认值（与 BookReaderPrefs 标准档一致；经 BookSession::SetLineSpacing 注入）
constexpr int kReaderLineSpacingPercentDefault = BOARD_READER_LINE_SPACING_PERCENT;  // 标准行疏密，按字体行框比例计算
constexpr lv_coord_t kReaderParaGapDefault =
    BOARD_READER_PARA_GAP_DEFAULT;                      // 普通段落在行距之外增加的默认段距，单位像素
constexpr lv_coord_t kReaderChapterTitleAfterGap = 10;  // 章名与后文额外间距
constexpr int kReaderUnderlineGap = 2;                  // 字形与横排下划线或竖排装饰线之间的净空像素数
constexpr int kReaderUnderlineThickness = 2;            // 横排下划线的像素线宽
constexpr int kReaderDashLength = 12;
constexpr int kReaderDashGap = 4;

/** @brief Rectangular, even dashes: both rows use the same 12 px ink / 4 px gap. */
inline bool ReaderDashedUnderlineInk(int along, int /*across*/) {
    return along >= 0 && along % (kReaderDashLength + kReaderDashGap) < kReaderDashLength;
}

/** @brief 按字体基线和字形偏移计算墨迹最下方的像素行 */
inline int ReaderGlyphInkBottom(const lv_font_t* font, const lv_font_glyph_dsc_t& glyph) {
    return static_cast<int>(font->line_height) - static_cast<int>(font->base_line) - glyph.ofs_y - 1;
}

/** @brief 在字形底部保留统一净空后计算下划线顶部坐标 */
inline int ReaderUnderlineTop(int ink_bottom) {
    return ink_bottom + kReaderUnderlineGap + 1;
}

/** @brief Place the horizontal rule at a consistent font-relative height.
 *  Clamp the saved offset to the current row and keep a clear gap after descenders.
 *  Return -1 when there is no safe room for the full line. No pagination changes.
 */
inline int ReaderAlignedUnderlineTop(int font_height, int ink_bottom, int offset, int row_remaining) {
    if (font_height <= 0 || ink_bottom < 0) return -1;
    const int earliest = std::max(font_height, ReaderUnderlineTop(ink_bottom));
    const int latest = row_remaining - kReaderUnderlineThickness;
    if (earliest > latest) return -1;
    return std::clamp(font_height + kReaderUnderlineGap + offset, earliest, latest);
}

struct TextLineLayout {
    lv_coord_t extent = 0;       // 完整阅读视口沿换行方向的长度
    lv_coord_t line_height = 0;  // 包含下划线的字形行框
    int count = 0;               // 同一视口最多容纳的行或列数
    lv_coord_t above = 0;        // Monoleaf: room for word hints above the letters, part of each row

    /** @brief 获取指定行或列均分视口后占用的长度，序号无效时返回零 */
    lv_coord_t CellHeight(int row) const {
        if (count <= 0 || row < 0 || row >= count) {
            return 0;
        }
        return static_cast<lv_coord_t>((static_cast<int64_t>(row + 1) * extent) / count -
                                       (static_cast<int64_t>(row) * extent) / count);
    }

    /** @brief 计算字形行框在当前行单元内居中所需的起始偏移 */
    lv_coord_t TextOffset(int row) const {
        return above + std::max<lv_coord_t>(0, (CellHeight(row) - above - line_height) / 2);
    }
};

/** @brief 按字体行框、相对疏密及完整视口生成均分余量的行布局。 */
inline TextLineLayout MakeTextLineLayout(const lv_font_t* font, lv_coord_t extent, int spacing_percent,
                                         bool vertical = false, int line_gap = -1, int above = 0) {
    TextLineLayout layout;
    layout.extent = std::max<lv_coord_t>(0, extent);
    const int line_h = font && font->line_height > 0 ? font->line_height : 24;
    // 行内始终预留装饰空间，开关下划线不改变文字位置和分页。
    // 竖排额外预留 1px 线宽及标题向右加粗的 1px。
    const int frame = line_h + (vertical ? kReaderUnderlineGap + 2 : kReaderUnderlineGap + kReaderUnderlineThickness);
    layout.line_height = static_cast<lv_coord_t>(frame);
    const int gap = line_gap >= 0
                        ? line_gap
                        : static_cast<int>((static_cast<int64_t>(line_h) * std::max(0, spacing_percent) + 50) / 100);
    // Word hints use half of the gap between the lines, so that the setting for it still does something.
    const int room = std::max(0, above);
    layout.above = static_cast<lv_coord_t>(room);
    const int desired = std::max(frame + room, line_h + gap + std::max(0, room - gap / 2));
    if (layout.extent >= frame + room) {
        layout.count = std::max(1, static_cast<int>(layout.extent) / std::max(1, desired));
    }
    return layout;
}

/** @brief 段落在普通行距之外增加的间距，章名后附加章后距。 */
inline lv_coord_t ReaderParagraphGap(lv_coord_t para_gap, bool previous_title) {
    return static_cast<lv_coord_t>(std::max<lv_coord_t>(0, para_gap) +
                                   (previous_title ? kReaderChapterTitleAfterGap : 0));
}

/** @brief 返回书籍格式的简短展示标签，未知格式使用问号 */
inline const char* FormatLabel(BookFormat f) {
    switch (f) {
        case BookFormat::kTxt:
            return "TXT";
        case BookFormat::kEpub:
            return "EPUB";
        case BookFormat::kEbook:
            return "EBOOK";
        default:
            return "?";
    }
}
