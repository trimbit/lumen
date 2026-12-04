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
#include <unordered_map>
#include <vector>

// local includes
#include "clipboard.h"

namespace webrtc {
  constexpr int kDefaultPacketsize = 1200;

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

  struct audio_settings_t {
    int bitrate_kbps = 64;
    int packet_duration_ms = 20;
    bool vbr = true;
    bool silence_suppression = true;
  };

  /**
   * @brief Clamp and normalize WebRTC Opus audio settings to safe MTU-friendly values.
   */
  audio_settings_t normalize_audio_settings(
    int bitrate_kbps,
    int packet_duration_ms,
    bool vbr,
    bool silence_suppression
  ) noexcept;

  struct negotiated_params_t {
    std::string codec;  // "hevc" | "h264"
    int width = 0;
    int height = 0;
    int fps = 0;
    double scale = 1.0;
    int packetsize = 0;
    bool remb = false;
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
   * @brief Strip mDNS `.local` ICE candidate lines from an incoming browser SDP.
   */
  std::string strip_mdns_candidates(std::string_view sdp);

  struct offer_inspect_result_t {
    bool valid = false;
    bool has_video = false;
    bool has_audio = false;
    int h265_pt = -1;
    int h264_pt = -1;
    int opus_pt = -1;
  };

  /**
   * @brief Inspect an incoming SDP offer for negotiated video/audio payload types.
   */
  offer_inspect_result_t inspect_offer_sdp(std::string_view sdp);

  struct control_stats_t {
    double rtt_ms = 0.0;
    double loss_pct = 0.0;
    double jitter_ms = 0.0;
    double decode_ms = 0.0;
    double jitter_buffer_ms = 0.0;
    int frames_dropped = 0;
    int freeze_count = 0;
    double fps = 0.0;
    double rx_mbps = 0.0;
    int video_width = 0;
    int video_height = 0;
    int render_width = 0;
    int render_height = 0;
    double dpr = 1.0;
    std::string ice_route;
  };

  /**
   * @brief Safely parse a DataChannel `"stats"` JSON payload, tolerating `null` or mistyped fields without throwing.
   */
  std::optional<control_stats_t> parse_control_stats_json(std::string_view text) noexcept;

  /**
   * @brief Validate that an HTTP Origin header matches the request Host for same-origin HTTPS requests.
   */
  bool is_same_origin(std::string_view origin, std::string_view host);

  struct ice_server_entry_t {
    std::string url;
    std::string username;
    std::string credential;
    bool is_turn = false;
  };

  struct port_range_t {
    std::uint16_t begin = 0;
    std::uint16_t end = 0;
  };

  /**
   * @brief Parse a WebRTC ICE UDP port range such as "48100-48120" or "48100".
   */
  std::optional<port_range_t> parse_port_range(std::string_view text);

  /**
   * @brief Generate Coturn REST API time-limited TURN credentials (HMAC-SHA1 + Base64).
   */
  std::pair<std::string, std::string> generate_turn_rest_credentials(
    std::string_view secret,
    std::int64_t now_epoch_sec,
    std::int64_t ttl_sec = 3600,
    std::string_view user_tag = "lumen"
  );

  /**
   * @brief Resolve STUN/TURN servers with optional static or Coturn HMAC-SHA1 ephemeral credentials.
   */
  std::vector<ice_server_entry_t> resolve_ice_servers(
    std::string_view servers_spec,
    std::string_view static_username,
    std::string_view static_password,
    std::string_view turn_secret,
    std::int64_t now_epoch_sec = 0
  );

  /**
   * @brief Resolve configured ICE servers from runtime config using fresh ephemeral TURN credentials when configured.
   */
  std::vector<ice_server_entry_t> configured_ice_servers();

  /**
   * @brief Parse an RTCP REMB packet (PT=206, FMT=15, "REMB") and return estimated bitrate in bps.
   */
  std::optional<std::uint64_t> parse_rtcp_remb_bps(
    const std::byte *packet,
    std::size_t length,
    std::uint32_t expected_media_ssrc = 0
  );

