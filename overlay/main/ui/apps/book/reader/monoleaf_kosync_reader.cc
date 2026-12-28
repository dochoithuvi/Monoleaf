/**
 * @file monoleaf_kosync_reader.cc
 * @brief Monoleaf: automatic KOReader pull on book open; push changed positions while reading and on close.
 *
 * Standby turns Wi-Fi off as soon as its screen shows, so a push at standby cannot reach the server. Instead a
 * changed position is pushed in the background while a book is open, spending as little battery as possible:
 *  - whenever Wi-Fi is already connected (for something else), at most once a minute: costs no extra radio time;
 *  - otherwise Wi-Fi is woken for it at most once every 15 minutes of reading, and only if pages were turned.
 * This also covers the automatic power-off after standby. A failed background push stops background pushes
 * until the next open; closing the book still pushes. A position that could not be sent goes out when Wi-Fi is next on,
 * also after the device was switched off, and an older one of another device does not move the book back meanwhile.
 *
 * Going back in a book sticks: the furthest position of this reading is noted, and a server that still answers it
 * does not move the book forward again.
 */
#include "ui/apps/book/reader/monoleaf_kosync_reader.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <new>
#include <string>
#include <esp_log.h>
#include <lvgl.h>
#include "business/reader/monoleaf_kosync.h"
#include "sysmgmt/power/policy/power_policy.h"
#include "ui/apps/book/book_nav.h"
#include "ui/apps/book/book_screen_priv.h"
#include "ui/apps/book/reader/book_reader_overlay.h"
#include "ui/common/runtime/lvgl/ui_dispatch.h"
#include "ui/common/drawing/rendering/monoleaf_network_view.h"
#include "ui/common/widgets/screen_common.h"

static constexpr const char* kTag = "KosyncReader";
static constexpr uint32_t kCheckMs = 60u * 1000u;             // background push check while reading
static constexpr uint32_t kOnlinePushGapMs = 60u * 1000u;     // Wi-Fi already on: at most once a minute
static constexpr uint32_t kWakePushGapMs = 15u * 60u * 1000u; // waking Wi-Fi: at most once every 15 minutes

