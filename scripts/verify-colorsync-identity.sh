#!/bin/bash
set -euo pipefail
#
# Real ColorSync Device Registry verification for the stable-identity fix.
#
# ICC file counts in /Library/ColorSync/Profiles/Displays are only a proxy.
# This script measures the authoritative registry:
#   /Library/Caches/ColorSync/com.apple.colorsync.devices  (Device.mntr.*)
# Reading it requires sudo; run this script in a terminal where sudo works
# interactively. It never modifies the cache — read-only.
#
# Usage:
#   ./scripts/build.sh
#   ./scripts/verify-colorsync-identity.sh [iterations] [product_id]
# Defaults: 20 iterations, native 1920x1080 product 22136 (0x5678).
#
# Expected result after the stable-identity fix:
# - First run on a machine that only ever saw random serials: +1 Device.mntr.*
#   entry (the new stable identity), then zero growth for the whole loop.
# - Same-HiDPI-geometry repeats: zero growth. New geometry: +1 bounded entry.

LUMEN_DIR="$(cd "$(dirname "$0")/.." && pwd)"
VD_HELPER="$LUMEN_DIR/build/vd_helper"
CACHE_FILE="/Library/Caches/ColorSync/com.apple.colorsync.devices"
PROFILE_DIR="/Library/ColorSync/Profiles/Displays"
ITERATIONS="${1:-20}"
PRODUCT_ID="${2:-22136}"

if [ ! -x "$VD_HELPER" ]; then
  echo "vd_helper not found at $VD_HELPER. Run ./scripts/build.sh first." >&2
  exit 1
fi

count_devices() {
  sudo plutil -p "$CACHE_FILE" 2>/dev/null | grep -c "Device\.mntr" || true
}

count_profiles() {
  ls "$PROFILE_DIR"/Sunshine* 2>/dev/null | wc -l | tr -d ' '
}

echo "== Baseline =="
BEFORE="$(count_devices)"
echo "Device.mntr.* count before: $BEFORE"
echo "Sunshine ICC profiles before: $(count_profiles)"

echo "== Loop: $ITERATIONS x create/destroy (product=$PRODUCT_ID) =="
echo "Each iteration holds the display ~3s (stdin pipe lifetime), then exits."
FAIL=0
for i in $(seq 1 "$ITERATIONS"); do
  # Keep stdin open for 3s so vd_helper stays alive, validates, then exits
  # on stdin EOF by itself. No kill needed.
  sleep 3 | "$VD_HELPER" 1920 1080 60 1920 1080 1920 1080 "$PRODUCT_ID" \
    >/tmp/vd_verify.stdout 2>/tmp/vd_verify.stderr || true
  if ! grep -q "FOUND in active list" /tmp/vd_verify.stderr; then
    echo "[$i] WARNING: display did not validate; see /tmp/vd_verify.stderr" >&2
    FAIL=$((FAIL + 1))
  fi
  grep -o "Identity descriptor:.*" /tmp/vd_verify.stderr | head -1 | sed "s/^/[$i] /"
  grep -o "Identity live:.*" /tmp/vd_verify.stderr | head -1 | sed "s/^/[$i] /"
  sleep 0.5
done

echo "== Result =="
AFTER="$(count_devices)"
echo "Device.mntr.* count after:  $AFTER"
echo "Sunshine ICC profiles after:  $(count_profiles)"
echo "Validation failures: $FAIL"
if [ "$AFTER" -gt "$BEFORE" ]; then
  echo "Growth: +$((AFTER - BEFORE)) entries. One new entry is expected ONLY on the"
  echo "first run after migrating from random serials. Further growth means the"
  echo "identity is still unstable — compare the Identity lines above."
else
  echo "No growth in Device.mntr.* across $ITERATIONS iterations. Stable identity confirmed."
fi
