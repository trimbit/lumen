/**
 * @file tests/unit/platform/macos/test_vt_encoder.cpp
 * @brief Unit tests, FFmpeg bitstream decode roundtrips, and zero-lag-ratchet stress tests
 *        for the native macOS VTCompressionSession encoder.
 */
#ifdef __APPLE__

  #include "../../../tests_common.h"

  #include "src/cbs.h"
  #include "src/platform/common.h"
  #include "src/platform/macos/hdr_capture.h"
  #include "src/platform/macos/vt_encoder.h"
  #include "src/video.h"

  extern "C" {
  #include <libavcodec/avcodec.h>
  #include <libavutil/imgutils.h>
  #include <libavutil/pixfmt.h>
  }

  #include <CoreGraphics/CoreGraphics.h>
  #include <CoreMedia/CoreMedia.h>
  #include <CoreVideo/CoreVideo.h>

  #include <algorithm>
  #include <array>
  #include <atomic>
  #include <chrono>
  #include <cmath>
  #include <cstdint>
  #include <cstring>
  #include <iomanip>
  #include <iostream>
  #include <memory>
  #include <mutex>
  #include <numeric>
  #include <thread>
  #include <utility>
  #include <vector>

namespace {

  struct pixel_buffer_guard_t {
    CVPixelBufferRef pb {nullptr};

    pixel_buffer_guard_t() = default;
    explicit pixel_buffer_guard_t(CVPixelBufferRef buf):
        pb(buf) {}
    ~pixel_buffer_guard_t() {
      if (pb) {
        CVPixelBufferRelease(pb);
      }
    }
    pixel_buffer_guard_t(const pixel_buffer_guard_t &) = delete;
    pixel_buffer_guard_t &operator=(const pixel_buffer_guard_t &) = delete;
    pixel_buffer_guard_t(pixel_buffer_guard_t &&other) noexcept:
        pb(std::exchange(other.pb, nullptr)) {}
    pixel_buffer_guard_t &operator=(pixel_buffer_guard_t &&other) noexcept {
      if (this != &other) {
        if (pb) {
          CVPixelBufferRelease(pb);
        }
        pb = std::exchange(other.pb, nullptr);
      }
      return *this;
    }
  };

  pixel_buffer_guard_t make_iosurface_pixel_buffer(int width, int height, OSType format) {
    auto *empty = CFDictionaryCreate(
      kCFAllocatorDefault,
      nullptr,
      nullptr,
      0,
      &kCFTypeDictionaryKeyCallBacks,
      &kCFTypeDictionaryValueCallBacks
    );
    const void *keys[] = {kCVPixelBufferIOSurfacePropertiesKey};
    const void *values[] = {empty};
    auto *attrs = CFDictionaryCreate(
      kCFAllocatorDefault,
      keys,
      values,
      1,
      &kCFTypeDictionaryKeyCallBacks,
      &kCFTypeDictionaryValueCallBacks
    );

    CVPixelBufferRef pb = nullptr;
    const CVReturn ret = CVPixelBufferCreate(kCFAllocatorDefault, width, height, format, attrs, &pb);
    CFRelease(attrs);
    CFRelease(empty);
    if (ret != kCVReturnSuccess) {
      return {};
    }
    return pixel_buffer_guard_t {pb};
  }

  // Deterministic high-entropy moving pattern so VideoToolbox actually spends bitrate
  // and produces non-trivial inter-predicted P-frames.
  void fill_nv12_pattern(CVPixelBufferRef pb, int frame_idx, bool high_entropy = false) {
    ASSERT_EQ(CVPixelBufferLockBaseAddress(pb, 0), kCVReturnSuccess);
    auto *y_plane = static_cast<std::uint8_t *>(CVPixelBufferGetBaseAddressOfPlane(pb, 0));
    const std::size_t y_stride = CVPixelBufferGetBytesPerRowOfPlane(pb, 0);
    const std::size_t y_h = CVPixelBufferGetHeightOfPlane(pb, 0);
    const std::size_t y_w = CVPixelBufferGetWidthOfPlane(pb, 0);

    if (y_plane) {
      if (high_entropy) {
        std::uint32_t state = 0x9E3779B9u ^ static_cast<std::uint32_t>(frame_idx * 2654435761u);
        for (std::size_t row = 0; row < y_h; ++row) {
          std::uint8_t *dst = y_plane + row * y_stride;
          for (std::size_t col = 0; col < y_w; col += 4) {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            const std::uint8_t v0 = static_cast<std::uint8_t>(16u + (state & 0xDFu));
            const std::uint8_t v1 = static_cast<std::uint8_t>(16u + ((state >> 8) & 0xDFu));
            const std::uint8_t v2 = static_cast<std::uint8_t>(16u + ((state >> 16) & 0xDFu));
            const std::uint8_t v3 = static_cast<std::uint8_t>(16u + ((state >> 24) & 0xDFu));
            dst[col] = v0;
            if (col + 1 < y_w) {
              dst[col + 1] = v1;
            }
            if (col + 2 < y_w) {
              dst[col + 2] = v2;
            }
            if (col + 3 < y_w) {
              dst[col + 3] = v3;
            }
          }
        }
      } else {
        const std::size_t bar_x = (static_cast<std::size_t>(frame_idx) * 37u) % (y_w > 64 ? y_w - 64 : 1);
        for (std::size_t row = 0; row < y_h; ++row) {
          std::uint8_t *dst = y_plane + row * y_stride;
          const std::uint8_t base_luma = static_cast<std::uint8_t>(24u + ((row + static_cast<std::size_t>(frame_idx) * 9u) % 180u));
          std::memset(dst, base_luma, y_w);
          const std::size_t bar_w = std::min<std::size_t>(64, y_w - bar_x);
          std::memset(dst + bar_x, static_cast<std::uint8_t>(220u - (frame_idx * 5) % 80), bar_w);
        }
      }
    }

    auto *uv_plane = static_cast<std::uint8_t *>(CVPixelBufferGetBaseAddressOfPlane(pb, 1));
    const std::size_t uv_stride = CVPixelBufferGetBytesPerRowOfPlane(pb, 1);
    const std::size_t uv_h = CVPixelBufferGetHeightOfPlane(pb, 1);
    if (uv_plane) {
      const std::uint8_t chroma = static_cast<std::uint8_t>(0x60u + ((frame_idx * 7) & 0x3Fu));
      std::memset(uv_plane, chroma, uv_stride * uv_h);
    }

    CVPixelBufferUnlockBaseAddress(pb, 0);
  }

  void fill_p010_pattern(CVPixelBufferRef pb, int frame_idx) {
    ASSERT_EQ(CVPixelBufferLockBaseAddress(pb, 0), kCVReturnSuccess);
    auto *y_plane = static_cast<std::uint8_t *>(CVPixelBufferGetBaseAddressOfPlane(pb, 0));
    const std::size_t y_stride = CVPixelBufferGetBytesPerRowOfPlane(pb, 0);
    const std::size_t y_h = CVPixelBufferGetHeightOfPlane(pb, 0);
    const std::size_t y_w = CVPixelBufferGetWidthOfPlane(pb, 0);

    if (y_plane) {
      for (std::size_t row = 0; row < y_h; ++row) {
        auto *dst = reinterpret_cast<std::uint16_t *>(y_plane + row * y_stride);
        // 10-bit PQ code value stored in upper 10 bits of uint16 (P010 / x420 layout)
        const std::uint16_t code10 = static_cast<std::uint16_t>(128u + ((row + static_cast<std::size_t>(frame_idx) * 19u) % 700u));
        const std::uint16_t sample = static_cast<std::uint16_t>(code10 << 6);
        std::fill(dst, dst + y_w, sample);
      }
    }

    auto *uv_plane = static_cast<std::uint8_t *>(CVPixelBufferGetBaseAddressOfPlane(pb, 1));
    const std::size_t uv_stride = CVPixelBufferGetBytesPerRowOfPlane(pb, 1);
    const std::size_t uv_h = CVPixelBufferGetHeightOfPlane(pb, 1);
    const std::size_t uv_w = CVPixelBufferGetWidthOfPlane(pb, 1);
    if (uv_plane) {
      constexpr std::uint16_t neutral_chroma = static_cast<std::uint16_t>(512u << 6);
      for (std::size_t row = 0; row < uv_h; ++row) {
        auto *dst = reinterpret_cast<std::uint16_t *>(uv_plane + row * uv_stride);
        std::fill(dst, dst + uv_w * 2, neutral_chroma);
      }
    }

    CVPixelBufferUnlockBaseAddress(pb, 0);
  }

  std::vector<int> parse_annexb_nal_types(const std::uint8_t *data, std::size_t size, bool is_hevc) {
    std::vector<int> types;
    std::size_t i = 0;
    while (i + 3 < size) {
      std::size_t sc_len = 0;
      if (i + 4 <= size && data[i] == 0x00 && data[i + 1] == 0x00 && data[i + 2] == 0x00 && data[i + 3] == 0x01) {
        sc_len = 4;
      } else if (data[i] == 0x00 && data[i + 1] == 0x00 && data[i + 2] == 0x01) {
        sc_len = 3;
      }
      if (sc_len > 0) {
        const std::size_t nal_pos = i + sc_len;
        if (nal_pos < size) {
          const int nal_type = is_hevc ? ((data[nal_pos] >> 1) & 0x3F) : (data[nal_pos] & 0x1F);
          types.push_back(nal_type);
        }
        i += sc_len;
      } else {
        ++i;
      }
    }
    return types;
  }

  bool has_nal_type(const std::vector<int> &types, int target) {
    return std::find(types.begin(), types.end(), target) != types.end();
  }

  struct decode_summary_t {
    int decoded_frames {0};
    int send_errors {0};
    int receive_errors {0};
    int corrupt_frames {0};
    int width {0};
    int height {0};
    int profile {AV_PROFILE_UNKNOWN};
    AVPixelFormat pix_fmt {AV_PIX_FMT_NONE};
    AVColorPrimaries color_primaries {AVCOL_PRI_UNSPECIFIED};
    AVColorTransferCharacteristic color_trc {AVCOL_TRC_UNSPECIFIED};
    AVColorSpace colorspace {AVCOL_SPC_UNSPECIFIED};
    AVColorRange color_range {AVCOL_RANGE_UNSPECIFIED};
    bool has_non_uniform_luma {false};
  };

  decode_summary_t decode_packets_with_ffmpeg(
    AVCodecID codec_id,
    const std::vector<video::packet_t> &packets,
    std::size_t start_index = 0
  ) {
    decode_summary_t summary {};
    const AVCodec *codec = avcodec_find_decoder(codec_id);
    if (!codec) {
      summary.send_errors = -1;
      return summary;
    }

    AVCodecContext *ctx = avcodec_alloc_context3(codec);
    if (!ctx) {
      summary.send_errors = -1;
      return summary;
    }
    ctx->thread_count = 1;
    if (avcodec_open2(ctx, codec, nullptr) < 0) {
      avcodec_free_context(&ctx);
      summary.send_errors = -1;
      return summary;
    }

    AVPacket *pkt = av_packet_alloc();
    AVFrame *frame = av_frame_alloc();

    auto drain_frames = [&]() {
      while (true) {
        const int r = avcodec_receive_frame(ctx, frame);
        if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) {
          break;
        }
        if (r < 0) {
          ++summary.receive_errors;
          break;
        }
        ++summary.decoded_frames;
        if ((frame->flags & AV_FRAME_FLAG_CORRUPT) != 0) {
          ++summary.corrupt_frames;
        }
        summary.width = frame->width;
        summary.height = frame->height;
        summary.profile = ctx->profile;
        summary.pix_fmt = static_cast<AVPixelFormat>(frame->format);
        summary.color_primaries = frame->color_primaries != AVCOL_PRI_UNSPECIFIED ? frame->color_primaries : ctx->color_primaries;
        summary.color_trc = frame->color_trc != AVCOL_TRC_UNSPECIFIED ? frame->color_trc : ctx->color_trc;
        summary.colorspace = frame->colorspace != AVCOL_SPC_UNSPECIFIED ? frame->colorspace : ctx->colorspace;
        summary.color_range = frame->color_range != AVCOL_RANGE_UNSPECIFIED ? frame->color_range : ctx->color_range;

        if (!summary.has_non_uniform_luma && frame->data[0] && frame->linesize[0] > 0) {
          const std::uint8_t first = frame->data[0][0];
          const int check_rows = std::min(frame->height, 64);
          const int check_cols = std::min(frame->linesize[0], 256);
          for (int row = 0; row < check_rows && !summary.has_non_uniform_luma; ++row) {
            const std::uint8_t *line = frame->data[0] + row * frame->linesize[0];
            for (int col = 0; col < check_cols; ++col) {
              if (line[col] != first) {
                summary.has_non_uniform_luma = true;
                break;
              }
            }
          }
        }
        av_frame_unref(frame);
      }
    };

    for (std::size_t idx = start_index; idx < packets.size(); ++idx) {
      const auto &p = packets[idx];
      if (!p || !p->data() || p->data_size() == 0) {
        ++summary.send_errors;
        continue;
      }
      pkt->data = p->data();
      pkt->size = static_cast<int>(p->data_size());
      pkt->pts = p->frame_index();
      pkt->dts = p->frame_index();
      if (avcodec_send_packet(ctx, pkt) < 0) {
        ++summary.send_errors;
      }
      drain_frames();
    }

    // Flush decoder
    avcodec_send_packet(ctx, nullptr);
    drain_frames();

