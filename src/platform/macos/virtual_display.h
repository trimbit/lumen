/**
 * @file src/platform/macos/virtual_display.h
 * @brief Declarations for CGVirtualDisplay-based virtual display management on macOS.
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stdint.h>

/**
 * @brief Create a virtual display with the specified resolution, refresh rate, and optional HDR/EDR mode.
 * @param stream_width Client stream width in pixels.
 * @param stream_height Client stream height in pixels.
 * @param fps Refresh rate in Hz.
 * @param logical_width Logical desktop width in points.
 * @param logical_height Logical desktop height in points.
 * @param backing_width Retina backing width in pixels.
 * @param backing_height Retina backing height in pixels.
 * @param product_id Stable vendor/product identity for mode preference isolation.
 * @param enable_hdr When true, configure PQ/EDR HDR modes (transferFunction=1, P3 primaries, isReference=YES).
 * @return The CGDirectDisplayID of the created display, or 0 on failure.
 */
uint32_t virtual_display_create(int stream_width, int stream_height, int fps,
                                int logical_width, int logical_height,
                                int backing_width, int backing_height,
                                uint32_t product_id, bool enable_hdr);

/**
 * @brief Resize the active virtual display in-place when possible, falling back to recreation.
 * @return The CGDirectDisplayID of the resized display, or 0 on failure.
 */
uint32_t virtual_display_resize(int stream_width, int stream_height, int fps,
                                int logical_width, int logical_height,
                                int backing_width, int backing_height,
                                uint32_t product_id, bool enable_hdr);

/**
 * @brief Resize the active virtual display in-place when possible, falling back to in-lock recreation.
 * @param out_recreated Optional output set to true when recreation was used instead of in-place resize.
 * @return The CGDirectDisplayID of the resized display, or 0 if inactive or on failure.
 */
uint32_t virtual_display_resize_ex(int stream_width, int stream_height, int fps,
                                   int logical_width, int logical_height,
                                   int backing_width, int backing_height,
                                   uint32_t product_id, bool enable_hdr,
                                   bool *out_recreated);

/**
 * @brief Destroy the currently active virtual display.
 */
void virtual_display_destroy(void);

/**
 * @brief Get the display ID of the currently active virtual display.
 * @return The CGDirectDisplayID, or 0 if no virtual display is active.
 */
uint32_t virtual_display_get_id(void);

/**
 * @brief Get the potential EDR headroom measured by vd_helper for the active virtual display.
 * @return Measured maximumPotentialExtendedDynamicRangeColorComponentValue, or 1.0 when SDR or inactive.
 */
double virtual_display_get_edr_headroom(void);

#ifdef __cplusplus
}
#endif
