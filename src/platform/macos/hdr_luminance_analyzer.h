/**
 * @file src/platform/macos/hdr_luminance_analyzer.h
 * @brief Zero-copy 2-pass Metal compute luminance analyzer for 10-bit macOS CVPixelBuffers.
 *
 * Pure C++ header (no Objective-C / Metal headers) so it can be included cleanly
 * from C++ and Objective-C++ translation units alike.
 */
#pragma once

#ifdef __APPLE__

#include <CoreVideo/CoreVideo.h>

#include <cstdint>
#include <memory>
#include <optional>

#include "src/platform/macos/hdr_dynamic_metadata.h"

namespace video::macos_hdr {

  enum class transfer_function_e : std::uint8_t {
    pq = 0,   ///< SMPTE ST 2084 PQ
    hlg = 1,  ///< ARIB STD-B67 HLG
  };

  /**
   * @brief Zero-copy 2-pass Metal compute HDR luminance & 256-bin PQ histogram analyzer.
   *
   * Directly binds 10-bit BiPlanar CoreVideo surfaces (`x420`, `xf20`, `x444`, `xf44`)
   * through `CVMetalTextureCache`, samples a fixed 256x144 grid, reduces per-group
   * scalars + a 256-bin PQ histogram into a 3-slot `MTLResourceStorageModeShared` ring
   * buffer, and reads back complete `frame_luminance_stats_t` in <5 us on CPU.
   *
   * Automatically handles:
   * - Video Range (`x420`/`x444`) vs Full Range (`xf20`/`xf44`) via CVPixelFormatType.
   * - BT.709 vs BT.2020 YCbCr matrix via `kCVImageBufferYCbCrMatrixKey` attachment
   *   (critical for ScreenCaptureKit HLG buffers which encode with BT.709 YCbCr).
   * - PQ (ST 2084) and HLG (ARIB STD-B67) inverse transfer functions.
   */
  class hdr_luminance_analyzer_t {
  public:
    hdr_luminance_analyzer_t();
    ~hdr_luminance_analyzer_t();

    hdr_luminance_analyzer_t(const hdr_luminance_analyzer_t &) = delete;
    hdr_luminance_analyzer_t &operator=(const hdr_luminance_analyzer_t &) = delete;

    /// Initialize Metal device, runtime-compiled compute shaders, texture cache, and 3-slot ring.
    bool init();

    bool initialized() const;

    /**
     * @brief Submit @p pixel_buffer for Metal luminance analysis and return the latest stats.
     *
     * @param pixel_buffer 10-bit BiPlanar CVPixelBuffer (`x420`, `xf20`, `x444`, or `xf44`).
     * @param transfer PQ or HLG transfer function.
     * @param wait_for_current If true, synchronously wait for this frame's GPU readout
     *                         (useful for cold start Frame 0 or deterministic tests).
     *                         If false, read back any completed ring slot (<5 us) without blocking.
     */
    std::optional<frame_luminance_stats_t> analyze(
      CVPixelBufferRef pixel_buffer,
      transfer_function_e transfer,
      bool wait_for_current = false
    );

    /// Reset sequence & cached stats (keeps Metal pipelines alive).
    void reset();

  private:
    struct impl_t;
    std::unique_ptr<impl_t> impl_;
  };

}  // namespace video::macos_hdr

#endif  // __APPLE__
