/**
 * @file src/webrtc/webrtc_rtp.h
 * @brief Host-independent WebRTC RTP/RTCP/RTX packetization, feedback, and pacing/gating primitives.
 */
#pragma once

// standard includes
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// lib includes
#if !defined(SUNSHINE_ENABLE_WEBRTC) || SUNSHINE_ENABLE_WEBRTC
  #include <rtc/mediahandler.hpp>
  #include <rtc/rtppacketizer.hpp>
#endif

namespace webrtc {
  /**
   * @brief Parse an RTCP REMB packet (PT=206, FMT=15, "REMB") and return estimated bitrate in bps.
   */
  std::optional<std::uint64_t> parse_rtcp_remb_bps(
    const std::byte *packet,
    std::size_t length,
    std::uint32_t expected_media_ssrc = 0
  );

  /**
   * @brief Parse an RFC 4585 Generic NACK packet (PT=205, FMT=1) and expand PID+BLP into sequence numbers.
   */
  std::vector<std::uint16_t> parse_rtcp_nack_seqs(
    const std::byte *packet,
    std::size_t length,
    std::uint32_t expected_media_ssrc = 0
  );

  struct rtcp_rr_report_t {
    std::uint32_t sender_ssrc = 0;
    std::uint32_t media_ssrc = 0;
    std::uint8_t fraction_lost = 0;
    std::int32_t cumulative_lost = 0;
    std::uint32_t extended_highest_seq = 0;
    std::uint32_t jitter = 0;
    std::uint32_t lsr = 0;
    std::uint32_t dlsr = 0;
  };

  /**
   * @brief Parse an RFC 3550 RTCP Receiver Report (PT=201) report block matching `expected_media_ssrc` (or first block if 0).
   */
  std::optional<rtcp_rr_report_t> parse_rtcp_receiver_report(
    const std::byte *packet,
    std::size_t length,
    std::uint32_t expected_media_ssrc = 0
  );

  /**
   * @brief Build a 28-byte RFC 3550 RTCP Sender Report (PT=200, RC=0) packet.
   */
  std::vector<std::byte> build_rtcp_sender_report(
    std::uint32_t ssrc,
    std::uint64_t ntp_timestamp,
    std::uint32_t rtp_timestamp,
    std::uint32_t packet_count,
    std::uint32_t octet_count
  );

  /**
   * @brief Build a 12-byte-header Opus RTP packet carrying `payload`.
   */
  std::vector<std::byte> build_opus_rtp_packet(
    std::uint8_t payload_type,
    bool marker,
    std::uint16_t seq,
    std::uint32_t timestamp,
    std::uint32_t ssrc,
    const std::uint8_t *payload,
    std::size_t payload_size
  );

  struct parsed_rtp_packet_t {
    std::uint8_t payload_type = 0;
    bool marker = false;
    std::uint16_t seq = 0;
    std::uint32_t timestamp = 0;
    std::uint32_t ssrc = 0;
    std::size_t payload_offset = 0;
    std::size_t payload_size = 0;
  };

  /**
   * @brief Validate and parse a standard RFC 3550 RTP packet header, extensions, and padding bounds.
   */
  std::optional<parsed_rtp_packet_t> parse_rtp_packet(
    const std::byte *packet,
    std::size_t length
  ) noexcept;

  struct nal_unit_view_t {
    const std::uint8_t *data = nullptr;
    std::size_t size = 0;
    std::size_t start_code_len = 0;
  };

  /**
   * @brief Split an Annex-B H.264/HEVC bitstream into NAL unit slices (excluding 3- or 4-byte start codes).
   */
  std::vector<nal_unit_view_t> split_annexb_nal_units(
    const std::uint8_t *data,
    std::size_t size
  );

  enum class video_codec_e {
    h264 = 0,
    hevc = 1,
    av1 = 2,
  };

