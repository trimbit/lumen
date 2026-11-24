/**
 * @file tests/unit/platform/macos/test_hdr_dynamic_metadata.cpp
 * @brief Unit tests for macOS dynamic HDR metadata (HDR10+ ST 2094-40, Dolby Vision 8.1/8.4 RPU,
 *        static HDR10 MDCV/CLLI SEI, scene-cut/EMA/ring buffer, Annex-B NALU splicer),
 *        Metal luminance analysis, and live VideoToolbox HDR/HLG/4:4:4 encode round-trips.
 */
#ifdef __APPLE__

  #include "../../../tests_common.h"

  #include "src/cbs.h"
  #include "src/platform/common.h"
  #include "src/platform/macos/hdr_capture.h"
  #include "src/platform/macos/hdr_dynamic_metadata.h"
  #include "src/platform/macos/hdr_luminance_analyzer.h"
  #include "src/platform/macos/vt_encoder.h"
  #include "src/video.h"

extern "C" {
  #include <libavcodec/avcodec.h>
  #include <libavutil/hdr_dynamic_metadata.h>
  #include <libavutil/pixfmt.h>
  #include <libavutil/rational.h>
}

  #include <CoreVideo/CoreVideo.h>

  #include <algorithm>
  #include <array>
  #include <cmath>
  #include <cstdint>
  #include <cstring>
  #include <memory>
  #include <optional>
  #include <utility>
  #include <vector>

namespace {
  using namespace video::macos_hdr;

  // ============================================================================
  // Independent Bitstream Verification Helpers (No Shared Code With SUT)
  // ============================================================================

  /// Remove H.265 0x03 emulation prevention bytes from a NAL payload (after 2-byte header).
  std::vector<std::uint8_t> remove_epb(std::span<const std::uint8_t> escaped) {
    std::vector<std::uint8_t> out;
    out.reserve(escaped.size());
    int zeros = 0;
    for (std::size_t i = 0; i < escaped.size(); ++i) {
      const std::uint8_t b = escaped[i];
      if (zeros == 2 && b == 0x03u) {
        zeros = 0;
        continue;
      }
      out.push_back(b);
      zeros = (b == 0x00u) ? (zeros + 1) : 0;
    }
    return out;
  }

  /// Verify no unescaped 00 00 00, 00 00 01, 00 00 02, or 00 00 03 sequence appears in escaped NAL payload.
  bool has_forbidden_start_code_emulation(std::span<const std::uint8_t> escaped) {
    for (std::size_t i = 0; i + 2 < escaped.size(); ++i) {
      if (escaped[i] == 0x00u && escaped[i + 1] == 0x00u && escaped[i + 2] <= 0x02u) {
        return true;
      }
    }
    return false;
  }

  class bit_reader_t {
  public:
    explicit bit_reader_t(std::span<const std::uint8_t> data):
        data_(data) {}

    std::uint32_t read_bits(int n) {
      std::uint32_t val = 0;
      for (int i = 0; i < n; ++i) {
        if (byte_pos_ >= data_.size()) {
          eof_ = true;
          return val;
        }
        const std::uint8_t bit = (data_[byte_pos_] >> (7 - bit_pos_)) & 1u;
        val = (val << 1) | bit;
        if (++bit_pos_ == 8) {
          bit_pos_ = 0;
          ++byte_pos_;
        }
      }
      return val;
    }

    std::uint64_t read_ue() {
      int zeros = 0;
      while (!eof_ && read_bits(1) == 0u) {
        ++zeros;
      }
      if (zeros == 0) {
        return 0;
      }
      const std::uint64_t rest = read_bits(zeros);
      return ((std::uint64_t {1} << zeros) - 1u) + rest;
    }

    std::int64_t read_se() {
      const std::uint64_t code = read_ue();
      if (code == 0) {
        return 0;
      }
      return (code & 1u) ? static_cast<std::int64_t>((code + 1) / 2) : -static_cast<std::int64_t>(code / 2);
    }

    void align_byte() {
      if (bit_pos_ != 0) {
        read_bits(8 - bit_pos_);
      }
    }

    std::size_t byte_pos() const {
      return byte_pos_;
    }

    bool eof() const {
      return eof_;
    }

  private:
    std::span<const std::uint8_t> data_;
    std::size_t byte_pos_ = 0;
    int bit_pos_ = 0;
    bool eof_ = false;
  };

  struct parsed_dv_rpu_t {
    bool valid = false;
    std::uint8_t prefix = 0;
    std::uint32_t rpu_type = 0;
    std::uint32_t rpu_format = 0;
    std::uint32_t vdr_rpu_profile = 0;
    std::uint32_t bl_full_range = 0;
    std::uint32_t disable_residual = 0;
    std::uint64_t scene_refresh_flag = 0;
    std::uint32_t source_min_pq = 0;
    std::uint32_t source_max_pq = 0;
    std::uint32_t l1_min_pq = 0;
    std::uint32_t l1_max_pq = 0;
    std::uint32_t l1_avg_pq = 0;
    std::uint32_t l5_left = 0;
    std::uint32_t l5_right = 0;
    std::uint32_t l5_top = 0;
    std::uint32_t l5_bottom = 0;
    std::uint32_t l6_max_mastering = 0;
    std::uint32_t l6_min_mastering = 0;
    std::uint32_t l6_max_cll = 0;
    std::uint32_t l6_max_fall = 0;
    bool crc_ok = false;
    std::uint8_t trailing_byte = 0;
  };

