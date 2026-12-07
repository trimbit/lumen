/**
 * @file tests/unit/test_audio.cpp
 * @brief Test src/audio.*.
 */
#include "../tests_common.h"

#include <src/audio.h>

using namespace audio;

struct AudioTest: PlatformTestSuite, testing::WithParamInterface<std::tuple<std::basic_string_view<char>, config_t>> {
  void SetUp() override {
    m_config = std::get<1>(GetParam());
    m_mail = std::make_shared<safe::mail_raw_t>();
  }

  config_t m_config;
  safe::mail_t m_mail;
};

constexpr std::bitset<config_t::MAX_FLAGS> config_flags(const int flag = -1) {
  auto result = std::bitset<config_t::MAX_FLAGS>();
  if (flag >= 0) {
    result.set(flag);
  }
  return result;
}

INSTANTIATE_TEST_SUITE_P(
  Configurations,
  AudioTest,
  testing::Values(
    std::make_tuple("HIGH_STEREO", config_t {5, 2, 0x3, {0}, config_flags(config_t::HIGH_QUALITY)}),
    std::make_tuple("SURROUND51", config_t {5, 6, 0x3F, {0}, config_flags()}),
    std::make_tuple("SURROUND71", config_t {5, 8, 0x63F, {0}, config_flags()}),
    std::make_tuple("SURROUND51_CUSTOM", config_t {5, 6, 0x3F, {6, 4, 2, {0, 1, 4, 5, 2, 3}}, config_flags(config_t::CUSTOM_SURROUND_PARAMS)})
  ),
  [](const auto &info) {
    return std::string(std::get<0>(info.param));
  }
);

TEST_P(AudioTest, TestEncode) {
  std::thread timer([&] {
    // Terminate the audio capture after 100 ms
    std::this_thread::sleep_for(100ms);
    const auto shutdown_event = m_mail->event<bool>(mail::shutdown);
    const auto audio_packets = m_mail->queue<packet_t>(mail::audio_packets);
    shutdown_event->raise(true);
    audio_packets->stop();
  });
  std::thread capture([&] {
    const auto packets = m_mail->queue<packet_t>(mail::audio_packets);
    const auto shutdown_event = m_mail->event<bool>(mail::shutdown);
    while (const auto packet = packets->pop()) {
      if (shutdown_event->peek()) {
        break;
      }
      if (auto packet_data = packet->second; packet_data.size() == 0) {
        FAIL() << "Empty packet data";
      }
    }
  });
  audio::capture(m_mail, m_config, nullptr);

  timer.join();
  capture.join();
}

TEST(AudioSilenceGateTest, ContinuousAudioNeverSuppresses) {
  audio::silence_gate_t gate {true, 10};
  const std::vector<float> silent(960, 0.0f);
  for (int i = 0; i < 200; ++i) {
    EXPECT_TRUE(gate.should_send(silent));
  }
  EXPECT_FALSE(gate.suppressed());
}

TEST(AudioSilenceGateTest, RespectsInitialWarmupBeforeSuppressing) {
  audio::silence_gate_t gate {false, 10};  // 1000ms warmup (100 frames) -> 4-packet FEC boundary (100)
  const std::vector<float> silent(960, 0.0f);

  int sent = 0;
  for (int i = 0; i < 150; ++i) {
    if (gate.should_send(silent)) {
      ++sent;
    }
  }

  EXPECT_EQ(sent, 100);
  EXPECT_EQ(sent % audio::silence_gate_t::fec_block_size, 0u);
  EXPECT_TRUE(gate.suppressed());
}

TEST(AudioSilenceGateTest, SuppressesAfterHangoverOnFecBlockBoundary) {
  audio::silence_gate_t gate {false, 10, audio::silence_gate_t::default_threshold, 500, 0};  // 50 frames (500ms) hangover
  const std::vector<float> silent(960, 0.0f);

  int sent = 0;
  for (int i = 0; i < 100; ++i) {
    if (gate.should_send(silent)) {
      ++sent;
    }
  }

  // Must finish hangover (>50) and align to 4-packet audio FEC block boundary (52).
  EXPECT_EQ(sent, 52);
  EXPECT_EQ(sent % audio::silence_gate_t::fec_block_size, 0u);
  EXPECT_TRUE(gate.suppressed());
}

TEST(AudioSilenceGateTest, WakesImmediatelyOnNonSilentAudioAndReAlignsFec) {
  audio::silence_gate_t gate {false, 10};
  const std::vector<float> silent(960, 0.0f);
  std::vector<float> active(960, 0.0f);
  active[123] = 0.05f;

  // Enter suppression past initial warmup first
  for (int i = 0; i < 120; ++i) {
    gate.should_send(silent);
  }
  ASSERT_TRUE(gate.suppressed());

  // First non-silent frame must pass immediately with zero delay
  EXPECT_TRUE(gate.should_send(active));
  EXPECT_FALSE(gate.suppressed());

  // Following silence must run full hangover and stop on FEC boundary (1 active + 51 silent = 52)
  int sent_after_wake = 1;
  for (int i = 0; i < 80; ++i) {
    if (gate.should_send(silent)) {
      ++sent_after_wake;
    }
  }
  EXPECT_EQ(sent_after_wake, 52);
  EXPECT_EQ(sent_after_wake % audio::silence_gate_t::fec_block_size, 0u);
  EXPECT_TRUE(gate.suppressed());
}

