/**
 * @file monoleaf_opds_feed.cc
 * @brief OPDS 1.x Atom parsing, URL resolution and download naming (no ESP-IDF dependency).
 */
#include "business/reader/monoleaf_opds_feed.h"

#ifdef ESP_PLATFORM
#include "business/reader/monoleaf_kosync.h"
#endif

#include <algorithm>
#include <cctype>
#include <cstring>
#include <initializer_list>

namespace ml_opds {
namespace {

/* ---------- small string helpers ---------- */

/** Concatenate pieces into one string: one allocation, far less code than chained operator+. */
std::string Cat(std::initializer_list<std::string_view> parts) {
    size_t size = 0;
    for (auto p : parts) {
        size += p.size();
    }
    std::string out;
    out.reserve(size);
    for (auto p : parts) {
        out.append(p.data(), p.size());
    }
    return out;
}

bool IEquals(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

bool IStartsWith(std::string_view s, std::string_view prefix) {
    return s.size() >= prefix.size() && IEquals(s.substr(0, prefix.size()), prefix);
}

bool IEndsWith(std::string_view s, std::string_view suffix) {
    return s.size() >= suffix.size() && IEquals(s.substr(s.size() - suffix.size()), suffix);
}

bool IContains(std::string_view s, std::string_view needle) {
    if (needle.empty()) {
        return true;
    }
    for (size_t i = 0; i + needle.size() <= s.size(); ++i) {
        if (IEquals(s.substr(i, needle.size()), needle)) {
            return true;
        }
    }
    return false;
}

std::string Lower(std::string_view s) {
    std::string out(s);
    for (auto& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

bool IsSpace(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

std::string_view Trim(std::string_view s) {
    while (!s.empty() && IsSpace(s.front())) {
        s.remove_prefix(1);
    }
    while (!s.empty() && IsSpace(s.back())) {
        s.remove_suffix(1);
    }
    return s;
}

void AppendUtf8(std::string& out, uint32_t cp) {
    if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
        cp = 0xFFFD;
    }
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

/** Collapse runs of white space to one space and trim. */
std::string Collapse(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    bool space = false;
    for (char c : s) {
        if (IsSpace(c)) {
            space = !out.empty();
            continue;
        }
        if (space) {
            out.push_back(' ');
            space = false;
        }
        out.push_back(c);
    }
    return out;
}

/** Shorten to @p max bytes without splitting a UTF-8 sequence; adds "…" when cut. */
std::string Shorten(std::string s, size_t max) {
    if (s.size() <= max) {
        return s;
    }
    size_t cut = max >= 3 ? max - 3 : 0;
    while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) {
        --cut;
    }
    s.resize(cut);
    while (!s.empty() && s.back() == ' ') {
        s.pop_back();
    }
    s += "\xE2\x80\xA6";
    return s;
}

/** Remove markup from an HTML fragment (block tags become spaces). */
std::string StripTags(std::string_view html) {
    std::string out;
    out.reserve(html.size());
    for (size_t i = 0; i < html.size(); ++i) {
        if (html[i] != '<') {
            out.push_back(html[i]);
            continue;
        }
        const size_t end = html.find('>', i + 1);
        if (end == std::string_view::npos) {
            break;
        }
        out.push_back(' ');
        i = end;
    }
    return out;
}

/* ---------- a tolerant, non-validating XML reader ---------- */

struct Token {
    enum Kind { Start, End, Text, Eof } kind = Eof;
    std::string_view name;   // local name (prefix removed)
    std::string_view attrs;  // raw attribute text of a start tag
    bool self_closing = false;
    std::string text;        // decoded character data (Text)
};

class Reader {
public:
    explicit Reader(std::string_view xml) : s_(xml) {
        // UTF-8 byte order mark.
        if (s_.size() >= 3 && static_cast<unsigned char>(s_[0]) == 0xEF &&
            static_cast<unsigned char>(s_[1]) == 0xBB && static_cast<unsigned char>(s_[2]) == 0xBF) {
            p_ = 3;
        }
    }

    Token Next() {
        Token t;
        while (p_ < s_.size()) {
            if (s_[p_] != '<') {
                const size_t end = s_.find('<', p_);
                const size_t stop = end == std::string_view::npos ? s_.size() : end;
                t.kind = Token::Text;
                t.text = DecodeEntities(s_.substr(p_, stop - p_));
                p_ = stop;
                return t;
            }
            if (s_.compare(p_, 4, "<!--") == 0) {
                const size_t end = s_.find("-->", p_ + 4);
                p_ = end == std::string_view::npos ? s_.size() : end + 3;
                continue;
            }
            if (s_.compare(p_, 9, "<![CDATA[") == 0) {
                const size_t end = s_.find("]]>", p_ + 9);
                const size_t stop = end == std::string_view::npos ? s_.size() : end;
                t.kind = Token::Text;
                t.text = std::string(s_.substr(p_ + 9, stop - p_ - 9));
                p_ = end == std::string_view::npos ? s_.size() : end + 3;
                return t;
            }
            if (s_.compare(p_, 2, "<?") == 0) {
                const size_t end = s_.find("?>", p_ + 2);
                p_ = end == std::string_view::npos ? s_.size() : end + 2;
                continue;
            }
            if (s_.compare(p_, 2, "<!") == 0) {  // DOCTYPE and other declarations
                const size_t end = s_.find('>', p_ + 2);
                p_ = end == std::string_view::npos ? s_.size() : end + 1;
                continue;
            }
            // Element tag: find the closing '>' outside quoted attribute values.
            size_t q = p_ + 1;
            char quote = 0;
            for (; q < s_.size(); ++q) {
                const char c = s_[q];
                if (quote) {
                    if (c == quote) {
                        quote = 0;
                    }
                } else if (c == '"' || c == '\'') {
                    quote = c;
                } else if (c == '>') {
                    break;
                }
            }
            if (q >= s_.size()) {
                p_ = s_.size();
                break;
            }
            std::string_view body = s_.substr(p_ + 1, q - p_ - 1);
            p_ = q + 1;
            bool end_tag = false;
            if (!body.empty() && body.front() == '/') {
                end_tag = true;
                body.remove_prefix(1);
            }
            bool self_closing = false;
            if (!body.empty() && body.back() == '/') {
                self_closing = true;
                body.remove_suffix(1);
            }
            size_t name_end = 0;
            while (name_end < body.size() && !IsSpace(body[name_end])) {
                ++name_end;
            }
            std::string_view name = body.substr(0, name_end);
            const size_t colon = name.rfind(':');
            if (colon != std::string_view::npos) {
                name.remove_prefix(colon + 1);
            }
            if (name.empty()) {
                continue;
            }
            t.kind = end_tag ? Token::End : Token::Start;
            t.name = name;
            t.attrs = body.substr(name_end);
            t.self_closing = self_closing;
            return t;
        }
        t.kind = Token::Eof;
        return t;
    }

private:
    std::string_view s_;
    size_t p_ = 0;
};

/** Value of attribute @p key (local name, case-sensitive) in a raw attribute string, decoded. */
std::string Attr(std::string_view attrs, std::string_view key) {
    size_t i = 0;
    while (i < attrs.size()) {
        while (i < attrs.size() && IsSpace(attrs[i])) {
            ++i;
        }
        const size_t name_start = i;
        while (i < attrs.size() && attrs[i] != '=' && !IsSpace(attrs[i])) {
            ++i;
        }
        std::string_view name = attrs.substr(name_start, i - name_start);
        while (i < attrs.size() && IsSpace(attrs[i])) {
            ++i;
        }
        if (i >= attrs.size() || attrs[i] != '=') {
            if (i == name_start) {
                ++i;  // stray character
            }
            continue;
        }
        ++i;
        while (i < attrs.size() && IsSpace(attrs[i])) {
            ++i;
        }
        std::string_view value;
        if (i < attrs.size() && (attrs[i] == '"' || attrs[i] == '\'')) {
            const char quote = attrs[i++];
            const size_t end = attrs.find(quote, i);
            const size_t stop = end == std::string_view::npos ? attrs.size() : end;
            value = attrs.substr(i, stop - i);
            i = stop + 1;
        } else {
            const size_t start = i;
            while (i < attrs.size() && !IsSpace(attrs[i])) {
                ++i;
            }
            value = attrs.substr(start, i - start);
        }
        const size_t colon = name.rfind(':');
        if (colon != std::string_view::npos && name.substr(0, colon) != "xmlns") {
            name.remove_prefix(colon + 1);
        }
        if (name == key) {
            return DecodeEntities(value);
        }
    }
    return {};
}

/** Text content of the element just opened (handles nesting); leaves the reader after its end tag. */
std::string ElementText(Reader& reader, const Token& open) {
    if (open.self_closing) {
        return {};
    }
    std::string out;
    int depth = 1;
    while (depth > 0) {
        Token t = reader.Next();
        switch (t.kind) {
            case Token::Eof:
                return out;
            case Token::Text:
                out += t.text;
                break;
            case Token::Start:
                if (!t.self_closing) {
                    ++depth;
                }
                out.push_back(' ');  // <br/>, <p>, <div> … separate words
                break;
            case Token::End:
                --depth;
                out.push_back(' ');
                break;
        }
    }
    return out;
}

void SkipElement(Reader& reader, const Token& open) {
    if (!open.self_closing) {
        (void)ElementText(reader, open);
    }
}

/* ---------- OPDS link classification ---------- */

constexpr std::string_view kAcquisition = "http://opds-spec.org/acquisition";

bool IsAtomType(std::string_view type) {
    return IContains(type, "application/atom+xml") || IContains(type, "opds-catalog");
}

bool IsAcquisitionRel(std::string_view rel) {
    if (!IStartsWith(rel, kAcquisition)) {
        return false;
    }
    const std::string_view kind = rel.substr(kAcquisition.size());
    // Plain and open-access downloads only; buying, borrowing and previews need a store flow.
    return kind.empty() || IEquals(kind, "/open-access");
}

bool IsNavigationRel(std::string_view rel) {
    if (rel.empty() || IEquals(rel, "subsection") || IEquals(rel, "start") || IEquals(rel, "collection")) {
        return true;
    }
    // Sort orders, featured, recommended, shelves, groups… (but not facets or crawlable dumps).
    return IStartsWith(rel, "http://opds-spec.org/") && !IStartsWith(rel, "http://opds-spec.org/facet") &&
           !IStartsWith(rel, "http://opds-spec.org/crawlable") && !IStartsWith(rel, "http://opds-spec.org/image") &&
           !IStartsWith(rel, kAcquisition);
}

std::string_view FormatLabel(std::string_view type) {
    const std::string_view mime = Trim(type.substr(0, type.find(';')));
    struct Known {
        const char* mime;
        const char* label;
    };
    static constexpr Known kKnown[] = {
        {"application/epub+zip", "EPUB"},
        {"application/kepub+zip", "KEPUB"},
        {"application/x-kobo-epub+zip", "KEPUB"},
        {"application/pdf", "PDF"},
        {"application/x-mobipocket-ebook", "MOBI"},
        {"application/x-mobi8-ebook", "AZW3"},
        {"application/vnd.amazon.ebook", "AZW"},
        {"application/x-cbz", "CBZ"},
        {"application/vnd.comicbook+zip", "CBZ"},
        {"application/x-cbr", "CBR"},
        {"application/vnd.comicbook-rar", "CBR"},
        {"application/x-fictionbook+xml", "FB2"},
        {"application/fb2+zip", "FB2"},
        {"text/plain", "TXT"},
        {"application/rtf", "RTF"},
        {"text/rtf", "RTF"},
        {"text/html", "HTML"},
        {"application/xhtml+xml", "HTML"},
        {"application/vnd.openxmlformats-officedocument.wordprocessingml.document", "DOCX"},
        {"application/x-djvu", "DJVU"},
        {"image/vnd.djvu", "DJVU"},
    };
    for (const auto& k : kKnown) {
        if (IEquals(mime, k.mime)) {
            return k.label;
        }
    }
    return {};
}

struct LinkInfo {
    std::string rel, type, href, title;
};

/** 3 EPUB, 2 Kobo KEPUB (an EPUB), 1 plain text, 0 not openable — from the type, else the link's extension. */
int LinkRank(const LinkInfo& link) {
    const std::string_view mime = Trim(std::string_view(link.type).substr(0, link.type.find(';')));
    if (IContains(mime, "kepub")) {
        return 2;
    }
    if (IContains(mime, "epub")) {  // application/epub+zip, application/epub, application/x-epub+zip
        return 3;
    }
    if (IEquals(mime, "text/plain")) {
        return 1;
    }
    if (!mime.empty() && !IEquals(mime, "application/octet-stream") && !IEquals(mime, "binary/octet-stream") &&
        !IEquals(mime, "application/zip") && !IEquals(mime, "application/x-zip-compressed")) {
        return 0;
    }
    std::string_view path = link.href;
    path = path.substr(0, path.find_first_of("?#"));
    if (IEndsWith(path, ".kepub.epub")) {
        return 2;
    }
    if (IEndsWith(path, ".epub")) {
        return 3;
    }
    if (IEndsWith(path, ".txt")) {
        return 1;
    }
    return 0;
}

LinkInfo ReadLink(const Token& t) {
    LinkInfo link;
    link.rel = std::string(Trim(Attr(t.attrs, "rel")));
    link.type = std::string(Trim(Attr(t.attrs, "type")));
    link.href = std::string(Trim(Attr(t.attrs, "href")));
    link.title = Attr(t.attrs, "title");
    return link;
}

void FinishEntry(Entry& e, const std::vector<LinkInfo>& links, const std::vector<std::string>& authors,
                 const std::string& base) {
    // Best supported download: EPUB first, then plain text; prefer the first of each.
    int best_rank = 0;
    std::vector<std::string> labels;
    bool any_acquisition = false;
    std::string nav;
    for (const auto& link : links) {
        if (link.href.empty()) {
            continue;
        }
        // Real-world feeds: some omit rel, use "enclosure"/"alternate", or send a vague type
        // (octet-stream, application/epub, kepub) with the extension only in the link.
        const int rank = LinkRank(link);
        const bool ebook_type = !FormatLabel(link.type).empty();
        const bool loose_rel = link.rel.empty() || IEquals(link.rel, "enclosure") || IEquals(link.rel, "alternate");
        const bool acquisition = IsAcquisitionRel(link.rel) || (loose_rel && (rank > 0 || ebook_type));
        if (acquisition) {
            any_acquisition = true;
            std::string_view label = FormatLabel(link.type);
            if (label.empty() && rank > 0) {
                label = rank == 1 ? "TXT" : rank == 2 ? "KEPUB" : "EPUB";
            }
            if (!label.empty() && std::find(labels.begin(), labels.end(), label) == labels.end()) {
                labels.emplace_back(label);
            }
            if (rank > best_rank) {
                best_rank = rank;
                e.format = rank == 1 ? Format::Text : Format::Epub;
                e.acq_type = std::string(Trim(link.type.substr(0, link.type.find(';'))));
                e.acq_href = ResolveUrl(base, link.href);
            }
            continue;
        }
        if (nav.empty() && IsAtomType(link.type) && !IContains(link.type, "type=entry") &&
            IsNavigationRel(link.rel)) {
            nav = ResolveUrl(base, link.href);
        }
    }
    if (!any_acquisition) {
        e.nav_href = nav;
    }
    e.unsupported_only = any_acquisition && e.format == Format::None;
    for (size_t i = 0; i < labels.size(); ++i) {
        e.formats += (i ? " \xC2\xB7 " : "") + labels[i];
    }
    if (!authors.empty()) {
        e.author = authors[0];
        if (authors.size() == 2) {
            e.author += ", " + authors[1];
        } else if (authors.size() > 2) {
            e.author += " et al.";
        }
    }
    e.title = Shorten(Collapse(e.title), kMaxTitleBytes);
    if (e.title.empty()) {
        e.title = "Untitled";
    }
    e.author = Shorten(Collapse(e.author), 120);
    e.summary = Shorten(Collapse(e.summary), kMaxSummaryBytes);
}

/** Text of <content>/<summary>: html content arrives escaped, so strip it after decoding. */
std::string ContentText(Reader& reader, const Token& t) {
    const std::string type = Lower(Trim(Attr(t.attrs, "type")));
    std::string text = ElementText(reader, t);
    if (type == "html" || type == "text/html") {
        text = DecodeEntities(StripTags(text));
    }
    return text;
}

void ParseEntry(Reader& reader, const std::string& base, Entry& e) {
    std::vector<LinkInfo> links;
    std::vector<std::string> authors;
    std::string content;
    int depth = 1;
    while (depth > 0) {
        Token t = reader.Next();
        if (t.kind == Token::Eof) {
            break;
        }
        if (t.kind == Token::End) {
            --depth;
            continue;
        }
        if (t.kind != Token::Start) {
            continue;
        }
        if (depth != 1) {  // inside an element we do not read (e.g. publisher)
            if (!t.self_closing) {
                ++depth;
            }
            continue;
        }
        if (t.name == "title") {
            e.title = ElementText(reader, t);
        } else if (t.name == "link") {
            if (links.size() < 40) {
                links.push_back(ReadLink(t));
            }
            SkipElement(reader, t);
        } else if (t.name == "author") {
            // <author><name>…</name><uri/></author>
            std::string name;
            if (!t.self_closing) {
                int inner = 1;
                while (inner > 0) {
                    Token a = reader.Next();
                    if (a.kind == Token::Eof) {
                        break;
                    }
                    if (a.kind == Token::End) {
                        --inner;
                    } else if (a.kind == Token::Start) {
                        if (inner == 1 && a.name == "name") {
                            name = ElementText(reader, a);
                        } else if (!a.self_closing) {
                            ++inner;
                        }
                    }
                }
            }
            name = Collapse(name);
            if (!name.empty() && authors.size() < 8) {
                authors.push_back(name);
            }
        } else if (t.name == "creator") {  // dc:creator in some feeds
            std::string name = Collapse(ElementText(reader, t));
            if (!name.empty() && authors.size() < 8) {
                authors.push_back(name);
            }
        } else if (t.name == "summary") {
            e.summary = ContentText(reader, t);
        } else if (t.name == "content") {
            content = ContentText(reader, t);
        } else {
            SkipElement(reader, t);
        }
    }
    if (Trim(e.summary).empty()) {
        e.summary = content;
    }
    FinishEntry(e, links, authors, base);
}

int HexValue(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

std::string PercentDecode(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            const int hi = HexValue(s[i + 1]);
            const int lo = HexValue(s[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>(hi * 16 + lo));
                i += 2;
                continue;
            }
        }
        out.push_back(s[i]);
    }
    return out;
}

std::string PercentEncodeComponent(std::string_view s) {
    static const char* kHex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[c >> 4]);
            out.push_back(kHex[c & 15]);
        }
    }
    return out;
}

struct UrlParts {
    std::string scheme, authority, path, query;
    bool has_authority = false, has_query = false;
};

UrlParts SplitUrl(std::string_view url) {
    UrlParts u;
    const size_t hash = url.find('#');
    if (hash != std::string_view::npos) {
        url = url.substr(0, hash);
    }
    const size_t colon = url.find(':');
    const size_t first_sep = url.find_first_of("/?");
    if (colon != std::string_view::npos && colon > 0 && (first_sep == std::string_view::npos || colon < first_sep)) {
        bool scheme_ok = std::isalpha(static_cast<unsigned char>(url[0])) != 0;
        for (size_t i = 0; i < colon && scheme_ok; ++i) {
            const char c = url[i];
            scheme_ok = std::isalnum(static_cast<unsigned char>(c)) || c == '+' || c == '-' || c == '.';
        }
        if (scheme_ok) {
            u.scheme = Lower(url.substr(0, colon));
            url.remove_prefix(colon + 1);
        }
    }
    if (url.size() >= 2 && url[0] == '/' && url[1] == '/') {
        url.remove_prefix(2);
        const size_t end = url.find_first_of("/?");
        u.has_authority = true;
        u.authority = std::string(url.substr(0, end));
        url = end == std::string_view::npos ? std::string_view() : url.substr(end);
    }
    const size_t q = url.find('?');
    if (q != std::string_view::npos) {
        u.has_query = true;
        u.query = std::string(url.substr(q + 1));
        url = url.substr(0, q);
    }
    u.path = std::string(url);
    return u;
}

std::string RemoveDotSegments(const std::string& path) {
    std::vector<std::string> out;
    size_t i = 0;
    const bool absolute = !path.empty() && path[0] == '/';
    std::string segment;
    bool trailing_slash = false;
    while (i <= path.size()) {
        const size_t end = path.find('/', i);
        const size_t stop = end == std::string::npos ? path.size() : end;
        segment = path.substr(i, stop - i);
        const bool last = end == std::string::npos;
        if (segment == ".") {
            trailing_slash = last;
        } else if (segment == "..") {
            if (!out.empty()) {
                out.pop_back();
            }
            trailing_slash = last;
        } else if (!(segment.empty() && i == 0 && absolute)) {
            out.push_back(segment);
            trailing_slash = false;
        }
        if (last) {
            break;
        }
        i = end + 1;
    }
    std::string result = absolute ? "/" : "";
    for (size_t k = 0; k < out.size(); ++k) {
        result += out[k];
        if (k + 1 < out.size()) {
            result += "/";
        }
    }
    if (trailing_slash && (result.empty() || result.back() != '/')) {
        result += "/";
    }
    return result;
}

std::string Join(const UrlParts& u) {
    std::string out;
    if (!u.scheme.empty()) {
        out += u.scheme + ":";
    }
    if (u.has_authority) {
        out += "//" + u.authority;
    }
    out += u.path;
    if (u.has_query) {
        out += "?" + u.query;
    }
    return out;
}

/** Value of a Content-Disposition parameter, without quotes; empty if absent. */
std::string DispositionParam(std::string_view header, std::string_view key) {
    size_t i = 0;
    while (i < header.size()) {
        size_t semi = header.find(';', i);
        // A quoted value may contain ';'.
        size_t eq = header.find('=', i);
        if (eq == std::string_view::npos) {
            break;
        }
        if (semi != std::string_view::npos && semi < eq) {
            i = semi + 1;
            continue;
        }
        const std::string_view name = Trim(header.substr(i, eq - i));
        size_t v = eq + 1;
        while (v < header.size() && IsSpace(header[v])) {
            ++v;
        }
        std::string value;
        if (v < header.size() && header[v] == '"') {
            ++v;
            while (v < header.size() && header[v] != '"') {
                if (header[v] == '\\' && v + 1 < header.size()) {
                    ++v;
                }
                value.push_back(header[v++]);
            }
            semi = header.find(';', v);
        } else {
            semi = header.find(';', v);
            value = std::string(Trim(header.substr(v, (semi == std::string_view::npos ? header.size() : semi) - v)));
        }
        if (IEquals(name, key)) {
            return value;
        }
        if (semi == std::string_view::npos) {
            break;
        }
        i = semi + 1;
    }
    return {};
}

std::string BaseName(std::string name) {
    const size_t slash = name.find_last_of("/\\");
    if (slash != std::string::npos) {
        name = name.substr(slash + 1);
    }
    return name;
}

bool HasExtension(std::string_view name, Format format) {
    if (format == Format::Epub) {
        return IEndsWith(name, ".epub");
    }
    if (format == Format::Text) {
        return IEndsWith(name, ".txt");
    }
    return false;
}

#ifndef ESP_PLATFORM
/* ---------- MD5 (RFC 1321), host tests only; the device uses mbedTLS via KOSync ---------- */

struct Md5 {
    uint32_t a = 0x67452301, b = 0xefcdab89, c = 0x98badcfe, d = 0x10325476;
    uint64_t length = 0;
    unsigned char buffer[64] = {};
    size_t used = 0;

