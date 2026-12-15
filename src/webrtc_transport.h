/**
 * @file src/webrtc_transport.h
 * @brief Native WebRTC media/input/clipboard/mic transport reusing Lumen's Moonlight pipeline.
 */
#pragma once

// standard includes
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// local includes
#include "clipboard.h"
#include "webrtc/webrtc_host.h"
#include "webrtc/webrtc_protocol.h"
#include "webrtc/webrtc_rtp.h"

namespace webrtc {
  struct offer_request_t {
    std::string sdp;
    std::string type = "offer";
    int width = 1920;
    int height = 1080;
    int fps = 60;
    int bitrate_kbps = 20000;
    double scale = 1.0;
    std::string codec = "auto";  // "auto" | "hevc" | "h264"
    int appid = 0;
    bool enable_mic = false;
    bool enable_clipboard = true;
    bool host_audio = false;
    int audio_bitrate_kbps = 64;
    int audio_packet_duration_ms = 20;
    bool audio_vbr = true;
    bool audio_silence_suppression = true;
    bool full_range = false;
    bool enable_abr = false;
    bool enable_adaptive_resolution = false;
    bool force_relay = false;
    int packetsize = 0;  // 0 = default (kDefaultPacketsize)
    std::string remote_address;
    std::string local_address;
  };

  struct negotiated_params_t {
    std::string codec;  // "hevc" | "h264"
    int width = 0;
    int height = 0;
    int fps = 0;
    double scale = 1.0;
    int packetsize = 0;
    bool remb = false;  // Always false; REMB path removed, retained for JSON API compatibility.
    bool force_relay = false;
    int audio_bitrate_kbps = 64;
    int audio_packet_duration_ms = 20;
    bool audio_vbr = true;
    bool audio_silence_suppression = true;
  };

  struct offer_response_t {
    bool ok = false;
    int status_code = 200;
    std::string error;
    std::string session_id;
    std::string sdp;
    std::string type = "answer";
    negotiated_params_t negotiated;
  };

  /**
   * @brief Resolve configured ICE servers from runtime config using fresh ephemeral TURN credentials when configured.
   */
  std::vector<ice_server_entry_t> configured_ice_servers();

  struct resolution_step_t {
    int width = 0;
    int height = 0;
    bool operator==(const resolution_step_t &) const = default;
  };

  struct adaptive_resolution_sample_t {
    int current_bitrate_kbps = 0;
    int configured_bitrate_kbps = 0;
    double packet_loss_pct = 0.0;
    double jitter_ms = 0.0;
    double fps = 0.0;
    int target_fps = 60;
    bool is_hevc = false;
  };

  struct adaptive_resolution_decision_t {
    bool changed = false;
    int width = 0;
    int height = 0;
    int base_width = 0;
    int base_height = 0;
    bool scaled = false;
    std::string reason;
  };

  /**
   * @brief Builds an aspect-preserving, even-aligned descending resolution ladder down to 720p short edge.
   */
  std::vector<resolution_step_t> build_resolution_ladder(int base_width, int base_height);

  /**
   * @brief Minimum bitrate budget (kbps) recommended to keep a resolution step legible without heavy macroblocking.
   */
  int min_bitrate_kbps_for_resolution(int width, int height, int fps, bool is_hevc) noexcept;

  /**
   * @brief Weak-network adaptive resolution controller tailored for mobile / VPN links.
   *
   * Uses bitrate-per-pixel budget + sustained congestion signals with 45% upscale hysteresis
   * and asymmetric hold windows (fast downscale, conservative upscale) to prevent oscillation.
   */
  class adaptive_resolution_controller_t {
  public:
    adaptive_resolution_controller_t(
      int base_width,
      int base_height,
      std::chrono::milliseconds down_hold = std::chrono::milliseconds(3000),
      std::chrono::milliseconds up_hold = std::chrono::milliseconds(10000),
      std::chrono::milliseconds cooldown = std::chrono::milliseconds(5000)
    );

    void set_base_resolution(int base_width, int base_height);
    void reset_to_base() noexcept;

    [[nodiscard]] adaptive_resolution_decision_t evaluate(
      const adaptive_resolution_sample_t &sample,
      std::chrono::steady_clock::time_point now
    );

