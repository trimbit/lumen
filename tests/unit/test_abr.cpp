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

  // High FEC (>80%) stays monotonically bounded rather than skipping FEC subtraction.
  const int with_80_fec = dynamic_param::compute_video_bitrate_kbps(50000, 80, 2, true, 0);
  const int with_100_fec = dynamic_param::compute_video_bitrate_kbps(50000, 100, 2, true, 0);
  EXPECT_EQ(with_100_fec, with_80_fec);
  EXPECT_LT(with_100_fec, with_20_fec);
}

TEST(DynamicParamBitrateMath, InitialFecAndDynamicFecRebudgetPreserveTotalBudget) {
  // Initial FEC matches host/client preference rules.
  EXPECT_EQ(dynamic_param::compute_initial_fec_percentage(std::nullopt, 20, false), 20);
  EXPECT_EQ(dynamic_param::compute_initial_fec_percentage(std::nullopt, 20, true), 10);
  EXPECT_EQ(dynamic_param::compute_initial_fec_percentage(-1, 20, false), 10);
  EXPECT_EQ(dynamic_param::compute_initial_fec_percentage(-2, 20, true), 10);
  EXPECT_EQ(dynamic_param::compute_initial_fec_percentage(-2, 20, false), 20);
  EXPECT_EQ(dynamic_param::compute_initial_fec_percentage(0, 20, true), 0);
  EXPECT_EQ(dynamic_param::compute_initial_fec_percentage(35, 20, true), 35);

  // LAN auto_fec release (10% -> 0%) reclaims full video budget for 80M, 120M, and 3M without exceeding requested total.
  const int init_80m = dynamic_param::compute_video_bitrate_kbps(80000, 10, 2, true, 0);
  const auto reclaimed_80m = dynamic_param::compute_fec_rebudget_video_bitrate_kbps(80000, init_80m, 0, 10, 2, true, 0);
  ASSERT_TRUE(reclaimed_80m.has_value());
  EXPECT_EQ(*reclaimed_80m, 80000 - 512 - 500);
  EXPECT_LE(*reclaimed_80m + 512 + 500, 80000);

  const int init_120m = dynamic_param::compute_video_bitrate_kbps(120000, 10, 2, true, 0);
  const auto reclaimed_120m = dynamic_param::compute_fec_rebudget_video_bitrate_kbps(120000, init_120m, 0, 10, 2, true, 0);
  ASSERT_TRUE(reclaimed_120m.has_value());
  EXPECT_EQ(*reclaimed_120m, 120000 - 512 - 500);
  EXPECT_LE(*reclaimed_120m + 512 + 500, 120000);

  const int init_3m = dynamic_param::compute_video_bitrate_kbps(3000, 10, 2, false, 0);
  const auto reclaimed_3m = dynamic_param::compute_fec_rebudget_video_bitrate_kbps(3000, init_3m, 0, 10, 2, false, 0);
  ASSERT_TRUE(reclaimed_3m.has_value());
  EXPECT_GT(*reclaimed_3m, init_3m);
  // Video + low-quality stereo audio (192) + 10% protocol headroom must stay <= 3000 Kbps.
  EXPECT_LE(*reclaimed_3m + 192, 3000);

  // Packet loss ramps FEC up (0% -> 25%): immediately reduces video bitrate so video*(1+fec)+audio <= total.
  const auto throttled_80m = dynamic_param::compute_fec_rebudget_video_bitrate_kbps(80000, *reclaimed_80m, 25, 0, 2, true, 0);
  ASSERT_TRUE(throttled_80m.has_value());
  EXPECT_LT(*throttled_80m, *reclaimed_80m);
  EXPECT_LE(static_cast<int>(*throttled_80m * 1.25) + 512 + 500, 80000);

  // Small 1% downward FEC jitter (25% -> 24%) is ignored to prevent encoder churn.
  EXPECT_FALSE(dynamic_param::compute_fec_rebudget_video_bitrate_kbps(80000, *throttled_80m, 24, 25, 2, true, 0).has_value());
  // Meaningful >=2% drop (25% -> 23%) or final release to 0% (1% -> 0%) updates cleanly.
  EXPECT_TRUE(dynamic_param::compute_fec_rebudget_video_bitrate_kbps(80000, *throttled_80m, 23, 25, 2, true, 0).has_value());
  const int at_1_fec = dynamic_param::compute_video_bitrate_kbps(80000, 1, 2, true, 0);
  EXPECT_TRUE(dynamic_param::compute_fec_rebudget_video_bitrate_kbps(80000, at_1_fec, 0, 1, 2, true, 0).has_value());

  // Same FEC & bitrate produces no-op.
  EXPECT_FALSE(dynamic_param::compute_fec_rebudget_video_bitrate_kbps(80000, *reclaimed_80m, 0, 0, 2, true, 0).has_value());

  // Respects host ceiling when re-budgeting.
  const auto capped = dynamic_param::compute_fec_rebudget_video_bitrate_kbps(80000, init_80m, 0, 10, 2, true, 40000);
  ASSERT_TRUE(capped.has_value());
  EXPECT_EQ(*capped, 40000 - 512 - 500);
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

  // Emergency loss (>5%) bypasses 3s moderate cooldown immediately: 36000 * 0.70 = 25200.
  auto a3 = abr::process_feedback(client, {.packet_loss = 8.0}, t0 + 2s);
  EXPECT_EQ(a3.new_bitrate_kbps, 25200);
  EXPECT_EQ(a3.reason, "fallback: emergency_drop");

  // Consecutive emergency losses within 1s (e.g. 200ms fast RTCP/RTX feedback on the same burst)
  // are rate-limited so bitrate cannot cascade multiple 30% cuts before the encoder reacts.
  auto a3_burst = abr::process_feedback(client, {.packet_loss = 8.0}, t0 + 2200ms);
  EXPECT_EQ(a3_burst.new_bitrate_kbps, 0);
  EXPECT_EQ(a3_burst.reason, "cooldown");

  // Clean feedback starts probing up after cooldown (3s) and 5 stable ticks (aligned with Foundation).
  for (int i = 0; i < 4; ++i) {
    auto p = abr::process_feedback(client, {.packet_loss = 0.0}, t0 + std::chrono::seconds(6 + i * 3));
    EXPECT_EQ(p.new_bitrate_kbps, 0);
  }
  auto p5 = abr::process_feedback(client, {.packet_loss = 0.0}, t0 + 18s);
  EXPECT_EQ(p5.new_bitrate_kbps, static_cast<int>(25200 * 1.05));
  EXPECT_EQ(p5.reason, "fallback: probe_up");

  // Manual slider update UP syncs state and raises ceiling up to host cap (60000).
  abr::update_current_bitrate(client, 80000, 60000);
  auto at_cap = abr::process_feedback(client, {.packet_loss = 0.0}, t0 + 25s);
  EXPECT_EQ(at_cap.new_bitrate_kbps, 0);

  // Drop from new manual ceiling (60000) reflects updated 60000 baseline rather than old 50000.
  auto drop_from_new = abr::process_feedback(client, {.packet_loss = 8.0}, t0 + 26s);
  EXPECT_EQ(drop_from_new.new_bitrate_kbps, static_cast<int>(60000 * 0.70));

  // Manual slider update DOWN (12000) lowers ceiling to 12000 so ABR does not override user downward.
  abr::update_current_bitrate(client, 12000, 60000);
  EXPECT_EQ(abr::process_feedback(client, {.packet_loss = 0.0}, t0 + 35s).new_bitrate_kbps, 0);
  EXPECT_EQ(abr::process_feedback(client, {.packet_loss = 0.0}, t0 + 38s).new_bitrate_kbps, 0);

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
  // Emergency drop (>5%): 2500 * 0.70 = 1750 -> clamped to 2000.
  auto action = abr::process_feedback(client, {.packet_loss = 6.0}, t0);
  EXPECT_EQ(action.new_bitrate_kbps, 2000);

  // Low-bitrate +5% probe up (2000 -> 2100) must advance without deadlocking.
  for (int i = 0; i < 4; ++i) {
    EXPECT_EQ(abr::process_feedback(client, {.packet_loss = 0.0}, t0 + std::chrono::seconds(4 + i * 3)).new_bitrate_kbps, 0);
  }
  auto probe = abr::process_feedback(client, {.packet_loss = 0.0}, t0 + 16s);
  EXPECT_EQ(probe.new_bitrate_kbps, 2100);
  EXPECT_EQ(probe.reason, "fallback: probe_up");

  abr::cleanup(client);
}

