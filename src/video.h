/**
 * @file src/video.h
 * @brief Declarations for video.
 */
#pragma once

// standard includes
#include <atomic>
#include <chrono>
#include <deque>
#include <optional>

// local includes
#include "input.h"
#include "platform/common.h"
#include "thread_safe.h"
#include "video_colorspace.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
}

struct AVPacket;

namespace video {

  /**
   * @brief Negotiated dynamic HDR format reported in X-SS-Dynamic-HDR.
   * @details Values are wire-stable and match Foundation-Sunshine / MoonlightEnhanced.
   */
  enum class dynamic_hdr_format_e : std::uint8_t {
    none = 0,  ///< Plain HDR10, plain HLG, or SDR
    hdr10_plus = 1,  ///< SMPTE ST 2094-40 (PQ)
    hdr_vivid_pq = 2,  ///< CUVA HDR Vivid (PQ)
    hdr_vivid_hlg = 3,  ///< CUVA HDR Vivid (HLG)
    dolby_vision_8_1 = 4,  ///< Dolby Vision Profile 8.1 (PQ base)
    dolby_vision_8_4 = 5,  ///< Dolby Vision Profile 8.4 (HLG base)
  };

  inline constexpr bool dynamic_hdr_is_dolby_vision(dynamic_hdr_format_e format) noexcept {
    return format == dynamic_hdr_format_e::dolby_vision_8_1 ||
           format == dynamic_hdr_format_e::dolby_vision_8_4;
  }

  /* Encoding configuration requested by remote client */
  struct resize_t {
    int width {0};
    int height {0};
  };

  struct config_t {
    int width;  // Video width in pixels
    int height;  // Video height in pixels
    int framerate;  // Requested framerate, used in individual frame bitrate budget calculation
    int framerateX100;  // Optional field for streaming at NTSC or similar rates e.g. 59.94 = 5994
    int bitrate;  // Video bitrate in kilobits (1000 bits) for requested framerate
    int slicesPerFrame;  // Number of slices per frame
    int numRefFrames;  // Max number of reference frames

    /* Requested color range and SDR encoding colorspace, HDR encoding colorspace is BT.2020+ST2084 (dynamicRange=1) or BT.2020+HLG (dynamicRange=2)
       Color range (encoderCscMode & 0x1) : 0 - limited, 1 - full
       SDR encoding colorspace (encoderCscMode >> 1) : 0 - BT.601, 1 - BT.709, 2 - BT.2020 */
    int encoderCscMode;

    int videoFormat;  // 0 - H.264, 1 - HEVC, 2 - AV1

    /* Encoding dynamic range / transfer mode: 0 - 8-bit SDR, 1 - 10-bit PQ HDR, 2 - 10-bit HLG HDR
       HDR encoding activates when dynamicRange > 0 and the display being captured is operating in HDR mode */
    int dynamicRange;

    int chromaSamplingType;  // 0 - 4:2:0, 1 - 4:4:4

    int enableIntraRefresh;  // 0 - disabled, 1 - enabled

    // Dynamic HDR negotiation state (Foundation-Sunshine / MoonlightEnhanced compatible)
    std::uint32_t dynamicHdrCaps {0};  // x-ss-video[0].dynamicHdrCaps bitmask
    bool dynamicHdrCapsReported {false};  // True when client sent a valid dynamicHdrCaps value
    std::uint8_t dolbyVisionDirectSurface {0};  // x-ss-video[0].dolbyVisionDirectSurface (0/1)
    std::uint8_t dynamicHdrPreference {0};  // x-ss-video[0].dynamicHdrPreference (0=auto, 1=DV, 2=HDR10+, 3=HDR10)
    dynamic_hdr_format_e dynamicHdrFormat {dynamic_hdr_format_e::none};  // Host-selected format

    // Optional client display peak luminance triad (0 = unset).
    // Used ONLY for HDR10+ targeted_system_display_maximum_luminance, never for host ST.2086 MDCV / DV L6.
    std::uint16_t clientMaxBrightness {0};
    std::uint16_t clientMinBrightness {0};
    std::uint16_t clientMaxAverageBrightness {0};
  };

  platf::mem_type_e map_base_dev_type(AVHWDeviceType type);
  platf::pix_fmt_e map_pix_fmt(AVPixelFormat fmt);

  void free_ctx(AVCodecContext *ctx);
  void free_frame(AVFrame *frame);
  void free_buffer(AVBufferRef *ref);

