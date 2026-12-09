/**
 * @file src/stream.cpp
 * @brief Definitions for the streaming protocols.
 */

// standard includes
#include <cmath>
#include <cstring>
#include <format>
#include <fstream>
#include <future>
#include <list>
#include <queue>
#include <unordered_map>
#include <unordered_set>

// lib includes
#include <boost/endian/arithmetic.hpp>
#include <openssl/err.h>

extern "C" {
  // clang-format off
#include <moonlight-common-c/src/Limelight-internal.h>
#include "rswrapper.h"
  // clang-format on
}

// local includes
#include "abr.h"
#include "clipboard.h"
#include "clipboard_file_pull.h"
#include "config.h"
#include "display_device.h"
#include "globals.h"
#include "input.h"
#include "logging.h"
#include "mic_mixer.h"
#include "network.h"
#include "platform/common.h"
#ifdef __APPLE__
  #include "platform/macos/hdr_capture.h"
#endif
#include "process.h"
#include "stream.h"
#include "sync.h"
#include "system_tray.h"
#include "thread_safe.h"
#include "utility.h"
#include "video_fec.h"
#include "video_pacing.h"
#include "webrtc_transport.h"

#define IDX_START_A 0
#define IDX_START_B 1
#define IDX_INVALIDATE_REF_FRAMES 2
#define IDX_LOSS_STATS 3
#define IDX_INPUT_DATA 5
#define IDX_RUMBLE_DATA 6
#define IDX_TERMINATION 7
#define IDX_PERIODIC_PING 8
#define IDX_REQUEST_IDR_FRAME 9
#define IDX_ENCRYPTED 10
#define IDX_HDR_MODE 11
#define IDX_RUMBLE_TRIGGER_DATA 12
#define IDX_SET_MOTION_EVENT 13
#define IDX_SET_RGB_LED 14
#define IDX_SET_ADAPTIVE_TRIGGERS 15
#define IDX_MIC_DATA 16
#define IDX_MIC_CONFIG 17
#define IDX_DYNAMIC_PARAM_CHANGE 18
#define IDX_CLIPBOARD 20

static const short packetTypes[] = {
  0x0305,  // Start A
  0x0307,  // Start B
  0x0301,  // Invalidate reference frames
  0x0201,  // Loss Stats
  0x0204,  // Frame Stats (unused)
  0x0206,  // Input data
  0x010b,  // Rumble data
  0x0109,  // Termination
  0x0200,  // Periodic Ping
  0x0302,  // IDR frame
  0x0001,  // fully encrypted
  0x010e,  // HDR mode
  0x5500,  // Rumble triggers (Sunshine protocol extension)
  0x5501,  // Set motion event (Sunshine protocol extension)
  0x5502,  // Set RGB LED (Sunshine protocol extension)
  0x5503,  // Set Adaptive triggers (Sunshine protocol extension)
  0x5504,  // Reserved: Microphone data (Foundation Sunshine extension)
  0x5505,  // Reserved: Microphone config (Foundation Sunshine extension)
  0x5506,  // Reserved: Dynamic parameter change (Foundation Sunshine extension)
  0x5507,  // Reserved: Resolution change (Foundation Sunshine extension)
  0x5508,  // Clipboard sync (Foundation Sunshine extension)
};

namespace asio = boost::asio;
namespace sys = boost::system;

using asio::ip::tcp;
using asio::ip::udp;

using namespace std::literals;

namespace stream {

  enum class socket_e : int {
    video,  ///< Video
    audio,  ///< Audio
  };

  constexpr std::uint32_t MIC_PACKET_MAGIC = 0x12345678;
  constexpr std::uint8_t MIC_PACKET_TYPE_OPUS = 0x61;

#pragma pack(push, 1)

  struct video_short_frame_header_t {
    uint8_t *payload() {
      return (uint8_t *) (this + 1);
    }

    std::uint8_t headerType;  // Always 0x01 for short headers

    // Sunshine extension
    // Frame processing latency, in 1/10 ms units
    //     zero when the frame is repeated or there is no backend implementation
    boost::endian::little_uint16_at frame_processing_latency;

    // Currently known values:
    // 1 = Normal P-frame
    // 2 = IDR-frame
    // 4 = P-frame with intra-refresh blocks
    // 5 = P-frame after reference frame invalidation
    std::uint8_t frameType;

    // Length of the final packet payload for codecs that cannot handle
    // zero padding, such as AV1 (Sunshine extension).
    boost::endian::little_uint16_at lastPayloadLen;

    std::uint8_t unknown[2];
  };

  static_assert(
    sizeof(video_short_frame_header_t) == 8,
    "Short frame header must be 8 bytes"
  );

  struct video_packet_raw_t {
    uint8_t *payload() {
      return (uint8_t *) (this + 1);
    }

    RTP_PACKET rtp;
    char reserved[4];

    NV_VIDEO_PACKET packet;
  };

  struct video_packet_enc_prefix_t {
    std::uint8_t iv[12];  // 12-byte IV is ideal for AES-GCM
    std::uint32_t frameNumber;
    std::uint8_t tag[16];
  };

  struct audio_packet_t {
    RTP_PACKET rtp;
  };

  struct control_header_v2 {
    std::uint16_t type;
    std::uint16_t payloadLength;

    uint8_t *payload() {
      return (uint8_t *) (this + 1);
    }
  };

  struct control_terminate_t {
    control_header_v2 header;

    std::uint32_t ec;
  };

  struct control_rumble_t {
    control_header_v2 header;

    std::uint32_t useless;

    std::uint16_t id;
    std::uint16_t lowfreq;
    std::uint16_t highfreq;
  };

  struct control_rumble_triggers_t {
    control_header_v2 header;

    std::uint16_t id;
    std::uint16_t left;
    std::uint16_t right;
  };

  struct control_set_motion_event_t {
    control_header_v2 header;

    std::uint16_t id;
    std::uint16_t reportrate;
    std::uint8_t type;
  };

  struct control_set_rgb_led_t {
    control_header_v2 header;

    std::uint16_t id;
    std::uint8_t r;
    std::uint8_t g;
    std::uint8_t b;
  };

  struct control_adaptive_triggers_t {
    control_header_v2 header;

    std::uint16_t id;
    /**
     * 0x04 - Right trigger
     * 0x08 - Left trigger
     */
    std::uint8_t event_flags;
    std::uint8_t type_left;
    std::uint8_t type_right;
    std::uint8_t left[DS_EFFECT_PAYLOAD_SIZE];
    std::uint8_t right[DS_EFFECT_PAYLOAD_SIZE];
  };

  struct control_hdr_mode_t {
    control_header_v2 header;

    std::uint8_t enabled;

    // Sunshine protocol extension
    SS_HDR_METADATA metadata;
  };

  typedef struct control_encrypted_t {
    std::uint16_t encryptedHeaderType;  // Always LE 0x0001
    std::uint16_t length;  // sizeof(seq) + 16 byte tag + secondary header and data

    // seq is accepted as an arbitrary value in Moonlight
    std::uint32_t seq;  // Monotonically increasing sequence number (used as IV for AES-GCM)

    uint8_t *payload() {
      return (uint8_t *) (this + 1);
    }

    // encrypted control_header_v2 and payload data follow
  } *control_encrypted_p;

  struct audio_fec_packet_t {
    RTP_PACKET rtp;
    AUDIO_FEC_HEADER fecHeader;
  };

  struct mic_packet_t {
    RTP_PACKET rtp;
  };

  struct rtp_packet_ext_t {
    std::uint8_t header;
    std::uint16_t packetType;
    std::uint16_t sequenceNumber;
    std::uint32_t timestamp;
    std::uint32_t ssrc;
  };

#pragma pack(pop)

  constexpr std::size_t round_to_pkcs7_padded(std::size_t size) {
    return ((size + 15) / 16) * 16;
  }

  constexpr std::size_t MAX_AUDIO_PACKET_SIZE = 1400;

  using audio_aes_t = std::array<char, round_to_pkcs7_padded(MAX_AUDIO_PACKET_SIZE)>;

  using av_session_id_t = std::variant<asio::ip::address, std::string>;  // IP address or SS-Ping-Payload from RTSP handshake
  using message_queue_t = std::shared_ptr<safe::queue_t<std::pair<udp::endpoint, std::string>>>;
  using message_queue_queue_t = std::shared_ptr<safe::queue_t<std::tuple<socket_e, av_session_id_t, message_queue_t>>>;

  // return bytes written on success
  // return -1 on error
  static inline int encode_audio(bool encrypted, const audio::buffer_t &plaintext, uint8_t *destination, crypto::aes_t &iv, crypto::cipher::cbc_t &cbc) {
    // If encryption isn't enabled
    if (!encrypted) {
      std::copy(std::begin(plaintext), std::end(plaintext), destination);
      return (int) plaintext.size();
    }

    return cbc.encrypt(std::string_view {(char *) std::begin(plaintext), plaintext.size()}, destination, &iv);
  }

  static inline void while_starting_do_nothing(std::atomic<session::state_e> &state) {
    while (state.load(std::memory_order_acquire) == session::state_e::STARTING) {
      std::this_thread::sleep_for(1ms);
    }
  }

  class control_server_t {
  public:
    int bind(net::af_e address_family, std::uint16_t port) {
      _host.reset();
      _host = net::host_create(address_family, _addr, port);

      return !(bool) _host;
    }

    // Get session associated with address.
    // If none are found, try to find a session not yet claimed. (It will be marked by a port of value 0
    // If none of those are found, return nullptr
    session_t *get_session(const net::peer_t peer, uint32_t connect_data);

    // Circular dependency:
    //   iterate refers to session
    //   session refers to broadcast_ctx_t
    //   broadcast_ctx_t refers to control_server_t
    // Therefore, iterate is implemented further down the source file
    void iterate(std::chrono::milliseconds timeout);

    /**
     * @brief Call the handler for a given control stream message.
     * @param type The message type.
     * @param session The session the message was received on.
     * @param payload The payload of the message.
     * @param reinjected `true` if this message is being reprocessed after decryption.
     */
    void call(std::uint16_t type, session_t *session, const std::string_view &payload, bool reinjected);

    void map(uint16_t type, std::function<void(session_t *, const std::string_view &)> cb) {
      _map_type_cb.emplace(type, std::move(cb));
    }

    int send(const std::string_view &payload, net::peer_t peer) {
      auto packet = enet_packet_create(payload.data(), payload.size(), ENET_PACKET_FLAG_RELIABLE);
      if (enet_peer_send(peer, 0, packet)) {
        enet_packet_destroy(packet);

        return -1;
      }

      return 0;
    }

    void flush() {
      enet_host_flush(_host.get());
    }

    // Callbacks
    std::unordered_map<std::uint16_t, std::function<void(session_t *, const std::string_view &)>> _map_type_cb;

    // All active sessions (including those still waiting for a peer to connect)
    sync_util::sync_t<std::vector<session_t *>> _sessions;

    // ENet peer to session mapping for sessions with a peer connected
    sync_util::sync_t<std::map<net::peer_t, session_t *>> _peer_to_session;

    ENetAddress _addr;
    net::host_t _host;
  };

  struct broadcast_ctx_t {
    message_queue_queue_t message_queue_queue;

    std::thread recv_thread;
    std::thread video_thread;
    std::thread audio_thread;
    std::thread control_thread;
    std::thread mic_thread;

    asio::io_context io_context;
    asio::io_context mic_io_context;

    udp::socket video_sock {io_context};
    udp::socket audio_sock {io_context};
    udp::socket mic_sock {mic_io_context};

    control_server_t control_server;

    std::mutex mic_socket_mutex;
    std::atomic<bool> mic_socket_enabled {false};

    struct mic_cipher_ctx_t {
      crypto::cipher::cbc_t cipher;

      mic_cipher_ctx_t(const crypto::aes_t &key, bool padding):
          cipher(key, padding) {}

      mic_cipher_ctx_t(mic_cipher_ctx_t &&) noexcept = default;
      mic_cipher_ctx_t &operator=(mic_cipher_ctx_t &&) noexcept = default;
    };

    struct mic_session_ctx_t {
      std::uint32_t session_id;
      std::uint32_t key_id;
      boost::asio::ip::address client_address;
      std::optional<udp::endpoint> source_endpoint;
      std::optional<mic_cipher_ctx_t> cipher;

      mic_session_ctx_t(
        std::uint32_t session_id,
        std::uint32_t key_id,
        boost::asio::ip::address client_address,
        std::optional<mic_cipher_ctx_t> cipher
      ):
          session_id {session_id},
          key_id {key_id},
          client_address {net::normalize_address(std::move(client_address))},
          cipher {std::move(cipher)} {}
    };

    struct webrtc_mic_packet_t {
      std::uint32_t session_id;
      std::vector<std::uint8_t> opus_data;
      std::uint16_t sequence_number;
      std::optional<std::uint32_t> timestamp_ms;
    };

    std::unordered_map<std::uint32_t, std::shared_ptr<mic_session_ctx_t>> mic_sessions;
    std::mutex mic_session_mutex;
    std::atomic<std::uint32_t> mic_session_count {0};
    std::atomic<bool> mic_playout_reset_pending {false};
    std::mutex webrtc_mic_mutex;
    std::deque<webrtc_mic_packet_t> webrtc_mic_queue;
  };

  struct session_t {
    config_t config;

    safe::mail_t mail;

    std::shared_ptr<input::input_t> input;
    std::shared_ptr<webrtc::session_sink_t> webrtc;

    std::thread audioThread;
    std::thread videoThread;

    std::chrono::steady_clock::time_point pingTimeout;

    safe::shared_t<broadcast_ctx_t>::ptr_t broadcast_ref;

    boost::asio::ip::address localAddress;

    struct {
      std::string ping_payload;

      int lowseq;
      uint32_t frame_index {1};
      udp::endpoint peer;

      std::optional<crypto::cipher::gcm_t> cipher;
      std::uint64_t gcm_iv_counter;

      safe::mail_raw_t::event_t<bool> idr_events;
      safe::mail_raw_t::event_t<std::pair<int64_t, int64_t>> invalidate_ref_frames_events;
      safe::mail_raw_t::event_t<int> bitrate_events;
      safe::mail_raw_t::event_t<int> fps_cap_events;

      std::unique_ptr<platf::deinit_t> qos;
    } video;

    struct {
      crypto::cipher::cbc_t cipher;
      std::string ping_payload;

      std::uint16_t sequenceNumber;
      // avRiKeyId == util::endian::big(First (sizeof(avRiKeyId)) bytes of launch_session->iv)
      std::uint32_t avRiKeyId;
      std::uint32_t timestamp;
      udp::endpoint peer;

      util::buffer_t<char> shards;
      util::buffer_t<uint8_t *> shards_p;

      audio_fec_packet_t fec_packet;
      std::unique_ptr<platf::deinit_t> qos;
      bool enable_mic {false};
      bool mic_registered {false};
    } audio;

    struct {
      crypto::cipher::gcm_t cipher;
      crypto::aes_t legacy_input_enc_iv;  // Only used when the client doesn't support full control stream encryption
      crypto::aes_t incoming_iv;
      crypto::aes_t outgoing_iv;

      std::uint32_t connect_data;  // Used for new clients with ML_FF_SESSION_ID_V1
      std::string expected_peer_address;  // Only used for legacy clients without ML_FF_SESSION_ID_V1

      net::peer_t peer;
      std::uint32_t seq;

      platf::feedback_queue_t feedback_queue;
      safe::mail_raw_t::event_t<video::hdr_info_t> hdr_queue;
      safe::mail_raw_t::event_t<int> host_bitrate_notify_events;
    } control;

    std::uint32_t launch_session_id;

    std::string client_name;
    std::string client_address;
    std::string client_key;
    std::string client_uuid;

    video_fec::controller_t fec_controller;
    std::atomic<int> last_logged_fec_percentage {-1};
    std::atomic<int> last_budget_fec_percentage {-1};
    std::atomic<bool> fec_feedback_received {false};
    std::mutex bitrate_sync_mutex;
    std::atomic<int> wanted_total_bitrate_kbps {0};
    std::atomic<int> current_total_bitrate_kbps {0};
    std::atomic<int> current_video_bitrate_kbps {0};
    double virtual_display_scale {1.0};
    bool keep_alive_without_app {false};
    bool control_registered {false};
    std::atomic<std::uint32_t> packets_sent_since_loss_stats {0};
    std::atomic<bool> client_abr_active {false};

    std::chrono::steady_clock::time_point started_at {};
    std::uint64_t measured_video_bytes {0};
    int last_measured_video_kbps {0};
    std::chrono::steady_clock::time_point measured_video_window_start {};
    std::mutex loss_fallback_mutex;
    std::chrono::steady_clock::time_point last_loss_signal_at {};
    std::chrono::steady_clock::time_point last_fallback_abr_at {};
    int recent_idr_loss_signals = 0;

    safe::mail_raw_t::event_t<bool> shutdown_event;
    safe::signal_t controlEnd;

    std::atomic<session::state_e> state;
  };

  namespace {
    std::mutex g_active_sessions_mutex;
    std::vector<session_t *> g_active_sessions;

    std::int64_t steady_now_ms() {
      return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
    }

    bool apply_session_total_bitrate(session_t &session, int total_bitrate_kbps, bool notify_client, bool update_wanted = true) {
      if (total_bitrate_kbps <= 0 || total_bitrate_kbps > dynamic_param::max_bitrate_kbps) {
        return false;
      }

      int effective_total = 0;
      int video_kbps = 0;
      {
        std::lock_guard lg {session.bitrate_sync_mutex};

        if (update_wanted) {
          session.wanted_total_bitrate_kbps.store(total_bitrate_kbps, std::memory_order_relaxed);
        }

        const int host_max = config::host_max_bitrate_kbps();
        effective_total = total_bitrate_kbps;
        if (host_max > 0) {
          effective_total = std::min(effective_total, host_max);
        }
        const int floor_kbps = (host_max > 0 && host_max < dynamic_param::min_bitrate_kbps) ?
                                 std::max(1, host_max) :
                                 dynamic_param::min_bitrate_kbps;
        effective_total = std::max(effective_total, floor_kbps);

        // WebRTC does not use Moonlight RS-FEC; do not subtract a phantom FEC overhead from its video budget.
        const int budget_fec = session.webrtc ? 0 : static_cast<int>(session.fec_controller.percentage(100, 0, steady_now_ms()));
        video_kbps = dynamic_param::compute_video_bitrate_kbps(
          effective_total,
          budget_fec,
          session.config.audio.channels,
          session.config.audio.flags[audio::config_t::HIGH_QUALITY],
          host_max
        );

        session.last_budget_fec_percentage.store(budget_fec, std::memory_order_relaxed);
        session.current_total_bitrate_kbps.store(effective_total, std::memory_order_relaxed);
        session.current_video_bitrate_kbps.store(video_kbps, std::memory_order_relaxed);
        session.video.bitrate_events->raise(video_kbps);
      }

      if (session.webrtc) {
        session.webrtc->on_bitrate_updated(video_kbps);
      }

      if (notify_client &&
          !session.webrtc &&
          (static_cast<std::uint32_t>(session.config.mlFeatureFlags) & platf::platform_caps::bitrate_callback) != 0) {
        session.control.host_bitrate_notify_events->raise(effective_total);
      }
      return true;
    }

    bool sync_video_bitrate_for_fec(session_t &session, std::int64_t now_ms) {
      if (session.webrtc) {
        return false;
      }

      int prev_fec = -1;
      int budget_fec = 0;
      int prev_video = 0;
      int new_video = 0;
      int current_total = 0;
      {
        std::lock_guard lg {session.bitrate_sync_mutex};

        current_total = session.current_total_bitrate_kbps.load(std::memory_order_relaxed);
        if (current_total <= 0) {
          return false;
        }

        budget_fec = static_cast<int>(session.fec_controller.percentage(100, 0, now_ms));
        prev_fec = session.last_budget_fec_percentage.load(std::memory_order_relaxed);
        prev_video = session.current_video_bitrate_kbps.load(std::memory_order_relaxed);

        const auto recomputed = dynamic_param::compute_fec_rebudget_video_bitrate_kbps(
          current_total,
          prev_video,
          budget_fec,
          prev_fec,
          session.config.audio.channels,
          session.config.audio.flags[audio::config_t::HIGH_QUALITY],
          config::host_max_bitrate_kbps()
        );
        if (!recomputed) {
          return false;
        }

        new_video = *recomputed;
        session.last_budget_fec_percentage.store(budget_fec, std::memory_order_relaxed);
        session.current_video_bitrate_kbps.store(new_video, std::memory_order_relaxed);
        session.video.bitrate_events->raise(new_video);
      }

      BOOST_LOG(info) << "Video bitrate re-budgeted for "sv << session.client_key
                      << " (FEC "sv << prev_fec << "% -> "sv << budget_fec << "%): "sv
                      << prev_video << " -> "sv << new_video
                      << " Kbps (total="sv << current_total << " Kbps)"sv;
      return true;
    }

