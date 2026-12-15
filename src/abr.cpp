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
    if (fec_percentage > 0) {
      const int clamped_fec = std::min(fec_percentage, 80);
      adjusted /= 100.0 / static_cast<double>(100 - clamped_fec);
    }

    const int channels = std::max(0, audio_channels);
    const double audio_kbps = static_cast<double>((high_quality_audio ? 256 : 96) * channels);
    adjusted -= std::min(audio_kbps, adjusted / 5.0);
    adjusted -= std::min(500.0, adjusted / 10.0);

    const int result = static_cast<int>(adjusted);
    return std::max(floor_kbps, result);
  }

  int compute_initial_fec_percentage(
    std::optional<int> client_fec_preference,
    int host_fec_percentage,
    bool host_auto_fec
  ) noexcept {
    const int host_pct = std::clamp(host_fec_percentage, 0, 100);
    if (client_fec_preference) {
      if (*client_fec_preference >= 0) {
        return std::clamp(*client_fec_preference, 0, 100);
      }
      // -1 = automatic_preference; -2 = host_preference
      if (*client_fec_preference == -1 || host_auto_fec) {
        return std::min(host_pct, 10);
      }
      return host_pct;
    }
    if (host_auto_fec) {
      return std::min(host_pct, 10);
    }
    return host_pct;
  }

  std::optional<int> compute_fec_rebudget_video_bitrate_kbps(
    int current_total_bitrate_kbps,
    int current_video_bitrate_kbps,
    int active_fec_percentage,
    int last_budget_fec_percentage,
    int audio_channels,
    bool high_quality_audio,
    int host_max_bitrate_kbps
  ) noexcept {
    if (current_total_bitrate_kbps <= 0) {
      return std::nullopt;
    }

    const int clamped_active = std::clamp(active_fec_percentage, 0, 100);
    const int target_video = compute_video_bitrate_kbps(
      current_total_bitrate_kbps,
      clamped_active,
      audio_channels,
      high_quality_audio,
      host_max_bitrate_kbps
    );
    if (target_video == current_video_bitrate_kbps) {
      return std::nullopt;
    }

    if (last_budget_fec_percentage < 0) {
      return target_video;
    }

    // FEC increased -> immediately lower video bitrate so video + FEC + audio never exceeds budget.
    if (clamped_active > last_budget_fec_percentage) {
      return target_video;
    }

    // FEC fully released to 0% -> reclaim full video budget immediately.
    if (clamped_active == 0 && last_budget_fec_percentage > 0) {
      return target_video;
    }

    // Meaningful partial FEC reduction (>= 2% drop) -> reclaim headroom while avoiding 1% churn.
    if (last_budget_fec_percentage - clamped_active >= 2) {
      return target_video;
    }

    return std::nullopt;
  }
}  // namespace dynamic_param

namespace abr {
  namespace {
    // Aligned with Foundation Sunshine's src/streaming/abr.cpp fallback_decision:
    // pure packet-loss driven (no RTT-inflation false drops, no browser REMB cap).
    constexpr double kEmergencyLossPct = 5.0;
    constexpr double kEmergencyDropFactor = 0.70;
    constexpr double kModerateLossPct = 2.0;
    constexpr double kModerateDropFactor = 0.90;
    constexpr double kProbeLossPct = 0.5;
    constexpr double kProbeUpFactor = 1.05;
    constexpr int kFallbackIntervalSeconds = 3;
    constexpr std::chrono::milliseconds kEmergencyCooldown {1000};
    constexpr int kProbeStableTicks = 5;

    struct session_state_t {
      config_t config;
      int client_min_kbps = 0;
      int client_max_kbps = 0;
      int preset_min_kbps = 2000;
      int preset_max_kbps = 150000;
      int current_bitrate_kbps = 0;
      int stable_ticks = 0;
      std::optional<std::chrono::steady_clock::time_point> last_adjust_time;
      std::optional<std::chrono::steady_clock::time_point> last_emergency_drop_time;
    };