  /// Universal browser libwebrtc PacketBuffer / H26xPacketBuffer hard ceiling is 2048 RTP packets
  /// (Chrome, Edge, Safari/WebKit, iOS/Android mobile browsers, Firefox). Keeping every single
  /// frame at or below 1800 RTP packets leaves 248 slots of headroom for reordering and RTX.
  constexpr std::size_t kWebRtcMaxReceiverFramePackets = 1800;
  /// Minimum bitrate floor (Kbps) for temporary oversized-IDR recovery backoff.
  constexpr int kWebRtcOversizedIdrMinBitrateKbps = 2000;
  /// Maximum consecutive halving steps before saturating at the floor bitrate.
  constexpr int kWebRtcOversizedIdrMaxBackoffSteps = 3;
  /// Maximum duration a temporary oversized-IDR bitrate backoff may stay active before auto-restore.
  constexpr std::chrono::milliseconds kWebRtcOversizedIdrBackoffTimeout {3000};

  /**
   * @brief Compute the exact number of RTP packets `create_video_rtp_packetizer` will emit
   *        for a single video frame (`data`, `size`) without heap allocation.
   *
   * Matches libdatachannel's H264RtpPacketizer / H265RtpPacketizer (Annex-B NALU split +
   * balanced FU fragmentation) and AV1RtpPacketizer (TemporalUnit OBU + SequenceHeader caching).
   */
  [[nodiscard]] std::size_t count_video_rtp_packets(
    video_codec_e codec,
    const std::uint8_t *data,
    std::size_t size,
    int packetsize
  ) noexcept;

  struct oversized_idr_action_t {
    bool drop_oversized_idr = false;
    bool request_idr = false;
    int apply_bitrate_kbps = 0;
    bool restoring_bitrate = false;
  };

  /**
   * @brief Guards WebRTC receivers against oversized IDRs (> kWebRtcMaxReceiverFramePackets).
   *
   * If an IDR itself exceeds the receiver packet-buffer ceiling, drops it before packetization,
   * temporarily halves the active encoder bitrate (down to kWebRtcOversizedIdrMinBitrateKbps),
   * and requests a smaller IDR. Restores the original bitrate immediately once a compliant IDR
   * is admitted (or after kWebRtcOversizedIdrBackoffTimeout if no IDR arrives).
   */
  class oversized_idr_guard_t {
  public:
    explicit oversized_idr_guard_t(
      std::size_t max_frame_packets = kWebRtcMaxReceiverFramePackets,
      int min_bitrate_kbps = kWebRtcOversizedIdrMinBitrateKbps,
      int max_backoff_steps = kWebRtcOversizedIdrMaxBackoffSteps,
      std::chrono::milliseconds backoff_timeout = kWebRtcOversizedIdrBackoffTimeout
    ) noexcept:
        max_frame_packets_(max_frame_packets),
        min_bitrate_kbps_(min_bitrate_kbps),
        max_backoff_steps_(max_backoff_steps),
        backoff_timeout_(backoff_timeout) {}

    [[nodiscard]] oversized_idr_action_t on_frame(
      bool is_idr,
      std::size_t exact_packets,
      int current_total_bitrate_kbps,
      std::chrono::steady_clock::time_point now
    ) noexcept;

    [[nodiscard]] bool backoff_active() const noexcept {
      return backoff_active_;
    }

    [[nodiscard]] int saved_bitrate_kbps() const noexcept {
      return saved_bitrate_kbps_;
    }

    void cancel() noexcept {
      reset();
    }

    void reset() noexcept {
      backoff_active_ = false;
      saved_bitrate_kbps_ = 0;
      backoff_bitrate_kbps_ = 0;
      backoff_steps_ = 0;
      backoff_started_at_ = {};
    }

