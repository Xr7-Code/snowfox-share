#!/usr/bin/env bash
# ============================================================
#  snowfox-share — uninstall.sh
# ============================================================
set -euo pipefail

BIN_DIR="${SNOWFOX_BIN_DIR:-/usr/local/bin}"

if [[ -f "$BIN_DIR/snowfox-share" ]]; then
    rm -f "$BIN_DIR/snowfox-share"
    echo "Removed $BIN_DIR/snowfox-share"
fi
