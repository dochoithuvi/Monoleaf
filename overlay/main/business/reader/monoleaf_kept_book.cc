#include "monoleaf_kept_book.h"

#include <mutex>
#include <new>
#include <utility>
#include <sys/stat.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include "boards/common/storage/sd_access.h"
#include "book_session.h"
#include "infra/diagnostics/firmware_memory.h"

static constexpr const char* TAG = "KeptBook";
// An entry of a book takes some hundred bytes. Books with more than this are rare, and are read again.
static constexpr size_t kMaxItems = 4000;

static std::mutex s_mutex;  // held for moments only, never while the card or the heap is asked
static std::unique_ptr<KeptBook> s_book;
static std::string s_preparing;  // path of the book that is being read now
static bool s_prepare_stale = false;

KeptBook::KeptBook() : text(ChapterMemoMemory()) {}

static void Reclaim(void*) {
    std::unique_ptr<KeptBook> book;
    std::unique_lock<std::mutex> lock(s_mutex, std::try_to_lock);
    if (lock.owns_lock()) {
        book.swap(s_book);
        lock.unlock();
    }
}

void KeepBook(std::unique_ptr<KeptBook> book) {
    static FirmwareCacheReclaimer reclaimer(Reclaim, nullptr);
    if (!book || !book->epub || !book->epub->IsOpen()) {
        return;
    }
    book->epub->DetachSd();
    if (book->epub->Items() > kMaxItems || !FirmwarePsramCanAllocate(0, 2 * kFirmwarePsramReserveBytes)) {
        return;
    }
    std::lock_guard<std::mutex> lock(s_mutex);
    s_book.swap(book);
}

std::unique_ptr<KeptBook> TakeKeptBook(const std::string& path, uint64_t size, int64_t mtime) {
    std::unique_ptr<KeptBook> book;
    for (;;) {
        {
            std::lock_guard<std::mutex> lock(s_mutex);
            if (s_preparing.empty() || s_preparing != path) {
                s_prepare_stale = !s_preparing.empty();  // another book is opened: that one is not kept
                book.swap(s_book);
                break;
            }
        }
        vTaskDelay(1);  // it is nearly there; reading it a second time would take longer
    }
    if (!book || book->path != path || book->size != size || book->mtime != mtime || !book->epub->ReattachSd()) {
        return nullptr;
    }
    return book;
}

bool IsKeptBook(const std::string& path) {
    std::lock_guard<std::mutex> lock(s_mutex);
    return !path.empty() && ((s_book && s_book->path == path) || s_preparing == path);
}

// Another book was opened, or the card is needed for something else now.
static bool PreparingInVain() {
    if (SdAccessIsQuiescing()) {
        return true;
    }
    std::lock_guard<std::mutex> lock(s_mutex);
    return s_prepare_stale;
}

void PrepareKeptBook(const std::string& path) {
    const int64_t started_us = esp_timer_get_time();
    SdAccessTransaction transaction;
    struct stat info{};
    if (!transaction || SdAccessIsQuiescing() || stat(path.c_str(), &info) != 0 || !S_ISREG(info.st_mode)) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        if (!s_preparing.empty() || (s_book && s_book->path == path && s_book->size == static_cast<uint64_t>(info.st_size) &&
                                     s_book->mtime == info.st_mtime)) {
            return;
        }
        s_preparing = path;
        s_prepare_stale = false;
    }
    std::unique_ptr<KeptBook> book;
    try {
        book = std::make_unique<KeptBook>();
        book->path = path;
        book->size = info.st_size;
        book->mtime = info.st_mtime;
        book->epub = std::make_unique<EpubDocument>();
        if (book->epub->Open(path.c_str())) {
            if (!PreparingInVain()) {
                book->epub->PrepareToRead();
            }
        } else {
            book.reset();  // the reader tells what is wrong with it
        }
    } catch (const std::bad_alloc&) {
        book.reset();
    }
    const bool ok = book != nullptr;
    if (ok) {
        book->epub->DetachSd();
    }
    const size_t items = ok ? book->epub->Items() : 0;
    const bool stale = PreparingInVain();
    if (!stale) {
        KeepBook(std::move(book));
    }
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        s_preparing.clear();
    }
    ESP_LOGI(TAG, "operation=prepare result=%s items=%u ms=%d", !ok ? "failed" : stale ? "stale" : "ok",
             static_cast<unsigned>(items), static_cast<int>((esp_timer_get_time() - started_us) / 1000));
}
