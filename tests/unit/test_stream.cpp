/**
 * @file tests/unit/test_stream.cpp
 * @brief Test src/stream.*
 */

#include <chrono>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#ifdef __APPLE__
  #include <arpa/inet.h>
  #include <cerrno>
  #include <netinet/in.h>
  #include <sys/socket.h>
  #include <unistd.h>
  #include "src/platform/common.h"
#endif

extern "C" {
#include <src/rswrapper.h>
}

namespace stream {
  struct test_fec_cache_stats_t {
    size_t entries = 0;
    uint64_t hits = 0;
    uint64_t misses = 0;
  };

  struct test_fec_block_plan_result_t {
    int fec_percentage = 0;
    size_t fec_blocks_needed = 0;
    bool degraded = false;
    bool skipped = false;
  };

  std::vector<uint8_t> concat_and_insert(uint64_t insert_size, uint64_t slice_size, const std::string_view &data1, const std::string_view &data2);
  bool test_receive_ping_endpoints(bool session_id_pings);
  std::vector<size_t> test_fec_shard_sizes(size_t payload_size, size_t blocksize, size_t fecpercentage, size_t minparityshards);
  void test_fec_rs_cache_clear();
  test_fec_cache_stats_t test_fec_rs_cache_stats();
  bool test_fec_cached_matches_fresh(size_t payload_size, size_t blocksize, size_t fecpercentage, size_t minparityshards);
  test_fec_block_plan_result_t test_plan_video_fec_blocks(size_t frame_data_shards, int requested_fec_pct, int min_parity_shards);
}

#ifdef __APPLE__
namespace platf {
  bool test_macos_send_retry_policy(int simulated_errno, int fail_count, int &attempts_out);
}
#endif

#include "../tests_common.h"

TEST(StreamPingTests, KeepsLegacyAudioAndVideoSenderEndpointsSeparate) {
  for (int attempt = 0; attempt < 20; ++attempt) {
    ASSERT_TRUE(stream::test_receive_ping_endpoints(false)) << "Attempt " << attempt;
  }
}

TEST(StreamPingTests, KeepsSessionIdAudioAndVideoSenderEndpointsSeparate) {
  for (int attempt = 0; attempt < 20; ++attempt) {
    ASSERT_TRUE(stream::test_receive_ping_endpoints(true)) << "Attempt " << attempt;
  }
}

TEST(ConcatAndInsertTests, ConcatNoInsertionTest) {
  char b1[] = {'a', 'b'};
  char b2[] = {'c', 'd', 'e'};
  auto res = stream::concat_and_insert(0, 2, std::string_view {b1, sizeof(b1)}, std::string_view {b2, sizeof(b2)});
  auto expected = std::vector<uint8_t> {'a', 'b', 'c', 'd', 'e'};
  ASSERT_EQ(res, expected);
}

TEST(ConcatAndInsertTests, ConcatLargeStrideTest) {
  char b1[] = {'a', 'b'};
  char b2[] = {'c', 'd', 'e'};
  auto res = stream::concat_and_insert(1, sizeof(b1) + sizeof(b2) + 1, std::string_view {b1, sizeof(b1)}, std::string_view {b2, sizeof(b2)});
  auto expected = std::vector<uint8_t> {0, 'a', 'b', 'c', 'd', 'e'};
  ASSERT_EQ(res, expected);
}

TEST(ConcatAndInsertTests, ConcatSmallStrideTest) {
  char b1[] = {'a', 'b'};
  char b2[] = {'c', 'd', 'e'};
  auto res = stream::concat_and_insert(1, 1, std::string_view {b1, sizeof(b1)}, std::string_view {b2, sizeof(b2)});
  auto expected = std::vector<uint8_t> {0, 'a', 0, 'b', 0, 'c', 0, 'd', 0, 'e'};
  ASSERT_EQ(res, expected);
}

TEST(FecZeroPaddingTests, ZeroFecOmitsTrailingPadding) {
  const auto single = stream::test_fec_shard_sizes(520, 1056, 0, 2);
  EXPECT_EQ(single, (std::vector<size_t> {520}));

  const auto multi = stream::test_fec_shard_sizes(2600, 1056, 0, 2);
  EXPECT_EQ(multi, (std::vector<size_t> {1056, 1056, 488}));

  const auto exact = stream::test_fec_shard_sizes(2112, 1056, 0, 2);
  EXPECT_EQ(exact, (std::vector<size_t> {1056, 1056}));
}

