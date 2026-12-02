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
    bool full_range = false;
    bool enable_abr = false;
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

  /**
   * @brief Validate that an HTTP Origin header matches the request Host for same-origin HTTPS requests.
   */
  bool is_same_origin(std::string_view origin, std::string_view host);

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

  private:
    bool dropping_until_idr_ = false;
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
