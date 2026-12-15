/**
 * @file src/platform/macos/vt_encoder.mm
 * @brief Native macOS VTCompressionSession encoder implementation.
 */
#include "src/platform/macos/vt_encoder.h"

// standard includes
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <limits>
#include <mutex>
#include <utility>

// platform includes
#include <CoreFoundation/CoreFoundation.h>
#include <VideoToolbox/VideoToolbox.h>
#include <mach/mach_time.h>

// local includes
#include "src/cbs.h"
#include "src/config.h"
#include "src/logging.h"
#include "src/platform/macos/av_img_t.h"
#include "src/platform/macos/hdr_dynamic_metadata.h"
#include "src/platform/macos/hdr_luminance_analyzer.h"
#include "src/utility.h"

using namespace std::literals;

namespace platf {
  namespace {
    OSType select_vt_cv_pixel_format(pix_fmt_e pix_fmt, bool is_10bit, bool full_range) {
      const bool is_444 = (pix_fmt == pix_fmt_e::ayuv || pix_fmt == pix_fmt_e::yuv444p16);
      if (is_444) {
        if (is_10bit) {
          return full_range ?
                   kCVPixelFormatType_444YpCbCr10BiPlanarFullRange :
                   kCVPixelFormatType_444YpCbCr10BiPlanarVideoRange;
        }
        return full_range ?
                 kCVPixelFormatType_444YpCbCr8BiPlanarFullRange :
                 kCVPixelFormatType_444YpCbCr8BiPlanarVideoRange;
      }

      if (is_10bit) {
        return full_range ?
                 kCVPixelFormatType_420YpCbCr10BiPlanarFullRange :
                 kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange;
      }
      return full_range ?
               kCVPixelFormatType_420YpCbCr8BiPlanarFullRange :
               kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
    }
  }  // namespace

  vt_encode_device_t::~vt_encode_device_t() {
    void *old_buffer = nullptr;
    {
      std::lock_guard<std::mutex> lk(buffer_mtx_);
      old_buffer = pixel_buffer_;
      pixel_buffer_ = nullptr;
    }
    if (old_buffer) {
      CFRelease(old_buffer);
    }
  }

  int vt_encode_device_t::init(
    void *display,
    pix_fmt_e pix_fmt,
    resolution_fn_t resolution_fn,
    pixel_format_fn_t pixel_format_fn
  ) {
    display_ = display;
    pix_fmt_ = pix_fmt;
    resolution_fn_ = std::move(resolution_fn);
    pixel_format_fn_ = std::move(pixel_format_fn);

    // Apply initial capture pixel format immediately; configure_capture() refines
    // full-range vs video-range once colorspace is populated.
    if (pixel_format_fn_) {
      const bool is_10bit = (pix_fmt == pix_fmt_e::p010 || pix_fmt == pix_fmt_e::yuv444p16);
      const OSType initial_fmt = select_vt_cv_pixel_format(pix_fmt, is_10bit, false);
      pixel_format_fn_(display_, initial_fmt);
    }
    return 0;
  }

  void vt_encode_device_t::configure_capture(int width, int height, const video::sunshine_colorspace_t &cs) {
    colorspace = cs;

    const bool is_10bit = (pix_fmt_ == pix_fmt_e::p010 ||
                           pix_fmt_ == pix_fmt_e::yuv444p16 ||
                           cs.bit_depth == 10);
    const OSType cv_fmt = select_vt_cv_pixel_format(pix_fmt_, is_10bit, cs.full_range);

    if (pixel_format_fn_) {
      pixel_format_fn_(display_, cv_fmt);
    }
    if (resolution_fn_ && width > 0 && height > 0) {
      resolution_fn_(display_, width, height);
    }
  }

  int vt_encode_device_t::convert(platf::img_t &img) {
    auto *av_img = dynamic_cast<av_img_t *>(&img);
    if (!av_img || !av_img->pixel_buffer || !av_img->pixel_buffer->buf) {
      return -1;
    }
    return set_pixel_buffer(av_img->pixel_buffer->buf);
  }

  void *vt_encode_device_t::retain_pixel_buffer() const {
    std::lock_guard<std::mutex> lk(buffer_mtx_);
    if (!pixel_buffer_) {
      return nullptr;
    }
    return const_cast<void *>(CFRetain(pixel_buffer_));
  }

  int vt_encode_device_t::set_pixel_buffer(void *pixel_buffer) {
    if (!pixel_buffer) {
      return -1;
    }

    CFRetain(pixel_buffer);
    void *old_buffer = nullptr;
    {
      std::lock_guard<std::mutex> lk(buffer_mtx_);
      old_buffer = pixel_buffer_;
      pixel_buffer_ = pixel_buffer;
    }
    if (old_buffer) {
      CFRelease(old_buffer);
    }
    return 0;
  }
}  // namespace platf

namespace video::vt {
  namespace {
    constexpr std::array<std::uint8_t, 4> kAnnexBStartCode {0x00, 0x00, 0x00, 0x01};

    void write_be16(std::uint8_t *dst, std::uint16_t v) {
      dst[0] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
      dst[1] = static_cast<std::uint8_t>(v & 0xFFu);
    }

    void write_be32(std::uint8_t *dst, std::uint32_t v) {
      dst[0] = static_cast<std::uint8_t>((v >> 24) & 0xFFu);
      dst[1] = static_cast<std::uint8_t>((v >> 16) & 0xFFu);
      dst[2] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
      dst[3] = static_cast<std::uint8_t>(v & 0xFFu);
    }
  }  // namespace

  int64_t update_svc_ewma_us(int64_t prev_est_us, int64_t submit_us, int64_t prev_done_us, int64_t done_us) {
    if (submit_us < 0 || done_us <= submit_us) {
      return prev_est_us;
    }
    const int64_t start_us = std::max(submit_us, prev_done_us);
    const int64_t svc_us = done_us - start_us;
    if (svc_us <= 0 || svc_us >= 100'000) {
      return prev_est_us;
    }
    if (prev_est_us <= 0) {
      return svc_us;
    }
    return (prev_est_us * 4 + svc_us) / 5;
  }

  namespace {
    uint64_t ns_to_mach_ticks(int64_t ns) {
      if (ns <= 0) {
        return 0;
      }
      static const mach_timebase_info_data_t tb = []() {
        mach_timebase_info_data_t info {};
        mach_timebase_info(&info);
        if (info.numer == 0) {
          info.numer = 1;
          info.denom = 1;
        }
        return info;
      }();
      return static_cast<uint64_t>(
        (static_cast<unsigned __int128>(ns) * static_cast<unsigned __int128>(tb.denom)) /
        static_cast<unsigned __int128>(tb.numer)
      );
    }
  }  // namespace

  int64_t compute_jit_wait_us(
    int in_flight,
    int64_t now_us,
    int64_t last_submit_us,
    int64_t last_done_us,
    int64_t svc_est_us,
    int64_t jit_lead_us,
    int64_t expected_frame_interval_us
  ) {
    if (in_flight != 1 || svc_est_us <= jit_lead_us) {
      return 0;
    }
    if (expected_frame_interval_us > 0 &&
        svc_est_us * 100 < expected_frame_interval_us * kJitSaturationThresholdPct) {
      return 0;
    }
    const int64_t active_start_us = std::max(last_submit_us, last_done_us);
    if (active_start_us < 0) {
      return 0;
    }
    const int64_t due_us = active_start_us + svc_est_us - jit_lead_us;
    const int64_t wait_us = due_us - now_us;
    if (wait_us <= 0) {
      return 0;
    }
    return std::min(wait_us, kMaxJitWaitUs);
  }

  bool tag_untagged_ycbcr_colorimetry(
    CVPixelBufferRef pixel_buffer,
    CFStringRef primaries,
    CFStringRef transfer,
    CFStringRef matrix
  ) {
    if (!pixel_buffer || !primaries || !transfer || !matrix || !CVPixelBufferIsPlanar(pixel_buffer)) {
      return false;
    }
    auto has_attachment = [pixel_buffer](CFStringRef key) {
      if (CFTypeRef existing = CVBufferCopyAttachment(pixel_buffer, key, nullptr)) {
        CFRelease(existing);
        return true;
      }
      return false;
    };
    if (has_attachment(kCVImageBufferColorPrimariesKey) ||
        has_attachment(kCVImageBufferTransferFunctionKey) ||
        has_attachment(kCVImageBufferYCbCrMatrixKey)) {
      return false;
    }
    CVBufferSetAttachment(pixel_buffer, kCVImageBufferColorPrimariesKey, primaries, kCVAttachmentMode_ShouldPropagate);
    CVBufferSetAttachment(pixel_buffer, kCVImageBufferTransferFunctionKey, transfer, kCVAttachmentMode_ShouldPropagate);
    CVBufferSetAttachment(pixel_buffer, kCVImageBufferYCbCrMatrixKey, matrix, kCVAttachmentMode_ShouldPropagate);
    return true;
  }

  bool align_sdr_ycbcr_colorimetry(
    CVPixelBufferRef pixel_buffer,
    CFStringRef primaries,
    CFStringRef transfer,
    CFStringRef matrix
  ) {
    if (!pixel_buffer || !primaries || !transfer || !matrix || !CVPixelBufferIsPlanar(pixel_buffer)) {
      return false;
    }
    auto copy_matches = [pixel_buffer](CFStringRef key, CFStringRef expected, bool &present) {
      if (CFTypeRef existing = CVBufferCopyAttachment(pixel_buffer, key, nullptr)) {
        present = true;
        const bool eq = CFEqual(existing, expected);
        CFRelease(existing);
        return eq;
      }
      present = false;
      return false;
    };
    auto has_key = [pixel_buffer](CFStringRef key) {
      if (CFTypeRef existing = CVBufferCopyAttachment(pixel_buffer, key, nullptr)) {
        CFRelease(existing);
        return true;
      }
      return false;
    };

    bool ym_present = false;
    const bool ym_matches = copy_matches(kCVImageBufferYCbCrMatrixKey, matrix, ym_present);
    if (ym_present && !ym_matches) {
      // Preserve genuinely mismatched YCbCr matrix so VideoToolbox performs accurate matrix
      // conversion instead of introducing a hue shift.
      return false;
    }

    bool cp_present = false;
    bool tf_present = false;
    const bool cp_matches = copy_matches(kCVImageBufferColorPrimariesKey, primaries, cp_present);
    const bool tf_matches = copy_matches(kCVImageBufferTransferFunctionKey, transfer, tf_present);
    const bool has_icc = has_key(kCVImageBufferICCProfileKey);
    const bool has_cgcs = has_key(kCVImageBufferCGColorSpaceKey);
    if (cp_matches && tf_matches && ym_matches && !has_icc && !has_cgcs) {
      return false;
    }

    if (has_icc) {
      CVBufferRemoveAttachment(pixel_buffer, kCVImageBufferICCProfileKey);
    }
    if (has_cgcs) {
      CVBufferRemoveAttachment(pixel_buffer, kCVImageBufferCGColorSpaceKey);
    }
    CVBufferSetAttachment(pixel_buffer, kCVImageBufferColorPrimariesKey, primaries, kCVAttachmentMode_ShouldPropagate);
    CVBufferSetAttachment(pixel_buffer, kCVImageBufferTransferFunctionKey, transfer, kCVAttachmentMode_ShouldPropagate);
    CVBufferSetAttachment(pixel_buffer, kCVImageBufferYCbCrMatrixKey, matrix, kCVAttachmentMode_ShouldPropagate);
    return true;
  }

  int resolve_ref_buffer_count(int video_format, int num_ref_frames) {
    if (video_format == 0) {
      // H.264 on Apple Silicon: 1 triggers all-IDR output, unset can stall M1 after initial IDR.
      return std::max(2, num_ref_frames);
    }
    // HEVC: retain single reference frame by default unless client asks for more.
    return num_ref_frames > 0 ? num_ref_frames : 1;
  }