  using avcodec_ctx_t = util::safe_ptr<AVCodecContext, free_ctx>;
  using avcodec_frame_t = util::safe_ptr<AVFrame, free_frame>;
  using avcodec_buffer_t = util::safe_ptr<AVBufferRef, free_buffer>;
  using sws_t = util::safe_ptr<SwsContext, sws_freeContext>;
  using img_event_t = std::shared_ptr<safe::event_t<std::shared_ptr<platf::img_t>>>;

  struct encoder_platform_formats_t {
    virtual ~encoder_platform_formats_t() = default;
    platf::mem_type_e dev_type;
    platf::pix_fmt_e pix_fmt_8bit, pix_fmt_10bit;
    platf::pix_fmt_e pix_fmt_yuv444_8bit, pix_fmt_yuv444_10bit;
  };

  struct encoder_platform_formats_avcodec: encoder_platform_formats_t {
    using init_buffer_function_t = std::function<util::Either<avcodec_buffer_t, int>(platf::avcodec_encode_device_t *)>;

    encoder_platform_formats_avcodec(
      const AVHWDeviceType &avcodec_base_dev_type,
      const AVHWDeviceType &avcodec_derived_dev_type,
      const AVPixelFormat &avcodec_dev_pix_fmt,
      const AVPixelFormat &avcodec_pix_fmt_8bit,
      const AVPixelFormat &avcodec_pix_fmt_10bit,
      const AVPixelFormat &avcodec_pix_fmt_yuv444_8bit,
      const AVPixelFormat &avcodec_pix_fmt_yuv444_10bit,
      const init_buffer_function_t &init_avcodec_hardware_input_buffer_function
    ):
        avcodec_base_dev_type {avcodec_base_dev_type},
        avcodec_derived_dev_type {avcodec_derived_dev_type},
        avcodec_dev_pix_fmt {avcodec_dev_pix_fmt},
        avcodec_pix_fmt_8bit {avcodec_pix_fmt_8bit},
        avcodec_pix_fmt_10bit {avcodec_pix_fmt_10bit},
        avcodec_pix_fmt_yuv444_8bit {avcodec_pix_fmt_yuv444_8bit},
        avcodec_pix_fmt_yuv444_10bit {avcodec_pix_fmt_yuv444_10bit},
        init_avcodec_hardware_input_buffer {init_avcodec_hardware_input_buffer_function} {
      dev_type = map_base_dev_type(avcodec_base_dev_type);
      pix_fmt_8bit = map_pix_fmt(avcodec_pix_fmt_8bit);
      pix_fmt_10bit = map_pix_fmt(avcodec_pix_fmt_10bit);
      pix_fmt_yuv444_8bit = map_pix_fmt(avcodec_pix_fmt_yuv444_8bit);
      pix_fmt_yuv444_10bit = map_pix_fmt(avcodec_pix_fmt_yuv444_10bit);
    }

    AVHWDeviceType avcodec_base_dev_type, avcodec_derived_dev_type;
    AVPixelFormat avcodec_dev_pix_fmt;
    AVPixelFormat avcodec_pix_fmt_8bit, avcodec_pix_fmt_10bit;
    AVPixelFormat avcodec_pix_fmt_yuv444_8bit, avcodec_pix_fmt_yuv444_10bit;

    init_buffer_function_t init_avcodec_hardware_input_buffer;
  };

  struct encoder_platform_formats_nvenc: encoder_platform_formats_t {
    encoder_platform_formats_nvenc(
      const platf::mem_type_e &dev_type,
      const platf::pix_fmt_e &pix_fmt_8bit,
      const platf::pix_fmt_e &pix_fmt_10bit,
      const platf::pix_fmt_e &pix_fmt_yuv444_8bit,
      const platf::pix_fmt_e &pix_fmt_yuv444_10bit
    ) {
      encoder_platform_formats_t::dev_type = dev_type;
      encoder_platform_formats_t::pix_fmt_8bit = pix_fmt_8bit;
      encoder_platform_formats_t::pix_fmt_10bit = pix_fmt_10bit;
      encoder_platform_formats_t::pix_fmt_yuv444_8bit = pix_fmt_yuv444_8bit;
      encoder_platform_formats_t::pix_fmt_yuv444_10bit = pix_fmt_yuv444_10bit;
    }
  };

#ifdef __APPLE__
  struct encoder_platform_formats_vt: encoder_platform_formats_t {
    encoder_platform_formats_vt(
      const platf::mem_type_e &dev_type,
      const platf::pix_fmt_e &pix_fmt_8bit,
      const platf::pix_fmt_e &pix_fmt_10bit,
      const platf::pix_fmt_e &pix_fmt_yuv444_8bit,
      const platf::pix_fmt_e &pix_fmt_yuv444_10bit
    ) {
      encoder_platform_formats_t::dev_type = dev_type;
      encoder_platform_formats_t::pix_fmt_8bit = pix_fmt_8bit;
      encoder_platform_formats_t::pix_fmt_10bit = pix_fmt_10bit;
      encoder_platform_formats_t::pix_fmt_yuv444_8bit = pix_fmt_yuv444_8bit;
      encoder_platform_formats_t::pix_fmt_yuv444_10bit = pix_fmt_yuv444_10bit;
    }
  };
#endif

