#pragma once
/**
 * @file monoleaf_font_pool.h
 * @brief Monoleaf: the fonts a finger may choose next, opened before it does.
 *
 * Opening a font and drawing the first letters of a page with it takes longer than a reader wants to wait after a tap.
 * While the Fonts sheet is open its next choices are therefore made ready by one background task at a time. The screens
 * say what is wanted, most likely first; the task opens what is missing and closes what is not wanted any more; a tap
 * takes the font out. No LVGL or SDK here, so tools/test_font_pool.py runs it on the host.
 */
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace font_pool {

struct Key {
    std::string file;
    int size = 0;
    bool operator==(const Key& other) const { return size == other.size && file == other.file; }
};

/**
 * @brief The next choices of the Fonts sheet, most likely first: the fonts next to the one in use, the one that was left for
 *        it, and [+] and [-]. Who changes the size is more likely to go on with that, the same way.
 * @param files other fonts, nearest first
 * @param left the font that was in use before, or empty
 * @param size_step what the last change did: above 0 it made the letters larger, below 0 smaller, 0 when it was another font
 */
inline std::vector<Key> NextChoices(const std::string& current, int size, int size_min, int size_max,
                                    std::vector<std::string> files, int file_size, const std::string& left,
                                    int size_step, size_t most) {
    files.erase(std::remove(files.begin(), files.end(), current), files.end());
    const auto before = std::find(files.begin(), files.end(), left);
    if (before != files.end()) {
        std::rotate(files.begin(), before, before + 1);
    }
    std::vector<Key> keys;
    size_t next = 0;
    const auto add_files = [&](size_t count) {
        for (; count > 0 && next < files.size() && keys.size() < most; --count, ++next) {
            keys.push_back({std::move(files[next]), file_size});
        }
    };
    if (size_step == 0) {
        add_files(2);
    }
    if (size > 0) {
        // Two steps on: taps on one button come faster than a font is made ready. The size it was before is still there.
        const int way = size_step < 0 ? -1 : 1;
        for (const int other : {size + way, size_step ? size + 2 * way : 0, size - way}) {
            if (other > 0 && other >= size_min && other <= size_max && keys.size() < most) {
                keys.push_back({current, other});
            }
        }
    }
    add_files(files.size());
    return keys;
}

/**
 * @brief What comes after the fonts of the pool: their letters are drawn once and kept on the card, so that they are there at the
 *        first choice as well. More sizes of the font in use come first, those on the way the size was changed before the others.
 * @param ready the keys from NextChoices
 */
inline std::vector<Key> ChoicesAhead(const std::vector<Key>& ready, const std::string& current, int size, int size_min,
                                     int size_max, const std::vector<std::string>& files, int file_size, int size_step,
                                     size_t most) {
    static constexpr int kSteps = 4;
    std::vector<Key> keys;
    const auto add = [&](const std::string& file, int pixels) {
        Key key{file, pixels};
        if (keys.size() < most && pixels >= size_min && pixels <= size_max && !(file == current && pixels == size) &&
            std::find(ready.begin(), ready.end(), key) == ready.end() && std::find(keys.begin(), keys.end(), key) == keys.end()) {
            keys.push_back(std::move(key));
        }
    };
    const int way = size_step < 0 ? -1 : 1;
    for (int step = 1; size > 0 && step <= kSteps; ++step) {
        add(current, size + way * step);
        add(current, size - way * step);
    }
    for (const auto& file : files) {
        add(file, file_size);
    }
    return keys;
}

template <typename Font>
class Pool {
public:
    /**
     * @brief The fonts to have ready, most likely first. An empty list closes the pool.
     * @return true when a task has to be started for it, which calls Work() (or Abandon() if it cannot be started)
     */
    bool Want(std::vector<Key> keys) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!(keys == wanted_)) {
            wanted_ = std::move(keys);
            refused_.clear();  // there may be room for them now
        }
        for (auto& entry : entries_) {
            entry.judged = true;
        }
        halted_ = false;
        if (running_) {
            stop_.store(opening_ && !IsWanted(*opening_));
            return false;
        }
        if (!HasSurplus() && NextWanted() == wanted_.size()) {
            return false;
        }
        return running_ = true;
    }

    /** @brief The task Want() asked for was not started, or it gave up. */
    void Abandon() {
        std::lock_guard<std::mutex> lock(mutex_);
        opening_ = nullptr;
        running_ = false;
    }

    /**
     * @brief The task. Ops: `Font* open(const Key&)`, null when it cannot be opened or there is no room;
     *        `bool warm(Font*, const std::atomic<bool>& stop)`, false when it was stopped; `void close(Font*)`.
     */
    template <typename Ops>
    void Work(Ops&& ops) {
        for (;;) {
            Entry entry;
            bool surplus = false;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                const auto extra = std::find_if(entries_.begin(), entries_.end(),
                                                [&](const Entry& e) { return e.judged && !IsWanted(e.key); });
                if (extra != entries_.end()) {
                    entry = std::move(*extra);
                    entries_.erase(extra);
                    surplus = true;
                } else {
                    const size_t next = halted_ ? wanted_.size() : NextWanted();
                    if (next == wanted_.size()) {
                        running_ = false;
                        return;
                    }
                    entry.key = wanted_[next];
                    const auto open = Find(entry.key);
                    if (open != entries_.end()) {  // its letters are not all there yet
                        entry = std::move(*open);
                        entries_.erase(open);
                    }
                    current_ = entry.key;
                    opening_ = &current_;
                    stop_.store(false);
                }
            }
            if (surplus) {
                ops.close(entry.font);
                continue;
            }
            if (!entry.font) {
                entry.font = ops.open(entry.key);
            }
            entry.ready = entry.font && ops.warm(entry.font, stop_);
            std::lock_guard<std::mutex> lock(mutex_);
            opening_ = nullptr;
            if (entry.font) {
                entry.judged = true;
                entries_.push_back(std::move(entry));
            } else {
                refused_.push_back(std::move(entry.key));
            }
        }
    }

    /**
     * @brief A choice was made: the task stops at the next letter, and the font leaves the pool.
     * @param wait called while the task is opening just this font
     */
    template <typename Wait>
    Font* Take(const Key& key, Wait&& wait) {
        for (;;) {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                halted_ = true;
                stop_.store(true);
                const auto open = Find(key);
                if (open != entries_.end()) {
                    Font* font = open->font;
                    entries_.erase(open);
                    return font;
                }
                if (!opening_ || !(*opening_ == key)) {
                    return nullptr;
                }
            }
            wait();
        }
    }

    /** @brief For the log: how far the task is with a font that is chosen now. */
    const char* StateOf(const Key& key) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto open = Find(key);
        if (open != entries_.end()) return open->ready ? "ready" : "open";
        if (opening_ && *opening_ == key) return "opening";
        if (!IsWanted(key)) return "not_wanted";
        return std::find(refused_.begin(), refused_.end(), key) != refused_.end() ? "no_room" : "waiting";
    }

    /** @brief The font used until now may be chosen again. Returns false when the caller has to close it. */
    bool Give(Key key, Font* font) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!font || wanted_.empty() || Find(key) != entries_.end() || (opening_ && *opening_ == key)) {
            return false;
        }
        Entry entry;
        entry.key = std::move(key);
        entry.font = font;
        entries_.push_back(std::move(entry));  // not judged: kept until the screens say what is wanted from here on
        return true;
    }

    /**
     * @brief Does something with a font of the pool while it stays there, for example closes its file.
     * @param use `bool use(Font*)`; when it returns false the font leaves the pool
     * @return the font that left the pool, for the caller to close
     */
    template <typename Use>
    Font* Visit(const Key& key, Use&& use) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto open = Find(key);
        if (open == entries_.end() || use(open->font)) {
            return nullptr;
        }
        Font* font = open->font;
        entries_.erase(open);
        return font;
    }

    /** @brief Closes the pool. What the task holds is closed by the task, the rest here. */
    template <typename Close>
    void Drop(Close&& close) {
        std::vector<Entry> closing;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            wanted_.clear();
            refused_.clear();
            halted_ = true;
            stop_.store(true);
            closing.swap(entries_);
        }
        for (auto& entry : closing) {
            close(entry.font);
        }
    }

    bool Busy() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return running_;
    }

    /** @brief Nothing is held and nothing is wanted. */
    bool Empty() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return !running_ && entries_.empty() && wanted_.empty();
    }

    size_t Size() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return entries_.size();
    }

