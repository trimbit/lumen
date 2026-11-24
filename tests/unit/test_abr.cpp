/**
 * @file tests/unit/test_abr.cpp
 * @brief Unit tests for Foundation 0x5506 dynamic param encoding and local ABR engine.
 */
#include "src/abr.h"
#include "tests/tests_common.h"

using namespace std::chrono_literals;

TEST(DynamicParamProtocol, RoundTripsBitrateAndFec) {
  const auto encoded = dynamic_param::encode_bitrate_update(42500);
  std::int32_t param_type = -1;
  std::int32_t param_value = 0;
  ASSERT_TRUE(dynamic_param::decode_i32_param(
    std::string_view(reinterpret_cast<const char *>(encoded.data()), encoded.size()),
    param_type,
    param_value
  ));
  EXPECT_EQ(param_type, static_cast<std::int32_t>(dynamic_param::type_e::bitrate));
  EXPECT_EQ(param_value, 42500);

  const auto encoded_fec = dynamic_param::encode_i32_param(dynamic_param::type_e::fec_percentage, -1);
  ASSERT_TRUE(dynamic_param::decode_i32_param(
    std::string_view(reinterpret_cast<const char *>(encoded_fec.data()), encoded_fec.size()),
    param_type,
    param_value
  ));
  EXPECT_EQ(param_type, static_cast<std::int32_t>(dynamic_param::type_e::fec_percentage));
  EXPECT_EQ(param_value, -1);

  EXPECT_FALSE(dynamic_param::decode_i32_param("short", param_type, param_value));
}

TEST(DynamicParamBitrateMath, AccountsForFecAudioAndHostCeiling) {
  const int with_20_fec = dynamic_param::compute_video_bitrate_kbps(50000, 20, 2, true, 0);
  const int with_0_fec = dynamic_param::compute_video_bitrate_kbps(50000, 0, 2, true, 0);
  EXPECT_GT(with_0_fec, with_20_fec);
  EXPECT_EQ(with_20_fec, 50000 * 80 / 100 - 512 - 500);
  EXPECT_EQ(with_0_fec, 50000 - 512 - 500);

  const int capped = dynamic_param::compute_video_bitrate_kbps(80000, 0, 2, true, 30000);
  EXPECT_EQ(capped, 30000 - 512 - 500);

  const int floored = dynamic_param::compute_video_bitrate_kbps(1200, 20, 2, true, 0);
  EXPECT_EQ(floored, dynamic_param::min_bitrate_kbps);
}

TEST(AbrEngine, HandlesEmergencyDropCooldownProbeUpAndCleanup) {
  const std::string client = "test-vplus-client";
  abr::cleanup(client);

  abr::config_t cfg;
  cfg.enabled = true;
  cfg.min_bitrate_kbps = 10000;
  cfg.max_bitrate_kbps = 50000;
  cfg.mode = abr::mode_e::balanced;
  abr::enable(client, cfg, 40000, 45000);  // host cap limits max to 45000
  EXPECT_TRUE(abr::is_enabled(client));

  const auto t0 = std::chrono::steady_clock::time_point {} + 10s;

  // Moderate loss (3%) triggers 10% drop -> 36000 Kbps.
  auto a1 = abr::process_feedback(client, {.packet_loss = 3.0}, t0);
  EXPECT_EQ(a1.new_bitrate_kbps, 36000);
  EXPECT_EQ(a1.reason, "fallback: moderate_drop");

  // Another moderate loss within 3s cooldown is suppressed.
  auto a2 = abr::process_feedback(client, {.packet_loss = 3.0}, t0 + 1s);
  EXPECT_EQ(a2.new_bitrate_kbps, 0);
  EXPECT_EQ(a2.reason, "cooldown");

  // Emergency loss (>5%) bypasses cooldown immediately: 36000 * 0.70 = 25200.
  auto a3 = abr::process_feedback(client, {.packet_loss = 8.0}, t0 + 2s);
  EXPECT_EQ(a3.new_bitrate_kbps, 25200);
  EXPECT_EQ(a3.reason, "fallback: emergency_drop");

  // Clean feedback starts probing up only after cooldown (3s) and 2 stable ticks.
  auto p1 = abr::process_feedback(client, {.packet_loss = 0.0}, t0 + 6s);
  EXPECT_EQ(p1.new_bitrate_kbps, 0);
  auto p2 = abr::process_feedback(client, {.packet_loss = 0.0}, t0 + 7s);
  EXPECT_EQ(p2.new_bitrate_kbps, static_cast<int>(25200 * 1.05));
  EXPECT_EQ(p2.reason, "fallback: probe_up");

  // Manual slider update UP syncs state and raises ceiling up to host cap (60000).
  abr::update_current_bitrate(client, 80000, 60000);
  auto at_cap = abr::process_feedback(client, {.packet_loss = 0.0}, t0 + 15s);
  EXPECT_EQ(at_cap.new_bitrate_kbps, 0);

  // Drop from new manual ceiling (60000) reflects updated 60000 baseline rather than old 50000.
  auto drop_from_new = abr::process_feedback(client, {.packet_loss = 8.0}, t0 + 16s);
  EXPECT_EQ(drop_from_new.new_bitrate_kbps, static_cast<int>(60000 * 0.70));

  // Manual slider update DOWN (12000) lowers ceiling to 12000 so ABR does not override user downward.
  abr::update_current_bitrate(client, 12000, 60000);
  EXPECT_EQ(abr::process_feedback(client, {.packet_loss = 0.0}, t0 + 25s).new_bitrate_kbps, 0);
  EXPECT_EQ(abr::process_feedback(client, {.packet_loss = 0.0}, t0 + 26s).new_bitrate_kbps, 0);

  abr::cleanup(client);
  EXPECT_FALSE(abr::is_enabled(client));
}

TEST(AbrEngine, RespectsModesAndMinFloor) {
  const std::string client = "test-lowlat-client";
  abr::cleanup(client);

  abr::config_t cfg;
  cfg.enabled = true;
  cfg.min_bitrate_kbps = 0;  // defaults to 2000
  cfg.max_bitrate_kbps = 15000;
  cfg.mode = abr::mode_e::low_latency;
  abr::enable(client, cfg, 2500, 0);

  const auto t0 = std::chrono::steady_clock::time_point {} + 10s;
  // Emergency drop in low_latency (>3.5%): 2500 * 0.65 = 1625 -> clamped to 2000.
  auto action = abr::process_feedback(client, {.packet_loss = 4.5}, t0);
  EXPECT_EQ(action.new_bitrate_kbps, 2000);

  abr::cleanup(client);
}
