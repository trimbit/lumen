/**
 * @file tests/unit/test_video_fec.cpp
 * @brief Unit tests for dynamic/auto video FEC hysteresis controller and video pacing.
 */
#include "src/video_fec.h"
#include "src/video_pacing.h"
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

TEST(VideoFecLossWindow, TracksPeakOneSecondLossAndExpiresAfterTenSeconds) {
  video_fec::loss_window_t window;
  EXPECT_FALSE(window.estimate(1000).has_value());

  window.record(100, 10, 1000);
  auto est1 = window.estimate(5000);
  ASSERT_TRUE(est1.has_value());
  EXPECT_NEAR(*est1, 0.10, 1e-6);

  // Peak 1-second loss rate stays 0.10 while the 1s bucket is still within 10s.
  window.record(100, 0, 6000);
  auto est2 = window.estimate(8000);
  ASSERT_TRUE(est2.has_value());
  EXPECT_NEAR(*est2, 0.10, 1e-6);

  // At t=12000 (second 12), bucket at second 1 is >= 10s old, leaving only second 6 (0 loss).
  auto est3 = window.estimate(12000);
  ASSERT_TRUE(est3.has_value());
  EXPECT_NEAR(*est3, 0.0, 1e-6);

  // At t=17000 (second 17), all entries expired.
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

  // Stale feedback (>3000ms) falls back to host default.
  EXPECT_EQ(ctrl.percentage(40, 0, 5500), 20U);

  // Fixed mode overrides automatic window.
  EXPECT_TRUE(ctrl.set_runtime_preference(15));
  EXPECT_EQ(ctrl.percentage(40, 0, 5600), 15U);

  // Host mode uses host default when host_automatic=false.
  EXPECT_TRUE(ctrl.set_runtime_preference(video_fec::host_preference));
  EXPECT_EQ(ctrl.percentage(40, 0, 5700), 20U);

  // Invalid runtime preference is rejected.
  EXPECT_FALSE(ctrl.set_runtime_preference(105));
  EXPECT_FALSE(ctrl.set_runtime_preference(-3));
}

TEST(VideoFecController, HysteresisBacksOffAfterPrematureReleaseAndDecaysWhenClean) {
  video_fec::controller_t ctrl;
  ctrl.configure(video_fec::mode_e::automatic, 0, 20, false, true, false, 0);

  // Initial loss arms protection.
  std::uint32_t seq = 1;
  EXPECT_TRUE(ctrl.report_fec_summary(seq++, 100, 10, 1000));
  const unsigned armed = ctrl.percentage(40, 0, 1100);
  EXPECT_GT(armed, 10U);

  // Clean reports until the loss bucket expires at second 11 -> first release happens immediately (delay=0).
  for (std::int64_t t = 2000; t <= 11000; t += 1000) {
    EXPECT_TRUE(ctrl.report_fec_summary(seq++, 100, 0, t));
  }
  EXPECT_EQ(ctrl.percentage(40, 0, 11100), 0U);

  // Loss returns within 4s of release -> premature release doubles extra hold delay to 10s
  // and re-arms at least as strong as the released epoch.
  EXPECT_TRUE(ctrl.report_fec_summary(seq++, 100, 2, 13000));
  EXPECT_EQ(ctrl.percentage(40, 0, 13100), armed);

  // Clean reports for 10s (second 23): loss bucket expires, but hysteresis holds protection for extra 10s.
  for (std::int64_t t = 14000; t <= 23000; t += 1000) {
    EXPECT_TRUE(ctrl.report_fec_summary(seq++, 100, 0, t));
  }
  EXPECT_EQ(ctrl.percentage(40, 0, 23100), armed);

  // Continue clean reports for another 10s (to t=33200) -> extra hold expires, protection releases to 0%.
  for (std::int64_t t = 24000; t <= 33000; t += 1000) {
    EXPECT_TRUE(ctrl.report_fec_summary(seq++, 100, 0, t));
  }
  EXPECT_EQ(ctrl.percentage(40, 0, 33200), 0U);
}

