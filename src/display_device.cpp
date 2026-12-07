/**
 * @file src/display_device.cpp
 * @brief Definitions for display device handling.
 */
// header include
#include "display_device.h"

// standard includes
#include <exception>
#include <ios>
#include <mutex>

// local includes
#include "config.h"
#include "logging.h"
#include "platform/common.h"
#include "platform/macos/hdr_capture.h"
#include "platform/macos/virtual_display_geometry.h"
#ifdef __APPLE__
  #include "platform/macos/virtual_display.h"
#endif
#include "rtsp.h"

namespace display_device {
  namespace {
    std::mutex dd_mutex;
  }  // namespace

  std::unique_ptr<platf::deinit_t> init(
    [[maybe_unused]] const std::filesystem::path &persistence_filepath,
    [[maybe_unused]] const config::video_t &video_config
  ) {
    class deinit_t: public platf::deinit_t {
    public:
      ~deinit_t() override {
        std::lock_guard lock {dd_mutex};
        try {
#ifdef __APPLE__
          platf::virtual_display_destroy();
#endif
        } catch (const std::exception &err) {
          BOOST_LOG(fatal) << err.what();
        }
      }
    };

    return std::make_unique<deinit_t>();
  }

  std::string map_output_name(const std::string &output_name) {
    return output_name;
  }

  void configure_display(
    [[maybe_unused]] const config::video_t &video_config,
    [[maybe_unused]] const rtsp_stream::launch_session_t &session
  ) {
  }

  void revert_configuration() {
  }

  void create_virtual_display(
    [[maybe_unused]] const config::video_t &video_config,
    [[maybe_unused]] const rtsp_stream::launch_session_t &session
  ) {
#ifdef __APPLE__
    // Clean up any warm virtual display when the user disabled virtual_display in config.
    if (video_config.virtual_display != "enabled") {
      if (platf::virtual_display_get_id() != 0) {
        platf::virtual_display_destroy();
      }
      return;
    }
    if (session.width > 0 && session.height > 0 && session.fps > 0) {
      const auto requested_scale = config::virtual_display_scale_for_client(session.unique_id, session.client_uuid, session.client_name);
      const auto client_desc = session.client_name.empty()
        ? session.unique_id
        : (session.client_name + " (" + session.unique_id + ")");
      auto geometry = virtual_display::calculate(session.width, session.height, session.fps, requested_scale);
      if (!geometry) {
        BOOST_LOG(warning) << "HiDPI virtual display geometry is outside safe limits: stream="
                           << session.width << "x" << session.height << "@" << session.fps
                           << ", client=" << client_desc
                           << ", requested_scale=" << requested_scale
                           << ". Falling back to native 1x display.";
        geometry = virtual_display::calculate(session.width, session.height, session.fps, 1.0);
        if (!geometry) {
          BOOST_LOG(error) << "Native virtual display geometry is also outside safe limits: stream="
                           << session.width << "x" << session.height << "@" << session.fps;
          return;
        }
      }

      const auto vd_identity = virtual_display::identity_for_geometry(*geometry, LUMEN_VD_PRIMARY_SLOT);
      const auto requested_range = platf::macos_hdr::dynamic_range_from_view(video_config.vt.capture_dynamic_range_macos);
      const bool enable_hdr = platf::macos_hdr::virtual_display_should_enable_hdr({
        .range = requested_range,
        .platform_supports_hdr = platf::macos_platform_supports_hdr_capture(),
        .session_requests_hdr = session.enable_hdr,
      });
      BOOST_LOG(info) << "Virtual display geometry: stream=" << geometry->stream_width << "x" << geometry->stream_height
                      << "@" << geometry->refresh_rate << ", client=" << client_desc
                      << ", requested_scale=" << requested_scale
                      << ", effective_scale=" << geometry->effective_scale
                      << ", logical=" << geometry->logical_width << "x" << geometry->logical_height
                      << ", backing=" << geometry->backing_width << "x" << geometry->backing_height
                      << ", hidpi=" << (geometry->hidpi ? "yes" : "no")
                      << ", hdr=" << (enable_hdr ? "yes" : "no")
                      << ", identity vendor=0x" << std::hex << vd_identity.vendor_id << std::dec
                      << " (" << vd_identity.vendor_id << ") product=0x" << std::hex << vd_identity.product_id << std::dec
                      << " (" << vd_identity.product_id << ") serial=0x" << std::hex << vd_identity.serial_num << std::dec
                      << " (" << vd_identity.serial_num << ")";

      // Ensure display and window server are awake before creating virtual display
      platf::wake_display();

      bool reused = false;
      auto vd_id = ::virtual_display_create_ex(
        geometry->stream_width,
        geometry->stream_height,
        geometry->refresh_rate,
        geometry->logical_width,
        geometry->logical_height,
        geometry->backing_width,
        geometry->backing_height,
        vd_identity.product_id,
        enable_hdr,
        &reused
      );
      if (vd_id != 0) {
        BOOST_LOG(info) << (reused ? "Reused warm virtual display " : "Created virtual display ")
                        << vd_id << " (" << session.width << "x" << session.height << "@" << session.fps << "Hz, hdr="
                        << (enable_hdr ? "yes" : "no") << ", edr_headroom=" << platf::virtual_display_get_edr_headroom() << "x)"
                        << " identity vendor=" << vd_identity.vendor_id << " product=" << vd_identity.product_id
                        << " serial=" << vd_identity.serial_num << " (CGDirectDisplayID " << vd_id << " is volatile, not identity)";
        if (!reused) {
          // Wait until WindowServer / ScreenCaptureKit reports the virtual display as capturable.
          // Returns immediately once ready (typically <200ms) instead of sleeping a fixed 5s.
          if (!platf::wait_for_virtual_display_ready(vd_id, 5000)) {
            BOOST_LOG(warning) << "Virtual display " << vd_id
                               << " was not confirmed by ScreenCaptureKit within 5000ms; continuing to capture anyway";
          }
        }
      } else {
        BOOST_LOG(warning) << "Failed to create virtual display, falling back to existing display";
      }
    }
#endif
  }

