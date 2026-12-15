/**
 * @file src/webrtc/webrtc_rtp.cpp
 * @brief Host-independent WebRTC RTP/RTCP/RTX packetization, feedback, and pacing/gating primitives.
 */

#if defined(_WIN32) && !defined(NOMINMAX)
  #define NOMINMAX
#endif

// local includes
#include "webrtc_protocol.h"
#include "webrtc_rtp.h"

// standard includes
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <utility>

// lib includes
#if !defined(SUNSHINE_ENABLE_WEBRTC) || SUNSHINE_ENABLE_WEBRTC
  #include <rtc/rtc.hpp>
#endif

namespace webrtc {
  std::optional<std::uint64_t> parse_rtcp_remb_bps(
    const std::byte *packet,
    std::size_t length,
    std::uint32_t expected_media_ssrc
  ) {
    // Minimum REMB packet: 4B RTCP header + 4B sender SSRC + 4B media SSRC (0) + 4B "REMB" + 4B (num_ssrc + exp/mantissa)
    if (!packet || length < 20) {
      return std::nullopt;
    }

    const auto b0 = std::to_integer<std::uint8_t>(packet[0]);
    const auto pt = std::to_integer<std::uint8_t>(packet[1]);
    const std::uint8_t version = (b0 >> 6) & 0x03u;
    const std::uint8_t fmt = b0 & 0x1Fu;
    if (version != 2u || pt != 206u || fmt != 15u) {
      return std::nullopt;
    }

    if (std::to_integer<std::uint8_t>(packet[12]) != 'R' ||
        std::to_integer<std::uint8_t>(packet[13]) != 'E' ||
        std::to_integer<std::uint8_t>(packet[14]) != 'M' ||
        std::to_integer<std::uint8_t>(packet[15]) != 'B') {
      return std::nullopt;
    }

    const std::size_t num_ssrc = std::to_integer<std::uint8_t>(packet[16]);
    if (length < 20u + num_ssrc * 4u) {
      return std::nullopt;
    }

    if (expected_media_ssrc != 0 && num_ssrc > 0) {
      bool matched = false;
      for (std::size_t i = 0; i < num_ssrc; ++i) {
        const std::size_t off = 20u + i * 4u;
        const std::uint32_t ssrc = read_be32(packet + off);
        if (ssrc == expected_media_ssrc) {
          matched = true;
          break;
        }
      }
      if (!matched) {
        return std::nullopt;
      }
    }

    const auto b17 = std::to_integer<std::uint8_t>(packet[17]);
    const auto b18 = std::to_integer<std::uint8_t>(packet[18]);
    const auto b19 = std::to_integer<std::uint8_t>(packet[19]);
    const std::uint8_t exp = (b17 >> 2) & 0x3Fu;
    const std::uint32_t mantissa = ((static_cast<std::uint32_t>(b17 & 0x03u)) << 16) |
                                   (static_cast<std::uint32_t>(b18) << 8) |
                                   static_cast<std::uint32_t>(b19);

    if (mantissa == 0) {
      return std::uint64_t {0};
    }

    // Clamp shift to prevent UB / overflow (anything above 10 Gbps is capped).
    constexpr std::uint64_t kMaxBps = 10'000'000'000ULL;
    if (exp >= 46u) {
      return kMaxBps;
    }
    const std::uint64_t raw = static_cast<std::uint64_t>(mantissa) << exp;
    return std::min(raw, kMaxBps);
  }

  std::vector<std::uint16_t> parse_rtcp_nack_seqs(
    const std::byte *packet,
    std::size_t length,
    std::uint32_t expected_media_ssrc
  ) {
    std::vector<std::uint16_t> seqs;
    if (!packet || length < 16) {
      return seqs;
    }
    const auto b0 = std::to_integer<std::uint8_t>(packet[0]);
    const auto pt = std::to_integer<std::uint8_t>(packet[1]);
    if (((b0 >> 6) & 0x03u) != 2u || pt != 205u || (b0 & 0x1Fu) != 1u) {
      return seqs;
    }
    const std::size_t declared_len = (static_cast<std::size_t>(read_be16(packet + 2)) + 1u) * 4u;
    const std::size_t usable_len = std::min(length, declared_len);
    if (usable_len < 16u) {
      return seqs;
    }
    const std::uint32_t media_ssrc = read_be32(packet + 8);
    if (expected_media_ssrc != 0u && media_ssrc != expected_media_ssrc) {
      return seqs;
    }
    const std::size_t fci_count = (usable_len - 12u) / 4u;
    seqs.reserve(fci_count * 2u);
    for (std::size_t i = 0; i < fci_count; ++i) {
      const std::size_t off = 12u + i * 4u;
      const std::uint16_t pid = read_be16(packet + off);
      const std::uint16_t blp = read_be16(packet + off + 2u);
      seqs.push_back(pid);
      for (std::uint16_t bit = 0; bit < 16u; ++bit) {
        if ((blp & (1u << bit)) != 0u) {
          seqs.push_back(static_cast<std::uint16_t>(pid + bit + 1u));
        }
      }
    }
    return seqs;
  }

