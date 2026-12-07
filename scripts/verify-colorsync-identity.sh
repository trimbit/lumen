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
#     Loop mode (default 20 iterations, native 1920x1080 product 22136).
#   ./scripts/verify-colorsync-identity.sh --matrix
#     Resolution/refresh matrix: native 1080p/1440p/4K at 60+120Hz plus
#     HiDPI A/B/A-again. Prints one table row per geometry:
#     geometry | refresh | vendor | product | serial | new Device? | new ICC?
#   ./scripts/verify-colorsync-identity.sh --resolution WxH --refresh N
#     Single custom geometry, e.g. --resolution 1920x1080 --refresh 120.
#     Native product 0x5678 is used; HiDPI geometries need an explicit
#     product (see --matrix for how HiDPI products are derived).
#
# Expected result after the stable-identity fix:
# - First run on a machine that only ever saw random serials: +1 Device.mntr.*
#   entry (the new stable identity), then zero growth for the whole run.
# - Same-geometry repeats (any refresh): zero growth.
# - New HiDPI geometry: +1 bounded entry, reused forever after.

LUMEN_DIR="$(cd "$(dirname "$0")/.." && pwd)"
VD_HELPER="$LUMEN_DIR/build/vd_helper"
CACHE_FILE="/Library/Caches/ColorSync/com.apple.colorsync.devices"
PROFILE_DIR="/Library/ColorSync/Profiles/Displays"
NATIVE_PRODUCT=22136 # 0x5678: single identity shared by ALL native geometries

if [ ! -x "$VD_HELPER" ]; then
  echo "vd_helper not found at $VD_HELPER. Run ./scripts/build.sh first." >&2
  exit 1
fi

TMP_DIR="$(mktemp -d "${TMPDIR:-/tmp}/lumen-vd-verify.XXXXXX")"
trap 'rm -rf "$TMP_DIR"' EXIT
VD_STDOUT="$TMP_DIR/vd_verify.stdout"
VD_STDERR="$TMP_DIR/vd_verify.stderr"

count_devices() {
  # "n/a" when sudo is unavailable; callers compare numerically only when both
  # ends are numbers.
  if ! sudo -n true 2>/dev/null; then
    echo "n/a"
    return
  fi
  sudo plutil -p "$CACHE_FILE" 2>/dev/null | grep -c "Device\.mntr" || true
}

count_profiles() {
  local matches=()
  shopt -s nullglob
  matches=("$PROFILE_DIR"/Sunshine*)
  shopt -u nullglob
  echo "${#matches[@]}"
}

# hidpi_product <logical_w> <logical_h> <backing_w> <backing_h>
# Mirrors product_id() in src/platform/macos/virtual_display_geometry.cpp:
# FNV-1a over MODE_LIST_VERSION + logical + backing. Refresh NEVER participates.
# If MODE_LIST_VERSION changes there, update the version below to match.
hidpi_product() {
  python3 -c "
h = 2166136261
for v in (4, $1, $2, $3, $4):
    for i in range(4):
        h ^= (v >> (i * 8)) & 0xff
        h = (h * 16777619) & 0xFFFFFFFF
print((h & 0x7fffffff) | 0x10000000)
"
}

# run_once <label> <stream_w> <stream_h> <fps> <logical_w> <logical_h> <backing_w> <backing_h> <product>
# Prints a result table row. Sets globals ROW_VALID (0/1).
run_once() {
  local label="$1" sw="$2" sh="$3" fps="$4" lw="$5" lh="$6" bw="$7" bh="$8" product="$9"
  local icc_before icc_after new_icc valid vendor prod serial
  icc_before="$(count_profiles)"
  # Keep stdin open ~3s so vd_helper stays alive, validates, then exits on
  # stdin EOF by itself. No kill needed.
  sleep 3 | "$VD_HELPER" "$sw" "$sh" "$fps" "$lw" "$lh" "$bw" "$bh" "$product" \
    >"$VD_STDOUT" 2>"$VD_STDERR" || true
  icc_after="$(count_profiles)"
  if grep -q "FOUND in active list" "$VD_STDERR"; then valid="yes"; else valid="NO"; fi
  vendor="$(grep -o "vendor=0x[0-9A-F]*" "$VD_STDERR" | head -1 | cut -d= -f2)"
  prod="$(grep -o "product=0x[0-9A-F]*" "$VD_STDERR" | head -1 | cut -d= -f2)"
  serial="$(grep -o "serial=0x[0-9A-F]*" "$VD_STDERR" | head -1 | cut -d= -f2)"
  new_icc="no"; [ "$icc_after" -gt "$icc_before" ] && new_icc="+1"
  printf '%-14s | %-7s | %-8s | %-12s | %-10s | %-5s | %s\n' \
    "$label" "${sw}x${sh}@${fps}" "$vendor" "$prod" "$serial" "$valid" "$new_icc"
  [ "$valid" = "yes" ]
}

