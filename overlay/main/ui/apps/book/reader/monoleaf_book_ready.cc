#include "ui/apps/book/reader/monoleaf_book_ready.h"

#include <atomic>
#include <memory>
#include <new>
#include <utility>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/task.h>
#include "boards/common/storage/sd_access.h"
#include "business/reader/book_library.h"
#include "business/reader/monoleaf_kept_book.h"
#include "business/reader/monoleaf_last_page.h"
#include "infra/tasks/task_create.h"
#include "sysmgmt/power/policy/power_policy.h"
#include "sysmgmt/power/power_lifecycle.h"
#include "ui/apps/book/book_font_runtime.h"
#include "ui/apps/book/book_nav.h"
#include "ui/apps/book/book_screen_priv.h"
#include "ui/apps/book/reader/book_reader_body.h"
#include "ui/common/runtime/lvgl/ui_dispatch.h"
#include "ui/home/home_minimal.h"

struct ReadyWork {
    std::string page;  // the last page of this book; empty: not needed
    std::string book;  // the same, for the book itself
    bool font = false;
};

static std::atomic<bool> s_running{false};

static void MakeReady(void* data) {
    {
        PowerCpuWorkHold cpu_work;
        const std::unique_ptr<ReadyWork> work(static_cast<ReadyWork*>(data));
        if (!work->page.empty()) {
            PrepareLastPage(work->page);  // first: it is what the reader sees first
        }
        if (!work->book.empty()) {
            PrepareKeptBook(work->book);
        }
        if (work->font) {
            OpenReadyBookFont();
        }
    }
    s_running.store(false);
    ScreenLvAsync([](void*) { HomeMinimal_GetReadyNext(); }, nullptr);
    vTaskDeleteWithCaps(nullptr);
}

bool MonoleafBookGettingReady() {
    return s_running.load();
}

bool MonoleafBookGetReady(const std::string& path) {
    static std::string asked;  // once for each book and card: one that cannot be kept is not read again and again
    static unsigned asked_mount = 0;
    const auto& reader = Book_State().reader;
    if (s_running.load() || ReaderWorkersBusy() || reader.deferred_cleanup) {
        return true;
    }
    if (path.empty() || reader.session || reader.standby_paused || SdAccessIsQuiescing() ||
        PowerLifecycleIsPoweringOff() || DetectFormatByPath(path.c_str()) == BookFormat::kUnknown) {
        return false;
    }
    std::unique_ptr<ReadyWork> work;
    try {
        work = std::make_unique<ReadyWork>();
        const unsigned mount = SdAccessMountGeneration();
        if (path != asked || mount != asked_mount) {
            asked = path;
            asked_mount = mount;
            work->page = path;
            if (DetectFormatByPath(path.c_str()) == BookFormat::kEpub) {
                work->book = path;
            }
        }
    } catch (const std::bad_alloc&) {
        return false;
    }
    work->font = WantReadyBookFont();
    if (work->page.empty() && !work->font) {
        return false;
    }
    const bool font = work->font;
    s_running.store(true);
    // Below everything a finger waits for. The stack is the one a book is opened with.
    if (FirmwareCreateTask(MakeReady, "book_ready", kOpenWorkerStack, work.get(), tskIDLE_PRIORITY + 1, nullptr,
                           tskNO_AFFINITY, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        s_running.store(false);
        if (font) {
            AbandonReadyBookFont();
        }
        return false;
    }
    work.release();
    return true;
}