  parsed_dv_rpu_t parse_dv_rpu_nal(std::span<const std::uint8_t> nal) {
    parsed_dv_rpu_t out {};
    if (nal.size() < 10 || nal[0] != 0x7Cu || nal[1] != 0x01u) {
      return out;
    }
    const auto raw = remove_epb(nal.subspan(2));
    if (raw.size() < 10) {
      return out;
    }

    bit_reader_t br(raw);
    out.prefix = static_cast<std::uint8_t>(br.read_bits(8));
    out.rpu_type = br.read_bits(6);
    out.rpu_format = br.read_bits(11);
    out.vdr_rpu_profile = br.read_bits(4);
    (void) br.read_bits(4);  // level
    (void) br.read_bits(1);  // seq_info_present
    (void) br.read_bits(1);  // chroma_resampling_explicit
    (void) br.read_bits(2);  // coeff_data_type
    (void) br.read_ue();     // coeff_log2_denom
    (void) br.read_bits(2);  // normalized_idc
    out.bl_full_range = br.read_bits(1);
    (void) br.read_ue();     // bl_bit_depth_minus8
    (void) br.read_ue();     // el_bit_depth_minus8
    (void) br.read_ue();     // vdr_bit_depth_minus8
    (void) br.read_bits(1);  // spatial_resampling
    (void) br.read_bits(3);  // reserved
    (void) br.read_bits(1);  // el_spatial
    out.disable_residual = br.read_bits(1);
    (void) br.read_bits(1);  // vdr_dm_metadata_present
    (void) br.read_bits(1);  // use_prev

    // rpu_data_mapping()
    (void) br.read_ue();  // vdr_rpu_id
    (void) br.read_ue();  // mapping_color_space
    (void) br.read_ue();  // mapping_chroma_format_idc
    for (int c = 0; c < 3; ++c) {
      const auto num_pivots_m2 = br.read_ue();
      for (std::uint64_t p = 0; p < num_pivots_m2 + 2; ++p) {
        (void) br.read_bits(10);
      }
    }
    (void) br.read_ue();  // num_x_partitions_m1
    (void) br.read_ue();  // num_y_partitions_m1
    for (int c = 0; c < 3; ++c) {
      (void) br.read_ue();     // mapping_idc
      (void) br.read_ue();     // poly_order_m1
      (void) br.read_bits(1);  // linear_interp
      (void) br.read_se();     // coef_int0
      (void) br.read_bits(23); // coef0
      (void) br.read_se();     // coef_int1
      (void) br.read_bits(23); // coef1
    }

    // vdr_dm_data()
    (void) br.read_ue();  // affected_id
    (void) br.read_ue();  // current_id
    out.scene_refresh_flag = br.read_ue();
    for (int i = 0; i < 9; ++i) (void) br.read_bits(16);
    for (int i = 0; i < 3; ++i) (void) br.read_bits(32);
    for (int i = 0; i < 9; ++i) (void) br.read_bits(16);
    (void) br.read_bits(16);  // eotf
    (void) br.read_bits(16);  // param0
    (void) br.read_bits(16);  // param1
    (void) br.read_bits(32);  // param2
    (void) br.read_bits(5);   // signal_bit_depth
    (void) br.read_bits(2);   // signal_color_space
    (void) br.read_bits(2);   // signal_chroma_format
    (void) br.read_bits(2);   // signal_full_range_flag
    out.source_min_pq = br.read_bits(12);
    out.source_max_pq = br.read_bits(12);
    (void) br.read_bits(10);  // source_diagonal

    const auto num_ext = br.read_ue();
    br.align_byte();
    for (std::uint64_t b = 0; b < num_ext; ++b) {
      const auto len = br.read_ue();
      const auto level = br.read_bits(8);
      if (level == 1 && len == 5) {
        out.l1_min_pq = br.read_bits(12);
        out.l1_max_pq = br.read_bits(12);
        out.l1_avg_pq = br.read_bits(12);
        (void) br.read_bits(4);
      } else if (level == 5 && len == 7) {
        out.l5_left = br.read_bits(13);
        out.l5_right = br.read_bits(13);
        out.l5_top = br.read_bits(13);
        out.l5_bottom = br.read_bits(13);
        (void) br.read_bits(4);
      } else if (level == 6 && len == 8) {
        out.l6_max_mastering = br.read_bits(16);
        out.l6_min_mastering = br.read_bits(16);
        out.l6_max_cll = br.read_bits(16);
        out.l6_max_fall = br.read_bits(16);
      } else {
        for (std::uint64_t j = 0; j < len; ++j) {
          (void) br.read_bits(8);
        }
      }
    }
    br.align_byte();

    const std::size_t meta_bytes = br.byte_pos();
    if (br.eof() || meta_bytes + 5 != raw.size()) {
      return out;
    }

    const std::uint32_t expected_crc = crc32_mpeg2(raw.data() + 1, meta_bytes - 1);
    const std::uint32_t actual_crc = (static_cast<std::uint32_t>(raw[meta_bytes + 0]) << 24) |
                                     (static_cast<std::uint32_t>(raw[meta_bytes + 1]) << 16) |
                                     (static_cast<std::uint32_t>(raw[meta_bytes + 2]) << 8) |
                                     static_cast<std::uint32_t>(raw[meta_bytes + 3]);
    out.crc_ok = (expected_crc == actual_crc);
    out.trailing_byte = raw[meta_bytes + 4];
    out.valid = true;
    return out;
  }

  struct annexb_nal_t {
    std::uint8_t nal_type = 0;
    std::vector<std::uint8_t> bytes;  // starting from 2-byte HEVC header (no start code)
  };

  std::vector<annexb_nal_t> split_hevc_annexb(std::span<const std::uint8_t> au) {
    std::vector<std::pair<std::size_t, std::size_t>> starts;  // (sc_pos, payload_pos)
    for (std::size_t i = 0; i + 3 <= au.size();) {
      if (i + 4 <= au.size() && au[i] == 0x00 && au[i + 1] == 0x00 && au[i + 2] == 0x00 && au[i + 3] == 0x01) {
        starts.emplace_back(i, i + 4);
        i += 4;
      } else if (au[i] == 0x00 && au[i + 1] == 0x00 && au[i + 2] == 0x01) {
        starts.emplace_back(i, i + 3);
        i += 3;
      } else {
        ++i;
      }
    }
    std::vector<annexb_nal_t> nals;
    for (std::size_t idx = 0; idx < starts.size(); ++idx) {
      const std::size_t payload_begin = starts[idx].second;
      const std::size_t payload_end = (idx + 1 < starts.size()) ? starts[idx + 1].first : au.size();
      if (payload_begin + 2 <= payload_end) {
        annexb_nal_t nal {};
        nal.nal_type = static_cast<std::uint8_t>((au[payload_begin] >> 1) & 0x3Fu);
        nal.bytes.assign(au.begin() + static_cast<std::ptrdiff_t>(payload_begin), au.begin() + static_cast<std::ptrdiff_t>(payload_end));
        nals.push_back(std::move(nal));
      }
    }
    return nals;
  }

  struct parsed_sei_t {
    std::uint32_t payload_type = 0;
    std::vector<std::uint8_t> payload;
    bool trailing_ok = false;
  };

  std::optional<parsed_sei_t> parse_hevc_prefix_sei(std::span<const std::uint8_t> nal_bytes) {
    if (nal_bytes.size() < 4 || nal_bytes[0] != 0x4Eu || nal_bytes[1] != 0x01u) {
      return std::nullopt;
    }
    const auto rbsp = remove_epb(nal_bytes.subspan(2));
    std::size_t pos = 0;
    parsed_sei_t out {};
    while (pos < rbsp.size() && rbsp[pos] == 0xFFu) {
      out.payload_type += 255u;
      ++pos;
    }
    if (pos >= rbsp.size()) {
      return std::nullopt;
    }
    out.payload_type += rbsp[pos++];

    std::size_t sz = 0;
    while (pos < rbsp.size() && rbsp[pos] == 0xFFu) {
      sz += 255u;
      ++pos;
    }
    if (pos >= rbsp.size()) {
      return std::nullopt;
    }
    sz += rbsp[pos++];
    if (pos + sz > rbsp.size()) {
      return std::nullopt;
    }
    out.payload.assign(rbsp.begin() + static_cast<std::ptrdiff_t>(pos), rbsp.begin() + static_cast<std::ptrdiff_t>(pos + sz));
    pos += sz;
    out.trailing_ok = (pos < rbsp.size() && rbsp[pos] == 0x80u);
    return out;
  }

  frame_luminance_stats_t make_sample_stats(float avg_nits, float p99_nits, std::uint64_t seq = 1) {
    frame_luminance_stats_t s {};
    s.min_maxrgb = 0.05f;
    s.max_maxrgb = p99_nits * 1.1f;
    s.avg_maxrgb = avg_nits;
    s.avg_maxrgb_pq = nits_to_pq(avg_nits);
    s.percentile_1_pq = nits_to_pq(0.5f);
    s.percentile_10_pq = nits_to_pq(avg_nits * 0.2f);
    s.percentile_90_pq = nits_to_pq(p99_nits * 0.7f);
    s.percentile_99 = p99_nits;
    s.near_black_fraction = 0.02f;
    s.near_black_stats_valid = true;
    const std::array<float, 9> scales {0.01f, 0.05f, 0.10f, 0.25f, 0.50f, 0.70f, 0.85f, 0.92f, 1.0f};
    for (std::size_t i = 0; i < 9; ++i) {
      s.distribution_maxrgb[i] = p99_nits * scales[i];
    }
    s.sample_sequence = seq;
    s.valid = true;
    return s;
  }

  struct pb_guard_t {
    CVPixelBufferRef pb {nullptr};
    pb_guard_t() = default;
    explicit pb_guard_t(CVPixelBufferRef p): pb(p) {}
    ~pb_guard_t() {
      if (pb) {
        CVPixelBufferRelease(pb);
      }
    }
    pb_guard_t(const pb_guard_t &) = delete;
    pb_guard_t &operator=(const pb_guard_t &) = delete;
    pb_guard_t(pb_guard_t &&o) noexcept: pb(std::exchange(o.pb, nullptr)) {}
  };