  bool resize_virtual_display(
    const config::video_t &video_config,
    int width,
    int height,
    int fps,
    double requested_scale,
    bool enable_hdr
  ) {
#ifdef __APPLE__
    if (video_config.virtual_display != "enabled" || width <= 0 || height <= 0 || fps <= 0) {
      return false;
    }
    if (platf::virtual_display_get_id() == 0) {
      return false;
    }
    auto geometry = virtual_display::calculate(width, height, fps, requested_scale);
    if (!geometry) {
      geometry = virtual_display::calculate(width, height, fps, 1.0);
      if (!geometry) {
        return false;
      }
    }
    const auto vd_identity = virtual_display::identity_for_geometry(*geometry, LUMEN_VD_PRIMARY_SLOT);
    const auto requested_range = platf::macos_hdr::dynamic_range_from_view(video_config.vt.capture_dynamic_range_macos);
    const bool effective_hdr = platf::macos_hdr::virtual_display_should_enable_hdr({
      .range = requested_range,
      .platform_supports_hdr = platf::macos_platform_supports_hdr_capture(),
      .session_requests_hdr = enable_hdr,
    });
    platf::wake_display();
    bool recreated = false;
    const auto vd_id = ::virtual_display_resize_ex(
      geometry->stream_width,
      geometry->stream_height,
      geometry->refresh_rate,
      geometry->logical_width,
      geometry->logical_height,
      geometry->backing_width,
      geometry->backing_height,
      vd_identity.product_id,
      effective_hdr,
      &recreated
    );
    if (vd_id == 0) {
      BOOST_LOG(warning) << "Failed to resize virtual display to " << width << "x" << height << "@" << fps;
      return false;
    }
    BOOST_LOG(info) << "Resized virtual display " << vd_id << " (" << width << "x" << height << "@" << fps
                    << "Hz, scale=" << geometry->effective_scale
                    << ", hdr=" << (effective_hdr ? "yes" : "no")
                    << ", mode=" << (recreated ? "recreated" : "in-place") << ")";
    if (recreated) {
      if (!platf::wait_for_virtual_display_ready(vd_id, 2000)) {
        BOOST_LOG(warning) << "Recreated virtual display " << vd_id
                           << " was not confirmed by ScreenCaptureKit within 2000ms; continuing to capture anyway";
      }
    }
    return true;
#else
    (void) video_config;
    (void) width;
    (void) height;
    (void) fps;
    (void) requested_scale;
    (void) enable_hdr;
    return false;
#endif
  }

  bool reset_persistence() {
    return true;
  }

  EnumeratedDeviceList enumerate_devices() {
    return {};
  }
}  // namespace display_device
