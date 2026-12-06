/**
 * @file src/platform/macos/sc_capture_pacing.h
 * @brief Pure C frame-interval and fractional-pacing policy for macOS ScreenCaptureKit.
 * @details Shared by Objective-C (`sc_capture.m`) and C++ unit tests so vblank-jitter
 *          protection and non-divisor fractional pacing are deterministic and unit-tested.
 */
#pragma once

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum macos_sck_pacing_mode {
  /**
   * Set SCStreamConfiguration.minimumFrameInterval = kCMTimeZero and forward every frame.
   * Used when target_fps >= display_hz (or display_hz is unknown), avoiding SCK dropping
   * early-arriving vblanks due to CGVirtualDisplay / CVDisplayLink jitter.
   */
  MACOS_SCK_PACING_NATIVE_ZERO = 0,

  /**
   * Set SCStreamConfiguration.minimumFrameInterval = kCMTimeZero and pace in software with
   * a phase-preserving nearest-vblank accumulator. Used for non-divisor target rates
   * (e.g. 90/100/60 fps on 144 Hz, 90 fps on 120 Hz) where a strict SCK minimumFrameInterval
   * collapses capture to display_hz / ceil(display_hz / target_fps).
   */
  MACOS_SCK_PACING_FRACTIONAL = 1,

  /**
   * Target FPS is a clean integer divisor >= 2 of display_hz (e.g. 60 on 120 Hz, 30 on 60 Hz).
   * Set SCStreamConfiguration.minimumFrameInterval to (divisor - 0.35) / display_hz so SCK
   * suppresses redundant vblanks without dropping jittered target vblanks.
   */
  MACOS_SCK_PACING_FIXED_DIVISOR = 2,
} macos_sck_pacing_mode_t;

typedef struct macos_sck_pacing_plan {
  macos_sck_pacing_mode_t mode;
  double min_interval_sec;
  int64_t target_interval_ns;
  int64_t tolerance_ns;
} macos_sck_pacing_plan_t;

typedef struct macos_sck_fractional_pacer {
  int64_t interval_ns;
  int64_t tolerance_ns;
  int64_t next_due_ns;
  bool initialized;
} macos_sck_fractional_pacer_t;

/**
 * @brief Resolve the SCK minimumFrameInterval and optional fractional pacer parameters.
 */
static inline macos_sck_pacing_plan_t macos_sck_resolve_pacing(int target_fps, double display_hz) {
  macos_sck_pacing_plan_t plan;
  plan.mode = MACOS_SCK_PACING_NATIVE_ZERO;
  plan.min_interval_sec = 0.0;
  plan.target_interval_ns = 0;
  plan.tolerance_ns = 0;

  if (target_fps <= 0 || display_hz <= 0.0 || (double) target_fps >= display_hz - 0.5) {
    return plan;
  }

  const double ratio = display_hz / (double) target_fps;
  const double nearest_divisor = round(ratio);
  if (nearest_divisor >= 2.0 && fabs(ratio - nearest_divisor) <= 0.02 * nearest_divisor) {
    plan.mode = MACOS_SCK_PACING_FIXED_DIVISOR;
    plan.min_interval_sec = (nearest_divisor - 0.35) / display_hz;
    return plan;
  }

  plan.mode = MACOS_SCK_PACING_FRACTIONAL;
  plan.target_interval_ns = (int64_t) llround(1000000000.0 / (double) target_fps);
  const int64_t half_vblank_ns = (int64_t) llround(500000000.0 / display_hz);
  const int64_t half_target_ns = plan.target_interval_ns / 2;
  plan.tolerance_ns = half_vblank_ns < half_target_ns ? half_vblank_ns : half_target_ns;
  return plan;
}

static inline void macos_sck_fractional_pacer_reset(
  macos_sck_fractional_pacer_t *pacer,
  int64_t interval_ns,
  int64_t tolerance_ns
) {
  if (!pacer) {
    return;
  }
  pacer->interval_ns = interval_ns > 0 ? interval_ns : 0;
  pacer->tolerance_ns = tolerance_ns > 0 ? tolerance_ns : 0;
  pacer->next_due_ns = 0;
  pacer->initialized = false;
}

/**
 * @brief Decide whether a completed SCK frame at monotonic timestamp @p now_ns should be forwarded.
 */
static inline bool macos_sck_fractional_pacer_should_accept(
  macos_sck_fractional_pacer_t *pacer,
  int64_t now_ns
) {
  if (!pacer || pacer->interval_ns <= 0) {
    return true;
  }
  if (!pacer->initialized) {
    pacer->initialized = true;
    pacer->next_due_ns = now_ns + pacer->interval_ns;
    return true;
  }
  if (now_ns + pacer->tolerance_ns < pacer->next_due_ns) {
    return false;
  }
  pacer->next_due_ns += pacer->interval_ns;
  if (pacer->next_due_ns + pacer->tolerance_ns < now_ns) {
    // Display was idle across one or more target intervals; re-anchor phase to avoid bursts.
    pacer->next_due_ns = now_ns + pacer->interval_ns;
  }
  return true;
}

/**
 * @brief Convert a ScreenCaptureKit / AVFoundation hardware presentation timestamp (in the
 *        CMClockGetHostTimeClock() domain) to an age offset in nanoseconds relative to host_now_sec.
 *
 * Mirrors Foundation-Sunshine's Windows QPC formula:
 *   frame_timestamp = steady_clock::now() - (host_clock_now - sample_pts)
 *
 * Returns 0 (fallback to steady_clock::now()) when @p pts_valid is false or the timestamp is
 * outside [-5ms, +500ms] of host_now_sec (e.g. zero-based synthetic timestamps).
 */
static inline int64_t macos_sck_pts_age_ns(double host_now_sec, double sample_pts_sec, bool pts_valid) {
  if (!pts_valid || !isfinite(host_now_sec) || !isfinite(sample_pts_sec)) {
    return 0;
  }
  const double age_sec = host_now_sec - sample_pts_sec;
  if (age_sec < -0.005 || age_sec > 0.500) {
    return 0;
  }
  return (int64_t) llround(age_sec * 1000000000.0);
}

#ifdef __cplusplus
}
#endif