    av_frame_free(&frame);
    av_packet_free(&pkt);
    avcodec_free_context(&ctx);
    return summary;
  }

  safe::mail_raw_t::queue_t<video::packet_t> make_isolated_packet_queue() {
    auto local_mail = std::make_shared<safe::mail_raw_t>();
    return local_mail->queue<video::packet_t>(mail::video_packets);
  }

  std::vector<video::packet_t> drain_packet_queue(safe::mail_raw_t::queue_t<video::packet_t> &queue) {
    std::vector<video::packet_t> out;
    while (queue->peek()) {
      auto pkt = queue->pop();
      if (pkt) {
        out.push_back(std::move(pkt));
      }
    }
    return out;
  }

  video::config_t make_base_config(int width, int height, int fps, int bitrate_kbps, int video_format, int dynamic_range = 0) {
    video::config_t cfg {};
    cfg.width = width;
    cfg.height = height;
    cfg.framerate = fps;
    cfg.framerateX100 = fps * 100;
    cfg.bitrate = bitrate_kbps;
    cfg.slicesPerFrame = 1;
    cfg.numRefFrames = 1;
    cfg.encoderCscMode = dynamic_range ? 3 : 2;  // BT.2020 or BT.709 limited
    cfg.videoFormat = video_format;
    cfg.dynamicRange = dynamic_range;
    cfg.chromaSamplingType = 0;
    return cfg;
  }

  struct latency_stats_t {
    double avg_ms {0.0};
    double min_ms {0.0};
    double median_ms {0.0};
    double p95_ms {0.0};
    double max_ms {0.0};
  };

  latency_stats_t compute_latency_stats(std::vector<double> samples) {
    latency_stats_t s {};
    if (samples.empty()) {
      return s;
    }
    std::sort(samples.begin(), samples.end());
    s.min_ms = samples.front();
    s.max_ms = samples.back();
    s.avg_ms = std::accumulate(samples.begin(), samples.end(), 0.0) / static_cast<double>(samples.size());
    s.median_ms = samples[samples.size() / 2];
    const std::size_t p95_idx = std::min(samples.size() - 1, static_cast<std::size_t>(std::ceil(samples.size() * 0.95)) - 1);
    s.p95_ms = samples[p95_idx];
    return s;
  }

}  // namespace

// ============================================================================
// 1. Pure Unit Tests for video::vt::* helpers
// ============================================================================

TEST(VtEncoderHelpers, AvccToAnnexBSizes1_2_4AndMultiNalu) {
  // 1-byte length prefix, two NALUs
  {
    const std::vector<std::uint8_t> in {
      0x03, 0x65, 0xAA, 0xBB,
      0x02, 0x41, 0xCC,
    };
    std::vector<std::uint8_t> out;
    ASSERT_TRUE(video::vt::avcc_to_annexb(in.data(), in.size(), 1, out));
    const std::vector<std::uint8_t> expected {
      0x00, 0x00, 0x00, 0x01, 0x65, 0xAA, 0xBB,
      0x00, 0x00, 0x00, 0x01, 0x41, 0xCC,
    };
    EXPECT_EQ(out, expected);
  }

  // 2-byte length prefix including >255 byte NALU (tests big-endian decoding)
  {
    std::vector<std::uint8_t> in;
    const std::size_t big_len = 300;
    in.push_back(static_cast<std::uint8_t>((big_len >> 8) & 0xFFu));
    in.push_back(static_cast<std::uint8_t>(big_len & 0xFFu));
    in.insert(in.end(), big_len, 0x5Au);
    in.push_back(0x00);
    in.push_back(0x02);
    in.push_back(0x06);
    in.push_back(0xFF);

    std::vector<std::uint8_t> out;
    ASSERT_TRUE(video::vt::avcc_to_annexb(in.data(), in.size(), 2, out));
    ASSERT_EQ(out.size(), 4 + big_len + 4 + 2);
    EXPECT_EQ(out[0], 0x00);
    EXPECT_EQ(out[3], 0x01);
    EXPECT_EQ(out[4], 0x5A);
    EXPECT_EQ(out[4 + big_len + 3], 0x01);
    EXPECT_EQ(out[4 + big_len + 4], 0x06);
    EXPECT_EQ(out[4 + big_len + 5], 0xFF);
  }

  // 4-byte length prefix, multi-slice NALU, appending onto pre-existing prefix
  {
    const std::vector<std::uint8_t> in {
      0x00, 0x00, 0x00, 0x02, 0x26, 0x01,
      0x00, 0x00, 0x00, 0x03, 0x26, 0x02, 0x03,
      0x00, 0x00, 0x00, 0x01, 0x4E,
    };
    std::vector<std::uint8_t> out {0xDE, 0xAD};
    ASSERT_TRUE(video::vt::avcc_to_annexb(in.data(), in.size(), 4, out));
    const std::vector<std::uint8_t> expected {
      0xDE, 0xAD,
      0x00, 0x00, 0x00, 0x01, 0x26, 0x01,
      0x00, 0x00, 0x00, 0x01, 0x26, 0x02, 0x03,
      0x00, 0x00, 0x00, 0x01, 0x4E,
    };
    EXPECT_EQ(out, expected);
  }
}

TEST(VtEncoderHelpers, AvccToAnnexBRejectsMalformedAndRestoresOutput) {
  const std::vector<std::uint8_t> sentinel {0x11, 0x22, 0x33};

  // Null / empty
  {
    std::vector<std::uint8_t> out = sentinel;
    EXPECT_FALSE(video::vt::avcc_to_annexb(nullptr, 4, 4, out));
    EXPECT_EQ(out, sentinel);

    const std::uint8_t dummy = 0x01;
    EXPECT_FALSE(video::vt::avcc_to_annexb(&dummy, 0, 4, out));
    EXPECT_EQ(out, sentinel);
  }

  // Invalid nal_length_size values
  for (int bad_len : {-1, 0, 3, 5, 8}) {
    const std::vector<std::uint8_t> in {0x00, 0x00, 0x00, 0x01, 0x65};
    std::vector<std::uint8_t> out = sentinel;
    EXPECT_FALSE(video::vt::avcc_to_annexb(in.data(), in.size(), bad_len, out)) << "bad_len=" << bad_len;
    EXPECT_EQ(out, sentinel);
  }

  // Zero-length NALU
  {
    const std::vector<std::uint8_t> in {0x00, 0x00, 0x00, 0x00};
    std::vector<std::uint8_t> out = sentinel;
    EXPECT_FALSE(video::vt::avcc_to_annexb(in.data(), in.size(), 4, out));
    EXPECT_EQ(out, sentinel);
  }

  // Truncated length prefix (only 2 bytes left for 4-byte length)
  {
    const std::vector<std::uint8_t> in {0x00, 0x00, 0x00, 0x01, 0x65, 0x00, 0x00};
    std::vector<std::uint8_t> out = sentinel;
    EXPECT_FALSE(video::vt::avcc_to_annexb(in.data(), in.size(), 4, out));
    EXPECT_EQ(out, sentinel);
  }

  // Out-of-bounds NALU size on second NALU (must roll back first NALU too!)
  {
    const std::vector<std::uint8_t> in {
      0x00, 0x00, 0x00, 0x02, 0x65, 0xAA,
      0x00, 0x00, 0x00, 0x10, 0x41, 0xBB,
    };
    std::vector<std::uint8_t> out = sentinel;
    EXPECT_FALSE(video::vt::avcc_to_annexb(in.data(), in.size(), 4, out));
    EXPECT_EQ(out, sentinel);
  }
}

TEST(VtEncoderHelpers, SerializeParamSetsAnnexB) {
  const std::array<std::uint8_t, 3> vps {0x40, 0x01, 0x0C};
  const std::array<std::uint8_t, 4> sps {0x42, 0x01, 0x01, 0x01};
  const std::array<std::uint8_t, 2> pps {0x44, 0x01};

  std::vector<std::uint8_t> out {0xFE};
  ASSERT_TRUE(video::vt::serialize_param_sets_annexb(
    {
      {vps.data(), vps.size()},
      {sps.data(), sps.size()},
      {pps.data(), pps.size()},
    },
    out
  ));

  const std::vector<std::uint8_t> expected {
    0xFE,
    0x00, 0x00, 0x00, 0x01, 0x40, 0x01, 0x0C,
    0x00, 0x00, 0x00, 0x01, 0x42, 0x01, 0x01, 0x01,
    0x00, 0x00, 0x00, 0x01, 0x44, 0x01,
  };
  EXPECT_EQ(out, expected);

  // Reject empty list, null pointer, or zero-length entry and restore out
  const std::vector<std::uint8_t> before = out;
  EXPECT_FALSE(video::vt::serialize_param_sets_annexb({}, out));
  EXPECT_EQ(out, before);

  EXPECT_FALSE(video::vt::serialize_param_sets_annexb({{vps.data(), vps.size()}, {nullptr, 2}}, out));
  EXPECT_EQ(out, before);

  EXPECT_FALSE(video::vt::serialize_param_sets_annexb({{vps.data(), vps.size()}, {pps.data(), 0}}, out));
  EXPECT_EQ(out, before);
}

TEST(VtEncoderHelpers, ExtractParamSetsAnnexBFromFormatDescription) {
  // Null format description fails cleanly
  {
    std::vector<std::uint8_t> out;
    int nal_len = -1;
    EXPECT_FALSE(video::vt::extract_param_sets_annexb(nullptr, false, out, &nal_len));
    EXPECT_TRUE(out.empty());
  }

  // Real H.264 CMFormatDescriptionRef with nal_length_size = 4
  {
    // Minimal valid H.264 Baseline SPS & PPS bytes accepted by CoreMedia
    const std::uint8_t sps[] = {0x67, 0x42, 0xE0, 0x1E, 0xDA, 0x05, 0x07, 0xC4};
    const std::uint8_t pps[] = {0x68, 0xCE, 0x3C, 0x80};
    const std::uint8_t *ptrs[2] = {sps, pps};
    const std::size_t sizes[2] = {sizeof(sps), sizeof(pps)};

    CMFormatDescriptionRef fmt = nullptr;
    ASSERT_EQ(CMVideoFormatDescriptionCreateFromH264ParameterSets(kCFAllocatorDefault, 2, ptrs, sizes, 4, &fmt), noErr);
    ASSERT_NE(fmt, nullptr);

    std::vector<std::uint8_t> out;
    int nal_len = 0;
    EXPECT_TRUE(video::vt::extract_param_sets_annexb(fmt, false, out, &nal_len));
    EXPECT_EQ(nal_len, 4);

    std::vector<std::uint8_t> expected;
    ASSERT_TRUE(video::vt::serialize_param_sets_annexb({{sps, sizeof(sps)}, {pps, sizeof(pps)}}, expected));
    EXPECT_EQ(out, expected);

    CFRelease(fmt);
  }

  // Real H.264 CMFormatDescriptionRef with nal_length_size = 2
  {
    const std::uint8_t sps[] = {0x67, 0x42, 0xE0, 0x1E, 0xDA, 0x05, 0x07, 0xC4};
    const std::uint8_t pps[] = {0x68, 0xCE, 0x3C, 0x80};
    const std::uint8_t *ptrs[2] = {sps, pps};
    const std::size_t sizes[2] = {sizeof(sps), sizeof(pps)};

    CMFormatDescriptionRef fmt = nullptr;
    ASSERT_EQ(CMVideoFormatDescriptionCreateFromH264ParameterSets(kCFAllocatorDefault, 2, ptrs, sizes, 2, &fmt), noErr);
    ASSERT_NE(fmt, nullptr);

    std::vector<std::uint8_t> out;
    int nal_len = 0;
    EXPECT_TRUE(video::vt::extract_param_sets_annexb(fmt, false, out, &nal_len));
    EXPECT_EQ(nal_len, 2);
    CFRelease(fmt);
  }
}

TEST(VtEncoderHelpers, PackHdr10MdcvAndClli) {
  SS_HDR_METADATA meta {};
  // SS_HDR_METADATA uses RGB order: [0]=Red, [1]=Green, [2]=Blue
  platf::macos_hdr::scale_chromaticity(platf::macos_hdr::kBt2020RedX, platf::macos_hdr::kBt2020RedY, meta.displayPrimaries[0].x, meta.displayPrimaries[0].y);
  platf::macos_hdr::scale_chromaticity(platf::macos_hdr::kBt2020GreenX, platf::macos_hdr::kBt2020GreenY, meta.displayPrimaries[1].x, meta.displayPrimaries[1].y);
  platf::macos_hdr::scale_chromaticity(platf::macos_hdr::kBt2020BlueX, platf::macos_hdr::kBt2020BlueY, meta.displayPrimaries[2].x, meta.displayPrimaries[2].y);
  platf::macos_hdr::scale_chromaticity(platf::macos_hdr::kWhitePointX, platf::macos_hdr::kWhitePointY, meta.whitePoint.x, meta.whitePoint.y);
  meta.maxDisplayLuminance = 1000;  // nits -> 10,000,000 (0x00989680)
  meta.minDisplayLuminance = 50;  // 0.005 nits -> 50 (0x00000032)
  meta.maxContentLightLevel = 1000;  // 0x03E8
  meta.maxFrameAverageLightLevel = 400;  // 0x0190

  const auto mdcv = video::vt::pack_hdr10_mdcv(meta);
  ASSERT_TRUE(mdcv.has_value());

  // Expected 24B big-endian layout in G, B, R order:
  // G=(8500=0x2134, 39850=0x9BAA), B=(6550=0x1996, 2300=0x08FC), R=(35400=0x8A48, 14600=0x3908)
  // W=(15635=0x3D13, 16450=0x4042), maxLum=0x00989680, minLum=0x00000032
  const std::array<std::uint8_t, 24> expected_mdcv {
    0x21, 0x34, 0x9B, 0xAA,  // Green (x, y)
    0x19, 0x96, 0x08, 0xFC,  // Blue (x, y)
    0x8A, 0x48, 0x39, 0x08,  // Red (x, y)
    0x3D, 0x13, 0x40, 0x42,  // White (x, y)
    0x00, 0x98, 0x96, 0x80,  // Max luminance (1000 * 10000)
    0x00, 0x00, 0x00, 0x32,  // Min luminance (50 * 0.0001)
  };
  EXPECT_EQ(*mdcv, expected_mdcv);

  const auto clli = video::vt::pack_hdr10_clli(meta);
  ASSERT_TRUE(clli.has_value());
  const std::array<std::uint8_t, 4> expected_clli {0x03, 0xE8, 0x01, 0x90};
  EXPECT_EQ(*clli, expected_clli);

  // Missing primary or maxDisplayLuminance suppresses MDCV
  SS_HDR_METADATA no_primaries = meta;
  no_primaries.displayPrimaries[0].x = 0;
  EXPECT_FALSE(video::vt::pack_hdr10_mdcv(no_primaries).has_value());

  SS_HDR_METADATA no_max_lum = meta;
  no_max_lum.maxDisplayLuminance = 0;
  EXPECT_FALSE(video::vt::pack_hdr10_mdcv(no_max_lum).has_value());

  // Zero CLL & FALL suppresses CLLI; single non-zero still emits
  SS_HDR_METADATA cll_only = meta;
  cll_only.maxFrameAverageLightLevel = 0;
  ASSERT_TRUE(video::vt::pack_hdr10_clli(cll_only).has_value());
  EXPECT_EQ(*video::vt::pack_hdr10_clli(cll_only), (std::array<std::uint8_t, 4> {0x03, 0xE8, 0x00, 0x00}));

  SS_HDR_METADATA no_clli = meta;
  no_clli.maxContentLightLevel = 0;
  no_clli.maxFrameAverageLightLevel = 0;
  EXPECT_FALSE(video::vt::pack_hdr10_clli(no_clli).has_value());
}

