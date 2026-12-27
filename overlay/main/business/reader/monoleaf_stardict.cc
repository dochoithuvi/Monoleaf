#include "monoleaf_stardict.h"

#include <algorithm>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <memory>
#include <strings.h>
#include <sys/stat.h>
#include "vertical_text.h"

namespace {

constexpr size_t kBlockBytes = 4096;      // one read of the index
constexpr size_t kMaxWordBytes = 255;     // the limit of the format
constexpr size_t kMaxProbes = 256;
constexpr size_t kMaxSameWord = 8;        // entries with the same word
constexpr size_t kMaxRawBytes = 16 * 1024;  // of one entry on the card: HTML is longer than its text
constexpr size_t kMaxFiles = 64;          // looked at in one folder

using File = std::unique_ptr<FILE, decltype(&std::fclose)>;

File OpenFile(const std::string& path) {
    File file(std::fopen(path.c_str(), "rb"), &std::fclose);
    if (file) {
        std::setvbuf(file.get(), nullptr, _IONBF, 0);  // whole blocks are read into a buffer of our own
    }
    return file;
}

uint32_t BigEndian(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) << 24 | static_cast<uint32_t>(p[1]) << 16 | static_cast<uint32_t>(p[2]) << 8 | p[3];
}

// Size of a regular file that a 32-bit offset can reach, or 0.
uint32_t FileSize(const std::string& path) {
    struct stat info{};
    return stat(path.c_str(), &info) == 0 && S_ISREG(info.st_mode) && info.st_size > 0 && info.st_size < INT32_MAX
               ? static_cast<uint32_t>(info.st_size) : 0;
}

bool ReadInfo(const std::string& base, StarDictFiles& out) {
    const File file = OpenFile(base + ".ifo");
    if (!file) {
        return false;
    }
    std::string text(4096, '\0');
    text.resize(std::fread(text.data(), 1, text.size(), file.get()));
    if (text.compare(0, 3, "\xEF\xBB\xBF") == 0) {
        text.erase(0, 3);
    }
    if (text.compare(0, 24, "StarDict's dict ifo file") != 0) {
        return false;
    }
    std::string offset_bits;
    for (size_t at = 0; at < text.size();) {
        size_t end = text.find('\n', at);
        end = end == std::string::npos ? text.size() : end;
        std::string line = text.substr(at, end - at);
        at = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
            line.pop_back();
        }
        const size_t equals = line.find('=');
        if (equals == std::string::npos) {
            continue;
        }
        const std::string key = line.substr(0, equals), value = line.substr(equals + 1);
        if (key == "bookname") {
            out.name = value;
        } else if (key == "sametypesequence") {
            out.types = value;
        } else if (key == "idxoffsetbits") {
            offset_bits = value;
        }
    }
    if (offset_bits == "64") {
        return false;  // only for dictionaries of over 4 GB
    }
    out.base = base;
    out.index_size = FileSize(base + ".idx");
    out.text_size = FileSize(base + ".dict");
    return out.index_size > 0 && out.text_size > 0;
}

void AsciiLower(std::string& text) {
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
}

// Lower case also for the Latin letters with accents that two bytes hold (É, Ž).
std::string Lower(std::string text) {
    AsciiLower(text);
    for (size_t i = 0; i + 1 < text.size(); ++i) {
        const auto a = static_cast<uint8_t>(text[i]), b = static_cast<uint8_t>(text[i + 1]);
        if (a == 0xC3 && b >= 0x80 && b <= 0x9E && b != 0x97) {
            text[i + 1] = static_cast<char>(b + 0x20);
        } else if (a == 0xC5 && (b == 0x92 || b == 0xA0)) {  // Œ, Š
            text[i + 1] = static_cast<char>(b + 1);
        } else if (a == 0xC5 && b == 0xBD) {  // Ž
            text[i + 1] = static_cast<char>(b + 1);
        }
    }
    return text;
}

bool Vowel(char c) {
    return std::strchr("aeiou", c) != nullptr;
}