TEST(AbrHostCeiling, RangeUnderCeilingPreservesClientBoundsAndHandlesOmittedValues) {
  EXPECT_EQ(abr::range_under_ceiling(0, 80000, 2000, 150000, 20000), (abr::bitrate_range_t {2000, 20000}));
  EXPECT_EQ(abr::range_under_ceiling(30000, 80000, 2000, 150000, 20000), (abr::bitrate_range_t {20000, 20000}));
  EXPECT_EQ(abr::range_under_ceiling(0, 0, 2000, 150000, 90000), (abr::bitrate_range_t {2000, 90000}));
  EXPECT_EQ(abr::range_under_ceiling(0, 0, 2000, 150000, 0), (abr::bitrate_range_t {2000, 150000}));
  EXPECT_EQ(abr::range_under_ceiling(0, 0, 2000, 150000, -5), (abr::bitrate_range_t {2000, 150000}));
  EXPECT_EQ(abr::range_under_ceiling(8000, 0, 2000, 150000, 0), (abr::bitrate_range_t {8000, 150000}));

  const auto at = [](int ceiling) {
    return abr::range_under_ceiling(5000, 80000, 2000, 150000, ceiling);
  };
  EXPECT_EQ(at(20000), (abr::bitrate_range_t {5000, 20000}));
  EXPECT_EQ(at(50000), (abr::bitrate_range_t {5000, 50000}));
  EXPECT_EQ(at(120000), (abr::bitrate_range_t {5000, 80000}));
  EXPECT_EQ(at(0), (abr::bitrate_range_t {5000, 80000}));
}