    static uint32_t Rotate(uint32_t x, int n) {
        return (x << n) | (x >> (32 - n));
    }

    void Block(const unsigned char* p) {
        static constexpr uint32_t k[64] = {
            0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
            0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
            0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
            0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
            0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
            0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
            0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
            0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
        static constexpr int r[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
                                      5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20,
                                      4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                                      6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
        uint32_t w[16];
        for (int i = 0; i < 16; ++i) {
            w[i] = uint32_t(p[i * 4]) | (uint32_t(p[i * 4 + 1]) << 8) | (uint32_t(p[i * 4 + 2]) << 16) |
                   (uint32_t(p[i * 4 + 3]) << 24);
        }
        uint32_t aa = a, bb = b, cc = c, dd = d;
        for (int i = 0; i < 64; ++i) {
            uint32_t f;
            int g;
            if (i < 16) {
                f = (bb & cc) | (~bb & dd);
                g = i;
            } else if (i < 32) {
                f = (dd & bb) | (~dd & cc);
                g = (5 * i + 1) % 16;
            } else if (i < 48) {
                f = bb ^ cc ^ dd;
                g = (3 * i + 5) % 16;
            } else {
                f = cc ^ (bb | ~dd);
                g = (7 * i) % 16;
            }
            const uint32_t next = dd;
            dd = cc;
            cc = bb;
            bb = bb + Rotate(aa + f + k[i] + w[g], r[i]);
            aa = next;
        }
        a += aa;
        b += bb;
        c += cc;
        d += dd;
    }

    void Update(const unsigned char* data, size_t size) {
        length += size;
        while (size > 0) {
            const size_t take = std::min(size, sizeof(buffer) - used);
            std::memcpy(buffer + used, data, take);
            used += take;
            data += take;
            size -= take;
            if (used == sizeof(buffer)) {
                Block(buffer);
                used = 0;
            }
        }
    }

    std::string HexDigest() {
        const uint64_t bits = length * 8;
        const unsigned char pad = 0x80;
        Update(&pad, 1);
        const unsigned char zero = 0;
        while (used != 56) {
            Update(&zero, 1);
        }
        unsigned char tail[8];
        for (int i = 0; i < 8; ++i) {
            tail[i] = static_cast<unsigned char>(bits >> (8 * i));
        }
        Update(tail, 8);
        static const char* kHex = "0123456789abcdef";
        std::string out;
        for (uint32_t v : {a, b, c, d}) {
            for (int i = 0; i < 4; ++i) {
                const unsigned byte = (v >> (8 * i)) & 0xFF;
                out.push_back(kHex[byte >> 4]);
                out.push_back(kHex[byte & 15]);
            }
        }
        return out;
    }
};

#endif

/** Parameters of an auth challenge: key=value or key="quoted", comma separated. */
std::string ChallengeParam(std::string_view header, std::string_view key) {
    size_t i = 0;
    while (i < header.size()) {
        while (i < header.size() && (IsSpace(header[i]) || header[i] == ',')) {
            ++i;
        }
        const size_t name_start = i;
        while (i < header.size() && header[i] != '=' && header[i] != ',' && !IsSpace(header[i])) {
            ++i;
        }
        std::string_view name = header.substr(name_start, i - name_start);
        while (i < header.size() && IsSpace(header[i])) {
            ++i;
        }
        if (i >= header.size() || header[i] != '=') {
            continue;  // scheme token such as "Digest"
        }
        ++i;
        while (i < header.size() && IsSpace(header[i])) {
            ++i;
        }
        std::string value;
        if (i < header.size() && header[i] == '"') {
            ++i;
            while (i < header.size() && header[i] != '"') {
                if (header[i] == '\\' && i + 1 < header.size()) {
                    ++i;
                }
                value.push_back(header[i++]);
            }
            ++i;
        } else {
            while (i < header.size() && header[i] != ',') {
                value.push_back(header[i++]);
            }
            value = std::string(Trim(value));
        }
        if (IEquals(name, key)) {
            return value;
        }
    }
    return {};
}

}  // namespace

/* ---------- public API ---------- */

std::string Md5Hex(std::string_view data) {
#ifdef ESP_PLATFORM
    return KosyncMd5Hex(std::string(data));
#else
    Md5 md5;
    md5.Update(reinterpret_cast<const unsigned char*>(data.data()), data.size());
    return md5.HexDigest();
#endif
}

std::string DigestAuthorization(const std::string& challenge, const std::string& username,
                                const std::string& password, const std::string& method, const std::string& url,
                                const std::string& cnonce) {
    const std::string_view header = Trim(challenge);
    // Servers may offer several schemes; answer the Digest one.
    const size_t at = Lower(header).find("digest ");
    if (at == std::string::npos) {
        return {};
    }
    const std::string_view params = header.substr(at + 7);
    const std::string realm = ChallengeParam(params, "realm");
    const std::string nonce = ChallengeParam(params, "nonce");
    const std::string opaque = ChallengeParam(params, "opaque");
    const std::string algorithm = ChallengeParam(params, "algorithm");
    const std::string qop_options = ChallengeParam(params, "qop");
    if (nonce.empty() || (!algorithm.empty() && !IEquals(algorithm, "MD5") && !IEquals(algorithm, "MD5-sess"))) {
        return {};
    }
    bool qop_auth = false;
    if (!qop_options.empty()) {
        // "auth,auth-int": only "auth" is supported.
        size_t start = 0;
        while (start <= qop_options.size()) {
            const size_t comma = qop_options.find(',', start);
            const std::string_view token =
                Trim(std::string_view(qop_options).substr(start, (comma == std::string::npos ? qop_options.size() : comma) - start));
            if (IEquals(token, "auth")) {
                qop_auth = true;
            }
            if (comma == std::string::npos) {
                break;
            }
            start = comma + 1;
        }
        if (!qop_auth) {
            return {};
        }
    }
    const UrlParts u = SplitUrl(url);
    std::string uri = u.path.empty() ? "/" : u.path;
    if (u.has_query) {
        uri += "?" + u.query;
    }
    std::string ha1 = Md5Hex(Cat({username, ":", realm, ":", password}));
    if (IEquals(algorithm, "MD5-sess")) {
        ha1 = Md5Hex(Cat({ha1, ":", nonce, ":", cnonce}));
    }
    const std::string ha2 = Md5Hex(Cat({method, ":", uri}));
    const std::string response = Md5Hex(qop_auth ? Cat({ha1, ":", nonce, ":00000001:", cnonce, ":auth:", ha2})
                                                  : Cat({ha1, ":", nonce, ":", ha2}));
    return Cat({"Digest username=\"", username, "\", realm=\"", realm, "\", nonce=\"", nonce, "\", uri=\"", uri,
                "\", response=\"", response, "\"", algorithm.empty() ? "" : ", algorithm=", algorithm,
                qop_auth ? ", qop=auth, nc=00000001, cnonce=\"" : "", qop_auth ? cnonce : "", qop_auth ? "\"" : "",
                opaque.empty() ? "" : ", opaque=\"", opaque, opaque.empty() ? "" : "\""});
}

std::string DecodeEntities(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '&') {
            out.push_back(text[i]);
            continue;
        }
        const size_t semi = text.find(';', i + 1);
        if (semi == std::string_view::npos || semi - i > 12) {
            out.push_back('&');
            continue;
        }
        const std::string_view ref = text.substr(i + 1, semi - i - 1);
        if (!ref.empty() && ref[0] == '#') {
            uint32_t cp = 0;
            bool ok = ref.size() > 1;
            if (ok && (ref[1] == 'x' || ref[1] == 'X')) {
                ok = ref.size() > 2;
                for (size_t k = 2; ok && k < ref.size(); ++k) {
                    const int h = HexValue(ref[k]);
                    ok = h >= 0 && cp <= 0x10FFFF;
                    cp = cp * 16 + static_cast<uint32_t>(h < 0 ? 0 : h);
                }
            } else {
                for (size_t k = 1; ok && k < ref.size(); ++k) {
                    ok = std::isdigit(static_cast<unsigned char>(ref[k])) && cp <= 0x10FFFF;
                    cp = cp * 10 + static_cast<uint32_t>(ref[k] - '0');
                }
            }
            if (ok) {
                AppendUtf8(out, cp);
                i = semi;
                continue;
            }
            out.push_back('&');
            continue;
        }
        struct Named {
            const char* name;
            uint32_t cp;
        };
        static constexpr Named kNamed[] = {
            {"amp", '&'},       {"lt", '<'},         {"gt", '>'},         {"quot", '"'},       {"apos", '\''},
            {"nbsp", 0xA0},     {"ndash", 0x2013},   {"mdash", 0x2014},   {"lsquo", 0x2018},   {"rsquo", 0x2019},
            {"sbquo", 0x201A},  {"ldquo", 0x201C},   {"rdquo", 0x201D},   {"bdquo", 0x201E},   {"hellip", 0x2026},
            {"laquo", 0xAB},    {"raquo", 0xBB},     {"copy", 0xA9},      {"reg", 0xAE},       {"trade", 0x2122},
            {"bull", 0x2022},   {"middot", 0xB7},    {"deg", 0xB0},       {"eacute", 0xE9},    {"egrave", 0xE8},
            {"ecirc", 0xEA},    {"aacute", 0xE1},    {"agrave", 0xE0},    {"acirc", 0xE2},     {"ccedil", 0xE7},
            {"iacute", 0xED},   {"oacute", 0xF3},    {"ocirc", 0xF4},     {"uacute", 0xFA},    {"ntilde", 0xF1},
            {"auml", 0xE4},     {"ouml", 0xF6},      {"uuml", 0xFC},      {"Auml", 0xC4},      {"Ouml", 0xD6},
            {"Uuml", 0xDC},     {"szlig", 0xDF},     {"Eacute", 0xC9},    {"aring", 0xE5},     {"oslash", 0xF8},
        };
        bool found = false;
        for (const auto& n : kNamed) {
            if (ref == n.name) {
                AppendUtf8(out, n.cp);
                found = true;
                break;
            }
        }
        if (found) {
            i = semi;
        } else {
            out.push_back('&');
        }
    }
    return out;
}