  std::optional<rtcp_rr_report_t> parse_rtcp_receiver_report(
    const std::byte *packet,
    std::size_t length,
    std::uint32_t expected_media_ssrc
  ) {
    if (!packet || length < 8u) {
      return std::nullopt;
    }
    const auto b0 = std::to_integer<std::uint8_t>(packet[0]);
    const auto pt = std::to_integer<std::uint8_t>(packet[1]);
    if (((b0 >> 6) & 0x03u) != 2u || pt != 201u) {
      return std::nullopt;
    }
    const std::size_t rc = b0 & 0x1Fu;
    if (rc == 0u) {
      return std::nullopt;
    }
    const std::size_t declared_len = (static_cast<std::size_t>(read_be16(packet + 2)) + 1u) * 4u;
    const std::size_t usable_len = std::min(length, declared_len);
    const std::uint32_t sender_ssrc = read_be32(packet + 4);
    for (std::size_t i = 0; i < rc; ++i) {
      const std::size_t off = 8u + i * 24u;
      if (off + 24u > usable_len) {
        break;
      }
      const std::uint32_t media_ssrc = read_be32(packet + off);
      if (expected_media_ssrc != 0u && media_ssrc != expected_media_ssrc) {
        continue;
      }
      rtcp_rr_report_t rr {};
      rr.sender_ssrc = sender_ssrc;
      rr.media_ssrc = media_ssrc;
      rr.fraction_lost = std::to_integer<std::uint8_t>(packet[off + 4]);
      // 24-bit signed cumulative packets lost (sign-extended to int32_t).
      std::uint32_t lost24 = (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(packet[off + 5])) << 16) |
                             (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(packet[off + 6])) << 8) |
                             static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(packet[off + 7]));
      if ((lost24 & 0x800000u) != 0u) {
        lost24 |= 0xFF000000u;
      }
      rr.cumulative_lost = static_cast<std::int32_t>(lost24);
      rr.extended_highest_seq = read_be32(packet + off + 8);
      rr.jitter = read_be32(packet + off + 12);
      rr.lsr = read_be32(packet + off + 16);
      rr.dlsr = read_be32(packet + off + 20);
      return rr;
    }
    return std::nullopt;
  }

  std::vector<std::byte> build_rtcp_sender_report(
    std::uint32_t ssrc,
    std::uint64_t ntp_timestamp,
    std::uint32_t rtp_timestamp,
    std::uint32_t packet_count,
    std::uint32_t octet_count
  ) {
    std::vector<std::byte> sr(28);
    sr[0] = static_cast<std::byte>(0x80);  // V=2, RC=0
    sr[1] = static_cast<std::byte>(200);  // PT=SR
    write_be16(sr.data() + 2, 6);  // length in 32-bit words minus 1 (28/4 - 1 = 6)
    write_be32(sr.data() + 4, ssrc);
    write_be64(sr.data() + 8, ntp_timestamp);
    write_be32(sr.data() + 16, rtp_timestamp);
    write_be32(sr.data() + 20, packet_count);
    write_be32(sr.data() + 24, octet_count);
    return sr;
  }

  std::vector<std::byte> build_opus_rtp_packet(
    std::uint8_t payload_type,
    bool marker,
    std::uint16_t seq,
    std::uint32_t timestamp,
    std::uint32_t ssrc,
    const std::uint8_t *payload,
    std::size_t payload_size
  ) {
    std::vector<std::byte> rtp(12 + payload_size);
    rtp[0] = static_cast<std::byte>(0x80);  // V=2
    rtp[1] = static_cast<std::byte>((marker ? 0x80u : 0x00u) | (payload_type & 0x7Fu));
    write_be16(rtp.data() + 2, seq);
    write_be32(rtp.data() + 4, timestamp);
    write_be32(rtp.data() + 8, ssrc);
    if (payload && payload_size > 0) {
      std::memcpy(rtp.data() + 12, payload, payload_size);
    }
    return rtp;
  }

  std::optional<parsed_rtp_packet_t> parse_rtp_packet(
    const std::byte *packet,
    std::size_t length
  ) noexcept {
    if (!packet || length < 12) {
      return std::nullopt;
    }
    const auto b0 = std::to_integer<std::uint8_t>(packet[0]);
    if ((b0 >> 6) != 2u) {
      return std::nullopt;
    }
    const auto b1 = std::to_integer<std::uint8_t>(packet[1]);
    const bool has_padding = (b0 & 0x20u) != 0u;
    const bool has_ext = (b0 & 0x10u) != 0u;
    const std::size_t cc = b0 & 0x0Fu;

    std::size_t header_len = 12u + cc * 4u;
    if (length < header_len) {
      return std::nullopt;
    }
    if (has_ext) {
      if (length < header_len + 4u) {
        return std::nullopt;
      }
      const std::size_t ext_words = read_be16(packet + header_len + 2u);
      header_len += 4u + ext_words * 4u;
      if (length < header_len) {
        return std::nullopt;
      }
    }

    std::size_t payload_end = length;
    if (has_padding) {
      const std::size_t pad = std::to_integer<std::uint8_t>(packet[length - 1u]);
      if (pad == 0u || pad > payload_end - header_len) {
        return std::nullopt;
      }
      payload_end -= pad;
    }

    parsed_rtp_packet_t out {};
    out.payload_type = b1 & 0x7Fu;
    out.marker = (b1 & 0x80u) != 0u;
    out.seq = read_be16(packet + 2u);
    out.timestamp = read_be32(packet + 4u);
    out.ssrc = read_be32(packet + 8u);
    out.payload_offset = header_len;
    out.payload_size = payload_end - header_len;
    return out;
  }

  std::vector<nal_unit_view_t> split_annexb_nal_units(
    const std::uint8_t *data,
    std::size_t size
  ) {
    std::vector<nal_unit_view_t> units;
    if (!data || size < 3u) {
      return units;
    }

    auto find_start_code = [&](std::size_t from, std::size_t &code_len) -> std::size_t {
      for (std::size_t i = from; i + 2u < size; ++i) {
        if (data[i] == 0x00u && data[i + 1u] == 0x00u) {
          if (data[i + 2u] == 0x01u) {
            code_len = 3u;
            return i;
          }
          if (i + 3u < size && data[i + 2u] == 0x00u && data[i + 3u] == 0x01u) {
            code_len = 4u;
            return i;
          }
        }
      }
      code_len = 0u;
      return size;
    };

    std::size_t cur_code_len = 0u;
    std::size_t pos = find_start_code(0u, cur_code_len);
    while (pos < size) {
      const std::size_t nal_start = pos + cur_code_len;
      std::size_t next_code_len = 0u;
      const std::size_t next_pos = find_start_code(nal_start, next_code_len);
      if (next_pos > nal_start) {
        units.push_back(nal_unit_view_t {
          data + nal_start,
          next_pos - nal_start,
          cur_code_len,
        });
      }
      pos = next_pos;
      cur_code_len = next_code_len;
    }
    return units;
  }

  namespace {
    [[nodiscard]] std::size_t count_annexb_nal_rtp_packets(
      std::size_t nal_size,
      std::size_t max_frag,
      std::size_t nal_hdr_bytes,
      std::size_t fu_hdr_bytes
    ) noexcept {
      if (nal_size == 0) {
        return 0;
      }
      if (nal_size <= max_frag) {
        return 1;
      }
      const double fragments_count = std::ceil(static_cast<double>(nal_size) / static_cast<double>(max_frag));
      const auto frag_max = static_cast<std::size_t>(
        static_cast<std::uint16_t>(static_cast<int>(std::ceil(static_cast<double>(nal_size) / fragments_count)))
      );
      const std::size_t frag_payload_max = (frag_max > fu_hdr_bytes) ? (frag_max - fu_hdr_bytes) : 1;
      const std::size_t payload_size = (nal_size > nal_hdr_bytes) ? (nal_size - nal_hdr_bytes) : 0;
      if (payload_size == 0) {
        return 1;
      }
      return (payload_size + frag_payload_max - 1) / frag_payload_max;
    }

    [[nodiscard]] std::size_t count_av1_rtp_packets(
      const std::uint8_t *data,
      std::size_t size,
      std::size_t max_frag
    ) noexcept {
      constexpr std::size_t kPayloadHeaderSize = 1;
      constexpr std::size_t kObuHeaderSize = 1;
      constexpr std::size_t kOneByteLeb128Size = 1;
      constexpr std::uint8_t kObuHasExtensionMask = 0x04u;
      constexpr std::uint8_t kObuHasSizeMask = 0x02u;
      constexpr std::uint8_t kObuTypeMask = 0x78u;
      constexpr std::uint8_t kObuTypeSequenceHeader = 1u;

      std::size_t index = 0;
      if (size > 2 && data[0] == 0x12u && data[1] == 0x00u) {
        index = 2;
      }

      std::size_t total_packets = 0;
      std::size_t cached_seq_hdr_size = 0;
      bool parsed_any_obu = false;

      while (index < size) {
        const std::uint8_t header0 = data[index];
        if ((header0 & kObuHasSizeMask) == 0) {
          break;
        }
        const bool has_ext = (header0 & kObuHasExtensionMask) != 0;
        const std::size_t hdr_size = kObuHeaderSize + (has_ext ? 1u : 0u);
        if (index + hdr_size > size) {
          break;
        }
        const std::size_t leb_start = index + hdr_size;
        std::uint64_t obu_len = 0;
        std::size_t leb_size = 0;
        bool leb_ok = false;
        while (leb_size < 8 && (leb_start + leb_size) < size) {
          const std::uint8_t b = data[leb_start + leb_size];
          obu_len |= static_cast<std::uint64_t>(b & 0x7Fu) << (leb_size * 7u);
          ++leb_size;
          if ((b & 0x80u) == 0) {
            leb_ok = true;
            break;
          }
        }
        if (!leb_ok) {
          break;
        }
        const std::size_t payload_start = leb_start + leb_size;
        const std::size_t avail_payload = (payload_start <= size) ? (size - payload_start) : 0;
        const std::size_t clipped_payload = (obu_len <= avail_payload) ? static_cast<std::size_t>(obu_len) : 0;
        const std::size_t obu_size = hdr_size + clipped_payload;
        parsed_any_obu = true;

        const std::uint8_t obu_type = static_cast<std::uint8_t>((header0 & kObuTypeMask) >> 3u);
        if (obu_type == kObuTypeSequenceHeader &&
            obu_size + kPayloadHeaderSize + kOneByteLeb128Size < max_frag) {
          cached_seq_hdr_size = obu_size;
        } else {
          if (obu_type == kObuTypeSequenceHeader) {
            cached_seq_hdr_size = 0;
          }
          std::size_t remaining = obu_size;
          while (remaining > 0) {
            std::size_t metadata_size = kPayloadHeaderSize;
            if (cached_seq_hdr_size > 0) {
              metadata_size += kOneByteLeb128Size + cached_seq_hdr_size;
              cached_seq_hdr_size = 0;
            }
            const std::size_t payload_cap = (max_frag > metadata_size) ? (max_frag - metadata_size) : 1;
            const std::size_t take = std::min(remaining, payload_cap);
            remaining -= take;
            ++total_packets;
          }
        }

        if (obu_len > size - payload_start) {
          break;
        }
        index = payload_start + static_cast<std::size_t>(obu_len);
      }

      if (!parsed_any_obu || total_packets == 0) {
        const std::size_t eff = (max_frag > kPayloadHeaderSize) ? (max_frag - kPayloadHeaderSize) : 1;
        return std::max<std::size_t>(1, (size + eff - 1) / eff);
      }
      return total_packets;
    }
  }  // namespace

  std::size_t count_video_rtp_packets(
    video_codec_e codec,
    const std::uint8_t *data,
    std::size_t size,
    int packetsize
  ) noexcept {
    if (!data || size == 0) {
      return 0;
    }
    const std::size_t max_frag = static_cast<std::size_t>(std::clamp(packetsize, 512, 1200));

    if (codec == video_codec_e::av1) {
      return count_av1_rtp_packets(data, size, max_frag);
    }

    const std::size_t nal_hdr_bytes = (codec == video_codec_e::hevc) ? 2u : 1u;
    const std::size_t fu_hdr_bytes = (codec == video_codec_e::hevc) ? 3u : 2u;

    auto find_start_code = [&](std::size_t from, std::size_t &code_len) noexcept -> std::size_t {
      for (std::size_t i = from; i + 2 < size; ++i) {
        if (data[i] == 0x00 && data[i + 1] == 0x00) {
          if (data[i + 2] == 0x01) {
            code_len = 3u;
            return i;
          }
          if (i + 3 < size && data[i + 2] == 0x00 && data[i + 3] == 0x01) {
            code_len = 4u;
            return i;
          }
        }
      }
      code_len = 0u;
      return size;
    };

    std::size_t total_packets = 0;
    std::size_t cur_code_len = 0u;
    std::size_t pos = find_start_code(0u, cur_code_len);
    if (pos >= size) {
      // Fallback for raw single-NAL buffers without Annex-B start codes.
      return count_annexb_nal_rtp_packets(size, max_frag, nal_hdr_bytes, fu_hdr_bytes);
    }
    while (pos < size) {
      const std::size_t nal_start = pos + cur_code_len;
      std::size_t next_code_len = 0u;
      const std::size_t next_pos = find_start_code(nal_start, next_code_len);
      if (next_pos > nal_start) {
        total_packets += count_annexb_nal_rtp_packets(next_pos - nal_start, max_frag, nal_hdr_bytes, fu_hdr_bytes);
      }
      pos = next_pos;
      cur_code_len = next_code_len;
    }
    return std::max<std::size_t>(1, total_packets);
  }

  oversized_idr_action_t oversized_idr_guard_t::on_frame(
    bool is_idr,
    std::size_t exact_packets,
    int current_total_bitrate_kbps,
    std::chrono::steady_clock::time_point now
  ) noexcept {
    oversized_idr_action_t action {};
    if (is_idr) {
      if (exact_packets > max_frame_packets_) {
        action.drop_oversized_idr = true;
        action.request_idr = true;
        if (!backoff_active_) {
          if (current_total_bitrate_kbps > min_bitrate_kbps_) {
            saved_bitrate_kbps_ = current_total_bitrate_kbps;
            backoff_active_ = true;
            backoff_started_at_ = now;
            backoff_steps_ = 1;
            backoff_bitrate_kbps_ = std::max(min_bitrate_kbps_, current_total_bitrate_kbps / 2);
            action.apply_bitrate_kbps = backoff_bitrate_kbps_;
          }
        } else if (backoff_steps_ < max_backoff_steps_ && backoff_bitrate_kbps_ > min_bitrate_kbps_) {
          ++backoff_steps_;
          backoff_bitrate_kbps_ = std::max(min_bitrate_kbps_, backoff_bitrate_kbps_ / 2);
          action.apply_bitrate_kbps = backoff_bitrate_kbps_;
        }
        return action;
      }

      if (backoff_active_) {
        action.apply_bitrate_kbps = saved_bitrate_kbps_;
        action.restoring_bitrate = true;
        reset();
      }
      return action;
    }

    if (backoff_active_ && now >= backoff_started_at_ && (now - backoff_started_at_) >= backoff_timeout_) {
      action.apply_bitrate_kbps = saved_bitrate_kbps_;
      action.restoring_bitrate = true;
      reset();
    }
    return action;
  }

  frame_gate_decision_t frame_gate_t::evaluate(bool is_idr, bool backlog_exceeded) noexcept {
    if (is_idr) {
      dropping_until_idr_ = false;
      return {true, false};
    }

    if (dropping_until_idr_) {
      return {false, false};
    }

    if (backlog_exceeded) {
      dropping_until_idr_ = true;
      return {false, true};
    }

    return {true, false};
  }

  audio_rtp_frame_t audio_rtp_clock_t::next(
    int packet_duration_ms,
    std::chrono::steady_clock::time_point now
  ) noexcept {
    const int clamped_ms = std::max(1, packet_duration_ms);
    const std::uint32_t step = static_cast<std::uint32_t>(clamped_ms * 48);
    if (!initialized_) {
      initialized_ = true;
      last_send_time_ = now;
      last_step_samples_ = step;
      const std::uint32_t ts = next_timestamp_;
      next_timestamp_ = static_cast<std::uint32_t>(ts + step);
      return {ts, true};
    }

    const auto effective_gap = std::max(gap_threshold_, std::chrono::milliseconds(clamped_ms * 3));
    const auto elapsed = now - last_send_time_;
    if (elapsed >= effective_gap) {
      const std::uint32_t prev_ts = static_cast<std::uint32_t>(next_timestamp_ - last_step_samples_);
      const auto elapsed_us = std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count();
      const std::uint64_t raw_samples =
        (static_cast<std::uint64_t>(std::max<std::int64_t>(0, elapsed_us)) * 48ULL + 500ULL) / 1000ULL;
      const std::uint64_t step_u64 = static_cast<std::uint64_t>(step);
      const std::uint64_t rounded_frames = (raw_samples + step_u64 / 2ULL) / step_u64;
      const std::uint64_t advance_samples = std::max<std::uint64_t>(last_step_samples_, rounded_frames * step_u64);
      const std::uint32_t ts = static_cast<std::uint32_t>(prev_ts + static_cast<std::uint32_t>(advance_samples));
      next_timestamp_ = static_cast<std::uint32_t>(ts + step);
      last_send_time_ = now;
      last_step_samples_ = step;
      return {ts, true};
    }

    const std::uint32_t ts = next_timestamp_;
    next_timestamp_ = static_cast<std::uint32_t>(ts + step);
    last_send_time_ = now;
    last_step_samples_ = step;
    return {ts, false};
  }

  std::uint32_t current_abs_send_time_24bit() {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    const auto secs = std::chrono::duration_cast<std::chrono::seconds>(now);
    const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(now - secs);
    const std::uint32_t sec_mod64 = static_cast<std::uint32_t>(secs.count()) & 0x3Fu;
    const std::uint32_t frac18 = static_cast<std::uint32_t>((static_cast<std::uint64_t>(ns.count()) << 18) / 1000000000ULL) & 0x3FFFFu;
    return (sec_mod64 << 18) | frac18;
  }

  bool stamp_one_byte_rtp_extension(
    std::vector<std::byte> &rtp_packet,
    std::uint8_t ext_id,
    const std::byte *ext_data,
    std::size_t ext_len
  ) {
    if (ext_id == 0 || ext_id > 14 || !ext_data || ext_len == 0 || ext_len > 16 || rtp_packet.size() < 12) {
      return false;
    }

    const auto b0 = std::to_integer<std::uint8_t>(rtp_packet[0]);
    if ((b0 >> 6) != 2) {
      return false;
    }
    const std::size_t cc = b0 & 0x0Fu;
    const bool has_ext = (b0 & 0x10u) != 0;
    const std::size_t fixed_hdr_len = 12 + cc * 4;
    if (rtp_packet.size() < fixed_hdr_len) {
      return false;
    }

    const std::byte elem_hdr = static_cast<std::byte>((ext_id << 4) | static_cast<std::uint8_t>(ext_len - 1u));
    const std::size_t elem_size = 1u + ext_len;

    if (!has_ext) {
      const std::size_t ext_words = (elem_size + 3u) / 4u;
      const std::size_t ext_block_bytes = 4u + ext_words * 4u;
      rtp_packet[0] = static_cast<std::byte>(b0 | 0x10u);
      rtp_packet.insert(
        rtp_packet.begin() + static_cast<std::ptrdiff_t>(fixed_hdr_len),
        ext_block_bytes,
        std::byte {0}
      );
      write_be16(rtp_packet.data() + fixed_hdr_len, 0xBEDEu);
      write_be16(rtp_packet.data() + fixed_hdr_len + 2u, static_cast<std::uint16_t>(ext_words));
      rtp_packet[fixed_hdr_len + 4u] = elem_hdr;
      std::memcpy(rtp_packet.data() + fixed_hdr_len + 5u, ext_data, ext_len);
      return true;
    }

    if (rtp_packet.size() < fixed_hdr_len + 4u) {
      return false;
    }

    const std::uint16_t profile = read_be16(rtp_packet.data() + fixed_hdr_len);
    if (profile != 0xBEDEu) {
      return false;
    }
    const std::uint16_t ext_words = read_be16(rtp_packet.data() + fixed_hdr_len + 2u);
    const std::size_t ext_body_start = fixed_hdr_len + 4u;
    const std::size_t ext_body_len = static_cast<std::size_t>(ext_words) * 4u;
    if (rtp_packet.size() < ext_body_start + ext_body_len) {
      return false;
    }

    std::size_t cursor = ext_body_start;
    const std::size_t ext_body_end = ext_body_start + ext_body_len;
    std::size_t used_end = ext_body_start;
    while (cursor < ext_body_end) {
      const auto elem = std::to_integer<std::uint8_t>(rtp_packet[cursor]);
      if (elem == 0x00) {
        ++cursor;
        continue;
      }
      const std::uint8_t id = elem >> 4;
      if (id == 15) {
        break;
      }
      const std::size_t len = static_cast<std::size_t>(elem & 0x0Fu) + 1u;
      if (cursor + 1u + len > ext_body_end) {
        return false;
      }
      if (id == ext_id) {
        if (len != ext_len) {
          return false;
        }
        std::memcpy(rtp_packet.data() + cursor + 1u, ext_data, ext_len);
        return true;
      }
      cursor += 1u + len;
      used_end = cursor;
    }

    const std::size_t avail = ext_body_end - used_end;
    std::size_t new_ext_body_end = ext_body_end;
    if (avail < elem_size) {
      const std::size_t needed = elem_size - avail;
      const std::size_t grow_words = (needed + 3u) / 4u;
      const std::size_t new_ext_words = static_cast<std::size_t>(ext_words) + grow_words;
      if (new_ext_words > 0xFFFFu) {
        return false;
      }
      write_be16(rtp_packet.data() + fixed_hdr_len + 2u, static_cast<std::uint16_t>(new_ext_words));
      rtp_packet.insert(
        rtp_packet.begin() + static_cast<std::ptrdiff_t>(ext_body_end),
        grow_words * 4u,
        std::byte {0}
      );
      new_ext_body_end += grow_words * 4u;
    }

    rtp_packet[used_end] = elem_hdr;
    std::memcpy(rtp_packet.data() + used_end + 1u, ext_data, ext_len);
    if (used_end + elem_size < new_ext_body_end) {
      std::memset(rtp_packet.data() + used_end + elem_size, 0, new_ext_body_end - (used_end + elem_size));
    }
    return true;
  }

  bool stamp_abs_send_time_extension(
    std::vector<std::byte> &rtp_packet,
    std::uint8_t ext_id,
    std::uint32_t abs_send_time_24bit
  ) {
    const std::array<std::byte, 3> payload {
      static_cast<std::byte>((abs_send_time_24bit >> 16) & 0xFFu),
      static_cast<std::byte>((abs_send_time_24bit >> 8) & 0xFFu),
      static_cast<std::byte>(abs_send_time_24bit & 0xFFu),
    };
    return stamp_one_byte_rtp_extension(rtp_packet, ext_id, payload.data(), payload.size());
  }

  bool stamp_color_space_extension(
    std::vector<std::byte> &rtp_packet,
    std::uint8_t ext_id,
    bool full_range
  ) {
    const std::array<std::byte, 4> payload {
      std::byte {1},  // BT.709 primaries
      std::byte {1},  // BT.709 transfer
      std::byte {1},  // BT.709 matrix
      static_cast<std::byte>((full_range ? 2u : 1u) << 4),  // RangeID (2=Full, 1=Limited), chroma siting 0/0
    };
    return stamp_one_byte_rtp_extension(rtp_packet, ext_id, payload.data(), payload.size());
  }

  double fast_abr_tracker_t::rr_fraction_loss_pct(std::uint8_t fraction_lost) noexcept {
    return (static_cast<double>(fraction_lost) * 100.0) / 256.0;
  }

  double fast_abr_tracker_t::compute_rr_rtt_ms(
    std::uint32_t lsr,
    std::uint32_t dlsr,
    std::uint32_t now_compact_ntp
  ) noexcept {
    if (lsr == 0u || now_compact_ntp == 0u) {
      return 0.0;
    }
    const std::uint32_t delta_ntp = now_compact_ntp - lsr;
    // Reject backward clock skew (> 2^31 compact NTP units) and negative RTT after subtracting DLSR.
    if (delta_ntp >= 0x80000000u || delta_ntp <= dlsr) {
      return 0.0;
    }
    const std::uint32_t rtt_ntp = delta_ntp - dlsr;
    const double rtt_ms = (static_cast<double>(rtt_ntp) * 1000.0) / 65536.0;
    constexpr double kMaxPlausibleRttMs = 60000.0;
    return (rtt_ms > kMaxPlausibleRttMs) ? 0.0 : rtt_ms;
  }

  void fast_abr_tracker_t::reset() noexcept {
    initialized_ = false;
    window_start_ = {};
    last_packets_sent_ = 0;
    last_rtx_sent_ = 0;
    last_rtx_missed_ = 0;
    has_last_rr_ = false;
    last_rr_ext_seq_ = 0;
    pending_rr_.reset();
    pending_rr_ntp_ = 0;
  }

  fast_abr_sample_t fast_abr_tracker_t::evaluate(
    std::chrono::steady_clock::time_point now,
    std::uint64_t packets_sent,
    std::uint64_t rtx_sent,
    std::uint64_t rtx_missed,
    const std::optional<rtcp_rr_report_t> &rr_opt,
    std::uint64_t now_ntp_timestamp
  ) noexcept {
    fast_abr_sample_t out {};
    if (!initialized_ || now < window_start_ || packets_sent < last_packets_sent_) {
      initialized_ = true;
      window_start_ = now;
      last_packets_sent_ = packets_sent;
      last_rtx_sent_ = rtx_sent;
      last_rtx_missed_ = rtx_missed;
      pending_rr_.reset();
      pending_rr_ntp_ = 0;
      if (rr_opt.has_value()) {
        has_last_rr_ = true;
        last_rr_ext_seq_ = rr_opt->extended_highest_seq;
      }
      return out;
    }

    auto is_newer_ext_seq = [](std::uint32_t candidate, std::uint32_t baseline) noexcept -> bool {
      return static_cast<std::int32_t>(candidate - baseline) > 0;
    };

    if (rr_opt.has_value()) {
      const bool newer_than_committed = !has_last_rr_ || is_newer_ext_seq(rr_opt->extended_highest_seq, last_rr_ext_seq_);
      if (newer_than_committed) {
        const bool newer_than_pending =
          !pending_rr_.has_value() || is_newer_ext_seq(rr_opt->extended_highest_seq, pending_rr_->extended_highest_seq);
        if (newer_than_pending) {
          pending_rr_ = *rr_opt;
          pending_rr_ntp_ = now_ntp_timestamp;
        } else if (rr_opt->extended_highest_seq == pending_rr_->extended_highest_seq &&
                   pending_rr_ntp_ == 0 && now_ntp_timestamp != 0) {
          pending_rr_ntp_ = now_ntp_timestamp;
        }
      }
    }

    const std::uint64_t delta_packets = packets_sent - last_packets_sent_;
    out.delta_packets = delta_packets;

    const auto elapsed = now - window_start_;
    if (elapsed < min_interval_ || delta_packets < min_delta_packets_) {
      return out;
    }

    const std::uint64_t delta_rtx = (rtx_sent >= last_rtx_sent_) ? (rtx_sent - last_rtx_sent_) : 0u;
    const std::uint64_t delta_rtx_miss = (rtx_missed >= last_rtx_missed_) ? (rtx_missed - last_rtx_missed_) : 0u;
    const std::uint64_t rtx_events =
      (delta_rtx >= delta_packets) ?
        delta_packets :
        std::min<std::uint64_t>(delta_rtx + std::min<std::uint64_t>(delta_rtx_miss, delta_packets - delta_rtx), delta_packets);

    out.ready = true;
    out.rtx_loss_pct = (static_cast<double>(rtx_events) * 100.0) / static_cast<double>(delta_packets);

    if (pending_rr_.has_value()) {
      out.rr_loss_pct = rr_fraction_loss_pct(pending_rr_->fraction_lost);
      const std::uint64_t ntp_for_rtt = (pending_rr_ntp_ != 0u) ? pending_rr_ntp_ : now_ntp_timestamp;
      out.rtt_ms = compute_rr_rtt_ms(pending_rr_->lsr, pending_rr_->dlsr, compact_ntp(ntp_for_rtt));
      has_last_rr_ = true;
      last_rr_ext_seq_ = pending_rr_->extended_highest_seq;
      pending_rr_.reset();
      pending_rr_ntp_ = 0;
    }

    out.effective_loss_pct = std::max(out.rr_loss_pct, out.rtx_loss_pct);

    window_start_ = now;
    last_packets_sent_ = packets_sent;
    last_rtx_sent_ = rtx_sent;
    last_rtx_missed_ = rtx_missed;
    return out;
  }

  rtx_cache_t::rtx_cache_t(std::size_t capacity, std::chrono::milliseconds cooldown):
      capacity_ {std::max<std::size_t>(1, capacity)},
      cooldown_ {cooldown},
      slots_(capacity_) {}

  void rtx_cache_t::store(
    std::uint16_t orig_seq,
    std::vector<std::byte> rtp_packet,
    [[maybe_unused]] std::chrono::steady_clock::time_point now
  ) {
    auto &slot = slots_[orig_seq % capacity_];
    slot.seq = orig_seq;
    slot.packet = std::move(rtp_packet);
    slot.last_retransmit = {};
    slot.valid = true;
  }

  std::optional<std::vector<std::byte>> rtx_cache_t::encapsulate_rfc4588(
    const std::vector<std::byte> &orig_rtp,
    std::uint8_t rtx_payload_type,
    std::uint32_t rtx_ssrc,
    std::uint16_t rtx_seq
  ) {
    if (orig_rtp.size() < 12) {
      return std::nullopt;
    }
    const auto b0 = std::to_integer<std::uint8_t>(orig_rtp[0]);
    if ((b0 >> 6) != 2) {
      return std::nullopt;
    }
    const std::size_t cc = b0 & 0x0Fu;
    const bool has_ext = (b0 & 0x10u) != 0;
    std::size_t hdr_len = 12 + cc * 4;
    if (orig_rtp.size() < hdr_len) {
      return std::nullopt;
    }
    if (has_ext) {
      if (orig_rtp.size() < hdr_len + 4) {
        return std::nullopt;
      }
      const std::size_t ext_words = read_be16(orig_rtp.data() + hdr_len + 2);
      hdr_len += 4 + ext_words * 4;
      if (orig_rtp.size() < hdr_len) {
        return std::nullopt;
      }
    }

    const std::uint16_t orig_seq = read_be16(orig_rtp.data() + 2);
    const std::size_t payload_len = orig_rtp.size() - hdr_len;

    std::vector<std::byte> rtx(orig_rtp.size() + 2);
    std::memcpy(rtx.data(), orig_rtp.data(), hdr_len);

    // Keep marker bit, replace payload type, sequence number, and SSRC.
    const auto orig_b1 = std::to_integer<std::uint8_t>(orig_rtp[1]);
    rtx[1] = static_cast<std::byte>((orig_b1 & 0x80u) | (rtx_payload_type & 0x7Fu));
    write_be16(rtx.data() + 2, rtx_seq);
    write_be32(rtx.data() + 8, rtx_ssrc);

    // Insert 2-byte big-endian Original Sequence Number (OSN) per RFC 4588.
    write_be16(rtx.data() + hdr_len, orig_seq);

    if (payload_len > 0) {
      std::memcpy(rtx.data() + hdr_len + 2, orig_rtp.data() + hdr_len, payload_len);
    }
    return rtx;
  }

  std::optional<std::vector<std::byte>> rtx_cache_t::build_rtx(
    std::uint16_t orig_seq,
    std::uint8_t rtx_payload_type,
    std::uint32_t rtx_ssrc,
    std::uint16_t &rtx_seq_io,
    bool use_rtx_encapsulation,
    bool &missed_cache,
    std::chrono::steady_clock::time_point now
  ) {
    auto &slot = slots_[orig_seq % capacity_];
    if (!slot.valid || slot.seq != orig_seq) {
      missed_cache = true;
      return std::nullopt;
    }

    missed_cache = false;
    if (slot.last_retransmit != std::chrono::steady_clock::time_point {} &&
        (now - slot.last_retransmit) < cooldown_) {
      return std::nullopt;
    }

    slot.last_retransmit = now;
    if (!use_rtx_encapsulation) {
      return slot.packet;
    }

    return encapsulate_rfc4588(slot.packet, rtx_payload_type, rtx_ssrc, rtx_seq_io++);
  }

