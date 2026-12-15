/**
 * @file tests/unit/platform/macos/test_capture_guard.cpp
 * @brief Regression checks for the macOS capture callback guard.
 */
#ifdef __APPLE__
  #include "../../../tests_common.h"
  #include "src/platform/macos/av_img_t.h"
  #include "src/platform/macos/capture_guard.h"
  #include "src/platform/macos/sc_capture_pacing.h"

  #include <atomic>
  #include <chrono>
  #include <cmath>
  #include <future>
  #include <memory>
  #include <thread>
  #include <utility>
  #include <vector>

namespace {
  /**
   * @brief Records callback entry so overlapping callbacks can be detected.
   */
  class callback_recorder_t {
  public:
    /**
     * @brief Called by every guarded callback while it holds the guard's serialization lock.
     */
    void enter() {
      if (in_callback.fetch_add(1) > 0) {
        overlaps.fetch_add(1);
      }
      calls.fetch_add(1);
      std::this_thread::sleep_for(std::chrono::milliseconds {10});
      in_callback.fetch_sub(1);
    }

    std::atomic<int> calls {0};  ///< Total callback invocations.
    std::atomic<int> overlaps {0};  ///< Invocations that observed another callback running.
    std::atomic<int> in_callback {0};  ///< Callbacks currently executing.
  };
}  // namespace

/**
 * @brief A detached guard never calls the capture thread's callbacks again.
 */
TEST(MacosCaptureGuard, DetachedGuardStopsInvokingCallbacks) {
  callback_recorder_t recorder;

  platf::capture_cb_guard_t::push_cb_t push = [&](std::shared_ptr<platf::img_t> &&img, bool) {
    recorder.enter();
    return true;
  };
  platf::capture_cb_guard_t::pull_cb_t pull = [&](std::shared_ptr<platf::img_t> &img_out) {
    recorder.enter();
    img_out = std::make_shared<platf::img_t>();
    return true;
  };

  platf::capture_cb_guard_t guard {push, pull};

  std::shared_ptr<platf::img_t> img;
  ASSERT_TRUE(guard.pull(img));
  ASSERT_NE(img, nullptr);
  ASSERT_TRUE(guard.push(std::move(img), true));
  ASSERT_EQ(recorder.calls.load(), 2);

  guard.detach();

  std::shared_ptr<platf::img_t> detached_img;
  EXPECT_FALSE(guard.pull(detached_img));
  EXPECT_EQ(detached_img, nullptr);
  EXPECT_FALSE(guard.push(std::make_shared<platf::img_t>(), true));

  // The bound callbacks must not have been touched after detach()
  EXPECT_EQ(recorder.calls.load(), 2);
  EXPECT_EQ(guard.in_flight_count(), 0);
}

/**
 * @brief Callbacks from the capture thread and the capture backend never overlap.
 */
TEST(MacosCaptureGuard, SerializesCallbacksAcrossThreads) {
  callback_recorder_t recorder;

  platf::capture_cb_guard_t::push_cb_t push = [&](std::shared_ptr<platf::img_t> &&img, bool) {
    recorder.enter();
    return true;
  };
  platf::capture_cb_guard_t::pull_cb_t pull = [&](std::shared_ptr<platf::img_t> &img_out) {
    recorder.enter();
    img_out = std::make_shared<platf::img_t>();
    return true;
  };

  platf::capture_cb_guard_t guard {push, pull};

  std::atomic<int> completed {0};
  auto worker = [&guard, &completed]() {
    for (auto i = 0; i < 4; ++i) {
      std::shared_ptr<platf::img_t> img;
      if (!guard.pull(img)) {
        return;
      }
      guard.push(std::move(img), true);
      completed.fetch_add(1);
    }
  };

  std::thread backend_thread(worker);
  worker();
  backend_thread.join();
  guard.detach();

  EXPECT_EQ(completed.load(), 8);
  EXPECT_EQ(recorder.calls.load(), 16);
  EXPECT_EQ(recorder.overlaps.load(), 0);
  EXPECT_EQ(guard.in_flight_count(), 0);
}

/**
 * @brief Detach() waits for a callback that is still running on the backend thread.
 */
