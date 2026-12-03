/**
 * @file tests/unit/test_touch_input.cpp
 * @brief Unit tests for the macOS iOS-style touch gesture engine and stylus tilt math.
 */

#ifdef __APPLE__

  #include "../tests_common.h"

  #include <cmath>
  #include <limits>
  #include <src/platform/macos/keyboard_input.h>
  #include <src/platform/macos/touch_input.h>

using namespace platf::macos;

TEST(MacosTouchInputTest, SingleTapDoubleTapTripleTap) {
  touch_engine_t engine;

  // Tap 1
  auto down1 = engine.on_touch(touch_event::down, 1, 200.0, 300.0, 1000);
  EXPECT_TRUE(down1.empty());
  EXPECT_TRUE(engine.needs_timer());

  auto up1 = engine.on_touch(touch_event::up, 1, 201.0, 301.0, 1060);
  ASSERT_EQ(up1.size(), 3u);
  EXPECT_EQ(up1[0].type, touch_action_type_e::move_cursor);
  EXPECT_EQ(up1[1].type, touch_action_type_e::mouse_button);
  EXPECT_EQ(up1[1].button, touch_mouse_button_e::left);
  EXPECT_TRUE(up1[1].button_down);
  EXPECT_EQ(up1[1].click_count, 1);
  EXPECT_EQ(up1[2].type, touch_action_type_e::mouse_button);
  EXPECT_FALSE(up1[2].button_down);
  EXPECT_EQ(up1[2].click_count, 1);
  EXPECT_FALSE(engine.needs_timer());

  // Tap 2 within window -> double click
  engine.on_touch(touch_event::down, 2, 204.0, 302.0, 1200);
  auto up2 = engine.on_touch(touch_event::up, 2, 204.0, 302.0, 1240);
  ASSERT_EQ(up2.size(), 3u);
  EXPECT_EQ(up2[1].click_count, 2);
  EXPECT_EQ(up2[2].click_count, 2);

  // Tap 3 within window -> triple click
  engine.on_touch(touch_event::down, 3, 205.0, 303.0, 1380);
  auto up3 = engine.on_touch(touch_event::up, 3, 205.0, 303.0, 1420);
  ASSERT_EQ(up3.size(), 3u);
  EXPECT_EQ(up3[1].click_count, 3);
  EXPECT_EQ(up3[2].click_count, 3);
}

TEST(MacosTouchInputTest, SingleFingerScrollWithMomentumAndInstantBrake) {
  touch_engine_t engine;

  engine.on_touch(touch_event::down, 1, 400.0, 500.0, 1000);
  // Drag upwards (negative dy -> content moves up, natural scrolling)
  auto move1 = engine.on_touch(touch_event::move, 1, 400.0, 480.0, 1016);
  ASSERT_EQ(move1.size(), 2u);
  EXPECT_EQ(move1[0].type, touch_action_type_e::move_cursor);
  EXPECT_DOUBLE_EQ(move1[0].x, 400.0);
  EXPECT_DOUBLE_EQ(move1[0].y, 500.0);
  EXPECT_EQ(move1[1].type, touch_action_type_e::scroll);
  EXPECT_EQ(move1[1].phase, scroll_phase::began);
  EXPECT_EQ(move1[1].momentum, momentum_phase::none);
  EXPECT_EQ(move1[1].scroll_dy, -20);
  EXPECT_EQ(move1[1].scroll_dx, 0);

  auto move2 = engine.on_touch(touch_event::move, 1, 401.0, 440.0, 1032);
  ASSERT_EQ(move2.size(), 1u);
  EXPECT_EQ(move2[0].type, touch_action_type_e::scroll);
  EXPECT_EQ(move2[0].phase, scroll_phase::changed);
  // Axis lock keeps tiny 1pt horizontal jitter suppressed during vertical scroll
  EXPECT_EQ(move2[0].scroll_dx, 0);
  EXPECT_EQ(move2[0].scroll_dy, -40);

  auto up = engine.on_touch(touch_event::up, 1, 401.0, 440.0, 1040);
  ASSERT_EQ(up.size(), 1u);
  EXPECT_EQ(up[0].type, touch_action_type_e::scroll);
  EXPECT_EQ(up[0].phase, scroll_phase::ended);
  EXPECT_TRUE(engine.is_momentum_active());
  EXPECT_TRUE(engine.needs_timer());

  // First momentum tick -> MomentumBegin
  auto tick1 = engine.on_tick(1048);
  ASSERT_EQ(tick1.size(), 1u);
  EXPECT_EQ(tick1[0].type, touch_action_type_e::scroll);
  EXPECT_EQ(tick1[0].phase, scroll_phase::none);
  EXPECT_EQ(tick1[0].momentum, momentum_phase::begin);
  EXPECT_LT(tick1[0].scroll_dy, 0);

  // Second momentum tick -> MomentumContinue
  auto tick2 = engine.on_tick(1056);
  ASSERT_EQ(tick2.size(), 1u);
  EXPECT_EQ(tick2[0].momentum, momentum_phase::continue_);
  EXPECT_LT(tick2[0].scroll_dy, 0);

  // Finger lands during coast -> instant brake (MomentumEnd) and swallowed tap!
  auto brake_down = engine.on_touch(touch_event::down, 2, 400.0, 440.0, 1064);
  ASSERT_EQ(brake_down.size(), 1u);
  EXPECT_EQ(brake_down[0].type, touch_action_type_e::scroll);
  EXPECT_EQ(brake_down[0].momentum, momentum_phase::end);
  EXPECT_FALSE(engine.is_momentum_active());

  auto brake_up = engine.on_touch(touch_event::up, 2, 400.0, 440.0, 1100);
  EXPECT_TRUE(brake_up.empty());  // Must NOT click an item underneath!
}

