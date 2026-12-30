#pragma once

// Presentation-only state. A saved radio preference is not a connection;
// an active SoftAP is not an Internet connection. Compact, allocation-free.
namespace monoleaf_network {
enum class Phase { Unknown, Off, Paused, Offline, Scanning, Connecting, Online, Hotspot, Transfer, Enabling, Disabling };
enum class Indicator { Plane, WifiOff, WifiWeak, WifiFair, Wifi, Hotspot, Busy, CellOff, CellWeak, CellFair, CellGood, CellStrong };
struct Inputs {
    bool cellular=false, enabled=false, enabling=false, disabling=false, failed=false;
    bool transfer=false; // the home-network transfer page can be reached; not an Internet connection for the rest
    bool hotspot=false, paused=false, connected=false, scanning=false, connecting=false;
    int signal=-128;
};
struct View {
    Phase phase=Phase::Unknown;
    Indicator indicator=Indicator::Plane;
    bool cellular=false, enabled=false, failed=false;
    bool Busy() const { return phase==Phase::Enabling || phase==Phase::Disabling; }
    bool Online() const { return phase==Phase::Online; }
};
inline View Resolve(const Inputs& in) {
    View v{};
    v.cellular=in.cellular; v.enabled=in.enabled; v.failed=in.failed;
    const auto offline=in.cellular?Indicator::CellOff:Indicator::WifiOff;
    if(in.enabling || in.disabling) {
        v.phase=in.enabling?Phase::Enabling:Phase::Disabling; v.indicator=Indicator::Busy;
    } else if(!in.cellular && in.hotspot) {
        v.phase=Phase::Hotspot; v.indicator=Indicator::Hotspot;
    } else if(!in.enabled) {
        v.phase=Phase::Off; v.indicator=Indicator::Plane;
    } else if(!in.cellular && in.transfer) {
        v.phase=Phase::Transfer; v.indicator=Indicator::Wifi;
    } else if(in.paused) {
        v.phase=Phase::Paused; v.indicator=offline;
    } else if(in.connected) {
        v.phase=Phase::Online;
        if(in.cellular) {
            v.indicator=in.signal<0 || in.signal>31?Indicator::CellOff:
                in.signal<=9?Indicator::CellWeak:in.signal<=14?Indicator::CellFair:
                in.signal<=19?Indicator::CellGood:Indicator::CellStrong;
        } else {
            // Got-IP is authoritative. A failed RSSI query must not turn
            // a connected device into airplane mode.
            v.indicator=in.signal==-128?Indicator::Wifi:
                in.signal>=-60?Indicator::Wifi:in.signal>=-70?Indicator::WifiFair:Indicator::WifiWeak;
        }
    } else if(in.scanning || in.connecting) {
        v.phase=in.scanning?Phase::Scanning:Phase::Connecting; v.indicator=Indicator::Busy;
    } else {
        v.phase=Phase::Offline; v.indicator=offline;
    }
    return v;
}
// Optional consumer of network readiness, registered by the active UI session.
// All registration and notifications take place under the LVGL lock.
using OnlineObserver = void (*)();
inline OnlineObserver online_observer = nullptr;
inline void SetOnlineObserver(OnlineObserver observer) { online_observer = observer; }
inline void NotifyOnline(const View& v) {
    if (v.Online() && online_observer) online_observer();
}
inline const char* Caption(const View& v) {
    switch(v.phase) {
        case Phase::Off: return "Off";
        case Phase::Paused: return "Standby";
        case Phase::Offline: return "Offline";
        case Phase::Scanning: return "Scanning";
        case Phase::Connecting: return "Joining";
        case Phase::Hotspot: return "Hotspot";
        case Phase::Transfer: return "Transfer";
        case Phase::Enabling: return "Turning on";
        case Phase::Disabling: return "Turning off";
        default: return v.cellular?"Mobile":"Wi-Fi";
    }
}
inline const char* BusyText(const View& v) {
    switch(v.phase) {
        case Phase::Enabling: return v.cellular?"Mobile on...":"Wi-Fi on...";
        case Phase::Disabling: return v.cellular?"Mobile off...":"Wi-Fi off...";
        case Phase::Scanning: return "Scanning...";
        case Phase::Connecting: return v.cellular?"Registering...":"Connecting...";
        case Phase::Hotspot: return "Hotspot";
        default: return nullptr;
    }
}
}  // namespace monoleaf_network

// Called by the status-bar updater under the LVGL lock, with the exact same
// snapshot used to render the status icon. No work when the panel is closed.
void ScreenFrontlightApplyNetworkView(const monoleaf_network::View& view);