    [[nodiscard]] resolution_step_t current_step() const noexcept;
    [[nodiscard]] resolution_step_t base_step() const noexcept;
    [[nodiscard]] bool is_scaled() const noexcept {
      return current_index_ > 0;
    }
    [[nodiscard]] const std::vector<resolution_step_t> &ladder() const noexcept {
      return ladder_;
    }

  private:
    std::chrono::milliseconds down_hold_;
    std::chrono::milliseconds up_hold_;
    std::chrono::milliseconds cooldown_;
    std::vector<resolution_step_t> ladder_;
    std::size_t current_index_ = 0;
    int pending_dir_ = 0;  // -1 = downscale, +1 = upscale, 0 = none
    std::chrono::steady_clock::time_point dir_since_ {};
    std::chrono::steady_clock::time_point last_sample_ {};
    std::chrono::steady_clock::time_point last_change_ {};
  };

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
  /// Upper cap on the proportional unpaced threshold (1.5 * avg_frame_bytes) on loss-free paths.
  constexpr std::size_t kWebRtcPacerCleanPathMaxUnpacedBytes = 128 * 1024;
  /// Target burst chunk size (~24 KB) for paced video frames and large RTX bursts.
  constexpr std::size_t kWebRtcPacerTargetChunkBytes = 24 * 1024;
  /// Hard ceiling on single-frame pacing spread (stays well below kWebRtcPacerMaxHeadAge).
  constexpr std::chrono::milliseconds kWebRtcPacerMaxFrameSpread {50};
  /// Proportional burst multipliers relative to target video bitrate (no hardcoded WAN floor).
  constexpr std::uint64_t kWebRtcPacerCleanBurstMultiplier = 8;
  constexpr std::uint64_t kWebRtcPacerLossyBurstMultiplier = 4;
  /// Wire-rate ceilings for Wi-Fi/1GbE safety; low-bitrate links scale below these proportionally.
  constexpr std::uint64_t kWebRtcPacerCleanMaxWireRateBps = 700'000'000ULL;
  constexpr std::uint64_t kWebRtcPacerLossyMaxWireRateBps = 350'000'000ULL;
  /// Upper cap on remaining bytes safe to flush unpaced when preempted by a queued next frame.
  constexpr std::size_t kWebRtcPacerPreemptFlushBytes = 128 * 1024;
  /// Minimum interval between paced chunks to avoid macOS timer coalescing jitter.
  constexpr std::chrono::microseconds kWebRtcPacerMinChunkInterval {400};
  /// Skip wait_until() when remaining wait is below this threshold (~macOS wakeup overhead).
  constexpr std::chrono::microseconds kWebRtcPacerMinSleepDuration {150};
  /// Lag threshold above which the pacer shifts its anchor rather than bursting back-to-back.
  constexpr std::chrono::microseconds kWebRtcPacerCatchupLagThreshold {500};
  /// Warmup duration and post-loss hold window before classifying the path as loss-free.
  constexpr std::chrono::seconds kWebRtcPacerCleanWarmupDuration {1};
  constexpr std::chrono::seconds kWebRtcPacerCleanHoldDuration {10};
  /// Slow-frame diagnostic log threshold and rate-limit interval.
  constexpr std::chrono::microseconds kWebRtcPacerSlowFrameLogThreshold {4000};
  constexpr std::chrono::seconds kWebRtcPacerSlowFrameLogInterval {2};
  /// RTX retransmit cache capacity (covers ~260ms at 4K120 150 Mbps and >1.3s at 30 Mbps).
  constexpr std::size_t kWebRtcRtxCacheCapacity = 4096;
  /// Maximum queued RTX packets waiting in pacer_thread_'s high-priority RTX queue.
  constexpr std::size_t kWebRtcRtxMaxQueuedPackets = kWebRtcRtxCacheCapacity;
  /// RTX per-sequence cooldown (suppresses duplicate burst NACKs while allowing fast LAN retry).
  constexpr std::chrono::milliseconds kWebRtcRtxCooldown {15};
  /// Throttled IDR dispatch cooldown aligned with video::IDR_MIN_INTERVAL.
  constexpr std::chrono::milliseconds kWebRtcIdrThrottleInterval {150};
  /// Multiplier for the second pre-IDR startup reinforcement nudge timer.
  constexpr int kWebRtcStartupPreIdrSecondNudgeMultiplier = 4;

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
   * - On confirmed zero-loss paths (`loss_free_path == true`), raises the unpaced threshold to
   *   `clamp(1.5 * avg_frame_bytes, unpaced_threshold_bytes, kWebRtcPacerCleanPathMaxUnpacedBytes)`
   *   so steady LAN frames avoid wakeup jitter while low-bitrate WAN streams stay bounded at 24 KB.
   * - Pacing rate scales proportionally with target bitrate (`8x` clean / `4x` lossy) capped by
   *   the Wi-Fi/1GbE wire-rate ceilings (`700 Mbps` clean / `350 Mbps` lossy), with no hardcoded
   *   high-bitrate floor that would blast low-bitrate WAN/cellular links.
   * - Total spread is bounded by `max_frame_spread` (default 50ms) and chunk spacing >= 400us.
   */
  [[nodiscard]] webrtc_pacer_plan_t plan_webrtc_frame_pacing(
    std::size_t packet_count,
    std::size_t wire_bytes,
    int target_video_bitrate_kbps,
    int target_fps,
    bool next_frame_waiting,
    std::size_t unpaced_threshold_bytes = kWebRtcPacerUnpacedThresholdBytes,
    std::chrono::microseconds max_frame_spread = std::chrono::duration_cast<std::chrono::microseconds>(kWebRtcPacerMaxFrameSpread),
    bool loss_free_path = false
  ) noexcept;

