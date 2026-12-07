/**
 * @file src/video_pacing.h
 * @brief Rate selection and packet time slots for large video frames.
 *
 * Ported from Foundation Sunshine (`src/streaming/video_pacing.h`).
 * Pacing exists to keep one frame from leaving as a single line-rate burst
 * (RFC 8085 section 3.1.6). It never becomes a queue of its own: a frame is
 * spread over at most a share of the frame interval, and is not paced when
 * another frame is already waiting behind it.
 */
#pragma once

#include <algorithm>
#include <chrono>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace streaming {

  /// Sustained pacing headroom above target/measured bitrate (>100% prevents pacing slower than the stream).
  constexpr std::uint64_t video_pacing_headroom_percent = 125;

  /// A paced frame is spread over at most this share of the frame interval, whatever its size.
  /// Kept tight (25%) so burst smoothing never injects multi-millisecond arrival jitter.
  constexpr std::uint64_t video_pacing_frame_share_percent = 25;

  /// Target maximum UDP burst size per paced send_batch() call (~32KB balances burst smoothing
  /// against macOS sleep_for() wakeup overhead without 64KB bursts or 10+ sleeps per frame).
  constexpr std::size_t video_pacing_max_burst_bytes = 32 * 1024;

  /// Floor for adaptive low-bitrate spike pacing threshold on loss-prone / active-FEC paths.
  constexpr std::size_t video_pacing_min_adaptive_threshold_bytes = 24 * 1024;

  /// Minimum and maximum burst threshold on confirmed zero-loss paths (e.g. clean Gigabit LAN),
  /// so normal steady frames are sent intact without artificial sleep_for() jitter while
  /// genuinely huge IDR/scene-cut bursts are still gently smoothed.
  constexpr std::size_t video_pacing_clean_path_min_threshold_bytes = 128 * 1024;
  constexpr std::size_t video_pacing_clean_path_max_threshold_bytes = 384 * 1024;

  /**
   * @brief The sustained pacing rate: what a frame of ordinary size is paced at.
   */
  inline std::uint64_t video_pacing_rate_bps(int measured_kbps, int configured_kbps) noexcept {
    const int base_kbps = std::max(measured_kbps, configured_kbps);
    if (base_kbps <= 0) {
      return 0;
    }
    return static_cast<std::uint64_t>(base_kbps) * 1000 * video_pacing_headroom_percent / 100;
  }

  /**
   * @brief Compute the effective frame-size threshold for pacing.
   *
   * - Preserves 0 (pacing disabled).
   * - On confirmed zero-loss paths (loss_free_path == true), raises the threshold to genuine
   *   burst spikes (>= max(configured, 128KB, 2.5x avg_frame_bytes), capped at 384KB) so steady
   *   LAN frames transmit without artificial sleep_for() jitter.
   * - On loss-prone or unconfirmed paths (loss_free_path == false), preserves configured_threshold_bytes
   *   as an upper bound while lowering the threshold at low bitrates so scene-cut/IDR spikes
   *   (>2x average frame size, at least 24KB) are paced instead of bursting into small Wi-Fi queues.
   */
  inline std::size_t video_pacing_effective_threshold_bytes(
    std::size_t configured_threshold_bytes,
    std::uint64_t sustained_bps,
    std::chrono::nanoseconds frame_interval,
    bool loss_free_path = false
  ) noexcept {
    if (configured_threshold_bytes == 0) {
      return 0;
    }
    if (sustained_bps == 0 || frame_interval.count() <= 0) {
      return loss_free_path
               ? std::max(configured_threshold_bytes, video_pacing_clean_path_min_threshold_bytes)
               : configured_threshold_bytes;
    }
    const long double avg_frame_bytes =
      static_cast<long double>(sustained_bps) * static_cast<long double>(frame_interval.count()) / 8.0e9L;

    if (loss_free_path) {
      const long double burst_bytes = avg_frame_bytes * 2.5L;
      const auto burst_u64 = (burst_bytes > 0.0L && burst_bytes < static_cast<long double>(video_pacing_clean_path_max_threshold_bytes))
                               ? static_cast<std::size_t>(burst_bytes + 0.5L)
                               : video_pacing_clean_path_max_threshold_bytes;
      const auto clean_floor = std::max(video_pacing_clean_path_min_threshold_bytes, burst_u64);
      return std::max(configured_threshold_bytes, std::min(clean_floor, video_pacing_clean_path_max_threshold_bytes));
    }

    const long double spike_threshold = avg_frame_bytes * 2.0L;
    if (!(spike_threshold > 0.0L) || spike_threshold >= static_cast<long double>(configured_threshold_bytes)) {
      return configured_threshold_bytes;
    }
    const auto adaptive = std::max<std::size_t>(
      video_pacing_min_adaptive_threshold_bytes,
      static_cast<std::size_t>(spike_threshold + 0.5L)
    );
    return std::min(configured_threshold_bytes, adaptive);
  }

  /**
   * @brief Compute the packet batch size for a paced frame (~32KB chunks).
   */
  inline std::size_t video_pacing_batch_packets(
    std::size_t packet_bytes,
    std::size_t max_batch_packets
  ) noexcept {
    if (max_batch_packets == 0) {
      return 0;
    }
    if (packet_bytes == 0) {
      return max_batch_packets;
    }
    const std::size_t target = std::max<std::size_t>(1, video_pacing_max_burst_bytes / packet_bytes);
    return std::min(max_batch_packets, target);
  }

  /**
   * @brief The rate one frame is paced at: the sustained rate, raised so the frame fits its share of the frame interval.
   */
  inline std::uint64_t video_pacing_frame_rate_bps(
    std::uint64_t sustained_bps,
    std::size_t wire_bytes,
    std::chrono::nanoseconds frame_interval
  ) noexcept {
    if (sustained_bps == 0 || frame_interval.count() <= 0) {
      return 0;
    }
    const long double budget_seconds = static_cast<long double>(frame_interval.count()) * 1e-9L *
                                       static_cast<long double>(video_pacing_frame_share_percent) / 100.0L;
    const auto needed = static_cast<long double>(wire_bytes) * 8.0L / budget_seconds;
    if (!(needed > 0.0L)) {
      return sustained_bps;
    }
    // 2^64 - 2048 is exact in IEEE-754 binary64 and strictly below UINT64_MAX even after +0.5L.
    constexpr long double max_u64_safe = 18446744073709549568.0L;
    if (needed >= max_u64_safe) {
      return std::numeric_limits<std::uint64_t>::max();
    }
    return std::max(sustained_bps, static_cast<std::uint64_t>(needed + 0.5L));
  }

  /// The capture interval of a stream at the given frame rate; zero when unusable, which disables pacing.
  inline std::chrono::nanoseconds video_frame_interval(double frames_per_second) noexcept {
    if (!(frames_per_second > 0.0)) {
      return {};
    }
    const double interval_ns = 1e9 / frames_per_second;
    if (!(interval_ns < 9.0e18)) {
      return {};
    }
    return std::chrono::nanoseconds {static_cast<std::int64_t>(interval_ns)};
  }

  template <class Layout>
  inline std::size_t video_pacing_wire_bytes(const Layout &layout, std::size_t packet_bytes) noexcept {
    std::size_t packets = 0;
    for (std::size_t index = 0; index < layout.count; ++index) {
      packets += static_cast<std::size_t>(layout.blocks[index].data) + static_cast<std::size_t>(layout.blocks[index].parity);
    }
    return packets * packet_bytes;
  }

  inline bool should_pace_video_frame(bool key_frame, std::size_t frame_bytes, std::size_t burst_budget_bytes) noexcept {
    (void) key_frame;
    return burst_budget_bytes != 0 && frame_bytes >= burst_budget_bytes;
  }

  inline std::chrono::nanoseconds video_packet_slot(std::size_t packet_index, std::size_t packet_bytes, std::uint64_t rate_bps) noexcept {
    if (rate_bps == 0 || packet_bytes == 0 || packet_index == 0) {
      return {};
    }
    constexpr std::uint64_t ns_per_byte_second = 8ull * 1'000'000'000ull;
    constexpr auto max_ns = static_cast<std::uint64_t>(INT64_MAX);
#if defined(__SIZEOF_INT128__) && !defined(SUNSHINE_VIDEO_PACING_NO_INT128)
    const auto bytes = static_cast<unsigned __int128>(packet_index) * packet_bytes;
    if (bytes <= UINT64_MAX / ns_per_byte_second) {
      return std::chrono::nanoseconds {
        static_cast<std::int64_t>(std::min(static_cast<std::uint64_t>(bytes) * ns_per_byte_second / rate_bps, max_ns))
      };
    }
    const auto whole = bytes / rate_bps;
    const auto rest = bytes % rate_bps;
    if (whole > max_ns / ns_per_byte_second) {
      return std::chrono::nanoseconds {INT64_MAX};
    }
    const auto ns = static_cast<std::uint64_t>(whole) * ns_per_byte_second +
                    static_cast<std::uint64_t>(rest * ns_per_byte_second / rate_bps);
    return std::chrono::nanoseconds {static_cast<std::int64_t>(std::min(ns, max_ns))};
#else
    if (static_cast<std::uint64_t>(packet_index) <= UINT64_MAX / ns_per_byte_second / packet_bytes) {
      const auto ns = static_cast<std::uint64_t>(packet_index) * packet_bytes * ns_per_byte_second / rate_bps;
      return std::chrono::nanoseconds {static_cast<std::int64_t>(std::min(ns, max_ns))};
    }
    const double ns = static_cast<double>(packet_index) * static_cast<double>(packet_bytes) * 8e9 / static_cast<double>(rate_bps);
    return std::chrono::nanoseconds {ns >= 9.2e18 ? INT64_MAX : static_cast<std::int64_t>(ns)};
#endif
  }

  class video_pacer_t {
  public:
    using clock = std::chrono::steady_clock;

    struct frame_t {
      bool paced = false;
      clock::time_point start {};
      std::uint64_t rate_bps = 0;
      std::chrono::nanoseconds interval {};
    };

    explicit video_pacer_t(clock::time_point now = clock::now()):
        next_frame_start_ {now} {}

    frame_t begin_frame(
      clock::time_point now,
      bool frame_waiting,
      bool large_enough,
      std::uint64_t sustained_bps,
      std::size_t wire_bytes,
      std::chrono::nanoseconds frame_interval
    ) const noexcept {
      frame_t frame;
      frame.start = now;
      frame.interval = frame_interval;
      frame.rate_bps = video_pacing_frame_rate_bps(sustained_bps, wire_bytes, frame_interval);
      frame.paced = large_enough && !frame_waiting && frame.rate_bps != 0;
      if (frame.paced) {
        frame.start = std::max(next_frame_start_, now);
      }
      return frame;
    }

    [[nodiscard]] clock::time_point due(const frame_t &frame, std::size_t packets_sent, std::size_t packet_bytes) const noexcept {
      return frame.start + video_packet_slot(packets_sent, packet_bytes, frame.rate_bps);
    }

    void end_frame(const frame_t &frame, std::size_t packets_sent, std::size_t packet_bytes, clock::time_point now) noexcept {
      if (!frame.paced) {
        next_frame_start_ = now;
        return;
      }
      next_frame_start_ = frame.start + std::min(
        video_packet_slot(packets_sent, packet_bytes, frame.rate_bps),
        frame.interval
      );
    }

    [[nodiscard]] clock::time_point next_frame_start() const noexcept {
      return next_frame_start_;
    }

  private:
    clock::time_point next_frame_start_;
  };

}  // namespace streaming