TEST(VtEncoderHelpers, PatchNalInPlace) {
  // Same-size replacement
  {
    std::vector<std::uint8_t> buf {0x00, 0x00, 0x00, 0x01, 0x67, 0xAA, 0xBB, 0x00, 0x00, 0x00, 0x01, 0x68};
    const std::array<std::uint8_t, 3> old_nal {0x67, 0xAA, 0xBB};
    const std::array<std::uint8_t, 3> new_nal {0x67, 0x11, 0x22};
    EXPECT_TRUE(video::vt::patch_nal_in_place(buf, old_nal.data(), old_nal.size(), new_nal.data(), new_nal.size()));
    EXPECT_EQ(buf, (std::vector<std::uint8_t> {0x00, 0x00, 0x00, 0x01, 0x67, 0x11, 0x22, 0x00, 0x00, 0x00, 0x01, 0x68}));
  }

  // Larger replacement
  {
    std::vector<std::uint8_t> buf {0x00, 0x00, 0x00, 0x01, 0x67, 0xAA, 0x00, 0x00, 0x00, 0x01, 0x68};
    const std::array<std::uint8_t, 2> old_nal {0x67, 0xAA};
    const std::array<std::uint8_t, 4> new_nal {0x67, 0x11, 0x22, 0x33};
    EXPECT_TRUE(video::vt::patch_nal_in_place(buf, old_nal.data(), old_nal.size(), new_nal.data(), new_nal.size()));
    EXPECT_EQ(buf, (std::vector<std::uint8_t> {0x00, 0x00, 0x00, 0x01, 0x67, 0x11, 0x22, 0x33, 0x00, 0x00, 0x00, 0x01, 0x68}));
  }

  // Smaller replacement
  {
    std::vector<std::uint8_t> buf {0x00, 0x00, 0x00, 0x01, 0x67, 0x11, 0x22, 0x33, 0x00, 0x00, 0x00, 0x01, 0x68};
    const std::array<std::uint8_t, 4> old_nal {0x67, 0x11, 0x22, 0x33};
    const std::array<std::uint8_t, 2> new_nal {0x67, 0x99};
    EXPECT_TRUE(video::vt::patch_nal_in_place(buf, old_nal.data(), old_nal.size(), new_nal.data(), new_nal.size()));
    EXPECT_EQ(buf, (std::vector<std::uint8_t> {0x00, 0x00, 0x00, 0x01, 0x67, 0x99, 0x00, 0x00, 0x00, 0x01, 0x68}));
  }

  // Not found / invalid inputs leave buffer unchanged
  {
    const std::vector<std::uint8_t> orig {0x01, 0x02, 0x03};
    std::vector<std::uint8_t> buf = orig;
    const std::array<std::uint8_t, 2> missing {0x09, 0x0A};
    const std::array<std::uint8_t, 2> repl {0x0B, 0x0C};
    EXPECT_FALSE(video::vt::patch_nal_in_place(buf, missing.data(), missing.size(), repl.data(), repl.size()));
    EXPECT_FALSE(video::vt::patch_nal_in_place(buf, nullptr, 2, repl.data(), repl.size()));
    EXPECT_FALSE(video::vt::patch_nal_in_place(buf, missing.data(), 0, repl.data(), repl.size()));
    EXPECT_EQ(buf, orig);
  }
}

TEST(VtEncoderHelpers, ResolveRefBufferCountAndClampBitrate) {
  EXPECT_EQ(video::vt::resolve_ref_buffer_count(0, 0), 2);
  EXPECT_EQ(video::vt::resolve_ref_buffer_count(0, 1), 2);
  EXPECT_EQ(video::vt::resolve_ref_buffer_count(0, 2), 2);
  EXPECT_EQ(video::vt::resolve_ref_buffer_count(0, 5), 5);

  EXPECT_EQ(video::vt::resolve_ref_buffer_count(1, 0), 1);
  EXPECT_EQ(video::vt::resolve_ref_buffer_count(1, 1), 1);
  EXPECT_EQ(video::vt::resolve_ref_buffer_count(1, 4), 4);

  EXPECT_EQ(video::vt::clamp_bitrate_kbps(500), 1000);
  EXPECT_EQ(video::vt::clamp_bitrate_kbps(25000), 25000);
  EXPECT_EQ(video::vt::clamp_bitrate_kbps(999999), 800000);
  EXPECT_EQ(video::vt::clamp_bitrate_kbps(50000, 20000), 20000);
  EXPECT_EQ(video::vt::clamp_bitrate_kbps(50000, 500), 1000);
}

// ============================================================================
// 2. Live Apple Silicon VTCompressionSession + FFmpeg Decode Roundtrips
// ============================================================================

TEST(VtEncoderLive, UnsupportedAv1ReturnsNullptr) {
  auto cfg = make_base_config(1920, 1080, 60, 10000, 2, 0);
  auto device = std::make_unique<platf::vt_encode_device_t>();
  device->colorspace = {video::colorspace_e::rec709, false, 8};

  auto session = video::make_vt_encode_session(nullptr, video::videotoolbox, cfg, cfg.width, cfg.height, std::move(device));
  EXPECT_EQ(session, nullptr);
}

TEST(VtEncoderLive, H264SdrEncodeAndFfmpegDecodeRoundtrip) {
  constexpr int kWidth = 1920;
  constexpr int kHeight = 1080;
  constexpr int kFrames = 15;

  // Test both native VUI pass-through and CBS VUI-patching path (VUI_PARAMETERS = false)
  for (bool force_vui_patch : {false, true}) {
    SCOPED_TRACE(force_vui_patch ? "cbs_vui_patched" : "native_vui");

    auto cfg = make_base_config(kWidth, kHeight, 60, 15000, 0, 0);
    video::encoder_t encoder_cfg {"vt_h264_test", {}, {}, {}, {}, video::PARALLEL_ENCODING};
    encoder_cfg.h264[video::encoder_t::VUI_PARAMETERS] = !force_vui_patch;

    auto device = std::make_unique<platf::vt_encode_device_t>();
    device->colorspace = {video::colorspace_e::rec709, false, 8};

    auto session = video::make_vt_encode_session(nullptr, encoder_cfg, cfg, kWidth, kHeight, std::move(device));
    ASSERT_NE(session, nullptr);

    std::vector<pixel_buffer_guard_t> pool;
    for (int i = 0; i < video::vt::kMaxInFlight + 2; ++i) {
      pool.push_back(make_iosurface_pixel_buffer(kWidth, kHeight, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange));
      ASSERT_NE(pool.back().pb, nullptr);
    }

    auto queue = make_isolated_packet_queue();
    for (int i = 0; i < kFrames; ++i) {
      auto &buf = pool[static_cast<std::size_t>(i) % pool.size()];
      fill_nv12_pattern(buf.pb, i);
      if (i == 0) {
        session->request_idr_frame();
      } else {
        session->request_normal_frame();
      }
      ASSERT_EQ(session->encode_pixel_buffer(buf.pb, i + 1, queue), 0);
    }
    ASSERT_EQ(session->flush(), 0);

    auto packets = drain_packet_queue(queue);
    ASSERT_EQ(packets.size(), static_cast<std::size_t>(kFrames));

    // Verify IDR parameter sets (SPS=7, PPS=8, IDR=5) and CBS SPS validation
    EXPECT_TRUE(packets[0]->is_idr());
    const auto idr_nals = parse_annexb_nal_types(packets[0]->data(), packets[0]->data_size(), false);
    EXPECT_TRUE(has_nal_type(idr_nals, 7)) << "Missing H.264 SPS on IDR";
    EXPECT_TRUE(has_nal_type(idr_nals, 8)) << "Missing H.264 PPS on IDR";
    EXPECT_TRUE(has_nal_type(idr_nals, 5)) << "Missing H.264 IDR slice";
    EXPECT_TRUE(cbs::validate_sps(packets[0]->data(), packets[0]->data_size(), AV_CODEC_ID_H264));

    int p_frames = 0;
    for (std::size_t i = 1; i < packets.size(); ++i) {
      if (!packets[i]->is_idr()) {
        ++p_frames;
      }
    }
    EXPECT_GT(p_frames, 0);

    // FFmpeg decode roundtrip
    const auto decoded = decode_packets_with_ffmpeg(AV_CODEC_ID_H264, packets);
    EXPECT_EQ(decoded.send_errors, 0);
    EXPECT_EQ(decoded.receive_errors, 0);
    EXPECT_EQ(decoded.decoded_frames, kFrames);
    EXPECT_EQ(decoded.width, kWidth);
    EXPECT_EQ(decoded.height, kHeight);
    EXPECT_TRUE(decoded.has_non_uniform_luma);
  }
}

TEST(VtEncoderLive, HevcSdrEncodeAndFfmpegDecodeRoundtrip) {
  constexpr int kWidth = 1920;
  constexpr int kHeight = 1080;
  constexpr int kFrames = 15;

  for (bool force_vui_patch : {false, true}) {
    SCOPED_TRACE(force_vui_patch ? "cbs_vui_patched" : "native_vui");

    auto cfg = make_base_config(kWidth, kHeight, 60, 15000, 1, 0);
    video::encoder_t encoder_cfg {"vt_hevc_test", {}, {}, {}, {}, video::PARALLEL_ENCODING};
    encoder_cfg.hevc[video::encoder_t::VUI_PARAMETERS] = !force_vui_patch;

    auto device = std::make_unique<platf::vt_encode_device_t>();
    device->colorspace = {video::colorspace_e::rec709, false, 8};

    auto session = video::make_vt_encode_session(nullptr, encoder_cfg, cfg, kWidth, kHeight, std::move(device));
    ASSERT_NE(session, nullptr);

    std::vector<pixel_buffer_guard_t> pool;
    for (int i = 0; i < video::vt::kMaxInFlight + 2; ++i) {
      pool.push_back(make_iosurface_pixel_buffer(kWidth, kHeight, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange));
      ASSERT_NE(pool.back().pb, nullptr);
    }

    auto queue = make_isolated_packet_queue();
    for (int i = 0; i < kFrames; ++i) {
      auto &buf = pool[static_cast<std::size_t>(i) % pool.size()];
      fill_nv12_pattern(buf.pb, i);
      if (i == 0) {
        session->request_idr_frame();
      } else {
        session->request_normal_frame();
      }
      ASSERT_EQ(session->encode_pixel_buffer(buf.pb, i + 1, queue), 0);
    }
    ASSERT_EQ(session->flush(), 0);

    auto packets = drain_packet_queue(queue);
    ASSERT_EQ(packets.size(), static_cast<std::size_t>(kFrames));

    // Verify HEVC VPS(32), SPS(33), PPS(34) and IRAP (19/20/21) on IDR
    EXPECT_TRUE(packets[0]->is_idr());
    const auto idr_nals = parse_annexb_nal_types(packets[0]->data(), packets[0]->data_size(), true);
    EXPECT_TRUE(has_nal_type(idr_nals, 32)) << "Missing HEVC VPS on IDR";
    EXPECT_TRUE(has_nal_type(idr_nals, 33)) << "Missing HEVC SPS on IDR";
    EXPECT_TRUE(has_nal_type(idr_nals, 34)) << "Missing HEVC PPS on IDR";
    EXPECT_TRUE(has_nal_type(idr_nals, 19) || has_nal_type(idr_nals, 20) || has_nal_type(idr_nals, 21))
      << "Missing HEVC IRAP slice on IDR";
    EXPECT_TRUE(cbs::validate_sps(packets[0]->data(), packets[0]->data_size(), AV_CODEC_ID_HEVC));

    int p_frames = 0;
    for (std::size_t i = 1; i < packets.size(); ++i) {
      if (!packets[i]->is_idr()) {
        ++p_frames;
      }
    }
    EXPECT_GT(p_frames, 0);

    const auto decoded = decode_packets_with_ffmpeg(AV_CODEC_ID_HEVC, packets);
    EXPECT_EQ(decoded.send_errors, 0);
    EXPECT_EQ(decoded.receive_errors, 0);
    EXPECT_EQ(decoded.decoded_frames, kFrames);
    EXPECT_EQ(decoded.width, kWidth);
    EXPECT_EQ(decoded.height, kHeight);
    EXPECT_TRUE(decoded.has_non_uniform_luma);
  }
}

