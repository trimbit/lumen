/**
 * @file globals.h
 * @brief Declarations for globally accessible variables and functions.
 */
#pragma once

// standard includes
#include <mutex>

// local includes
#include "entry_handler.h"
#include "thread_pool.h"

/**
 * @brief The encryption flag for microphone data.
 */
#define SS_ENC_MIC 0x08

/**
 * @brief A thread pool for processing tasks.
 */
extern thread_pool_util::ThreadPool task_pool;

/**
 * @brief A boolean flag to indicate whether the cursor should be displayed.
 */
extern bool display_cursor;

/**
 * @brief Mutex serializing cross-thread updates to `display_cursor`.
 */
inline std::mutex display_cursor_mutex;

#ifdef _WIN32
  // Declare global singleton used for NVIDIA control panel modifications
  #include "platform/windows/nvprefs/nvprefs_interface.h"

/**
 * @brief A global singleton used for NVIDIA control panel modifications.
 */
extern nvprefs::nvprefs_interface nvprefs_instance;
#endif

/**
 * @brief Handles process-wide communication.
 */
namespace mail {
#define MAIL(x) \
  constexpr auto x = std::string_view { \
    #x \
  }

  /**
   * @brief A process-wide communication mechanism.
   */
  extern safe::mail_t man;

  // Global mail
  MAIL(shutdown);
  MAIL(broadcast_shutdown);
  MAIL(video_packets);
  MAIL(audio_packets);
  MAIL(switch_display);
  MAIL(switch_cursor);
  MAIL(reinit_capture);

  // Local mail
  MAIL(touch_port);
  MAIL(idr);
  MAIL(video_resize);
  MAIL(invalidate_ref_frames);
  MAIL(bitrate);
  MAIL(fps_cap);
  MAIL(host_bitrate_notify);
  MAIL(gamepad_feedback);
  MAIL(hdr);
#undef MAIL

}  // namespace mail