  dual_data_rate_limits_t compute_data_rate_limits(
    int bitrate_kbps,
    bool is_hevc,
    bool allow_sub_mbps
  ) {
    if (!is_hevc) {
      // Omit DataRateLimits on Apple Silicon H.264: setting DRL (or CBR) triggers a hardware
      // rate-controller latch bug on scene cuts that permanently explodes bitrate 4-14x.
      return {{0, 0.0}, {0, 0.0}};
    }

    constexpr double kSustainedWindowSec = 1.0;
    constexpr double kShortBurstWindowSec = 0.20;
    // Cap short-window burst well below Chrome WebRTC's hardcoded H26xPacketBuffer::kBufferSize
    // (2048 RTP packets ≈ 2.4 MB at 1200B MTU) so Apple VT's ~25-40% soft-limit overshoot on 4K
    // hard cuts cannot overflow the receiver packet buffer (0% loss, 3-6s PLI freeze).
    // Preserves the exact sustained peak rate by shrinking short_window_sec proportionally.
    constexpr std::int64_t kMaxShortBurstBytes = 1'200'000;
    constexpr int kLowBitrateKbps = 15000;
    constexpr int kHighBitrateKbps = 30000;
    constexpr double kLowMultiplier = 1.25;
    constexpr double kHighMultiplier = 1.40;

    const int clamped_kbps = allow_sub_mbps ?
                               std::clamp(bitrate_kbps, 50, 800000) :
                               clamp_bitrate_kbps(bitrate_kbps);
    double multiplier = kLowMultiplier;
    if (clamped_kbps >= kHighBitrateKbps) {
      multiplier = kHighMultiplier;
    } else if (clamped_kbps > kLowBitrateKbps) {
      const double t = static_cast<double>(clamped_kbps - kLowBitrateKbps) /
                       static_cast<double>(kHighBitrateKbps - kLowBitrateKbps);
      multiplier = kLowMultiplier + t * (kHighMultiplier - kLowMultiplier);
    }

    const std::int64_t bps64 = static_cast<std::int64_t>(clamped_kbps) * 1000LL;
    const double bytes_per_sec = (static_cast<double>(bps64) / 8.0) * multiplier;
    if (allow_sub_mbps && clamped_kbps < 1000) {
      const std::int64_t sustained_bytes = std::max<std::int64_t>(
        4096,
        static_cast<std::int64_t>(bytes_per_sec * kSustainedWindowSec)
      );
      return {{sustained_bytes, kSustainedWindowSec}, {0, 0.0}};
    }

    const std::int64_t sustained_bytes = std::max<std::int64_t>(
      65536,
      static_cast<std::int64_t>(bytes_per_sec * kSustainedWindowSec)
    );
    std::int64_t short_burst_bytes = std::max<std::int64_t>(
      16384,
      static_cast<std::int64_t>(bytes_per_sec * kShortBurstWindowSec)
    );
    double short_window_sec = kShortBurstWindowSec;
    if (short_burst_bytes > kMaxShortBurstBytes) {
      short_burst_bytes = kMaxShortBurstBytes;
      short_window_sec = static_cast<double>(short_burst_bytes) / bytes_per_sec;
    }
    return {{sustained_bytes, kSustainedWindowSec}, {short_burst_bytes, short_window_sec}};
  }

  bool should_use_vt_realtime(
    bool config_realtime,
    bool is_hevc,
    int width,
    int height,
    double expected_fps
  ) {
    (void) config_realtime;
    (void) is_hevc;
    (void) width;
    (void) height;
    (void) expected_fps;
    // Empirically verified on Apple Silicon M4 (macOS 26) across 1080p60/144, 2K120/144,
    // 3440x1440@120 (4:2:0 & 4:4:4), and 4K90/120 for both H.264 and HEVC:
    // RealTime=false + MaximizePowerEfficiency=false + AllowFrameReordering=false +
    // PrioritizeEncodingSpeedOverQuality=true matches or beats RealTime=true latency while
    // completely eliminating (1) the ~5s Media Engine power governor downclocking and
    // (2) low-bitrate (<10 Mbps) VBV hard frame drops.
    return false;
  }

  int clamp_bitrate_kbps(int bitrate_kbps, int max_bitrate_kbps) {
    int effective = bitrate_kbps;
    if (max_bitrate_kbps > 0) {
      effective = std::min(effective, max_bitrate_kbps);
    }
    return std::clamp(effective, 1000, 800000);
  }

  bool avcc_to_annexb(const std::uint8_t *data, std::size_t size, int nal_length_size, std::vector<std::uint8_t> &out) {
    if (!data || size == 0) {
      return false;
    }
    if (nal_length_size != 1 && nal_length_size != 2 && nal_length_size != 4) {
      return false;
    }

    const std::size_t orig_size = out.size();
    const std::size_t hdr_len = static_cast<std::size_t>(nal_length_size);
    std::size_t offset = 0;

    while (offset < size) {
      if (size - offset < hdr_len) {
        out.resize(orig_size);
        return false;
      }

      std::size_t nal_size = 0;
      for (std::size_t i = 0; i < hdr_len; ++i) {
        nal_size = (nal_size << 8) | static_cast<std::size_t>(data[offset + i]);
      }
      offset += hdr_len;

      if (nal_size == 0 || nal_size > size - offset) {
        out.resize(orig_size);
        return false;
      }

      out.insert(out.end(), kAnnexBStartCode.begin(), kAnnexBStartCode.end());
      out.insert(out.end(), data + offset, data + offset + nal_size);
      offset += nal_size;
    }

    return out.size() > orig_size;
  }

  bool avcc_to_annexb_hevc(
    const std::uint8_t *data,
    std::size_t size,
    int nal_length_size,
    std::vector<std::uint8_t> &out,
    bool strip_unspec62,
    const std::uint8_t *prefix_sei_data,
    std::size_t prefix_sei_size,
    const std::uint8_t *prefix_sei2_data,
    std::size_t prefix_sei2_size,
    bool *out_saw_vcl
  ) {
    if (out_saw_vcl) {
      *out_saw_vcl = false;
    }
    if (!data || size == 0) {
      return false;
    }
    if (nal_length_size != 1 && nal_length_size != 2 && nal_length_size != 4) {
      return false;
    }

    const std::size_t orig_size = out.size();
    const std::size_t hdr_len = static_cast<std::size_t>(nal_length_size);
    std::size_t offset = 0;
    bool inserted_prefix = false;
    bool saw_vcl = false;

    while (offset < size) {
      if (size - offset < hdr_len) {
        out.resize(orig_size);
        return false;
      }

      std::size_t nal_size = 0;
      for (std::size_t i = 0; i < hdr_len; ++i) {
        nal_size = (nal_size << 8) | static_cast<std::size_t>(data[offset + i]);
      }
      offset += hdr_len;

      if (nal_size == 0 || nal_size > size - offset) {
        out.resize(orig_size);
        return false;
      }

      const std::uint8_t *nal_ptr = data + offset;
      const std::uint8_t nal_type = static_cast<std::uint8_t>((nal_ptr[0] >> 1) & 0x3Fu);
      offset += nal_size;

      if (strip_unspec62 && nal_type == 62u) {
        continue;
      }

      if (nal_type <= 31u) {
        saw_vcl = true;
        if (!inserted_prefix) {
          if (prefix_sei_data && prefix_sei_size > 0) {
            out.insert(out.end(), prefix_sei_data, prefix_sei_data + prefix_sei_size);
          }
          if (prefix_sei2_data && prefix_sei2_size > 0) {
            out.insert(out.end(), prefix_sei2_data, prefix_sei2_data + prefix_sei2_size);
          }
          inserted_prefix = true;
        }
      }

      out.insert(out.end(), kAnnexBStartCode.begin(), kAnnexBStartCode.end());
      out.insert(out.end(), nal_ptr, nal_ptr + nal_size);
    }

    if (out_saw_vcl) {
      *out_saw_vcl = saw_vcl;
    }
    return out.size() > orig_size;
  }

  bool serialize_param_sets_annexb(
    const std::vector<std::pair<const std::uint8_t *, std::size_t>> &param_sets,
    std::vector<std::uint8_t> &out
  ) {
    if (param_sets.empty()) {
      return false;
    }

    const std::size_t orig_size = out.size();
    for (const auto &[ptr, len] : param_sets) {
      if (!ptr || len == 0) {
        out.resize(orig_size);
        return false;
      }
      out.insert(out.end(), kAnnexBStartCode.begin(), kAnnexBStartCode.end());
      out.insert(out.end(), ptr, ptr + len);
    }

    return true;
  }

  bool extract_param_sets_annexb(
    CMFormatDescriptionRef format_desc,
    bool is_hevc,
    std::vector<std::uint8_t> &out,
    int *out_nal_length_size
  ) {
    if (!format_desc) {
      return false;
    }

    std::size_t param_count = 0;
    int nal_header_len = 0;
    OSStatus status = noErr;

    if (is_hevc) {
      status = CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(
        format_desc,
        0,
        nullptr,
        nullptr,
        &param_count,
        &nal_header_len
      );
    } else {
      status = CMVideoFormatDescriptionGetH264ParameterSetAtIndex(
        format_desc,
        0,
        nullptr,
        nullptr,
        &param_count,
        &nal_header_len
      );
    }

    if (status != noErr || param_count == 0) {
      return false;
    }
    if (nal_header_len != 1 && nal_header_len != 2 && nal_header_len != 4) {
      return false;
    }
    if (out_nal_length_size) {
      *out_nal_length_size = nal_header_len;
    }

    const std::size_t orig_size = out.size();
    for (std::size_t i = 0; i < param_count; ++i) {
      const std::uint8_t *ps_ptr = nullptr;
      std::size_t ps_size = 0;
      if (is_hevc) {
        status = CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(
          format_desc,
          i,
          &ps_ptr,
          &ps_size,
          nullptr,
          nullptr
        );
      } else {
        status = CMVideoFormatDescriptionGetH264ParameterSetAtIndex(
          format_desc,
          i,
          &ps_ptr,
          &ps_size,
          nullptr,
          nullptr
        );
      }

      if (status != noErr || !ps_ptr || ps_size == 0) {
        out.resize(orig_size);
        return false;
      }

      out.insert(out.end(), kAnnexBStartCode.begin(), kAnnexBStartCode.end());
      out.insert(out.end(), ps_ptr, ps_ptr + ps_size);
    }

    return true;
  }

  std::optional<std::array<std::uint8_t, 24>> pack_hdr10_mdcv(const SS_HDR_METADATA &metadata) {
    if (metadata.displayPrimaries[0].x == 0 || metadata.maxDisplayLuminance == 0) {
      return std::nullopt;
    }

    // ISO/IEC 23008-2 D.2.28 mastering_display_colour_volume SEI payload:
    // Primaries are ordered Green, Blue, Red (NOT RGB!).
    // SS_HDR_METADATA::displayPrimaries is ordered [0]=Red, [1]=Green, [2]=Blue.
    std::array<std::uint8_t, 24> out {};
    write_be16(&out[0], metadata.displayPrimaries[1].x);  // Green X
    write_be16(&out[2], metadata.displayPrimaries[1].y);  // Green Y
    write_be16(&out[4], metadata.displayPrimaries[2].x);  // Blue X
    write_be16(&out[6], metadata.displayPrimaries[2].y);  // Blue Y
    write_be16(&out[8], metadata.displayPrimaries[0].x);  // Red X
    write_be16(&out[10], metadata.displayPrimaries[0].y);  // Red Y
    write_be16(&out[12], metadata.whitePoint.x);  // White X
    write_be16(&out[14], metadata.whitePoint.y);  // White Y

    const std::uint32_t max_lum = static_cast<std::uint32_t>(metadata.maxDisplayLuminance) * 10000u;
    const std::uint32_t min_lum = static_cast<std::uint32_t>(metadata.minDisplayLuminance);
    write_be32(&out[16], max_lum);
    write_be32(&out[20], min_lum);

    return out;
  }

  std::optional<std::array<std::uint8_t, 4>> pack_hdr10_clli(const SS_HDR_METADATA &metadata) {
    if (metadata.maxContentLightLevel == 0 && metadata.maxFrameAverageLightLevel == 0) {
      return std::nullopt;
    }

    std::array<std::uint8_t, 4> out {};
    write_be16(&out[0], metadata.maxContentLightLevel);
    write_be16(&out[2], metadata.maxFrameAverageLightLevel);
    return out;
  }