  pb_guard_t make_test_pb(int width, int height, OSType fmt) {
    auto *empty = CFDictionaryCreate(kCFAllocatorDefault, nullptr, nullptr, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    const void *keys[] = {kCVPixelBufferIOSurfacePropertiesKey};
    const void *vals[] = {empty};
    auto *attrs = CFDictionaryCreate(kCFAllocatorDefault, keys, vals, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CVPixelBufferRef pb = nullptr;
    const CVReturn ret = CVPixelBufferCreate(kCFAllocatorDefault, width, height, fmt, attrs, &pb);
    CFRelease(attrs);
    CFRelease(empty);
    return (ret == kCVReturnSuccess) ? pb_guard_t {pb} : pb_guard_t {};
  }

  void fill_10bit_uniform(CVPixelBufferRef pb, std::uint16_t y10, std::uint16_t cb10 = 512, std::uint16_t cr10 = 512) {
    ASSERT_EQ(CVPixelBufferLockBaseAddress(pb, 0), kCVReturnSuccess);
    auto *y_base = static_cast<std::uint8_t *>(CVPixelBufferGetBaseAddressOfPlane(pb, 0));
    const std::size_t y_stride = CVPixelBufferGetBytesPerRowOfPlane(pb, 0);
    const std::size_t y_w = CVPixelBufferGetWidthOfPlane(pb, 0);
    const std::size_t y_h = CVPixelBufferGetHeightOfPlane(pb, 0);
    const std::uint16_t y16 = static_cast<std::uint16_t>(y10 << 6);
    for (std::size_t r = 0; r < y_h; ++r) {
      auto *row = reinterpret_cast<std::uint16_t *>(y_base + r * y_stride);
      std::fill(row, row + y_w, y16);
    }

    auto *uv_base = static_cast<std::uint8_t *>(CVPixelBufferGetBaseAddressOfPlane(pb, 1));
    const std::size_t uv_stride = CVPixelBufferGetBytesPerRowOfPlane(pb, 1);
    const std::size_t uv_w = CVPixelBufferGetWidthOfPlane(pb, 1);
    const std::size_t uv_h = CVPixelBufferGetHeightOfPlane(pb, 1);
    const std::uint16_t cb16 = static_cast<std::uint16_t>(cb10 << 6);
    const std::uint16_t cr16 = static_cast<std::uint16_t>(cr10 << 6);
    for (std::size_t r = 0; r < uv_h; ++r) {
      auto *row = reinterpret_cast<std::uint16_t *>(uv_base + r * uv_stride);
      for (std::size_t c = 0; c < uv_w; ++c) {
        row[c * 2] = cb16;
        row[c * 2 + 1] = cr16;
      }
    }
    CVPixelBufferUnlockBaseAddress(pb, 0);
  }

  void fill_8bit_444_pattern(CVPixelBufferRef pb, int frame_idx) {
    ASSERT_EQ(CVPixelBufferLockBaseAddress(pb, 0), kCVReturnSuccess);
    auto *y_base = static_cast<std::uint8_t *>(CVPixelBufferGetBaseAddressOfPlane(pb, 0));
    const std::size_t y_stride = CVPixelBufferGetBytesPerRowOfPlane(pb, 0);
    const std::size_t y_w = CVPixelBufferGetWidthOfPlane(pb, 0);
    const std::size_t y_h = CVPixelBufferGetHeightOfPlane(pb, 0);
    for (std::size_t r = 0; r < y_h; ++r) {
      std::memset(y_base + r * y_stride, static_cast<int>(32 + ((r + static_cast<std::size_t>(frame_idx) * 11) % 180)), y_w);
    }
    auto *uv_base = static_cast<std::uint8_t *>(CVPixelBufferGetBaseAddressOfPlane(pb, 1));
    const std::size_t uv_stride = CVPixelBufferGetBytesPerRowOfPlane(pb, 1);
    const std::size_t uv_h = CVPixelBufferGetHeightOfPlane(pb, 1);
    std::memset(uv_base, 0x80, uv_stride * uv_h);
    CVPixelBufferUnlockBaseAddress(pb, 0);
  }

  SS_HDR_METADATA make_bt2020_hdr_metadata() {
    SS_HDR_METADATA hdr {};
    platf::macos_hdr::scale_chromaticity(platf::macos_hdr::kBt2020RedX, platf::macos_hdr::kBt2020RedY, hdr.displayPrimaries[0].x, hdr.displayPrimaries[0].y);
    platf::macos_hdr::scale_chromaticity(platf::macos_hdr::kBt2020GreenX, platf::macos_hdr::kBt2020GreenY, hdr.displayPrimaries[1].x, hdr.displayPrimaries[1].y);
    platf::macos_hdr::scale_chromaticity(platf::macos_hdr::kBt2020BlueX, platf::macos_hdr::kBt2020BlueY, hdr.displayPrimaries[2].x, hdr.displayPrimaries[2].y);
    platf::macos_hdr::scale_chromaticity(platf::macos_hdr::kWhitePointX, platf::macos_hdr::kWhitePointY, hdr.whitePoint.x, hdr.whitePoint.y);
    hdr.maxDisplayLuminance = 1000;
    hdr.minDisplayLuminance = 1;
    hdr.maxContentLightLevel = 1000;
    hdr.maxFrameAverageLightLevel = 250;
    return hdr;
  }

  struct ffmpeg_decode_info_t {
    int frames = 0;
    int errors = 0;
    AVPixelFormat pix_fmt = AV_PIX_FMT_NONE;
    AVColorPrimaries primaries = AVCOL_PRI_UNSPECIFIED;
    AVColorTransferCharacteristic trc = AVCOL_TRC_UNSPECIFIED;
    AVColorSpace space = AVCOL_SPC_UNSPECIFIED;
    AVColorRange range = AVCOL_RANGE_UNSPECIFIED;
  };

  ffmpeg_decode_info_t decode_hevc_packets(const std::vector<video::packet_t> &packets) {
    ffmpeg_decode_info_t info {};
    const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_HEVC);
    if (!codec) {
      info.errors = 1;
      return info;
    }
    AVCodecContext *ctx = avcodec_alloc_context3(codec);
    ctx->thread_count = 1;
    if (avcodec_open2(ctx, codec, nullptr) < 0) {
      avcodec_free_context(&ctx);
      info.errors = 1;
      return info;
    }
    AVPacket *pkt = av_packet_alloc();
    AVFrame *frame = av_frame_alloc();
    auto drain = [&]() {
      while (true) {
        const int r = avcodec_receive_frame(ctx, frame);
        if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) {
          break;
        }
        if (r < 0) {
          ++info.errors;
          break;
        }
        ++info.frames;
        info.pix_fmt = static_cast<AVPixelFormat>(frame->format);
        info.primaries = frame->color_primaries != AVCOL_PRI_UNSPECIFIED ? frame->color_primaries : ctx->color_primaries;
        info.trc = frame->color_trc != AVCOL_TRC_UNSPECIFIED ? frame->color_trc : ctx->color_trc;
        info.space = frame->colorspace != AVCOL_SPC_UNSPECIFIED ? frame->colorspace : ctx->colorspace;
        info.range = frame->color_range != AVCOL_RANGE_UNSPECIFIED ? frame->color_range : ctx->color_range;
        av_frame_unref(frame);
      }
    };
    for (const auto &p : packets) {
      pkt->data = p->data();
      pkt->size = static_cast<int>(p->data_size());
      pkt->pts = p->frame_index();
      pkt->dts = p->frame_index();
      if (avcodec_send_packet(ctx, pkt) < 0) {
        ++info.errors;
      }
      drain();
    }
    avcodec_send_packet(ctx, nullptr);
    drain();
    av_frame_free(&frame);
    av_packet_free(&pkt);
    avcodec_free_context(&ctx);
    return info;
  }
}  // namespace

