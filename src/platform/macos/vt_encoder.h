/**
 * @file src/platform/macos/vt_encoder.h
 * @brief Pure C++ declarations for the native macOS VideoToolbox encoder.
 */
#pragma once

#ifdef __APPLE__

// standard includes
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

// platform includes (pure C CoreMedia/CoreVideo — no ObjC/AVFoundation)
#include <CoreMedia/CoreMedia.h>
#include <CoreVideo/CoreVideo.h>

// local includes
#include "src/video.h"

namespace video::vt {
  /// Maximum concurrent frames allowed inside VTCompressionSession before backpressure wait.
  inline constexpr int kMaxInFlight = 2;

  /// Just-in-time lead window (microseconds) before estimated hardware completion to submit the 2nd frame.
  /// Paired with hybrid cv.wait_for + mach_wait_until() sub-millisecond wakeup precision (eliminating
  /// macOS pthread_cond_timedwait +1.3..2.3ms timer coalescing overshoot), 2ms keeps the Apple Silicon
  /// Media Engine continuously fed at saturated 4K@120 while trimming ~1ms of in-flight VT queue wait.
  inline constexpr int64_t kJitLeadUs = 2'000;

  /// Percentage of expected_frame_interval_us below which VT is considered unsaturated and skips JIT
  /// pre-pop sleeping (e.g. 1080p60, 4K60, 1440p120 finish well before the next capture arrives).
  inline constexpr int64_t kJitSaturationThresholdPct = 85;

  /// Pixel-rate reference threshold (retained for API compatibility).
  /// Empirically on Apple Silicon M4 (macOS 26), RealTime=true provides no latency advantage over
  /// RealTime=false + MaximizePowerEfficiency=false + AllowFrameReordering=false + PrioritizeSpeed=true,
  /// while triggering both the ~5s Media Engine power governor (even at 2K@144 and 3440x1440@120) and
  /// VBV hard frame drops on low-bitrate HEVC streams.
  inline constexpr std::int64_t kHighPixelRateHevcThreshold = 600'000'000LL;

  /// Rate-control DataRateLimits parameters (bytes allowed over window_sec).
  struct data_rate_limit_t {
    std::int64_t bytes;
    double window_sec;
  };

  /// Dual-tuple VideoToolbox DataRateLimits: 1.0s sustained rate cap + 0.20s short-window peak cap.
  struct dual_data_rate_limits_t {
    data_rate_limit_t sustained {0, 0.0};
    data_rate_limit_t short_burst {0, 0.0};
  };

  /**
   * @brief Compute VideoToolbox DataRateLimits (1.0s sustained + optional 0.20s short-window peak cap).
   *
   * - H.264 (`is_hevc == false`): returns zeroed limits (omits DataRateLimits, using AverageBitRate
   *   alone). Empirically on Apple Silicon M4 (macOS 26), setting DataRateLimits or ConstantBitRate
   *   on H.264 triggers a firmware leaky-bucket latch bug on the first scene cut that permanently
   *   explodes bitrate 4-14x.
   * - HEVC (`is_hevc == true`): uses a 1.0s window with an adaptive multiplier (1.25x at <=15 Mbps,
   *   smoothly interpolated to 1.40x at >=30 Mbps) paired with a short-window peak cap (0.20s up to
   *   1.20 MB, then proportionally shortened at high bitrates to keep single hard-cut frames well
   *   under Chrome WebRTC's 2048-packet H26xPacketBuffer ceiling without throttling sustained rate).
   * - When `allow_sub_mbps == true` and `bitrate_kbps < 1000`, clamps down to 50 Kbps and returns
   *   only the 1.0s sustained limit (with a 4 KB floor) for ultra-low-bitrate streams.
   */
  dual_data_rate_limits_t compute_data_rate_limits(
    int bitrate_kbps,
    bool is_hevc = true,
    bool allow_sub_mbps = false
  );

  /**
   * @brief Decide whether kVTCompressionPropertyKey_RealTime should be enabled for a session.
   */
  bool should_use_vt_realtime(
    bool config_realtime,
    bool is_hevc,
    int width,
    int height,
    double expected_fps
  );

  /// Upper bound on pre-pop JIT pacing wait (microseconds) so stall detection & shutdown remain responsive.
  inline constexpr int64_t kMaxJitWaitUs = 50'000;

  /**
   * @brief Tag an untagged planar YCbCr CVPixelBuffer with the encode session's colorimetry.
   *
   * ScreenCaptureKit leaves ColorPrimaries/TransferFunction/YCbCrMatrix unset on 4:4:4 (`444f`/`444v`)
   * and SDR 10-bit (`xf20`/`xf44`) IOSurfaces, which forces VideoToolbox to insert a redundant ~3.5ms
   * VTPixelTransfer pass per frame. Only tags planar buffers where all three attachments are absent,
   * leaving already-tagged buffers (4:2:0 Rec.709, HDR PQ, HLG, Display P3) untouched.
   *
   * @return true if attachments were populated, false if the buffer was null, non-planar, or already tagged.
   */
  bool tag_untagged_ycbcr_colorimetry(
    CVPixelBufferRef pixel_buffer,
    CFStringRef primaries,
    CFStringRef transfer,
    CFStringRef matrix
  );

