#pragma once

#include <atomic>
#include <chrono>
#include <deque>
#include <optional>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace webrtc {
  /// Maximum head-of-line queue age before dropping queued frames and requesting an IDR.
  constexpr std::chrono::milliseconds kWebRtcPacerMaxHeadAge {120};
  /// OOM-guard upper bound on approximate queued video packets in the pacer queue.
  constexpr std::size_t kWebRtcPacerMaxQueuedPackets = 8192;

  /**
   * @brief Determine whether the WebRTC video pacer queue has accumulated sustained backlog.
   *
   * Evaluates the head-of-line packet's real queue age rather than a tight static packet count so
   * freshly-enqueued 2K/4K IDR or scene-cut bursts drain smoothly without self-inflicted drops,
   * while a genuinely stalled sender is still bounded by both head age and an OOM-guard packet cap.
   */
  [[nodiscard]] bool is_pacer_backlog_exceeded(
    std::size_t queued_packets,
    std::chrono::milliseconds head_age,
    std::chrono::milliseconds max_head_age = kWebRtcPacerMaxHeadAge,
    std::size_t max_queued_packets = kWebRtcPacerMaxQueuedPackets
  ) noexcept;

  /// Small frames up to this byte size transmit immediately with zero sleeps.
  constexpr std::size_t kWebRtcPacerUnpacedThresholdBytes = 24 * 1024;
  /// Upper cap on the proportional unpaced threshold (2.0 * avg_frame_bytes) on loss-free paths.
  /// Paired with >64 KB back-to-back wire-ceiling burst spacing, 256 KB keeps steady frames and
  /// mild 4K120/4K60 fluctuations completely unpaced (zero wakeup jitter).
  constexpr std::size_t kWebRtcPacerCleanPathMaxUnpacedBytes = 256 * 1024;
  /// Upper cap on the proportional unpaced threshold (1.25 * avg_frame_bytes) during lossy mode
  /// so steady-state high-bitrate LAN P-frames still transmit with wait=0 while spikes/IDRs pace.
  constexpr std::size_t kWebRtcPacerLossyPathMaxUnpacedBytes = 192 * 1024;
  /// Target burst chunk size (~32 KB, aligned with Moonlight video_pacing.h) for paced frames and large RTX bursts.
  constexpr std::size_t kWebRtcPacerTargetChunkBytes = 32 * 1024;
  /// Hard spread cap for lossy / monster frames; wire-rate ceiling still wins if serialization takes longer.
  constexpr std::chrono::milliseconds kWebRtcPacerMaxFrameSpread {25};
  /// Proportional burst multipliers relative to target video bitrate (no hardcoded WAN floor).
  constexpr std::uint64_t kWebRtcPacerCleanBurstMultiplier = 8;
  constexpr std::uint64_t kWebRtcPacerLossyBurstMultiplier = 5;
  /// Wire-rate ceilings: 900 Mbps clean; lossy scales proportionally clamp(5 * target_bps, 350 Mbps, 750 Mbps)
  /// so 150 Mbps LAN stays 750 Mbps during transient loss while <=60 Mbps WAN/Wi-Fi stays bounded at 350 Mbps.
  constexpr std::uint64_t kWebRtcPacerCleanMaxWireRateBps = 900'000'000ULL;
  constexpr std::uint64_t kWebRtcPacerLossyMaxWireRateBps = 350'000'000ULL;
  constexpr std::uint64_t kWebRtcPacerLossyHighBitrateMaxWireRateBps = 750'000'000ULL;
  /// Bitrate threshold (Kbps) above which lossy non-IDR P-frames cap spread to frame_interval / 2.
  constexpr int kWebRtcPacerLossyNonIdrHalfIntervalMinKbps = 20000;
  /// Upper cap on remaining bytes safe to flush unpaced when preempted by a queued next frame.
  constexpr std::size_t kWebRtcPacerPreemptFlushBytes = 128 * 1024;
  /// Frames or preempted flushes larger than this charge brief wire-ceiling spacing to prevent
  /// back-to-back multi-hundred-KB collisions on 1GbE/Wi-Fi queues (0ms wait at normal frame cadence).
  constexpr std::size_t kWebRtcPacerBurstSpacingThresholdBytes = 64 * 1024;
  /// Maximum wire-ceiling spacing carried out of an unpaced or preempted large burst.
  constexpr std::chrono::microseconds kWebRtcPacerCleanBurstCarryoverCap {1500};
  constexpr std::chrono::microseconds kWebRtcPacerLossyBurstCarryoverCap {3000};
  /// Minimum interval between paced chunks to avoid macOS timer coalescing jitter.
  constexpr std::chrono::microseconds kWebRtcPacerMinChunkInterval {400};
  /// Skip wait_until() when remaining wait is below this threshold (~macOS wakeup overhead).
  constexpr std::chrono::microseconds kWebRtcPacerMinSleepDuration {150};
  /// Warmup duration (0s: start clean until confirmed congestion) and fast post-loss recovery window (2s).
  constexpr std::chrono::seconds kWebRtcPacerCleanWarmupDuration {0};
  constexpr std::chrono::seconds kWebRtcPacerCleanHoldDuration {2};
  /// Congestion hysteresis thresholds before entering lossy pacing mode:
  /// >=2 NACK feedback events within 1.0s, OR a single NACK >=64 seqs, OR RTCP RR / client loss >=2%.
  constexpr std::chrono::milliseconds kWebRtcPacerNackWindow {1000};
  constexpr std::size_t kWebRtcPacerLossySingleNackSeqThreshold = 64;
  constexpr std::uint8_t kWebRtcPacerLossyRrFractionThreshold = 5;  // ~2% (5 / 256)
  constexpr double kWebRtcPacerLossyClientLossPctThreshold = 2.0;
  /// Slow-frame diagnostic log threshold and rate-limit interval.
  constexpr std::chrono::microseconds kWebRtcPacerSlowFrameLogThreshold {4000};
  constexpr std::chrono::seconds kWebRtcPacerSlowFrameLogInterval {2};
  /// RTX retransmit cache capacity (covers ~260ms at 4K120 150 Mbps and >1.3s at 30 Mbps).
  constexpr std::size_t kWebRtcRtxCacheCapacity = 4096;
  /// Bound backlog independently of history while allowing 4K120 150Mbps single-frame bursts (~1000 pkts within 32ms at 350Mbps).
  constexpr std::size_t kWebRtcRtxMaxQueuedPackets = 1024;
  constexpr std::chrono::milliseconds kWebRtcRtxQueueBudget {32};
  /// RTX per-sequence cooldown (suppresses duplicate burst NACKs while allowing fast LAN retry).
  constexpr std::chrono::milliseconds kWebRtcRtxCooldown {15};
  /// Throttled IDR dispatch cooldown aligned with video::IDR_MIN_INTERVAL.
  constexpr std::chrono::milliseconds kWebRtcIdrThrottleInterval {150};
  struct webrtc_pacer_plan_t {
    bool paced = false;
    std::size_t chunk_packets = 0;
    std::uint64_t rate_bps = 0;
    std::chrono::nanoseconds target_spread {};
    std::size_t preempt_flush_bytes = 0;
  };

  /**
   * @brief Compute proportional frame-aware WebRTC pacing plan for a single packetized video frame.
   *
   * - Single-packet frames, small frames (<= effective unpaced threshold), or frames within the
   *   proportional preemption budget when a next frame is already queued send immediately.
   * - On clean paths (`loss_free_path == true`), raises the unpaced threshold to
   *   `clamp(2.0 * avg_frame_bytes, unpaced_threshold_bytes, kWebRtcPacerCleanPathMaxUnpacedBytes)` (256 KB).
   * - On lossy paths (`loss_free_path == false`), uses
   *   `clamp(1.25 * avg_frame_bytes, unpaced_threshold_bytes, kWebRtcPacerLossyPathMaxUnpacedBytes)` (192 KB)
   *   so steady-state high-bitrate LAN P-frames stay unpaced while spikes/IDRs pace proportionally.
   * - Pacing rate scales proportionally with target bitrate (`8x` clean / `5x` lossy) capped by
   *   `900 Mbps` clean or `clamp(5 * target_bps, 350 Mbps, 750 Mbps)` lossy.
   * - Clean frames and high-bitrate (>=20 Mbps) lossy non-IDR frames cap spread to `frame_interval / 2`
   *   unless wire-ceiling serialization takes longer.
   */
  [[nodiscard]] webrtc_pacer_plan_t plan_webrtc_frame_pacing(
    std::size_t packet_count,
    std::size_t wire_bytes,
    int target_video_bitrate_kbps,
    int target_fps,
    bool next_frame_waiting,
    std::size_t unpaced_threshold_bytes = kWebRtcPacerUnpacedThresholdBytes,
    std::chrono::microseconds max_frame_spread = std::chrono::duration_cast<std::chrono::microseconds>(kWebRtcPacerMaxFrameSpread),
    bool loss_free_path = false,
    bool is_idr = false
  ) noexcept;

  /**
   * @brief Compute proportional lossy-path wire-rate ceiling: clamp(5 * target_bps, 350 Mbps, 750 Mbps).
   */
  [[nodiscard]] std::uint64_t webrtc_lossy_wire_rate_ceiling_bps(int target_video_bitrate_kbps) noexcept;

  /**
   * @brief Compute the wire pacing rate (bps) for RTX bursts sharing pacer_thread_'s wire budget.
   */
  [[nodiscard]] std::uint64_t webrtc_rtx_pacing_rate_bps(int target_video_bitrate_kbps) noexcept;

  /**
   * @brief Compute wire serialization duration for `wire_bytes` at `rate_bps`.
   */
  [[nodiscard]] std::chrono::nanoseconds webrtc_wire_budget_duration(
    std::size_t wire_bytes,
    std::uint64_t rate_bps
  ) noexcept;

  /**
   * @brief Compute bounded wire-ceiling spacing after an unpaced or preempted burst send.
   *
   * Small sends (<= kWebRtcPacerBurstSpacingThresholdBytes) return a zero deadline (no wait).
   * Larger bursts charge ONLY wire-ceiling serialization time (900 Mbps clean / 350..750 Mbps lossy),
   * capped at <= 1.5ms clean / <= 3.0ms lossy past `send_end`, preventing back-to-back burst
   * collisions without adding any wait at steady frame cadence or starving low-bitrate WAN links.
   */
  [[nodiscard]] std::chrono::steady_clock::time_point compute_webrtc_burst_wire_deadline(
    std::chrono::steady_clock::time_point send_start,
    std::chrono::steady_clock::time_point send_end,
    std::size_t wire_bytes,
    bool loss_free_path,
    int target_video_bitrate_kbps = 0
  ) noexcept;

  /**
   * @brief Hysteresis tracker separating real congestion from isolated tiny transient NACKs.
   *
   * Enters/refreshes lossy pacing mode for `kWebRtcPacerCleanHoldDuration` (2s) only on:
   * - >=2 NACK feedback events within `kWebRtcPacerNackWindow` (1s), OR
   * - a single NACK requesting >= `kWebRtcPacerLossySingleNackSeqThreshold` (64) packets, OR
   * - RTCP RR `fraction_lost >= 5` (~2%) or client stats `loss_pct >= 2.0%`.
   */
  class pacer_path_state_t {
  public:
    using time_point = std::chrono::steady_clock::time_point;

    void on_nack(std::size_t seq_count, time_point now) noexcept;
    void on_rr(std::uint8_t fraction_lost, time_point now) noexcept;
    void on_client_loss_pct(double loss_pct, time_point now) noexcept;
    [[nodiscard]] bool is_loss_free(time_point now) const noexcept;

  private:
    time_point last_nack_time_ {};
    time_point lossy_until_ {};
  };

  /**
   * @brief Bound post-frame `wire_next_send` carryover so one frame can never starve the next.
   *
   * - Expired deadlines return `{}`.
   * - Unpaced or preempted frames cap any wire-ceiling burst spacing to `<= 1.5ms` clean / `<= 3.0ms` lossy.
   * - Normally paced frames cap any remaining tail deadline to at most `frame_interval / 2` after `now`.
   */
  [[nodiscard]] std::chrono::steady_clock::time_point clamp_webrtc_pacer_carryover(
    std::chrono::steady_clock::time_point wire_next_send,
    std::chrono::steady_clock::time_point now,
    int target_fps,
    bool frame_paced,
    bool frame_preempted,
    bool loss_free_path = true
  ) noexcept;
  // The pacer mutex protects history, pending requests and in-flight reservations.
  // Queue only the original sequence number; assign RTX sequence numbers at dequeue.
  class rtx_queue_t {
  public:
    using time_point = std::chrono::steady_clock::time_point;
    enum class result { queued, duplicate, dropped, miss };
    struct packet_t {
      std::uint16_t seq;
      std::uint64_t generation;
      std::vector<std::byte> data;
    };

    void reset(bool accepting);
    void store(std::uint16_t seq, const std::vector<std::byte> &packet);
    result enqueue(std::uint16_t seq, std::uint64_t rate_bps, time_point now);
    std::optional<packet_t> take(time_point now, bool encapsulate, std::uint8_t pt, std::uint32_t ssrc, std::uint16_t &rtx_seq);
    void finish(const packet_t &packet, bool sent, time_point now);
    static std::size_t chunk_budget(std::uint64_t rate_bps);
    bool empty() const { return !pending_.load(std::memory_order_relaxed); }
    std::atomic<std::uint64_t> queued {0}, duplicates {0}, dropped {0};

  private:
    struct slot_t {
      std::vector<std::byte> data;
      std::uint64_t generation = 0;
      std::uint16_t seq = 0;
      bool reserved = false;
      time_point last_sent {};
    };
    struct request_t {
      std::uint16_t seq;
      std::size_t bytes;
      time_point at;
    };
    void expire(time_point now);
    void pop();
    std::vector<slot_t> history_ {kWebRtcRtxCacheCapacity};
    std::deque<request_t> requests_;
    std::size_t bytes_ = 0;
    std::uint64_t generation_ = 1;
    bool accepting_ = true;
    std::atomic<bool> pending_ {false};
  };
}  // namespace webrtc
