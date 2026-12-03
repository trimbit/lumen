/**
 * @file src/audio.cpp
 * @brief Definitions for audio capture and encoding.
 */
// standard includes
#include <algorithm>
#include <chrono>
#include <cmath>
#include <thread>

// lib includes
#include <opus/opus_multistream.h>

// local includes
#include "audio.h"
#include "config.h"
#include "globals.h"
#include "logging.h"
#include "platform/common.h"
#include "thread_safe.h"
#include "utility.h"

namespace audio {
  using namespace std::literals;
  using opus_t = util::safe_ptr<OpusMSEncoder, opus_multistream_encoder_destroy>;
  using sample_queue_t = std::shared_ptr<safe::queue_t<std::vector<float>>>;

  static int start_audio_control(audio_ctx_t &ctx);
  static void stop_audio_control(audio_ctx_t &);
  static void apply_surround_params(opus_stream_config_t &stream, const stream_params_t &params);

  int map_stream(int channels, bool quality);

  constexpr auto SAMPLE_RATE = 48000;

  // NOTE: If you adjust the bitrates listed here, make sure to update the
  // corresponding bitrate adjustment logic in rtsp_stream::cmd_announce()
  opus_stream_config_t stream_configs[MAX_STREAM_CONFIG] {
    {
      SAMPLE_RATE,
      2,
      1,
      1,
      platf::speaker::map_stereo,
      96000,
    },
    {
      SAMPLE_RATE,
      2,
      1,
      1,
      platf::speaker::map_stereo,
      512000,
    },
    {
      SAMPLE_RATE,
      6,
      4,
      2,
      platf::speaker::map_surround51,
      256000,
    },
    {
      SAMPLE_RATE,
      6,
      6,
      0,
      platf::speaker::map_surround51,
      1536000,
    },
    {
      SAMPLE_RATE,
      8,
      5,
      3,
      platf::speaker::map_surround71,
      450000,
    },
    {
      SAMPLE_RATE,
      8,
      8,
      0,
      platf::speaker::map_surround71,
      2048000,
    },
  };

  silence_gate_t::silence_gate_t(
    bool continuous_audio,
    int packet_duration_ms,
    float threshold,
    int hangover_ms,
    int initial_warmup_ms
  ):
      _continuous_audio {continuous_audio},
      _hangover_frames {static_cast<std::size_t>(std::max(1, hangover_ms / std::max(1, packet_duration_ms)))},
      _initial_warmup_frames {static_cast<std::size_t>(std::max(0, initial_warmup_ms / std::max(1, packet_duration_ms)))},
      _threshold {threshold} {
  }

