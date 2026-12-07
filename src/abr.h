/**
 * @file src/abr.h
 * @brief Foundation dynamic parameter protocol helpers and local Adaptive Bitrate (ABR) engine.
 */
#pragma once

// standard includes
#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace dynamic_param {
  constexpr std::uint16_t control_type = 0x5506;
  constexpr std::uint16_t fec_summary_control_type = 0x5510;
  constexpr std::uint32_t bitrate_callback_feature = 0x4000;

  enum class type_e : std::int32_t {
    resolution = 0,
    fps = 1,
    bitrate = 2,
    qp = 3,
    fec_percentage = 4,
  };

  constexpr std::int32_t min_bitrate_kbps = 1000;
  constexpr std::int32_t max_bitrate_kbps = 800000;

  std::array<std::uint8_t, 8> encode_i32_param(type_e type, std::int32_t value);
  bool decode_i32_param(std::string_view payload, std::int32_t &type_out, std::int32_t &value_out);
  std::array<std::uint8_t, 8> encode_bitrate_update(std::int32_t bitrate_kbps);

  /**
   * @brief Compute video encoder bitrate after subtracting FEC, audio, and framing overheads.
   */
  int compute_video_bitrate_kbps(
    int total_bitrate_kbps,
    int fec_percentage,
    int audio_channels,
    bool high_quality_audio,
    int host_max_bitrate_kbps
  );

  /**
   * @brief Compute the initial FEC percentage used for startup video bitrate budgeting.
   */
  int compute_initial_fec_percentage(
    std::optional<int> client_fec_preference,
    int host_fec_percentage,
    bool host_auto_fec
  ) noexcept;

  /**
   * @brief Recompute video encoder bitrate when active FEC percentage changes, keeping total budget intact.
   *
   * Always returns a new video bitrate immediately when FEC increases (to prevent exceeding the
   * total budget) or when FEC drops to 0% (to reclaim released headroom). Ignores 1% downward jitter.
   */
  std::optional<int> compute_fec_rebudget_video_bitrate_kbps(
    int current_total_bitrate_kbps,
    int current_video_bitrate_kbps,
    int active_fec_percentage,
    int last_budget_fec_percentage,
    int audio_channels,
    bool high_quality_audio,
    int host_max_bitrate_kbps
  ) noexcept;
}  // namespace dynamic_param

namespace abr {
  enum class mode_e {
    balanced,
    quality,
    low_latency,
  };

  std::optional<mode_e> parse_mode(std::string_view text);
  std::string_view mode_to_string(mode_e mode);

  struct config_t {
    bool enabled = false;
    int min_bitrate_kbps = 2000;
    int max_bitrate_kbps = 150000;
    mode_e mode = mode_e::balanced;
    /// Client-requested bounds before host ceiling (0 = omitted, -1 = not separately given: fall back to min/max above).
    int client_min_kbps = -1;
    int client_max_kbps = -1;
  };

  struct bitrate_range_t {
    int min_kbps = 0;
    int max_kbps = 0;
    bool operator==(const bitrate_range_t &) const = default;
  };

  struct network_feedback_t {
    double packet_loss = 0.0;
    double rtt_ms = 0.0;
    double decode_fps = 0.0;
    int dropped_frames = 0;
    int current_bitrate_kbps = 0;
  };

  struct action_t {
    int new_bitrate_kbps = 0;
    std::string reason;
  };

  [[nodiscard]] bitrate_range_t range_under_ceiling(
    int client_min_kbps,
    int client_max_kbps,
    int preset_min_kbps,
    int preset_max_kbps,
    int host_max_bitrate_kbps
  );

  /**
   * @brief Compute the session total bitrate to apply after a host ceiling update.
   * When ABR is enabled, follows ABR's clamped current bitrate instead of jumping straight to wanted_kbps.
   */
  [[nodiscard]] int resolve_host_ceiling_target_kbps(
    bool abr_enabled,
    int abr_current_kbps,
    int wanted_kbps,
    int host_max_bitrate_kbps
  );

  void enable(
    const std::string &client_key,
    config_t cfg,
    int initial_bitrate_kbps,
    int host_max_bitrate_kbps
  );

  /**
   * @brief Recompute all enabled ABR sessions' [min, max] ranges and current bitrate under a new host ceiling (0 = none).
   * Restores the client's original range when the ceiling is raised or removed.
   */
  void apply_host_ceiling(int host_max_bitrate_kbps);

  void disable(const std::string &client_key);
  void cleanup(const std::string &client_key);
  [[nodiscard]] bool is_enabled(const std::string &client_key);
  [[nodiscard]] std::optional<bitrate_range_t> current_range(const std::string &client_key);
  [[nodiscard]] int current_bitrate(const std::string &client_key);
  void update_current_bitrate(const std::string &client_key, int bitrate_kbps, int host_max_bitrate_kbps = 0);
  void sync_bitrate(
    const std::string &client_key,
    int bitrate_kbps,
    std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now()
  );

  action_t process_feedback(
    const std::string &client_key,
    const network_feedback_t &raw_feedback,
    std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now()
  );
}  // namespace abr