#if !defined(SUNSHINE_ENABLE_WEBRTC) || SUNSHINE_ENABLE_WEBRTC
  video_rtp_packetizer_t create_video_rtp_packetizer(const video_rtp_packetizer_config_t &cfg) {
    video_rtp_packetizer_t out {};
    out.config = std::make_shared<rtc::RtpPacketizationConfig>(
      cfg.ssrc,
      cfg.cname,
      cfg.payload_type,
      rtc::RtpPacketizer::VideoClockRate
    );
    out.config->playoutDelayId = cfg.playout_delay_ext_id;
    out.config->playoutDelayMin = 0;
    out.config->playoutDelayMax = 0;  // min=0/max=0 enables Chromium zero-latency render path
    if (cfg.mid_ext_id > 0 && !cfg.mid.empty() && cfg.mid.size() <= 16) {
      out.config->midId = cfg.mid_ext_id;
      out.config->mid = cfg.mid;
    }

    const auto max_frag = static_cast<std::size_t>(std::clamp(cfg.packetsize, 512, 1200));
    const video_codec_e resolved_codec =
      (cfg.codec == video_codec_e::h264 && cfg.use_hevc) ? video_codec_e::hevc : cfg.codec;
    if (resolved_codec == video_codec_e::av1) {
      out.packetizer = std::make_shared<rtc::AV1RtpPacketizer>(
        rtc::AV1RtpPacketizer::Packetization::TemporalUnit,
        out.config,
        max_frag
      );
    } else if (resolved_codec == video_codec_e::hevc) {
      out.packetizer = std::make_shared<rtc::H265RtpPacketizer>(
        rtc::NalUnit::Separator::StartSequence,
        out.config,
        max_frag
      );
    } else {
      out.packetizer = std::make_shared<rtc::H264RtpPacketizer>(
        rtc::NalUnit::Separator::StartSequence,
        out.config,
        max_frag
      );
    }
    return out;
  }

  rtc::message_vector packetize_video_frame(
    rtc::RtpPacketizer &packetizer,
    std::uint8_t payload_type,
    std::uint32_t rtp_timestamp,
    const std::uint8_t *data,
    std::size_t size
  ) {
    rtc::message_vector packets;
    if (!data || size == 0) {
      return packets;
    }
    auto frame_msg = rtc::make_message(size);
    std::memcpy(frame_msg->data(), data, size);
    frame_msg->frameInfo = std::make_shared<rtc::FrameInfo>(rtp_timestamp);
    frame_msg->frameInfo->payloadType = payload_type;
    packets.push_back(std::move(frame_msg));
    packetizer.outgoing(packets, [](rtc::message_ptr) {});
    return packets;
  }

  video_rtcp_handler_t::video_rtcp_handler_t(
    std::uint32_t media_ssrc,
    nack_callback_t on_nack,
    pli_callback_t on_pli,
    remb_callback_t on_remb,
    rr_callback_t on_rr
  ):
      media_ssrc_ {media_ssrc},
      on_nack_ {std::move(on_nack)},
      on_pli_ {std::move(on_pli)},
      on_remb_ {std::move(on_remb)},
      on_rr_ {std::move(on_rr)} {}

  void video_rtcp_handler_t::outgoing(rtc::message_vector &messages, [[maybe_unused]] const rtc::message_callback &send) {
    for (auto &msg : messages) {
      if (msg && rtc::IsRtcp(*msg)) {
        msg->type = rtc::Message::Control;
      }
    }
  }

  void video_rtcp_handler_t::incoming(rtc::message_vector &messages, const rtc::message_callback &send) {
    for (const auto &msg : messages) {
      if (!msg || !rtc::IsRtcp(*msg)) {
        continue;
      }

      std::size_t offset = 0;
      while (offset + sizeof(rtc::RtcpHeader) <= msg->size()) {
        const auto *hdr = reinterpret_cast<const rtc::RtcpHeader *>(msg->data() + offset);
        const std::size_t pkt_len = hdr->lengthInBytes();
        if (pkt_len < sizeof(rtc::RtcpHeader) || offset + pkt_len > msg->size()) {
          break;
        }

        const std::uint8_t pt = hdr->payloadType();
        const std::uint8_t fmt = hdr->reportCount();

        if (pt == 205 && fmt == 1 && pkt_len >= sizeof(rtc::RtcpFbHeader) + sizeof(rtc::RtcpNackPart)) {
          // Generic NACK (RFC 4585)
          const auto seqs = parse_rtcp_nack_seqs(msg->data() + offset, pkt_len, media_ssrc_);
          if (!seqs.empty() && on_nack_) {
            on_nack_(seqs, send);
          }
        } else if (pt == 206 && (fmt == 1 || fmt == 4) && pkt_len >= sizeof(rtc::RtcpFbHeader)) {
          // PLI (fmt=1) or FIR (fmt=4)
          const auto *fb = reinterpret_cast<const rtc::RtcpFbHeader *>(msg->data() + offset);
          if (fb->mediaSourceSSRC() == media_ssrc_ && on_pli_) {
            on_pli_();
          }
        } else if (pt == 206 && fmt == 15 && on_remb_) {
          // Receiver Estimated Maximum Bitrate (REMB)
          if (const auto remb_bps = parse_rtcp_remb_bps(msg->data() + offset, pkt_len, media_ssrc_)) {
            on_remb_(*remb_bps);
          }
        } else if (pt == 201 && on_rr_) {
          // Receiver Report (RFC 3550)
          if (const auto rr = parse_rtcp_receiver_report(msg->data() + offset, pkt_len, media_ssrc_)) {
            on_rr_(*rr);
          }
        }

        offset += pkt_len;
      }
    }
  }
#endif
}  // namespace webrtc
