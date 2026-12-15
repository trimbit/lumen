/**
 * @file src/platform/macos/av_img_t.h
 * @brief Declarations for AV image types on macOS.
 */
#pragma once

// standard includes
#include <atomic>
#include <cstdint>

// platform includes
#include <CoreMedia/CoreMedia.h>
#include <CoreVideo/CoreVideo.h>

// local includes
#include "src/platform/common.h"

namespace platf {
  /**
   * @brief Return the byte size of a single pixel in plane 0 of a CoreVideo pixel format.
   *
   * Packed formats that are not explicitly handled are reported as 32-bit, matching the
   * historical behaviour for the BGRA frames produced by the capture backends.
   *
   * @param format CoreVideo pixel format four-character code.
   * @return Number of bytes occupied by one pixel of plane 0.
   */
  inline int pixel_pitch_for_format(OSType format) {
    switch (format) {
      case kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange:
      case kCVPixelFormatType_420YpCbCr8BiPlanarFullRange:
      case kCVPixelFormatType_422YpCbCr8BiPlanarVideoRange:
      case kCVPixelFormatType_422YpCbCr8BiPlanarFullRange:
      case kCVPixelFormatType_444YpCbCr8BiPlanarVideoRange:
      case kCVPixelFormatType_444YpCbCr8BiPlanarFullRange:
        return 1;

      case kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange:
      case kCVPixelFormatType_420YpCbCr10BiPlanarFullRange:
      case kCVPixelFormatType_422YpCbCr10BiPlanarVideoRange:
      case kCVPixelFormatType_422YpCbCr10BiPlanarFullRange:
      case kCVPixelFormatType_444YpCbCr10BiPlanarVideoRange:
      case kCVPixelFormatType_444YpCbCr10BiPlanarFullRange:
        return 2;

      default:
        return 4;
    }
  }

  /**
   * @brief Fill the geometry fields of an image from a CoreVideo pixel buffer.
   *
   * Plane 0 row pitch is used so that planar (NV12/P010) buffers report the stride of the luma
   * plane instead of a value derived from a packed pixel count.
   *
   * @param img Image to update.
   * @param buffer Pixel buffer describing the frame.
   */
  inline void fill_img_geometry(img_t *img, CVPixelBufferRef buffer) {
    img->width = (int) CVPixelBufferGetWidth(buffer);
    img->height = (int) CVPixelBufferGetHeight(buffer);
    img->row_pitch = (int) CVPixelBufferGetBytesPerRowOfPlane(buffer, 0);
    img->pixel_pitch = pixel_pitch_for_format(CVPixelBufferGetPixelFormatType(buffer));
  }

  /**
   * @brief Map (chroma 4:4:4, 10-bit depth, full range) onto the matching CoreVideo BiPlanar format.
   */
  inline OSType cv_pixel_format_for_stream(bool is_yuv444, bool is_10bit, bool full_range) {
    if (is_yuv444) {
      if (is_10bit) {
        return full_range ? kCVPixelFormatType_444YpCbCr10BiPlanarFullRange :
                            kCVPixelFormatType_444YpCbCr10BiPlanarVideoRange;
      }
      return full_range ? kCVPixelFormatType_444YpCbCr8BiPlanarFullRange :
                          kCVPixelFormatType_444YpCbCr8BiPlanarVideoRange;
    }
    if (is_10bit) {
      return full_range ? kCVPixelFormatType_420YpCbCr10BiPlanarFullRange :
                          kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange;
    }
    return full_range ? kCVPixelFormatType_420YpCbCr8BiPlanarFullRange :
                        kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
  }