TEST(MacosTouchInputTest, MomentumDecaysNaturallyToEnd) {
  touch_engine_t engine;

  engine.on_touch(touch_event::down, 1, 300.0, 300.0, 100);
  engine.on_touch(touch_event::move, 1, 300.0, 270.0, 116);
  engine.on_touch(touch_event::move, 1, 300.0, 240.0, 132);
  engine.on_touch(touch_event::up, 1, 300.0, 240.0, 140);
  ASSERT_TRUE(engine.is_momentum_active());

  bool saw_begin = false;
  bool saw_end = false;
  std::int64_t t = 140;
  for (int i = 0; i < 400 && engine.is_momentum_active(); ++i) {
    t += 8;
    auto actions = engine.on_tick(t);
    for (const auto &a : actions) {
      if (a.momentum == momentum_phase::begin) {
        saw_begin = true;
      }
      if (a.momentum == momentum_phase::end) {
        saw_end = true;
      }
    }
  }
  EXPECT_TRUE(saw_begin);
  EXPECT_TRUE(saw_end);
  EXPECT_FALSE(engine.is_momentum_active());
}

TEST(MacosTouchInputTest, DirectDragHitAndDoubleTapDrag) {
  touch_engine_t engine;

  // Smart accessibility hit on window titlebar/slider -> immediate left drag
  engine.on_touch(touch_event::down, 1, 150.0, 20.0, 1000, /*direct_drag_hit=*/true);
  auto drag_start = engine.on_touch(touch_event::move, 1, 180.0, 25.0, 1016);
  ASSERT_EQ(drag_start.size(), 3u);
  EXPECT_EQ(drag_start[0].type, touch_action_type_e::move_cursor);
  EXPECT_EQ(drag_start[1].type, touch_action_type_e::mouse_button);
  EXPECT_EQ(drag_start[1].button, touch_mouse_button_e::left);
  EXPECT_TRUE(drag_start[1].button_down);
  EXPECT_EQ(drag_start[1].click_count, 1);
  EXPECT_TRUE(engine.is_left_button_held());

  auto drag_end = engine.on_touch(touch_event::up, 1, 220.0, 40.0, 1040);
  ASSERT_EQ(drag_end.size(), 1u);
  EXPECT_EQ(drag_end[0].type, touch_action_type_e::mouse_button);
  EXPECT_FALSE(drag_end[0].button_down);
  EXPECT_FALSE(engine.is_left_button_held());

  // Double-tap-and-hold drag anywhere -> left drag with click_count=1
  engine.on_touch(touch_event::down, 2, 500.0, 500.0, 2000);
  engine.on_touch(touch_event::up, 2, 500.0, 500.0, 2040);
  engine.on_touch(touch_event::down, 3, 504.0, 502.0, 2150);
  auto dt_drag = engine.on_touch(touch_event::move, 3, 540.0, 510.0, 2180);
  ASSERT_EQ(dt_drag.size(), 3u);
  EXPECT_EQ(dt_drag[1].type, touch_action_type_e::mouse_button);
  EXPECT_TRUE(dt_drag[1].button_down);
  EXPECT_EQ(dt_drag[1].click_count, 1);
  EXPECT_TRUE(engine.is_left_button_held());

  auto dt_end = engine.on_touch(touch_event::up, 3, 560.0, 515.0, 2220);
  ASSERT_EQ(dt_end.size(), 1u);
  EXPECT_FALSE(dt_end[0].button_down);
  EXPECT_FALSE(engine.is_left_button_held());
}

