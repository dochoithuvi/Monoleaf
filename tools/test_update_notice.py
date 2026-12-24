"""The quiet notice of a new release: when it may look, and that it never opens a dialog, Wi-Fi or a download.
Host check only."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1] / "overlay/main"
source = r"""
#include "update_notice.h"
#include <cassert>
using namespace update_notice;
int main() {
    const int64_t now = 1800000000, late = 10 * kSettleUs;
    assert(!Due(0, now, kSettleUs - 1, 0) && Due(0, now, kSettleUs, 0));          // not while starting
    assert(!Due(now - kDay + 1, now, late, 0) && Due(now - kDay, now, late, 0));  // once a day
    assert(Due(now + 5, now, late, 0));                                           // the clock was set back
    assert(Due(now, 0, late, 0) && !Due(now, 0, late, late + 1));                 // no clock: the uptime alone decides
    assert(!Due(0, now, late, late + 1));                                         // waiting after a failure
    // A device left on Home for a day without Internet asks once an hour at most.
    int asked = 0; int64_t wait = 0;
    for (int64_t up = 0; up < kDay * 1000000; up += 5000000) if (Due(0, now, up, wait)) { ++asked; wait = up + kFailedUs; }
    assert(asked <= 24);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    cc, exe = Path(tmp) / "t.cc", Path(tmp) / "t"
    cc.write_text(source)
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", str(root / "sysmgmt/update"), str(cc), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)

update = (root / "sysmgmt/update/firmware_update.cc").read_text()
poll = update[update.index("void FirmwareUpdate::PollNotice("):update.index("bool FirmwareUpdate::CheckVersion()")]
assert "!Board::GetInstance().IsNetworkReady()) return;" in poll and "{}, false);" in poll
assert "Dialog" not in poll and "RequestFromUrl" not in poll
assert "if (!still_needed || !may_connect) { result.status=FirmwareCheckStatus::Deferred; return result; }" in update
assert update.index("!may_connect) {") < update.index("wifi.SetUserEnabled(true)")
home = (root / "ui/home/home_minimal.cc").read_text()
timer = home[home.index("static void OnTimer("):home.index("static constexpr int kKeyCenter")]
assert timer.index("s_quiet.store(false);") < timer.index("s_quiet.store(true);") < timer.index("PollNotice([]{return s_quiet.load();})")
assert "s_quiet.store(false);" in home[home.index("void HomeMinimal_Stop()"):]
assert "PollNotice(" not in (root / "sysmgmt/application.cc").read_text()
page = (root / "ui/apps/settings/settings_about_tab.cc").read_text()
assert "firmware.MarkNoticeOpened();" in page[page.index("void SettingsSoftwareUpdate_Build("):]
print("PASS update notice: once a day, only on Home with Wi-Fi already connected, no dialog or download")