TEST(VideoFecController, SupportsVoidLinkLossStatsFallbackOnlyWhenNotNegotiated) {
  video_fec::controller_t negotiated;
  negotiated.configure(video_fec::mode_e::host, 0, 20, true, true, true, 1000);
  EXPECT_FALSE(negotiated.report_loss_stats(5, 100, 1500));

  video_fec::controller_t fallback;
  fallback.configure(video_fec::mode_e::host, 0, 20, true, false, true, 1000);
  EXPECT_TRUE(fallback.report_loss_stats(0, 200, 1500));
  EXPECT_EQ(fallback.percentage(40, 0, 1600), 0U);

  // Loss impulse pushes FEC up, then cools down after 10s of continuous fresh clean reports.
  EXPECT_TRUE(fallback.report_loss_stats(10, 100, 2000));
  EXPECT_GT(fallback.percentage(40, 0, 2100), 5U);

  for (std::int64_t t = 4000; t <= 12000; t += 2000) {
    EXPECT_TRUE(fallback.report_loss_stats(0, 500, t));
  }
  EXPECT_EQ(fallback.percentage(40, 0, 12500), 0U);
}

TEST(VideoFecController, LossStatsFallbackHandlesStandardFiveSecondCadence) {
  video_fec::controller_t fallback;
  fallback.configure(video_fec::mode_e::host, 0, 20, true, false, true, 0);

  // Standard Moonlight/VoidLink sends IDX_LOSS_STATS (0x0201) every 5000ms.
  EXPECT_TRUE(fallback.report_loss_stats(0, 500, 5000));
  EXPECT_EQ(fallback.percentage(40, 0, 5100), 0U);
  EXPECT_EQ(fallback.percentage(40, 0, 9900), 0U);

  // Subsequent 5000ms clean reports must not trip feedback timeout or stick on fallback.
  EXPECT_TRUE(fallback.report_loss_stats(0, 500, 10000));
  EXPECT_EQ(fallback.percentage(40, 0, 10100), 0U);
  EXPECT_EQ(fallback.percentage(40, 0, 14900), 0U);

  // Loss impulse at 15s arms protection, then cools down after 10s of 5s clean reports.
  EXPECT_TRUE(fallback.report_loss_stats(25, 500, 15000));
  EXPECT_GT(fallback.percentage(40, 0, 15100), 0U);

  EXPECT_TRUE(fallback.report_loss_stats(0, 500, 20000));
  EXPECT_TRUE(fallback.report_loss_stats(0, 500, 25000));
  EXPECT_EQ(fallback.percentage(40, 0, 25100), 0U);

  // Exceeding loss_stats_timeout_ms (12000ms) falls back to host default.
  EXPECT_EQ(fallback.percentage(40, 0, 37500), 20U);
}

TEST(VideoFecController, ReleaseClearsEpochLossSoLaterSequenceJumpDoesNotResurrectIt) {
  video_fec::controller_t ctrl;
  ctrl.configure(video_fec::mode_e::automatic, 0, 20, false, true, false, 0);

  // Arm with 10% loss, release once, then trigger premature release so release_delay_ms_ > 0.
  std::uint32_t seq = 1;
  EXPECT_TRUE(ctrl.report_fec_summary(seq++, 100, 10, 1000));
  const unsigned armed_10pct = ctrl.percentage(40, 0, 1100);
  EXPECT_GT(armed_10pct, 10U);

  for (std::int64_t t = 2000; t <= 11000; t += 1000) {
    EXPECT_TRUE(ctrl.report_fec_summary(seq++, 100, 0, t));
  }
  EXPECT_EQ(ctrl.percentage(40, 0, 11100), 0U);

  // Premature release within 4s sets release_delay_ms_ = 10s.
  EXPECT_TRUE(ctrl.report_fec_summary(seq++, 100, 10, 13000));
  EXPECT_EQ(ctrl.percentage(40, 0, 13100), armed_10pct);

  // 10s loss window expires at t=23100 (arms clean_since_ms_ and still holds during extra 10s delay).
  for (std::int64_t t = 14000; t <= 23000; t += 1000) {
    EXPECT_TRUE(ctrl.report_fec_summary(seq++, 100, 0, t));
  }
  EXPECT_EQ(ctrl.percentage(40, 0, 23100), armed_10pct);

  // Another 10s of clean reports -> protection releases at t=33200 with release_delay_ms_ still 10s.
  for (std::int64_t t = 24000; t <= 33000; t += 1000) {
    EXPECT_TRUE(ctrl.report_fec_summary(seq++, 100, 0, t));
  }
  EXPECT_EQ(ctrl.percentage(40, 0, 33200), 0U);

  // A sequence jump clears released_ms_ and starts a 10s clean recovery window.
  seq += 5;
  EXPECT_TRUE(ctrl.report_fec_summary(seq++, 100, 0, 34000));
  for (std::int64_t t = 35000; t <= 44000; t += 1000) {
    EXPECT_TRUE(ctrl.report_fec_summary(seq++, 100, 0, t));
  }
  // Once clean recovery completes, old 10% epoch_loss_ must NOT resurrect.
  EXPECT_EQ(ctrl.percentage(40, 0, 44100), 0U);

  // Mild 0.5% loss after recovery must compute FEC from 0.5%, not resurrect old 10%.
  EXPECT_TRUE(ctrl.report_fec_summary(seq++, 200, 1, 45000));
  const unsigned mild = ctrl.percentage(40, 0, 45100);
  EXPECT_GT(mild, 0U);
  EXPECT_LT(mild, armed_10pct);
}

