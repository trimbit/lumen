/**
 * @file src/platform/macos/virtual_display_identity.h
 * @brief Stable CGVirtualDisplay identity contract (C, usable from ObjC/C/C++).
 *
 * macOS derives the persistent identity of a CGVirtualDisplay from
 * (vendorID, productID, serialNum):
 * - WindowServer remembers per-identity mode/arrangement choices.
 * - ColorSync writes one ICC profile per identity into
 *   /Library/ColorSync/Profiles/Displays and one Device.mntr.* entry per
 *   identity into /Library/Caches/ColorSync/com.apple.colorsync.devices.
 *
 * STABILITY CONTRACT (do not weaken without a migration plan):
 * - vendorID / productID / serialNum MUST be identical across sessions,
 *   process restarts, and macOS reboots for the same logical display.
 * - FORBIDDEN sources: arc4random()/rand(), PID, timestamps, connection
 *   sequence numbers, temporary session IDs, pointer values.
 *   Any of these mints a brand-new "physical monitor" per connection, so
 *   ColorSync entries accumulate unboundedly and queries such as
 *   ColorSyncXPCProfileCacheQuery / ColorSyncDeviceRegistryCopyInfo stall
 *   Activity Monitor, System Settings > Displays, and BetterDisplay.
 * - CGDirectDisplayID (displayID) is a VOLATILE runtime handle. It changes
 *   on every creation by design and MUST NOT be treated as persistent
 *   identity or persisted anywhere.
 *
 * MULTI-DISPLAY NOTE: Lumen currently supports a single concurrent virtual
 * display, so every display uses LUMEN_VD_PRIMARY_SLOT. If concurrent
 * virtual displays are ever added, each stable logical slot MUST map to a
 * distinct stable serial via lumen_vd_serial_for_slot(slot) — same slot
 * after reconnect MUST yield the same serial, still with no randomness.
 */
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Fixed vendor ID stamped on every Lumen virtual display. */
#define LUMEN_VD_VENDOR_ID 0xF0F0u

/**
 * @brief Serial-number base. Slot N maps to (BASE + 1 + N).
 * @details Slot 0 (the only slot used today) yields 0x4C554E01 ("LUN\x01"),
 * the identity already shipped by fix 536d14c. Keeping slot 0 pinned to
 * that value avoids orphaning the ColorSync record created after the fix.
 */
#define LUMEN_VD_SERIAL_BASE 0x4C554E00u

/** Logical slot of the single virtual display Lumen manages today. */
#define LUMEN_VD_PRIMARY_SLOT 0u

/** Maximum logical slot index this scheme supports (base + 1 + slot must not wrap). */
#define LUMEN_VD_MAX_SLOT 0xFEu

/**
 * @brief Map a stable logical display slot to a stable serial number.
 * @param slot Stable logical slot (0 for the primary display). Must be
 *        <= LUMEN_VD_MAX_SLOT. Callers must pass a value that is stable
 *        across reconnects/restarts for the same logical display.
 * @return Deterministic serial number. Pure function of slot: no randomness,
 *         no PID, no clock. Out-of-range slots saturate at the max serial.
 */
static inline uint32_t lumen_vd_serial_for_slot(uint32_t slot) {
  if (slot > LUMEN_VD_MAX_SLOT) {
    slot = LUMEN_VD_MAX_SLOT;
  }
  return LUMEN_VD_SERIAL_BASE + 1u + slot;
}

#ifdef __cplusplus
}
#endif
