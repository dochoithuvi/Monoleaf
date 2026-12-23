#!/bin/sh
# Builds the overlay's EPD phase loop against the upstream headers and runs
# it with two feeder threads and a simulated panel scan.
# Usage: tools/epd_phase_sim/run.sh <firmware tree with the overlay copied in>
set -e
fw="$1"
here="$(cd "$(dirname "$0")" && pwd)"
epd="$fw/main/boards/common/display/epdiy"
out="$(mktemp -d)"
cc -O2 -g -pthread -I "$here/stub" -I "$fw/main" -I "$epd" "$here/sim.c" -o "$out/epd_phase_sim"
timeout 300 "$out/epd_phase_sim"
