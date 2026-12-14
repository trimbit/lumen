/**
 * @file src/platform/macos/display.mm
 * @brief Definitions for display capture on macOS.
 */
// system includes
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <thread>

// local includes
#include "src/config.h"
#include "src/globals.h"
#include "src/logging.h"
#include "src/platform/common.h"
#include "src/platform/macos/av_img_t.h"
#include "src/platform/macos/av_video.h"
#include "src/platform/macos/capture_guard.h"
#include "src/platform/macos/hdr_capture.h"
#include "src/platform/macos/misc.h"
#include "src/utility.h"
#import "src/platform/macos/sc_capture.h"
#include "src/platform/macos/sc_capture_pacing.h"

// Avoid conflict between AVFoundation and libavutil both defining AVMediaType
#define AVMediaType AVMediaType_FFmpeg
#include "src/video.h"
#undef AVMediaType

namespace fs = std::filesystem;

namespace platf {
  using namespace std::literals;

  namespace {
    void fill_bgra_opaque_black(void *base, size_t bytes_per_row, int width, int height) {
      if (!base || width <= 0 || height <= 0) {
        return;
      }
      // Fill 32BGRA with opaque black (B=0, G=0, R=0, A=0xFF -> 0xFF000000 little-endian)
      // to prevent transparent/white-screen artifacts on Direct3D 11 / client decoders.
      constexpr uint32_t OPAQUE_BLACK_BGRA = 0xFF000000U;
      for (int row = 0; row < height; ++row) {
        auto *row_pixels = reinterpret_cast<uint32_t *>(static_cast<uint8_t *>(base) + row * bytes_per_row);
        std::fill_n(row_pixels, width, OPAQUE_BLACK_BGRA);
      }
    }

    void fill_planar_black(CVPixelBufferRef pixelBuffer, OSType pixelFormat) {
      const size_t planeCount = CVPixelBufferGetPlaneCount(pixelBuffer);
      const bool is_10bit = pixel_pitch_for_format(pixelFormat) == 2;
      void *yBase = CVPixelBufferGetBaseAddressOfPlane(pixelBuffer, 0);
      const size_t yBytes = CVPixelBufferGetBytesPerRowOfPlane(pixelBuffer, 0) * CVPixelBufferGetHeightOfPlane(pixelBuffer, 0);
      if (yBase && yBytes > 0) {
        std::memset(yBase, 0, yBytes);
      }
      if (planeCount > 1) {
        void *uvBase = CVPixelBufferGetBaseAddressOfPlane(pixelBuffer, 1);
        const size_t uvRowBytes = CVPixelBufferGetBytesPerRowOfPlane(pixelBuffer, 1);
        const size_t uvHeight = CVPixelBufferGetHeightOfPlane(pixelBuffer, 1);
        if (uvBase && uvRowBytes > 0 && uvHeight > 0) {
          if (is_10bit) {
            constexpr uint16_t NEUTRAL_CHROMA_10BIT = 0x8000U;
            const size_t elementsPerRow = uvRowBytes / sizeof(uint16_t);
            for (size_t row = 0; row < uvHeight; ++row) {
              auto *row_samples = reinterpret_cast<uint16_t *>(static_cast<uint8_t *>(uvBase) + row * uvRowBytes);
              std::fill_n(row_samples, elementsPerRow, NEUTRAL_CHROMA_10BIT);
            }
          } else {
            std::memset(uvBase, 0x80, uvRowBytes * uvHeight);
          }
        }
      }
    }

    bool is_supported_vt_pix_fmt(pix_fmt_e pix_fmt) {
      return pix_fmt == pix_fmt_e::nv12 ||
             pix_fmt == pix_fmt_e::p010 ||
             pix_fmt == pix_fmt_e::ayuv ||
             pix_fmt == pix_fmt_e::yuv444p16;
    }
  }

  /**
   * @brief Compute total dirty-rect area fraction from ScreenCaptureKit sample attachments.
   *
   * @return Area ratio clamped to [0.0, 1.0], or -1.0 when dirty-rect metadata is unavailable.
   */
  static float compute_dirty_area_ratio(CMSampleBufferRef sampleBuffer, std::int32_t width, std::int32_t height) {
    if (@available(macOS 12.3, *)) {
      if (!sampleBuffer || width <= 0 || height <= 0) {
        return -1.0f;
      }
      CFArrayRef attachmentsArray = CMSampleBufferGetSampleAttachmentsArray(sampleBuffer, false);
      if (!attachmentsArray || CFArrayGetCount(attachmentsArray) <= 0) {
        return -1.0f;
      }
      CFDictionaryRef attachments = (CFDictionaryRef) CFArrayGetValueAtIndex(attachmentsArray, 0);
      if (!attachments || CFGetTypeID(attachments) != CFDictionaryGetTypeID()) {
        return -1.0f;
      }
      CFTypeRef dirtyRef = CFDictionaryGetValue(attachments, (__bridge const void *) SCStreamFrameInfoDirtyRects);
      if (!dirtyRef || CFGetTypeID(dirtyRef) != CFArrayGetTypeID()) {
        return -1.0f;
      }
      CFArrayRef dirtyRects = (CFArrayRef) dirtyRef;
      const CFIndex count = CFArrayGetCount(dirtyRects);
      double dirtyArea = 0.0;
      for (CFIndex i = 0; i < count; ++i) {
        CFTypeRef entry = CFArrayGetValueAtIndex(dirtyRects, i);
        if (!entry) {
          continue;
        }
        CGRect rect = CGRectZero;
        bool parsed = false;
        if (CFGetTypeID(entry) == CFDictionaryGetTypeID()) {
          parsed = CGRectMakeWithDictionaryRepresentation((CFDictionaryRef) entry, &rect);
        } else if ([(__bridge id) entry isKindOfClass:[NSValue class]]) {
          NSValue *val = (__bridge NSValue *) entry;
          if (std::strcmp([val objCType], @encode(CGRect)) == 0) {
            [val getValue:&rect];
            parsed = true;
          }
        }
        if (parsed && rect.size.width > 0.0 && rect.size.height > 0.0) {
          dirtyArea += static_cast<double>(rect.size.width) * static_cast<double>(rect.size.height);
        }
      }
      const double totalArea = static_cast<double>(width) * static_cast<double>(height);
      return static_cast<float>(std::clamp(dirtyArea / totalArea, 0.0, 1.0));
    }
    return -1.0f;
  }