TEST(AbrHostCeiling, RecomputesAndRestoresClientRangeWhenHostCeilingChanges) {
  const std::string client = "test-host-ceiling-client";
  const std::string omitted_client = "test-host-ceiling-omitted";
  abr::cleanup(client);
  abr::cleanup(omitted_client);

  // Explicit client range [30000, 80000] starts under a 20000 host ceiling -> squeezed to [20000, 20000].
  abr::config_t explicit_cfg;
  explicit_cfg.enabled = true;
  explicit_cfg.min_bitrate_kbps = 20000;
  explicit_cfg.max_bitrate_kbps = 20000;
  explicit_cfg.client_min_kbps = 30000;
  explicit_cfg.client_max_kbps = 80000;
  explicit_cfg.mode = abr::mode_e::balanced;
  abr::enable(client, explicit_cfg, 80000, 20000);

  // Omitted client bounds (0, 0) start under the same 20000 host ceiling -> [2000, 20000].
  abr::config_t omitted_cfg;
  omitted_cfg.enabled = true;
  omitted_cfg.min_bitrate_kbps = 2000;
  omitted_cfg.max_bitrate_kbps = 20000;
  omitted_cfg.client_min_kbps = 0;
  omitted_cfg.client_max_kbps = 0;
  omitted_cfg.mode = abr::mode_e::balanced;
  abr::enable(omitted_client, omitted_cfg, 20000, 20000);

  EXPECT_EQ(abr::current_range(client), (abr::bitrate_range_t {20000, 20000}));
  EXPECT_EQ(abr::current_bitrate(client), 20000);
  EXPECT_EQ(abr::current_range(omitted_client), (abr::bitrate_range_t {2000, 20000}));

  const auto t0 = std::chrono::steady_clock::time_point {} + 10s;
  // Clean ticks at ceiling do not exceed 20000.
  EXPECT_EQ(abr::process_feedback(client, {.packet_loss = 0.0}, t0).new_bitrate_kbps, 0);
  EXPECT_EQ(abr::process_feedback(client, {.packet_loss = 0.0}, t0 + 4s).new_bitrate_kbps, 0);

  // Raise ceiling to 50000 -> explicit client recovers min=30000 and max=50000; omitted rises to 50000.
  abr::apply_host_ceiling(50000);
  EXPECT_EQ(abr::current_range(client), (abr::bitrate_range_t {30000, 50000}));
  EXPECT_EQ(abr::current_bitrate(client), 30000);
  EXPECT_EQ(abr::current_range(omitted_client), (abr::bitrate_range_t {2000, 50000}));

  // Clean feedback now probes up above the old 20000 ceiling after 5 stable ticks.
  for (int i = 0; i < 4; ++i) {
    (void) abr::process_feedback(client, {.packet_loss = 0.0}, t0 + std::chrono::seconds(8 + i * 3));
  }
  const auto probe_after_raise = abr::process_feedback(client, {.packet_loss = 0.0}, t0 + 20s);
  EXPECT_GT(probe_after_raise.new_bitrate_kbps, 30000);
  EXPECT_LE(probe_after_raise.new_bitrate_kbps, 50000);

  // Raise ceiling to 120000 -> explicit client stops at its own 80000; omitted climbs to 120000.
  abr::apply_host_ceiling(120000);
  EXPECT_EQ(abr::current_range(client), (abr::bitrate_range_t {30000, 80000}));
  EXPECT_EQ(abr::current_range(omitted_client), (abr::bitrate_range_t {2000, 120000}));

  // Remove ceiling (0) -> explicit stays [30000, 80000]; omitted returns to default [2000, 150000].
  abr::apply_host_ceiling(0);
  EXPECT_EQ(abr::current_range(client), (abr::bitrate_range_t {30000, 80000}));
  EXPECT_EQ(abr::current_range(omitted_client), (abr::bitrate_range_t {2000, 150000}));

  // Manual request above current ceiling (90000 while ceiling is 40000) remembers 90000 for later raise.
  abr::update_current_bitrate(client, 90000, 40000);
  EXPECT_EQ(abr::current_range(client), (abr::bitrate_range_t {30000, 40000}));
  EXPECT_EQ(abr::current_bitrate(client), 40000);

  abr::apply_host_ceiling(100000);
  EXPECT_EQ(abr::current_range(client), (abr::bitrate_range_t {30000, 90000}));

  // Lowering ceiling mid-stream clamps current bitrate immediately, and loss drops from the new ceiling.
  abr::update_current_bitrate(client, 70000, 0);
  EXPECT_EQ(abr::current_bitrate(client), 70000);
  abr::apply_host_ceiling(45000);
  EXPECT_EQ(abr::current_bitrate(client), 45000);
  const auto drop_after_cap = abr::process_feedback(client, {.packet_loss = 8.0}, t0 + 30s);
  EXPECT_EQ(drop_after_cap.new_bitrate_kbps, static_cast<int>(45000 * 0.70));

  abr::cleanup(client);
  abr::cleanup(omitted_client);
}

