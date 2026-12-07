/**
 * @file tests/unit/test_rtsp.cpp
 * @brief Verify RTSP response handlers and surround parameter formatting.
 */

// test includes
#include "../tests_common.h"

// standard includes
#include <array>
#include <chrono>
#include <future>
#include <string>
#include <thread>
#include <utility>
#include <vector>

// lib includes
#include <boost/asio.hpp>
extern "C" {
#include <moonlight-common-c/src/Rtsp.h>
}

// local includes
#include <src/audio.h>
#include <src/rtsp.h>
#include <src/stream.h>

namespace rtsp_stream {
  class rtsp_server_t;

  /**
   * @brief Release a parsed RTSP message and its allocation.
   * @param message Message to release.
   */
  void free_msg(PRTSP_MESSAGE message);

  /**
   * @brief Owning RTSP message type used by the dispatcher.
   */
  using msg_t = util::safe_ptr<RTSP_MESSAGE, free_msg>;

  /**
   * @brief Respond to OPTIONS through the common dispatcher signature.
   * @param sock Connected client socket.
   * @param session Launch session.
   * @param req Request to handle.
   */
  void cmd_option(rtsp_server_t *, boost::asio::ip::tcp::socket &sock, launch_session_t &session, msg_t &&req);

  /**
   * @brief Respond to DESCRIBE through the common dispatcher signature.
   * @param sock Connected client socket.
   * @param session Launch session.
   * @param req Request to handle.
   */
  void cmd_describe(rtsp_server_t *, boost::asio::ip::tcp::socket &sock, launch_session_t &session, msg_t &&req);

  /**
   * @brief Respond to PLAY through the common dispatcher signature.
   * @param sock Connected client socket.
   * @param session Launch session.
   * @param req Request to handle.
   */
  void cmd_play(rtsp_server_t *, boost::asio::ip::tcp::socket &sock, launch_session_t &session, msg_t &&req);
}  // namespace rtsp_stream

/**
 * @brief All three handlers respond with the request's sequence even without a server instance.
 */
TEST(RtspResponseTest, CommonDispatcherPreservesResponsesWithoutServerContext) {
  using boost::asio::ip::tcp;
  const std::array handlers {
    &rtsp_stream::cmd_option,
    &rtsp_stream::cmd_describe,
    &rtsp_stream::cmd_play,
  };

  for (const auto handler : handlers) {
    boost::asio::io_context io;
    tcp::acceptor acceptor {io, {boost::asio::ip::address_v4::loopback(), 0}};
    tcp::socket client {io};
    client.connect(acceptor.local_endpoint());
    auto server_socket = acceptor.accept();

    rtsp_stream::launch_session_t session {};
    rtsp_stream::msg_t request {new RTSP_MESSAGE {}};
    request->sequenceNumber = 42;
    handler(nullptr, server_socket, session, std::move(request));
    server_socket.shutdown(tcp::socket::shutdown_send);

    std::string response;
    boost::system::error_code read_error;
    boost::asio::read(client, boost::asio::dynamic_buffer(response), read_error);
    ASSERT_EQ(read_error, boost::asio::error::eof);
    EXPECT_TRUE(response.starts_with("RTSP/1.0 200 OK\r\n"));
    EXPECT_NE(response.find("CSeq: 42\r\n"), std::string::npos);

    if (handler == &rtsp_stream::cmd_describe) {
      EXPECT_NE(response.find("a=x-ss-general.featureFlags:"), std::string::npos);
      EXPECT_NE(response.find("a=x-ss-general.encryptionSupported:"), std::string::npos);
      EXPECT_NE(response.find("a=fmtp:97 surround-params="), std::string::npos);
    } else {
      EXPECT_TRUE(response.ends_with("\r\n\r\n"));
    }
  }
}

/**
 * @brief Surround mappings compensate for the client swap over the channels of each layout, so every
 * speaker lands on its own position once the client applies its rotation.
 */
TEST(RtspDescribeTest, SurroundParamsCompensateClientRotationForEveryStreamConfig) {
  using boost::asio::ip::tcp;

  boost::asio::io_context io;
  tcp::acceptor acceptor {io, {boost::asio::ip::address_v4::loopback(), 0}};
  tcp::socket client {io};
  client.connect(acceptor.local_endpoint());
  auto server_socket = acceptor.accept();

  rtsp_stream::launch_session_t session {};
  rtsp_stream::msg_t request {new RTSP_MESSAGE {}};
  rtsp_stream::cmd_describe(nullptr, server_socket, session, std::move(request));
  server_socket.shutdown(tcp::socket::shutdown_send);

  std::string response;
  boost::system::error_code read_error;
  boost::asio::read(client, boost::asio::dynamic_buffer(response), read_error);
  ASSERT_EQ(read_error, boost::asio::error::eof);

  const std::string params_prefix = "a=fmtp:97 surround-params=";
  std::vector<std::string> advertised;
  for (auto start = response.find(params_prefix); start != std::string::npos;
       start = response.find(params_prefix, start + params_prefix.size())) {
    const auto end = response.find('\n', start);
    advertised.push_back(response.substr(start + params_prefix.size(), end - start - params_prefix.size()));
  }

  // moonlight-common-c moves the last speaker of a surround layout to index 3 and shifts the rest up,
  // so the compensation must cover the channels of the layout being advertised rather than a fixed range.
  const std::vector<std::pair<int, std::string>> expected {
    {audio::STEREO, "21101"},
    {audio::HIGH_STEREO, "21101"},
    {audio::SURROUND51, "642012453"},
    {audio::HIGH_SURROUND51, "660012345"},
    {audio::SURROUND71, "85301245673"},
    {audio::HIGH_SURROUND71, "88001234567"},
  };

  ASSERT_EQ(advertised.size(), expected.size());
  for (std::size_t x = 0; x < expected.size(); ++x) {
    EXPECT_EQ(advertised[x], expected[x].second) << "stream config " << expected[x].first;
  }
}