    void record_unrecoverable_frame_signal(session_t *session) {
      if (!session || session->config.fec_feedback) {
        return;
      }
      const auto now = std::chrono::steady_clock::now();
      if (session->started_at == std::chrono::steady_clock::time_point {} || (now - session->started_at) < 2s) {
        return;
      }

      int burst = 1;
      bool can_notify_abr = false;
      {
        std::lock_guard lg {session->loss_fallback_mutex};
        if (session->last_loss_signal_at != std::chrono::steady_clock::time_point {} &&
            (now - session->last_loss_signal_at) <= 2s) {
          ++session->recent_idr_loss_signals;
        } else {
          session->recent_idr_loss_signals = 1;
        }
        burst = session->recent_idr_loss_signals;
        session->last_loss_signal_at = now;

        if (burst >= 2 ||
            session->last_fallback_abr_at == std::chrono::steady_clock::time_point {} ||
            (now - session->last_fallback_abr_at) >= 1s) {
          can_notify_abr = true;
          session->last_fallback_abr_at = now;
        }
      }

      const auto now_ms = steady_now_ms();
      const bool fec_updated = session->fec_controller.report_loss_stats(5, 100, now_ms);
      if (fec_updated) {
        session->fec_feedback_received.store(true, std::memory_order_relaxed);
      }

      bool bitrate_applied = false;
      if (can_notify_abr && config::stream.auto_bitrate && !session->client_abr_active.load(std::memory_order_relaxed)) {
        const double synthetic_loss = (burst >= 2) ? 6.0 : 2.5;
        const auto action = abr::process_feedback(
          session->client_key,
          abr::network_feedback_t {
            synthetic_loss,
            0.0,
            0.0,
            0,
            session->current_total_bitrate_kbps.load(std::memory_order_relaxed),
          },
          now
        );
        if (action.new_bitrate_kbps > 0) {
          BOOST_LOG(info) << "Fallback ABR ("sv << action.reason << ") -> "sv << action.new_bitrate_kbps << " Kbps"sv;
          apply_session_total_bitrate(*session, action.new_bitrate_kbps, true, false);
          bitrate_applied = true;
        }
      }

      if (fec_updated && !bitrate_applied) {
        sync_video_bitrate_for_fec(*session, now_ms);
      }
    }
  }  // namespace

  /**
   * First part of cipher must be struct of type control_encrypted_t
   *
   * returns empty string_view on failure
   * returns string_view pointing to payload data
   */
  template<std::size_t max_payload_size>
  static inline std::string_view encode_control(session_t *session, const std::string_view &plaintext, std::array<std::uint8_t, max_payload_size> &tagged_cipher) {
    static_assert(
      max_payload_size >= sizeof(control_encrypted_t) + sizeof(crypto::cipher::tag_size),
      "max_payload_size >= sizeof(control_encrypted_t) + sizeof(crypto::cipher::tag_size)"
    );

    if (session->config.controlProtocolType != 13) {
      return plaintext;
    }

    auto seq = session->control.seq++;

    auto &iv = session->control.outgoing_iv;
    if (session->config.encryptionFlagsEnabled & SS_ENC_CONTROL_V2) {
      // We use the deterministic IV construction algorithm specified in NIST SP 800-38D
      // Section 8.2.1. The sequence number is our "invocation" field and the 'CH' in the
      // high bytes is the "fixed" field. Because each client provides their own unique
      // key, our values in the fixed field need only uniquely identify each independent
      // use of the client's key with AES-GCM in our code.
      //
      // The sequence number is 32 bits long which allows for 2^32 control stream messages
      // to be sent to each client before the IV repeats.
      iv.resize(12);
      std::copy_n((uint8_t *) &seq, sizeof(seq), std::begin(iv));
      iv[10] = 'H';  // Host originated
      iv[11] = 'C';  // Control stream
    } else {
      // Nvidia's old style encryption uses a 16-byte IV
      iv.resize(16);

      iv[0] = (std::uint8_t) seq;
    }

    auto packet = (control_encrypted_p) tagged_cipher.data();

    auto bytes = session->control.cipher.encrypt(plaintext, packet->payload(), &iv);
    if (bytes <= 0) {
      BOOST_LOG(error) << "Couldn't encrypt control data"sv;
      return {};
    }

    std::uint16_t packet_length = bytes + crypto::cipher::tag_size + sizeof(control_encrypted_t::seq);

    packet->encryptedHeaderType = util::endian::little(0x0001);
    packet->length = util::endian::little(packet_length);
    packet->seq = util::endian::little(seq);

    return std::string_view {(char *) tagged_cipher.data(), packet_length + sizeof(control_encrypted_t) - sizeof(control_encrypted_t::seq)};
  }

  int start_broadcast(broadcast_ctx_t &ctx);
  void end_broadcast(broadcast_ctx_t &ctx);

  static auto broadcast = safe::make_shared<broadcast_ctx_t>(start_broadcast, end_broadcast);

  bool open_mic_socket_locked(broadcast_ctx_t &ctx) {
    if (ctx.mic_sock.is_open()) {
      ctx.mic_socket_enabled.store(true);
      return true;
    }

    ctx.mic_socket_enabled.store(false);

    auto address_family = net::af_from_enum_string(config::sunshine.address_family);
    auto protocol = address_family == net::IPV4 ? udp::v4() : udp::v6();
    auto mic_port = net::map_port(MIC_STREAM_PORT);
    boost::system::error_code ec;

    const auto bind_address = boost::asio::ip::make_address(net::get_bind_address(address_family), ec);
    if (ec) {
      BOOST_LOG(error) << "Invalid microphone bind address: "sv << ec.message();
      return false;
    }

    ctx.mic_sock.open(protocol, ec);
    if (ec) {
      BOOST_LOG(error) << "Couldn't open Microphone socket: "sv << ec.message();
      return false;
    }

    ctx.mic_sock.bind(udp::endpoint(bind_address, mic_port), ec);
    if (ec) {
      BOOST_LOG(error) << "Couldn't bind Microphone socket to port ["sv << mic_port << "]: "sv << ec.message();
      boost::system::error_code close_ec;
      ctx.mic_sock.close(close_ec);
      return false;
    }

    ctx.mic_socket_enabled.store(true);
    BOOST_LOG(info) << "Microphone socket opened on " << bind_address << ':' << mic_port;
    return true;
  }

  void close_mic_socket_locked(broadcast_ctx_t &ctx) {
    ctx.mic_socket_enabled.store(false);

    if (!ctx.mic_sock.is_open()) {
      return;
    }

    boost::system::error_code ec;
    ctx.mic_sock.close(ec);
    if (ec && ec != boost::asio::error::bad_descriptor) {
      BOOST_LOG(warning) << "Couldn't close Microphone socket: "sv << ec.message();
    }
  }

  void cancel_mic_receive_locked(broadcast_ctx_t &ctx) {
    if (!ctx.mic_sock.is_open()) {
      return;
    }

    boost::system::error_code ec;
    ctx.mic_sock.cancel(ec);
    if (ec && ec != boost::asio::error::bad_descriptor) {
      BOOST_LOG(warning) << "Couldn't cancel Microphone receive: "sv << ec.message();
    }
  }

  bool disable_mic_socket(broadcast_ctx_t &ctx) {
    std::lock_guard<std::mutex> session_lock(ctx.mic_session_mutex);
    ctx.mic_sessions.clear();
    ctx.mic_session_count.store(0, std::memory_order_release);
    {
      std::lock_guard<std::mutex> qlock(ctx.webrtc_mic_mutex);
      ctx.webrtc_mic_queue.clear();
    }

    std::lock_guard<std::mutex> socket_lock(ctx.mic_socket_mutex);
    const auto was_open = ctx.mic_sock.is_open();
    close_mic_socket_locked(ctx);
    return was_open;
  }

  bool release_mic_session(broadcast_ctx_t &ctx, std::uint32_t session_id) {
    std::lock_guard<std::mutex> session_lock(ctx.mic_session_mutex);
    if (ctx.mic_sessions.erase(session_id) == 0) {
      return false;
    }

    {
      std::lock_guard<std::mutex> qlock(ctx.webrtc_mic_mutex);
      std::erase_if(ctx.webrtc_mic_queue, [session_id](const auto &pkt) {
        return pkt.session_id == session_id;
      });
    }

    const auto remaining_sessions = static_cast<std::uint32_t>(ctx.mic_sessions.size());
    ctx.mic_session_count.store(remaining_sessions, std::memory_order_release);
    if (remaining_sessions == 0) {
      ctx.mic_playout_reset_pending.store(true, std::memory_order_release);
    }
    if (remaining_sessions != 0) {
      return true;
    }

    std::lock_guard<std::mutex> socket_lock(ctx.mic_socket_mutex);
    cancel_mic_receive_locked(ctx);
    return true;
  }

  void setup_mic_for_session(session_t &session, const boost::asio::ip::address &client_address) {
    auto &ctx = *session.broadcast_ref.get();

    const auto should_enable_mic_encryption = (session.config.encryptionFlagsEnabled & SS_ENC_MIC) != 0;
    std::optional<broadcast_ctx_t::mic_cipher_ctx_t> cipher;
    if (should_enable_mic_encryption) {
      cipher.emplace(
        session.audio.cipher.key,
        session.audio.cipher.padding
      );
    }

    auto registration = std::make_shared<broadcast_ctx_t::mic_session_ctx_t>(
      session.launch_session_id,
      session.audio.avRiKeyId,
      client_address,
      std::move(cipher)
    );

    {
      std::lock_guard<std::mutex> session_lock(ctx.mic_session_mutex);
      std::lock_guard<std::mutex> socket_lock(ctx.mic_socket_mutex);
      if (!open_mic_socket_locked(ctx)) {
        BOOST_LOG(error) << "Failed to open microphone socket for session " << session.launch_session_id;
        return;
      }

      session.audio.mic_registered = true;
      ctx.mic_sessions[session.launch_session_id] = registration;
      ctx.mic_session_count.store(
        static_cast<std::uint32_t>(ctx.mic_sessions.size()),
        std::memory_order_release
      );
    }

    BOOST_LOG(info) << "Session " << session.launch_session_id << ": Microphone encryption "
                    << (should_enable_mic_encryption ? "ENABLED" : "DISABLED")
                    << " (registered for microphone mixing)";
  }

  session_t *control_server_t::get_session(const net::peer_t peer, uint32_t connect_data) {
    {
      // Fast path - look up existing session by peer
      auto lg = _peer_to_session.lock();
      auto it = _peer_to_session->find(peer);
      if (it != _peer_to_session->end()) {
        return it->second;
      }
    }

    // Slow path - process new session
    TUPLE_2D(peer_port, peer_addr, platf::from_sockaddr_ex((sockaddr *) &peer->address.address));
    auto lg = _sessions.lock();
    for (auto pos = std::begin(*_sessions); pos != std::end(*_sessions); ++pos) {
      auto session_p = *pos;

      // Skip WebRTC sessions (they do not use ENet control peers) and sessions
      // that are already established.
      if (session_p->webrtc || session_p->control.peer) {
        continue;
      }

      // Identify the connection by the unique connect data if the client supports it.
      // Only fall back to IP address matching for clients without session ID support.
      if (session_p->config.mlFeatureFlags & ML_FF_SESSION_ID_V1) {
        if (session_p->control.connect_data != connect_data) {
          continue;
        } else {
          BOOST_LOG(debug) << "Initialized new control stream session by connect data match [v2]"sv;
        }
      } else {
        if (session_p->control.expected_peer_address != peer_addr) {
          continue;
        } else {
          BOOST_LOG(debug) << "Initialized new control stream session by IP address match [v1]"sv;
        }
      }

      // Once the control stream connection is established, RTSP session state can be torn down
      rtsp_stream::launch_session_clear(session_p->launch_session_id);

      session_p->control.peer = peer;

      // Use the local address from the control connection as the source address
      // for other communications to the client. This is necessary to ensure
      // proper routing on multi-homed hosts.
      auto local_address = platf::from_sockaddr((sockaddr *) &peer->localAddress.address);
      try {
        session_p->localAddress = boost::asio::ip::make_address(local_address);
      } catch (const boost::system::system_error &e) {
        BOOST_LOG(error) << "boost::system::system_error in address parsing: " << e.what() << " (code: " << e.code() << ")"sv;
        throw;
      }

      BOOST_LOG(debug) << "Control local address ["sv << local_address << ']';
      BOOST_LOG(debug) << "Control peer address ["sv << peer_addr << ':' << peer_port << ']';

      // Insert this into the map for O(1) lookups in the future
      auto ptslg = _peer_to_session.lock();
      _peer_to_session->emplace(peer, session_p);
      return session_p;
    }

    return nullptr;
  }

  /**
   * @brief Call the handler for a given control stream message.
   * @param type The message type.
   * @param session The session the message was received on.
   * @param payload The payload of the message.
   * @param reinjected `true` if this message is being reprocessed after decryption.
   */
  void control_server_t::call(std::uint16_t type, session_t *session, const std::string_view &payload, bool reinjected) {
    // If we are using the encrypted control stream protocol, drop any messages that come off the wire unencrypted
    if (session->config.controlProtocolType == 13 && !reinjected && type != packetTypes[IDX_ENCRYPTED]) {
      BOOST_LOG(error) << "Dropping unencrypted message on encrypted control stream: "sv << util::hex(type).to_string_view();
      return;
    }

    auto cb = _map_type_cb.find(type);
    if (cb == std::end(_map_type_cb)) {
      BOOST_LOG(debug)
        << "type [Unknown] { "sv << util::hex(type).to_string_view() << " }"sv << std::endl
        << "---data---"sv << std::endl
        << util::hex_vec(payload) << std::endl
        << "---end data---"sv;
    } else {
      cb->second(session, payload);
    }
  }

  void control_server_t::iterate(std::chrono::milliseconds timeout) {
    ENetEvent event;
    auto res = enet_host_service(_host.get(), &event, (enet_uint32) timeout.count());

    if (res > 0) {
      auto session = get_session(event.peer, event.data);
      if (!session) {
        BOOST_LOG(warning) << "Rejected connection from ["sv << platf::from_sockaddr((sockaddr *) &event.peer->address.address) << "]: it's not properly set up"sv;
        enet_peer_disconnect_now(event.peer, 0);

        return;
      }

      session->pingTimeout = std::chrono::steady_clock::now() + config::stream.ping_timeout;

      switch (event.type) {
        case ENET_EVENT_TYPE_RECEIVE:
          {
            net::packet_t packet {event.packet};

            auto type = *(std::uint16_t *) packet->data;
            std::string_view payload {(char *) packet->data + sizeof(type), packet->dataLength - sizeof(type)};

            call(type, session, payload, false);
          }
          break;
        case ENET_EVENT_TYPE_CONNECT:
          BOOST_LOG(info) << "CLIENT CONNECTED"sv;
          break;
        case ENET_EVENT_TYPE_DISCONNECT:
          BOOST_LOG(info) << "CLIENT DISCONNECTED"sv;
          // No more clients to send video data to ^_^
          if (session->state == session::state_e::RUNNING) {
            session::stop(*session);
          }
          break;
        case ENET_EVENT_TYPE_NONE:
          break;
      }
    }
  }

  namespace fec {
    using rs_t = util::safe_ptr<reed_solomon, [](reed_solomon *rs) {
      reed_solomon_release(rs);
    }>;

    // reed_solomon_encode() is strictly read-only on reed_solomon* (it only reads the
    // precomputed Cauchy parity matrix rs->p). Caching instances per sender thread by
    // (data_shards, parity_shards) avoids 120~240 malloc+free+matrix-build calls/sec at
    // high bitrates while remaining lock-free on the hot path and bounded in memory.
    class rs_encoder_cache_t {
    public:
      static constexpr size_t kMaxEntries = 64;

      reed_solomon *acquire(size_t data_shards, size_t parity_shards) {
        if (data_shards == 0 || parity_shards == 0 || data_shards + parity_shards > DATA_SHARDS_MAX) {
          return nullptr;
        }
        const auto key = make_key(data_shards, parity_shards);
        if (auto it = index_.find(key); it != index_.end()) {
          ++hits_;
          lru_.splice(lru_.begin(), lru_, it->second);
          return it->second->rs.get();
        }

        rs_t created {reed_solomon_new(static_cast<int>(data_shards), static_cast<int>(parity_shards))};
        if (!created) {
          return nullptr;
        }

        ++misses_;
        if (lru_.size() >= kMaxEntries) {
          index_.erase(lru_.back().key);
          lru_.pop_back();
        }

        auto *raw = created.get();
        lru_.push_front(entry_t {key, std::move(created)});
        index_.emplace(key, lru_.begin());
        return raw;
      }

      void clear() {
        index_.clear();
        lru_.clear();
        hits_ = 0;
        misses_ = 0;
      }

      size_t size() const {
        return lru_.size();
      }

      uint64_t hits() const {
        return hits_;
      }

      uint64_t misses() const {
        return misses_;
      }

    private:
      struct entry_t {
        uint32_t key;
        rs_t rs;
      };

      static uint32_t make_key(size_t data_shards, size_t parity_shards) {
        return (static_cast<uint32_t>(data_shards) << 16) | static_cast<uint32_t>(parity_shards);
      }

      std::list<entry_t> lru_;
      std::unordered_map<uint32_t, std::list<entry_t>::iterator> index_;
      uint64_t hits_ = 0;
      uint64_t misses_ = 0;
    };

    inline rs_encoder_cache_t &thread_rs_cache() {
      thread_local rs_encoder_cache_t cache;
      return cache;
    }

    struct fec_block_plan_t {
      int fec_percentage = 0;
      size_t fec_blocks_needed = 1;
      size_t unconstrained_blocks_needed = 1;
      bool degraded = false;
      bool skipped = false;
    };

    // Moonlight's 2-bit multiFecBlocks header allows at most 4 FEC blocks per frame.
    // When FEC is 0%, there is no RS(255) shard cap (10-bit fecInfo supports up to 1023
    // shards per block) so we never falsely report "Skipping FEC". When FEC > 0% and a large
    // frame would need > 4 blocks at the requested percentage, gracefully lower the FEC
    // percentage to the highest level that fits within 4 RS(255) blocks before dropping to 0%.
    static fec_block_plan_t plan_video_fec_blocks(
      size_t frame_data_shards,
      int requested_fec_pct,
      int min_parity_shards
    ) {
      constexpr size_t kMaxFecBlocks = 4;
      const size_t safe_shards = std::max<size_t>(1, frame_data_shards);

      if (requested_fec_pct <= 0) {
        const size_t blocks = std::clamp<size_t>(
          (safe_shards + DATA_SHARDS_MAX - 1) / DATA_SHARDS_MAX,
          1,
          kMaxFecBlocks
        );
        return fec_block_plan_t {0, blocks, blocks, false, false};
      }

      const size_t max_data_shards_per_block =
        (static_cast<size_t>(DATA_SHARDS_MAX) * 100) / static_cast<size_t>(100 + requested_fec_pct);
      const size_t safe_max_per_block = std::max<size_t>(1, max_data_shards_per_block);
      const size_t blocks_needed = (safe_shards + safe_max_per_block - 1) / safe_max_per_block;

      if (blocks_needed <= kMaxFecBlocks) {
        return fec_block_plan_t {requested_fec_pct, blocks_needed, blocks_needed, false, false};
      }

      // Try fitting within 4 RS(255) blocks by reducing the FEC percentage before disabling it.
      const size_t max_block_data = (safe_shards + kMaxFecBlocks - 1) / kMaxFecBlocks;
      const size_t avail_parity =
        (max_block_data < DATA_SHARDS_MAX) ? (static_cast<size_t>(DATA_SHARDS_MAX) - max_block_data) : 0;
      const size_t required_min_parity = std::max<size_t>(1, static_cast<size_t>(std::max(0, min_parity_shards)));

      if (avail_parity >= required_min_parity) {
        const int reduced_pct = static_cast<int>((avail_parity * 100) / max_block_data);
        if (reduced_pct >= 1) {
          return fec_block_plan_t {reduced_pct, kMaxFecBlocks, blocks_needed, true, false};
        }
      }

      return fec_block_plan_t {0, kMaxFecBlocks, blocks_needed, false, true};
    }

    struct fec_t {
      size_t data_shards;
      size_t nr_shards;
      size_t percentage;

      size_t blocksize;
      size_t last_shard_size;
      size_t prefixsize;
      util::buffer_t<char> shards;
      util::buffer_t<char> headers;
      util::buffer_t<uint8_t *> shards_p;

      std::vector<platf::buffer_descriptor_t> payload_buffers;

      char *data(size_t el) {
        return (char *) shards_p[el];
      }

      char *prefix(size_t el) {
        return prefixsize ? &headers[el * prefixsize] : nullptr;
      }

      size_t shard_size(size_t el) const {
        return (el + 1 == nr_shards) ? last_shard_size : blocksize;
      }

      size_t size() const {
        return nr_shards;
      }
    };