  struct remb_decision_t {
    int new_bitrate_kbps = 0;
    int smoothed_remb_kbps = 0;
  };

  /**
   * @brief Congestion-aware REMB controller that reacts rapidly to real bandwidth drops
   *        while guarding against cold-start ramp-up and idle-screen false positives.
   */
  class remb_controller_t {
  public:
    explicit remb_controller_t(
      std::chrono::milliseconds warmup = std::chrono::milliseconds(3000),
      std::chrono::milliseconds cooldown = std::chrono::milliseconds(500)
    );

    void mark_started(std::chrono::steady_clock::time_point now);

    remb_decision_t on_remb(
      std::uint64_t remb_bps,
      int current_bitrate_kbps,
      int min_bitrate_kbps,
      int max_bitrate_kbps,
      double recent_send_kbps,
      std::chrono::steady_clock::time_point now
    );

    [[nodiscard]] int fresh_cap_kbps(
      std::chrono::steady_clock::time_point now,
      std::chrono::milliseconds max_age = std::chrono::milliseconds(3000)
    ) const;

    [[nodiscard]] int last_remb_kbps() const noexcept {
      return last_raw_kbps_;
    }

  private:
    std::chrono::milliseconds warmup_;
    std::chrono::milliseconds cooldown_;
    bool started_ = false;
    std::chrono::steady_clock::time_point start_time_ {};
    bool has_remb_ = false;
    std::chrono::steady_clock::time_point last_remb_time_ {};
    bool has_adjusted_ = false;
    std::chrono::steady_clock::time_point last_adjust_time_ {};
    double smoothed_kbps_ = 0.0;
    int last_raw_kbps_ = 0;
  };

  /**
   * @brief Pre-sequence frame admission decision.
   */
  struct frame_gate_decision_t {
    bool admit = false;
    bool request_idr = false;
  };

  /**
   * @brief Gates P-frames before RTP sequence assignment so RTP sequence numbers stay contiguous.
   *
   * When backlog forces dropping a P-frame, enters dropping_until_idr_ state and requests an IDR.
   * All subsequent P-frames are silently dropped before packetization until an IDR arrives.
   */
  class frame_gate_t {
  public:
    frame_gate_decision_t evaluate(bool is_idr, bool backlog_exceeded) noexcept;

    [[nodiscard]] bool dropping_until_idr() const noexcept {
      return dropping_until_idr_;
    }

    void reset() noexcept {
      dropping_until_idr_ = false;
    }

    void require_idr() noexcept {
      dropping_until_idr_ = true;
    }

  private:
    bool dropping_until_idr_ = false;
  };

  struct audio_rtp_frame_t {
    std::uint32_t timestamp = 0;
    bool marker = false;
  };

  /**
   * @brief Tracks 48 kHz Opus RTP timestamps across silence-suppressed (DTX) gaps.
   *
   * Preserves exact sample-count cadence during continuous talkspurts and advances the RTP
   * timestamp by elapsed wall-clock time (setting the RTP marker bit per RFC 3550) when
   * audio resumes after a silence-suppression gap so WebRTC NetEq and RTCP SR stay synced.
   */
  class audio_rtp_clock_t {
  public:
    explicit audio_rtp_clock_t(
      std::uint32_t initial_timestamp = 0,
      std::chrono::milliseconds gap_threshold = std::chrono::milliseconds(100)
    ) noexcept:
        next_timestamp_(initial_timestamp),
        gap_threshold_(gap_threshold) {}

    audio_rtp_frame_t next(
      int packet_duration_ms,
      std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now()
    ) noexcept;

  private:
    std::uint32_t next_timestamp_ = 0;
    std::chrono::milliseconds gap_threshold_ {100};
    std::chrono::steady_clock::time_point last_send_time_ {};
    std::uint32_t last_step_samples_ = 480;
    bool initialized_ = false;
  };

