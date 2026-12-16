"""Translate public Atelier numbering to monotonic OTA/build numbering."""
import re
import sys

def build_version(public):
    match = re.fullmatch(r"1\.0\.([0-9]+)", public)
    if not match or int(match[1]) < 2 or str(int(match[1])) != match[1]:
        raise ValueError("Expected Atelier version 1.0.2 or later")
    return f"1.0.{int(match[1]) + 19}"

if __name__ == "__main__":
    print(build_version(sys.argv[1]))