void AppendCodePoint(std::string& out, uint32_t cp) {
    if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp < 0xE000)) {
        return;
    }
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | cp >> 6);
        out += static_cast<char>(0x80 | (cp & 63));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | cp >> 12);
        out += static_cast<char>(0x80 | (cp >> 6 & 63));
        out += static_cast<char>(0x80 | (cp & 63));
    } else {
        out += static_cast<char>(0xF0 | cp >> 18);
        out += static_cast<char>(0x80 | (cp >> 12 & 63));
        out += static_cast<char>(0x80 | (cp >> 6 & 63));
        out += static_cast<char>(0x80 | (cp & 63));
    }
}

// Length of a well-formed UTF-8 character at `at`, or 0.
size_t CharacterAt(const std::string& text, size_t at) {
    const auto b = static_cast<uint8_t>(text[at]);
    const size_t n = b < 0x80 ? 1 : b >= 0xC2 && b < 0xE0 ? 2 : b >= 0xE0 && b < 0xF0 ? 3 : b >= 0xF0 && b < 0xF5 ? 4 : 0;
    if (n == 0 || at + n > text.size()) {
        return 0;
    }
    for (size_t i = 1; i < n; ++i) {
        if ((static_cast<uint8_t>(text[at + i]) & 0xC0) != 0x80) {
            return 0;
        }
    }
    return n;
}

struct Named {
    const char* name;
    const char* text;
};
constexpr Named kEntities[] = {{"amp", "&"}, {"lt", "<"}, {"gt", ">"}, {"quot", "\""}, {"apos", "'"}, {"nbsp", " "},
                               {"ndash", "\u2013"}, {"mdash", "\u2014"}, {"hellip", "\u2026"}, {"bull", "\u2022"},
                               {"lsquo", "\u2018"}, {"rsquo", "\u2019"}, {"ldquo", "\u201C"}, {"rdquo", "\u201D"}};

// The character that `&…;` at `at` stands for; returns the bytes it takes, or 0.
size_t Entity(const std::string& html, size_t at, std::string& out) {
    const size_t end = html.find(';', at + 1);
    if (end == std::string::npos || end - at > 10 || end == at + 1) {
        return 0;
    }
    const std::string name = html.substr(at + 1, end - at - 1);
    if (name[0] == '#') {
        const bool hex = name.size() > 1 && (name[1] == 'x' || name[1] == 'X');
        char* stop = nullptr;
        const unsigned long cp = std::strtoul(name.c_str() + (hex ? 2 : 1), &stop, hex ? 16 : 10);
        if (!stop || *stop != '\0' || cp == 0) {
            return 0;
        }
        AppendCodePoint(out, cp == 0xA0 ? ' ' : static_cast<uint32_t>(cp));
        return end - at + 1;
    }
    for (const auto& known : kEntities) {
        if (name == known.name) {
            out += known.text;
            return end - at + 1;
        }
    }
    return 0;
}

std::string PlainFromHtml(const std::string& html) {
    std::string out;
    out.reserve(html.size());
    const auto new_line = [&out] {
        while (!out.empty() && out.back() == ' ') {
            out.pop_back();
        }
        if (!out.empty() && out.back() != '\n') {
            out += '\n';
        }
    };
    for (size_t i = 0; i < html.size();) {
        const char c = html[i];
        if (c == '<') {
            const size_t end = html.find('>', i);
            if (end == std::string::npos) {
                break;  // the entry was cut here
            }
            size_t from = i + 1;
            const bool closing = from < end && html[from] == '/';
            from += closing;
            size_t to = from;
            while (to < end && (((html[to] | 0x20) >= 'a' && (html[to] | 0x20) <= 'z') || (html[to] >= '0' && html[to] <= '9'))) {
                ++to;
            }
            std::string tag = html.substr(from, to - from);
            AsciiLower(tag);
            i = end + 1;
            if (tag == "style" || tag == "script") {
                const size_t over = closing ? i : html.find("</", i);
                i = over == std::string::npos ? html.size() : over;
            } else if (tag == "br" || tag == "p" || tag == "div" || tag == "li" || tag == "tr" || tag == "ul" || tag == "ol" ||
                       tag == "dt" || tag == "dd" || tag == "hr" || tag == "table" || tag == "blockquote" || tag == "def" ||
                       (tag.size() == 2 && tag[0] == 'h' && tag[1] >= '1' && tag[1] <= '6')) {
                new_line();
                if (tag == "li" && !closing) {
                    out += "\u2022 ";
                }
            } else if (tag == "td" && !out.empty() && out.back() != ' ' && out.back() != '\n') {
                out += ' ';
            }
            continue;
        }
        if (c == '&') {
            if (const size_t n = Entity(html, i, out)) {
                i += n;
                continue;
            }
        }
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            if (!out.empty() && out.back() != ' ' && out.back() != '\n') {
                out += ' ';
            }
        } else {
            out += c;
        }
        ++i;
    }
    return out;
}