TEST(MacosCaptureGuard, DetachWaitsForInFlightCallback) {
  std::atomic<int> pull_calls {0};
  std::atomic<bool> release_pull {false};
  std::atomic<bool> backend_finished {false};

  platf::capture_cb_guard_t::push_cb_t push = [&](std::shared_ptr<platf::img_t> &&img, bool) {
    return true;
  };
  platf::capture_cb_guard_t::pull_cb_t pull = [&](std::shared_ptr<platf::img_t> &img_out) {
    pull_calls.fetch_add(1);
    while (!release_pull.load()) {
      std::this_thread::sleep_for(std::chrono::milliseconds {1});
    }
    img_out = std::make_shared<platf::img_t>();
    return true;
  };

  platf::capture_cb_guard_t guard {push, pull};

  std::thread backend([&guard, &backend_finished]() {
    std::shared_ptr<platf::img_t> img;
    guard.pull(img);
    backend_finished.store(true);
  });

  while (pull_calls.load() == 0) {
    std::this_thread::sleep_for(std::chrono::milliseconds {1});
  }

  // detach() must not return while the backend callback is still inside pull()
  auto detached = std::async(std::launch::async, [&guard]() {
    guard.detach();
    return true;
  });

  std::this_thread::sleep_for(std::chrono::milliseconds {5});
  EXPECT_EQ(guard.in_flight_count(), 1);
  EXPECT_FALSE(backend_finished.load());

  release_pull.store(true);
  EXPECT_TRUE(detached.get());
  backend.join();

  EXPECT_TRUE(backend_finished.load());
  EXPECT_EQ(guard.in_flight_count(), 0);
}

TEST(MacosSckPacing, NativeAndUnknownRefreshRatesUseZeroMinInterval) {
  for (auto [target_fps, display_hz] : std::vector<std::pair<int, double>> {
         {120, 120.0},
         {120, 119.88},
         {144, 144.0},
         {60, 59.94},
         {240, 144.0},
         {120, 0.0},
       }) {
    const auto plan = macos_sck_resolve_pacing(target_fps, display_hz);
    EXPECT_EQ(plan.mode, MACOS_SCK_PACING_NATIVE_ZERO) << "target=" << target_fps << " hz=" << display_hz;
    EXPECT_EQ(plan.target_interval_ns, 0);
  }
}

TEST(MacosSckPacing, IntegerDivisorsUseIdleSafeSoftwarePacer) {
  // 60 fps on 120 Hz and 30 fps on 60 Hz use kCMTimeZero + software pacing after filtering
  // SCFrameStatusIdle so 60 fps workloads never phase-lock out of sync with SCK's hardware timer.
  for (auto [target_fps, display_hz] : std::vector<std::pair<int, double>> {
         {60, 120.0},
         {30, 60.0},
       }) {
    const auto plan = macos_sck_resolve_pacing(target_fps, display_hz);
    ASSERT_EQ(plan.mode, MACOS_SCK_PACING_FRACTIONAL) << "target=" << target_fps << " hz=" << display_hz;
    EXPECT_GT(plan.target_interval_ns, 0);
    EXPECT_GT(plan.tolerance_ns, 0);

    // 1. Full display-rate source (e.g. 120 fps app on 120 Hz) is cleanly decimated to target_fps.
    macos_sck_fractional_pacer_t pacer;
    macos_sck_fractional_pacer_reset(&pacer, plan.target_interval_ns, plan.tolerance_ns);
    const int total_vblanks = static_cast<int>(display_hz * 10.0);
    int accepted = 0;
    for (int i = 0; i < total_vblanks; ++i) {
      const int64_t now_ns = static_cast<int64_t>(std::llround((static_cast<double>(i) * 1e9) / display_hz));
      if (macos_sck_fractional_pacer_should_accept(&pacer, now_ns)) {
        ++accepted;
      }
    }
    EXPECT_NEAR(static_cast<double>(accepted) / 10.0, static_cast<double>(target_fps), 0.5);
  }

  // 2. A 60 fps app on a 120 Hz display that slips between even and odd vblanks (with idle vblanks
  // already skipped upstream) must accept 100% of completed frames with zero phase-lock drops.
  const auto plan_60_120 = macos_sck_resolve_pacing(60, 120.0);
  macos_sck_fractional_pacer_t pacer;
  macos_sck_fractional_pacer_reset(&pacer, plan_60_120.target_interval_ns, plan_60_120.tolerance_ns);
  const int64_t vblank_ns = static_cast<int64_t>(std::llround(1e9 / 120.0));
  int64_t vblank_idx = 0;
  int accepted_60 = 0;
  constexpr int kFrames = 120;
  for (int f = 0; f < kFrames; ++f) {
    if (f == 20 || f == 60) {
      // Simulate a 1-vblank late present shifting the app from even->odd or odd->even vblanks.
      vblank_idx += 3;
    } else if (f > 0) {
      vblank_idx += 2;
    }
    if (macos_sck_fractional_pacer_should_accept(&pacer, vblank_idx * vblank_ns)) {
      ++accepted_60;
    }
  }
  EXPECT_EQ(accepted_60, kFrames);
}