TEST(FecZeroPaddingTests, ActiveFecRetainsFullBlocksizePadding) {
  reed_solomon_init();
  const auto padded = stream::test_fec_shard_sizes(520, 1056, 20, 2);
  EXPECT_EQ(padded, (std::vector<size_t> {1056, 1056, 1056}));
}

TEST(FecRsCacheTests, ReusesEncoderMatchesFreshParityAndRespectsCapacity) {
  reed_solomon_init();
  stream::test_fec_rs_cache_clear();

  ASSERT_TRUE(stream::test_fec_cached_matches_fresh(20 * 1056, 1056, 20, 2));
  auto stats = stream::test_fec_rs_cache_stats();
  EXPECT_EQ(stats.entries, 1U);
  EXPECT_EQ(stats.misses, 1U);
  EXPECT_EQ(stats.hits, 0U);

  // Encoding again with identical (data_shards, parity_shards) hits cache with identical parity bytes.
  ASSERT_TRUE(stream::test_fec_cached_matches_fresh(20 * 1056, 1056, 20, 2));
  stats = stream::test_fec_rs_cache_stats();
  EXPECT_EQ(stats.entries, 1U);
  EXPECT_EQ(stats.misses, 1U);
  EXPECT_EQ(stats.hits, 1U);

  // Fill beyond LRU capacity (64) and verify bounded size + parity correctness.
  for (size_t shards = 5; shards <= 85; ++shards) {
    ASSERT_TRUE(stream::test_fec_cached_matches_fresh(shards * 128, 128, 20, 2)) << "shards=" << shards;
  }
  stats = stream::test_fec_rs_cache_stats();
  EXPECT_LE(stats.entries, 64U);
  EXPECT_GE(stats.misses, 65U);
}

TEST(FecBlockPlanTests, AvoidsFalseSkipAtZeroFecAndDegradesGracefullyBeforeSkipping) {
  // Zero FEC never falsely reports skipped even for large frames exceeding 4 * 255 shards.
  for (size_t shards : {1U, 100U, 255U, 1020U, 2000U, 4000U}) {
    const auto plan = stream::test_plan_video_fec_blocks(shards, 0, 2);
    EXPECT_EQ(plan.fec_percentage, 0);
    EXPECT_GE(plan.fec_blocks_needed, 1U);
    EXPECT_LE(plan.fec_blocks_needed, 4U);
    EXPECT_FALSE(plan.degraded);
    EXPECT_FALSE(plan.skipped);
  }

  // Fits cleanly within 4 blocks at 20% FEC (848 shards = 4 * 212).
  const auto fits = stream::test_plan_video_fec_blocks(848, 20, 2);
  EXPECT_EQ(fits.fec_percentage, 20);
  EXPECT_EQ(fits.fec_blocks_needed, 4U);
  EXPECT_FALSE(fits.degraded);
  EXPECT_FALSE(fits.skipped);

  // Slightly oversized frame (900 shards at 20% would need 5 blocks) degrades FEC gracefully to 13% across 4 blocks.
  const auto degraded = stream::test_plan_video_fec_blocks(900, 20, 2);
  EXPECT_GT(degraded.fec_percentage, 0);
  EXPECT_LT(degraded.fec_percentage, 20);
  EXPECT_EQ(degraded.fec_blocks_needed, 4U);
  EXPECT_TRUE(degraded.degraded);
  EXPECT_FALSE(degraded.skipped);

  // Truly enormous frame (> 4 * 253 shards) cannot fit RS(255) across 4 blocks and skips FEC.
  const auto skipped = stream::test_plan_video_fec_blocks(1020, 20, 2);
  EXPECT_EQ(skipped.fec_percentage, 0);
  EXPECT_EQ(skipped.fec_blocks_needed, 4U);
  EXPECT_FALSE(skipped.degraded);
  EXPECT_TRUE(skipped.skipped);

  // Exhaustive safety invariant: whenever FEC > 0, no block ever exceeds RS(255) total shards.
  for (int req_pct : {0, 10, 20, 40}) {
    for (size_t shards = 1; shards <= 1500; ++shards) {
      const auto plan = stream::test_plan_video_fec_blocks(shards, req_pct, 2);
      ASSERT_GE(plan.fec_blocks_needed, 1U);
      ASSERT_LE(plan.fec_blocks_needed, 4U);
      if (plan.fec_percentage > 0) {
        const size_t max_block_data = (shards + plan.fec_blocks_needed - 1) / plan.fec_blocks_needed;
        size_t parity = (max_block_data * static_cast<size_t>(plan.fec_percentage) + 99) / 100;
        if (parity < 2) {
          parity = 2;
        }
        ASSERT_LE(max_block_data + parity, 255U)
          << "shards=" << shards << " req_pct=" << req_pct << " plan_pct=" << plan.fec_percentage;
      }
    }
  }
}

