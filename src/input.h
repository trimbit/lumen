/**
 * @file src/input.h
 * @brief Declarations for gamepad, keyboard, and mouse input handling.
 */
#pragma once

// standard includes
#include <chrono>
#include <functional>
#include <optional>
#include <span>

// local includes
#include "platform/common.h"
#include "thread_safe.h"

namespace input {
  struct input_t;

  void print(void *input);
  void reset(std::shared_ptr<input_t> &input);
  void passthrough(std::shared_ptr<input_t> &input, std::vector<std::uint8_t> &&input_data);

  /**
   * @brief Record remote user input activity timestamp for idle frame pacing.
   */
  void mark_activity(std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now()) noexcept;

  /**
   * @brief Return the most recent remote user input activity timestamp, if any.
   */
  std::optional<std::chrono::steady_clock::time_point> last_activity_time() noexcept;

  [[nodiscard]] std::unique_ptr<platf::deinit_t> init();

  bool probe_gamepads();

  std::shared_ptr<input_t> alloc(safe::mail_t mail);

#ifdef SUNSHINE_TESTS
  namespace testing {
    bool is_valid_input_packet(std::span<const std::uint8_t> packet);
    bool should_forward_repeated_key_down(std::uint8_t flags);
  }  // namespace testing
#endif

  struct touch_port_t: public platf::touch_port_t {
    int env_width, env_height;

    // Offset x and y coordinates of the client
    float client_offsetX, client_offsetY;

    float scalar_inv, scalar_tpcoords;

    int env_logical_width, env_logical_height;

    explicit operator bool() const {
      return width != 0 && height != 0 && env_width != 0 && env_height != 0;
    }
  };

  /**
   * @brief Scale the ellipse axes according to the provided size.
   * @param val The major and minor axis pair.
   * @param rotation The rotation value from the touch/pen event.
   * @param scalar The scalar cartesian coordinate pair.
   * @return The major and minor axis pair.
   */
  std::pair<float, float> scale_client_contact_area(const std::pair<float, float> &val, uint16_t rotation, const std::pair<float, float> &scalar);
}  // namespace input