    std::mutex g_mutex;
    std::unordered_map<std::string, session_state_t> g_sessions;

    void apply_range(session_state_t &state, int host_max_bitrate_kbps) {
      auto range = range_under_ceiling(
        state.client_min_kbps,
        state.client_max_kbps,
        state.preset_min_kbps,
        state.preset_max_kbps,
        host_max_bitrate_kbps
      );
      if (range.max_kbps <= 0) {
        range.max_kbps = state.preset_max_kbps;
      }
      range.max_kbps = std::clamp(range.max_kbps, dynamic_param::min_bitrate_kbps, dynamic_param::max_bitrate_kbps);
      if (range.min_kbps <= 0) {
        range.min_kbps = std::min(state.preset_min_kbps, range.max_kbps);
      } else {
        range.min_kbps = std::max(range.min_kbps, dynamic_param::min_bitrate_kbps);
      }
      if (range.min_kbps > range.max_kbps) {
        range.min_kbps = range.max_kbps;
      }

      state.config.min_bitrate_kbps = range.min_kbps;
      state.config.max_bitrate_kbps = range.max_kbps;
      if (state.current_bitrate_kbps > 0) {
        state.current_bitrate_kbps = std::clamp(state.current_bitrate_kbps, range.min_kbps, range.max_kbps);
      } else {
        state.current_bitrate_kbps = range.max_kbps;
      }
    }
  }  // namespace

  bitrate_range_t range_under_ceiling(
    int client_min_kbps,
    int client_max_kbps,
    int preset_min_kbps,
    int preset_max_kbps,
    int host_max_bitrate_kbps
  ) {
    const int ceiling = std::max(0, host_max_bitrate_kbps);
    const int max_kbps = client_max_kbps > 0 ?
                           (ceiling > 0 ? std::min(client_max_kbps, ceiling) : client_max_kbps) :
                           (ceiling > 0 ? ceiling : std::max(0, preset_max_kbps));
    int min_kbps = client_min_kbps > 0 ? client_min_kbps : std::max(0, preset_min_kbps);
    if (max_kbps > 0 && min_kbps > max_kbps) {
      min_kbps = max_kbps;
    }
    return {min_kbps, max_kbps};
  }

  int resolve_host_ceiling_target_kbps(
    bool abr_enabled,
    int abr_current_kbps,
    int wanted_kbps,
    int host_max_bitrate_kbps
  ) {
    const int cap = std::max(0, host_max_bitrate_kbps);
    if (abr_enabled) {
      if (abr_current_kbps <= 0) {
        return 0;
      }
      return (cap > 0) ? std::min(abr_current_kbps, cap) : abr_current_kbps;
    }
    if (wanted_kbps <= 0) {
      return 0;
    }
    int target = (cap > 0) ? std::min(wanted_kbps, cap) : wanted_kbps;
    const int floor_kbps = (cap > 0 && cap < dynamic_param::min_bitrate_kbps) ?
                             std::max(1, cap) :
                             dynamic_param::min_bitrate_kbps;
    return std::max(target, floor_kbps);
  }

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

    session_state_t state;
    state.config = cfg;
    state.config.enabled = true;
    state.client_min_kbps = cfg.client_min_kbps >= 0 ? cfg.client_min_kbps : std::max(0, cfg.min_bitrate_kbps);
    state.client_max_kbps = cfg.client_max_kbps >= 0 ? cfg.client_max_kbps : std::max(0, cfg.max_bitrate_kbps);
    state.preset_min_kbps = 2000;
    state.preset_max_kbps = 150000;
    state.current_bitrate_kbps = initial_bitrate_kbps;
    apply_range(state, host_max_bitrate_kbps);