// ============================================================================
// 1. PQ Math & Histogram Summary Tests
// ============================================================================

TEST(HdrDynamicMetadata, PqMathMatchesPublishedDoviToolTable) {
  EXPECT_EQ(nits_to_pq_u12_rounded(0.0f), 0u);
  EXPECT_EQ(nits_to_pq_u12_rounded(0.0001f), 7u);
  EXPECT_EQ(nits_to_pq_u12_rounded(1000.0f), 3079u);
  EXPECT_EQ(nits_to_pq_u12_rounded(4000.0f), 3696u);
  EXPECT_EQ(nits_to_pq_u12_rounded(10000.0f), 4095u);

  for (float nits : {0.0f, 1.0f, 100.0f, 500.0f, 1000.0f, 4000.0f, 10000.0f}) {
    const float pq = nits_to_pq(nits);
    const float rt = pq_to_nits(pq);
    EXPECT_NEAR(rt, nits, std::max(0.05f, nits * 1e-4f));
  }

  EXPECT_EQ(resolve_target_display_luminance(600, 1000), 600u);
  EXPECT_EQ(resolve_target_display_luminance(std::nullopt, 1500), 1500u);
  EXPECT_EQ(resolve_target_display_luminance(std::nullopt, 0), 1000u);
  EXPECT_EQ(resolve_target_display_luminance(20000, 1000), 10000u);
}

TEST(HdrDynamicMetadata, StatsFromPqHistogramDerivesPercentilesAndNearBlack) {
  std::array<std::uint32_t, 256> hist {};
  // 10% black (bin 0), 80% ~100 nits (bin ~130), 10% ~1000 nits (bin ~192)
  hist[0] = 100;
  hist[130] = 800;
  hist[192] = 100;
  const auto stats = stats_from_pq_histogram(hist, 1000, 0.0f, 1000.0f, 180.0f, 0.50f, 42);
  ASSERT_TRUE(stats.valid);
  EXPECT_TRUE(stats.near_black_stats_valid);
  EXPECT_NEAR(stats.near_black_fraction, 0.10f, 1e-4f);
  EXPECT_FLOAT_EQ(stats.percentile_1_pq, 0.0f);
  EXPECT_FLOAT_EQ(stats.percentile_10_pq, 0.0f);
  EXPECT_NEAR(stats.percentile_90_pq, (130.5f / 256.0f), 1e-4f);
  EXPECT_GT(stats.percentile_99, 800.0f);
  EXPECT_EQ(stats.sample_sequence, 42u);
}

// ============================================================================
// 2. HDR10+ (SMPTE ST 2094-40) Tests + FFmpeg Round-Trip & Byte-Exact Check
// ============================================================================

TEST(HdrDynamicMetadata, Hdr10PlusReservedSlotsAndBezierToneMapping) {
  // High peak (2000 nits) vs 600-nit target -> tone mapping Bezier curve enabled
  const auto bright = make_sample_stats(250.0f, 2000.0f);
  const auto meta_tm = hdr10plus_from_luminance(bright.percentile_99, bright.avg_maxrgb, 600, bright.distribution_maxrgb.data());
  ASSERT_TRUE(meta_tm.valid);
  EXPECT_EQ(meta_tm.targeted_system_display_maximum_luminance, 600u);
  EXPECT_EQ(meta_tm.distribution_maxrgb[kHdr10PlusReservedV1Index], 0);
  EXPECT_EQ(meta_tm.distribution_maxrgb[kHdr10PlusReservedV2Index], 255);
  EXPECT_TRUE(meta_tm.tone_mapping);
  EXPECT_EQ(meta_tm.bezier_curve_anchor_count, 3u);
  EXPECT_LE(meta_tm.bezier_curve_anchors[0], meta_tm.bezier_curve_anchors[1]);
  EXPECT_LE(meta_tm.bezier_curve_anchors[1], meta_tm.bezier_curve_anchors[2]);
  EXPECT_EQ(meta_tm.bezier_curve_anchors[2], 1023u);
  EXPECT_TRUE(meta_tm.saturation_mapping);
  EXPECT_EQ(meta_tm.saturation_weight, 8u);

  // Low peak (400 nits) vs 1000-nit target -> no tone mapping curve
  const auto dim = make_sample_stats(80.0f, 400.0f);
  const auto meta_no_tm = hdr10plus_from_luminance(dim.percentile_99, dim.avg_maxrgb, 1000, dim.distribution_maxrgb.data());
  ASSERT_TRUE(meta_no_tm.valid);
  EXPECT_FALSE(meta_no_tm.tone_mapping);
  EXPECT_FALSE(meta_no_tm.saturation_mapping);
  EXPECT_EQ(meta_no_tm.distribution_maxrgb[kHdr10PlusReservedV1Index], 0);
  EXPECT_EQ(meta_no_tm.distribution_maxrgb[kHdr10PlusReservedV2Index], 255);
}

TEST(HdrDynamicMetadata, Hdr10PlusT35MatchesFfmpegSerializerAndRoundTrips) {
  for (const auto &[avg_nits, p99_nits, target_nits, expect_tm] : std::vector<std::tuple<float, float, std::uint16_t, bool>> {
         {80.0f, 400.0f, 1000, false},
         {250.0f, 2000.0f, 600, true},
         {400.0f, 4000.0f, 1000, true},
       }) {
    const auto stats = make_sample_stats(avg_nits, p99_nits);
    std::vector<std::uint8_t> t35;
    ASSERT_TRUE(serialize_hdr10plus_t35(stats, target_nits, t35));
    ASSERT_GT(t35.size(), kHdr10PlusT35Prefix.size());

    // Prefix must be B5 00 3C 00 01 04
    EXPECT_TRUE(std::equal(kHdr10PlusT35Prefix.begin(), kHdr10PlusT35Prefix.end(), t35.begin()));

    // Decode with FFmpeg's official av_dynamic_hdr_plus_from_t35 (body starts after 6-byte prefix)
    AVDynamicHDRPlus decoded {};
    ASSERT_GE(av_dynamic_hdr_plus_from_t35(&decoded, t35.data() + 6, t35.size() - 6), 0);
    EXPECT_EQ(decoded.application_version, 1u);
    EXPECT_EQ(decoded.num_windows, 1u);
    EXPECT_EQ(av_cmp_q(decoded.targeted_system_display_maximum_luminance, av_make_q(target_nits, 1)), 0);
    EXPECT_EQ(decoded.params[0].num_distribution_maxrgb_percentiles, 9u);
    EXPECT_EQ(decoded.params[0].distribution_maxrgb[1].percentage, 5u);
    EXPECT_EQ(av_cmp_q(decoded.params[0].distribution_maxrgb[1].percentile, av_make_q(0, 100000)), 0);
    EXPECT_EQ(decoded.params[0].distribution_maxrgb[2].percentage, 10u);
    EXPECT_EQ(av_cmp_q(decoded.params[0].distribution_maxrgb[2].percentile, av_make_q(255, 100000)), 0);
    EXPECT_EQ(decoded.params[0].tone_mapping_flag != 0, expect_tm);

    // Byte-exact equivalence against FFmpeg's own av_dynamic_hdr_plus_to_t35
    std::array<std::uint8_t, AV_HDR_PLUS_MAX_PAYLOAD_SIZE> ff_buf {};
    std::uint8_t *ff_ptr = ff_buf.data();
    std::size_t ff_size = ff_buf.size();
    ASSERT_GE(av_dynamic_hdr_plus_to_t35(&decoded, &ff_ptr, &ff_size), 0);
    ASSERT_EQ(ff_size, t35.size() - 6);
    EXPECT_EQ(std::memcmp(ff_buf.data(), t35.data() + 6, ff_size), 0);

    // Full HEVC Prefix SEI wrapper check
    std::vector<std::uint8_t> sei;
    ASSERT_TRUE(build_hdr10plus_hevc_sei(stats, target_nits, sei));
    ASSERT_GE(sei.size(), 12u);
    EXPECT_EQ(sei[0], 0x00u);
    EXPECT_EQ(sei[1], 0x00u);
    EXPECT_EQ(sei[2], 0x00u);
    EXPECT_EQ(sei[3], 0x01u);
    EXPECT_EQ(sei[4], 0x4Eu);
    EXPECT_EQ(sei[5], 0x01u);
    EXPECT_FALSE(has_forbidden_start_code_emulation(std::span<const std::uint8_t>(sei).subspan(6)));

    const auto parsed = parse_hevc_prefix_sei(std::span<const std::uint8_t>(sei).subspan(4));
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->payload_type, 4u);
    EXPECT_TRUE(parsed->trailing_ok);
    EXPECT_EQ(parsed->payload, t35);
  }
}