  /**
   * @brief Process a CMSampleBuffer frame into an img_t for the encoder pipeline.
   * Shared between AVFoundation and ScreenCaptureKit capture backends.
   */
  static bool process_frame(CMSampleBufferRef sampleBuffer, img_t *img, int64_t *out_age_ns = nullptr) {
    // Check for valid pixel data before processing (SCK can deliver status frames without image content)
    CVPixelBufferRef pixBuf = CMSampleBufferGetImageBuffer(sampleBuffer);
    if (!pixBuf) {
      return false;
    }

    auto new_sample_buffer = std::make_shared<av_sample_buf_t>(sampleBuffer);
    auto new_pixel_buffer = std::make_shared<av_pixel_buf_t>(new_sample_buffer->buf);

    auto av_img = (av_img_t *) img;

    auto old_data_retainer = std::make_shared<temp_retain_av_img_t>(
      av_img->sample_buffer,
      av_img->pixel_buffer,
      img->data
    );

    av_img->sample_buffer = new_sample_buffer;
    av_img->pixel_buffer = new_pixel_buffer;

    // The zero copy encode path reads the CVPixelBufferRef itself, so taking the CPU base address
    // here would lock the IOSurface on every captured frame for nothing.
    img->data = requires_cpu_copy(new_pixel_buffer->buf) ? new_pixel_buffer->data() : nullptr;

    fill_img_geometry(img, new_pixel_buffer->buf);
    img->dirty_area_ratio = compute_dirty_area_ratio(sampleBuffer, img->width, img->height);
    const auto steady_now = std::chrono::steady_clock::now();
    const CMTime host_now = CMClockGetTime(CMClockGetHostTimeClock());
    const CMTime sample_pts = CMSampleBufferGetPresentationTimeStamp(sampleBuffer);
    const bool pts_valid = CMTIME_IS_NUMERIC(host_now) && CMTIME_IS_NUMERIC(sample_pts);
    const int64_t age_ns = macos_sck_pts_age_ns(
      pts_valid ? CMTimeGetSeconds(host_now) : 0.0,
      pts_valid ? CMTimeGetSeconds(sample_pts) : 0.0,
      pts_valid
    );
    if (out_age_ns) {
      *out_age_ns = age_ns;
    }
    img->frame_timestamp = steady_now - std::chrono::nanoseconds(age_ns);

    old_data_retainer = nullptr;
    return true;
  }

  // ── AVFoundation capture backend (AVCaptureScreenInput) ──────────────

  struct av_display_t: public display_t {
    AVVideo *av_capture {};
    CGDirectDisplayID display_id {};

    ~av_display_t() override {
      [av_capture release];
    }

    capture_e capture(const push_captured_image_cb_t &push_captured_image_cb, const pull_free_image_cb_t &pull_free_image_cb, bool *cursor) override {
      // AVFoundation delivers frames on its own output queue while the polling loop below runs on
      // the capture thread. Both paths touch the image pool owned by video::captureThread(), so
      // every callback goes through the guard to keep that pool single threaded. The guard is
      // owned by an object retained by the capture block, so a late frame cannot call into the
      // capture thread's callbacks after this function returns.
      auto guard = [[SunshineCaptureCallbackGuard alloc] initWithPushCallback:push_captured_image_cb pullCallback:pull_free_image_cb];
      auto guard_release = util::fail_guard([&guard]() {
        [guard detach];
        [guard release];
      });

      auto signal = [av_capture capture:^(CMSampleBufferRef sampleBuffer) {
        std::shared_ptr<img_t> img_out;
        if (![guard pullImage:&img_out]) {
          return false;
        }
        if (!process_frame(sampleBuffer, img_out.get())) {
          return true;  // skip this frame but continue capturing
        }
        if (![guard pushImage:&img_out captured:YES]) {
          return false;
        }
        return true;
      }];

      if (!signal) {
        BOOST_LOG(error) << "AVFoundation capture failed to start"sv;
        return capture_e::error;
      }

      bool was_locked = platf::is_screen_locked();

      while (dispatch_semaphore_wait(signal, dispatch_time(DISPATCH_TIME_NOW, 1 * NSEC_PER_SEC)) != 0) {
        std::shared_ptr<img_t> probe_img;
        if (![guard pullImage:&probe_img]) {
          dispatch_semaphore_signal(signal);
          return capture_e::ok;
        }

        bool currently_locked = platf::is_screen_locked();
        if (currently_locked != was_locked) {
          BOOST_LOG(info) << "Screen lock state changed (locked="sv << currently_locked
                          << "), reinitializing capture to switch display..."sv;
          dispatch_semaphore_signal(signal);
          return capture_e::reinit;
        }
      }

      std::shared_ptr<img_t> probe_img;
      if (![guard pullImage:&probe_img]) {
        return capture_e::ok;
      }

      BOOST_LOG(warning) << "AVCapture stream stopped unexpectedly while session is active; requesting reinitialization..."sv;
      platf::wake_display();
      return capture_e::reinit;
    }

