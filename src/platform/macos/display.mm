/**
 * @file src/platform/macos/display.mm
 * @brief Definitions for display capture on macOS.
 */
// local includes
#include "src/config.h"
#include "src/logging.h"
#include "src/platform/common.h"
#include "src/platform/macos/av_img_t.h"
#include "src/platform/macos/av_video.h"
#include "src/platform/macos/misc.h"
#include "src/platform/macos/nv12_zero_device.h"
#import "src/platform/macos/sc_capture.h"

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
  }

  /**
   * @brief Process a CMSampleBuffer frame into an img_t for the encoder pipeline.
   * Shared between AVFoundation and ScreenCaptureKit capture backends.
   */
  static bool process_frame(CMSampleBufferRef sampleBuffer, img_t *img) {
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
    img->data = new_pixel_buffer->data();

    img->width = (int) CVPixelBufferGetWidth(new_pixel_buffer->buf);
    img->height = (int) CVPixelBufferGetHeight(new_pixel_buffer->buf);
    img->row_pitch = (int) CVPixelBufferGetBytesPerRow(new_pixel_buffer->buf);
    img->pixel_pitch = img->row_pitch / img->width;
    img->frame_timestamp = std::chrono::steady_clock::now();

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
      auto signal = [av_capture capture:^(CMSampleBufferRef sampleBuffer) {
        std::shared_ptr<img_t> img_out;
        if (!pull_free_image_cb(img_out)) {
          return false;
        }
        process_frame(sampleBuffer, img_out.get());
        if (!push_captured_image_cb(std::move(img_out), true)) {
          return false;
        }
        return true;
      }];

      bool was_locked = platf::is_screen_locked();

      while (dispatch_semaphore_wait(signal, dispatch_time(DISPATCH_TIME_NOW, 1 * NSEC_PER_SEC)) != 0) {
        std::shared_ptr<img_t> probe_img;
        if (!pull_free_image_cb(probe_img)) {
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
      if (!pull_free_image_cb(probe_img)) {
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
      } else if (pix_fmt == pix_fmt_e::nv12 || pix_fmt == pix_fmt_e::p010) {
        auto device = std::make_unique<nv12_zero_device>();
        device->init(static_cast<void *>(av_capture), pix_fmt, setResolution, setPixelFormat);
        return device;
      } else {
        BOOST_LOG(error) << "Unsupported Pixel Format."sv;
        return nullptr;
      }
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
        size_t planeCount = CVPixelBufferGetPlaneCount(pixelBuffer);
        void *yBase = CVPixelBufferGetBaseAddressOfPlane(pixelBuffer, 0);
        size_t yBytes = CVPixelBufferGetBytesPerRowOfPlane(pixelBuffer, 0) * CVPixelBufferGetHeightOfPlane(pixelBuffer, 0);
        memset(yBase, 0, yBytes);
        if (planeCount > 1) {
          void *uvBase = CVPixelBufferGetBaseAddressOfPlane(pixelBuffer, 1);
          size_t uvBytes = CVPixelBufferGetBytesPerRowOfPlane(pixelBuffer, 1) * CVPixelBufferGetHeightOfPlane(pixelBuffer, 1);
          memset(uvBase, 0x80, uvBytes);
        }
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
        img->data = new_pixel->data();
        CFRelease(sampleBuffer);
      }

      CVPixelBufferRelease(pixelBuffer);

      img->width = w;
      img->height = h;
      img->row_pitch = w * 4;
      img->pixel_pitch = 4;
      return 0;
    }

    static void setResolution(void *display, int width, int height) {
      [static_cast<AVVideo *>(display) setFrameWidth:width frameHeight:height];
    }

    static void setPixelFormat(void *display, OSType pixelFormat) {
      static_cast<AVVideo *>(display).pixelFormat = pixelFormat;
    }
  };

  // ── ScreenCaptureKit capture backend (macOS 12.3+) ──────────────────

  struct sc_display_t: public display_t {
    SCCapture *sc_capture {};
    CGDirectDisplayID display_id {};

    bool has_cold_start_delay() const override {
      return true;
    }

    ~sc_display_t() override {
      [sc_capture stopCapture];
      [sc_capture release];
    }

    capture_e capture(const push_captured_image_cb_t &push_captured_image_cb, const pull_free_image_cb_t &pull_free_image_cb, bool *cursor) override {
      sc_capture.showsCursor = *cursor;

      auto signal = [sc_capture captureVideo:^(CMSampleBufferRef sampleBuffer) {
        std::shared_ptr<img_t> img_out;
        if (!pull_free_image_cb(img_out)) {
          return false;
        }
        if (!process_frame(sampleBuffer, img_out.get())) {
          return true;  // skip this frame but continue capturing
        }
        if (!push_captured_image_cb(std::move(img_out), true)) {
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

      bool was_locked = platf::is_screen_locked();

      while (dispatch_semaphore_wait(signal, dispatch_time(DISPATCH_TIME_NOW, 1 * NSEC_PER_SEC)) != 0) {
        std::shared_ptr<img_t> probe_img;
        if (!pull_free_image_cb(probe_img)) {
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

      std::shared_ptr<img_t> probe_img;
      if (!pull_free_image_cb(probe_img)) {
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
      } else if (pix_fmt == pix_fmt_e::nv12 || pix_fmt == pix_fmt_e::p010) {
        auto device = std::make_unique<nv12_zero_device>();
        device->init(static_cast<void *>(sc_capture), pix_fmt, setResolution, setPixelFormat);
        return device;
      } else {
        BOOST_LOG(error) << "Unsupported Pixel Format."sv;
        return nullptr;
      }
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
        size_t planeCount = CVPixelBufferGetPlaneCount(pixelBuffer);
        void *yBase = CVPixelBufferGetBaseAddressOfPlane(pixelBuffer, 0);
        size_t yBytes = CVPixelBufferGetBytesPerRowOfPlane(pixelBuffer, 0) * CVPixelBufferGetHeightOfPlane(pixelBuffer, 0);
        memset(yBase, 0, yBytes);
        if (planeCount > 1) {
          void *uvBase = CVPixelBufferGetBaseAddressOfPlane(pixelBuffer, 1);
          size_t uvBytes = CVPixelBufferGetBytesPerRowOfPlane(pixelBuffer, 1) * CVPixelBufferGetHeightOfPlane(pixelBuffer, 1);
          memset(uvBase, 0x80, uvBytes);
        }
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
        img->data = new_pixel->data();
        CFRelease(sampleBuffer);
      }

      CVPixelBufferRelease(pixelBuffer);

      img->width = w;
      img->height = h;
      img->row_pitch = w * 4;
      img->pixel_pitch = 4;
      return 0;
    }

    static void setResolution(void *display, int width, int height) {
      [static_cast<SCCapture *>(display) setFrameWidth:width frameHeight:height];
    }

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
          // SCStreamConfiguration width/height are the stream target. The
          // display may be a larger Retina backing framebuffer; ScreenCaptureKit
          // performs this conversion in its GPU-backed capture path.
          [disp->sc_capture setFrameWidth:config.width frameHeight:config.height];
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
    // We don't track GPU state, so we will always reenumerate. Fortunately, it is fast on macOS.
    return true;
  }
}  // namespace platf