// ============================================================================
// 3. Dolby Vision Profile 8.1 & 8.4 UNSPEC62 RPU Tests
// ============================================================================

TEST(HdrDynamicMetadata, DolbyVisionLevel1ClampingAndStatsDerivation) {
  const auto clamped_lo = clamp_dv_level1(50, 100, 100);
  EXPECT_EQ(clamped_lo.min_pq, 12u);
  EXPECT_EQ(clamped_lo.max_pq, 2081u);
  EXPECT_EQ(clamped_lo.avg_pq, 819u);

  const auto clamped_hi = clamp_dv_level1(0, 5000, 4095);
  EXPECT_EQ(clamped_hi.min_pq, 0u);
  EXPECT_EQ(clamped_hi.max_pq, 4095u);
  EXPECT_EQ(clamped_hi.avg_pq, 4094u);

  // Guard: avg_maxrgb_pq == 0 beside positive linear avg_maxrgb -> rejected
  auto broken = make_sample_stats(100.0f, 1000.0f);
  broken.avg_maxrgb_pq = 0.0f;
  EXPECT_FALSE(dv_frame_metadata_from_stats(broken).has_value());

  // Genuinely black frame (0, 0) -> accepted & clamped to CM v2.9 floor
  frame_luminance_stats_t black {};
  black.valid = true;
  black.near_black_stats_valid = true;
  black.near_black_fraction = 1.0f;
  const auto black_l1 = dv_frame_metadata_from_stats(black);
  ASSERT_TRUE(black_l1.has_value());
  EXPECT_EQ(black_l1->min_pq, 0u);
  EXPECT_EQ(black_l1->max_pq, 2081u);
  EXPECT_EQ(black_l1->avg_pq, 819u);

  // Near-black < 1% uses P1_pq rather than 0
  auto non_black = make_sample_stats(120.0f, 1000.0f);
  non_black.near_black_fraction = 0.002f;
  non_black.percentile_1_pq = 10.0f / 4095.0f;
  const auto l1 = dv_frame_metadata_from_stats(non_black);
  ASSERT_TRUE(l1.has_value());
  EXPECT_EQ(l1->min_pq, 10u);
  EXPECT_EQ(l1->max_pq, 3079u);
}

TEST(HdrDynamicMetadata, DolbyVisionRpuGeneratorBothTemplatesCrcAndEpb) {
  dv_rpu_generator_t gen;

  // Reject invalid configs
  dv_session_config_t bad {};
  bad.source_mastering_peak_nits = 0;
  EXPECT_FALSE(gen.configure(bad));
  bad.source_mastering_peak_nits = 10001;
  EXPECT_FALSE(gen.configure(bad));
  bad.source_mastering_peak_nits = 1000;
  bad.active_area_left = 8192;
  EXPECT_FALSE(gen.configure(bad));

  dv_session_config_t cfg {};
  cfg.source_mastering_peak_nits = 1000;
  cfg.mastering_min_nits_x10000 = 1;
  cfg.max_cll_nits = 1000;
  cfg.max_fall_nits = 300;
  ASSERT_TRUE(gen.configure(cfg));

  for (bool refresh : {false, true}) {
    dv_frame_metadata_t frame {};
    frame.min_pq = 4;
    frame.max_pq = 3200;
    frame.avg_pq = 1850;
    frame.scene_refresh = refresh;

    const auto nal = gen.generate(frame);
    ASSERT_GT(nal.size(), 100u);
    EXPECT_EQ(nal[0], 0x7Cu);
    EXPECT_EQ(nal[1], 0x01u);
    EXPECT_FALSE(has_forbidden_start_code_emulation(nal.subspan(2)));

    const auto parsed = parse_dv_rpu_nal(nal);
    ASSERT_TRUE(parsed.valid);
    EXPECT_EQ(parsed.prefix, 0x19u);
    EXPECT_EQ(parsed.rpu_type, 2u);
    EXPECT_EQ(parsed.rpu_format, 18u);
    EXPECT_EQ(parsed.vdr_rpu_profile, 1u);
    EXPECT_EQ(parsed.bl_full_range, 0u);
    EXPECT_EQ(parsed.disable_residual, 1u);
    EXPECT_EQ(parsed.scene_refresh_flag, refresh ? 1u : 0u);
    EXPECT_EQ(parsed.source_min_pq, 7u);
    EXPECT_EQ(parsed.source_max_pq, 3079u);
    EXPECT_EQ(parsed.l1_min_pq, 4u);
    EXPECT_EQ(parsed.l1_max_pq, 3200u);
    EXPECT_EQ(parsed.l1_avg_pq, 1850u);
    EXPECT_EQ(parsed.l5_left, 0u);
    EXPECT_EQ(parsed.l5_right, 0u);
    EXPECT_EQ(parsed.l5_top, 0u);
    EXPECT_EQ(parsed.l5_bottom, 0u);
    EXPECT_EQ(parsed.l6_max_mastering, 1000u);
    EXPECT_EQ(parsed.l6_min_mastering, 1u);
    EXPECT_EQ(parsed.l6_max_cll, 1000u);
    EXPECT_EQ(parsed.l6_max_fall, 300u);
    EXPECT_TRUE(parsed.crc_ok);
    EXPECT_EQ(parsed.trailing_byte, 0x80u);
  }
}

// ============================================================================
// 4. Static HDR10 In-Band MDCV (137) & CLLI (144) Prefix SEI Tests
// ============================================================================

TEST(HdrDynamicMetadata, StaticHdr10MdcvAndClliSeiWithEpb) {
  // Craft an MDCV payload containing 00 00 01 to force EPB escaping
  std::array<std::uint8_t, 24> mdcv {};
  mdcv[0] = 0x00;
  mdcv[1] = 0x00;
  mdcv[2] = 0x01;  // requires 0x03 insertion
  mdcv[23] = 0x32;

  const auto mdcv_sei = build_hevc_mdcv_sei(mdcv);
  ASSERT_GT(mdcv_sei.size(), 30u);
  EXPECT_FALSE(has_forbidden_start_code_emulation(std::span<const std::uint8_t>(mdcv_sei).subspan(6)));
  const auto parsed_mdcv = parse_hevc_prefix_sei(std::span<const std::uint8_t>(mdcv_sei).subspan(4));
  ASSERT_TRUE(parsed_mdcv.has_value());
  EXPECT_EQ(parsed_mdcv->payload_type, 137u);
  EXPECT_TRUE(parsed_mdcv->trailing_ok);
  ASSERT_EQ(parsed_mdcv->payload.size(), 24u);
  EXPECT_EQ(std::memcmp(parsed_mdcv->payload.data(), mdcv.data(), 24), 0);

  const std::array<std::uint8_t, 4> clli {0x03, 0xE8, 0x00, 0xFA};
  const auto clli_sei = build_hevc_clli_sei(clli);
  const auto parsed_clli = parse_hevc_prefix_sei(std::span<const std::uint8_t>(clli_sei).subspan(4));
  ASSERT_TRUE(parsed_clli.has_value());
  EXPECT_EQ(parsed_clli->payload_type, 144u);
  EXPECT_TRUE(parsed_clli->trailing_ok);
  ASSERT_EQ(parsed_clli->payload.size(), 4u);
  EXPECT_EQ(std::memcmp(parsed_clli->payload.data(), clli.data(), 4), 0);
}