#ifdef __APPLE__
TEST(MacosUdpSendTests, SendBatchDeliversHeadersAndMultiBufferPayloadsOverLoopbackV4) {
  int rx = ::socket(AF_INET, SOCK_DGRAM, 0);
  int tx = ::socket(AF_INET, SOCK_DGRAM, 0);
  ASSERT_GE(rx, 0);
  ASSERT_GE(tx, 0);

  struct sockaddr_in addr {};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = 0;
  ASSERT_EQ(::bind(rx, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)), 0);
  socklen_t addr_len = sizeof(addr);
  ASSERT_EQ(::getsockname(rx, reinterpret_cast<struct sockaddr *>(&addr), &addr_len), 0);

  struct timeval tv {};
  tv.tv_sec = 2;
  ASSERT_EQ(::setsockopt(rx, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)), 0);
  int rcvbuf = 2 * 1024 * 1024;
  (void) ::setsockopt(rx, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));

  // Exercise >64 packet chunking, non-zero block_offset, headers, and two payload buffers.
  constexpr size_t kOffset = 2;
  constexpr size_t kCount = 70;
  constexpr size_t kTotalBlocks = kOffset + kCount;
  constexpr size_t kHeaderSize = 8;
  constexpr size_t kPayloadSize = 64;

  std::vector<char> headers(kTotalBlocks * kHeaderSize);
  std::vector<char> buf_a(40 * kPayloadSize);
  std::vector<char> buf_b((kTotalBlocks - 40) * kPayloadSize);
  for (size_t i = 0; i < kTotalBlocks; ++i) {
    char h[16] {};
    std::snprintf(h, sizeof(h), "H%06zu", i);
    std::memcpy(&headers[i * kHeaderSize], h, kHeaderSize);

    char p[kPayloadSize] {};
    std::snprintf(p, sizeof(p), "PAYLOAD_BLOCK_%05zu", i);
    if (i < 40) {
      std::memcpy(&buf_a[i * kPayloadSize], p, kPayloadSize);
    } else {
      std::memcpy(&buf_b[(i - 40) * kPayloadSize], p, kPayloadSize);
    }
  }

  std::vector<platf::buffer_descriptor_t> descriptors;
  descriptors.emplace_back(buf_a.data(), buf_a.size());
  descriptors.emplace_back(buf_b.data(), buf_b.size());

  auto target_addr = boost::asio::ip::make_address_v4("127.0.0.1");
  boost::asio::ip::address target = target_addr;
  boost::asio::ip::address source = target_addr;

  platf::batched_send_info_t batch {
    headers.data(),
    kHeaderSize,
    descriptors,
    kPayloadSize,
    kOffset,
    kCount,
    static_cast<std::uintptr_t>(tx),
    target,
    ntohs(addr.sin_port),
    source,
  };

  ASSERT_TRUE(platf::send_batch(batch));

  for (size_t i = 0; i < kCount; ++i) {
    char recv_buf[kHeaderSize + kPayloadSize + 16] {};
    const ssize_t n = ::recv(rx, recv_buf, sizeof(recv_buf), 0);
    ASSERT_EQ(n, static_cast<ssize_t>(kHeaderSize + kPayloadSize)) << "packet " << i;
    const size_t block_idx = kOffset + i;
    EXPECT_EQ(std::memcmp(recv_buf, &headers[block_idx * kHeaderSize], kHeaderSize), 0);
    const char *expected_payload = (block_idx < 40) ? &buf_a[block_idx * kPayloadSize] : &buf_b[(block_idx - 40) * kPayloadSize];
    EXPECT_EQ(std::memcmp(recv_buf + kHeaderSize, expected_payload, kPayloadSize), 0);
  }

  ::close(rx);
  ::close(tx);
}

