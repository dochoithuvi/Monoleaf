"""Validate the actual 470-global merged image and prepare compatible release assets."""
import hashlib
import pathlib
import re
import sys

FLASH_SIZE = 0x1000000
APP_OFFSET = 0x80000
APP_SIZE = 0x500000
MIN_APP_HEADROOM = 64 * 1024
FONT_OFFSET = 0xAE4000
RESOURCE_OFFSET = 0xA80000

def require(condition, message):
    if not condition:
        raise ValueError(message)

def validate(full, app, version):
    require(re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", version), "invalid version")
    require(FONT_OFFSET + 32 < len(full) <= FLASH_SIZE, "invalid complete image size")
    require(256 < len(app) <= APP_SIZE - MIN_APP_HEADROOM, "OTA application exceeds size budget")
    require(app[0] == 0xE9 and app[12:14] == bytes([32, 0]), "not an ESP32-S31 image")
    require(app[32:36] == bytes.fromhex("3254cdab"), "invalid app descriptor")
    require(app[48:80].split(b"\0", 1)[0] == version.encode(), "version mismatch")
    require(app[80:112].split(b"\0", 1)[0] == b"Metalio-E-Ink4-Plus", "wrong project")
    require(full[APP_OFFSET:APP_OFFSET+len(app)] == app, "full/app mismatch")
    require(full[FONT_OFFSET:FONT_OFFSET+4] == b"EFNT", "missing font pack")
    flash = full.ljust(FLASH_SIZE, b"\xff")
    fonts = hashlib.sha256(flash[FONT_OFFSET:0xFE4000]).hexdigest()
    resources = hashlib.sha256(flash[RESOURCE_OFFSET:FONT_OFFSET]).hexdigest()
    return fonts, resources

def main():
    version, tag, artifact, destination = sys.argv[1:]
    require(tag in (f"v{version}", f"v{version}-atelier-test"), "unexpected release channel")
    out = pathlib.Path(artifact)
    fulls = list(out.glob("monoleaf-full-*.bin"))
    require(len(fulls) == 1, "expected exactly one full image")
    full, app = fulls[0].read_bytes(), (out/"Monoleaf-app.bin").read_bytes()
    fonts, resources = validate(full, app, version)
    dest = pathlib.Path(destination)
    dest.mkdir(exist_ok=True)
    (dest/f"monoleaf-full-{tag}.bin").write_bytes(full)
    (dest/f"Monoleaf-ota-{fonts}-{resources}.bin").write_bytes(app)
    print(f"OTA app: {len(app)} bytes; slot headroom: {APP_SIZE-len(app)} bytes")

if __name__ == "__main__":
    main()
