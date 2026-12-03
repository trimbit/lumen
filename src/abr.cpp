/**
 * @file src/abr.cpp
 * @brief Foundation dynamic parameter protocol helpers and local Adaptive Bitrate (ABR) engine.
 */
// standard includes
#include <algorithm>
#include <cmath>
#include <mutex>
#include <unordered_map>

// local includes
#include "abr.h"

namespace dynamic_param {
  namespace {
    std::array<std::uint8_t, 4> encode_le32(std::uint32_t value) {
      return {
        static_cast<std::uint8_t>(value),
        static_cast<std::uint8_t>(value >> 8),
        static_cast<std::uint8_t>(value >> 16),
        static_cast<std::uint8_t>(value >> 24),
      };
    }

    std::uint32_t decode_le32(std::string_view bytes, std::size_t offset) {
      return static_cast<std::uint32_t>(static_cast<std::uint8_t>(bytes[offset])) |
             (static_cast<std::uint32_t>(static_cast<std::uint8_t>(bytes[offset + 1])) << 8) |
             (static_cast<std::uint32_t>(static_cast<std::uint8_t>(bytes[offset + 2])) << 16) |
             (static_cast<std::uint32_t>(static_cast<std::uint8_t>(bytes[offset + 3])) << 24);
    }
  }  // namespace

  std::array<std::uint8_t, 8> encode_i32_param(type_e type, std::int32_t value) {
    const auto t = encode_le32(static_cast<std::uint32_t>(type));
    const auto v = encode_le32(static_cast<std::uint32_t>(value));
    return {t[0], t[1], t[2], t[3], v[0], v[1], v[2], v[3]};
  }

  bool decode_i32_param(std::string_view payload, std::int32_t &type_out, std::int32_t &value_out) {
    if (payload.size() < 8) {
      return false;
    }
    type_out = static_cast<std::int32_t>(decode_le32(payload, 0));
    value_out = static_cast<std::int32_t>(decode_le32(payload, 4));
    return true;
  }

  std::array<std::uint8_t, 8> encode_bitrate_update(std::int32_t bitrate_kbps) {
    return encode_i32_param(type_e::bitrate, bitrate_kbps);
  }

  int compute_video_bitrate_kbps(
    int total_bitrate_kbps,
    int fec_percentage,
    int audio_channels,
    bool high_quality_audio,
    int host_max_bitrate_kbps
  ) {
    const int floor_kbps = (host_max_bitrate_kbps > 0 && host_max_bitrate_kbps < min_bitrate_kbps) ?
                             std::max(1, host_max_bitrate_kbps) :
                             min_bitrate_kbps;

    if (total_bitrate_kbps <= 0) {
      return floor_kbps;
    }

    int effective_total = total_bitrate_kbps;
    if (host_max_bitrate_kbps > 0) {
      effective_total = std::min(effective_total, host_max_bitrate_kbps);
    }

    double adjusted = static_cast<double>(effective_total);
    if (fec_percentage > 0 && fec_percentage <= 80) {
      adjusted /= 100.0 / static_cast<double>(100 - fec_percentage);
    }

    const int channels = std::max(0, audio_channels);
    const double audio_kbps = static_cast<double>((high_quality_audio ? 256 : 96) * channels);
    adjusted -= std::min(audio_kbps, adjusted / 5.0);
    adjusted -= std::min(500.0, adjusted / 10.0);

    const int result = static_cast<int>(adjusted);
    return std::max(floor_kbps, result);
  }
}  // namespace dynamic_param

namespace abr {
  namespace {
    struct mode_policy_t {
      double emergency_loss;
      double emergency_factor;
      double moderate_loss;
      double moderate_factor;
      double probe_loss;
      double probe_factor;
      int cooldown_seconds;
      int probe_stable_ticks;
      double rtt_moderate_delta_ms;
      double rtt_moderate_ratio;
      double rtt_emergency_delta_ms;
      double rtt_emergency_ratio;
    };

    mode_policy_t policy_for(mode_e mode) {
      switch (mode) {
        case mode_e::quality:
          return {6.0, 0.75, 3.0, 0.92, 0.5, 1.08, 3, 2, 30.0, 2.0, 90.0, 3.5};
        case mode_e::low_latency:
          return {3.5, 0.65, 1.2, 0.88, 0.3, 1.04, 2, 3, 18.0, 1.6, 60.0, 2.8};
        case mode_e::balanced:
        default:
          return {5.0, 0.70, 2.0, 0.90, 0.5, 1.05, 3, 2, 22.0, 1.8, 75.0, 3.0};
      }
    }

    struct session_state_t {
      config_t config;
      int current_bitrate_kbps = 0;
      int stable_ticks = 0;
      std::optional<std::chrono::steady_clock::time_point> last_adjust_time;
      double baseline_rtt_ms = 0.0;
      int rtt_inflated_ticks = 0;
    };

