#pragma once

/**
 * @brief Monoleaf: what the transfer page does when Wi-Fi is switched while the page is open.
 *
 * Hotspot and home-network transfer need the Wi-Fi switch on. The page used to look at it once, when a tab was opened:
 * switched on later, Wi-Fi had no transfer to stay on for and went off again after the usual 30 seconds; switched off
 * and on, the page kept showing a code that no longer worked. Step() is called while the page is open and gives each
 * answer once. No allocation, no I/O; UI task only.
 */
enum class TransferWifiStep {
    None,
    ShowOff,        // Wi-Fi is off: end the transfer, say so and offer to switch it on
    ShowSwitching,  // it is being switched on
    Start,          // it is on: open the tab again
};

struct TransferWifiWatch {
    bool blocked = false;      // the tab waits for Wi-Fi
    bool switching = false;    // blocked, and the page says that Wi-Fi is being switched on
    bool interrupted = false;  // the switch was used while the tab ran: whatever it ends in, the transfer is over

    /** @param busy the switch is still working, in either direction */
    TransferWifiStep Step(bool needs_wifi, bool enabled, bool busy) {
        if (!needs_wifi) {
            *this = {};
            return TransferWifiStep::None;
        }
        if (busy) {
            if (!blocked) {
                interrupted = true;
                return TransferWifiStep::None;
            }
            if (switching) {
                return TransferWifiStep::None;
            }
            switching = true;
            return TransferWifiStep::ShowSwitching;
        }
        if (!enabled) {
            if (blocked && !switching) {
                return TransferWifiStep::None;
            }
            *this = {true, false, false};
            return TransferWifiStep::ShowOff;
        }
        if (!blocked && !interrupted) {
            return TransferWifiStep::None;
        }
        *this = {};
        return TransferWifiStep::Start;
    }

    /** @brief A tab was opened. False: Wi-Fi is off or being switched, and Step() says when to go on. */
    bool Open(bool enabled, bool busy) {
        *this = {!enabled || busy, false, false};
        return !blocked;
    }
};
