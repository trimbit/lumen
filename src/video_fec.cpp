/**
 * @file src/video_fec.cpp
 * @brief Dynamic and adaptive Forward Error Correction (FEC) controller for video streaming.
 */
// standard includes
#include <algorithm>
#include <cmath>
#include <limits>

// local includes
#include "video_fec.h"

namespace video_fec {
  namespace {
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

    struct block_layout_t {
      std::size_t block_count;
      std::size_t block_data;
      std::size_t parity;
    };

    std::optional<block_layout_t> compute_block_layout(std::size_t data_shards, unsigned pct, unsigned min_parity) {
      if (data_shards == 0) {
        return std::nullopt;
      }
      if (pct == 0) {
        const std::size_t block_count = std::min<std::size_t>(
          max_blocks,
          std::max<std::size_t>(1, (data_shards + max_rs_shards - 1) / max_rs_shards)
        );
        const std::size_t block_data = (data_shards + block_count - 1) / block_count;
        if (block_data > max_rs_shards) {
          return std::nullopt;
        }
        return block_layout_t {block_count, block_data, 0};
      }

      const std::size_t max_data_per_block = (max_rs_shards * 100) / (100 + pct);
      if (max_data_per_block == 0) {
        return std::nullopt;
      }
      const std::size_t block_count = (data_shards + max_data_per_block - 1) / max_data_per_block;
      if (block_count == 0 || block_count > max_blocks) {
        return std::nullopt;
      }
      const std::size_t block_data = (data_shards + block_count - 1) / block_count;
      const std::size_t parity = std::max<std::size_t>(min_parity, (block_data * pct + 99) / 100);
      if (block_data + parity > max_rs_shards) {
        return std::nullopt;
      }
      return block_layout_t {block_count, block_data, parity};
    }
  }  // namespace

  std::optional<int> parse_preference(std::string_view text) {
    if (text.empty()) {
      return std::nullopt;
    }

    bool negative = false;
    std::size_t idx = 0;
    if (text[0] == '-') {
      negative = true;
      idx = 1;
      if (idx >= text.size()) {
        return std::nullopt;
      }
    }

    int value = 0;
    for (; idx < text.size(); ++idx) {
      const char ch = text[idx];
      if (ch < '0' || ch > '9') {
        return std::nullopt;
      }
      const int digit = ch - '0';
      if (value > (std::numeric_limits<int>::max() - digit) / 10) {
        return std::nullopt;
      }
      value = value * 10 + digit;
    }

    if (negative) {
      value = -value;
    }

    if (value == host_preference || value == automatic_preference ||
        (value >= 0 && value <= static_cast<int>(max_client_percentage))) {
      return value;
    }
    return std::nullopt;
  }

  unsigned select_percentage(double loss, std::size_t data_shards, unsigned min_parity, unsigned max_percentage) {
    if (data_shards == 0 || loss <= 0.0 || !std::isfinite(loss)) {
      return 0;
    }

    const double clamped_loss = std::clamp(loss, 0.0, 0.99);
    const unsigned cap = std::min(max_percentage, 255u);

    unsigned highest_valid = 0;
    for (unsigned pct = 0; pct <= cap; ++pct) {
      const auto layout = compute_block_layout(data_shards, pct, min_parity);
      if (!layout) {
        continue;
      }
      highest_valid = pct;

      const int n = static_cast<int>(layout->block_data + layout->parity);
      const int k = static_cast<int>(layout->parity);
      const double block_failure = binomial_upper_tail(n, k, clamped_loss);
      const double target = frame_failure_target / static_cast<double>(layout->block_count);
      if (block_failure <= target) {
        return pct;
      }
    }

    return highest_valid;
  }

  void loss_window_t::prune_before(std::int64_t cutoff_ms) const {
    while (!buckets_.empty() && buckets_.front().timestamp_ms < cutoff_ms) {
      buckets_.pop_front();
    }
  }

  void loss_window_t::record(std::uint32_t data, std::uint32_t missing, std::int64_t now_ms) {
    if (data == 0 || now_ms < 0) {
      return;
    }
    const std::int64_t cutoff = now_ms > duration_ms ? now_ms - duration_ms : 0;
    prune_before(cutoff);
    buckets_.push_back(bucket_t {now_ms, data, std::min(missing, data)});
  }

  std::optional<double> loss_window_t::estimate(std::int64_t now_ms) const {
    if (now_ms < 0) {
      return std::nullopt;
    }
    const std::int64_t cutoff = now_ms > duration_ms ? now_ms - duration_ms : 0;
    prune_before(cutoff);

    std::uint64_t total_data = 0;
    std::uint64_t total_missing = 0;
    for (const auto &bucket : buckets_) {
      total_data += bucket.data;
      total_missing += bucket.missing;
    }
    if (total_data == 0) {
      return std::nullopt;
    }
    return std::clamp(static_cast<double>(total_missing) / static_cast<double>(total_data), 0.0, 1.0);
  }

  void loss_window_t::clear() {
    buckets_.clear();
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
    std::lock_guard lg {mutex_};
    mode_ = mode;
    fixed_percentage_ = std::min(fixed_pct, max_client_percentage);
    host_default_percentage_ = std::min(host_default_pct, 255u);
    host_automatic_ = host_automatic;
    fec_summary_negotiated_ = fec_summary_negotiated;
    allow_loss_stats_fallback_ = allow_loss_stats_fallback;
    resume_since_ms_ = std::max<std::int64_t>(0, now_ms);
    last_sequence_.reset();
    loss_window_.clear();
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
    if (last_sequence_) {
      const auto delta = static_cast<std::int32_t>(sequence - *last_sequence_);
      if (delta <= 0) {
        return false;
      }
      if (delta != 1) {
        // Avoid mixing windows across missing summary reports.
        loss_window_.clear();
      }
    }
    last_sequence_ = sequence;
    loss_window_.record(data, missing, now_ms);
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
    loss_window_.record(sent_packets, std::min(lost_packets, sent_packets), now_ms);
    return true;
  }

  unsigned controller_t::percentage(std::size_t data_shards, unsigned min_parity, std::int64_t now_ms) const {
    std::lock_guard lg {mutex_};
    if (mode_ == mode_e::fixed) {
      return fixed_percentage_;
    }
    const bool automatic = (mode_ == mode_e::automatic) || (mode_ == mode_e::host && host_automatic_);
    if (!automatic) {
      return host_default_percentage_;
    }

    const auto estimate = loss_window_.estimate(now_ms);
    if (!estimate) {
      return host_default_percentage_;
    }
    return select_percentage(*estimate, data_shards, min_parity, max_client_percentage);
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
