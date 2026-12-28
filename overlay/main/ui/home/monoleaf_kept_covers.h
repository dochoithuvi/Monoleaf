#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>

/**
 * @file monoleaf_kept_covers.h
 * @brief Monoleaf: the few small covers of Home, kept while a book is open so that coming back shows them in the first
 *        picture. The shared thumbnail cache cannot do this alone: it is emptied when the card is mounted again (after
 *        every standby) and when memory is short. Each cover carries the size and date of its book; a worker compares
 *        them with the card after the picture is drawn. UI task only.
 */
namespace kept_covers {

template <class Image, int kCount>
class Store {
public:
    struct Entry {
        std::string path;
        int w = 0, h = 0;
        size_t bytes = 0;
        int64_t mtime = 0;
        uint32_t used = 0;
        std::shared_ptr<Image> image;
    };

    /** @brief The cover of this book at this size, or nullptr. Valid until the next Put or Forget. */
    const Entry* Find(const std::string& path, int w, int h) {
        for (auto& entry : entries_) {
            if (entry.image && entry.w == w && entry.h == h && entry.path == path) {
                entry.used = ++clock_;
                return &entry;
            }
        }
        return nullptr;
    }

    /** @brief Replaces the cover of the same book, else the one that was not used for the longest time. */
    void Put(std::string path, int w, int h, size_t bytes, int64_t mtime, std::shared_ptr<Image> image) {
        if (path.empty() || !image) return;
        Entry* place = &entries_[0];
        for (auto& entry : entries_) {
            if (entry.image && entry.path == path) {
                place = &entry;
                break;
            }
            if (place->image && (!entry.image || entry.used < place->used)) place = &entry;
        }
        *place = Entry{std::move(path), w, h, bytes, mtime, ++clock_, std::move(image)};
    }

    void Forget(const std::string& path) {
        for (auto& entry : entries_) {
            if (entry.path == path) entry = Entry{};
        }
    }

private:
    Entry entries_[kCount];
    uint32_t clock_ = 0;
};

}  // namespace kept_covers
