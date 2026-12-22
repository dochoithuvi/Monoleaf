/**
 * @file monoleaf_kosync_reader.cc
 * @brief Monoleaf: automatic KOReader pull on book open; push changed positions while reading and on close.
 *
 * Standby turns Wi-Fi off as soon as its screen shows, so a push at standby cannot reach the server. Instead a
 * changed position is pushed every few minutes while a book is open, which also covers the automatic power-off
 * after standby. A failed background push stops further background pushes until the next open.
 */
#include "ui/apps/book/reader/monoleaf_kosync_reader.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <new>
#include <string>
#include <esp_log.h>
#include <lvgl.h>
#include "business/reader/monoleaf_kosync.h"
#include "ui/apps/book/book_nav.h"
#include "ui/apps/book/book_screen_priv.h"
#include "ui/apps/book/reader/book_reader_overlay.h"
#include "ui/common/runtime/lvgl/ui_dispatch.h"
#include "ui/common/drawing/rendering/monoleaf_network_view.h"
#include "ui/common/widgets/screen_common.h"

static constexpr const char* kTag = "KosyncReader";
static constexpr uint32_t kPeriodicPushMs = 5u * 60u * 1000u;  // background push while reading

namespace {

struct OpenSync {
    std::string path;
    uint32_t token = 0;
    uint32_t revision = 0; // navigation since pull started (UI thread only)
    int baseline = -1;
    bool retry_pending = false;
    bool retry_used = false;
    bool closing = false;
};
OpenSync s_open;
uint32_t s_revision = 0;
std::string s_last_pushed_path;
int s_last_pushed_permille = -1;
lv_timer_t* s_periodic_timer = nullptr;
bool s_periodic_paused = false;           // a background push failed: wait for the next open (spares Wi-Fi)
std::atomic<bool> s_push_failed{false};   // set by the network worker, read on the UI thread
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

void ApplyPull(void* data) {
    std::unique_ptr<PullResult> result(static_cast<PullResult*>(data));
    auto& st = Book_State();
    if (s_open.closing || s_open.path != result->path || s_open.token != result->token ||
        st.reader.open_token.load() != result->token) return;
    if (!result->ok) {
        // Retry only a readiness failure, not authentication/server errors.
        // Never enable Wi-Fi implicitly or move a book after the user navigated.
        if(result->remote.network_unavailable && !s_open.retry_used &&
           s_revision==result->revision) s_open.retry_pending=true;
        return;
    }
    if(!result->remote.found) return;
    // An asynchronous response must never move a different book or interrupt
    // navigation already requested by the reader while the network was waking.
    if (!ReaderReady() || st.reader.session->Info().path != result->path ||
        s_revision != result->revision || result->remote.same_device) return;
    if (st.reader.session->ReadingProgressX10() == result->remote.permille) return;
    // Another device's server position is authoritative on an untouched fresh
    // open, even if the user moved backwards there.
    if (RequestReaderNavigation(BookSession::NavigationKind::kProgress, result->remote.permille)) {
        s_open.revision = s_revision; // do not echo an automatic pull back on close
        s_open.baseline = result->remote.permille;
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
    if (s_push_failed.exchange(false)) {
        s_last_pushed_permille = -1;
        s_periodic_paused = true;
        ESP_LOGI(kTag, "operation=push result=failed periodic=paused");
    }
}

void PushCurrent(const char* reason, bool only_if_connected) {
    (void)reason;  // log label only
    TakePushFailure();
    auto& st = Book_State();
    if (!st.reader.session || !st.reader.session->IsOpen()) return;
    const std::string path = st.reader.session->Info().path;
    const int permille = st.reader.session->ReadingProgressX10();
    if (path.empty() || permille < 0 || (path == s_last_pushed_path && permille == s_last_pushed_permille)) return;
    // An unchanged open must not overwrite the remote position, especially
    // when closing before the GET finishes or after an automatic jump.
    if (path == s_open.path && (s_open.revision == s_revision || permille == s_open.baseline)) return;
    const int chapter = st.reader.session->Info().format == BookFormat::kEpub ? st.reader.session->ChapterIndex() : -1;
    if (KosyncRequestPush(path, permille, chapter, [](bool ok) { if (!ok) s_push_failed.store(true); },
                          only_if_connected)) {
        s_last_pushed_path = path;
        s_last_pushed_permille = permille;
        ESP_LOGI(kTag, "operation=push reason=%s permille=%d", reason, permille);
    }
}

void OnPeriodicPush(lv_timer_t*) {
    TakePushFailure();
    if (s_periodic_paused || s_open.closing || !ReaderReady()) return;
    PushCurrent("periodic", false);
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

void MonoleafKosyncOnBookOpened() {
    auto& st = Book_State();
    if (!st.reader.session || !st.reader.session->IsOpen()) return;
    const std::string path = st.reader.session->Info().path;
    const uint32_t token = st.reader.open_token.load(), revision = s_revision;
    s_open = {path, token, revision, st.reader.session->ReadingProgressX10()};
    s_last_pushed_path.clear();
    s_last_pushed_permille = -1;
    s_periodic_paused = false;
    s_push_failed.store(false);
    StopPeriodicPush();
    monoleaf_network::SetOnlineObserver(MonoleafKosyncOnNetworkReady);
    if (SchedulePull(path,token,revision)) {  // sync is on and set up
        s_periodic_timer = lv_timer_create(OnPeriodicPush, kPeriodicPushMs, nullptr);
    }
}

void MonoleafKosyncOnNetworkReady() {
    if(!s_open.retry_pending || s_open.retry_used || s_open.closing) return;
    const auto& st=Book_State();
    if(st.reader.open_token.load()!=s_open.token || s_revision!=s_open.revision) {
        s_open.retry_pending=false;
        return;
    }
    if(!ReaderReady() || st.reader.session->Info().path!=s_open.path) return;
    s_open.retry_pending=false;
    s_open.retry_used=true;
    ESP_LOGI(kTag,"operation=auto_pull result=retry_network_ready");
    SchedulePull(s_open.path,s_open.token,s_open.revision);
}

void MonoleafKosyncOnBookClosing() {
    monoleaf_network::SetOnlineObserver(nullptr);
    StopPeriodicPush();
    s_open.closing=true;
    s_open.retry_pending=false;
    PushCurrent("close", false);
}

void MonoleafKosyncOnPowerOff() {
    StopPeriodicPush();
    PushCurrent("power_off", true);
}
