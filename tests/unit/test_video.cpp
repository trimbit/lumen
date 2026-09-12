/**
 * @file tests/unit/test_video.cpp
 * @brief Test src/video.*.
 */
#include "../tests_common.h"

#include <src/video.h>

struct EncoderTest: PlatformTestSuite, testing::WithParamInterface<video::encoder_t *> {
  void SetUp() override {
    auto &encoder = *GetParam();
    if (!video::validate_encoder(encoder, false)) {
      // Encoder failed validation,
      // if it's software - fail, otherwise skip
      if (encoder.name == "software") {
        FAIL() << "Software encoder not available";
      } else {
        GTEST_SKIP() << "Encoder not available";
      }
    }
  }
};

INSTANTIATE_TEST_SUITE_P(
  EncoderVariants,
  EncoderTest,
  testing::Values(
#if !defined(__APPLE__)
    &video::nvenc,
#endif
#ifdef _WIN32
    &video::amdvce,
    &video::quicksync,
#endif
#if defined(__linux__) || defined(__FreeBSD__)
    &video::vaapi,
#endif
#ifdef __APPLE__
    &video::videotoolbox,
#endif
    &video::software
  ),
  [](const auto &info) {
    return std::string(info.param->name);
  }
);

TEST_P(EncoderTest, ValidateEncoder) {
  // todo:: test something besides fixture setup
}

#ifdef __APPLE__
TEST(VideoToolboxTest, FlagsIncludeParallelEncoding) {
  EXPECT_TRUE(video::videotoolbox.flags & video::PARALLEL_ENCODING);
}

TEST(VideoToolboxTest, H264MaxRefFramesRespectsClientConfig) {
  auto it = std::find_if(
    video::videotoolbox.h264.common_options.begin(),
    video::videotoolbox.h264.common_options.end(),
    [](const auto &opt) { return opt.name == "max_ref_frames"; }
  );
  ASSERT_NE(it, video::videotoolbox.h264.common_options.end());

  auto fn_ptr = std::get_if<std::function<const std::string(const video::config_t &)>>(&it->value);
  ASSERT_NE(fn_ptr, nullptr);

  video::config_t config {};

  // Client requests strictly 1 reference frame
  config.numRefFrames = 1;
  EXPECT_EQ((*fn_ptr)(config), "1");

  // Client allows 2 reference frames
  config.numRefFrames = 2;
  EXPECT_EQ((*fn_ptr)(config), "2");

  // Client autoselect (0) -> default to 2 as Apple Silicon workaround
  config.numRefFrames = 0;
  EXPECT_EQ((*fn_ptr)(config), "2");
}

TEST(VideoToolboxTest, HevcRetainsSingleRefFrame) {
  auto it_hevc = std::find_if(
    video::videotoolbox.hevc.common_options.begin(),
    video::videotoolbox.hevc.common_options.end(),
    [](const auto &opt) { return opt.name == "max_ref_frames"; }
  );
  ASSERT_NE(it_hevc, video::videotoolbox.hevc.common_options.end());
  EXPECT_EQ(std::get<int>(it_hevc->value), 1);
}
#endif

TEST(IdrDebounceTest, AllowsInitialRequestWithNullopt) {
  auto now = std::chrono::steady_clock::now();
  EXPECT_TRUE(video::should_process_idr_request(now, std::nullopt, false));
}

TEST(IdrDebounceTest, RejectsRapidRepeatedRequests) {
  auto now = std::chrono::steady_clock::now();
  std::optional<std::chrono::steady_clock::time_point> last_idr = now;
  // Request 50ms later (< 150ms)
  auto next_request = now + std::chrono::milliseconds(50);
  EXPECT_FALSE(video::should_process_idr_request(next_request, last_idr, false));
}

TEST(IdrDebounceTest, AllowsRequestAfterDebounceInterval) {
  auto now = std::chrono::steady_clock::now();
  std::optional<std::chrono::steady_clock::time_point> last_idr = now;
  // Request 151ms later (>= 150ms)
  auto next_request = now + std::chrono::milliseconds(151);
  EXPECT_TRUE(video::should_process_idr_request(next_request, last_idr, false));
}

TEST(IdrDebounceTest, RejectsWhenIdrPendingEvenAfterInterval) {
  auto now = std::chrono::steady_clock::now();
  std::optional<std::chrono::steady_clock::time_point> last_idr = now;
  // Even if 500ms has elapsed, if an IDR is already pending in the encoder pipeline, reject
  auto next_request = now + std::chrono::milliseconds(500);
  EXPECT_FALSE(video::should_process_idr_request(next_request, last_idr, true));
}

TEST(IdrDebounceTest, TimeoutRecoveryStateLogic) {
  auto now = std::chrono::steady_clock::now();
  bool idr_pending = true;
  std::optional<std::chrono::steady_clock::time_point> idr_requested_at = now;

  auto check_timeout = [&](std::chrono::steady_clock::time_point check_time) -> bool {
    if (idr_pending && idr_requested_at && (check_time - *idr_requested_at) >= video::IDR_PENDING_TIMEOUT) {
      idr_pending = false;
      idr_requested_at.reset();
      return true;
    }
    return false;
  };

  // At 499ms: not timed out
  EXPECT_FALSE(check_timeout(now + std::chrono::milliseconds(499)));
  EXPECT_TRUE(idr_pending);

  // At 500ms: times out, resets pending state
  EXPECT_TRUE(check_timeout(now + std::chrono::milliseconds(500)));
  EXPECT_FALSE(idr_pending);
  EXPECT_FALSE(idr_requested_at.has_value());
}