    static fec_t encode(const std::string_view &payload, size_t blocksize, size_t fecpercentage, size_t minparityshards, size_t prefixsize) {
      auto payload_size = payload.size();

      auto pad = payload_size % blocksize != 0;

      auto aligned_data_shards = payload_size / blocksize;
      auto data_shards = aligned_data_shards + (pad ? 1 : 0);
      auto parity_shards = (data_shards * fecpercentage + 99) / 100;

      // increase the FEC percentage for this frame if the parity shard minimum is not met
      if (parity_shards < minparityshards && fecpercentage != 0) {
        parity_shards = minparityshards;
        fecpercentage = (100 * parity_shards) / data_shards;

        BOOST_LOG(verbose) << "Increasing FEC percentage to "sv << fecpercentage << " to meet parity shard minimum"sv << std::endl;
      }

      auto nr_shards = data_shards + parity_shards;
      const bool needs_zero_pad = pad && fecpercentage != 0;
      const size_t last_shard_size = (pad && fecpercentage == 0) ? (payload_size - aligned_data_shards * blocksize) : blocksize;

      // If we need to store a zero-padded data shard, allocate that first to
      // to keep the shards in order and reduce buffer fragmentation
      auto parity_shard_offset = needs_zero_pad ? 1 : 0;
      util::buffer_t<char> shards {(parity_shard_offset + parity_shards) * blocksize};
      util::buffer_t<uint8_t *> shards_p {nr_shards};
      std::vector<platf::buffer_descriptor_t> payload_buffers;
      payload_buffers.reserve(2);

      // Point into the payload buffer for all except the final padded data shard
      auto next = std::begin(payload);
      for (auto x = 0; x < aligned_data_shards; ++x) {
        shards_p[x] = (uint8_t *) next;
        next += blocksize;
      }
      if (aligned_data_shards > 0) {
        payload_buffers.emplace_back(std::begin(payload), aligned_data_shards * blocksize);
      }

      if (needs_zero_pad) {
        // Reed-Solomon FEC requires equal-sized shards, so zero-pad the final data shard.
        shards_p[aligned_data_shards] = (uint8_t *) &shards[0];

        // GCC doesn't figure out that std::copy_n() can be replaced with memcpy() here
        // and ends up compiling a horribly slow element-by-element copy loop, so we
        // help it by using memcpy()/memset() directly.
        auto copy_len = std::min<size_t>(blocksize, std::end(payload) - next);
        std::memcpy(shards_p[aligned_data_shards], next, copy_len);
        if (copy_len < blocksize) {
          // Zero any additional space after the end of the payload
          std::memset(shards_p[aligned_data_shards] + copy_len, 0, blocksize - copy_len);
        }
      } else if (pad) {
        // When FEC is disabled (0%), send the final data shard at its exact unpadded length
        // instead of wasting bandwidth transmitting trailing zero padding.
        shards_p[aligned_data_shards] = (uint8_t *) next;
      }

      // Add a payload buffer describing the shard buffer when non-empty
      if (shards.size() > 0) {
        payload_buffers.emplace_back(std::begin(shards), shards.size());
      }

      if (fecpercentage != 0) {
        // Point into our allocated buffer for the parity shards
        for (auto x = 0; x < parity_shards; ++x) {
          shards_p[data_shards + x] = (uint8_t *) &shards[(parity_shard_offset + x) * blocksize];
        }

        // packets = parity_shards + data_shards
        if (auto *rs = thread_rs_cache().acquire(data_shards, parity_shards)) {
          reed_solomon_encode(rs, shards_p.begin(), (int) nr_shards, (int) blocksize);
        } else {
          BOOST_LOG(error) << "Failed to acquire RS encoder for data_shards="sv << data_shards
                           << ", parity_shards="sv << parity_shards;
        }
      }

      return {
        data_shards,
        nr_shards,
        fecpercentage,
        blocksize,
        last_shard_size,
        prefixsize,
        std::move(shards),
        util::buffer_t<char> {nr_shards * prefixsize},
        std::move(shards_p),
        std::move(payload_buffers),
      };
    }
  }  // namespace fec

  std::vector<size_t> test_fec_shard_sizes(size_t payload_size, size_t blocksize, size_t fecpercentage, size_t minparityshards) {
    std::string buf(payload_size, 'x');
    auto encoded = fec::encode(buf, blocksize, fecpercentage, minparityshards, 0);
    std::vector<size_t> sizes;
    sizes.reserve(encoded.size());
    for (size_t i = 0; i < encoded.size(); ++i) {
      sizes.push_back(encoded.shard_size(i));
    }
    return sizes;
  }

#ifdef SUNSHINE_TESTS
  struct test_fec_cache_stats_t {
    size_t entries = 0;
    uint64_t hits = 0;
    uint64_t misses = 0;
  };

  void test_fec_rs_cache_clear() {
    fec::thread_rs_cache().clear();
  }

  test_fec_cache_stats_t test_fec_rs_cache_stats() {
    const auto &c = fec::thread_rs_cache();
    return {c.size(), c.hits(), c.misses()};
  }

  bool test_fec_cached_matches_fresh(size_t payload_size, size_t blocksize, size_t fecpercentage, size_t minparityshards) {
    std::string buf(payload_size, '\0');
    for (size_t i = 0; i < buf.size(); ++i) {
      buf[i] = static_cast<char>((i * 131 + 17) & 0xFF);
    }

    auto cached = fec::encode(buf, blocksize, fecpercentage, minparityshards, 0);
    const size_t data_shards = cached.data_shards;
    const size_t parity_shards = cached.size() - data_shards;
    if (parity_shards == 0) {
      return true;
    }

    std::vector<std::vector<uint8_t>> fresh_bufs(cached.size(), std::vector<uint8_t>(blocksize, 0));
    std::vector<uint8_t *> fresh_ptrs(cached.size(), nullptr);
    for (size_t i = 0; i < data_shards; ++i) {
      std::memcpy(fresh_bufs[i].data(), cached.data(i), blocksize);
      fresh_ptrs[i] = fresh_bufs[i].data();
    }
    for (size_t i = data_shards; i < cached.size(); ++i) {
      fresh_ptrs[i] = fresh_bufs[i].data();
    }

    fec::rs_t fresh_rs {reed_solomon_new(static_cast<int>(data_shards), static_cast<int>(parity_shards))};
    if (!fresh_rs) {
      return false;
    }
    if (reed_solomon_encode(fresh_rs.get(), fresh_ptrs.data(), static_cast<int>(cached.size()), static_cast<int>(blocksize)) != 0) {
      return false;
    }

    for (size_t i = data_shards; i < cached.size(); ++i) {
      if (std::memcmp(cached.data(i), fresh_bufs[i].data(), blocksize) != 0) {
        return false;
      }
    }
    return true;
  }

  struct test_fec_block_plan_result_t {
    int fec_percentage = 0;
    size_t fec_blocks_needed = 0;
    bool degraded = false;
    bool skipped = false;
  };

  test_fec_block_plan_result_t test_plan_video_fec_blocks(size_t frame_data_shards, int requested_fec_pct, int min_parity_shards) {
    const auto plan = fec::plan_video_fec_blocks(frame_data_shards, requested_fec_pct, min_parity_shards);
    return {plan.fec_percentage, plan.fec_blocks_needed, plan.degraded, plan.skipped};
  }
#endif

  /**
   * @brief Combines two buffers and inserts new buffers at each slice boundary of the result.
   * @param insert_size The number of bytes to insert.
   * @param slice_size The number of bytes between insertions.
   * @param data1 The first data buffer.
   * @param data2 The second data buffer.
   */
  std::vector<uint8_t> concat_and_insert(uint64_t insert_size, uint64_t slice_size, const std::string_view &data1, const std::string_view &data2) {
    auto data_size = data1.size() + data2.size();
    auto pad = data_size % slice_size != 0;
    auto elements = data_size / slice_size + (pad ? 1 : 0);

    std::vector<uint8_t> result;
    result.resize(elements * insert_size + data_size);

    auto next = std::begin(data1);
    auto end = std::end(data1);
    for (auto x = 0; x < elements; ++x) {
      void *p = &result[x * (insert_size + slice_size)];

      // For the last iteration, only copy to the end of the data
      if (x == elements - 1) {
        slice_size = data_size - (x * slice_size);
      }

      // Test if this slice will extend into the next buffer
      if (next + slice_size > end) {
        // Copy the first portion from the first buffer
        auto copy_len = end - next;
        std::copy(next, end, (char *) p + insert_size);

        // Copy the remaining portion from the second buffer
        next = std::begin(data2);
        end = std::end(data2);
        std::copy(next, next + (slice_size - copy_len), (char *) p + copy_len + insert_size);
        next += slice_size - copy_len;
      } else {
        std::copy(next, next + slice_size, (char *) p + insert_size);
        next += slice_size;
      }
    }

    return result;
  }

  std::vector<uint8_t> replace(const std::string_view &original, const std::string_view &old, const std::string_view &_new) {
    std::vector<uint8_t> replaced;
    replaced.reserve(original.size() + _new.size() - old.size());

    auto begin = std::begin(original);
    auto end = std::end(original);
    auto next = std::search(begin, end, std::begin(old), std::end(old));

    std::copy(begin, next, std::back_inserter(replaced));
    if (next != end) {
      std::copy(std::begin(_new), std::end(_new), std::back_inserter(replaced));
      std::copy(next + old.size(), end, std::back_inserter(replaced));
    }

    return replaced;
  }

  /**
   * @brief Pass gamepad feedback data back to the client.
   * @param session The session object.
   * @param msg The message to pass.
   * @return 0 on success.
   */
  int send_feedback_msg(session_t *session, platf::gamepad_feedback_msg_t &msg) {
    if (!session->control.peer) {
      BOOST_LOG(warning) << "Couldn't send gamepad feedback data, still waiting for PING from Moonlight"sv;
      // Still waiting for PING from Moonlight
      return -1;
    }

    std::string payload;
    if (msg.type == platf::gamepad_feedback_e::rumble) {
      control_rumble_t plaintext;
      plaintext.header.type = packetTypes[IDX_RUMBLE_DATA];
      plaintext.header.payloadLength = sizeof(plaintext) - sizeof(control_header_v2);

      auto &data = msg.data.rumble;

      plaintext.useless = 0xC0FFEE;
      plaintext.id = util::endian::little(msg.id);
      plaintext.lowfreq = util::endian::little(data.lowfreq);
      plaintext.highfreq = util::endian::little(data.highfreq);

      BOOST_LOG(verbose) << "Rumble: "sv << msg.id << " :: "sv << util::hex(data.lowfreq).to_string_view() << " :: "sv << util::hex(data.highfreq).to_string_view();
      std::array<std::uint8_t, sizeof(control_encrypted_t) + crypto::cipher::round_to_pkcs7_padded(sizeof(plaintext)) + crypto::cipher::tag_size>
        encrypted_payload;

      payload = encode_control(session, util::view(plaintext), encrypted_payload);
    } else if (msg.type == platf::gamepad_feedback_e::rumble_triggers) {
      control_rumble_triggers_t plaintext;
      plaintext.header.type = packetTypes[IDX_RUMBLE_TRIGGER_DATA];
      plaintext.header.payloadLength = sizeof(plaintext) - sizeof(control_header_v2);

      auto &data = msg.data.rumble_triggers;

      plaintext.id = util::endian::little(msg.id);
      plaintext.left = util::endian::little(data.left_trigger);
      plaintext.right = util::endian::little(data.right_trigger);

      BOOST_LOG(verbose) << "Rumble triggers: "sv << msg.id << " :: "sv << util::hex(data.left_trigger).to_string_view() << " :: "sv << util::hex(data.right_trigger).to_string_view();
      std::array<std::uint8_t, sizeof(control_encrypted_t) + crypto::cipher::round_to_pkcs7_padded(sizeof(plaintext)) + crypto::cipher::tag_size>
        encrypted_payload;

      payload = encode_control(session, util::view(plaintext), encrypted_payload);
    } else if (msg.type == platf::gamepad_feedback_e::set_motion_event_state) {
      control_set_motion_event_t plaintext;
      plaintext.header.type = packetTypes[IDX_SET_MOTION_EVENT];
      plaintext.header.payloadLength = sizeof(plaintext) - sizeof(control_header_v2);

      auto &data = msg.data.motion_event_state;

      plaintext.id = util::endian::little(msg.id);
      plaintext.reportrate = util::endian::little(data.report_rate);
      plaintext.type = data.motion_type;

      BOOST_LOG(verbose) << "Motion event state: "sv << msg.id << " :: "sv << util::hex(data.report_rate).to_string_view() << " :: "sv << util::hex(data.motion_type).to_string_view();
      std::array<std::uint8_t, sizeof(control_encrypted_t) + crypto::cipher::round_to_pkcs7_padded(sizeof(plaintext)) + crypto::cipher::tag_size>
        encrypted_payload;

      payload = encode_control(session, util::view(plaintext), encrypted_payload);
    } else if (msg.type == platf::gamepad_feedback_e::set_rgb_led) {
      control_set_rgb_led_t plaintext;
      plaintext.header.type = packetTypes[IDX_SET_RGB_LED];
      plaintext.header.payloadLength = sizeof(plaintext) - sizeof(control_header_v2);

      auto &data = msg.data.rgb_led;

      plaintext.id = util::endian::little(msg.id);
      plaintext.r = data.r;
      plaintext.g = data.g;
      plaintext.b = data.b;

      BOOST_LOG(verbose) << "RGB: "sv << msg.id << " :: "sv << util::hex(data.r).to_string_view() << util::hex(data.g).to_string_view() << util::hex(data.b).to_string_view();
      std::array<std::uint8_t, sizeof(control_encrypted_t) + crypto::cipher::round_to_pkcs7_padded(sizeof(plaintext)) + crypto::cipher::tag_size>
        encrypted_payload;

      payload = encode_control(session, util::view(plaintext), encrypted_payload);
    } else if (msg.type == platf::gamepad_feedback_e::set_adaptive_triggers) {
      control_adaptive_triggers_t plaintext;
      plaintext.header.type = packetTypes[IDX_SET_ADAPTIVE_TRIGGERS];
      plaintext.header.payloadLength = sizeof(plaintext) - sizeof(control_header_v2);

      plaintext.id = util::endian::little(msg.id);
      plaintext.event_flags = msg.data.adaptive_triggers.event_flags;
      plaintext.type_left = msg.data.adaptive_triggers.type_left;
      std::ranges::copy(msg.data.adaptive_triggers.left, plaintext.left);
      plaintext.type_right = msg.data.adaptive_triggers.type_right;
      std::ranges::copy(msg.data.adaptive_triggers.right, plaintext.right);

      std::array<std::uint8_t, sizeof(control_encrypted_t) + crypto::cipher::round_to_pkcs7_padded(sizeof(plaintext)) + crypto::cipher::tag_size>
        encrypted_payload;

      payload = encode_control(session, util::view(plaintext), encrypted_payload);
    } else {
      BOOST_LOG(error) << "Unknown gamepad feedback message type"sv;
      return -1;
    }

    if (session->broadcast_ref->control_server.send(payload, session->control.peer)) {
      TUPLE_2D(port, addr, platf::from_sockaddr_ex((sockaddr *) &session->control.peer->address.address));
      BOOST_LOG(warning) << "Couldn't send gamepad feedback to ["sv << addr << ':' << port << ']';

      return -1;
    }

    return 0;
  }

  int send_hdr_mode(session_t *session, video::hdr_info_t hdr_info) {
    if (!session->control.peer) {
      BOOST_LOG(warning) << "Couldn't send HDR mode, still waiting for PING from Moonlight"sv;
      // Still waiting for PING from Moonlight
      return -1;
    }

    control_hdr_mode_t plaintext {};
    plaintext.header.type = packetTypes[IDX_HDR_MODE];
    plaintext.header.payloadLength = sizeof(control_hdr_mode_t) - sizeof(control_header_v2);

    plaintext.enabled = hdr_info->enabled;
    plaintext.metadata = hdr_info->metadata;

    std::array<std::uint8_t, sizeof(control_encrypted_t) + crypto::cipher::round_to_pkcs7_padded(sizeof(plaintext)) + crypto::cipher::tag_size>
      encrypted_payload;

    auto payload = encode_control(session, util::view(plaintext), encrypted_payload);
    if (session->broadcast_ref->control_server.send(payload, session->control.peer)) {
      TUPLE_2D(port, addr, platf::from_sockaddr_ex((sockaddr *) &session->control.peer->address.address));
      BOOST_LOG(warning) << "Couldn't send HDR mode to ["sv << addr << ':' << port << ']';

      return -1;
    }

    BOOST_LOG(debug) << "Sent HDR mode: " << hdr_info->enabled;
    return 0;
  }

  int send_clipboard(session_t *session, const clipboard::payload_t &payload) {
    if (!session->control.peer || payload.size() > clipboard::max_control_payload_bytes) {
      return -1;
    }

    std::vector<std::uint8_t> plaintext(sizeof(control_header_v2) + payload.size());
    auto *header = reinterpret_cast<control_header_v2 *>(plaintext.data());
    header->type = packetTypes[IDX_CLIPBOARD];
    header->payloadLength = static_cast<std::uint16_t>(payload.size());
    std::copy(payload.begin(), payload.end(), plaintext.begin() + sizeof(control_header_v2));

    constexpr auto max_plaintext = sizeof(control_header_v2) + clipboard::max_control_payload_bytes;
    std::array<std::uint8_t,
      sizeof(control_encrypted_t) + crypto::cipher::round_to_pkcs7_padded(max_plaintext) + crypto::cipher::tag_size>
      encrypted_payload;
    auto encoded = encode_control(
      session,
      std::string_view(reinterpret_cast<const char *>(plaintext.data()), plaintext.size()),
      encrypted_payload);
    if (encoded.empty() || session->broadcast_ref->control_server.send(encoded, session->control.peer)) {
      return -1;
    }
    return 0;
  }

  int send_host_bitrate_update(session_t *session, std::int32_t bitrate_kbps) {
    if (!session || !session->control.peer) {
      return -1;
    }
    if ((static_cast<std::uint32_t>(session->config.mlFeatureFlags) & platf::platform_caps::bitrate_callback) == 0) {
      return -1;
    }

    const auto param_bytes = dynamic_param::encode_bitrate_update(bitrate_kbps);
    std::array<std::uint8_t, sizeof(control_header_v2) + 8> plaintext {};
    auto *header = reinterpret_cast<control_header_v2 *>(plaintext.data());
    header->type = util::endian::little<std::uint16_t>(dynamic_param::control_type);
    header->payloadLength = util::endian::little<std::uint16_t>(static_cast<std::uint16_t>(param_bytes.size()));
    std::copy(param_bytes.begin(), param_bytes.end(), plaintext.begin() + sizeof(control_header_v2));

    std::array<std::uint8_t,
      sizeof(control_encrypted_t) + crypto::cipher::round_to_pkcs7_padded(sizeof(plaintext)) + crypto::cipher::tag_size>
      encrypted_payload;
    auto encoded = encode_control(
      session,
      std::string_view(reinterpret_cast<const char *>(plaintext.data()), plaintext.size()),
      encrypted_payload);
    if (encoded.empty() || session->broadcast_ref->control_server.send(encoded, session->control.peer)) {
      BOOST_LOG(warning) << "Couldn't send 0x5506 host bitrate update to client"sv;
      return -1;
    }
    BOOST_LOG(debug) << "Sent 0x5506 host bitrate callback: "sv << bitrate_kbps << " Kbps"sv;
    return 0;
  }

