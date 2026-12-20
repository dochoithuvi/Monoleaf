#!/usr/bin/env bash
# Build Monoleaf locally using a clean vendor checkout and a separate build copy.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORKSPACE="${MONOLEAF_BUILD_ROOT:-$HOME/Documents/Projects/monoleaf-local-build}"
mkdir -p "$WORKSPACE"
WORKSPACE="$(cd "$WORKSPACE" && pwd)"
VENDOR_FW="${MONOLEAF_VENDOR_FW:-$HOME/Documents/Projects/Metalio-E-INK4-Plus}"
FW="$WORKSPACE/fw"
OUT="$WORKSPACE/out"
DESIRED_REV="${MONOLEAF_UPSTREAM_COMMIT:-}"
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
if [[ ! -d "$VENDOR_FW/.git" ]]; then
  echo "Vendor repository not found at $VENDOR_FW" >&2
  exit 1
fi
if [[ -n "$(git -C "$VENDOR_FW" status --porcelain)" ]]; then
  echo "Vendor repository has uncommitted changes; commit or stash them first." >&2
  exit 1
fi

SOURCE_REV="$DESIRED_REV"
if [[ -z "$SOURCE_REV" ]]; then
  SOURCE_REV="$(git -C "$VENDOR_FW" rev-parse HEAD)"
fi
REV_FILE="$WORKSPACE/.source-revision"
if [[ ! -d "$FW/.git" || "$(cat "$REV_FILE" 2>/dev/null || true)" != "$SOURCE_REV" ]]; then
  if [[ "$FW" != "$WORKSPACE/fw" ]]; then
    echo "Refusing unsafe build path: $FW" >&2
    exit 1
  fi
  rm -rf "$FW"
  git clone -q --shared "$VENDOR_FW" "$FW"
  git -C "$FW" checkout -q --force "$SOURCE_REV"
  printf '%s\n' "$SOURCE_REV" > "$REV_FILE"
fi
git -C "$FW" reset -q --hard "$SOURCE_REV"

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