  struct encoder_t {
    std::string_view name;

    enum flag_e {
      PASSED,  ///< Indicates the encoder is supported.
      REF_FRAMES_RESTRICT,  ///< Set maximum reference frames.
      DYNAMIC_RANGE,  ///< HDR support.
      YUV444,  ///< YUV 4:4:4 support.
      DYNAMIC_RANGE_YUV444,  ///< YUV 4:4:4 HDR support.
      VUI_PARAMETERS,  ///< AMD encoder with VAAPI doesn't add VUI parameters to SPS.
      MAX_FLAGS  ///< Maximum number of flags.
    };

    static std::string_view from_flag(flag_e flag) {
#define _CONVERT(x) \
  case flag_e::x: \
    return std::string_view(#x)
      switch (flag) {
        _CONVERT(PASSED);
        _CONVERT(REF_FRAMES_RESTRICT);
        _CONVERT(DYNAMIC_RANGE);
        _CONVERT(YUV444);
        _CONVERT(DYNAMIC_RANGE_YUV444);
        _CONVERT(VUI_PARAMETERS);
        _CONVERT(MAX_FLAGS);
      }
#undef _CONVERT

      return {"unknown"};
    }

    struct option_t {
      KITTY_DEFAULT_CONSTR_MOVE(option_t)
      option_t(const option_t &) = default;

      std::string name;
      std::variant<int, int *, std::optional<int> *, std::function<int()>, std::string, std::string *, std::function<const std::string(const config_t &)>> value;

      option_t(std::string &&name, decltype(value) &&value):
          name {std::move(name)},
          value {std::move(value)} {
      }
    };

    const std::unique_ptr<const encoder_platform_formats_t> platform_formats;

    struct codec_t {
      std::vector<option_t> common_options;
      std::vector<option_t> sdr_options;
      std::vector<option_t> hdr_options;
      std::vector<option_t> sdr444_options;
      std::vector<option_t> hdr444_options;
      std::vector<option_t> fallback_options;

      std::string name;
      std::bitset<MAX_FLAGS> capabilities;

      bool operator[](flag_e flag) const {
        return capabilities[(std::size_t) flag];
      }

      std::bitset<MAX_FLAGS>::reference operator[](flag_e flag) {
        return capabilities[(std::size_t) flag];
      }
    } av1, hevc, h264;

    const codec_t &codec_from_config(const config_t &config) const {
      switch (config.videoFormat) {
        default:
          BOOST_LOG(error) << "Unknown video format " << config.videoFormat << ", falling back to H.264";
          // fallthrough
        case 0:
          return h264;
        case 1:
          return hevc;
        case 2:
          return av1;
      }
    }

    uint32_t flags;
  };

