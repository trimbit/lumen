/**
 * @file src/hdr_negotiation.h
 * @brief Foundation-Sunshine / MoonlightEnhanced dynamic HDR negotiation and client luminance parsing.
 * @details Pure C++ header-only logic with no platform or framework dependencies so every rule can be
 *          exhaustively unit tested. Matches AlkaidLab/foundation-sunshine and MoonlightEnhanced.app
 *          wire conventions (`x-ss-video[0].dynamicHdrCaps`, `dolbyVisionDirectSurface`,
 *          `dynamicHdrPreference`, `X-SS-Dynamic-HDR`, `X-SS-Dynamic-HDR-Fallback`).
 */
#pragma once

#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string_view>

#include "video.h"

namespace hdr {

  /// Capability bits reported by the client in `x-ss-video[0].dynamicHdrCaps`.
  enum dynamic_hdr_caps_e : std::uint32_t {
    DYNAMIC_HDR_CAPS_NONE = 0,
    DYNAMIC_HDR_CAPS_HDR10_PLUS = 1u << 0,
    DYNAMIC_HDR_CAPS_VIVID_PQ = 1u << 1,
    DYNAMIC_HDR_CAPS_VIVID_HLG = 1u << 2,
    DYNAMIC_HDR_CAPS_DOLBY_VISION_81 = 1u << 3,
    DYNAMIC_HDR_CAPS_DOLBY_VISION_84 = 1u << 4,
  };

  /// Client preference reported in `x-ss-video[0].dynamicHdrPreference`.
  enum class dynamic_hdr_preference_e : std::uint8_t {
    automatic = 0,
    dolby_vision = 1,
    hdr10_plus = 2,
    hdr10_only = 3,
  };

  /// Wire-stable fallback reasons reported in `X-SS-Dynamic-HDR-Fallback`.
  enum class dynamic_hdr_fallback_e : std::uint8_t {
    none,
    codec_unsupported,
    colorspace_unsupported,
    client_caps_missing,
    direct_surface_missing,
    preference,
  };

  /// Parsed dynamic HDR request from RTSP `ANNOUNCE` SDP attributes.
  struct dynamic_hdr_request_t {
    std::uint32_t caps_mask {0};
    bool caps_reported {false};
    bool dolby_vision_direct_surface {false};
    dynamic_hdr_preference_e preference {dynamic_hdr_preference_e::automatic};
  };

  /// Host-side gates known at RTSP `ANNOUNCE` time.
  struct dynamic_hdr_host_gates_t {
    int video_format {0};  ///< 0 = H.264, 1 = HEVC, 2 = AV1
    int dynamic_range_mode {0};  ///< 0 = SDR, 1 = PQ, 2 = HLG
    int chroma_sampling_type {0};  ///< 0 = 4:2:0, 1 = 4:4:4
    bool host_hdr_enabled {true};  ///< False when host config disables HDR capture (e.g. `sdr`)
  };

  /// One-shot session negotiation result returned on `ANNOUNCE 200 OK`.
  struct dynamic_hdr_selection_t {
    video::dynamic_hdr_format_e format {video::dynamic_hdr_format_e::none};
    dynamic_hdr_fallback_e fallback_reason {dynamic_hdr_fallback_e::none};

    [[nodiscard]] constexpr bool dolby_vision_active() const noexcept {
      return video::dynamic_hdr_is_dolby_vision(format);
    }
  };

  /// Validated atomic client display luminance report from `/launch` or `/resume`.
  struct client_brightness_report_t {
    bool reported {false};
    std::uint16_t max_nits {0};
    std::uint16_t min_nits {0};
    std::uint16_t max_average_nits {0};
  };

  namespace detail {
    inline std::optional<std::uint64_t> parse_uint(std::string_view text) noexcept {
      if (text.empty()) {
        return std::nullopt;
      }
      std::uint64_t value = 0;
      const char *begin = text.data();
      const char *end = begin + text.size();
      const auto [pos, ec] = std::from_chars(begin, end, value);
      if (ec != std::errc {} || pos != end) {
        return std::nullopt;
      }
      return value;
    }

    inline bool parse_finite_double(std::string_view text, double &out) noexcept {
      if (text.empty() || text.size() >= 128) {
        return false;
      }
      // Match std::from_chars(..., std::chars_format::general) strictness without requiring
      // floating-point std::from_chars (absent in Xcode 16 / macOS 15 Apple libc++).
      const unsigned char first = static_cast<unsigned char>(text.front());
      if (first <= ' ' || first == '+') {
        return false;
      }
      const std::size_t hex_offset = (first == '-') ? 1 : 0;
      if (text.size() >= hex_offset + 2 && text[hex_offset] == '0' &&
          (text[hex_offset + 1] == 'x' || text[hex_offset + 1] == 'X')) {
        return false;
      }
      if (text.find('\0') != std::string_view::npos) {
        return false;
      }
      char buf[128];
      std::memcpy(buf, text.data(), text.size());
      buf[text.size()] = '\0';
      errno = 0;
      char *end = nullptr;
      const double value = std::strtod(buf, &end);
      if (errno != 0 || end != buf + text.size() || !std::isfinite(value)) {
        return false;
      }
      out = value;
      return true;
    }
  }  // namespace detail