namespace {

struct OpenSync {
    std::string path;
    uint32_t token = 0;
    uint32_t revision = 0; // navigation since pull started (UI thread only)
    int baseline = -1;
    int highest = -1;      // furthest position the server may have from this reading
    bool pulling = false;
    bool retry_pending = false;
    bool retry_used = false;
    bool closing = false;
    bool bookmarks_sent = false;  // handed over as they are now
};
OpenSync s_open;
uint32_t s_revision = 0;
std::string s_last_pushed_path;
int s_last_pushed_permille = -1;
lv_timer_t* s_periodic_timer = nullptr;
uint32_t s_last_push_ms = 0;              // lv_tick of the last push attempt, or of the open
bool s_periodic_paused = false;           // a background push failed: wait for the next open (spares Wi-Fi)
std::atomic<uint32_t> s_push_failed{0};   // open token of the failed push; set by a worker, read on the UI thread
char s_note[96];

struct PullResult {
    std::string path;
    uint32_t token = 0, revision = 0;
    bool ok = false;
    KosyncRemote remote;
};

bool ReaderReady() {
    const auto& st = Book_State();
    return st.reader.session && st.reader.session->IsOpen() && st.reader.content != nullptr &&
           !st.reader.opening.load() && !st.reader.deferred_cleanup && !st.reader.standby_paused &&
           !st.reader.prefs_reopen_pending && !st.reader.layout_again;
}

/** Only where a request was made anyway, so it never wakes Wi-Fi by itself. The server gets what it does not know yet. */
void SendBookmarks() {
    const auto& st = Book_State();
    if (s_open.bookmarks_sent || !KosyncSendsBookmarks(KosyncLoadConfig()) || !st.reader.session ||
        !st.reader.session->IsOpen() || st.reader.session->Info().path != s_open.path) return;
    // The chapter names are known once the book is counted through; a clipping is sent once and keeps what it got.
    if (st.reader.session->StructurePending() && !s_open.closing) return;
    // A record that could not be read is not a book without bookmarks: that would remove them on the server.
    const auto& store = st.reader.session->BookmarkStore();
    if (!store.Error().empty()) return;
    try {
        KosyncSendBookmarks(st.reader.session->DescribeBookmarks(store.Entries()));
        s_open.bookmarks_sent = true;
    } catch (const std::bad_alloc&) {
        ESP_LOGI(kTag, "operation=send_bookmarks result=no_memory");
    }
}

void ApplyPull(void* data) {
    std::unique_ptr<PullResult> result(static_cast<PullResult*>(data));
    auto& st = Book_State();
    if (s_open.closing || s_open.path != result->path || s_open.token != result->token ||
        st.reader.open_token.load() != result->token) return;
    s_open.pulling = false;
    if (!result->ok) {
        // Retry only a readiness failure, not authentication/server errors.
        // Never enable Wi-Fi implicitly or move a book after the user navigated.
        if(result->remote.network_unavailable && !s_open.retry_used &&
           s_revision==result->revision) s_open.retry_pending=true;
        return;
    }
    if (!st.reader.opening.load()) SendBookmarks();
    if(!result->remote.found) return;
    if (result->remote.outdated || result->remote.same_device) {
        ESP_LOGI(kTag, "operation=auto_pull result=kept_local reason=%s remote=%d",
                 result->remote.outdated ? "outdated" : "same_device", result->remote.permille);
        return;
    }
    // An asynchronous response must never move a different book or interrupt
    // navigation already requested by the reader while the network was waking.
    if (!ReaderReady() || st.reader.session->Info().path != result->path ||
        s_revision != result->revision) return;
    if (st.reader.session->ReadingProgressX10() == result->remote.permille) return;
    // Another device's server position is authoritative on an untouched fresh
    // open, even if the user moved backwards there.
    if (RequestReaderNavigation(BookSession::NavigationKind::kProgress, result->remote.permille)) {
        s_open.revision = s_revision; // do not echo an automatic pull back on close
        s_open.baseline = s_open.highest = result->remote.permille;
        KosyncNotePosition(result->path, result->remote.permille, -1);  // a new position: nothing left behind
        HideReadChrome();
        RequestRenderReaderPage();
        const char* from = result->remote.device.empty() ? "another device" : result->remote.device.c_str();
        std::snprintf(s_note, sizeof(s_note), "Synced to %d.%d%% from %s", result->remote.permille / 10,
                      result->remote.permille % 10, from);
        ScreenShowToast(s_note);
        ESP_LOGI(kTag, "operation=auto_pull result=applied permille=%d", result->remote.permille);
    }
}

void StopPeriodicPush() {
    if (s_periodic_timer != nullptr) {
        lv_timer_delete(s_periodic_timer);
        s_periodic_timer = nullptr;
    }
}

/** A failed push must not count as sent, and background pushes stop until the next open. */
void TakePushFailure() {
    const uint32_t failed = s_push_failed.exchange(0);
    if (failed != 0 && failed == s_open.token) {  // not one of a book closed before
        s_last_pushed_permille = -1;
        s_periodic_paused = true;
        ESP_LOGI(kTag, "operation=push result=failed periodic=paused");
    }
}

/** @return true when the open book's position differs from what the server got from this open. */
bool PositionChanged() {
    auto& st = Book_State();
    if (!st.reader.session || !st.reader.session->IsOpen()) return false;
    const std::string& path = st.reader.session->Info().path;
    const int permille = st.reader.session->ReadingProgressX10();
    if (path.empty() || permille < 0 || (path == s_last_pushed_path && permille == s_last_pushed_permille)) return false;
    // An unchanged open must not overwrite the remote position, especially
    // when closing before the GET finishes or after an automatic jump.
    return !(path == s_open.path && (s_open.revision == s_revision || permille == s_open.baseline));
}

void PushCurrent(const char* reason, bool only_if_connected, bool power_off = false) {
    (void)reason;  // log label only
    TakePushFailure();
    if (!PositionChanged()) return;
    auto& st = Book_State();
    const std::string path = st.reader.session->Info().path;
    const int permille = st.reader.session->ReadingProgressX10();
    const int chapter = st.reader.session->Info().format == BookFormat::kEpub ? st.reader.session->ChapterIndex() : -1;
    const uint32_t token = s_open.token;
    s_last_push_ms = lv_tick_get();
    if (s_open.path == path) {
        s_open.highest = std::max(s_open.highest, permille);
        KosyncNotePosition(path, permille, s_open.highest);
    }
    if (KosyncRequestPush(path, permille, chapter, [token](bool ok) { if (!ok) s_push_failed.store(token); },
                          only_if_connected, power_off)) {
        s_last_pushed_path = path;
        s_last_pushed_permille = permille;
        ESP_LOGI(kTag, "operation=push reason=%s permille=%d", reason, permille);
    }
}

void OnPeriodicPush(lv_timer_t*) {
    TakePushFailure();
    if (s_periodic_paused || s_open.closing || !ReaderReady() || !PositionChanged()) return;
    const uint32_t since = lv_tick_elaps(s_last_push_ms);
    if (KosyncNetworkConnected()) {
        if (since >= kOnlinePushGapMs) {
            PushCurrent("online", true);
            SendBookmarks();
        }
    } else if (since >= kWakePushGapMs) {
        PushCurrent("wake", false);
    }
}

bool SchedulePull(const std::string& path,uint32_t token,uint32_t revision) {
    return KosyncRequestPull(path, [path, token, revision](bool ok, const KosyncRemote& remote) {
        auto result = std::unique_ptr<PullResult>(new(std::nothrow) PullResult{path, token, revision, ok, remote});
        if (!result) return;
        auto* raw = result.release();
        if (!ScreenLvAsync(ApplyPull, raw)) delete raw;
    });
}

} // namespace