  enum encoder_flag_e : uint32_t {
    DEFAULT = 0,  ///< Default flags
    PARALLEL_ENCODING = 1 << 1,  ///< Capture and encoding can run concurrently on separate threads
    H264_ONLY = 1 << 2,  ///< When HEVC is too heavy
    LIMITED_GOP_SIZE = 1 << 3,  ///< Some encoders don't like it when you have an infinite GOP_SIZE. e.g. VAAPI
    SINGLE_SLICE_ONLY = 1 << 4,  ///< Never use multiple slices. Older intel iGPU's ruin it for everyone else
    CBR_WITH_VBR = 1 << 5,  ///< Use a VBR rate control mode to simulate CBR
    RELAXED_COMPLIANCE = 1 << 6,  ///< Use FF_COMPLIANCE_UNOFFICIAL compliance mode
    NO_RC_BUF_LIMIT = 1 << 7,  ///< Don't set rc_buffer_size
    REF_FRAMES_INVALIDATION = 1 << 8,  ///< Support reference frames invalidation
    ALWAYS_REPROBE = 1 << 9,  ///< This is an encoder of last resort and we want to aggressively probe for a better one
    YUV444_SUPPORT = 1 << 10,  ///< Encoder may support 4:4:4 chroma sampling depending on hardware
    ASYNC_TEARDOWN = 1 << 11,  ///< Encoder supports async teardown on a different thread
    FIXED_GOP_SIZE = 1 << 12,  ///< Use fixed small GOP size (encoder doesn't support on-demand IDR frames)
  };

  constexpr auto IDR_MIN_INTERVAL = std::chrono::milliseconds(150);
  constexpr auto IDR_PENDING_TIMEOUT = std::chrono::milliseconds(500);

  inline bool should_process_idr_request(
    std::chrono::steady_clock::time_point now,
    std::optional<std::chrono::steady_clock::time_point> last_idr_time,
    bool is_idr_pending,
    std::chrono::milliseconds min_interval = IDR_MIN_INTERVAL
  ) {
    if (is_idr_pending) {
      return false;
    }
    if (!last_idr_time) {
      return true;
    }
    return (now - *last_idr_time) >= min_interval;
  }

  struct encode_session_t {
    encode_session_t() = default;
    encode_session_t(const encode_session_t &) = delete;
    encode_session_t &operator=(const encode_session_t &) = delete;
    encode_session_t(encode_session_t &&other) noexcept:
        idr_pending(other.idr_pending),
        idr_requested_at(other.idr_requested_at),
        last_pframe_seq(other.last_pframe_seq.load(std::memory_order_relaxed)),
        last_pframe_bytes(other.last_pframe_bytes.load(std::memory_order_relaxed)) {
    }
    encode_session_t &operator=(encode_session_t &&other) noexcept {
      if (this != &other) {
        idr_pending = other.idr_pending;
        idr_requested_at = other.idr_requested_at;
        last_pframe_seq.store(other.last_pframe_seq.load(std::memory_order_relaxed), std::memory_order_relaxed);
        last_pframe_bytes.store(other.last_pframe_bytes.load(std::memory_order_relaxed), std::memory_order_relaxed);
      }
      return *this;
    }

    virtual ~encode_session_t() = default;

    virtual int convert(platf::img_t &img) = 0;

    virtual void request_idr_frame() = 0;

    virtual void request_normal_frame() = 0;

    virtual bool is_idr_pending() const {
      return idr_pending;
    }

    virtual bool check_idr_timeout(std::chrono::steady_clock::time_point now) {
      if (idr_pending && idr_requested_at && (now - *idr_requested_at) >= IDR_PENDING_TIMEOUT) {
        idr_pending = false;
        idr_requested_at.reset();
        return true;
      }
      return false;
    }

    virtual void on_idr_completed() {
      idr_pending = false;
      idr_requested_at.reset();
    }

    /**
     * @brief Dynamically update the encoder target bitrate in Kbps without tearing down the session.
     */
    virtual bool set_bitrate(int bitrate_kbps) {
      return false;
    }

    virtual bool set_background_bitrate(int bitrate_kbps) {
      return set_bitrate(bitrate_kbps);
    }

    /**
     * @brief Optional pre-pop pacing hook called immediately before popping the next captured frame.
     * @details Async encoders (e.g. macOS VideoToolbox) can wait here until just-in-time before the
     *          current hardware encode finishes so captureThread keeps replacing `images` with the
     *          freshest frame instead of queueing stale frames inside the encoder.
     */
    virtual void wait_before_capture_pop(bool force_idr) {
      (void) force_idr;
    }

    /**
     * @brief Flush any asynchronously buffered frames (no-op for synchronous encoders).
     * @return 0 on success, non-zero on encoder error.
     */
    virtual int flush() {
      return 0;
    }

    virtual void invalidate_ref_frames(int64_t first_frame, int64_t last_frame) = 0;

    void record_encoded_packet(std::size_t bytes, bool is_idr) noexcept {
      if (!is_idr && bytes > 0) {
        last_pframe_bytes.store(bytes, std::memory_order_relaxed);
        last_pframe_seq.fetch_add(1, std::memory_order_release);
      }
    }