  void controlBroadcastThread(control_server_t *server) {
    server->map(packetTypes[IDX_PERIODIC_PING], [](session_t *session, const std::string_view &payload) {
      BOOST_LOG(verbose) << "type [IDX_PERIODIC_PING]"sv;
    });

    server->map(packetTypes[IDX_START_A], [&](session_t *session, const std::string_view &payload) {
      BOOST_LOG(debug) << "type [IDX_START_A]"sv;
    });

    server->map(packetTypes[IDX_START_B], [&](session_t *session, const std::string_view &payload) {
      BOOST_LOG(debug) << "type [IDX_START_B]"sv;
    });

    server->map(packetTypes[IDX_LOSS_STATS], [&](session_t *session, const std::string_view &payload) {
      if (payload.size() < 4 * sizeof(std::int32_t)) {
        return;
      }
      std::int32_t stats[4] {};
      std::memcpy(stats, payload.data(), sizeof(stats));
      const auto count = stats[0];
      const std::chrono::milliseconds t {stats[1]};
      const auto lastGoodFrame = stats[3];

      BOOST_LOG(verbose)
        << "type [IDX_LOSS_STATS]"sv << std::endl
        << "---begin stats---" << std::endl
        << "loss count since last report [" << count << ']' << std::endl
        << "time in milli since last report [" << t.count() << ']' << std::endl
        << "last good frame [" << lastGoodFrame << ']' << std::endl
        << "---end stats---";

      const auto sent = session->packets_sent_since_loss_stats.exchange(0, std::memory_order_relaxed);
      const auto now = std::chrono::steady_clock::now();
      const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();

      bool recent_idr_loss = false;
      bool can_probe_recovery = false;
      {
        std::lock_guard lg {session->loss_fallback_mutex};
        recent_idr_loss = (session->last_loss_signal_at != std::chrono::steady_clock::time_point {}) &&
                          ((now - session->last_loss_signal_at) < 1500ms);
        if (count > 0) {
          session->last_loss_signal_at = now;
        } else if (!recent_idr_loss &&
                   (session->last_loss_signal_at == std::chrono::steady_clock::time_point {} ||
                    (now - session->last_loss_signal_at) >= 2s) &&
                   (session->last_fallback_abr_at == std::chrono::steady_clock::time_point {} ||
                    (now - session->last_fallback_abr_at) >= 1s)) {
          can_probe_recovery = true;
          session->last_fallback_abr_at = now;
        }
      }

      if (count > 0) {
        const auto lost = static_cast<std::uint32_t>(count);
        const auto total_sent = std::max(sent, lost);
        const bool fec_updated = session->fec_controller.report_loss_stats(lost, total_sent, now_ms);
        if (fec_updated) {
          session->fec_feedback_received.store(true, std::memory_order_relaxed);
        }

        bool bitrate_applied = false;
        if (config::stream.auto_bitrate && !session->client_abr_active.load(std::memory_order_relaxed) && total_sent > 0) {
          const double loss_pct = std::clamp(100.0 * static_cast<double>(lost) / static_cast<double>(total_sent), 0.0, 100.0);
          const auto action = abr::process_feedback(
            session->client_key,
            abr::network_feedback_t {
              loss_pct,
              0.0,
              0.0,
              0,
              session->current_total_bitrate_kbps.load(std::memory_order_relaxed),
            },
            now
          );
          if (action.new_bitrate_kbps > 0) {
            BOOST_LOG(info) << "Fallback ABR ("sv << action.reason << ") -> "sv << action.new_bitrate_kbps << " Kbps"sv;
            apply_session_total_bitrate(*session, action.new_bitrate_kbps, true, false);
            bitrate_applied = true;
          }
        }
        if (fec_updated && !bitrate_applied) {
          sync_video_bitrate_for_fec(*session, now_ms);
        }
      } else if (!recent_idr_loss && sent > 0) {
        const bool fec_updated = session->fec_controller.report_loss_stats(0, sent, now_ms);
        if (fec_updated) {
          session->fec_feedback_received.store(true, std::memory_order_relaxed);
        }

        bool bitrate_applied = false;
        if (can_probe_recovery && config::stream.auto_bitrate && !session->client_abr_active.load(std::memory_order_relaxed)) {
          const auto action = abr::process_feedback(
            session->client_key,
            abr::network_feedback_t {
              0.0,
              0.0,
              0.0,
              0,
              session->current_total_bitrate_kbps.load(std::memory_order_relaxed),
            },
            now
          );
          if (action.new_bitrate_kbps > 0) {
            BOOST_LOG(info) << "Fallback ABR ("sv << action.reason << ") -> "sv << action.new_bitrate_kbps << " Kbps"sv;
            apply_session_total_bitrate(*session, action.new_bitrate_kbps, true, false);
            bitrate_applied = true;
          }
        }
        if (fec_updated && !bitrate_applied) {
          sync_video_bitrate_for_fec(*session, now_ms);
        }
      }
    });

    server->map(packetTypes[IDX_REQUEST_IDR_FRAME], [&](session_t *session, const std::string_view &payload) {
      BOOST_LOG(debug) << "type [IDX_REQUEST_IDR_FRAME]"sv;

      session->video.idr_events->raise(true);
      record_unrecoverable_frame_signal(session);
    });

    server->map(packetTypes[IDX_INVALIDATE_REF_FRAMES], [&](session_t *session, const std::string_view &payload) {
      auto frames = (std::int64_t *) payload.data();
      auto firstFrame = frames[0];
      auto lastFrame = frames[1];

      BOOST_LOG(debug)
        << "type [IDX_INVALIDATE_REF_FRAMES]"sv << std::endl
        << "firstFrame [" << firstFrame << ']' << std::endl
        << "lastFrame [" << lastFrame << ']';

      session->video.invalidate_ref_frames_events->raise(std::make_pair(firstFrame, lastFrame));
      record_unrecoverable_frame_signal(session);
    });

    server->map(dynamic_param::fec_summary_control_type, [](session_t *session, const std::string_view &payload) {
      if (!session->config.fec_feedback || payload.size() != 12) {
        return;
      }

      std::uint32_t values[3] {};
      std::memcpy(values, payload.data(), sizeof(values));
      const auto seq = util::endian::big(values[0]);
      const auto data = util::endian::big(values[1]);
      const auto missing = util::endian::big(values[2]);
      const auto now = std::chrono::steady_clock::now();
      const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();

      if (session->fec_controller.report_fec_summary(seq, data, missing, now_ms)) {
        session->fec_feedback_received.store(true, std::memory_order_relaxed);
        BOOST_LOG(verbose) << "0x5510 FEC summary: seq="sv << seq << ", data="sv << data << ", missing="sv << missing;
        bool bitrate_applied = false;
        if (config::stream.auto_bitrate && !session->client_abr_active.load(std::memory_order_relaxed)) {
          bool can_eval = false;
          {
            std::lock_guard lg {session->loss_fallback_mutex};
            if (session->last_fallback_abr_at == std::chrono::steady_clock::time_point {} ||
                (now - session->last_fallback_abr_at) >= 1s) {
              can_eval = true;
              session->last_fallback_abr_at = now;
            }
          }
          if (can_eval) {
            const double loss_pct = std::clamp(100.0 * static_cast<double>(missing) / static_cast<double>(data), 0.0, 100.0);
            const auto action = abr::process_feedback(
              session->client_key,
              abr::network_feedback_t {
                loss_pct,
                0.0,
                0.0,
                0,
                session->current_total_bitrate_kbps.load(std::memory_order_relaxed),
              },
              now
            );
            if (action.new_bitrate_kbps > 0) {
              BOOST_LOG(info) << "Host ABR from 0x5510 ("sv << action.reason << ") -> "sv << action.new_bitrate_kbps << " Kbps"sv;
              apply_session_total_bitrate(*session, action.new_bitrate_kbps, true, false);
              bitrate_applied = true;
            }
          }
        }
        if (!bitrate_applied) {
          sync_video_bitrate_for_fec(*session, now_ms);
        }
      }
    });

    server->map(packetTypes[IDX_DYNAMIC_PARAM_CHANGE], [](session_t *session, const std::string_view &payload) {
      std::int32_t param_type = -1;
      std::int32_t param_value = 0;
      if (!dynamic_param::decode_i32_param(payload, param_type, param_value)) {
        BOOST_LOG(warning) << "Invalid 0x5506 payload size: "sv << payload.size();
        return;
      }

      switch (static_cast<dynamic_param::type_e>(param_type)) {
        case dynamic_param::type_e::bitrate:
          if (apply_session_total_bitrate(*session, param_value, true)) {
            const int applied = session->current_total_bitrate_kbps.load(std::memory_order_relaxed);
            abr::update_current_bitrate(session->client_key, param_value, config::host_max_bitrate_kbps());
            BOOST_LOG(info) << "Dynamic 0x5506 bitrate change -> total="sv << applied
                            << " Kbps, video="sv << session->current_video_bitrate_kbps.load(std::memory_order_relaxed) << " Kbps"sv;
          } else {
            BOOST_LOG(warning) << "Rejected out-of-range 0x5506 bitrate: "sv << param_value;
          }
          break;
        case dynamic_param::type_e::fec_percentage:
          if (session->fec_controller.set_runtime_preference(param_value)) {
            session->fec_feedback_received.store(true, std::memory_order_relaxed);
            BOOST_LOG(info) << "Dynamic 0x5506 FEC preference changed to "sv << param_value;
            sync_video_bitrate_for_fec(*session, steady_now_ms());
          } else {
            BOOST_LOG(warning) << "Rejected invalid 0x5506 FEC preference: "sv << param_value;
          }
          break;
        default:
          BOOST_LOG(debug) << "Unsupported 0x5506 dynamic param type: "sv << param_type;
          break;
      }
    });

    server->map(packetTypes[IDX_INPUT_DATA], [&](session_t *session, const std::string_view &payload) {
      BOOST_LOG(debug) << "type [IDX_INPUT_DATA]"sv;

      auto tagged_cipher_length = util::endian::big(*(int32_t *) payload.data());
      std::string_view tagged_cipher {payload.data() + sizeof(tagged_cipher_length), (size_t) tagged_cipher_length};

      std::vector<uint8_t> plaintext;

      auto &cipher = session->control.cipher;
      auto &iv = session->control.legacy_input_enc_iv;
      if (cipher.decrypt(tagged_cipher, plaintext, &iv)) {
        // something went wrong :(

        BOOST_LOG(error) << "Failed to verify tag"sv;

        session::stop(*session);
        return;
      }

      if (tagged_cipher_length >= 16 + iv.size()) {
        std::copy(payload.end() - 16, payload.end(), std::begin(iv));
      }

      input::passthrough(session->input, std::move(plaintext));
    });

    server->map(packetTypes[IDX_CLIPBOARD], [](session_t *session, const std::string_view &payload) {
      if (!config::input.clipboard_sync || !clipboard::available() ||
          payload.size() > clipboard::max_control_payload_bytes) {
        return;
      }
      clipboard::payload_t bytes(payload.begin(), payload.end());
      clipboard::bridge_t::instance().on_inbound(session->launch_session_id, std::move(bytes));
    });

    server->map(packetTypes[IDX_ENCRYPTED], [server](session_t *session, const std::string_view &payload) {
      BOOST_LOG(verbose) << "type [IDX_ENCRYPTED]"sv;

      auto header = (control_encrypted_p) (payload.data() - 2);

      auto length = util::endian::little(header->length);
      auto seq = util::endian::little(header->seq);

      if (length < (16 + 4 + 4)) {
        BOOST_LOG(warning) << "Control: Runt packet"sv;
        return;
      }

      auto tagged_cipher_length = length - 4;
      std::string_view tagged_cipher {(char *) header->payload(), (size_t) tagged_cipher_length};

      auto &cipher = session->control.cipher;
      auto &iv = session->control.incoming_iv;
      if (session->config.encryptionFlagsEnabled & SS_ENC_CONTROL_V2) {
        // We use the deterministic IV construction algorithm specified in NIST SP 800-38D
        // Section 8.2.1. The sequence number is our "invocation" field and the 'CC' in the
        // high bytes is the "fixed" field. Because each client provides their own unique
        // key, our values in the fixed field need only uniquely identify each independent
        // use of the client's key with AES-GCM in our code.
        //
        // The sequence number is 32 bits long which allows for 2^32 control stream messages
        // to be received from each client before the IV repeats.
        iv.resize(12);
        std::copy_n((uint8_t *) &seq, sizeof(seq), std::begin(iv));
        iv[10] = 'C';  // Client originated
        iv[11] = 'C';  // Control stream
      } else {
        // Nvidia's old style encryption uses a 16-byte IV
        iv.resize(16);

        iv[0] = (std::uint8_t) seq;
      }

      std::vector<uint8_t> plaintext;
      if (cipher.decrypt(tagged_cipher, plaintext, &iv)) {
        // something went wrong :(

        BOOST_LOG(error) << "Failed to verify tag"sv;

        session::stop(*session);
        return;
      }

      auto type = *(std::uint16_t *) plaintext.data();
      std::string_view next_payload {(char *) plaintext.data() + 4, plaintext.size() - 4};

      if (type == packetTypes[IDX_ENCRYPTED]) {
        BOOST_LOG(error) << "Bad packet type [IDX_ENCRYPTED] found"sv;
        session::stop(*session);
        return;
      }

      // IDX_INPUT_DATA callback will attempt to decrypt unencrypted data, therefore we need pass it directly
      if (type == packetTypes[IDX_INPUT_DATA]) {
        plaintext.erase(std::begin(plaintext), std::begin(plaintext) + 4);
        input::passthrough(session->input, std::move(plaintext));
      } else {
        server->call(type, session, next_payload, true);
      }
    });

    // This thread handles latency-sensitive control messages
    platf::set_thread_name("stream::controlBroadcast");
    platf::adjust_thread_priority(platf::thread_priority_e::critical);

    // Check for both the full shutdown event and the shutdown event for this
    // broadcast to ensure we can inform connected clients of our graceful
    // termination when we shut down.
    auto shutdown_event = mail::man->event<bool>(mail::shutdown);
    auto broadcast_shutdown_event = mail::man->event<bool>(mail::broadcast_shutdown);
    while (!shutdown_event->peek() && !broadcast_shutdown_event->peek()) {
      bool has_session_awaiting_peer = false;
      bool has_desktop_webrtc_session = false;

      {
        auto lg = server->_sessions.lock();

        auto now = std::chrono::steady_clock::now();

        KITTY_WHILE_LOOP(auto pos = std::begin(*server->_sessions), pos != std::end(*server->_sessions), {
          // Don't perform additional session processing if we're shutting down
          if (shutdown_event->peek() || broadcast_shutdown_event->peek()) {
            break;
          }

          auto session = *pos;

          if (!session->webrtc && now > session->pingTimeout) {
            auto address = session->control.peer ? platf::from_sockaddr((sockaddr *) &session->control.peer->address.address) : session->control.expected_peer_address;
            BOOST_LOG(info) << address << ": Ping Timeout"sv;
            session::stop(*session);
          }

          if (session->state.load(std::memory_order_acquire) == session::state_e::STOPPING) {
            clipboard::bridge_t::instance().session_stopped(session->launch_session_id);
            clipboard_file_pull::session_stopped(session->launch_session_id);
            pos = server->_sessions->erase(pos);

            if (session->control.peer) {
              {
                auto ptslg = server->_peer_to_session.lock();
                server->_peer_to_session->erase(session->control.peer);
              }

              enet_peer_disconnect_now(session->control.peer, 0);
            }

            session->controlEnd.raise(true);
            continue;
          }

          // Remember if we have a session that's waiting for a peer to connect to the
          // control stream. This ensures the clients are properly notified even when
          // the app terminates before they finish connecting.
          if (session->webrtc) {
            // WebRTC sessions manage their own control/input DataChannels.
            if (session->keep_alive_without_app) {
              has_desktop_webrtc_session = true;
            }
          } else if (!session->control.peer) {
            has_session_awaiting_peer = true;
          } else {
            auto &feedback_queue = session->control.feedback_queue;
            while (feedback_queue->peek()) {
              auto feedback_msg = feedback_queue->pop();

              send_feedback_msg(session, *feedback_msg);
            }

            auto &hdr_queue = session->control.hdr_queue;
            while (session->control.peer && hdr_queue->peek()) {
              auto hdr_info = hdr_queue->pop();

              send_hdr_mode(session, std::move(hdr_info));
            }

            auto &bitrate_notify_queue = session->control.host_bitrate_notify_events;
            while (session->control.peer && bitrate_notify_queue->peek()) {
              if (auto target_kbps = bitrate_notify_queue->pop(0ms)) {
                send_host_bitrate_update(session, *target_kbps);
              }
            }
          }

          ++pos;
        })

        std::deque<clipboard::outbound_msg_t> clipboard_messages;
        clipboard::bridge_t::instance().drain_outbound(clipboard_messages);
        for (auto &message : clipboard_messages) {
          for (auto *session : *server->_sessions) {
            if (message.target != clipboard::broadcast_session && message.target != session->launch_session_id) {
              continue;
            }
            if (session->webrtc) {
              session->webrtc->send_clipboard(message.bytes);
              continue;
            }
            if (!session->control.peer) {
              continue;
            }
            if (send_clipboard(session, message.bytes)) {
              BOOST_LOG(warning) << "Failed to send clipboard payload to session "sv << session->launch_session_id;
            }
          }
        }
      }

      // Don't break until any pending sessions either expire or connect
      if (proc::proc.running() == 0 && !has_session_awaiting_peer && !has_desktop_webrtc_session) {
        BOOST_LOG(info) << "Process terminated"sv;
        break;
      }

      server->iterate(5ms);
    }

    // Let all remaining connections know the server is shutting down
    // reason: graceful termination
    std::uint32_t reason = 0x80030023;

    control_terminate_t plaintext;
    plaintext.header.type = packetTypes[IDX_TERMINATION];
    plaintext.header.payloadLength = sizeof(plaintext.ec);
    plaintext.ec = util::endian::big<uint32_t>(reason);

    std::array<std::uint8_t, sizeof(control_encrypted_t) + crypto::cipher::round_to_pkcs7_padded(sizeof(plaintext)) + crypto::cipher::tag_size>
      encrypted_payload;

    auto lg = server->_sessions.lock();
    for (auto pos = std::begin(*server->_sessions); pos != std::end(*server->_sessions); ++pos) {
      auto session = *pos;

      // We may not have gotten far enough to have an ENet connection yet
      if (session->control.peer) {
        auto payload = encode_control(session, util::view(plaintext), encrypted_payload);

        if (server->send(payload, session->control.peer)) {
          TUPLE_2D(port, addr, platf::from_sockaddr_ex((sockaddr *) &session->control.peer->address.address));
          BOOST_LOG(warning) << "Couldn't send termination code to ["sv << addr << ':' << port << ']';
        }
      }

      session->shutdown_event->raise(true);
      session->controlEnd.raise(true);
    }

    server->flush();
  }

  namespace {
    bool is_terminal_udp_receive_error(const boost::system::error_code &ec) noexcept {
      return ec == boost::asio::error::operation_aborted ||
             ec == boost::asio::error::bad_descriptor ||
             ec == boost::system::errc::bad_file_descriptor ||
             ec == boost::system::errc::not_a_socket;
    }

    bool is_recoverable_udp_receive_error(const boost::system::error_code &ec) noexcept {
      return ec == boost::system::errc::connection_refused ||
             ec == boost::system::errc::connection_reset ||
             ec == boost::asio::error::message_size;
    }
  }  // namespace

