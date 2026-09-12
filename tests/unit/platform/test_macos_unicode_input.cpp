/**
 * @file tests/unit/platform/test_macos_unicode_input.cpp
 * @brief Tests for macOS Unicode keyboard event chunking.
 */

// test includes
#include "../../tests_common.h"

// standard includes
#include <string>

// local includes
#include "src/platform/macos/unicode_input.h"

namespace {
  void expect_chunk(const platf::macos::unicode_chunk_t &chunk, std::size_t offset, std::size_t length) {
    EXPECT_EQ(chunk.offset, offset);
    EXPECT_EQ(chunk.length, length);
    EXPECT_LE(chunk.length, platf::macos::UNICODE_EVENT_MAX_CODE_UNITS);
  }
}  // namespace

TEST(MacosUnicodeChunkTest, KeepsTwentyAsciiCodeUnitsInOneEvent) {
  const std::u16string text(20, u'a');
  const auto chunks = platf::macos::unicode_chunks<char16_t>(text);

  ASSERT_EQ(chunks.size(), 1);
  expect_chunk(chunks[0], 0, 20);
}

TEST(MacosUnicodeChunkTest, SplitsTwentyOneAsciiCodeUnits) {
  const std::u16string text(21, u'a');
  const auto chunks = platf::macos::unicode_chunks<char16_t>(text);

  ASSERT_EQ(chunks.size(), 2);
  expect_chunk(chunks[0], 0, 20);
  expect_chunk(chunks[1], 20, 1);
}

TEST(MacosUnicodeChunkTest, SplitsThirtyTwoAsciiCodeUnits) {
  const std::u16string text(32, u'a');
  const auto chunks = platf::macos::unicode_chunks<char16_t>(text);

  ASSERT_EQ(chunks.size(), 2);
  expect_chunk(chunks[0], 0, 20);
  expect_chunk(chunks[1], 20, 12);
}

TEST(MacosUnicodeChunkTest, DoesNotSplitNonBmpSurrogatePair) {
  std::u16string text(19, u'a');
  text.append(u"\U0001F600");
  text.push_back(u'b');

  const auto chunks = platf::macos::unicode_chunks<char16_t>(text);

  ASSERT_EQ(chunks.size(), 2);
  expect_chunk(chunks[0], 0, 19);
  expect_chunk(chunks[1], 19, 3);
  EXPECT_GE(text[chunks[1].offset], 0xD800);
  EXPECT_LE(text[chunks[1].offset], 0xDBFF);
}
