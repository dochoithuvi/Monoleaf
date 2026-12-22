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
#include <lvgl.h>
#include "business/reader/monoleaf_kosync.h"
#include "ui/apps/book/book_nav.h"
#include "ui/apps/book/book_screen_priv.h"
#include "ui/apps/book/reader/book_reader_overlay.h"
#include "ui/common/runtime/lvgl/ui_dispatch.h"
#include "ui/common/widgets/screen_common.h"

static constexpr const char* kTag = "KosyncReader";
static constexpr int kMinLeadPermille = 5;                    // ignore differences below 0.5 %
static constexpr uint32_t kPeriodicPushMs = 5u * 60u * 1000u;  // background upload while reading
static constexpr uint32_t kApplyRetryMs = 500;                 // reader still busy when the position arrived
static constexpr int kApplyRetries = 10;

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
int s_open_permille = -1;            // position when this open finished; a change means pages were turned
std::string s_session_path;          // book opened and not closed yet (a reopen after a font change keeps it)
std::string s_kept_path;             // remote position not taken because reading had already moved on
int s_kept_permille = -1;
lv_timer_t* s_periodic_timer = nullptr;
lv_timer_t* s_apply_timer = nullptr;
int s_apply_tries = 0;
bool s_periodic_paused = false;      // a background upload failed: wait for the next open (spares Wi-Fi scans)
std::atomic<bool> s_push_failed{false};
char s_note[160];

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

const char* DeviceLabel(const std::string& device) {
    return device.empty() ? "máy khác" : device.c_str();
}

/** A failed upload must not count as uploaded, and background uploads stop until the next open. */
void TakePushFailure() {
    if (s_push_failed.exchange(false)) {
        s_last_pushed_permille = -1;
        s_periodic_paused = true;
        ESP_LOGI(kTag, "operation=push result=failed periodic=paused");
    }
}

bool PushCurrent(bool only_if_connected, const char* reason) {
    auto& st = Book_State();
    if (!st.reader.session || !st.reader.session->IsOpen()) {
        return false;
    }
    TakePushFailure();
    const std::string path = st.reader.session->Info().path;
    const int permille = st.reader.session->ReadingProgressX10();
    if (path.empty() || permille < 0 || (path == s_last_pushed_path && permille == s_last_pushed_permille)) {
        return false;
    }
    const int chapter = IsEpub(path) ? st.reader.session->ChapterIndex() : -1;
    const bool scheduled = KosyncRequestPush(
        path, permille, chapter,
        [](bool ok) {
            if (!ok) {
                s_push_failed.store(true);
            }
        },
        only_if_connected);
    if (scheduled) {
        s_last_pushed_path = path;
        s_last_pushed_permille = permille;
        ESP_LOGI(kTag, "operation=push reason=%s permille=%d", reason, permille);
    }
    return scheduled;
}

void StopTimer(lv_timer_t*& timer) {
    if (timer != nullptr) {
        lv_timer_delete(timer);
        timer = nullptr;
    }
}

void OnPeriodicTick(lv_timer_t*) {
    TakePushFailure();
    if (s_periodic_paused || !ReaderReady()) {
        return;
    }
    // Nothing read since the book opened: the server already has this position or a newer one.
    if (s_last_pushed_permille < 0 && Book_State().reader.session->ReadingProgressX10() == s_open_permille) {
        return;
    }
    PushCurrent(false, "periodic");
}

