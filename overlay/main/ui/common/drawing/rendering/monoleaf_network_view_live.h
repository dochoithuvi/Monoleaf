#pragma once

#include <esp_wifi.h>
#include <wifi_station.h>
#include <font_awesome.h>
#include "boards/common/board/board.h"
#include "boards/common/board/dual_network_board.h"
#include "business/network/network_settings.h"
#include "business/network/wifi_transfer_link.h"
#include "ui/common/drawing/rendering/monoleaf_network_view.h"

namespace monoleaf_network {
inline View ReadView() {
    Inputs in{};
    in.cellular=NetworkSettingsCurrentType()!=NetworkType::WIFI;
    const auto sw=in.cellular?NetworkCellularGetSwitchState():NetworkWifiGetSwitchState();
    in.enabling=sw==NetworkSwitchState::kEnabling;
    in.disabling=sw==NetworkSwitchState::kDisabling;
    in.failed=sw==NetworkSwitchState::kFailed;
    if(in.cellular) {
        in.enabled=NetworkCellularIsEnabled();
        const auto status=Board::GetInstance().GetNetworkStatus();
        in.connected=status.phase==NetworkPhase::Ready;
        in.connecting=status.phase==NetworkPhase::Connecting;
        in.paused=status.phase==NetworkPhase::Disabled;
        in.signal=status.signal;
    } else {
        auto& wifi=WifiStation::GetInstance();
        in.enabled=wifi.IsUserEnabled();
        wifi_mode_t mode=WIFI_MODE_NULL;
        const bool ap_active=esp_wifi_get_mode(&mode)==ESP_OK && (mode&WIFI_MODE_AP)!=0;
        in.paused=wifi.IsLpPaused();
        in.connected=wifi.IsConnected();
        if(in.connected) {
            wifi_ap_record_t ap{};
            if(wifi.TryGetApInfo(ap)) in.signal=ap.rssi;
            // Recheck the event bit: the driver may have stopped while reading RSSI.
            in.connected=wifi.IsConnected();
        }
        in.hotspot=ap_active && (!in.connected || (mode&WIFI_MODE_STA)==0);
        if(!in.connected && in.enabled && !in.paused && !in.hotspot) {
            in.connecting=wifi.IsLinkInProgress();
            in.scanning=in.connecting && wifi.IsScanning();
        }
        const auto link=WifiTransferLinkState();
        in.transfer=link==WifiTransferLink::Online;
        in.connecting=in.connecting || link==WifiTransferLink::Rejoining;
    }
    return Resolve(in);
}
inline const char* Icon(const View& view) {
    switch(view.indicator) {
        case Indicator::Plane: return FONT_AWESOME_PLANE;
        case Indicator::WifiOff: return FONT_AWESOME_WIFI_SLASH;
        case Indicator::WifiWeak: return FONT_AWESOME_WIFI_WEAK;
        case Indicator::WifiFair: return FONT_AWESOME_WIFI_FAIR;
        case Indicator::Wifi: case Indicator::Hotspot: return FONT_AWESOME_WIFI;
        case Indicator::Busy: return FONT_AWESOME_ARROWS_ROTATE;
        case Indicator::CellOff: return FONT_AWESOME_SIGNAL_OFF;
        case Indicator::CellWeak: return FONT_AWESOME_SIGNAL_WEAK;
        case Indicator::CellFair: return FONT_AWESOME_SIGNAL_FAIR;
        case Indicator::CellGood: return FONT_AWESOME_SIGNAL_GOOD;
        case Indicator::CellStrong: return FONT_AWESOME_SIGNAL_STRONG;
    }
    return FONT_AWESOME_PLANE;
}
}  // namespace monoleaf_network
