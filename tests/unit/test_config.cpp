/**
 * @file tests/unit/test_config.cpp
 * @brief Tests for Sunshine configuration parsing, DSCP tagging, and stream resolution capping.
 */

// test includes
#include "../tests_common.h"

// standard includes
#include <array>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>

// local includes
#include <src/config.h>
#include <src/file_handler.h>
#include <src/utility.h>

using namespace std::literals;

namespace config {
  void apply_config(std::unordered_map<std::string, std::string> &&vars);
}

namespace {
  class ConfigRuntimeTest: public testing::Test {
  protected:
    void SetUp() override {
      original_video_ = config::video;
      original_stream_ = config::stream;
      original_modified_ = config::modified_config_settings;

      test_dir_ = std::filesystem::temp_directory_path() / "lumen_test_config";
      std::filesystem::create_directories(test_dir_);
      apps_file_ = test_dir_ / "apps.json";
      ASSERT_EQ(file_handler::write_file(apps_file_.string().c_str(), "{}"), 0);
      config::stream.file_apps = apps_file_.string();
    }

    void TearDown() override {
      config::video = original_video_;
      config::stream = original_stream_;
      config::modified_config_settings = original_modified_;
      std::error_code ec;
      std::filesystem::remove_all(test_dir_, ec);
    }

  private:
    config::video_t original_video_;
    config::stream_t original_stream_;
    std::unordered_map<std::string, std::string> original_modified_;
    std::filesystem::path test_dir_;
    std::filesystem::path apps_file_;
  };
}  // namespace

TEST(ConfigParsingTest, ParsedEntriesOwnKeysAndPreserveFirstNonEmptyValue) {
  std::string input = "encoder = software\nencoder = vt\n";
  const auto entries = config::parse_config(input);
  input.assign(input.size(), 'x');

  const auto found = entries.find("encoder");
  ASSERT_NE(found, entries.end());
  EXPECT_EQ(found->second, "software");
  EXPECT_EQ(entries.size(), 1U);
}

/**
 * @brief Verify the DSCP tagging option defaults to true and parses enabled and disabled values.
 */
TEST_F(ConfigRuntimeTest, ParsesDscpTaggingOption) {
  EXPECT_TRUE(config::stream.dscp_tagging);

  config::apply_config(config::parse_config("dscp_tagging = disabled\n"));
  EXPECT_FALSE(config::stream.dscp_tagging);

  config::apply_config(config::parse_config("dscp_tagging = enabled\n"));
  EXPECT_TRUE(config::stream.dscp_tagging);
}

/**
 * @brief Verify resolution-cap parsing rejects malformed values without changing the configured dimensions.
 */
TEST_F(ConfigRuntimeTest, ParsesMaxStreamResolutionAndRejectsMalformedValues) {
  config::video.max_stream_width = 0;
  config::video.max_stream_height = 0;
  config::apply_config(config::parse_config("max_stream_resolution = 2560x1440\n"));
  EXPECT_EQ(config::video.max_stream_width, 2560);
  EXPECT_EQ(config::video.max_stream_height, 1440);

  constexpr std::array malformed {
    "2560"sv,
    "2560x"sv,
    "x1440"sv,
    "0x1440"sv,
    "2560x0"sv,
    "1x1440"sv,
    "2560x1"sv,
    "-2560x1440"sv,
    "2560x1440x"sv,
    "2560 x 1440"sv,
    "widthxheight"sv,
  };
  for (const auto setting : malformed) {
    config::video.max_stream_width = 1;
    config::video.max_stream_height = 1;
    config::apply_config(config::parse_config(std::string {"max_stream_resolution = "} + std::string {setting} + "\n"));
    EXPECT_EQ(config::video.max_stream_width, 1) << setting;
    EXPECT_EQ(config::video.max_stream_height, 1) << setting;
  }
}

/**
 * @brief Expected outcome of capping one client-requested resolution.
 */
struct StreamResolutionCapCase {
  int max_width;  ///< Configured maximum width.
  int max_height;  ///< Configured maximum height.
  int width;  ///< Client-requested width.
  int height;  ///< Client-requested height.
  bool capped;  ///< Whether the cap applies.
  int expected_width;  ///< Width after capping.
  int expected_height;  ///< Height after capping.
};

struct StreamResolutionCapTest: testing::TestWithParam<StreamResolutionCapCase> {};

/**
 * @brief Verify resolution caps preserve aspect ratio and produce even dimensions while leaving uncapped requests unchanged.
 */
TEST_P(StreamResolutionCapTest, CapsPreservingAspectRatioWithEvenDimensions) {
  const auto original_video = config::video;
  const auto restore_video = util::fail_guard([original_video]() {
    config::video = original_video;
  });
  const auto &param = GetParam();
  config::video.max_stream_width = param.max_width;
  config::video.max_stream_height = param.max_height;

  int width = param.width;
  int height = param.height;
  EXPECT_EQ(config::cap_stream_resolution(width, height), param.capped);
  EXPECT_EQ(width, param.expected_width);
  EXPECT_EQ(height, param.expected_height);
}

INSTANTIATE_TEST_SUITE_P(
  ConfigCapStreamResolution,
  StreamResolutionCapTest,
  testing::Values(
    // Disabled cap
    StreamResolutionCapCase {0, 0, 3840, 2160, false, 3840, 2160},
    StreamResolutionCapCase {2560, 0, 3840, 2160, false, 3840, 2160},
    // Requests within the cap are untouched
    StreamResolutionCapCase {2560, 1440, 2560, 1440, false, 2560, 1440},
    StreamResolutionCapCase {2560, 1440, 1920, 1080, false, 1920, 1080},
    // Invalid requests are untouched
    StreamResolutionCapCase {2560, 1440, 0, 2160, false, 0, 2160},
    // Same aspect ratio lands exactly on the cap
    StreamResolutionCapCase {2560, 1440, 3840, 2160, true, 2560, 1440},
    // Width-limited ultrawide: 1440 * 2560 / 3440 = 1071.6, rounded down to even
    StreamResolutionCapCase {2560, 1440, 3440, 1440, true, 2560, 1070},
    // Height-limited portrait request
    StreamResolutionCapCase {2560, 1440, 2160, 3840, true, 810, 1440},
    // A single dimension over the cap still scales both
    StreamResolutionCapCase {1920, 1080, 1920, 1200, true, 1728, 1080},
    // Floating-point scaling used to land two pixels short of the cap here
    StreamResolutionCapCase {1280, 720, 640, 1142, true, 402, 720},
    // Extreme aspect ratios never collapse to zero
    StreamResolutionCapCase {100, 100, 10000, 2, true, 100, 2}
  )
);