  bool patch_nal_in_place(
    std::vector<std::uint8_t> &buffer,
    const std::uint8_t *old_nal,
    std::size_t old_size,
    const std::uint8_t *new_nal,
    std::size_t new_size,
    std::size_t max_search_len
  ) {
    const std::size_t search_limit = std::min(buffer.size(), max_search_len);
    if (!old_nal || old_size == 0 || !new_nal || new_size == 0 || search_limit < old_size) {
      return false;
    }

    auto search_end = buffer.begin() + static_cast<std::ptrdiff_t>(search_limit);
    auto pos = std::search(buffer.begin(), search_end, old_nal, old_nal + old_size);
    if (pos == search_end) {
      return false;
    }

    const auto offset = static_cast<std::size_t>(std::distance(buffer.begin(), pos));
    if (new_size == old_size) {
      std::memcpy(buffer.data() + offset, new_nal, new_size);
    } else {
      std::vector<std::uint8_t> patched;
      patched.reserve(buffer.size() - old_size + new_size);
      patched.insert(patched.end(), buffer.begin(), pos);
      patched.insert(patched.end(), new_nal, new_nal + new_size);
      patched.insert(patched.end(), pos + static_cast<std::ptrdiff_t>(old_size), buffer.end());
      buffer.swap(patched);
    }
    return true;
  }
}  // namespace video::vt

namespace video {
  namespace {
    struct frame_ctx_t {
      int64_t frame_nr;
      std::optional<std::chrono::steady_clock::time_point> frame_timestamp;
      void *channel_data;
      safe::mail_raw_t::queue_t<packet_t> packets;
      encode_session_t *owner {nullptr};
      int64_t submit_us {-1};
      bool requested_idr {false};
    };

    OSStatus set_vt_bool(VTCompressionSessionRef session, CFStringRef key, bool value) {
      return VTSessionSetProperty(session, key, value ? kCFBooleanTrue : kCFBooleanFalse);
    }

    OSStatus set_vt_int(VTCompressionSessionRef session, CFStringRef key, int value) {
      CFNumberRef num = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &value);
      if (!num) {
        return kVTAllocationFailedErr;
      }
      OSStatus status = VTSessionSetProperty(session, key, num);
      CFRelease(num);
      return status;
    }

    OSStatus set_vt_double(VTCompressionSessionRef session, CFStringRef key, double value) {
      CFNumberRef num = CFNumberCreate(kCFAllocatorDefault, kCFNumberDoubleType, &value);
      if (!num) {
        return kVTAllocationFailedErr;
      }
      OSStatus status = VTSessionSetProperty(session, key, num);
      CFRelease(num);
      return status;
    }

    /**
     * @brief Apply AverageBitRate (plus codec-appropriate DataRateLimits for HEVC).
     *
     * HEVC uses dual-tuple DataRateLimits (1.0s sustained + 0.20s short-window peak cap,
     * 1.25x at <=15 Mbps smoothly rising to 1.40x at >=30 Mbps) so hard scene-cut bursts are
     * tamed by ~28-31% on Apple Silicon with zero drops while steady-state throughput reaches
     * full target across 5-150 Mbps. H.264 omits DataRateLimits to avoid the Apple Silicon
     * scene-cut leaky-bucket latch bug that permanently explodes bitrate 4-14x.
     */
    bool apply_vt_bitrate_locked(
      VTCompressionSessionRef session,
      int bitrate_kbps,
      bool is_hevc,
      bool log_update,
      bool allow_sub_mbps = false
    ) {
      if (!session || bitrate_kbps <= 0) {
        return false;
      }

      const int clamped_kbps = allow_sub_mbps ?
                                 std::clamp(bitrate_kbps, 50, 800000) :
                                 vt::clamp_bitrate_kbps(bitrate_kbps);
      const std::int64_t bps64 = static_cast<std::int64_t>(clamped_kbps) * 1000LL;
      const std::int32_t bps = static_cast<std::int32_t>(bps64);

      CFNumberRef bitrate_num = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &bps);
      if (!bitrate_num) {
        return false;
      }
      const OSStatus avg_status = VTSessionSetProperty(session, kVTCompressionPropertyKey_AverageBitRate, bitrate_num);
      CFRelease(bitrate_num);

      const vt::dual_data_rate_limits_t drl = vt::compute_data_rate_limits(clamped_kbps, is_hevc, allow_sub_mbps);

