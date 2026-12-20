#!/usr/bin/env bash
# Build Monoleaf locally with the same ESP-IDF image and upstream firmware as CI.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORKSPACE="${MONOLEAF_BUILD_ROOT:-$HOME/Documents/Projects/monoleaf-local-build}"
mkdir -p "$WORKSPACE"
WORKSPACE="$(cd "$WORKSPACE" && pwd)"
FW="$WORKSPACE/fw"
OUT="$WORKSPACE/out"
UPSTREAM_REPO="https://github.com/CloudZao/Metalio-E-INK4-Plus"
UPSTREAM_COMMIT="72f5531fdd5e9a30fecb3559c438a1bcbcf5b03d"
PROFILE="470-global"
IDF_IMAGE="espressif/idf:v6.1"
BUILD_ID="$(git -C "$ROOT" rev-parse --short HEAD)"

for cmd in docker git python3 g++; do
  command -v "$cmd" >/dev/null 2>&1 || { echo "Missing required command: $cmd" >&2; exit 1; }
done
if ! docker info >/dev/null 2>&1; then
  echo "Docker is not running. Start OrbStack with 'orbctl start'." >&2
  exit 1
fi
if ! docker image inspect "$IDF_IMAGE" >/dev/null 2>&1; then
  docker pull "$IDF_IMAGE"
fi

mkdir -p "$WORKSPACE" "$OUT"
if [[ ! -d "$FW/.git" ]]; then
  git init -q "$FW"
  git -C "$FW" remote add origin "$UPSTREAM_REPO"
fi
if [[ "$(git -C "$FW" rev-parse HEAD 2>/dev/null || true)" != "$UPSTREAM_COMMIT" ]]; then
  git -C "$FW" fetch -q --depth 1 origin "$UPSTREAM_COMMIT"
  git -C "$FW" checkout -q FETCH_HEAD
fi

# Match CI: copy the contents of overlay/ into the firmware root.
cp -a "$ROOT/overlay/." "$FW/"

VER="$(python3 "$ROOT/tools/atelier_build_version.py" "$(cat "$ROOT/VERSION")")"
VER="${VER#v}"
VER="${VER#V}"
if [[ "$OSTYPE" == darwin* ]]; then
  sed -i '' "s/set(PROJECT_VER \"[^\"]*\")/set(PROJECT_VER \"$VER\")/" "$FW/CMakeLists.txt"
else
  sed -i "s/set(PROJECT_VER \"[^\"]*\")/set(PROJECT_VER \"$VER\")/" "$FW/CMakeLists.txt"
fi

python3 "$ROOT/tools/test_hyphenation.py"
python3 "$ROOT/tools/test_font_fallback.py"

docker run --rm \
  -v "$WORKSPACE:/workspace" \
  -v "$ROOT:/monoleaf:ro" \
  "$IDF_IMAGE" bash -lc '
    set -eo pipefail
    python -m pip install -q freetype-py fonttools
    python /monoleaf/tools/build_atelier_fonts.py \
      --base /workspace/fw/main/assets/fonts/font.fontpack \
      --fonts /monoleaf/fonts/atelier \
      --output /workspace/fw/main/assets/fonts/font.fontpack
  '

docker run --rm \
  -e BUILD_ID="$BUILD_ID" \
  -e PROFILE="$PROFILE" \
  -v "$WORKSPACE:/workspace" \
  -v "$ROOT:/monoleaf:ro" \
  "$IDF_IMAGE" bash -lc '
    set -eo pipefail
    source "$IDF_PATH/export.sh" > /dev/null
    python -m pip install -q qoi-conv pillow numpy
    cd /workspace/fw
    python tools/firmware/build_board.py "$PROFILE" reconfigure
    python tools/checks/check_dependencies.py --root . --compile-commands "build/$PROFILE/compile_commands.json"
    python tools/firmware/build_board.py "$PROFILE" 2>&1 | tee /workspace/build.log
    mkdir -p /workspace/out
    cp /workspace/build.log /workspace/out/build.log
    cd "build/$PROFILE"
    python -m esptool --chip esp32s31 merge-bin \
      -o "/workspace/out/monoleaf-full-$BUILD_ID.bin" @flash_args
    cp ./*.bin /workspace/out/
    cp flash_args /workspace/out/
    cp Metalio-E-Ink4-Plus.bin /workspace/out/Monoleaf-app.bin
    cp /workspace/fw/main/assets/fonts/font.fontpack "/workspace/out/monoleaf-fonts-$BUILD_ID.bin"
    if [[ -f rollback-config.txt ]]; then cp rollback-config.txt /workspace/out/; fi
  '

echo "Build complete: $OUT"
echo "Full image: $OUT/monoleaf-full-$BUILD_ID.bin"
