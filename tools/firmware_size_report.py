#!/usr/bin/env python3
"""Report actual flash usage from built 470-global files, not source sizes."""
import argparse
import json
import struct
from pathlib import Path

FLASH_SIZE = 16 * 1024 * 1024
ENTRY = struct.Struct("<HBBII16sI")
BASELINE_APP = 4826144  # verified Monoleaf 1.3.4 release

def read_partitions(data):
    result = {}
    for pos in range(0, len(data) - ENTRY.size + 1, ENTRY.size):
        magic, typ, sub, offset, size, name, flags = ENTRY.unpack_from(data, pos)
        if magic in (0xffff, 0xebeb):
            break
        if magic != 0x50aa:
            raise ValueError(f"invalid partition entry at {pos}")
        label = name.split(b"\0", 1)[0].decode("ascii")
        if label in result or not size or offset + size > FLASH_SIZE:
            raise ValueError(f"invalid partition {label}")
        result[label] = {"offset": offset, "capacity": size}
    end = 0
    for p in sorted(result.values(), key=lambda p: p["offset"]):
        if p["offset"] < end:
            raise ValueError("overlapping partitions")
        end = p["offset"] + p["capacity"]
    return result

def report(partitions, images):
    rows = {}
    for name, used in images.items():
        p = partitions[name]
        if used > p["capacity"]:
            raise ValueError(f"{name}: image exceeds partition")
        rows[name] = {**p, "image_bytes": used, "headroom": p["capacity"] - used}
    return rows

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, required=True)
    parser.add_argument("--font", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    b = args.build
    partitions = read_partitions((b / "partition_table/partition-table.bin").read_bytes())
    app = (b / "Metalio-E-Ink4-Plus.bin").stat().st_size
    images = {"ota_0": app, "ota_1": app,
              "resources": (b / "mmap_build/device/resources/resources.bin").stat().st_size,
              "font_data": args.font.stat().st_size}
    rows = report(partitions, images)
    payload = {"flash_bytes": FLASH_SIZE, "baseline_1_3_4_app_bytes": BASELINE_APP,
               "app_delta_vs_1_3_4_bytes": app - BASELINE_APP, "partitions": rows}
    args.output.write_text(json.dumps(payload, indent=2) + "\n")
    print("| Partition | Image bytes | Capacity bytes | Headroom bytes | Free |")
    print("|---|---:|---:|---:|---:|")
    for name, p in rows.items():
        print(f"| {name} | {p['image_bytes']:,} | {p['capacity']:,} | {p['headroom']:,} | {100*p['headroom']/p['capacity']:.2f}% |")
    print(f"\nApp delta vs v1.3.4: {app - BASELINE_APP:+,} bytes.")
    print("\nOTA rows show capacity per slot, not reclaimable storage. OTA_1 is reserved for updates. "
          "Font/resource headroom is partition-specific; do not sum it as app space.")
if __name__ == "__main__":
    main()