// ============================================================================
// 5. Scene-Change Detector, EMA Smoothing, and 64-Slot Ring Overflow Tests
// ============================================================================

TEST(HdrDynamicMetadata, SceneCutDetectorAndEmaSmoothing) {
  scene_change_detector_t det;
  const auto s1 = make_sample_stats(100.0f, 500.0f, 1);
  EXPECT_TRUE(det.observe(s1));   // First valid sample triggers scene cut
  EXPECT_FALSE(det.observe(s1));  // Repeated sample_sequence never double-fires

  // Minor luminance drift -> no cut
  const auto s2 = make_sample_stats(108.0f, 520.0f, 2);
  EXPECT_FALSE(det.observe(s2));

  // Large jump in PQ mean (>= 0.10) -> scene cut
  const auto s3 = make_sample_stats(800.0f, 3000.0f, 3);
  EXPECT_TRUE(det.observe(s3));

  // EMA smoothing alpha = 0.15
  hdr_luminance_ema_t ema;
  ema.update(s1);
  EXPECT_FLOAT_EQ(ema.smoothed(s1).percentile_99, 500.0f);
  ema.update(s3, false);
  EXPECT_NEAR(ema.smoothed(s3).percentile_99, 500.0f + 0.15f * (3000.0f - 500.0f), 1e-2f);
  ema.update(s3, true);  // snap on cut
  EXPECT_FLOAT_EQ(ema.smoothed(s3).percentile_99, 3000.0f);
}

TEST(HdrDynamicMetadata, DynamicHdrSessionOutOfOrderMatchAnd64SlotOverflowDisablesSession) {
  dynamic_hdr_session_t session;
  dynamic_hdr_session_config_t cfg {};
  cfg.format = dynamic_hdr_format_e::dolby_vision_8_1;
  cfg.dv_config.source_mastering_peak_nits = 1000;
  cfg.dv_config.mastering_min_nits_x10000 = 1;
  ASSERT_TRUE(session.configure(cfg));

  const auto s1 = make_sample_stats(100.0f, 1000.0f, 1);
  const auto s2 = make_sample_stats(110.0f, 1020.0f, 2);
  session.stage(10, s1);  // Scene cut -> scene_refresh = 1
  session.stage(11, s2);  // Normal -> scene_refresh = 0

  std::vector<std::uint8_t> au11 {0x00, 0x00, 0x00, 0x01, 0x02, 0x01, 0xAA};
  std::vector<std::uint8_t> au10 {0x00, 0x00, 0x00, 0x01, 0x26, 0x01, 0xBB};
  ASSERT_TRUE(session.inject(11, au11));
  ASSERT_TRUE(session.inject(10, au10));

  const auto nals10 = split_hevc_annexb(au10);
  const auto nals11 = split_hevc_annexb(au11);
  ASSERT_EQ(nals10.size(), 2u);
  ASSERT_EQ(nals11.size(), 2u);
  EXPECT_EQ(parse_dv_rpu_nal(nals10.back().bytes).scene_refresh_flag, 1u);
  EXPECT_EQ(parse_dv_rpu_nal(nals11.back().bytes).scene_refresh_flag, 0u);

  // Fill all 64 slots cleanly
  for (std::uint64_t i = 100; i < 164; ++i) {
    session.stage(i, s2);
    ASSERT_TRUE(session.enabled());
  }
  // Discarding one slot keeps session alive for one more stage
  session.discard(100);
  session.stage(164, s2);
  ASSERT_TRUE(session.enabled());

  // 65th in-flight frame overflows the 64-slot ring and safely disables dynamic HDR for the session
  session.stage(165, s2);
  EXPECT_FALSE(session.enabled());
  std::vector<std::uint8_t> au_after {0x00, 0x00, 0x00, 0x01, 0x02, 0x01, 0xCC};
  EXPECT_FALSE(session.inject(101, au_after));
}

// ============================================================================
// 6. HEVC Annex-B NALU Splicer Tests
// ============================================================================

TEST(HdrDynamicMetadata, AnnexBSplicerOrderingHeaderOnlyAndIdempotentStrip) {
  // Build IDR AU: VPS(32) + SPS(33) + PPS(34) + AUD(35) + IDR_W_RADL(19) + stale UNSPEC62(62)
  std::vector<std::uint8_t> au {
    0x00, 0x00, 0x00, 0x01, 0x40, 0x01, 0x11,  // VPS (32)
    0x00, 0x00, 0x00, 0x01, 0x42, 0x01, 0x22,  // SPS (33)
    0x00, 0x00, 0x00, 0x01, 0x44, 0x01, 0x33,  // PPS (34)
    0x00, 0x00, 0x00, 0x01, 0x46, 0x01, 0x10,  // AUD (35)
    0x00, 0x00, 0x00, 0x01, 0x26, 0x01, 0xAA,  // IDR_W_RADL (19, VCL)
    0x00, 0x00, 0x00, 0x01, 0x7C, 0x01, 0xDE, 0xAD,  // stale UNSPEC62 (62)
  };

  std::vector<std::uint8_t> sei;
  ASSERT_TRUE(build_hdr10plus_hevc_sei(make_sample_stats(120.0f, 800.0f), 1000, sei));
  ASSERT_TRUE(inject_hevc_prefix_sei(sei, au));

  dv_rpu_generator_t gen;
  ASSERT_TRUE(gen.configure({}));
  const auto rpu = gen.generate({0, 3079, 1500, false});
  ASSERT_TRUE(inject_hevc_dolby_vision_rpu(rpu, au));

  const auto nals = split_hevc_annexb(au);
  ASSERT_EQ(nals.size(), 7u);
  EXPECT_EQ(nals[0].nal_type, 32u);  // VPS
  EXPECT_EQ(nals[1].nal_type, 33u);  // SPS
  EXPECT_EQ(nals[2].nal_type, 34u);  // PPS
  EXPECT_EQ(nals[3].nal_type, 35u);  // AUD
  EXPECT_EQ(nals[4].nal_type, 39u);  // Prefix SEI before VCL!
  EXPECT_EQ(nals[5].nal_type, 19u);  // VCL IDR
  EXPECT_EQ(nals[6].nal_type, 62u);  // Our UNSPEC62 as last NAL (stale one stripped!)
  EXPECT_TRUE(parse_dv_rpu_nal(nals[6].bytes).crc_ok);

  // Repeated strip + inject must not grow buffer size (zero leading-zero leak)
  const std::size_t size_after_first = au.size();
  ASSERT_TRUE(inject_hevc_dolby_vision_rpu(rpu, au));
  EXPECT_EQ(au.size(), size_after_first);

  // Stripping UNSPEC62 must NOT eat preceding VCL cabac_zero_word bytes (0x00 0x00)
  // and must preserve a following NAL's 4-byte start code intact.
  std::vector<std::uint8_t> cabac_au {
    0x00, 0x00, 0x00, 0x01, 0x26, 0x01, 0xAA, 0x00, 0x00,  // VCL ending in cabac_zero_word
    0x00, 0x00, 0x00, 0x01, 0x7C, 0x01, 0xDE, 0xAD,        // UNSPEC62 to strip
    0x00, 0x00, 0x00, 0x01, 0x50, 0x01, 0xBB,              // Trailing suffix SEI with 4-byte start code
  };
  ASSERT_TRUE(strip_hevc_unspec62_nalus(cabac_au));
  const std::vector<std::uint8_t> expected_cabac_au {
    0x00, 0x00, 0x00, 0x01, 0x26, 0x01, 0xAA, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x01, 0x50, 0x01, 0xBB,
  };
  EXPECT_EQ(cabac_au, expected_cabac_au);

  // Header-only AU (no VCL) refuses both prefix SEI and DV RPU
  std::vector<std::uint8_t> header_only {
    0x00, 0x00, 0x00, 0x01, 0x40, 0x01, 0x11,
    0x00, 0x00, 0x00, 0x01, 0x42, 0x01, 0x22,
  };
  EXPECT_FALSE(inject_hevc_prefix_sei(sei, header_only));
  EXPECT_FALSE(inject_hevc_dolby_vision_rpu(rpu, header_only));
}