    std::shared_ptr<img_t> alloc_img() override {
      return std::make_shared<av_img_t>();
    }

    std::unique_ptr<avcodec_encode_device_t> make_avcodec_encode_device(pix_fmt_e pix_fmt) override {
      if (pix_fmt == pix_fmt_e::yuv420p) {
        av_capture.pixelFormat = kCVPixelFormatType_32BGRA;
        return std::make_unique<avcodec_encode_device_t>();
      }
      BOOST_LOG(error) << "Unsupported Pixel Format."sv;
      return nullptr;
    }

    std::unique_ptr<vt_encode_device_t> make_vt_encode_device(pix_fmt_e pix_fmt) override {
      if (is_supported_vt_pix_fmt(pix_fmt)) {
        auto device = std::make_unique<vt_encode_device_t>();
        device->init(static_cast<void *>(av_capture), pix_fmt, setResolution, setPixelFormat);
        return device;
      }
      BOOST_LOG(error) << "Unsupported VideoToolbox Pixel Format."sv;
      return nullptr;
    }

    int dummy_img(img_t *img) override {
      if (!platf::is_screen_capture_allowed()) {
        return 1;
      }

      // Create a synthetic dummy frame to avoid starting a capture session.
      // Starting and stopping AVFoundation capture for dummy_img can cause
      // timeouts on virtual displays and interfere with the main capture.
      int w = av_capture.frameWidth;
      int h = av_capture.frameHeight;

      CVPixelBufferRef pixelBuffer = NULL;
      NSDictionary *attrs = @{
        (NSString *)kCVPixelBufferIOSurfacePropertiesKey: @{},
      };
      OSType pixelFormat = av_capture.pixelFormat ? av_capture.pixelFormat : kCVPixelFormatType_32BGRA;
      CVReturn status = CVPixelBufferCreate(
        kCFAllocatorDefault, w, h,
        pixelFormat,
        (__bridge CFDictionaryRef)attrs,
        &pixelBuffer);

      if (status != kCVReturnSuccess || !pixelBuffer) {
        BOOST_LOG(error) << "AVFoundation dummy_img: failed to create pixel buffer"sv;
        return 1;
      }

      CVPixelBufferLockBaseAddress(pixelBuffer, 0);
      if (CVPixelBufferIsPlanar(pixelBuffer)) {
        fill_planar_black(pixelBuffer, pixelFormat);
      } else {
        fill_bgra_opaque_black(CVPixelBufferGetBaseAddress(pixelBuffer), CVPixelBufferGetBytesPerRow(pixelBuffer), w, h);
      }
      CVPixelBufferUnlockBaseAddress(pixelBuffer, 0);

      auto av_img = (av_img_t *)img;
      CMVideoFormatDescriptionRef formatDesc = NULL;
      CMVideoFormatDescriptionCreateForImageBuffer(kCFAllocatorDefault, pixelBuffer, &formatDesc);

      CMSampleTimingInfo timing = {kCMTimeInvalid, kCMTimeInvalid, kCMTimeInvalid};
      CMSampleBufferRef sampleBuffer = NULL;
      CMSampleBufferCreateForImageBuffer(kCFAllocatorDefault, pixelBuffer, YES, NULL, NULL, formatDesc, &timing, &sampleBuffer);

      if (formatDesc) CFRelease(formatDesc);

      if (sampleBuffer) {
        auto new_sample = std::make_shared<av_sample_buf_t>(sampleBuffer);
        auto new_pixel = std::make_shared<av_pixel_buf_t>(new_sample->buf);
        av_img->sample_buffer = new_sample;
        av_img->pixel_buffer = new_pixel;
        img->data = requires_cpu_copy(new_pixel->buf) ? new_pixel->data() : nullptr;
        CFRelease(sampleBuffer);
      }

      // Read the geometry before dropping our reference to the pixel buffer
      fill_img_geometry(img, pixelBuffer);

      CVPixelBufferRelease(pixelBuffer);
      return 0;
    }

    /**
     * @brief Update the AVFoundation capture resolution.
     *
     * Called by vt_encode_device_t on the encoder thread, so the backend stores the value under its
     * own lock.
     */
    static void setResolution(void *display, int width, int height) {
      [static_cast<AVVideo *>(display) setFrameWidth:width frameHeight:height];
    }

    /**
     * @brief Update the AVFoundation capture pixel format.
     *
     * Called by vt_encode_device_t on the encoder thread.
     */
    static void setPixelFormat(void *display, OSType pixelFormat) {
      static_cast<AVVideo *>(display).pixelFormat = pixelFormat;
    }
  };

  // ── ScreenCaptureKit capture backend (macOS 12.3+) ──────────────────

  /**
   * @brief Look up how much EDR headroom the screen being captured can reach.
   *
   * Queries AppKit `NSScreen.screens` (with a brief retry for newly activated virtual displays)
   * without calling `dispatch_sync(main_queue)` so headless/no-tray runs never deadlock. When the
   * target is Lumen's active virtual display and AppKit has not refreshed yet (or no tray runloop
   * is running), falls back to the EDR headroom measured directly by `vd_helper`.
   *
   * @param display_id The CoreGraphics display being captured.
   * @return The screen's maximum potential EDR headroom, or 1.0 when SDR-only.
   */
  static double display_potential_edr(CGDirectDisplayID display_id) {
    const bool is_virtual_display = (display_id != 0 && display_id == platf::virtual_display_get_id());
    const double vd_edr = is_virtual_display ? platf::virtual_display_get_edr_headroom() : 1.0;
    const int max_attempts = is_virtual_display ? 5 : 1;

    double found_edr = 1.0;
    bool found_screen = false;
    for (int attempt = 0; attempt < max_attempts; ++attempt) {
      for (NSScreen *screen in [NSScreen screens]) {
        const NSNumber *screen_number = screen.deviceDescription[@"NSScreenNumber"];
        if (screen_number.unsignedIntValue == display_id) {
          found_screen = true;
          if (@available(macOS 10.15, *)) {
            found_edr = screen.maximumPotentialExtendedDynamicRangeColorComponentValue;
          }
          break;
        }
      }
      if (found_screen && (!is_virtual_display || found_edr > 1.0 || vd_edr <= 1.0)) {
        break;
      }
      if (attempt + 1 < max_attempts) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
      }
    }

