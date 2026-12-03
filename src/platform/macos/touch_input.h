/**
 * @file src/platform/macos/touch_input.h
 * @brief Pure C++ iOS-style touch gesture state machine, scroll momentum physics,
 *        and stylus tilt math for macOS input injection.
 *
 * Zero Objective-C / AppKit dependencies so the full state machine can be
 * exhaustively unit-tested without touching the host WindowServer.
 */
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace platf::macos {

  // Matches Limelight.h LI_TOUCH_EVENT_* values.
  namespace touch_event {
    inline constexpr std::uint8_t hover = 0x00;
    inline constexpr std::uint8_t down = 0x01;
    inline constexpr std::uint8_t up = 0x02;
    inline constexpr std::uint8_t move = 0x03;
    inline constexpr std::uint8_t cancel = 0x04;
    inline constexpr std::uint8_t button_only = 0x05;
    inline constexpr std::uint8_t hover_leave = 0x06;
    inline constexpr std::uint8_t cancel_all = 0x07;
  }  // namespace touch_event

  // Matches CGScrollPhase values in <CoreGraphics/CGEventTypes.h>.
  namespace scroll_phase {
    inline constexpr std::uint32_t none = 0;
    inline constexpr std::uint32_t began = 1;
    inline constexpr std::uint32_t changed = 2;
    inline constexpr std::uint32_t ended = 4;
    inline constexpr std::uint32_t cancelled = 8;
  }  // namespace scroll_phase

  // Matches CGMomentumScrollPhase values in <CoreGraphics/CGEventTypes.h>.
  namespace momentum_phase {
    inline constexpr std::uint32_t none = 0;
    inline constexpr std::uint32_t begin = 1;
    inline constexpr std::uint32_t continue_ = 2;
    inline constexpr std::uint32_t end = 3;
  }  // namespace momentum_phase

  enum class touch_mouse_button_e : std::uint8_t {
    left = 1,
    right = 3,
  };

  enum class touch_action_type_e : std::uint8_t {
    move_cursor,
    mouse_button,
    scroll,
  };

  struct touch_action_t {
    touch_action_type_e type {touch_action_type_e::move_cursor};
    double x {0.0};
    double y {0.0};
    bool dragged {false};
    touch_mouse_button_e button {touch_mouse_button_e::left};
    bool button_down {false};
    int click_count {1};
    std::int32_t scroll_dx {0};
    std::int32_t scroll_dy {0};
    std::uint32_t phase {scroll_phase::none};
    std::uint32_t momentum {momentum_phase::none};
  };

  struct touch_config_t {
    double move_threshold_pt {7.0};
    double three_finger_drag_threshold_pt {10.0};
    double double_tap_radius_pt {28.0};
    double axis_lock_ratio {2.2};
    double axis_unlock_pt {28.0};
    std::int64_t double_tap_window_ms {320};
    std::int64_t long_press_ms {460};
    std::int64_t two_finger_tap_ms {300};
    std::int64_t velocity_window_ms {80};
    std::int64_t velocity_stale_ms {85};
    double min_flick_speed_pt_per_ms {0.14};
    double max_flick_speed_pt_per_ms {4.5};
    double stop_speed_pt_per_ms {0.025};
    // Close to iOS UIScrollViewDecelerationRateNormal (0.998 / ms).
    double momentum_decay_per_ms {0.9978};
  };

  struct pen_tilt_axes_t {
    double tilt_x {0.0};
    double tilt_y {0.0};
    bool valid {false};
  };

  /**
   * @brief Converts Moonlight pen tilt (0..90 deg from vertical) and rotation
   *        (0..359 deg) into normalized macOS CGEvent tiltX/tiltY in [-1, 1].
   */
  inline pen_tilt_axes_t pen_tilt_to_axes(std::uint8_t tilt_deg, std::uint16_t rotation_deg) {
    constexpr std::uint8_t kTiltUnknown = 0xFF;
    constexpr std::uint16_t kRotUnknown = 0xFFFF;
    if (tilt_deg == kTiltUnknown) {
      return {};
    }
    const double clamped_tilt = std::clamp(static_cast<double>(tilt_deg), 0.0, 90.0);
    constexpr double kDegToRad = 3.14159265358979323846 / 180.0;
    const double mag = std::sin(clamped_tilt * kDegToRad);
    if (rotation_deg == kRotUnknown) {
      return {0.0, std::clamp(mag, -1.0, 1.0), true};
    }
    const double rot_rad = static_cast<double>(rotation_deg % 360) * kDegToRad;
    return {
      std::clamp(mag * std::cos(rot_rad), -1.0, 1.0),
      std::clamp(mag * std::sin(rot_rad), -1.0, 1.0),
      true,
    };
  }

  /**
   * @brief Translates raw multi-touch streams into macOS-native mouse/scroll actions
   *        with iOS-style single-finger inertial scrolling, elastic phase signaling,
   *        instant momentum braking, smart drag, double-tap-drag, and multi-finger gestures.
   */
  class touch_engine_t {
  public:
    explicit touch_engine_t(touch_config_t config = {}):
        config_ {config} {
    }

    /**
     * @brief Processes one touch contact update in display logical coordinates.
     * @param event_type LI_TOUCH_EVENT_* value.
     * @param pointer_id Contact identifier.
     * @param x Logical display X coordinate.
     * @param y Logical display Y coordinate.
     * @param now_ms Monotonic timestamp in milliseconds.
     * @param direct_drag_hit True if host accessibility detected a draggable control
     *        (window titlebar, slider, scrollbar, splitter) under the initial touch.
     */
    std::vector<touch_action_t> on_touch(
      std::uint8_t event_type,
      std::uint32_t pointer_id,
      double x,
      double y,
      std::int64_t now_ms,
      bool direct_drag_hit = false
    ) {
      std::vector<touch_action_t> actions;

      if (event_type == touch_event::cancel_all) {
        cancel_all_internal(actions);
        return actions;
      }

      if (event_type == touch_event::hover || event_type == touch_event::hover_leave ||
          event_type == touch_event::button_only) {
        return actions;
      }

      if (event_type == touch_event::cancel) {
        pointers_.erase(pointer_id);
        if (pointers_.empty()) {
          cancel_all_internal(actions);
        } else {
          abort_active_gesture(actions, /*cancelled=*/true);
          state_ = state_e::wait_all_up;
        }
        return actions;
      }

      if (event_type == touch_event::down) {
        if (!std::isfinite(x) || !std::isfinite(y)) {
          return actions;
        }
        handle_down(pointer_id, x, y, now_ms, direct_drag_hit, actions);
      } else if (event_type == touch_event::move) {
        if (!std::isfinite(x) || !std::isfinite(y)) {
          return actions;
        }
        handle_move(pointer_id, x, y, now_ms, actions);
      } else if (event_type == touch_event::up) {
        handle_up(pointer_id, x, y, now_ms, actions);
      }

      return actions;
    }

    /**
     * @brief Advances timers for long-press right-click and inertial scroll deceleration.
     */
    std::vector<touch_action_t> on_tick(std::int64_t now_ms) {
      std::vector<touch_action_t> actions;

      if (state_ == state_e::single_pending && !braked_momentum_ &&
          (now_ms - single_down_ms_) >= config_.long_press_ms) {
        state_ = state_e::single_long_press_consumed;
        emit_move(actions, single_curr_x_, single_curr_y_, false);
        emit_button(actions, touch_mouse_button_e::right, true, 1);
        emit_button(actions, touch_mouse_button_e::right, false, 1);
        last_tap_count_ = 0;
        return actions;
      }

      if (momentum_active_ && pointers_.empty()) {
        if (!std::isfinite(momentum_vx_) || !std::isfinite(momentum_vy_) ||
            !std::isfinite(momentum_rem_x_) || !std::isfinite(momentum_rem_y_)) {
          if (momentum_started_) {
            emit_scroll(actions, 0, 0, scroll_phase::none, momentum_phase::end);
          }
          clear_momentum();
          return actions;
        }

        const std::int64_t raw_dt = now_ms - last_momentum_ms_;
        if (raw_dt <= 0) {
          return actions;
        }
        const double dt = static_cast<double>(std::clamp<std::int64_t>(raw_dt, 1, 50));
        last_momentum_ms_ = now_ms;

        momentum_rem_x_ += momentum_vx_ * dt;
        momentum_rem_y_ += momentum_vy_ * dt;
        if (!std::isfinite(momentum_rem_x_) || !std::isfinite(momentum_rem_y_)) {
          if (momentum_started_) {
            emit_scroll(actions, 0, 0, scroll_phase::none, momentum_phase::end);
          }
          clear_momentum();
          return actions;
        }

        const auto ix = static_cast<std::int32_t>(std::trunc(momentum_rem_x_));
        const auto iy = static_cast<std::int32_t>(std::trunc(momentum_rem_y_));
        momentum_rem_x_ -= static_cast<double>(ix);
        momentum_rem_y_ -= static_cast<double>(iy);

        const double decay = std::pow(config_.momentum_decay_per_ms, dt);
        momentum_vx_ *= decay;
        momentum_vy_ *= decay;

        const double speed = std::hypot(momentum_vx_, momentum_vy_);
        if (ix != 0 || iy != 0) {
          const auto mphase = momentum_started_ ? momentum_phase::continue_ : momentum_phase::begin;
          momentum_started_ = true;
          emit_scroll(actions, ix, iy, scroll_phase::none, mphase);
        }

        if (!std::isfinite(speed) || speed < config_.stop_speed_pt_per_ms) {
          if (momentum_started_) {
            emit_scroll(actions, 0, 0, scroll_phase::none, momentum_phase::end);
          }
          clear_momentum();
        }
      }

      return actions;
    }

    /**
     * @brief Returns true when the host should run a periodic tick timer.
     */
    bool needs_timer() const {
      return (momentum_active_ && pointers_.empty()) ||
             (state_ == state_e::single_pending && !braked_momentum_);
    }

    bool is_momentum_active() const {
      return momentum_active_;
    }

    bool is_left_button_held() const {
      return left_held_;
    }

    std::size_t active_pointer_count() const {
      return pointers_.size();
    }

    std::vector<touch_action_t> reset() {
      std::vector<touch_action_t> actions;
      cancel_all_internal(actions);
      last_tap_count_ = 0;
      last_tap_ms_ = 0;
      return actions;
    }

  private:
    enum class state_e : std::uint8_t {
      idle,
      single_pending,
      single_drag,
      single_scroll,
      single_long_press_consumed,
      two_finger_pending,
      two_finger_scroll,
      three_finger_pending,
      three_finger_drag,
      wait_all_up,
    };

    enum class axis_lock_e : std::uint8_t {
      none,
      vertical,
      horizontal,
      free,
    };

    struct pointer_t {
      double x {0.0};
      double y {0.0};
    };

    struct vel_sample_t {
      double dx {0.0};
      double dy {0.0};
      std::int64_t time_ms {0};
    };

    static void emit_move(std::vector<touch_action_t> &out, double x, double y, bool dragged = false) {
      touch_action_t a {};
      a.type = touch_action_type_e::move_cursor;
      a.x = x;
      a.y = y;
      a.dragged = dragged;
      out.push_back(a);
    }

    static void emit_button(
      std::vector<touch_action_t> &out,
      touch_mouse_button_e btn,
      bool down,
      int clicks
    ) {
      touch_action_t a {};
      a.type = touch_action_type_e::mouse_button;
      a.button = btn;
      a.button_down = down;
      a.click_count = clicks;
      out.push_back(a);
    }

    static void emit_scroll(
      std::vector<touch_action_t> &out,
      std::int32_t dx,
      std::int32_t dy,
      std::uint32_t phase,
      std::uint32_t mphase
    ) {
      touch_action_t a {};
      a.type = touch_action_type_e::scroll;
      a.scroll_dx = dx;
      a.scroll_dy = dy;
      a.phase = phase;
      a.momentum = mphase;
      out.push_back(a);
    }

    void clear_momentum() {
      momentum_active_ = false;
      momentum_started_ = false;
      momentum_vx_ = 0.0;
      momentum_vy_ = 0.0;
      momentum_rem_x_ = 0.0;
      momentum_rem_y_ = 0.0;
      last_momentum_ms_ = 0;
    }

    void clear_velocity_samples() {
      vel_count_ = 0;
      vel_head_ = 0;
      last_scroll_move_ms_ = 0;
    }

    void push_velocity_sample(double dx, double dy, std::int64_t now_ms) {
      vel_samples_[vel_head_] = vel_sample_t {dx, dy, now_ms};
      vel_head_ = (vel_head_ + 1) % vel_samples_.size();
      if (vel_count_ < vel_samples_.size()) {
        ++vel_count_;
      }
      last_scroll_move_ms_ = now_ms;
    }

    void compute_flick_velocity(std::int64_t now_ms, double &out_vx, double &out_vy) const {
      out_vx = 0.0;
      out_vy = 0.0;
      if (vel_count_ == 0 || (now_ms - last_scroll_move_ms_) > config_.velocity_stale_ms) {
        return;
      }

      double sum_dx = 0.0;
      double sum_dy = 0.0;
      std::int64_t earliest_ms = now_ms;
      std::int64_t latest_ms = 0;
      std::size_t used = 0;

      for (std::size_t i = 0; i < vel_count_; ++i) {
        const std::size_t idx = (vel_head_ + vel_samples_.size() - 1 - i) % vel_samples_.size();
        const auto &s = vel_samples_[idx];
        if ((now_ms - s.time_ms) > config_.velocity_window_ms) {
          break;
        }
        if (!std::isfinite(s.dx) || !std::isfinite(s.dy)) {
          continue;
        }
        sum_dx += s.dx;
        sum_dy += s.dy;
        earliest_ms = std::min(earliest_ms, s.time_ms);
        latest_ms = std::max(latest_ms, s.time_ms);
        ++used;
      }

      if (used == 0) {
        return;
      }

      // Use elapsed span across the recent window (floor 16ms so single-frame spikes don't explode).
      const double span_ms = static_cast<double>(std::max<std::int64_t>(16, std::max(now_ms - earliest_ms, latest_ms - earliest_ms)));
      double vx = sum_dx / span_ms;
      double vy = sum_dy / span_ms;

      const double speed = std::hypot(vx, vy);
      if (!std::isfinite(speed) || speed < config_.min_flick_speed_pt_per_ms) {
        return;
      }
      if (speed > config_.max_flick_speed_pt_per_ms) {
        const double scale = config_.max_flick_speed_pt_per_ms / speed;
        vx *= scale;
        vy *= scale;
      }
      if (!std::isfinite(vx) || !std::isfinite(vy)) {
        return;
      }
      out_vx = vx;
      out_vy = vy;
    }

    void centroid(double &cx, double &cy) const {
      cx = 0.0;
      cy = 0.0;
      if (pointers_.empty()) {
        return;
      }
      for (const auto &[id, pt] : pointers_) {
        cx += pt.x;
        cy += pt.y;
      }
      const double inv = 1.0 / static_cast<double>(pointers_.size());
      cx *= inv;
      cy *= inv;
    }

    void apply_axis_lock(double raw_dx, double raw_dy, double &out_dx, double &out_dy) {
      if (axis_lock_ == axis_lock_e::none) {
        const double ax = std::abs(raw_dx);
        const double ay = std::abs(raw_dy);
        if (ay >= config_.axis_lock_ratio * ax && ay > 0.5) {
          axis_lock_ = axis_lock_e::vertical;
        } else if (ax >= config_.axis_lock_ratio * ay && ax > 0.5) {
          axis_lock_ = axis_lock_e::horizontal;
        } else {
          axis_lock_ = axis_lock_e::free;
        }
        off_axis_accum_ = 0.0;
      }

      if (axis_lock_ == axis_lock_e::vertical) {
        off_axis_accum_ += std::abs(raw_dx);
        if (off_axis_accum_ >= config_.axis_unlock_pt) {
          axis_lock_ = axis_lock_e::free;
          out_dx = raw_dx;
          out_dy = raw_dy;
        } else {
          out_dx = 0.0;
          out_dy = raw_dy;
        }
      } else if (axis_lock_ == axis_lock_e::horizontal) {
        off_axis_accum_ += std::abs(raw_dy);
        if (off_axis_accum_ >= config_.axis_unlock_pt) {
          axis_lock_ = axis_lock_e::free;
          out_dx = raw_dx;
          out_dy = raw_dy;
        } else {
          out_dx = raw_dx;
          out_dy = 0.0;
        }
      } else {
        out_dx = raw_dx;
        out_dy = raw_dy;
      }
    }

    void begin_scroll(
      double anchor_x,
      double anchor_y,
      double initial_dx,
      double initial_dy,
      std::int64_t now_ms,
      std::vector<touch_action_t> &actions
    ) {
      axis_lock_ = axis_lock_e::none;
      off_axis_accum_ = 0.0;
      scroll_rem_x_ = 0.0;
      scroll_rem_y_ = 0.0;
      clear_velocity_samples();

      double dx = 0.0;
      double dy = 0.0;
      apply_axis_lock(initial_dx, initial_dy, dx, dy);

      scroll_rem_x_ += dx;
      scroll_rem_y_ += dy;
      const auto ix = static_cast<std::int32_t>(std::trunc(scroll_rem_x_));
      const auto iy = static_cast<std::int32_t>(std::trunc(scroll_rem_y_));
      scroll_rem_x_ -= static_cast<double>(ix);
      scroll_rem_y_ -= static_cast<double>(iy);

      emit_move(actions, anchor_x, anchor_y);
      emit_scroll(actions, ix, iy, scroll_phase::began, momentum_phase::none);
      push_velocity_sample(dx, dy, now_ms);
    }

    void continue_scroll(
      double raw_dx,
      double raw_dy,
      std::int64_t now_ms,
      std::vector<touch_action_t> &actions
    ) {
      double dx = 0.0;
      double dy = 0.0;
      apply_axis_lock(raw_dx, raw_dy, dx, dy);

      scroll_rem_x_ += dx;
      scroll_rem_y_ += dy;
      const auto ix = static_cast<std::int32_t>(std::trunc(scroll_rem_x_));
      const auto iy = static_cast<std::int32_t>(std::trunc(scroll_rem_y_));
      scroll_rem_x_ -= static_cast<double>(ix);
      scroll_rem_y_ -= static_cast<double>(iy);

      if (ix != 0 || iy != 0) {
        emit_scroll(actions, ix, iy, scroll_phase::changed, momentum_phase::none);
      }
      push_velocity_sample(dx, dy, now_ms);
    }

    void finish_scroll(std::int64_t now_ms, bool allow_momentum, std::vector<touch_action_t> &actions) {
      emit_scroll(actions, 0, 0, scroll_phase::ended, momentum_phase::none);
      if (allow_momentum) {
        double vx = 0.0;
        double vy = 0.0;
        compute_flick_velocity(now_ms, vx, vy);
        if (vx != 0.0 || vy != 0.0) {
          momentum_active_ = true;
          momentum_started_ = false;
          momentum_vx_ = vx;
          momentum_vy_ = vy;
          momentum_rem_x_ = 0.0;
          momentum_rem_y_ = 0.0;
          last_momentum_ms_ = now_ms;
        }
      }
      clear_velocity_samples();
    }

    void abort_active_gesture(std::vector<touch_action_t> &actions, bool cancelled) {
      if (left_held_) {
        left_held_ = false;
        emit_button(actions, touch_mouse_button_e::left, false, 1);
      }
      if (state_ == state_e::single_scroll || state_ == state_e::two_finger_scroll) {
        emit_scroll(
          actions,
          0,
          0,
          cancelled ? scroll_phase::cancelled : scroll_phase::ended,
          momentum_phase::none
        );
        clear_velocity_samples();
      }
    }

    void cancel_all_internal(std::vector<touch_action_t> &actions) {
      abort_active_gesture(actions, /*cancelled=*/true);
      if (momentum_active_) {
        if (momentum_started_) {
          emit_scroll(actions, 0, 0, scroll_phase::none, momentum_phase::end);
        }
        clear_momentum();
      }
      pointers_.clear();
      state_ = state_e::idle;
      braked_momentum_ = false;
      direct_drag_hit_ = false;
      double_tap_candidate_ = false;
    }

    void handle_down(
      std::uint32_t pointer_id,
      double x,
      double y,
      std::int64_t now_ms,
      bool direct_drag_hit,
      std::vector<touch_action_t> &actions
    ) {
      const bool was_empty = pointers_.empty();
      pointers_[pointer_id] = pointer_t {x, y};

      if (was_empty) {
        braked_momentum_ = false;
        if (momentum_active_) {
          if (momentum_started_) {
            emit_scroll(actions, 0, 0, scroll_phase::none, momentum_phase::end);
          }
          clear_momentum();
          braked_momentum_ = true;
        }

        state_ = state_e::single_pending;
        primary_pointer_id_ = pointer_id;
        single_down_x_ = x;
        single_down_y_ = y;
        single_curr_x_ = x;
        single_curr_y_ = y;
        single_down_ms_ = now_ms;
        direct_drag_hit_ = direct_drag_hit;

        const bool within_double =
          !braked_momentum_ &&
          last_tap_count_ > 0 &&
          (now_ms - last_tap_ms_) <= config_.double_tap_window_ms &&
          std::hypot(x - last_tap_x_, y - last_tap_y_) <= config_.double_tap_radius_pt;
        double_tap_candidate_ = within_double;
        pending_click_count_ = within_double ? std::min(last_tap_count_ + 1, 3) : 1;
        return;
      }

      if (momentum_active_ && !was_empty) {
        if (momentum_started_) {
          emit_scroll(actions, 0, 0, scroll_phase::none, momentum_phase::end);
        }
        clear_momentum();
      }

      if (pointers_.size() == 2) {
        if (state_ == state_e::single_pending || state_ == state_e::single_scroll || state_ == state_e::single_drag) {
          abort_active_gesture(actions, /*cancelled=*/false);
          state_ = state_e::two_finger_pending;
          centroid(multi_start_x_, multi_start_y_);
          multi_last_x_ = multi_start_x_;
          multi_last_y_ = multi_start_y_;
          multi_down_ms_ = now_ms;
        }
        return;
      }

      if (pointers_.size() == 3) {
        if (state_ == state_e::single_pending || state_ == state_e::two_finger_pending) {
          abort_active_gesture(actions, /*cancelled=*/false);
          state_ = state_e::three_finger_pending;
          centroid(multi_start_x_, multi_start_y_);
          multi_last_x_ = multi_start_x_;
          multi_last_y_ = multi_start_y_;
          multi_down_ms_ = now_ms;
        } else if (state_ == state_e::two_finger_scroll) {
          abort_active_gesture(actions, /*cancelled=*/false);
          state_ = state_e::wait_all_up;
        }
        return;
      }

      // 4+ fingers: safely disengage any held drag/scroll and wait for release.
      abort_active_gesture(actions, /*cancelled=*/false);
      state_ = state_e::wait_all_up;
    }

    void handle_move(
      std::uint32_t pointer_id,
      double x,
      double y,
      std::int64_t now_ms,
      std::vector<touch_action_t> &actions
    ) {
      auto it = pointers_.find(pointer_id);
      if (it == pointers_.end()) {
        return;
      }
      it->second.x = x;
      it->second.y = y;

      switch (state_) {
        case state_e::single_pending: {
          if (pointer_id != primary_pointer_id_) {
            return;
          }
          single_curr_x_ = x;
          single_curr_y_ = y;
          const double dist = std::hypot(x - single_down_x_, y - single_down_y_);
          if (dist < config_.move_threshold_pt) {
            return;
          }
          if (direct_drag_hit_ || double_tap_candidate_) {
            state_ = state_e::single_drag;
            left_held_ = true;
            emit_move(actions, single_down_x_, single_down_y_, false);
            emit_button(actions, touch_mouse_button_e::left, true, 1);
            emit_move(actions, x, y, true);
          } else {
            state_ = state_e::single_scroll;
            begin_scroll(
              single_down_x_,
              single_down_y_,
              x - single_down_x_,
              y - single_down_y_,
              now_ms,
              actions
            );
            scroll_last_x_ = x;
            scroll_last_y_ = y;
          }
          break;
        }

        case state_e::single_drag: {
          if (pointer_id != primary_pointer_id_) {
            return;
          }
          single_curr_x_ = x;
          single_curr_y_ = y;
          emit_move(actions, x, y, true);
          break;
        }

        case state_e::single_scroll: {
          if (pointer_id != primary_pointer_id_) {
            return;
          }
          const double dx = x - scroll_last_x_;
          const double dy = y - scroll_last_y_;
          scroll_last_x_ = x;
          scroll_last_y_ = y;
          single_curr_x_ = x;
          single_curr_y_ = y;
          continue_scroll(dx, dy, now_ms, actions);
          break;
        }

        case state_e::two_finger_pending: {
          double cx = 0.0;
          double cy = 0.0;
          centroid(cx, cy);
          if (std::hypot(cx - multi_start_x_, cy - multi_start_y_) >= config_.move_threshold_pt) {
            state_ = state_e::two_finger_scroll;
            begin_scroll(
              multi_start_x_,
              multi_start_y_,
              cx - multi_start_x_,
              cy - multi_start_y_,
              now_ms,
              actions
            );
            multi_last_x_ = cx;
            multi_last_y_ = cy;
          }
          break;
        }

        case state_e::two_finger_scroll: {
          double cx = 0.0;
          double cy = 0.0;
          centroid(cx, cy);
          const double dx = cx - multi_last_x_;
          const double dy = cy - multi_last_y_;
          multi_last_x_ = cx;
          multi_last_y_ = cy;
          continue_scroll(dx, dy, now_ms, actions);
          break;
        }

        case state_e::three_finger_pending: {
          double cx = 0.0;
          double cy = 0.0;
          centroid(cx, cy);
          if (std::hypot(cx - multi_start_x_, cy - multi_start_y_) >= config_.three_finger_drag_threshold_pt) {
            state_ = state_e::three_finger_drag;
            left_held_ = true;
            emit_move(actions, multi_start_x_, multi_start_y_, false);
            emit_button(actions, touch_mouse_button_e::left, true, 1);
            emit_move(actions, cx, cy, true);
            multi_last_x_ = cx;
            multi_last_y_ = cy;
          }
          break;
        }

        case state_e::three_finger_drag: {
          double cx = 0.0;
          double cy = 0.0;
          centroid(cx, cy);
          multi_last_x_ = cx;
          multi_last_y_ = cy;
          emit_move(actions, cx, cy, true);
          break;
        }

        case state_e::idle:
        case state_e::single_long_press_consumed:
        case state_e::wait_all_up:
          if (momentum_active_ && !momentum_started_ && (now_ms - last_momentum_ms_) > config_.velocity_stale_ms) {
            clear_momentum();
          }
          break;
      }
    }

    void handle_up(
      std::uint32_t pointer_id,
      double x,
      double y,
      std::int64_t now_ms,
      std::vector<touch_action_t> &actions
    ) {
      auto it = pointers_.find(pointer_id);
      if (it == pointers_.end()) {
        return;
      }
      if (std::isfinite(x) && std::isfinite(y)) {
        it->second.x = x;
        it->second.y = y;
      } else {
        x = it->second.x;
        y = it->second.y;
      }
      pointers_.erase(it);

      switch (state_) {
        case state_e::single_pending: {
          if (braked_momentum_) {
            // Tapping a coasting list brakes scrolling without accidentally clicking an item.
            last_tap_count_ = 0;
          } else {
            emit_move(actions, x, y, false);
            emit_button(actions, touch_mouse_button_e::left, true, pending_click_count_);
            emit_button(actions, touch_mouse_button_e::left, false, pending_click_count_);
            last_tap_ms_ = now_ms;
            last_tap_x_ = x;
            last_tap_y_ = y;
            last_tap_count_ = pending_click_count_;
          }
          state_ = pointers_.empty() ? state_e::idle : state_e::wait_all_up;
          break;
        }

        case state_e::single_drag: {
          if (left_held_) {
            left_held_ = false;
            emit_button(actions, touch_mouse_button_e::left, false, 1);
          }
          last_tap_count_ = 0;
          state_ = pointers_.empty() ? state_e::idle : state_e::wait_all_up;
          break;
        }

        case state_e::single_scroll: {
          finish_scroll(now_ms, /*allow_momentum=*/true, actions);
          last_tap_count_ = 0;
          state_ = pointers_.empty() ? state_e::idle : state_e::wait_all_up;
          break;
        }

        case state_e::two_finger_pending: {
          if ((now_ms - multi_down_ms_) <= config_.two_finger_tap_ms) {
            emit_move(actions, multi_start_x_, multi_start_y_, false);
            emit_button(actions, touch_mouse_button_e::right, true, 1);
            emit_button(actions, touch_mouse_button_e::right, false, 1);
          }
          last_tap_count_ = 0;
          state_ = pointers_.empty() ? state_e::idle : state_e::wait_all_up;
          break;
        }

        case state_e::two_finger_scroll: {
          finish_scroll(now_ms, /*allow_momentum=*/true, actions);
          last_tap_count_ = 0;
          state_ = pointers_.empty() ? state_e::idle : state_e::wait_all_up;
          break;
        }

        case state_e::three_finger_drag: {
          if (left_held_) {
            left_held_ = false;
            emit_button(actions, touch_mouse_button_e::left, false, 1);
          }
          last_tap_count_ = 0;
          state_ = pointers_.empty() ? state_e::idle : state_e::wait_all_up;
          break;
        }

        case state_e::three_finger_pending:
        case state_e::single_long_press_consumed:
        case state_e::wait_all_up:
        case state_e::idle: {
          if (pointers_.empty()) {
            state_ = state_e::idle;
            if (momentum_active_ && !momentum_started_) {
              if ((now_ms - last_momentum_ms_) > config_.velocity_stale_ms) {
                clear_momentum();
              } else {
                last_momentum_ms_ = now_ms;
              }
            }
          } else {
            state_ = state_e::wait_all_up;
          }
          break;
        }
      }
    }

    touch_config_t config_ {};
    state_e state_ {state_e::idle};
    std::unordered_map<std::uint32_t, pointer_t> pointers_;

    std::uint32_t primary_pointer_id_ {0};
    double single_down_x_ {0.0};
    double single_down_y_ {0.0};
    double single_curr_x_ {0.0};
    double single_curr_y_ {0.0};
    std::int64_t single_down_ms_ {0};
    bool direct_drag_hit_ {false};
    bool double_tap_candidate_ {false};
    bool braked_momentum_ {false};
    int pending_click_count_ {1};
    bool left_held_ {false};

    double last_tap_x_ {0.0};
    double last_tap_y_ {0.0};
    std::int64_t last_tap_ms_ {0};
    int last_tap_count_ {0};

    double scroll_last_x_ {0.0};
    double scroll_last_y_ {0.0};
    double scroll_rem_x_ {0.0};
    double scroll_rem_y_ {0.0};
    axis_lock_e axis_lock_ {axis_lock_e::none};
    double off_axis_accum_ {0.0};

    double multi_start_x_ {0.0};
    double multi_start_y_ {0.0};
    double multi_last_x_ {0.0};
    double multi_last_y_ {0.0};
    std::int64_t multi_down_ms_ {0};

    std::array<vel_sample_t, 8> vel_samples_ {};
    std::size_t vel_head_ {0};
    std::size_t vel_count_ {0};
    std::int64_t last_scroll_move_ms_ {0};

    bool momentum_active_ {false};
    bool momentum_started_ {false};
    double momentum_vx_ {0.0};
    double momentum_vy_ {0.0};
    double momentum_rem_x_ {0.0};
    double momentum_rem_y_ {0.0};
    std::int64_t last_momentum_ms_ {0};
  };

}  // namespace platf::macos
