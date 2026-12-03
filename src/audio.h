/**
 * @file src/audio.h
 * @brief Declarations for audio capture and encoding.
 */
#pragma once

// local includes
#include "platform/common.h"
#include "thread_safe.h"
#include "utility.h"

#include <bitset>
#include <cstddef>
#include <vector>

namespace audio {
  enum stream_config_e : int {
    STEREO,  ///< Stereo
    HIGH_STEREO,  ///< High stereo
    SURROUND51,  ///< Surround 5.1
    HIGH_SURROUND51,  ///< High surround 5.1
    SURROUND71,  ///< Surround 7.1
    HIGH_SURROUND71,  ///< High surround 7.1
    MAX_STREAM_CONFIG  ///< Maximum audio stream configuration
  };

  struct opus_stream_config_t {
    std::int32_t sampleRate;
    int channelCount;
    int streams;
    int coupledStreams;
    const std::uint8_t *mapping;
    int bitrate;
  };

  struct stream_params_t {
    int channelCount;
    int streams;
    int coupledStreams;
    std::uint8_t mapping[8];
  };

  extern opus_stream_config_t stream_configs[MAX_STREAM_CONFIG];

  struct config_t {
    enum flags_e : int {
      HIGH_QUALITY,  ///< High quality audio
      HOST_AUDIO,  ///< Host audio
      CUSTOM_SURROUND_PARAMS,  ///< Custom surround parameters
      CONTINUOUS_AUDIO,  ///< Continuous audio
      ENABLE_VBR,  ///< Use variable bitrate (VBR) instead of CBR
      MAX_FLAGS  ///< Maximum number of flags
    };

    int packetDuration;
    int channels;
    int mask;

    stream_params_t customStreamParams;

    std::bitset<MAX_FLAGS> flags;

    int bitrate = 0;  ///< Optional target bitrate override in bps (0 = use preset stream_configs)
  };

  struct audio_ctx_t {
    // We want to change the sink for the first stream only
    std::unique_ptr<std::atomic_bool> sink_flag;

    std::unique_ptr<platf::audio_control_t> control;

    bool restore_sink;
    platf::sink_t sink;
  };

  using buffer_t = util::buffer_t<std::uint8_t>;
  using packet_t = std::pair<void *, buffer_t>;
  using audio_ctx_ref_t = safe::shared_t<audio_ctx_t>::ptr_t;

  /**
   * @brief Suppresses sustained silent audio frames when continuous audio is not requested.
   * @details Keeps an initial warmup window for client stream resync, then holds a trailing
   *          hangover and enters suppression only on a 4-packet audio FEC block boundary so
   *          audio Reed-Solomon parity blocks stay cleanly aligned.
   */
  class silence_gate_t {
  public:
    static constexpr std::size_t fec_block_size = 4;  ///< Matches RTPA_DATA_SHARDS
    static constexpr float default_threshold = 1e-4f;  ///< ~-80 dBFS
    static constexpr int default_hangover_ms = 500;
    static constexpr int default_initial_warmup_ms = 1000;

    explicit silence_gate_t(
      bool continuous_audio,
      int packet_duration_ms,
      float threshold = default_threshold,
      int hangover_ms = default_hangover_ms,
      int initial_warmup_ms = default_initial_warmup_ms
    );

    bool should_send(const std::vector<float> &samples);

    bool suppressed() const {
      return _suppressed;
    }

  private:
    bool _continuous_audio;
    std::size_t _hangover_frames;
    std::size_t _initial_warmup_frames;
    float _threshold;
    std::size_t _total_sent_frames {0};
    std::size_t _consecutive_silent_frames {0};
    std::size_t _frames_in_block {0};
    bool _suppressed {false};
  };

  void capture(safe::mail_t mail, config_t config, void *channel_data);

  /**
   * @brief Get the reference to the audio context.
   * @returns A shared pointer reference to audio context.
   * @note Aside from the configuration purposes, it can be used to extend the
   *       audio sink lifetime to capture sink earlier and restore it later.
   *
   * @examples
   * audio_ctx_ref_t audio = get_audio_ctx_ref()
   * @examples_end
   */
  audio_ctx_ref_t get_audio_ctx_ref();

  /**
   * @brief Atomically acquire an audio context reference only if one is already active.
   */
  audio_ctx_ref_t try_get_audio_ctx_ref();

  /**
   * @brief Check if the audio sink held by audio context is available.
   * @returns True if available (and can probably be restored), false otherwise.
   * @note Useful for delaying the release of audio context shared pointer (which
   *       tries to restore original sink).
   *
   * @examples
   * audio_ctx_ref_t audio = get_audio_ctx_ref()
   * if (audio.get()) {
   *     return is_audio_ctx_sink_available(*audio.get());
   * }
   * return false;
   * @examples_end
   */
  bool is_audio_ctx_sink_available(const audio_ctx_t &ctx);

  int init_mic_redirect_device();
  void release_mic_redirect_device();
  int write_mic_pcm(const std::int16_t *samples, std::size_t frame_count);
}  // namespace audio