bool LooksLikeHtml(const std::string& text) {
    return text.find("</") != std::string::npos || text.find("<br") != std::string::npos ||
           text.find("<BR") != std::string::npos;
}

// Well-formed text without control characters, trailing spaces or more than one empty line in a row.
std::string Tidy(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size();) {
        const size_t n = CharacterAt(text, i);
        if (n == 0) {
            ++i;
            continue;
        }
        const char c = text[i];
        if (n > 1) {
            out.append(text, i, n);
        } else if (c == '\n') {
            while (!out.empty() && out.back() == ' ') {
                out.pop_back();
            }
            if (!out.empty() && !(out.size() > 1 && out.back() == '\n' && out[out.size() - 2] == '\n')) {
                out += '\n';
            }
        } else if (c == '\t') {
            out += ' ';
        } else if (static_cast<uint8_t>(c) >= 32 && c != 127) {
            out += c;
        }
        i += n;
    }
    while (!out.empty() && (out.back() == '\n' || out.back() == ' ')) {
        out.pop_back();
    }
    return out;
}

void AddParagraph(std::string& out, const std::string& more, const char* between) {
    if (!more.empty()) {
        out += out.empty() ? "" : between;
        out += more;
    }
}

// The files of a folder whose name ends in .ifo, and the folders in it, by name.
void ListFolder(const std::string& folder, std::vector<std::string>& sets, std::vector<std::string>* folders) {
    const std::unique_ptr<DIR, decltype(&closedir)> dir(opendir(folder.c_str()), &closedir);
    if (!dir) {
        return;
    }
    while (const auto* entry = readdir(dir.get())) {
        const std::string name = entry->d_name;
        if (name.empty() || name[0] == '.') {
            continue;
        }
        if (entry->d_type == DT_DIR) {
            if (folders && folders->size() < kMaxFiles) {
                folders->push_back(folder + "/" + name);
            }
        } else if (name.size() > 4 && strcasecmp(name.c_str() + name.size() - 4, ".ifo") == 0 && sets.size() < kMaxFiles) {
            sets.push_back(folder + "/" + name.substr(0, name.size() - 4));
        }
    }
    std::sort(sets.begin(), sets.end());
    if (folders) {
        std::sort(folders->begin(), folders->end());
    }
}

}  // namespace

namespace stardict {

int Compare(const std::string& a, const std::string& b) {
    const size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; ++i) {
        auto x = static_cast<uint8_t>(a[i]), y = static_cast<uint8_t>(b[i]);
        x = x >= 'A' && x <= 'Z' ? x + 32 : x;
        y = y >= 'A' && y <= 'Z' ? y + 32 : y;
        if (x != y) {
            return x < y ? -1 : 1;
        }
    }
    return a.size() == b.size() ? 0 : a.size() < b.size() ? -1 : 1;
}

std::string Plain(const std::string& word) {
    static constexpr const char* kLigatures[] = {"ff", "fi", "fl", "ffi", "ffl", "st", "st"};
    std::string out;
    for (size_t i = 0; i < word.size();) {
        uint32_t cp = 0;
        const size_t n = std::max<size_t>(1, ReaderUtf8Decode(word, i, &cp));
        if (cp == 0x2019 || cp == 0x2018) {
            out += '\'';
        } else if (cp == 0x2010 || cp == 0x2011) {
            out += '-';
        } else if (cp >= 0xFB00 && cp <= 0xFB06) {
            out += kLigatures[cp - 0xFB00];
        } else if (cp != 0xAD) {
            out.append(word, i, n);
        }
        i += n;
    }
    return out;
}