  /**
   * @brief Decide whether a captured frame will be consumed through img_t::data.
   *
   * Native VideoToolbox encodes NV12, P010, and 8/10-bit YUV 4:4:4 BiPlanar via vt_encode_device_t,
   * which hands the CVPixelBufferRef straight to VTCompressionSession and never reads img_t::data.
   * Software fallback requests yuv420p (32BGRA capture) through display_t::make_avcodec_encode_device(),
   * which makes the generic FFmpeg software device scale from img_t::data. Only the second case
   * needs the CPU base address, and taking it is what touches the IOSurface on every captured frame.
   *
   * @param buffer Pixel buffer produced by the capture backend.
   * @return True when the frame has to be readable from CPU memory.
   */
  inline bool requires_cpu_copy(CVPixelBufferRef buffer) {
    switch (CVPixelBufferGetPixelFormatType(buffer)) {
      case kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange:
      case kCVPixelFormatType_420YpCbCr8BiPlanarFullRange:
      case kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange:
      case kCVPixelFormatType_420YpCbCr10BiPlanarFullRange:
      case kCVPixelFormatType_422YpCbCr8BiPlanarVideoRange:
      case kCVPixelFormatType_422YpCbCr8BiPlanarFullRange:
      case kCVPixelFormatType_444YpCbCr8BiPlanarVideoRange:
      case kCVPixelFormatType_444YpCbCr8BiPlanarFullRange:
      case kCVPixelFormatType_444YpCbCr10BiPlanarVideoRange:
      case kCVPixelFormatType_444YpCbCr10BiPlanarFullRange:
        return false;
      default:
        // Anything else may reach the software scaler, which needs a CPU pointer
        return true;
    }
  }

  inline std::atomic<std::int64_t> &av_sample_buf_live_counter() noexcept {
    static std::atomic<std::int64_t> counter {0};
    return counter;
  }

  inline std::int64_t av_sample_buf_live_count() noexcept {
    return av_sample_buf_live_counter().load(std::memory_order_relaxed);
  }

  struct av_sample_buf_t {
    CMSampleBufferRef buf;

    explicit av_sample_buf_t(CMSampleBufferRef buf):
        buf(buf != nullptr ? (CMSampleBufferRef) CFRetain(buf) : nullptr) {
      if (this->buf != nullptr) {
        av_sample_buf_live_counter().fetch_add(1, std::memory_order_relaxed);
      }
    }

    ~av_sample_buf_t() {
      if (buf != nullptr) {
        CFRelease(buf);
        av_sample_buf_live_counter().fetch_sub(1, std::memory_order_relaxed);
      }
    }
  };

  struct av_pixel_buf_t {
    CVPixelBufferRef buf;
    mutable bool locked {};

    // Constructor
    explicit av_pixel_buf_t(CMSampleBufferRef sb):
        buf(
          CMSampleBufferGetImageBuffer(sb)
        ) {
    }

    [[nodiscard]] uint8_t *data() const {
      if (buf == nullptr) {
        return nullptr;
      }

      if (!locked) {
        if (CVPixelBufferLockBaseAddress(buf, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess) {
          return nullptr;
        }
        locked = true;
      }

      return static_cast<uint8_t *>(CVPixelBufferGetBaseAddress(buf));
    }

    // Destructor
    ~av_pixel_buf_t() {
      if (buf != nullptr && locked) {
        CVPixelBufferUnlockBaseAddress(buf, kCVPixelBufferLock_ReadOnly);
        locked = false;
      }
    }
  };

  struct av_img_t: img_t {
    std::shared_ptr<av_sample_buf_t> sample_buffer;
    std::shared_ptr<av_pixel_buf_t> pixel_buffer;

    ~av_img_t() override {
      release_backing();
    }

    /**
     * @brief Release CoreVideo/CoreMedia backing immediately (invoked on pool lease return).
     *
     * Unlocks pixel_buffer before releasing sample_buffer so the underlying CMSampleBuffer /
     * ScreenCaptureKit IOSurface is returned to the OS pool without waiting for a future capture tick.
     */
    void release_backing() override {
      pixel_buffer.reset();
      sample_buffer.reset();
      data = nullptr;
    }
  };

  struct temp_retain_av_img_t {
    std::shared_ptr<av_sample_buf_t> sample_buffer;
    std::shared_ptr<av_pixel_buf_t> pixel_buffer;
    uint8_t *data;

    temp_retain_av_img_t(
      std::shared_ptr<av_sample_buf_t> sb,
      std::shared_ptr<av_pixel_buf_t> pb,
      uint8_t *dt
    ):
        sample_buffer(std::move(sb)),
        pixel_buffer(std::move(pb)),
        data(dt) {
    }
  };
}  // namespace platf
