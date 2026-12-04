/**
 * @file src/webrtc/webrtc_host.h
 * @brief Thin macOS host interface for WebRTC application launch, display preparation,
 *        virtual-display scale overrides, and temporary host cursor visibility overrides.
 */
#pragma once

// standard includes
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// local includes
#include "src/rtsp.h"

namespace webrtc {
  struct app_summary_t {
    std::string id;
    std::string name;
  };

  /**
   * @brief Return the lightweight list of configured host applications (id + name).
   */
  std::vector<app_summary_t> list_apps();

  /**
   * @brief Look up a configured application name by numeric app ID.
   */
  std::string get_app_name(int appid);

  /**
   * @brief Return the numeric ID of the currently running application, or 0 if none.
   */
  int running_app_id();

  /**
   * @brief Resolve a requested WebRTC appid against the host application list.
   */
  int resolve_appid(int requested_appid);

  struct host_prepare_result_t {
    bool ok = false;
    int status_code = 500;
    std::string status_message;
    bool configured_display = false;
    bool launched_app = false;
    std::uint64_t pending_token = 0;
  };

  /**
   * @brief Prepare host display, probe encoders, create virtual display, and optionally execute app.
   */
  host_prepare_result_t prepare_host_session(
    std::shared_ptr<rtsp_stream::launch_session_t> launch_session,
    int appid,
    bool execute_app
  );

  /**
   * @brief Release a pending host-preparation token and optionally roll back display/app state.
   */
  void release_pending_host_session(
    std::uint64_t token,
    bool restore_display,
    bool terminate_launched_app
  );

  /**
   * @brief Tear down WebRTC-owned host state once an active session stops (hook matching Windows host API).
   */
  void release_stopped_host_session();

  /**
   * @brief Return true if a WebRTC session is currently holding a pending host-preparation token.
   */
  bool has_pending_host_sessions();

  /**
   * @brief Register a temporary virtual-display scale override for a WebRTC client unique_id.
   * @return The normalized override key (empty if no override was registered).
   */
  std::string set_virtual_display_scale_override(std::string_view unique_id, double scale);

  /**
   * @brief Remove a previously registered virtual-display scale override key.
   */
  void clear_virtual_display_scale_override(const std::string &scale_override_key);

  enum class session_cursor_pref_e {
    none,  ///< Session has not requested a host cursor override.
    show,  ///< Session explicitly wants the remote host cursor visible in video.
    hide,  ///< Session uses local synced cursor and wants host cursor hidden in video.
  };

  /**
   * @brief Coordinates temporary per-session host cursor visibility overrides across WebRTC sessions.
   *
   * Never mutates persistent sunshine.conf settings; restores the original host cursor state
   * as soon as all overriding WebRTC sessions disconnect or clear their override.
   */
  class host_cursor_override_t {
  public:
    /**
     * @brief Update or clear a session's host cursor preference.
     * @param session_id Unique WebRTC session identifier.
     * @param pref Desired preference (`none` clears the session's override).
     * @param current_display_cursor Current global `display_cursor` value before this update.
     * @return The resulting effective `display_cursor` value.
     */
    bool set_session_pref(std::string_view session_id, session_cursor_pref_e pref, bool current_display_cursor);

    /**
     * @brief Remove a session when it closes, restoring the baseline host cursor if no overrides remain.
     */
    std::optional<bool> clear_session(std::string_view session_id, bool current_display_cursor);

    [[nodiscard]] std::size_t active_override_count() const noexcept {
      return prefs_.size();
    }

  private:
    [[nodiscard]] bool compute_effective_locked() const noexcept;

    bool has_saved_base_ = false;
    bool saved_base_cursor_ = true;
    std::unordered_map<std::string, session_cursor_pref_e> prefs_;
  };

  /**
   * @brief Apply a session's host cursor preference and broadcast cursor visibility change if needed.
   */
  bool apply_session_host_cursor_pref(std::string_view session_id, session_cursor_pref_e pref);

  /**
   * @brief Release a session's host cursor preference and restore baseline visibility when no overrides remain.
   */
  void release_session_host_cursor_pref(std::string_view session_id);
}  // namespace webrtc
