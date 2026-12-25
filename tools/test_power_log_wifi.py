"""1.5.8: the charger is kicked only with a charger attached, the system monitor reports once a minute, and Wi-Fi
keeps fewer internal management buffers. Static checks of the overlay copies of upstream files."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1] / "overlay/main"

charger = (ROOT / "boards/common/power/cx25601n/cx25601n.cc").read_text()
loop = charger[charger.index("static void charger_vreg_task("):charger.index("static void unlock_private(")]
assert "if (input_now == 1 && idle && ima < 5 && vbat_below) {" in loop, "kick only with a charger attached"
assert loop.count("kick_recharge(") == 1
# Battery protection is untouched and still runs on every pass, before the kick.
assert loop.index("Battery protect: reason=") < loop.index("kick_recharge(")
assert "have_vbus && vbus == 0 && !chip_charging && ima <= 5" in loop
assert "near_cutoff" in loop and "CX25601N_UV_SHUTDOWN_MV + 200" in loop  # 2 s checks near the cut-off voltage
kick = charger[charger.index("static void kick_recharge("):charger.index("static void charger_vreg_task(")]
assert 'ESP_LOGI(TAG, "recharge' not in kick and kick.count('ESP_LOGD(TAG, "recharge') == 2

monitor = (ROOT / "boards/common/monitor/system_monitor.cc").read_text()
assert "constexpr uint64_t kReportUs = 60000000;" in monitor
assert "if (now_us - prev_us < kReportUs) {" in monitor and "< 3000000" not in monitor
fall = monitor.index("dma_min_now_kb + kDmaFallKb <= dma_min_reported_kb")
assert fall < monitor.index("if (now_us - prev_us < kReportUs) {"), "a DMA fall is reported at once"
assert "FlashCacheGuard display_guard;" in monitor  # the heap walk stays serialised with the panel waveform

board = (ROOT / "boards/metalio-e-ink4-plus/sdkconfig.defaults").read_text()
assert "CONFIG_ESP_WIFI_RX_MGMT_BUF_NUM_DEF=3" in board and "CONFIG_ESP_WIFI_MGMT_SBUF_NUM=16" in board
# Data buffers (Monoleaf Drop speed) and the SDK's static TX requirement are unchanged.
for line in ("CONFIG_ESP_WIFI_DYNAMIC_RX_BUFFER_NUM=32", "CONFIG_ESP_WIFI_STATIC_TX_BUFFER=y",
             "CONFIG_ESP_WIFI_STATIC_TX_BUFFER_NUM=6", "CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP=y"):
    assert line in board, line
assert not (ROOT.parent / "partitions").exists() and not list(ROOT.parent.glob("partitions*.csv"))

executor = (ROOT / "sysmgmt/tasks/task_executor.cc").read_text()
assert "operation=stack worker=%s" in executor
assert "operation=stack task=%s" in (ROOT / "business/transfer/ap_request_worker.cc").read_text()
assert "operation=stack task=transfer_mode" in (ROOT / "business/transfer/transfer_session.cc").read_text()
assert "@@@ALLOC" in monitor and "FirmwareReadAllocationFailures(alloc_failures_now)" in monitor
assert "static constexpr uint32_t kStackBytes = 5120;" in (ROOT / "business/transfer/transfer_session.cc").read_text()
print("PASS 1.5.8 charger kick on input only, quieter monitor, Wi-Fi management buffers")
