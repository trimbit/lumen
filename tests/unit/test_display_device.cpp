/**
 * @file tests/unit/test_display_device.cpp
 * @brief Test src/display_device.*.
 */
#include "../tests_common.h"

#include <src/config.h>
#include <src/display_device.h>
#include <src/rtsp.h>

TEST(DisplayDeviceTests, MapOutputNamePassthrough) {
  EXPECT_EQ(display_device::map_output_name(""), "");
  EXPECT_EQ(display_device::map_output_name("0"), "0");
  EXPECT_EQ(display_device::map_output_name("69733248"), "69733248");
}

TEST(DisplayDeviceTests, EnumerateDevicesReturnsEmpty) {
  const auto devices = display_device::enumerate_devices();
  EXPECT_TRUE(devices.empty());
}

TEST(DisplayDeviceTests, ResetPersistenceReturnsTrue) {
  EXPECT_TRUE(display_device::reset_persistence());
}

TEST(DisplayDeviceTests, InitReturnsValidGuard) {
  config::video_t video_config {};
  auto guard = display_device::init("", video_config);
  ASSERT_NE(guard, nullptr);
  EXPECT_NO_THROW(guard.reset());
}

TEST(DisplayDeviceTests, ConfigureAndRevertAreSafeNoOps) {
  config::video_t video_config {};
  rtsp_stream::launch_session_t session {};
  EXPECT_NO_THROW(display_device::configure_display(video_config, session));
  EXPECT_NO_THROW(display_device::revert_configuration());
}

TEST(DisplayDeviceTests, CreateVirtualDisplayDisabledOrInvalidInput) {
  config::video_t video_config {};
  video_config.virtual_display = "disabled";
  rtsp_stream::launch_session_t session {};
  session.width = 1920;
  session.height = 1080;
  session.fps = 60;
  EXPECT_NO_THROW(display_device::create_virtual_display(video_config, session));

  video_config.virtual_display = "enabled";
  session.width = 0;
  session.height = 1080;
  session.fps = 60;
  EXPECT_NO_THROW(display_device::create_virtual_display(video_config, session));
}

TEST(DisplayDeviceTests, ResizeVirtualDisplayRejectsDisabledOrInvalidParams) {
  config::video_t video_config {};
  video_config.virtual_display = "disabled";
  EXPECT_FALSE(display_device::resize_virtual_display(video_config, 1920, 1080, 60, 1.0, false));

  video_config.virtual_display = "enabled";
  EXPECT_FALSE(display_device::resize_virtual_display(video_config, 0, 1080, 60, 1.0, false));
  EXPECT_FALSE(display_device::resize_virtual_display(video_config, 1920, 0, 60, 1.0, false));
  EXPECT_FALSE(display_device::resize_virtual_display(video_config, 1920, 1080, 0, 1.0, false));
  // No active virtual display created in unit tests, so resize must return false cleanly.
  EXPECT_FALSE(display_device::resize_virtual_display(video_config, 1920, 1080, 60, 2.0, false));
}
