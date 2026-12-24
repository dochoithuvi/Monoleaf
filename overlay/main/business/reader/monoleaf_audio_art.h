#pragma once
/**
 * @file monoleaf_audio_art.h
 * @brief Cover picture stored inside an MP3 (ID3v2.2, 2.3 and 2.4), and which folders are parts of one audiobook.
 *        Only the C library, so tools/test_audio_catalog.py runs the same code on the host.
 */
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <string>
#include <utility>

namespace ml_audio_art {

inline constexpr uint32_t kMaxPicture = 3 * 1024 * 1024;  // larger pictures are skipped, not read
inline constexpr int kMaxFrames = 256;

struct Picture {
    std::unique_ptr<uint8_t[]> bytes;
    size_t size = 0;
    bool no_memory = false;  // there may be a picture, but it could not be read now
    size_t start = 0;  // the image begins here, after the frame's own text
    const uint8_t* data() const { return bytes.get() + start; }
    size_t length() const { return size - start; }
};

/** @brief Bounded reader of the tag. With tag-wide unsynchronisation the 0x00 after every 0xFF is left out. */
class TagReader {
public:
    TagReader(FILE* file, uint32_t left) : file_(file), left_(left) {}
    void Unsynchronise() { unsync_ = true; }
    void StopWhen(bool (*stop)()) { stop_ = stop; }
    uint32_t Left() const { return left_; }
    bool Read(uint8_t* out, uint32_t n) {
        if (!unsync_) {
            if (n > left_) return false;
            while (n) {  // in pieces: a transfer over USB must not wait for a whole picture
                const uint32_t part = std::min<uint32_t>(n, 32 * 1024);
                if ((stop_ && stop_()) || std::fread(out, 1, part, file_) != part) return false;
                left_ -= part;
                out += part;
                n -= part;
            }
            return true;
        }
        for (uint32_t i = 0; i < n; ++i) if ((stop_ && i % 32768 == 0 && stop_()) || !Byte(out[i])) return false;
        return true;
    }
    bool Skip(uint32_t n) {
        if (!unsync_) {
            if (n > left_ || std::fseek(file_, static_cast<long>(n), SEEK_CUR) != 0) return false;
            left_ -= n;
            return true;
        }
        uint8_t ignored;
        while (n--) if (!Byte(ignored)) return false;
        return true;
    }

private:
    bool Raw(uint8_t& out) {
        if (!left_) return false;
        const int c = std::fgetc(file_);
        if (c == EOF) return false;
        --left_;
        out = static_cast<uint8_t>(c);
        return true;
    }
    bool Byte(uint8_t& out) {
        if (!Raw(out)) return false;
        if (after_ff_ && out == 0 && !Raw(out)) return false;
        after_ff_ = out == 0xFF;
        return true;
    }
    FILE* file_;
    uint32_t left_;
    bool (*stop_)() = nullptr;
    bool unsync_ = false, after_ff_ = false;
};

inline uint32_t Big(const uint8_t* p, int n) {
    uint32_t v = 0;
    while (n--) v = v << 8 | *p++;
    return v;
}
inline bool SyncSafe(const uint8_t* p, uint32_t& v) {
    if ((p[0] | p[1] | p[2] | p[3]) & 0x80) return false;
    v = uint32_t(p[0]) << 21 | uint32_t(p[1]) << 14 | uint32_t(p[2]) << 7 | p[3];
    return true;
}

/** @brief Where the image starts in an APIC (or 2.2 PIC) frame, and its picture type; 0 when the frame is damaged. */
inline size_t ImageStart(const uint8_t* p, size_t n, bool v22, int& type) {
    if (n < 6) return 0;
    const bool wide = p[0] == 1 || p[0] == 2;  // UTF-16 description
    size_t at = 1;
    if (v22) at += 3;
    else {
        while (at < n && p[at]) ++at;
        ++at;
    }
    if (at >= n) return 0;
    type = p[at++];
    if (wide) {
        while (at + 1 < n && (p[at] || p[at + 1])) at += 2;
        at += 2;
    } else {
        while (at < n && p[at]) ++at;
        ++at;
    }
    return at < n ? at : 0;
}

/** @brief JPEG or PNG: a link, GIF or BMP in the frame is no cover. */
inline bool IsImage(const uint8_t* p, size_t n) {
    return (n > 3 && p[0] == 0xFF && p[1] == 0xD8 && p[2] == 0xFF) || (n > 8 && std::memcmp(p, "\x89PNG\r\n\x1a\n", 8) == 0);
}

/** @brief Reads the front cover, or else the first picture, of the open MP3. False when there is none. */
inline bool ReadPicture(FILE* file, Picture& out, bool (*stop)() = nullptr) {
    uint8_t h[10];
    uint32_t tag = 0;
    if (!file || std::fread(h, 1, 10, file) != 10 || std::memcmp(h, "ID3", 3) != 0 || h[3] < 2 || h[3] > 4 ||
        !SyncSafe(h + 6, tag)) return false;
    const bool v22 = h[3] == 2, v24 = h[3] == 4;
    TagReader reader(file, tag);
    reader.StopWhen(stop);
    if ((h[5] & 0x80) && !v24) reader.Unsynchronise();
    if (!v22 && (h[5] & 0x40)) {  // extended header
        uint32_t extra = 0;
        if (!reader.Read(h, 4)) return false;
        if (v24) {
            if (!SyncSafe(h, extra) || extra < 4) return false;
            extra -= 4;
        } else extra = Big(h, 4);
        if (extra > reader.Left() || !reader.Skip(extra)) return false;
    }
    bool found = false;
    const uint32_t head = v22 ? 6 : 10;
    for (int frame = 0; frame < kMaxFrames && reader.Left() > head; ++frame) {
        if (!reader.Read(h, head) || !h[0]) break;  // padding
        uint32_t size = 0;
        if (v22) size = Big(h + 3, 3);
        else if (!v24) size = Big(h + 4, 4);
        else if (!SyncSafe(h + 4, size)) break;
        if (size > reader.Left()) break;
        const uint8_t flags = v22 ? 0 : h[9];
        const bool packed = v24 ? (flags & 0x0C) != 0 : (flags & 0xC0) != 0;  // compressed or encrypted
        if (std::memcmp(h, v22 ? "PIC" : "APIC", v22 ? 3 : 4) != 0 || packed || size > kMaxPicture || size < 16) {
            if (!reader.Skip(size)) break;
            continue;
        }
        Picture next;
        next.bytes.reset(new (std::nothrow) uint8_t[size]);
        if (!next.bytes) {
            out.no_memory = true;
            break;
        }
        if (!reader.Read(next.bytes.get(), size)) break;
        next.size = size;
        uint8_t* p = next.bytes.get();
        size_t before = 0;  // group byte and data length in front of the frame's content
        if (v24) {
            if (flags & 0x40) before += 1;
            if (flags & 0x01) before += 4;
            if (flags & 0x02) {
                size_t to = 0;
                for (size_t from = 0; from < next.size; ++from) {
                    p[to++] = p[from];
                    if (p[from] == 0xFF && from + 1 < next.size && p[from + 1] == 0) ++from;
                }
                next.size = to;
            }
        } else if (flags & 0x20) before = 1;
        int type = 0;
        const size_t start = next.size > before ? ImageStart(p + before, next.size - before, v22, type) : 0;
        if (!start || !IsImage(p + before + start, next.size - before - start)) continue;
        next.start = before + start;
        if (!found || type == 3) out = std::move(next);
        found = true;
        if (type == 3) break;
    }
    return found;
}

/** @brief How well an image file name suits as the cover of its folder: 0 is best, -1 is not an image. */
inline int CoverRank(const std::string& name) {
    std::string low = name;
    for (char& c : low) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    const auto dot = low.rfind('.');
    if (low.empty() || low[0] == '.' || dot == std::string::npos) return -1;
    const std::string kind = low.substr(dot);
    if (kind != ".jpg" && kind != ".jpeg" && kind != ".png") return -1;
    low.resize(dot);
    const char* names[] = {"cover", "folder", "front", "album", "bìa", "bia"};
    int rank = 0;
    for (const char* known : names) {
        if (low == known) return rank;
        ++rank;
    }
    return low.find("cover") != std::string::npos || low.find("front") != std::string::npos ? rank : rank + 1;
}

/** @brief One of the words, or none when `bare`, followed by a number of up to three digits. */
template <size_t N>
bool IsNumbered(const std::string& name, const char* const (&words)[N], bool bare) {
    std::string low = name;
    for (char& c : low) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    size_t at = 0;
    for (const char* word : words) {
        const size_t n = std::strlen(word);
        if (low.compare(0, n, word) == 0) {
            at = n;
            break;
        }
    }
    if (!at && !bare) return false;
    while (at < low.size() && std::strchr(" ._-#", low[at])) ++at;
    const size_t digits = at;
    while (at < low.size() && low[at] >= '0' && low[at] <= '9') ++at;
    return at > digits && at - digits <= 3 && at == low.size();
}

/** @brief "CD 1", "Disc 02", "Part 3", "Phần 2" or just "05": a part of the book in the folder above it. */
inline bool IsPartFolder(const std::string& name) {
    static constexpr const char* kWords[] = {"cd", "disc", "disk", "part", "side", "phần", "phẦn", "phan"};
    return IsNumbered(name, kWords, true);
}

/** @brief "Tập 1", "Quyển 2", "Vol. 3": a book of its own in a series, which needs the series' name beside it. */
inline bool IsVolumeFolder(const std::string& name) {
    static constexpr const char* kWords[] = {"volume", "vol", "tập", "tẬp", "tap", "quyển", "quyỂn", "quyen", "book"};
    return IsNumbered(name, kWords, false);
}

}  // namespace ml_audio_art
