/**
 * @file src/webrtc/webrtc_host.cpp
 * @brief Thin macOS host interface for WebRTC application launch, display preparation,
 *        virtual-display scale overrides, and temporary host cursor visibility overrides.
 */

// local includes
#include "webrtc_host.h"
#include "src/config.h"
#include "src/globals.h"
#include "src/logging.h"
#include "src/process.h"
#include "src/stream.h"

// standard includes
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>

using namespace std::literals;

namespace webrtc {
  namespace {
    std::mutex g_host_pending_mutex;
    std::unordered_set<std::uint64_t> g_pending_host_tokens;
    host_cursor_override_t g_host_cursor_override;
  }  // namespace

  std::vector<app_summary_t> list_apps() {
    std::vector<app_summary_t> result;
    const auto &apps = proc::proc.get_apps();
    result.reserve(apps.size());
    for (const auto &app : apps) {
      result.push_back(app_summary_t {app.id, app.name});
    }
    return result;
  }

  std::string get_app_name(int appid) {
    const auto target = std::to_string(appid);
    for (const auto &app : proc::proc.get_apps()) {
      if (app.id == target) {
        return app.name;
      }
    }
    return {};
  }

  int running_app_id() {
    return proc::proc.running();
  }

  int resolve_appid(int requested_appid) {
    const auto apps = list_apps();
    if (apps.empty()) {
      return 0;
    }

    if (requested_appid > 0) {
      const auto target_str = std::to_string(requested_appid);
      for (const auto &app : apps) {
        if (app.id == target_str) {
          return requested_appid;
        }
      }
    }

    if (requested_appid >= 0 && static_cast<std::size_t>(requested_appid) < apps.size()) {
      try {
        return std::stoi(apps[static_cast<std::size_t>(requested_appid)].id);
      } catch (...) {
      }
    }

    try {
      return std::stoi(apps.front().id);
    } catch (...) {
      return 0;
    }
  }

  host_prepare_result_t prepare_host_session(
    std::shared_ptr<rtsp_stream::launch_session_t> launch_session,
    int appid,
    bool execute_app
  ) {
    auto prep = stream::prepare_host_session(std::move(launch_session), appid, execute_app, true);
    host_prepare_result_t result {};
    result.ok = prep.ok;
    result.status_code = prep.status_code;
    result.status_message = std::move(prep.status_message);
    result.configured_display = prep.configured_display;
    result.launched_app = prep.launched_app;
    result.pending_token = prep.pending_token;
    if (result.ok && result.pending_token != 0) {
      std::lock_guard lg {g_host_pending_mutex};
      g_pending_host_tokens.insert(result.pending_token);
    }
    return result;
  }

  void release_pending_host_session(
    std::uint64_t token,
    bool restore_display,
    bool terminate_launched_app
  ) {
    if (token != 0) {
      std::lock_guard lg {g_host_pending_mutex};
      g_pending_host_tokens.erase(token);
    }
    stream::release_pending_host_session(token, restore_display, terminate_launched_app);
  }

  void release_stopped_host_session() {
    // On macOS, stream::session::stop() already reverts display/virtual-display state
    // once total_active_session_count() reaches zero.
  }

  bool has_pending_host_sessions() {
    std::lock_guard lg {g_host_pending_mutex};
    return !g_pending_host_tokens.empty();
  }

  std::string set_virtual_display_scale_override(std::string_view unique_id, double scale) {
    if (scale < 1.0 || scale > 2.0) {
      return {};
    }
    std::string key = config::normalize_virtual_display_client_id(std::string(unique_id));
    if (!key.empty()) {
      config::set_virtual_display_scale_override(key, scale);
    }
    return key;
  }

  void clear_virtual_display_scale_override(const std::string &scale_override_key) {
    if (!scale_override_key.empty()) {
      config::erase_virtual_display_scale_override(scale_override_key);
    }
  }

  bool host_cursor_override_t::compute_effective_locked() const noexcept {
    bool any_hide = false;
    for (const auto &[_, pref] : prefs_) {
      if (pref == session_cursor_pref_e::show) {
        return true;
      }
      if (pref == session_cursor_pref_e::hide) {
        any_hide = true;
      }
    }
    return any_hide ? false : saved_base_cursor_;
  }

  bool host_cursor_override_t::set_session_pref(
    std::string_view session_id,
    session_cursor_pref_e pref,
    bool current_display_cursor
  ) {
    if (pref == session_cursor_pref_e::none) {
      const auto restored = clear_session(session_id, current_display_cursor);
      return restored.value_or(current_display_cursor);
    }
    if (!has_saved_base_) {
      has_saved_base_ = true;
      saved_base_cursor_ = current_display_cursor;
    }
    prefs_[std::string(session_id)] = pref;
    return compute_effective_locked();
  }

  std::optional<bool> host_cursor_override_t::clear_session(
    std::string_view session_id,
    bool current_display_cursor
  ) {
    const auto it = prefs_.find(std::string(session_id));
    if (it == prefs_.end()) {
      return std::nullopt;
    }
    prefs_.erase(it);
    if (prefs_.empty()) {
      const bool base = has_saved_base_ ? saved_base_cursor_ : current_display_cursor;
      has_saved_base_ = false;
      return base;
    }
    return compute_effective_locked();
  }

  bool apply_session_host_cursor_pref(std::string_view session_id, session_cursor_pref_e pref) {
    bool effective = true;
    bool changed = false;
    {
      std::lock_guard lg {display_cursor_mutex};
      const bool prev = display_cursor;
      effective = g_host_cursor_override.set_session_pref(session_id, pref, prev);
      display_cursor = effective;
      changed = (effective != prev);
    }
    if (changed) {
      mail::man->event<bool>(mail::switch_cursor)->raise(effective);
    }
    return effective;
  }

  void release_session_host_cursor_pref(std::string_view session_id) {
    std::optional<bool> restored;
    bool changed = false;
    {
      std::lock_guard lg {display_cursor_mutex};
      const bool prev = display_cursor;
      restored = g_host_cursor_override.clear_session(session_id, prev);
      if (restored.has_value()) {
        display_cursor = *restored;
        changed = (*restored != prev);
      }
    }
    if (changed && restored.has_value()) {
      BOOST_LOG(info) << "WebRTC ["sv << session_id << "]: restored host cursor="sv
                      << (*restored ? "on"sv : "off"sv);
      mail::man->event<bool>(mail::switch_cursor)->raise(*restored);
    }
  }
}  // namespace webrtc