TEST(MacosTouchInputTest, LongPressAndTwoFingerRightClick) {
  touch_engine_t engine;

  // Long press -> right click
  engine.on_touch(touch_event::down, 1, 250.0, 250.0, 1000);
  EXPECT_TRUE(engine.on_tick(1300).empty());
  auto lp = engine.on_tick(1500);
  ASSERT_EQ(lp.size(), 3u);
  EXPECT_EQ(lp[1].button, touch_mouse_button_e::right);
  EXPECT_TRUE(lp[1].button_down);
  EXPECT_EQ(lp[2].button, touch_mouse_button_e::right);
  EXPECT_FALSE(lp[2].button_down);
  // Lifting after long-press emits no stray left click
  EXPECT_TRUE(engine.on_touch(touch_event::up, 1, 250.0, 250.0, 1550).empty());

  // Two-finger tap -> right click, staggered release produces no phantom click
  engine.on_touch(touch_event::down, 10, 300.0, 300.0, 2000);
  engine.on_touch(touch_event::down, 11, 360.0, 300.0, 2010);
  auto up_first = engine.on_touch(touch_event::up, 10, 300.0, 300.0, 2080);
  ASSERT_EQ(up_first.size(), 3u);
  EXPECT_EQ(up_first[1].button, touch_mouse_button_e::right);
  EXPECT_TRUE(up_first[1].button_down);
  EXPECT_FALSE(up_first[2].button_down);
  auto up_second = engine.on_touch(touch_event::up, 11, 360.0, 300.0, 2100);
  EXPECT_TRUE(up_second.empty());
}

TEST(MacosTouchInputTest, ThreeFingerDragAndCancelAll) {
  touch_engine_t engine;

  engine.on_touch(touch_event::down, 1, 100.0, 100.0, 1000);
  engine.on_touch(touch_event::down, 2, 130.0, 100.0, 1005);
  engine.on_touch(touch_event::down, 3, 160.0, 100.0, 1010);
  auto start_drag = engine.on_touch(touch_event::move, 2, 180.0, 100.0, 1030);
  ASSERT_EQ(start_drag.size(), 3u);
  EXPECT_EQ(start_drag[1].button, touch_mouse_button_e::left);
  EXPECT_TRUE(start_drag[1].button_down);
  EXPECT_TRUE(engine.is_left_button_held());

  auto cancel = engine.on_touch(touch_event::cancel_all, 0, 0.0, 0.0, 1040);
  ASSERT_EQ(cancel.size(), 1u);
  EXPECT_EQ(cancel[0].type, touch_action_type_e::mouse_button);
  EXPECT_FALSE(cancel[0].button_down);
  EXPECT_FALSE(engine.is_left_button_held());
  EXPECT_EQ(engine.active_pointer_count(), 0u);
}

