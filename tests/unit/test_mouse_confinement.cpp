/**
 * @file tests/unit/test_mouse_confinement.cpp
 * @brief Unit tests for mouse_confine_to_stream_display configuration and confinement behavior.
 */
#include "../tests_common.h"

#include <algorithm>
#include <src/config.h>
#include <src/utility.h>

namespace {
  struct display_rect_t {
    double x;
    double y;
    double width;
    double height;

    [[nodiscard]] double left() const { return x; }
    [[nodiscard]] double right() const { return x + width - 1.0; }
    [[nodiscard]] double top() const { return y; }
    [[nodiscard]] double bottom() const { return y + height - 1.0; }
  };

  // Simulates the location calculation in post_mouse()
  util::point_t calculate_post_mouse_location(
    const util::point_t raw_location,
    const display_rect_t &display_bounds,
    bool confine_to_stream_display
  ) {
    if (confine_to_stream_display) {
      return util::point_t {
        std::clamp(raw_location.x, display_bounds.left(), display_bounds.right()),
        std::clamp(raw_location.y, display_bounds.top(), display_bounds.bottom())
      };
    }
    return raw_location;
  }

  // Simulates the location calculation in abs_mouse()
  util::point_t calculate_abs_mouse_location(
    const float client_x,
    const float client_y,
    const double stream_width,
    const double stream_height,
    const display_rect_t &display_bounds,
    bool confine_to_stream_display
  ) {
    // Sunshine absolute mapping to streaming display
    util::point_t location {
      display_bounds.x + (static_cast<double>(client_x) / stream_width) * display_bounds.width,
      display_bounds.y + (static_cast<double>(client_y) / stream_height) * display_bounds.height
    };

    // abs_mouse strictly confines to stream display bounds
    location.x = std::clamp(location.x, display_bounds.left(), display_bounds.right());
    location.y = std::clamp(location.y, display_bounds.top(), display_bounds.bottom());

    // Even if passed through post_mouse:
    return calculate_post_mouse_location(location, display_bounds, confine_to_stream_display);
  }
}  // namespace

TEST(MouseConfinementTest, ConfigDefaultValue) {
  // Requirement: Default value must be true (enabled)
  EXPECT_TRUE(config::input.mouse_confine_to_stream_display);
}

TEST(MouseConfinementTest, ConfigParsing) {
  // Test parse_config key-value parsing
  const std::string conf_disabled = "mouse_confine_to_stream_display = disabled\n";
  auto vars = config::parse_config(conf_disabled);
  EXPECT_EQ(vars["mouse_confine_to_stream_display"], "disabled");

  const std::string conf_enabled = "mouse_confine_to_stream_display = enabled\n";
  vars = config::parse_config(conf_enabled);
  EXPECT_EQ(vars["mouse_confine_to_stream_display"], "enabled");

  // Test full parse into config::input
  char arg0[] = "sunshine";
  char arg_dis[] = "mouse_confine_to_stream_display=disabled";
  char *argv_dis[] = {arg0, arg_dis};
  config::parse(2, argv_dis);
  EXPECT_FALSE(config::input.mouse_confine_to_stream_display);

  char arg_en[] = "mouse_confine_to_stream_display=enabled";
  char *argv_en[] = {arg0, arg_en};
  config::parse(2, argv_en);
  EXPECT_TRUE(config::input.mouse_confine_to_stream_display);
}

TEST(MouseConfinementTest, RelativeMovementConfined) {
  // Streaming display: 1920x1080 at origin (0, 0)
  const display_rect_t stream_display {0.0, 0.0, 1920.0, 1080.0};
  const bool confine = true;

  // 1. Movement inside bounds stays exact
  auto loc = calculate_post_mouse_location({500.0, 400.0}, stream_display, confine);
  EXPECT_DOUBLE_EQ(loc.x, 500.0);
  EXPECT_DOUBLE_EQ(loc.y, 400.0);

  // 2. Relative move crossing right edge is clamped to display right edge
  loc = calculate_post_mouse_location({1950.0, 500.0}, stream_display, confine);
  EXPECT_DOUBLE_EQ(loc.x, stream_display.right());  // 1919.0
  EXPECT_DOUBLE_EQ(loc.y, 500.0);

  // 3. Relative move crossing left edge is clamped to origin.x
  loc = calculate_post_mouse_location({-50.0, 500.0}, stream_display, confine);
  EXPECT_DOUBLE_EQ(loc.x, stream_display.left());  // 0.0
  EXPECT_DOUBLE_EQ(loc.y, 500.0);

  // 4. Relative move crossing bottom edge is clamped to bottom
  loc = calculate_post_mouse_location({500.0, 1100.0}, stream_display, confine);
  EXPECT_DOUBLE_EQ(loc.x, 500.0);
  EXPECT_DOUBLE_EQ(loc.y, stream_display.bottom());  // 1079.0

  // 5. Relative move crossing top edge is clamped to top
  loc = calculate_post_mouse_location({500.0, -20.0}, stream_display, confine);
  EXPECT_DOUBLE_EQ(loc.x, 500.0);
  EXPECT_DOUBLE_EQ(loc.y, stream_display.top());  // 0.0
}