Format FormatForType(std::string_view type) {
    const std::string_view mime = Trim(type.substr(0, type.find(';')));
    if (IContains(mime, "epub")) {
        return Format::Epub;
    }
    if (IEquals(mime, "text/plain")) {
        return Format::Text;
    }
    return Format::None;
}

const char* ExtensionFor(Format format) {
    switch (format) {
        case Format::Epub:
            return ".epub";
        case Format::Text:
            return ".txt";
        default:
            return "";
    }
}

std::string ResolveUrl(const std::string& base_url, const std::string& href_in) {
    const std::string href(Trim(href_in));
    const UrlParts r = SplitUrl(href);
    if (!r.scheme.empty()) {
        UrlParts out = r;
        out.path = RemoveDotSegments(r.path);
        return EncodeUrl(Join(out));
    }
    const UrlParts b = SplitUrl(base_url);
    UrlParts t;
    t.scheme = b.scheme;
    if (r.has_authority) {
        t.has_authority = true;
        t.authority = r.authority;
        t.path = RemoveDotSegments(r.path);
        t.has_query = r.has_query;
        t.query = r.query;
    } else {
        t.has_authority = b.has_authority;
        t.authority = b.authority;
        if (r.path.empty()) {
            t.path = b.path;
            t.has_query = r.has_query ? true : b.has_query;
            t.query = r.has_query ? r.query : b.query;
        } else {
            if (r.path[0] == '/') {
                t.path = RemoveDotSegments(r.path);
            } else {
                std::string merged;
                if (b.has_authority && b.path.empty()) {
                    merged = "/" + r.path;
                } else {
                    const size_t slash = b.path.rfind('/');
                    merged = (slash == std::string::npos ? std::string() : b.path.substr(0, slash + 1)) + r.path;
                }
                t.path = RemoveDotSegments(merged);
            }
            t.has_query = r.has_query;
            t.query = r.query;
        }
    }
    if (t.has_authority && t.path.empty()) {
        t.path = "/";
    }
    return EncodeUrl(Join(t));
}

