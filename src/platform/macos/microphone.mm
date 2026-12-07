/**
 * @file src/platform/macos/microphone.mm
 * @brief Definitions for microphone/audio capture and virtual microphone output on macOS.
 * @details Supports:
 *   - System audio capture via Core Audio System Tap (macOS 14.2+, preferred, with drift compensation & host mute)
 *   - System audio capture via ScreenCaptureKit (macOS 12.3+, fallback)
 *   - BlackHole / physical microphone capture via AVFoundation
 *   - Virtual microphone output via CoreAudio AUHAL (e.g. BlackHole 2ch / Lumen Microphone)
 */
// standard includes
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// platform includes
#import <AudioToolbox/AudioToolbox.h>
#import <CoreAudio/CoreAudio.h>

// local includes
#include "src/config.h"
#include "src/globals.h"
#include "src/logging.h"
#include "src/platform/common.h"
#include "src/platform/macos/audio_capture.h"
#include "src/platform/macos/audio_consumer_gate.h"
#include "src/platform/macos/av_audio.h"
#include "src/platform/macos/sc_audio.h"

namespace platf {
  using namespace std::literals;

  namespace {
    constexpr std::uint32_t kMicSampleRate = 48000;
    constexpr std::uint32_t kMicFrameSamples = 960;  // 20 ms @ 48 kHz
    constexpr std::uint32_t kMicRingBufferFrames = 12;  // 240 ms bounded ring buffer
    constexpr std::uint32_t kMicRingBufferBytes = kMicFrameSamples * sizeof(std::int16_t) * kMicRingBufferFrames;
    constexpr std::uint32_t kMicOutputChannels = 2;  // Duplicate mono to L+R for stereo virtual devices
    constexpr std::chrono::milliseconds kMicAudioUnitInitTimeout {3000};
    constexpr std::chrono::milliseconds kMicAudioUnitInitPollInterval {50};

    std::string cfstring_to_utf8(CFStringRef str) {
      if (!str) {
        return {};
      }
      CFIndex length = CFStringGetLength(str);
      CFIndex max_size = CFStringGetMaximumSizeForEncoding(length, kCFStringEncodingUTF8) + 1;
      std::string buffer(static_cast<std::size_t>(max_size), '\0');
      if (CFStringGetCString(str, buffer.data(), max_size, kCFStringEncodingUTF8)) {
        buffer.resize(std::strlen(buffer.c_str()));
        return buffer;
      }
      return {};
    }

