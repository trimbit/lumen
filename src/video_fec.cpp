/**
 * @file src/video_fec.cpp
 * @brief Dynamic and adaptive Forward Error Correction (FEC) controller for video streaming.
 */
// standard includes
#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>

// local includes
#include "video_fec.h"

namespace video_fec {
  namespace {
    constexpr unsigned max_wire_percentage = 255;
    constexpr std::uint32_t sequence_half_range = 0x80000000U;
    constexpr std::int64_t feedback_timeout_ms = 3000;
    constexpr std::int64_t loss_stats_timeout_ms = 12000;
    constexpr std::int64_t premature_release_ms = 4000;
    constexpr std::int64_t release_backoff_maximum_ms = 160000;

    /**
     * @brief Exact binomial upper tail P(X > k) for X ~ Binomial(n, p) computed in log-space.
     */
    double binomial_upper_tail(int n, int k, double p) {
      if (k < 0) {
        return 1.0;
      }
      if (k >= n || p <= 0.0) {
        return 0.0;
      }
      if (p >= 1.0) {
        return 1.0;
      }

      const double log_p = std::log(p);
      const double log_q = std::log1p(-p);
      const double log_n_fact = std::lgamma(static_cast<double>(n) + 1.0);

      double sum = 0.0;
      for (int i = k + 1; i <= n; ++i) {
        const double log_comb = log_n_fact - std::lgamma(static_cast<double>(i) + 1.0) -
                                std::lgamma(static_cast<double>(n - i) + 1.0);
        const double log_prob = log_comb + static_cast<double>(i) * log_p + static_cast<double>(n - i) * log_q;
        sum += std::exp(log_prob);
      }
      return std::clamp(sum, 0.0, 1.0);
    }
  }  // namespace

  std::optional<int> parse_preference(std::string_view text) noexcept {
    if (text.empty()) {
      return std::nullopt;
    }
    int value = 0;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    if (result.ec != std::errc() || result.ptr != text.data() + text.size() ||
        value < host_preference || value > static_cast<int>(max_client_percentage)) {
      return std::nullopt;
    }
    return value;
  }

  std::optional<block_t> plan_block(std::size_t data, unsigned percentage, unsigned minimum_parity) {
    if (!data || data > max_data_shards_per_block ||
        percentage > max_wire_percentage || minimum_parity > max_rs_shards) {
      return std::nullopt;
    }
    if (!percentage) {
      return block_t {static_cast<std::uint16_t>(data), 0, 0};
    }
    auto ratio = percentage;
    auto parity = (data * ratio + 99) / 100;
    if (parity < minimum_parity) {
      ratio = static_cast<unsigned>(100 * (minimum_parity - 1) / data + 1);
      parity = (data * ratio + 99) / 100;
    }
    if (ratio > max_wire_percentage || data + parity > max_rs_shards) {
      return std::nullopt;
    }
    return block_t {
      static_cast<std::uint16_t>(data),
      static_cast<std::uint16_t>(parity),
      static_cast<std::uint8_t>(ratio)
    };
  }

  std::optional<frame_t> plan(std::size_t data, unsigned percentage, unsigned minimum_parity) {
    if (!data || data > max_data_shards_per_frame ||
        percentage > max_wire_percentage || minimum_parity > max_rs_shards) {
      return std::nullopt;
    }
    if (percentage) {
      for (std::size_t count = 1; count <= max_blocks; ++count) {
        if (data < count || data > count * max_rs_shards) {
          continue;
        }
        frame_t frame;
        frame.count = count;
        bool valid = true;
        for (std::size_t i = 0; i < count; ++i) {
          const auto block_data = data / count + (i < data % count);
          const auto block = plan_block(block_data, percentage, minimum_parity);
          if (!block) {
            valid = false;
            break;
          }
          frame.blocks[i] = *block;
        }
        if (valid) {
          return frame;
        }
      }
    }
    frame_t frame;
    frame.skipped = percentage != 0;
    frame.count = std::min(max_blocks, (data + max_rs_shards - 1) / max_rs_shards);
    for (std::size_t i = 0; i < frame.count; ++i) {
      frame.blocks[i].data = static_cast<std::uint16_t>(data / frame.count + (i < data % frame.count));
    }
    return frame;
  }