/** @return true when the offer is settled (applied, kept or obsolete); false to try again shortly. */
bool ApplyOffer(const PendingOffer& offer) {
    auto& st = Book_State();
    if (offer.path.empty() || !st.reader.session || !st.reader.session->IsOpen() ||
        st.reader.open_token.load() != offer.open_token || st.reader.session->Info().path != offer.path) {
        return true;  // the book was closed or reopened meanwhile
    }
    if (!ReaderReady() || st.reader.read_scr == nullptr) {
        return false;
    }
    const int local = st.reader.session->ReadingProgressX10();
    if (offer.permille <= local + kMinLeadPermille) {
        return true;  // already here or further
    }
    if (offer.path == s_kept_path && offer.permille == s_kept_permille) {
        return true;  // already declined this one for this book (e.g. reopened after a font change)
    }
    if (local != s_open_permille) {
        // The answer came late and pages were already turned: keep the page being read, just say so.
        s_kept_path = offer.path;
        s_kept_permille = offer.permille;
        std::snprintf(s_note, sizeof(s_note), "%s đã đọc tới %d,%d%%. Giữ trang đang đọc.",
                      DeviceLabel(offer.device), offer.permille / 10, offer.permille % 10);
        ScreenShowToast(s_note);
        ESP_LOGI(kTag, "operation=apply result=kept local=%d remote=%d", local, offer.permille);
        return true;
    }
    if (RequestReaderNavigation(BookSession::NavigationKind::kProgress, offer.permille)) {
        HideReadChrome();
        RequestRenderReaderPage();
        // The server already holds this position; no need to upload it back unless reading moves on.
        s_open_permille = offer.permille;
        std::snprintf(s_note, sizeof(s_note), "Đã nhảy tới %d,%d%% (từ %s)", offer.permille / 10,
                      offer.permille % 10, DeviceLabel(offer.device));
        ScreenShowToast(s_note);
        ESP_LOGI(kTag, "operation=apply result=jumped local=%d remote=%d", local, offer.permille);
    } else {
        ScreenShowToast("Không nhảy được tới vị trí đã đồng bộ.");
        ESP_LOGW(kTag, "operation=apply result=navigation_failed remote=%d", offer.permille);
    }
    return true;
}

void OnApplyRetry(lv_timer_t*) {
    PendingOffer offer;
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        offer = s_offer;
    }
    if (ApplyOffer(offer) || ++s_apply_tries >= kApplyRetries) {
        std::lock_guard<std::mutex> lock(s_mutex);
        s_offer = {};
        StopTimer(s_apply_timer);
    }
}

void ApplyOfferAsync(void*) {
    StopTimer(s_apply_timer);
    s_apply_tries = 0;
    PendingOffer offer;
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        offer = s_offer;
    }
    if (ApplyOffer(offer)) {
        std::lock_guard<std::mutex> lock(s_mutex);
        s_offer = {};
        return;
    }
    s_apply_timer = lv_timer_create(OnApplyRetry, kApplyRetryMs, nullptr);
}

}  // namespace

void MonoleafKosyncOnBookOpened() {
    auto& st = Book_State();
    if (!st.reader.session || !st.reader.session->IsOpen()) {
        return;
    }
    const std::string path = st.reader.session->Info().path;
    const uint32_t token = st.reader.open_token.load();
    if (path != s_session_path) {
        // A fresh open starts a new push baseline, so closing right away still uploads once.
        s_session_path = path;
        s_last_pushed_path.clear();
        s_last_pushed_permille = -1;
        s_open_permille = st.reader.session->ReadingProgressX10();
        s_periodic_paused = false;
        s_push_failed.store(false);
    }
    if (path != s_kept_path) {
        s_kept_path.clear();
        s_kept_permille = -1;
    }
    StopTimer(s_apply_timer);
    StopTimer(s_periodic_timer);
    const bool pulling = KosyncRequestPull(path, [path, token](bool ok, const KosyncRemote& remote) {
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
        ScreenLvAsync(ApplyOfferAsync, nullptr);
    });
    if (pulling) {  // sync is on and set up
        s_periodic_timer = lv_timer_create(OnPeriodicTick, kPeriodicPushMs, nullptr);
    }
}

void MonoleafKosyncOnBookClosing() {
    s_session_path.clear();
    StopTimer(s_apply_timer);
    StopTimer(s_periodic_timer);
    PushCurrent(false, "close");
}

void MonoleafKosyncOnPowerOff() {
    StopTimer(s_apply_timer);
    StopTimer(s_periodic_timer);
    PushCurrent(true, "power_off");
}
