/**
 * @file src/platform/macos/virtual_display_geometry.h
 * @brief Shared virtual-display geometry calculation.
 */
#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

#include "virtual_display_identity.h"

namespace virtual_display {

  struct geometry_t {
    int stream_width;
    int stream_height;
    int logical_width;
    int logical_height;
    int backing_width;
    int backing_height;
    int refresh_rate;
    double requested_scale;
    double effective_scale;
    bool hidpi;
  };

  /**
   * @brief Normalize an untrusted configuration value to the supported range.
   */
  double normalize_scale(double scale);

  /**
   * @brief Strictly parse a configured scale value.
   * @return The value when finite and within [1.0, 2.0], otherwise nullopt.
   */
  std::optional<double> parse_scale(std::string_view value);

  /**
   * @brief Calculate the display geometry from one client request.
   *
   * The width is the normalization anchor. Height is then derived from the
   * original aspect ratio and normalized once, so the two dimensions cannot
   * independently drift to different aspect ratios.
   */
  std::optional<geometry_t> calculate(int stream_width, int stream_height, int refresh_rate, double scale);

  /**
   * @brief Return a stable product ID for this geometry.
   *
   * Native geometries always share 0x5678 (single identity; resolution and
   * refresh vary by mode, not by device). HiDPI geometries get one
   * deterministic identity per (logical, backing) pair. Refresh rate NEVER
   * participates: it is a mode attribute honored through the mode list.
   * See the PRODUCT-ID DESIGN CONTRACT in virtual_display_geometry.cpp
   * before changing the hash inputs — any change orphans ColorSync records.
   */
  std::uint32_t product_id(const geometry_t &geometry);

  /**
   * @brief Full persistent display identity for one logical display slot.
   *
   * Pure function of (geometry, slot): same inputs always yield the same
   * (vendor, product, serial). See virtual_display_identity.h for the
   * stability contract. Lumen uses slot LUMEN_VD_PRIMARY_SLOT today.
   */
  struct identity_t {
    std::uint32_t vendor_id;
    std::uint32_t product_id;
    std::uint32_t serial_num;
  };

  identity_t identity_for_geometry(const geometry_t &geometry,
                                   std::uint32_t slot = LUMEN_VD_PRIMARY_SLOT);

}  // namespace virtual_display