  /**
   * @brief Compute the 24-bit WebRTC abs-send-time value (6.18 fixed-point seconds mod 64s).
   */
  std::uint32_t current_abs_send_time_24bit();

  enum class session_cursor_pref_e {
    none,  ///< Session has not requested a host cursor override.
    show,  ///< Session explicitly wants the remote host cursor visible in video.
    hide,  ///< Session uses local synced cursor and wants host cursor hidden in video.
  };

  /**
   * @brief Coordinates temporary per-session host cursor visibility overrides across WebRTC sessions.
   *
   * Never mutates persistent sunshine.conf settings; restores the original host cursor state
   * as soon as all overriding WebRTC sessions disconnect or clear their override.
   */
  class host_cursor_override_t {
  public:
    /**
     * @brief Update or clear a session's host cursor preference.
     * @param session_id Unique WebRTC session identifier.
     * @param pref Desired preference (`none` clears the session's override).
     * @param current_display_cursor Current global `display_cursor` value before this update.
     * @return The resulting effective `display_cursor` value.
     */
    bool set_session_pref(std::string_view session_id, session_cursor_pref_e pref, bool current_display_cursor);

    /**
     * @brief Remove a session when it closes, restoring the baseline host cursor if no overrides remain.
     */
    std::optional<bool> clear_session(std::string_view session_id, bool current_display_cursor);

    [[nodiscard]] std::size_t active_override_count() const noexcept {
      return prefs_.size();
    }

  private:
    [[nodiscard]] bool compute_effective_locked() const noexcept;

    bool has_saved_base_ = false;
    bool saved_base_cursor_ = true;
    std::unordered_map<std::string, session_cursor_pref_e> prefs_;
  };

  struct resolution_step_t {
    int width = 0;
    int height = 0;
    bool operator==(const resolution_step_t &) const = default;
  };

  struct adaptive_resolution_sample_t {
    int current_bitrate_kbps = 0;
    int configured_bitrate_kbps = 0;
    int remb_cap_kbps = 0;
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
   * @brief Stamp or insert a 1-byte RTP header extension for abs-send-time (3 bytes) in-place.
   */
  bool stamp_abs_send_time_extension(
    std::vector<std::byte> &rtp_packet,
    std::uint8_t ext_id,
    std::uint32_t abs_send_time_24bit
  );

  /**
   * @brief Lightweight RFC 4588 RTX retransmit cache with per-sequence cooldown.
   */
  class rtx_cache_t {
  public:
    explicit rtx_cache_t(
      std::size_t capacity = 512,
      std::chrono::milliseconds cooldown = std::chrono::milliseconds(30)
    );

    void store(
      std::uint16_t orig_seq,
      std::vector<std::byte> rtp_packet,
      std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now()
    );

    std::optional<std::vector<std::byte>> build_rtx(
      std::uint16_t orig_seq,
      std::uint8_t rtx_payload_type,
      std::uint32_t rtx_ssrc,
      std::uint16_t &rtx_seq_io,
      bool use_rtx_encapsulation,
      bool &missed_cache,
      std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now()
    );

    /**
     * @brief Encapsulate an original RTP packet into an RFC 4588 RTX packet with 2-byte big-endian OSN.
     */
    static std::optional<std::vector<std::byte>> encapsulate_rfc4588(
      const std::vector<std::byte> &orig_rtp,
      std::uint8_t rtx_payload_type,
      std::uint32_t rtx_ssrc,
      std::uint16_t rtx_seq
    );

  private:
    struct entry_t {
      std::uint16_t seq = 0;
      std::vector<std::byte> packet;
      std::chrono::steady_clock::time_point last_retransmit {};
      bool valid = false;
    };

    std::size_t capacity_;
    std::chrono::milliseconds cooldown_;
    std::vector<entry_t> slots_;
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