std::string EncodeUrl(const std::string& url) {
    static const char* kHex = "0123456789ABCDEF";
    std::string out;
    out.reserve(url.size());
    for (size_t i = 0; i < url.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(url[i]);
        if (c == '%' && i + 2 < url.size() && HexValue(url[i + 1]) >= 0 && HexValue(url[i + 2]) >= 0) {
            out.push_back('%');
            continue;
        }
        if (c <= 0x20 || c >= 0x7F || c == '"' || c == '<' || c == '>' || c == '\\' || c == '^' || c == '`' ||
            c == '{' || c == '|' || c == '}' || c == '%') {
            out.push_back('%');
            out.push_back(kHex[c >> 4]);
            out.push_back(kHex[c & 15]);
        } else {
            out.push_back(static_cast<char>(c));
        }
    }
    return out;
}

std::string BuildSearchUrl(const std::string& search_template, const std::string& terms) {
    // Fill {searchTerms}; other OpenSearch parameters: optional ones ({x?}) are dropped,
    // required ones get the usual first-page defaults.
    std::string out;
    const std::string encoded = PercentEncodeComponent(std::string(Trim(terms)));
    for (size_t i = 0; i < search_template.size(); ++i) {
        if (search_template[i] != '{') {
            out.push_back(search_template[i]);
            continue;
        }
        const size_t end = search_template.find('}', i);
        if (end == std::string::npos) {
            out.append(search_template, i, std::string::npos);
            break;
        }
        std::string name = search_template.substr(i + 1, end - i - 1);
        const bool optional = !name.empty() && name.back() == '?';
        if (optional) {
            name.pop_back();
        }
        const size_t colon = name.find(':');
        if (colon != std::string::npos) {
            name = name.substr(colon + 1);
        }
        if (name == "searchTerms") {
            out += encoded;
        } else if (!optional) {
            if (name == "startPage" || name == "startIndex") {
                out += name == "startPage" ? "1" : "0";
            } else if (name == "count") {
                out += "20";
            } else if (name == "language" || name == "inputEncoding" || name == "outputEncoding") {
                out += name == "language" ? "*" : "UTF-8";
            }
        }
        i = end;
    }
    return out;
}