TEST(VtEncoderLive, HevcHdr10EncodeAndFfmpegDecodeRoundtrip) {
  constexpr int kWidth = 1920;
  constexpr int kHeight = 1080;
  constexpr int kFrames = 10;

  auto cfg = make_base_config(kWidth, kHeight, 60, 20000, 1, 1);
  auto device = std::make_unique<platf::vt_encode_device_t>();
  device->colorspace = {video::colorspace_e::bt2020, false, 10};

  SS_HDR_METADATA hdr {};
  platf::macos_hdr::scale_chromaticity(platf::macos_hdr::kBt2020RedX, platf::macos_hdr::kBt2020RedY, hdr.displayPrimaries[0].x, hdr.displayPrimaries[0].y);
  platf::macos_hdr::scale_chromaticity(platf::macos_hdr::kBt2020GreenX, platf::macos_hdr::kBt2020GreenY, hdr.displayPrimaries[1].x, hdr.displayPrimaries[1].y);
  platf::macos_hdr::scale_chromaticity(platf::macos_hdr::kBt2020BlueX, platf::macos_hdr::kBt2020BlueY, hdr.displayPrimaries[2].x, hdr.displayPrimaries[2].y);
  platf::macos_hdr::scale_chromaticity(platf::macos_hdr::kWhitePointX, platf::macos_hdr::kWhitePointY, hdr.whitePoint.x, hdr.whitePoint.y);
  hdr.maxDisplayLuminance = 1000;
  hdr.minDisplayLuminance = 50;
  hdr.maxContentLightLevel = 800;
  hdr.maxFrameAverageLightLevel = 200;

  auto session = video::make_vt_encode_session(nullptr, video::videotoolbox, cfg, kWidth, kHeight, std::move(device), &hdr);
  ASSERT_NE(session, nullptr);

  std::vector<pixel_buffer_guard_t> pool;
  for (int i = 0; i < video::vt::kMaxInFlight + 2; ++i) {
    pool.push_back(make_iosurface_pixel_buffer(kWidth, kHeight, kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange));
    ASSERT_NE(pool.back().pb, nullptr);
  }

  auto queue = make_isolated_packet_queue();
  for (int i = 0; i < kFrames; ++i) {
    auto &buf = pool[static_cast<std::size_t>(i) % pool.size()];
    fill_p010_pattern(buf.pb, i);
    if (i == 0) {
      session->request_idr_frame();
    } else {
      session->request_normal_frame();
    }
    ASSERT_EQ(session->encode_pixel_buffer(buf.pb, i + 1, queue), 0);
  }
  ASSERT_EQ(session->flush(), 0);

  auto packets = drain_packet_queue(queue);
  ASSERT_EQ(packets.size(), static_cast<std::size_t>(kFrames));
  EXPECT_TRUE(packets[0]->is_idr());
  EXPECT_TRUE(cbs::validate_sps(packets[0]->data(), packets[0]->data_size(), AV_CODEC_ID_HEVC));

  const auto decoded = decode_packets_with_ffmpeg(AV_CODEC_ID_HEVC, packets);
  EXPECT_EQ(decoded.send_errors, 0);
  EXPECT_EQ(decoded.receive_errors, 0);
  EXPECT_EQ(decoded.decoded_frames, kFrames);
  EXPECT_EQ(decoded.width, kWidth);
  EXPECT_EQ(decoded.height, kHeight);
  EXPECT_EQ(decoded.profile, AV_PROFILE_HEVC_MAIN_10);
  EXPECT_EQ(decoded.pix_fmt, AV_PIX_FMT_YUV420P10);
  EXPECT_EQ(decoded.color_primaries, AVCOL_PRI_BT2020);
  EXPECT_EQ(decoded.color_trc, AVCOL_TRC_SMPTE2084);
  EXPECT_EQ(decoded.colorspace, AVCOL_SPC_BT2020_NCL);
}

TEST(VtEncoderLive, IdrOnDemandClearsPendingAndIncludesParamSets) {
  constexpr int kWidth = 1280;
  constexpr int kHeight = 720;
  constexpr int kFrames = 20;
  constexpr int kMidIdrIndex = 11;  // 0-based index => frame 12

  auto cfg = make_base_config(kWidth, kHeight, 60, 10000, 1, 0);
  auto device = std::make_unique<platf::vt_encode_device_t>();
  device->colorspace = {video::colorspace_e::rec709, false, 8};

  auto session = video::make_vt_encode_session(nullptr, video::videotoolbox, cfg, kWidth, kHeight, std::move(device));
  ASSERT_NE(session, nullptr);

  std::vector<pixel_buffer_guard_t> pool;
  for (int i = 0; i < video::vt::kMaxInFlight + 2; ++i) {
    pool.push_back(make_iosurface_pixel_buffer(kWidth, kHeight, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange));
    ASSERT_NE(pool.back().pb, nullptr);
  }

  auto queue = make_isolated_packet_queue();
  for (int i = 0; i < kFrames; ++i) {
    auto &buf = pool[static_cast<std::size_t>(i) % pool.size()];
    fill_nv12_pattern(buf.pb, i);

    if (i == 0 || i == kMidIdrIndex) {
      session->request_idr_frame();
      EXPECT_TRUE(session->is_idr_pending());
    } else {
      session->request_normal_frame();
    }

    ASSERT_EQ(session->encode_pixel_buffer(buf.pb, i + 1, queue), 0);

    if (i == 0 || i == kMidIdrIndex) {
      ASSERT_EQ(session->flush(), 0);
      EXPECT_FALSE(session->is_idr_pending()) << "on_idr_completed() should clear pending state on IDR frame " << (i + 1);
    }
  }
  ASSERT_EQ(session->flush(), 0);

  auto packets = drain_packet_queue(queue);
  ASSERT_EQ(packets.size(), static_cast<std::size_t>(kFrames));

  EXPECT_TRUE(packets[0]->is_idr());
  EXPECT_TRUE(packets[kMidIdrIndex]->is_idr());

  // Both IDRs must carry VPS + SPS + PPS
  for (int idx : {0, kMidIdrIndex}) {
    const auto nals = parse_annexb_nal_types(packets[static_cast<std::size_t>(idx)]->data(), packets[static_cast<std::size_t>(idx)]->data_size(), true);
    EXPECT_TRUE(has_nal_type(nals, 32)) << "Missing VPS at packet " << idx;
    EXPECT_TRUE(has_nal_type(nals, 33)) << "Missing SPS at packet " << idx;
    EXPECT_TRUE(has_nal_type(nals, 34)) << "Missing PPS at packet " << idx;
  }

  // Frames between the two IDRs should be P-frames
  int non_idr_between = 0;
  for (int i = 1; i < kMidIdrIndex; ++i) {
    if (!packets[static_cast<std::size_t>(i)]->is_idr()) {
      ++non_idr_between;
    }
  }
  EXPECT_EQ(non_idr_between, kMidIdrIndex - 1);

  // Full stream decodes cleanly AND starting mid-stream at kMidIdrIndex also decodes cleanly!
  const auto full_decode = decode_packets_with_ffmpeg(AV_CODEC_ID_HEVC, packets, 0);
  EXPECT_EQ(full_decode.send_errors, 0);
  EXPECT_EQ(full_decode.receive_errors, 0);
  EXPECT_EQ(full_decode.decoded_frames, kFrames);

  const auto mid_decode = decode_packets_with_ffmpeg(AV_CODEC_ID_HEVC, packets, static_cast<std::size_t>(kMidIdrIndex));
  EXPECT_EQ(mid_decode.send_errors, 0);
  EXPECT_EQ(mid_decode.receive_errors, 0);
  EXPECT_EQ(mid_decode.decoded_frames, kFrames - kMidIdrIndex);
}

TEST(VtEncoderLive, DynamicBitrateChangeShiftsOutputRate) {
  constexpr int kWidth = 1920;
  constexpr int kHeight = 1080;
  constexpr int kFps = 60;
  constexpr int kPhaseFrames = 30;  // 0.5s per phase

  auto cfg = make_base_config(kWidth, kHeight, kFps, 5000, 1, 0);
  auto device = std::make_unique<platf::vt_encode_device_t>();
  device->colorspace = {video::colorspace_e::rec709, false, 8};

  auto session = video::make_vt_encode_session(nullptr, video::videotoolbox, cfg, kWidth, kHeight, std::move(device));
  ASSERT_NE(session, nullptr);

  // Pre-generate textured high-entropy frames so encoding is rate-limited by AverageBitRate/DataRateLimits
  std::vector<pixel_buffer_guard_t> pool;
  for (int i = 0; i < 6; ++i) {
    pool.push_back(make_iosurface_pixel_buffer(kWidth, kHeight, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange));
    ASSERT_NE(pool.back().pb, nullptr);
    fill_nv12_pattern(pool.back().pb, i, true);
  }

  auto queue = make_isolated_packet_queue();
  int frame_nr = 0;
  auto next_tick = std::chrono::steady_clock::now();
  const auto frame_period = std::chrono::microseconds(16667);

  auto run_phase = [&](int bitrate_kbps, bool update_bitrate) -> std::vector<video::packet_t> {
    if (update_bitrate) {
      EXPECT_TRUE(session->set_bitrate(bitrate_kbps));
    }
    for (int i = 0; i < kPhaseFrames; ++i) {
      if (frame_nr == 0) {
        session->request_idr_frame();
      } else {
        session->request_normal_frame();
      }
      const auto &buf = pool[static_cast<std::size_t>(frame_nr) % pool.size()];
      EXPECT_EQ(session->encode_pixel_buffer(buf.pb, ++frame_nr, queue), 0);
      next_tick += frame_period;
      std::this_thread::sleep_until(next_tick);
    }
    EXPECT_EQ(session->flush(), 0);
    return drain_packet_queue(queue);
  };

  auto p1 = run_phase(5000, false);
  auto p2 = run_phase(40000, true);
  auto p3 = run_phase(5000, true);

  ASSERT_EQ(p1.size(), static_cast<std::size_t>(kPhaseFrames));
  ASSERT_EQ(p2.size(), static_cast<std::size_t>(kPhaseFrames));
  ASSERT_EQ(p3.size(), static_cast<std::size_t>(kPhaseFrames));

  // Ignore the initial IDR burst in p1 by measuring the second half (steady-state P-frames) of each phase
  auto steady_bytes = [](const std::vector<video::packet_t> &pkts) -> std::size_t {
    std::size_t total = 0;
    for (std::size_t i = pkts.size() / 3; i < pkts.size(); ++i) {
      total += pkts[i]->data_size();
    }
    return total;
  };

  const std::size_t b1 = steady_bytes(p1);
  const std::size_t b2 = steady_bytes(p2);
  const std::size_t b3 = steady_bytes(p3);

  RecordProperty("phase1_5mbps_bytes", std::to_string(b1));
  RecordProperty("phase2_40mbps_bytes", std::to_string(b2));
  RecordProperty("phase3_5mbps_bytes", std::to_string(b3));

  EXPECT_GT(b2, b1 * 2) << "40 Mbps phase should produce substantially more bytes than 5 Mbps phase 1";
  EXPECT_GT(b2, b3 * 2) << "40 Mbps phase should produce substantially more bytes than 5 Mbps phase 3";

  // Combine all 90 packets and decode continuously with FFmpeg
  std::vector<video::packet_t> all_packets;
  all_packets.reserve(p1.size() + p2.size() + p3.size());
  for (auto &p : p1) {
    all_packets.push_back(std::move(p));
  }
  for (auto &p : p2) {
    all_packets.push_back(std::move(p));
  }
  for (auto &p : p3) {
    all_packets.push_back(std::move(p));
  }

  const auto decoded = decode_packets_with_ffmpeg(AV_CODEC_ID_HEVC, all_packets);
  EXPECT_EQ(decoded.send_errors, 0);
  EXPECT_EQ(decoded.receive_errors, 0);
  EXPECT_EQ(decoded.decoded_frames, kPhaseFrames * 3);
}

TEST(VtEncoderLive, ZeroLagRatchetUnderFpsTransitions) {
  // Core M4 regression test: 2560x1440@120fps HEVC across 120->80->60->1->120fps transitions.
  // Legacy FFmpeg hevc_videotoolbox ratcheted to 5-6 frames (~40-60ms+) of permanent lag here.
  constexpr int kWidth = 2560;
  constexpr int kHeight = 1440;
  constexpr int kTargetFps = 120;

  auto cfg = make_base_config(kWidth, kHeight, kTargetFps, 35000, 1, 0);
  auto device = std::make_unique<platf::vt_encode_device_t>();
  device->colorspace = {video::colorspace_e::rec709, false, 8};

  auto session = video::make_vt_encode_session(nullptr, video::videotoolbox, cfg, kWidth, kHeight, std::move(device));
  ASSERT_NE(session, nullptr);

  // Pre-build IOSurface pool with distinct moving patterns
  std::vector<pixel_buffer_guard_t> pool;
  for (int i = 0; i < video::vt::kMaxInFlight + 2; ++i) {
    pool.push_back(make_iosurface_pixel_buffer(kWidth, kHeight, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange));
    ASSERT_NE(pool.back().pb, nullptr);
    fill_nv12_pattern(pool.back().pb, i, false);
  }

  struct phase_spec_t {
    const char *name;
    int frames;
    int interval_us;
  };

  const std::vector<phase_spec_t> phases {
    {"warmup_120fps", 8, 8333},
    {"base_120fps", 24, 8333},
    {"slow_jitter_25ms", 2, 25000},
    {"step_80fps", 16, 12500},
    {"step_60fps", 16, 16667},
    {"idle_1fps", 1, 1000000},
    {"wake_120fps", 30, 8333},
  };

  int total_frames = 0;
  std::vector<int> frame_to_phase;
  for (std::size_t p = 0; p < phases.size(); ++p) {
    for (int i = 0; i < phases[p].frames; ++i) {
      frame_to_phase.push_back(static_cast<int>(p));
      ++total_frames;
    }
  }

  auto queue = make_isolated_packet_queue();
  std::vector<std::vector<double>> phase_latencies(phases.size());
  std::atomic<int> submitted_count {0};
  std::atomic<int> received_count {0};
  std::atomic<int> max_pipeline_lag {0};
  std::vector<video::packet_t> received_packets;
  received_packets.reserve(static_cast<std::size_t>(total_frames));

  // Real-time consumer thread measuring exact callback delivery latency
  std::thread consumer([&]() {
    while (received_count.load(std::memory_order_acquire) < total_frames) {
      auto pkt = queue->pop(std::chrono::seconds(2));
      if (!pkt) {
        break;
      }
      const auto emit_time = std::chrono::steady_clock::now();
      const int idx = static_cast<int>(pkt->frame_index()) - 1;
      if (pkt->frame_timestamp && idx >= 0 && idx < total_frames) {
        const double lat_ms = std::chrono::duration<double, std::milli>(emit_time - *pkt->frame_timestamp).count();
        phase_latencies[static_cast<std::size_t>(frame_to_phase[static_cast<std::size_t>(idx)])].push_back(lat_ms);
      }
      const int rec = received_count.fetch_add(1, std::memory_order_acq_rel) + 1;
      const int lag = submitted_count.load(std::memory_order_acquire) - rec;
      int prev_max = max_pipeline_lag.load(std::memory_order_relaxed);
      while (lag > prev_max && !max_pipeline_lag.compare_exchange_weak(prev_max, lag)) {}
      received_packets.push_back(std::move(pkt));
    }
  });

  int frame_nr = 0;
  auto next_tick = std::chrono::steady_clock::now();
  for (const auto &phase : phases) {
    for (int i = 0; i < phase.frames; ++i) {
      if (frame_nr > 0) {
        next_tick += std::chrono::microseconds(phase.interval_us);
        std::this_thread::sleep_until(next_tick);
      }
      if (frame_nr == 0) {
        session->request_idr_frame();
      } else {
        session->request_normal_frame();
      }
      const auto submit_time = std::chrono::steady_clock::now();
      const auto &buf = pool[static_cast<std::size_t>(frame_nr) % pool.size()];
      ASSERT_EQ(session->encode_pixel_buffer(buf.pb, ++frame_nr, queue, nullptr, submit_time), 0);
      submitted_count.fetch_add(1, std::memory_order_release);
    }
  }

  ASSERT_EQ(session->flush(), 0);
  consumer.join();

  EXPECT_EQ(received_count.load(), total_frames);
  EXPECT_EQ(session->in_flight_count(), 0);
  EXPECT_LE(session->max_in_flight_observed(), video::vt::kMaxInFlight);
  EXPECT_LE(max_pipeline_lag.load(), video::vt::kMaxInFlight + 1);

  std::cout << "\n[VT ZeroLagRatchet 2560x1440 HEVC] max_in_flight=" << session->max_in_flight_observed()
            << " max_pipeline_lag=" << max_pipeline_lag.load() << "\n";
  std::vector<latency_stats_t> stats(phases.size());
  for (std::size_t p = 0; p < phases.size(); ++p) {
    stats[p] = compute_latency_stats(phase_latencies[p]);
    std::cout << "  " << std::left << std::setw(18) << phases[p].name
              << " n=" << std::setw(2) << phase_latencies[p].size()
              << std::fixed << std::setprecision(2)
              << " avg=" << stats[p].avg_ms << "ms"
              << " min=" << stats[p].min_ms << "ms"
              << " med=" << stats[p].median_ms << "ms"
              << " p95=" << stats[p].p95_ms << "ms"
              << " max=" << stats[p].max_ms << "ms\n";
  }

  const auto &base_120 = stats[1];
  const auto &wake_120 = stats[6];
  RecordProperty("base_120fps_avg_ms", std::to_string(base_120.avg_ms));
  RecordProperty("wake_120fps_avg_ms", std::to_string(wake_120.avg_ms));
  RecordProperty("wake_120fps_max_ms", std::to_string(wake_120.max_ms));
  RecordProperty("max_in_flight_observed", std::to_string(session->max_in_flight_observed()));

  // Assert zero permanent lag ratchet: wake_120fps must return close to base_120fps (< 25ms avg)
  EXPECT_LT(wake_120.avg_ms, base_120.avg_ms + 10.0)
    << "Post-idle 120fps latency ratcheted above baseline! base=" << base_120.avg_ms
    << "ms wake=" << wake_120.avg_ms << "ms";
  EXPECT_LT(wake_120.avg_ms, 25.0) << "Post-idle 120fps average latency exceeded 25ms";

  // Also verify every packet produced during the transitions is valid & decodable by FFmpeg
  const auto decoded = decode_packets_with_ffmpeg(AV_CODEC_ID_HEVC, received_packets);
  EXPECT_EQ(decoded.send_errors, 0);
  EXPECT_EQ(decoded.receive_errors, 0);
  EXPECT_EQ(decoded.decoded_frames, total_frames);
}

