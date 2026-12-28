#pragma once

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <unistd.h>
#include <esp_heap_caps.h>

/**
 * @file monoleaf_row_reader.h
 * @brief Monoleaf: the rows of a saved image (A2L8, A2I1, EBGR), read from the card in blocks.
 *
 * Every row used to be a seek and a small read of its own, a few hundred card commands for one cover. The rows asked for
 * are the same; only consecutive ones now come from one read. Without LVGL, so tools/test_image_rows.py runs it.
 */
class MlRowReader {
public:
    /** @param fd stays owned by the caller. @param size bytes in the file. */
    MlRowReader(int fd, size_t size) : fd_(fd), size_(size) {}

    /** @brief A block of memory for at least one row; a smaller one when memory is short. */
    bool Begin(size_t row_bytes, size_t image_bytes) {
        const size_t least = Sectors(row_bytes + kSector);  // a row may start inside a sector
        for (size_t want = std::max(least, std::min(kBlock, Sectors(image_bytes + kSector)));; want = std::max(least, Sectors(want / 4))) {
            block_.reset(static_cast<uint8_t*>(heap_caps_malloc(want, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)));
            if (block_) {
                capacity_ = want;
                return true;
            }
            if (want == least) return false;
        }
    }

    /** @brief `bytes` bytes at `offset`; nullptr when the file ends before (Error() is 0) or the card fails (errno). */
    const uint8_t* Row(size_t offset, size_t bytes) {
        if (offset >= start_ && offset + bytes <= start_ + filled_) return block_.get() + (offset - start_);
        if (offset + bytes > size_) return nullptr;
        // From the start of a sector, so that whole sectors go straight to the block.
        const size_t start = offset - offset % kSector;
        if (offset - start + bytes > capacity_) return nullptr;
        start_ = start;
        filled_ = 0;
        if (position_ != start) {
            if (lseek(fd_, static_cast<off_t>(start), SEEK_SET) < 0) return Fail(true);
            position_ = start;
        }
        const size_t wanted = std::min(capacity_, size_ - start);
        while (filled_ < wanted) {
            const auto got = read(fd_, block_.get() + filled_, wanted - filled_);
            if (got < 0) return Fail(false);
            if (got == 0) break;
            filled_ += static_cast<size_t>(got);
            position_ += static_cast<size_t>(got);
        }
        return offset + bytes <= start_ + filled_ ? block_.get() + (offset - start_) : nullptr;
    }

    int Error() const { return error_; }
    bool SeekFailed() const { return seek_failed_; }

private:
    static constexpr size_t kSector = 512;
    static constexpr size_t kBlock = 64 * 1024;

    static size_t Sectors(size_t bytes) { return (bytes + kSector - 1) / kSector * kSector; }
    const uint8_t* Fail(bool seek) {
        error_ = errno ? errno : EIO;
        seek_failed_ = seek;
        filled_ = 0;
        position_ = SIZE_MAX;  // unknown: seek again
        return nullptr;
    }
    struct Free {
        void operator()(uint8_t* p) const { heap_caps_free(p); }
    };

    int fd_;
    size_t size_;
    std::unique_ptr<uint8_t, Free> block_;
    size_t capacity_ = 0, start_ = 0, filled_ = 0;
    size_t position_ = SIZE_MAX;  // of the file descriptor
    int error_ = 0;
    bool seek_failed_ = false;
};
