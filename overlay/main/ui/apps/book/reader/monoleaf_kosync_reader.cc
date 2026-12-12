/**
 * @file monoleaf_kosync_reader.cc
 * @brief Monoleaf: reader side of KOReader sync.
 */
#include "ui/apps/book/reader/monoleaf_kosync_reader.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <esp_log.h>
#include "business/reader/monoleaf_kosync.h"
#include "ui/apps/book/book_nav.h"
#include "ui/apps/book/book_screen_priv.h"
#include "ui/apps/book/reader/book_reader_overlay.h"
#include "ui/common/runtime/lvgl/ui_dispatch.h"
#include "ui/common/widgets/screen_common.h"

static constexpr const char* kTag = "KosyncReader";
static constexpr int kMinLeadPermille = 5;  // ignore differences below 0.5 %

namespace {

struct PendingOffer {
    std::string path;
    uint32_t open_token = 0;
    int permille = 0;
    std::string device;
};

std::mutex s_mutex;
PendingOffer s_offer;                // filled by the network task, consumed on the LVGL thread
std::string s_last_pushed_path;      // avoid uploading the same position twice
int s_last_pushed_permille = -1;
char s_dialog_title[160];
int s_jump_target = 0;

bool IsEpub(const std::string& path) {
    if (path.size() < 5) {
        return false;
    }
    std::string ext = path.substr(path.size() - 5);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return std::tolower(c); });
    return ext == ".epub";
}

bool ReaderReady() {
    const auto& st = Book_State();
    return st.reader.session && st.reader.session->IsOpen() && st.reader.content != nullptr &&
           !st.reader.opening.load() && !st.reader.deferred_cleanup && !st.reader.standby_paused &&
           !st.reader.prefs_reopen_pending && !st.reader.layout_again;
}

void JumpAsync(void*) {
    if (!ReaderReady()) {
        ScreenShowToast("Could not jump right now. Try again from the book menu.");
        return;
    }
    if (RequestReaderNavigation(BookSession::NavigationKind::kProgress, s_jump_target)) {
        HideReadChrome();
        RequestRenderReaderPage();
    } else {
        ScreenShowToast("Could not jump to the synced position.");
    }
}

void ShowOffer(void*) {
    PendingOffer offer;
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        offer = s_offer;
        s_offer = {};
    }
    auto& st = Book_State();
    if (offer.path.empty() || !ReaderReady() || st.reader.open_token.load() != offer.open_token ||
        st.reader.session->Info().path != offer.path || st.reader.read_scr == nullptr) {
        return;
    }
    const int local = st.reader.session->ReadingProgressX10();
    if (offer.permille <= local + kMinLeadPermille) {
        return;  // already here or further: nothing to offer
    }
    std::snprintf(s_dialog_title, sizeof(s_dialog_title), "%s read to %d.%d%%. Jump there?",
                  offer.device.empty() ? "Another device" : offer.device.c_str(), offer.permille / 10,
                  offer.permille % 10);
    s_jump_target = offer.permille;
    ScreenDialogAction actions[] = {
        {"Jump", []() { BookLvAsync(JumpAsync, nullptr); }},
        {"Stay here", nullptr},
    };
    ScreenShowChoiceDialog(st.reader.read_scr, s_dialog_title, actions, 2);
}

}  // namespace

void MonoleafKosyncOnBookOpened() {
    auto& st = Book_State();
    if (!st.reader.session || !st.reader.session->IsOpen()) {
        return;
    }
    const std::string path = st.reader.session->Info().path;
    const uint32_t token = st.reader.open_token.load();
    // A fresh open starts a new push baseline, so closing right away still uploads once.
    s_last_pushed_path.clear();
    s_last_pushed_permille = -1;
    KosyncRequestPull(path, [path, token](bool ok, const KosyncRemote& remote) {
        if (!ok || !remote.found || remote.same_device) {
            ESP_LOGI(kTag, "operation=pull ok=%d found=%d same_device=%d", ok ? 1 : 0, remote.found ? 1 : 0,
                     remote.same_device ? 1 : 0);
            return;
        }
        {
            std::lock_guard<std::mutex> lock(s_mutex);
            s_offer.path = path;
            s_offer.open_token = token;
            s_offer.permille = remote.permille;
            s_offer.device = remote.device;
        }
        ScreenLvAsync(ShowOffer, nullptr);
    });
}

void MonoleafKosyncOnBookClosing() {
    auto& st = Book_State();
    if (!st.reader.session || !st.reader.session->IsOpen()) {
        return;
    }
    const std::string path = st.reader.session->Info().path;
    const int permille = st.reader.session->ReadingProgressX10();
    if (path.empty() || permille < 0 || (path == s_last_pushed_path && permille == s_last_pushed_permille)) {
        return;
    }
    const int chapter = IsEpub(path) ? st.reader.session->ChapterIndex() : -1;
    if (KosyncRequestPush(path, permille, chapter)) {
        s_last_pushed_path = path;
        s_last_pushed_permille = permille;
    }
}
