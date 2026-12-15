#include "webrtc_pacer.h"

#include <algorithm>
#include "video_pacing.h"
#include "webrtc/webrtc_rtp.h"

namespace webrtc {
  bool is_pacer_backlog_exceeded(
    std::size_t queued_packets,
    std::chrono::milliseconds head_age,
    std::chrono::milliseconds max_head_age,
    std::size_t max_queued_packets
  ) noexcept {
    if (queued_packets == 0) {
      return false;
    }
    return head_age > max_head_age || queued_packets > max_queued_packets;
  }

  std::uint64_t webrtc_lossy_wire_rate_ceiling_bps(int target_video_bitrate_kbps) noexcept {
    const std::uint64_t target_bps = static_cast<std::uint64_t>(std::max(target_video_bitrate_kbps, 1000)) * 1000ULL;
    const std::uint64_t scaled = target_bps * kWebRtcPacerLossyBurstMultiplier;
    return std::clamp<std::uint64_t>(
      scaled,
      kWebRtcPacerLossyMaxWireRateBps,
      kWebRtcPacerLossyHighBitrateMaxWireRateBps
    );
  }

  webrtc_pacer_plan_t plan_webrtc_frame_pacing(
    std::size_t packet_count,
    std::size_t wire_bytes,
    int target_video_bitrate_kbps,
    int target_fps,
    bool next_frame_waiting,
    std::size_t unpaced_threshold_bytes,
    std::chrono::microseconds max_frame_spread,
    bool loss_free_path,
    bool is_idr
  ) noexcept {
    webrtc_pacer_plan_t plan {};
    if (packet_count == 0) {
      return plan;
    }
    plan.chunk_packets = packet_count;

    if (packet_count <= 1 || target_fps <= 0) {
      return plan;
    }

    const auto frame_interval = streaming::video_frame_interval(static_cast<double>(target_fps));
    if (frame_interval.count() <= 0) {
      return plan;
    }

    const std::uint64_t target_bps = static_cast<std::uint64_t>(std::max(target_video_bitrate_kbps, 1000)) * 1000ULL;
    const long double avg_frame_bytes =
      static_cast<long double>(target_bps) * static_cast<long double>(frame_interval.count()) / 8.0e9L;

    const std::size_t preempt_upper = std::max(kWebRtcPacerPreemptFlushBytes, unpaced_threshold_bytes);
    const std::size_t preempt_flush_bytes = static_cast<std::size_t>(std::clamp(
      avg_frame_bytes * 2.0L + 0.5L,
      static_cast<long double>(unpaced_threshold_bytes),
      static_cast<long double>(preempt_upper)
    ));
    plan.preempt_flush_bytes = preempt_flush_bytes;

    if (next_frame_waiting && wire_bytes <= preempt_flush_bytes) {
      return plan;
    }

    const std::size_t unpaced_upper = std::max(
      loss_free_path ? kWebRtcPacerCleanPathMaxUnpacedBytes : kWebRtcPacerLossyPathMaxUnpacedBytes,
      unpaced_threshold_bytes
    );
    const long double unpaced_mult = loss_free_path ? 2.0L : 1.25L;
    const auto scaled_unpaced = static_cast<std::size_t>(std::clamp(
      avg_frame_bytes * unpaced_mult + 0.5L,
      static_cast<long double>(unpaced_threshold_bytes),
      static_cast<long double>(unpaced_upper)
    ));
    const std::size_t effective_unpaced_threshold = std::max(unpaced_threshold_bytes, scaled_unpaced);
    if (wire_bytes <= effective_unpaced_threshold) {
      return plan;
    }

    const auto cap_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(max_frame_spread);
    const auto min_interval_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(kWebRtcPacerMinChunkInterval);
    if (cap_ns < min_interval_ns) {
      return plan;
    }

    const std::uint64_t burst_multiplier = loss_free_path ?
                                             kWebRtcPacerCleanBurstMultiplier :
                                             kWebRtcPacerLossyBurstMultiplier;
    const std::uint64_t max_wire_rate_bps = loss_free_path ?
                                              kWebRtcPacerCleanMaxWireRateBps :
                                              webrtc_lossy_wire_rate_ceiling_bps(target_video_bitrate_kbps);
    const std::uint64_t pacing_rate_bps = std::min<std::uint64_t>(
      target_bps * burst_multiplier,
      max_wire_rate_bps
    );

    const bool cap_to_half_interval = loss_free_path ||
                                      (!is_idr && target_video_bitrate_kbps >= kWebRtcPacerLossyNonIdrHalfIntervalMinKbps);
    const auto frame_spread_limit_ns = cap_to_half_interval ?
                                         std::min(cap_ns, frame_interval / 2) :
                                         cap_ns;
    const auto ideal_spread_ns = webrtc_wire_budget_duration(wire_bytes, pacing_rate_bps);
    const auto effective_spread_ns = std::max(std::min(ideal_spread_ns, frame_spread_limit_ns),
                                              webrtc_wire_budget_duration(wire_bytes, max_wire_rate_bps));
    if (effective_spread_ns < min_interval_ns) {
      return plan;
    }

    const std::size_t target_chunk_bytes = loss_free_path ?
                                             kWebRtcPacerTargetChunkBytes :
                                             std::min(kWebRtcPacerTargetChunkBytes, kWebRtcPacerUnpacedThresholdBytes);
    const std::size_t chunks_by_size = (wire_bytes + target_chunk_bytes - 1) / target_chunk_bytes;
    const std::size_t max_sleeps = static_cast<std::size_t>(effective_spread_ns.count() / min_interval_ns.count());
    const std::size_t max_chunks_by_timer = max_sleeps + 1;
    const std::size_t desired_chunks = std::clamp<std::size_t>(
      std::min(chunks_by_size, max_chunks_by_timer),
      1,
      packet_count
    );
    if (desired_chunks <= 1) {
      return plan;
    }

    const std::size_t chunk_packets = (packet_count + desired_chunks - 1) / desired_chunks;
    if (chunk_packets >= packet_count) {
      return plan;
    }

    const std::uint64_t effective_rate_bps = std::max<std::uint64_t>(
      pacing_rate_bps,
      static_cast<std::uint64_t>(
        (static_cast<unsigned __int128>(wire_bytes) * 8'000'000'000ULL) /
        static_cast<unsigned __int128>(effective_spread_ns.count())
      )
    );

    plan.paced = true;
    plan.chunk_packets = chunk_packets;
    plan.rate_bps = effective_rate_bps;
    plan.target_spread = effective_spread_ns;
    return plan;
  }

  std::uint64_t webrtc_rtx_pacing_rate_bps(int target_video_bitrate_kbps) noexcept {
    constexpr std::uint64_t kRtxBurstMultiplier = 4;
    const std::uint64_t target_bps = static_cast<std::uint64_t>(std::max(target_video_bitrate_kbps, 1000)) * 1000ULL;
    return std::min<std::uint64_t>(
      target_bps * kRtxBurstMultiplier,
      kWebRtcPacerLossyMaxWireRateBps
    );
  }

  std::chrono::nanoseconds webrtc_wire_budget_duration(
    std::size_t wire_bytes,
    std::uint64_t rate_bps
  ) noexcept {
    if (wire_bytes == 0 || rate_bps == 0) {
      return {};
    }
    const auto ns = static_cast<std::int64_t>(
      (static_cast<unsigned __int128>(wire_bytes) * 8'000'000'000ULL + rate_bps - 1ULL) / rate_bps
    );
    return std::chrono::nanoseconds {std::max<std::int64_t>(ns, 0)};
  }

  std::chrono::steady_clock::time_point compute_webrtc_burst_wire_deadline(
    std::chrono::steady_clock::time_point send_start,
    std::chrono::steady_clock::time_point send_end,
    std::size_t wire_bytes,
    bool loss_free_path,
    int target_video_bitrate_kbps
  ) noexcept {
    if (wire_bytes <= kWebRtcPacerBurstSpacingThresholdBytes) {
      return {};
    }
    const std::uint64_t ceiling_bps = loss_free_path ?
                                        kWebRtcPacerCleanMaxWireRateBps :
                                        webrtc_lossy_wire_rate_ceiling_bps(target_video_bitrate_kbps);
    const auto deadline = send_start + webrtc_wire_budget_duration(wire_bytes, ceiling_bps);
    if (deadline <= send_end) {
      return {};
    }
    const auto cap = loss_free_path ?
                       kWebRtcPacerCleanBurstCarryoverCap :
                       kWebRtcPacerLossyBurstCarryoverCap;
    const auto max_deadline = send_end + cap;
    return (deadline > max_deadline) ? max_deadline : deadline;
  }

  void pacer_path_state_t::on_nack(std::size_t seq_count, time_point now) noexcept {
    if (seq_count == 0) {
      return;
    }
    const bool recent_prev = (last_nack_time_ != time_point {}) &&
                             (now >= last_nack_time_) &&
                             ((now - last_nack_time_) <= kWebRtcPacerNackWindow);
    last_nack_time_ = now;
    if (seq_count >= kWebRtcPacerLossySingleNackSeqThreshold || recent_prev) {
      const auto until = now + kWebRtcPacerCleanHoldDuration;
      if (until > lossy_until_) {
        lossy_until_ = until;
      }
    }
  }

  void pacer_path_state_t::on_rr(std::uint8_t fraction_lost, time_point now) noexcept {
    if (fraction_lost >= kWebRtcPacerLossyRrFractionThreshold) {
      const auto until = now + kWebRtcPacerCleanHoldDuration;
      if (until > lossy_until_) {
        lossy_until_ = until;
      }
    }
  }

  void pacer_path_state_t::on_client_loss_pct(double loss_pct, time_point now) noexcept {
    if (loss_pct >= kWebRtcPacerLossyClientLossPctThreshold) {
      const auto until = now + kWebRtcPacerCleanHoldDuration;
      if (until > lossy_until_) {
        lossy_until_ = until;
      }
    }
  }

  bool pacer_path_state_t::is_loss_free(time_point now) const noexcept {
    return lossy_until_ == time_point {} || now >= lossy_until_;
  }

  std::chrono::steady_clock::time_point clamp_webrtc_pacer_carryover(
    std::chrono::steady_clock::time_point wire_next_send,
    std::chrono::steady_clock::time_point now,
    int target_fps,
    bool frame_paced,
    bool frame_preempted,
    bool loss_free_path
  ) noexcept {
    if (wire_next_send == std::chrono::steady_clock::time_point {} || wire_next_send <= now) {
      return {};
    }
    if (!frame_paced || frame_preempted) {
      const auto burst_cap = loss_free_path ?
                               kWebRtcPacerCleanBurstCarryoverCap :
                               kWebRtcPacerLossyBurstCarryoverCap;
      const auto cap_tp = now + burst_cap;
      return (wire_next_send > cap_tp) ? cap_tp : wire_next_send;
    }
    const auto frame_interval = streaming::video_frame_interval(static_cast<double>(std::max(target_fps, 1)));
    const auto max_carryover = (frame_interval.count() > 0) ? (frame_interval / 2) : std::chrono::nanoseconds {4'000'000};
    const auto cap_tp = now + max_carryover;
    return (wire_next_send > cap_tp) ? cap_tp : wire_next_send;
  }

  std::size_t rtx_queue_t::chunk_budget(std::uint64_t rate_bps) {
    // One 2ms turn, rounded up to a whole packet by the sender.
    return std::min<std::size_t>(kWebRtcPacerTargetChunkBytes, rate_bps * 2 / 8000);
  }

  void rtx_queue_t::reset(bool accepting) {
    ++generation_;
    accepting_ = accepting;
    dropped += requests_.size();
    requests_.clear();
    bytes_ = 0;
    pending_ = false;
  }

  void rtx_queue_t::store(std::uint16_t seq, const std::vector<std::byte> &packet) {
    if (!accepting_) {
      return;
    }
    auto &slot = history_[seq % history_.size()];
    slot.data = packet;
    slot.generation = generation_;
    slot.seq = seq;
    slot.reserved = false;
    slot.last_sent = {};
  }

  void rtx_queue_t::pop() {
    bytes_ -= requests_.front().bytes;
    requests_.pop_front();
    pending_ = !requests_.empty();
  }

  void rtx_queue_t::expire(time_point now) {
    while (!requests_.empty() && now - requests_.front().at >= kWebRtcRtxQueueBudget) {
      const auto seq = requests_.front().seq;
      auto &slot = history_[seq % history_.size()];
      if (slot.seq == seq) {
        slot.reserved = false;
      }
      pop();
      ++dropped;
    }
  }

  rtx_queue_t::result rtx_queue_t::enqueue(std::uint16_t seq, std::uint64_t rate_bps, time_point now) {
    expire(now);
    auto &slot = history_[seq % history_.size()];
    if (!accepting_ || (slot.seq == seq && slot.generation && slot.generation != generation_)) {
      ++dropped;  // A retired reference chain must not trigger another IDR.
      return result::dropped;
    }
    if (slot.seq != seq || !slot.generation) {
      return result::miss;
    }
    if (slot.reserved || (slot.last_sent != time_point {} && now - slot.last_sent < kWebRtcRtxCooldown)) {
      ++duplicates;
      return result::duplicate;
    }
    const auto bytes = slot.data.size() + 2;  // RFC 4588 OSN
    if (requests_.size() >= kWebRtcRtxMaxQueuedPackets ||
        webrtc_wire_budget_duration(bytes_ + bytes, rate_bps) > kWebRtcRtxQueueBudget) {
      ++dropped;
      return result::dropped;
    }
    slot.reserved = true;
    requests_.push_back({seq, bytes, now});
    bytes_ += bytes;
    pending_ = true;
    ++queued;
    return result::queued;
  }

  std::optional<rtx_queue_t::packet_t> rtx_queue_t::take(
    time_point now, bool encapsulate, std::uint8_t pt, std::uint32_t ssrc, std::uint16_t &rtx_seq
  ) {
    expire(now);
    while (!requests_.empty()) {
      const auto seq = requests_.front().seq;
      pop();
      auto &slot = history_[seq % history_.size()];
      if (slot.seq != seq) {
        ++dropped;  // Cache slot overwritten before this request was serviced.
        continue;
      }
      if (!encapsulate) {
        return packet_t {seq, generation_, slot.data};
      }
      auto data = rtx_cache_t::encapsulate_rfc4588(slot.data, pt, ssrc, rtx_seq);
      if (data) {
        ++rtx_seq;
        return packet_t {seq, generation_, std::move(*data)};
      }
      slot.reserved = false;
      ++dropped;
    }
    return std::nullopt;
  }

  void rtx_queue_t::finish(const packet_t &packet, bool sent, time_point now) {
    auto &slot = history_[packet.seq % history_.size()];
    if (slot.seq == packet.seq && slot.generation == packet.generation) {
      slot.reserved = false;
      if (sent) {
        slot.last_sent = now;
      }
    }
  }
}  // namespace webrtc