TEST(MacosTouchInputTest, PenTiltToAxesMath) {
  const auto unknown = pen_tilt_to_axes(0xFF, 0xFFFF);
  EXPECT_FALSE(unknown.valid);

  const auto upright = pen_tilt_to_axes(0, 0);
  EXPECT_TRUE(upright.valid);
  EXPECT_NEAR(upright.tilt_x, 0.0, 1e-6);
  EXPECT_NEAR(upright.tilt_y, 0.0, 1e-6);

  const auto tilted_x = pen_tilt_to_axes(90, 0);
  EXPECT_TRUE(tilted_x.valid);
  EXPECT_NEAR(tilted_x.tilt_x, 1.0, 1e-6);
  EXPECT_NEAR(tilted_x.tilt_y, 0.0, 1e-6);

  const auto tilted_y = pen_tilt_to_axes(30, 90);
  EXPECT_TRUE(tilted_y.valid);
  EXPECT_NEAR(tilted_y.tilt_x, 0.0, 1e-6);
  EXPECT_NEAR(tilted_y.tilt_y, 0.5, 1e-6);

  // Unknown rotation (0xFFFF) maps tilt magnitude onto +Y axis.
  const auto unknown_rot = pen_tilt_to_axes(30, 0xFFFF);
  EXPECT_TRUE(unknown_rot.valid);
  EXPECT_NEAR(unknown_rot.tilt_x, 0.0, 1e-6);
  EXPECT_NEAR(unknown_rot.tilt_y, 0.5, 1e-6);

  // Tilt > 90 clamps to 90 deg and rotation >= 360 wraps modulo 360.
  const auto clamped = pen_tilt_to_axes(120, 360);
  EXPECT_TRUE(clamped.valid);
  EXPECT_NEAR(clamped.tilt_x, 1.0, 1e-6);
  EXPECT_NEAR(clamped.tilt_y, 0.0, 1e-6);
}

TEST(MacosTouchInputTest, NaNAndInfCoordinatesNeverTriggerInfiniteMomentum) {
  touch_engine_t engine;
  const double qnan = std::numeric_limits<double>::quiet_NaN();
  const double pos_inf = std::numeric_limits<double>::infinity();

  // NaN / Inf on down must be ignored without creating stuck pointers.
  EXPECT_TRUE(engine.on_touch(touch_event::down, 1, qnan, 100.0, 1000).empty());
  EXPECT_EQ(engine.active_pointer_count(), 0u);
  EXPECT_TRUE(engine.on_touch(touch_event::down, 1, 100.0, pos_inf, 1010).empty());
  EXPECT_EQ(engine.active_pointer_count(), 0u);

  // Valid scroll followed by NaN/Inf moves and NaN up must cleanly end and never leave NaN momentum.
  engine.on_touch(touch_event::down, 2, 300.0, 400.0, 2000);
  auto m1 = engine.on_touch(touch_event::move, 2, 300.0, 360.0, 2016);
  ASSERT_FALSE(m1.empty());
  EXPECT_TRUE(engine.on_touch(touch_event::move, 2, qnan, 320.0, 2032).empty());
  EXPECT_TRUE(engine.on_touch(touch_event::move, 2, 300.0, pos_inf, 2048).empty());

  auto up = engine.on_touch(touch_event::up, 2, qnan, qnan, 2056);
  ASSERT_EQ(up.size(), 1u);
  EXPECT_EQ(up[0].type, touch_action_type_e::scroll);
  EXPECT_EQ(up[0].phase, scroll_phase::ended);
  EXPECT_EQ(engine.active_pointer_count(), 0u);

  // If momentum became active from the valid first sample, it must decay finitely and terminate.
  std::int64_t t = 2056;
  for (int i = 0; i < 400 && engine.is_momentum_active(); ++i) {
    t += 8;
    auto ticks = engine.on_tick(t);
    for (const auto &a : ticks) {
      EXPECT_TRUE(std::isfinite(a.x));
      EXPECT_TRUE(std::isfinite(a.y));
    }
  }
  EXPECT_FALSE(engine.is_momentum_active());
}

TEST(MacosTouchInputTest, UnknownPointerUpIsIgnored) {
  touch_engine_t engine;

  engine.on_touch(touch_event::down, 1, 200.0, 200.0, 1000, /*direct_drag_hit=*/true);
  // Spurious UP for unknown pointer must not emit a click or cancel pointer 1.
  EXPECT_TRUE(engine.on_touch(touch_event::up, 99, 50.0, 50.0, 1020).empty());
  EXPECT_EQ(engine.active_pointer_count(), 1u);

  auto drag_start = engine.on_touch(touch_event::move, 1, 230.0, 200.0, 1036);
  ASSERT_EQ(drag_start.size(), 3u);
  EXPECT_TRUE(engine.is_left_button_held());

  // Spurious UP during active drag must not release the left mouse button.
  EXPECT_TRUE(engine.on_touch(touch_event::up, 77, 230.0, 200.0, 1050).empty());
  EXPECT_TRUE(engine.is_left_button_held());
  EXPECT_EQ(engine.active_pointer_count(), 1u);

  auto real_up = engine.on_touch(touch_event::up, 1, 240.0, 200.0, 1070);
  ASSERT_EQ(real_up.size(), 1u);
  EXPECT_EQ(real_up[0].type, touch_action_type_e::mouse_button);
  EXPECT_FALSE(real_up[0].button_down);
  EXPECT_FALSE(engine.is_left_button_held());
}