  /**
   * @brief Align SDR planar YCbCr CVPixelBuffer colorimetry attachments with the encode session.
   *
   * On macOS 26 Apple Silicon, ScreenCaptureKit leaves CP/TF/YM unset on 4:4:4 (`444f`/`444v`)
   * and SDR 10-bit (`xf20`/`xf44`), while on 4:2:0 (`420f`/`420v`) it often emits partial tags
   * (YCbCrMatrix without CP/TF) or sRGB/display ICC profiles. Any partial or mismatched SDR
   * attachment (including sRGB transfer or Rec.709 primaries against a Rec.601 SMPTE_C session)
   * triggers an implicit ~2.5-7ms VTPixelTransfer pass per frame.
   *
   * When the buffer is planar and either has no YCbCrMatrix attachment or its YCbCrMatrix already
   * matches @p matrix (configured via SCStreamConfiguration.colorMatrix), stamps the session's
   * (primaries, transfer, matrix) and strips redundant ICC/CGColorSpace attachments so VT encodes
   * zero-copy. If an existing YCbCrMatrix differs from @p matrix, preserves all attachments so VT
   * performs accurate matrix conversion without hue shift.
   *
   * @return true if attachments were aligned/updated, false otherwise.
   */
  bool align_sdr_ycbcr_colorimetry(
    CVPixelBufferRef pixel_buffer,
    CFStringRef primaries,
    CFStringRef transfer,
    CFStringRef matrix
  );

  /**
   * @brief Update the hardware encode service-time EWMA (microseconds) from a completed non-IDR frame.
   *
   * Uses max(submit_us, prev_done_us) as the effective hardware start time so pipelined queue wait
   * does not inflate the hardware service-time estimate.
   */
  int64_t update_svc_ewma_us(int64_t prev_est_us, int64_t submit_us, int64_t prev_done_us, int64_t done_us);

  /**
   * @brief Compute the just-in-time wait duration (microseconds) before popping & submitting the 2nd frame.
   *
   * Returns 0 unless exactly one frame is in-flight, estimated hardware service time exceeds jit_lead_us,
   * and (when expected_frame_interval_us > 0) service time is near/above saturation (>= 85% of frame interval).
   */
  int64_t compute_jit_wait_us(
    int in_flight,
    int64_t now_us,
    int64_t last_submit_us,
    int64_t last_done_us,
    int64_t svc_est_us,
    int64_t jit_lead_us = kJitLeadUs,
    int64_t expected_frame_interval_us = 0
  );

  /**
   * @brief Resolve the VTCompressionPropertyKey_ReferenceBufferCount value for a codec.
   *
   * H.264 requires at least 2 reference buffers on Apple Silicon (1 triggers all-IDR output
   * and automatic selection can stall M1 after the initial IDR). HEVC defaults to 1 (or the
   * client-requested num_ref_frames when > 0).
   */
  int resolve_ref_buffer_count(int video_format, int num_ref_frames);

  /**
   * @brief Clamp a target bitrate in Kbps against an optional max_bitrate ceiling into [1000, 800000].
   */
  int clamp_bitrate_kbps(int bitrate_kbps, int max_bitrate_kbps = 0);

  /**
   * @brief Convert length-prefixed AVCC/HVCC NALUs to Annex-B (00 00 00 01 prefixed) and append to @p out.
   *
   * On error (invalid @p nal_length_size, null/empty input, zero-length NALU, truncated length
   * header, or out-of-bounds NALU size), @p out is restored to its original size and false is returned.
   */
  bool avcc_to_annexb(const std::uint8_t *data, std::size_t size, int nal_length_size, std::vector<std::uint8_t> &out);

  /**
   * @brief Convert length-prefixed HVCC NALUs to Annex-B in a single O(NALU) pass with optional
   *        UNSPEC62 stripping and inline prefix-SEI insertion immediately before the first VCL NALU.
   *
   * Avoids O(N) Annex-B byte scanning and vector::insert memmove of 100-300KB HDR frames.
   */
  bool avcc_to_annexb_hevc(
    const std::uint8_t *data,
    std::size_t size,
    int nal_length_size,
    std::vector<std::uint8_t> &out,
    bool strip_unspec62,
    const std::uint8_t *prefix_sei_data = nullptr,
    std::size_t prefix_sei_size = 0,
    const std::uint8_t *prefix_sei2_data = nullptr,
    std::size_t prefix_sei2_size = 0,
    bool *out_saw_vcl = nullptr
  );

  /**
   * @brief Serialize ordered raw parameter sets (without start codes) as Annex-B (00 00 00 01 prefixed).
   *
   * On error (empty list or any null/empty entry), @p out is restored to its original size and false is returned.
   */
  bool serialize_param_sets_annexb(
    const std::vector<std::pair<const std::uint8_t *, std::size_t>> &param_sets,
    std::vector<std::uint8_t> &out
  );

