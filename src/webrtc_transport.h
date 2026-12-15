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
#include "abr.h"
#include "clipboard.h"
#include "webrtc/webrtc_host.h"
#include "webrtc/webrtc_protocol.h"
#include "webrtc/webrtc_rtp.h"
#include "webrtc_pacer.h"
#include "webrtc_startup_idr.h"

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

  struct fast_abr_dispatch_result_t {
    bool fed_to_abr = false;
    double rtt_ms = 0.0;
    abr::action_t action {};
  };

  /**
   * @brief Forward >2% fast RTCP/RTX loss samples to `abr::process_feedback` while preserving 1Hz stats probe-up pacing.
   */
  fast_abr_dispatch_result_t evaluate_fast_abr_sample(
    const fast_abr_sample_t &sample,
    bool abr_enabled,
    bool idr_backoff_active,
    const std::string &client_key,
    int current_bitrate_kbps,
    double fallback_rtt_ms,
    double decode_fps,
    std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now()
  );

  struct video_answer_sdp_options_t {
    video_codec_e codec = video_codec_e::h264;
    int width = 1920;
    int height = 1080;
    int fps = 60;
    std::uint32_t video_ssrc = 1;
    std::uint32_t video_rtx_ssrc = 2;
    std::string cname = "lumen-v";
    std::string msid = "lumen-video-stream";
  };

  /**
   * @brief Build the SDP video media description string matching an offer for answer negotiation.
   */
  std::string build_video_answer_media_sdp(
    const offer_video_info_t &video_info,
    const video_answer_sdp_options_t &opts
  );

  /**
   * @brief Stamp the RTP color-space header extension onto the marker-bearing packet of an IDR frame.
   */
  bool stamp_idr_color_space_packet(
    std::vector<std::byte> &packet,
    bool is_idr,
    std::uint8_t color_space_ext_id,
    bool full_range
  );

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