  /**
   * @brief Parse `dynamicHdrCaps`, `dolbyVisionDirectSurface`, and `dynamicHdrPreference`.
   * @details Missing or malformed `caps` leaves `caps_reported = false` (legacy client behavior).
   *          Unknown upper bits are masked off (`& 0x1F`) while preserving `caps_reported = true`.
   */
  [[nodiscard]] inline dynamic_hdr_request_t parse_dynamic_hdr_request(
    std::optional<std::string_view> caps,
    std::optional<std::string_view> dolby_vision_direct_surface,
    std::optional<std::string_view> preference
  ) noexcept {
    dynamic_hdr_request_t request;

    if (caps) {
      if (const auto mask = detail::parse_uint(*caps)) {
        constexpr std::uint64_t known_bits =
          DYNAMIC_HDR_CAPS_HDR10_PLUS |
          DYNAMIC_HDR_CAPS_VIVID_PQ |
          DYNAMIC_HDR_CAPS_VIVID_HLG |
          DYNAMIC_HDR_CAPS_DOLBY_VISION_81 |
          DYNAMIC_HDR_CAPS_DOLBY_VISION_84;
        request.caps_mask = static_cast<std::uint32_t>(*mask & known_bits);
        request.caps_reported = true;
      }
    }

    if (dolby_vision_direct_surface) {
      if (const auto surface = detail::parse_uint(*dolby_vision_direct_surface)) {
        request.dolby_vision_direct_surface = (*surface != 0);
      }
    }

    if (preference) {
      switch (detail::parse_uint(*preference).value_or(0)) {
        case 1:
          request.preference = dynamic_hdr_preference_e::dolby_vision;
          break;
        case 2:
          request.preference = dynamic_hdr_preference_e::hdr10_plus;
          break;
        case 3:
          request.preference = dynamic_hdr_preference_e::hdr10_only;
          break;
        default:
          request.preference = dynamic_hdr_preference_e::automatic;
          break;
      }
    }

    return request;
  }

  /**
   * @brief Negotiate the session dynamic HDR format and optional fallback reason.
   * @details Matches Foundation-Sunshine & MoonlightEnhanced.app selection precedence:
   *          - SDR (`dynamic_range_mode == 0`) or host HDR disabled: `{none, none}`.
   *          - Standard clients that do not report `x-ss-video[0].dynamicHdrCaps` (`caps_reported == false`):
   *            stay on static HDR10 (`{none, none}`) so they do not pay per-frame Metal GPU luminance
   *            analysis overhead for HDR10+ SEI payloads they ignore.
   *          - `automatic` / `dolby_vision`: DV 8.1 (PQ + HEVC + 4:2:0 + direct surface) ->
   *            DV 8.4 (HLG + HEVC + 4:2:0 + 8.4-only + direct surface) -> HDR10+ (PQ + HEVC/AV1 + caps bit) -> none.
   *          - `hdr10_plus`: HDR10+ (PQ + HEVC/AV1 + caps bit) -> none (with `preference` fallback if DV-capable).
   *          - `hdr10_only`: none (with `preference` fallback if DV-capable).
   */
  [[nodiscard]] inline dynamic_hdr_selection_t select_dynamic_hdr(
    const dynamic_hdr_request_t &request,
    const dynamic_hdr_host_gates_t &gates
  ) noexcept {
    if (!gates.host_hdr_enabled || gates.dynamic_range_mode == 0) {
      return {};
    }

    const bool dv_preferred =
      request.preference == dynamic_hdr_preference_e::automatic ||
      request.preference == dynamic_hdr_preference_e::dolby_vision;
    const bool caps_81 = (request.caps_mask & DYNAMIC_HDR_CAPS_DOLBY_VISION_81) != 0;
    const bool caps_84 = (request.caps_mask & DYNAMIC_HDR_CAPS_DOLBY_VISION_84) != 0;
    const bool dv_requested =
      dv_preferred && ((caps_81 || caps_84) || request.preference == dynamic_hdr_preference_e::dolby_vision);

    const bool hdr10_plus_capable =
      request.caps_reported && (request.caps_mask & DYNAMIC_HDR_CAPS_HDR10_PLUS) != 0;
    const bool hdr10_plus_carriable = (gates.video_format == 1 || gates.video_format == 2);

    if (dv_preferred) {
      std::optional<dynamic_hdr_fallback_e> dv_fallback;
      if (gates.video_format != 1) {
        dv_fallback = dynamic_hdr_fallback_e::codec_unsupported;
      } else if (!caps_81 && !caps_84) {
        dv_fallback = dynamic_hdr_fallback_e::client_caps_missing;
      } else if (gates.chroma_sampling_type != 0) {
        // Dolby Vision Profile 8.1/8.4 RPU / Apple dvh1 requires 4:2:0 chroma.
        dv_fallback = dynamic_hdr_fallback_e::colorspace_unsupported;
      } else if (caps_81 && gates.dynamic_range_mode == 1) {
        if (!request.dolby_vision_direct_surface) {
          dv_fallback = dynamic_hdr_fallback_e::direct_surface_missing;
        } else {
          return {video::dynamic_hdr_format_e::dolby_vision_8_1, dynamic_hdr_fallback_e::none};
        }
      } else if (caps_84 && !caps_81 && gates.dynamic_range_mode == 2) {
        if (!request.dolby_vision_direct_surface) {
          dv_fallback = dynamic_hdr_fallback_e::direct_surface_missing;
        } else {
          return {video::dynamic_hdr_format_e::dolby_vision_8_4, dynamic_hdr_fallback_e::none};
        }
      } else {
        dv_fallback = dynamic_hdr_fallback_e::colorspace_unsupported;
      }

      const dynamic_hdr_fallback_e reported = dv_requested ? *dv_fallback : dynamic_hdr_fallback_e::none;

      if (gates.dynamic_range_mode == 1 && hdr10_plus_carriable && hdr10_plus_capable) {
        return {video::dynamic_hdr_format_e::hdr10_plus, reported};
      }
      return {video::dynamic_hdr_format_e::none, reported};
    }

    const dynamic_hdr_fallback_e preference_reason =
      (caps_81 || caps_84) ? dynamic_hdr_fallback_e::preference : dynamic_hdr_fallback_e::none;

    if (request.preference == dynamic_hdr_preference_e::hdr10_only) {
      return {video::dynamic_hdr_format_e::none, preference_reason};
    }

    if (gates.dynamic_range_mode == 1 && hdr10_plus_carriable && hdr10_plus_capable) {
      return {video::dynamic_hdr_format_e::hdr10_plus, preference_reason};
    }
    return {video::dynamic_hdr_format_e::none, preference_reason};
  }

