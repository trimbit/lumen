/**
 * @file tests/unit/platform/test_macos_keyboard_input.cpp
 * @brief Tests for macOS Caps Lock state handling and media key mapping.
 */

// test includes
#include "../../tests_common.h"

// standard includes
#include <chrono>
#include <cstdint>

// local includes
#include "src/platform/macos/keyboard_input.h"

namespace {
  using namespace std::chrono_literals;
  constexpr std::uint64_t ALPHA_SHIFT_MASK = 0x10000ULL;
  constexpr std::uint64_t SHIFT_MASK = 0x20000ULL;
}  // namespace

TEST(MacosCapsLockStateTest, ShortTapWhenUnlockedSwitchesInputSource) {
  platf::macos::caps_lock_state_t state {};
  const auto t0 = std::chrono::steady_clock::time_point {};

  const auto press = state.handle_key(false, false, t0);
  EXPECT_EQ(press.effect, platf::macos::caps_lock_effect_e::schedule_long_press);
  EXPECT_FALSE(press.locked);

  // Release after 120ms (< 400ms) switches input source and invalidates timer generation.
  const auto release = state.handle_key(true, false, t0 + 120ms);
  EXPECT_EQ(release.effect, platf::macos::caps_lock_effect_e::switch_input_source);
  EXPECT_FALSE(release.locked);

  // Stale timer firing later must be ignored.
  const auto stale_timeout = state.handle_long_press_timeout(press.generation, false, t0 + 400ms);
  EXPECT_EQ(stale_timeout.effect, platf::macos::caps_lock_effect_e::none);
  EXPECT_FALSE(stale_timeout.locked);
}

TEST(MacosCapsLockStateTest, LongPressEnablesCapsLockAndIgnoresRepeatsAndRelease) {
  platf::macos::caps_lock_state_t state {};
  const auto t0 = std::chrono::steady_clock::time_point {};

  const auto press = state.handle_key(false, false, t0);
  ASSERT_EQ(press.effect, platf::macos::caps_lock_effect_e::schedule_long_press);

  // At 400ms, the long-press timer enables Caps Lock immediately.
  const auto timeout = state.handle_long_press_timeout(press.generation, false, t0 + 400ms);
  EXPECT_EQ(timeout.effect, platf::macos::caps_lock_effect_e::emit_caps_lock);
  EXPECT_TRUE(timeout.locked);

  // Subsequent key-repeat packets while held must be ignored.
  const auto repeat = state.handle_key(false, true, t0 + 500ms);
  EXPECT_EQ(repeat.effect, platf::macos::caps_lock_effect_e::none);
  EXPECT_TRUE(repeat.locked);

  // Releasing after long press must neither switch input source nor turn off Caps Lock.
  const auto release = state.handle_key(true, true, t0 + 650ms);
  EXPECT_EQ(release.effect, platf::macos::caps_lock_effect_e::none);
  EXPECT_TRUE(release.locked);
}

TEST(MacosCapsLockStateTest, ReleaseAfterThresholdStillTriggersCapsLockIfTimerWasDelayed) {
  platf::macos::caps_lock_state_t state {};
  const auto t0 = std::chrono::steady_clock::time_point {};

  const auto press = state.handle_key(false, false, t0);
  ASSERT_EQ(press.effect, platf::macos::caps_lock_effect_e::schedule_long_press);

  // Release arrives at 410ms before timer callback acquires the lock.
  const auto release = state.handle_key(true, false, t0 + 410ms);
  EXPECT_EQ(release.effect, platf::macos::caps_lock_effect_e::emit_caps_lock);
  EXPECT_TRUE(release.locked);

  // Late timer callback is ignored because generation advanced.
  const auto late_timeout = state.handle_long_press_timeout(press.generation, true, t0 + 415ms);
  EXPECT_EQ(late_timeout.effect, platf::macos::caps_lock_effect_e::none);
}