  void micRecvThread(broadcast_ctx_t &ctx) {
    platf::set_thread_name("stream::micRecv");
    auto broadcast_shutdown_event = mail::man->event<bool>(mail::broadcast_shutdown);
    auto &mic_io = ctx.mic_io_context;

    udp::endpoint peer;
    std::array<char, 2048> mic_recv_buffer;
    bool mic_device_initialized = false;
    audio::audio_ctx_ref_t mic_audio_ref;
    mic_mixer::mixer_t mixer;
    std::unordered_set<mic_mixer::source_id_t> mixer_sources;

    struct MicStats {
      uint64_t total_packets = 0;
      uint64_t accepted_packets = 0;
      uint64_t decode_failed = 0;
      uint64_t invalid_data = 0;
      uint64_t unregistered = 0;
      uint64_t route_ambiguous = 0;
      uint64_t backpressure_drops = 0;
      int32_t max_pcm_peak = 0;
    };
    MicStats stats;

    auto log_mic_stats = [&](std::string_view reason) {
      const auto mixer_stats = mixer.take_stats();
      const auto has_diagnostics = stats.total_packets != 0 ||
                                   stats.backpressure_drops != 0 ||
                                   mixer_stats.duplicate_packets != 0 ||
                                   mixer_stats.late_packets != 0 ||
                                   mixer_stats.buffer_overflow_packets != 0 ||
                                   mixer_stats.timeline_reanchors != 0 ||
                                   mixer_stats.plc_frames != 0 ||
                                   mixer_stats.decode_failures != 0 ||
                                   mixer_stats.skipped_playout_frames != 0;
      if (!has_diagnostics) {
        stats = {};
        return;
      }

      BOOST_LOG(info) << "Microphone diagnostics ("sv << reason
                      << "): packets="sv << stats.total_packets
                      << ", accepted="sv << stats.accepted_packets
                      << ", route_decode_failed="sv << stats.decode_failed
                      << ", invalid="sv << stats.invalid_data
                      << ", unregistered="sv << stats.unregistered
                      << ", route_ambiguous="sv << stats.route_ambiguous
                      << ", duplicate="sv << mixer_stats.duplicate_packets
                      << ", late="sv << mixer_stats.late_packets
                      << ", queue_overflow="sv << mixer_stats.buffer_overflow_packets
                      << ", reanchors="sv << mixer_stats.timeline_reanchors
                      << ", plc="sv << mixer_stats.plc_frames
                      << ", opus_decode_failed="sv << mixer_stats.decode_failures
                      << ", skipped_slots="sv << mixer_stats.skipped_playout_frames
                      << ", drops="sv << stats.backpressure_drops
                      << ", max_pcm_peak="sv << stats.max_pcm_peak;
      stats = {};
    };

    auto release_mic_device = [&]() {
      if (mic_device_initialized) {
        audio::release_mic_redirect_device();
        BOOST_LOG(debug) << "Microphone redirect session released"sv;
      }
      mic_device_initialized = false;
      mic_audio_ref = {};
      mixer.clear();
      mixer_sources.clear();
    };

    auto next_mic_init_attempt = std::chrono::steady_clock::time_point::min();
    auto mic_init_backoff = 300ms;
    auto reset_mic_init_backoff = [&]() {
      mic_init_backoff = 300ms;
      next_mic_init_attempt = std::chrono::steady_clock::time_point::min();
    };

    // Lazily initialize the virtual microphone output device only once a valid
    // inbound microphone packet actually arrives. Opening CoreAudio AUHAL eagerly
    // on session start can stall on macOS HAL IPC or hijack the default input
    // device even when the client never transmits microphone audio.
    auto ensure_mic_device_initialized = [&]() -> bool {
      if (mic_device_initialized) {
        return true;
      }
      if (broadcast_shutdown_event->peek() ||
          !ctx.mic_socket_enabled.load() ||
          ctx.mic_session_count.load(std::memory_order_acquire) == 0) {
        return false;
      }

      const auto now = std::chrono::steady_clock::now();
      if (now < next_mic_init_attempt) {
        return false;
      }

      mic_audio_ref = audio::get_audio_ctx_ref();
      if (!mic_audio_ref) {
        next_mic_init_attempt = now + mic_init_backoff;
        mic_init_backoff = std::min(mic_init_backoff * 2, 5000ms);
        return false;
      }

      if (audio::init_mic_redirect_device() != 0) {
        mic_audio_ref = {};
        next_mic_init_attempt = now + mic_init_backoff;
        mic_init_backoff = std::min(mic_init_backoff * 2, 5000ms);
        return false;
      }

      if (broadcast_shutdown_event->peek() ||
          !ctx.mic_socket_enabled.load() ||
          ctx.mic_session_count.load(std::memory_order_acquire) == 0) {
        audio::release_mic_redirect_device();
        mic_audio_ref = {};
        return false;
      }

      mic_device_initialized = true;
      reset_mic_init_backoff();
      return true;
    };

    auto decode_candidate_payload = [](const std::shared_ptr<broadcast_ctx_t::mic_session_ctx_t> &mic_session,
                                      const std::uint8_t *audio_data,
                                      std::size_t data_size,
                                      std::uint16_t sequence_number,
                                      std::vector<std::uint8_t> &decoded_payload) -> bool {
      decoded_payload.clear();
      if (!mic_session->cipher) {
        if (!mic_mixer::is_valid_opus_packet(audio_data, data_size)) {
          return false;
        }
        decoded_payload.assign(audio_data, audio_data + data_size);
        return true;
      }

      auto &cipher_ctx = *mic_session->cipher;
      crypto::aes_t current_iv(16);
      const auto iv_sequence = mic_session->key_id + sequence_number;
      const auto iv_sequence_be = util::endian::big<std::uint32_t>(iv_sequence);
      std::memcpy(current_iv.data(), &iv_sequence_be, sizeof(iv_sequence_be));
      std::memset(current_iv.data() + sizeof(iv_sequence_be), 0, current_iv.size() - sizeof(iv_sequence_be));

      const std::string_view ciphertext {
        reinterpret_cast<const char *>(audio_data),
        data_size,
      };
      return cipher_ctx.cipher.decrypt(ciphertext, decoded_payload, &current_iv) == 0 &&
             mic_mixer::is_valid_opus_packet(decoded_payload.data(), decoded_payload.size());
    };

    auto process_audio_data = [&](const std::uint8_t *audio_data,
                                  std::size_t data_size,
                                  std::uint16_t sequence_number,
                                  std::optional<std::uint32_t> timestamp_ms,
                                  std::uint32_t source_key_id,
                                  const udp::endpoint &source_endpoint) {
      if (!ctx.mic_socket_enabled.load()) {
        return;
      }

      ++stats.total_packets;

      const auto source_address = net::normalize_address(source_endpoint.address());
      std::vector<std::shared_ptr<broadcast_ctx_t::mic_session_ctx_t>> candidates;
      {
        std::lock_guard<std::mutex> lock(ctx.mic_session_mutex);
        for (const auto &[session_id, session] : ctx.mic_sessions) {
          (void) session_id;
          if (session->client_address == source_address) {
            candidates.emplace_back(session);
          }
        }
      }

      if (candidates.empty()) {
        ++stats.unregistered;
        return;
      }

      std::sort(candidates.begin(), candidates.end(), [](const auto &left, const auto &right) {
        return left->session_id < right->session_id;
      });

      std::vector<std::shared_ptr<broadcast_ctx_t::mic_session_ctx_t>> ordered_candidates;
      ordered_candidates.reserve(candidates.size());
      auto append_candidates = [&](const auto &predicate) {
        for (const auto &candidate : candidates) {
          if (predicate(*candidate) &&
              std::find(ordered_candidates.begin(), ordered_candidates.end(), candidate) == ordered_candidates.end()) {
            ordered_candidates.emplace_back(candidate);
          }
        }
      };

      append_candidates([&](const auto &candidate) {
        return candidate.source_endpoint == source_endpoint;
      });
      if (source_key_id != MIC_PACKET_MAGIC) {
        append_candidates([&](const auto &candidate) {
          return candidate.key_id == source_key_id;
        });
      }
      if (candidates.size() == 1) {
        append_candidates([](const auto &) {
          return true;
        });
      }
      append_candidates([](const auto &candidate) {
        return !candidate.source_endpoint && candidate.cipher.has_value();
      });
      append_candidates([](const auto &candidate) {
        return !candidate.source_endpoint;
      });
      append_candidates([](const auto &candidate) {
        return candidate.cipher.has_value();
      });

      std::shared_ptr<broadcast_ctx_t::mic_session_ctx_t> mic_session;
      std::vector<std::uint8_t> decoded_payload;
      for (const auto &candidate : ordered_candidates) {
        if (decode_candidate_payload(candidate, audio_data, data_size, sequence_number, decoded_payload)) {
          mic_session = candidate;
          break;
        }
      }

      if (!mic_session) {
        if (ordered_candidates.empty()) {
          ++stats.route_ambiguous;
        } else {
          ++stats.decode_failed;
        }
        return;
      }

      if (!ensure_mic_device_initialized()) {
        return;
      }

      if (!mixer.add_source(mic_session->session_id)) {
        ++stats.invalid_data;
        return;
      }
      mixer_sources.insert(mic_session->session_id);
      if (!mixer.push_packet(
            mic_session->session_id,
            decoded_payload.data(),
            decoded_payload.size(),
            sequence_number,
            timestamp_ms
          )) {
        ++stats.invalid_data;
        return;
      }

      std::vector<std::uint32_t> displaced_sources;
      {
        std::lock_guard<std::mutex> lock(ctx.mic_session_mutex);
        const auto registered = ctx.mic_sessions.find(mic_session->session_id);
        if (registered == ctx.mic_sessions.end() || registered->second != mic_session) {
          ++stats.unregistered;
          return;
        }

        for (auto &[session_id, registered_session] : ctx.mic_sessions) {
          (void) session_id;
          if (registered_session != mic_session && registered_session->source_endpoint == source_endpoint) {
            registered_session->source_endpoint.reset();
            displaced_sources.emplace_back(registered_session->session_id);
          }
        }
        mic_session->source_endpoint = source_endpoint;
      }

      for (const auto displaced_source : displaced_sources) {
        mixer.remove_source(displaced_source);
        mixer_sources.erase(displaced_source);
      }

      ++stats.accepted_packets;
    };

    auto retry_delay = 300ms;
    std::function<void(const boost::system::error_code, size_t)> mic_recv_func;
    std::function<void()> schedule_mix;
    bool retry_receive_after_error = false;
    bool reset_mic_io_cycle = false;
    bool reopen_mic_socket_after_error = false;
    bool mix_timer_armed = false;
    std::uint64_t mix_timer_generation = 0;
    using mix_clock_t = asio::steady_timer::clock_type;
    std::optional<mix_clock_t::time_point> next_mix_deadline;
    asio::steady_timer mix_timer {mic_io};
    auto cancel_mix_timer = [&]() {
      mix_timer_armed = false;
      ++mix_timer_generation;
      next_mix_deadline.reset();
      try {
        mix_timer.cancel();
      } catch (const std::exception &e) {
        BOOST_LOG(error) << "Failed to cancel microphone mix timer: "sv << e.what();
      }
    };
    auto reset_playout_clock_if_pending = [&]() {
      if (ctx.mic_playout_reset_pending.load(std::memory_order_acquire) &&
          ctx.mic_playout_reset_pending.exchange(false, std::memory_order_acq_rel)) {
        cancel_mix_timer();
      }
    };
    auto schedule_receive = [&]() -> bool {
      std::lock_guard<std::mutex> lock(ctx.mic_socket_mutex);
      if (broadcast_shutdown_event->peek() ||
          !ctx.mic_socket_enabled.load() ||
          !ctx.mic_sock.is_open() ||
          !mic_device_initialized ||
          ctx.mic_session_count.load(std::memory_order_acquire) == 0) {
        return false;
      }

      try {
        ctx.mic_sock.async_receive_from(asio::buffer(mic_recv_buffer), peer, 0, mic_recv_func);
        return true;
      } catch (const std::exception &e) {
        BOOST_LOG(error) << "Failed to restart microphone receive: "sv << e.what();
        return false;
      }
    };
    auto retry_with_reopened_mic_socket = [&]() {
      retry_receive_after_error = true;
      mixer.clear();
      mixer_sources.clear();
      reopen_mic_socket_after_error = true;
      cancel_mix_timer();
    };

    mic_recv_func = [&](const boost::system::error_code &ec, size_t received_bytes) {
      if (!ctx.mic_socket_enabled.load()) {
        return;
      }

      if (is_terminal_udp_receive_error(ec)) {
        BOOST_LOG(debug) << "Microphone receive stopped: "sv << ec.message();
        if (!broadcast_shutdown_event->peek() &&
            ctx.mic_socket_enabled.load() &&
            ctx.mic_session_count.load(std::memory_order_acquire) != 0 &&
            mic_device_initialized) {
          if (schedule_receive()) {
            schedule_mix();
          } else {
            if (!broadcast_shutdown_event->peek() &&
                ctx.mic_socket_enabled.load() &&
                ctx.mic_session_count.load(std::memory_order_acquire) != 0 &&
                mic_device_initialized) {
              retry_with_reopened_mic_socket();
            } else {
              reset_mic_io_cycle = true;
              cancel_mix_timer();
            }
          }
        } else {
          reset_mic_io_cycle = true;
          cancel_mix_timer();
        }
        return;
      }

      auto fg = util::fail_guard([&]() {
        if (schedule_receive()) {
          schedule_mix();
        }
      });

      if (ec) {
        if (is_recoverable_udp_receive_error(ec)) {
          BOOST_LOG(debug) << "Mic socket recoverable receive error: "sv << ec.message();
        } else {
          BOOST_LOG(error) << "Mic socket error: "sv << ec.message();
          fg.disable();
          retry_with_reopened_mic_socket();
        }
        return;
      }

      retry_receive_after_error = false;
      retry_delay = 300ms;

      if (received_bytes < sizeof(RTP_PACKET)) {
        return;
      }

      if (received_bytes >= sizeof(rtp_packet_ext_t)) {
        auto *header_ext = (rtp_packet_ext_t *) mic_recv_buffer.data();
        if (header_ext->packetType == packetTypes[IDX_MIC_DATA]) {
          size_t header_size = sizeof(rtp_packet_ext_t);
          if (received_bytes > header_size) {
            uint16_t sequence_number = util::endian::little(header_ext->sequenceNumber);
            const auto source_key_id = util::endian::little(header_ext->ssrc);
            process_audio_data(
              reinterpret_cast<const uint8_t *>(mic_recv_buffer.data()) + header_size,
              received_bytes - header_size,
              sequence_number,
              std::nullopt,
              source_key_id,
              peer
            );
          }
          return;
        }
      }

      auto *header = (mic_packet_t *) mic_recv_buffer.data();
      if (header->rtp.packetType == MIC_PACKET_TYPE_OPUS) {
        size_t header_size = sizeof(mic_packet_t);
        if (received_bytes > header_size) {
          uint16_t sequence_number = util::endian::little(header->rtp.sequenceNumber);
          const auto timestamp_ms = util::endian::little(header->rtp.timestamp);
          const auto source_key_id = util::endian::little(header->rtp.ssrc);
          size_t data_size = received_bytes - header_size;
          process_audio_data(
            reinterpret_cast<const uint8_t *>(mic_recv_buffer.data()) + header_size,
            data_size,
            sequence_number,
            timestamp_ms,
            source_key_id,
            peer
          );
        }
      }
    };

    schedule_mix = [&]() {
      reset_playout_clock_if_pending();
      if (ctx.mic_session_count.load(std::memory_order_acquire) == 0) {
        return;
      }
      if (mix_timer_armed) {
        return;
      }

      mix_timer_armed = true;
      const auto generation = ++mix_timer_generation;
      if (!next_mix_deadline) {
        next_mix_deadline = mix_clock_t::now() + 20ms;
      }
      mix_timer.expires_at(*next_mix_deadline);
      mix_timer.async_wait([&, generation](const boost::system::error_code &ec) {
        if (generation != mix_timer_generation) {
          return;
        }
        reset_playout_clock_if_pending();
        if (generation != mix_timer_generation) {
          return;
        }
        mix_timer_armed = false;

        if (ec == boost::asio::error::operation_aborted ||
            broadcast_shutdown_event->peek() ||
            retry_receive_after_error ||
            reset_mic_io_cycle ||
            ctx.mic_session_count.load(std::memory_order_acquire) == 0) {
          return;
        }

        const auto now = mix_clock_t::now();
        if (now >= *next_mix_deadline + 20ms) {
          const auto missed_frames = static_cast<std::size_t>((now - *next_mix_deadline) / 20ms);
          mixer.skip_playout_frames(missed_frames);
          *next_mix_deadline += 20ms * missed_frames;
        }

        std::unordered_set<mic_mixer::source_id_t> registered_sources;
        {
          std::lock_guard<std::mutex> lock(ctx.mic_session_mutex);
          for (const auto &[session_id, session] : ctx.mic_sessions) {
            (void) session;
            registered_sources.insert(session_id);
          }
        }

        for (auto source_it = mixer_sources.begin(); source_it != mixer_sources.end();) {
          if (!registered_sources.contains(*source_it)) {
            mixer.remove_source(*source_it);
            source_it = mixer_sources.erase(source_it);
          } else {
            ++source_it;
          }
        }

        // Drain WebRTC microphone packets serially on micRecvThread
        {
          std::deque<broadcast_ctx_t::webrtc_mic_packet_t> pending_webrtc;
          {
            std::lock_guard<std::mutex> qlock(ctx.webrtc_mic_mutex);
            pending_webrtc.swap(ctx.webrtc_mic_queue);
          }
          for (const auto &pkt : pending_webrtc) {
            if (!registered_sources.contains(pkt.session_id)) {
              ++stats.unregistered;
              continue;
            }
            if (!mic_mixer::is_valid_opus_packet(pkt.opus_data.data(), pkt.opus_data.size())) {
              ++stats.invalid_data;
              continue;
            }
            ++stats.total_packets;
            if (!ensure_mic_device_initialized()) {
              continue;
            }
            if (!mixer_sources.contains(pkt.session_id)) {
              if (!mixer.add_source(pkt.session_id)) {
                ++stats.decode_failed;
                continue;
              }
              mixer_sources.insert(pkt.session_id);
            }
            if (mixer.push_packet(
                  pkt.session_id,
                  pkt.opus_data.data(),
                  pkt.opus_data.size(),
                  pkt.sequence_number,
                  pkt.timestamp_ms
                )) {
              ++stats.accepted_packets;
            }
          }
        }

        if (auto mixed = mixer.mix_next_frame()) {
          for (const auto sample : *mixed) {
            const int32_t abs_sample = sample == std::numeric_limits<std::int16_t>::min() ?
                                         32768 :
                                         std::abs(static_cast<int32_t>(sample));
            if (abs_sample > stats.max_pcm_peak) {
              stats.max_pcm_peak = abs_sample;
            }
          }
          const auto write_result = audio::write_mic_pcm(mixed->data(), mixed->size());
          if (write_result == 0) {
            ++stats.backpressure_drops;
          }
          if (write_result < 0) {
            if (write_result == -2) {
              BOOST_LOG(info) << "Microphone output backend became unavailable; reinitializing"sv;
            } else {
              BOOST_LOG(warning) << "Microphone output write failed; reinitializing"sv;
            }
            release_mic_device();
            retry_receive_after_error = true;
            reset_mic_io_cycle = true;
            cancel_mix_timer();

            std::lock_guard<std::mutex> lock(ctx.mic_socket_mutex);
            cancel_mic_receive_locked(ctx);
            return;
          }
        }

        *next_mix_deadline += 20ms;
        schedule_mix();
      });
    };

    BOOST_LOG(debug) << "Starting microphone receive thread";

    bool had_active_mic_sessions = false;

    while (!broadcast_shutdown_event->peek()) {
      if (ctx.mic_session_count.load(std::memory_order_acquire) == 0) {
        retry_delay = 300ms;
        reset_mic_init_backoff();
        reset_playout_clock_if_pending();
        release_mic_device();
        if (had_active_mic_sessions) {
          log_mic_stats("sessions ended"sv);
          had_active_mic_sessions = false;
        }
        (void) broadcast_shutdown_event->view(100ms);
        continue;
      }
      had_active_mic_sessions = true;

      if (reopen_mic_socket_after_error || !ctx.mic_socket_enabled.load()) {
        bool has_active_sessions = false;
        bool socket_ready = false;
        {
          std::lock_guard<std::mutex> session_lock(ctx.mic_session_mutex);
          has_active_sessions = !ctx.mic_sessions.empty();
          if (has_active_sessions) {
            std::lock_guard<std::mutex> socket_lock(ctx.mic_socket_mutex);
            if (reopen_mic_socket_after_error) {
              close_mic_socket_locked(ctx);
            }
            socket_ready = open_mic_socket_locked(ctx);
          }
        }
        if (!has_active_sessions) {
          continue;
        }
        if (!socket_ready) {
          (void) broadcast_shutdown_event->view(retry_delay);
          retry_delay = std::min(retry_delay * 2, 5000ms);
          continue;
        }
        reopen_mic_socket_after_error = false;
      }

      if (mic_io.stopped()) {
        mic_io.restart();
      }
      retry_receive_after_error = false;
      reset_mic_io_cycle = false;
      if (!schedule_receive()) {
        if (ctx.mic_socket_enabled.load() && !broadcast_shutdown_event->peek()) {
          (void) broadcast_shutdown_event->view(100ms);
        }
        continue;
      }
      schedule_mix();

      mic_io.run();
      if (retry_receive_after_error &&
          ctx.mic_socket_enabled.load() &&
          !broadcast_shutdown_event->peek()) {
        (void) broadcast_shutdown_event->view(retry_delay);
        retry_delay = std::min(retry_delay * 2, 5000ms);
      }
    }

    release_mic_device();
    log_mic_stats("shutdown"sv);

    BOOST_LOG(debug) << "Microphone receive thread ended";
  }

  void recvThread(broadcast_ctx_t &ctx) {
    std::map<av_session_id_t, message_queue_t> peer_to_video_session;
    std::map<av_session_id_t, message_queue_t> peer_to_audio_session;

    auto &video_sock = ctx.video_sock;
    auto &audio_sock = ctx.audio_sock;

    auto &message_queue_queue = ctx.message_queue_queue;
    auto broadcast_shutdown_event = mail::man->event<bool>(mail::broadcast_shutdown);

    auto &io = ctx.io_context;

    // Pending audio and video receives must not write into the same endpoint.
    std::array<udp::endpoint, 2> peers;

    std::array<char, 2048> buf[2];
    std::function<void(const boost::system::error_code, size_t)> recv_func[2];

    platf::set_thread_name("stream::recv");

    auto populate_peer_to_session = [&]() {
      while (message_queue_queue->peek()) {
        auto message_queue_opt = message_queue_queue->pop();
        TUPLE_3D_REF(socket_type, session_id, message_queue, *message_queue_opt);

        switch (socket_type) {
          case socket_e::video:
            if (message_queue) {
              peer_to_video_session.emplace(session_id, message_queue);
            } else {
              peer_to_video_session.erase(session_id);
            }
            break;
          case socket_e::audio:
            if (message_queue) {
              peer_to_audio_session.emplace(session_id, message_queue);
            } else {
              peer_to_audio_session.erase(session_id);
            }
            break;
        }
      }
    };

    auto recv_func_init = [&](udp::socket &sock, int buf_elem, std::map<av_session_id_t, message_queue_t> &peer_to_session) {
      recv_func[buf_elem] = [&, buf_elem](const boost::system::error_code &ec, size_t bytes) {
        auto &peer = peers[buf_elem];
        auto fg = util::fail_guard([&sock, &buf, &peer, &recv_func, &buf_elem]() {
          sock.async_receive_from(asio::buffer(buf[buf_elem]), peer, 0, recv_func[buf_elem]);
        });

        auto type_str = buf_elem ? "AUDIO"sv : "VIDEO"sv;
        BOOST_LOG(verbose) << "Recv: "sv << peer.address().to_string() << ':' << peer.port() << " :: " << type_str;

        populate_peer_to_session();

        // No data, yet no error
        if (ec == boost::system::errc::connection_refused || ec == boost::system::errc::connection_reset) {
          return;
        }

        if (ec || !bytes) {
          BOOST_LOG(error) << "Couldn't receive data from udp socket: "sv << ec.message();
          return;
        }

        if (bytes == 4) {
          // For legacy PING packets, find the matching session by address.
          auto it = peer_to_session.find(peer.address());
          if (it != std::end(peer_to_session)) {
            BOOST_LOG(debug) << "RAISE: "sv << peer.address().to_string() << ':' << peer.port() << " :: " << type_str;
            it->second->raise(peer, std::string {buf[buf_elem].data(), bytes});
          }
        } else if (bytes >= sizeof(SS_PING)) {
          auto ping = (PSS_PING) buf[buf_elem].data();

          // For new PING packets that include a client identifier, search by payload.
          auto it = peer_to_session.find(std::string {ping->payload, sizeof(ping->payload)});
          if (it != std::end(peer_to_session)) {
            BOOST_LOG(debug) << "RAISE: "sv << peer.address().to_string() << ':' << peer.port() << " :: " << type_str;
            it->second->raise(peer, std::string {buf[buf_elem].data(), bytes});
          }
        }
      };
    };

    recv_func_init(video_sock, 0, peer_to_video_session);
    recv_func_init(audio_sock, 1, peer_to_audio_session);

    video_sock.async_receive_from(asio::buffer(buf[0]), peers[0], 0, recv_func[0]);
    audio_sock.async_receive_from(asio::buffer(buf[1]), peers[1], 0, recv_func[1]);

    while (!broadcast_shutdown_event->peek()) {
      io.run();
    }
  }

#ifdef SUNSHINE_TESTS
  /**
   * @brief Exercise production ping routing with concurrent loopback audio and video receives.
   * @param session_id_pings Use session-ID pings instead of legacy address-based pings.
   * @return True when every ping retains its sending channel's endpoint and payload.
   */
  bool test_receive_ping_endpoints(bool session_id_pings) {
    broadcast_ctx_t ctx;
    const auto loopback = asio::ip::address_v4::loopback();
    ctx.video_sock.open(udp::v4());
    ctx.audio_sock.open(udp::v4());
    ctx.video_sock.bind(udp::endpoint {loopback, 0});
    ctx.audio_sock.bind(udp::endpoint {loopback, 0});
    ctx.message_queue_queue = std::make_shared<message_queue_queue_t::element_type>(4);

    udp::socket video_sender {ctx.io_context, udp::endpoint {loopback, 0}};
    udp::socket audio_sender {ctx.io_context, udp::endpoint {loopback, 0}};
    const std::array expected {video_sender.local_endpoint(), audio_sender.local_endpoint()};
    const std::string token {"abcdefghijklmnop"};
    const auto packet = session_id_pings ? token + std::string(4, '\0') : "PING"s;
    std::array<message_queue_t, 2> queues;
    for (std::size_t channel = 0; channel < queues.size(); ++channel) {
      queues[channel] = std::make_shared<message_queue_t::element_type>(4);
      const auto id = session_id_pings ? av_session_id_t {token} : av_session_id_t {asio::ip::address {loopback}};
      ctx.message_queue_queue->raise(static_cast<socket_e>(channel), id, queues[channel]);
    }

    // Queued packets exercise both initial receives and callback rearming before the next handler runs.
    for (int packet_index = 0; packet_index < 2; ++packet_index) {
      video_sender.send_to(asio::buffer(packet), ctx.video_sock.local_endpoint());
      audio_sender.send_to(asio::buffer(packet), ctx.audio_sock.local_endpoint());
    }

    auto shutdown = mail::man->event<bool>(mail::broadcast_shutdown);
    shutdown->reset();
    auto reset_shutdown = util::fail_guard([&shutdown]() {
      shutdown->reset();
    });
    bool matched = true;
    std::thread observer {[&]() {
      for (std::size_t channel = 0; channel < queues.size(); ++channel) {
        for (int packet_index = 0; packet_index < 2; ++packet_index) {
          auto received = queues[channel]->pop(1s);
          if (!received || received->first != expected[channel] || received->second != packet) {
            matched = false;
          }
        }
      }
      shutdown->raise(true);
      ctx.io_context.stop();
    }};
    recvThread(ctx);
    observer.join();
    return matched;
  }
#endif

