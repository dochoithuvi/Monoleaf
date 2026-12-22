"""Wi-Fi background scan back-off and Drop keep-awake (1.5.8 test build)."""
from pathlib import Path

OVERLAY = Path(__file__).resolve().parents[1] / "overlay"
station = (OVERLAY / "components/esp-wifi-connect/wifi_station.cc").read_text()
drop = (OVERLAY / "main/business/transfer/ap_transfer.cc").read_text()
app = (OVERLAY / "main/ui/application_ui.cc").read_text()
hook = (OVERLAY / "main/business/transfer/drop_notice.h").read_text()

# A saved network that is out of range: 10 -> 20 -> 40 s, then stop.
assert "constexpr int kScanGiveUpMisses = 4;" in station
assert "kScanRetryUs << (misses - 1)" in station
# Every place that used to rearm the fixed 10 s retry now asks the back-off,
# except the scan lease, which hands the radio back to Settings.
assert station.count("esp_timer_start_once(timer_handle_,kScanRetryUs)") == 0
assert station.count("esp_timer_start_once(this_->timer_handle_, kScanRetryUs)") == 1  # lease
assert station.count("NextBackgroundScanUs();") == 3
# The status bar stops showing "Scanning..." once the station gave up.
link = station[station.index("bool WifiStation::IsLinkInProgress()"):station.index("bool WifiStation::IsScanning()")]
assert "s_scan_gave_up.load()" in link
# A feature that waits for Wi-Fi, a resume and a new IP start a fresh round.
wait = station[station.index("bool WifiStation::WaitForConnected("):station.index("void WifiStation::HandleScanResult()")]
assert "compare_exchange_strong(gave_up, false)" in wait and "esp_timer_start_once(timer_handle_, 1000)" in wait
assert station.count("ResetBackgroundScan();") == 3
# Retries no longer redraw the status bar each time.
assert "s_scan_misses.load() == 0" in station

# Drop: CPU kept active while frames arrive, each file counts as activity,
# one coalesced notice per batch through a UI hook (business must not include ui/).
assert '#include "ui/' not in drop
frame = drop[drop.index("++session->frames;"):drop.index("++session->frames;") + 80]
assert "DropKeepAwake(false);" in frame
assert drop.count("DropKeepAwake(true);") == 2
assert "esp_timer_start_once(s_drop_notice_timer, 1500000);" in drop
assert "void ApTransferSetReceivedHook(ApTransferReceivedHook hook)" in drop
assert "void ApTransferSetReceivedHook(ApTransferReceivedHook hook);" in hook
assert "ApTransferSetReceivedHook(QueueDropNotice);" in app
assert "ScreenLvAsync(ShowDropNotice, nullptr, true)" in app
print("wifi scan back-off and drop keep-awake ok")