    std::lock_guard lg {g_mutex};
    g_sessions[client_key] = std::move(state);
  }

  void apply_host_ceiling(int host_max_bitrate_kbps) {
    std::lock_guard lg {g_mutex};
    for (auto &[client_key, state] : g_sessions) {
      (void) client_key;
      if (!state.config.enabled) {
        continue;
      }
      apply_range(state, host_max_bitrate_kbps);
    }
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

  std::optional<bitrate_range_t> current_range(const std::string &client_key) {
    std::lock_guard lg {g_mutex};
    const auto it = g_sessions.find(client_key);
    if (it == g_sessions.end() || !it->second.config.enabled) {
      return std::nullopt;
    }
    return bitrate_range_t {
      it->second.config.min_bitrate_kbps,
      it->second.config.max_bitrate_kbps,
    };
  }

  int current_bitrate(const std::string &client_key) {
    std::lock_guard lg {g_mutex};
    const auto it = g_sessions.find(client_key);
    if (it == g_sessions.end() || !it->second.config.enabled) {
      return 0;
    }
    return it->second.current_bitrate_kbps;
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
    const int requested = std::clamp(bitrate_kbps, dynamic_param::min_bitrate_kbps, dynamic_param::max_bitrate_kbps);
    it->second.client_max_kbps = requested;
    if (it->second.client_min_kbps > 0 && it->second.client_min_kbps > requested) {
      it->second.client_min_kbps = requested;
    }
    apply_range(it->second, host_max_bitrate_kbps);
    it->second.current_bitrate_kbps = it->second.config.max_bitrate_kbps;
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

    if (raw_feedback.current_bitrate_kbps > 0) {
      state.current_bitrate_kbps = std::clamp(
        raw_feedback.current_bitrate_kbps,
        cfg.min_bitrate_kbps,
        cfg.max_bitrate_kbps
      );
    }

    const double loss = std::isfinite(raw_feedback.packet_loss) ?
                          std::clamp(raw_feedback.packet_loss, 0.0, 100.0) :
                          0.0;
    const int current = state.current_bitrate_kbps;

    const bool cooldown_elapsed = !state.last_adjust_time ||
                                  (now - *state.last_adjust_time) >= std::chrono::seconds(kFallbackIntervalSeconds);

    // Emergency: high packet loss (>5%) bypasses the 3s moderate/probe cooldown immediately,
    // while enforcing a 1s emergency-drop cooldown so 200ms fast RTCP/RTX feedback cannot
    // cascade multiple 30% cuts on the same transient burst before the encoder reacts.
    if (loss > kEmergencyLossPct) {
      state.stable_ticks = 0;
      if (state.last_emergency_drop_time && (now - *state.last_emergency_drop_time) < kEmergencyCooldown) {
        return {0, "cooldown"};
      }
      const int target = std::clamp(
        static_cast<int>(current * kEmergencyDropFactor),
        cfg.min_bitrate_kbps,
        cfg.max_bitrate_kbps
      );
      if (target == current) {
        return {0, "stable"};
      }
      state.current_bitrate_kbps = target;
      state.last_adjust_time = now;
      state.last_emergency_drop_time = now;
      return {target, "fallback: emergency_drop"};
    }

    if (!cooldown_elapsed) {
      if (loss > kModerateLossPct) {
        state.stable_ticks = 0;
      }
      return {0, "cooldown"};
    }

    int target = 0;
    std::string reason = "stable";

    if (loss > kModerateLossPct) {
      state.stable_ticks = 0;
      target = std::clamp(
        static_cast<int>(current * kModerateDropFactor),
        cfg.min_bitrate_kbps,
        cfg.max_bitrate_kbps
      );
      reason = "fallback: moderate_drop";
    } else if (loss < kProbeLossPct) {
      ++state.stable_ticks;
      if (state.stable_ticks >= kProbeStableTicks) {
        target = std::clamp(
          static_cast<int>(current * kProbeUpFactor),
          cfg.min_bitrate_kbps,
          cfg.max_bitrate_kbps
        );
        if (target != current) {
          reason = "fallback: probe_up";
        }
      }
    } else {
      state.stable_ticks = 0;
      return {0, "stable"};
    }

    if (target <= 0 || target == current) {
      return {0, "stable"};
    }

    state.current_bitrate_kbps = target;
    state.last_adjust_time = now;
    return {target, std::move(reason)};
  }
}  // namespace abr