TEST(MacosTouchInputTest, DragActionFlagTransitionsCorrectly) {
  touch_engine_t engine;

  // Single-finger direct drag: move before button_down must have dragged=false; move after must have dragged=true.
  engine.on_touch(touch_event::down, 1, 100.0, 20.0, 1000, /*direct_drag_hit=*/true);
  auto s_start = engine.on_touch(touch_event::move, 1, 130.0, 25.0, 1016);
  ASSERT_EQ(s_start.size(), 3u);
  EXPECT_EQ(s_start[0].type, touch_action_type_e::move_cursor);
  EXPECT_FALSE(s_start[0].dragged);
  EXPECT_EQ(s_start[1].type, touch_action_type_e::mouse_button);
  EXPECT_TRUE(s_start[1].button_down);
  EXPECT_EQ(s_start[2].type, touch_action_type_e::move_cursor);
  EXPECT_TRUE(s_start[2].dragged);

  auto s_cont = engine.on_touch(touch_event::move, 1, 150.0, 30.0, 1032);
  ASSERT_EQ(s_cont.size(), 1u);
  EXPECT_TRUE(s_cont[0].dragged);
  engine.on_touch(touch_event::up, 1, 150.0, 30.0, 1050);

  // Three-finger drag: same dragged transition invariant.
  engine.on_touch(touch_event::down, 10, 100.0, 100.0, 2000);
  engine.on_touch(touch_event::down, 11, 130.0, 100.0, 2005);
  engine.on_touch(touch_event::down, 12, 160.0, 100.0, 2010);
  auto t_start = engine.on_touch(touch_event::move, 11, 180.0, 100.0, 2026);
  ASSERT_EQ(t_start.size(), 3u);
  EXPECT_FALSE(t_start[0].dragged);
  EXPECT_TRUE(t_start[1].button_down);
  EXPECT_TRUE(t_start[2].dragged);
  engine.on_touch(touch_event::cancel_all, 0, 0.0, 0.0, 2040);
}

TEST(MacosTouchInputTest, TwoFingerScrollStaggeredLiftAndThirdFingerJoin) {
  // Case 1: Quick staggered lift preserves momentum once both fingers lift, without spinning timer in between.
  {
    touch_engine_t engine;
    engine.on_touch(touch_event::down, 1, 200.0, 300.0, 1000);
    engine.on_touch(touch_event::down, 2, 260.0, 300.0, 1005);
    engine.on_touch(touch_event::move, 1, 200.0, 260.0, 1020);
    engine.on_touch(touch_event::move, 2, 260.0, 260.0, 1025);
    engine.on_touch(touch_event::move, 1, 200.0, 220.0, 1036);
    engine.on_touch(touch_event::move, 2, 260.0, 220.0, 1040);

    auto up1 = engine.on_touch(touch_event::up, 1, 200.0, 220.0, 1045);
    ASSERT_EQ(up1.size(), 1u);
    EXPECT_EQ(up1[0].phase, scroll_phase::ended);
    EXPECT_FALSE(engine.needs_timer());  // Finger 2 is still down.

    auto up2 = engine.on_touch(touch_event::up, 2, 260.0, 220.0, 1065);
    EXPECT_TRUE(up2.empty());
    EXPECT_TRUE(engine.is_momentum_active());
    EXPECT_TRUE(engine.needs_timer());
    auto tick = engine.on_tick(1073);
    ASSERT_EQ(tick.size(), 1u);
    EXPECT_EQ(tick[0].momentum, momentum_phase::begin);
  }

  // Case 2: Slow staggered lift (> velocity_stale_ms) discards stale momentum.
  {
    touch_engine_t engine;
    engine.on_touch(touch_event::down, 1, 200.0, 300.0, 1000);
    engine.on_touch(touch_event::down, 2, 260.0, 300.0, 1005);
    engine.on_touch(touch_event::move, 1, 200.0, 240.0, 1020);
    engine.on_touch(touch_event::move, 2, 260.0, 240.0, 1025);

    engine.on_touch(touch_event::up, 1, 200.0, 240.0, 1030);
    EXPECT_FALSE(engine.needs_timer());
    engine.on_touch(touch_event::up, 2, 260.0, 240.0, 1500);
    EXPECT_FALSE(engine.is_momentum_active());
    EXPECT_FALSE(engine.needs_timer());
  }

  // Case 3: Third finger added during two-finger scroll cleanly ends scroll without centroid jump.
  {
    touch_engine_t engine;
    engine.on_touch(touch_event::down, 1, 200.0, 300.0, 1000);
    engine.on_touch(touch_event::down, 2, 240.0, 300.0, 1005);
    auto began = engine.on_touch(touch_event::move, 1, 200.0, 260.0, 1020);
    ASSERT_GE(began.size(), 2u);
    EXPECT_EQ(began[1].phase, scroll_phase::began);

    auto third = engine.on_touch(touch_event::down, 3, 900.0, 900.0, 1030);
    ASSERT_EQ(third.size(), 1u);
    EXPECT_EQ(third[0].type, touch_action_type_e::scroll);
    EXPECT_EQ(third[0].phase, scroll_phase::ended);
    EXPECT_FALSE(engine.is_momentum_active());

    // Subsequent moves while fingers remain down emit no scroll jump.
    EXPECT_TRUE(engine.on_touch(touch_event::move, 3, 950.0, 950.0, 1046).empty());
  }
}