/**
 * @brief Clearing a session whose teardown/destructor blocks must not hold the RTSP session
 *        mutex or freeze concurrent `rtsp_stream::session_count()` / nvhttp callers.
 */
TEST(RtspSessionTeardownTest, BlockingSessionDestructorInClearDoesNotBlockSessionCount) {
  stream::config_t cfg {};
  rtsp_stream::launch_session_t launch_session {};
  launch_session.id = 9991;
  launch_session.gcm_key.resize(16, 0x11);
  launch_session.iv.resize(16, 0x22);

  auto real_session = stream::session::alloc(cfg, launch_session);
  ASSERT_NE(real_session, nullptr);

  std::promise<void> teardown_entered;
  auto teardown_entered_future = teardown_entered.get_future();
  std::promise<void> allow_teardown;
  auto allow_teardown_future = allow_teardown.get_future().share();

  auto *raw_ptr = real_session.get();
  std::shared_ptr<stream::session_t> wrapped_session(
    raw_ptr,
    [owned = std::move(real_session), &teardown_entered, allow_teardown_future](stream::session_t *) mutable {
      teardown_entered.set_value();
      allow_teardown_future.wait_for(std::chrono::seconds(5));
      owned.reset();
    }
  );

  rtsp_stream::test_support::insert_session(std::move(wrapped_session));
  ASSERT_EQ(rtsp_stream::session_count(), 1);

  std::thread clear_thread([]() {
    rtsp_stream::test_support::clear_sessions(true);
  });

  auto cleanup_guard = util::fail_guard([&]() {
    try {
      allow_teardown.set_value();
    } catch (...) {
    }
    if (clear_thread.joinable()) {
      clear_thread.join();
    }
  });

  // Wait until clear() has entered the blocking session destructor (simulating
  // ~session_t() -> end_broadcast() -> thread::join()).
  ASSERT_EQ(teardown_entered_future.wait_for(std::chrono::seconds(2)), std::future_status::ready);

  // Concurrent session_count() (called by nvhttp /resume, /launch, confighttp)
  // must return immediately without blocking on the in-flight teardown.
  auto count_future = std::async(std::launch::async, []() {
    return rtsp_stream::session_count();
  });
  ASSERT_EQ(count_future.wait_for(std::chrono::milliseconds(500)), std::future_status::ready)
    << "rtsp_stream::session_count() deadlocked while session teardown was in progress";
  EXPECT_EQ(count_future.get(), 0);

  allow_teardown.set_value();
  clear_thread.join();
}

/**
 * @brief Asynchronous reaping must return immediately to the 48010 RTSP event loop
 *        even when session teardown/destruction blocks on a background worker.
 */
TEST(RtspSessionTeardownTest, AsyncReaperReturnsImmediatelyWhileSessionDestructorBlocks) {
  stream::config_t cfg {};
  rtsp_stream::launch_session_t launch_session {};
  launch_session.id = 9992;
  launch_session.gcm_key.resize(16, 0x33);
  launch_session.iv.resize(16, 0x44);

  auto real_session = stream::session::alloc(cfg, launch_session);
  ASSERT_NE(real_session, nullptr);

  std::promise<void> teardown_entered;
  auto teardown_entered_future = teardown_entered.get_future();
  std::promise<void> allow_teardown;
  auto allow_teardown_future = allow_teardown.get_future().share();

  auto *raw_ptr = real_session.get();
  std::shared_ptr<stream::session_t> wrapped_session(
    raw_ptr,
    [owned = std::move(real_session), &teardown_entered, allow_teardown_future](stream::session_t *) mutable {
      teardown_entered.set_value();
      allow_teardown_future.wait_for(std::chrono::seconds(5));
      owned.reset();
    }
  );

  rtsp_stream::test_support::insert_session(std::move(wrapped_session));
  ASSERT_EQ(rtsp_stream::session_count(), 1);

  auto cleanup_guard = util::fail_guard([&]() {
    try {
      allow_teardown.set_value();
    } catch (...) {
    }
    rtsp_stream::test_support::wait_for_reaper_idle();
  });

  const auto start = std::chrono::steady_clock::now();
  rtsp_stream::test_support::reap_sessions_async(true);
  const auto elapsed = std::chrono::steady_clock::now() - start;

  EXPECT_LT(elapsed, std::chrono::milliseconds(200))
    << "reap_sessions_async() blocked the calling RTSP event-loop thread";
  EXPECT_EQ(rtsp_stream::session_count(), 0);
  ASSERT_EQ(teardown_entered_future.wait_for(std::chrono::seconds(2)), std::future_status::ready);

  allow_teardown.set_value();
  rtsp_stream::test_support::wait_for_reaper_idle();
}
