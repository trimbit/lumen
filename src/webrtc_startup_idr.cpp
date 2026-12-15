#include "webrtc_startup_idr.h"

namespace webrtc {
  startup_idr_action_t startup_idr_reinforcer_t::on_video_open() {
    video_open_ = true;
    if (closed_ || confirmed_) {
      return {};
    }
    if (stream_started_ && !first_idr_sent_ && !pre_idr_armed_) {
      pre_idr_armed_ = true;
      ++generation_;
      return {
        .request_idr_now = false,
        .cancel_timers = false,
        .schedule_delays = {pre_idr_nudge_delay_, pre_idr_nudge_delay_ * kWebRtcStartupPreIdrSecondNudgeMultiplier},
      };
    }
    return {};
  }

  startup_idr_action_t startup_idr_reinforcer_t::on_stream_started() {
    stream_started_ = true;
    if (closed_ || confirmed_) {
      return {};
    }
    if (video_open_ && !first_idr_sent_) {
      startup_idr_action_t action {};
      action.request_idr_now = true;
      if (!pre_idr_armed_) {
        pre_idr_armed_ = true;
        ++generation_;
        action.schedule_delays = {pre_idr_nudge_delay_, pre_idr_nudge_delay_ * kWebRtcStartupPreIdrSecondNudgeMultiplier};
      }
      return action;
    }
    return {};
  }

  startup_idr_action_t startup_idr_reinforcer_t::on_first_idr_sent() {
    if (first_idr_sent_) {
      return {};
    }
    first_idr_sent_ = true;
    const bool had_pre = pre_idr_armed_;
    pre_idr_armed_ = false;
    if (closed_ || confirmed_ || post_idr_armed_) {
      return {.request_idr_now = false, .cancel_timers = had_pre, .schedule_delays = {}};
    }
    post_idr_armed_ = true;
    ++generation_;
    return {
      .request_idr_now = false,
      .cancel_timers = true,
      .schedule_delays = {post_idr_delay_1_, post_idr_delay_2_},
    };
  }

  startup_idr_action_t startup_idr_reinforcer_t::on_timer_fired(std::uint64_t generation) {
    if (closed_ || confirmed_ || !video_open_ || generation != generation_) {
      return {};
    }
    ++dispatched_;
    return {.request_idr_now = true, .cancel_timers = false, .schedule_delays = {}};
  }

  startup_idr_action_t startup_idr_reinforcer_t::on_client_confirmed() {
    if (confirmed_) {
      return {};
    }
    confirmed_ = true;
    ++generation_;
    return {.request_idr_now = false, .cancel_timers = true, .schedule_delays = {}};
  }

  startup_idr_action_t startup_idr_reinforcer_t::on_close() {
    closed_ = true;
    confirmed_ = true;
    ++generation_;
    return {.request_idr_now = false, .cancel_timers = true, .schedule_delays = {}};
  }
}  // namespace webrtc
