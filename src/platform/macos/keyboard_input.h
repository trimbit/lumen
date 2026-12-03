/**
 * @file src/platform/macos/keyboard_input.h
 * @brief Helpers for macOS Caps Lock state tracking and media key mapping.
 */
#pragma once

// standard includes
#include <chrono>
#include <cstdint>

namespace platf::macos {
  // Windows virtual keycodes for volume and media transport keys.
  constexpr std::uint16_t WIN_VK_VOLUME_MUTE = 0xAD;
  constexpr std::uint16_t WIN_VK_VOLUME_DOWN = 0xAE;
  constexpr std::uint16_t WIN_VK_VOLUME_UP = 0xAF;
  constexpr std::uint16_t WIN_VK_MEDIA_NEXT_TRACK = 0xB0;
  constexpr std::uint16_t WIN_VK_MEDIA_PREV_TRACK = 0xB1;
  constexpr std::uint16_t WIN_VK_MEDIA_PLAY_PAUSE = 0xB3;

  // Values from <IOKit/hidsystem/ev_keymap.h> (verified via static_assert in input.mm).
  constexpr int MAC_NX_KEYTYPE_SOUND_UP = 0;
  constexpr int MAC_NX_KEYTYPE_SOUND_DOWN = 1;
  constexpr int MAC_NX_KEYTYPE_MUTE = 7;
  constexpr int MAC_NX_KEYTYPE_PLAY = 16;
  constexpr int MAC_NX_KEYTYPE_NEXT = 17;
  constexpr int MAC_NX_KEYTYPE_PREVIOUS = 18;

  constexpr int media_key_type_for_win_keycode(std::uint16_t win_keycode) {
    switch (win_keycode) {
      case WIN_VK_VOLUME_UP:
        return MAC_NX_KEYTYPE_SOUND_UP;
      case WIN_VK_VOLUME_DOWN:
        return MAC_NX_KEYTYPE_SOUND_DOWN;
      case WIN_VK_VOLUME_MUTE:
        return MAC_NX_KEYTYPE_MUTE;
      case WIN_VK_MEDIA_PLAY_PAUSE:
        return MAC_NX_KEYTYPE_PLAY;
      case WIN_VK_MEDIA_NEXT_TRACK:
        return MAC_NX_KEYTYPE_NEXT;
      case WIN_VK_MEDIA_PREV_TRACK:
        return MAC_NX_KEYTYPE_PREVIOUS;
      default:
        return -1;
    }
  }

  constexpr std::uint64_t apply_alpha_shift(
    std::uint64_t flags,
    bool locked,
    std::uint64_t alpha_shift_mask
  ) {
    return locked ? (flags | alpha_shift_mask) : (flags & ~alpha_shift_mask);
  }

  enum class caps_lock_effect_e {
    none,
    schedule_long_press,
    switch_input_source,
    emit_caps_lock,
  };

  struct caps_lock_action_t {
    caps_lock_effect_e effect {caps_lock_effect_e::none};
    bool locked {};
    std::uint64_t generation {};
  };

  /**
   * @brief Implements native macOS CJK Caps Lock behavior:
   *        - When Caps Lock is OFF: short tap (<400ms) switches input source
   *          (e.g. Chinese <-> ABC); holding >=400ms turns Caps Lock ON.
   *        - When Caps Lock is ON: pressing Caps Lock immediately turns it OFF.
   *        Also shields against stale WindowServer flags during async dispatch.
   */
  struct caps_lock_state_t {
    static constexpr auto LONG_PRESS_THRESHOLD = std::chrono::milliseconds(400);
    static constexpr auto TOGGLE_SYNC_GRACE = std::chrono::milliseconds(150);

    bool key_down {};
    bool locked {};
    bool has_pending_toggle {};
    bool long_press_triggered {};
    bool pressed_while_locked {};
    std::uint64_t press_generation {};
    std::chrono::steady_clock::time_point press_time {};
    std::chrono::steady_clock::time_point last_toggle_time {};

    bool effective_locked(bool system_locked, std::chrono::steady_clock::time_point now) {
      if (has_pending_toggle) {
        if (system_locked == locked) {
          has_pending_toggle = false;
          return locked;
        }
        if (now - last_toggle_time < TOGGLE_SYNC_GRACE) {
          return locked;
        }
        has_pending_toggle = false;
      }

      locked = system_locked;
      return locked;
    }

    caps_lock_action_t set_locked(bool next_locked, std::chrono::steady_clock::time_point now) {
      locked = next_locked;
      has_pending_toggle = true;
      last_toggle_time = now;
      return {caps_lock_effect_e::emit_caps_lock, locked, press_generation};
    }

    caps_lock_action_t handle_key(
      bool release,
      bool system_locked,
      std::chrono::steady_clock::time_point now
    ) {
      const bool current = effective_locked(system_locked, now);

      if (release) {
        if (!key_down) {
          return {caps_lock_effect_e::none, current, press_generation};
        }

        const bool was_long_press = long_press_triggered;
        const bool was_pressed_while_locked = pressed_while_locked;
        const auto held_duration = now - press_time;

        key_down = false;
        long_press_triggered = false;
        pressed_while_locked = false;
        ++press_generation;

        if (was_long_press || was_pressed_while_locked) {
          return {caps_lock_effect_e::none, current, press_generation};
        }

        // If the timer hadn't fired yet due to scheduling jitter, still honor >=400ms hold.
        if (held_duration >= LONG_PRESS_THRESHOLD) {
          return set_locked(!current, now);
        }

        return {caps_lock_effect_e::switch_input_source, current, press_generation};
      }

      // Ignore repeated key-down events (e.g. key repeat while holding Caps Lock).
      if (key_down) {
        return {caps_lock_effect_e::none, current, press_generation};
      }

      key_down = true;
      press_time = now;
      long_press_triggered = false;
      ++press_generation;

      // Native macOS UX: when Caps Lock is already ON, a single tap turns it OFF immediately.
      if (current) {
        pressed_while_locked = true;
        return set_locked(false, now);
      }

      pressed_while_locked = false;
      return {caps_lock_effect_e::schedule_long_press, current, press_generation};
    }

    caps_lock_action_t handle_long_press_timeout(
      std::uint64_t generation,
      bool system_locked,
      std::chrono::steady_clock::time_point now
    ) {
      const bool current = effective_locked(system_locked, now);
      if (!key_down || long_press_triggered || pressed_while_locked || generation != press_generation) {
        return {caps_lock_effect_e::none, current, press_generation};
      }

      long_press_triggered = true;
      return set_locked(!current, now);
    }

    void cancel() {
      key_down = false;
      long_press_triggered = false;
      pressed_while_locked = false;
      ++press_generation;
    }

    void reset() {
      cancel();
    }
  };
}  // namespace platf::macos