  unsigned select_percentage(double loss, std::size_t data_shards, unsigned min_parity, unsigned max_percentage) {
    if (data_shards == 0 || loss <= 0.0 || !std::isfinite(loss)) {
      return 0;
    }

    const double clamped_loss = std::clamp(loss, 0.0, 0.99);
    const unsigned cap = std::min(max_percentage, max_wire_percentage);

    unsigned best = 0;
    for (unsigned ratio = 1; ratio <= cap; ++ratio) {
      const auto frame = plan(data_shards, ratio, min_parity);
      if (!frame || frame->skipped) {
        continue;
      }
      best = ratio;
      bool sufficient = true;
      for (std::size_t i = 0; i < frame->count; ++i) {
        const auto &block = frame->blocks[i];
        const double failure = binomial_upper_tail(
          static_cast<int>(block.data + block.parity),
          static_cast<int>(block.parity),
          clamped_loss
        );
        if (failure > frame_failure_target / static_cast<double>(frame->count)) {
          sufficient = false;
          break;
        }
      }
      if (sufficient) {
        return ratio;
      }
    }

    return best;
  }

  void loss_window_t::record(std::uint32_t data, std::uint32_t missing, std::int64_t now_ms) {
    if (data == 0 || now_ms < 0) {
      return;
    }
    const auto second = now_ms / 1000;
    auto &bucket = buckets_[static_cast<std::size_t>(second) % buckets_.size()];
    if (bucket.second != second) {
      bucket = {second, 0, 0};
    }
    bucket.data += data;
    bucket.missing += std::min(missing, data);
  }

  std::optional<double> loss_window_t::estimate(std::int64_t now_ms) const {
    if (now_ms < 0) {
      return std::nullopt;
    }
    const auto second = now_ms / 1000;
    std::optional<double> result;
    for (const auto &bucket : buckets_) {
      if (bucket.data && bucket.second >= 0 && bucket.second <= second &&
          second - bucket.second < static_cast<std::int64_t>(buckets_.size())) {
        const double rate = std::clamp(static_cast<double>(bucket.missing) / static_cast<double>(bucket.data), 0.0, 1.0);
        result = std::max(result.value_or(0.0), rate);
      }
    }
    return result;
  }

  void loss_window_t::clear() {
    buckets_ = {};
  }

  void controller_t::configure(
    mode_e mode,
    unsigned fixed_pct,
    unsigned host_default_pct,
    bool host_automatic,
    bool fec_summary_negotiated,
    bool allow_loss_stats_fallback,
    std::int64_t now_ms
  ) {
    (void) now_ms;
    std::lock_guard lg {mutex_};
    mode_ = mode;
    fixed_percentage_ = std::min(fixed_pct, max_client_percentage);
    host_default_percentage_ = std::min(host_default_pct, max_wire_percentage);
    host_automatic_ = host_automatic;
    fec_summary_negotiated_ = fec_summary_negotiated;
    allow_loss_stats_fallback_ = allow_loss_stats_fallback;
    last_sequence_ = 0;
    last_report_ms_ = -1;
    resume_since_ms_ = -1;
    loss_window_.clear();
    clean_since_ms_ = -1;
    released_ms_ = -1;
    decay_at_ms_ = -1;
    release_delay_ms_ = 0;
    epoch_loss_ = 0.0;
    released_loss_ = 0.0;
  }

  bool controller_t::set_runtime_preference(int value) {
    std::lock_guard lg {mutex_};
    if (value == host_preference) {
      mode_ = mode_e::host;
      return true;
    }
    if (value == automatic_preference) {
      mode_ = mode_e::automatic;
      return true;
    }
    if (value >= 0 && value <= static_cast<int>(max_client_percentage)) {
      mode_ = mode_e::fixed;
      fixed_percentage_ = static_cast<unsigned>(value);
      return true;
    }
    return false;
  }

  bool controller_t::report_fec_summary(std::uint32_t sequence, std::uint32_t data, std::uint32_t missing, std::int64_t now_ms) {
    if (data == 0 || data > max_feedback_data_packets || missing > data || now_ms < 0) {
      return false;
    }

    std::lock_guard lg {mutex_};
    const auto delta = sequence - last_sequence_;
    if (last_report_ms_ >= 0 && (now_ms < last_report_ms_ || delta == 0 || delta >= sequence_half_range)) {
      return false;
    }
    if (last_report_ms_ >= 0 && (delta != 1 || now_ms - last_report_ms_ > feedback_timeout_ms)) {
      resume_since_ms_ = now_ms;
      loss_window_.clear();
      clean_since_ms_ = -1;
      released_ms_ = -1;
    }
    loss_window_.record(data, missing, now_ms);
    last_sequence_ = sequence;
    last_report_ms_ = now_ms;
    return true;
  }

