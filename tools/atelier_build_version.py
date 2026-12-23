"""Monoleaf version numbering.

From 1.1.0 Monoleaf uses one version everywhere: VERSION, the firmware's
PROJECT_VER (About, OTA comparison), the GitHub tag and the release title.

Legacy: public Atelier 1.0.2-1.0.16 were built as 1.0.21-1.0.35 and tagged
v1.0.N-atelier-test. Devices on those builds only accept "-atelier-test" tags,
so 1.1.0 is published once as v1.1.0-atelier-test (bridge); later releases use
plain vX.Y.Z tags, which firmware 1.1.0 and newer accept.
"""
import re
import sys

BRIDGE = "1.1.0"


def _parts(version):
    match = re.fullmatch(r"([0-9]+)\.([0-9]+)\.([0-9]+)", version)
    if not match or any(str(int(p)) != p for p in match.groups()):
        raise ValueError("Expected a version like 1.1.0")
    return tuple(int(p) for p in match.groups())


def build_version(public):
    major, minor, patch = _parts(public)
    if (major, minor) == (1, 0):
        if patch < 2:
            raise ValueError("Expected Atelier version 1.0.2 or later")
        return f"1.0.{patch + 19}"  # legacy renumbered Atelier test builds
    if (major, minor, patch) < (1, 1, 0):
        raise ValueError("Expected 1.1.0 or later")
    return public


def release_tag(public):
    version = build_version(public)
    if _parts(public)[:2] == (1, 0) or public == BRIDGE:
        return f"v{version}-atelier-test"
    return f"v{version}"


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "--tag":
        print(release_tag(sys.argv[2]))
    else:
        print(build_version(sys.argv[1]))
