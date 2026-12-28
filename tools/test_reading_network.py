"""1.7.5: with a book open, Wi-Fi and the fast processor clock end soon after the last network use, although pages are
being turned. Runs the device's own decision code on the host."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1] / "overlay/main"
policy = (ROOT / "sysmgmt/power/policy/power_policy.cc").read_text()
decide = policy[policy.index("static bool NeedHeld("):policy.index("static void RestoreProvisioningUiAsync(")]
decide += policy[policy.index("static PowerPolicyMode EvaluateLocked() {"):policy.index("static int NormalizeNetGraceSec(")]
decide = decide.replace(decide[decide.index("static bool IsWifiBoard() {"):decide.index("static PowerPolicyMode EvaluateLocked()")], "")

code = r'''
#include <cassert>
#include <cstdint>
#include <cstdio>
#include "sysmgmt/power/policy/reading_network.h"
static int64_t now_us = 0;
static int64_t esp_timer_get_time() { return now_us; }
enum class PowerNeed : uint8_t { PhoneCall, BtAudio, AudioSession, LocalMic, OtaDownload, UiKeepNet, UsbVirtualDisk,
    StandbyInhibit, PeripheralReset, ForegroundNetwork, AudioTesting, LocalPlayback, kCount };
enum class PowerPolicyMode : uint8_t { Full, NetActive, AppIdle, StandbyUi };
enum DeviceState { kDeviceStateStarting, kDeviceStateIdle, kDeviceStateAudioTesting, kDeviceStateConnecting,
    kDeviceStateListening, kDeviceStateSpeaking, kDeviceStateUpgrading, kDeviceStateWifiConfiguring, kDeviceStateActivating };
struct StandbyPresentation { static bool IsActive() { return false; } };
static uint8_t power_policy_need_ref[static_cast<int>(PowerNeed::kCount)];
static DeviceState power_policy_device_state = kDeviceStateIdle;
static int64_t power_policy_last_user_activity_us;
static int power_policy_net_grace_sec = 30;
static bool power_policy_standby_wake_exit, power_policy_standby_ui_requested, power_policy_network_stopped_by_policy;
static int64_t PowerPolicyUserIdleToStandbyUs() { return 60 * 1000000LL; }
static int64_t PowerPolicyNetGraceUs() { return power_policy_net_grace_sec * 1000000LL; }
DECIDE
static PowerPolicyMode Look() {  // the policy's look, every second
    const auto mode = EvaluateLocked();
    if (mode == PowerPolicyMode::AppIdle) power_policy_network_stopped_by_policy = true;
    if (mode == PowerPolicyMode::NetActive) power_policy_network_stopped_by_policy = false;
    return mode;
}
static void Hold(PowerNeed need) { ++power_policy_need_ref[static_cast<int>(need)]; Look(); }
static void Drop(PowerNeed need) {
    const bool request = AnyRequestNeedLocked(), hard = NeedsHardNetActiveLocked();
    --power_policy_need_ref[static_cast<int>(need)];
    if (hard && !NeedsHardNetActiveLocked()) power_policy_last_user_activity_us = now_us;
    if (request && !AnyRequestNeedLocked()) s_reading_network.NetworkReleased(now_us);
    Look();
}
/** Read on for a while with a page turn every 10 s. @return seconds with Wi-Fi on. */
static int Read(int seconds) {
    int on = 0;
    for (int i = 0; i < seconds; ++i) {
        if (i % 10 == 0) power_policy_last_user_activity_us = now_us;
        now_us += 1000000;
        on += Look() == PowerPolicyMode::NetActive;
        assert(Look() != PowerPolicyMode::StandbyUi);
    }
    return on;
}
int main() {
    now_us = 100 * 1000000LL;
    power_policy_last_user_activity_us = now_us;
    // Outside a book nothing changes: touches keep Wi-Fi on, and it stops 30 s after the last one.
    assert(Read(300) == 300);
    now_us += 31 * 1000000LL;
    assert(Look() == PowerPolicyMode::AppIdle);
    // A book: the position is fetched for 8 s, then pages are turned for ten minutes.
    s_reading_network.BookOpened(now_us, PowerPolicyNetGraceUs());
    Hold(PowerNeed::OtaDownload);
    assert(Read(8) == 8);
    Drop(PowerNeed::OtaDownload);
    int on = Read(600);
    assert(on >= 4 && on <= 5);
    // Another request later, page turns going on: on again for it, and off again.
    Hold(PowerNeed::OtaDownload);
    assert(Read(3) == 3);
    Drop(PowerNeed::OtaDownload);
    on = Read(600);
    assert(on >= 4 && on <= 5);
    // Requests one after the other do not stop it in between, and one still running keeps it.
    Hold(PowerNeed::OtaDownload); Drop(PowerNeed::OtaDownload);
    assert(Read(2) == 2);
    Hold(PowerNeed::ForegroundNetwork); Hold(PowerNeed::OtaDownload); Drop(PowerNeed::OtaDownload);
    assert(Read(120) == 120);
    Drop(PowerNeed::ForegroundNetwork);
    assert(Read(60) <= 5);
    // No sync at all, Wi-Fi on when the book opens: the usual time from then, not from the last page turn.
    s_reading_network.BookClosed();
    power_policy_network_stopped_by_policy = false;
    power_policy_last_user_activity_us = now_us;
    assert(Look() == PowerPolicyMode::NetActive);
    s_reading_network.BookOpened(now_us, PowerPolicyNetGraceUs());
    on = Read(600);
    assert(on >= 29 && on <= 30);
    // "Never" in Settings is respected, and closing the book brings the ordinary rule back.
    power_policy_net_grace_sec = 0;
    assert(Read(100) == 100);
    power_policy_net_grace_sec = 30;
    s_reading_network.BookClosed();
    assert(Read(100) == 100);
    // A reader left alone still goes to standby.
    s_reading_network.BookOpened(now_us, PowerPolicyNetGraceUs());
    now_us += 61 * 1000000LL;
    assert(Look() == PowerPolicyMode::StandbyUi);
    std::puts("PASS Wi-Fi ends soon after its last use while pages are turned");
}
'''.replace("DECIDE", decide)
with tempfile.TemporaryDirectory() as tmp:
    cc = Path(tmp) / "test.cc"
    cc.write_text(code)
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-fsanitize=address,undefined",
                    f"-I{ROOT}", str(cc), "-o", f"{tmp}/test"], check=True)
    subprocess.run([f"{tmp}/test"], check=True)

release = policy[policy.index("void PowerPolicy::Release("):policy.index("bool PowerPolicy::HasForegroundNetworkWork()")]
assert release.index("request_before = AnyRequestNeedLocked()") < release.index("--ref;") < \
    release.index("s_reading_network.NetworkReleased(") < release.index("PowerPolicyReevaluateLocked();")
reader = (ROOT / "ui/apps/book/reader/monoleaf_kosync_reader.cc").read_text()
opened = reader[reader.index("void MonoleafKosyncOnBookOpened() {"):reader.index("void MonoleafKosyncOnNetworkReady() {")]
assert opened.index("NotifyBookOpen(true)") < opened.index("SchedulePull(")
assert "NotifyBookOpen(false)" in reader[reader.index("void MonoleafKosyncOnBookClosing() {"):]
print("PASS the reader tells the power policy when a book is open")