  /**
   * @brief Extract H.264 (SPS+PPS) or HEVC (VPS+SPS+PPS) parameter sets from a CMFormatDescriptionRef
   *        and append them in Annex-B format (00 00 00 01 prefixed) to @p out.
   */
  bool extract_param_sets_annexb(
    CMFormatDescriptionRef format_desc,
    bool is_hevc,
    std::vector<std::uint8_t> &out,
    int *out_nal_length_size = nullptr
  );

  /**
   * @brief Pack SMPTE ST.2086 mastering display color volume metadata into 24-byte big-endian format
   *        (ISO/IEC 23008-2 D.2.28: G/B/R primary order, luminance in 0.0001 cd/m^2).
   * @return 24-byte payload, or std::nullopt when primaries[0].x == 0 or maxDisplayLuminance == 0.
   */
  std::optional<std::array<std::uint8_t, 24>> pack_hdr10_mdcv(const SS_HDR_METADATA &metadata);

  /**
   * @brief Pack Content Light Level Info (MaxCLL, MaxFALL) into 4-byte big-endian format.
   * @return 4-byte payload, or std::nullopt when both MaxCLL and MaxFALL are 0.
   */
  std::optional<std::array<std::uint8_t, 4>> pack_hdr10_clli(const SS_HDR_METADATA &metadata);

  /**
   * @brief Replace the first exact occurrence of @p old_nal in @p buffer (within the first
   *        @p max_search_len bytes) with @p new_nal.
   * @return True if replaced, false if not found or invalid input.
   */
  bool patch_nal_in_place(
    std::vector<std::uint8_t> &buffer,
    const std::uint8_t *old_nal,
    std::size_t old_size,
    const std::uint8_t *new_nal,
    std::size_t new_size,
    std::size_t max_search_len = static_cast<std::size_t>(-1)
  );
}  // namespace video::vt

namespace video {
  class vt_encode_session_t: public encode_session_t {
  public:
    struct impl_t;

    explicit vt_encode_session_t(std::unique_ptr<impl_t> impl);
    ~vt_encode_session_t() override;

    vt_encode_session_t(const vt_encode_session_t &) = delete;
    vt_encode_session_t &operator=(const vt_encode_session_t &) = delete;

    int convert(platf::img_t &img) override;

    /**
     * @brief Submit the currently converted CVPixelBufferRef asynchronously to VTCompressionSession.
     */
    int encode_frame(
      int64_t frame_nr,
      safe::mail_raw_t::queue_t<packet_t> &packets,
      void *channel_data,
      std::optional<std::chrono::steady_clock::time_point> frame_timestamp
    );

    /**
     * @brief Submit an explicit CVPixelBufferRef asynchronously to VTCompressionSession.
     */
    int encode_pixel_buffer(
      CVPixelBufferRef pixel_buffer,
      int64_t frame_nr,
      safe::mail_raw_t::queue_t<packet_t> &packets,
      void *channel_data = nullptr,
      std::optional<std::chrono::steady_clock::time_point> frame_timestamp = std::nullopt
    );

    int flush() override;
    void wait_before_capture_pop(bool force_idr) override;

    void request_idr_frame() override;
    void request_normal_frame() override;
    bool is_idr_pending() const override;
    bool check_idr_timeout(std::chrono::steady_clock::time_point now) override;
    void on_idr_completed() override;

    bool set_bitrate(int bitrate_kbps) override;
    bool set_background_bitrate(int bitrate_kbps) override;
    void invalidate_ref_frames(int64_t first_frame, int64_t last_frame) override;

    /// Current number of frames in-flight inside VTCompressionSession.
    int in_flight_count() const;

    /// Peak concurrent in-flight frame count observed during this session.
    int max_in_flight_observed() const;

    /// Current EWMA estimate of hardware encode service time in microseconds (0 before first non-IDR).
    int64_t estimated_svc_us() const;

  private:
    std::unique_ptr<impl_t> impl_;
  };

  /**
   * @brief Create a native macOS VideoToolbox encode session.
   *
   * @param disp Optional display used to query HDR metadata (may be nullptr in tests).
   * @param encoder Encoder descriptor (used for VUI_PARAMETERS flag).
   * @param config Stream encoding configuration.
   * @param width Target encode width in pixels.
   * @param height Target encode height in pixels.
   * @param encode_device Native VT encode device (configures capture resolution/format and holds colorspace).
   * @param hdr_metadata_override Optional explicit HDR10 metadata (overrides disp->get_hdr_metadata).
   */
  std::unique_ptr<vt_encode_session_t> make_vt_encode_session(
    platf::display_t *disp,
    const encoder_t &encoder,
    const config_t &config,
    int width,
    int height,
    std::unique_ptr<platf::vt_encode_device_t> encode_device,
    const SS_HDR_METADATA *hdr_metadata_override = nullptr
  );
}  // namespace video

#endif  // __APPLE__