// ============================================================================
// 7. Live Metal Luminance Analyzer Tests (Apple Silicon UMA)
// ============================================================================

TEST(HdrLuminanceAnalyzerLive, PqFormatsAndSckHlgBt709MatrixAccuracy) {
  hdr_luminance_analyzer_t analyzer;
  ASSERT_TRUE(analyzer.init());

  // (a) PQ x420 Video Range: Y10=509 (~100 nits) and Y10=722 (~1000 nits) from PoC #9
  {
    auto pb = make_test_pb(640, 360, kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange);
    ASSERT_NE(pb.pb, nullptr);
    fill_10bit_uniform(pb.pb, 509);
    const auto s100 = analyzer.analyze(pb.pb, transfer_function_e::pq, true);
    ASSERT_TRUE(s100.has_value() && s100->valid);
    EXPECT_NEAR(s100->avg_maxrgb, 100.0f, 3.0f);
    EXPECT_NEAR(s100->percentile_99, 100.0f, 8.0f);

    fill_10bit_uniform(pb.pb, 722);
    const auto s1000 = analyzer.analyze(pb.pb, transfer_function_e::pq, true);
    ASSERT_TRUE(s1000.has_value() && s1000->valid);
    EXPECT_NEAR(s1000->avg_maxrgb, 994.0f, 20.0f);
  }

  // (b) PQ xf20 Full Range: Y10=769 (~999 nits) from PoC #9
  {
    auto pb = make_test_pb(640, 360, kCVPixelFormatType_420YpCbCr10BiPlanarFullRange);
    ASSERT_NE(pb.pb, nullptr);
    fill_10bit_uniform(pb.pb, 769);
    const auto s = analyzer.analyze(pb.pb, transfer_function_e::pq, true);
    ASSERT_TRUE(s.has_value() && s->valid);
    EXPECT_NEAR(s->avg_maxrgb, 999.0f, 20.0f);
  }

  // (c) PQ x444 & xf44 (4:4:4 10-bit Video & Full Range)
  for (OSType fmt : {kCVPixelFormatType_444YpCbCr10BiPlanarVideoRange, kCVPixelFormatType_444YpCbCr10BiPlanarFullRange}) {
    auto pb = make_test_pb(640, 360, fmt);
    ASSERT_NE(pb.pb, nullptr);
    const std::uint16_t code10 = (fmt == kCVPixelFormatType_444YpCbCr10BiPlanarFullRange) ? 520 : 509;
    fill_10bit_uniform(pb.pb, code10);
    const auto s = analyzer.analyze(pb.pb, transfer_function_e::pq, true);
    ASSERT_TRUE(s.has_value() && s->valid);
    EXPECT_NEAR(s->avg_maxrgb, 100.0f, 4.0f);
  }

  // (d) HLG x420 with SCK BT.709 YCbCr matrix quirk: Y10=720 (~75% HLG -> 203 nits ref white)
  {
    auto pb = make_test_pb(640, 360, kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange);
    ASSERT_NE(pb.pb, nullptr);
    CVBufferSetAttachment(pb.pb, kCVImageBufferYCbCrMatrixKey, kCVImageBufferYCbCrMatrix_ITU_R_709_2, kCVAttachmentMode_ShouldPropagate);
    fill_10bit_uniform(pb.pb, 720, 512, 512);
    const auto s = analyzer.analyze(pb.pb, transfer_function_e::hlg, true);
    ASSERT_TRUE(s.has_value() && s->valid);
    EXPECT_NEAR(s->avg_maxrgb, 203.0f, 15.0f);
  }
}

// ============================================================================
// 8. Live VideoToolbox Encode + FFmpeg Decode Round-Trip Tests
// ============================================================================