  void videoBroadcastThread(udp::socket &sock) {
    auto shutdown_event = mail::man->event<bool>(mail::broadcast_shutdown);
    auto packets = mail::man->queue<video::packet_t>(mail::video_packets);
    auto video_epoch = std::chrono::steady_clock::now();

    // Video traffic is sent on this thread
    platf::set_thread_name("stream::videoBroadcast");
    platf::adjust_thread_priority(platf::thread_priority_e::high);

    logging::min_max_avg_periodic_logger<double> frame_processing_latency_logger(debug, "Frame processing latency", "ms");

    logging::time_delta_periodic_logger frame_send_batch_latency_logger(debug, "Network: each send_batch() latency");
    logging::time_delta_periodic_logger frame_fec_latency_logger(debug, "Network: each FEC block latency");
    logging::time_delta_periodic_logger frame_network_latency_logger(debug, "Network: frame's overall network latency");

    crypto::aes_t iv(12);

    auto timer = platf::create_high_precision_timer();
    if (!timer || !*timer) {
      BOOST_LOG(error) << "Failed to create timer, aborting video broadcast thread";
      return;
    }

    streaming::video_pacer_t video_pacer;

    while (auto packet = packets->pop()) {
      if (shutdown_event->peek()) {
        break;
      }

      frame_network_latency_logger.first_point_now();

      auto session = (session_t *) packet->channel_data;
      auto lowseq = session->video.lowseq;
      auto current_frame_index = video::get_network_frame_index(
        packet->supports_ref_frames_invalidation,
        packet->frame_index(),
        session->video.frame_index
      );

      std::string_view payload {(char *) packet->data(), packet->data_size()};
      std::vector<uint8_t> payload_with_replacements;

      // Apply replacements on the packet payload before performing any other operations.
      // We need to know the final frame size to calculate the last packet size, and we
      // must avoid matching replacements against the frame header or any other non-video
      // part of the payload.
      if (packet->is_idr() && packet->replacements) {
        for (auto &replacement : *packet->replacements) {
          auto frame_old = replacement.old;
          auto frame_new = replacement._new;

          payload_with_replacements = replace(payload, frame_old, frame_new);
          payload = {(char *) payload_with_replacements.data(), payload_with_replacements.size()};
        }
      }

      if (session->webrtc) {
        session->webrtc->send_video(
          reinterpret_cast<const std::uint8_t *>(payload.data()),
          payload.size(),
          packet->is_idr(),
          packet->frame_timestamp
        );
        continue;
      }

      const std::size_t encoded_bytes = payload.size();

      video_short_frame_header_t frame_header = {};
      frame_header.headerType = 0x01;  // Short header type
      frame_header.frameType = packet->is_idr()                     ? 2 :
                               packet->after_ref_frame_invalidation ? 5 :
                                                                      1;
      frame_header.lastPayloadLen = (payload.size() + sizeof(frame_header)) % (session->config.packetsize - sizeof(NV_VIDEO_PACKET));
      if (frame_header.lastPayloadLen == 0) {
        frame_header.lastPayloadLen = session->config.packetsize - sizeof(NV_VIDEO_PACKET);
      }

      if (packet->frame_timestamp) {
        auto duration_to_latency = [](const std::chrono::steady_clock::duration &duration) {
          const auto duration_us = std::chrono::duration_cast<std::chrono::microseconds>(duration).count();
          return (uint16_t) std::clamp<decltype(duration_us)>((duration_us + 50) / 100, 0, std::numeric_limits<uint16_t>::max());
        };

        uint16_t latency = duration_to_latency(std::chrono::steady_clock::now() - *packet->frame_timestamp);
        frame_header.frame_processing_latency = latency;
        frame_processing_latency_logger.collect_and_log(latency / 10.);
      } else {
        frame_header.frame_processing_latency = 0;
      }

      // Insert space for packet headers
      auto blocksize = session->config.packetsize + MAX_RTP_HEADER_SIZE;
      auto payload_blocksize = blocksize - sizeof(video_packet_raw_t);
      auto payload_new = concat_and_insert(sizeof(video_packet_raw_t), payload_blocksize, std::string_view {(char *) &frame_header, sizeof(frame_header)}, payload);

      payload = std::string_view {(char *) payload_new.data(), payload_new.size()};

      const auto frame_data_shards = std::max<std::size_t>(1, (payload.size() + blocksize - 1) / blocksize);
      const auto fec_now_ms = steady_now_ms();
      auto fecPercentage = static_cast<int>(
        session->fec_controller.percentage(
          frame_data_shards,
          static_cast<unsigned>(std::max(0, session->config.minRequiredFecPackets)),
          fec_now_ms
        )
      );
      // Deduplicate active FEC logging and bitrate re-budgeting by the controller's canonical
      // reference target (100 shards, 0 min_parity) rather than per-frame quantized fecPercentage,
      // preventing 1%<->3% log spam when consecutive frames vary in shard count under mild loss.
      const bool fec_feedback_ready = session->fec_feedback_received.load(std::memory_order_relaxed);
      const int canonical_fec = (fecPercentage == 0)
                                  ? 0
                                  : static_cast<int>(session->fec_controller.percentage(100, 0, fec_now_ms));
      if (canonical_fec != session->last_logged_fec_percentage.exchange(canonical_fec, std::memory_order_relaxed)) {
        BOOST_LOG(info) << "Video FEC percentage active for "sv << session->client_key << ": "sv << canonical_fec << '%';
        if (fec_feedback_ready) {
          sync_video_bitrate_for_fec(*session, fec_now_ms);
        }
      }

      // There are 2 bits for FEC block count for a maximum of 4 FEC blocks
      constexpr auto MAX_FEC_BLOCKS = 4;
      const auto fec_plan = fec::plan_video_fec_blocks(
        frame_data_shards,
        fecPercentage,
        session->config.minRequiredFecPackets
      );
      if (fec_plan.degraded) {
        BOOST_LOG(debug) << "Capping FEC percentage for large encoded frame ("sv << frame_data_shards
                         << " shards, would need "sv << fec_plan.unconstrained_blocks_needed
                         << " blocks at "sv << fecPercentage << "%) -> "sv << fec_plan.fec_percentage << '%';
      } else if (fec_plan.skipped) {
        BOOST_LOG(warning) << "Skipping FEC for abnormally large encoded frame (needed "sv
                           << fec_plan.unconstrained_blocks_needed << " FEC blocks)"sv;
      }
      fecPercentage = fec_plan.fec_percentage;
      auto fec_blocks_needed = fec_plan.fec_blocks_needed;

      std::array<std::string_view, MAX_FEC_BLOCKS> fec_blocks;
      decltype(fec_blocks)::iterator
        fec_blocks_begin = std::begin(fec_blocks),
        fec_blocks_end = std::begin(fec_blocks) + fec_blocks_needed;

      BOOST_LOG(verbose) << "Generating "sv << fec_blocks_needed << " FEC blocks"sv;

      // Align individual FEC blocks to blocksize
      auto unaligned_size = payload.size() / fec_blocks_needed;
      auto aligned_size = ((unaligned_size + (blocksize - 1)) / blocksize) * blocksize;

      // If we exceed the 10-bit FEC packet index (which means our frame exceeded 4096 packets),
      // the frame will be unrecoverable. Log an error for this case.
      if (aligned_size / blocksize >= 1024) {
        BOOST_LOG(error) << "Encoder produced a frame too large to send! Is the encoder broken? (needed "sv << (aligned_size / blocksize) << " packets)"sv;
      }

      // Split the data into aligned FEC blocks
      for (int x = 0; x < fec_blocks_needed; ++x) {
        if (x == fec_blocks_needed - 1) {
          // The last block must extend to the end of the payload
          fec_blocks[x] = payload.substr(x * aligned_size);
        } else {
          // Earlier blocks just extend to the next block offset
          fec_blocks[x] = payload.substr(x * aligned_size, aligned_size);
        }
      }

      try {
        // Send less than 64K in a single batch.
        // On Windows, batches above 64K seem to bypass SO_SNDBUF regardless of its size,
        // appear in "Other I/O" and begin waiting for interrupts.
        // This gives inconsistent performance so we'd rather avoid it.
        size_t max_send_batch_size = 64 * 1024 / blocksize;
        // Also don't exceed 64 packets, which can happen when Moonlight requests
        // unusually small packet size.
        // Generic Segmentation Offload on Linux can't do more than 64.
        max_send_batch_size = std::clamp<size_t>(max_send_batch_size, 1, 64);

        const int active_video_kbps = session->current_video_bitrate_kbps.load(std::memory_order_relaxed);
        const int configured_kbps = active_video_kbps > 0 ? active_video_kbps : session->config.monitor.bitrate;
        const double target_fps = (session->config.monitor.framerateX100 > 0) ?
                                    (static_cast<double>(session->config.monitor.framerateX100) / 100.0) :
                                    static_cast<double>(session->config.monitor.framerate);
        const auto frame_interval = streaming::video_frame_interval(target_fps);
        const auto planned_layout = video_fec::plan(
          frame_data_shards,
          static_cast<unsigned>(std::max(0, fecPercentage)),
          static_cast<unsigned>(std::max(0, session->config.minRequiredFecPackets))
        );
        const std::size_t wire_bytes = planned_layout
                                         ? streaming::video_pacing_wire_bytes(*planned_layout, blocksize)
                                         : frame_data_shards * blocksize;
        const auto sustained_pacing_bps = streaming::video_pacing_rate_bps(
          session->last_measured_video_kbps,
          configured_kbps
        );
        const bool loss_free_path = fec_feedback_ready && canonical_fec == 0;
        const auto effective_pacing_threshold = streaming::video_pacing_effective_threshold_bytes(
          static_cast<std::size_t>(std::max(0, config::video.video_pacing_threshold)),
          sustained_pacing_bps,
          frame_interval,
          loss_free_path
        );
        const auto pacing = video_pacer.begin_frame(
          std::chrono::steady_clock::now(),
          packets->peek(),
          streaming::should_pace_video_frame(
            packet->is_idr(),
            encoded_bytes,
            effective_pacing_threshold
          ),
          sustained_pacing_bps,
          wire_bytes,
          frame_interval
        );
        // For paced frames, use ~32KB sub-batches so bursts stay smooth without introducing
        // excessive sleep_for() wakeup jitter; unpaced frames send full batches via sendmsg_x().
        const size_t send_batch_size = pacing.paced
                                         ? streaming::video_pacing_batch_packets(blocksize, max_send_batch_size)
                                         : max_send_batch_size;

        size_t ratecontrol_frame_packets_sent = 0;

        auto blockIndex = 0;
        const auto &video_packets_queue = packets;
        std::for_each(fec_blocks_begin, fec_blocks_end, [&](std::string_view &current_payload) {
          auto packets = (current_payload.size() + (blocksize - 1)) / blocksize;

          for (int x = 0; x < packets; ++x) {
            auto *inspect = (video_packet_raw_t *) &current_payload[x * blocksize];

            inspect->packet.frameIndex = current_frame_index;
            inspect->packet.streamPacketIndex = ((uint32_t) lowseq + x) << 8;

            // Match multiFecFlags with Moonlight
            inspect->packet.multiFecFlags = 0x10;
            inspect->packet.multiFecBlocks = (blockIndex << 4) | ((fec_blocks_needed - 1) << 6);

            inspect->packet.flags = FLAG_CONTAINS_PIC_DATA;
            if (x == 0) {
              inspect->packet.flags |= FLAG_SOF;
            }
            if (x == packets - 1) {
              inspect->packet.flags |= FLAG_EOF;
            }
          }

          frame_fec_latency_logger.first_point_now();
          // If video encryption is enabled, we allocate space for the encryption header before each shard
          auto shards = fec::encode(current_payload, blocksize, fecPercentage, session->config.minRequiredFecPackets, session->video.cipher ? sizeof(video_packet_enc_prefix_t) : 0);
          frame_fec_latency_logger.second_point_now_and_log();

          auto peer_address = session->video.peer.address();
          auto batch_info = platf::batched_send_info_t {
            shards.headers.begin(),
            shards.prefixsize,
            shards.payload_buffers,
            shards.blocksize,
            0,
            0,
            (uintptr_t) sock.native_handle(),
            peer_address,
            session->video.peer.port(),
            session->localAddress,
          };

          size_t next_shard_to_send = 0;

          // RTP video timestamps use a 90 KHz clock and the frame_timestamp from when the frame was captured
          // When a timestamp isn't available (duplicate frames), the timestamp from rate control is used instead.
          bool frame_is_dupe = false;
          if (!packet->frame_timestamp) {
            packet->frame_timestamp = pacing.start;
            frame_is_dupe = true;
          }
          using rtp_tick = std::chrono::duration<uint32_t, std::ratio<1, 90000>>;
          uint32_t timestamp = std::chrono::round<rtp_tick>(*packet->frame_timestamp - video_epoch).count();

          // set FEC info now that we know for sure what our percentage will be for this frame
          for (auto x = 0; x < shards.size(); ++x) {
            auto *inspect = (video_packet_raw_t *) shards.data(x);

            inspect->packet.fecInfo =
              (uint32_t) (x << 12 |
                          shards.data_shards << 22 |
                          shards.percentage << 4);

            inspect->rtp.header = 0x80 | FLAG_EXTENSION;
            inspect->rtp.sequenceNumber = util::endian::big<uint16_t>(lowseq + x);
            inspect->rtp.timestamp = util::endian::big<uint32_t>(timestamp);

            inspect->packet.multiFecBlocks = (blockIndex << 4) | ((fec_blocks_needed - 1) << 6);
            inspect->packet.frameIndex = current_frame_index;

            // Encrypt this shard if video encryption is enabled
            if (session->video.cipher) {
              // We use the deterministic IV construction algorithm specified in NIST SP 800-38D
              // Section 8.2.1. The sequence number is our "invocation" field and the 'V' in the
              // high bytes is the "fixed" field. Because each client provides their own unique
              // key, our values in the fixed field need only uniquely identify each independent
              // use of the client's key with AES-GCM in our code.
              //
              // The IV counter is 64 bits long which allows for 2^64 encrypted video packets
              // to be sent to each client before the IV repeats.
              std::copy_n((uint8_t *) &session->video.gcm_iv_counter, sizeof(session->video.gcm_iv_counter), std::begin(iv));
              iv[11] = 'V';  // Video stream
              session->video.gcm_iv_counter++;

              // Encrypt the target buffer in place
              auto *prefix = (video_packet_enc_prefix_t *) shards.prefix(x);
              prefix->frameNumber = current_frame_index;
              std::copy(std::begin(iv), std::end(iv), prefix->iv);
              session->video.cipher->encrypt(std::string_view {(char *) inspect, shards.shard_size(x)}, prefix->tag, (uint8_t *) inspect, &iv);
            }

            if (x - next_shard_to_send + 1 >= send_batch_size ||
                x + 1 == shards.size()) {
              // Do pacing within the frame, stopping immediately if another encoded frame is
              // already waiting behind this one so pacing never turns into a send queue.
              if (pacing.paced && !video_packets_queue->peek()) {
                const auto due = video_pacer.due(pacing, ratecontrol_frame_packets_sent, blocksize);
                const auto now = std::chrono::steady_clock::now();
                if (now < due) {
                  timer->sleep_for(due - now);
                }
              }

              size_t current_batch_size = x - next_shard_to_send + 1;
              const bool has_short_last_shard = (x + 1 == shards.size()) && (shards.last_shard_size < shards.blocksize);
              const size_t full_batch_size = has_short_last_shard ? (current_batch_size - 1) : current_batch_size;

              frame_send_batch_latency_logger.first_point_now();
              if (full_batch_size > 0) {
                batch_info.block_offset = next_shard_to_send;
                batch_info.block_count = full_batch_size;

                // Use a batched send if it's supported on this platform
                if (!platf::send_batch(batch_info)) {
                  // Batched send is not available, so send each packet individually
                  BOOST_LOG(verbose) << "Falling back to unbatched send"sv;
                  for (size_t y = 0; y < full_batch_size; y++) {
                    auto send_info = platf::send_info_t {
                      shards.prefix(next_shard_to_send + y),
                      shards.prefixsize,
                      shards.data(next_shard_to_send + y),
                      shards.shard_size(next_shard_to_send + y),
                      (uintptr_t) sock.native_handle(),
                      peer_address,
                      session->video.peer.port(),
                      session->localAddress,
                    };

                    platf::send(send_info);
                  }
                }
              }
              if (has_short_last_shard) {
                auto send_info = platf::send_info_t {
                  shards.prefix(x),
                  shards.prefixsize,
                  shards.data(x),
                  shards.shard_size(x),
                  (uintptr_t) sock.native_handle(),
                  peer_address,
                  session->video.peer.port(),
                  session->localAddress,
                };
                platf::send(send_info);
              }
              frame_send_batch_latency_logger.second_point_now_and_log();

              ratecontrol_frame_packets_sent += current_batch_size;
              next_shard_to_send = x + 1;
            }
          }

          frame_network_latency_logger.second_point_now_and_log();

          BOOST_LOG(verbose) << "Sent Frame seq ["sv << current_frame_index << "] pts ["sv << timestamp
                             << "] shards ["sv << shards.size() << "/"sv << shards.percentage << "%]"sv
                             << (frame_is_dupe ? " Dupe" : "")
                             << (packet->is_idr() ? " Key" : "")
                             << (packet->after_ref_frame_invalidation ? " RFI" : "");

          ++blockIndex;
          lowseq += shards.size();
          session->packets_sent_since_loss_stats.fetch_add(static_cast<std::uint32_t>(shards.size()), std::memory_order_relaxed);
        });

        video_pacer.end_frame(pacing, ratecontrol_frame_packets_sent, blocksize, std::chrono::steady_clock::now());
        session->video.lowseq = lowseq;

        const auto measured_now = std::chrono::steady_clock::now();
        if (session->measured_video_window_start == std::chrono::steady_clock::time_point {}) {
          session->measured_video_window_start = measured_now;
        }
        session->measured_video_bytes += packet->data_size();
        const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
          measured_now - session->measured_video_window_start
        ).count();
        if (elapsed_ms >= 3000) {
          const double mbps = (static_cast<double>(session->measured_video_bytes) * 8.0) /
                              (static_cast<double>(elapsed_ms) * 1000.0);
          session->last_measured_video_kbps = static_cast<int>(mbps * 1000.0 + 0.5);
          BOOST_LOG(debug) << std::format(
            "Measured video output for {}: {:.2f} Mbps (target_video={} Kbps, target_total={} Kbps, fec={}%)",
            session->client_key,
            mbps,
            session->current_video_bitrate_kbps.load(std::memory_order_relaxed),
            session->current_total_bitrate_kbps.load(std::memory_order_relaxed),
            fecPercentage
          );
          session->measured_video_bytes = 0;
          session->measured_video_window_start = measured_now;
        }
      } catch (const std::exception &e) {
        BOOST_LOG(error) << "Broadcast video failed "sv << e.what();
        std::this_thread::sleep_for(100ms);
      }
    }

