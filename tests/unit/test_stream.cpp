/**
 * @file tests/unit/test_stream.cpp
 * @brief Test src/stream.*
 */

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

extern "C" {
#include <src/rswrapper.h>
}

namespace stream {
  std::vector<uint8_t> concat_and_insert(uint64_t insert_size, uint64_t slice_size, const std::string_view &data1, const std::string_view &data2);
  bool test_receive_ping_endpoints(bool session_id_pings);
  std::vector<size_t> test_fec_shard_sizes(size_t payload_size, size_t blocksize, size_t fecpercentage, size_t minparityshards);
}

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
