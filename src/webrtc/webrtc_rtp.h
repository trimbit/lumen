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

  using rtx_packet_cache_t = rtx_cache_t;

#if !defined(SUNSHINE_ENABLE_WEBRTC) || SUNSHINE_ENABLE_WEBRTC
  struct video_rtp_packetizer_config_t {
    bool use_hevc = false;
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
