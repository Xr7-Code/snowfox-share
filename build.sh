#!/usr/bin/env bash
# ============================================================
#  snowfox-share — build.sh
#  Builds the binary and, when run as root, installs the few
#  development packages that are needed on common distributions.
# ============================================================
set -euo pipefail

SRC_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SRC_DIR"

need_deps() {
    ! command -v gcc >/dev/null 2>&1 ||
    ! command -v make >/dev/null 2>&1 ||
    ! command -v pkg-config >/dev/null 2>&1 ||
    ! pkg-config --exists libqrencode 2>/dev/null
}

install_deps() {
    if command -v apt-get >/dev/null 2>&1; then
        apt-get update -qq
        apt-get install -y build-essential pkg-config libqrencode-dev
    elif command -v dnf >/dev/null 2>&1; then
        dnf install -y gcc make pkgconf-pkg-config qrencode-devel
    elif command -v pacman >/dev/null 2>&1; then
        pacman -S --needed --noconfirm gcc make pkgconf qrencode
    elif command -v zypper >/dev/null 2>&1; then
        zypper --non-interactive install gcc make pkg-config qrencode-devel
    else
        echo "Unknown package manager — install the libqrencode development files manually." >&2
        return 1
    fi
}

# ── 1. Dependencies ─────────────────────────────────────────
if need_deps; then
    if [[ $EUID -ne 0 ]]; then
        echo "Missing build dependencies. Re-run as root, or install:"
        echo "  Debian/Ubuntu : build-essential pkg-config libqrencode-dev"
        exit 1
    fi
    if [[ -t 0 && "${SNOWFOX_ASSUME_YES:-0}" != "1" ]]; then
        reply=""
        read -rp "Install build dependencies (build-essential, pkg-config, libqrencode)? [y/N] " reply
        case "$reply" in
            [Yy]*) ;;
            *) echo "Aborted by user." >&2; exit 1 ;;
        esac
    fi
    install_deps
fi

# ── 2. Build ────────────────────────────────────────────────
make clean >/dev/null
make -j"$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)"

[[ -x "$SRC_DIR/snowfox-share" ]] || { echo "ERROR: build failed" >&2; exit 1; }
echo "Build complete: $SRC_DIR/snowfox-share"
