#pragma once
/**
 * @file monoleaf_chapter_memo.h
 * @brief Monoleaf: the text of a chapter as its file gave it, kept in PSRAM while its book is open.
 *
 * A page is laid out by reading its chapter from the first word on. After a change of font, size or margins, and for a
 * page that is not on the card yet, that meant unpacking and parsing the chapter again up to the place that is read. The
 * memo gives the same blocks and anchors in the same order; what it does not hold is read from the file as before.
 *
 * It only holds what was already read, up to a limit, and never asks others for memory. No LVGL or SDK here, so
 * tools/test_chapter_memo.py runs it on the host. The owner makes calls one at a time.
 */
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <type_traits>
#include <utility>
#include "html_content.h"
#include "reader_types.h"

namespace chapter_memo {

inline constexpr size_t kPiece = 16 * 1024;
inline constexpr size_t kPieces = 32;  // 512 KiB of one chapter

/** @brief Where the memory comes from; `take` may refuse. */
struct Memory {
    void* (*take)(size_t bytes);
    void (*give)(void* memory);
};

class Memo {
public:
    explicit Memo(Memory memory) : memory_(memory) {}
    ~Memo() { Clear(); }
    Memo(const Memo&) = delete;
    Memo& operator=(const Memo&) = delete;

    void Clear() {
        while (piece_count_) memory_.give(pieces_[--piece_count_]);
        size_ = events_ = 0;
        chapter_ = -1;
        complete_ = full_ = false;
    }

    /** @brief Exchanges what is held. Both get their memory from the same place. */
    void Swap(Memo& other) {
        std::swap(pieces_, other.pieces_);
        std::swap(piece_count_, other.piece_count_);
        std::swap(size_, other.size_);
        std::swap(events_, other.events_);
        std::swap(chapter_, other.chapter_);
        std::swap(anchors_, other.anchors_);
        std::swap(complete_, other.complete_);
        std::swap(full_, other.full_);
    }

    bool Holds(int chapter, bool anchors) const { return chapter >= 0 && chapter_ == chapter && anchors_ == anchors; }
    size_t Bytes() const { return size_; }
    bool Complete() const { return complete_; }

    /**
     * @brief Gives the blocks and anchors of `chapter` to `sink` and `anchors`, as reading the file does.
     * @param read  bool(const ContentBlockSink&, const HtmlAnchorSink&): reads the file from the start of the chapter.
     * @param go_on bool(): asked while text that was already given is passed over; false ends the call.
     * @param used_file set when the file was read, so that its error means something.
     * @return as `read`: false when a sink stopped or the file could not be read to the end.
     */
    template <class Read, class GoOn>
    bool Stream(int chapter, const ContentBlockSink& sink, const HtmlAnchorSink& anchors, Read&& read, GoOn&& go_on,
                bool& used_file) {
        used_file = false;
        const bool with_anchors = static_cast<bool>(anchors);
        if (!Holds(chapter, with_anchors)) {
            Clear();
            chapter_ = chapter;
            anchors_ = with_anchors;
        }
        size_t at = 0;
        const size_t known = events_;
        for (size_t i = 0; i < known; ++i) {
            uint8_t kind = 0;
            Get(at, kind);
            if (kind == kAnchor) {
                std::string name;
                uint32_t block = 0, offset = 0;
                GetText(at, name);
                Get(at, block);
                Get(at, offset);
                anchors(name, block, offset);
                continue;
            }
            ContentBlock block;
            GetBlock(at, kind, block);
            if (!sink(std::move(block))) return false;
        }
        if (complete_) return true;
        used_file = true;
        size_t index = 0;
        const ContentBlockSink blocks = [&](ContentBlock&& block) {
            if (index++ < known) return static_cast<bool>(go_on());
            if (events_ == index - 1) Keep([&] { return PutBlock(block); });
            return sink(std::move(block));
        };
        HtmlAnchorSink names;
        if (with_anchors) {
            names = [&](const std::string& name, uint32_t block, uint32_t offset) {
                if (index++ < known) return;
                if (events_ == index - 1) {
                    Keep([&] { return Put(uint8_t{kAnchor}) && PutText(name) && Put(block) && Put(offset); });
                }
                anchors(name, block, offset);
            };
        }
        const bool ok = read(blocks, names);
        complete_ = ok && events_ == index;
        return ok;
    }

private:
    enum : uint8_t { kAnchor = 1, kBlock = 2, kImage = 4, kTitle = 8, kContinuation = 16, kContinues = 32 };