    std::mutex g_mutex;
    std::unordered_map<std::string, session_state_t> g_sessions;

    constexpr int min_step_kbps = 250;
  }  // namespace

  std::optional<mode_e> parse_mode(std::string_view text) {
    if (text == "balanced") {
      return mode_e::balanced;
    }
    if (text == "quality") {
      return mode_e::quality;
    }
    if (text == "lowLatency") {
      return mode_e::low_latency;
    }
    return std::nullopt;
  }

  std::string_view mode_to_string(mode_e mode) {
    switch (mode) {
      case mode_e::quality:
        return "quality";
      case mode_e::low_latency:
        return "lowLatency";
      case mode_e::balanced:
      default:
        return "balanced";
    }
  }

  void enable(
    const std::string &client_key,
    config_t cfg,
    int initial_bitrate_kbps,
    int host_max_bitrate_kbps
  ) {
    if (client_key.empty()) {
      return;
    }

    cfg.enabled = true;

    if (host_max_bitrate_kbps > 0) {
      cfg.max_bitrate_kbps = (cfg.max_bitrate_kbps > 0) ?
                               std::min(cfg.max_bitrate_kbps, host_max_bitrate_kbps) :
                               host_max_bitrate_kbps;
    } else if (cfg.max_bitrate_kbps <= 0) {
      cfg.max_bitrate_kbps = 150000;
    }
    cfg.max_bitrate_kbps = std::clamp(cfg.max_bitrate_kbps, dynamic_param::min_bitrate_kbps, dynamic_param::max_bitrate_kbps);

    if (cfg.min_bitrate_kbps <= 0) {
      cfg.min_bitrate_kbps = std::min(2000, cfg.max_bitrate_kbps);
    } else {
      cfg.min_bitrate_kbps = std::max(cfg.min_bitrate_kbps, dynamic_param::min_bitrate_kbps);
    }
    if (cfg.min_bitrate_kbps > cfg.max_bitrate_kbps) {
      cfg.min_bitrate_kbps = cfg.max_bitrate_kbps;
    }

    const int clamped_initial = (initial_bitrate_kbps > 0) ?
                                  std::clamp(initial_bitrate_kbps, cfg.min_bitrate_kbps, cfg.max_bitrate_kbps) :
                                  cfg.max_bitrate_kbps;

    std::lock_guard lg {g_mutex};
    g_sessions[client_key] = session_state_t {
      cfg,
      clamped_initial,
      0,
      std::nullopt,
    };
  }

  void disable(const std::string &client_key) {
    std::lock_guard lg {g_mutex};
    g_sessions.erase(client_key);
  }

  void cleanup(const std::string &client_key) {
    disable(client_key);
  }

  bool is_enabled(const std::string &client_key) {
    std::lock_guard lg {g_mutex};
    const auto it = g_sessions.find(client_key);
    return it != g_sessions.end() && it->second.config.enabled;
  }

  void update_current_bitrate(const std::string &client_key, int bitrate_kbps, int host_max_bitrate_kbps) {
    if (bitrate_kbps <= 0) {
      return;
    }
    std::lock_guard lg {g_mutex};
    const auto it = g_sessions.find(client_key);
    if (it == g_sessions.end()) {
      return;
    }
    auto &cfg = it->second.config;
    int clamped = std::clamp(bitrate_kbps, dynamic_param::min_bitrate_kbps, dynamic_param::max_bitrate_kbps);
    if (host_max_bitrate_kbps > 0) {
      clamped = std::min(clamped, host_max_bitrate_kbps);
    }
    cfg.max_bitrate_kbps = clamped;
    if (cfg.min_bitrate_kbps > cfg.max_bitrate_kbps) {
      cfg.min_bitrate_kbps = cfg.max_bitrate_kbps;
    }
    it->second.current_bitrate_kbps = clamped;
    it->second.stable_ticks = 0;
  }

  void sync_bitrate(
    const std::string &client_key,
    int bitrate_kbps,
    std::chrono::steady_clock::time_point now
  ) {
    if (bitrate_kbps <= 0) {
      return;
    }
    std::lock_guard lg {g_mutex};
    const auto it = g_sessions.find(client_key);
    if (it == g_sessions.end()) {
      return;
    }
    const auto &cfg = it->second.config;
    it->second.current_bitrate_kbps = std::clamp(bitrate_kbps, cfg.min_bitrate_kbps, cfg.max_bitrate_kbps);
    it->second.stable_ticks = 0;
    it->second.last_adjust_time = now;
  }