  bool controller_t::report_loss_stats(std::uint32_t lost_packets, std::uint32_t sent_packets, std::int64_t now_ms) {
    if (sent_packets == 0 || now_ms < 0) {
      return false;
    }

    std::lock_guard lg {mutex_};
    if (fec_summary_negotiated_ || !allow_loss_stats_fallback_) {
      return false;
    }
    if (last_report_ms_ >= 0 && now_ms < last_report_ms_) {
      return false;
    }
    if (last_report_ms_ >= 0 && now_ms - last_report_ms_ > loss_stats_timeout_ms) {
      resume_since_ms_ = now_ms;
      loss_window_.clear();
      clean_since_ms_ = -1;
      released_ms_ = -1;
    }
    loss_window_.record(sent_packets, std::min(lost_packets, sent_packets), now_ms);
    last_report_ms_ = now_ms;
    return true;
  }

  unsigned controller_t::percentage(std::size_t data_shards, unsigned min_parity, std::int64_t now_ms) {
    double loss = 0.0;
    {
      std::lock_guard lg {mutex_};
      if (mode_ == mode_e::fixed) {
        return fixed_percentage_;
      }
      const unsigned fallback = host_default_percentage_;
      const bool automatic = (mode_ == mode_e::automatic) || (mode_ == mode_e::host && host_automatic_);
      if (!automatic || last_report_ms_ < 0 || now_ms < 0) {
        return fallback;
      }

      // Tolerate minor cross-thread steady clock ordering races where a control
      // thread recorded last_report_ms_ slightly after the caller sampled now_ms.
      const std::int64_t effective_now_ms = std::max(now_ms, last_report_ms_);
      const std::int64_t timeout_ms = (!fec_summary_negotiated_ && allow_loss_stats_fallback_) ?
                                        loss_stats_timeout_ms :
                                        feedback_timeout_ms;
      if (effective_now_ms - last_report_ms_ > timeout_ms) {
        return fallback;
      }

      const auto estimate = loss_window_.estimate(effective_now_ms);
      if (!estimate || (*estimate == 0.0 && resume_since_ms_ >= 0 &&
                        effective_now_ms - resume_since_ms_ < loss_window_t::duration_ms)) {
        return fallback;
      }

      if (*estimate > 0.0) {
        if (released_ms_ >= 0) {
          if (effective_now_ms - released_ms_ <= premature_release_ms) {
            release_delay_ms_ = release_delay_ms_ > 0 ?
                                  std::min(release_delay_ms_ * 2, release_backoff_maximum_ms) :
                                  loss_window_t::duration_ms;
            epoch_loss_ = std::max(*estimate, released_loss_);
          } else {
            epoch_loss_ = *estimate;
          }
          released_ms_ = -1;
        } else {
          epoch_loss_ = std::max(epoch_loss_, *estimate);
        }
        clean_since_ms_ = -1;
        loss = epoch_loss_;
      } else if (released_ms_ >= 0) {
        if (release_delay_ms_ > 0 && effective_now_ms >= decay_at_ms_) {
          release_delay_ms_ /= 2;
          decay_at_ms_ = effective_now_ms + release_delay_ms_ + loss_window_t::duration_ms;
        }
        return 0;
      } else {
        if (epoch_loss_ == 0.0) {
          return 0;
        }
        if (clean_since_ms_ < 0) {
          clean_since_ms_ = effective_now_ms;
        }
        if (effective_now_ms - clean_since_ms_ < release_delay_ms_) {
          loss = epoch_loss_;
        } else {
          released_ms_ = effective_now_ms;
          released_loss_ = epoch_loss_;
          epoch_loss_ = 0.0;
          decay_at_ms_ = effective_now_ms + release_delay_ms_ + loss_window_t::duration_ms;
          return 0;
        }
      }
    }

    return select_percentage(loss, data_shards, min_parity, max_client_percentage);
  }

  mode_e controller_t::mode() const {
    std::lock_guard lg {mutex_};
    return mode_;
  }

  unsigned controller_t::fixed_percentage() const {
    std::lock_guard lg {mutex_};
    return fixed_percentage_;
  }
}  // namespace video_fec
