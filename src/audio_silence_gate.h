/**
 * @file src/audio_silence_gate.h
 * @brief FEC-aligned audio silence gate for power/bandwidth saving during sustained silence.
 *
 * Keeps an initial warmup window for client stream resynchronization, then holds a
 * trailing hangover and enters suppression only on a 4-packet audio FEC block boundary
 * so Moonlight audio Reed-Solomon parity blocks stay cleanly aligned and WebRTC DTX/RTP
 * clock resync triggers cleanly on wake.
 */
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace audio {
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
    )
        : _continuous_audio { continuous_audio },
          _hangover_frames { static_cast<std::size_t>(std::max(1, hangover_ms / std::max(1, packet_duration_ms))) },
          _initial_warmup_frames { static_cast<std::size_t>(std::max(0, initial_warmup_ms / std::max(1, packet_duration_ms))) },
          _threshold { threshold } {}

    [[nodiscard]] bool
    should_send(const std::vector<float> &samples) {
      if (_continuous_audio) {
        return true;
      }

      const bool is_silent = std::none_of(samples.begin(), samples.end(), [this](float s) {
        return std::fabs(s) >= _threshold;
      });

      if (!is_silent) {
        _consecutive_silent_frames = 0;
        _suppressed = false;
        _frames_in_block = (_frames_in_block + 1) % fec_block_size;
        ++_total_sent_frames;
        return true;
      }

      if (_suppressed) {
        return false;
      }

      ++_consecutive_silent_frames;
      if (_total_sent_frames >= _initial_warmup_frames &&
          _consecutive_silent_frames > _hangover_frames &&
          _frames_in_block == 0) {
        _suppressed = true;
        return false;
      }

      _frames_in_block = (_frames_in_block + 1) % fec_block_size;
      ++_total_sent_frames;
      return true;
    }

    [[nodiscard]] bool
    suppressed() const noexcept {
      return _suppressed;
    }

  private:
    bool _continuous_audio;
    std::size_t _hangover_frames;
    std::size_t _initial_warmup_frames;
    float _threshold;
    std::size_t _total_sent_frames { 0 };
    std::size_t _consecutive_silent_frames { 0 };
    std::size_t _frames_in_block { 0 };
    bool _suppressed { false };
  };
}  // namespace audio