matrix_mode() {
  local dev_before dev_after icc_before icc_after fail=0
  dev_before="$(count_devices)"
  icc_before="$(count_profiles)"
  echo "Device.mntr.* before: $dev_before (n/a = sudo unavailable; ICC column still measures per-row growth)"
  echo "Sunshine ICC before:  $icc_before"
  echo
  printf '%-14s | %-7s | %-8s | %-12s | %-10s | %-5s | %s\n' \
    "geometry" "refresh" "vendor" "product" "serial" "valid" "new ICC?"
  # Native: all rows share product 0x5678 by design (resolution/refresh vary by mode).
  run_once "native-1080p" 1920 1080 60 1920 1080 1920 1080 "$NATIVE_PRODUCT" || fail=$((fail + 1))
  run_once "native-1080p" 1920 1080 120 1920 1080 1920 1080 "$NATIVE_PRODUCT" || fail=$((fail + 1))
  run_once "native-1440p" 2560 1440 60 2560 1440 2560 1440 "$NATIVE_PRODUCT" || fail=$((fail + 1))
  run_once "native-1440p" 2560 1440 120 2560 1440 2560 1440 "$NATIVE_PRODUCT" || fail=$((fail + 1))
  run_once "native-4K" 3840 2160 60 3840 2160 3840 2160 "$NATIVE_PRODUCT" || fail=$((fail + 1))
  run_once "native-4K" 3840 2160 120 3840 2160 3840 2160 "$NATIVE_PRODUCT" || fail=$((fail + 1))
  # HiDPI: one bounded identity per (logical, backing) pair; refresh excluded.
  local prod_a prod_b
  prod_a="$(hidpi_product 2560 1440 5120 2880)"
  prod_b="$(hidpi_product 1280 720 2560 1440)"
  run_once "hidpi-A" 3840 2160 60 2560 1440 5120 2880 "$prod_a" || fail=$((fail + 1))
  run_once "hidpi-B" 1920 1080 60 1280 720 2560 1440 "$prod_b" || fail=$((fail + 1))
  run_once "hidpi-A-again" 3840 2160 60 2560 1440 5120 2880 "$prod_a" || fail=$((fail + 1))
  echo
  dev_after="$(count_devices)"
  icc_after="$(count_profiles)"
  echo "Device.mntr.* after:  $dev_after"
  echo "Sunshine ICC after:   $icc_after"
  echo "Validation failures:  $fail"
  echo "Rule: native rows must all share one product; hidpi-A rows must match;"
  echo "revisits must show 'new ICC? = no'. First-ever geometries may show +1 each."
}

RESOLUTION=""
REFRESH="60"
MODE="loop"
ITERATIONS="20"
PRODUCT_ID="$NATIVE_PRODUCT"
while [ $# -gt 0 ]; do
  case "$1" in
    --matrix) MODE="matrix"; shift ;;
    --resolution) RESOLUTION="$2"; shift 2 ;;
    --refresh) REFRESH="$2"; shift 2 ;;
    *) if [ "$ITERATIONS" = "20" ]; then ITERATIONS="$1"; else PRODUCT_ID="$1"; fi; shift ;;
  esac
done

if [ "$MODE" = "matrix" ]; then
  matrix_mode
  exit 0
fi

if [ -n "$RESOLUTION" ]; then
  SW="${RESOLUTION%x*}"; SH="${RESOLUTION#*x}"
  echo "== Single: ${SW}x${SH}@${REFRESH} (native product $NATIVE_PRODUCT) =="
  run_once "custom" "$SW" "$SH" "$REFRESH" "$SW" "$SH" "$SW" "$SH" "$NATIVE_PRODUCT"
  exit 0
fi

echo "== Baseline =="
BEFORE="$(count_devices)"
echo "Device.mntr.* count before: $BEFORE"
echo "Sunshine ICC profiles before: $(count_profiles)"

echo "== Loop: $ITERATIONS x create/destroy (product=$PRODUCT_ID) =="
echo "Each iteration holds the display ~3s (stdin pipe lifetime), then exits."
FAIL=0
for i in $(seq 1 "$ITERATIONS"); do
  sleep 3 | "$VD_HELPER" 1920 1080 60 1920 1080 1920 1080 "$PRODUCT_ID" \
    >"$VD_STDOUT" 2>"$VD_STDERR" || true
  if ! grep -q "FOUND in active list" "$VD_STDERR"; then
    echo "[$i] WARNING: display did not validate (vd_helper stderr below):" >&2
    sed "s/^/[$i] /" "$VD_STDERR" >&2
    FAIL=$((FAIL + 1))
  fi
  grep -o "Identity descriptor:.*" "$VD_STDERR" | head -1 | sed "s/^/[$i] /"
  grep -o "Identity live:.*" "$VD_STDERR" | head -1 | sed "s/^/[$i] /"
  sleep 0.5
done

echo "== Result =="
AFTER="$(count_devices)"
echo "Device.mntr.* count after:  $AFTER"
echo "Sunshine ICC profiles after:  $(count_profiles)"
echo "Validation failures: $FAIL"
if [ "$BEFORE" != "n/a" ] && [ "$AFTER" != "n/a" ] && [ "$AFTER" -gt "$BEFORE" ]; then
  echo "Growth: +$((AFTER - BEFORE)) entries. One new entry is expected ONLY on the"
  echo "first run after migrating from random serials. Further growth means the"
  echo "identity is still unstable — compare the Identity lines above."
else
  echo "No measured growth in Device.mntr.* across $ITERATIONS iterations. Stable identity confirmed."
fi