TEST(MacosSckPacing, FractionalPacerHitsExactTargetRateAndReanchorsAfterIdle) {
  // Simulate 90 fps on 120 Hz, 100 fps on 144 Hz, and 60 fps on 144 Hz across 10 seconds of vblanks.
  for (auto [target_fps, display_hz] : std::vector<std::pair<int, double>> {
         {90, 120.0},
         {100, 144.0},
         {60, 144.0},
       }) {
    const auto plan = macos_sck_resolve_pacing(target_fps, display_hz);
    ASSERT_EQ(plan.mode, MACOS_SCK_PACING_FRACTIONAL) << "target=" << target_fps << " hz=" << display_hz;

    macos_sck_fractional_pacer_t pacer;
    macos_sck_fractional_pacer_reset(&pacer, plan.target_interval_ns, plan.tolerance_ns);

    const int total_vblanks = static_cast<int>(display_hz * 10.0);
    int accepted = 0;
    for (int i = 0; i < total_vblanks; ++i) {
      const int64_t now_ns = static_cast<int64_t>(std::llround((static_cast<double>(i) * 1e9) / display_hz));
      if (macos_sck_fractional_pacer_should_accept(&pacer, now_ns)) {
        ++accepted;
      }
    }
    const double measured_fps = static_cast<double>(accepted) / 10.0;
    EXPECT_NEAR(measured_fps, static_cast<double>(target_fps), 0.5)
      << "target=" << target_fps << " hz=" << display_hz;

    // After a 500ms idle gap, the first frame should be accepted and the immediate next vblank
    // should respect pacing rather than bursting catch-up frames.
    const int64_t after_idle_ns =
      static_cast<int64_t>(std::llround((static_cast<double>(total_vblanks) * 1e9) / display_hz)) + 500'000'000LL;
    EXPECT_TRUE(macos_sck_fractional_pacer_should_accept(&pacer, after_idle_ns));
    const int64_t vblank_ns = static_cast<int64_t>(std::llround(1e9 / display_hz));
    if (target_fps == 60 && display_hz == 144.0) {
      EXPECT_FALSE(macos_sck_fractional_pacer_should_accept(&pacer, after_idle_ns + vblank_ns));
    }
  }
}

TEST(MacosSckPacing, HardwarePtsAgeRemovesCallbackSchedulingJitter) {
  // Normal host-clock PTS: callback ran 6.18ms after hardware presentation.
  EXPECT_EQ(macos_sck_pts_age_ns(100.00618, 100.00000, true), 6'180'000LL);

  // Two frames 8.333ms apart in hardware PTS with asymmetric callback delays (6.18ms vs 0.0ms)
  // yield exact 8.333ms spacing when subtracting age_ns from steady_clock::now().
  const int64_t age0 = macos_sck_pts_age_ns(100.00618, 100.00000, true);
  const int64_t age1 = macos_sck_pts_age_ns(100.00833, 100.00833, true);
  const int64_t ts0 = 100'006'180'000LL - age0;
  const int64_t ts1 = 100'008'330'000LL - age1;
  EXPECT_EQ(ts1 - ts0, 8'330'000LL);

  // Small negative clock rounding (within -5ms) is preserved; invalid/zero-based PTS falls back to 0.
  EXPECT_EQ(macos_sck_pts_age_ns(100.0000, 100.0010, true), -1'000'000LL);
  EXPECT_EQ(macos_sck_pts_age_ns(100.0, 0.008, true), 0LL);
  EXPECT_EQ(macos_sck_pts_age_ns(100.0, 100.020, true), 0LL);
  EXPECT_EQ(macos_sck_pts_age_ns(100.0, 99.995, false), 0LL);
}