  /**
   * @brief Compute the relative due offset for a paced chunk starting after `bytes_sent` bytes.
   */
  [[nodiscard]] std::chrono::nanoseconds webrtc_pacer_chunk_offset(
    std::size_t bytes_sent,
    std::size_t total_wire_bytes,
    const webrtc_pacer_plan_t &plan
  ) noexcept;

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
   * @brief Maps steady_clock frame timestamps onto a strictly monotonic 90 kHz RTP clock.
   *
   * Prevents duplicate or backward RTP timestamps when pre-open cached IDRs or synthetic
   * duplicate frames interleave with earlier capture timestamps.
   */
  class video_rtp_timestamp_clock_t {
  public:
    explicit video_rtp_timestamp_clock_t(std::uint32_t start_timestamp = 0) noexcept:
        start_timestamp_ {start_timestamp} {}

    void set_start_timestamp(std::uint32_t start_timestamp) noexcept {
      start_timestamp_ = start_timestamp;
    }

    [[nodiscard]] std::uint32_t next(std::chrono::steady_clock::time_point frame_ts) noexcept;

    [[nodiscard]] bool epoch_set() const noexcept {
      return epoch_set_;
    }

    [[nodiscard]] std::chrono::steady_clock::time_point epoch() const noexcept {
      return epoch_;
    }

  private:
    std::uint32_t start_timestamp_ = 0;
    bool epoch_set_ = false;
    std::chrono::steady_clock::time_point epoch_ {};
    std::uint32_t last_rtp_ts_ = 0;
  };

  struct startup_idr_action_t {
    bool request_idr_now = false;
    bool cancel_timers = false;
    std::vector<std::chrono::milliseconds> schedule_delays;
  };

  /**
   * @brief Bounded deterministic startup IDR reinforcement state machine.
   *
   * Eliminates cold-start zero-decoded-frame hangs from DTLS/SRTP handshake races or encoder
   * startup latency by scheduling at most a short bounded burst of follow-up IDRs until the
   * client confirms decoded frames (or the short startup window expires).
   */
  class startup_idr_reinforcer_t {
  public:
    explicit startup_idr_reinforcer_t(
      std::chrono::milliseconds pre_idr_nudge_delay = std::chrono::milliseconds(250),
      std::chrono::milliseconds post_idr_delay_1 = std::chrono::milliseconds(200),
      std::chrono::milliseconds post_idr_delay_2 = std::chrono::milliseconds(550)
    ) noexcept:
        pre_idr_nudge_delay_ {pre_idr_nudge_delay},
        post_idr_delay_1_ {post_idr_delay_1},
        post_idr_delay_2_ {post_idr_delay_2} {}