    shutdown_event->raise(true);
  }

  void audioBroadcastThread(udp::socket &sock) {
    auto shutdown_event = mail::man->event<bool>(mail::broadcast_shutdown);
    auto packets = mail::man->queue<audio::packet_t>(mail::audio_packets);

    audio_packet_t audio_packet;
    fec::rs_t rs {reed_solomon_new(RTPA_DATA_SHARDS, RTPA_FEC_SHARDS)};
    crypto::aes_t iv(16);

    // For unknown reasons, the RS parity matrix computed by our RS implementation
    // doesn't match the one Nvidia uses for audio data. I'm not exactly sure why,
    // but we can simply replace it with the matrix generated by OpenFEC which
    // works correctly. This is possible because the data and FEC shard count is
    // constant and known in advance.
    const unsigned char parity[] = {0x77, 0x40, 0x38, 0x0e, 0xc7, 0xa7, 0x0d, 0x6c};
    memcpy(rs.get()->p, parity, sizeof(parity));

    audio_packet.rtp.header = 0x80;
    audio_packet.rtp.packetType = 97;
    audio_packet.rtp.ssrc = 0;

    // Audio traffic is sent on this thread
    platf::set_thread_name("stream::audioBroadcast");
    platf::adjust_thread_priority(platf::thread_priority_e::high);

    while (auto packet = packets->pop()) {
      if (shutdown_event->peek()) {
        break;
      }

      TUPLE_2D_REF(channel_data, packet_data, *packet);
      auto session = (session_t *) channel_data;

      if (session->webrtc) {
        session->webrtc->send_audio(
          reinterpret_cast<const std::uint8_t *>(std::begin(packet_data)),
          packet_data.size(),
          session->config.audio.packetDuration
        );
        continue;
      }

      auto sequenceNumber = session->audio.sequenceNumber;
      auto timestamp = session->audio.timestamp;

      *(std::uint32_t *) iv.data() = util::endian::big<std::uint32_t>(session->audio.avRiKeyId + sequenceNumber);

      auto &shards_p = session->audio.shards_p;

      auto bytes = encode_audio(session->config.encryptionFlagsEnabled & SS_ENC_AUDIO, packet_data, shards_p[sequenceNumber % RTPA_DATA_SHARDS], iv, session->audio.cipher);
      if (bytes < 0) {
        BOOST_LOG(error) << "Couldn't encode audio packet"sv;
        break;
      }

      BOOST_LOG(verbose) << "Audio [seq "sv << sequenceNumber << ", pts "sv << timestamp << "] ::  send..."sv;

      audio_packet.rtp.sequenceNumber = util::endian::big(sequenceNumber);
      audio_packet.rtp.timestamp = util::endian::big(timestamp);

      session->audio.sequenceNumber++;
      session->audio.timestamp += session->config.audio.packetDuration;

      auto peer_address = session->audio.peer.address();
      try {
        auto send_info = platf::send_info_t {
          (const char *) &audio_packet,
          sizeof(audio_packet),
          (const char *) shards_p[sequenceNumber % RTPA_DATA_SHARDS],
          (size_t) bytes,
          (uintptr_t) sock.native_handle(),
          peer_address,
          session->audio.peer.port(),
          session->localAddress,
        };
        platf::send(send_info);

        auto &fec_packet = session->audio.fec_packet;
        // initialize the FEC header at the beginning of the FEC block
        if (sequenceNumber % RTPA_DATA_SHARDS == 0) {
          fec_packet.fecHeader.baseSequenceNumber = util::endian::big(sequenceNumber);
          fec_packet.fecHeader.baseTimestamp = util::endian::big(timestamp);
        }

        // generate parity shards at the end of the FEC block
        if ((sequenceNumber + 1) % RTPA_DATA_SHARDS == 0) {
          reed_solomon_encode(rs.get(), shards_p.begin(), RTPA_TOTAL_SHARDS, bytes);

          for (auto x = 0; x < RTPA_FEC_SHARDS; ++x) {
            fec_packet.rtp.sequenceNumber = util::endian::big<std::uint16_t>(sequenceNumber + x + 1);
            fec_packet.fecHeader.fecShardIndex = x;

            auto send_info = platf::send_info_t {
              (const char *) &fec_packet,
              sizeof(fec_packet),
              (const char *) shards_p[RTPA_DATA_SHARDS + x],
              (size_t) bytes,
              (uintptr_t) sock.native_handle(),
              peer_address,
              session->audio.peer.port(),
              session->localAddress,
            };
            platf::send(send_info);
            BOOST_LOG(verbose) << "Audio FEC ["sv << (sequenceNumber & ~(RTPA_DATA_SHARDS - 1)) << ' ' << x << "] ::  send..."sv;
          }
        }
      } catch (const std::exception &e) {
        BOOST_LOG(error) << "Broadcast audio failed "sv << e.what();
        std::this_thread::sleep_for(100ms);
      }
    }

    shutdown_event->raise(true);
  }

  int start_broadcast(broadcast_ctx_t &ctx) {
    auto address_family = net::af_from_enum_string(config::sunshine.address_family);
    auto protocol = address_family == net::IPV4 ? udp::v4() : udp::v6();
    auto control_port = net::map_port(CONTROL_PORT);
    auto video_port = net::map_port(VIDEO_STREAM_PORT);
    auto audio_port = net::map_port(AUDIO_STREAM_PORT);

    if (ctx.control_server.bind(address_family, control_port)) {
      BOOST_LOG(error) << "Couldn't bind Control server to port ["sv << control_port << "], likely another process already bound to the port"sv;

      return -1;
    }

    boost::system::error_code ec;
    ctx.video_sock.open(protocol, ec);
    if (ec) {
      BOOST_LOG(fatal) << "Couldn't open socket for Video server: "sv << ec.message();

      return -1;
    }

    // Set video socket send buffer size (SO_SNDBUF) to 4MB with graceful fallback
    // so 120Mbps+ high-bitrate scene-cut frames do not overflow a 1MB kernel buffer.
    {
      constexpr std::array<int, 3> kSendBufCandidates = {4 * 1024 * 1024, 2 * 1024 * 1024, 1 * 1024 * 1024};
      bool set_ok = false;
      for (const int candidate : kSendBufCandidates) {
        boost::system::error_code buf_ec;
        ctx.video_sock.set_option(boost::asio::socket_base::send_buffer_size(candidate), buf_ec);
        if (!buf_ec) {
          boost::asio::socket_base::send_buffer_size actual {};
          boost::system::error_code get_ec;
          ctx.video_sock.get_option(actual, get_ec);
          BOOST_LOG(info) << "Video UDP SO_SNDBUF configured: requested="sv << (candidate / 1024)
                          << "KB, actual="sv << (!get_ec ? (actual.value() / 1024) : (candidate / 1024)) << "KB"sv;
          set_ok = true;
          break;
        }
      }
      if (!set_ok) {
        BOOST_LOG(error) << "Failed to set video socket send buffer size (SO_SNDBUF)"sv;
      }
    }

    auto bind_addr_str = net::get_bind_address(address_family);
    const auto bind_addr = boost::asio::ip::make_address(bind_addr_str, ec);
    if (ec) {
      BOOST_LOG(fatal) << "Invalid bind address: "sv << bind_addr_str << " - " << ec.message();
      return -1;
    }

    ctx.video_sock.bind(udp::endpoint(bind_addr, video_port), ec);
    if (ec) {
      BOOST_LOG(fatal) << "Couldn't bind Video server to port ["sv << video_port << "]: "sv << ec.message();

      return -1;
    }

    ctx.audio_sock.open(protocol, ec);
    if (ec) {
      BOOST_LOG(fatal) << "Couldn't open socket for Audio server: "sv << ec.message();

      return -1;
    }

    ctx.audio_sock.bind(udp::endpoint(bind_addr, audio_port), ec);
    if (ec) {
      BOOST_LOG(fatal) << "Couldn't bind Audio server to port ["sv << audio_port << "]: "sv << ec.message();

      return -1;
    }

    ctx.message_queue_queue = std::make_shared<message_queue_queue_t::element_type>(30);

    ctx.video_thread = std::thread {videoBroadcastThread, std::ref(ctx.video_sock)};
    ctx.audio_thread = std::thread {audioBroadcastThread, std::ref(ctx.audio_sock)};
    ctx.control_thread = std::thread {controlBroadcastThread, &ctx.control_server};

    ctx.recv_thread = std::thread {recvThread, std::ref(ctx)};
    ctx.mic_thread = std::thread {micRecvThread, std::ref(ctx)};

    return 0;
  }

  void end_broadcast(broadcast_ctx_t &ctx) {
    auto broadcast_shutdown_event = mail::man->event<bool>(mail::broadcast_shutdown);

    broadcast_shutdown_event->raise(true);

    auto video_packets = mail::man->queue<video::packet_t>(mail::video_packets);
    auto audio_packets = mail::man->queue<audio::packet_t>(mail::audio_packets);

    // Minimize delay stopping video/audio threads
    video_packets->stop();
    audio_packets->stop();

    ctx.message_queue_queue->stop();
    ctx.io_context.stop();
    ctx.mic_io_context.stop();

    ctx.video_sock.close();
    ctx.audio_sock.close();

    if (disable_mic_socket(ctx)) {
      BOOST_LOG(debug) << "Microphone socket closed and encryption context cleared";
    }

    video_packets.reset();
    audio_packets.reset();

    BOOST_LOG(debug) << "Waiting for main listening thread to end..."sv;
    ctx.recv_thread.join();
    BOOST_LOG(debug) << "Waiting for main video thread to end..."sv;
    ctx.video_thread.join();
    BOOST_LOG(debug) << "Waiting for main audio thread to end..."sv;
    ctx.audio_thread.join();
    BOOST_LOG(debug) << "Waiting for main control thread to end..."sv;
    ctx.control_thread.join();
    BOOST_LOG(debug) << "Waiting for microphone thread to end..."sv;
    if (ctx.mic_thread.joinable()) {
      ctx.mic_thread.join();
    }
    BOOST_LOG(debug) << "All broadcasting threads ended"sv;

    broadcast_shutdown_event->reset();
  }

  int recv_ping(session_t *session, decltype(broadcast)::ptr_t ref, socket_e type, std::string_view expected_payload, udp::endpoint &peer, std::chrono::milliseconds timeout) {
    auto messages = std::make_shared<message_queue_t::element_type>(30);
    av_session_id_t session_id = std::string {expected_payload};

    // Only allow matches on the peer address for legacy clients
    if (!(session->config.mlFeatureFlags & ML_FF_SESSION_ID_V1)) {
      ref->message_queue_queue->raise(type, peer.address(), messages);
    }
    ref->message_queue_queue->raise(type, session_id, messages);

    auto fg = util::fail_guard([&]() {
      messages->stop();

      // remove message queue from session
      if (!(session->config.mlFeatureFlags & ML_FF_SESSION_ID_V1)) {
        ref->message_queue_queue->raise(type, peer.address(), nullptr);
      }
      ref->message_queue_queue->raise(type, session_id, nullptr);
    });

    auto deadline = std::chrono::steady_clock::now() + timeout;

    while (session->state.load(std::memory_order_acquire) == session::state_e::RUNNING) {
      auto remaining = deadline - std::chrono::steady_clock::now();
      if (remaining <= std::chrono::steady_clock::duration::zero()) {
        break;
      }

      auto msg_opt = messages->pop(std::min(remaining, std::chrono::steady_clock::duration(100ms)));
      if (!msg_opt) {
        continue;
      }

      TUPLE_2D_REF(recv_peer, msg, *msg_opt);
      if (msg.find(expected_payload) != std::string::npos) {
        // Match the new PING payload format
        BOOST_LOG(debug) << "Received ping [v2] from "sv << recv_peer.address() << ':' << recv_peer.port() << " ["sv << util::hex_vec(msg) << ']';
      } else if (!(session->config.mlFeatureFlags & ML_FF_SESSION_ID_V1) && msg == "PING"sv) {
        // Match the legacy fixed PING payload only if the new type is not supported
        BOOST_LOG(debug) << "Received ping [v1] from "sv << recv_peer.address() << ':' << recv_peer.port() << " ["sv << util::hex_vec(msg) << ']';
      } else {
        BOOST_LOG(debug) << "Received non-ping from "sv << recv_peer.address() << ':' << recv_peer.port() << " ["sv << util::hex_vec(msg) << ']';
        continue;
      }

      // Update connection details.
      peer = recv_peer;
      return 0;
    }

    if (session->state.load(std::memory_order_acquire) == session::state_e::RUNNING) {
      BOOST_LOG(error) << "Initial Ping Timeout"sv;
    }
    return -1;
  }

  void videoThread(session_t *session) {
    platf::set_thread_name("session::video");
    auto fg = util::fail_guard([&]() {
      session::stop(*session);
    });

    while_starting_do_nothing(session->state);

    auto ref = broadcast.ref();
    if (!session->webrtc) {
      auto error = recv_ping(session, ref, socket_e::video, session->video.ping_payload, session->video.peer, config::stream.ping_timeout);
      if (error < 0) {
        return;
      }

      // Enable local prioritization and QoS tagging on video traffic if requested by the client
      auto address = session->video.peer.address();
      session->video.qos = platf::enable_socket_qos(ref->video_sock.native_handle(), address, session->video.peer.port(), platf::qos_data_type_e::video, config::stream.dscp_tagging && session->config.videoQosType != 0);
    }

    BOOST_LOG(debug) << "Start capturing Video"sv;
    video::capture(session->mail, session->config.monitor, session);
  }

  void audioThread(session_t *session) {
    platf::set_thread_name("session::audio");
    auto fg = util::fail_guard([&]() {
      session::stop(*session);
    });

    while_starting_do_nothing(session->state);

    auto ref = broadcast.ref();
    if (!session->webrtc) {
      auto error = recv_ping(session, ref, socket_e::audio, session->audio.ping_payload, session->audio.peer, config::stream.ping_timeout);
      if (error < 0) {
        return;
      }

      // Enable local prioritization and QoS tagging on audio traffic if requested by the client
      auto address = session->audio.peer.address();
      session->audio.qos = platf::enable_socket_qos(ref->audio_sock.native_handle(), address, session->audio.peer.port(), platf::qos_data_type_e::audio, config::stream.dscp_tagging && session->config.audioQosType != 0);
    }

    BOOST_LOG(debug) << "Start capturing Audio"sv;
    audio::capture(session->mail, session->config.audio, session);
  }

  namespace session {
    std::atomic_uint running_sessions;

    state_e state(session_t &session) {
      return session.state.load(std::memory_order_relaxed);
    }

    void stop(session_t &session) {
      while_starting_do_nothing(session.state);
      auto expected = state_e::RUNNING;
      auto already_stopping = !session.state.compare_exchange_strong(expected, state_e::STOPPING);
      if (already_stopping) {
        return;
      }

      session.shutdown_event->raise(true);
      clipboard::bridge_t::instance().session_stopped(session.launch_session_id);
      clipboard_file_pull::session_stopped(session.launch_session_id);
      if (session.webrtc) {
        session.webrtc->close();
      }
    }

    void join(session_t &session) {
      {
        std::lock_guard lg {g_active_sessions_mutex};
        std::erase(g_active_sessions, &session);
      }
      abr::cleanup(session.client_key);

      // Current Nvidia drivers have a bug where NVENC can deadlock the encoder thread with hardware-accelerated
      // GPU scheduling enabled. If this happens, we will terminate ourselves and the service can restart.
      // The alternative is that Sunshine can never start another session until it's manually restarted.
      auto task = []() {
        BOOST_LOG(fatal) << "Hang detected! Session failed to terminate in 10 seconds."sv;
        logging::log_flush();
        lifetime::debug_trap();
      };
      auto force_kill = task_pool.pushDelayed(task, 10s).task_id;
      auto fg = util::fail_guard([&force_kill]() {
        // Cancel the kill task if we manage to return from this function
        task_pool.cancel(force_kill);
      });

      BOOST_LOG(info) << "Waiting for video to end..."sv;
      if (session.videoThread.joinable()) {
        session.videoThread.join();
      }
      BOOST_LOG(info) << "Waiting for audio to end..."sv;
      if (session.audioThread.joinable()) {
        session.audioThread.join();
      }
      const bool was_registered = session.control_registered;
      session.control_registered = false;
      if (was_registered) {
        BOOST_LOG(info) << "Waiting for control to end..."sv;
        session.controlEnd.view();
      }
      // Reset input on session stop to avoid stuck repeated keys
      BOOST_LOG(info) << "Resetting Input..."sv;
      input::reset(session.input);
      session.input.reset();

      if (session.audio.mic_registered) {
        const auto was_mic_registered = release_mic_session(*session.broadcast_ref.get(), session.launch_session_id);
        session.audio.mic_registered = false;
        BOOST_LOG(debug) << "Microphone registration for session " << session.launch_session_id
                         << (was_mic_registered ? " released"sv : " was already absent"sv);
      }

      // If this is the last session, invoke the platform callbacks
      if (was_registered && --running_sessions == 0) {
        bool revert_display_config {config::video.dd.config_revert_on_disconnect};
        if (proc::proc.running()) {
#if defined SUNSHINE_TRAY && SUNSHINE_TRAY >= 1
          system_tray::update_tray_pausing(proc::proc.get_last_run_app_name());
#endif
        } else {
          // We have no app running and also no clients anymore.
          revert_display_config = true;
        }

        if (revert_display_config) {
          display_device::revert_configuration();
        }

        platf::streaming_will_stop();
      }

      BOOST_LOG(debug) << "Session ended"sv;
    }

    int start(session_t &session, const std::string &addr_string) {
      session.input = input::alloc(session.mail);

      session.broadcast_ref = broadcast.ref();
      if (!session.broadcast_ref) {
        return -1;
      }

      session.control.expected_peer_address = addr_string;
      BOOST_LOG(debug) << "Expecting incoming session connections from "sv << addr_string;

      clipboard::bridge_t::instance().session_started(session.launch_session_id);

      boost::system::error_code addr_ec;
      auto addr = boost::asio::ip::make_address(addr_string, addr_ec);
      if (addr_ec) {
        BOOST_LOG(error) << "Invalid session remote address '"sv << addr_string << "': "sv << addr_ec.message();
        clipboard::bridge_t::instance().session_stopped(session.launch_session_id);
        session.broadcast_ref = {};
        session.input.reset();
        return -1;
      }
      const auto normalized_addr = net::addr_to_normalized_string(addr);
      session.client_address = normalized_addr;
      session.client_key = !session.client_name.empty() ? session.client_name : normalized_addr;
      session.started_at = std::chrono::steady_clock::now();

      if (session.webrtc ? session.webrtc->abr_enabled() : config::stream.auto_bitrate) {
        const int raw_client_kbps = session.wanted_total_bitrate_kbps.load(std::memory_order_relaxed);
        const int initial_kbps = session.current_total_bitrate_kbps.load(std::memory_order_relaxed);
        abr::config_t cfg;
        cfg.enabled = true;
        cfg.min_bitrate_kbps = 2000;
        cfg.max_bitrate_kbps = raw_client_kbps;
        cfg.client_min_kbps = 0;
        cfg.client_max_kbps = raw_client_kbps;
        cfg.mode = abr::mode_e::balanced;
        abr::enable(
          session.client_key,
          cfg,
          initial_kbps,
          config::host_max_bitrate_kbps()
        );
      }

      session.video.peer.address(addr);
      session.video.peer.port(0);

      session.audio.peer.address(addr);
      session.audio.peer.port(0);

      session.state.store(state_e::STARTING, std::memory_order_relaxed);
      session.audioThread = std::thread {audioThread, &session};
      session.videoThread = std::thread {videoThread, &session};

      if (session.audio.enable_mic && config::audio.stream_mic) {
        setup_mic_for_session(session, addr);
      }

      // Publish only after initialization, under the control thread's session lock.
      {
        auto lg = session.broadcast_ref->control_server._sessions.lock();
        session.pingTimeout = std::chrono::steady_clock::now() + config::stream.ping_timeout;
        session.broadcast_ref->control_server._sessions->push_back(&session);
        session.control_registered = true;
        session.state.store(state_e::RUNNING, std::memory_order_release);
      }
      {
        std::lock_guard lg {g_active_sessions_mutex};
        g_active_sessions.push_back(&session);
      }

      // If this is the first session, invoke the platform callbacks
      if (++running_sessions == 1) {
        platf::streaming_will_start();
#if defined SUNSHINE_TRAY && SUNSHINE_TRAY >= 1
        system_tray::update_tray_playing(proc::proc.get_last_run_app_name());
#endif
      }

      return 0;
    }

    std::shared_ptr<session_t> alloc(config_t &config, rtsp_stream::launch_session_t &launch_session) {
      auto session = std::make_shared<session_t>();

      auto mail = std::make_shared<safe::mail_raw_t>();

      session->shutdown_event = mail->event<bool>(mail::shutdown);
      session->launch_session_id = launch_session.id;
      session->client_name = launch_session.client_name;
      session->client_uuid = launch_session.client_uuid;
      session->keep_alive_without_app = (launch_session.appid == 0);

      session->config = config;
      session->virtual_display_scale = config::virtual_display_scale_for_client(
        launch_session.unique_id,
        launch_session.client_uuid,
        launch_session.client_name
      );

      const int initial_total_kbps = (config.configuredBitrateKbps > 0) ?
                                       config.configuredBitrateKbps :
                                       config.monitor.bitrate;
      const int host_max = config::host_max_bitrate_kbps();
      int effective_initial_kbps = initial_total_kbps;
      if (host_max > 0) {
        effective_initial_kbps = std::min(effective_initial_kbps, host_max);
      }
      const int floor_kbps = (host_max > 0 && host_max < dynamic_param::min_bitrate_kbps) ?
                               std::max(1, host_max) :
                               dynamic_param::min_bitrate_kbps;
      if (effective_initial_kbps > 0) {
        effective_initial_kbps = std::max(effective_initial_kbps, floor_kbps);
      }
      session->wanted_total_bitrate_kbps.store(initial_total_kbps, std::memory_order_relaxed);
      session->current_total_bitrate_kbps.store(effective_initial_kbps, std::memory_order_relaxed);
      session->current_video_bitrate_kbps.store(config.monitor.bitrate, std::memory_order_relaxed);
      session->last_budget_fec_percentage.store(
        dynamic_param::compute_initial_fec_percentage(
          config.client_fec_preference,
          config::stream.fec_percentage,
          config::stream.auto_fec
        ),
        std::memory_order_relaxed
      );

      video_fec::mode_e fec_mode = video_fec::mode_e::host;
      unsigned fixed_fec_pct = static_cast<unsigned>(std::clamp(config::stream.fec_percentage, 0, 100));
      if (config.client_fec_preference) {
        if (*config.client_fec_preference == video_fec::automatic_preference) {
          fec_mode = video_fec::mode_e::automatic;
        } else if (*config.client_fec_preference >= 0) {
          fec_mode = video_fec::mode_e::fixed;
          fixed_fec_pct = static_cast<unsigned>(*config.client_fec_preference);
        }
      }
      const bool allow_loss_stats_fallback = config::stream.auto_fec ||
                                             (config.client_fec_preference &&
                                              *config.client_fec_preference == video_fec::automatic_preference &&
                                              !config.fec_feedback);
      session->fec_controller.configure(
        fec_mode,
        fixed_fec_pct,
        static_cast<unsigned>(std::clamp(config::stream.fec_percentage, 0, 255)),
        config::stream.auto_fec,
        config.fec_feedback,
        allow_loss_stats_fallback,
        steady_now_ms()
      );

      session->control.connect_data = launch_session.control_connect_data;
      session->control.feedback_queue = mail->queue<platf::gamepad_feedback_msg_t>(mail::gamepad_feedback);
      session->control.hdr_queue = mail->event<video::hdr_info_t>(mail::hdr);
      session->control.host_bitrate_notify_events = mail->event<int>(mail::host_bitrate_notify);
      session->control.legacy_input_enc_iv = launch_session.iv;
      session->control.cipher = crypto::cipher::gcm_t {
        launch_session.gcm_key,
        false
      };

      session->video.idr_events = mail->event<bool>(mail::idr);
      session->video.invalidate_ref_frames_events = mail->event<std::pair<int64_t, int64_t>>(mail::invalidate_ref_frames);
      session->video.bitrate_events = mail->event<int>(mail::bitrate);
      session->video.fps_cap_events = mail->event<int>(mail::fps_cap);
      session->video.lowseq = 0;
      session->video.frame_index = 1;
      session->video.ping_payload = launch_session.av_ping_payload;
      if (config.encryptionFlagsEnabled & SS_ENC_VIDEO) {
        BOOST_LOG(info) << "Video encryption enabled"sv;
        session->video.cipher = crypto::cipher::gcm_t {
          launch_session.gcm_key,
          false
        };
        session->video.gcm_iv_counter = 0;
      }

      constexpr auto max_block_size = crypto::cipher::round_to_pkcs7_padded(2048);

      util::buffer_t<char> shards {RTPA_TOTAL_SHARDS * max_block_size};
      util::buffer_t<uint8_t *> shards_p {RTPA_TOTAL_SHARDS};

      for (auto x = 0; x < RTPA_TOTAL_SHARDS; ++x) {
        shards_p[x] = (uint8_t *) &shards[x * max_block_size];
      }

      // Audio FEC spans multiple audio packets,
      // therefore its session specific
      session->audio.shards = std::move(shards);
      session->audio.shards_p = std::move(shards_p);

      session->audio.fec_packet.rtp.header = 0x80;
      session->audio.fec_packet.rtp.packetType = 127;
      session->audio.fec_packet.rtp.timestamp = 0;
      session->audio.fec_packet.rtp.ssrc = 0;

      session->audio.fec_packet.fecHeader.payloadType = 97;
      session->audio.fec_packet.fecHeader.ssrc = 0;

      session->audio.cipher = crypto::cipher::cbc_t {
        launch_session.gcm_key,
        true
      };

      session->audio.ping_payload = launch_session.av_ping_payload;
      session->audio.avRiKeyId = util::endian::big(*(std::uint32_t *) launch_session.iv.data());
      session->audio.sequenceNumber = 0;
      session->audio.timestamp = 0;
      session->audio.enable_mic = launch_session.enable_mic && config::audio.stream_mic;

      session->control.peer = nullptr;
      session->state.store(state_e::STOPPED, std::memory_order_relaxed);

      session->mail = std::move(mail);

      return session;
    }

    std::vector<running_session_summary_t> list_running_sessions() {
      std::vector<running_session_summary_t> out;
      std::lock_guard lg {g_active_sessions_mutex};
      out.reserve(g_active_sessions.size());
      for (auto *session : g_active_sessions) {
        if (!session) {
          continue;
        }
        const auto st = session->state.load(std::memory_order_acquire);
        if (st != state_e::RUNNING && st != state_e::STARTING) {
          continue;
        }
        out.push_back(running_session_summary_t {
          .client_name = session->client_name,
          .client_address = session->client_address,
          .transport = session->webrtc ? "webrtc" : "moonlight",
          .width = session->config.monitor.width,
          .height = session->config.monitor.height,
          .fps = session->config.monitor.framerate,
          .scale = session->virtual_display_scale,
          .total_bitrate_kbps = session->current_total_bitrate_kbps.load(std::memory_order_relaxed),
        });
      }
      return out;
    }

    std::optional<active_session_info_t> find_running_session_by_address(const std::string &normalized_address) {
      std::lock_guard lg {g_active_sessions_mutex};
      for (auto *session : g_active_sessions) {
        if (!session || session->webrtc || session->state.load(std::memory_order_acquire) != state_e::RUNNING) {
          continue;
        }
        if (session->client_address == normalized_address) {
          return active_session_info_t {
            session->client_key,
            session->client_name,
            session->client_address,
            session->current_total_bitrate_kbps.load(std::memory_order_relaxed),
            session->current_video_bitrate_kbps.load(std::memory_order_relaxed),
            session->launch_session_id,
          };
        }
      }
      return std::nullopt;
    }

    std::optional<active_session_info_t> find_running_session_by_client_or_address(
      const std::string &client_name,
      const std::string &normalized_address
    ) {
      std::lock_guard lg {g_active_sessions_mutex};
      auto make_info = [](const session_t *session) {
        return active_session_info_t {
          session->client_key,
          session->client_name,
          session->client_address,
          session->current_total_bitrate_kbps.load(std::memory_order_relaxed),
          session->current_video_bitrate_kbps.load(std::memory_order_relaxed),
          session->launch_session_id,
        };
      };

      if (!client_name.empty()) {
        for (auto *session : g_active_sessions) {
          if (!session || session->state.load(std::memory_order_acquire) != state_e::RUNNING) {
            continue;
          }
          if (session->client_name == client_name) {
            return make_info(session);
          }
        }
      }

      for (auto *session : g_active_sessions) {
        if (!session || session->webrtc || session->state.load(std::memory_order_acquire) != state_e::RUNNING) {
          continue;
        }
        if (session->client_address == normalized_address) {
          return make_info(session);
        }
      }
      return std::nullopt;
    }

    bool set_session_bitrate(const std::string &client_key, int total_bitrate_kbps, bool notify_client, bool update_wanted) {
      std::lock_guard lg {g_active_sessions_mutex};
      for (auto *session : g_active_sessions) {
        if (!session || session->state.load(std::memory_order_acquire) != state_e::RUNNING) {
          continue;
        }
        if (session->client_key == client_key) {
          return apply_session_total_bitrate(*session, total_bitrate_kbps, notify_client, update_wanted);
        }
      }
      return false;
    }

    void apply_host_bitrate_cap() {
      const int cap = config::host_max_bitrate_kbps();
      abr::apply_host_ceiling(cap);

      std::lock_guard lg {g_active_sessions_mutex};
      for (auto *session : g_active_sessions) {
        if (!session || session->state.load(std::memory_order_acquire) != state_e::RUNNING) {
          continue;
        }
        const int current = session->current_total_bitrate_kbps.load(std::memory_order_relaxed);
        const bool abr_active = abr::is_enabled(session->client_key);
        const int abr_kbps = abr_active ? abr::current_bitrate(session->client_key) : 0;
        const int wanted = session->wanted_total_bitrate_kbps.load(std::memory_order_relaxed);
        const int target = abr::resolve_host_ceiling_target_kbps(abr_active, abr_kbps, wanted, cap);
        if (target > 0 && target != current) {
          BOOST_LOG(info) << "Host bitrate ceiling ("sv << cap << " Kbps): adjusting session "sv
                          << session->client_key << " "sv << current << " -> "sv << target << " Kbps"sv;
          apply_session_total_bitrate(*session, target, true, false);
        }
      }
    }

    bool set_session_fec(const std::string &client_key, int fec_preference) {
      std::lock_guard lg {g_active_sessions_mutex};
      for (auto *session : g_active_sessions) {
        if (!session || session->state.load(std::memory_order_acquire) != state_e::RUNNING) {
          continue;
        }
        if (session->client_key == client_key) {
          if (session->fec_controller.set_runtime_preference(fec_preference)) {
            session->fec_feedback_received.store(true, std::memory_order_relaxed);
            sync_video_bitrate_for_fec(*session, steady_now_ms());
            return true;
          }
          return false;
        }
      }
      return false;
    }

    void set_session_client_abr_active(const std::string &client_key, bool active) {
      std::lock_guard lg {g_active_sessions_mutex};
      for (auto *session : g_active_sessions) {
        if (!session || session->state.load(std::memory_order_acquire) != state_e::RUNNING) {
          continue;
        }
        if (session->client_key == client_key) {
          session->client_abr_active.store(active, std::memory_order_relaxed);
          return;
        }
      }
    }

    void attach_webrtc(session_t &session, std::shared_ptr<webrtc::session_sink_t> sink) {
      session.webrtc = std::move(sink);
    }

    std::shared_ptr<input::input_t> get_input(session_t &session) {
      return session.input;
    }

    void request_idr(session_t &session) {
      if (session.video.idr_events) {
        session.video.idr_events->raise(true);
      }
    }

    bool set_fps_cap(session_t &session, int max_fps) {
      if (session.state.load(std::memory_order_acquire) != state_e::RUNNING || !session.video.fps_cap_events) {
        return false;
      }
      const int sanitized = (max_fps > 0) ? std::clamp(max_fps, 1, 240) : 0;
      session.video.fps_cap_events->raise(sanitized);
      return true;
    }

    bool resize_session(session_t &session, int &width_io, int &height_io, double &scale_io) {
      if (session.state.load(std::memory_order_acquire) != state_e::RUNNING) {
        width_io = session.config.monitor.width;
        height_io = session.config.monitor.height;
        scale_io = session.virtual_display_scale;
        return false;
      }
      // Coexistence safety: never alter the shared virtual display while other clients are active.
      if (stream::total_active_session_count() > 1) {
        BOOST_LOG(info) << "Skipping dynamic virtual display resize while multiple sessions are active"sv;
        width_io = session.config.monitor.width;
        height_io = session.config.monitor.height;
        scale_io = session.virtual_display_scale;
        return false;
      }

      const int requested_w = (width_io > 0) ? width_io : session.config.monitor.width;
      const int requested_h = (height_io > 0) ? height_io : session.config.monitor.height;
      int width = std::clamp(requested_w, 640, 7680) & ~1;
      int height = std::clamp(requested_h, 360, 4320) & ~1;
      config::cap_stream_resolution(width, height);

      const double effective_scale = (std::isfinite(scale_io) && scale_io >= 1.0 && scale_io <= 2.0)
        ? scale_io
        : session.virtual_display_scale;

      constexpr double kScaleEpsilon = 1e-4;
      const bool same_dims = (width == session.config.monitor.width && height == session.config.monitor.height);
      const bool same_scale = (std::abs(effective_scale - session.virtual_display_scale) < kScaleEpsilon);
      if (same_dims && same_scale) {
        width_io = session.config.monitor.width;
        height_io = session.config.monitor.height;
        scale_io = session.virtual_display_scale;
        return true;
      }

#ifdef __APPLE__
      const auto requested_range = platf::macos_hdr::dynamic_range_from_view(config::video.vt.capture_dynamic_range_macos);
      const bool enable_hdr = platf::macos_hdr::virtual_display_should_enable_hdr({
        .range = requested_range,
        .platform_supports_hdr = platf::macos_platform_supports_hdr_capture(),
        .session_requests_hdr = session.config.monitor.dynamicRange > 0,
      });
#else
      const bool enable_hdr = session.config.monitor.dynamicRange > 0;
#endif

      const bool vd_ok = display_device::resize_virtual_display(
        config::video,
        width,
        height,
        session.config.monitor.framerate,
        effective_scale,
        enable_hdr
      );
      if (!vd_ok) {
        width_io = session.config.monitor.width;
        height_io = session.config.monitor.height;
        scale_io = session.virtual_display_scale;
        return false;
      }

      session.config.monitor.width = width;
      session.config.monitor.height = height;
      session.virtual_display_scale = effective_scale;
      width_io = width;
      height_io = height;
      scale_io = effective_scale;
      session.mail->event<video::resize_t>(mail::video_resize)->raise(video::resize_t {width, height});
      mail::man->event<video::resize_t>(mail::reinit_capture)->raise(video::resize_t {width, height});
      return true;
    }

    bool scale_encode_resolution(session_t &session, int &width_io, int &height_io) {
      if (session.state.load(std::memory_order_acquire) != state_e::RUNNING) {
        width_io = session.config.monitor.width;
        height_io = session.config.monitor.height;
        return false;
      }
      // Coexistence safety: never alter shared capture dimensions while other clients are active.
      if (stream::total_active_session_count() > 1) {
        BOOST_LOG(info) << "Skipping adaptive encode resolution scale while multiple sessions are active"sv;
        width_io = session.config.monitor.width;
        height_io = session.config.monitor.height;
        return false;
      }

      const int requested_w = (width_io > 0) ? width_io : session.config.monitor.width;
      const int requested_h = (height_io > 0) ? height_io : session.config.monitor.height;
      int width = std::clamp(requested_w, 640, 7680) & ~1;
      int height = std::clamp(requested_h, 360, 4320) & ~1;
      config::cap_stream_resolution(width, height);

      if (width == session.config.monitor.width && height == session.config.monitor.height) {
        width_io = width;
        height_io = height;
        return true;
      }

      session.config.monitor.width = width;
      session.config.monitor.height = height;
      width_io = width;
      height_io = height;
      session.mail->event<video::resize_t>(mail::video_resize)->raise(video::resize_t {width, height});
      mail::man->event<video::resize_t>(mail::reinit_capture)->raise(video::resize_t {width, height});
      return true;
    }

    std::string client_key(const session_t &session) {
      return session.client_key;
    }

    std::optional<std::string> session_client_uuid(std::uint64_t launch_session_id) {
      std::lock_guard lg {g_active_sessions_mutex};
      for (auto *session : g_active_sessions) {
        if (!session || session->state.load(std::memory_order_acquire) != state_e::RUNNING) {
          continue;
        }
        if (session->launch_session_id == launch_session_id && !session->client_uuid.empty()) {
          return session->client_uuid;
        }
      }
      return std::nullopt;
    }

    int current_total_bitrate_kbps(const session_t &session) {
      return session.current_total_bitrate_kbps.load(std::memory_order_relaxed);
    }

    bool enqueue_webrtc_mic_packet(
      std::uint32_t session_id,
      std::vector<std::uint8_t> opus_data,
      std::uint16_t sequence_number,
      std::optional<std::uint32_t> timestamp_ms
    ) {
      auto ref = broadcast.try_ref();
      if (!ref) {
        return false;
      }
      auto &ctx = *ref.get();
      if (ctx.mic_session_count.load(std::memory_order_acquire) == 0) {
        return false;
      }
      std::lock_guard<std::mutex> qlock(ctx.webrtc_mic_mutex);
      constexpr std::size_t max_queued_packets = 128;
      if (ctx.webrtc_mic_queue.size() >= max_queued_packets) {
        ctx.webrtc_mic_queue.pop_front();
      }
      ctx.webrtc_mic_queue.push_back(broadcast_ctx_t::webrtc_mic_packet_t {
        session_id,
        std::move(opus_data),
        sequence_number,
        timestamp_ms,
      });
      return true;
    }
  }  // namespace session

  namespace {
    std::mutex g_host_prepare_mutex;
    std::uint64_t g_next_pending_host_token {1};
    std::unordered_set<std::uint64_t> g_pending_host_tokens;
    std::unordered_map<std::uint64_t, std::chrono::steady_clock::time_point> g_pending_rtsp_launches;
    constexpr auto kRtspPendingLaunchTtl = 15s;

    void prune_expired_rtsp_launches_locked(std::chrono::steady_clock::time_point now) {
      for (auto it = g_pending_rtsp_launches.begin(); it != g_pending_rtsp_launches.end();) {
        if (now >= it->second) {
          it = g_pending_rtsp_launches.erase(it);
        } else {
          ++it;
        }
      }
    }

    bool has_no_active_or_pending_sessions_locked(std::chrono::steady_clock::time_point now) {
      prune_expired_rtsp_launches_locked(now);
      return total_active_session_count() == 0 &&
             session::running_sessions.load(std::memory_order_acquire) == 0 &&
             g_pending_host_tokens.empty() &&
             g_pending_rtsp_launches.empty();
    }
  }  // namespace

  int total_active_session_count() {
    return combined_session_count(rtsp_stream::session_count(), webrtc::session_count());
  }

  host_session_prepare_result_t prepare_host_session(
    std::shared_ptr<rtsp_stream::launch_session_t> launch_session,
    int appid,
    bool execute_app,
    bool track_pending_for_caller
  ) {
    std::lock_guard lg {g_host_prepare_mutex};

    host_session_prepare_result_t result {};
    if (!launch_session) {
      result.status_code = 400;
      result.status_message = "Missing launch session";
      return result;
    }

    const auto now = std::chrono::steady_clock::now();
    const bool no_active_sessions = has_no_active_or_pending_sessions_locked(now);
    bool revert_on_failure = false;
    bool created_virtual_display = false;
    auto revert_guard = util::fail_guard([&]() {
      if (revert_on_failure) {
        display_device::revert_configuration();
        if (created_virtual_display) {
          platf::virtual_display_destroy();
        }
      }
    });

    if (no_active_sessions) {
      revert_on_failure = true;
      result.configured_display = true;

      // Configure display only when no active sessions exist (before probing encoders).
      display_device::configure_display(config::video, *launch_session);

      if (video::probe_encoders()) {
        result.status_code = 503;
        result.status_message = "Failed to initialize video capture/encoding. Is a display connected and turned on?";
        return result;
      }

      // Create virtual display after encoder probing succeeds (macOS).
      display_device::create_virtual_display(config::video, *launch_session);
      created_virtual_display = true;
    }

    if (execute_app && appid > 0) {
      auto err = proc::proc.execute(appid, launch_session);
      if (err) {
        result.status_code = err;
        result.status_message = "Failed to start the specified application";
        return result;
      }
      result.launched_app = true;
    }

    const std::uint64_t token = g_next_pending_host_token++;
    if (track_pending_for_caller) {
      g_pending_host_tokens.insert(token);
    } else {
      g_pending_rtsp_launches[token] = std::chrono::steady_clock::now() + kRtspPendingLaunchTtl;
    }

    revert_on_failure = false;
    result.ok = true;
    result.status_code = 200;
    result.pending_token = token;
    return result;
  }

  void release_pending_host_session(
    std::uint64_t pending_token,
    bool revert_display_if_idle,
    bool terminate_launched_app
  ) {
    std::lock_guard lg {g_host_prepare_mutex};
    if (pending_token != 0) {
      g_pending_host_tokens.erase(pending_token);
      g_pending_rtsp_launches.erase(pending_token);
    }
    const auto now = std::chrono::steady_clock::now();
    if (!has_no_active_or_pending_sessions_locked(now)) {
      return;
    }
    if (terminate_launched_app && proc::proc.running() > 0) {
      proc::proc.terminate();
    }
    if (revert_display_if_idle) {
      display_device::revert_configuration();
      platf::virtual_display_destroy();
    }
  }

  void clear_pending_host_sessions() {
    std::lock_guard lg {g_host_prepare_mutex};
    g_pending_rtsp_launches.clear();
  }
}  // namespace stream
