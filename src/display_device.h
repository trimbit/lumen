/**
 * @file src/display_device.h
 * @brief Declarations for display device handling.
 */
#pragma once

// standard includes
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// forward declarations
namespace platf {
  class deinit_t;
}

namespace config {
  struct video_t;
}

namespace rtsp_stream {
  struct launch_session_t;
}

namespace display_device {
  /**
   * @brief Additional info for an active enumerated display device.
   */
  struct DeviceInfo {};

  /**
   * @brief Minimal representation of an enumerated display device.
   */
  struct EnumeratedDevice {
    std::string m_device_id;
    std::string m_friendly_name;
    std::optional<DeviceInfo> m_info;
  };

  using EnumeratedDeviceList = std::vector<EnumeratedDevice>;

  /**
   * @brief Initialize display device lifecycle management.
   * @param persistence_filepath Unused on macOS; retained for API compatibility.
   * @param video_config User's video related configuration.
   * @returns A deinit_t instance that performs cleanup (including destroying any macOS virtual display) when destroyed.
   */
  [[nodiscard]] std::unique_ptr<platf::deinit_t> init(const std::filesystem::path &persistence_filepath, const config::video_t &video_config);

  /**
   * @brief Map the output name to a specific display.
   * @param output_name The user-configurable output name.
   * @returns Mapped display name (passthrough on macOS).
   */
  [[nodiscard]] std::string map_output_name(const std::string &output_name);

  /**
   * @brief Configure the display device based on the user configuration and the session information.
   * @param video_config User's video related configuration.
   * @param session Session information.
   */
  void configure_display(const config::video_t &video_config, const rtsp_stream::launch_session_t &session);

  /**
   * @brief Revert the display configuration and restore the previous state.
   */
  void revert_configuration();

  /**
   * @brief Create a virtual display matching the client's requested resolution (macOS only).
   * @param video_config User's video related configuration.
   * @param session Session information containing width, height, and fps.
   * @note Must be called AFTER probe_encoders() to avoid capturing an unready display.
   */
  void create_virtual_display(const config::video_t &video_config, const rtsp_stream::launch_session_t &session);

  /**
   * @brief Dynamically resize the active macOS virtual display without disconnecting the stream.
   */
  bool resize_virtual_display(
    const config::video_t &video_config,
    int width,
    int height,
    int fps,
    double requested_scale,
    bool enable_hdr = false
  );

  /**
   * @brief Reset persisted display device state (no-op returning true on macOS).
   * @return True if persistence was reset, false otherwise.
   */
  [[nodiscard]] bool reset_persistence();

  /**
   * @brief Enumerate the available devices.
   * @return A list of devices (empty on macOS).
   */
  [[nodiscard]] EnumeratedDeviceList enumerate_devices();
}  // namespace display_device