TEST(VtEncoderLive, RapidCreateDestroyAndConcurrentControlIsRaceFree) {
  constexpr int kWidth = 1280;
  constexpr int kHeight = 720;
  constexpr int kIterations = 32;

  auto buf0 = make_iosurface_pixel_buffer(kWidth, kHeight, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange);
  auto buf1 = make_iosurface_pixel_buffer(kWidth, kHeight, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange);
  ASSERT_NE(buf0.pb, nullptr);
  ASSERT_NE(buf1.pb, nullptr);
  fill_nv12_pattern(buf0.pb, 0);
  fill_nv12_pattern(buf1.pb, 1);

  for (int iter = 0; iter < kIterations; ++iter) {
    const int video_format = iter % 2;  // alternate H.264 and HEVC
    auto cfg = make_base_config(kWidth, kHeight, 60, 10000, video_format, 0);
    auto device = std::make_unique<platf::vt_encode_device_t>();
    device->colorspace = {video::colorspace_e::rec709, false, 8};

    auto session = video::make_vt_encode_session(nullptr, video::videotoolbox, cfg, kWidth, kHeight, std::move(device));
    ASSERT_NE(session, nullptr) << "Failed on iteration " << iter;

    auto queue = make_isolated_packet_queue();
    std::atomic<bool> stop_ctrl {false};

    // Concurrent control thread hitting set_bitrate() & request_idr_frame() during async encode
    // (joined before destroying session, matching real stream lifecycle where ABR stops on teardown).
    std::thread ctrl([&]() {
      int step = 0;
      while (!stop_ctrl.load(std::memory_order_acquire)) {
        session->set_bitrate(6000 + (step % 5) * 3000);
        if ((step % 3) == 0) {
          session->request_idr_frame();
        }
        ++step;
        std::this_thread::yield();
      }
    });

    for (int f = 0; f < 5; ++f) {
      CVPixelBufferRef pb = (f % 2 == 0) ? buf0.pb : buf1.pb;
      EXPECT_EQ(session->encode_pixel_buffer(pb, f + 1, queue), 0);
    }

    stop_ctrl.store(true, std::memory_order_release);
    ctrl.join();

    // Alternate between flushing before teardown and immediate teardown with frames still in-flight!
    if ((iter % 2) == 0) {
      EXPECT_EQ(session->flush(), 0);
    }
    session.reset();
  }
}

TEST(VtEncoderLive, NoUnsolicitedPeriodicIdrsForH264AndHevc) {
  // Regression test for Apple Silicon VideoToolbox quirk where MaxKeyFrameInterval=0
  // triggers unsolicited periodic IDRs every 2.0s / 120 frames at 60fps.
  // Encode 160 frames paced across ~2.4s wall-clock (> 120 frames AND > 2.0s) for both
  // H.264 and HEVC, and assert ONLY frame 1 (index 0) is an IDR keyframe.
  constexpr int kWidth = 1920;
  constexpr int kHeight = 1080;
  constexpr int kFps = 60;
  constexpr int kTotalFrames = 160;

  // Use 3 pre-filled NV12 buffers rotated smoothly to avoid heavy CPU fill overhead during 60fps pacing.
  std::array<pixel_buffer_guard_t, 4> ring {
    make_iosurface_pixel_buffer(kWidth, kHeight, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange),
    make_iosurface_pixel_buffer(kWidth, kHeight, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange),
    make_iosurface_pixel_buffer(kWidth, kHeight, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange),
    make_iosurface_pixel_buffer(kWidth, kHeight, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange),
  };
  for (std::size_t i = 0; i < ring.size(); ++i) {
    ASSERT_NE(ring[i].pb, nullptr);
    fill_nv12_pattern(ring[i].pb, static_cast<int>(i));
  }

  for (int video_format : {0, 1}) {
    const char *codec_label = (video_format == 0) ? "H.264" : "HEVC";
    auto cfg = make_base_config(kWidth, kHeight, kFps, 15000, video_format, 0);
    auto device = std::make_unique<platf::vt_encode_device_t>();
    device->colorspace = {video::colorspace_e::rec709, false, 8};

    auto session = video::make_vt_encode_session(nullptr, video::videotoolbox, cfg, kWidth, kHeight, std::move(device));
    ASSERT_NE(session, nullptr) << codec_label;

    auto queue = make_isolated_packet_queue();
    std::vector<int64_t> idr_frames;
    int received = 0;

    std::thread consumer([&]() {
      while (received < kTotalFrames) {
        auto pkt = queue->pop(std::chrono::seconds(5));
        if (!pkt) {
          break;
        }
        ++received;
        if (pkt->is_idr()) {
          idr_frames.push_back(pkt->frame_index());
        }
      }
    });

    const auto start = std::chrono::steady_clock::now();
    constexpr auto kFrameInterval = std::chrono::microseconds(15000);  // 160 * 15ms = 2.4s wall-clock
    for (int i = 0; i < kTotalFrames; ++i) {
      if (i == 0) {
        session->request_idr_frame();
      } else {
        session->request_normal_frame();
      }
      ASSERT_EQ(session->encode_pixel_buffer(ring[static_cast<std::size_t>(i) % ring.size()].pb, i + 1, queue), 0)
        << codec_label << " frame " << (i + 1);
      const auto next_due = start + kFrameInterval * (i + 1);
      if (std::chrono::steady_clock::now() < next_due) {
        std::this_thread::sleep_until(next_due);
      }
    }

    ASSERT_EQ(session->flush(), 0) << codec_label;
    consumer.join();

    EXPECT_EQ(received, kTotalFrames) << codec_label;
    ASSERT_EQ(idr_frames.size(), 1u) << codec_label << " emitted unsolicited IDR(s); count=" << idr_frames.size();
    EXPECT_EQ(idr_frames[0], 1) << codec_label;
  }
}

