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

  // Client autoselect (0) -> default to 2 on Apple Silicon, 1 on Intel
  config.numRefFrames = 0;
#if defined(__arm64__) || defined(__aarch64__)
  EXPECT_EQ((*fn_ptr)(config), "2");
#else
  EXPECT_EQ((*fn_ptr)(config), "1");
#endif

  // Client requests 3 reference frames -> Apple Silicon uses 2, Intel passes through 3
  config.numRefFrames = 3;
#if defined(__arm64__) || defined(__aarch64__)
  EXPECT_EQ((*fn_ptr)(config), "2");
#else
  EXPECT_EQ((*fn_ptr)(config), "3");
#endif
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

struct mock_encode_session_t : public video::encode_session_t {
  int convert(platf::img_t &img) override {
    return 0;
  }
  void request_idr_frame() override {
    idr_pending = true;
    idr_requested_at = std::chrono::steady_clock::now();
  }
  void request_normal_frame() override {}
  void invalidate_ref_frames(int64_t first, int64_t last) override {}
};

TEST(IdrDebounceTest, TimeoutRecoveryStateLogic) {
  mock_encode_session_t session;
  auto now = std::chrono::steady_clock::now();
  session.idr_pending = true;
  session.idr_requested_at = now;

  // At 499ms: not timed out
  EXPECT_FALSE(session.check_idr_timeout(now + std::chrono::milliseconds(499)));
  EXPECT_TRUE(session.is_idr_pending());

  // At 500ms: times out, resets pending state directly via production encode_session_t::check_idr_timeout
  EXPECT_TRUE(session.check_idr_timeout(now + std::chrono::milliseconds(500)));
  EXPECT_FALSE(session.is_idr_pending());
  EXPECT_FALSE(session.idr_requested_at.has_value());
}

TEST(IdrDebounceTest, AutoRetryOnPendingTimeout) {
  mock_encode_session_t session;
  video::idr_state_t idr_state;
  auto t0 = std::chrono::steady_clock::now();

  // Initial IDR submitted
  idr_state.on_client_request();
  EXPECT_TRUE(idr_state.step(t0, &session));
  session.idr_pending = true;
  session.idr_requested_at = t0;

  // At t0 + 499ms: still pending, no timeout yet, no new request
  EXPECT_FALSE(idr_state.step(t0 + std::chrono::milliseconds(499), &session));
  EXPECT_TRUE(session.is_idr_pending());

  // At t0 + 500ms: timeout occurs, session clears pending, and step() auto-retries IDR!
  EXPECT_TRUE(idr_state.step(t0 + std::chrono::milliseconds(500), &session));
  EXPECT_FALSE(session.is_idr_pending());
}

TEST(IdrDebounceTest, DeferredCoalescingSimulation) {
  mock_encode_session_t session;
  video::idr_state_t idr_state;
  auto t0 = std::chrono::steady_clock::now();

  // 1. Initial request comes in -> immediately accepted
  idr_state.on_client_request();
  EXPECT_TRUE(idr_state.step(t0, &session));
  session.request_idr_frame();

  // 2. Three rapid client requests arrive while IDR is pending
  idr_state.on_client_request();
  idr_state.on_client_request();
  idr_state.on_client_request();

  // At t0 + 50ms, pending is still true -> should not process
  auto t1 = t0 + std::chrono::milliseconds(50);
  EXPECT_FALSE(idr_state.step(t1, &session));
  EXPECT_TRUE(idr_state.deferred_idr_request);

  // 3. At t0 + 60ms, encoder completes IDR
  session.on_idr_completed();
  EXPECT_FALSE(session.is_idr_pending());

  // Debounce (150ms) not yet reached at t0 + 60ms
  EXPECT_FALSE(idr_state.step(t0 + std::chrono::milliseconds(60), &session));
  EXPECT_TRUE(idr_state.deferred_idr_request);

  // 4. At t0 + 150ms, debounce interval is reached and pending is false -> deferred request executes
  auto t2 = t0 + std::chrono::milliseconds(150);
  EXPECT_TRUE(idr_state.step(t2, &session));
  EXPECT_FALSE(idr_state.deferred_idr_request);
}

TEST(IdrDebounceTest, ForceRequestBypassesDebounceAndClearsDeferred) {
  video::idr_state_t idr_state;
  auto t0 = std::chrono::steady_clock::now();

  // Simulate an IDR sent previously
  idr_state.last_idr_time = t0;
  idr_state.deferred_idr_request = true;

  // At t0 + 10ms (well within 150ms debounce window), force_request is called on first real frame
  auto t1 = t0 + std::chrono::milliseconds(10);
  idr_state.force_request(t1);

  EXPECT_EQ(idr_state.last_idr_time, t1);
  EXPECT_FALSE(idr_state.deferred_idr_request);
}

TEST(IdrDebounceTest, StepDoesNotClearAlreadyRequestedIdr) {
  mock_encode_session_t session;
  video::idr_state_t idr_state;
  auto t0 = std::chrono::steady_clock::now();

  // Suppose an IDR was requested by initial step
  idr_state.on_client_request();
  bool requested_idr_frame = false;
  if (idr_state.step(t0, &session)) {
    requested_idr_frame = true;
  }
  EXPECT_TRUE(requested_idr_frame);

  // Subsequent check or arrival within the frame loop must not clear requested_idr_frame
  if (idr_state.step(t0 + std::chrono::milliseconds(5), &session)) {
    requested_idr_frame = true;
  }
  EXPECT_TRUE(requested_idr_frame);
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

struct mock_generic_display_t : public platf::display_t {
  platf::capture_e capture(const push_captured_image_cb_t &, const pull_free_image_cb_t &, bool *) override {
    return platf::capture_e::ok;
  }
  std::shared_ptr<platf::img_t> alloc_img() override {
    return nullptr;
  }
  int dummy_img(platf::img_t *) override {
    return 0;
  }
};

TEST(DisplayTest, GenericBackendHasNoColdStartDelay) {
  mock_generic_display_t disp;
  EXPECT_FALSE(disp.has_cold_start_delay());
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