    bool idr_pending {false};
    std::optional<std::chrono::steady_clock::time_point> idr_requested_at;
    std::atomic<std::uint64_t> last_pframe_seq {0};
    std::atomic<std::size_t> last_pframe_bytes {0};
  };

  /**
   * @brief Manages IDR request pacing, debouncing, coalescing, and auto-retry on timeout.
   */
  struct idr_state_t {
    std::optional<std::chrono::steady_clock::time_point> last_idr_time;
    bool deferred_idr_request {false};

    void on_client_request() {
      deferred_idr_request = true;
    }

    void force_request(std::chrono::steady_clock::time_point now) {
      deferred_idr_request = false;
      last_idr_time = now;
    }

    bool step(std::chrono::steady_clock::time_point now, encode_session_t *session) {
      if (session && session->is_idr_pending()) {
        if (session->check_idr_timeout(now)) {
          deferred_idr_request = true;  // Automatically re-queue IDR retry on pipeline timeout
        }
      }

      if (deferred_idr_request) {
        bool pending = session ? session->is_idr_pending() : false;
        if (should_process_idr_request(now, last_idr_time, pending)) {
          last_idr_time = now;
          deferred_idr_request = false;
          return true;
        }
      }
      return false;
    }
  };

  // encoders
  extern encoder_t software;

#if !defined(__APPLE__)
  extern encoder_t nvenc;  // available for windows and linux
#endif

#ifdef _WIN32
  extern encoder_t amdvce;
  extern encoder_t quicksync;
  extern encoder_t mediafoundation;
#endif

#if defined(__linux__) || defined(linux) || defined(__linux) || defined(__FreeBSD__)
  extern encoder_t vaapi;
#endif

#ifdef __APPLE__
  extern encoder_t videotoolbox;
#endif

  struct packet_raw_t {
    virtual ~packet_raw_t() = default;

    virtual bool is_idr() = 0;

    virtual int64_t frame_index() = 0;

    virtual uint8_t *data() = 0;

    virtual size_t data_size() = 0;

    struct replace_t {
      std::string_view old;
      std::string_view _new;

      KITTY_DEFAULT_CONSTR_MOVE(replace_t)

      replace_t(std::string_view old, std::string_view _new) noexcept:
          old {std::move(old)},
          _new {std::move(_new)} {
      }
    };

    std::vector<replace_t> *replacements = nullptr;
    void *channel_data = nullptr;
    bool after_ref_frame_invalidation = false;
    bool supports_ref_frames_invalidation = false;
    std::optional<std::chrono::steady_clock::time_point> frame_timestamp;
  };

  struct packet_raw_avcodec: packet_raw_t {
    packet_raw_avcodec() {
      av_packet = av_packet_alloc();
    }

    ~packet_raw_avcodec() {
      av_packet_free(&this->av_packet);
    }

    bool is_idr() override {
      return av_packet->flags & AV_PKT_FLAG_KEY;
    }

    int64_t frame_index() override {
      return av_packet->pts;
    }

    uint8_t *data() override {
      return av_packet->data;
    }

    size_t data_size() override {
      return av_packet->size;
    }

    AVPacket *av_packet;
  };

  struct packet_raw_generic: packet_raw_t {
    packet_raw_generic(std::vector<uint8_t> &&frame_data, int64_t frame_index, bool idr):
        frame_data {std::move(frame_data)},
        index {frame_index},
        idr {idr} {
    }

    bool is_idr() override {
      return idr;
    }

    int64_t frame_index() override {
      return index;
    }

    uint8_t *data() override {
      return frame_data.data();
    }

    size_t data_size() override {
      return frame_data.size();
    }

    std::vector<uint8_t> frame_data;
    int64_t index;
    bool idr;
  };

  using packet_t = std::unique_ptr<packet_raw_t>;

  inline uint32_t get_network_frame_index(
    bool supports_ref_frames_invalidation,
    int64_t packet_frame_index,
    uint32_t &sequential_frame_index
  ) {
    if (supports_ref_frames_invalidation) {
      return static_cast<uint32_t>(packet_frame_index);
    }
    return sequential_frame_index++;
  }

  struct hdr_info_raw_t {
    explicit hdr_info_raw_t(bool enabled):
        enabled {enabled},
        metadata {} {};
    explicit hdr_info_raw_t(bool enabled, const SS_HDR_METADATA &metadata):
        enabled {enabled},
        metadata {metadata} {};

