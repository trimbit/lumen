/**
 * @file src/stream.h
 * @brief Declarations for the streaming protocols.
 */
#pragma once

// standard includes
#include <optional>
#include <string>
#include <utility>

// lib includes
#include <boost/asio.hpp>

// local includes
#include "audio.h"
#include "crypto.h"
#include "video.h"

namespace webrtc {
  class session_sink_t;
}

namespace stream {
  constexpr auto VIDEO_STREAM_PORT = 9;
  constexpr auto CONTROL_PORT = 10;
  constexpr auto AUDIO_STREAM_PORT = 11;
  constexpr auto MIC_STREAM_PORT = 12;

  struct session_t;

  struct host_session_prepare_result_t {
    bool ok = false;
    int status_code = 200;
    std::string status_message;
    bool configured_display = false;
    bool launched_app = false;
    std::uint64_t pending_token = 0;
  };

  /**
   * @brief Pure helper computing unified active session count across RTSP (Moonlight) and WebRTC.
   */
  inline int combined_session_count(int rtsp_sessions, int webrtc_sessions) noexcept {
    return (rtsp_sessions > 0 ? rtsp_sessions : 0) + (webrtc_sessions > 0 ? webrtc_sessions : 0);
  }

  /**
   * @brief Total active streaming sessions across Moonlight (RTSP) and WebRTC.
   */
  int total_active_session_count();

  /**
   * @brief Prepare host display, probe encoders, create virtual display, and optionally execute app.
   *
   * Guarded by unified active session count (`total_active_session_count() == 0`) so Moonlight
   * and WebRTC sessions share the active display and coexist simultaneously.
   */
  host_session_prepare_result_t prepare_host_session(
    std::shared_ptr<rtsp_stream::launch_session_t> launch_session,
    int appid,
    bool execute_app = true,
    bool track_pending_for_caller = false
  );

  /**
   * @brief Release a pending host preparation reservation and optionally roll back display/app state if idle.
   */
  void release_pending_host_session(
    std::uint64_t pending_token,
    bool revert_display_if_idle = false,
    bool terminate_launched_app = false
  );

  /**
   * @brief Clear all pending RTSP/host launch reservations (e.g. on explicit cancel).
   */
  void clear_pending_host_sessions();

  struct config_t {
    audio::config_t audio;
    video::config_t monitor;

    int packetsize;
    int minRequiredFecPackets;
    int mlFeatureFlags;
    int controlProtocolType;
    int audioQosType;
    int videoQosType;

    uint32_t encryptionFlagsEnabled;

    int configuredBitrateKbps = 0;
    bool fec_feedback = false;
    std::optional<int> client_fec_preference;

    std::optional<int> gcmap;
  };

  namespace session {
    enum class state_e : int {
      STOPPED,  ///< The session is stopped
      STOPPING,  ///< The session is stopping
      STARTING,  ///< The session is starting
      RUNNING,  ///< The session is running
    };

    struct active_session_info_t {
      std::string client_key;
      std::string client_name;
      std::string client_address;
      int total_bitrate_kbps = 0;
      int video_bitrate_kbps = 0;
      std::uint32_t launch_session_id = 0;
    };

    struct running_session_summary_t {
      std::string client_name;
      std::string client_address;
      std::string transport;
      int width = 0;
      int height = 0;
      int fps = 0;
      double scale = 1.0;
      int total_bitrate_kbps = 0;
    };

    std::shared_ptr<session_t> alloc(config_t &config, rtsp_stream::launch_session_t &launch_session);
    int start(session_t &session, const std::string &addr_string);
    void stop(session_t &session);
    void join(session_t &session);
    state_e state(session_t &session);

    std::vector<running_session_summary_t> list_running_sessions();

    std::optional<active_session_info_t> find_running_session_by_address(const std::string &normalized_address);
    std::optional<active_session_info_t> find_running_session_by_client_or_address(
      const std::string &client_name,
      const std::string &normalized_address
    );
    bool set_session_bitrate(
      const std::string &client_key,
      int total_bitrate_kbps,
      bool notify_client = true,
      bool update_wanted = true
    );
    void apply_host_bitrate_cap();
    bool set_session_fec(const std::string &client_key, int fec_preference);
    void set_session_client_abr_active(const std::string &client_key, bool active);

    void attach_webrtc(session_t &session, std::shared_ptr<webrtc::session_sink_t> sink);
    std::shared_ptr<input::input_t> get_input(session_t &session);
    void request_idr(session_t &session);
    bool set_fps_cap(session_t &session, int max_fps);
    bool resize_session(session_t &session, int &width_io, int &height_io, double &scale_io);
    /**
     * @brief Adjust capture/encode stream output dimensions without modifying the host virtual display mode.
     *
     * Used by weak-network adaptive resolution downscaling so desktop window layout never shifts.
     */
    bool scale_encode_resolution(session_t &session, int &width_io, int &height_io);
    std::string client_key(const session_t &session);
    std::optional<std::string> session_client_uuid(std::uint64_t launch_session_id);
    int current_total_bitrate_kbps(const session_t &session);
    bool enqueue_webrtc_mic_packet(
      std::uint32_t session_id,
      std::vector<std::uint8_t> opus_data,
      std::uint16_t sequence_number,
      std::optional<std::uint32_t> timestamp_ms
    );
  }  // namespace session
}  // namespace stream
