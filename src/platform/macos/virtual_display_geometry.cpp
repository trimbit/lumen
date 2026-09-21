/**
 * @file src/platform/macos/virtual_display_geometry.cpp
 * @brief Shared virtual-display geometry calculation.
 */
#include "virtual_display_geometry.h"

#include <algorithm>
#include <cerrno>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <string>

namespace virtual_display {
  namespace {
    constexpr double SCALE_EPSILON = 1e-9;
    constexpr double MIN_SCALE = 1.0;
    constexpr double MAX_SCALE = 2.0;
    constexpr std::uint64_t MAX_DISPLAY_DIMENSION = 32768;

    int round_to_even(double value) {
      auto rounded = static_cast<std::int64_t>(std::floor(value / 2.0 + 0.5)) * 2;
      rounded = std::max<std::int64_t>(2, rounded);
      if (rounded > std::numeric_limits<int>::max()) {
        return 0;
      }
      return static_cast<int>(rounded);
    }

    bool safe_dimension(int value) {
      return value > 0 && static_cast<std::uint64_t>(value) <= MAX_DISPLAY_DIMENSION;
    }

    void hash_value(std::uint32_t &hash, std::uint32_t value) {
      // FNV-1a over four bytes keeps the identity deterministic across builds.
      for (int i = 0; i < 4; ++i) {
        hash ^= (value >> (i * 8)) & 0xffu;
        hash *= 16777619u;
      }
    }
  }  // namespace

  double normalize_scale(double scale) {
    if (!std::isfinite(scale) || scale < MIN_SCALE || scale > MAX_SCALE) {
      return MIN_SCALE;
    }
    return scale;
  }

  std::optional<double> parse_scale(std::string_view value) {
    const std::string owned_value {value};
    errno = 0;
    char *end = nullptr;
    const auto parsed = std::strtod(owned_value.c_str(), &end);
    while (end && *end && std::isspace(static_cast<unsigned char>(*end))) {
      ++end;
    }
    if (end == owned_value.c_str() || (end && *end != '\0') || errno == ERANGE ||
        !std::isfinite(parsed) || parsed < MIN_SCALE || parsed > MAX_SCALE) {
      return std::nullopt;
    }
    return parsed;
  }

  std::optional<geometry_t> calculate(int stream_width, int stream_height, int refresh_rate, double scale) {
    if (!safe_dimension(stream_width) || !safe_dimension(stream_height) || refresh_rate <= 0) {
      return std::nullopt;
    }

    const auto normalized_scale = normalize_scale(scale);
    geometry_t geometry {
      stream_width,
      stream_height,
      stream_width,
      stream_height,
      stream_width,
      stream_height,
      refresh_rate,
      normalized_scale,
      1.0,
      false,
    };

    // Native mode is deliberately not made into a 2x framebuffer. This is
    // the compatibility/performance path used when the setting is 1.0.
    if (normalized_scale <= MIN_SCALE + SCALE_EPSILON) {
      return geometry;
    }

    geometry.hidpi = true;
    geometry.logical_width = round_to_even(static_cast<double>(stream_width) / normalized_scale);
    // Derive height from the width anchor and the original aspect ratio.
    geometry.logical_height = round_to_even(
      static_cast<double>(geometry.logical_width) * static_cast<double>(stream_height) / static_cast<double>(stream_width)
    );
    if (!safe_dimension(geometry.logical_width) || !safe_dimension(geometry.logical_height)) {
      return std::nullopt;
    }

    const auto backing_width = static_cast<std::uint64_t>(geometry.logical_width) * 2;
    const auto backing_height = static_cast<std::uint64_t>(geometry.logical_height) * 2;
    if (backing_width > MAX_DISPLAY_DIMENSION || backing_height > MAX_DISPLAY_DIMENSION) {
      return std::nullopt;
    }
    geometry.backing_width = static_cast<int>(backing_width);
    geometry.backing_height = static_cast<int>(backing_height);

    // Rounding can make the two axis ratios differ by a fraction of a pixel.
    // Report the area-preserving effective scale rather than hiding that fact.
    const auto width_scale = static_cast<double>(stream_width) / geometry.logical_width;
    const auto height_scale = static_cast<double>(stream_height) / geometry.logical_height;
    geometry.effective_scale = std::sqrt(width_scale * height_scale);
    return geometry;
  }

  std::uint32_t product_id(const geometry_t &geometry) {
    if (!geometry.hidpi) {
      // Single identity for ALL native geometries. Same-identity recreation
      // restores the remembered mode on macOS 26, but the native 1x
      // CGDisplaySetDisplayMode fallback in vd_helper is reliable, so every
      // native resolution (720p/1080p/1440p/4K) and refresh rate reuses this
      // one device. Verified on Tahoe 26.6.2.
      return 0x5678;
    }

    // One BOUNDED identity per distinct HiDPI (logical, backing) geometry.
    // Same-identity recreation with a different geometry restores the
    // REMEMBERED mode instead of the new preferred mode on macOS 26
    // (verified on Tahoe 26.6.2: recreating identity 0x5678 for 2560x1440
    // after 1920x1080 came up at 1920x1080), and post-hoc HiDPI mode
    // switching is the fragile path vd_helper deliberately avoids as
    // primary. A fresh deterministic identity per geometry has nothing
    // remembered, so WindowServer honors the requested preferred mode on
    // first creation and reuses the same record on every reconnect.
    //
    // PRODUCT-ID DESIGN CONTRACT (changing inputs ORPHANS existing
    // ColorSync records — one new Device.mntr.* + ICC per geometry):
    // - ALLOWED inputs: MODE_LIST_VERSION, logical_width, logical_height,
    //   backing_width, backing_height.
    // - FORBIDDEN inputs: refresh_rate (a mode attribute, not device
    //   identity — 60/90/120Hz must share one device), scale floats,
    //   timestamps, PIDs, random values, session counters, HDR/depth flags.
    //   Refresh is honored through the mode list (verified 60/90/120Hz on
    //   the same identity), never through the identity.
    // - BOUND: at most one persistent identity per canonical HiDPI
    //   (logical, backing) pair. Native geometries always share 0x5678, so
    //   long-term growth is O(distinct HiDPI geometries ever used), and each
    //   is reused forever — never O(connections).
    std::uint32_t hash = 2166136261u;
    // Bump this when the CGVirtualDisplay mode-list construction changes.
    // macOS caches the selected mode by vendor/product, so reusing the old
    // identity could resurrect a stale LoDPI preference. Keep the identity
    // deterministic for a given geometry and mode-list implementation.
    constexpr std::uint32_t MODE_LIST_VERSION = 4;
    hash_value(hash, MODE_LIST_VERSION);
    hash_value(hash, static_cast<std::uint32_t>(geometry.logical_width));
    hash_value(hash, static_cast<std::uint32_t>(geometry.logical_height));
    hash_value(hash, static_cast<std::uint32_t>(geometry.backing_width));
    hash_value(hash, static_cast<std::uint32_t>(geometry.backing_height));

    // Keep the value non-zero and visibly separate from the legacy identity.
    return (hash & 0x7fffffffu) | 0x10000000u;
  }

  identity_t identity_for_geometry(const geometry_t &geometry, std::uint32_t slot) {
    return identity_t {
      LUMEN_VD_VENDOR_ID,
      product_id(geometry),
      lumen_vd_serial_for_slot(slot),
    };
  }

}  // namespace virtual_display
