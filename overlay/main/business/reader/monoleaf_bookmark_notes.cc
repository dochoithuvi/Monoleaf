/**
 * @file monoleaf_bookmark_notes.cc
 * @brief Monoleaf: the Markdown file with the bookmarks of a book, /Bookmarks/<book>.md on the card.
 */
#include "business/reader/monoleaf_bookmark_notes.h"

#include <cerrno>
#include <memory>
#include <new>
#include <esp_log.h>
#include <sys/stat.h>
#include <unistd.h>
#include "boards/common/storage/sd_access.h"
#include "infra/storage/sd_file_commit.h"
#include "infra/storage/sd_paths.h"
#include "sysmgmt/tasks/task_executor.h"

static constexpr const char* kTag = "BookNotes";
static constexpr const char* kFolder = SD_MOUNT_POINT "/Bookmarks";

static bool Write(const BookNotes& book, bool only_if_missing) {
    SdAccessTransaction transaction;
    if (!transaction) return false;
    const std::string target = std::string(kFolder) + "/" + book_notes::FileName(book.path, SD_PATH_BOOKS);
    if (book.notes.empty()) return unlink(target.c_str()) == 0 || errno == ENOENT;
    if (only_if_missing && access(target.c_str(), F_OK) == 0) return true;
    if (!SdEnsureDir(kFolder)) return false;
    const std::string temporary = target + ".tmp";
    FILE* file = std::fopen(temporary.c_str(), "wb");
    if (file == nullptr) return false;
    bool ok = false;
    try {
        ok = book_notes::Markdown(book, [file](const std::string& text) {
            return std::fwrite(text.data(), 1, text.size(), file) == text.size();
        });
    } catch (const std::bad_alloc&) {
    }
    ok = std::fflush(file) == 0 && ok;
    if (ok && fsync(fileno(file)) != 0 && errno != ENOSYS) ok = false;
    ok = std::fclose(file) == 0 && ok;
    ok = ok && SdCommitFile(temporary, target, true) == SdCommitResult::Ok;
    if (!ok) unlink(temporary.c_str());
    return ok;
}

void BookNotesSave(BookNotes book, bool only_if_missing) try {
    if (book.path.empty()) return;
    auto kept = std::make_shared<const BookNotes>(std::move(book));
    // The bookmark itself is saved already: whatever happens here is only worth a line in the log, without the title.
    TaskExecutor::Schedule([kept, only_if_missing] {
        bool ok = false;
        try {
            ok = Write(*kept, only_if_missing);
        } catch (const std::bad_alloc&) {
        }
        if (!ok) ESP_LOGW(kTag, "operation=write_markdown result=failed errno=%d", errno);
    }, TaskDomain::Storage);
} catch (const std::bad_alloc&) {
    ESP_LOGW(kTag, "operation=write_markdown result=no_memory");
}
