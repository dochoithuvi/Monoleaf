"""Print the newest release tag older than VERSION's build (reads `git ls-remote --tags` from stdin)."""
import re
import sys
from atelier_build_version import build_version


def previous(tags, current):
    key = lambda v: tuple(int(p) for p in v.split("."))
    best = None
    for tag in tags:
        m = re.fullmatch(r"v([0-9]+\.[0-9]+\.[0-9]+)(-atelier-test)?", tag)
        if m and key(m[1]) < key(current) and (best is None or key(m[1]) > key(best[0])):
            best = (m[1], tag)
    return best[1] if best else ""


if __name__ == "__main__":
    tags = [line.split("refs/tags/")[-1].strip() for line in sys.stdin if "refs/tags/" in line]
    print(previous(tags, build_version(sys.argv[1])))
