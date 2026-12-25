#!/usr/bin/env python3
"""Render both hosted installer entry pages from one template."""
from pathlib import Path
import re
ROOT = Path(__file__).resolve().parents[1]
template = (ROOT / "docs/src/installer.html").read_text(encoding="utf-8")
variants = {"docs/index.html":{"PREVIEW":"./images/monoleaf-interface.webp","TITLE":"Web Installer","PLATFORM":"desktop","OTHER_URL":"./mobile/","DEMO_URL":"./demo/","OTHER_LABEL":"Mobile","USB_CHECKED":"","SERIAL_CHECKED":"checked","SCRIPT":"./mobile/mobile.mjs?v=2.6.7"},"docs/mobile/index.html":{"PREVIEW":"../images/monoleaf-interface.webp","TITLE":"Mobile Installer","PLATFORM":"mobile","OTHER_URL":"../","DEMO_URL":"../demo/","OTHER_LABEL":"Desktop","USB_CHECKED":"checked","SERIAL_CHECKED":"","SCRIPT":"./mobile.mjs?v=2.6.7"}}
for path, values in variants.items():
    page = re.sub(r"@([A-Z_]+)@", lambda match: values[match[1]], template)
    (ROOT / path).write_text(page, encoding="utf-8")
    print("wrote", path)