TEST(MacosUdpSendTests, SendAndSendBatchWorkOverLoopbackV6) {
  int rx = ::socket(AF_INET6, SOCK_DGRAM, 0);
  int tx = ::socket(AF_INET6, SOCK_DGRAM, 0);
  ASSERT_GE(rx, 0);
  ASSERT_GE(tx, 0);

  struct sockaddr_in6 addr {};
  addr.sin6_family = AF_INET6;
  addr.sin6_addr = in6addr_loopback;
  addr.sin6_port = 0;
  ASSERT_EQ(::bind(rx, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)), 0);
  socklen_t addr_len = sizeof(addr);
  ASSERT_EQ(::getsockname(rx, reinterpret_cast<struct sockaddr *>(&addr), &addr_len), 0);

  struct timeval tv {};
  tv.tv_sec = 2;
  ASSERT_EQ(::setsockopt(rx, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)), 0);

  constexpr size_t kCount = 4;
  constexpr size_t kPayloadSize = 32;
  std::vector<char> buf(kCount * kPayloadSize, 'Z');
  for (size_t i = 0; i < kCount; ++i) {
    buf[i * kPayloadSize] = static_cast<char>('A' + i);
  }
  std::vector<platf::buffer_descriptor_t> descriptors;
  descriptors.emplace_back(buf.data(), buf.size());

  boost::asio::ip::address target = boost::asio::ip::make_address_v6("::1");
  boost::asio::ip::address source = boost::asio::ip::make_address_v6("::1");

  platf::batched_send_info_t batch {
    nullptr,
    0,
    descriptors,
    kPayloadSize,
    0,
    kCount,
    static_cast<std::uintptr_t>(tx),
    target,
    ntohs(addr.sin6_port),
    source,
  };
  ASSERT_TRUE(platf::send_batch(batch));

  for (size_t i = 0; i < kCount; ++i) {
    char recv_buf[64] {};
    const ssize_t n = ::recv(rx, recv_buf, sizeof(recv_buf), 0);
    ASSERT_EQ(n, static_cast<ssize_t>(kPayloadSize));
    EXPECT_EQ(recv_buf[0], static_cast<char>('A' + i));
  }

  // Also verify single-packet platf::send() over IPv6 loopback.
  const char single_payload[] = "single-v6-ok";
  platf::send_info_t single {
    nullptr,
    0,
    single_payload,
    sizeof(single_payload) - 1,
    static_cast<std::uintptr_t>(tx),
    target,
    ntohs(addr.sin6_port),
    source,
  };
  ASSERT_TRUE(platf::send(single));
  char recv_single[32] {};
  ASSERT_EQ(::recv(rx, recv_single, sizeof(recv_single), 0), static_cast<ssize_t>(sizeof(single_payload) - 1));
  EXPECT_EQ(std::string_view(recv_single, sizeof(single_payload) - 1), "single-v6-ok");

  ::close(rx);
  ::close(tx);
}

TEST(MacosUdpSendTests, EnobufsAndIntrRetryPolicyIsBounded) {
  int attempts = 0;
  // Transient ENOBUFS recovers when resolved within retry budget.
  EXPECT_TRUE(platf::test_macos_send_retry_policy(ENOBUFS, 2, attempts));
  EXPECT_EQ(attempts, 3);

  // Sustained ENOBUFS stops after bounded retries/timeout instead of hanging.
  const auto start = std::chrono::steady_clock::now();
  EXPECT_FALSE(platf::test_macos_send_retry_policy(ENOBUFS, 100, attempts));
  const auto elapsed = std::chrono::steady_clock::now() - start;
  EXPECT_GT(attempts, 1);
  EXPECT_LE(attempts, 10);
  EXPECT_LT(elapsed, std::chrono::milliseconds(100));

  // EINTR retries bounded times then aborts.
  EXPECT_FALSE(platf::test_macos_send_retry_policy(EINTR, 20, attempts));
  EXPECT_EQ(attempts, 5);

  // Permanent error (EINVAL) fails immediately without retrying.
  EXPECT_FALSE(platf::test_macos_send_retry_policy(EINVAL, 5, attempts));
  EXPECT_EQ(attempts, 1);
}
#endif