void MonoleafKosyncOnReaderNavigation() {
    ++s_revision;
    s_open.retry_pending=false;
}

void MonoleafKosyncOnBookmarksChanged() { s_open.bookmarks_sent = false; }

void MonoleafKosyncOnBookOpened() {
    auto& st = Book_State();
    if (!st.reader.session || !st.reader.session->IsOpen()) return;
    const std::string path = st.reader.session->Info().path;
    const uint32_t token = st.reader.open_token.load(), revision = s_revision;
    const int position = st.reader.session->ReadingProgressX10();
    s_open = {path, token, revision, position, position};
    s_last_pushed_path.clear();
    s_last_pushed_permille = -1;
    s_periodic_paused = false;
    s_push_failed.store(0);
    StopPeriodicPush();
}

void MonoleafKosyncAskForPosition() {
    if (s_open.closing || s_open.path.empty() || s_open.token != Book_State().reader.open_token.load()) return;
    PowerPolicy::GetInstance().NotifyBookOpen(true);  // before the pull: its end decides when Wi-Fi may stop
    monoleaf_network::SetOnlineObserver(MonoleafKosyncOnNetworkReady);
    if (SchedulePull(s_open.path, s_open.token, s_open.revision)) {  // sync is on and set up
        s_open.pulling = true;
        s_last_push_ms = lv_tick_get();
        s_periodic_timer = lv_timer_create(OnPeriodicPush, kCheckMs, nullptr);
    }
}

void MonoleafKosyncOnNetworkReady() {
    if(!s_open.retry_pending || s_open.retry_used || s_open.closing) {
        KosyncRetryPushes();
        return;
    }
    const auto& st=Book_State();
    if(st.reader.open_token.load()!=s_open.token || s_revision!=s_open.revision) {
        s_open.retry_pending=false;
        return;
    }
    if(!ReaderReady() || st.reader.session->Info().path!=s_open.path) return;
    s_open.retry_pending=false;
    s_open.retry_used=true;
    ESP_LOGI(kTag,"operation=auto_pull result=retry_network_ready");
    s_open.pulling=SchedulePull(s_open.path,s_open.token,s_open.revision);
}

void MonoleafKosyncOnBookClosing() {
    StopPeriodicPush();
    PowerPolicy::GetInstance().NotifyBookOpen(false);
    if (s_open.pulling) {
        s_open.pulling=false;
        KosyncCancelPull();  // its answer is useless now and would hold up the upload
    }
    s_open.closing=true;
    s_open.retry_pending=false;
    PushCurrent("close", false);
    SendBookmarks();
}

void MonoleafKosyncOnPowerOff() {
    StopPeriodicPush();
    // Runs on the power-off task, whose stack is in PSRAM: reading the settings from flash here restarts the device.
    // Opening the book has loaded them; without them there is nothing to upload with.
    if (!KosyncConfigLoaded()) return;
    PushCurrent("power_off", true, true);
}