    bool enabled;
    SS_HDR_METADATA metadata;
  };

  using hdr_info_t = std::unique_ptr<hdr_info_raw_t>;

  extern int active_hevc_mode;
  extern int active_av1_mode;
  extern bool last_encoder_probe_supported_ref_frames_invalidation;
  extern std::array<bool, 3> last_encoder_probe_supported_yuv444_for_codec;  // 0 - H.264, 1 - HEVC, 2 - AV1
  extern std::array<bool, 3> last_encoder_probe_supported_dynamic_range_for_codec;  // 0 - H.264, 1 - HEVC, 2 - AV1
  extern std::array<bool, 3> last_encoder_probe_supported_dynamic_range_yuv444_for_codec;  // 0 - H.264, 1 - HEVC, 2 - AV1

  /**
   * @brief Computed staged frame pacing parameters for minimum-FPS duplicate emission.
   */
  struct min_fps_pacing_t {
    double target_fps;
    double active_min_fps;
    double half_min_fps;
    double deep_idle_min_fps;
    std::chrono::duration<double, std::milli> target_frametime;
    std::chrono::duration<double, std::milli> active_timeout;
    std::chrono::duration<double, std::milli> half_timeout;
    std::chrono::duration<double, std::milli> deep_idle_timeout;
    std::chrono::milliseconds stage1_hold {2000};
    std::chrono::milliseconds stage2_hold {10000};
    std::chrono::milliseconds active_burst_window {250};
    std::size_t active_burst_frames {3};
    std::chrono::milliseconds input_active_hold {2000};
    float micro_dirty_area_threshold {0.02f};
    std::chrono::milliseconds micro_motion_probe_max {1000};
    std::chrono::milliseconds micro_pframe_confirm_hold {500};
  };

  /**
   * @brief Compute staged minimum-FPS pacing parameters for an encode session.
   *
   * Keeps duplicate keep-alive responsive during active use (jitter-safe >=1.5x target period),
   * steps down to a low transition rate (up to 5 FPS) after stage1_hold (2s) of idle time, and
   * down to the deep-idle floor (0.25 FPS when configured_min_fps == 0, or configured_min_fps
   * when > 0) after stage2_hold (10s).
   */
  min_fps_pacing_t compute_min_fps_pacing(double configured_min_fps, int framerate, int framerateX100 = 0);

  /**
   * @brief Compute the non-IDR P-frame byte ceiling for classifying micro-motion frames
   * (such as a small spinning indicator in a full-window-composited app) while user input is idle.
   */
  std::size_t compute_micro_pframe_byte_threshold(int width, int height, int bitrate_kbps, double target_fps) noexcept;

  /**
   * @brief Compute the temporary encoder bitrate ceiling while a per-session FPS cap is active.
   */
  int compute_fps_cap_bitrate_kbps(int base_bitrate_kbps, double cap_fps, double target_fps) noexcept;

  /**
   * @brief Tracks duplicate-frame and idle micro-motion pacing without delaying active frames.
   *
   * Sustained motion (at least active_burst_frames substantial real frames within
   * active_burst_window) refreshes Stage 0 active keep-alive. Sporadic single-frame repaints
   * (e.g. a blinking text caret) are encoded immediately without pulling duplicate pacing back
   * up to active_min_fps. When user input is idle, high-frequency micro-updates (tiny dirty
   * rects or consecutive tiny P-frames such as a sidebar spinner) are throttled to the idle
   * cadence while waking immediately on user input or substantial visual change.
   */
  class duplicate_frame_pacer_t {
  public:
    explicit duplicate_frame_pacer_t(min_fps_pacing_t pacing);

    std::chrono::duration<double, std::milli> next_wait_timeout(
      std::chrono::steady_clock::time_point now,
      bool has_deferred_micro_frame = false,
      bool has_deferred_cap_frame = false
    ) const;

    void set_fps_cap(double max_fps) noexcept;

    void reset_after_fps_cap_cleared(std::chrono::steady_clock::time_point now);

    [[nodiscard]] double fps_cap() const noexcept {
      return _fps_cap_fps;
    }

    [[nodiscard]] bool has_fps_cap() const noexcept {
      return _fps_cap_interval.has_value();
    }

    [[nodiscard]] bool should_throttle_by_fps_cap(std::chrono::steady_clock::time_point now) const noexcept;

