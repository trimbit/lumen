/**
 * @file tests/unit/test_video_fec.cpp
 * @brief Unit tests for dynamic/auto video FEC selection and controller.
 */
#include "src/video_fec.h"
#include "tests/tests_common.h"

TEST(VideoFecParsePreference, AcceptsValidValuesAndRejectsInvalid) {
  EXPECT_EQ(video_fec::parse_preference("-2"), std::optional<int> {-2});
  EXPECT_EQ(video_fec::parse_preference("-1"), std::optional<int> {-1});
  EXPECT_EQ(video_fec::parse_preference("0"), std::optional<int> {0});
  EXPECT_EQ(video_fec::parse_preference("20"), std::optional<int> {20});
  EXPECT_EQ(video_fec::parse_preference("100"), std::optional<int> {100});

  EXPECT_FALSE(video_fec::parse_preference("").has_value());
  EXPECT_FALSE(video_fec::parse_preference("-3").has_value());
  EXPECT_FALSE(video_fec::parse_preference("101").has_value());
  EXPECT_FALSE(video_fec::parse_preference("20 ").has_value());
  EXPECT_FALSE(video_fec::parse_preference(" 20").has_value());
  EXPECT_FALSE(video_fec::parse_preference("12abc").has_value());
  EXPECT_FALSE(video_fec::parse_preference("-").has_value());
}

TEST(VideoFecSelectPercentage, ZeroLossReturnsZeroAndScalesMonotonically) {
  EXPECT_EQ(video_fec::select_percentage(0.0, 50, 0, 100), 0U);
  EXPECT_EQ(video_fec::select_percentage(0.0, 50, 2, 100), 0U);

  const unsigned pct_1 = video_fec::select_percentage(0.01, 50, 0, 100);
  const unsigned pct_5 = video_fec::select_percentage(0.05, 50, 0, 100);
  const unsigned pct_15 = video_fec::select_percentage(0.15, 50, 0, 100);

  EXPECT_GT(pct_1, 0U);
  EXPECT_GE(pct_5, pct_1);
  EXPECT_GE(pct_15, pct_5);
  EXPECT_LE(pct_15, 100U);
}

TEST(VideoFecLossWindow, ExpiresEntriesAfterTenSeconds) {
  video_fec::loss_window_t window;
  EXPECT_FALSE(window.estimate(1000).has_value());

  window.record(100, 10, 1000);
  auto est1 = window.estimate(5000);
  ASSERT_TRUE(est1.has_value());
  EXPECT_NEAR(*est1, 0.10, 1e-6);

  window.record(100, 0, 6000);
  auto est2 = window.estimate(8000);
  ASSERT_TRUE(est2.has_value());
  EXPECT_NEAR(*est2, 0.05, 1e-6);

  // At t=12000, entry at t=1000 (>10000ms old) expires, leaving only t=6000 (0 loss).
  auto est3 = window.estimate(12000);
  ASSERT_TRUE(est3.has_value());
  EXPECT_NEAR(*est3, 0.0, 1e-6);

  // At t=17000, all entries expired.
  EXPECT_FALSE(window.estimate(17000).has_value());
}

TEST(VideoFecController, HandlesModesSummaryAndSequenceGaps) {
  video_fec::controller_t ctrl;
  ctrl.configure(video_fec::mode_e::automatic, 0, 20, false, true, false, 1000);

  // Before any feedback arrives, falls back to host default.
  EXPECT_EQ(ctrl.percentage(40, 0, 1000), 20U);

  // Clean 0x5510 summary drops FEC to 0%.
  EXPECT_TRUE(ctrl.report_fec_summary(1, 200, 0, 1500));
  EXPECT_EQ(ctrl.percentage(40, 0, 1600), 0U);

  // Duplicate or out-of-order sequence is rejected.
  EXPECT_FALSE(ctrl.report_fec_summary(1, 200, 20, 1700));
  EXPECT_EQ(ctrl.percentage(40, 0, 1750), 0U);

  // Sequence jump clears old window and applies new loss observation immediately.
  EXPECT_TRUE(ctrl.report_fec_summary(5, 100, 10, 2000));
  EXPECT_GT(ctrl.percentage(40, 0, 2050), 10U);

  // Fixed mode overrides automatic window.
  EXPECT_TRUE(ctrl.set_runtime_preference(15));
  EXPECT_EQ(ctrl.percentage(40, 0, 2100), 15U);

  // Host mode uses host default when host_automatic=false.
  EXPECT_TRUE(ctrl.set_runtime_preference(video_fec::host_preference));
  EXPECT_EQ(ctrl.percentage(40, 0, 2200), 20U);

  // Invalid runtime preference is rejected.
  EXPECT_FALSE(ctrl.set_runtime_preference(105));
  EXPECT_FALSE(ctrl.set_runtime_preference(-3));
}

TEST(VideoFecController, SupportsVoidLinkLossStatsFallbackOnlyWhenNotNegotiated) {
  video_fec::controller_t negotiated;
  negotiated.configure(video_fec::mode_e::host, 0, 20, true, true, true, 1000);
  EXPECT_FALSE(negotiated.report_loss_stats(5, 100, 1500));

  video_fec::controller_t fallback;
  fallback.configure(video_fec::mode_e::host, 0, 20, true, false, true, 1000);
  EXPECT_TRUE(fallback.report_loss_stats(0, 200, 1500));
  EXPECT_EQ(fallback.percentage(40, 0, 1600), 0U);

  // Loss impulse pushes FEC up, then cools down after 10s when clean traffic resumes.
  EXPECT_TRUE(fallback.report_loss_stats(10, 100, 2000));
  EXPECT_GT(fallback.percentage(40, 0, 2100), 5U);

  EXPECT_TRUE(fallback.report_loss_stats(0, 500, 12500));
  EXPECT_EQ(fallback.percentage(40, 0, 12600), 0U);
}
