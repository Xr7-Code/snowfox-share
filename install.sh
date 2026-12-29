#!/usr/bin/env bash
# ============================================================
#  snowfox-share — install.sh (for SnowFox stash & standalone)
# ============================================================
set -euo pipefail

SRC_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BIN_DIR="${SNOWFOX_BIN_DIR:-/usr/local/bin}"

# 1. Bauen über build.sh
chmod +x "$SRC_DIR/build.sh"
"$SRC_DIR/build.sh"

# 2. Binary installieren -> schaltet `snowfox share` frei
mkdir -p "$BIN_DIR"
install -m 0755 "$SRC_DIR/snowfox-share" "$BIN_DIR/snowfox-share"
echo "Installed binary: $BIN_DIR/snowfox-share"
echo "Usage: snowfox share <file>"
