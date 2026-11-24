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

namespace stream {
  constexpr auto VIDEO_STREAM_PORT = 9;
  constexpr auto CONTROL_PORT = 10;
  constexpr auto AUDIO_STREAM_PORT = 11;
  constexpr auto MIC_STREAM_PORT = 12;

  struct session_t;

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

    std::shared_ptr<session_t> alloc(config_t &config, rtsp_stream::launch_session_t &launch_session);
    int start(session_t &session, const std::string &addr_string);
    void stop(session_t &session);
    void join(session_t &session);
    state_e state(session_t &session);

    std::optional<active_session_info_t> find_running_session_by_address(const std::string &normalized_address);
    std::optional<active_session_info_t> find_running_session_by_client_or_address(
      const std::string &client_name,
      const std::string &normalized_address
    );
    bool set_session_bitrate(const std::string &client_key, int total_bitrate_kbps, bool notify_client = true);
    bool set_session_fec(const std::string &client_key, int fec_preference);
    void set_session_client_abr_active(const std::string &client_key, bool active);
  }  // namespace session
}  // namespace stream