std::vector<std::string> BaseForms(const std::string& word) {
    std::vector<std::string> out;
    std::string base = Lower(word);
    const auto add = [&out, &word](const std::string& form) {
        if (form.size() >= 2 && form != word && std::find(out.begin(), out.end(), form) == out.end()) {
            out.push_back(form);
        }
    };
    const auto ends = [&base](const char* end) {
        const size_t n = std::strlen(end);
        return base.size() >= n + 2 && base.compare(base.size() - n, n, end) == 0;
    };
    const auto without = [&base](size_t n) { return base.substr(0, base.size() - n); };
    add(base);
    if (ends("'s")) {
        base = without(2);
        add(base);
    } else if (ends("s'")) {
        base = without(1);
        add(base);
    }
    // stopped: stop, not stopp. hoped: hope before hop. passed: pass, not pas.
    const auto stem = [&](size_t n) {
        const std::string s = without(n);
        const size_t k = s.size();
        const bool cluster = k >= 2 && !Vowel(s[k - 1]) && !Vowel(s[k - 2]);
        if (!cluster) {
            add(s + "e");
        }
        add(s);
        if (k >= 3 && s[k - 1] == s[k - 2] && !Vowel(s[k - 1])) {
            add(s.substr(0, k - 1));
        }
        if (cluster) {
            add(s + "e");
        }
    };
    if (ends("ies")) {
        add(without(3) + "y");
        add(without(1));  // ties
    } else if (ends("es")) {
        add(without(1));
        add(without(2));
    } else if (ends("s") && !ends("ss")) {
        add(without(1));
    } else if (ends("ied") || ends("ier")) {
        add(without(3) + "y");
        add(without(1));
    } else if (ends("iest")) {
        add(without(4) + "y");
    } else if (ends("ed") || ends("er")) {
        stem(2);
    } else if (ends("ing") || ends("est")) {
        stem(3);
    }
    return out;
}

std::string Text(const std::string& types, const std::string& data) {
    std::string out;
    size_t at = 0;
    for (size_t field = 0; at < data.size() && (types.empty() || field < types.size()); ++field) {
        const char type = types.empty() ? data[at++] : types[field];
        const bool last = !types.empty() && field + 1 == types.size();
        const bool sized = type >= 'A' && type <= 'Z';  // pictures and sounds
        size_t size = data.size() - at;
        if (!last && sized) {
            if (size < 4) {
                break;
            }
            const uint32_t told = BigEndian(reinterpret_cast<const uint8_t*>(data.data()) + at);
            at += 4;
            size = std::min<size_t>(told, data.size() - at);
        } else if (!last) {
            const size_t end = data.find('\0', at);
            size = (end == std::string::npos ? data.size() : end) - at;
        }
        std::string part = data.substr(at, size);
        at += size + (last || sized ? 0 : 1);
        if (type == 't') {
            part = Tidy(part);
            if (!part.empty() && part[0] != '/' && part[0] != '[') {
                part = "/" + part + "/";
            }
            AddParagraph(out, part, "\n");
        } else if (type == 'm' || type == 'l' || type == 'g' || type == 'h' || type == 'x') {
            const bool html = type == 'g' || type == 'h' || type == 'x' || LooksLikeHtml(part);
            AddParagraph(out, Tidy(html ? PlainFromHtml(part) : part), "\n");
        }
    }
    return out;
}

std::string Shown(const std::string& text, const std::function<bool(uint32_t)>& has_letter) {
    std::string out;
    const auto letter = [&text](size_t at, uint32_t& cp) { return std::max<size_t>(1, ReaderUtf8Decode(text, at, &cp)); };
    for (size_t i = 0; i < text.size();) {
        uint32_t cp = 0;
        const size_t n = letter(i, cp);
        if (cp == '/' || cp == '[') {
            const char close = cp == '/' ? '/' : ']';
            const size_t end = text.find(close, i + 1);
            if (end != std::string::npos && end - i <= 80 && text.find('\n', i) > end) {
                bool whole = true;
                for (size_t k = i + 1; k < end && whole;) {
                    uint32_t inner = 0;
                    k += letter(k, inner);
                    whole = has_letter(inner);
                }
                if (!whole) {
                    i = end + 1;
                    if (i < text.size() && text[i] == ' ' && (out.empty() || out.back() == ' ' || out.back() == '\n')) {
                        ++i;
                    }
                    continue;
                }
            }
        }
        if (cp == '\n' || has_letter(cp)) {
            out.append(text, i, n);
        }
        i += n;
    }
    return Tidy(out);
}

}  // namespace stardict