#ifdef __APPLE__
  #include <atomic>
  #include <chrono>
  #include <functional>
  #include <future>
  #include <memory>

namespace platf {
  bool is_microphone_permission_authorized(long authorization_status) noexcept;
  bool run_bounded_mic_init_step(
    std::chrono::milliseconds timeout,
    std::chrono::milliseconds poll_interval,
    const std::function<bool()> &should_cancel,
    const std::function<void *()> &create_fn,
    const std::function<void(void *)> &dispose_fn,
    std::shared_ptr<std::atomic<bool>> in_flight_flag,
    void *&out_handle
  );
}  // namespace platf

TEST(MacosMicPermissionPreflightTest, AllowsOnlyAuthorizedStatusWithoutBlocking) {
  // AVAuthorizationStatus values: NotDetermined=0, Restricted=1, Denied=2, Authorized=3
  EXPECT_FALSE(platf::is_microphone_permission_authorized(0));
  EXPECT_FALSE(platf::is_microphone_permission_authorized(1));
  EXPECT_FALSE(platf::is_microphone_permission_authorized(2));
  EXPECT_TRUE(platf::is_microphone_permission_authorized(3));
}

TEST(MacosMicInitTimeoutTest, TimesOutOnStalledWorkerAndDisposesLateResultSafely) {
  auto in_flight = std::make_shared<std::atomic<bool>>(false);
  std::promise<void> release_worker;
  auto release_future = release_worker.get_future().share();
  std::promise<void *> disposed_promise;
  auto disposed_future = disposed_promise.get_future();

  int sentinel = 42;
  void *handle = nullptr;
  const auto started = std::chrono::steady_clock::now();
  const bool ok = platf::run_bounded_mic_init_step(
    std::chrono::milliseconds(80),
    std::chrono::milliseconds(15),
    []() { return false; },
    [release_future, &sentinel]() -> void * {
      release_future.wait_for(std::chrono::seconds(5));
      return &sentinel;
    },
    [&disposed_promise](void *late_handle) {
      disposed_promise.set_value(late_handle);
    },
    in_flight,
    handle
  );
  const auto elapsed = std::chrono::steady_clock::now() - started;

  EXPECT_FALSE(ok);
  EXPECT_EQ(handle, nullptr);
  EXPECT_LT(elapsed, std::chrono::milliseconds(500));
  EXPECT_TRUE(in_flight->load(std::memory_order_acquire));

  // A second attempt while the first HAL call is still wedged must bail immediately.
  void *second_handle = nullptr;
  int second_invocations = 0;
  EXPECT_FALSE(platf::run_bounded_mic_init_step(
    std::chrono::milliseconds(80),
    std::chrono::milliseconds(15),
    []() { return false; },
    [&second_invocations]() -> void * {
      ++second_invocations;
      return nullptr;
    },
    [](void *) {},
    in_flight,
    second_handle
  ));
  EXPECT_EQ(second_invocations, 0);

  // Once the stalled worker finally unblocks, its late handle must be disposed and in_flight cleared.
  release_worker.set_value();
  ASSERT_EQ(disposed_future.wait_for(std::chrono::seconds(2)), std::future_status::ready);
  EXPECT_EQ(disposed_future.get(), &sentinel);
  for (int i = 0; i < 50 && in_flight->load(std::memory_order_acquire); ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  EXPECT_FALSE(in_flight->load(std::memory_order_acquire));
}

TEST(MacosMicInitTimeoutTest, AbortsPromptlyWhenShutdownCancelTriggers) {
  auto in_flight = std::make_shared<std::atomic<bool>>(false);
  std::atomic<bool> cancel {false};
  std::promise<void> release_worker;
  auto release_future = release_worker.get_future().share();

  std::thread cancel_thread([&cancel]() {
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    cancel.store(true, std::memory_order_release);
  });

  void *handle = nullptr;
  const auto started = std::chrono::steady_clock::now();
  const bool ok = platf::run_bounded_mic_init_step(
    std::chrono::milliseconds(3000),
    std::chrono::milliseconds(15),
    [&cancel]() { return cancel.load(std::memory_order_acquire); },
    [release_future]() -> void * {
      release_future.wait_for(std::chrono::seconds(5));
      return nullptr;
    },
    [](void *) {},
    in_flight,
    handle
  );
  const auto elapsed = std::chrono::steady_clock::now() - started;
  cancel_thread.join();
  release_worker.set_value();

  EXPECT_FALSE(ok);
  EXPECT_LT(elapsed, std::chrono::milliseconds(500));
  for (int i = 0; i < 50 && in_flight->load(std::memory_order_acquire); ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  EXPECT_FALSE(in_flight->load(std::memory_order_acquire));
}
#endif