TEST(MacosSckPacing, AvImgReleaseBackingDropsRetainedSampleBufferImmediately) {
  CVPixelBufferRef pb = nullptr;
  ASSERT_EQ(
    CVPixelBufferCreate(kCFAllocatorDefault, 16, 16, kCVPixelFormatType_32BGRA, nullptr, &pb),
    kCVReturnSuccess
  );
  ASSERT_NE(pb, nullptr);

  CMVideoFormatDescriptionRef fmt = nullptr;
  ASSERT_EQ(CMVideoFormatDescriptionCreateForImageBuffer(kCFAllocatorDefault, pb, &fmt), noErr);
  ASSERT_NE(fmt, nullptr);

  CMSampleTimingInfo timing = {kCMTimeInvalid, kCMTimeInvalid, kCMTimeInvalid};
  CMSampleBufferRef sb = nullptr;
  ASSERT_EQ(
    CMSampleBufferCreateForImageBuffer(kCFAllocatorDefault, pb, true, nullptr, nullptr, fmt, &timing, &sb),
    noErr
  );
  ASSERT_NE(sb, nullptr);
  CFRelease(fmt);
  CFRelease(pb);

  const auto baseline_live = platf::av_sample_buf_live_count();
  platf::av_img_t img;
  img.sample_buffer = std::make_shared<platf::av_sample_buf_t>(sb);
  img.pixel_buffer = std::make_shared<platf::av_pixel_buf_t>(img.sample_buffer->buf);
  img.data = img.pixel_buffer->data();
  CFRelease(sb);

  EXPECT_EQ(platf::av_sample_buf_live_count(), baseline_live + 1);
  EXPECT_NE(img.data, nullptr);

  img.release_backing();
  EXPECT_EQ(img.sample_buffer, nullptr);
  EXPECT_EQ(img.pixel_buffer, nullptr);
  EXPECT_EQ(img.data, nullptr);
  EXPECT_EQ(platf::av_sample_buf_live_count(), baseline_live);
}

TEST(MacosAvImgBacking, PoolLeaseReleasesSampleBufferImmediatelyWhenLastConsumerDrops) {
  CVPixelBufferRef pb = nullptr;
  ASSERT_EQ(
    CVPixelBufferCreate(kCFAllocatorDefault, 16, 16, kCVPixelFormatType_32BGRA, nullptr, &pb),
    kCVReturnSuccess
  );
  ASSERT_NE(pb, nullptr);

  CMVideoFormatDescriptionRef fmt = nullptr;
  ASSERT_EQ(CMVideoFormatDescriptionCreateForImageBuffer(kCFAllocatorDefault, pb, &fmt), noErr);
  ASSERT_NE(fmt, nullptr);

  CMSampleTimingInfo timing = {kCMTimeInvalid, kCMTimeInvalid, kCMTimeInvalid};
  CMSampleBufferRef sb = nullptr;
  ASSERT_EQ(
    CMSampleBufferCreateForImageBuffer(kCFAllocatorDefault, pb, true, nullptr, nullptr, fmt, &timing, &sb),
    noErr
  );
  ASSERT_NE(sb, nullptr);
  CFRelease(fmt);
  CFRelease(pb);

  const auto baseline_live = platf::av_sample_buf_live_count();

  struct slot_t {
    std::shared_ptr<platf::av_img_t> img = std::make_shared<platf::av_img_t>();
    std::atomic<bool> leased {false};
  };
  auto slot = std::make_shared<slot_t>();
  slot->leased.store(true, std::memory_order_release);

  std::shared_ptr<platf::img_t> consumer_a(
    slot->img.get(),
    [slot](platf::img_t *raw) noexcept {
      if (raw) {
        raw->release_backing();
      }
      slot->leased.store(false, std::memory_order_release);
    }
  );
  auto consumer_b = consumer_a;

  slot->img->sample_buffer = std::make_shared<platf::av_sample_buf_t>(sb);
  slot->img->pixel_buffer = std::make_shared<platf::av_pixel_buf_t>(slot->img->sample_buffer->buf);
  slot->img->data = slot->img->pixel_buffer->data();
  CFRelease(sb);

  EXPECT_EQ(platf::av_sample_buf_live_count(), baseline_live + 1);
  EXPECT_TRUE(slot->leased.load(std::memory_order_acquire));

  // Dropping one consumer keeps backing alive for the remaining consumer.
  consumer_a.reset();
  EXPECT_EQ(platf::av_sample_buf_live_count(), baseline_live + 1);
  EXPECT_TRUE(slot->leased.load(std::memory_order_acquire));

  // Dropping the last consumer immediately releases CMSampleBuffer backing even while the pool slot stays allocated.
  consumer_b.reset();
  EXPECT_EQ(platf::av_sample_buf_live_count(), baseline_live);
  EXPECT_FALSE(slot->leased.load(std::memory_order_acquire));
  EXPECT_EQ(slot->img->sample_buffer, nullptr);
  EXPECT_EQ(slot->img->pixel_buffer, nullptr);
  EXPECT_EQ(slot->img->data, nullptr);
}
#endif