TEST(VideoFecController, ToleratesMinorCrossThreadClockRace) {
  video_fec::controller_t ctrl;
  ctrl.configure(video_fec::mode_e::automatic, 0, 20, false, true, false, 0);

  // Control thread stamps 2000ms just before video thread enters with 1999ms.
  EXPECT_TRUE(ctrl.report_fec_summary(1, 100, 0, 2000));
  EXPECT_EQ(ctrl.percentage(40, 0, 1999), 0U);
}

TEST(VideoPacing, RateSelectionFrameBudgetAndWaitingBypass) {
  using namespace std::chrono_literals;

  // Sustained rate applies 125% headroom above max(measured, configured) so pacing never lags the stream.
  EXPECT_EQ(streaming::video_pacing_rate_bps(0, 50000), 62'500'000ULL);
  EXPECT_EQ(streaming::video_pacing_rate_bps(20000, 50000), 62'500'000ULL);
  EXPECT_EQ(streaming::video_pacing_rate_bps(80000, 50000), 100'000'000ULL);
  EXPECT_EQ(streaming::video_pacing_rate_bps(0, 0), 0ULL);

  // Large frame raises pacing rate so the frame finishes within 25% of the 60fps interval (~4.17ms).
  const auto interval_60 = streaming::video_frame_interval(60.0);
  const auto raised = streaming::video_pacing_frame_rate_bps(62'500'000ULL, 200'000, interval_60);
  EXPECT_GT(raised, 380'000'000ULL);

  const auto t0 = streaming::video_pacer_t::clock::time_point {10s};
  streaming::video_pacer_t pacer {t0};

  // Frame waiting behind disables pacing so we catch up immediately.
  const auto skipped = pacer.begin_frame(t0, /*frame_waiting=*/true, /*large_enough=*/true, 62'500'000ULL, 100'000, interval_60);
  EXPECT_FALSE(skipped.paced);

  // Normal large frame is paced and due times increase monotonically.
  const auto paced = pacer.begin_frame(t0, /*frame_waiting=*/false, /*large_enough=*/true, 62'500'000ULL, 100'000, interval_60);
  EXPECT_TRUE(paced.paced);
  const auto d0 = pacer.due(paced, 0, 1400);
  const auto d10 = pacer.due(paced, 10, 1400);
  EXPECT_GT(d10, d0);

  // end_frame caps next_frame_start at start + interval.
  pacer.end_frame(paced, 10000, 1400, t0);
  EXPECT_LE(pacer.next_frame_start(), paced.start + interval_60);

  // Saturating video_packet_slot (INT64_MAX) must not overflow when added to frame.start.
  streaming::video_pacer_t::frame_t extreme_frame;
  extreme_frame.paced = true;
  extreme_frame.start = t0;
  extreme_frame.rate_bps = 1;
  extreme_frame.interval = interval_60;
  pacer.end_frame(extreme_frame, std::numeric_limits<std::size_t>::max(), 1400, t0);
  EXPECT_EQ(pacer.next_frame_start(), extreme_frame.start + interval_60);

  // Huge wire_bytes with tiny interval clamps cleanly to UINT64_MAX without float-to-uint64 UB.
  EXPECT_EQ(
    streaming::video_pacing_frame_rate_bps(1000, std::numeric_limits<std::size_t>::max(), std::chrono::nanoseconds {1}),
    std::numeric_limits<std::uint64_t>::max()
  );
}

TEST(VideoPacing, AdaptiveThresholdAndFineGrainedBatchSize) {
  const auto interval_144 = streaming::video_frame_interval(144.0);
  const auto interval_120 = streaming::video_frame_interval(120.0);
  const auto interval_90 = streaming::video_frame_interval(90.0);

  // Zero configured threshold disables pacing unconditionally (even on clean or lossy paths).
  EXPECT_EQ(streaming::video_pacing_effective_threshold_bytes(0, 6'250'000ULL, interval_144, false), 0U);
  EXPECT_EQ(streaming::video_pacing_effective_threshold_bytes(0, 6'250'000ULL, interval_144, true), 0U);

  // Loss-prone / active-FEC path: 5M@144fps adapts down to 24KB floor so 30KB scene-cut spikes get paced.
  const auto low_5m_lossy = streaming::video_pacing_effective_threshold_bytes(
    64 * 1024,
    streaming::video_pacing_rate_bps(0, 5000),
    interval_144,
    /*loss_free_path=*/false
  );
  EXPECT_EQ(low_5m_lossy, 24 * 1024U);
  EXPECT_FALSE(streaming::should_pace_video_frame(false, 8000, low_5m_lossy));
  EXPECT_TRUE(streaming::should_pace_video_frame(false, 30000, low_5m_lossy));

  // Loss-prone 120M@90fps keeps configured 64KB cap.
  const auto high_120m_lossy = streaming::video_pacing_effective_threshold_bytes(
    64 * 1024,
    streaming::video_pacing_rate_bps(0, 120000),
    interval_90,
    /*loss_free_path=*/false
  );
  EXPECT_EQ(high_120m_lossy, 64 * 1024U);

  // Confirmed zero-loss LAN path: avoids pacing steady frames so high-refresh streams stay low-jitter,
  // while still pacing truly huge bursts (>= 128KB..384KB).
  const auto lan_80m_144 = streaming::video_pacing_effective_threshold_bytes(
    64 * 1024,
    streaming::video_pacing_rate_bps(0, 80000),
    interval_144,
    /*loss_free_path=*/true
  );
  EXPECT_GE(lan_80m_144, 128 * 1024U);
  EXPECT_FALSE(streaming::should_pace_video_frame(false, 75000, lan_80m_144));
  EXPECT_TRUE(streaming::should_pace_video_frame(true, 300000, lan_80m_144));

  const auto lan_120m_90 = streaming::video_pacing_effective_threshold_bytes(
    64 * 1024,
    streaming::video_pacing_rate_bps(0, 120000),
    interval_90,
    /*loss_free_path=*/true
  );
  EXPECT_EQ(lan_120m_90, 384 * 1024U);
  EXPECT_FALSE(streaming::should_pace_video_frame(false, 180000, lan_120m_90));
  EXPECT_TRUE(streaming::should_pace_video_frame(true, 450000, lan_120m_90));

  const auto lan_8m_120 = streaming::video_pacing_effective_threshold_bytes(
    64 * 1024,
    streaming::video_pacing_rate_bps(0, 8000),
    interval_120,
    /*loss_free_path=*/true
  );
  EXPECT_EQ(lan_8m_120, 128 * 1024U);
  EXPECT_FALSE(streaming::should_pace_video_frame(false, 40000, lan_8m_120));

  // Pacing batch size splits 64KB (~46 pkts @ 1408B) into ~32KB (23 pkts) sub-batches.
  EXPECT_EQ(streaming::video_pacing_batch_packets(1408, 46), 23U);
  EXPECT_EQ(streaming::video_pacing_batch_packets(1408, 8), 8U);
  EXPECT_EQ(streaming::video_pacing_batch_packets(65536, 46), 1U);
  EXPECT_EQ(streaming::video_pacing_batch_packets(1408, 0), 0U);
}