  private:
    std::size_t max_frame_packets_;
    int min_bitrate_kbps_;
    int max_backoff_steps_;
    std::chrono::milliseconds backoff_timeout_;
    bool backoff_active_ = false;
    int saved_bitrate_kbps_ = 0;
    int backoff_bitrate_kbps_ = 0;
    int backoff_steps_ = 0;
    std::chrono::steady_clock::time_point backoff_started_at_ {};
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
   * @brief Monotonically unwraps 32-bit RFC 3550 RTP timestamps into millisecond offsets
   *        (default 48 kHz Opus clock), surviving 32-bit wraparound cleanly.
   */
  class rtp_timestamp_unwrapper_t {
  public:
    explicit rtp_timestamp_unwrapper_t(std::uint32_t clock_rate_hz = 48000u) noexcept:
        clock_rate_hz_(clock_rate_hz == 0u ? 48000u : clock_rate_hz) {}

    [[nodiscard]] std::uint32_t to_timestamp_ms(std::uint32_t rtp_ts) noexcept {
      if (!initialized_) {
        initialized_ = true;
        last_rtp_ts_ = rtp_ts;
        unwrapped_samples_ = 0ULL;
        return 0u;
      }
      const std::int32_t delta = static_cast<std::int32_t>(rtp_ts - last_rtp_ts_);
      std::uint64_t sample_pos = unwrapped_samples_;
      if (delta >= 0) {
        unwrapped_samples_ += static_cast<std::uint64_t>(delta);
        last_rtp_ts_ = rtp_ts;
        sample_pos = unwrapped_samples_;
      } else {
        const auto back = static_cast<std::uint64_t>(-static_cast<std::int64_t>(delta));
        sample_pos = (back <= unwrapped_samples_) ? (unwrapped_samples_ - back) : 0ULL;
      }
      return static_cast<std::uint32_t>((sample_pos * 1000ULL) / clock_rate_hz_);
    }

  private:
    std::uint32_t clock_rate_hz_ {48000u};
    bool initialized_ {false};
    std::uint32_t last_rtp_ts_ {0u};
    std::uint64_t unwrapped_samples_ {0ULL};
  };

  /**
   * @brief Compute the 24-bit WebRTC abs-send-time value (6.18 fixed-point seconds mod 64s).
   */
  std::uint32_t current_abs_send_time_24bit();

  /**
   * @brief Insert or update a 1-byte RFC 8285 RTP header extension (0xBEDE, id 1..14, length 1..16) in-place.
   */
  bool stamp_one_byte_rtp_extension(
    std::vector<std::byte> &rtp_packet,
    std::uint8_t ext_id,
    const std::byte *ext_data,
    std::size_t ext_len
  );

  /**
   * @brief Stamp or insert a 1-byte RTP header extension for abs-send-time (3 bytes) in-place.
   */
  bool stamp_abs_send_time_extension(
    std::vector<std::byte> &rtp_packet,
    std::uint8_t ext_id,
    std::uint32_t abs_send_time_24bit
  );

  /**
   * @brief Stamp or insert a 1-byte RTP header extension for SDR BT.709 color-space (4 bytes) in-place.
   */
  bool stamp_color_space_extension(
    std::vector<std::byte> &rtp_packet,
    std::uint8_t ext_id,
    bool full_range
  );

  struct fast_abr_sample_t {
    bool ready = false;
    double effective_loss_pct = 0.0;
    double rr_loss_pct = 0.0;
    double rtx_loss_pct = 0.0;
    double rtt_ms = 0.0;
    std::uint64_t delta_packets = 0;
  };

  /**
   * @brief Host-independent fast ABR sampler combining RTCP RR and NACK/RTX retransmission ratios.
   */
  class fast_abr_tracker_t {
  public:
    explicit fast_abr_tracker_t(
      std::chrono::milliseconds min_interval = std::chrono::milliseconds(200),
      std::uint64_t min_delta_packets = 40
    ) noexcept:
        min_interval_(min_interval < std::chrono::milliseconds(0) ? std::chrono::milliseconds(0) : min_interval),
        min_delta_packets_(min_delta_packets < 1u ? 1u : min_delta_packets) {}

    [[nodiscard]] static constexpr std::uint32_t compact_ntp(std::uint64_t ntp_timestamp) noexcept {
      return static_cast<std::uint32_t>((ntp_timestamp >> 16) & 0xFFFFFFFFULL);
    }