TEST(AbrHostCeiling, IgnoresRttJitterWhenPacketLossIsZero) {
  const std::string client = "test-rtt-jitter-ignored";
  abr::cleanup(client);

  abr::config_t cfg;
  cfg.enabled = true;
  cfg.min_bitrate_kbps = 2000;
  cfg.max_bitrate_kbps = 50000;
  cfg.mode = abr::mode_e::balanced;
  abr::enable(client, cfg, 20000, 50000);

  const auto t0 = std::chrono::steady_clock::time_point {} + 10s;
  // Wireless RTT spikes without packet loss must NOT drop bitrate (aligned with Foundation).
  EXPECT_EQ(abr::process_feedback(client, {.packet_loss = 0.0, .rtt_ms = 10.0}, t0).new_bitrate_kbps, 0);
  EXPECT_EQ(abr::process_feedback(client, {.packet_loss = 0.0, .rtt_ms = 65.0}, t0 + 3s).new_bitrate_kbps, 0);
  EXPECT_EQ(abr::process_feedback(client, {.packet_loss = 0.0, .rtt_ms = 140.0}, t0 + 6s).new_bitrate_kbps, 0);
  EXPECT_EQ(abr::current_bitrate(client), 20000);

  abr::cleanup(client);
}

TEST(AbrHostCeiling, ResolveTargetFollowsAbrInsteadOfJumpingToWanted) {
  // Active ABR at 20000 (wanted=80000) stays at 20000 when host ceiling rises to 50000.
  EXPECT_EQ(abr::resolve_host_ceiling_target_kbps(/*abr_enabled=*/true, 20000, 80000, 50000), 20000);
  // Active ABR whose min floor raised current to 30000 follows 30000 (not 50000/80000).
  EXPECT_EQ(abr::resolve_host_ceiling_target_kbps(/*abr_enabled=*/true, 30000, 80000, 50000), 30000);
  // Active ABR under WebRTC REMB cap at 11600 stays at 11600 when host ceiling rises to 50000.
  EXPECT_EQ(abr::resolve_host_ceiling_target_kbps(/*abr_enabled=*/true, 11600, 50000, 50000), 11600);
  // Active ABR when host lowers ceiling to 20000 (after apply_host_ceiling clamped ABR to 20000) targets 20000.
  EXPECT_EQ(abr::resolve_host_ceiling_target_kbps(/*abr_enabled=*/true, 20000, 80000, 20000), 20000);
  // Active ABR with uninitialized bitrate returns 0 (no-op).
  EXPECT_EQ(abr::resolve_host_ceiling_target_kbps(/*abr_enabled=*/true, 0, 80000, 50000), 0);

  // Non-ABR sessions restore min(wanted, cap), or full wanted when cap == 0.
  EXPECT_EQ(abr::resolve_host_ceiling_target_kbps(/*abr_enabled=*/false, 0, 80000, 50000), 50000);
  EXPECT_EQ(abr::resolve_host_ceiling_target_kbps(/*abr_enabled=*/false, 0, 80000, 100000), 80000);
  EXPECT_EQ(abr::resolve_host_ceiling_target_kbps(/*abr_enabled=*/false, 0, 80000, 0), 80000);
  EXPECT_EQ(abr::resolve_host_ceiling_target_kbps(/*abr_enabled=*/false, 0, 0, 50000), 0);
}
