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
#include <iterator>
#include <new>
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
/** @brief Who has a piece of kPiece bytes for a memo, or nullptr. */
struct Pieces {
    void* (*take)(void* data);
    void* data;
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

    bool Holds(int chapter, bool anchors) const { return chapter >= 0 && chapter_ == chapter && anchors_ == anchors; }
    size_t Bytes() const { return size_; }
    int Chapter() const { return chapter_; }
    size_t Pieces() const { return piece_count_; }
    bool Full() const { return full_; }

    /**
     * @brief Gives the blocks and anchors of `chapter` to `sink` and `anchors`, as reading the file does.
     * @param read  bool(const ContentBlockSink&, const HtmlAnchorSink&): reads the file from the start of the chapter.
     * @param go_on bool(): asked while text that was already given is passed over; false ends the call.
     * @param more  gives the memory for what is read; used during this call only.
     * @return as `read`: false when a sink stopped or the file could not be read to the end.
     */
    template <class Read, class GoOn>
    bool Stream(int chapter, const ContentBlockSink& sink, const HtmlAnchorSink& anchors, Read&& read, GoOn&& go_on,
                chapter_memo::Pieces more) {
        more_ = more;
        full_ = false;  // there may be room now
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
                auto* memory = static_cast<uint8_t*>(more_.take(more_.data));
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
    chapter_memo::Pieces more_{};
    uint8_t* pieces_[kPieces]{};
    size_t piece_count_ = 0;
    size_t size_ = 0;       // bytes kept
    size_t events_ = 0;     // blocks and anchors kept, from the start of the chapter without a gap
    int chapter_ = -1;
    bool anchors_ = false;  // anchors were asked for, which changes the count
    bool complete_ = false; // up to the end of the chapter
    bool full_ = false;     // no more is kept
};

/** @brief Where the text of a chapter came from, and why it was not all in memory. */
enum class From : uint8_t {
    kMemory,
    kNew,      // not read since the book was opened, or too long ago to know
    kPart,     // the file was not read to its end the last time
    kFull,     // more than is kept of one file, or no memory for the rest of it
    kPushed,   // others were read since, and there was not room for all
    kDropped,  // the memory was asked back
    kNoRoom,   // not kept: what is held is of the same chapter, or there is no memory
};
inline const char* Name(From from) {
    constexpr const char* kNames[] = {"none", "new", "part", "full", "pushed", "dropped", "no_room"};
    return kNames[static_cast<int>(from)];
}

/**
 * @brief The files that were read last. A chapter of the contents can be many small files, and all of them are laid out
 *        after every change of the text: a pass over them must not push out what it is going to read again. So it only
 *        takes the place of other chapters. The file of a page that is waited for takes any place.
 */
class Memos {
public:
    static constexpr int kSlots = 32;
    static constexpr size_t kTotal = 2 * kPieces;  // 1 MiB for all of them

    explicit Memos(Memory memory) : memory_(memory) { std::fill(std::begin(gone_), std::end(gone_), int16_t{-1}); }
    ~Memos() { Clear(); }
    Memos(const Memos&) = delete;
    Memos& operator=(const Memos&) = delete;

    /**
     * @brief Memo::Stream() of the file `file`.
     * @param group the chapter it is read for
     * @param page  one page of it is waited for, not all of them
     * @param from  anything but kMemory once the file is read, so that its error means something
     */
    template <class Read, class GoOn>
    bool Stream(int file, int group, bool page, const ContentBlockSink& sink, const HtmlAnchorSink& anchors, Read&& read,
                GoOn&& go_on, From& from) {
        from = From::kMemory;
        Slot* slot = Find(file);
        From why = !slot ? Gone(file) : slot->memo.Full() ? From::kFull : From::kPart;
        if (!slot && !(slot = Free(group, page))) {
            from = why == From::kNew ? From::kNoRoom : why;
            return read(sink, anchors);
        }
        slot->group = group;
        slot->used = ++all_->clock;
        if (page) all_->page = file;
        Asking asking{this, slot, page};
        const auto read_file = [&](const ContentBlockSink& blocks, const HtmlAnchorSink& names) {
            from = why;  // from here on; what the sink got before came from memory
            return read(blocks, names);
        };
        return slot->memo.Stream(file, sink, anchors, read_file, go_on, {TakePiece, &asking});
    }