  action_t process_feedback(
    const std::string &client_key,
    const network_feedback_t &raw_feedback,
    std::chrono::steady_clock::time_point now
  ) {
    std::lock_guard lg {g_mutex};
    const auto it = g_sessions.find(client_key);
    if (it == g_sessions.end() || !it->second.config.enabled) {
      return {0, "disabled"};
    }

    auto &state = it->second;
    const auto &cfg = state.config;
    const auto policy = policy_for(cfg.mode);

    const double loss = std::isfinite(raw_feedback.packet_loss) ?
                          std::clamp(raw_feedback.packet_loss, 0.0, 100.0) :
                          0.0;
    const double rtt_ms = (std::isfinite(raw_feedback.rtt_ms) && raw_feedback.rtt_ms > 0.0) ?
                            raw_feedback.rtt_ms :
                            0.0;
    const int current = state.current_bitrate_kbps;

    bool rtt_emergency = false;
    bool rtt_moderate = false;
    bool rtt_elevated = false;
    if (rtt_ms > 0.0) {
      if (state.baseline_rtt_ms <= 0.0) {
        state.baseline_rtt_ms = rtt_ms;
      } else {
        const double rtt_delta = rtt_ms - state.baseline_rtt_ms;
        rtt_emergency = (rtt_delta >= policy.rtt_emergency_delta_ms) &&
                        (rtt_ms >= state.baseline_rtt_ms * policy.rtt_emergency_ratio);
        rtt_moderate = (rtt_delta >= policy.rtt_moderate_delta_ms) &&
                       (rtt_ms >= state.baseline_rtt_ms * policy.rtt_moderate_ratio);
        rtt_elevated = rtt_moderate ||
                       (rtt_delta >= policy.rtt_moderate_delta_ms * 0.6 &&
                        rtt_ms >= state.baseline_rtt_ms * 1.4);

        if (rtt_ms < state.baseline_rtt_ms) {
          state.baseline_rtt_ms = state.baseline_rtt_ms * 0.80 + rtt_ms * 0.20;
        } else if (!rtt_elevated) {
          state.baseline_rtt_ms = state.baseline_rtt_ms * 0.98 + rtt_ms * 0.02;
        }
      }

      if (rtt_moderate || rtt_emergency) {
        ++state.rtt_inflated_ticks;
      } else {
        state.rtt_inflated_ticks = 0;
      }
    } else {
      state.rtt_inflated_ticks = 0;
    }

    const bool cooldown_elapsed = !state.last_adjust_time ||
                                  (now - *state.last_adjust_time) >= std::chrono::seconds(policy.cooldown_seconds);

    int target = 0;
    std::string reason = "stable";

    if (loss > policy.emergency_loss) {
      state.stable_ticks = 0;
      target = std::clamp(static_cast<int>(current * policy.emergency_factor), cfg.min_bitrate_kbps, cfg.max_bitrate_kbps);
      reason = "fallback: emergency_drop";
    } else if (rtt_emergency && state.rtt_inflated_ticks >= 2) {
      state.stable_ticks = 0;
      target = std::clamp(static_cast<int>(current * policy.emergency_factor), cfg.min_bitrate_kbps, cfg.max_bitrate_kbps);
      reason = "fallback: rtt_emergency_drop";
    } else if (loss > policy.moderate_loss) {
      state.stable_ticks = 0;
      if (!cooldown_elapsed) {
        return {0, "cooldown"};
      }
      target = std::clamp(static_cast<int>(current * policy.moderate_factor), cfg.min_bitrate_kbps, cfg.max_bitrate_kbps);
      reason = "fallback: moderate_drop";
    } else if (rtt_moderate && state.rtt_inflated_ticks >= 2) {
      state.stable_ticks = 0;
      if (!cooldown_elapsed) {
        return {0, "cooldown"};
      }
      target = std::clamp(static_cast<int>(current * policy.moderate_factor), cfg.min_bitrate_kbps, cfg.max_bitrate_kbps);
      reason = "fallback: rtt_inflation";
    } else if (loss < policy.probe_loss && !rtt_elevated) {
      ++state.stable_ticks;
      const int effective_max = (raw_feedback.remb_cap_kbps > 0) ?
                                  std::clamp(raw_feedback.remb_cap_kbps, cfg.min_bitrate_kbps, cfg.max_bitrate_kbps) :
                                  cfg.max_bitrate_kbps;
      if (state.stable_ticks < policy.probe_stable_ticks || !cooldown_elapsed || current >= effective_max) {
        return {0, "stable"};
      }
      const int scaled = std::max(current + min_step_kbps, static_cast<int>(current * policy.probe_factor));
      target = std::clamp(scaled, cfg.min_bitrate_kbps, effective_max);
      reason = "fallback: probe_up";
    } else {
      state.stable_ticks = 0;
      return {0, "stable"};
    }

    if (target == current || (std::abs(target - current) < min_step_kbps && target != cfg.min_bitrate_kbps && target != cfg.max_bitrate_kbps)) {
      return {0, "stable"};
    }

    state.current_bitrate_kbps = target;
    state.last_adjust_time = now;
    if (reason != "fallback: probe_up") {
      state.stable_ticks = 0;
    }
    return {target, std::move(reason)};
  }
}  // namespace abr