private:
    struct Entry {
        Key key;
        Font* font = nullptr;
        bool ready = false;   // the letters of the page are drawn
        bool judged = false;  // the wanted list is newer than this entry
    };

    typename std::vector<Entry>::iterator Find(const Key& key) {
        return std::find_if(entries_.begin(), entries_.end(), [&](const Entry& e) { return e.key == key; });
    }
    bool IsWanted(const Key& key) const { return std::find(wanted_.begin(), wanted_.end(), key) != wanted_.end(); }
    bool HasSurplus() const {
        return std::any_of(entries_.begin(), entries_.end(),
                           [&](const Entry& e) { return e.judged && !IsWanted(e.key); });
    }
    size_t NextWanted() {
        for (size_t i = 0; i < wanted_.size(); ++i) {
            const auto open = Find(wanted_[i]);
            if (open == entries_.end() ? std::find(refused_.begin(), refused_.end(), wanted_[i]) == refused_.end()
                                       : !open->ready) {
                return i;
            }
        }
        return wanted_.size();
    }

    mutable std::mutex mutex_;
    std::vector<Key> wanted_, refused_;
    std::vector<Entry> entries_;
    Key current_;                   // written by the task under the lock while opening_ is null
    const Key* opening_ = nullptr;  // points at current_ while the task works on it
    bool running_ = false;
    bool halted_ = false;           // a choice was made: nothing more is opened until the next Want()
    std::atomic<bool> stop_{false};  // what the task is opening now is not worth finishing
};

}  // namespace font_pool
