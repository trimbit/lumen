#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace webrtc {
  /// Multiplier for the second pre-IDR startup reinforcement nudge timer.
  constexpr int kWebRtcStartupPreIdrSecondNudgeMultiplier = 4;

  struct startup_idr_action_t {
    bool request_idr_now = false;
    bool cancel_timers = false;
    std::vector<std::chrono::milliseconds> schedule_delays;
  };

  /**
   * @brief Bounded deterministic startup IDR reinforcement state machine.
   *
   * Eliminates cold-start zero-decoded-frame hangs from DTLS/SRTP handshake races or encoder
   * startup latency by scheduling at most a short bounded burst of follow-up IDRs until the
   * client confirms decoded frames (or the short startup window expires).
   */
  class startup_idr_reinforcer_t {
  public:
    explicit startup_idr_reinforcer_t(
      std::chrono::milliseconds pre_idr_nudge_delay = std::chrono::milliseconds(250),
      std::chrono::milliseconds post_idr_delay_1 = std::chrono::milliseconds(200),
      std::chrono::milliseconds post_idr_delay_2 = std::chrono::milliseconds(550)
    ) noexcept:
        pre_idr_nudge_delay_ {pre_idr_nudge_delay},
        post_idr_delay_1_ {post_idr_delay_1},
        post_idr_delay_2_ {post_idr_delay_2} {}

    [[nodiscard]] startup_idr_action_t on_video_open();
    [[nodiscard]] startup_idr_action_t on_stream_started();
    [[nodiscard]] startup_idr_action_t on_first_idr_sent();
    [[nodiscard]] startup_idr_action_t on_timer_fired(std::uint64_t generation);
    [[nodiscard]] startup_idr_action_t on_client_confirmed();
    [[nodiscard]] startup_idr_action_t on_close();

    [[nodiscard]] std::uint64_t generation() const noexcept {
      return generation_;
    }

    [[nodiscard]] bool confirmed() const noexcept {
      return confirmed_;
    }

    [[nodiscard]] bool first_idr_sent() const noexcept {
      return first_idr_sent_;
    }

    [[nodiscard]] std::size_t reinforcements_dispatched() const noexcept {
      return dispatched_;
    }

  private:
    std::chrono::milliseconds pre_idr_nudge_delay_;
    std::chrono::milliseconds post_idr_delay_1_;
    std::chrono::milliseconds post_idr_delay_2_;
    bool video_open_ = false;
    bool stream_started_ = false;
    bool first_idr_sent_ = false;
    bool pre_idr_armed_ = false;
    bool post_idr_armed_ = false;
    bool confirmed_ = false;
    bool closed_ = false;
    std::uint64_t generation_ = 0;
    std::size_t dispatched_ = 0;
  };
}  // namespace webrtc