    /** @brief Gives all memory back. */
    void Clear() {
        if (!all_) return;
        for (auto& slot : all_->slots) {
            Note(slot.memo, true);
            slot.~Slot();
        }
        memory_.give(std::exchange(all_, nullptr));
    }
    void Swap(Memos& other) {
        std::swap(all_, other.all_);
        std::swap(gone_, other.gone_);
        std::swap(gone_next_, other.gone_next_);
    }
    size_t Bytes() const {
        size_t bytes = 0;
        if (all_) for (const auto& slot : all_->slots) bytes += slot.memo.Bytes();
        return bytes;
    }

private:
    struct Slot {
        explicit Slot(Memory memory) : memo(memory) {}
        Memo memo;
        int group = -1;
        uint32_t used = 0;
    };
    struct All {
        uint32_t clock = 0;
        int page = -1;  // the file of the page that was waited for last
        Slot slots[kSlots];
    };
    struct Asking {
        Memos* memos;
        Slot* slot;
        bool page;
    };

    Slot* Find(int file) {
        if (all_) for (auto& slot : all_->slots) if (file >= 0 && slot.memo.Chapter() == file) return &slot;
        return nullptr;
    }
    Slot* Free(int group, bool page) {
        if (!all_) {
            void* memory = memory_.take(sizeof(All));
            if (!memory) return nullptr;
            all_ = static_cast<All*>(memory);
            all_->clock = 0;
            all_->page = -1;
            for (auto& slot : all_->slots) new (&slot) Slot(memory_);
        }
        for (auto& slot : all_->slots) if (slot.memo.Chapter() < 0) return &slot;
        return Empty(nullptr, group, page);
    }
    // Empties the place that is missed least; nullptr when all of them are of more use than another one.
    Slot* Empty(const Slot* keep, int group, bool page) {
        Slot* least = nullptr;
        const auto shown = [&](const Slot& slot) { return slot.memo.Chapter() == all_->page; };
        for (auto& slot : all_->slots) {
            if (&slot == keep || slot.memo.Chapter() < 0 || (!page && slot.group == group)) continue;
            if (!least || shown(slot) < shown(*least) || (shown(slot) == shown(*least) && slot.used < least->used)) {
                least = &slot;
            }
        }
        if (least) {
            Note(least->memo, false);
            least->memo.Clear();
        }
        return least;
    }
    static void* TakePiece(void* data) {
        const auto& asking = *static_cast<Asking*>(data);
        auto& memos = *asking.memos;
        do {
            size_t pieces = 0;
            for (const auto& slot : memos.all_->slots) pieces += slot.memo.Pieces();
            if (pieces < kTotal) {
                if (void* memory = memos.memory_.take(kPiece)) return memory;
            }
        } while (memos.Empty(asking.slot, asking.slot->group, asking.page));
        return nullptr;
    }

    // For the log only: the last files that are not held any more.
    void Note(const Memo& memo, bool dropped) {
        if (memo.Chapter() < 0) return;
        gone_[gone_next_] = static_cast<int16_t>(memo.Chapter() * 2 + dropped);
        gone_next_ = (gone_next_ + 1) % std::size(gone_);
    }
    From Gone(int file) const {
        for (size_t i = 1; i <= std::size(gone_); ++i) {
            const int gone = gone_[(gone_next_ + std::size(gone_) - i) % std::size(gone_)];
            if (gone >= 0 && gone / 2 == file) return gone % 2 ? From::kDropped : From::kPushed;
        }
        return From::kNew;
    }

    Memory memory_;
    All* all_ = nullptr;  // taken with the first text: a session without any stays small, also on a stack
    int16_t gone_[kSlots + 16];
    size_t gone_next_ = 0;
};

}  // namespace chapter_memo