    std::string to_lower_ascii(std::string_view input) {
      std::string out(input);
      std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
      });
      return out;
    }

    bool contains_case_insensitive(std::string_view haystack, std::string_view needle) {
      if (needle.empty()) {
        return false;
      }
      return to_lower_ascii(haystack).find(to_lower_ascii(needle)) != std::string::npos;
    }

    std::string get_audio_device_string_property(AudioDeviceID device_id, AudioObjectPropertySelector selector) {
      AudioObjectPropertyAddress addr {
        selector,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
      };
      CFStringRef value = nullptr;
      UInt32 size = sizeof(value);
      OSStatus status = AudioObjectGetPropertyData(device_id, &addr, 0, nullptr, &size, &value);
      if (status != noErr || !value) {
        return {};
      }
      std::string result = cfstring_to_utf8(value);
      CFRelease(value);
      return result;
    }

    std::uint32_t get_audio_device_channel_count(AudioDeviceID device_id, AudioObjectPropertyScope scope) {
      AudioObjectPropertyAddress addr {
        kAudioDevicePropertyStreamConfiguration,
        scope,
        kAudioObjectPropertyElementMain
      };
      UInt32 size = 0;
      if (AudioObjectGetPropertyDataSize(device_id, &addr, 0, nullptr, &size) != noErr || size == 0) {
        return 0;
      }
      std::vector<std::uint8_t> storage(size);
      auto *buffer_list = reinterpret_cast<AudioBufferList *>(storage.data());
      if (AudioObjectGetPropertyData(device_id, &addr, 0, nullptr, &size, buffer_list) != noErr) {
        return 0;
      }
      std::uint32_t channels = 0;
      for (UInt32 i = 0; i < buffer_list->mNumberBuffers; ++i) {
        channels += buffer_list->mBuffers[i].mNumberChannels;
      }
      return channels;
    }

    bool is_audio_device_alive(AudioDeviceID device_id) {
      if (device_id == kAudioObjectUnknown) {
        return false;
      }
      AudioObjectPropertyAddress addr {
        kAudioDevicePropertyDeviceIsAlive,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
      };
      UInt32 alive = 0;
      UInt32 size = sizeof(alive);
      if (AudioObjectGetPropertyData(device_id, &addr, 0, nullptr, &size, &alive) != noErr) {
        return false;
      }
      return alive != 0;
    }

    AudioDeviceID get_default_audio_device(AudioObjectPropertySelector selector) {
      AudioObjectPropertyAddress addr {
        selector,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
      };
      AudioDeviceID device_id = kAudioObjectUnknown;
      UInt32 size = sizeof(device_id);
      if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &addr, 0, nullptr, &size, &device_id) != noErr) {
        return kAudioObjectUnknown;
      }
      return device_id;
    }

    bool set_default_audio_device(AudioObjectPropertySelector selector, AudioDeviceID device_id) {
      if (device_id == kAudioObjectUnknown) {
        return false;
      }
      AudioObjectPropertyAddress addr {
        selector,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
      };
      UInt32 size = sizeof(device_id);
      return AudioObjectSetPropertyData(kAudioObjectSystemObject, &addr, 0, nullptr, size, &device_id) == noErr;
    }

    struct audio_device_info_t {
      AudioDeviceID id {kAudioObjectUnknown};
      std::string name;
      std::string uid;
      std::uint32_t input_channels {0};
      std::uint32_t output_channels {0};
    };

    std::vector<audio_device_info_t> enumerate_audio_devices() {
      AudioObjectPropertyAddress addr {
        kAudioHardwarePropertyDevices,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
      };
      UInt32 size = 0;
      if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &addr, 0, nullptr, &size) != noErr || size == 0) {
        return {};
      }
      const std::size_t count = size / sizeof(AudioDeviceID);
      std::vector<AudioDeviceID> ids(count);
      if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &addr, 0, nullptr, &size, ids.data()) != noErr) {
        return {};
      }
      std::vector<audio_device_info_t> devices;
      devices.reserve(count);
      for (AudioDeviceID id : ids) {
        audio_device_info_t info;
        info.id = id;
        info.name = get_audio_device_string_property(id, kAudioObjectPropertyName);
        info.uid = get_audio_device_string_property(id, kAudioDevicePropertyDeviceUID);
        info.input_channels = get_audio_device_channel_count(id, kAudioDevicePropertyScopeInput);
        info.output_channels = get_audio_device_channel_count(id, kAudioDevicePropertyScopeOutput);
        devices.push_back(std::move(info));
      }
      return devices;
    }

    std::optional<audio_device_info_t> find_virtual_mic_device(std::string_view configured_virtual_sink) {
      const auto devices = enumerate_audio_devices();
      if (!configured_virtual_sink.empty()) {
        for (const auto &dev : devices) {
          if (dev.output_channels > 0 && (dev.name == configured_virtual_sink || dev.uid == configured_virtual_sink)) {
            return dev;
          }
        }
        for (const auto &dev : devices) {
          if (dev.output_channels > 0 &&
              (contains_case_insensitive(dev.name, configured_virtual_sink) ||
               contains_case_insensitive(dev.uid, configured_virtual_sink))) {
            return dev;
          }
        }
        return std::nullopt;
      }

      constexpr std::string_view kPreferredNames[] = {
        "Lumen Microphone"sv,
        "BlackHole 2ch"sv,
        "BlackHole"sv,
        "Soundflower (2ch)"sv,
        "Soundflower"sv,
        "VB-Cable"sv
      };

      for (auto candidate : kPreferredNames) {
        for (const auto &dev : devices) {
          if (dev.output_channels > 0 && dev.input_channels > 0 &&
              (dev.name == candidate || contains_case_insensitive(dev.name, candidate))) {
            return dev;
          }
        }
      }
      return std::nullopt;
    }
  }  // namespace

  /**
   * @brief macOS audio capture via Core Audio System Tap or AVFoundation.
   */
  struct av_mic_t: public mic_t {
    AVAudio *av_audio_capture {};

    ~av_mic_t() override {
      [av_audio_capture release];
    }

    capture_e sample(std::vector<float> &sample_in) override {
      const uint32_t neededBytes = static_cast<uint32_t>(sample_in.size() * sizeof(float));
      uint8_t *dst = reinterpret_cast<uint8_t *>(sample_in.data());

      uint32_t remaining = neededBytes;

      while (remaining > 0) {
        uint32_t avail = 0;
        void *tail = TPCircularBufferTail(&av_audio_capture->audioSampleBuffer, &avail);

        if (avail == 0) {
          const auto wait_started = std::chrono::steady_clock::now();
          const auto status = platf::audio_wait_for_data(
            av_audio_capture->audioSemaphore,
            av_audio_capture->consumerWaiting,
            audio_wait_timeout,
            [this]() {
              uint32_t pending = 0;
              TPCircularBufferTail(&av_audio_capture->audioSampleBuffer, &pending);
              return pending > 0;
            }
          );

          report_audio_wait(status, std::chrono::steady_clock::now() - wait_started);

          if (status == platf::audio_wait_e::timed_out) {
            BOOST_LOG(warning) << "Audio sample timeout - no audio data received within "sv << audio_wait_timeout.count() << "ms"sv;

            // Silence is returned to the pipeline, which still submits the frame, so the client
            // keeps receiving audio at the expected rate instead of a gap
            std::fill(sample_in.begin(), sample_in.end(), 0.0f);
            return capture_e::timeout;
          }

          continue;
        }

        const uint32_t toCopy = (avail < remaining) ? avail : remaining;
        std::memcpy(dst, tail, toCopy);

        TPCircularBufferConsume(&av_audio_capture->audioSampleBuffer, toCopy);

        dst += toCopy;
        remaining -= toCopy;
      }

      return capture_e::ok;
    }

    void report_audio_wait(platf::audio_wait_e status, std::chrono::steady_clock::duration waited) {
      wait_latency_logger.collect_and_log(std::chrono::duration<double, std::milli> {waited}.count());

      if (status == platf::audio_wait_e::spurious) {
        ++stale_wakeups;
      }

      const auto now = std::chrono::steady_clock::now();
      if (now - last_audio_report < audio_report_interval) {
        return;
      }
      last_audio_report = now;

      const auto failures = av_audio_capture->converterFailures.load(std::memory_order_relaxed);
      if (stale_wakeups > 0) {
        BOOST_LOG(warning) << "Audio: "sv << stale_wakeups << " stale wakeups since the last report"sv;
        stale_wakeups = 0;
      }
      if (failures != reported_converter_failures) {
        BOOST_LOG(warning) << "Audio: "sv << failures << " converter failures total, silence substituted for the affected frames"sv;
        reported_converter_failures = failures;
      }
    }

    logging::min_max_avg_periodic_logger<double> wait_latency_logger {debug, "Audio: consumer wait", "ms"};
    static constexpr std::chrono::milliseconds audio_wait_timeout {200};
    static constexpr std::chrono::seconds audio_report_interval {10};

    uint64_t stale_wakeups {};
    uint64_t reported_converter_failures {};
    std::chrono::steady_clock::time_point last_audio_report {std::chrono::steady_clock::now()};
  };

  /**
   * @brief System audio capture using ScreenCaptureKit (macOS 12.3+, fallback)
   */
  struct sc_mic_t: public mic_t {
    SCAudioCapture *sc_audio_capture API_AVAILABLE(macos(12.3)) {};

    ~sc_mic_t() override {
      if (@available(macOS 12.3, *)) {
        [sc_audio_capture release];
      }
    }

    capture_e sample(std::vector<float> &sample_in) override {
      if (@available(macOS 12.3, *)) {
        const auto sample_size = sample_in.size();
        const auto needed_bytes = static_cast<uint32_t>(sample_size * sizeof(float));

        uint32_t length = 0;
        TPCircularBuffer *buffer = [sc_audio_capture getAudioBuffer];
        void *byteSampleBuffer = TPCircularBufferTail(buffer, &length);

        int wait_count = 0;
        while (length < needed_bytes) {
          if (!sc_audio_capture.isCapturing) {
            return capture_e::error;
          }
          [sc_audio_capture.samplesArrivedSignal lock];
          byteSampleBuffer = TPCircularBufferTail(buffer, &length);
          if (length < needed_bytes && sc_audio_capture.isCapturing) {
            [sc_audio_capture.samplesArrivedSignal waitUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.1]];
            byteSampleBuffer = TPCircularBufferTail(buffer, &length);
          }
          [sc_audio_capture.samplesArrivedSignal unlock];
          // After 500ms of no data, return silence with timeout so the caller can check shutdown_event
          if (++wait_count > 5 && length < needed_bytes) {
            std::fill(sample_in.begin(), sample_in.end(), 0.0f);
            return capture_e::timeout;
          }
        }

        std::memcpy(sample_in.data(), byteSampleBuffer, needed_bytes);
        TPCircularBufferConsume(buffer, needed_bytes);

        return capture_e::ok;
      }
      return capture_e::error;
    }
  };

  bool run_bounded_mic_init_step(
    std::chrono::milliseconds timeout,
    std::chrono::milliseconds poll_interval,
    const std::function<bool()> &should_cancel,
    const std::function<void *()> &create_fn,
    const std::function<void(void *)> &dispose_fn,
    std::shared_ptr<std::atomic<bool>> in_flight_flag,
    void *&out_handle
  ) {
    out_handle = nullptr;
    if (!in_flight_flag || !create_fn || !dispose_fn) {
      return false;
    }

    bool expected = false;
    if (!in_flight_flag->compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
      return false;
    }

    struct attempt_state_t {
      std::mutex mutex;
      std::condition_variable cv;
      bool done {false};
      bool abandoned {false};
      void *handle {nullptr};
    };

    auto state = std::make_shared<attempt_state_t>();
    std::thread([state, create_fn, dispose_fn, in_flight_flag]() {
      void *created = create_fn();
      bool should_dispose = false;
      {
        std::lock_guard<std::mutex> lock(state->mutex);
        if (state->abandoned) {
          should_dispose = (created != nullptr);
        } else {
          state->handle = created;
          state->done = true;
        }
      }
      if (should_dispose) {
        dispose_fn(created);
      }
      in_flight_flag->store(false, std::memory_order_release);
      state->cv.notify_all();
    }).detach();

    const auto deadline = std::chrono::steady_clock::now() + timeout;
    const auto effective_poll = poll_interval.count() > 0 ? poll_interval : std::chrono::milliseconds {25};
    std::unique_lock<std::mutex> lock(state->mutex);
    while (!state->done) {
      if (should_cancel && should_cancel()) {
        break;
      }
      const auto now = std::chrono::steady_clock::now();
      if (now >= deadline) {
        break;
      }
      const auto wait_slice = std::min(
        effective_poll,
        std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now) + std::chrono::milliseconds {1}
      );
      state->cv.wait_for(lock, wait_slice, [&]() {
        return state->done;
      });
    }

    if (!state->done) {
      state->abandoned = true;
      return false;
    }

    out_handle = state->handle;
    state->handle = nullptr;
    return out_handle != nullptr;
  }

  struct macos_audio_control_t: public audio_control_t {
    struct mic_ring_state_t {
      TPCircularBuffer ring_buffer {};
      bool ring_initialized {false};
      std::atomic<bool> primed {false};

      ~mic_ring_state_t() {
        if (ring_initialized) {
          TPCircularBufferCleanup(&ring_buffer);
          ring_initialized = false;
        }
      }
    };

    AVCaptureDevice *audio_capture_device {};
    std::mutex mic_redirect_mutex_;
    AudioUnit mic_output_unit_ {nullptr};
    AudioDeviceID mic_device_id_ {kAudioObjectUnknown};
    AudioDeviceID saved_default_input_device_ {kAudioObjectUnknown};
    bool restore_default_input_ {false};
    std::shared_ptr<mic_ring_state_t> mic_ring_state_;
    std::shared_ptr<std::atomic<bool>> mic_init_in_flight_ {std::make_shared<std::atomic<bool>>(false)};
    std::atomic<bool> logged_mic_permission_missing_ {false};
    std::atomic<bool> logged_mic_init_timeout_ {false};
    std::string active_mic_redirect_device_name_;

    static void dispose_mic_audio_unit(AudioUnit unit) {
      if (!unit) {
        return;
      }
      AudioOutputUnitStop(unit);
      AudioUnitUninitialize(unit);
      AudioComponentInstanceDispose(unit);
    }

    static OSStatus mic_render_callback(
      void *in_ref_con,
      AudioUnitRenderActionFlags *io_action_flags,
      const AudioTimeStamp *in_time_stamp,
      UInt32 in_bus_number,
      UInt32 in_number_frames,
      AudioBufferList *io_data
    ) {
      (void) io_action_flags;
      (void) in_time_stamp;
      (void) in_bus_number;

      auto *ring = static_cast<mic_ring_state_t *>(in_ref_con);
      if (!ring || !ring->ring_initialized || !io_data || io_data->mNumberBuffers == 0) {
        return noErr;
      }

      AudioBuffer &out_buf = io_data->mBuffers[0];
      auto *dst = static_cast<float *>(out_buf.mData);
      const UInt32 channels = std::max<UInt32>(1, out_buf.mNumberChannels);
      if (!dst) {
        return noErr;
      }

      uint32_t available_bytes = 0;
      auto *src = static_cast<const std::int16_t *>(TPCircularBufferTail(&ring->ring_buffer, &available_bytes));
      const UInt32 available_frames = src ? static_cast<UInt32>(available_bytes / sizeof(std::int16_t)) : 0;
      if (available_frames == 0) {
        ring->primed.store(false, std::memory_order_relaxed);
      } else if (!ring->primed.load(std::memory_order_relaxed) &&
                 available_frames >= static_cast<UInt32>(kMicFrameSamples * 2)) {
        ring->primed.store(true, std::memory_order_relaxed);
      }

      if (!ring->primed.load(std::memory_order_relaxed)) {
        std::fill_n(dst, in_number_frames * channels, 0.0f);
        out_buf.mDataByteSize = in_number_frames * channels * sizeof(float);
        return noErr;
      }

      const UInt32 frames_to_copy = std::min<UInt32>(in_number_frames, available_frames);

      for (UInt32 frame = 0; frame < frames_to_copy; ++frame) {
        const float sample = static_cast<float>(src[frame]) / 32768.0f;
        for (UInt32 ch = 0; ch < channels; ++ch) {
          dst[frame * channels + ch] = sample;
        }
      }

      if (frames_to_copy > 0) {
        TPCircularBufferConsume(&ring->ring_buffer, static_cast<uint32_t>(frames_to_copy * sizeof(std::int16_t)));
      }

      if (frames_to_copy < in_number_frames) {
        std::fill_n(dst + frames_to_copy * channels, (in_number_frames - frames_to_copy) * channels, 0.0f);
      }

      out_buf.mDataByteSize = in_number_frames * channels * sizeof(float);
      return noErr;
    }

    void release_mic_redirect_device_locked() {
      if (mic_output_unit_) {
        dispose_mic_audio_unit(mic_output_unit_);
        mic_output_unit_ = nullptr;
      }

      mic_ring_state_.reset();

      if (restore_default_input_ && saved_default_input_device_ != kAudioObjectUnknown) {
        const auto current_input = get_default_audio_device(kAudioHardwarePropertyDefaultInputDevice);
        if (current_input == mic_device_id_ && is_audio_device_alive(saved_default_input_device_)) {
          if (set_default_audio_device(kAudioHardwarePropertyDefaultInputDevice, saved_default_input_device_)) {
            BOOST_LOG(info) << "Restored macOS default input device (id="sv << saved_default_input_device_ << ")"sv;
          }
        }
      }

      restore_default_input_ = false;
      saved_default_input_device_ = kAudioObjectUnknown;
      mic_device_id_ = kAudioObjectUnknown;
      active_mic_redirect_device_name_.clear();
    }

  public:
    ~macos_audio_control_t() override {
      std::lock_guard<std::mutex> lock(mic_redirect_mutex_);
      release_mic_redirect_device_locked();
    }

    int set_sink(const std::string &sink) override {
      BOOST_LOG(warning) << "audio_control_t::set_sink() unimplemented: "sv << sink;
      return 0;
    }

    int init_mic_redirect_device() override {
      std::optional<audio_device_info_t> target;
      std::shared_ptr<mic_ring_state_t> ring_state;
      std::shared_ptr<std::atomic<bool>> in_flight_flag;
      {
        std::lock_guard<std::mutex> lock(mic_redirect_mutex_);
        if (mic_output_unit_ && mic_ring_state_ && is_audio_device_alive(mic_device_id_)) {
          return 0;
        }
        release_mic_redirect_device_locked();

        if (mic_init_in_flight_->load(std::memory_order_acquire)) {
          return -1;
        }

        // Preflight macOS Microphone TCC without triggering a blocking prompt.
        const auto mic_auth_status = [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio];
        if (!has_microphone_permission(mic_auth_status)) {
          if (!logged_mic_permission_missing_.exchange(true, std::memory_order_relaxed)) {
            BOOST_LOG(warning) << "Skipping macOS virtual microphone redirect: Microphone TCC permission is not authorized (status="sv
                               << static_cast<long>(mic_auth_status)
                               << "). Grant Microphone access in System Settings -> Privacy & Security -> Microphone."sv;
          }
          return -1;
        }
        logged_mic_permission_missing_.store(false, std::memory_order_relaxed);

        target = find_virtual_mic_device(config::audio.virtual_sink);
        if (!target) {
          if (!config::audio.virtual_sink.empty()) {
            BOOST_LOG(error) << "Configured virtual microphone device '"sv << config::audio.virtual_sink
                             << "' not found. Install BlackHole (brew install blackhole-2ch) or update virtual_sink."sv;
          } else {
            BOOST_LOG(error) << "No virtual microphone loopback device found (e.g. 'BlackHole 2ch' or 'Lumen Microphone'). "
                             << "Install BlackHole with: brew install blackhole-2ch"sv;
          }
          return -1;
        }

        ring_state = std::make_shared<mic_ring_state_t>();
        if (!TPCircularBufferInit(&ring_state->ring_buffer, kMicRingBufferBytes)) {
          BOOST_LOG(error) << "Failed to allocate circular buffer for virtual microphone"sv;
          return -1;
        }
        ring_state->ring_initialized = true;
        in_flight_flag = mic_init_in_flight_;
      }

      // Run CoreAudio AUHAL creation/configuration off-lock with a bounded timeout.
      // On macOS, AudioUnitSetProperty(CurrentDevice) / AudioDeviceCreateIOProcID can
      // stall indefinitely in CoreAudio HAL Mach IPC (_TellServerAboutStreamUsage);
      // bounding the wait ensures micRecvThread and end_broadcast() never hang.
      const AudioDeviceID device_id = target->id;
      const std::string target_name = target->name;
      auto broadcast_shutdown_event = mail::man ? mail::man->event<bool>(mail::broadcast_shutdown) : nullptr;
      auto global_shutdown_event = mail::man ? mail::man->event<bool>(mail::shutdown) : nullptr;

      void *created_handle = nullptr;
      const bool ok = run_bounded_mic_init_step(
        kMicAudioUnitInitTimeout,
        kMicAudioUnitInitPollInterval,
        [broadcast_shutdown_event, global_shutdown_event]() {
          return (broadcast_shutdown_event && broadcast_shutdown_event->peek()) ||
                 (global_shutdown_event && global_shutdown_event->peek());
        },
        [device_id, target_name, ring_state]() -> void * {
          AudioComponentDescription desc {};
          desc.componentType = kAudioUnitType_Output;
          desc.componentSubType = kAudioUnitSubType_HALOutput;
          desc.componentManufacturer = kAudioUnitManufacturer_Apple;

          AudioUnit unit = nullptr;
          AudioComponent comp = AudioComponentFindNext(nullptr, &desc);
          if (!comp || AudioComponentInstanceNew(comp, &unit) != noErr || !unit) {
            BOOST_LOG(error) << "Failed to create HALOutput AudioUnit for virtual microphone"sv;
            return nullptr;
          }

          UInt32 enable_output = 1;
          UInt32 disable_input = 0;
          AudioUnitSetProperty(
            unit,
            kAudioOutputUnitProperty_EnableIO,
            kAudioUnitScope_Output,
            0,
            &enable_output,
            sizeof(enable_output)
          );
          AudioUnitSetProperty(
            unit,
            kAudioOutputUnitProperty_EnableIO,
            kAudioUnitScope_Input,
            1,
            &disable_input,
            sizeof(disable_input)
          );

          AudioDeviceID dev_id = device_id;
          OSStatus status = AudioUnitSetProperty(
            unit,
            kAudioOutputUnitProperty_CurrentDevice,
            kAudioUnitScope_Global,
            0,
            &dev_id,
            sizeof(dev_id)
          );
          if (status != noErr) {
            BOOST_LOG(error) << "Failed to bind HALOutput AudioUnit to device '"sv << target_name << "' (status="sv << status << ")"sv;
            dispose_mic_audio_unit(unit);
            return nullptr;
          }

          AudioStreamBasicDescription stream_format {};
          stream_format.mSampleRate = static_cast<Float64>(kMicSampleRate);
          stream_format.mFormatID = kAudioFormatLinearPCM;
          stream_format.mFormatFlags = kAudioFormatFlagsNativeFloatPacked;
          stream_format.mFramesPerPacket = 1;
          stream_format.mChannelsPerFrame = kMicOutputChannels;
          stream_format.mBitsPerChannel = sizeof(float) * 8;
          stream_format.mBytesPerFrame = kMicOutputChannels * sizeof(float);
          stream_format.mBytesPerPacket = stream_format.mBytesPerFrame;

          status = AudioUnitSetProperty(
            unit,
            kAudioUnitProperty_StreamFormat,
            kAudioUnitScope_Input,
            0,
            &stream_format,
            sizeof(stream_format)
          );
          if (status != noErr) {
            BOOST_LOG(error) << "Failed to set stream format on virtual microphone AudioUnit (status="sv << status << ")"sv;
            dispose_mic_audio_unit(unit);
            return nullptr;
          }

          AURenderCallbackStruct callback_struct {};
          callback_struct.inputProc = &macos_audio_control_t::mic_render_callback;
          callback_struct.inputProcRefCon = ring_state.get();

          status = AudioUnitSetProperty(
            unit,
            kAudioUnitProperty_SetRenderCallback,
            kAudioUnitScope_Input,
            0,
            &callback_struct,
            sizeof(callback_struct)
          );
          if (status != noErr) {
            BOOST_LOG(error) << "Failed to set render callback on virtual microphone AudioUnit (status="sv << status << ")"sv;
            dispose_mic_audio_unit(unit);
            return nullptr;
          }

          status = AudioUnitInitialize(unit);
          if (status != noErr) {
            BOOST_LOG(error) << "Failed to initialize virtual microphone AudioUnit (status="sv << status << ")"sv;
            dispose_mic_audio_unit(unit);
            return nullptr;
          }

          status = AudioOutputUnitStart(unit);
          if (status != noErr) {
            BOOST_LOG(error) << "Failed to start virtual microphone AudioUnit (status="sv << status << ")"sv;
            dispose_mic_audio_unit(unit);
            return nullptr;
          }

          return unit;
        },
        [ring_state](void *handle) {
          // Dispose the AudioUnit while `ring_state` is still kept alive by this closure.
          dispose_mic_audio_unit(static_cast<AudioUnit>(handle));
        },
        in_flight_flag,
        created_handle
      );

      if (!ok || !created_handle) {
        if (in_flight_flag->load(std::memory_order_acquire) &&
            !logged_mic_init_timeout_.exchange(true, std::memory_order_relaxed)) {
          BOOST_LOG(error) << "Timed out waiting for macOS virtual microphone AudioUnit initialization on '"sv
                           << target_name << "' (CoreAudio HAL IPC stalled); skipping virtual microphone redirect."sv;
        }
        return -1;
      }
      logged_mic_init_timeout_.store(false, std::memory_order_relaxed);

      std::lock_guard<std::mutex> lock(mic_redirect_mutex_);
      if ((broadcast_shutdown_event && broadcast_shutdown_event->peek()) ||
          (global_shutdown_event && global_shutdown_event->peek())) {
        dispose_mic_audio_unit(static_cast<AudioUnit>(created_handle));
        return -1;
      }

      release_mic_redirect_device_locked();
      mic_output_unit_ = static_cast<AudioUnit>(created_handle);
      mic_ring_state_ = std::move(ring_state);
      mic_device_id_ = target->id;
      active_mic_redirect_device_name_ = target->name;

      if (target->input_channels > 0) {
        const auto current_input = get_default_audio_device(kAudioHardwarePropertyDefaultInputDevice);
        if (current_input != kAudioObjectUnknown && current_input != target->id) {
          saved_default_input_device_ = current_input;
          restore_default_input_ = true;
        }
        if (current_input != target->id) {
          if (set_default_audio_device(kAudioHardwarePropertyDefaultInputDevice, target->id)) {
            BOOST_LOG(info) << "Set macOS default input device to virtual microphone '"sv << target->name << "'"sv;
          } else {
            BOOST_LOG(warning) << "Could not set macOS default input device to '"sv << target->name << "'"sv;
          }
        }
      }

      BOOST_LOG(info) << "Initialized macOS virtual microphone output on '"sv << target->name
                      << "' (id="sv << target->id << ",48kHz)"sv;
      return 0;
    }

    void release_mic_redirect_device() override {
      std::lock_guard<std::mutex> lock(mic_redirect_mutex_);
      release_mic_redirect_device_locked();
    }

    int write_mic_pcm(const std::int16_t *samples, std::size_t frame_count) override {
      if (!samples || frame_count == 0) {
        return -1;
      }

      std::lock_guard<std::mutex> lock(mic_redirect_mutex_);
      if (!mic_output_unit_ || !mic_ring_state_ || !mic_ring_state_->ring_initialized) {
        return -1;
      }
      if (!is_audio_device_alive(mic_device_id_)) {
        return -2;
      }

      const auto bytes_to_write = static_cast<uint32_t>(frame_count * sizeof(std::int16_t));
      if (!TPCircularBufferProduceBytes(&mic_ring_state_->ring_buffer, samples, bytes_to_write)) {
        return 0;
      }
      return static_cast<int>(bytes_to_write);
    }

    std::unique_ptr<mic_t> microphone(const std::uint8_t *mapping, int channels, std::uint32_t sample_rate, std::uint32_t frame_size, bool continuous_audio, bool host_audio_enabled) override {
      const char *audio_sink = "";

      if (!config::audio.sink.empty()) {
        audio_sink = config::audio.sink.c_str();
      }

      const bool want_system_audio = macos::is_system_audio_sink(config::audio.sink);

      if (want_system_audio) {
        // Primary: native Core Audio System Tap (macOS 14.2+) with drift compensation,
        // AudioConverter format conversion, and native host audio mute support.
        auto mic = std::make_unique<av_mic_t>();
        mic->av_audio_capture = [[AVAudio alloc] init];
        mic->av_audio_capture.hostAudioEnabled = host_audio_enabled ? YES : NO;

        BOOST_LOG(info) << "Using macOS Core Audio system tap for capture (sample_rate="sv << sample_rate
                        << ", frame_size="sv << frame_size << ", channels="sv << channels
                        << ", host_audio="sv << (host_audio_enabled ? "enabled"sv : "muted"sv) << ")"sv;

        if ([mic->av_audio_capture setupSystemTap:sample_rate frameSize:frame_size channels:channels] == 0) {
          return mic;
        }

        // Release any partial aggregate device before trying fallbacks.
        mic.reset();
        BOOST_LOG(warning) << "Core Audio system tap failed; falling back to ScreenCaptureKit audio capture."sv;

        // Fallback 1: ScreenCaptureKit system audio capture (macOS 12.3+)
        if (@available(macOS 12.3, *)) {
          if ([SCAudioCapture isAvailable]) {
            auto sc_mic = std::make_unique<sc_mic_t>();
            sc_mic->sc_audio_capture = [[SCAudioCapture alloc] init];

            if (sc_mic->sc_audio_capture &&
                [sc_mic->sc_audio_capture startCaptureWithSampleRate:sample_rate channels:channels] == 0) {
              if (!host_audio_enabled) {
                BOOST_LOG(warning) << "ScreenCaptureKit fallback cannot mute host audio."sv;
              }
              BOOST_LOG(info) << "System audio capture enabled via ScreenCaptureKit fallback!"sv;
              return sc_mic;
            }
            BOOST_LOG(warning) << "ScreenCaptureKit audio capture failed, falling back to AVFoundation"sv;
          }
        }
      }

      // Configured named audio sink or final AVFoundation fallback (microphones, BlackHole, etc.)
      if (!request_microphone_permission()) {
        return nullptr;
      }

      auto mic = std::make_unique<av_mic_t>();
      mic->av_audio_capture = [[AVAudio alloc] init];
      mic->av_audio_capture.hostAudioEnabled = host_audio_enabled ? YES : NO;

      // Try to find the specified audio source
      audio_capture_device = [AVAudio findMicrophone:[NSString stringWithUTF8String:audio_sink]];

      // If no specific sink configured or the configured one isn't found, try to auto-detect BlackHole
      if (audio_capture_device == nullptr && (config::audio.sink.empty() || strlen(audio_sink) == 0 || want_system_audio)) {
        NSArray<NSString *> *availableInputs = [AVAudio microphoneNames];
        std::string excluded_mic_device;
        {
          std::lock_guard<std::mutex> lock(mic_redirect_mutex_);
          excluded_mic_device = active_mic_redirect_device_name_;
        }
        if (excluded_mic_device.empty() && config::audio.stream_mic) {
          if (auto reserved = find_virtual_mic_device(config::audio.virtual_sink)) {
            excluded_mic_device = reserved->name;
          }
        }

        // Look for BlackHole as it enables system audio capture
        for (NSString *name in availableInputs) {
          if ([name containsString:@"BlackHole"]) {
            if (!excluded_mic_device.empty() && std::string_view([name UTF8String]) == excluded_mic_device) {
              BOOST_LOG(info) << "Skipping '"sv << excluded_mic_device
                              << "' for system audio capture because it is reserved for client microphone input"sv;
              continue;
            }
            BOOST_LOG(info) << "Auto-detected BlackHole audio device for system audio capture: "sv << [name UTF8String];
            audio_capture_device = [AVAudio findMicrophone:name];
            break;
          }
        }
      }

      if (audio_capture_device == nullptr) {
        BOOST_LOG(error) << "opening microphone '"sv << audio_sink << "' failed. Please set a valid input source in the Sunshine config."sv;
        BOOST_LOG(error) << "Available inputs:"sv;

        for (NSString *name in [AVAudio microphoneNames]) {
          BOOST_LOG(error) << "\t"sv << [name UTF8String];
        }

        // Check macOS version and provide appropriate guidance
        if (@available(macOS 14.2, *)) {
          BOOST_LOG(info) << "Tip: For system audio capture, grant System Audio Recording permission in System Settings -> Privacy & Security."sv;
          BOOST_LOG(info) << "     Set audio_sink = system in your config to use Core Audio System Tap."sv;
        } else if (@available(macOS 12.3, *)) {
          BOOST_LOG(info) << "Tip: For system audio capture, ensure Screen Recording permission is granted in System Settings."sv;
          BOOST_LOG(info) << "     Set audio_sink = system in your config to use ScreenCaptureKit."sv;
        } else {
          BOOST_LOG(info) << "Tip: To capture system audio on older macOS, install BlackHole (brew install blackhole-2ch)"sv;
          BOOST_LOG(info) << "     Then set it as the output device in System Settings, or use a Multi-Output Device."sv;
        }

        return nullptr;
      }

      if ([mic->av_audio_capture setupMicrophone:audio_capture_device sampleRate:sample_rate frameSize:frame_size channels:channels]) {
        BOOST_LOG(error) << "Failed to setup microphone."sv;
        return nullptr;
      }

      return mic;
    }

    bool is_sink_available(const std::string &sink) override {
      if (macos::is_system_audio_sink(sink)) {
        if (@available(macOS 14.2, *)) {
          return true;
        }
        if (@available(macOS 12.3, *)) {
          return [SCAudioCapture isAvailable];
        }
      }

      // Check for physical input devices
      return [AVAudio findMicrophone:[NSString stringWithUTF8String:sink.c_str()]] != nil;
    }

    std::optional<sink_t> sink_info() override {
      sink_t sink;

      // Report available audio sources
      if (@available(macOS 14.2, *)) {
        sink.host = "System Audio (Core Audio Tap)";
      } else if (@available(macOS 12.3, *)) {
        if ([SCAudioCapture isAvailable]) {
          sink.host = "System Audio (ScreenCaptureKit)";
        }
      }

      return sink;
    }
  };

  std::unique_ptr<audio_control_t> audio_control() {
    return std::make_unique<macos_audio_control_t>();
  }
}  // namespace platf
