#pragma once
/**
 * @file monoleaf_text_styles.h
 * @brief Monoleaf: italic and bold words of a book, from its tags and from the font-style and font-weight of its CSS.
 *        A style is drawn with the reading font, leaned or thickened, at the same advance: pages, positions and
 *        bookmarks are those of the plain text. No LVGL here, so tools/test_text_styles.py runs it on the host.
 */
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

inline constexpr uint8_t kTextItalic = 1, kTextBold = 2;

struct TextStyleRun {
    uint32_t begin = 0;  // byte offset of the first character with this style; it lasts until the next run
    uint8_t style = 0;
};

namespace text_styles {

/** @brief What one CSS rule says: `mask` is what it sets, `value` what it sets it to. */
struct Rule {
    uint8_t mask = 0, value = 0;
    void Set(uint8_t bit, bool on) {
        mask |= bit;
        value = on ? value | bit : value & ~bit;
    }
};

inline std::string Lower(std::string_view text) {
    std::string out(text);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

inline std::string_view Trim(std::string_view text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);
    return text;
}

/** @brief The font-style and font-weight of a list of declarations, as in a style attribute. */
inline Rule ParseDeclarations(std::string_view text) {
    Rule rule;
    while (!text.empty()) {
        const size_t end = std::min(text.find(';'), text.size());
        const std::string_view item = text.substr(0, end);
        text.remove_prefix(std::min(end + 1, text.size()));
        const size_t colon = item.find(':');
        if (colon == std::string_view::npos) continue;
        const std::string name = Lower(Trim(item.substr(0, colon)));
        if (name != "font-style" && name != "font-weight") continue;
        std::string value = Lower(Trim(item.substr(colon + 1)));
        value.resize(std::min(value.find_first_of(" \t\r\n!"), value.size()));
        if (name == "font-style") {
            if (value == "italic" || value == "oblique") rule.Set(kTextItalic, true);
            if (value == "normal") rule.Set(kTextItalic, false);
        } else if (value == "bold" || value == "bolder") {
            rule.Set(kTextBold, true);
        } else if (value == "normal" || value == "lighter") {
            rule.Set(kTextBold, false);
        } else if (!value.empty() && std::isdigit(static_cast<unsigned char>(value[0]))) {
            rule.Set(kTextBold, std::atoi(value.c_str()) >= 600);
        }
    }
    return rule;
}

/** @brief The rules of one style sheet for `tag`, `.class` and `tag.class`; other selectors are left out. */
class Sheet {
public:
    void Parse(std::string_view css) {
        std::string text;
        text.reserve(css.size());
        for (size_t i = 0; i < css.size();) {
            if (css.compare(i, 2, "/*") == 0) {
                const size_t end = css.find("*/", i + 2);
                if (end == std::string_view::npos) break;
                i = end + 2;
            } else {
                text.push_back(css[i++]);
            }
        }
        std::string_view rest(text);
        while (!rest.empty()) {
            const size_t open = rest.find_first_of("{;");
            if (open == std::string_view::npos) return;
            if (rest[open] == ';') {  // @import, @charset
                rest.remove_prefix(open + 1);
                continue;
            }
            size_t close = open + 1;
            for (int depth = 1; close < rest.size(); ++close) {
                depth += rest[close] == '{' ? 1 : rest[close] == '}' ? -1 : 0;
                if (depth == 0) break;
            }
            const std::string_view selectors = Trim(rest.substr(0, open));
            const std::string_view body = rest.substr(open + 1, close - open - 1);
            rest.remove_prefix(std::min(close + 1, rest.size()));
            if (selectors.empty() || selectors[0] == '@') continue;  // @font-face and @media are not rules for words
            const Rule rule = ParseDeclarations(body);
            if (rule.mask != 0) Add(selectors, rule);
        }
    }

