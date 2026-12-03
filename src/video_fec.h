/**
 * @file src/video_fec.h
 * @brief Dynamic and adaptive Forward Error Correction (FEC) controller for video streaming.
 *
 * Incorporates Foundation Sunshine's zero-allocation 10-second peak-loss window,
 * multi-block RS planning, and hysteresis premature-release backoff while preserving
 * Lumen's legacy IDX_LOSS_STATS fallback for clients without 0x5510 negotiation.
 */
#pragma once

// standard includes
#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string_view>

namespace video_fec {
  constexpr int host_preference = -2;
  constexpr int automatic_preference = -1;
  constexpr unsigned max_client_percentage = 100;
  constexpr std::size_t max_rs_shards = 255;
  constexpr std::size_t max_blocks = 4;
  constexpr std::size_t max_data_shards_per_block = 1023;
  constexpr std::size_t max_data_shards_per_frame = max_blocks * max_data_shards_per_block;
  constexpr std::uint32_t max_feedback_data_packets = 1'000'000;
  constexpr double frame_failure_target = 0.001;

  enum class mode_e {
    host,
    automatic,
    fixed,
  };

  struct block_t {
    std::uint16_t data = 0;
    std::uint16_t parity = 0;
    std::uint8_t percentage = 0;
  };

  struct frame_t {
    std::array<block_t, max_blocks> blocks {};
    std::size_t count = 0;
    bool skipped = false;
  };

  /**
   * @brief Strictly parse client FEC preference (-2 = host, -1 = automatic, 0..100 = fixed%).
   */
  std::optional<int> parse_preference(std::string_view text) noexcept;

  std::optional<block_t> plan_block(std::size_t data, unsigned percentage, unsigned minimum_parity);
  std::optional<frame_t> plan(std::size_t data, unsigned percentage, unsigned minimum_parity);

  /**
   * @brief Compute the lowest FEC percentage meeting the frame failure target under RS(255).
   */
  unsigned select_percentage(double loss, std::size_t data_shards, unsigned min_parity, unsigned max_percentage);

  /**
   * @brief Zero-allocation 10-second sliding packet-loss observation window (peak 1s loss rate).
   */
  class loss_window_t {
  public:
    static constexpr std::int64_t duration_ms = 10'000;

    void record(std::uint32_t data, std::uint32_t missing, std::int64_t now_ms);
    [[nodiscard]] std::optional<double> estimate(std::int64_t now_ms) const;
    void clear();

  private:
    struct bucket_t {
      std::int64_t second = -1;
      std::uint64_t data = 0;
      std::uint64_t missing = 0;
    };

    std::array<bucket_t, duration_ms / 1000> buckets_ {};
  };

  /**
   * @brief Per-session thread-safe FEC percentage controller with hysteresis backoff.
   */
  class controller_t {
  public:
    void configure(
      mode_e mode,
      unsigned fixed_pct,
      unsigned host_default_pct,
      bool host_automatic,
      bool fec_summary_negotiated,
      bool allow_loss_stats_fallback,
      std::int64_t now_ms
    );

    /**
     * @brief Apply a runtime preference from 0x5506 (-2, -1, or 0..100).
     */
    bool set_runtime_preference(int value);

    /**
     * @brief Record a Foundation 0x5510 FEC summary packet.
     */
    bool report_fec_summary(std::uint32_t sequence, std::uint32_t data, std::uint32_t missing, std::int64_t now_ms);

    /**
     * @brief Record standard IDX_LOSS_STATS (0x0201) fallback stats when 0x5510 is not negotiated.
     */
    bool report_loss_stats(std::uint32_t lost_packets, std::uint32_t sent_packets, std::int64_t now_ms);

    /**
     * @brief Compute the FEC percentage to apply for a frame with data_shards payload shards.
     */
    [[nodiscard]] unsigned percentage(std::size_t data_shards, unsigned min_parity, std::int64_t now_ms);

    [[nodiscard]] mode_e mode() const;
    [[nodiscard]] unsigned fixed_percentage() const;

  private:
    mutable std::mutex mutex_;
    mode_e mode_ = mode_e::host;
    unsigned fixed_percentage_ = 20;
    unsigned host_default_percentage_ = 20;
    bool host_automatic_ = false;
    bool fec_summary_negotiated_ = false;
    bool allow_loss_stats_fallback_ = false;
    std::uint32_t last_sequence_ = 0;
    std::int64_t last_report_ms_ = -1;
    std::int64_t resume_since_ms_ = -1;
    loss_window_t loss_window_;
    std::int64_t clean_since_ms_ = -1;
    std::int64_t released_ms_ = -1;
    std::int64_t decay_at_ms_ = -1;
    std::int64_t release_delay_ms_ = 0;
    double epoch_loss_ = 0.0;
    double released_loss_ = 0.0;
  };
}  // namespace video_fec
