#!/bin/sh
# Host tests for the OPDS parser; run from the repository root.
set -eu
out="${TMPDIR:-/tmp}/monoleaf-opds-test"
c++ -std=c++17 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I overlay/main tools/test_opds_feed.cc overlay/main/business/reader/monoleaf_opds_feed.cc -o "$out"
"$out"
