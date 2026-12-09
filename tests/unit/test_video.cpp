/**
 * @file tests/unit/test_video.cpp
 * @brief Test src/video.*.
 */
#include "../tests_common.h"

#include <src/video.h>
#ifdef __APPLE__
  #include <CoreVideo/CoreVideo.h>
  #include <src/platform/macos/vt_encoder.h>
#endif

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
  EXPECT_NE(
    dynamic_cast<const video::encoder_platform_formats_vt *>(video::videotoolbox.platform_formats.get()),
    nullptr
  );
}

TEST(VideoToolboxTest, H264UsesTwoRefFramesPerPR5415) {
  EXPECT_EQ(video::vt::resolve_ref_buffer_count(0, 0), 2);
  EXPECT_EQ(video::vt::resolve_ref_buffer_count(0, 1), 2);
  EXPECT_EQ(video::vt::resolve_ref_buffer_count(0, 4), 4);
}

TEST(VideoToolboxTest, H264LowBitratePFrameGeneration) {
  video::config_t cfg {};
  cfg.width = 2560;
  cfg.height = 1440;
  cfg.framerate = 120;
  cfg.framerateX100 = 12000;
  cfg.bitrate = 3200;
  cfg.slicesPerFrame = 1;
  cfg.numRefFrames = 1;
  cfg.encoderCscMode = 0;  // BT.601 limited
  cfg.videoFormat = 0;  // H.264
  cfg.dynamicRange = 0;
  cfg.chromaSamplingType = 0;

  auto device = std::make_unique<platf::vt_encode_device_t>();
  device->colorspace = video::colorspace_from_client_config(cfg, false);

  auto session = video::make_vt_encode_session(nullptr, video::videotoolbox, cfg, cfg.width, cfg.height, std::move(device));
  ASSERT_NE(session, nullptr);

  auto *empty = CFDictionaryCreate(kCFAllocatorDefault, nullptr, nullptr, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
  const void *keys[] = {kCVPixelBufferIOSurfacePropertiesKey};
  const void *values[] = {empty};
  auto *attrs = CFDictionaryCreate(kCFAllocatorDefault, keys, values, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);

  CVPixelBufferRef pixel_buffer = nullptr;
  const CVReturn cv_ret = CVPixelBufferCreate(
    kCFAllocatorDefault,
    cfg.width,
    cfg.height,
    kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange,
    attrs,
    &pixel_buffer
  );
  CFRelease(attrs);
  CFRelease(empty);
  ASSERT_EQ(cv_ret, kCVReturnSuccess);
  ASSERT_NE(pixel_buffer, nullptr);

  auto packets = mail::man->queue<video::packet_t>(mail::video_packets);
  while (packets->peek()) {
    packets->pop();
  }

  for (int i = 0; i < 20; ++i) {
    CVPixelBufferLockBaseAddress(pixel_buffer, 0);
    if (void *y_base = CVPixelBufferGetBaseAddressOfPlane(pixel_buffer, 0)) {
      const size_t y_stride = CVPixelBufferGetBytesPerRowOfPlane(pixel_buffer, 0);
      std::memset(y_base, static_cast<uint8_t>(16 + (i * 7) % 200), y_stride * 10);
    }
    if (void *uv_base = CVPixelBufferGetBaseAddressOfPlane(pixel_buffer, 1)) {
      const size_t uv_bytes = CVPixelBufferGetBytesPerRowOfPlane(pixel_buffer, 1) * CVPixelBufferGetHeightOfPlane(pixel_buffer, 1);
      std::memset(uv_base, 0x80, uv_bytes);
    }
    CVPixelBufferUnlockBaseAddress(pixel_buffer, 0);

    if (i == 0) {
      session->request_idr_frame();
    } else {
      session->request_normal_frame();
    }
    ASSERT_EQ(session->encode_pixel_buffer(pixel_buffer, i + 1, packets), 0);
  }

  ASSERT_EQ(session->flush(), 0);
  CVPixelBufferRelease(pixel_buffer);

  int keyframes = 0;
  int pframes = 0;
  while (packets->peek()) {
    auto pkt = packets->pop();
    ASSERT_NE(pkt, nullptr);
    if (pkt->is_idr()) {
      ++keyframes;
    } else {
      ++pframes;
    }
  }

  EXPECT_EQ(keyframes, 1);
  EXPECT_GT(pframes, 0);
}

TEST(VideoToolboxTest, HevcRetainsSingleRefFrame) {
  EXPECT_EQ(video::vt::resolve_ref_buffer_count(1, 0), 1);
  EXPECT_EQ(video::vt::resolve_ref_buffer_count(1, 1), 1);
  EXPECT_EQ(video::vt::resolve_ref_buffer_count(1, 3), 3);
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

/**
 * @brief Parameterized coverage for resolving requested dynamic range against encoder capabilities.
 */
struct DynamicRangeTest: testing::TestWithParam<std::tuple<int, int, int, bool, bool, int>> {};

TEST_P(DynamicRangeTest, Resolve) {
  using namespace std::literals;
  const auto &[video_format, chroma_sampling_type, requested_dynamic_range, supports_hdr, supports_hdr_yuv444, expected_dynamic_range] = GetParam();

  video::encoder_t encoder {
    "test"sv,
    {},
    {},
    {},
    {},
    0,
  };
  encoder.h264.name = "h264_test";
  encoder.hevc.name = "hevc_test";
  encoder.av1.name = "av1_test";

  video::config_t config {};
  config.videoFormat = video_format;
  config.dynamicRange = requested_dynamic_range;
  config.chromaSamplingType = chroma_sampling_type;

  auto *codec = &encoder.h264;
  if (video_format == 1) {
    codec = &encoder.hevc;
  } else if (video_format == 2) {
    codec = &encoder.av1;
  }
  (*codec)[video::encoder_t::DYNAMIC_RANGE] = supports_hdr;
  (*codec)[video::encoder_t::DYNAMIC_RANGE_YUV444] = supports_hdr_yuv444;

  const auto effective_config = video::resolve_dynamic_range(encoder, config);

  EXPECT_EQ(expected_dynamic_range, effective_config.dynamicRange);
  EXPECT_EQ(requested_dynamic_range, config.dynamicRange);
  EXPECT_EQ(video_format, effective_config.videoFormat);
  EXPECT_EQ(chroma_sampling_type, effective_config.chromaSamplingType);
}

INSTANTIATE_TEST_SUITE_P(
  DynamicRangeTests,
  DynamicRangeTest,
  testing::Values(
    std::make_tuple(0, 0, 1, false, true, 0),
    std::make_tuple(1, 0, 1, false, true, 0),
    std::make_tuple(1, 0, 1, true, false, 1),
    std::make_tuple(2, 1, 1, true, false, 0),
    std::make_tuple(2, 1, 1, false, true, 1),
    std::make_tuple(1, 0, 0, false, false, 0)
  )
);

/**
 * @brief Reset the published probe results before and after each test.
 */
struct EncoderProbeResultsTest: testing::Test {
  /**
   * @brief Start from an empty published state.
   */
  void SetUp() override {
    video::reset_encoder_probe_results();
  }

  /**
   * @brief Leave no published state behind for other tests.
   */
  void TearDown() override {
    video::reset_encoder_probe_results();
  }
};

TEST_F(EncoderProbeResultsTest, FailedCodecProbeDoesNotPublishCapabilities) {
  using namespace std::literals;
  video::encoder_t encoder {"test"sv, {}, {}, {}, {}, 0};
  for (auto *codec : {&encoder.h264, &encoder.hevc, &encoder.av1}) {
    (*codec)[video::encoder_t::PASSED] = false;
    (*codec)[video::encoder_t::YUV444] = true;
    (*codec)[video::encoder_t::DYNAMIC_RANGE] = true;
    (*codec)[video::encoder_t::DYNAMIC_RANGE_YUV444] = true;
  }

  video::record_encoder_probe_results(encoder);

  for (std::size_t i = 0; i < 3; ++i) {
    EXPECT_FALSE(video::last_encoder_probe_supported_yuv444_for_codec[i]) << i;
    EXPECT_FALSE(video::last_encoder_probe_supported_dynamic_range_for_codec[i]) << i;
    EXPECT_FALSE(video::last_encoder_probe_supported_dynamic_range_yuv444_for_codec[i]) << i;
  }
}

TEST_F(EncoderProbeResultsTest, SubsequentProbeReplacesPriorResults) {
  using namespace std::literals;
  video::encoder_t first {"first"sv, {}, {}, {}, {}, video::REF_FRAMES_INVALIDATION};
  for (auto *codec : {&first.h264, &first.hevc, &first.av1}) {
    (*codec)[video::encoder_t::PASSED] = true;
    (*codec)[video::encoder_t::YUV444] = true;
    (*codec)[video::encoder_t::DYNAMIC_RANGE] = true;
    (*codec)[video::encoder_t::DYNAMIC_RANGE_YUV444] = true;
  }

  // The second encoder only supports plain 8-bit 4:2:0 H.264.
  video::encoder_t second {"second"sv, {}, {}, {}, {}, 0};
  second.h264[video::encoder_t::PASSED] = true;

  video::record_encoder_probe_results(first);
  ASSERT_TRUE(video::last_encoder_probe_supported_ref_frames_invalidation);
  ASSERT_TRUE(video::last_encoder_probe_supported_yuv444_for_codec[1]);
  ASSERT_TRUE(video::last_encoder_probe_supported_dynamic_range_for_codec[2]);
  ASSERT_TRUE(video::last_encoder_probe_supported_dynamic_range_yuv444_for_codec[2]);

  video::record_encoder_probe_results(second);

  EXPECT_FALSE(video::last_encoder_probe_supported_ref_frames_invalidation);
  for (std::size_t i = 0; i < 3; ++i) {
    EXPECT_FALSE(video::last_encoder_probe_supported_yuv444_for_codec[i]) << i;
    EXPECT_FALSE(video::last_encoder_probe_supported_dynamic_range_for_codec[i]) << i;
    EXPECT_FALSE(video::last_encoder_probe_supported_dynamic_range_yuv444_for_codec[i]) << i;
  }
}

TEST(MinFpsPacingTest, DefaultZeroUsesStagedRampDownToDeepIdle) {
  const auto pacing = video::compute_min_fps_pacing(0.0, 60);
  EXPECT_DOUBLE_EQ(pacing.target_fps, 60.0);
  EXPECT_NEAR(pacing.active_min_fps, 40.0, 1e-6);
  EXPECT_NEAR(pacing.active_timeout.count(), 25.0, 1e-6);
  EXPECT_NEAR(pacing.half_min_fps, 5.0, 1e-6);
  EXPECT_NEAR(pacing.half_timeout.count(), 200.0, 1e-6);
  EXPECT_NEAR(pacing.deep_idle_min_fps, 0.25, 1e-6);
  EXPECT_NEAR(pacing.deep_idle_timeout.count(), 4000.0, 1e-6);
}

TEST(MinFpsPacingTest, RespectsExplicitDeepIdleMinimumFps) {
  const auto pacing = video::compute_min_fps_pacing(10.0, 60);
  EXPECT_NEAR(pacing.active_min_fps, 40.0, 1e-6);
  EXPECT_NEAR(pacing.half_min_fps, 10.0, 1e-6);
  EXPECT_NEAR(pacing.deep_idle_min_fps, 10.0, 1e-6);
  EXPECT_NEAR(pacing.deep_idle_timeout.count(), 100.0, 1e-6);
}

TEST(MinFpsPacingTest, ClampsEqualOrHigherMinimumFpsWithJitterMargin) {
  const auto equal_pacing = video::compute_min_fps_pacing(60.0, 60);
  EXPECT_NEAR(equal_pacing.active_timeout.count(), 25.0, 1e-6);
  EXPECT_NEAR(equal_pacing.half_timeout.count(), 25.0, 1e-6);
  EXPECT_NEAR(equal_pacing.deep_idle_timeout.count(), 25.0, 1e-6);

  const auto higher_pacing = video::compute_min_fps_pacing(120.0, 60);
  EXPECT_NEAR(higher_pacing.deep_idle_timeout.count(), 25.0, 1e-6);
  EXPECT_NEAR(higher_pacing.deep_idle_min_fps, 40.0, 1e-6);
}

TEST(MinFpsPacingTest, SupportsFractionalFramerateX100AndZeroFallback) {
  const auto ntsc = video::compute_min_fps_pacing(0.0, 60, 5994);
  EXPECT_NEAR(ntsc.target_fps, 59.94, 1e-6);
  EXPECT_NEAR(ntsc.half_min_fps, 5.0, 1e-6);
  EXPECT_NEAR(ntsc.deep_idle_min_fps, 0.25, 1e-6);

  const auto fallback = video::compute_min_fps_pacing(0.0, 0, 0);
  EXPECT_DOUBLE_EQ(fallback.target_fps, 60.0);
  EXPECT_NEAR(fallback.half_min_fps, 5.0, 1e-6);
  EXPECT_NEAR(fallback.deep_idle_min_fps, 0.25, 1e-6);
}

TEST(DuplicateFramePacerTest, RealSixtyHzWithJitterNeverTriggersDuplicate) {
  using namespace std::chrono;
  const auto pacing = video::compute_min_fps_pacing(60.0, 60);
  video::duplicate_frame_pacer_t pacer {pacing};

  auto t = steady_clock::time_point {};
  // Simulate 60Hz real frames with +-2.5ms scheduling jitter and 2ms encode time.
  const double intervals_ms[] = {16.7, 18.8, 14.9, 19.2, 15.1, 17.6, 16.2, 18.4};
  pacer.on_frame_encoded(t, true);

  for (double gap_ms : intervals_ms) {
    const auto after_encode = t + microseconds(2000);
    const auto wait_ms = pacer.next_wait_timeout(after_encode).count();
    EXPECT_GT(wait_ms, gap_ms - 2.0);

    t += duration_cast<steady_clock::duration>(duration<double, std::milli>(gap_ms));
    pacer.on_frame_encoded(t, true);
  }
}

TEST(DuplicateFramePacerTest, LeakyBucketCapsAverageFpsWhenRealFrameFollowsDuplicate) {
  using namespace std::chrono;
  // Worst case: real frames arrive every 26ms (~38.5fps), just past 25ms active timeout.
  const auto pacing = video::compute_min_fps_pacing(60.0, 60);
  video::duplicate_frame_pacer_t pacer {pacing};

  auto now = steady_clock::time_point {};
  pacer.on_frame_encoded(now, true);
  int total_frames = 1;
  auto next_real = now + milliseconds(26);

  const auto end_time = now + seconds(2);
  while (now < end_time) {
    const auto wait = duration_cast<steady_clock::duration>(pacer.next_wait_timeout(now));
    const auto dup_time = now + wait;
    bool is_real = false;
    if (next_real <= dup_time) {
      now = next_real;
      next_real += milliseconds(26);
      is_real = true;
    } else {
      now = dup_time;
    }
    pacer.on_frame_encoded(now, is_real);
    ++total_frames;
  }

  const double avg_fps = static_cast<double>(total_frames - 1) / 2.0;
  EXPECT_LE(avg_fps, 60.5);
  EXPECT_GE(avg_fps, 38.0);
}

TEST(DuplicateFramePacerTest, StagedIdleRampsDownAndRequiresBurstToWakeActiveDuplicates) {
  using namespace std::chrono;
  const auto pacing = video::compute_min_fps_pacing(0.0, 60);
  video::duplicate_frame_pacer_t pacer {pacing};

  const auto t0 = steady_clock::time_point {};
  pacer.on_frame_encoded(t0, true);

  // Stage 1 (0-2s idle): stays responsive at ~40fps (25ms timeout)
  EXPECT_NEAR(pacer.next_wait_timeout(t0).count(), 25.0, 0.2);

  // Simulate duplicate at 2.1s idle -> Stage 2 (5fps, 200ms)
  const auto t_stage2 = t0 + milliseconds(2100);
  pacer.on_frame_encoded(t_stage2, false);
  EXPECT_NEAR(pacer.next_wait_timeout(t_stage2).count(), 200.0, 0.2);

  // Simulate duplicate at 10.1s idle -> Stage 3 (deep idle = 0.25fps, 4000ms)
  const auto t_stage3 = t0 + milliseconds(10100);
  pacer.on_frame_encoded(t_stage3, false);
  EXPECT_NEAR(pacer.next_wait_timeout(t_stage3).count(), 4000.0, 0.5);

  // A single sporadic real frame (e.g. blinking cursor) does NOT wake duplicate pacing back to 40fps.
  const auto t_blink = t0 + milliseconds(10500);
  pacer.on_frame_encoded(t_blink, true);
  EXPECT_NEAR(pacer.next_wait_timeout(t_blink).count(), 4000.0, 0.5);

  // Sustained motion burst (3 real frames within 250ms) wakes immediately back to Stage 1 (25ms).
  pacer.on_frame_encoded(t_blink + milliseconds(17), true);
  EXPECT_NEAR(pacer.next_wait_timeout(t_blink + milliseconds(17)).count(), 4000.0, 0.5);
  const auto t_wake = t_blink + milliseconds(34);
  pacer.on_frame_encoded(t_wake, true);
  EXPECT_NEAR(pacer.next_wait_timeout(t_wake).count(), 25.0, 0.2);
}

TEST(DuplicateFramePacerTest, SporadicBlinkingCursorStillEntersDeepIdle) {
  using namespace std::chrono;
  const auto pacing = video::compute_min_fps_pacing(0.0, 60);
  video::duplicate_frame_pacer_t pacer {pacing};

  const auto t0 = steady_clock::time_point {};
  pacer.on_frame_encoded(t0, true);

  // Simulate 2Hz blinking cursor (1 real frame every 500ms) for 12 seconds.
  for (int i = 1; i <= 24; ++i) {
    const auto t = t0 + milliseconds(i * 500);
    pacer.on_frame_encoded(t, true);
  }

  const auto t_end = t0 + seconds(12);
  EXPECT_NEAR(pacer.next_wait_timeout(t_end).count(), 4000.0, 0.5);
}

TEST(DuplicateFramePacerTest, HighRateSmallDirtySpinnerThrottlesWhenInputIdleAndWakesInstantly) {
  using namespace std::chrono;
  const auto pacing = video::compute_min_fps_pacing(0.0, 60);
  video::duplicate_frame_pacer_t pacer {pacing};

  const auto t0 = steady_clock::time_point {};
  pacer.on_frame_encoded(t0, true, true);

  // 60Hz tiny sidebar spinner (dirty area 0.05%) while user input is idle.
  // During the 2s cooldown it is not yet throttled, but it does not refresh active motion.
  int encoded_stage1 = 0;
  int encoded_stage2 = 0;
  for (int ms = 16; ms <= 15000; ms += 16) {
    const auto now = t0 + milliseconds(ms);
    constexpr float spinner_dirty = 0.0005f;
    if (!pacer.should_throttle_real_frame(now, spinner_dirty, false)) {
      const bool counts = !pacer.is_micro_update_frame(spinner_dirty, false);
      pacer.on_frame_encoded(now, true, counts);
      if (ms > 2000 && ms <= 10000) {
        ++encoded_stage1;
      } else if (ms > 10000) {
        ++encoded_stage2;
      }
    }
  }

  // Stage 1 (8s window at ~5fps): ~40 frames instead of ~480.
  EXPECT_LE(encoded_stage1, 45);
  EXPECT_GE(encoded_stage1, 35);
  // Stage 2 (5s window at ~0.25fps): 1-2 frames instead of ~300.
  EXPECT_LE(encoded_stage2, 3);

  const auto t_idle = t0 + milliseconds(15016);
  // Substantial dirty rect (>2%, e.g. video starts) is never throttled.
  EXPECT_FALSE(pacer.should_throttle_real_frame(t_idle, 0.25f, false));
  // User input wakes immediately even for tiny dirty rects (e.g. cursor move).
  EXPECT_FALSE(pacer.should_throttle_real_frame(t_idle, 0.0005f, true));
}

TEST(DuplicateFramePacerTest, FullSurfaceTinyPframeSpinnerThrottlesAndWakesOnLargePframe) {
  using namespace std::chrono;
  const auto pacing = video::compute_min_fps_pacing(0.0, 60);
  video::duplicate_frame_pacer_t pacer {pacing};
  const auto threshold = video::compute_micro_pframe_byte_threshold(1422, 830, 4000, 60.0);
  EXPECT_GE(threshold, 512u);
  EXPECT_LE(threshold, 1000u);

  const auto t0 = steady_clock::time_point {};
  pacer.on_frame_encoded(t0, true, true);

  // Electron-style full-window dirty rect (1.0) with tiny ~350-byte P-frames while input is idle.
  int encoded_stage2 = 0;
  for (int ms = 16; ms <= 15000; ms += 16) {
    const auto now = t0 + milliseconds(ms);
    if (!pacer.should_throttle_real_frame(now, 1.0f, false)) {
      const bool counts = !pacer.is_micro_update_frame(1.0f, false);
      pacer.on_frame_encoded(now, true, counts);
      pacer.on_encoded_pframe_size(now, 350, threshold, false, false);
      if (ms > 10500) {
        ++encoded_stage2;
      }
    }
  }

  EXPECT_TRUE(pacer.is_bitstream_micro_idle());
  // Stage 2 (4.5s window capped at 1fps probe): ~4-5 frames instead of ~270.
  EXPECT_LE(encoded_stage2, 6);
  EXPECT_GE(encoded_stage2, 3);

  // Once a probe frame produces a large P-frame (e.g. video playback starts), wake immediately.
  const auto t_big = t0 + milliseconds(16000);
  pacer.on_encoded_pframe_size(t_big, 12000, threshold, false, false);
  EXPECT_FALSE(pacer.is_bitstream_micro_idle());
  EXPECT_FALSE(pacer.should_throttle_real_frame(t_big + milliseconds(16), 1.0f, false));
}

TEST(DuplicateFramePacerTest, HighRefreshLowBitrateThresholdCoversMicroMotion) {
  const auto threshold_1440p_144hz_5m = video::compute_micro_pframe_byte_threshold(2560, 1440, 5000, 144.0);
  // 2560x1440 @ 144Hz + 5Mbps should stay near ~2KB (not crushed to ~868B by dividing by 144Hz)
  // so ~1.3-1.5KB spinner P-frames still qualify for idle ramp-down.
  EXPECT_GE(threshold_1440p_144hz_5m, 1800u);
  EXPECT_LE(threshold_1440p_144hz_5m, 2300u);

  // Very low bitrates still tighten the threshold proportionally.
  const auto threshold_1440p_144hz_1m = video::compute_micro_pframe_byte_threshold(2560, 1440, 1000, 144.0);
  EXPECT_EQ(threshold_1440p_144hz_1m, 512u);

  // 4K/high-bitrate streams must cap the micro-motion byte ceiling near 1440p (~2.25 KB) rather than
  // scaling linearly to ~5 KB (10 KB wake) and falsely throttling smooth full-screen 4K animations.
  const auto threshold_4k_120hz_100m = video::compute_micro_pframe_byte_threshold(3840, 2160, 100000, 120.0);
  EXPECT_GE(threshold_4k_120hz_100m, 1800u);
  EXPECT_LE(threshold_4k_120hz_100m, 2300u);
}

TEST(DuplicateFramePacerTest, BitstreamMicroIdleHysteresisAvoidsBounceAndWakesOnLargeFrame) {
  using namespace std::chrono;
  const auto pacing = video::compute_min_fps_pacing(0.0, 144);
  video::duplicate_frame_pacer_t pacer {pacing};
  const auto threshold = video::compute_micro_pframe_byte_threshold(2560, 1440, 5000, 144.0);

  const auto t0 = steady_clock::time_point {};
  pacer.on_frame_encoded(t0, true, true);

  // Brief (<500ms) bursts of tiny P-frames at 144Hz (e.g. post-scene-cut QP recovery dip at low
  // bitrate) must NOT falsely enter bitstream micro-idle.
  for (int i = 1; i <= 8; ++i) {
    const auto now = t0 + milliseconds(i * 10);
    pacer.on_frame_encoded(now, true, !pacer.is_micro_update_frame(1.0f, false));
    pacer.on_encoded_pframe_size(now, 450, threshold, false, false);
  }
  EXPECT_FALSE(pacer.is_bitstream_micro_idle());

  // Sustained (>=500ms and >=6 frames) ~1400-byte spinner P-frames cleanly enter bitstream micro-idle.
  for (int i = 1; i <= 8; ++i) {
    const auto now = t0 + milliseconds(100 + i * 80);
    pacer.on_frame_encoded(now, true, !pacer.is_micro_update_frame(1.0f, false));
    pacer.on_encoded_pframe_size(now, 1400, threshold, false, false);
  }
  EXPECT_TRUE(pacer.is_bitstream_micro_idle());

  // After ramping down to 1 FPS probe, a slightly larger micro-delta (~1.5x threshold) stays idle.
  const auto t_probe = t0 + milliseconds(12000);
  pacer.on_frame_encoded(t_probe, true, false);
  pacer.on_encoded_pframe_size(t_probe, threshold + threshold / 2, threshold, false, false);
  EXPECT_TRUE(pacer.is_bitstream_micro_idle());
  EXPECT_TRUE(pacer.should_throttle_real_frame(t_probe + milliseconds(50), 1.0f, false));

  // A substantial visual change (>2x threshold) wakes immediately on the first probe.
  const auto t_wake = t_probe + milliseconds(1000);
  pacer.on_frame_encoded(t_wake, true, false);
  pacer.on_encoded_pframe_size(t_wake, threshold * 2 + 100, threshold, false, false);
  EXPECT_FALSE(pacer.is_bitstream_micro_idle());
  EXPECT_FALSE(pacer.should_throttle_real_frame(t_wake + milliseconds(10), 1.0f, false));
}

TEST(DuplicateFramePacerTest, SessionFpsCapThrottlesAndClearsCleanly) {
  using namespace std::chrono;
  const auto pacing = video::compute_min_fps_pacing(0.0, 60);
  video::duplicate_frame_pacer_t pacer {pacing};

  const auto t0 = steady_clock::time_point {};
  pacer.on_frame_encoded(t0, true, true);

  EXPECT_FALSE(pacer.has_fps_cap());
  EXPECT_DOUBLE_EQ(pacer.fps_cap(), 0.0);
  EXPECT_FALSE(pacer.should_throttle_by_fps_cap(t0 + milliseconds(5)));

  // Cap to 10 FPS (100ms interval)
  pacer.set_fps_cap(10.0);
  EXPECT_TRUE(pacer.has_fps_cap());
  EXPECT_DOUBLE_EQ(pacer.fps_cap(), 10.0);
  EXPECT_TRUE(pacer.should_throttle_by_fps_cap(t0 + milliseconds(16)));
  EXPECT_TRUE(pacer.should_throttle_by_fps_cap(t0 + milliseconds(99)));
  EXPECT_FALSE(pacer.should_throttle_by_fps_cap(t0 + milliseconds(100)));

  // Active-stage duplicate timeout should be raised to at least the cap interval (100ms)
  const auto active_wait = pacer.next_wait_timeout(t0 + milliseconds(40), false, false);
  EXPECT_NEAR(active_wait.count(), 60.0, 1.0);

  // With a deferred non-micro frame waiting on the cap, wait expires at the 100ms boundary
  const auto deferred_wait = pacer.next_wait_timeout(t0 + milliseconds(40), true, true);
  EXPECT_NEAR(deferred_wait.count(), 60.0, 1.0);

  // Deep idle (4000ms) must NOT be sped up by a 10 FPS cap when nothing is deferred
  const auto t_idle = t0 + milliseconds(12000);
  pacer.on_frame_encoded(t_idle, false, false);
  const auto idle_wait = pacer.next_wait_timeout(t_idle + milliseconds(100), false, false);
  EXPECT_NEAR(idle_wait.count(), 3900.0, 5.0);

  // Even in deep idle, a deferred real frame blocked by the cap flushes at the cap cadence
  const auto idle_deferred_wait = pacer.next_wait_timeout(t_idle + milliseconds(40), true, true);
  EXPECT_NEAR(idle_deferred_wait.count(), 60.0, 1.0);

  // Cap >= target FPS disables cap
  pacer.set_fps_cap(60.0);
  EXPECT_FALSE(pacer.has_fps_cap());
  EXPECT_DOUBLE_EQ(pacer.fps_cap(), 0.0);

  // Clearing an active cap with a deferred cap frame flushes immediately (0ms wait)
  pacer.set_fps_cap(5.0);
  EXPECT_TRUE(pacer.has_fps_cap());
  pacer.set_fps_cap(0.0);
  EXPECT_FALSE(pacer.has_fps_cap());
  EXPECT_DOUBLE_EQ(pacer.next_wait_timeout(t_idle + milliseconds(50), true, true).count(), 0.0);
}

TEST(DuplicateFramePacerTest, FpsCapBitrateScalingCapsHighBitratesAndRestoresWhenUncapped) {
  EXPECT_EQ(video::compute_fps_cap_bitrate_kbps(5000, 0.0, 60.0), 5000);
  EXPECT_EQ(video::compute_fps_cap_bitrate_kbps(5000, 60.0, 60.0), 5000);
  EXPECT_EQ(video::compute_fps_cap_bitrate_kbps(5000, 1.0, 60.0), 64);
  EXPECT_EQ(video::compute_fps_cap_bitrate_kbps(60000, 1.0, 60.0), 64);
  EXPECT_EQ(video::compute_fps_cap_bitrate_kbps(60000, 5.0, 60.0), 320);
  EXPECT_EQ(video::compute_fps_cap_bitrate_kbps(60000, 10.0, 60.0), 640);
  EXPECT_EQ(video::compute_fps_cap_bitrate_kbps(5000, 1.0, 144.0), 50);
  EXPECT_EQ(video::compute_fps_cap_bitrate_kbps(2000, 10.0, 60.0), 333);
}