TEST(MacosCapsLockStateTest, SingleTapTurnsOffCapsLockWhenAlreadyLocked) {
  platf::macos::caps_lock_state_t state {};
  const auto t0 = std::chrono::steady_clock::time_point {};

  // Press when system Caps Lock is already ON immediately turns it OFF.
  const auto press = state.handle_key(false, true, t0);
  EXPECT_EQ(press.effect, platf::macos::caps_lock_effect_e::emit_caps_lock);
  EXPECT_FALSE(press.locked);

  // Release does nothing (must not switch input source).
  const auto release = state.handle_key(true, false, t0 + 100ms);
  EXPECT_EQ(release.effect, platf::macos::caps_lock_effect_e::none);
  EXPECT_FALSE(release.locked);
}

TEST(MacosCapsLockStateTest, PreservesToggledStateDuringAsyncWindowServerGraceWindow) {
  platf::macos::caps_lock_state_t state {};
  const auto t0 = std::chrono::steady_clock::time_point {};

  const auto press = state.handle_key(false, false, t0);
  const auto timeout = state.handle_long_press_timeout(press.generation, false, t0 + 400ms);
  ASSERT_EQ(timeout.effect, platf::macos::caps_lock_effect_e::emit_caps_lock);
  ASSERT_TRUE(timeout.locked);

  // 10ms later, WindowServer still reports system_locked=false; effective state stays true.
  EXPECT_TRUE(state.effective_locked(false, t0 + 410ms));

  // Once WindowServer catches up, pending flag clears and tracks system state.
  EXPECT_TRUE(state.effective_locked(true, t0 + 420ms));
  EXPECT_FALSE(state.effective_locked(false, t0 + 430ms));
}

TEST(MacosCapsLockStateTest, CancelInvalidatesPendingLongPress) {
  platf::macos::caps_lock_state_t state {};
  const auto t0 = std::chrono::steady_clock::time_point {};

  const auto press = state.handle_key(false, false, t0);
  state.cancel();

  const auto timeout = state.handle_long_press_timeout(press.generation, false, t0 + 400ms);
  EXPECT_EQ(timeout.effect, platf::macos::caps_lock_effect_e::none);
}

TEST(MacosCapsLockStateTest, ApplyAlphaShiftPreservesOtherModifiers) {
  const auto enabled = platf::macos::apply_alpha_shift(SHIFT_MASK, true, ALPHA_SHIFT_MASK);
  EXPECT_EQ(enabled, SHIFT_MASK | ALPHA_SHIFT_MASK);

  const auto disabled = platf::macos::apply_alpha_shift(enabled, false, ALPHA_SHIFT_MASK);
  EXPECT_EQ(disabled, SHIFT_MASK);
}

TEST(MacosMediaKeyMapTest, MapsStandardVolumeAndMediaKeys) {
  EXPECT_EQ(platf::macos::media_key_type_for_win_keycode(0xAF), platf::macos::MAC_NX_KEYTYPE_SOUND_UP);
  EXPECT_EQ(platf::macos::media_key_type_for_win_keycode(0xAE), platf::macos::MAC_NX_KEYTYPE_SOUND_DOWN);
  EXPECT_EQ(platf::macos::media_key_type_for_win_keycode(0xAD), platf::macos::MAC_NX_KEYTYPE_MUTE);
  EXPECT_EQ(platf::macos::media_key_type_for_win_keycode(0xB3), platf::macos::MAC_NX_KEYTYPE_PLAY);
  EXPECT_EQ(platf::macos::media_key_type_for_win_keycode(0xB0), platf::macos::MAC_NX_KEYTYPE_NEXT);
  EXPECT_EQ(platf::macos::media_key_type_for_win_keycode(0xB1), platf::macos::MAC_NX_KEYTYPE_PREVIOUS);
  EXPECT_EQ(platf::macos::media_key_type_for_win_keycode(0x14), -1);
  EXPECT_EQ(platf::macos::media_key_type_for_win_keycode(0x41), -1);
}
