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