    const Rule* Find(const std::string& selector) const {
        const auto found = rules_.find(selector);
        return found == rules_.end() ? nullptr : &found->second;
    }
    bool empty() const { return rules_.empty(); }

private:
    void Add(std::string_view selectors, const Rule& rule) {
        while (!selectors.empty()) {
            const size_t comma = std::min(selectors.find(','), selectors.size());
            const std::string_view one = Trim(selectors.substr(0, comma));
            selectors.remove_prefix(std::min(comma + 1, selectors.size()));
            const size_t dot = one.find('.');
            const bool simple = !one.empty() && one.size() <= 64 &&
                                one.find_first_of(" \t\r\n>+~:#[*\\") == std::string_view::npos &&
                                (dot == std::string_view::npos || one.find('.', dot + 1) == std::string_view::npos);
            if (!simple) continue;
            // Tag names are compared without case, class names with it.
            const size_t split = std::min(dot, one.size());
            const std::string key = Lower(one.substr(0, split)) + std::string(one.substr(split));
            if (rules_.size() >= 1024 && !rules_.count(key)) return;
            Rule& kept = rules_[key];
            kept.value = (kept.value & ~rule.mask) | (rule.value & rule.mask);
            kept.mask |= rule.mask;
        }
    }
    std::unordered_map<std::string, Rule> rules_;
};

using Sheets = std::unordered_map<std::string, Sheet>;  // by path in the EPUB

/** @brief The style of the open elements of one chapter. */
class Tracker {
public:
    void Use(const Sheet* sheet) {
        if (sheet && !sheet->empty() && used_.size() < 16) used_.push_back(sheet);
    }
    uint8_t style() const { return style_; }

    /** @param name lower case, without a namespace. @param classes and @param inline_css the attributes. */
    void Open(const std::string& name, const std::string& classes, const std::string& inline_css) {
        if (IsVoid(name)) return;
        if (name == "p" && skipped_ == 0) Close(name);  // paragraphs do not nest; HTML may leave out the end tag
        if (open_.size() >= kMaxDepth) {
            ++skipped_;
            return;
        }
        open_.push_back({Hash(name), style_});
        if (name == "i" || name == "em" || name == "cite" || name == "dfn" || name == "var") style_ |= kTextItalic;
        if (name == "b" || name == "strong") style_ |= kTextBold;
        if (!used_.empty()) {
            Apply(name);
            ForEachClass(classes, [&](const std::string& item) { Apply("." + item); });
            ForEachClass(classes, [&](const std::string& item) { Apply(name + "." + item); });
        }
        if (!inline_css.empty()) Apply(ParseDeclarations(inline_css));
    }

    void Close(const std::string& name) {
        if (IsVoid(name)) return;
        if (skipped_ > 0) {
            --skipped_;
            return;
        }
        const uint32_t hash = Hash(name);
        for (size_t i = open_.size(); i-- > 0;) {
            if (open_[i].name == hash) {
                style_ = open_[i].outside;
                open_.resize(i);
                return;
            }
        }
    }

private:
    struct Element {
        uint32_t name;    // hash of the tag name
        uint8_t outside;  // style around the element
    };
    static constexpr size_t kMaxDepth = 256;

    static bool IsVoid(const std::string& name) {
        return name == "br" || name == "img" || name == "hr" || name == "image" || name == "link" || name == "meta" ||
               name == "wbr" || name == "col" || name == "input" || name == "area" || name == "source";
    }
    static uint32_t Hash(const std::string& name) {
        uint32_t hash = 2166136261u;
        for (unsigned char c : name) hash = (hash ^ c) * 16777619u;
        return hash;
    }
    template <typename F>
    static void ForEachClass(const std::string& classes, const F& use) {
        for (size_t i = 0; i < classes.size();) {
            const size_t begin = classes.find_first_not_of(" \t\r\n", i);
            if (begin == std::string::npos) return;
            const size_t end = std::min(classes.find_first_of(" \t\r\n", begin), classes.size());
            use(classes.substr(begin, end - begin));
            i = end;
        }
    }
    void Apply(const Rule& rule) { style_ = (style_ & ~rule.mask) | (rule.value & rule.mask); }
    void Apply(const std::string& selector) {
        for (const Sheet* sheet : used_) {
            if (const Rule* rule = sheet->Find(selector)) Apply(*rule);
        }
    }

    std::vector<const Sheet*> used_;
    std::vector<Element> open_;
    size_t skipped_ = 0;  // elements deeper than kMaxDepth
    uint8_t style_ = 0;
};

/** @brief The runs of the text [begin, begin + size) out of `runs`, counted from its start; empty when it is plain. */
inline std::vector<TextStyleRun> Cut(const std::vector<TextStyleRun>& runs, uint32_t begin, uint32_t size) {
    std::vector<TextStyleRun> out;
    uint8_t style = 0;
    for (const auto& run : runs) {
        if (run.begin > begin && run.begin - begin >= size) break;
        if (run.begin <= begin) {
            style = run.style;
            continue;
        }
        if (out.empty() && style != 0) out.push_back({0, style});
        if (run.style != (out.empty() ? 0 : out.back().style)) out.push_back({run.begin - begin, run.style});
    }
    if (out.empty() && style != 0) out.push_back({0, style});
    return out;
}

}  // namespace text_styles