std::string UrlOrigin(const std::string& url) {
    const UrlParts u = SplitUrl(url);
    if (u.scheme.empty() || !u.has_authority) {
        return {};
    }
    std::string authority = Lower(u.authority);
    const size_t at = authority.rfind('@');
    if (at != std::string::npos) {
        authority = authority.substr(at + 1);
    }
    // Default ports compare equal to an omitted port.
    if ((u.scheme == "http" && IEndsWith(authority, ":80")) || (u.scheme == "https" && IEndsWith(authority, ":443"))) {
        authority.resize(authority.rfind(':'));
    }
    return u.scheme + "://" + authority;
}

std::string Base64(std::string_view data) {
    static const char* kTable = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((data.size() + 2) / 3 * 4);
    size_t i = 0;
    for (; i + 2 < data.size(); i += 3) {
        const uint32_t v = (static_cast<unsigned char>(data[i]) << 16) | (static_cast<unsigned char>(data[i + 1]) << 8) |
                           static_cast<unsigned char>(data[i + 2]);
        out.push_back(kTable[(v >> 18) & 63]);
        out.push_back(kTable[(v >> 12) & 63]);
        out.push_back(kTable[(v >> 6) & 63]);
        out.push_back(kTable[v & 63]);
    }
    if (i < data.size()) {
        uint32_t v = static_cast<unsigned char>(data[i]) << 16;
        if (i + 1 < data.size()) {
            v |= static_cast<unsigned char>(data[i + 1]) << 8;
        }
        out.push_back(kTable[(v >> 18) & 63]);
        out.push_back(kTable[(v >> 12) & 63]);
        out.push_back(i + 1 < data.size() ? kTable[(v >> 6) & 63] : '=');
        out.push_back('=');
    }
    return out;
}

