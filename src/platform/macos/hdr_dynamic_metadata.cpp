/**
 * @file src/platform/macos/hdr_dynamic_metadata.cpp
 * @brief Pure C++ implementation of HDR10+ ST 2094-40, Dolby Vision Profile 8.1/8.4 RPU,
 *        static HDR10 MDCV/CLLI SEI, temporal smoothing, and HEVC Annex-B NALU splicing.
 */
#include "src/platform/macos/hdr_dynamic_metadata.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace video::macos_hdr {
  namespace {
    constexpr double kSt2084M1 = 2610.0 / 4096.0 / 4.0;
    constexpr double kSt2084M2 = 2523.0 / 4096.0 * 128.0;
    constexpr double kSt2084C1 = 3424.0 / 4096.0;
    constexpr double kSt2084C2 = 2413.0 / 4096.0 * 32.0;
    constexpr double kSt2084C3 = 2392.0 / 4096.0 * 32.0;

    constexpr std::uint8_t kHevcLastVclNut = 31;
    constexpr std::uint8_t kHevcPrefixSeiNut = 39;
    constexpr std::uint8_t kHevcUnspec62Nut = 62;
    constexpr std::uint32_t kSeiPayloadTypeT35 = 4;
    constexpr std::uint32_t kSeiPayloadTypeMdcv = 137;
    constexpr std::uint32_t kSeiPayloadTypeClli = 144;
    constexpr std::uint8_t kTrailingBitsByte = 0x80;

    /// MSB-first bounded bit writer for ST 2094-40 and Dolby Vision RPU serialization.
    class bounded_bit_writer_t {
    public:
      bounded_bit_writer_t(std::uint8_t *buffer, std::size_t capacity):
          buffer_(buffer),
          capacity_(capacity) {
        if (buffer_ && capacity_ > 0) {
          std::memset(buffer_, 0, capacity_);
        }
      }

      void write(std::uint32_t value, int bit_count) {
        for (int bit = bit_count - 1; bit >= 0 && !overflow_; --bit) {
          if (bytes_ >= capacity_) {
            overflow_ = true;
            break;
          }
          const std::uint32_t masked = (value >> bit) & 1u;
          buffer_[bytes_] |= static_cast<std::uint8_t>(masked << (7 - bits_));
          if (++bits_ == 8) {
            bits_ = 0;
            ++bytes_;
          }
        }
      }

      void write_ue(std::uint64_t value) {
        const std::uint64_t code = value + 1;
        int leading = 0;
        while ((code >> leading) != 0 && leading < 64) {
          ++leading;
        }
        write(0, leading - 1);
        write(static_cast<std::uint32_t>(code), leading > 32 ? 32 : leading);
      }

      void write_se(std::int64_t value) {
        const std::uint64_t mapped = value > 0 ?
                                       (2 * static_cast<std::uint64_t>(value) - 1) :
                                       static_cast<std::uint64_t>(-2 * value);
        write_ue(mapped);
      }

      void align_zero() {
        while (bits_ != 0 && !overflow_) {
          write(0, 1);
        }
      }

      std::uint32_t bit_position() const {
        return static_cast<std::uint32_t>(bytes_ * 8 + static_cast<std::size_t>(bits_));
      }

      std::size_t byte_position() const {
        return bytes_ + (bits_ != 0 ? 1 : 0);
      }

      bool overflow() const {
        return overflow_;
      }

    private:
      std::uint8_t *buffer_ = nullptr;
      std::size_t capacity_ = 0;
      std::size_t bytes_ = 0;
      int bits_ = 0;
      bool overflow_ = false;
    };

    void patch_bits(std::uint8_t *buffer, std::size_t bit_offset, std::uint16_t value, int bit_count) {
      for (int bit = bit_count - 1; bit >= 0; --bit) {
        const std::size_t bit_index = bit_offset + static_cast<std::size_t>(bit_count - 1 - bit);
        const std::uint8_t mask = static_cast<std::uint8_t>(1u << (7u - (bit_index % 8u)));
        if ((value >> bit) & 1u) {
          buffer[bit_index / 8u] |= mask;
        } else {
          buffer[bit_index / 8u] &= static_cast<std::uint8_t>(~mask);
        }
      }
    }

    void append_ff_coded(std::size_t value, std::vector<std::uint8_t> &out) {
      while (value >= 0xFFu) {
        out.push_back(0xFFu);
        value -= 0xFFu;
      }
      out.push_back(static_cast<std::uint8_t>(value));
    }

    void append_escaped_rbsp(std::span<const std::uint8_t> rbsp, std::vector<std::uint8_t> &out) {
      int zero_run = 0;
      for (std::uint8_t byte : rbsp) {
        if (zero_run == 2 && byte <= 0x03u) {
          out.push_back(0x03u);
          zero_run = 0;
        }
        out.push_back(byte);
        zero_run = (byte == 0x00u) ? (zero_run + 1) : 0;
      }
    }

    std::optional<std::size_t> find_hevc_start_code(std::span<const std::uint8_t> au, std::size_t from) {
      for (std::size_t offset = from; offset + 3 <= au.size(); ++offset) {
        if (au[offset] == 0x00u && au[offset + 1] == 0x00u && au[offset + 2] == 0x01u) {
          return offset;
        }
      }
      return std::nullopt;
    }

    std::size_t erase_hevc_nal(std::vector<std::uint8_t> &au, std::size_t start_code) {
      // Back up at most 1 byte to consume a 4-byte start code's leading zero without
      // eating trailing cabac_zero_word bytes belonging to the preceding VCL slice.
      std::size_t begin = start_code;
      if (begin > 0 && au[begin - 1] == 0x00u) {
        --begin;
      }

      const std::size_t payload = start_code + 3;
      std::size_t next = payload + 1;
      while (next + 3 <= au.size() &&
             !(au[next] == 0x00u && au[next + 1] == 0x00u && au[next + 2] == 0x01u)) {
        ++next;
      }
      std::size_t end = (next + 3 <= au.size()) ? next : au.size();
      // Preserve a following NAL's 4-byte start code (do not consume its leading 0x00).
      if (next + 3 <= au.size() && end > payload && au[end - 1] == 0x00u) {
        --end;
      }
      au.erase(
        au.begin() + static_cast<std::ptrdiff_t>(begin),
        au.begin() + static_cast<std::ptrdiff_t>(end)
      );
      return begin;
    }

    bool has_valid_scene_metrics(const frame_luminance_stats_t &stats) {
      return stats.valid &&
             std::isfinite(stats.avg_maxrgb_pq) &&
             std::isfinite(stats.percentile_10_pq) &&
             std::isfinite(stats.percentile_90_pq);
    }

    float percentile_pq_from_histogram(
      const std::array<std::uint32_t, 256> &histogram,
      std::uint32_t sample_count,
      float percentile_0_to_100
    ) {
      if (sample_count == 0) {
        return 0.0f;
      }
      const double clamped_p = std::clamp(static_cast<double>(percentile_0_to_100), 0.0, 100.0);
      const std::uint64_t target = std::max<std::uint64_t>(
        1,
        static_cast<std::uint64_t>(std::ceil((clamped_p / 100.0) * static_cast<double>(sample_count)))
      );
      std::uint64_t cumulative = 0;
      for (std::size_t bin = 0; bin < histogram.size(); ++bin) {
        cumulative += histogram[bin];
        if (cumulative >= target) {
          if (bin == 0) {
            return 0.0f;
          }
          return (static_cast<float>(bin) + 0.5f) / 256.0f;
        }
      }
      return 1.0f;
    }
  }  // namespace

  // ============================================================================
  // PQ Math & Histogram Summary
  // ============================================================================

  float nits_to_pq(float nits) {
    if (!std::isfinite(nits) || nits <= 0.0f) {
      return 0.0f;
    }
    const double normalized = std::clamp(static_cast<double>(nits) / 10000.0, 0.0, 1.0);
    const double powered = std::pow(normalized, kSt2084M1);
    return static_cast<float>(std::pow(
      (kSt2084C1 + kSt2084C2 * powered) / (1.0 + kSt2084C3 * powered),
      kSt2084M2
    ));
  }

  float pq_to_nits(float pq) {
    if (!std::isfinite(pq) || pq <= 0.0f) {
      return 0.0f;
    }
    const double powered = std::pow(std::clamp(static_cast<double>(pq), 0.0, 1.0), 1.0 / kSt2084M2);
    const double numerator = std::max(powered - kSt2084C1, 0.0);
    const double denominator = std::max(kSt2084C2 - kSt2084C3 * powered, 1.0e-12);
    return static_cast<float>(10000.0 * std::pow(numerator / denominator, 1.0 / kSt2084M1));
  }

  std::uint16_t pq_to_u12_rounded(float pq) {
    if (!std::isfinite(pq)) {
      return 0;
    }
    return static_cast<std::uint16_t>(std::lround(std::clamp(pq, 0.0f, 1.0f) * 4095.0f));
  }

  std::uint16_t nits_to_pq_u12_rounded(float nits) {
    return pq_to_u12_rounded(nits_to_pq(nits));
  }

  std::uint16_t resolve_target_display_luminance(
    std::optional<std::uint16_t> client_max_nits,
    std::uint16_t mastering_peak_nits
  ) {
    if (client_max_nits && *client_max_nits > 0) {
      return std::clamp<std::uint16_t>(*client_max_nits, 1, 10000);
    }
    const std::uint16_t fallback = mastering_peak_nits > 0 ? mastering_peak_nits : 1000;
    return std::clamp<std::uint16_t>(fallback, 1, 10000);
  }

  frame_luminance_stats_t stats_from_pq_histogram(
    const std::array<std::uint32_t, 256> &histogram,
    std::uint32_t sample_count,
    float min_nits,
    float max_nits,
    float avg_nits,
    float avg_pq,
    std::uint64_t sample_sequence
  ) {
    frame_luminance_stats_t stats {};
    if (sample_count == 0 || !std::isfinite(min_nits) || !std::isfinite(max_nits) ||
        !std::isfinite(avg_nits) || !std::isfinite(avg_pq)) {
      return stats;
    }

    stats.min_maxrgb = std::clamp(min_nits, 0.0f, kHdr10PlusPqReferenceNits);
    stats.max_maxrgb = std::clamp(max_nits, 0.0f, kHdr10PlusPqReferenceNits);
    stats.avg_maxrgb = std::clamp(avg_nits, 0.0f, kHdr10PlusPqReferenceNits);
    stats.avg_maxrgb_pq = std::clamp(avg_pq, 0.0f, 1.0f);
    stats.near_black_fraction = std::clamp(
      static_cast<float>(histogram[0]) / static_cast<float>(sample_count),
      0.0f,
      1.0f
    );
    stats.near_black_stats_valid = true;
    stats.percentile_1_pq = percentile_pq_from_histogram(histogram, sample_count, 1.0f);
    stats.percentile_10_pq = percentile_pq_from_histogram(histogram, sample_count, 10.0f);
    stats.percentile_90_pq = percentile_pq_from_histogram(histogram, sample_count, 90.0f);

    for (std::size_t i = 0; i < kHdr10PlusPercentiles; ++i) {
      const float p_pq = percentile_pq_from_histogram(
        histogram,
        sample_count,
        static_cast<float>(kHdr10PlusPercentages[i])
      );
      stats.distribution_maxrgb[i] = std::min(pq_to_nits(p_pq), stats.max_maxrgb);
    }
    stats.percentile_99 = stats.distribution_maxrgb[kHdr10PlusPercentiles - 1];
    stats.sample_sequence = sample_sequence;
    stats.valid = true;
    return stats;
  }

  // ============================================================================
  // Static HDR10 In-Band HEVC Prefix SEI
  // ============================================================================

  void append_hevc_prefix_sei(
    std::uint32_t payload_type,
    std::span<const std::uint8_t> payload,
    std::vector<std::uint8_t> &out
  ) {
    std::vector<std::uint8_t> rbsp;
    rbsp.reserve(payload.size() + 8);
    append_ff_coded(payload_type, rbsp);
    append_ff_coded(payload.size(), rbsp);
    rbsp.insert(rbsp.end(), payload.begin(), payload.end());
    rbsp.push_back(kTrailingBitsByte);

    out.insert(out.end(), {0x00u, 0x00u, 0x00u, 0x01u});
    out.push_back(static_cast<std::uint8_t>(kHevcPrefixSeiNut << 1));  // 0x4E
    out.push_back(0x01u);  // nuh_layer_id = 0, nuh_temporal_id_plus1 = 1
    append_escaped_rbsp(rbsp, out);
  }

  std::vector<std::uint8_t> build_hevc_mdcv_sei(const std::array<std::uint8_t, 24> &mdcv_payload) {
    std::vector<std::uint8_t> out;
    out.reserve(40);
    append_hevc_prefix_sei(kSeiPayloadTypeMdcv, mdcv_payload, out);
    return out;
  }

  std::vector<std::uint8_t> build_hevc_clli_sei(const std::array<std::uint8_t, 4> &clli_payload) {
    std::vector<std::uint8_t> out;
    out.reserve(20);
    append_hevc_prefix_sei(kSeiPayloadTypeClli, clli_payload, out);
    return out;
  }

  // ============================================================================
  // HDR10+ (SMPTE ST 2094-40 Application Version 1)
  // ============================================================================

  hdr10plus_frame_metadata_t hdr10plus_from_luminance(
    float peak_maxrgb,
    float average_maxrgb,
    std::uint16_t target_display_luminance,
    const float *distribution
  ) {
    if (!std::isfinite(peak_maxrgb) || !std::isfinite(average_maxrgb) ||
        peak_maxrgb < 0.0f || average_maxrgb < 0.0f) {
      return {};
    }

    const std::uint16_t target_nits = std::clamp<std::uint16_t>(
      target_display_luminance > 0 ? target_display_luminance : 1000,
      1,
      10000
    );

    const auto normalize = [](float nits) -> int {
      const float normalized = std::clamp(nits / kHdr10PlusPqReferenceNits, 0.0f, 1.0f);
      return static_cast<int>(std::lround(normalized * kHdr10PlusNormalizedScale));
    };

    hdr10plus_frame_metadata_t result {};
    result.maxscl = normalize(peak_maxrgb);
    result.average_maxrgb = normalize(average_maxrgb);
    result.targeted_system_display_maximum_luminance = target_nits;
    result.valid = true;

    const std::uint16_t source_peak_pq = nits_to_pq_u12_rounded(std::max(peak_maxrgb, average_maxrgb));
    const std::uint16_t target_pq = nits_to_pq_u12_rounded(static_cast<float>(target_nits));
    if (source_peak_pq > static_cast<std::uint16_t>(target_pq + 8)) {
      const float peak_pq = nits_to_pq(std::max(peak_maxrgb, average_maxrgb));
      const float average_pq = nits_to_pq(std::max(average_maxrgb, 0.0f));
      const float knee_upper = std::clamp(peak_pq, 0.001f, 0.75f);
      const float knee_lower = std::min(0.35f, knee_upper);
      const auto knee_x = static_cast<std::uint16_t>(std::clamp<int>(
        static_cast<int>(std::lround(std::clamp(average_pq, knee_lower, knee_upper) * 4095.0f)),
        1,
        4094
      ));
      const auto knee_y = static_cast<std::uint16_t>(std::clamp<int>(
        std::min<int>(knee_x, std::max<int>(1, static_cast<int>(target_pq) * 8 / 10)),
        1,
        4094
      ));

      result.tone_mapping = true;
      result.knee_point_x = knee_x;
      result.knee_point_y = knee_y;
      result.bezier_curve_anchor_count = 3;
      const int base = static_cast<int>(knee_y) * 1023 / 4095;
      const int room = 1023 - base;
      result.bezier_curve_anchors[0] = static_cast<std::uint16_t>(std::clamp(base + room / 3, 0, 1023));
      result.bezier_curve_anchors[1] = static_cast<std::uint16_t>(std::clamp(base + (room * 2) / 3, 0, 1023));
      result.bezier_curve_anchors[2] = 1023;
      result.saturation_mapping = true;
      result.saturation_weight = 8;  // neutral 1.0 (8/8)
    }

    if (distribution) {
      for (std::size_t i = 0; i < kHdr10PlusPercentiles; ++i) {
        if (!std::isfinite(distribution[i]) || distribution[i] < 0.0f) {
          result.distribution_maxrgb = {};
          result.maxscl = normalize(peak_maxrgb);
          break;
        }
        result.distribution_maxrgb[i] = normalize(distribution[i]);
        if (i != kHdr10PlusReservedV1Index && i != kHdr10PlusReservedV2Index) {
          result.maxscl = std::max(result.maxscl, result.distribution_maxrgb[i]);
        }
      }
    }

    // ST 2094-40 8.5.4 unconditionally reserves slots 1 (5%) and 2 (10%) in Application Version 1.
    result.distribution_maxrgb[kHdr10PlusReservedV1Index] = kHdr10PlusReservedV1;
    result.distribution_maxrgb[kHdr10PlusReservedV2Index] = kHdr10PlusReservedV2;
    return result;
  }

  bool serialize_hdr10plus_t35(
    const frame_luminance_stats_t &stats,
    std::uint16_t target_display_luminance,
    std::vector<std::uint8_t> &out_t35
  ) {
    if (!stats.valid) {
      return false;
    }

    const auto meta = hdr10plus_from_luminance(
      stats.percentile_99,
      stats.avg_maxrgb,
      target_display_luminance,
      stats.distribution_maxrgb.data()
    );
    if (!meta.valid) {
      return false;
    }

    // SMPTE ST 2094-40 Annex A bit layout for num_windows = 1, application_version = 1.
    // Matches FFmpeg libavutil/hdr_dynamic_metadata.c (av_dynamic_hdr_plus_to_t35).
    std::array<std::uint8_t, 128> body {};
    bounded_bit_writer_t writer(body.data(), body.size());

    writer.write(kHdr10PlusAppVersion, 8);  // application_version = 1
    writer.write(1, 2);  // num_windows = 1
    // Window geometry fields are only written for w = 1 .. num_windows - 1.
    writer.write(meta.targeted_system_display_maximum_luminance, 27);
    writer.write(0, 1);  // targeted_system_display_actual_peak_luminance_flag = 0

    // Window 0 luminance stats
    const auto maxscl_u17 = static_cast<std::uint32_t>(std::clamp(meta.maxscl, 0, kHdr10PlusNormalizedScale));
    const auto avg_u17 = static_cast<std::uint32_t>(std::clamp(meta.average_maxrgb, 0, kHdr10PlusNormalizedScale));
    writer.write(maxscl_u17, 17);
    writer.write(maxscl_u17, 17);
    writer.write(maxscl_u17, 17);
    writer.write(avg_u17, 17);

    writer.write(static_cast<std::uint32_t>(kHdr10PlusPercentiles), 4);
    for (std::size_t i = 0; i < kHdr10PlusPercentiles; ++i) {
      writer.write(kHdr10PlusPercentages[i], 7);
      const auto dist_u17 = static_cast<std::uint32_t>(
        std::clamp(meta.distribution_maxrgb[i], 0, kHdr10PlusNormalizedScale)
      );
      writer.write(dist_u17, 17);
    }
    writer.write(0, 10);  // fraction_bright_pixels = 0

    writer.write(0, 1);  // mastering_display_actual_peak_luminance_flag = 0

    // Window 0 tone mapping curve
    writer.write(meta.tone_mapping ? 1u : 0u, 1);
    if (meta.tone_mapping) {
      writer.write(meta.knee_point_x, 12);
      writer.write(meta.knee_point_y, 12);
      writer.write(meta.bezier_curve_anchor_count, 4);
      for (std::size_t i = 0; i < meta.bezier_curve_anchor_count; ++i) {
        writer.write(meta.bezier_curve_anchors[i], 10);
      }
    }

    writer.write(meta.saturation_mapping ? 1u : 0u, 1);
    if (meta.saturation_mapping) {
      writer.write(meta.saturation_weight, 6);
    }

    writer.align_zero();
    if (writer.overflow()) {
      return false;
    }

    const std::size_t body_bytes = writer.byte_position();
    out_t35.clear();
    out_t35.reserve(kHdr10PlusT35Prefix.size() + body_bytes);
    out_t35.insert(out_t35.end(), kHdr10PlusT35Prefix.begin(), kHdr10PlusT35Prefix.end());
    out_t35.insert(out_t35.end(), body.begin(), body.begin() + static_cast<std::ptrdiff_t>(body_bytes));
    return true;
  }

  bool build_hdr10plus_hevc_sei(
    const frame_luminance_stats_t &stats,
    std::uint16_t target_display_luminance,
    std::vector<std::uint8_t> &out_sei_annexb
  ) {
    std::vector<std::uint8_t> t35;
    if (!serialize_hdr10plus_t35(stats, target_display_luminance, t35)) {
      return false;
    }
    out_sei_annexb.clear();
    out_sei_annexb.reserve(t35.size() + 16);
    append_hevc_prefix_sei(kSeiPayloadTypeT35, t35, out_sei_annexb);
    return true;
  }

  // ============================================================================
  // Dolby Vision Profile 8.1 & 8.4 RPU
  // ============================================================================

  std::uint32_t crc32_mpeg2(const std::uint8_t *data, std::size_t size) {
    std::uint32_t crc = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < size; ++i) {
      crc ^= static_cast<std::uint32_t>(data[i]) << 24;
      for (int bit = 0; bit < 8; ++bit) {
        crc = (crc & 0x80000000u) ? ((crc << 1) ^ 0x04C11DB7u) : (crc << 1);
      }
    }
    return crc;
  }

  dv_frame_metadata_t clamp_dv_level1(std::uint16_t min_pq, std::uint16_t max_pq, std::uint16_t avg_pq) {
    dv_frame_metadata_t result {};
    result.min_pq = std::clamp<std::uint16_t>(min_pq, 0, kDvL1MinPqMax);
    result.max_pq = std::clamp<std::uint16_t>(max_pq, kDvL1MaxPqMin, kDvL1MaxPqMax);
    result.avg_pq = std::clamp<std::uint16_t>(
      avg_pq,
      kDvL1AvgPqMin,
      static_cast<std::uint16_t>(result.max_pq - 1)
    );
    return result;
  }

  std::optional<dv_frame_metadata_t> dv_frame_metadata_from_stats(const frame_luminance_stats_t &stats) {
    if (!stats.valid) {
      return std::nullopt;
    }

    const bool finite = std::isfinite(stats.avg_maxrgb_pq) &&
                        std::isfinite(stats.avg_maxrgb) &&
                        std::isfinite(stats.percentile_99) &&
                        std::isfinite(stats.percentile_10_pq) &&
                        (!stats.near_black_stats_valid ||
                         (std::isfinite(stats.percentile_1_pq) &&
                          std::isfinite(stats.near_black_fraction)));
    if (!finite ||
        stats.avg_maxrgb_pq < 0.0f || stats.avg_maxrgb_pq > 1.0f ||
        stats.percentile_99 < 0.0f ||
        stats.percentile_10_pq < 0.0f || stats.percentile_10_pq > 1.0f ||
        (stats.near_black_stats_valid &&
         (stats.percentile_1_pq < 0.0f || stats.percentile_1_pq > 1.0f ||
          stats.near_black_fraction < 0.0f || stats.near_black_fraction > 1.0f))) {
      return std::nullopt;
    }

    // Zero PQ-domain mean next to positive linear mean means analyzer did not populate avg_maxrgb_pq.
    if (stats.avg_maxrgb_pq == 0.0f && !(stats.avg_maxrgb <= 0.0f)) {
      return std::nullopt;
    }

    constexpr float kMeaningfulNearBlackCoverage = 0.01f;
    const float robust_min_pq = stats.near_black_stats_valid ?
                                  (stats.near_black_fraction >= kMeaningfulNearBlackCoverage ?
                                     0.0f :
                                     stats.percentile_1_pq) :
                                  stats.percentile_10_pq;
    const std::uint16_t min_pq = pq_to_u12_rounded(robust_min_pq);
    const std::uint16_t max_pq = nits_to_pq_u12_rounded(stats.percentile_99);
    const std::uint16_t avg_pq = pq_to_u12_rounded(stats.avg_maxrgb_pq);
    return clamp_dv_level1(min_pq, max_pq, avg_pq);
  }

  bool dv_rpu_generator_t::build_template(
    const dv_session_config_t &config,
    bool scene_refresh,
    template_t &out
  ) {
    out = {};
    bounded_bit_writer_t writer(out.bytes.data(), out.bytes.size());

    // Dolby Vision RPU prefix byte
    writer.write(0x19u, 8);

    // rpu_data_header(): Profile 8 default (dovi_tool RpuDataHeader::p8_default())
    writer.write(2, 6);    // rpu_type
    writer.write(18, 11);  // rpu_format
    writer.write(1, 4);    // vdr_rpu_profile (1 = profiles 4/7/8)
    writer.write(0, 4);    // vdr_rpu_level
    writer.write(1, 1);    // vdr_seq_info_present_flag
    writer.write(0, 1);    // chroma_resampling_explicit_filter_flag
    writer.write(0, 2);    // coefficient_data_type
    writer.write_ue(23);   // coefficient_log2_denom
    writer.write(1, 2);    // vdr_rpu_normalized_idc
    writer.write(0, 1);    // bl_video_full_range_flag (Limited Range; enforced in vt_encoder.mm)
    writer.write_ue(2);    // bl_bit_depth_minus8 (10-bit BL)
    writer.write_ue(2);    // el_bit_depth_minus8
    writer.write_ue(4);    // vdr_bit_depth_minus8
    writer.write(0, 1);    // spatial_resampling_filter_flag
    writer.write(0, 3);    // reserved_zero_3bits
    writer.write(0, 1);    // el_spatial_resampling_filter_flag
    writer.write(1, 1);    // disable_residual_flag (Profile 8: no EL)
    writer.write(1, 1);    // vdr_dm_metadata_present_flag
    writer.write(0, 1);    // use_prev_vdr_rpu_flag

    // rpu_data_mapping(): identity polynomial per component
    writer.write_ue(0);  // vdr_rpu_id
    writer.write_ue(0);  // mapping_color_space
    writer.write_ue(0);  // mapping_chroma_format_idc
    for (int component = 0; component < 3; ++component) {
      writer.write_ue(0);       // num_pivots_minus2 (2 pivots)
      writer.write(0, 10);      // pivot[0]
      writer.write(1023, 10);   // pivot[1]
    }
    writer.write_ue(0);  // num_x_partitions_minus1
    writer.write_ue(0);  // num_y_partitions_minus1
    for (int component = 0; component < 3; ++component) {
      writer.write_ue(0);      // mapping_idc: polynomial
      writer.write_ue(0);      // poly_order_minus1: order 1
      writer.write(0, 1);      // linear_interp_flag
      writer.write_se(0);      // poly_coef_int[0]
      writer.write(0, 23);     // poly_coef[0]
      writer.write_se(1);      // poly_coef_int[1]: y = 0 + 1*x
      writer.write(0, 23);     // poly_coef[1]
    }

    // vdr_dm_data()
    writer.write_ue(0);                        // affected_dm_metadata_id
    writer.write_ue(0);                        // current_dm_metadata_id
    writer.write_ue(scene_refresh ? 1u : 0u);  // scene_refresh_flag (1b vs 3b!)

    constexpr std::array<std::int16_t, 9> kYccToRgbCoef {
      9574, 0, 13802,
      9574, -1540, -5348,
      9574, 17610, 0,
    };
    for (std::int16_t coef : kYccToRgbCoef) {
      writer.write(static_cast<std::uint16_t>(coef), 16);
    }

    constexpr std::array<std::uint32_t, 3> kYccToRgbOffset {
      16777216u, 134217728u, 134217728u
    };
    for (std::uint32_t offset : kYccToRgbOffset) {
      writer.write(offset, 32);
    }

    constexpr std::array<std::int16_t, 9> kRgbToLmsCoef {
      7222, 8771, 390,
      2654, 12430, 1300,
      0, 422, 15962,
    };
    for (std::int16_t coef : kRgbToLmsCoef) {
      writer.write(static_cast<std::uint16_t>(coef), 16);
    }

    writer.write(65535u, 16);  // signal_eotf
    writer.write(0u, 16);      // signal_eotf_param0
    writer.write(0u, 16);      // signal_eotf_param1
    writer.write(0u, 32);      // signal_eotf_param2
    writer.write(12u, 5);      // signal_bit_depth
    writer.write(0u, 2);       // signal_color_space
    writer.write(0u, 2);       // signal_chroma_format: 4:2:0
    writer.write(1u, 2);       // signal_full_range_flag
    writer.write(
      nits_to_pq_u12_rounded(static_cast<float>(config.mastering_min_nits_x10000) / 10000.0f),
      12
    );
    writer.write(
      nits_to_pq_u12_rounded(static_cast<float>(config.source_mastering_peak_nits)),
      12
    );
    writer.write(42u, 10);     // source_diagonal

    // CM v2.9 extension blocks: L1, L5, L6
    writer.write_ue(3);
    writer.align_zero();

    // L1 (dynamic min/max/avg PQ)
    writer.write_ue(5);  // ext_block_length
    writer.write(1u, 8);  // ext_block_level = 1
    out.l1_bit_offset = writer.bit_position();
    writer.write(0u, 12);  // min_pq placeholder
    writer.write(0u, 12);  // max_pq placeholder
    writer.write(0u, 12);  // avg_pq placeholder
    writer.write(0u, 4);   // alignment zero bits

    // L5 (active area)
    writer.write_ue(7);  // ext_block_length
    writer.write(5u, 8);  // ext_block_level = 5
    writer.write(config.active_area_left, 13);
    writer.write(config.active_area_right, 13);
    writer.write(config.active_area_top, 13);
    writer.write(config.active_area_bottom, 13);
    writer.write(0u, 4);  // alignment zero bits

    // L6 (raw host mastering metadata)
    writer.write_ue(8);  // ext_block_length
    writer.write(6u, 8);  // ext_block_level = 6
    writer.write(config.source_mastering_peak_nits, 16);
    writer.write(config.mastering_min_nits_x10000, 16);
    writer.write(config.max_cll_nits, 16);
    writer.write(config.max_fall_nits, 16);

    writer.align_zero();
    const std::size_t metadata_bytes = writer.byte_position();
    if (writer.overflow() || metadata_bytes < 2 || metadata_bytes + 5 > out.bytes.size()) {
      out.size = 0;
      return false;
    }

    const std::uint32_t crc = crc32_mpeg2(out.bytes.data() + 1, metadata_bytes - 1);
    out.bytes[metadata_bytes + 0] = static_cast<std::uint8_t>((crc >> 24) & 0xFFu);
    out.bytes[metadata_bytes + 1] = static_cast<std::uint8_t>((crc >> 16) & 0xFFu);
    out.bytes[metadata_bytes + 2] = static_cast<std::uint8_t>((crc >> 8) & 0xFFu);
    out.bytes[metadata_bytes + 3] = static_cast<std::uint8_t>(crc & 0xFFu);
    out.bytes[metadata_bytes + 4] = kTrailingBitsByte;
    out.size = static_cast<std::uint16_t>(metadata_bytes + 5);
    return true;
  }

  bool dv_rpu_generator_t::configure(const dv_session_config_t &config) {
    reset();

    const bool valid = config.source_mastering_peak_nits >= 1 &&
                       config.source_mastering_peak_nits <= 10000 &&
                       config.mastering_min_nits_x10000 >= 1 &&
                       config.mastering_min_nits_x10000 <= 10000 &&
                       config.max_cll_nits <= 10000 &&
                       config.max_fall_nits <= 10000 &&
                       config.active_area_left <= 8191 &&
                       config.active_area_right <= 8191 &&
                       config.active_area_top <= 8191 &&
                       config.active_area_bottom <= 8191;
    if (!valid) {
      return false;
    }

    if (!build_template(config, false, plain_) || !build_template(config, true, refresh_)) {
      reset();
      return false;
    }
    configured_ = true;
    return true;
  }

  std::span<const std::uint8_t> dv_rpu_generator_t::generate(const dv_frame_metadata_t &metadata) {
    if (!configured_) {
      return {};
    }

    const template_t &tpl = (metadata.scene_refresh && !refresh_.empty()) ? refresh_ : plain_;
    if (tpl.empty()) {
      return {};
    }

    std::copy_n(tpl.bytes.begin(), tpl.size, scratch_.begin());
    const auto clamped = clamp_dv_level1(metadata.min_pq, metadata.max_pq, metadata.avg_pq);
    patch_bits(scratch_.data(), tpl.l1_bit_offset, clamped.min_pq, 12);
    patch_bits(scratch_.data(), tpl.l1_bit_offset + 12, clamped.max_pq, 12);
    patch_bits(scratch_.data(), tpl.l1_bit_offset + 24, clamped.avg_pq, 12);

    const std::size_t metadata_bytes = static_cast<std::size_t>(tpl.size) - 5;
    const std::uint32_t crc = crc32_mpeg2(scratch_.data() + 1, metadata_bytes - 1);
    scratch_[metadata_bytes + 0] = static_cast<std::uint8_t>((crc >> 24) & 0xFFu);
    scratch_[metadata_bytes + 1] = static_cast<std::uint8_t>((crc >> 16) & 0xFFu);
    scratch_[metadata_bytes + 2] = static_cast<std::uint8_t>((crc >> 8) & 0xFFu);
    scratch_[metadata_bytes + 3] = static_cast<std::uint8_t>(crc & 0xFFu);

    // HEVC UNSPEC62 NAL header: (62 << 1) = 0x7C, layer=0, tid+1=1
    nal_[0] = static_cast<std::uint8_t>(kHevcUnspec62Nut << 1);
    nal_[1] = 0x01u;
    std::size_t out = 2;
    int zero_run = 0;
    for (std::size_t i = 0; i < tpl.size; ++i) {
      const std::uint8_t byte = scratch_[i];
      if (out + 1 >= nal_.size()) {
        return {};
      }
      if (zero_run == 2 && byte <= 0x03u) {
        nal_[out++] = 0x03u;
        zero_run = 0;
      }
      nal_[out++] = byte;
      zero_run = (byte == 0x00u) ? (zero_run + 1) : 0;
    }

    return std::span<const std::uint8_t>(nal_.data(), out);
  }

  void dv_rpu_generator_t::reset() {
    plain_ = {};
    refresh_ = {};
    configured_ = false;
  }

  // ============================================================================
  // Scene-Change Detector & Temporal EMA Smoothing
  // ============================================================================

  bool scene_change_detector_t::observe(const frame_luminance_stats_t &stats) {
    if (!has_valid_scene_metrics(stats)) {
      return false;
    }
    if (initialized_ && stats.sample_sequence != 0 && stats.sample_sequence == last_sample_sequence_) {
      return false;
    }

    const bool scene_change = !initialized_ || differs_materially(previous_, stats);
    previous_ = stats;
    last_sample_sequence_ = stats.sample_sequence;
    initialized_ = true;
    return scene_change;
  }

  void scene_change_detector_t::reset() {
    *this = {};
  }

  bool scene_change_detector_t::differs_materially(
    const frame_luminance_stats_t &previous,
    const frame_luminance_stats_t &current
  ) {
    const float mean_delta = std::abs(current.avg_maxrgb_pq - previous.avg_maxrgb_pq);
    const float low_delta = std::abs(current.percentile_10_pq - previous.percentile_10_pq);
    const float high_delta = std::abs(current.percentile_90_pq - previous.percentile_90_pq);

    float dist_delta_sum = 0.0f;
    float dist_delta_max = 0.0f;
    std::size_t dist_count = 0;
    for (std::size_t i = 0; i < kHdr10PlusPercentiles; ++i) {
      const float prev_nits = previous.distribution_maxrgb[i];
      const float curr_nits = current.distribution_maxrgb[i];
      if (!std::isfinite(prev_nits) || !std::isfinite(curr_nits) || prev_nits < 0.0f || curr_nits < 0.0f) {
        continue;
      }
      const float delta = std::abs(nits_to_pq(curr_nits) - nits_to_pq(prev_nits));
      dist_delta_sum += delta;
      dist_delta_max = std::max(dist_delta_max, delta);
      ++dist_count;
    }
    const float dist_delta_mean = dist_count > 0 ? (dist_delta_sum / static_cast<float>(dist_count)) : 0.0f;

    return mean_delta >= 0.10f ||
           std::max(low_delta, high_delta) >= 0.18f ||
           (dist_delta_mean >= 0.10f && dist_delta_max >= 0.14f) ||
           (mean_delta >= 0.06f && dist_delta_mean >= 0.06f);
  }

  void hdr_luminance_ema_t::update(const frame_luminance_stats_t &raw, bool snap_reset) {
    if (!raw.valid) {
      return;
    }
    if (!initialized_ || snap_reset) {
      min_maxrgb_ = raw.min_maxrgb;
      max_maxrgb_ = raw.max_maxrgb;
      avg_maxrgb_ = raw.avg_maxrgb;
      percentile_99_ = raw.percentile_99;
      distribution_maxrgb_ = raw.distribution_maxrgb;
      initialized_ = true;
      return;
    }

    min_maxrgb_ += kAlpha * (raw.min_maxrgb - min_maxrgb_);
    max_maxrgb_ += kAlpha * (raw.max_maxrgb - max_maxrgb_);
    avg_maxrgb_ += kAlpha * (raw.avg_maxrgb - avg_maxrgb_);
    percentile_99_ += kAlpha * (raw.percentile_99 - percentile_99_);
    for (std::size_t i = 0; i < kHdr10PlusPercentiles; ++i) {
      distribution_maxrgb_[i] += kAlpha * (raw.distribution_maxrgb[i] - distribution_maxrgb_[i]);
    }
  }

  frame_luminance_stats_t hdr_luminance_ema_t::smoothed(const frame_luminance_stats_t &raw) const {
    if (!initialized_) {
      return raw;
    }
    frame_luminance_stats_t out = raw;
    out.min_maxrgb = min_maxrgb_;
    out.max_maxrgb = max_maxrgb_;
    out.avg_maxrgb = avg_maxrgb_;
    out.percentile_99 = percentile_99_;
    out.distribution_maxrgb = distribution_maxrgb_;
    return out;
  }

  void hdr_luminance_ema_t::reset() {
    *this = {};
  }

  dv_frame_metadata_t dv_level1_temporal_filter_t::update(const dv_frame_metadata_t &raw) {
    if (!initialized_) {
      min_pq_ = static_cast<float>(raw.min_pq);
      max_pq_ = static_cast<float>(raw.max_pq);
      avg_pq_ = static_cast<float>(raw.avg_pq);
      initialized_ = true;
    } else {
      min_pq_ += kAlpha * (static_cast<float>(raw.min_pq) - min_pq_);
      max_pq_ += kAlpha * (static_cast<float>(raw.max_pq) - max_pq_);
      avg_pq_ += kAlpha * (static_cast<float>(raw.avg_pq) - avg_pq_);
    }

    auto filtered = clamp_dv_level1(
      static_cast<std::uint16_t>(std::lround(min_pq_)),
      static_cast<std::uint16_t>(std::lround(max_pq_)),
      static_cast<std::uint16_t>(std::lround(avg_pq_))
    );
    filtered.scene_refresh = raw.scene_refresh;
    return filtered;
  }

  void dv_level1_temporal_filter_t::reset() {
    *this = {};
  }

  // ============================================================================
  // 64-Slot Frame-Index Staging Ring Buffer
  // ============================================================================

  bool staged_payload_ring_t::stage(std::uint64_t frame_index, std::span<const std::uint8_t> payload) {
    if (payload.empty() || payload.size() > kMaxPayloadBytes) {
      return false;
    }
    // Overwrite in place if the same frame_index is somehow re-staged; otherwise pick first free slot.
    entry_t *free_slot = nullptr;
    for (auto &entry : entries_) {
      if (entry.used && entry.frame_index == frame_index) {
        free_slot = &entry;
        break;
      }
      if (!entry.used && !free_slot) {
        free_slot = &entry;
      }
    }
    if (!free_slot) {
      return false;
    }
    free_slot->frame_index = frame_index;
    free_slot->size = static_cast<std::uint16_t>(payload.size());
    std::copy(payload.begin(), payload.end(), free_slot->data.begin());
    free_slot->used = true;
    return true;
  }

  bool staged_payload_ring_t::take(std::uint64_t frame_index, std::vector<std::uint8_t> &out) {
    for (auto &entry : entries_) {
      if (entry.used && entry.frame_index == frame_index) {
        out.assign(entry.data.begin(), entry.data.begin() + entry.size);
        entry.used = false;
        return true;
      }
    }
    return false;
  }

  bool staged_payload_ring_t::discard(std::uint64_t frame_index) {
    for (auto &entry : entries_) {
      if (entry.used && entry.frame_index == frame_index) {
        entry.used = false;
        return true;
      }
    }
    return false;
  }

  void staged_payload_ring_t::clear() {
    for (auto &entry : entries_) {
      entry.used = false;
    }
  }

  std::size_t staged_payload_ring_t::size() const {
    std::size_t count = 0;
    for (const auto &entry : entries_) {
      if (entry.used) {
        ++count;
      }
    }
    return count;
  }

  // ============================================================================
  // HEVC Annex-B NALU Splicer
  // ============================================================================

  std::optional<std::size_t> hevc_find_first_vcl_offset(std::span<const std::uint8_t> au) {
    for (std::size_t offset = 0; offset + 3 <= au.size();) {
      if (au[offset] != 0x00u || au[offset + 1] != 0x00u || au[offset + 2] != 0x01u) {
        ++offset;
        continue;
      }
      const std::size_t header = offset + 3;
      if (header >= au.size()) {
        return std::nullopt;
      }
      const std::uint8_t nal_type = static_cast<std::uint8_t>((au[header] >> 1) & 0x3Fu);
      if (nal_type <= kHevcLastVclNut) {
        return offset;
      }
      offset = header + 1;
    }
    return std::nullopt;
  }

  bool inject_hevc_prefix_sei(std::span<const std::uint8_t> sei_annexb, std::vector<std::uint8_t> &bitstream) {
    if (sei_annexb.empty()) {
      return false;
    }
    const auto vcl_offset = hevc_find_first_vcl_offset(bitstream);
    if (!vcl_offset) {
      return false;
    }
    // If the VCL NAL has a 4-byte start code (00 00 00 01), back up 1 byte so the
    // inserted 4-byte-prefixed SEI sits cleanly before the full start code.
    std::size_t insert_pos = *vcl_offset;
    if (insert_pos > 0 && bitstream[insert_pos - 1] == 0x00u) {
      --insert_pos;
    }
    bitstream.insert(
      bitstream.begin() + static_cast<std::ptrdiff_t>(insert_pos),
      sei_annexb.begin(),
      sei_annexb.end()
    );
    return true;
  }

  bool strip_hevc_unspec62_nalus(std::vector<std::uint8_t> &bitstream) {
    bool removed = false;
    std::size_t search = 0;
    while (auto start_code = find_hevc_start_code(bitstream, search)) {
      const std::size_t payload = *start_code + 3;
      if (payload >= bitstream.size()) {
        break;
      }
      const std::uint8_t nal_type = static_cast<std::uint8_t>((bitstream[payload] >> 1) & 0x3Fu);
      if (nal_type == kHevcUnspec62Nut) {
        search = erase_hevc_nal(bitstream, *start_code);
        removed = true;
      } else {
        search = payload + 1;
      }
    }
    return removed;
  }

  bool inject_hevc_dolby_vision_rpu(std::span<const std::uint8_t> rpu_nalu, std::vector<std::uint8_t> &bitstream) {
    if (rpu_nalu.size() < 3 ||
        rpu_nalu[0] != static_cast<std::uint8_t>(kHevcUnspec62Nut << 1) ||
        rpu_nalu[1] != 0x01u) {
      return false;
    }
    // Skip header-only access units (no picture VCL NAL).
    if (!hevc_find_first_vcl_offset(bitstream)) {
      return false;
    }

    strip_hevc_unspec62_nalus(bitstream);
    bitstream.insert(bitstream.end(), {0x00u, 0x00u, 0x00u, 0x01u});
    bitstream.insert(bitstream.end(), rpu_nalu.begin(), rpu_nalu.end());
    return true;
  }

  // ============================================================================
  // Unified Per-Session Dynamic HDR Controller
  // ============================================================================

  bool dynamic_hdr_session_t::configure(const dynamic_hdr_session_config_t &config) {
    std::lock_guard<std::mutex> lk(mtx_);
    disable_locked();

    format_ = config.format;
    target_display_nits_ = std::clamp<std::uint16_t>(
      config.target_display_luminance_nits > 0 ? config.target_display_luminance_nits : 1000,
      1,
      10000
    );

    switch (format_) {
      case dynamic_hdr_format_e::hdr10_plus:
        enabled_ = true;
        return true;

      case dynamic_hdr_format_e::dolby_vision_8_1:
      case dynamic_hdr_format_e::dolby_vision_8_4:
        if (!dv_generator_.configure(config.dv_config)) {
          format_ = dynamic_hdr_format_e::none;
          return false;
        }
        enabled_ = true;
        return true;

      default:
        format_ = dynamic_hdr_format_e::none;
        return false;
    }
  }

  void dynamic_hdr_session_t::disable() {
    std::lock_guard<std::mutex> lk(mtx_);
    disable_locked();
  }

  void dynamic_hdr_session_t::disable_locked() {
    enabled_ = false;
    format_ = dynamic_hdr_format_e::none;
    scene_detector_.reset();
    hdr10plus_ema_.reset();
    dv_filter_.reset();
    dv_generator_.reset();
    last_dv_metadata_.reset();
    last_hdr10plus_stats_.reset();
    pending_scene_refresh_ = false;
    ring_.clear();
  }

  bool dynamic_hdr_session_t::enabled() const {
    std::lock_guard<std::mutex> lk(mtx_);
    return enabled_;
  }

  dynamic_hdr_format_e dynamic_hdr_session_t::format() const {
    std::lock_guard<std::mutex> lk(mtx_);
    return format_;
  }

  void dynamic_hdr_session_t::stage(std::uint64_t frame_index, const frame_luminance_stats_t &stats) {
    std::lock_guard<std::mutex> lk(mtx_);
    if (!enabled_) {
      return;
    }

    const bool is_cut = scene_detector_.observe(stats);
    if (is_cut) {
      hdr10plus_ema_.reset();
      dv_filter_.reset();
      pending_scene_refresh_ = true;
    }

    if (format_ == dynamic_hdr_format_e::hdr10_plus) {
      if (stats.valid) {
        hdr10plus_ema_.update(stats, is_cut);
        last_hdr10plus_stats_ = hdr10plus_ema_.smoothed(stats);
        pending_scene_refresh_ = false;
      }
      if (!last_hdr10plus_stats_) {
        return;  // Cold analyzer: ship frame without SEI until first valid analysis
      }
      std::vector<std::uint8_t> sei;
      if (!build_hdr10plus_hevc_sei(*last_hdr10plus_stats_, target_display_nits_, sei)) {
        return;
      }
      if (!ring_.stage(frame_index, sei)) {
        // 64-slot ring overflow: disable dynamic metadata for session (never attach stale SEI)
        disable_locked();
      }
      return;
    }

    if (format_ == dynamic_hdr_format_e::dolby_vision_8_1 ||
        format_ == dynamic_hdr_format_e::dolby_vision_8_4) {
      if (const auto raw_l1 = dv_frame_metadata_from_stats(stats)) {
        auto filtered = dv_filter_.update(*raw_l1);
        filtered.scene_refresh = pending_scene_refresh_;
        last_dv_metadata_ = filtered;
        pending_scene_refresh_ = false;
      }
      if (!last_dv_metadata_) {
        return;  // Cold analyzer: ship frame without RPU until first valid analysis
      }
      const auto metadata_for_frame = *last_dv_metadata_;
      last_dv_metadata_->scene_refresh = false;  // Scene refresh belongs to one picture only
      const auto rpu_nalu = dv_generator_.generate(metadata_for_frame);
      if (rpu_nalu.empty()) {
        return;
      }
      if (!ring_.stage(frame_index, rpu_nalu)) {
        // 64-slot ring overflow: disable DV for session (never attach stale RPU)
        disable_locked();
      }
    }
  }

  void dynamic_hdr_session_t::discard(std::uint64_t frame_index) {
    std::lock_guard<std::mutex> lk(mtx_);
    if (!enabled_) {
      return;
    }
    ring_.discard(frame_index);
  }

  bool dynamic_hdr_session_t::take(
    std::uint64_t frame_index,
    dynamic_hdr_format_e &out_format,
    std::vector<std::uint8_t> &out_payload
  ) {
    std::lock_guard<std::mutex> lk(mtx_);
    if (!enabled_) {
      out_format = dynamic_hdr_format_e::none;
      out_payload.clear();
      return false;
    }
    out_format = format_;
    return ring_.take(frame_index, out_payload);
  }

  bool dynamic_hdr_session_t::inject(std::uint64_t frame_index, std::vector<std::uint8_t> &bitstream) {
    dynamic_hdr_format_e fmt = dynamic_hdr_format_e::none;
    std::vector<std::uint8_t> payload;
    if (!take(frame_index, fmt, payload)) {
      return false;
    }

    if (fmt == dynamic_hdr_format_e::hdr10_plus) {
      return inject_hevc_prefix_sei(payload, bitstream);
    }
    if (fmt == dynamic_hdr_format_e::dolby_vision_8_1 ||
        fmt == dynamic_hdr_format_e::dolby_vision_8_4) {
      return inject_hevc_dolby_vision_rpu(payload, bitstream);
    }
    return false;
  }

}  // namespace video::macos_hdr
