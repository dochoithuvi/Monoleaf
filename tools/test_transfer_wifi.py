"""Wi-Fi switched off and on while the transfer page is open, and a network that goes away during a transfer.

Reported on 1.9.0: Wi-Fi was switched on with the transfer page already open. The page never asked for a transfer, so
nothing kept Wi-Fi on and it went off after the usual 30 seconds. The rules of the page and the real code that joins the
network again are compiled and run here; radio, router and page are for the device.
"""
from pathlib import Path
import re
import subprocess
import tempfile

main = Path(__file__).resolve().parents[1] / "overlay/main"
screen = (main / "ui/apps/cloud/cloud_screen.cc").read_text()
setup = (main / "business/network/wifi_setup.cc").read_text()


def body(text, start):
    return text.split(start, 1)[1].split("\n}\n", 1)[0]


# The page asks for the switch in one place, when a tab is opened, and follows it afterwards.
enter = body(screen, "static void EnterCloudMode(int mode) {")
opened = enter.index("s_wifi_watch.Open(")
assert opened < enter.index("SetRadioStatus(mode == kCloudModeAp ?") < enter.index("KickRadio(mode);", opened)
assert "CloudRadioAbandon();" in enter[opened:enter.index("ShowTransferWifiOff();")]
assert "IsUserEnabled" not in body(screen, "static void KickRadio(int mode) {")
poll = body(screen, "static void PollCloudPage() {")
assert poll.index("PollTransferWifi();") < poll.index("PollCloudTransferSession();")
follow = body(screen, "static void PollTransferWifi() {")
assert "EnterCloudMode(st.data.mode);" in follow and "NetworkScreen::CloseTransfer();" in follow
assert "ShowObj(st.chrome.ap_panel, false);" in follow and "ShowObj(st.chrome.wifi_panel, false);" in follow
button = body(screen, "static void OnTurnWifiOn(lv_event_t*) {")
assert button.index("NetworkSwitchBusy") < button.index("NetworkWifiToggle();")
assert screen.count("st.chrome.wifi_on_btn = nullptr;") == 2

# The status bar takes the transfer for what it is, and looking for networks for nothing.
live = (main / "ui/common/drawing/rendering/monoleaf_network_view_live.h").read_text()
assert "in.transfer=link==WifiTransferLink::Online;" in live
stores = re.findall(r"s_transfer_link\.store\(WifiTransferLink::(\w+)\)", setup)
assert stores == ["None", "None", "Online", "None"], stores
connect = body(setup, "static void Connect(WifiSetupSession& session, WifiSetupWork& work) {")
assert connect.index("s_transfer_link.store(WifiTransferLink::None)") < connect.index("esp_wifi_disconnect();")
assert connect.index("WifiTransferStart(") < connect.index("s_transfer_link.store(WifiTransferLink::Online)")
assert "Online" not in body(setup, "static void Scan(WifiSetupSession& session, WifiSetupResult& result) {")
assert "ulTaskNotifyTake(pdTRUE, KeepTransferLink(rejoin_tries));" in setup

