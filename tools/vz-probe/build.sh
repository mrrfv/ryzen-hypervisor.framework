#!/bin/bash
# Builds vz-probe and ad-hoc signs it with the virtualization entitlement.
#
#   tools/vz-probe/build.sh                 -> build/vz-probe (x86_64)
#   ARCH=arm64 tools/vz-probe/build.sh      -> local compile test on Apple silicon
#   OUT=/some/path tools/vz-probe/build.sh  -> write the binary elsewhere
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO="$(cd "$HERE/../.." && pwd)"

ARCH="${ARCH:-x86_64}"
OUT="${OUT:-$REPO/build/vz-probe}"

case "$ARCH" in
    x86_64|arm64) ;;
    *) echo "build.sh: unsupported ARCH '$ARCH' (use x86_64 or arm64)" >&2; exit 64 ;;
esac

mkdir -p "$(dirname "$OUT")"

swiftc -O -target "$ARCH-apple-macos12" "$HERE/main.swift" -o "$OUT"
codesign --force --sign - --entitlements "$HERE/vz-probe.entitlements" "$OUT"

echo "built $OUT ($ARCH)"