  bool silence_gate_t::should_send(const std::vector<float> &samples) {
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

  void encodeThread(sample_queue_t samples, config_t config, void *channel_data) {
    auto packets = mail::man->queue<packet_t>(mail::audio_packets);
    auto stream = stream_configs[map_stream(config.channels, config.flags[config_t::HIGH_QUALITY])];
    if (config.flags[config_t::CUSTOM_SURROUND_PARAMS]) {
      apply_surround_params(stream, config.customStreamParams);
    }

    // Encoding takes place on this thread
    platf::set_thread_name("audio::encode");
    platf::adjust_thread_priority(platf::thread_priority_e::high);

    opus_t opus {opus_multistream_encoder_create(
      stream.sampleRate,
      stream.channelCount,
      stream.streams,
      stream.coupledStreams,
      stream.mapping,
      OPUS_APPLICATION_RESTRICTED_LOWDELAY,
      nullptr
    )};

    const int effective_bitrate = config.bitrate > 0 ? config.bitrate : stream.bitrate;
    const int use_vbr = config.flags[config_t::ENABLE_VBR] ? 1 : 0;

    opus_multistream_encoder_ctl(opus.get(), OPUS_SET_BITRATE(effective_bitrate));
    opus_multistream_encoder_ctl(opus.get(), OPUS_SET_VBR(use_vbr));
    opus_multistream_encoder_ctl(opus.get(), OPUS_SET_INBAND_FEC(1));
    opus_multistream_encoder_ctl(opus.get(), OPUS_SET_PACKET_LOSS_PERC(5));

    BOOST_LOG(info) << "Opus initialized: "sv << stream.sampleRate / 1000 << " kHz, "sv
                    << stream.channelCount << " channels, "sv
                    << effective_bitrate / 1000 << " kbps ("sv
                    << (use_vbr ? "VBR"sv : "CBR"sv) << ", "sv
                    << config.packetDuration << "ms, "sv
                    << (config.flags[config_t::CONTINUOUS_AUDIO] ? "continuous"sv : "silence-gated"sv)
                    << "), LOWDELAY"sv;

    auto frame_size = config.packetDuration * stream.sampleRate / 1000;
    silence_gate_t silence_gate {config.flags[config_t::CONTINUOUS_AUDIO], config.packetDuration};
    while (auto sample = samples->pop()) {
      if (!silence_gate.should_send(*sample)) {
        continue;
      }

      buffer_t packet {1400};

      int bytes = opus_multistream_encode_float(opus.get(), sample->data(), frame_size, std::begin(packet), (opus_int32) packet.size());
      if (bytes < 0) {
        BOOST_LOG(error) << "Couldn't encode audio: "sv << opus_strerror(bytes);
        packets->stop();

        return;
      }

      packet.fake_resize(bytes);
      packets->raise(channel_data, std::move(packet));
    }
  }

  void capture(safe::mail_t mail, config_t config, void *channel_data) {
    auto shutdown_event = mail->event<bool>(mail::shutdown);
    if (!config::audio.stream) {
      shutdown_event->view();
      return;
    }
    auto stream = stream_configs[map_stream(config.channels, config.flags[config_t::HIGH_QUALITY])];
    if (config.flags[config_t::CUSTOM_SURROUND_PARAMS]) {
      apply_surround_params(stream, config.customStreamParams);
    }

    auto ref = get_audio_ctx_ref();
    if (!ref) {
      return;
    }

    auto init_failure_fg = util::fail_guard([&shutdown_event]() {
      BOOST_LOG(error) << "Unable to initialize audio capture. The stream will not have audio."sv;

      // Wait for shutdown to be signalled if we fail init.
      // This allows streaming to continue without audio.
      shutdown_event->view();
    });

    auto &control = ref->control;
    if (!control) {
      return;
    }

    /**
     * @brief Minimum spacing between reports of samples discarded by the bounded sample queue.
     */
    constexpr auto overflow_report_interval = 10s;

    auto report_queue_overflows = [](safe::queue_t<std::vector<float>> &samples, std::uint64_t &reported_out) {
      const auto total = samples.overflow_count();
      if (total == reported_out) {
        return;
      }

      BOOST_LOG(warning) << "Audio: "sv << (total - reported_out) << " samples discarded since the last report, "sv << total << " total"sv;
      reported_out = total;
    };

    // Order of priority:
    // 1. Virtual sink
    // 2. Audio sink
    // 3. Host
    std::string *sink = &ref->sink.host;
    if (!config::audio.sink.empty()) {
      sink = &config::audio.sink;
    }

    // Prefer the virtual sink if host playback is disabled or there's no other sink
    if (ref->sink.null && (!config.flags[config_t::HOST_AUDIO] || sink->empty())) {
      auto &null = *ref->sink.null;
      switch (stream.channelCount) {
        case 2:
          sink = &null.stereo;
          break;
        case 6:
          sink = &null.surround51;
          break;
        case 8:
          sink = &null.surround71;
          break;
      }
    }

    // Only the first to start a session may change the default sink
    if (!ref->sink_flag->exchange(true, std::memory_order_acquire)) {
      // If the selected sink is different than the current one, change sinks.
      ref->restore_sink = ref->sink.host != *sink;
      if (ref->restore_sink) {
        if (control->set_sink(*sink)) {
          return;
        }
      }
    }

    auto frame_size = config.packetDuration * stream.sampleRate / 1000;
    bool host_audio = config.flags[config_t::HOST_AUDIO];
    bool continuous_audio = config.flags[config_t::CONTINUOUS_AUDIO];
    auto mic = control->microphone(stream.mapping, stream.channelCount, stream.sampleRate, frame_size, continuous_audio, host_audio);
    if (!mic) {
      return;
    }

    // Audio is initialized, so we don't want to print the failure message
    init_failure_fg.disable();

    // Capture takes place on this thread
    platf::adjust_thread_priority(platf::thread_priority_e::critical);

    // drop_one_oldest rather than the default drop_oldest: this queue holds 30 frames of audio,
    // and clearing all of it at once is a 150ms hole in the client's audio whenever the encoder
    // thread falls behind. Dropping one frame at a time keeps the stream continuous.
    auto samples = std::make_shared<sample_queue_t::element_type>(30, safe::queue_t<std::vector<float>>::overflow_policy_e::drop_one_oldest);
    std::thread thread {encodeThread, samples, config, channel_data};

    auto fg = util::fail_guard([&]() {
      samples->stop();
      thread.join();

      shutdown_event->view();
    });

    int samples_per_frame = frame_size * stream.channelCount;
    std::uint64_t reported_overflows {};
    auto next_overflow_report = std::chrono::steady_clock::now() + overflow_report_interval;

    while (!shutdown_event->peek()) {
      std::vector<float> sample_buffer;
      sample_buffer.resize(samples_per_frame);

      if (auto now = std::chrono::steady_clock::now(); now >= next_overflow_report) {
        next_overflow_report = now + overflow_report_interval;
        report_queue_overflows(*samples, reported_overflows);
      }

      auto status = mic->sample(sample_buffer);
      switch (status) {
        case platf::capture_e::ok:
          break;
        case platf::capture_e::timeout:
          // The platform produced no samples within its wait window and handed back silence.
          // Submitting it keeps the client fed at the expected rate; skipping the frame would
          // turn a short capture hiccup into an audible gap.
          break;
        case platf::capture_e::reinit:
          BOOST_LOG(info) << "Reinitializing audio capture"sv;
          mic.reset();
          do {
            mic = control->microphone(stream.mapping, stream.channelCount, stream.sampleRate, frame_size, continuous_audio, host_audio);
            if (!mic) {
              BOOST_LOG(warning) << "Couldn't re-initialize audio input"sv;
            }
          } while (!mic && !shutdown_event->view(5s));
          continue;
        default:
          return;
      }

      samples->raise(std::move(sample_buffer));
    }
  }

  namespace {
    auto control_shared = safe::make_shared<audio_ctx_t>(start_audio_control, stop_audio_control);
  }

  audio_ctx_ref_t get_audio_ctx_ref() {
    return control_shared.ref();
  }

  audio_ctx_ref_t try_get_audio_ctx_ref() {
    return control_shared.try_ref();
  }

  bool is_audio_ctx_sink_available(const audio_ctx_t &ctx) {
    if (!ctx.control) {
      return false;
    }

    const std::string &sink = ctx.sink.host.empty() ? config::audio.sink : ctx.sink.host;
    if (sink.empty()) {
      return false;
    }

    return ctx.control->is_sink_available(sink);
  }

  int map_stream(int channels, bool quality) {
    int shift = quality ? 1 : 0;
    switch (channels) {
      case 2:
        return STEREO + shift;
      case 6:
        return SURROUND51 + shift;
      case 8:
        return SURROUND71 + shift;
    }
    return STEREO;
  }

  int start_audio_control(audio_ctx_t &ctx) {
    auto fg = util::fail_guard([]() {
      BOOST_LOG(warning) << "There will be no audio"sv;
    });

    ctx.sink_flag = std::make_unique<std::atomic_bool>(false);

    // The default sink has not been replaced yet.
    ctx.restore_sink = false;

    if (!(ctx.control = platf::audio_control())) {
      return 0;
    }

    auto sink = ctx.control->sink_info();
    if (!sink) {
      // Let the calling code know it failed
      ctx.control.reset();
      return 0;
    }

    ctx.sink = std::move(*sink);

    fg.disable();
    return 0;
  }

  void stop_audio_control(audio_ctx_t &ctx) {
    // restore audio-sink if applicable
    if (!ctx.restore_sink) {
      return;
    }

    // Change back to the host sink, unless there was none
    const std::string &sink = ctx.sink.host.empty() ? config::audio.sink : ctx.sink.host;
    if (!sink.empty()) {
      // Best effort, it's allowed to fail
      ctx.control->set_sink(sink);
    }
  }

  void apply_surround_params(opus_stream_config_t &stream, const stream_params_t &params) {
    stream.channelCount = params.channelCount;
    stream.streams = params.streams;
    stream.coupledStreams = params.coupledStreams;
    stream.mapping = params.mapping;
  }

  int init_mic_redirect_device() {
    auto ref = try_get_audio_ctx_ref();
    if (!ref || !ref->control) {
      return -1;
    }
    return ref->control->init_mic_redirect_device();
  }

  void release_mic_redirect_device() {
    auto ref = try_get_audio_ctx_ref();
    if (!ref || !ref->control) {
      return;
    }
    ref->control->release_mic_redirect_device();
  }

  int write_mic_pcm(const std::int16_t *samples, std::size_t frame_count) {
    auto ref = try_get_audio_ctx_ref();
    if (!ref || !ref->control) {
      return -1;
    }
    return ref->control->write_mic_pcm(samples, frame_count);
  }
}  // namespace audio
