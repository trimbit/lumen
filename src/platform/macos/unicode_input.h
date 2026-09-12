/**
 * @file src/platform/macos/unicode_input.h
 * @brief Helpers for safely splitting Unicode text into macOS keyboard events.
 */
#pragma once

// standard includes
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace platf::macos {
  constexpr std::size_t UNICODE_EVENT_MAX_CODE_UNITS = 20;

  struct unicode_chunk_t {
    std::size_t offset;
    std::size_t length;
  };

  template<typename CodeUnit>
  std::vector<unicode_chunk_t> unicode_chunks(std::span<const CodeUnit> characters) {
    std::vector<unicode_chunk_t> chunks;
    std::size_t offset = 0;

    while (offset < characters.size()) {
      auto length = std::min(UNICODE_EVENT_MAX_CODE_UNITS, characters.size() - offset);
      if (offset + length < characters.size()) {
        const auto last = static_cast<std::uint16_t>(characters[offset + length - 1]);
        const auto next = static_cast<std::uint16_t>(characters[offset + length]);
        const bool splits_surrogate_pair = last >= 0xD800 && last <= 0xDBFF && next >= 0xDC00 && next <= 0xDFFF;
        if (splits_surrogate_pair) {
          --length;
        }
      }

      chunks.push_back({offset, length});
      offset += length;
    }

    return chunks;
  }
}  // namespace platf::macos