bool ParseFeed(std::string_view xml, const std::string& base_url, Feed& out, std::string* error) {
    out = Feed{};
    const std::string_view head = Trim(xml.substr(0, 512));
    if (!head.empty() && (head.front() == '{' || head.front() == '[')) {
        if (error) {
            *error = "This server speaks OPDS 2.0 (JSON). Use its OPDS 1.x address (often ending in /opds or /v1.2).";
        }
        return false;
    }
    Reader reader(xml);
    Token root;
    do {
        root = reader.Next();
    } while (root.kind == Token::Text);
    if (root.kind != Token::Start || root.name != "feed") {
        if (error) {
            if (root.kind == Token::Start && (IEquals(root.name, "html") || IEquals(root.name, "body"))) {
                *error = "The server sent a web page, not a catalog. Check the address (often ending in /opds).";
            } else {
                *error = "This address is not an OPDS catalog.";
            }
        }
        return false;
    }
    if (root.self_closing) {
        return true;
    }
    int depth = 1;
    while (depth > 0) {
        Token t = reader.Next();
        if (t.kind == Token::Eof) {
            break;
        }
        if (t.kind == Token::End) {
            --depth;
            continue;
        }
        if (t.kind != Token::Start) {
            continue;
        }
        if (depth != 1) {
            if (!t.self_closing) {
                ++depth;
            }
            continue;
        }
        if (t.name == "entry") {
            if (out.entries.size() >= kMaxEntries) {
                SkipElement(reader, t);
                continue;
            }
            Entry e;
            if (!t.self_closing) {
                ParseEntry(reader, base_url, e);
            }
            if (!e.nav_href.empty() || !e.acq_href.empty() || !e.formats.empty() || e.unsupported_only) {
                out.entries.push_back(std::move(e));
            }
        } else if (t.name == "title") {
            out.title = Shorten(Collapse(ElementText(reader, t)), kMaxTitleBytes);
        } else if (t.name == "link") {
            const LinkInfo link = ReadLink(t);
            SkipElement(reader, t);
            if (link.href.empty()) {
                continue;
            }
            if (IEquals(link.rel, "next") && out.next.empty()) {
                out.next = ResolveUrl(base_url, link.href);
            } else if ((IEquals(link.rel, "previous") || IEquals(link.rel, "prev")) && out.previous.empty()) {
                out.previous = ResolveUrl(base_url, link.href);
            } else if (IEquals(link.rel, "start") && out.start.empty()) {
                out.start = ResolveUrl(base_url, link.href);
            } else if (IEquals(link.rel, "search")) {
                if (IContains(link.type, "opensearchdescription")) {
                    if (out.search_description.empty()) {
                        out.search_description = ResolveUrl(base_url, link.href);
                    }
                } else if (link.href.find("{searchTerms}") != std::string::npos &&
                           (out.search_template.empty() || IsAtomType(link.type))) {
                    // Keep the braces: resolve only the part around them.
                    const size_t brace = link.href.find('{');
                    std::string resolved = ResolveUrl(base_url, link.href.substr(0, brace));
                    if (!link.href.substr(0, brace).empty() && link.href[brace - 1] == '/' &&
                        (resolved.empty() || resolved.back() != '/')) {
                        resolved += "/";
                    }
                    out.search_template = resolved + link.href.substr(brace);
                }
            }
        } else {
            SkipElement(reader, t);
        }
    }
    return true;
}