rejoin = setup[setup.index("static constexpr int kRejoinTries"):setup.index("struct WifiSetupWork")]
link = setup[setup.index("static std::atomic<WifiTransferLink> s_transfer_link"):setup.index("static const char* UnavailableReason")]
program = r'''
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include "business/transfer/transfer_wifi_watch.h"
#include "business/network/wifi_transfer_link.h"
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
using TickType_t = uint32_t;
constexpr TickType_t portMAX_DELAY = 0xffffffffu;
#define pdMS_TO_TICKS(ms) TickType_t(ms)
struct WifiSetupSession { std::mutex mutex; int* task = nullptr; };
static int notified = 0, joins = 0;
static void xTaskNotifyGive(int*) { ++notified; }
static void esp_wifi_connect() { ++joins; }
@REJOIN@
@LINK@

// The page and the radio around the rules: what is asked for, and what then keeps Wi-Fi on.
struct Page {
    TransferWifiWatch watch;
    bool needs = true, enabled = false, busy = false, held = false, closed_note = false;
    int started = 0, off = 0, switching = 0;
    void Kick() { ++started; held = true; }
    void Open() {
        held = false;
        if (watch.Open(enabled, busy)) Kick();
        else if (!busy) ++off;
    }
    void Poll(int times = 5) {
        while (times--) {
            switch (watch.Step(needs, enabled, busy)) {
                case TransferWifiStep::None: break;
                case TransferWifiStep::ShowOff: ++off; held = false; break;
                case TransferWifiStep::ShowSwitching: ++switching; break;
                case TransferWifiStep::Start: Open(); break;
            }
        }
    }
    void Switch(bool on, bool works = true) {
        busy = true; Poll();
        if (works) enabled = on;
        Poll(); busy = false; Poll();
    }
};

int main() {
    {   // The report: the page is opened with Wi-Fi off, and Wi-Fi is switched on over it.
        Page p; p.Open(); p.Poll(400);
        assert(p.started == 0 && p.off == 1 && !p.held);
        p.Switch(true);
        assert(p.started == 1 && p.held && p.switching == 1 && p.off == 1);
        p.Poll(3000); assert(p.started == 1 && p.held);
        // Off and on during the transfer: it says so, lets go of Wi-Fi, and starts again once.
        p.Switch(false); assert(p.started == 1 && !p.held && p.off == 2);
        p.Switch(true); assert(p.started == 2 && p.held);
        // Leaving for the USB tab, and switching there, starts nothing.
        p.needs = false; p.Poll(); p.Switch(false); p.Switch(true);
        assert(p.started == 2 && p.off == 2);
        p.needs = true; p.Poll(); assert(p.started == 2);
    }
    {   // Opened with Wi-Fi on: nothing is new.
        Page p; p.enabled = true; p.Open(); p.Poll(100);
        assert(p.started == 1 && p.off == 0 && p.switching == 0);
    }
    {   // It could not be switched on: said again, and the button is back.
        Page p; p.Open(); p.Switch(true, false); assert(p.started == 0 && p.off == 2);
        p.Switch(true, false); assert(p.off == 3);
        p.Switch(true); assert(p.started == 1 && p.held);
    }
    {   // It could not be switched off: the switch had ended the transfer all the same.
        Page p; p.enabled = true; p.Open(); p.Switch(false, false); assert(p.started == 2 && p.off == 0);
    }
    {   // Opened while it is being switched on, or off.
        Page p; p.busy = true; p.enabled = true; p.Open(); assert(p.started == 0); p.Poll(); p.busy = false; p.Poll();
        assert(p.started == 1 && p.off == 0);
        Page q; q.busy = true; q.enabled = true; q.Open(); q.Poll(); q.enabled = false; q.busy = false; q.Poll();
        assert(q.started == 0 && q.off == 1);
    }

    WifiSetupSession session; int task = 0; session.task = &task; int tries = 0;
    const auto state = [] { return WifiTransferLinkState(); };
    // Not serving: an event of a first connection or of a scan changes nothing.
    NoteTransferLink(session, true); NoteTransferLink(session, false);
    assert(state() == WifiTransferLink::None && notified == 0 && KeepTransferLink(tries) == portMAX_DELAY && joins == 0);
    // The router goes away: one try at once, then one each time the wait is over; failed tries do not wake the task.
    s_transfer_link = WifiTransferLink::Online;
    assert(KeepTransferLink(tries) == portMAX_DELAY && joins == 0);
    NoteTransferLink(session, false); assert(state() == WifiTransferLink::Rejoining && notified == 1);
    assert(KeepTransferLink(tries) == kRejoinWaitMs && joins == 1);
    NoteTransferLink(session, false); assert(notified == 1);
    assert(KeepTransferLink(tries) == kRejoinWaitMs && joins == 2);
    NoteTransferLink(session, true); assert(state() == WifiTransferLink::Online && notified == 2);
    assert(KeepTransferLink(tries) == portMAX_DELAY && tries == 0 && joins == 2);
    // It never comes back: the tries end, and the status bar no longer calls it a transfer.
    NoteTransferLink(session, false); joins = 0; uint64_t waited = 0;
    for (TickType_t wait; (wait = KeepTransferLink(tries)) != portMAX_DELAY;) waited += wait;
    assert(joins == kRejoinTries && waited == uint64_t(kRejoinTries) * kRejoinWaitMs && state() == WifiTransferLink::None);
    NoteTransferLink(session, true); assert(state() == WifiTransferLink::None);
    // Another network is chosen, or the page is left, while it is being joined again.
    s_transfer_link = WifiTransferLink::Online; NoteTransferLink(session, false); KeepTransferLink(tries);
    s_transfer_link = WifiTransferLink::None; joins = 0;
    assert(KeepTransferLink(tries) == portMAX_DELAY && joins == 0 && tries == 0);
    std::puts("PASS transfer page: Wi-Fi switched on, off, on again and in vain; a network that goes away is joined again");
}
'''.replace("@REJOIN@", rejoin).replace("@LINK@", link)
with tempfile.TemporaryDirectory() as tmp:
    source, exe = Path(tmp) / "test.cc", Path(tmp) / "test"
    source.write_text(program)
    subprocess.run(["g++", "-std=c++20", "-O1", "-Wall", "-Wextra", "-fsanitize=address,undefined", "-I", str(main),
                    str(source), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