  /**
   * @brief Parse the atomic `/launch` & `/resume` client luminance triad.
   * @details If any field is missing, malformed, out-of-range, or inconsistent
   *          (`min > maxAvg` or `maxAvg > max`), the entire triad is rejected.
   */
  [[nodiscard]] inline client_brightness_report_t parse_client_brightness_triad(
    std::optional<std::string_view> max_brightness,
    std::optional<std::string_view> min_brightness,
    std::optional<std::string_view> max_average_brightness
  ) noexcept {
    if (!max_brightness || !min_brightness || !max_average_brightness) {
      return {};
    }

    double max_val = 0.0;
    double min_val = 0.0;
    double avg_val = 0.0;
    if (!detail::parse_finite_double(*max_brightness, max_val) ||
        !detail::parse_finite_double(*min_brightness, min_val) ||
        !detail::parse_finite_double(*max_average_brightness, avg_val)) {
      return {};
    }

    if (max_val < 1.0 || max_val > 10000.0 ||
        min_val < 0.0 || min_val > 100.0 ||
        avg_val < 1.0 || avg_val > 10000.0 ||
        min_val > avg_val || avg_val > max_val) {
      return {};
    }

    return client_brightness_report_t {
      .reported = true,
      .max_nits = static_cast<std::uint16_t>(std::llround(max_val)),
      .min_nits = static_cast<std::uint16_t>(std::llround(min_val)),
      .max_average_nits = static_cast<std::uint16_t>(std::llround(avg_val)),
    };
  }

  [[nodiscard]] inline constexpr int to_wire(video::dynamic_hdr_format_e format) noexcept {
    return static_cast<int>(format);
  }

  [[nodiscard]] inline constexpr std::string_view to_string(video::dynamic_hdr_format_e format) noexcept {
    switch (format) {
      case video::dynamic_hdr_format_e::none:
        return "none";
      case video::dynamic_hdr_format_e::hdr10_plus:
        return "hdr10_plus";
      case video::dynamic_hdr_format_e::hdr_vivid_pq:
        return "vivid_pq";
      case video::dynamic_hdr_format_e::hdr_vivid_hlg:
        return "vivid_hlg";
      case video::dynamic_hdr_format_e::dolby_vision_8_1:
        return "dolby_vision_profile_81";
      case video::dynamic_hdr_format_e::dolby_vision_8_4:
        return "dolby_vision_profile_84";
    }
    return "unknown";
  }

  [[nodiscard]] inline constexpr std::string_view to_string(dynamic_hdr_fallback_e fallback) noexcept {
    switch (fallback) {
      case dynamic_hdr_fallback_e::none:
        return "";
      case dynamic_hdr_fallback_e::codec_unsupported:
        return "codec_unsupported";
      case dynamic_hdr_fallback_e::colorspace_unsupported:
        return "colorspace_unsupported";
      case dynamic_hdr_fallback_e::client_caps_missing:
        return "client_caps_missing";
      case dynamic_hdr_fallback_e::direct_surface_missing:
        return "direct_surface_missing";
      case dynamic_hdr_fallback_e::preference:
        return "preference";
    }
    return "";
  }

}  // namespace hdr