    void on_frame_encoded(
      std::chrono::steady_clock::time_point now,
      bool is_real_frame = true,
      bool counts_as_active_motion = true
    );

    void on_encoded_pframe_size(
      std::chrono::steady_clock::time_point now,
      std::size_t bytes,
      std::size_t micro_threshold_bytes,
      bool input_active,
      bool dirty_was_micro
    );

    bool is_micro_update_frame(float dirty_area_ratio, bool input_active) const noexcept;

    bool should_throttle_real_frame(
      std::chrono::steady_clock::time_point now,
      float dirty_area_ratio,
      bool input_active
    ) const;

    bool is_bitstream_micro_idle() const noexcept {
      return _bitstream_micro_idle;
    }

  private:
    std::chrono::duration<double, std::milli> current_stage_timeout(std::chrono::steady_clock::time_point now) const;
    std::chrono::duration<double, std::milli> micro_throttle_interval(
      std::chrono::steady_clock::time_point now,
      float dirty_area_ratio
    ) const;

    min_fps_pacing_t _pacing;
    std::optional<std::chrono::steady_clock::time_point> _last_frame_time;
    std::optional<std::chrono::steady_clock::time_point> _last_active_time;
    std::optional<std::chrono::steady_clock::time_point> _next_allowed_duplicate;
    std::deque<std::chrono::steady_clock::time_point> _recent_motion_frames;
    std::size_t _consecutive_small_pframes {0};
    std::optional<std::chrono::steady_clock::time_point> _small_pframe_streak_start;
    bool _bitstream_micro_idle {false};
    double _fps_cap_fps {0.0};
    std::optional<std::chrono::duration<double, std::milli>> _fps_cap_interval;
  };

  /**
   * @brief Resolve a client-requested dynamic range against probed encoder capabilities.
   *
   * @param encoder Selected encoder and its probed codec capabilities.
   * @param config Client-requested stream configuration.
   * @return Effective stream configuration, downgraded to SDR when HDR is unsupported.
   */
  config_t resolve_dynamic_range(const encoder_t &encoder, config_t config);

  /**
   * @brief Clear all published encoder probe results.
   */
  void reset_encoder_probe_results();

  /**
   * @brief Publish the capabilities of a probed encoder for client advertisement.
   * @details A codec that did not pass its probe publishes no capabilities.
   *
   * @param encoder Encoder whose probed codec capabilities should be published.
   */
  void record_encoder_probe_results(const encoder_t &encoder);

  /**
   * @brief Capture and encode video for a streaming session.
   *
   * @param mail Session mail bus.
   * @param config Client-requested video configuration, normalized before capture begins.
   * @param channel_data Opaque channel data passed to packets.
   */
  void capture(
    safe::mail_t mail,
    config_t config,
    void *channel_data
  );

  /**
   * @brief Return the display name currently being captured, or empty if idle.
   */
  std::string active_display_name();

  bool validate_encoder(encoder_t &encoder, bool expect_failure);

  /**
   * @brief Probe encoders and select the preferred encoder.
   * This is called once at startup and each time a stream is launched to
   * ensure the best encoder is selected. Encoder availability can change
   * at runtime due to all sorts of things from driver updates to eGPUs.
   *
   * @warning This is only safe to call when there is no client actively streaming.
   */
  int probe_encoders();

  // Several NTSC standard refresh rates are hardcoded here, because their
  // true rate requires a denominator of 1001. ffmpeg's av_d2q() would assume it could
  // reduce 29.97 to 2997/100 but this would be slightly wrong. We also include
  // support for 23.976 film in case someone wants to stream a film at the perfect
  // framerate.
  inline AVRational framerateX100_to_rational(const int framerateX100) {
    if (framerateX100 % 2997 == 0) {
      // Multiples of NTSC 29.97 e.g. 59.94, 119.88
      return AVRational {(framerateX100 / 2997) * 30000, 1001};
    }
    switch (framerateX100) {
      case 2397:  // the other weird NTSC framerate, assume these want 23.976 film
      case 2398:
        return AVRational {24000, 1001};
      default:
        // any other fractional rate can be reduced by ffmpeg. Max is set to 1 << 26 based on docs:
        // "rational numbers with |num| <= 1<<26 && |den| <= 1<<26 can be recovered exactly from their double representation"
        return av_d2q((double) framerateX100 / 100.0f, 1 << 26);
    }
  }
}  // namespace video