std::string ParseOpenSearch(std::string_view xml, const std::string& base_url) {
    Reader reader(xml);
    std::string atom, fallback;
    for (Token t = reader.Next(); t.kind != Token::Eof; t = reader.Next()) {
        if (t.kind != Token::Start || t.name != "Url") {
            continue;
        }
        const std::string type = Attr(t.attrs, "type");
        const std::string tmpl = std::string(Trim(Attr(t.attrs, "template")));
        if (tmpl.find("{searchTerms}") == std::string::npos) {
            continue;
        }
        if (IsAtomType(type) && atom.empty()) {
            atom = tmpl;
        } else if (fallback.empty() && !IContains(type, "text/html")) {
            fallback = tmpl;
        }
    }
    const std::string chosen = atom.empty() ? fallback : atom;
    if (chosen.empty()) {
        return {};
    }
    const size_t brace = chosen.find('{');
    std::string resolved = ResolveUrl(base_url, chosen.substr(0, brace));
    if (brace > 0 && chosen[brace - 1] == '/' && (resolved.empty() || resolved.back() != '/')) {
        resolved += "/";
    }
    return resolved + chosen.substr(brace);
}

std::string SanitizeFileName(std::string name, size_t max_bytes) {
    std::string out;
    out.reserve(name.size());
    for (unsigned char c : name) {
        if (c < 0x20 || c == 0x7F || std::strchr("/\\:*?\"<>|", c) != nullptr) {
            out.push_back('_');
        } else {
            out.push_back(static_cast<char>(c));
        }
    }
    out = Collapse(out);
    // Trailing dots and spaces are not allowed on FAT; leading dots hide files.
    while (!out.empty() && (out.back() == '.' || out.back() == ' ')) {
        out.pop_back();
    }
    size_t lead = 0;
    while (lead < out.size() && (out[lead] == '.' || out[lead] == ' ')) {
        ++lead;
    }
    out.erase(0, lead);
    if (out.size() > max_bytes) {
        size_t cut = max_bytes;
        while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80) {
            --cut;
        }
        out.resize(cut);
        while (!out.empty() && (out.back() == '.' || out.back() == ' ')) {
            out.pop_back();
        }
    }
    return out;
}