std::vector<StarDictFiles> StarDict::List(const std::string& folder, int* refused, size_t most) {
    std::vector<std::string> sets, folders;
    ListFolder(folder, sets, &folders);
    int bad = 0;
    std::vector<StarDictFiles> found;
    for (size_t next = 0; found.size() < most; ++next) {
        for (const auto& base : sets) {
            StarDictFiles files;
            if (!ReadInfo(base, files)) {
                ++bad;
                continue;
            }
            found.push_back(std::move(files));
            if (found.size() >= most) {
                break;
            }
        }
        if (next >= folders.size()) {
            break;
        }
        sets.clear();
        if (found.size() < most) {
            ListFolder(folders[next], sets, nullptr);
        }
    }
    if (refused) {
        *refused = bad;
    }
    return found;
}

StarDictFiles StarDict::Find(const std::string& folder, int* refused, const std::string& chosen) {
    if (refused) {
        *refused = 0;
    }
    StarDictFiles files;
    if (!chosen.empty() && ReadInfo(folder + "/" + chosen, files)) {
        return files;
    }
    auto first = List(folder, refused, 1);
    return first.empty() ? StarDictFiles{} : std::move(first.front());
}

void StarDict::Use(StarDictFiles files) {
    files_ = std::move(files);
    probes_.clear();
    block_begin_ = UINT32_MAX;
}

size_t StarDict::Block(FILE* index, uint32_t offset) {
    if (offset >= files_.index_size) {
        return 0;
    }
    if (block_begin_ != offset) {
        block_.resize(kBlockBytes);
        const size_t want = std::min<size_t>(kBlockBytes, files_.index_size - offset);
        ++index_reads_;
        block_begin_ = UINT32_MAX;
        if (std::fseek(index, static_cast<long>(offset), SEEK_SET) != 0 ||
            std::fread(block_.data(), 1, want, index) != want) {
            return 0;
        }
        block_begin_ = offset;
    }
    return std::min<size_t>(kBlockBytes, files_.index_size - offset);
}

// An entry is the word, a zero, and the place and size of its text. Returns its length, 0 when the block ends in it and
// -1 when no entry can look like this.
int StarDict::Parse(size_t at, size_t size, Entry& entry) const {
    const uint8_t* p = block_.data() + at;
    const size_t left = size - at;
    size_t n = 0;
    while (n < left && p[n] >= 32) {
        ++n;
    }
    if (n > kMaxWordBytes || (n < left && (p[n] != 0 || n == 0))) {
        return -1;
    }
    if (n + 9 > left) {
        return 0;
    }
    entry.offset = BigEndian(p + n + 1);
    entry.size = BigEndian(p + n + 5);
    if (entry.offset > files_.text_size || entry.size > files_.text_size - entry.offset) {
        return -1;
    }
    entry.word.assign(reinterpret_cast<const char*>(p), n);
    return static_cast<int>(n + 9);
}

// The first whole entry a little after `offset`. Nothing marks where entries begin: a start is right when entry follows
// on entry from there to the end of the block. The first one may lack the start of its word, so the second one is taken.
bool StarDict::EntryNear(FILE* index, uint32_t offset, Probe& out) {
    const auto known = std::lower_bound(probes_.begin(), probes_.end(), offset,
                                        [](const Probe& probe, uint32_t at) { return probe.asked < at; });
    if (known != probes_.end() && known->asked == offset) {
        out = *known;
        return true;
    }
    const size_t size = Block(index, offset);
    Entry entry;
    for (size_t start = 0; start < std::min(size, kMaxWordBytes + 9); ++start) {
        size_t at = start, second = 0;
        int entries = 0, n = 0;
        std::string word;
        while (at < size && (n = Parse(at, size, entry)) > 0) {
            at += static_cast<size_t>(n);
            if (++entries == 1) {
                second = at;
            } else if (entries == 2) {
                word = entry.word;
            }
        }
        const bool to_file_end = n >= 0 && at == size && offset + size == files_.index_size;
        if (n >= 0 && entries >= (to_file_end ? 2 : 4)) {
            out = {offset, offset + static_cast<uint32_t>(second), std::move(word)};
            if (probes_.size() < kMaxProbes) {
                probes_.insert(probes_.begin() + (known - probes_.begin()), out);
            }
            return true;
        }
    }
    return false;
}