TEST(VtEncoderUnit, ServiceTimeEwmaSeparatesPipelineQueueWait) {
  // First valid sample initializes EWMA directly.
  int64_t est = video::vt::update_svc_ewma_us(0, 10'000, -1, 20'000);
  EXPECT_EQ(est, 10'000);

  // Pipelined frame submitted at 18ms while previous finished at 20ms, finishes at 30ms:
  // true HW service time is 30ms - max(18ms, 20ms) = 10ms, NOT 12ms.
  est = video::vt::update_svc_ewma_us(est, 18'000, 20'000, 30'000);
  EXPECT_EQ(est, 10'000);

  // Smoothly adapts when HW service time shifts to 15ms: (10000*4 + 15000) / 5 = 11000.
  est = video::vt::update_svc_ewma_us(est, 28'000, 30'000, 45'000);
  EXPECT_EQ(est, 11'000);

  // Outliers (>= 100ms) and invalid timestamps are ignored.
  EXPECT_EQ(video::vt::update_svc_ewma_us(est, 50'000, 45'000, 200'000), est);
  EXPECT_EQ(video::vt::update_svc_ewma_us(est, -1, 45'000, 55'000), est);
  EXPECT_EQ(video::vt::update_svc_ewma_us(est, 50'000, 45'000, 50'000), est);
}

TEST(VtEncoderUnit, ComputeJitWaitSchedulesJustBeforeHardwareCompletion) {
  // No wait when idle (in_flight == 0) or saturated (in_flight == 2) or fast encode (<= lead).
  EXPECT_EQ(video::vt::compute_jit_wait_us(0, 10'000, 10'000, 5'000, 10'000), 0);
  EXPECT_EQ(video::vt::compute_jit_wait_us(2, 10'000, 10'000, 5'000, 10'000), 0);
  EXPECT_EQ(video::vt::compute_jit_wait_us(1, 10'000, 10'000, 5'000, video::vt::kJitLeadUs), 0);
  EXPECT_EQ(video::vt::compute_jit_wait_us(1, 10'000, -1, -1, 10'000), 0);

  // Transition 0->1: submitted at 10ms, svc_est=10ms, default lead=2ms -> due at 18ms.
  // At now=11ms -> wait 7ms; at now=18ms -> wait 0ms.
  EXPECT_EQ(video::vt::compute_jit_wait_us(1, 11'000, 10'000, 5'000, 10'000), 7'000);
  EXPECT_EQ(video::vt::compute_jit_wait_us(1, 18'000, 10'000, 5'000, 10'000), 0);

  // Transition 2->1: Frame B was submitted at 18ms, Frame A finished at 20ms, svc_est=10ms -> due at 28ms.
  EXPECT_EQ(video::vt::compute_jit_wait_us(1, 20'500, 18'000, 20'000, 10'000), 7'500);

  // Unsaturated modes (svc_est < 85% of expected_frame_interval_us) skip JIT wait completely:
  // 4K60 (16.67ms interval, 11.3ms svc -> 68% < 85%) and 1440p120 (8.33ms interval, 5.1ms svc -> 61%).
  EXPECT_EQ(video::vt::compute_jit_wait_us(1, 11'000, 10'000, 5'000, 11'300, video::vt::kJitLeadUs, 16'667), 0);
  EXPECT_EQ(video::vt::compute_jit_wait_us(1, 11'000, 10'000, 5'000, 5'100, video::vt::kJitLeadUs, 8'333), 0);

  // Saturated mode (4K120: 8.33ms interval, 9.3ms svc >= 85%) keeps JIT wait active with 2ms lead.
  EXPECT_EQ(video::vt::compute_jit_wait_us(1, 11'000, 10'000, 5'000, 9'300, video::vt::kJitLeadUs, 8'333), 6'300);

  // Bounded by kMaxJitWaitUs (50ms).
  EXPECT_EQ(video::vt::compute_jit_wait_us(1, 10'000, 10'000, 0, 90'000), video::vt::kMaxJitWaitUs);
}

TEST(VtEncoderUnit, TagUntaggedYcbcrColorimetryOnlyTagsUntaggedPlanarBuffers) {
  auto yuv444 = make_iosurface_pixel_buffer(64, 64, kCVPixelFormatType_444YpCbCr8BiPlanarFullRange);
  ASSERT_NE(yuv444.pb, nullptr);
  EXPECT_TRUE(video::vt::tag_untagged_ycbcr_colorimetry(
    yuv444.pb,
    kCVImageBufferColorPrimaries_ITU_R_709_2,
    kCVImageBufferTransferFunction_ITU_R_709_2,
    kCVImageBufferYCbCrMatrix_ITU_R_709_2
  ));

  auto check_str = [](CVPixelBufferRef pb, CFStringRef key, CFStringRef expected) {
    CFTypeRef actual = CVBufferCopyAttachment(pb, key, nullptr);
    ASSERT_NE(actual, nullptr);
    EXPECT_TRUE(CFEqual(actual, expected));
    CFRelease(actual);
  };
  check_str(yuv444.pb, kCVImageBufferColorPrimariesKey, kCVImageBufferColorPrimaries_ITU_R_709_2);
  check_str(yuv444.pb, kCVImageBufferTransferFunctionKey, kCVImageBufferTransferFunction_ITU_R_709_2);
  check_str(yuv444.pb, kCVImageBufferYCbCrMatrixKey, kCVImageBufferYCbCrMatrix_ITU_R_709_2);

  // Already-tagged buffer must not be overwritten.
  EXPECT_FALSE(video::vt::tag_untagged_ycbcr_colorimetry(
    yuv444.pb,
    kCVImageBufferColorPrimaries_ITU_R_2020,
    kCVImageBufferTransferFunction_SMPTE_ST_2084_PQ,
    kCVImageBufferYCbCrMatrix_ITU_R_2020
  ));
  check_str(yuv444.pb, kCVImageBufferColorPrimariesKey, kCVImageBufferColorPrimaries_ITU_R_709_2);

  // Partially-tagged buffer (e.g. only YCbCrMatrix set) must also be preserved.
  auto partial = make_iosurface_pixel_buffer(64, 64, kCVPixelFormatType_420YpCbCr8BiPlanarFullRange);
  ASSERT_NE(partial.pb, nullptr);
  CVBufferSetAttachment(
    partial.pb,
    kCVImageBufferYCbCrMatrixKey,
    kCVImageBufferYCbCrMatrix_ITU_R_601_4,
    kCVAttachmentMode_ShouldPropagate
  );
  EXPECT_FALSE(video::vt::tag_untagged_ycbcr_colorimetry(
    partial.pb,
    kCVImageBufferColorPrimaries_ITU_R_709_2,
    kCVImageBufferTransferFunction_ITU_R_709_2,
    kCVImageBufferYCbCrMatrix_ITU_R_709_2
  ));
  check_str(partial.pb, kCVImageBufferYCbCrMatrixKey, kCVImageBufferYCbCrMatrix_ITU_R_601_4);

  // Non-planar RGB buffer must never receive YCbCr attachments.
  auto bgra = make_iosurface_pixel_buffer(64, 64, kCVPixelFormatType_32BGRA);
  ASSERT_NE(bgra.pb, nullptr);
  EXPECT_FALSE(video::vt::tag_untagged_ycbcr_colorimetry(
    bgra.pb,
    kCVImageBufferColorPrimaries_ITU_R_709_2,
    kCVImageBufferTransferFunction_ITU_R_709_2,
    kCVImageBufferYCbCrMatrix_ITU_R_709_2
  ));
}

TEST(VtEncoderUnit, AlignSdrYcbcrColorimetryHandlesPartialIccAndPreservesMismatch) {
  auto check_str = [](CVPixelBufferRef pb, CFStringRef key, CFStringRef expected) {
    CFTypeRef actual = CVBufferCopyAttachment(pb, key, nullptr);
    ASSERT_NE(actual, nullptr);
    EXPECT_TRUE(CFEqual(actual, expected));
    CFRelease(actual);
  };
  auto check_absent = [](CVPixelBufferRef pb, CFStringRef key) {
    CFTypeRef actual = CVBufferCopyAttachment(pb, key, nullptr);
    EXPECT_EQ(actual, nullptr);
    if (actual) {
      CFRelease(actual);
    }
  };

  // 1. Partial Rec.601 buffer (only YCbCrMatrix=601 + Display P3 ICC + CGColorSpace) into Rec.601 session:
  //    must align CP/TF to session and strip ICC/CGColorSpace.
  auto rec601_partial = make_iosurface_pixel_buffer(64, 64, kCVPixelFormatType_420YpCbCr8BiPlanarFullRange);
  ASSERT_NE(rec601_partial.pb, nullptr);
  CVBufferSetAttachment(
    rec601_partial.pb,
    kCVImageBufferYCbCrMatrixKey,
    kCVImageBufferYCbCrMatrix_ITU_R_601_4,
    kCVAttachmentMode_ShouldPropagate
  );
  CGColorSpaceRef p3 = CGColorSpaceCreateWithName(kCGColorSpaceDisplayP3);
  ASSERT_NE(p3, nullptr);
  CFDataRef icc = CGColorSpaceCopyICCData(p3);
  ASSERT_NE(icc, nullptr);
  CVBufferSetAttachment(rec601_partial.pb, kCVImageBufferICCProfileKey, icc, kCVAttachmentMode_ShouldPropagate);
  CVBufferSetAttachment(rec601_partial.pb, kCVImageBufferCGColorSpaceKey, p3, kCVAttachmentMode_ShouldPropagate);
  CFRelease(icc);
  CGColorSpaceRelease(p3);

  EXPECT_TRUE(video::vt::align_sdr_ycbcr_colorimetry(
    rec601_partial.pb,
    kCVImageBufferColorPrimaries_SMPTE_C,
    kCVImageBufferTransferFunction_ITU_R_709_2,
    kCVImageBufferYCbCrMatrix_ITU_R_601_4
  ));
  check_str(rec601_partial.pb, kCVImageBufferColorPrimariesKey, kCVImageBufferColorPrimaries_SMPTE_C);
  check_str(rec601_partial.pb, kCVImageBufferTransferFunctionKey, kCVImageBufferTransferFunction_ITU_R_709_2);
  check_str(rec601_partial.pb, kCVImageBufferYCbCrMatrixKey, kCVImageBufferYCbCrMatrix_ITU_R_601_4);
  check_absent(rec601_partial.pb, kCVImageBufferICCProfileKey);
  check_absent(rec601_partial.pb, kCVImageBufferCGColorSpaceKey);

  // Already aligned buffer should be a no-op (returns false).
  EXPECT_FALSE(video::vt::align_sdr_ycbcr_colorimetry(
    rec601_partial.pb,
    kCVImageBufferColorPrimaries_SMPTE_C,
    kCVImageBufferTransferFunction_ITU_R_709_2,
    kCVImageBufferYCbCrMatrix_ITU_R_601_4
  ));

  // 2. Genuinely mismatched YCbCrMatrix (601 buffer into 709 session) must be preserved to avoid hue shift.
  auto mismatch = make_iosurface_pixel_buffer(64, 64, kCVPixelFormatType_420YpCbCr8BiPlanarFullRange);
  ASSERT_NE(mismatch.pb, nullptr);
  CVBufferSetAttachment(
    mismatch.pb,
    kCVImageBufferYCbCrMatrixKey,
    kCVImageBufferYCbCrMatrix_ITU_R_601_4,
    kCVAttachmentMode_ShouldPropagate
  );
  EXPECT_FALSE(video::vt::align_sdr_ycbcr_colorimetry(
    mismatch.pb,
    kCVImageBufferColorPrimaries_ITU_R_709_2,
    kCVImageBufferTransferFunction_ITU_R_709_2,
    kCVImageBufferYCbCrMatrix_ITU_R_709_2
  ));
  check_str(mismatch.pb, kCVImageBufferYCbCrMatrixKey, kCVImageBufferYCbCrMatrix_ITU_R_601_4);

  // 3. Non-planar RGB buffer must never be modified.
  auto bgra = make_iosurface_pixel_buffer(64, 64, kCVPixelFormatType_32BGRA);
  ASSERT_NE(bgra.pb, nullptr);
  EXPECT_FALSE(video::vt::align_sdr_ycbcr_colorimetry(
    bgra.pb,
    kCVImageBufferColorPrimaries_ITU_R_709_2,
    kCVImageBufferTransferFunction_ITU_R_709_2,
    kCVImageBufferYCbCrMatrix_ITU_R_709_2
  ));
}

TEST(VtEncoderLive, H264LowLatencyEncodesZeroDropsWithIdrAndPFrames) {
  auto buf = make_iosurface_pixel_buffer(1920, 1080, kCVPixelFormatType_420YpCbCr8BiPlanarFullRange);
  ASSERT_NE(buf.pb, nullptr);
  fill_nv12_pattern(buf.pb, 1, false);
  // Simulate SCK SDR Rec.601 partial attachment to exercise align_sdr_ycbcr_colorimetry live.
  CVBufferSetAttachment(
    buf.pb,
    kCVImageBufferYCbCrMatrixKey,
    kCVImageBufferYCbCrMatrix_ITU_R_601_4,
    kCVAttachmentMode_ShouldPropagate
  );

  auto cfg = make_base_config(1920, 1080, 120, 60000, 0, 0);
  auto device = std::make_unique<platf::vt_encode_device_t>();
  device->colorspace = {video::colorspace_e::rec601, true, 8};

  auto session = video::make_vt_encode_session(nullptr, video::videotoolbox, cfg, 1920, 1080, std::move(device));
  ASSERT_NE(session, nullptr);
  auto queue = make_isolated_packet_queue();

  session->request_idr_frame();
  const auto now = std::chrono::steady_clock::now();
  ASSERT_EQ(session->encode_pixel_buffer(buf.pb, 1, queue, nullptr, now), 0);
  auto pkt1 = queue->pop(std::chrono::seconds(5));
  ASSERT_NE(pkt1, nullptr);
  EXPECT_TRUE(pkt1->is_idr());

  session->request_normal_frame();
  int p_frames = 0;
  for (int i = 2; i <= 10; ++i) {
    fill_nv12_pattern(buf.pb, i, false);
    ASSERT_EQ(session->encode_pixel_buffer(buf.pb, i, queue, nullptr, std::chrono::steady_clock::now()), 0);
    auto pkt = queue->pop(std::chrono::seconds(5));
    ASSERT_NE(pkt, nullptr);
    if (!pkt->is_idr()) {
      ++p_frames;
    }
  }
  EXPECT_EQ(p_frames, 9);
  EXPECT_EQ(session->flush(), 0);
}

TEST(VtEncoderUnit, ShouldUseVtRealtimeDisablesGovernorForHardwareSessions) {
  // Explicit config opt-out is always respected.
  EXPECT_FALSE(video::vt::should_use_vt_realtime(false, true, 1920, 1080, 60.0));
  EXPECT_FALSE(video::vt::should_use_vt_realtime(false, false, 1920, 1080, 60.0));

  // Apple Silicon hardware VT disables RealTime=true (paired with MaximizePowerEfficiency=false)
  // across H.264 and HEVC to prevent both the ~5s Media Engine power governor downclocking
  // (observed on 2K@144, 3440x1440@120, and 4K@90/120) and low-bitrate VBV hard frame drops.
  EXPECT_FALSE(video::vt::should_use_vt_realtime(true, false, 2560, 1440, 120.0));
  EXPECT_FALSE(video::vt::should_use_vt_realtime(true, false, 3840, 2160, 90.0));
  EXPECT_FALSE(video::vt::should_use_vt_realtime(true, true, 1920, 1080, 60.0));
  EXPECT_FALSE(video::vt::should_use_vt_realtime(true, true, 2560, 1440, 144.0));
  EXPECT_FALSE(video::vt::should_use_vt_realtime(true, true, 3440, 1440, 120.0));
  EXPECT_FALSE(video::vt::should_use_vt_realtime(true, true, 3840, 2160, 90.0));
  EXPECT_FALSE(video::vt::should_use_vt_realtime(true, true, 3840, 2160, 120.0));
}

TEST(VtEncoderUnit, ComputeDataRateLimitAdaptsByCodecAndBitrate) {
  // H.264 omits DataRateLimits to prevent Apple Silicon's scene-cut leaky-bucket latch bug.
  const auto h264_low = video::vt::compute_data_rate_limits(8000, false);
  EXPECT_EQ(h264_low.sustained.bytes, 0);
  EXPECT_DOUBLE_EQ(h264_low.sustained.window_sec, 0.0);
  EXPECT_EQ(h264_low.short_burst.bytes, 0);
  EXPECT_DOUBLE_EQ(h264_low.short_burst.window_sec, 0.0);

  const auto h264_high = video::vt::compute_data_rate_limits(60000, false);
  EXPECT_EQ(h264_high.sustained.bytes, 0);
  EXPECT_DOUBLE_EQ(h264_high.sustained.window_sec, 0.0);
  EXPECT_EQ(h264_high.short_burst.bytes, 0);
  EXPECT_DOUBLE_EQ(h264_high.short_burst.window_sec, 0.0);

  const auto h264_sub = video::vt::compute_data_rate_limits(500, false, true);
  EXPECT_EQ(h264_sub.sustained.bytes, 0);
  EXPECT_DOUBLE_EQ(h264_sub.sustained.window_sec, 0.0);
  EXPECT_EQ(h264_sub.short_burst.bytes, 0);
  EXPECT_DOUBLE_EQ(h264_sub.short_burst.window_sec, 0.0);

  // HEVC low bitrates (<=15 Mbps) keep tight 1.25x / 1.0s + 0.20s burst control.
  const auto r3m = video::vt::compute_data_rate_limits(3000, true);
  EXPECT_DOUBLE_EQ(r3m.sustained.window_sec, 1.0);
  EXPECT_EQ(r3m.sustained.bytes, 468750);  // 3,000,000 / 8 * 1.25 * 1.0
  EXPECT_DOUBLE_EQ(r3m.short_burst.window_sec, 0.20);
  EXPECT_EQ(r3m.short_burst.bytes, 93750);

  const auto r8m = video::vt::compute_data_rate_limits(8000, true);
  EXPECT_DOUBLE_EQ(r8m.sustained.window_sec, 1.0);
  EXPECT_EQ(r8m.sustained.bytes, 1250000);

  // Mid-band (22.5 Mbps) interpolates smoothly to 1.325x.
  const auto r22_5m = video::vt::compute_data_rate_limits(22500, true);
  EXPECT_DOUBLE_EQ(r22_5m.sustained.window_sec, 1.0);
  EXPECT_EQ(r22_5m.sustained.bytes, 3726562);  // 22,500,000 / 8 * 1.325 * 1.0

  // HEVC high bitrates (>=30 Mbps) use 1.40x / 1.0s so ~98% of target bitrate is reachable.
  const auto r80m = video::vt::compute_data_rate_limits(80000, true);
  EXPECT_DOUBLE_EQ(r80m.sustained.window_sec, 1.0);
  EXPECT_EQ(r80m.sustained.bytes, 14000000);  // 80,000,000 / 8 * 1.40 * 1.0

  const auto r120m = video::vt::compute_data_rate_limits(120000, true);
  EXPECT_DOUBLE_EQ(r120m.sustained.window_sec, 1.0);
  EXPECT_EQ(r120m.sustained.bytes, 21000000);  // 120,000,000 / 8 * 1.40 * 1.0

  // Dual-tuple DataRateLimits (1.0s sustained + 0.20s short-window peak cap)
  const auto dual15m = video::vt::compute_data_rate_limits(15000, true);
  EXPECT_EQ(dual15m.sustained.bytes, 2343750);
  EXPECT_DOUBLE_EQ(dual15m.sustained.window_sec, 1.0);
  EXPECT_EQ(dual15m.short_burst.bytes, 468750);  // 15,000,000 / 8 * 1.25 * 0.20
  EXPECT_DOUBLE_EQ(dual15m.short_burst.window_sec, 0.20);

  const auto dual30m = video::vt::compute_data_rate_limits(30000, true);
  EXPECT_EQ(dual30m.sustained.bytes, 5250000);
  EXPECT_DOUBLE_EQ(dual30m.sustained.window_sec, 1.0);
  EXPECT_EQ(dual30m.short_burst.bytes, 1050000);  // 30,000,000 / 8 * 1.40 * 0.20
  EXPECT_DOUBLE_EQ(dual30m.short_burst.window_sec, 0.20);

  const auto dual60m = video::vt::compute_data_rate_limits(60000, true);
  EXPECT_EQ(dual60m.sustained.bytes, 10500000);
  EXPECT_DOUBLE_EQ(dual60m.sustained.window_sec, 1.0);
  EXPECT_EQ(dual60m.short_burst.bytes, 1200000);  // capped at 1.20 MB for Chrome 2048-pkt H26xPacketBuffer safety
  EXPECT_NEAR(dual60m.short_burst.window_sec, 1200000.0 / 10500000.0, 1e-9);

  const auto dual150m = video::vt::compute_data_rate_limits(150000, true);
  EXPECT_EQ(dual150m.sustained.bytes, 26250000);
  EXPECT_DOUBLE_EQ(dual150m.sustained.window_sec, 1.0);
  EXPECT_EQ(dual150m.short_burst.bytes, 1200000);  // preserves 1.40x sustained rate via proportionally shorter window
  EXPECT_NEAR(dual150m.short_burst.window_sec, 1200000.0 / 26250000.0, 1e-9);

  // Without allow_sub_mbps, sub-1Mbps clamps to 1000 kbps with dual-tuple limits.
  const auto dual_min = video::vt::compute_data_rate_limits(100, true, false);
  EXPECT_EQ(dual_min.sustained.bytes, 156250);
  EXPECT_EQ(dual_min.short_burst.bytes, 31250);  // 1,000,000 / 8 * 1.25 * 0.20
  EXPECT_DOUBLE_EQ(dual_min.short_burst.window_sec, 0.20);

  // With allow_sub_mbps=true, sub-1Mbps HEVC uses 1.0s sustained limit only (no short burst)
  // and clamps down to 50 kbps with a 4 KB byte floor.
  const auto sub_500k = video::vt::compute_data_rate_limits(500, true, true);
  EXPECT_EQ(sub_500k.sustained.bytes, 78125);  // 500,000 / 8 * 1.25 * 1.0
  EXPECT_DOUBLE_EQ(sub_500k.sustained.window_sec, 1.0);
  EXPECT_EQ(sub_500k.short_burst.bytes, 0);
  EXPECT_DOUBLE_EQ(sub_500k.short_burst.window_sec, 0.0);

  const auto sub_floor = video::vt::compute_data_rate_limits(10, true, true);  // clamps to 50 kbps
  EXPECT_EQ(sub_floor.sustained.bytes, 7812);  // 50,000 / 8 * 1.25 * 1.0
  EXPECT_DOUBLE_EQ(sub_floor.sustained.window_sec, 1.0);
  EXPECT_EQ(sub_floor.short_burst.bytes, 0);

  // >= 1000 kbps with allow_sub_mbps=true still receives dual-tuple limits.
  const auto sub_above = video::vt::compute_data_rate_limits(15000, true, true);
  EXPECT_EQ(sub_above.sustained.bytes, 2343750);
  EXPECT_EQ(sub_above.short_burst.bytes, 468750);
  EXPECT_DOUBLE_EQ(sub_above.short_burst.window_sec, 0.20);
}

TEST(VtEncoderUnit, AvccToAnnexbHevcStripsUnspec62AndSplicesPrefixSeiInline) {
  auto append_hvcc_nal = [](std::vector<std::uint8_t> &buf, std::initializer_list<std::uint8_t> nal) {
    const std::uint32_t len = static_cast<std::uint32_t>(nal.size());
    buf.push_back(static_cast<std::uint8_t>((len >> 24) & 0xFF));
    buf.push_back(static_cast<std::uint8_t>((len >> 16) & 0xFF));
    buf.push_back(static_cast<std::uint8_t>((len >> 8) & 0xFF));
    buf.push_back(static_cast<std::uint8_t>(len & 0xFF));
    buf.insert(buf.end(), nal.begin(), nal.end());
  };

  std::vector<std::uint8_t> hvcc;
  append_hvcc_nal(hvcc, {static_cast<std::uint8_t>(35u << 1), 0x01u, 0x10u});       // AUD (non-VCL)
  append_hvcc_nal(hvcc, {static_cast<std::uint8_t>(62u << 1), 0x01u, 0xAAu, 0xBBu});  // UNSPEC62 (must strip)
  append_hvcc_nal(hvcc, {static_cast<std::uint8_t>(19u << 1), 0x01u, 0xCCu});       // IDR_W_RADL (first VCL)
  append_hvcc_nal(hvcc, {static_cast<std::uint8_t>(62u << 1), 0x01u, 0xDDu});       // trailing UNSPEC62 (must strip)

  const std::vector<std::uint8_t> sei1 {0x00, 0x00, 0x00, 0x01, static_cast<std::uint8_t>(39u << 1), 0x01, 0x89, 0x01, 0x80};
  const std::vector<std::uint8_t> sei2 {0x00, 0x00, 0x00, 0x01, static_cast<std::uint8_t>(39u << 1), 0x01, 0x04, 0x01, 0x80};

  std::vector<std::uint8_t> out;
  bool saw_vcl = false;
  ASSERT_TRUE(video::vt::avcc_to_annexb_hevc(
    hvcc.data(),
    hvcc.size(),
    4,
    out,
    true,
    sei1.data(),
    sei1.size(),
    sei2.data(),
    sei2.size(),
    &saw_vcl
  ));
  EXPECT_TRUE(saw_vcl);

  // Expected order: AUD -> sei1 -> sei2 -> IDR_W_RADL (zero UNSPEC62 NALs)
  const std::vector<std::uint8_t> expected {
    0x00, 0x00, 0x00, 0x01, static_cast<std::uint8_t>(35u << 1), 0x01, 0x10,
    0x00, 0x00, 0x00, 0x01, static_cast<std::uint8_t>(39u << 1), 0x01, 0x89, 0x01, 0x80,
    0x00, 0x00, 0x00, 0x01, static_cast<std::uint8_t>(39u << 1), 0x01, 0x04, 0x01, 0x80,
    0x00, 0x00, 0x00, 0x01, static_cast<std::uint8_t>(19u << 1), 0x01, 0xCC,
  };
  EXPECT_EQ(out, expected);
}

TEST(VtEncoderLive, TracksServiceTimeEstimateAndBypassesJitOnIdr) {
  auto buf = make_iosurface_pixel_buffer(1920, 1080, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange);
  ASSERT_NE(buf.pb, nullptr);
  fill_nv12_pattern(buf.pb, 1, true);

  auto cfg = make_base_config(1920, 1080, 60, 15000, 1, 0);
  auto device = std::make_unique<platf::vt_encode_device_t>();
  device->colorspace = {video::colorspace_e::rec709, false, 8};

  auto session = video::make_vt_encode_session(nullptr, video::videotoolbox, cfg, 1920, 1080, std::move(device));
  ASSERT_NE(session, nullptr);
  auto queue = make_isolated_packet_queue();

  // Frame 1 is an IDR -> should NOT populate P-frame service-time EWMA.
  session->request_idr_frame();
  ASSERT_EQ(session->encode_pixel_buffer(buf.pb, 1, queue), 0);
  ASSERT_NE(queue->pop(std::chrono::seconds(5)), nullptr);
  EXPECT_EQ(session->estimated_svc_us(), 0);

  // Frame 2 is a P-frame -> should populate estimated_svc_us() > 0.
  session->request_normal_frame();
  ASSERT_EQ(session->encode_pixel_buffer(buf.pb, 2, queue), 0);
  ASSERT_NE(queue->pop(std::chrono::seconds(5)), nullptr);
  EXPECT_GT(session->estimated_svc_us(), 0);
  EXPECT_LT(session->estimated_svc_us(), 100'000);

  // Force-IDR pre-pop hook must return immediately even when a frame was just submitted.
  ASSERT_EQ(session->encode_pixel_buffer(buf.pb, 3, queue), 0);
  const auto t0 = std::chrono::steady_clock::now();
  session->wait_before_capture_pop(true);
  const auto elapsed_us = std::chrono::duration_cast<std::chrono::microseconds>(
    std::chrono::steady_clock::now() - t0
  ).count();
  EXPECT_LT(elapsed_us, 1'000);
  ASSERT_NE(queue->pop(std::chrono::seconds(5)), nullptr);
  EXPECT_EQ(session->flush(), 0);
}

TEST(VtEncoderLive, RequestNormalFramePreservesPendingUnsubmittedIdr) {
  auto buf = make_iosurface_pixel_buffer(1280, 720, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange);
  ASSERT_NE(buf.pb, nullptr);
  fill_nv12_pattern(buf.pb, 1, false);

  auto cfg = make_base_config(1280, 720, 60, 10000, 1, 0);
  auto device = std::make_unique<platf::vt_encode_device_t>();
  device->colorspace = {video::colorspace_e::rec709, false, 8};

  auto session = video::make_vt_encode_session(nullptr, video::videotoolbox, cfg, 1280, 720, std::move(device));
  ASSERT_NE(session, nullptr);
  auto queue = make_isolated_packet_queue();

  // Frame 1: initial IDR
  session->request_idr_frame();
  ASSERT_EQ(session->encode_pixel_buffer(buf.pb, 1, queue), 0);
  ASSERT_EQ(session->flush(), 0);
  auto p1 = queue->pop(std::chrono::seconds(5));
  ASSERT_NE(p1, nullptr);
  EXPECT_TRUE(p1->is_idr());
  EXPECT_FALSE(session->is_idr_pending());

  // Frame 2: normal P-frame
  session->request_normal_frame();
  fill_nv12_pattern(buf.pb, 2, false);
  ASSERT_EQ(session->encode_pixel_buffer(buf.pb, 2, queue), 0);
  ASSERT_EQ(session->flush(), 0);
  auto p2 = queue->pop(std::chrono::seconds(5));
  ASSERT_NE(p2, nullptr);
  EXPECT_FALSE(p2->is_idr());

  // Simulate an unsubmitted IDR request followed by request_normal_frame() (e.g. after backpressure
  // drop or concurrent PLI arriving before encodeThread's post-encode request_normal_frame()):
  // the pending IDR MUST NOT be wiped out.
  session->request_idr_frame();
  EXPECT_TRUE(session->is_idr_pending());
  session->request_normal_frame();
  EXPECT_TRUE(session->is_idr_pending());

  fill_nv12_pattern(buf.pb, 3, false);
  ASSERT_EQ(session->encode_pixel_buffer(buf.pb, 3, queue), 0);
  ASSERT_EQ(session->flush(), 0);
  auto p3 = queue->pop(std::chrono::seconds(5));
  ASSERT_NE(p3, nullptr);
  EXPECT_TRUE(p3->is_idr()) << "request_normal_frame() wiped an unsubmitted pending IDR";
  EXPECT_FALSE(session->is_idr_pending());
}

TEST(VtEncoderLive, HevcMotion005HardSceneCutsPeakAndBitstreamAudit) {
  // Simulates StreamBench MOTION-005 5-phase hard scene cuts every 0.33s-0.50s (alternating
  // low-entropy quiet phases that charge VBV credit with abrupt full-frame high-detail textured
  // scene cuts + mid-stream forced IDR) at both 1080p60 30M (C05) and 4K120 150M (C10).
  // Audits EVERY output Access Unit for strictly 4-byte Annex-B start codes, parameter sets,
  // clean HEVC NALU types (no unsolicited CRA/BLA/IDR), zero drops, and clean FFmpeg decode.
  auto fill_scene_nv12 = [](CVPixelBufferRef pb, int kind, std::uint32_t seed) {
    ASSERT_EQ(CVPixelBufferLockBaseAddress(pb, 0), kCVReturnSuccess);
    auto *y = static_cast<std::uint8_t *>(CVPixelBufferGetBaseAddressOfPlane(pb, 0));
    const std::size_t ys = CVPixelBufferGetBytesPerRowOfPlane(pb, 0);
    const std::size_t yh = CVPixelBufferGetHeightOfPlane(pb, 0);
    const std::size_t yw = CVPixelBufferGetWidthOfPlane(pb, 0);
    auto *uv = static_cast<std::uint8_t *>(CVPixelBufferGetBaseAddressOfPlane(pb, 1));
    const std::size_t uvs = CVPixelBufferGetBytesPerRowOfPlane(pb, 1);
    const std::size_t uvh = CVPixelBufferGetHeightOfPlane(pb, 1);
    const std::size_t uvw = CVPixelBufferGetWidthOfPlane(pb, 1);

    if (kind == 0) {
      for (std::size_t r = 0; r < yh; ++r) {
        std::memset(y + r * ys, static_cast<std::uint8_t>(22u + ((r / 16u + seed) % 16u)), yw);
      }
      std::memset(uv, 128, uvs * uvh);
    } else {
      const std::uint32_t base_seed = (kind == 1) ? 0x12345678u : 0xCAFEBABEu;
      for (std::size_t r = 0; r < yh; ++r) {
        std::uint8_t *dst = y + r * ys;
        const std::size_t br = (r + seed * (kind == 1 ? 13u : 19u)) / 4u;
        for (std::size_t c = 0; c < yw; c += 4u) {
          const std::size_t bc = (c + seed * (kind == 1 ? 17u : 23u)) / 4u;
          std::uint32_t h = base_seed ^ static_cast<std::uint32_t>(br * 73856093u) ^ static_cast<std::uint32_t>(bc * 19349663u);
          h ^= h >> 13;
          h *= 0x5bd1e995u;
          h ^= h >> 15;
          const std::uint8_t v0 = static_cast<std::uint8_t>(20u + (h % 210u));
          const std::uint8_t v1 = static_cast<std::uint8_t>(20u + ((h >> 8) % 210u));
          dst[c] = v0;
          if (c + 1 < yw) dst[c + 1] = v0;
          if (c + 2 < yw) dst[c + 2] = v1;
          if (c + 3 < yw) dst[c + 3] = v1;
        }
      }
      for (std::size_t r = 0; r < uvh; ++r) {
        std::uint8_t *dst = uv + r * uvs;
        const std::size_t br = (r + seed * 7u) / 4u;
        for (std::size_t c = 0; c < uvw; ++c) {
          const std::size_t bc = (c + seed * 11u) / 4u;
          std::uint32_t h = base_seed ^ static_cast<std::uint32_t>(br * 83492791u) ^ static_cast<std::uint32_t>(bc * 2971215073u);
          dst[c * 2] = static_cast<std::uint8_t>(50u + (h & 0x9Fu));
          dst[c * 2 + 1] = static_cast<std::uint8_t>(50u + ((h >> 8) & 0x9Fu));
        }
      }
    }
    CVPixelBufferUnlockBaseAddress(pb, 0);
  };

  struct annexb_audit_t {
    int start_codes_4b {0};
    int start_codes_3b {0};
    std::vector<int> nal_types;
  };

  auto audit_annexb_hevc = [](const std::uint8_t *data, std::size_t size) -> annexb_audit_t {
    annexb_audit_t res {};
    std::size_t i = 0;
    while (i + 3 <= size) {
      if (i + 4 <= size && data[i] == 0x00 && data[i + 1] == 0x00 && data[i + 2] == 0x00 && data[i + 3] == 0x01) {
        ++res.start_codes_4b;
        const std::size_t nal_pos = i + 4;
        if (nal_pos < size) {
          res.nal_types.push_back((data[nal_pos] >> 1) & 0x3F);
        }
        i += 4;
      } else if (data[i] == 0x00 && data[i + 1] == 0x00 && data[i + 2] == 0x01) {
        ++res.start_codes_3b;
        const std::size_t nal_pos = i + 3;
        if (nal_pos < size) {
          res.nal_types.push_back((data[nal_pos] >> 1) & 0x3F);
        }
        i += 3;
      } else {
        ++i;
      }
    }
    return res;
  };

  struct profile_case_t {
    const char *label;
    int width;
    int height;
    int fps;
    int bitrate_kbps;
  };

  const std::vector<profile_case_t> cases {
    {"1080p60_30M_C05", 1920, 1080, 60, 30000},
    {"4K120_150M_C10", 3840, 2160, 120, 150000},
  };

  for (const auto &tc : cases) {
    SCOPED_TRACE(tc.label);
    constexpr int kPoolSize = 4;
    std::vector<pixel_buffer_guard_t> low_pool, scA_pool, scB_pool;
    for (int i = 0; i < kPoolSize; ++i) {
      low_pool.push_back(make_iosurface_pixel_buffer(tc.width, tc.height, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange));
      scA_pool.push_back(make_iosurface_pixel_buffer(tc.width, tc.height, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange));
      scB_pool.push_back(make_iosurface_pixel_buffer(tc.width, tc.height, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange));
      ASSERT_NE(low_pool.back().pb, nullptr);
      ASSERT_NE(scA_pool.back().pb, nullptr);
      ASSERT_NE(scB_pool.back().pb, nullptr);
      fill_scene_nv12(low_pool.back().pb, 0, static_cast<std::uint32_t>(i));
      fill_scene_nv12(scA_pool.back().pb, 1, static_cast<std::uint32_t>(i));
      fill_scene_nv12(scB_pool.back().pb, 2, static_cast<std::uint32_t>(i));
    }

    auto cfg = make_base_config(tc.width, tc.height, tc.fps, tc.bitrate_kbps, 1, 0);
    auto device = std::make_unique<platf::vt_encode_device_t>();
    device->colorspace = {video::colorspace_e::rec709, false, 8};

    auto session = video::make_vt_encode_session(nullptr, video::videotoolbox, cfg, tc.width, tc.height, std::move(device));
    ASSERT_NE(session, nullptr);

    struct seg_t {
      double dur_sec;
      int kind;
    };
    const std::vector<seg_t> segs {
      {0.50, 0},
      {0.333, 1},
      {0.333, 2},
      {0.50, 0},
      {0.333, 1},
      {0.333, 2},
    };
    struct frame_plan_t {
      CVPixelBufferRef pb;
      bool is_cut;
      bool force_idr;
    };
    std::vector<frame_plan_t> plan;
    const int forced_idr_idx = static_cast<int>(std::round(1.83 * tc.fps));
    int phase = 0;
    int idx = 0;
    for (const auto &seg : segs) {
      const int n = std::max(1, static_cast<int>(std::round(seg.dur_sec * tc.fps)));
      const auto &pool = (seg.kind == 0) ? low_pool : (seg.kind == 1 ? scA_pool : scB_pool);
      for (int j = 0; j < n; ++j) {
        const bool is_cut = (phase > 0 && j == 0 && seg.kind != 0);
        const bool force_idr = (idx == 0 || idx == forced_idr_idx);
        plan.push_back({pool[static_cast<std::size_t>(j) % pool.size()].pb, is_cut, force_idr});
        ++idx;
      }
      ++phase;
    }

    auto queue = make_isolated_packet_queue();
    std::vector<video::packet_t> packets;
    std::vector<double> enc_ms;
    std::vector<int64_t> emit_us;
    packets.reserve(plan.size());
    enc_ms.reserve(plan.size());
    emit_us.reserve(plan.size());

    const auto start_tp = std::chrono::steady_clock::now();
    std::thread consumer([&]() {
      while (packets.size() < plan.size()) {
        auto pkt = queue->pop(std::chrono::seconds(5));
        if (!pkt) {
          break;
        }
        const auto now = std::chrono::steady_clock::now();
        if (pkt->frame_timestamp) {
          enc_ms.push_back(std::chrono::duration<double, std::milli>(now - *pkt->frame_timestamp).count());
        }
        emit_us.push_back(std::chrono::duration_cast<std::chrono::microseconds>(now - start_tp).count());
        packets.push_back(std::move(pkt));
      }
    });

    const auto frame_period = std::chrono::microseconds(1'000'000 / tc.fps);
    auto next_tick = start_tp;
    for (std::size_t i = 0; i < plan.size(); ++i) {
      if (i > 0) {
        next_tick += frame_period;
        if (std::chrono::steady_clock::now() < next_tick) {
          std::this_thread::sleep_until(next_tick);
        }
      }
      if (plan[i].force_idr) {
        session->request_idr_frame();
      } else {
        session->request_normal_frame();
      }
      const auto submit_tp = std::chrono::steady_clock::now();
      ASSERT_EQ(session->encode_pixel_buffer(plan[i].pb, static_cast<int64_t>(i + 1), queue, nullptr, submit_tp), 0);
    }
    ASSERT_EQ(session->flush(), 0);
    consumer.join();

    // Zero frame drops
    ASSERT_EQ(packets.size(), plan.size()) << tc.label << " dropped frame(s) under MOTION-005 scene cuts";

    // Audit EVERY single Access Unit (NALU types, parameter sets, 4-byte Annex-B start codes)
    int idr_count = 0;
    int unsolicited_kf = 0;
    std::size_t idr0_bytes = 0;
    std::size_t mid_idr_bytes = 0;
    std::size_t cut_p_max_bytes = 0;
    std::size_t max_p_bytes = 0;
    std::vector<std::size_t> all_bytes;
    all_bytes.reserve(packets.size());

    for (std::size_t i = 0; i < packets.size(); ++i) {
      const auto &pkt = packets[i];
      ASSERT_NE(pkt, nullptr);
      ASSERT_GT(pkt->data_size(), 4u);
      // Must begin with a 4-byte Annex-B start code
      EXPECT_EQ(pkt->data()[0], 0x00);
      EXPECT_EQ(pkt->data()[1], 0x00);
      EXPECT_EQ(pkt->data()[2], 0x00);
      EXPECT_EQ(pkt->data()[3], 0x01);

      const auto audit = audit_annexb_hevc(pkt->data(), pkt->data_size());
      EXPECT_EQ(audit.start_codes_3b, 0) << tc.label << " frame " << (i + 1) << " emitted 3-byte start code";
      EXPECT_GT(audit.start_codes_4b, 0) << tc.label << " frame " << (i + 1) << " missing 4-byte start code";

      if (pkt->is_idr()) {
        ++idr_count;
        if (!plan[i].force_idr) {
          ++unsolicited_kf;
        }
        EXPECT_TRUE(has_nal_type(audit.nal_types, 32)) << tc.label << " missing VPS on IDR frame " << (i + 1);
        EXPECT_TRUE(has_nal_type(audit.nal_types, 33)) << tc.label << " missing SPS on IDR frame " << (i + 1);
        EXPECT_TRUE(has_nal_type(audit.nal_types, 34)) << tc.label << " missing PPS on IDR frame " << (i + 1);
        const bool has_clean_idr = has_nal_type(audit.nal_types, 19) || has_nal_type(audit.nal_types, 20);
        EXPECT_TRUE(has_clean_idr) << tc.label << " keyframe " << (i + 1) << " missing IDR_W_RADL(19)/IDR_N_LP(20)";
        // AllowOpenGOP=false: must never emit CRA(21) or BLA(16-18)
        EXPECT_FALSE(has_nal_type(audit.nal_types, 21)) << tc.label << " unexpected CRA(21) on frame " << (i + 1);
        EXPECT_FALSE(has_nal_type(audit.nal_types, 16) || has_nal_type(audit.nal_types, 17) || has_nal_type(audit.nal_types, 18))
          << tc.label << " unexpected BLA on frame " << (i + 1);
        if (i == 0) {
          idr0_bytes = pkt->data_size();
        } else {
          mid_idr_bytes = std::max(mid_idr_bytes, pkt->data_size());
        }
      } else {
        EXPECT_FALSE(plan[i].force_idr) << tc.label << " forced IDR frame " << (i + 1) << " was not marked keyframe";
        // Non-keyframe Access Units must never smuggle IRAP (16..21) without parameter sets
        for (int nt : audit.nal_types) {
          EXPECT_FALSE(nt >= 16 && nt <= 21) << tc.label << " unexpected IRAP NALU type=" << nt << " on non-IDR frame " << (i + 1);
        }
        if (plan[i].is_cut) {
          cut_p_max_bytes = std::max(cut_p_max_bytes, pkt->data_size());
        }
        max_p_bytes = std::max(max_p_bytes, pkt->data_size());
      }
      all_bytes.push_back(pkt->data_size());
    }

    EXPECT_EQ(idr_count, 2) << tc.label << " expected strictly 2 IDRs (initial + mid-stream forced)";
    EXPECT_EQ(unsolicited_kf, 0) << tc.label << " emitted unsolicited keyframe(s) on scene cut";

    // Sliding window bursts (100ms & 200ms) and percentiles
    auto max_window_bytes = [&](int64_t win_us) -> std::size_t {
      std::size_t best = 0;
      for (std::size_t i = 1; i < packets.size(); ++i) {
        std::size_t sum = 0;
        for (std::size_t j = i; j < packets.size(); ++j) {
          if (emit_us[j] - emit_us[i] >= win_us) {
            break;
          }
          sum += packets[j]->data_size();
        }
        best = std::max(best, sum);
      }
      return best;
    };

    std::vector<std::size_t> sorted_bytes = all_bytes;
    std::sort(sorted_bytes.begin(), sorted_bytes.end());
    auto pct_bytes = [&](double p) -> std::size_t {
      const std::size_t k = std::min(sorted_bytes.size() - 1, static_cast<std::size_t>(std::ceil(sorted_bytes.size() * p)) - 1);
      return sorted_bytes[k];
    };
    const std::size_t total_bytes = std::accumulate(all_bytes.begin() + 1, all_bytes.end(), std::size_t {0});
    const double total_dur_sec = std::max(0.001, static_cast<double>(emit_us.back() - emit_us[1] + frame_period.count()) / 1e6);
    const double avg_mbps = (static_cast<double>(total_bytes) * 8.0 / 1e6) / total_dur_sec;
    const auto enc_stats = compute_latency_stats(enc_ms);
    const std::size_t w100 = max_window_bytes(100'000);
    const std::size_t w200 = max_window_bytes(200'000);

    std::cout << "\n[VT MOTION-005 " << tc.label << "] frames=" << packets.size()
              << " drops=0 idr=" << idr_count << " unsol_kf=" << unsolicited_kf
              << std::fixed << std::setprecision(1)
              << " | idr0=" << (idr0_bytes / 1024.0) << "KB midI=" << (mid_idr_bytes / 1024.0) << "KB"
              << " cutP=" << (cut_p_max_bytes / 1024.0) << "KB maxP=" << (max_p_bytes / 1024.0) << "KB"
              << " p95=" << (pct_bytes(0.95) / 1024.0) << "KB p99=" << (pct_bytes(0.99) / 1024.0) << "KB"
              << " | w100ms=" << (w100 / 1024.0) << "KB w200ms=" << (w200 / 1024.0) << "KB"
              << " | avg=" << avg_mbps << "Mbps"
              << " enc=" << enc_stats.avg_ms << "/" << enc_stats.max_ms << "ms\n";

    RecordProperty(std::string(tc.label) + "_max_p_bytes", std::to_string(max_p_bytes));
    RecordProperty(std::string(tc.label) + "_w100ms_bytes", std::to_string(w100));
    RecordProperty(std::string(tc.label) + "_w200ms_bytes", std::to_string(w200));

    // Full-stream and mid-stream (starting at forced IDR) FFmpeg HEVC decode cleanliness
    const auto full_decode = decode_packets_with_ffmpeg(AV_CODEC_ID_HEVC, packets, 0);
    EXPECT_EQ(full_decode.send_errors, 0) << tc.label;
    EXPECT_EQ(full_decode.receive_errors, 0) << tc.label;
    EXPECT_EQ(full_decode.corrupt_frames, 0) << tc.label;
    EXPECT_EQ(full_decode.decoded_frames, static_cast<int>(packets.size())) << tc.label;
    EXPECT_EQ(full_decode.width, tc.width) << tc.label;
    EXPECT_EQ(full_decode.height, tc.height) << tc.label;

    const auto mid_decode = decode_packets_with_ffmpeg(AV_CODEC_ID_HEVC, packets, static_cast<std::size_t>(forced_idr_idx));
    EXPECT_EQ(mid_decode.send_errors, 0) << tc.label;
    EXPECT_EQ(mid_decode.receive_errors, 0) << tc.label;
    EXPECT_EQ(mid_decode.corrupt_frames, 0) << tc.label;
    EXPECT_EQ(mid_decode.decoded_frames, static_cast<int>(packets.size()) - forced_idr_idx) << tc.label;
  }
}

#endif  // __APPLE__