      auto set_drl_array = [session](const vt::data_rate_limit_t &primary, const vt::data_rate_limit_t *secondary) -> OSStatus {
        const bool use_dual = secondary && secondary->bytes > 0 && secondary->window_sec > 0.0;
        CFNumberRef b1 = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt64Type, &primary.bytes);
        CFNumberRef w1 = CFNumberCreate(kCFAllocatorDefault, kCFNumberDoubleType, &primary.window_sec);
        CFNumberRef b2 = use_dual ? CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt64Type, &secondary->bytes) : nullptr;
        CFNumberRef w2 = use_dual ? CFNumberCreate(kCFAllocatorDefault, kCFNumberDoubleType, &secondary->window_sec) : nullptr;
        OSStatus status = -1;
        if (b1 && w1 && (!use_dual || (b2 && w2))) {
          const void *values[4] = {b1, w1, b2, w2};
          CFArrayRef limits = CFArrayCreate(
            kCFAllocatorDefault,
            values,
            use_dual ? 4 : 2,
            &kCFTypeArrayCallBacks
          );
          if (limits) {
            status = VTSessionSetProperty(session, kVTCompressionPropertyKey_DataRateLimits, limits);
            CFRelease(limits);
          }
        }
        if (b1) CFRelease(b1);
        if (w1) CFRelease(w1);
        if (b2) CFRelease(b2);
        if (w2) CFRelease(w2);
        return status;
      };

      OSStatus drl_status = noErr;
      const bool has_sustained = drl.sustained.bytes > 0 && drl.sustained.window_sec > 0.0;
      const bool has_short = drl.short_burst.bytes > 0 && drl.short_burst.window_sec > 0.0;
      if (has_sustained) {
        if (has_short) {
          drl_status = set_drl_array(drl.sustained, &drl.short_burst);
          if (drl_status != noErr) {
            // Fall back cleanly to the single 1.0s limit if an encoder rejects 2-pair DataRateLimits.
            drl_status = set_drl_array(drl.sustained, nullptr);
          }
        } else {
          drl_status = set_drl_array(drl.sustained, nullptr);
        }
      }

      if (log_update) {
        BOOST_LOG(info) << "VideoToolbox: updated bitrate to "sv << clamped_kbps
                        << " Kbps (avg_status="sv << avg_status << ", drl_status="sv << drl_status
                        << (has_sustained ? (has_short ? ", drl=dual(1.0s+0.2s)"sv : ", drl=1.0s"sv) : ", drl=off"sv)
                        << ')';
      } else {
        BOOST_LOG(debug) << "VideoToolbox: set initial bitrate to "sv << clamped_kbps
                         << " Kbps (avg_status="sv << avg_status << ", drl_status="sv << drl_status
                         << (has_sustained ? (has_short ? ", drl=dual(1.0s+0.2s)"sv : ", drl=1.0s"sv) : ", drl=off"sv)
                         << ')';
      }
      return avg_status == noErr;
    }

    int query_nal_length_size(CMFormatDescriptionRef format_desc, bool is_hevc) {
      if (!format_desc) {
        return 0;
      }
      int nal_header_len = 0;
      OSStatus status = is_hevc ?
                          CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(format_desc, 0, nullptr, nullptr, nullptr, &nal_header_len) :
                          CMVideoFormatDescriptionGetH264ParameterSetAtIndex(format_desc, 0, nullptr, nullptr, nullptr, &nal_header_len);
      if (status != noErr) {
        return 0;
      }
      return (nal_header_len == 1 || nal_header_len == 2 || nal_header_len == 4) ? nal_header_len : 0;
    }

    bool is_sample_buffer_keyframe(CMSampleBufferRef sample_buffer) {
      CFArrayRef attachments = CMSampleBufferGetSampleAttachmentsArray(sample_buffer, false);
      if (!attachments || CFArrayGetCount(attachments) == 0) {
        return true;
      }
      auto dict = static_cast<CFDictionaryRef>(CFArrayGetValueAtIndex(attachments, 0));
      if (!dict) {
        return true;
      }
      const void *not_sync = CFDictionaryGetValue(dict, kCMSampleAttachmentKey_NotSync);
      return not_sync != kCFBooleanTrue;
    }

    std::string fourcc_to_string(OSType fmt) {
      char buf[5] = {
        static_cast<char>((fmt >> 24) & 0xFF),
        static_cast<char>((fmt >> 16) & 0xFF),
        static_cast<char>((fmt >> 8) & 0xFF),
        static_cast<char>(fmt & 0xFF),
        '\0',
      };
      for (int i = 0; i < 4; ++i) {
        if (buf[i] < 0x20 || buf[i] > 0x7E) {
          return std::to_string(static_cast<std::uint32_t>(fmt));
        }
      }
      return std::string(buf);
    }

    std::string cf_string_to_std(CFTypeRef ref) {
      if (!ref) {
        return "<none>";
      }
      if (CFGetTypeID(ref) != CFStringGetTypeID()) {
        return "<non-string>";
      }
      auto str = static_cast<CFStringRef>(ref);
      if (const char *cstr = CFStringGetCStringPtr(str, kCFStringEncodingUTF8)) {
        return std::string(cstr);
      }
      char buf[128] {};
      if (CFStringGetCString(str, buf, sizeof(buf), kCFStringEncodingUTF8)) {
        return std::string(buf);
      }
      return "<unreadable>";
    }

    std::string attachment_name(CVPixelBufferRef pb, CFStringRef key) {
      if (!pb || !key) {
        return "<none>";
      }
      CFTypeRef val = CVBufferCopyAttachment(pb, key, nullptr);
      if (!val) {
        return "<none>";
      }
      std::string out = cf_string_to_std(val);
      CFRelease(val);
      return out;
    }

    bool attachment_present(CVPixelBufferRef pb, CFStringRef key) {
      if (!pb || !key) {
        return false;
      }
      if (CFTypeRef val = CVBufferCopyAttachment(pb, key, nullptr)) {
        CFRelease(val);
        return true;
      }
      return false;
    }
  }  // namespace

  struct vt_encode_session_t::impl_t {
    VTCompressionSessionRef session_ {};
    std::unique_ptr<platf::vt_encode_device_t> device_;

    bool is_hevc_ {false};
    bool is_hdr_ {false};
    bool is_hlg_ {false};
    bool low_latency_ {false};
    bool logged_first_real_frame_ {false};
    CFStringRef color_primaries_ {nullptr};
    CFStringRef transfer_function_ {nullptr};
    CFStringRef ycbcr_matrix_ {nullptr};
    int inject_ {0};  // 0 = none, 1 = H.264 SPS VUI, 2 = HEVC VPS/SPS VUI
    cbs::color_info_t color_info_ {};
    bool cbs_cached_ {false};
    cbs::nal_t vps_;
    cbs::nal_t sps_;

    // Static HDR10 in-band Annex-B prefix SEIs (ST.2086 MDCV 137 + CLLI 144) for IDR frames.
    std::vector<std::uint8_t> static_hdr_sei_annexb_;

    // Dynamic HDR metadata pipeline (completely null/disabled when dynamicHdrFormat == none).
    std::unique_ptr<macos_hdr::hdr_luminance_analyzer_t> luminance_analyzer_;
    macos_hdr::dynamic_hdr_session_t dynamic_hdr_session_ {};
    bool dynamic_hdr_warmed_up_ {false};

    // Monotonic wall-clock PTS state (encoder thread only)
    std::chrono::steady_clock::time_point start_time_ {std::chrono::steady_clock::now()};
    int64_t last_pts_us_ {-1};

    // Protects session_ during set_bitrate() and final CFRelease.
    // Never held across in_flight_cv_ waits, CompleteFrames, or Invalidate.
    std::mutex session_mtx_;

    // Protects in_flight_, consecutive_timeouts_, force_idr_, idr_pending_, idr_requested_at_,
    // max_in_flight_observed_, and JIT service-time estimator fields.
    mutable std::mutex state_mtx_;
    std::condition_variable in_flight_cv_;
    static constexpr int kMaxConsecutiveTimeouts = 6;
    int in_flight_ {0};
    int max_in_flight_observed_ {0};
    int consecutive_timeouts_ {0};
    int64_t svc_est_us_ {0};
    int64_t expected_frame_interval_us_ {0};
    int64_t last_submit_us_ {-1};
    int64_t last_done_us_ {-1};
    bool force_idr_ {false};
    bool idr_pending_ {false};
    std::optional<std::chrono::steady_clock::time_point> idr_requested_at_;

    // Lightweight periodic per-stage telemetry (guarded by state_mtx_, zero per-frame allocations).
    std::chrono::steady_clock::time_point stats_window_start_ {std::chrono::steady_clock::now()};
    std::uint64_t stats_encoded_ {0};
    std::uint64_t stats_idr_ {0};
    std::uint64_t stats_dropped_ {0};
    std::uint64_t stats_bytes_ {0};
    std::uint64_t stats_cap_age_cnt_ {0};
    int64_t stats_cap_age_sum_us_ {0};
    int64_t stats_cap_age_max_us_ {0};
    std::uint64_t stats_bp_cnt_ {0};
    int64_t stats_bp_sum_us_ {0};
    int64_t stats_bp_max_us_ {0};
    std::uint64_t stats_jit_cnt_ {0};
    int64_t stats_jit_sum_us_ {0};
    int64_t stats_jit_max_us_ {0};
    int64_t stats_vt_enc_sum_us_ {0};
    int64_t stats_vt_enc_max_us_ {0};
    int64_t stats_annexb_sum_us_ {0};
    int64_t stats_annexb_max_us_ {0};
    int stats_window_max_if_ {0};

    std::atomic<bool> shutting_down_ {false};
    std::atomic<bool> fatal_error_ {false};

    ~impl_t() {
      {
        std::lock_guard<std::mutex> lk(state_mtx_);
        shutting_down_.store(true, std::memory_order_release);
        in_flight_cv_.notify_all();
      }
      {
        // Drain any concurrent set_bitrate() call before invalidating the session.
        std::lock_guard<std::mutex> lk(session_mtx_);
      }
      if (session_) {
        // Must NOT hold state_mtx_ or session_mtx_ across CompleteFrames / Invalidate,
        // because VT invokes the output callback which acquires state_mtx_.
        VTCompressionSessionCompleteFrames(session_, kCMTimeInvalid);
        VTCompressionSessionInvalidate(session_);
        {
          std::lock_guard<std::mutex> lk(session_mtx_);
          CFRelease(session_);
          session_ = nullptr;
        }
      }
      device_.reset();
    }

    void mark_idr_completed() {
      std::lock_guard<std::mutex> lk(state_mtx_);
      idr_pending_ = false;
      idr_requested_at_.reset();
    }

    void mark_idr_completed_from_callback() {
      std::lock_guard<std::mutex> lk(state_mtx_);
      // Preserve idr_pending_ if a newer request_idr_frame() arrived while this IDR was in-flight.
      if (!force_idr_) {
        idr_pending_ = false;
        idr_requested_at_.reset();
      }
    }

    static void output_callback(
      void *output_callback_refcon,
      void *source_frame_refcon,
      OSStatus status,
      VTEncodeInfoFlags info_flags,
      CMSampleBufferRef sample_buffer
    ) {
      auto *self = static_cast<impl_t *>(output_callback_refcon);
      const auto done_tp = std::chrono::steady_clock::now();
      const int64_t done_us = std::chrono::duration_cast<std::chrono::microseconds>(done_tp - self->start_time_).count();
      std::unique_ptr<frame_ctx_t> ctx(static_cast<frame_ctx_t *>(source_frame_refcon));
      const int64_t submit_us = ctx ? ctx->submit_us : -1;
      const bool requested_idr = ctx ? ctx->requested_idr : false;
      bool valid_pframe_for_ewma = false;
      bool emitted_idr = false;

      // Always release the in-flight slot on every exit path (including errors/drops/shutdown).
      auto slot_guard = util::fail_guard([self, submit_us, requested_idr, done_us, &valid_pframe_for_ewma, &emitted_idr]() {
        std::lock_guard<std::mutex> lk(self->state_mtx_);
        if (valid_pframe_for_ewma && !requested_idr && submit_us >= 0) {
          self->svc_est_us_ = vt::update_svc_ewma_us(self->svc_est_us_, submit_us, self->last_done_us_, done_us);
        }
        if (done_us > self->last_done_us_) {
          self->last_done_us_ = done_us;
        }
        // If a forced IDR frame was dropped or failed to emit a valid keyframe, immediately
        // re-arm force_idr_ so the very next frame retries instead of stalling 500ms on IDR_PENDING_TIMEOUT.
        if (requested_idr && !emitted_idr && self->idr_pending_ &&
            !self->shutting_down_.load(std::memory_order_acquire) &&
            !self->fatal_error_.load(std::memory_order_acquire)) {
          self->force_idr_ = true;
        }
        if (self->in_flight_ > 0) {
          --self->in_flight_;
        }
        self->consecutive_timeouts_ = 0;
        self->in_flight_cv_.notify_one();
      });

      const std::uint64_t frame_idx = ctx ? static_cast<std::uint64_t>(ctx->frame_nr) : 0;

      if (self->shutting_down_.load(std::memory_order_acquire)) {
        if (ctx) {
          self->dynamic_hdr_session_.discard(frame_idx);
        }
        return;
      }

      if (status != noErr) {
        if (ctx) {
          self->dynamic_hdr_session_.discard(frame_idx);
        }
        BOOST_LOG(error) << "VideoToolbox: encode callback error status="sv << status;
        self->fatal_error_.store(true, std::memory_order_release);
        return;
      }

      if ((info_flags & kVTEncodeInfo_FrameDropped) != 0 || !sample_buffer || !CMSampleBufferDataIsReady(sample_buffer)) {
        if (ctx) {
          self->dynamic_hdr_session_.discard(frame_idx);
        }
        {
          std::lock_guard<std::mutex> lk(self->state_mtx_);
          ++self->stats_dropped_;
        }
        BOOST_LOG(debug) << "VideoToolbox: frame "sv << (ctx ? ctx->frame_nr : -1) << " dropped or not ready"sv;
        return;
      }

      CMFormatDescriptionRef format_desc = CMSampleBufferGetFormatDescription(sample_buffer);
      CMBlockBufferRef block_buffer = CMSampleBufferGetDataBuffer(sample_buffer);
      if (!format_desc || !block_buffer) {
        if (ctx) {
          self->dynamic_hdr_session_.discard(frame_idx);
        }
        BOOST_LOG(warning) << "VideoToolbox: sample buffer missing format description or block buffer"sv;
        return;
      }

      const bool is_idr = is_sample_buffer_keyframe(sample_buffer);
      valid_pframe_for_ewma = !is_idr;

      size_t len_at_offset = 0;
      size_t total_len = 0;
      char *data_ptr = nullptr;
      const OSStatus bb_status = CMBlockBufferGetDataPointer(block_buffer, 0, &len_at_offset, &total_len, &data_ptr);
      if (bb_status != kCMBlockBufferNoErr || total_len == 0) {
        if (ctx) {
          self->dynamic_hdr_session_.discard(frame_idx);
        }
        BOOST_LOG(warning) << "VideoToolbox: failed to access CMBlockBuffer (status="sv << bb_status << ")"sv;
        return;
      }

      macos_hdr::dynamic_hdr_format_e dyn_fmt = macos_hdr::dynamic_hdr_format_e::none;
      std::vector<std::uint8_t> dyn_payload;
      const bool have_dyn_payload =
        self->is_hevc_ && ctx && self->dynamic_hdr_session_.enabled() &&
        self->dynamic_hdr_session_.take(frame_idx, dyn_fmt, dyn_payload);
      const bool have_hdr10plus_sei =
        have_dyn_payload && dyn_fmt == macos_hdr::dynamic_hdr_format_e::hdr10_plus && !dyn_payload.empty();
      const bool have_dv_rpu =
        have_dyn_payload &&
        (dyn_fmt == macos_hdr::dynamic_hdr_format_e::dolby_vision_8_1 ||
         dyn_fmt == macos_hdr::dynamic_hdr_format_e::dolby_vision_8_4) &&
        dyn_payload.size() >= 3 &&
        dyn_payload[0] == static_cast<std::uint8_t>(62u << 1) &&
        dyn_payload[1] == 0x01u;

      const bool have_static_hdr_sei = is_idr && self->is_hevc_ && !self->static_hdr_sei_annexb_.empty();
      const std::size_t extra_hdr_bytes =
        (have_static_hdr_sei ? self->static_hdr_sei_annexb_.size() : 0) +
        (have_hdr10plus_sei ? dyn_payload.size() : 0) +
        (have_dv_rpu ? (4 + dyn_payload.size()) : 0);

      std::vector<std::uint8_t> out;
      out.reserve(total_len + (is_idr ? 512 : 256) + extra_hdr_bytes);

      int nal_length_size = 0;
      std::size_t param_sets_end = 0;
      if (is_idr) {
        if (!vt::extract_param_sets_annexb(format_desc, self->is_hevc_, out, &nal_length_size)) {
          BOOST_LOG(warning) << "VideoToolbox: failed to extract parameter sets for IDR frame"sv;
          return;
        }
        param_sets_end = out.size();
      } else {
        nal_length_size = query_nal_length_size(format_desc, self->is_hevc_);
        if (nal_length_size == 0) {
          BOOST_LOG(warning) << "VideoToolbox: failed to query NAL length size"sv;
          return;
        }
      }

      std::vector<std::uint8_t> scratch;
      const std::uint8_t *avcc_data = nullptr;
      if (len_at_offset >= total_len && data_ptr != nullptr) {
        avcc_data = reinterpret_cast<const std::uint8_t *>(data_ptr);
      } else {
        scratch.resize(total_len);
        if (CMBlockBufferCopyDataBytes(block_buffer, 0, total_len, scratch.data()) != kCMBlockBufferNoErr) {
          BOOST_LOG(warning) << "VideoToolbox: CMBlockBufferCopyDataBytes failed"sv;
          return;
        }
        avcc_data = scratch.data();
      }

      bool saw_vcl = false;
      bool converted = false;
      if (self->is_hevc_ && (self->is_hdr_ || have_static_hdr_sei || have_hdr10plus_sei || have_dv_rpu)) {
        // Single-pass O(NALU) HVCC->Annex-B conversion: strips any unexpected UNSPEC62 NALs and
        // splices static HDR10 / dynamic HDR10+ prefix SEIs right before the first VCL slice with
        // zero full-frame byte scanning or vector::insert memmove.
        converted = vt::avcc_to_annexb_hevc(
          avcc_data,
          total_len,
          nal_length_size,
          out,
          self->is_hdr_,
          have_static_hdr_sei ? self->static_hdr_sei_annexb_.data() : nullptr,
          have_static_hdr_sei ? self->static_hdr_sei_annexb_.size() : 0,
          have_hdr10plus_sei ? dyn_payload.data() : nullptr,
          have_hdr10plus_sei ? dyn_payload.size() : 0,
          &saw_vcl
        );
      } else {
        converted = vt::avcc_to_annexb(avcc_data, total_len, nal_length_size, out);
      }
      if (!converted) {
        BOOST_LOG(warning) << "VideoToolbox: failed to convert AVCC/HVCC payload to Annex-B"sv;
        return;
      }

      if (is_idr) {
        emitted_idr = true;
        BOOST_LOG(debug) << "VideoToolbox: frame "sv << (ctx ? ctx->frame_nr : -1) << " IDR keyframe ("sv << out.size() << " bytes)"sv;
        self->mark_idr_completed_from_callback();

        if (self->inject_ != 0) {
          if (!self->cbs_cached_) {
            if (self->inject_ == 1) {
              auto h264 = cbs::make_sps_h264(self->color_info_, out.data(), out.size());
              self->sps_ = std::move(h264.sps);
            } else if (self->inject_ == 2) {
              auto hevc = cbs::make_sps_hevc(self->color_info_, out.data(), out.size());
              self->vps_ = std::move(hevc.vps);
              self->sps_ = std::move(hevc.sps);
            }
            self->cbs_cached_ = true;
          }

          if (self->vps_.old.size() > 0 && self->vps_._new.size() > 0 &&
              vt::patch_nal_in_place(out, self->vps_.old.begin(), self->vps_.old.size(), self->vps_._new.begin(), self->vps_._new.size(), param_sets_end)) {
            param_sets_end = param_sets_end - self->vps_.old.size() + self->vps_._new.size();
          }
          if (self->sps_.old.size() > 0 && self->sps_._new.size() > 0) {
            vt::patch_nal_in_place(out, self->sps_.old.begin(), self->sps_.old.size(), self->sps_._new.begin(), self->sps_._new.size(), param_sets_end);
          }
        }
      }

      // Append Dolby Vision Profile 8.1/8.4 UNSPEC62 RPU as the final NALU of VCL access units.
      if (have_dv_rpu && saw_vcl) {
        out.insert(out.end(), {0x00u, 0x00u, 0x00u, 0x01u});
        out.insert(out.end(), dyn_payload.begin(), dyn_payload.end());
      }

      if (!ctx || !ctx->packets || self->shutting_down_.load(std::memory_order_acquire)) {
        return;
      }

      const std::size_t encoded_size = out.size();
      // Only feed real captured frames into bitstream micro-idle P-frame tracking so synthetic
      // duplicate keep-alive frames (~200-450B) never pollute real-motion size feedback.
      if (ctx->owner && ctx->frame_timestamp.has_value()) {
        ctx->owner->record_encoded_packet(encoded_size, is_idr);
      }

      auto packet = std::make_unique<packet_raw_generic>(std::move(out), ctx->frame_nr, is_idr);
      packet->replacements = nullptr;
      packet->channel_data = ctx->channel_data;
      packet->supports_ref_frames_invalidation = false;
      packet->after_ref_frame_invalidation = false;
      packet->frame_timestamp = ctx->frame_timestamp;

      ctx->packets->raise(std::move(packet));

      // Lightweight periodic per-stage telemetry (logged once every 5s while streaming).
      const auto after_raise_tp = std::chrono::steady_clock::now();
      const int64_t vt_enc_us = (submit_us >= 0 && done_us >= submit_us) ? (done_us - submit_us) : 0;
      const int64_t annexb_us = std::max<int64_t>(
        0,
        std::chrono::duration_cast<std::chrono::microseconds>(after_raise_tp - done_tp).count()
      );
      bool should_log_stats = false;
      double window_sec = 0.0;
      std::uint64_t encoded = 0, idr_cnt = 0, drop_cnt = 0, bytes = 0, cap_cnt = 0, bp_cnt = 0, jit_cnt = 0;
      int64_t cap_sum = 0, cap_max = 0, bp_sum = 0, bp_max = 0, jit_sum = 0, jit_max = 0;
      int64_t enc_sum = 0, enc_max = 0, annexb_sum = 0, annexb_max = 0, svc_us = 0;
      int win_max_if = 0;
      {
        std::lock_guard<std::mutex> lk(self->state_mtx_);
        ++self->stats_encoded_;
        if (is_idr) {
          ++self->stats_idr_;
        }
        self->stats_bytes_ += encoded_size;
        self->stats_vt_enc_sum_us_ += vt_enc_us;
        self->stats_vt_enc_max_us_ = std::max(self->stats_vt_enc_max_us_, vt_enc_us);
        self->stats_annexb_sum_us_ += annexb_us;
        self->stats_annexb_max_us_ = std::max(self->stats_annexb_max_us_, annexb_us);

        const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
          after_raise_tp - self->stats_window_start_
        ).count();
        if (elapsed_ms >= 5000 && self->stats_encoded_ >= 10) {
          should_log_stats = true;
          window_sec = static_cast<double>(elapsed_ms) / 1000.0;
          encoded = self->stats_encoded_;
          idr_cnt = self->stats_idr_;
          drop_cnt = self->stats_dropped_;
          bytes = self->stats_bytes_;
          cap_cnt = self->stats_cap_age_cnt_;
          cap_sum = self->stats_cap_age_sum_us_;
          cap_max = self->stats_cap_age_max_us_;
          bp_cnt = self->stats_bp_cnt_;
          bp_sum = self->stats_bp_sum_us_;
          bp_max = self->stats_bp_max_us_;
          jit_cnt = self->stats_jit_cnt_;
          jit_sum = self->stats_jit_sum_us_;
          jit_max = self->stats_jit_max_us_;
          enc_sum = self->stats_vt_enc_sum_us_;
          enc_max = self->stats_vt_enc_max_us_;
          annexb_sum = self->stats_annexb_sum_us_;
          annexb_max = self->stats_annexb_max_us_;
          svc_us = self->svc_est_us_;
          win_max_if = self->stats_window_max_if_;

          self->stats_window_start_ = after_raise_tp;
          self->stats_encoded_ = 0;
          self->stats_idr_ = 0;
          self->stats_dropped_ = 0;
          self->stats_bytes_ = 0;
          self->stats_cap_age_cnt_ = 0;
          self->stats_cap_age_sum_us_ = 0;
          self->stats_cap_age_max_us_ = 0;
          self->stats_bp_cnt_ = 0;
          self->stats_bp_sum_us_ = 0;
          self->stats_bp_max_us_ = 0;
          self->stats_jit_cnt_ = 0;
          self->stats_jit_sum_us_ = 0;
          self->stats_jit_max_us_ = 0;
          self->stats_vt_enc_sum_us_ = 0;
          self->stats_vt_enc_max_us_ = 0;
          self->stats_annexb_sum_us_ = 0;
          self->stats_annexb_max_us_ = 0;
          self->stats_window_max_if_ = 0;
        }
      }
      if (should_log_stats && window_sec > 0.0) {
        const double fps = static_cast<double>(encoded) / window_sec;
        const double cap_avg_ms = cap_cnt > 0 ? (static_cast<double>(cap_sum) / static_cast<double>(cap_cnt) / 1000.0) : 0.0;
        const double cap_max_ms = static_cast<double>(cap_max) / 1000.0;
        const double bp_avg_ms = bp_cnt > 0 ? (static_cast<double>(bp_sum) / static_cast<double>(bp_cnt) / 1000.0) : 0.0;
        const double bp_max_ms = static_cast<double>(bp_max) / 1000.0;
        const double jit_avg_ms = jit_cnt > 0 ? (static_cast<double>(jit_sum) / static_cast<double>(jit_cnt) / 1000.0) : 0.0;
        const double jit_max_ms = static_cast<double>(jit_max) / 1000.0;
        const double enc_avg_ms = static_cast<double>(enc_sum) / static_cast<double>(encoded) / 1000.0;
        const double enc_max_ms = static_cast<double>(enc_max) / 1000.0;
        const double svc_ms = static_cast<double>(svc_us) / 1000.0;
        const double annexb_avg_ms = static_cast<double>(annexb_sum) / static_cast<double>(encoded) / 1000.0;
        const double annexb_max_ms = static_cast<double>(annexb_max) / 1000.0;
        const double mbps = (static_cast<double>(bytes) * 8.0 / 1e6) / window_sec;
        char buf[384];
        std::snprintf(
          buf,
          sizeof(buf),
          "VideoToolbox: stats %.1fs fps=%.1f (idr=%llu drop=%llu max_if=%d) cap_age=%.2f/%.2fms bp_wait=%.2f/%.2fms jit_wait=%.2f/%.2fms vt_enc=%.2f/%.2fms vt_svc=%.2fms annexb=%.2f/%.2fms mbps=%.2f",
          window_sec,
          fps,
          static_cast<unsigned long long>(idr_cnt),
          static_cast<unsigned long long>(drop_cnt),
          win_max_if,
          cap_avg_ms,
          cap_max_ms,
          bp_avg_ms,
          bp_max_ms,
          jit_avg_ms,
          jit_max_ms,
          enc_avg_ms,
          enc_max_ms,
          svc_ms,
          annexb_avg_ms,
          annexb_max_ms,
          mbps
        );
        BOOST_LOG(info) << buf;
      }
    }
  };

  vt_encode_session_t::vt_encode_session_t(std::unique_ptr<impl_t> impl):
      impl_(std::move(impl)) {
  }

  vt_encode_session_t::~vt_encode_session_t() = default;

  int vt_encode_session_t::convert(platf::img_t &img) {
    if (!impl_ || !impl_->device_) {
      return -1;
    }
    return impl_->device_->convert(img);
  }

  int vt_encode_session_t::encode_frame(
    int64_t frame_nr,
    safe::mail_raw_t::queue_t<packet_t> &packets,
    void *channel_data,
    std::optional<std::chrono::steady_clock::time_point> frame_timestamp
  ) {
    if (!impl_ || !impl_->device_) {
      return -1;
    }

    auto pixel_buffer = static_cast<CVPixelBufferRef>(impl_->device_->retain_pixel_buffer());
    if (!pixel_buffer) {
      BOOST_LOG(error) << "VideoToolbox: encode_frame called without a converted pixel buffer"sv;
      return -1;
    }
    auto release_pb = util::fail_guard([pixel_buffer]() {
      CFRelease(pixel_buffer);
    });

    return encode_pixel_buffer(pixel_buffer, frame_nr, packets, channel_data, frame_timestamp);
  }

  int vt_encode_session_t::encode_pixel_buffer(
    CVPixelBufferRef pixel_buffer,
    int64_t frame_nr,
    safe::mail_raw_t::queue_t<packet_t> &packets,
    void *channel_data,
    std::optional<std::chrono::steady_clock::time_point> frame_timestamp
  ) {
    if (!impl_ || !impl_->session_ || !pixel_buffer) {
      return -1;
    }

    if (impl_->fatal_error_.load(std::memory_order_acquire)) {
      return -1;
    }

    bool do_idr = false;
    {
      std::unique_lock<std::mutex> lk(impl_->state_mtx_);
      const bool slot_ready = impl_->in_flight_cv_.wait_for(
        lk,
        std::chrono::milliseconds(500),
        [&]() {
          return impl_->in_flight_ < vt::kMaxInFlight || impl_->shutting_down_.load(std::memory_order_acquire);
        }
      );

      if (impl_->shutting_down_.load(std::memory_order_acquire)) {
        return -1;
      }

      if (!slot_ready) {
        ++impl_->consecutive_timeouts_;
        if (impl_->consecutive_timeouts_ >= vt_encode_session_t::impl_t::kMaxConsecutiveTimeouts) {
          BOOST_LOG(error) << "VideoToolbox: encoder stalled ("sv << impl_->consecutive_timeouts_
                           << " consecutive backpressure timeouts, depth="sv << impl_->in_flight_
                           << "); triggering session reinit"sv;
          impl_->fatal_error_.store(true, std::memory_order_release);
          return -1;
        }
        BOOST_LOG(warning) << "VideoToolbox: in-flight queue saturated (depth="sv << impl_->in_flight_
                           << ", timeout "sv << impl_->consecutive_timeouts_ << '/'
                           << vt_encode_session_t::impl_t::kMaxConsecutiveTimeouts
                           << "), dropping frame "sv << frame_nr;
        return 0;
      }

      impl_->consecutive_timeouts_ = 0;
      ++impl_->in_flight_;
      if (impl_->in_flight_ > impl_->max_in_flight_observed_) {
        impl_->max_in_flight_observed_ = impl_->in_flight_;
      }
      if (impl_->in_flight_ > impl_->stats_window_max_if_) {
        impl_->stats_window_max_if_ = impl_->in_flight_;
      }

      do_idr = impl_->force_idr_;
      impl_->force_idr_ = false;

      const auto submit_tp = std::chrono::steady_clock::now();
      impl_->last_submit_us_ = std::chrono::duration_cast<std::chrono::microseconds>(submit_tp - impl_->start_time_).count();
      if (frame_timestamp) {
        const int64_t cap_age_us = std::max<int64_t>(
          0,
          std::chrono::duration_cast<std::chrono::microseconds>(submit_tp - *frame_timestamp).count()
        );
        ++impl_->stats_cap_age_cnt_;
        impl_->stats_cap_age_sum_us_ += cap_age_us;
        impl_->stats_cap_age_max_us_ = std::max(impl_->stats_cap_age_max_us_, cap_age_us);
      }
    }

    // Monotonic wall-clock microsecond PTS so DataRateLimits measures true bitrate across
    // variable capture rates (e.g., 120Hz -> 60Hz -> 1Hz idle ramp-down).
    const auto now = std::chrono::steady_clock::now();
    const int64_t submit_us = std::chrono::duration_cast<std::chrono::microseconds>(now - impl_->start_time_).count();
    int64_t pts_us = submit_us;
    if (pts_us <= impl_->last_pts_us_) {
      pts_us = impl_->last_pts_us_ + 1;
    }
    impl_->last_pts_us_ = pts_us;

    const CMTime pts = CMTimeMake(pts_us, 1'000'000);
    const CMTime duration = kCMTimeInvalid;

    CFDictionaryRef frame_props = nullptr;
    if (do_idr) {
      const void *keys[1] = {kVTEncodeFrameOptionKey_ForceKeyFrame};
      const void *values[1] = {kCFBooleanTrue};
      frame_props = CFDictionaryCreate(
        kCFAllocatorDefault,
        keys,
        values,
        1,
        &kCFTypeDictionaryKeyCallBacks,
        &kCFTypeDictionaryValueCallBacks
      );
    }
    auto release_props = util::fail_guard([frame_props]() {
      if (frame_props) {
        CFRelease(frame_props);
      }
    });

    const bool log_first_real = frame_timestamp.has_value() && !impl_->logged_first_real_frame_;
    std::string pre_cp, pre_tf, pre_ym;
    bool pre_icc = false;
    bool pre_cgcs = false;
    if (log_first_real) {
      impl_->logged_first_real_frame_ = true;
      pre_cp = attachment_name(pixel_buffer, kCVImageBufferColorPrimariesKey);
      pre_tf = attachment_name(pixel_buffer, kCVImageBufferTransferFunctionKey);
      pre_ym = attachment_name(pixel_buffer, kCVImageBufferYCbCrMatrixKey);
      pre_icc = attachment_present(pixel_buffer, kCVImageBufferICCProfileKey);
      pre_cgcs = attachment_present(pixel_buffer, kCVImageBufferCGColorSpaceKey);
    }

    // Guardrail #2: ScreenCaptureKit HLG buffers omit ColorPrimaries / TransferFunction while
    // encoding with YCbCr=ITU_R_709_2. Tag CP=BT.2020 and TF=HLG when absent, and preserve
    // any existing YCbCrMatrix attachment so VT converts 709->2020 cleanly without hue shift.
    bool color_aligned = false;
    if (impl_->is_hlg_) {
      auto ensure_attachment = [pixel_buffer](CFStringRef key, CFTypeRef value) {
        if (CFTypeRef existing = CVBufferCopyAttachment(pixel_buffer, key, nullptr)) {
          CFRelease(existing);
          return;
        }
        CVBufferSetAttachment(pixel_buffer, key, value, kCVAttachmentMode_ShouldPropagate);
      };
      ensure_attachment(kCVImageBufferColorPrimariesKey, kCVImageBufferColorPrimaries_ITU_R_2020);
      ensure_attachment(kCVImageBufferTransferFunctionKey, kCVImageBufferTransferFunction_ITU_R_2100_HLG);
      ensure_attachment(kCVImageBufferYCbCrMatrixKey, kCVImageBufferYCbCrMatrix_ITU_R_2020);
    } else if (impl_->is_hdr_) {
      // Preserve HDR PQ / DV buffers' existing tags; only tag completely untagged planar buffers.
      color_aligned = vt::tag_untagged_ycbcr_colorimetry(
        pixel_buffer,
        impl_->color_primaries_,
        impl_->transfer_function_,
        impl_->ycbcr_matrix_
      );
    } else {
      // SDR: align untagged (4:4:4 / 10-bit) and partially-tagged or sRGB/ICC-tagged (4:2:0)
      // planar buffers whose YCbCrMatrix already matches the session (or is absent) so VT does
      // not run a redundant ~2.5-7ms VTPixelTransfer pass per frame.
      color_aligned = vt::align_sdr_ycbcr_colorimetry(
        pixel_buffer,
        impl_->color_primaries_,
        impl_->transfer_function_,
        impl_->ycbcr_matrix_
      );
    }

    if (log_first_real) {
      BOOST_LOG(info) << "VideoToolbox: first real frame buffer fmt="sv
                      << fourcc_to_string(CVPixelBufferGetPixelFormatType(pixel_buffer)) << ' '
                      << CVPixelBufferGetWidth(pixel_buffer) << 'x' << CVPixelBufferGetHeight(pixel_buffer)
                      << " planar="sv << (CVPixelBufferIsPlanar(pixel_buffer) ? 1 : 0)
                      << " iosurface="sv << (CVPixelBufferGetIOSurface(pixel_buffer) != nullptr ? 1 : 0)
                      << " pre=(cp="sv << pre_cp << ", tf="sv << pre_tf << ", ym="sv << pre_ym
                      << ", icc="sv << (pre_icc ? 1 : 0) << ", cgcs="sv << (pre_cgcs ? 1 : 0)
                      << ") aligned="sv << (color_aligned ? 1 : 0)
                      << " session=(cp="sv << cf_string_to_std(impl_->color_primaries_)
                      << ", tf="sv << cf_string_to_std(impl_->transfer_function_)
                      << ", ym="sv << cf_string_to_std(impl_->ycbcr_matrix_) << ')';
    }

    // Zero-copy Metal luminance analysis (completely bypassed when dynamic_hdr_session_ is disabled).
    const bool staged_dynamic_hdr = impl_->luminance_analyzer_ && impl_->dynamic_hdr_session_.enabled();
    if (staged_dynamic_hdr) {
      const auto transfer = impl_->is_hlg_ ?
                              macos_hdr::transfer_function_e::hlg :
                              macos_hdr::transfer_function_e::pq;
      const bool wait_first = !impl_->dynamic_hdr_warmed_up_;
      const auto stats = impl_->luminance_analyzer_->analyze(pixel_buffer, transfer, wait_first);
      if (stats && stats->valid) {
        impl_->dynamic_hdr_warmed_up_ = true;
        impl_->dynamic_hdr_session_.stage(static_cast<std::uint64_t>(frame_nr), *stats);
      } else {
        impl_->dynamic_hdr_session_.stage(static_cast<std::uint64_t>(frame_nr), {});
      }
    }

    auto *ctx = new frame_ctx_t {
      frame_nr,
      frame_timestamp,
      channel_data,
      packets,
      this,
      submit_us,
      do_idr,
    };

    VTEncodeInfoFlags info_flags = 0;
    const OSStatus status = VTCompressionSessionEncodeFrame(
      impl_->session_,
      pixel_buffer,
      pts,
      duration,
      frame_props,
      ctx,
      &info_flags
    );

    if (status != noErr) {
      if (staged_dynamic_hdr) {
        impl_->dynamic_hdr_session_.discard(static_cast<std::uint64_t>(frame_nr));
      }
      delete ctx;
      {
        std::lock_guard<std::mutex> lk(impl_->state_mtx_);
        if (impl_->in_flight_ > 0) {
          --impl_->in_flight_;
        }
        impl_->in_flight_cv_.notify_one();
      }
      BOOST_LOG(error) << "VideoToolbox: VTCompressionSessionEncodeFrame failed (status="sv << status << ")"sv;
      impl_->fatal_error_.store(true, std::memory_order_release);
      return -1;
    }

    return 0;
  }

  int vt_encode_session_t::flush() {
    if (!impl_ || !impl_->session_ || impl_->shutting_down_.load(std::memory_order_acquire)) {
      return -1;
    }

    const OSStatus status = VTCompressionSessionCompleteFrames(impl_->session_, kCMTimeInvalid);
    if (status != noErr) {
      BOOST_LOG(warning) << "VideoToolbox: VTCompressionSessionCompleteFrames failed (status="sv << status << ")"sv;
      return -1;
    }

    return impl_->fatal_error_.load(std::memory_order_acquire) ? -1 : 0;
  }

  void vt_encode_session_t::wait_before_capture_pop(bool force_idr) {
    if (!impl_ || force_idr ||
        impl_->shutting_down_.load(std::memory_order_acquire) ||
        impl_->fatal_error_.load(std::memory_order_acquire)) {
      return;
    }

    std::unique_lock<std::mutex> lk(impl_->state_mtx_);
    if (impl_->force_idr_) {
      return;
    }

    // When saturated (in_flight == kMaxInFlight), wait briefly before popping `images` so
    // captureThread keeps overwriting with the freshest frame instead of stalling with a stale one.
    if (impl_->in_flight_ >= vt::kMaxInFlight) {
      const auto bp_start_tp = std::chrono::steady_clock::now();
      impl_->in_flight_cv_.wait_for(
        lk,
        std::chrono::microseconds(vt::kMaxJitWaitUs),
        [&]() {
          return impl_->in_flight_ < vt::kMaxInFlight ||
                 impl_->force_idr_ ||
                 impl_->shutting_down_.load(std::memory_order_acquire);
        }
      );
      const int64_t bp_us = std::max<int64_t>(
        0,
        std::chrono::duration_cast<std::chrono::microseconds>(
          std::chrono::steady_clock::now() - bp_start_tp
        ).count()
      );
      ++impl_->stats_bp_cnt_;
      impl_->stats_bp_sum_us_ += bp_us;
      impl_->stats_bp_max_us_ = std::max(impl_->stats_bp_max_us_, bp_us);
    }

    if (impl_->in_flight_ == 1 && !impl_->force_idr_ &&
        !impl_->shutting_down_.load(std::memory_order_acquire)) {
      const int64_t now_us = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - impl_->start_time_
      ).count();
      const int64_t wait_us = vt::compute_jit_wait_us(
        impl_->in_flight_,
        now_us,
        impl_->last_submit_us_,
        impl_->last_done_us_,
        impl_->svc_est_us_,
        vt::kJitLeadUs,
        impl_->expected_frame_interval_us_
      );
      if (wait_us > 0) {
        const auto jit_start_tp = std::chrono::steady_clock::now();
        const auto deadline_tp = jit_start_tp + std::chrono::microseconds(wait_us);
        auto should_stop_wait = [&]() {
          return impl_->in_flight_ == 0 ||
                 impl_->force_idr_ ||
                 impl_->shutting_down_.load(std::memory_order_acquire);
        };
        // macOS pthread_cond_timedwait coalesces wakeups by +1.2..2.3ms. Use cv.wait_for for the
        // coarse prefix (preserving immediate wakeup on IDR/shutdown/completion), then finish the
        // final <=2.2ms tail with mach_wait_until() for ~30us hardware timer precision.
        constexpr int64_t kCoarseMarginUs = 2'200;
        if (wait_us > kCoarseMarginUs) {
          impl_->in_flight_cv_.wait_for(
            lk,
            std::chrono::microseconds(wait_us - kCoarseMarginUs),
            should_stop_wait
          );
        }
        if (!should_stop_wait()) {
          const int64_t rem_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
            deadline_tp - std::chrono::steady_clock::now()
          ).count();
          if (rem_ns > 50'000) {
            // Bound uninterruptible tail sleep so shutdown/IDR can never block beyond 3ms.
            const int64_t bounded_ns = std::min<int64_t>(rem_ns, 3'000'000);
            lk.unlock();
            mach_wait_until(mach_absolute_time() + vt::ns_to_mach_ticks(bounded_ns));
            lk.lock();
          }
        }
        const int64_t actual_wait_us = std::max<int64_t>(
          0,
          std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - jit_start_tp
          ).count()
        );
        ++impl_->stats_jit_cnt_;
        impl_->stats_jit_sum_us_ += actual_wait_us;
        impl_->stats_jit_max_us_ = std::max(impl_->stats_jit_max_us_, actual_wait_us);
      }
    }
  }

  void vt_encode_session_t::request_idr_frame() {
    if (!impl_) {
      return;
    }
    std::lock_guard<std::mutex> lk(impl_->state_mtx_);
    impl_->force_idr_ = true;
    impl_->idr_pending_ = true;
    impl_->idr_requested_at_ = std::chrono::steady_clock::now();
    impl_->in_flight_cv_.notify_one();
  }

  void vt_encode_session_t::request_normal_frame() {
    if (!impl_) {
      return;
    }
    std::lock_guard<std::mutex> lk(impl_->state_mtx_);
    // `force_idr_` is consumed atomically upon VT submission in encode_pixel_buffer().
    // Preserve an unsubmitted pending IDR request (e.g. after backpressure drop or concurrent PLI).
    if (!impl_->idr_pending_) {
      impl_->force_idr_ = false;
    }
  }

  bool vt_encode_session_t::is_idr_pending() const {
    if (!impl_) {
      return false;
    }
    std::lock_guard<std::mutex> lk(impl_->state_mtx_);
    return impl_->idr_pending_;
  }

  bool vt_encode_session_t::check_idr_timeout(std::chrono::steady_clock::time_point now) {
    if (!impl_) {
      return false;
    }
    bool timed_out = false;
    {
      std::lock_guard<std::mutex> lk(impl_->state_mtx_);
      if (impl_->idr_pending_ && impl_->idr_requested_at_ && (now - *impl_->idr_requested_at_) >= IDR_PENDING_TIMEOUT) {
        impl_->idr_pending_ = false;
        impl_->idr_requested_at_.reset();
        timed_out = true;
      }
    }
    if (timed_out) {
      BOOST_LOG(warning) << "VideoToolbox: IDR request timed out after "sv
                         << IDR_PENDING_TIMEOUT.count()
                         << "ms without keyframe from encoder"sv;
    }
    return timed_out;
  }

  void vt_encode_session_t::on_idr_completed() {
    if (!impl_) {
      return;
    }
    impl_->mark_idr_completed();
  }

  bool vt_encode_session_t::set_bitrate(int bitrate_kbps) {
    if (!impl_ || bitrate_kbps <= 0) {
      return false;
    }
    std::lock_guard<std::mutex> lk(impl_->session_mtx_);
    if (!impl_->session_ || impl_->shutting_down_.load(std::memory_order_acquire)) {
      return false;
    }
    return apply_vt_bitrate_locked(impl_->session_, bitrate_kbps, impl_->is_hevc_, true, false);
  }

  bool vt_encode_session_t::set_background_bitrate(int bitrate_kbps) {
    if (!impl_ || bitrate_kbps <= 0) {
      return false;
    }
    std::lock_guard<std::mutex> lk(impl_->session_mtx_);
    if (!impl_->session_ || impl_->shutting_down_.load(std::memory_order_acquire)) {
      return false;
    }
    return apply_vt_bitrate_locked(impl_->session_, bitrate_kbps, impl_->is_hevc_, true, true);
  }

  void vt_encode_session_t::invalidate_ref_frames(int64_t first_frame, int64_t last_frame) {
    (void) first_frame;
    (void) last_frame;
    BOOST_LOG(error) << "VideoToolbox: encoder does not support reference frame invalidation; requesting IDR"sv;
    request_idr_frame();
  }

  int vt_encode_session_t::in_flight_count() const {
    if (!impl_) {
      return 0;
    }
    std::lock_guard<std::mutex> lk(impl_->state_mtx_);
    return impl_->in_flight_;
  }

  int vt_encode_session_t::max_in_flight_observed() const {
    if (!impl_) {
      return 0;
    }
    std::lock_guard<std::mutex> lk(impl_->state_mtx_);
    return impl_->max_in_flight_observed_;
  }

  int64_t vt_encode_session_t::estimated_svc_us() const {
    if (!impl_) {
      return 0;
    }
    std::lock_guard<std::mutex> lk(impl_->state_mtx_);
    return impl_->svc_est_us_;
  }

  std::unique_ptr<vt_encode_session_t> make_vt_encode_session(
    platf::display_t *disp,
    const encoder_t &encoder,
    const config_t &config,
    int width,
    int height,
    std::unique_ptr<platf::vt_encode_device_t> encode_device,
    const SS_HDR_METADATA *hdr_metadata_override
  ) {
    if (!encode_device) {
      return nullptr;
    }

    CMVideoCodecType codec_type = 0;
    bool is_hevc = false;
    switch (config.videoFormat) {
      case 0:
        codec_type = kCMVideoCodecType_H264;
        is_hevc = false;
        break;
      case 1:
        codec_type = kCMVideoCodecType_HEVC;
        is_hevc = true;
        break;
      default:
        BOOST_LOG(info) << "VideoToolbox: unsupported videoFormat="sv << config.videoFormat;
        return nullptr;
    }

    if (width <= 0 || height <= 0) {
      BOOST_LOG(error) << "VideoToolbox: invalid encode dimensions "sv << width << 'x' << height;
      return nullptr;
    }

    if (config.chromaSamplingType == 1 && !is_hevc) {
      BOOST_LOG(info) << "VideoToolbox: YUV 4:4:4 chroma sampling is only supported with HEVC"sv;
      return nullptr;
    }

    // Configure capture pixel format (4:2:0/4:4:4, 8/10-bit, full vs video range) and resolution
    // BEFORE any dummy_img() call.
    auto colorspace = encode_device->colorspace;
    if (!is_hevc && (config.dynamicRange > 0 || colorspace.bit_depth == 10)) {
      BOOST_LOG(warning) << "VideoToolbox: 10-bit H.264 encoding is not supported"sv;
      return nullptr;
    }

    // Guardrail #1: Dolby Vision Profile 8 RPU template uses bl_video_full_range_flag=0
    // with Limited Range offsets (16<<20). Force Video Range for DV 8.1/8.4 while keeping
    // Full Range active for plain HDR10 / HDR10+ / HLG / 4:4:4.
    const bool is_dv = dynamic_hdr_is_dolby_vision(config.dynamicHdrFormat);
    if (is_dv && colorspace.full_range) {
      colorspace.full_range = false;
    }
    encode_device->configure_capture(width, height, colorspace);

    CFMutableDictionaryRef encoder_spec = CFDictionaryCreateMutable(
      kCFAllocatorDefault,
      4,
      &kCFTypeDictionaryKeyCallBacks,
      &kCFTypeDictionaryValueCallBacks
    );
    if (!encoder_spec) {
      return nullptr;
    }
    auto release_spec = util::fail_guard([encoder_spec]() {
      CFRelease(encoder_spec);
    });

    if (config::video.vt.vt_require_sw) {
      CFDictionarySetValue(encoder_spec, kVTVideoEncoderSpecification_EnableHardwareAcceleratedVideoEncoder, kCFBooleanFalse);
    } else {
      CFDictionarySetValue(encoder_spec, kVTVideoEncoderSpecification_EnableHardwareAcceleratedVideoEncoder, kCFBooleanTrue);
      if (!config::video.vt.vt_allow_sw) {
        CFDictionarySetValue(encoder_spec, kVTVideoEncoderSpecification_RequireHardwareAcceleratedVideoEncoder, kCFBooleanTrue);
      }
    }
    // Note: Do NOT enable kVTVideoEncoderSpecification_EnableLowLatencyRateControl on Apple
    // Silicon H.264 — it forces hardware VBV frame dropping (ignoring EnableFrameDropping=0)
    // and drops 50%-90% of frames under high entropy, scene-cuts, or low bitrates (<10 Mbps).
    // Standard hardware H.264 with RealTime=false + MaximizePowerEfficiency=false +
    // PrioritizeEncodingSpeedOverQuality=true achieves zero drops and equivalent ~8.5ms
    // paced latency once SDR colorimetry is aligned.
    constexpr bool h264_low_latency = false;

    auto impl = std::make_unique<vt_encode_session_t::impl_t>();
    impl->is_hevc_ = is_hevc;
    impl->is_hdr_ = colorspace_is_hdr(colorspace);
    impl->is_hlg_ = (colorspace.colorspace == colorspace_e::bt2020hlg);

    VTCompressionSessionRef session = nullptr;
    OSStatus create_status = VTCompressionSessionCreate(
      kCFAllocatorDefault,
      width,
      height,
      codec_type,
      encoder_spec,
      nullptr,  // Pass external IOSurface CVPixelBuffers directly without internal pool copies
      kCFAllocatorDefault,
      &vt_encode_session_t::impl_t::output_callback,
      impl.get(),
      &session
    );

    if (create_status != noErr || !session) {
      BOOST_LOG(error) << "VideoToolbox: VTCompressionSessionCreate failed for "sv
                       << (is_hevc ? "HEVC"sv : "H.264"sv) << " ("sv << width << 'x' << height
                       << ") status="sv << create_status;
      return nullptr;
    }
    impl->session_ = session;
    impl->low_latency_ = h264_low_latency;

    const double expected_fps = config.framerateX100 > 0 ?
                                  static_cast<double>(config.framerateX100) / 100.0 :
                                  static_cast<double>(config.framerate);

    // Real-time & low-latency pipeline properties.
    // On Apple Silicon M4 (macOS 26), RealTime=true triggers a ~5-second Media Engine power
    // governor on high-pixel-rate HEVC (>600 MP/s, e.g. 4K@90/120), downclocking from ~105fps
    // (9.5ms) to ~70fps (14.1ms). Switching to RealTime=false + MaximizePowerEfficiency=false
    // preserves 0-frame buffering (with AllowFrameReordering=false + PrioritizeSpeed=true) and
    // holds full sustained clock.
    const bool config_realtime = config::video.vt.vt_realtime != 0;
    const bool realtime = vt::should_use_vt_realtime(config_realtime, is_hevc, width, height, expected_fps);
    set_vt_bool(session, kVTCompressionPropertyKey_RealTime, realtime);
    if (!realtime) {
      if (@available(macOS 10.14, *)) {
        set_vt_bool(session, kVTCompressionPropertyKey_MaximizePowerEfficiency, false);
      }
    }
    if (!h264_low_latency) {
      if (@available(macOS 11.0, *)) {
        set_vt_bool(session, kVTCompressionPropertyKey_PrioritizeEncodingSpeedOverQuality, true);
      }
    }
    set_vt_bool(session, kVTCompressionPropertyKey_AllowTemporalCompression, true);
    set_vt_bool(session, kVTCompressionPropertyKey_AllowFrameReordering, false);
    set_vt_bool(session, kVTCompressionPropertyKey_AllowOpenGOP, false);
    // On Apple Silicon VideoToolbox, MaxKeyFrameInterval=0 means "unspecified" (hardware defaults
    // to a periodic keyframe every 2 seconds / 120 frames at 60fps). Use INT32_MAX for infinite GOP
    // so IDRs are emitted only on demand, and MaxKeyFrameIntervalDuration=0.0 (documented "no limit").
    set_vt_int(session, kVTCompressionPropertyKey_MaxKeyFrameInterval, std::numeric_limits<int>::max());
    set_vt_double(session, kVTCompressionPropertyKey_MaxKeyFrameIntervalDuration, 0.0);

    if (expected_fps > 0.0) {
      impl->expected_frame_interval_us_ = static_cast<int64_t>(std::llround(1'000'000.0 / expected_fps));
      set_vt_double(session, kVTCompressionPropertyKey_ExpectedFrameRate, expected_fps);
    }

    // Profile / Level & H.264 entropy coding
    if (is_hevc) {
      const bool is_10bit = config.dynamicRange > 0 || colorspace.bit_depth == 10;
      const bool is_444 = config.chromaSamplingType == 1;
      CFStringRef profile = nullptr;
      if (is_444) {
        profile = is_10bit ? CFSTR("HEVC_Main44410_AutoLevel") : CFSTR("HEVC_Main444_AutoLevel");
      } else {
        profile = is_10bit ? kVTProfileLevel_HEVC_Main10_AutoLevel : kVTProfileLevel_HEVC_Main_AutoLevel;
      }
      const OSStatus profile_status = VTSessionSetProperty(session, kVTCompressionPropertyKey_ProfileLevel, profile);
      if (profile_status != noErr) {
        if (is_444) {
          BOOST_LOG(info) << "VideoToolbox: HEVC 4:4:4 profile ("sv
                          << (is_10bit ? "10-bit"sv : "8-bit"sv)
                          << ") unsupported by encoder (status="sv << profile_status << ")"sv;
          return nullptr;
        }
        BOOST_LOG(warning) << "VideoToolbox: failed to set HEVC ProfileLevel (status="sv << profile_status << ")"sv;
      }

      // Guardrail #2: Prevent Apple HW HEVC from auto-emitting UNSPEC62 on plain HLG or
      // duplicating our scene-adaptive Metal-analyzed Dolby Vision 8.4 RPU.
      if (@available(macOS 11.0, *)) {
        const OSStatus ins_status = VTSessionSetProperty(
          session,
          kVTCompressionPropertyKey_HDRMetadataInsertionMode,
          kVTHDRMetadataInsertionMode_None
        );
        if (ins_status != noErr) {
          BOOST_LOG(debug) << "VideoToolbox: HDRMetadataInsertionMode=None returned status="sv << ins_status;
        }
      }
    } else {
      const CFStringRef h264_profile = h264_low_latency ?
                                         kVTProfileLevel_H264_ConstrainedHigh_AutoLevel :
                                         kVTProfileLevel_H264_High_AutoLevel;
      const OSStatus profile_status = VTSessionSetProperty(
        session,
        kVTCompressionPropertyKey_ProfileLevel,
        h264_profile
      );
      if (profile_status != noErr) {
        BOOST_LOG(warning) << "VideoToolbox: failed to set H.264 ProfileLevel (status="sv << profile_status << ")"sv;
      }

      if (config::video.vt.vt_coder == 1) {
        const OSStatus entropy_status = VTSessionSetProperty(session, kVTCompressionPropertyKey_H264EntropyMode, kVTH264EntropyMode_CABAC);
        if (entropy_status != noErr) {
          BOOST_LOG(warning) << "VideoToolbox: failed to set H.264 CABAC entropy mode (status="sv << entropy_status << ")"sv;
        }
      } else if (config::video.vt.vt_coder == 2) {
        const OSStatus entropy_status = VTSessionSetProperty(session, kVTCompressionPropertyKey_H264EntropyMode, kVTH264EntropyMode_CAVLC);
        if (entropy_status != noErr) {
          BOOST_LOG(warning) << "VideoToolbox: failed to set H.264 CAVLC entropy mode (status="sv << entropy_status << ")"sv;
        }
      }
    }

    // Reference buffer count (H.264 >= 2 avoids Apple Silicon all-IDR/M1 stall; HEVC defaults to 1)
    const int ref_count = vt::resolve_ref_buffer_count(config.videoFormat, config.numRefFrames);
    if (@available(macOS 13.0, *)) {
      const OSStatus ref_status = set_vt_int(session, kVTCompressionPropertyKey_ReferenceBufferCount, ref_count);
      if (ref_status != noErr) {
        BOOST_LOG(debug) << "VideoToolbox: ReferenceBufferCount="sv << ref_count
                         << " returned status="sv << ref_status;
      }
    }

    // Rate control: AverageBitRate (+ adaptive 1.25x-1.40x dual-tuple 1.0s + 0.20s DataRateLimits
    // for HEVC; H.264 omits DataRateLimits to avoid the Apple Silicon scene-cut leaky-bucket latch bug).
    const int initial_kbps = vt::clamp_bitrate_kbps(config.bitrate, config::host_max_bitrate_kbps());
    BOOST_LOG(info) << "VideoToolbox: streaming bitrate is "sv << (static_cast<int64_t>(initial_kbps) * 1000LL);
    apply_vt_bitrate_locked(session, initial_kbps, is_hevc, false);

    // Colorimetry
    CFStringRef primaries = kCVImageBufferColorPrimaries_ITU_R_709_2;
    CFStringRef transfer = kCVImageBufferTransferFunction_ITU_R_709_2;
    CFStringRef matrix = kCVImageBufferYCbCrMatrix_ITU_R_709_2;
    switch (colorspace.colorspace) {
      case colorspace_e::rec601:
        primaries = kCVImageBufferColorPrimaries_SMPTE_C;
        transfer = kCVImageBufferTransferFunction_ITU_R_709_2;
        matrix = kCVImageBufferYCbCrMatrix_ITU_R_601_4;
        break;
      case colorspace_e::rec709:
        primaries = kCVImageBufferColorPrimaries_ITU_R_709_2;
        transfer = kCVImageBufferTransferFunction_ITU_R_709_2;
        matrix = kCVImageBufferYCbCrMatrix_ITU_R_709_2;
        break;
      case colorspace_e::bt2020sdr:
        primaries = kCVImageBufferColorPrimaries_ITU_R_2020;
        transfer = kCVImageBufferTransferFunction_ITU_R_2020;
        matrix = kCVImageBufferYCbCrMatrix_ITU_R_2020;
        break;
      case colorspace_e::bt2020:
        primaries = kCVImageBufferColorPrimaries_ITU_R_2020;
        transfer = kCVImageBufferTransferFunction_SMPTE_ST_2084_PQ;
        matrix = kCVImageBufferYCbCrMatrix_ITU_R_2020;
        break;
      case colorspace_e::bt2020hlg:
        primaries = kCVImageBufferColorPrimaries_ITU_R_2020;
        transfer = kCVImageBufferTransferFunction_ITU_R_2100_HLG;
        matrix = kCVImageBufferYCbCrMatrix_ITU_R_2020;
        break;
    }
    impl->color_primaries_ = primaries;
    impl->transfer_function_ = transfer;
    impl->ycbcr_matrix_ = matrix;
    VTSessionSetProperty(session, kVTCompressionPropertyKey_ColorPrimaries, primaries);
    VTSessionSetProperty(session, kVTCompressionPropertyKey_TransferFunction, transfer);
    VTSessionSetProperty(session, kVTCompressionPropertyKey_YCbCrMatrix, matrix);

    // HDR10 static metadata (ST.2086 Mastering Display + Content Light Level)
    SS_HDR_METADATA hdr_metadata {};
    bool have_hdr_metadata = false;
    if (colorspace_is_hdr(colorspace)) {
      if (hdr_metadata_override) {
        hdr_metadata = *hdr_metadata_override;
        have_hdr_metadata = true;
      } else if (disp && disp->get_hdr_metadata(hdr_metadata)) {
        have_hdr_metadata = true;
      } else {
        BOOST_LOG(warning) << "VideoToolbox: couldn't obtain display HDR metadata for HDR colorspace"sv;
      }

      if (have_hdr_metadata) {
        const auto mdcv = vt::pack_hdr10_mdcv(hdr_metadata);
        const auto clli = vt::pack_hdr10_clli(hdr_metadata);
        if (@available(macOS 11.0, *)) {
          if (mdcv) {
            CFDataRef mdcv_data = CFDataCreate(kCFAllocatorDefault, mdcv->data(), static_cast<CFIndex>(mdcv->size()));
            if (mdcv_data) {
              VTSessionSetProperty(session, kVTCompressionPropertyKey_MasteringDisplayColorVolume, mdcv_data);
              CFRelease(mdcv_data);
            }
          }
          if (clli) {
            CFDataRef clli_data = CFDataCreate(kCFAllocatorDefault, clli->data(), static_cast<CFIndex>(clli->size()));
            if (clli_data) {
              VTSessionSetProperty(session, kVTCompressionPropertyKey_ContentLightLevelInfo, clli_data);
              CFRelease(clli_data);
            }
          }
        }

        // Prebuild in-band Annex-B HDR10 static prefix SEIs for PQ IDR frames.
        if (is_hevc && colorspace.colorspace == colorspace_e::bt2020) {
          if (mdcv) {
            const auto mdcv_sei = macos_hdr::build_hevc_mdcv_sei(*mdcv);
            impl->static_hdr_sei_annexb_.insert(impl->static_hdr_sei_annexb_.end(), mdcv_sei.begin(), mdcv_sei.end());
          }
          if (clli) {
            const auto clli_sei = macos_hdr::build_hevc_clli_sei(*clli);
            impl->static_hdr_sei_annexb_.insert(impl->static_hdr_sei_annexb_.end(), clli_sei.begin(), clli_sei.end());
          }
        }
      }
    }

    const OSStatus prep_status = VTCompressionSessionPrepareToEncodeFrames(session);
    if (prep_status != noErr) {
      BOOST_LOG(error) << "VideoToolbox: VTCompressionSessionPrepareToEncodeFrames failed (status="sv << prep_status << ")"sv;
      return nullptr;
    }

    // Configure dynamic HDR metadata + zero-copy Metal luminance analyzer ONLY when negotiated.
    const auto dyn_fmt = static_cast<macos_hdr::dynamic_hdr_format_e>(static_cast<std::uint8_t>(config.dynamicHdrFormat));
    const bool want_dynamic_hdr =
      is_hevc &&
      colorspace_is_hdr(colorspace) &&
      (dyn_fmt == macos_hdr::dynamic_hdr_format_e::hdr10_plus ||
       dyn_fmt == macos_hdr::dynamic_hdr_format_e::dolby_vision_8_1 ||
       dyn_fmt == macos_hdr::dynamic_hdr_format_e::dolby_vision_8_4);
    if (want_dynamic_hdr) {
      const std::uint16_t host_mastering_peak =
        (have_hdr_metadata && hdr_metadata.maxDisplayLuminance >= 1 && hdr_metadata.maxDisplayLuminance <= 10000) ?
          hdr_metadata.maxDisplayLuminance :
          1000;
      const std::uint16_t host_mastering_min =
        (have_hdr_metadata && hdr_metadata.minDisplayLuminance >= 1 && hdr_metadata.minDisplayLuminance <= 10000) ?
          hdr_metadata.minDisplayLuminance :
          1;
      const std::uint16_t host_max_cll =
        (have_hdr_metadata && hdr_metadata.maxContentLightLevel <= 10000) ? hdr_metadata.maxContentLightLevel : 0;
      const std::uint16_t host_max_fall =
        (have_hdr_metadata && hdr_metadata.maxFrameAverageLightLevel <= 10000) ? hdr_metadata.maxFrameAverageLightLevel : 0;

      macos_hdr::dynamic_hdr_session_config_t dyn_cfg {};
      dyn_cfg.format = dyn_fmt;
      dyn_cfg.target_display_luminance_nits = macos_hdr::resolve_target_display_luminance(
        config.clientMaxBrightness > 0 ? std::optional<std::uint16_t>(config.clientMaxBrightness) : std::nullopt,
        host_mastering_peak
      );
      dyn_cfg.dv_config.source_mastering_peak_nits = host_mastering_peak;
      dyn_cfg.dv_config.mastering_min_nits_x10000 = host_mastering_min;
      dyn_cfg.dv_config.max_cll_nits = host_max_cll;
      dyn_cfg.dv_config.max_fall_nits = host_max_fall;

      auto analyzer = std::make_unique<macos_hdr::hdr_luminance_analyzer_t>();
      if (analyzer->init() && impl->dynamic_hdr_session_.configure(dyn_cfg)) {
        impl->luminance_analyzer_ = std::move(analyzer);
        BOOST_LOG(info) << "VideoToolbox: dynamic HDR pipeline active (format="sv
                        << static_cast<int>(dyn_fmt)
                        << ", target_nits="sv << dyn_cfg.target_display_luminance_nits
                        << ", mastering_peak="sv << host_mastering_peak << ")"sv;
      } else {
        impl->dynamic_hdr_session_.disable();
        BOOST_LOG(warning) << "VideoToolbox: dynamic HDR initialization failed; falling back to static HDR"sv;
      }
    }

    // Configure CBS VUI injection if probe flagged VUI_PARAMETERS missing (or FORCE_VIDEO_HEADER_REPLACE)
    const auto &video_format = encoder.codec_from_config(config);
    impl->inject_ = (config.videoFormat <= 1 && !video_format[encoder_t::VUI_PARAMETERS]) ? (1 + config.videoFormat) : 0;

    const auto av_cs = avcodec_colorspace_from_sunshine_colorspace(colorspace);
    // VUI color_range is synchronized strictly with the actual capture pixel buffer range
    // (10-bit Full Range xf20/xf44 uses JPEG; Limited Range x420/x444 & DV use MPEG).
    impl->color_info_ = cbs::color_info_t {
      ref_count,
      static_cast<int>(av_cs.range),
      static_cast<int>(av_cs.primaries),
      static_cast<int>(av_cs.transfer_function),
      static_cast<int>(av_cs.matrix),
    };
    impl->device_ = std::move(encode_device);

    BOOST_LOG(info) << "VideoToolbox: native VTCompressionSession ready ("sv
                    << (is_hevc ? "HEVC"sv : "H.264"sv) << ", "sv << width << 'x' << height
                    << (config.chromaSamplingType == 1 ? ", 4:4:4"sv : ", 4:2:0"sv)
                    << ", "sv << colorspace.bit_depth << "-bit"sv
                    << (colorspace.full_range ? ", full"sv : ", limited"sv)
                    << ", fps="sv << expected_fps << ", refs="sv << ref_count
                    << ", realtime="sv << (realtime ? "true"sv : "false"sv)
                    << ", low_latency="sv << (h264_low_latency ? "true"sv : "false"sv) << ")"sv;

    return std::make_unique<vt_encode_session_t>(std::move(impl));
  }
}  // namespace video
