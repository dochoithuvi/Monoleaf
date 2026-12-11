#!/usr/bin/env python3
"""Build docs/index.html: the Monoleaf web installer as one self-contained file.

The esptool-js browser bundle (an ES module) is inlined as a classic script that
exposes its exports on window.esptoolJs, so the page also works when opened
straight from disk (file://) without a local web server.
"""
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
bundle = (ROOT / "docs/vendor/esptool-js-0.7.1.bundle.js").read_text(encoding="utf-8")
match = re.search(r"export\s*\{([^}]*)\};?\s*$", bundle)
if not match:
    raise SystemExit("esptool-js bundle: export list not found")
pairs = []
for item in match.group(1).split(","):
    local, _, exported = item.strip().partition(" as ")
    pairs.append(f"{(exported or local).strip()}:{local.strip()}")
script = "(function(){" + bundle[: match.start()] + "window.esptoolJs={" + ",".join(pairs) + "};})();"
script = script.replace("</script", "<\\/script")
template = (ROOT / "docs/src/installer.html").read_text(encoding="utf-8")
assert "/*ESPTOOL_BUNDLE*/" in template
(ROOT / "docs/index.html").write_text(template.replace("/*ESPTOOL_BUNDLE*/", script), encoding="utf-8")
print("wrote docs/index.html")