TEST(MacosTouchInputTest, SingleFingerCancelAndEngineReset) {
  touch_engine_t engine;

  // Single-finger cancel during scroll emits scroll_phase::cancelled.
  engine.on_touch(touch_event::down, 1, 300.0, 300.0, 1000);
  engine.on_touch(touch_event::move, 1, 300.0, 260.0, 1016);
  auto cancelled = engine.on_touch(touch_event::cancel, 1, 300.0, 260.0, 1030);
  ASSERT_EQ(cancelled.size(), 1u);
  EXPECT_EQ(cancelled[0].type, touch_action_type_e::scroll);
  EXPECT_EQ(cancelled[0].phase, scroll_phase::cancelled);
  EXPECT_EQ(engine.active_pointer_count(), 0u);
  EXPECT_FALSE(engine.is_momentum_active());

  // Engine reset during active drag releases left button and clears state.
  engine.on_touch(touch_event::down, 2, 100.0, 20.0, 2000, /*direct_drag_hit=*/true);
  engine.on_touch(touch_event::move, 2, 140.0, 20.0, 2016);
  ASSERT_TRUE(engine.is_left_button_held());
  auto reset_actions = engine.reset();
  ASSERT_EQ(reset_actions.size(), 1u);
  EXPECT_EQ(reset_actions[0].type, touch_action_type_e::mouse_button);
  EXPECT_FALSE(reset_actions[0].button_down);
  EXPECT_FALSE(engine.is_left_button_held());
  EXPECT_EQ(engine.active_pointer_count(), 0u);
}

TEST(MacosTouchInputTest, CapsLockResetSuppressesStrayDisconnectSwitch) {
  caps_lock_state_t caps {};
  const auto t0 = std::chrono::steady_clock::now();
  const auto down_act = caps.handle_key(/*release=*/false, /*system_locked=*/false, t0);
  EXPECT_EQ(down_act.effect, caps_lock_effect_e::schedule_long_press);

  // Simulate session disconnect calling reset() before synthetic key-up.
  caps.reset();
  const auto up_act = caps.handle_key(/*release=*/true, /*system_locked=*/false, t0 + std::chrono::milliseconds(50));
  EXPECT_EQ(up_act.effect, caps_lock_effect_e::none);

  // Pending long-press timer for old generation is also ignored.
  const auto timeout_act = caps.handle_long_press_timeout(
    down_act.generation,
    /*system_locked=*/false,
    t0 + std::chrono::milliseconds(500)
  );
  EXPECT_EQ(timeout_act.effect, caps_lock_effect_e::none);
}

#endif