TEST(MouseConfinementTest, RelativeMovementUnconfined) {
  // Streaming virtual display: 1920x1080 at origin (0, 0)
  // Adjacent physical display: 2560x1440 at origin (1920, 0)
  const display_rect_t stream_display {0.0, 0.0, 1920.0, 1080.0};
  const bool confine = false;

  // 1. Movement inside bounds works normally
  auto loc = calculate_post_mouse_location({500.0, 400.0}, stream_display, confine);
  EXPECT_DOUBLE_EQ(loc.x, 500.0);
  EXPECT_DOUBLE_EQ(loc.y, 400.0);

  // 2. Relative move crossing right edge moves freely to physical display
  const util::point_t cross_right {1950.0, 500.0};
  loc = calculate_post_mouse_location(cross_right, stream_display, confine);
  EXPECT_DOUBLE_EQ(loc.x, 1950.0);
  EXPECT_DOUBLE_EQ(loc.y, 500.0);

  // 3. Movement continues on physical display
  const util::point_t physical_disp_pos {loc.x + 200.0, loc.y + 100.0};
  loc = calculate_post_mouse_location(physical_disp_pos, stream_display, confine);
  EXPECT_DOUBLE_EQ(loc.x, 2150.0);
  EXPECT_DOUBLE_EQ(loc.y, 600.0);

  // 4. Relative move back towards virtual display crosses back into stream display
  const util::point_t move_back {loc.x - 350.0, loc.y - 100.0};
  loc = calculate_post_mouse_location(move_back, stream_display, confine);
  EXPECT_DOUBLE_EQ(loc.x, 1800.0);
  EXPECT_DOUBLE_EQ(loc.y, 500.0);
  EXPECT_LE(loc.x, stream_display.right());
  EXPECT_GE(loc.x, stream_display.left());

  // 5. Negative coordinates (e.g. secondary monitor to the left at x < 0)
  const util::point_t cross_left {-200.0, 400.0};
  loc = calculate_post_mouse_location(cross_left, stream_display, confine);
  EXPECT_DOUBLE_EQ(loc.x, -200.0);
  EXPECT_DOUBLE_EQ(loc.y, 400.0);
}

TEST(MouseConfinementTest, AbsoluteTouchAlwaysConfined) {
  // Streaming display: 1920x1080 at origin (100, 200) - e.g. secondary monitor or offset
  const display_rect_t stream_display {100.0, 200.0, 1920.0, 1080.0};
  const double stream_w = 1920.0;
  const double stream_h = 1080.0;

  for (bool confine : {true, false}) {
    // Center touch
    auto loc = calculate_abs_mouse_location(960.0f, 540.0f, stream_w, stream_h, stream_display, confine);
    EXPECT_DOUBLE_EQ(loc.x, 100.0 + 960.0);
    EXPECT_DOUBLE_EQ(loc.y, 200.0 + 540.0);

    // Top-left corner touch
    loc = calculate_abs_mouse_location(0.0f, 0.0f, stream_w, stream_h, stream_display, confine);
    EXPECT_DOUBLE_EQ(loc.x, 100.0);
    EXPECT_DOUBLE_EQ(loc.y, 200.0);

    // Out-of-bounds touch (e.g. beyond right edge from client touch gesture)
    loc = calculate_abs_mouse_location(2000.0f, 540.0f, stream_w, stream_h, stream_display, confine);
    EXPECT_DOUBLE_EQ(loc.x, stream_display.right());  // Must be clamped to stream display right edge
    EXPECT_DOUBLE_EQ(loc.y, 200.0 + 540.0);

    // Negative out-of-bounds touch
    loc = calculate_abs_mouse_location(-50.0f, -50.0f, stream_w, stream_h, stream_display, confine);
    EXPECT_DOUBLE_EQ(loc.x, stream_display.left());
    EXPECT_DOUBLE_EQ(loc.y, stream_display.top());
  }
}

TEST(MouseConfinementTest, SingleDisplayNoRegression) {
  // Single display: 2560x1440 at origin (0, 0)
  const display_rect_t single_display {0.0, 0.0, 2560.0, 1440.0};

  // Normal movement within bounds is identical under both settings
  auto loc_confined = calculate_post_mouse_location({1280.0, 720.0}, single_display, true);
  auto loc_unconfined = calculate_post_mouse_location({1280.0, 720.0}, single_display, false);
  EXPECT_DOUBLE_EQ(loc_confined.x, loc_unconfined.x);
  EXPECT_DOUBLE_EQ(loc_confined.y, loc_unconfined.y);
  EXPECT_DOUBLE_EQ(loc_confined.x, 1280.0);
  EXPECT_DOUBLE_EQ(loc_confined.y, 720.0);
}