TEST(VtEncoderHdrLive, FullRange10BitStaticSeiPlainHlgDynamicHdr10PlusAndDolbyVision) {
  constexpr int kW = 1280;
  constexpr int kH = 720;
  constexpr int kFrames = 5;
  const auto hdr = make_bt2020_hdr_metadata();

  auto run_session = [&](video::config_t cfg, video::sunshine_colorspace_t cs, OSType pb_fmt, bool set_sck_hlg_709 = false) {
    auto dev = std::make_unique<platf::vt_encode_device_t>();
    dev->colorspace = cs;
    auto session = video::make_vt_encode_session(nullptr, video::videotoolbox, cfg, kW, kH, std::move(dev), &hdr);
    EXPECT_NE(session, nullptr);
    std::vector<video::packet_t> packets;
    if (!session) {
      return packets;
    }

    std::vector<pb_guard_t> pool;
    for (int p = 0; p < video::vt::kMaxInFlight + 2; ++p) {
      pool.push_back(make_test_pb(kW, kH, pb_fmt));
      EXPECT_NE(pool.back().pb, nullptr);
      if (set_sck_hlg_709 && pool.back().pb) {
        CVBufferSetAttachment(pool.back().pb, kCVImageBufferYCbCrMatrixKey, kCVImageBufferYCbCrMatrix_ITU_R_709_2, kCVAttachmentMode_ShouldPropagate);
      }
    }

    auto local_mail = std::make_shared<safe::mail_raw_t>();
    auto queue = local_mail->queue<video::packet_t>(mail::video_packets);
    for (int i = 0; i < kFrames; ++i) {
      auto &pb = pool[static_cast<std::size_t>(i) % pool.size()];
      if (pb_fmt == kCVPixelFormatType_444YpCbCr8BiPlanarVideoRange ||
          pb_fmt == kCVPixelFormatType_444YpCbCr8BiPlanarFullRange) {
        fill_8bit_444_pattern(pb.pb, i);
      } else {
        fill_10bit_uniform(pb.pb, static_cast<std::uint16_t>(509 + i * 20));
      }
      if (i == 0) {
        session->request_idr_frame();
      } else {
        session->request_normal_frame();
      }
      EXPECT_EQ(session->encode_pixel_buffer(pb.pb, i + 1, queue), 0);
    }
    EXPECT_EQ(session->flush(), 0);
    while (queue->peek()) {
      if (auto p = queue->pop()) {
        packets.push_back(std::move(p));
      }
    }
    return packets;
  };

  // (1) Plain HDR10 10-bit Full Range (xf20): AVCOL_RANGE_JPEG + in-band MDCV (137) & CLLI (144) on IDR, zero UNSPEC62
  {
    video::config_t cfg {kW, kH, 60, 6000, 15000, 1, 1, 3, 1, 1, 0, 0};
    auto pkts = run_session(cfg, {video::colorspace_e::bt2020, true, 10}, kCVPixelFormatType_420YpCbCr10BiPlanarFullRange);
    ASSERT_EQ(pkts.size(), static_cast<std::size_t>(kFrames));

    const auto idr_nals = split_hevc_annexb({pkts[0]->data(), pkts[0]->data_size()});
    bool saw_mdcv = false;
    bool saw_clli = false;
    for (const auto &n : idr_nals) {
      EXPECT_NE(n.nal_type, 62u);
      if (n.nal_type == 39u) {
        if (const auto sei = parse_hevc_prefix_sei(n.bytes)) {
          if (sei->payload_type == 137u) saw_mdcv = true;
          if (sei->payload_type == 144u) saw_clli = true;
        }
      }
    }
    EXPECT_TRUE(saw_mdcv);
    EXPECT_TRUE(saw_clli);

    const auto dec = decode_hevc_packets(pkts);
    EXPECT_EQ(dec.errors, 0);
    EXPECT_EQ(dec.frames, kFrames);
    EXPECT_EQ(dec.pix_fmt, AV_PIX_FMT_YUV420P10);
    EXPECT_EQ(dec.range, AVCOL_RANGE_JPEG);
    EXPECT_EQ(dec.trc, AVCOL_TRC_SMPTE2084);
  }

  // (2) Plain HLG (bt2020hlg, dynamicHdrFormat=none) with SCK BT.709 matrix: ZERO UNSPEC62 leak!
  {
    video::config_t cfg {kW, kH, 60, 6000, 15000, 1, 1, 2, 1, 2, 0, 0};
    auto pkts = run_session(cfg, {video::colorspace_e::bt2020hlg, false, 10}, kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange, true);
    ASSERT_EQ(pkts.size(), static_cast<std::size_t>(kFrames));
    for (const auto &p : pkts) {
      for (const auto &n : split_hevc_annexb({p->data(), p->data_size()})) {
        EXPECT_NE(n.nal_type, 62u) << "Plain HLG must never emit UNSPEC62";
      }
    }
    const auto dec = decode_hevc_packets(pkts);
    EXPECT_EQ(dec.errors, 0);
    EXPECT_EQ(dec.frames, kFrames);
    EXPECT_EQ(dec.trc, AVCOL_TRC_ARIB_STD_B67);
    EXPECT_EQ(dec.primaries, AVCOL_PRI_BT2020);
    EXPECT_EQ(dec.space, AVCOL_SPC_BT2020_NCL);
  }

  // (3) HDR10+ (dynamicHdrFormat=hdr10_plus, clientMaxBrightness=600): valid T.35 SEI on every frame
  {
    video::config_t cfg {kW, kH, 60, 6000, 15000, 1, 1, 2, 1, 1, 0, 0};
    cfg.dynamicHdrFormat = video::dynamic_hdr_format_e::hdr10_plus;
    cfg.clientMaxBrightness = 600;
    auto pkts = run_session(cfg, {video::colorspace_e::bt2020, false, 10}, kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange);
    ASSERT_EQ(pkts.size(), static_cast<std::size_t>(kFrames));
    for (const auto &p : pkts) {
      bool saw_hdr10plus = false;
      for (const auto &n : split_hevc_annexb({p->data(), p->data_size()})) {
        EXPECT_NE(n.nal_type, 62u);
        if (n.nal_type == 39u) {
          if (const auto sei = parse_hevc_prefix_sei(n.bytes);
              sei && sei->payload_type == 4u && sei->payload.size() > 6 &&
              std::equal(kHdr10PlusT35Prefix.begin(), kHdr10PlusT35Prefix.end(), sei->payload.begin())) {
            AVDynamicHDRPlus parsed {};
            EXPECT_GE(av_dynamic_hdr_plus_from_t35(&parsed, sei->payload.data() + 6, sei->payload.size() - 6), 0);
            EXPECT_EQ(av_cmp_q(parsed.targeted_system_display_maximum_luminance, av_make_q(600, 1)), 0);
            saw_hdr10plus = true;
          }
        }
      }
      EXPECT_TRUE(saw_hdr10plus);
    }
    const auto dec = decode_hevc_packets(pkts);
    EXPECT_EQ(dec.errors, 0);
    EXPECT_EQ(dec.frames, kFrames);
  }

  // (4) Dolby Vision Profile 8.1 (PQ) & Profile 8.4 (HLG): exactly 1 UNSPEC62 RPU as final NAL
  for (auto dv_fmt : {video::dynamic_hdr_format_e::dolby_vision_8_1, video::dynamic_hdr_format_e::dolby_vision_8_4}) {
    const bool is_84 = (dv_fmt == video::dynamic_hdr_format_e::dolby_vision_8_4);
    video::config_t cfg {kW, kH, 60, 6000, 15000, 1, 1, 3, 1, is_84 ? 2 : 1, 0, 0};
    cfg.dynamicHdrFormat = dv_fmt;
    // Pass full_range=true intentionally to verify Guardrail #1 forces Video Range safely!
    const video::sunshine_colorspace_t cs {is_84 ? video::colorspace_e::bt2020hlg : video::colorspace_e::bt2020, true, 10};
    auto pkts = run_session(cfg, cs, kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange, is_84);
    ASSERT_EQ(pkts.size(), static_cast<std::size_t>(kFrames));

    for (const auto &p : pkts) {
      const auto nals = split_hevc_annexb({p->data(), p->data_size()});
      ASSERT_FALSE(nals.empty());
      int unspec62_count = 0;
      for (const auto &n : nals) {
        if (n.nal_type == 62u) {
          ++unspec62_count;
        }
      }
      EXPECT_EQ(unspec62_count, 1);
      EXPECT_EQ(nals.back().nal_type, 62u);
      const auto parsed = parse_dv_rpu_nal(nals.back().bytes);
      EXPECT_TRUE(parsed.valid);
      EXPECT_TRUE(parsed.crc_ok);
      EXPECT_EQ(parsed.bl_full_range, 0u);
      EXPECT_EQ(parsed.l6_max_mastering, 1000u);
    }

    const auto dec = decode_hevc_packets(pkts);
    EXPECT_EQ(dec.errors, 0);
    EXPECT_EQ(dec.frames, kFrames);
    EXPECT_EQ(dec.range, AVCOL_RANGE_MPEG);
  }

  // (5) Hardware HEVC 4:4:4 10-bit & 8-bit (runs if host Apple Silicon chip supports Main444 profiles)
  {
    video::config_t cfg10 {kW, kH, 60, 6000, 20000, 1, 1, 2, 1, 1, 1, 0};
    auto dev10 = std::make_unique<platf::vt_encode_device_t>();
    dev10->colorspace = {video::colorspace_e::bt2020, false, 10};
    if (auto probe = video::make_vt_encode_session(nullptr, video::videotoolbox, cfg10, kW, kH, std::move(dev10), &hdr)) {
      probe.reset();
      auto pkts10 = run_session(cfg10, {video::colorspace_e::bt2020, false, 10}, kCVPixelFormatType_444YpCbCr10BiPlanarVideoRange);
      ASSERT_EQ(pkts10.size(), static_cast<std::size_t>(kFrames));
      const auto dec10 = decode_hevc_packets(pkts10);
      EXPECT_EQ(dec10.errors, 0);
      EXPECT_EQ(dec10.frames, kFrames);
      EXPECT_EQ(dec10.pix_fmt, AV_PIX_FMT_YUV444P10);

      video::config_t cfg8 {kW, kH, 60, 6000, 15000, 1, 1, 2, 1, 0, 1, 0};
      auto pkts8 = run_session(cfg8, {video::colorspace_e::rec709, false, 8}, kCVPixelFormatType_444YpCbCr8BiPlanarVideoRange);
      ASSERT_EQ(pkts8.size(), static_cast<std::size_t>(kFrames));
      const auto dec8 = decode_hevc_packets(pkts8);
      EXPECT_EQ(dec8.errors, 0);
      EXPECT_EQ(dec8.frames, kFrames);
      EXPECT_EQ(dec8.pix_fmt, AV_PIX_FMT_YUV444P);
    }
  }
}

#endif  // __APPLE__
