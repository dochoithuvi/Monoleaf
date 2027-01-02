#!/usr/bin/env python3
"""Every source file of the overlay is built: a new one in a folder without a pattern has to be named in CMakeLists.txt.

Host tests name the files they compile, so without this only the linker of the firmware build finds a missing one.
"""
import fnmatch
import re
from pathlib import Path

MAIN = Path(__file__).resolve().parents[1] / "overlay/main"
cmake = "\n".join(line.split("#")[0] for line in (MAIN / "CMakeLists.txt").read_text().splitlines())
named = set(re.findall(r'(?:^|[\s"])(?:\$\{CMAKE_CURRENT_SOURCE_DIR\}/)?([\w./+*-]+\.(?:cc|cpp|c))(?=["\s]|$)', cmake))
patterns = {re.compile(fnmatch.translate(name).replace(".*", "[^/]*")) for name in named if "*" in name}


def built(path):
    return path in named or any(pattern.match(path) for pattern in patterns)


missing = [path for path in sorted(str(p.relative_to(MAIN)) for p in MAIN.rglob("*") if p.suffix in (".c", ".cc", ".cpp"))
           if not built(path)]
assert built("ui/apps/book/new_file.cc") and not built("ui/common/drawing/font/new_file.cc")
print("not named:", missing)
assert not missing