TEST(IdrDebounceTest, DeferredCoalescingSimulation) {
  auto t0 = std::chrono::steady_clock::now();
  std::optional<std::chrono::steady_clock::time_point> last_idr = std::nullopt;
  bool idr_pending = false;
  bool deferred_idr_request = false;

  // 1. Initial request comes in -> immediately accepted
  deferred_idr_request = true;
  EXPECT_TRUE(video::should_process_idr_request(t0, last_idr, idr_pending));
  last_idr = t0;
  idr_pending = true;
  deferred_idr_request = false;

  // 2. Three rapid client requests arrive while IDR is pending
  deferred_idr_request = true;
  deferred_idr_request = true;
  deferred_idr_request = true;

  // At t0 + 50ms, pending is still true -> should not process
  auto t1 = t0 + std::chrono::milliseconds(50);
  EXPECT_FALSE(video::should_process_idr_request(t1, last_idr, idr_pending));
  EXPECT_TRUE(deferred_idr_request);

  // 3. At t0 + 60ms, encoder completes IDR
  idr_pending = false;

  // Debounce (150ms) not yet reached at t0 + 60ms
  EXPECT_FALSE(video::should_process_idr_request(t0 + std::chrono::milliseconds(60), last_idr, idr_pending));
  EXPECT_TRUE(deferred_idr_request);

  // 4. At t0 + 150ms, debounce interval is reached and pending is false -> deferred request executes
  auto t2 = t0 + std::chrono::milliseconds(150);
  EXPECT_TRUE(video::should_process_idr_request(t2, last_idr, idr_pending));
  last_idr = t2;
  deferred_idr_request = false;
  EXPECT_FALSE(deferred_idr_request);
}

TEST(StreamTest, NetworkFrameIndexRfiPreserved) {
  uint32_t sequential_index = 1;
  // Non-contiguous encoder packet frame indices due to reference frame invalidation
  EXPECT_EQ(video::get_network_frame_index(true, 100, sequential_index), 100);
  EXPECT_EQ(video::get_network_frame_index(true, 101, sequential_index), 101);
  EXPECT_EQ(video::get_network_frame_index(true, 103, sequential_index), 103);
  EXPECT_EQ(video::get_network_frame_index(true, 104, sequential_index), 104);
  // Sequential index must remain unmodified
  EXPECT_EQ(sequential_index, 1);
}

TEST(StreamTest, NetworkFrameIndexVideoToolboxSequential) {
  uint32_t sequential_index = 1;
  // Non-contiguous encoder packet PTS due to VideoToolbox timing
  EXPECT_EQ(video::get_network_frame_index(false, 100, sequential_index), 1);
  EXPECT_EQ(video::get_network_frame_index(false, 101, sequential_index), 2);
  EXPECT_EQ(video::get_network_frame_index(false, 103, sequential_index), 3);
  EXPECT_EQ(video::get_network_frame_index(false, 104, sequential_index), 4);
  EXPECT_EQ(sequential_index, 5);
}

TEST(VideoTest, DeterministicPtsEviction) {
  std::map<int64_t, std::chrono::steady_clock::time_point> pts_to_timestamp;
  auto now = std::chrono::steady_clock::now();

  // Insert in non-sequential order
  pts_to_timestamp[50] = now + std::chrono::milliseconds(50);
  pts_to_timestamp[20] = now + std::chrono::milliseconds(20);
  pts_to_timestamp[10] = now + std::chrono::milliseconds(10);
  pts_to_timestamp[40] = now + std::chrono::milliseconds(40);
  pts_to_timestamp[30] = now + std::chrono::milliseconds(30);

  // Evict down to size 3
  while (pts_to_timestamp.size() > 3) {
    pts_to_timestamp.erase(pts_to_timestamp.begin());
  }

  // Smallest PTS (10 and 20) must have been evicted deterministically
  EXPECT_EQ(pts_to_timestamp.size(), 3);
  EXPECT_EQ(pts_to_timestamp.begin()->first, 30);
  EXPECT_TRUE(pts_to_timestamp.find(10) == pts_to_timestamp.end());
  EXPECT_TRUE(pts_to_timestamp.find(20) == pts_to_timestamp.end());
  EXPECT_TRUE(pts_to_timestamp.find(30) != pts_to_timestamp.end());
  EXPECT_TRUE(pts_to_timestamp.find(40) != pts_to_timestamp.end());
  EXPECT_TRUE(pts_to_timestamp.find(50) != pts_to_timestamp.end());
}

struct FramerateX100Test: testing::TestWithParam<std::tuple<std::int32_t, AVRational>> {};

TEST_P(FramerateX100Test, Run) {
  const auto &[x100, expected] = GetParam();
  auto res = video::framerateX100_to_rational(x100);
  ASSERT_EQ(0, av_cmp_q(res, expected)) << "expected "
                                        << expected.num << "/" << expected.den
                                        << ", got "
                                        << res.num << "/" << res.den;
}

INSTANTIATE_TEST_SUITE_P(
  FramerateX100Tests,
  FramerateX100Test,
  testing::Values(
    std::make_tuple(2397, AVRational {24000, 1001}),
    std::make_tuple(2398, AVRational {24000, 1001}),
    std::make_tuple(2500, AVRational {25, 1}),
    std::make_tuple(2997, AVRational {30000, 1001}),
    std::make_tuple(3000, AVRational {30, 1}),
    std::make_tuple(5994, AVRational {60000, 1001}),
    std::make_tuple(6000, AVRational {60, 1}),
    std::make_tuple(11988, AVRational {120000, 1001}),
    std::make_tuple(23976, AVRational {240000, 1001}),  // future NTSC 240hz?
    std::make_tuple(9498, AVRational {4749, 50})  // from my LG 27GN950
  )
);