    if (is_virtual_display && vd_edr > found_edr) {
      BOOST_LOG(info) << "Using vd_helper-measured EDR headroom ("sv << vd_edr
                      << "x) for virtual display "sv << display_id
                      << " (AppKit NSScreen "sv << (found_screen ? "reported "sv : "not yet populated; "sv)
                      << found_edr << "x)"sv;
      return vd_edr;
    }

    if (!found_screen) {
      BOOST_LOG(warning) << "Display "sv << display_id << " has no AppKit screen; assuming it cannot display HDR"sv;
      return 1.0;
    }

    return found_edr;
  }

  struct sc_display_t: public display_t {
    SCCapture *sc_capture {};  ///< ScreenCaptureKit capture object driving this display backend.
    CGDirectDisplayID display_id {};  ///< Output display being captured.

    /**
     * @brief True when the captured picture is an HDR one.
     *
     * Set once while the capture is configured, because the screen's capability and the configured
     * dynamic range are both settled there. See `is_hdr()`.
     */
    bool hdr_capture {};

    /**
     * @brief The captured screen's potential EDR headroom when the capture was configured.
     */
    double maximum_potential_edr {1.0};

    /**
     * @brief Report whether the captured picture carries HDR.
     *
     * macOS has no HDR display mode to query, so this is the decision taken when the capture was
     * configured: an HDR dynamic range was asked for, the machine can deliver one, the screen reports
     * EDR headroom above unity, and the client negotiated a 10 bit dynamic range.
     *
     * @return True when captured frames are PQ-encoded Rec.2100 samples.
     */
    bool is_hdr() override {
      return hdr_capture;
    }

    /**
     * @brief Fill in the HDR10 metadata for a captured macOS screen.
     *
     * macOS publishes no mastering display or content light level metadata for a screen, so the
     * mastering block is written from the BT.2020 specification and the luminances come from
     * `macos_hdr::mastering_defaults()`.
     *
     * @param metadata The metadata to fill in, in the units `video.cpp` writes into the encoder.
     * @return True, because the synthesised values are always usable.
     */
    bool get_hdr_metadata(SS_HDR_METADATA &metadata) override {
      const auto defaults = macos_hdr::mastering_defaults(maximum_potential_edr, macos_hdr::mastering_config_t {
                                                                   .max_luminance_nits = config::video.vt.hdr_max_luminance_macos,
                                                                   .min_luminance_nits = config::video.vt.hdr_min_luminance_macos,
                                                                   .max_cll_nits = config::video.vt.hdr_max_cll_macos,
                                                                   .max_fall_nits = config::video.vt.hdr_max_fall_macos,
                                                                 });

      // Chromaticities travel as integers normalised to 50000, the peak luminance in nits and the
      // black luminance in ten-thousandths of a nit, which is what `video.cpp` turns back into the
      // rational values the encoder expects.
      macos_hdr::scale_chromaticity(macos_hdr::kBt2020RedX, macos_hdr::kBt2020RedY, metadata.displayPrimaries[0].x, metadata.displayPrimaries[0].y);
      macos_hdr::scale_chromaticity(macos_hdr::kBt2020GreenX, macos_hdr::kBt2020GreenY, metadata.displayPrimaries[1].x, metadata.displayPrimaries[1].y);
      macos_hdr::scale_chromaticity(macos_hdr::kBt2020BlueX, macos_hdr::kBt2020BlueY, metadata.displayPrimaries[2].x, metadata.displayPrimaries[2].y);
      macos_hdr::scale_chromaticity(macos_hdr::kWhitePointX, macos_hdr::kWhitePointY, metadata.whitePoint.x, metadata.whitePoint.y);

      metadata.maxDisplayLuminance = (std::uint16_t) std::llround(defaults.max_luminance_nits);
      metadata.minDisplayLuminance = (std::uint16_t) std::llround(defaults.min_luminance_nits * 10000.0);
      metadata.maxContentLightLevel = defaults.max_cll_nits;
      metadata.maxFrameAverageLightLevel = defaults.max_fall_nits;
      metadata.maxFullFrameLuminance = metadata.maxDisplayLuminance;

      BOOST_LOG(info) << "Synthesised HDR10 metadata for a macOS screen: peak "sv << defaults.max_luminance_nits << " nits, black "sv << defaults.min_luminance_nits << " nits, maxCLL "sv << defaults.max_cll_nits << " nits, maxFALL "sv << defaults.max_fall_nits << " nits"sv;
      return true;
    }

    /**
     * @brief Spacing between reports of skipped idle ScreenCaptureKit deliveries.
     */
    static constexpr std::chrono::seconds idle_report_interval {20};

    bool has_cold_start_delay() const override {
      return true;
    }

    ~sc_display_t() override {
      [sc_capture stopCapture];
      [sc_capture release];
    }

    capture_e capture(const push_captured_image_cb_t &push_captured_image_cb, const pull_free_image_cb_t &pull_free_image_cb, bool *cursor) override {
      sc_capture.showsCursor = *cursor;

      // ScreenCaptureKit delivers frames on its sample handler queue while the polling loop below
      // runs on the capture thread. Both paths touch the image pool owned by
      // video::captureThread(), so every callback goes through the guard to keep that pool single
      // threaded. The guard is owned by an object retained by the capture block, so a frame that
      // arrives after this function returns cannot call into destroyed callbacks.
      auto guard = [[SunshineCaptureCallbackGuard alloc] initWithPushCallback:push_captured_image_cb pullCallback:pull_free_image_cb];
      auto guard_release = util::fail_guard([&guard]() {
        [guard detach];
        [guard release];
      });

      struct sck_perf_stats_t {
        std::atomic<std::uint64_t> frames {0};
        std::atomic<std::int64_t> age_sum_us {0};
        std::atomic<std::int64_t> age_max_us {0};
      };
      auto perf_stats = std::make_shared<sck_perf_stats_t>();

      auto signal = [sc_capture captureVideo:^(CMSampleBufferRef sampleBuffer) {
        std::shared_ptr<img_t> img_out;
        if (![guard pullImage:&img_out]) {
          return false;
        }
        int64_t age_ns = 0;
        if (!process_frame(sampleBuffer, img_out.get(), &age_ns)) {
          return true;  // skip this frame but continue capturing
        }
        const int64_t age_us = age_ns / 1000;
        perf_stats->frames.fetch_add(1, std::memory_order_relaxed);
        perf_stats->age_sum_us.fetch_add(age_us, std::memory_order_relaxed);
        int64_t prev_max = perf_stats->age_max_us.load(std::memory_order_relaxed);
        while (age_us > prev_max && !perf_stats->age_max_us.compare_exchange_weak(prev_max, age_us, std::memory_order_relaxed)) {}
        if (![guard pushImage:&img_out captured:YES]) {
          return false;
        }
        return true;
      } audioCallback:nil];

      if (!signal) {
        BOOST_LOG(warning) << "SCCapture failed to start video capture; waking display and requesting reinitialization..."sv;
        platf::wake_display();
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        return capture_e::reinit;
      }

      if (NSString *cfgSummary = [sc_capture lastCaptureConfigSummary]) {
        if (const char *utf8 = cfgSummary.UTF8String) {
          BOOST_LOG(info) << "ScreenCaptureKit: active "sv << utf8;
        }
      }

      bool was_locked = platf::is_screen_locked();
      std::uint64_t reported_idle_skips {};
      auto next_idle_report = std::chrono::steady_clock::now() + idle_report_interval;
      auto perf_window_start = std::chrono::steady_clock::now();
      std::uint64_t prev_perf_idle_skips = 0;
      std::uint64_t prev_perf_status_idle = 0;
      std::uint64_t prev_perf_status_other = 0;
      std::uint64_t prev_perf_null_pb = 0;
      std::uint64_t prev_perf_paced = 0;

      while (dispatch_semaphore_wait(signal, dispatch_time(DISPATCH_TIME_NOW, 200 * NSEC_PER_MSEC)) != 0) {
        // If cursor toggle occurred (even while screen is idle), stop capture cleanly so video loop reinitializes
        bool desired_cursor = *cursor;
        {
          std::lock_guard lg {display_cursor_mutex};
          desired_cursor = display_cursor;
        }
        if (sc_capture.showsCursor != desired_cursor) {
          *cursor = desired_cursor;
          [sc_capture stopCapture];
          return capture_e::reinit;
        }

        const auto poll_now = std::chrono::steady_clock::now();
        const auto perf_elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(poll_now - perf_window_start).count();
        if (perf_elapsed_ms >= 5000) {
          const std::uint64_t delivered = perf_stats->frames.exchange(0, std::memory_order_relaxed);
          const int64_t age_sum = perf_stats->age_sum_us.exchange(0, std::memory_order_relaxed);
          const int64_t age_max = perf_stats->age_max_us.exchange(0, std::memory_order_relaxed);
          const auto total_idle_skips = (std::uint64_t) [sc_capture idleSampleBuffersSkipped];
          NSUInteger cur_status_idle = 0;
          NSUInteger cur_status_other = 0;
          NSUInteger cur_null_pb = 0;
          NSUInteger cur_paced = 0;
          NSInteger last_other_status = 0;
          [sc_capture getSkipStatsIdle:&cur_status_idle
                           otherStatus:&cur_status_other
                                nullPb:&cur_null_pb
                                 paced:&cur_paced
                       lastOtherStatus:&last_other_status];
          const auto window_idle_skips = total_idle_skips - prev_perf_idle_skips;
          const auto win_status_idle = (std::uint64_t) cur_status_idle - prev_perf_status_idle;
          const auto win_status_other = (std::uint64_t) cur_status_other - prev_perf_status_other;
          const auto win_null_pb = (std::uint64_t) cur_null_pb - prev_perf_null_pb;
          const auto win_paced = (std::uint64_t) cur_paced - prev_perf_paced;
          prev_perf_idle_skips = total_idle_skips;
          prev_perf_status_idle = (std::uint64_t) cur_status_idle;
          prev_perf_status_other = (std::uint64_t) cur_status_other;
          prev_perf_null_pb = (std::uint64_t) cur_null_pb;
          prev_perf_paced = (std::uint64_t) cur_paced;
          perf_window_start = poll_now;
          if (delivered >= 10) {
            const double sec = static_cast<double>(perf_elapsed_ms) / 1000.0;
            const double fps = static_cast<double>(delivered) / sec;
            const double avg_ms = static_cast<double>(age_sum) / static_cast<double>(delivered) / 1000.0;
            const double max_ms = static_cast<double>(age_max) / 1000.0;
            char buf[280];
            std::snprintf(
              buf,
              sizeof(buf),
              "ScreenCaptureKit: stats %.1fs delivered=%llu (%.1f fps) sck_age=%.2f/%.2fms skipped_idle=%llu (idle=%llu other=%llu/%ld null_pb=%llu paced=%llu live_sbuf=%lld)",
              sec,
              static_cast<unsigned long long>(delivered),
              fps,
              avg_ms,
              max_ms,
              static_cast<unsigned long long>(window_idle_skips),
              static_cast<unsigned long long>(win_status_idle),
              static_cast<unsigned long long>(win_status_other),
              static_cast<long>(last_other_status),
              static_cast<unsigned long long>(win_null_pb),
              static_cast<unsigned long long>(win_paced),
              static_cast<long long>(av_sample_buf_live_count())
            );
            BOOST_LOG(info) << buf;
          }
        }

        // Report how many status deliveries were skipped, so the effect of not re-delivering the
        // cached frame is visible in the log instead of inferred from the client's frame rate.
        if (poll_now >= next_idle_report) {
          next_idle_report = poll_now + idle_report_interval;
          const auto skipped = (std::uint64_t) [sc_capture idleSampleBuffersSkipped];
          if (skipped != reported_idle_skips) {
            BOOST_LOG(debug) << "Video: skipped "sv << (skipped - reported_idle_skips) << " idle sample buffers, "sv << skipped << " total"sv;
            reported_idle_skips = skipped;
          }
        }

        std::shared_ptr<img_t> probe_img;
        if (![guard pullImage:&probe_img]) {
          [sc_capture stopCapture];
          return capture_e::ok;
        }

        bool currently_locked = platf::is_screen_locked();
        if (currently_locked && !was_locked) {
          BOOST_LOG(info) << "Screen lock detected; waking display to maintain streaming..."sv;
          platf::wake_display();
          was_locked = currently_locked;
        } else if (!currently_locked && was_locked) {
          BOOST_LOG(info) << "Screen unlocked; maintaining stream..."sv;
          was_locked = currently_locked;
        }
      }

      // Always stop the stream before returning so that no new frame callback can be scheduled
      // once the capture thread's callbacks go out of scope. stopCapture is idempotent.
      [sc_capture stopCapture];

      std::shared_ptr<img_t> probe_img;
      if (![guard pullImage:&probe_img]) {
        return capture_e::ok;
      }

      BOOST_LOG(warning) << "SCCapture stream stopped unexpectedly while session is active; waking display and requesting reinitialization..."sv;
      platf::wake_display();
      std::this_thread::sleep_for(std::chrono::milliseconds(500));
      return capture_e::reinit;
    }

    std::shared_ptr<img_t> alloc_img() override {
      return std::make_shared<av_img_t>();
    }

    std::unique_ptr<avcodec_encode_device_t> make_avcodec_encode_device(pix_fmt_e pix_fmt) override {
      if (pix_fmt == pix_fmt_e::yuv420p) {
        sc_capture.pixelFormat = kCVPixelFormatType_32BGRA;
        return std::make_unique<avcodec_encode_device_t>();
      }
      BOOST_LOG(error) << "Unsupported Pixel Format."sv;
      return nullptr;
    }

    std::unique_ptr<vt_encode_device_t> make_vt_encode_device(pix_fmt_e pix_fmt) override {
      if (is_supported_vt_pix_fmt(pix_fmt)) {
        auto device = std::make_unique<vt_encode_device_t>();
        device->init(static_cast<void *>(sc_capture), pix_fmt, setResolution, setPixelFormat);
        return device;
      }
      BOOST_LOG(error) << "Unsupported VideoToolbox Pixel Format."sv;
      return nullptr;
    }

    int dummy_img(img_t *img) override {
      if (!platf::is_screen_capture_allowed()) {
        return 1;
      }

      // Create a synthetic dummy frame instead of starting a separate capture.
      // Starting and stopping a capture just for dummy_img causes SCK to
      // not deliver frames to the subsequent main capture stream.
      int w = sc_capture.frameWidth;
      int h = sc_capture.frameHeight;

      CVPixelBufferRef pixelBuffer = NULL;
      NSDictionary *attrs = @{
        (NSString *)kCVPixelBufferIOSurfacePropertiesKey: @{},
      };
      OSType pixelFormat = sc_capture.pixelFormat ? sc_capture.pixelFormat : kCVPixelFormatType_32BGRA;
      CVReturn status = CVPixelBufferCreate(
        kCFAllocatorDefault, w, h,
        pixelFormat,
        (__bridge CFDictionaryRef)attrs,
        &pixelBuffer);

      if (status != kCVReturnSuccess || !pixelBuffer) {
        BOOST_LOG(error) << "SCCapture dummy_img: failed to create pixel buffer"sv;
        return 1;
      }

      // Fill with black (or neutral chroma for YUV)
      CVPixelBufferLockBaseAddress(pixelBuffer, 0);
      if (CVPixelBufferIsPlanar(pixelBuffer)) {
        fill_planar_black(pixelBuffer, pixelFormat);
      } else {
        fill_bgra_opaque_black(CVPixelBufferGetBaseAddress(pixelBuffer), CVPixelBufferGetBytesPerRow(pixelBuffer), w, h);
      }
      CVPixelBufferUnlockBaseAddress(pixelBuffer, 0);

      auto av_img = (av_img_t *)img;
      // Wrap in a CMSampleBuffer for the av_img pipeline
      CMVideoFormatDescriptionRef formatDesc = NULL;
      CMVideoFormatDescriptionCreateForImageBuffer(kCFAllocatorDefault, pixelBuffer, &formatDesc);

      CMSampleTimingInfo timing = {kCMTimeInvalid, kCMTimeInvalid, kCMTimeInvalid};
      CMSampleBufferRef sampleBuffer = NULL;
      CMSampleBufferCreateForImageBuffer(kCFAllocatorDefault, pixelBuffer, YES, NULL, NULL, formatDesc, &timing, &sampleBuffer);

      if (formatDesc) CFRelease(formatDesc);

      if (sampleBuffer) {
        auto new_sample = std::make_shared<av_sample_buf_t>(sampleBuffer);
        auto new_pixel = std::make_shared<av_pixel_buf_t>(new_sample->buf);
        av_img->sample_buffer = new_sample;
        av_img->pixel_buffer = new_pixel;
        img->data = requires_cpu_copy(new_pixel->buf) ? new_pixel->data() : nullptr;
        CFRelease(sampleBuffer);
      }

      // Read the geometry before dropping our reference to the pixel buffer
      fill_img_geometry(img, pixelBuffer);

      CVPixelBufferRelease(pixelBuffer);
      return 0;
    }

    /**
     * @brief Update the ScreenCaptureKit capture resolution.
     *
     * Called by vt_encode_device_t on the encoder thread, so the backend stores the value under its
     * own lock.
     */
    static void setResolution(void *display, int width, int height) {
      [static_cast<SCCapture *>(display) setFrameWidth:width frameHeight:height];
    }

    /**
     * @brief Update the ScreenCaptureKit capture pixel format.
     *
     * Called by vt_encode_device_t on the encoder thread.
     */
    static void setPixelFormat(void *display, OSType pixelFormat) {
      static_cast<SCCapture *>(display).pixelFormat = pixelFormat;
    }
  };

  // ── Display factory ─────────────────────────────────────────────────

  std::shared_ptr<display_t> display(platf::mem_type_e hwdevice_type, const std::string &display_name, const video::config_t &config) {
    if (hwdevice_type != platf::mem_type_e::system && hwdevice_type != platf::mem_type_e::videotoolbox) {
      BOOST_LOG(error) << "Could not initialize display with the given hw device type."sv;
      return nullptr;
    }

    // Ensure display is awake (not in display sleep) before initializing capture
    platf::wake_display();

    CGDirectDisplayID selected_display_id;

    // Check if a virtual display is active — use it preferentially.
    auto vd_id = platf::virtual_display_get_id();
    if (vd_id != 0) {
      BOOST_LOG(info) << "Using virtual display (id: "sv << vd_id << ") for capture"sv;
      selected_display_id = (CGDirectDisplayID) vd_id;
    } else {
      // Default to main display
      selected_display_id = CGMainDisplayID();

      // Print all displays available with it's name and id
      auto display_array = [AVVideo displayNames];
      BOOST_LOG(info) << "Detecting displays"sv;
      for (NSDictionary *item in display_array) {
        NSNumber *display_id = item[@"id"];
        NSString *name = item[@"displayName"];
        BOOST_LOG(info) << "Detected display: "sv << name.UTF8String << " (id: "sv << [NSString stringWithFormat:@"%@", display_id].UTF8String << ") connected: true"sv;
        if (!display_name.empty() && std::atoi(display_name.c_str()) == [display_id unsignedIntValue]) {
          selected_display_id = [display_id unsignedIntValue];
        }
      }
    }
    BOOST_LOG(info) << "Configuring selected display ("sv << selected_display_id << ") to stream"sv;

    // ScreenCaptureKit capture backend — handles virtual display reconnection
    // reliably. AVFoundation's AVCaptureScreenInput stops delivering frames
    // when a virtual display is destroyed and recreated between sessions.
    if (@available(macOS 12.3, *)) {
      if ([SCCapture isAvailable]) {
        auto disp = std::make_shared<sc_display_t>();
        disp->display_id = selected_display_id;
        disp->sc_capture = [[SCCapture alloc] initWithDisplay:selected_display_id frameRate:config.framerate captureAudio:NO];

        if (!disp->sc_capture) {
          BOOST_LOG(error) << "SCCapture setup failed, trying AVFoundation..."sv;
        } else {
          // macOS never switches a display into HDR mode, so the dynamic range has to be requested
          // from ScreenCaptureKit for every stream. The screen's capability and the machine's are
          // settled here, once, because the capture cannot change underneath a running encoder and
          // `is_hdr()` is what the encoder's colorspace decision reads.
          const auto requested_range = macos_hdr::dynamic_range_from_view(config::video.vt.capture_dynamic_range_macos);
          disp->maximum_potential_edr = display_potential_edr(selected_display_id);
          const bool platform_supports_hdr = platf::macos_platform_supports_hdr_capture();
          disp->hdr_capture = macos_hdr::hdr_capture_enabled(macos_hdr::hdr_capture_request_t {
            .range = requested_range,
            .maximum_potential_edr = disp->maximum_potential_edr,
            .platform_supports_hdr = platform_supports_hdr,
            .session_requests_10bit = config.dynamicRange > 0,
          });

          if (disp->hdr_capture) {
            // Raw SCCaptureDynamicRange values: 1 is the picture tuned to the host panel, 2 is the
            // canonical Rec.2100 one a remote client wants. The color space is not optional next to
            // the dynamic range, see sc_capture.h.
            disp->sc_capture.captureDynamicRange = macos_hdr::sck_dynamic_range_value(requested_range);
            const bool is_hlg = (config.dynamicRange == 2);
            disp->sc_capture.hdrColorSpaceName = is_hlg ?
                                                   (NSString *) kCGColorSpaceITUR_2100_HLG :
                                                   (NSString *) kCGColorSpaceITUR_2100_PQ;

            BOOST_LOG(info) << "Capturing "sv << macos_hdr::to_string(requested_range)
                            << (is_hlg ? " HLG"sv : " PQ"sv) << " HDR from display "sv << selected_display_id
                            << ", screen headroom "sv << disp->maximum_potential_edr << "x"sv;
          } else if (requested_range != macos_hdr::capture_dynamic_range_e::sdr && config.dynamicRange > 0) {
            BOOST_LOG(warning) << "capture_dynamic_range_macos = "sv << macos_hdr::to_string(requested_range) << " but capturing SDR: screen headroom "sv << disp->maximum_potential_edr << "x, this machine can capture HDR: "sv << (platform_supports_hdr ? "yes"sv : "no"sv) << ", the client negotiated 10 bit: "sv << (config.dynamicRange > 0 ? "yes"sv : "no"sv);
          }

          // SCStreamConfiguration width/height are the stream target. The
          // display may be a larger Retina backing framebuffer; ScreenCaptureKit
          // performs this conversion in its GPU-backed capture path.
          [disp->sc_capture setFrameWidth:config.width frameHeight:config.height];
          if (hwdevice_type == platf::mem_type_e::videotoolbox) {
            const auto initial_cs = video::colorspace_from_client_config(config, disp->is_hdr());
            disp->sc_capture.pixelFormat = cv_pixel_format_for_stream(
              config.chromaSamplingType == 1,
              initial_cs.bit_depth == 10,
              initial_cs.full_range
            );
            if (!disp->hdr_capture) {
              switch (initial_cs.colorspace) {
                case video::colorspace_e::rec601:
                  disp->sc_capture.sdrColorMatrix = (NSString *) kCGDisplayStreamYCbCrMatrix_ITU_R_601_4;
                  disp->sc_capture.sdrColorSpaceName = (NSString *) kCGColorSpaceSRGB;
                  break;
                case video::colorspace_e::rec709:
                  disp->sc_capture.sdrColorMatrix = (NSString *) kCGDisplayStreamYCbCrMatrix_ITU_R_709_2;
                  disp->sc_capture.sdrColorSpaceName = (NSString *) kCGColorSpaceSRGB;
                  break;
                default:
                  disp->sc_capture.sdrColorMatrix = nil;
                  disp->sc_capture.sdrColorSpaceName = nil;
                  break;
              }
            }
          }
          disp->width = config.width;
          disp->height = config.height;
          disp->env_width = disp->width;
          disp->env_height = disp->height;
          disp->offset_x = 0;
          disp->offset_y = 0;
          disp->env_logical_width = 0;
          disp->env_logical_height = 0;
          if (auto mode = CGDisplayCopyDisplayMode(selected_display_id)) {
            disp->logical_width = (int)CGDisplayModeGetWidth(mode);
            disp->logical_height = (int)CGDisplayModeGetHeight(mode);
            CFRelease(mode);
          }
          BOOST_LOG(info) << "ScreenCaptureKit target resolution: " << config.width << "x" << config.height
                          << "; display source pixel resolution: " << disp->sc_capture.sourceWidth << "x" << disp->sc_capture.sourceHeight;
          return disp;
        }
      }
    }

    // Fallback: AVFoundation capture backend
    auto disp = std::make_shared<av_display_t>();
    disp->display_id = selected_display_id;
    disp->av_capture = [[AVVideo alloc] initWithDisplay:selected_display_id frameRate:config.framerate];

    if (!disp->av_capture) {
      BOOST_LOG(error) << "Video setup failed."sv;
      return nullptr;
    }

    [disp->av_capture setFrameWidth:config.width frameHeight:config.height];
    if (hwdevice_type == platf::mem_type_e::videotoolbox) {
      const auto initial_cs = video::colorspace_from_client_config(config, disp->is_hdr());
      disp->av_capture.pixelFormat = cv_pixel_format_for_stream(
        config.chromaSamplingType == 1,
        initial_cs.bit_depth == 10,
        initial_cs.full_range
      );
    }
    disp->width = config.width;
    disp->height = config.height;
    disp->env_width = disp->width;
    disp->env_height = disp->height;
    disp->offset_x = 0;
    disp->offset_y = 0;
    disp->env_logical_width = 0;
    disp->env_logical_height = 0;
    if (auto mode = CGDisplayCopyDisplayMode(selected_display_id)) {
      disp->logical_width = (int)CGDisplayModeGetWidth(mode);
      disp->logical_height = (int)CGDisplayModeGetHeight(mode);
      CFRelease(mode);
    }
    BOOST_LOG(info) << "AVFoundation capture target resolution: " << config.width << "x" << config.height;

    return disp;
  }

  std::vector<std::string> display_names(mem_type_e hwdevice_type) {
    __block std::vector<std::string> display_names;

    auto display_array = [AVVideo displayNames];

    display_names.reserve([display_array count]);
    [display_array enumerateObjectsUsingBlock:^(NSDictionary *_Nonnull obj, NSUInteger idx, BOOL *_Nonnull stop) {
      NSString *name = obj[@"name"];
      display_names.emplace_back(name.UTF8String);
    }];

    return display_names;
  }

  /**
   * @brief Returns if GPUs/drivers have changed since the last call to this function.
   * @return `true` if a change has occurred or if it is unknown whether a change occurred.
   */
  bool needs_encoder_reenumeration() {
    // VideoToolbox hardware capabilities on macOS are fixed for the lifetime of the process
    // once initial startup probing has selected a working hardware encoder. Skipping redundant
    // 7-pass re-probes on every fresh stream saves ~250ms per cold start.
    return false;
  }
}  // namespace platf