std::string DownloadFileName(const std::string& content_disposition, const std::string& final_url,
                             const std::string& title, const std::string& author, Format format) {
    const std::string ext = ExtensionFor(format);
    std::string name;
    // 1. RFC 5987 filename*=charset'lang'percent-encoded
    std::string star = DispositionParam(content_disposition, "filename*");
    if (!star.empty()) {
        const size_t first = star.find('\'');
        const size_t second = first == std::string::npos ? std::string::npos : star.find('\'', first + 1);
        name = PercentDecode(second == std::string::npos ? star : star.substr(second + 1));
    }
    // 2. filename="…"
    if (Trim(name).empty()) {
        name = DispositionParam(content_disposition, "filename");
    }
    name = BaseName(name);
    // 3. Last URL segment, only when it already looks like the file.
    if (Trim(name).empty() || !HasExtension(name, format)) {
        if (Trim(name).empty()) {
            const UrlParts u = SplitUrl(final_url);
            const std::string segment = PercentDecode(BaseName(u.path));
            if (HasExtension(segment, format)) {
                name = segment;
            }
        }
    }
    // 4. Title - Author
    if (Trim(name).empty()) {
        name = Collapse(title);
        if (!Collapse(author).empty()) {
            name += " - " + Collapse(author);
        }
    }
    std::string stem = name;
    if (HasExtension(stem, format)) {
        stem.resize(stem.size() - ext.size());
    }
    stem = SanitizeFileName(stem, 150);
    if (stem.empty()) {
        stem = "Book";
    }
    return stem + ext;
}

}  // namespace ml_opds