    [[nodiscard]] startup_idr_action_t on_video_open();
    [[nodiscard]] startup_idr_action_t on_stream_started();
    [[nodiscard]] startup_idr_action_t on_first_idr_sent();
    [[nodiscard]] startup_idr_action_t on_timer_fired(std::uint64_t generation);
    [[nodiscard]] startup_idr_action_t on_client_confirmed();
    [[nodiscard]] startup_idr_action_t on_close();

    [[nodiscard]] std::uint64_t generation() const noexcept {
      return generation_;
    }

    [[nodiscard]] bool confirmed() const noexcept {
      return confirmed_;
    }

    [[nodiscard]] bool first_idr_sent() const noexcept {
      return first_idr_sent_;
    }

    [[nodiscard]] std::size_t reinforcements_dispatched() const noexcept {
      return dispatched_;
    }

  private:
    std::chrono::milliseconds pre_idr_nudge_delay_;
    std::chrono::milliseconds post_idr_delay_1_;
    std::chrono::milliseconds post_idr_delay_2_;
    bool video_open_ = false;
    bool stream_started_ = false;
    bool first_idr_sent_ = false;
    bool pre_idr_armed_ = false;
    bool post_idr_armed_ = false;
    bool confirmed_ = false;
    bool closed_ = false;
    std::uint64_t generation_ = 0;
    std::size_t dispatched_ = 0;
  };

  /**
   * @brief Decision returned by `idr_recovery_gate_t::evaluate`.
   */
  struct idr_gate_action_t {
    bool admit = false;
    bool log_backlog_drop = false;
    bool dispatch_idr = false;
  };

  /**
   * @brief Coordinates `frame_gate_t` with throttled IDR dispatch to prevent lost-wakeup stalls.
   *
   * Maintains the invariant that whenever `dropping_until_idr()` is true, an IDR request has either
   * been dispatched recently or remains pending for automatic retry once the throttle window expires.
   */
  class idr_recovery_gate_t {
  public:
    explicit idr_recovery_gate_t(
      std::chrono::milliseconds retry_interval = std::chrono::milliseconds(500)
    ) noexcept:
        retry_interval_ {retry_interval} {}

    [[nodiscard]] idr_gate_action_t evaluate(
      bool is_idr,
      bool backlog_exceeded,
      std::chrono::steady_clock::time_point now
    ) noexcept;

    void on_idr_dispatch_result(bool sent, std::chrono::steady_clock::time_point now) noexcept;
    void require_idr(bool idr_already_requested, std::chrono::steady_clock::time_point now) noexcept;
    void reset() noexcept;

    [[nodiscard]] bool dropping_until_idr() const noexcept {
      return gate_.dropping_until_idr();
    }

    [[nodiscard]] bool idr_request_pending() const noexcept {
      return idr_request_pending_;
    }

  private:
    frame_gate_t gate_;
    std::chrono::milliseconds retry_interval_;
    bool idr_request_pending_ = false;
    std::chrono::steady_clock::time_point last_dispatched_at_ {};
  };

  /**
   * @brief WebRTC sink attached to a standard `stream::session_t`.
   */
  class session_sink_t {
  public:
    virtual ~session_sink_t() = default;

    virtual void send_video(
      const std::uint8_t *data,
      std::size_t size,
      bool is_idr,
      std::optional<std::chrono::steady_clock::time_point> frame_timestamp
    ) = 0;

    virtual void send_audio(
      const std::uint8_t *data,
      std::size_t size,
      int packet_duration_ms
    ) = 0;

    virtual void send_clipboard(const clipboard::payload_t &wire_bytes) = 0;

    virtual void on_bitrate_updated(int video_bitrate_kbps) = 0;

    [[nodiscard]] virtual bool abr_enabled() const noexcept {
      return false;
    }

    virtual void close() = 0;
  };

  /**
   * @brief Number of currently active WebRTC sessions.
   */
  int session_count();

  /**
   * @brief Create and start a new WebRTC streaming session from a browser SDP offer.
   */
  offer_response_t create_session(const offer_request_t &req);

  /**
   * @brief Stop and clean up a WebRTC session by ID.
   */
  bool stop_session(const std::string &session_id);

  /**
   * @brief Terminate all active WebRTC sessions.
   */
  void terminate_sessions();
}  // namespace webrtc