// All entries of a word, whatever their capitals. False when the index cannot be read.
bool StarDict::FindWord(FILE* index, const std::string& word, std::vector<Entry>& out) {
    out.clear();
    uint32_t low = 0, high = files_.index_size;
    while (high - low > kBlockBytes) {
        Probe probe;
        if (!EntryNear(index, low + (high - low) / 2, probe)) {
            return false;
        }
        if (probe.begin >= high) {
            break;
        }
        if (stardict::Compare(probe.word, word) < 0) {
            low = probe.begin;
        } else {
            high = probe.begin;
        }
    }
    // From here on entry by entry; the words with the same letters may go on after `high`.
    while (low < files_.index_size) {
        const size_t size = Block(index, low);
        size_t at = 0;
        int n = 0;
        Entry entry;
        while (at < size && (n = Parse(at, size, entry)) > 0) {
            const int order = stardict::Compare(entry.word, word);
            if (order > 0) {
                return true;
            }
            if (order == 0 && out.size() < 2 * kMaxSameWord) {
                out.push_back(entry);
            }
            at += static_cast<size_t>(n);
        }
        if (at == 0) {
            return false;  // a read failed, or this is no index
        }
        if (n < 0) {
            return false;
        }
        low += static_cast<uint32_t>(at);
    }
    return true;
}

bool StarDict::ReadText(const std::vector<Entry>& entries, std::string& out) const {
    const File file = OpenFile(files_.base + ".dict");
    if (!file) {
        return false;
    }
    out.clear();
    bool cut = false;
    for (const auto& entry : entries) {
        std::string data(std::min<size_t>(entry.size, kMaxRawBytes), '\0');
        if (std::fseek(file.get(), static_cast<long>(entry.offset), SEEK_SET) != 0 ||
            std::fread(data.data(), 1, data.size(), file.get()) != data.size()) {
            return false;
        }
        AddParagraph(out, stardict::Text(files_.types, data), "\n\n");
        cut = entry.size > kMaxRawBytes;
        if (cut || out.size() > kMaxTextBytes) {
            break;
        }
    }
    constexpr size_t kMore = 4;  // " …"
    if (out.size() > kMaxTextBytes - kMore) {
        size_t end = kMaxTextBytes - kMore;
        while (end > 0 && (static_cast<uint8_t>(out[end]) & 0xC0) == 0x80) {
            --end;
        }
        out.resize(end);
        cut = true;
    }
    if (cut) {
        out += " \u2026";
    }
    return true;
}

DictionaryResult StarDict::Lookup(const std::string& asked, DictionaryEntry& out) {
    out = {};
    index_reads_ = 0;
    const std::string word = stardict::Plain(asked);
    if (files_.base.empty() || word.empty() || word.size() > kMaxWordBytes) {
        return DictionaryResult::kNoEntry;
    }
    const File index = OpenFile(files_.base + ".idx");
    if (!index) {
        return DictionaryResult::kUnreadable;
    }
    block_begin_ = UINT32_MAX;  // the file may have changed since the last word
    std::vector<std::string> forms = stardict::BaseForms(word);
    forms.insert(forms.begin(), word);
    std::vector<Entry> entries;
    for (const auto& form : forms) {
        if (!FindWord(index.get(), form, entries)) {
            return DictionaryResult::kUnreadable;
        }
        if (entries.empty()) {
            continue;
        }
        // May and may are two entries: the one that is written like the word, then the one in small letters.
        const std::string small = Lower(form);
        const auto written = [&](const std::string& wanted) {
            return std::any_of(entries.begin(), entries.end(), [&](const Entry& entry) { return entry.word == wanted; });
        };
        const std::string chosen = written(form) ? form : written(small) ? small : entries.front().word;
        std::vector<Entry> same;
        for (auto& entry : entries) {
            if (entry.word == chosen && same.size() < kMaxSameWord) {
                same.push_back(std::move(entry));
            }
        }
        out.word = chosen;
        return ReadText(same, out.text) ? DictionaryResult::kFound : DictionaryResult::kUnreadable;
    }
    return DictionaryResult::kNoEntry;
}