    // An event is kept whole or not at all; after the first that is not, none is.
    template <class Write>
    void Keep(Write&& write) {
        if (full_) return;
        const size_t before = size_;
        if (write()) {
            ++events_;
        } else {
            size_ = before;
            full_ = true;
        }
    }

    bool PutBytes(const void* data, size_t count) {
        const auto* from = static_cast<const uint8_t*>(data);
        while (count) {
            const size_t piece = size_ / kPiece, within = size_ % kPiece;
            if (piece == piece_count_) {
                if (piece == kPieces) return false;
                auto* memory = static_cast<uint8_t*>(memory_.take(kPiece));
                if (!memory) return false;
                pieces_[piece_count_++] = memory;
            }
            const size_t part = std::min(count, kPiece - within);
            std::memcpy(pieces_[piece] + within, from, part);
            from += part;
            size_ += part;
            count -= part;
        }
        return true;
    }
    template <class T>
    bool Put(T value) {
        static_assert(std::is_trivially_copyable_v<T>);
        return PutBytes(&value, sizeof(value));
    }
    bool PutText(const std::string& text) {
        return Put(static_cast<uint32_t>(text.size())) && PutBytes(text.data(), text.size());
    }
    bool PutBlock(const ContentBlock& block) {
        uint8_t kind = kBlock;
        if (block.kind == ContentKind::kImage) kind |= kImage;
        if (block.chapter_title) kind |= kTitle;
        if (block.continuation) kind |= kContinuation;
        if (block.continues) kind |= kContinues;
        if (!Put(kind) || !PutText(block.text) || !Put(static_cast<uint32_t>(block.styles.size()))) return false;
        for (const auto& run : block.styles) {
            if (!Put(run.begin) || !Put(run.style)) return false;
        }
        return !(kind & kImage) || (PutText(block.image_href) && Put(static_cast<int32_t>(block.image_width)) &&
                                    Put(static_cast<int32_t>(block.image_height)));
    }

    void GetBytes(size_t& at, void* data, size_t count) const {
        auto* to = static_cast<uint8_t*>(data);
        while (count) {
            const size_t within = at % kPiece, part = std::min(count, kPiece - within);
            std::memcpy(to, pieces_[at / kPiece] + within, part);
            to += part;
            at += part;
            count -= part;
        }
    }
    template <class T>
    void Get(size_t& at, T& value) const {
        GetBytes(at, &value, sizeof(value));
    }
    void GetText(size_t& at, std::string& text) const {
        uint32_t size = 0;
        Get(at, size);
        text.resize(size);
        GetBytes(at, text.data(), size);
    }
    void GetBlock(size_t& at, uint8_t kind, ContentBlock& block) const {
        block.kind = kind & kImage ? ContentKind::kImage : ContentKind::kText;
        block.chapter_title = kind & kTitle;
        block.continuation = kind & kContinuation;
        block.continues = kind & kContinues;
        GetText(at, block.text);
        uint32_t runs = 0;
        Get(at, runs);
        block.styles.resize(runs);
        for (auto& run : block.styles) {
            Get(at, run.begin);
            Get(at, run.style);
        }
        if (kind & kImage) {
            int32_t width = 0, height = 0;
            GetText(at, block.image_href);
            Get(at, width);
            Get(at, height);
            block.image_width = width;
            block.image_height = height;
        }
    }

    Memory memory_;
    uint8_t* pieces_[kPieces]{};
    size_t piece_count_ = 0;
    size_t size_ = 0;       // bytes kept
    size_t events_ = 0;     // blocks and anchors kept, from the start of the chapter without a gap
    int chapter_ = -1;
    bool anchors_ = false;  // anchors were asked for, which changes the count
    bool complete_ = false; // up to the end of the chapter
    bool full_ = false;     // no more is kept
};

/** @brief The chapter that is read and the one next to it. */
class Memos {
public:
    explicit Memos(Memory memory) : memos_{Memo(memory), Memo(memory)} {}

    Memo& For(int chapter, bool anchors) {
        const int found = memos_[last_].Holds(chapter, anchors) ? last_ : 1 - last_;
        last_ = found;
        return memos_[found];
    }
    void Clear() {
        for (auto& memo : memos_) memo.Clear();
    }
    void Swap(Memos& other) {
        for (int i = 0; i < 2; ++i) memos_[i].Swap(other.memos_[i]);
        std::swap(last_, other.last_);
    }
    size_t Bytes() const { return memos_[0].Bytes() + memos_[1].Bytes(); }

private:
    Memo memos_[2];
    int last_ = 0;
};

}  // namespace chapter_memo
