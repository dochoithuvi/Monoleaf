#include "monoleaf_network_view.h"
#include <cassert>
#include <cstring>
#include <cstdio>
using namespace monoleaf_network;

static void check(const Inputs& in,Phase p,Indicator i,const char* caption,bool busy=false) {
    const auto v=Resolve(in);
    assert(v.phase==p && v.indicator==i);
    assert(v.enabled==in.enabled && v.cellular==in.cellular && v.failed==in.failed);
    assert(v.Busy()==busy && v.Online()==(p==Phase::Online));
    assert(std::strcmp(Caption(v),caption)==0);
}

int main() {
    Inputs in{};
    check(in,Phase::Off,Indicator::Plane,"Off");
    // Ignore stale connection event bits after radio off.
    in.connected=true;
    check(in,Phase::Off,Indicator::Plane,"Off");
    in.enabling=true;
    check(in,Phase::Enabling,Indicator::Busy,"Turning on",true);
    in.enabling=false; in.enabled=true; in.connected=false; in.scanning=true;
    check(in,Phase::Scanning,Indicator::Busy,"Scanning");
    in.scanning=false; in.connecting=true;
    check(in,Phase::Connecting,Indicator::Busy,"Joining");
    in.connected=true; in.signal=-84;
    check(in,Phase::Online,Indicator::WifiWeak,"Wi-Fi");
    in.signal=-70; check(in,Phase::Online,Indicator::WifiFair,"Wi-Fi");
    in.signal=-60; check(in,Phase::Online,Indicator::Wifi,"Wi-Fi");
    in.signal=-128; check(in,Phase::Online,Indicator::Wifi,"Wi-Fi");
    in.disabling=true;
    check(in,Phase::Disabling,Indicator::Busy,"Turning off",true);
    in.disabling=false; in.paused=true;
    check(in,Phase::Paused,Indicator::WifiOff,"Standby");
    in.paused=false; in.connecting=false; in.connected=false; in.failed=true;
    check(in,Phase::Offline,Indicator::WifiOff,"Offline");
    in.hotspot=true;
    check(in,Phase::Hotspot,Indicator::Hotspot,"Hotspot");
    in.enabled=false;
    check(in,Phase::Hotspot,Indicator::Hotspot,"Hotspot");
    // The home-network transfer has a connection of its own: the usual one is stopped, and paused at most.
    in={}; in.enabled=true; in.transfer=true;
    check(in,Phase::Transfer,Indicator::Wifi,"Transfer");
    in.paused=true; check(in,Phase::Transfer,Indicator::Wifi,"Transfer");
    in.disabling=true; check(in,Phase::Disabling,Indicator::Busy,"Turning off",true);
    in.disabling=false; in.enabled=false; check(in,Phase::Off,Indicator::Plane,"Off");
    in={}; in.enabled=true; in.connecting=true;  // the network is joined again
    check(in,Phase::Connecting,Indicator::Busy,"Joining");
    in={}; in.cellular=true; in.enabled=true; in.connected=true;
    in.signal=7; check(in,Phase::Online,Indicator::CellWeak,"Mobile");
    in.signal=14; check(in,Phase::Online,Indicator::CellFair,"Mobile");
    in.signal=19; check(in,Phase::Online,Indicator::CellGood,"Mobile");
    in.signal=25; check(in,Phase::Online,Indicator::CellStrong,"Mobile");
    in.signal=99; check(in,Phase::Online,Indicator::CellOff,"Mobile");
    in.connected=false; check(in,Phase::Offline,Indicator::CellOff,"Offline");
    std::puts("PASS network presentation: switch, got-IP, RSSI, scan, reconnect, LP pause, hotspot, cellular, failures");
}
