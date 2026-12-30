"""Check generated pages keep every required installer control."""
from html.parser import HTMLParser
from pathlib import Path
import re
import subprocess
ROOT = Path(__file__).resolve().parents[1]
js = (ROOT / "docs/mobile/mobile.mjs").read_text()
required = set(re.findall(r'\$\("#([\w-]+)"\)', js))
required.update(["auto","pick","confirm","file","releases","reload","unofficial","cleanConfirm"])
class Page(HTMLParser):
    def __init__(self):
        super().__init__(); self.ids=[]; self.radios={}; self.facebook=False
    def handle_starttag(self,tag,attrs):
        a=dict(attrs)
        if "id" in a:self.ids.append(a["id"])
        if tag=="input" and a.get("type")=="radio":
            self.radios.setdefault(a["name"],[]).append((a["value"],"checked" in a))
        if tag=="a" and a.get("href")=="https://www.facebook.com/thanhcopp/":self.facebook=True
for name,transport in [("docs/index.html","serial"),("docs/mobile/index.html","webusb")]:
    p=Page();p.feed((ROOT/name).read_text())
    assert len(p.ids)==len(set(p.ids)), name
    assert required<=set(p.ids), (name,required-set(p.ids))
    assert {v for v,_ in p.radios["mode"]}=={"keep","full","clean"}
    assert [v for v,c in p.radios["mode"] if c]==["full"]
    assert {v for v,_ in p.radios["transport"]}=={"webusb","serial"}
    assert [v for v,c in p.radios["transport"] if c]==[transport]
    assert p.facebook
    assert 'href="https://discord.gg/wPvtWbF9C"' in (ROOT/name).read_text()
    assert 'shareStats' not in p.ids and 'analyticsConsent' not in p.ids  # no opt-in checkbox since 2026-12-25
    assert p.ids.index('statsNotice') < p.ids.index('auto')
    print("PASS",name)

# Latest version shown up front; a picker limited to the five newest verified releases.
assert 'const PICKABLE=5;' in js and 'catalog.slice(0,PICKABLE)' in js
assert 'const selected=()=>pickable().find(r=>r.tag===pickTag)||catalog[0];' in js
assert 'catalogLoading||!catalog.length' in js
assert 'if(older)firmware.keep=false;' in js  # older releases: Full install only
assert 'expected=catalog.find(' in js # retain manual-image verification against published history
assert 'Internal firmware build' not in js
for name in ('docs/index.html','docs/mobile/index.html'):
    page=(ROOT/name).read_text()
    assert '<strong id="latestInfo">' in page
    assert '<select id="releases" class="latest-release"' in page
    assert 'mobile.mjs?v=2.7.1' in page
    assert '<p id="need"' in page and '<p id="help"' in page and 'id="macAllow" hidden' in page
print('PASS latest version and five-release picker on desktop and mobile')

# Automatic download: CORS-capable mirrors only, with progress and a clear
# message while a just-published release is still being mirrored.
assert 'releases/download' not in js.split('$("#auto").onclick',1)[1].split('$("#pick")',1)[0]
assert 'raw.githubusercontent.com/' in js and 'progressFetch(' in js and 'openManual()' in js
assert 'Automatic download failed. Open Choose a Full BIN manually' not in js
wf=(ROOT/'.github/workflows/mobile-firmware-cache.yml').read_text()
assert 'workflow_run:' in wf and "Monoleaf (Metalio E-Ink 4 Plus)" in wf
print('PASS automatic download mirrors and release-triggered caching')

# The list of ports holds the reader only, and a failed start says what to do next.
assert 'serial.requestPort({filters:[{usbVendorId:READER_USB}]})' in js
subprocess.run(["node", str(ROOT / "tools/test_installer_guide.mjs")], check=True)