    [[nodiscard]] static double rr_fraction_loss_pct(std::uint8_t fraction_lost) noexcept;

    [[nodiscard]] static double compute_rr_rtt_ms(
      std::uint32_t lsr,
      std::uint32_t dlsr,
      std::uint32_t now_compact_ntp
    ) noexcept;

    [[nodiscard]] fast_abr_sample_t evaluate(
      std::chrono::steady_clock::time_point now,
      std::uint64_t packets_sent,
      std::uint64_t rtx_sent,
      std::uint64_t rtx_missed,
      const std::optional<rtcp_rr_report_t> &rr_opt = std::nullopt,
      std::uint64_t now_ntp_timestamp = 0
    ) noexcept;

    void reset() noexcept;

  private:
    std::chrono::milliseconds min_interval_;
    std::uint64_t min_delta_packets_;
    bool initialized_ = false;
    std::chrono::steady_clock::time_point window_start_ {};
    std::uint64_t last_packets_sent_ = 0;
    std::uint64_t last_rtx_sent_ = 0;
    std::uint64_t last_rtx_missed_ = 0;
    bool has_last_rr_ = false;
    std::uint32_t last_rr_ext_seq_ = 0;
    std::optional<rtcp_rr_report_t> pending_rr_;
    std::uint64_t pending_rr_ntp_ = 0;
  };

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

  using rtx_packet_cache_t = rtx_cache_t;

#if !defined(SUNSHINE_ENABLE_WEBRTC) || SUNSHINE_ENABLE_WEBRTC
  struct video_rtp_packetizer_config_t {
    bool use_hevc = false;
    video_codec_e codec = video_codec_e::h264;
    std::uint32_t ssrc = 0;
    std::string cname;
    std::uint8_t payload_type = 96;
    int packetsize = 1200;
    std::uint8_t playout_delay_ext_id = 0;
    std::uint8_t mid_ext_id = 0;
    std::string mid;
  };

  struct video_rtp_packetizer_t {
    std::shared_ptr<rtc::RtpPacketizationConfig> config;
    std::shared_ptr<rtc::RtpPacketizer> packetizer;
  };

  /**
   * @brief Create a configured H.264 or H.265 Annex-B RTP packetizer (playout-delay + MID + MTU fragmenting).
   */
  video_rtp_packetizer_t create_video_rtp_packetizer(const video_rtp_packetizer_config_t &cfg);

  /**
   * @brief Packetize a single Annex-B video access unit into RTP packets at `rtp_timestamp`.
   */
  rtc::message_vector packetize_video_frame(
    rtc::RtpPacketizer &packetizer,
    std::uint8_t payload_type,
    std::uint32_t rtp_timestamp,
    const std::uint8_t *data,
    std::size_t size
  );

  /**
   * @brief libdatachannel MediaHandler dispatching RTCP NACK, PLI/FIR, REMB, and RR via callbacks.
   */
  class video_rtcp_handler_t final: public rtc::MediaHandler {
  public:
    using nack_callback_t = std::function<void(const std::vector<std::uint16_t> &, const rtc::message_callback &)>;
    using pli_callback_t = std::function<void()>;
    using remb_callback_t = std::function<void(std::uint64_t)>;
    using rr_callback_t = std::function<void(const rtcp_rr_report_t &)>;

    video_rtcp_handler_t(
      std::uint32_t media_ssrc,
      nack_callback_t on_nack,
      pli_callback_t on_pli,
      remb_callback_t on_remb = {},
      rr_callback_t on_rr = {}
    );

    void outgoing(rtc::message_vector &messages, [[maybe_unused]] const rtc::message_callback &send) override;
    void incoming(rtc::message_vector &messages, const rtc::message_callback &send) override;

  private:
    std::uint32_t media_ssrc_;
    nack_callback_t on_nack_;
    pli_callback_t on_pli_;
    remb_callback_t on_remb_;
    rr_callback_t on_rr_;
  };
#endif
}  // namespace webrtc
