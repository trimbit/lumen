#!/bin/bash
set -euo pipefail
#
# One-time migration/repair for ColorSync data leaked by pre-fix Lumen builds
# (serialNum = arc4random(): one new display identity per connection).
#
# THIS IS NOT A RUNTIME WORKAROUND. Never run it from Lumen itself and never
# on every launch. Run once by hand after upgrading to the stable-identity
# build, then delete nothing else.
#
# What it does:
#   1. Backs up /Library/Caches/ColorSync/com.apple.colorsync.devices.
#   2. Lists Sunshine/Lumen ICC profiles in /Library/ColorSync/Profiles/Displays.
#      Files are named "Sunshine Virtual Display-<UUID>.icc", so the
#      Sunshine prefix alone is a safe selector. Nothing else is touched.
#   3. With --delete-profiles, removes ONLY those Sunshine profiles. The
#      current stable identity re-creates its single profile on next connect.
#   4. It does NOT surgically delete Device.mntr.* entries: that cache is a
#      root-owned opaque registry with no documented per-device deletion API,
#      so selective removal would risk corrupting other displays/printers.
#      If the registry itself is already bloated, the script prints the
#      backup + full-cache-reset + reboot recovery flow instead.
#
# Usage:
#   ./scripts/cleanup-legacy-virtual-display-profiles.sh            # list only
#   ./scripts/cleanup-legacy-virtual-display-profiles.sh --delete-profiles
#
# After deleting profiles, stale Device.mntr.* entries for dead identities
# become inert (nothing references them). If Activity Monitor / Displays are
# still slow, do the full cache reset described at the end of this script.

CACHE_FILE="/Library/Caches/ColorSync/com.apple.colorsync.devices"
PROFILE_DIR="/Library/ColorSync/Profiles/Displays"
BACKUP_DIR="$HOME/.local/share/lumen/colorsync-backup-$(date +%Y%m%d%H%M%S)"
DELETE_PROFILES=0

if [ "${1:-}" = "--delete-profiles" ]; then
  DELETE_PROFILES=1
elif [ $# -gt 0 ]; then
  echo "Usage: $0 [--delete-profiles]" >&2
  exit 1
fi

echo "== Legacy Sunshine/Lumen ICC profiles =="
echo "(selector: filename prefix 'Sunshine Virtual Display-'; nothing else matches;"
echo " listing needs no sudo. Backup/deletion below will ask for sudo.)"
PROFILES=( )
while IFS= read -r f; do
  PROFILES+=("$f")
done < <(ls "$PROFILE_DIR"/Sunshine* 2>/dev/null || true)

if [ "${#PROFILES[@]}" -eq 0 ]; then
  echo "No Sunshine profiles found. Nothing to clean."
else
  printf '%s\n' "${PROFILES[@]}"
  echo "Count: ${#PROFILES[@]}"
fi

if [ "$DELETE_PROFILES" -eq 0 ]; then
  echo
  echo "List-only mode. Review the files above, then re-run with --delete-profiles"
  echo "to back up the cache and remove ONLY these Sunshine profiles."
  echo "Your other displays/printers are untouched."
  exit 0
fi

if [ "${#PROFILES[@]}" -eq 0 ]; then
  echo "Nothing to delete."
  exit 0
fi

echo
echo "== Back up the ColorSync device cache before deleting =="
mkdir -p "$BACKUP_DIR"
if sudo cp "$CACHE_FILE" "$BACKUP_DIR/com.apple.colorsync.devices"; then
  echo "Backup: $BACKUP_DIR/com.apple.colorsync.devices"
else
  echo "WARNING: could not back up $CACHE_FILE (sudo declined?). Aborting." >&2
  exit 1
fi
for f in "${PROFILES[@]}"; do
  echo "Deleting: $f"
  sudo rm -f "$f"
done
echo "Done. The stable identity (serial 0x4C554E01) re-creates its single profile on next connect."

echo
echo "== If the registry itself is still bloated =="
echo "Selective Device.mntr.* deletion is intentionally NOT attempted: the cache is a"
echo "root-owned opaque registry with no per-device delete API. To reset it:"
echo "  1. Verify the backup exists: $BACKUP_DIR/com.apple.colorsync.devices"
echo "  2. sudo rm '$CACHE_FILE'"
echo "  3. Reboot macOS (ColorSync/XPC services rebuild the cache from live devices)."
echo "  4. If anything looks wrong, restore: sudo cp '$BACKUP_DIR/com.apple.colorsync.devices' '$CACHE_FILE'"
echo "This reset drops cached entries for ALL devices (they are rebuilt), so prefer it"
echo "only when Activity Monitor / System Settings > Displays remain slow after the"
echo "profile cleanup above."
