/**
 * @file src/platform/macos/hdr_luminance_analyzer.mm
 * @brief Zero-copy 2-pass Metal compute luminance analyzer implementation (explicit MRC).
 */
#include "src/platform/macos/hdr_luminance_analyzer.h"

#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#if __has_feature(objc_arc)
  #error "hdr_luminance_analyzer.mm manages Metal object lifetimes with explicit MRC retain/release"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>

#include "src/logging.h"

using namespace std::literals;

namespace video::macos_hdr {
  namespace {
    constexpr std::uint32_t kGridWidth = 256;
    constexpr std::uint32_t kGridHeight = 144;
    constexpr std::uint32_t kGroupWidth = 16;
    constexpr std::uint32_t kGroupHeight = 16;
    constexpr std::uint32_t kNumGroupsX = kGridWidth / kGroupWidth;   // 16
    constexpr std::uint32_t kNumGroupsY = kGridHeight / kGroupHeight; // 9
    constexpr std::uint32_t kNumGroups = kNumGroupsX * kNumGroupsY;   // 144
    constexpr std::size_t kRingSize = 3;

    struct shader_params_t {
      std::uint32_t full_range;      // 0 = Video (64..940 / 64..960), 1 = Full (0..1023)
      std::uint32_t use_bt709;       // 0 = BT.2020 NCL, 1 = BT.709 (SCK HLG quirk)
      std::uint32_t transfer;        // 0 = PQ (ST 2084), 1 = HLG (ARIB STD-B67)
      std::uint32_t num_groups;      // 144
    };

    struct group_stats_t {
      float min_nits;
      float max_nits;
      float sum_nits;
      float sum_pq;
      std::uint32_t count;
      std::uint32_t pad[3];
    };

    struct gpu_readback_t {
      float min_nits;
      float max_nits;
      float avg_nits;
      float avg_pq;
      std::uint32_t sample_count;
      std::uint32_t pad[3];
      std::uint32_t histogram[256];
    };

    static NSString *const kLuminanceMetalSource = @R"(
#include <metal_stdlib>
using namespace metal;

struct ShaderParams {
  uint full_range;
  uint use_bt709;
  uint transfer;
  uint num_groups;
};

struct GroupStats {
  float min_nits;
  float max_nits;
  float sum_nits;
  float sum_pq;
  uint count;
  uint pad0;
  uint pad1;
  uint pad2;
};

struct ReadbackResult {
  float min_nits;
  float max_nits;
  float avg_nits;
  float avg_pq;
  uint sample_count;
  uint pad0;
  uint pad1;
  uint pad2;
  uint histogram[256];
};

constant float kM1 = 0.1593017578125f;      // 2610 / 4096 / 4
constant float kM2 = 78.84375f;             // 2523 / 4096 * 128
constant float kC1 = 0.8359375f;            // 3424 / 4096
constant float kC2 = 18.8515625f;           // 2413 / 4096 * 32
constant float kC3 = 18.6875f;              // 2392 / 4096 * 32

inline float pq_to_nits_gpu(float pq) {
  float p = pow(clamp(pq, 0.0f, 1.0f), 1.0f / kM2);
  float num = max(p - kC1, 0.0f);
  float den = max(kC2 - kC3 * p, 1.0e-6f);
  return clamp(10000.0f * pow(num / den, 1.0f / kM1), 0.0f, 10000.0f);
}

inline float nits_to_pq_gpu(float nits) {
  float y = clamp(nits / 10000.0f, 0.0f, 1.0f);
  float p = pow(y, kM1);
  return clamp(pow((kC1 + kC2 * p) / (1.0f + kC3 * p), kM2), 0.0f, 1.0f);
}

inline float hlg_inv_oetf_gpu(float e_prime) {
  float x = clamp(e_prime, 0.0f, 1.0f);
  if (x <= 0.5f) {
    return (x * x) / 3.0f;
  }
  constexpr float a = 0.17883277f;
  constexpr float b = 0.28466892f;
  constexpr float c = 0.55991073f;
  return (exp((x - c) / a) + b) / 12.0f;
}

kernel void hdr_luminance_pass1(
  texture2d<float, access::read> y_tex [[texture(0)]],
  texture2d<float, access::read> uv_tex [[texture(1)]],
  constant ShaderParams &params [[buffer(0)]],
  device GroupStats *group_out [[buffer(1)]],
  device atomic_uint *global_hist [[buffer(2)]],
  uint2 gid [[thread_position_in_grid]],
  uint2 tid2 [[thread_position_in_threadgroup]],
  uint2 tg_id [[threadgroup_position_in_grid]],
  uint2 tg_count [[threadgroups_per_grid]]
) {
  const uint tid = tid2.y * 16u + tid2.x;
  threadgroup float tg_min[256];
  threadgroup float tg_max[256];
  threadgroup float tg_sum_nits[256];
  threadgroup float tg_sum_pq[256];
  threadgroup atomic_uint tg_hist[256];

  atomic_store_explicit(&tg_hist[tid], 0u, memory_order_relaxed);
  threadgroup_barrier(mem_flags::mem_threadgroup);

  const uint y_w = y_tex.get_width();
  const uint y_h = y_tex.get_height();
  const uint uv_w = uv_tex.get_width();
  const uint uv_h = uv_tex.get_height();

  const float u = (float(gid.x) + 0.5f) / 256.0f;
  const float v = (float(gid.y) + 0.5f) / 144.0f;
  const uint2 y_coord = uint2(min(uint(u * float(y_w)), y_w - 1u),
                              min(uint(v * float(y_h)), y_h - 1u));
  const uint2 uv_coord = uint2(min(uint(u * float(uv_w)), uv_w - 1u),
                               min(uint(v * float(uv_h)), uv_h - 1u));

  // CoreVideo 10-bit BiPlanar stores 10-bit samples in upper 10 bits of uint16 (code << 6).
  // Recover exact 10-bit code in [0, 1023] from R16Unorm / RG16Unorm.
  constexpr float kUnormToCode10 = 65535.0f / 64.0f;
  const float cy = y_tex.read(y_coord).r * kUnormToCode10;
  const float2 cuv = uv_tex.read(uv_coord).rg * kUnormToCode10;

  float Y;
  float Cb;
  float Cr;
  if (params.full_range != 0u) {
    Y = clamp(cy / 1023.0f, 0.0f, 1.0f);
    Cb = (cuv.x - 512.0f) / 1023.0f;
    Cr = (cuv.y - 512.0f) / 1023.0f;
  } else {
    Y = clamp((cy - 64.0f) / 876.0f, 0.0f, 1.0f);
    Cb = (cuv.x - 512.0f) / 896.0f;
    Cr = (cuv.y - 512.0f) / 896.0f;
  }

  float3 rgb;
  if (params.use_bt709 != 0u) {
    rgb.r = Y + 1.57480f * Cr;
    rgb.g = Y - 0.18732f * Cb - 0.46812f * Cr;
    rgb.b = Y + 1.85560f * Cb;
  } else {
    rgb.r = Y + 1.47460f * Cr;
    rgb.g = Y - 0.16455f * Cb - 0.57135f * Cr;
    rgb.b = Y + 1.88140f * Cb;
  }
  rgb = clamp(rgb, 0.0f, 1.0f);

  float nits = 0.0f;
  float pq = 0.0f;
  if (params.transfer == 0u) {
    // SMPTE ST 2084 PQ
    pq = max(rgb.r, max(rgb.g, rgb.b));
    nits = pq_to_nits_gpu(pq);
  } else {
    // ARIB STD-B67 HLG -> 1000-nit reference OOTF (gamma = 1.2) -> PQ domain
    float3 lin = float3(hlg_inv_oetf_gpu(rgb.r),
                        hlg_inv_oetf_gpu(rgb.g),
                        hlg_inv_oetf_gpu(rgb.b));
    float ys = 0.2627f * lin.r + 0.6780f * lin.g + 0.0593f * lin.b;
    float gain = (ys > 1.0e-7f) ? pow(ys, 0.2f) : 0.0f;
    nits = clamp(1000.0f * max(lin.r, max(lin.g, lin.b)) * gain, 0.0f, 10000.0f);
    pq = nits_to_pq_gpu(nits);
  }

  tg_min[tid] = nits;
  tg_max[tid] = nits;
  tg_sum_nits[tid] = nits;
  tg_sum_pq[tid] = pq;

  const uint bin = min(uint(pq * 256.0f), 255u);
  atomic_fetch_add_explicit(&tg_hist[bin], 1u, memory_order_relaxed);
  threadgroup_barrier(mem_flags::mem_threadgroup);

  for (uint stride = 128u; stride > 0u; stride >>= 1u) {
    if (tid < stride) {
      tg_min[tid] = min(tg_min[tid], tg_min[tid + stride]);
      tg_max[tid] = max(tg_max[tid], tg_max[tid + stride]);
      tg_sum_nits[tid] += tg_sum_nits[tid + stride];
      tg_sum_pq[tid] += tg_sum_pq[tid + stride];
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);
  }

  if (tid == 0u) {
    const uint group_idx = tg_id.y * tg_count.x + tg_id.x;
    group_out[group_idx].min_nits = tg_min[0];
    group_out[group_idx].max_nits = tg_max[0];
    group_out[group_idx].sum_nits = tg_sum_nits[0];
    group_out[group_idx].sum_pq = tg_sum_pq[0];
    group_out[group_idx].count = 256u;
  }

  const uint bin_count = atomic_load_explicit(&tg_hist[tid], memory_order_relaxed);
  if (bin_count > 0u) {
    atomic_fetch_add_explicit(&global_hist[tid], bin_count, memory_order_relaxed);
  }
}

kernel void hdr_luminance_pass2(
  constant ShaderParams &params [[buffer(0)]],
  const device GroupStats *group_in [[buffer(1)]],
  device uint *global_hist [[buffer(2)]],
  device ReadbackResult *result [[buffer(3)]],
  uint tid [[thread_position_in_threadgroup]]
) {
  threadgroup float tg_min[256];
  threadgroup float tg_max[256];
  threadgroup float tg_sum_nits[256];
  threadgroup float tg_sum_pq[256];
  threadgroup uint tg_count[256];

  if (tid < params.num_groups) {
    const GroupStats g = group_in[tid];
    tg_min[tid] = g.min_nits;
    tg_max[tid] = g.max_nits;
    tg_sum_nits[tid] = g.sum_nits;
    tg_sum_pq[tid] = g.sum_pq;
    tg_count[tid] = g.count;
  } else {
    tg_min[tid] = 10000.0f;
    tg_max[tid] = 0.0f;
    tg_sum_nits[tid] = 0.0f;
    tg_sum_pq[tid] = 0.0f;
    tg_count[tid] = 0u;
  }
  threadgroup_barrier(mem_flags::mem_threadgroup);

  for (uint stride = 128u; stride > 0u; stride >>= 1u) {
    if (tid < stride) {
      tg_min[tid] = min(tg_min[tid], tg_min[tid + stride]);
      tg_max[tid] = max(tg_max[tid], tg_max[tid + stride]);
      tg_sum_nits[tid] += tg_sum_nits[tid + stride];
      tg_sum_pq[tid] += tg_sum_pq[tid + stride];
      tg_count[tid] += tg_count[tid + stride];
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);
  }

  if (tid == 0u) {
    const uint total = tg_count[0];
    result->min_nits = (total > 0u) ? tg_min[0] : 0.0f;
    result->max_nits = (total > 0u) ? tg_max[0] : 0.0f;
    result->avg_nits = (total > 0u) ? (tg_sum_nits[0] / float(total)) : 0.0f;
    result->avg_pq = (total > 0u) ? (tg_sum_pq[0] / float(total)) : 0.0f;
    result->sample_count = total;
  }

  // Copy 256-bin histogram to shared readback buffer and clear scratch for next slot reuse.
  result->histogram[tid] = global_hist[tid];
  global_hist[tid] = 0u;
}
)";

    bool is_supported_10bit_biplanar(OSType fmt, bool &out_full_range) {
      switch (fmt) {
        case kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange:
        case kCVPixelFormatType_444YpCbCr10BiPlanarVideoRange:
          out_full_range = false;
          return true;
        case kCVPixelFormatType_420YpCbCr10BiPlanarFullRange:
        case kCVPixelFormatType_444YpCbCr10BiPlanarFullRange:
          out_full_range = true;
          return true;
        default:
          return false;
      }
    }

    bool buffer_uses_bt709_matrix(CVPixelBufferRef pixel_buffer) {
      CFTypeRef matrix = CVBufferCopyAttachment(pixel_buffer, kCVImageBufferYCbCrMatrixKey, nullptr);
      if (!matrix) {
        return false;
      }
      const bool is_709 = CFEqual(matrix, kCVImageBufferYCbCrMatrix_ITU_R_709_2);
      CFRelease(matrix);
      return is_709;
    }

    struct slot_completion_t {
      static constexpr std::uint8_t kFree = 0;
      static constexpr std::uint8_t kPending = 1;
      static constexpr std::uint8_t kReady = 2;

      std::atomic<std::uint8_t> state {kFree};
      std::atomic<bool> succeeded {false};
    };

    struct ring_slot_t {
      id<MTLBuffer> group_buf = nil;
      id<MTLBuffer> global_hist_buf = nil;
      id<MTLBuffer> output_buf = nil;
      id<MTLCommandBuffer> last_cmd_buf = nil;
      std::shared_ptr<slot_completion_t> completion = std::make_shared<slot_completion_t>();
      std::uint64_t sequence = 0;
    };
  }  // namespace

  struct hdr_luminance_analyzer_t::impl_t {
    id<MTLDevice> device = nil;
    id<MTLCommandQueue> queue = nil;
    id<MTLComputePipelineState> pass1_pso = nil;
    id<MTLComputePipelineState> pass2_pso = nil;
    CVMetalTextureCacheRef texture_cache = nullptr;
    std::array<ring_slot_t, kRingSize> ring {};
    std::size_t next_submit = 0;
    std::uint64_t next_sequence = 1;
    std::uint64_t last_harvested_sequence = 0;
    std::optional<frame_luminance_stats_t> last_stats;
    bool initialized = false;

    ~impl_t() {
      // Wait for any in-flight GPU work before releasing Metal buffers/cache.
      for (auto &slot : ring) {
        if (slot.last_cmd_buf) {
          [slot.last_cmd_buf waitUntilCompleted];
          [slot.last_cmd_buf release];
          slot.last_cmd_buf = nil;
        }
        [slot.group_buf release];
        slot.group_buf = nil;
        [slot.global_hist_buf release];
        slot.global_hist_buf = nil;
        [slot.output_buf release];
        slot.output_buf = nil;
      }
      if (texture_cache) {
        CVMetalTextureCacheFlush(texture_cache, 0);
        CFRelease(texture_cache);
        texture_cache = nullptr;
      }
      [pass1_pso release];
      pass1_pso = nil;
      [pass2_pso release];
      pass2_pso = nil;
      [queue release];
      queue = nil;
      [device release];
      device = nil;
    }

    void harvest_slot(ring_slot_t &slot) {
      const bool ok = slot.completion->succeeded.load(std::memory_order_acquire);
      if (ok &&
          slot.output_buf &&
          slot.sequence > last_harvested_sequence) {
        const auto *rb = static_cast<const gpu_readback_t *>([slot.output_buf contents]);
        if (rb && rb->sample_count > 0) {
          std::array<std::uint32_t, 256> hist {};
          std::memcpy(hist.data(), rb->histogram, sizeof(rb->histogram));
          auto stats = stats_from_pq_histogram(
            hist,
            rb->sample_count,
            rb->min_nits,
            rb->max_nits,
            rb->avg_nits,
            rb->avg_pq,
            slot.sequence
          );
          if (stats.valid) {
            last_stats = stats;
            last_harvested_sequence = slot.sequence;
          }
        }
      } else if (!ok && slot.global_hist_buf) {
        // Reset global histogram if Pass 1 aborted before Pass 2 could clear it.
        std::memset([slot.global_hist_buf contents], 0, sizeof(std::uint32_t) * 256);
      }
      [slot.last_cmd_buf release];
      slot.last_cmd_buf = nil;
      slot.completion->state.store(slot_completion_t::kFree, std::memory_order_release);
    }

    void harvest_ready_slots() {
      for (auto &slot : ring) {
        if (slot.completion->state.load(std::memory_order_acquire) == slot_completion_t::kReady) {
          harvest_slot(slot);
        }
      }
    }
  };

  hdr_luminance_analyzer_t::hdr_luminance_analyzer_t():
      impl_(std::make_unique<impl_t>()) {
  }

  hdr_luminance_analyzer_t::~hdr_luminance_analyzer_t() = default;

  bool hdr_luminance_analyzer_t::init() {
    if (!impl_) {
      return false;
    }
    if (impl_->initialized) {
      return true;
    }

    @autoreleasepool {
      impl_->device = MTLCreateSystemDefaultDevice();
      if (!impl_->device) {
        BOOST_LOG(warning) << "HDR luminance analyzer: MTLCreateSystemDefaultDevice() returned nil"sv;
        return false;
      }

      impl_->queue = [impl_->device newCommandQueue];
      if (!impl_->queue) {
        BOOST_LOG(warning) << "HDR luminance analyzer: failed to create MTLCommandQueue"sv;
        return false;
      }

      NSError *mtl_error = nil;
      id<MTLLibrary> library = [impl_->device newLibraryWithSource:kLuminanceMetalSource
                                                           options:nil
                                                             error:&mtl_error];
      if (!library) {
        BOOST_LOG(error) << "HDR luminance analyzer: Metal shader compile failed: "sv
                         << (mtl_error ? [[mtl_error localizedDescription] UTF8String] : "unknown");
        return false;
      }

      id<MTLFunction> pass1_fn = [library newFunctionWithName:@"hdr_luminance_pass1"];
      id<MTLFunction> pass2_fn = [library newFunctionWithName:@"hdr_luminance_pass2"];
      [library release];
      if (!pass1_fn || !pass2_fn) {
        [pass1_fn release];
        [pass2_fn release];
        BOOST_LOG(error) << "HDR luminance analyzer: failed to resolve Metal compute kernels"sv;
        return false;
      }

      impl_->pass1_pso = [impl_->device newComputePipelineStateWithFunction:pass1_fn error:&mtl_error];
      [pass1_fn release];
      if (!impl_->pass1_pso) {
        [pass2_fn release];
        BOOST_LOG(error) << "HDR luminance analyzer: pass1 PSO creation failed: "sv
                         << (mtl_error ? [[mtl_error localizedDescription] UTF8String] : "unknown");
        return false;
      }

      impl_->pass2_pso = [impl_->device newComputePipelineStateWithFunction:pass2_fn error:&mtl_error];
      [pass2_fn release];
      if (!impl_->pass2_pso) {
        BOOST_LOG(error) << "HDR luminance analyzer: pass2 PSO creation failed: "sv
                         << (mtl_error ? [[mtl_error localizedDescription] UTF8String] : "unknown");
        return false;
      }

      const CVReturn cache_status = CVMetalTextureCacheCreate(
        kCFAllocatorDefault,
        nullptr,
        impl_->device,
        nullptr,
        &impl_->texture_cache
      );
      if (cache_status != kCVReturnSuccess || !impl_->texture_cache) {
        BOOST_LOG(error) << "HDR luminance analyzer: CVMetalTextureCacheCreate failed ("sv << cache_status << ")"sv;
        return false;
      }

      for (auto &slot : impl_->ring) {
        slot.group_buf = [impl_->device newBufferWithLength:sizeof(group_stats_t) * kNumGroups
                                                    options:MTLResourceStorageModePrivate];
        slot.global_hist_buf = [impl_->device newBufferWithLength:sizeof(std::uint32_t) * 256
                                                          options:MTLResourceStorageModeShared];
        slot.output_buf = [impl_->device newBufferWithLength:sizeof(gpu_readback_t)
                                                     options:MTLResourceStorageModeShared];
        if (!slot.group_buf || !slot.global_hist_buf || !slot.output_buf) {
          BOOST_LOG(error) << "HDR luminance analyzer: failed to allocate Metal ring buffers"sv;
          return false;
        }
        std::memset([slot.global_hist_buf contents], 0, sizeof(std::uint32_t) * 256);
        std::memset([slot.output_buf contents], 0, sizeof(gpu_readback_t));
      }

      impl_->initialized = true;
      BOOST_LOG(info) << "HDR luminance analyzer: Metal 2-pass compute pipeline ready on "sv
                      << [[impl_->device name] UTF8String];
      return true;
    }
  }

  bool hdr_luminance_analyzer_t::initialized() const {
    return impl_ && impl_->initialized;
  }

  std::optional<frame_luminance_stats_t> hdr_luminance_analyzer_t::analyze(
    CVPixelBufferRef pixel_buffer,
    transfer_function_e transfer,
    bool wait_for_current
  ) {
    if (!impl_ || !impl_->initialized || !pixel_buffer) {
      return std::nullopt;
    }

    @autoreleasepool {
      // First harvest any completed ring slots (<5 us CPU readout).
      impl_->harvest_ready_slots();

      const OSType fmt = CVPixelBufferGetPixelFormatType(pixel_buffer);
      bool full_range = false;
      if (!is_supported_10bit_biplanar(fmt, full_range)) {
        return impl_->last_stats;
      }

      if (CVPixelBufferGetPlaneCount(pixel_buffer) < 2) {
        return impl_->last_stats;
      }

      auto &slot = impl_->ring[impl_->next_submit % kRingSize];
      const std::uint8_t state = slot.completion->state.load(std::memory_order_acquire);
      if (state == slot_completion_t::kPending) {
        if (!wait_for_current) {
          // Ring saturated: return latest available stats without stalling encoder thread.
          return impl_->last_stats;
        }
        if (slot.last_cmd_buf) {
          [slot.last_cmd_buf waitUntilCompleted];
        }
        impl_->harvest_slot(slot);
      } else if (state == slot_completion_t::kReady) {
        impl_->harvest_slot(slot);
      }

      const std::size_t y_w = CVPixelBufferGetWidthOfPlane(pixel_buffer, 0);
      const std::size_t y_h = CVPixelBufferGetHeightOfPlane(pixel_buffer, 0);
      const std::size_t uv_w = CVPixelBufferGetWidthOfPlane(pixel_buffer, 1);
      const std::size_t uv_h = CVPixelBufferGetHeightOfPlane(pixel_buffer, 1);
      if (y_w == 0 || y_h == 0 || uv_w == 0 || uv_h == 0) {
        return impl_->last_stats;
      }

      CVMetalTextureRef cv_y_tex = nullptr;
      CVMetalTextureRef cv_uv_tex = nullptr;
      const CVReturn y_ret = CVMetalTextureCacheCreateTextureFromImage(
        kCFAllocatorDefault,
        impl_->texture_cache,
        pixel_buffer,
        nullptr,
        MTLPixelFormatR16Unorm,
        y_w,
        y_h,
        0,
        &cv_y_tex
      );
      const CVReturn uv_ret = CVMetalTextureCacheCreateTextureFromImage(
        kCFAllocatorDefault,
        impl_->texture_cache,
        pixel_buffer,
        nullptr,
        MTLPixelFormatRG16Unorm,
        uv_w,
        uv_h,
        1,
        &cv_uv_tex
      );

      if (y_ret != kCVReturnSuccess || uv_ret != kCVReturnSuccess || !cv_y_tex || !cv_uv_tex) {
        if (cv_y_tex) {
          CFRelease(cv_y_tex);
        }
        if (cv_uv_tex) {
          CFRelease(cv_uv_tex);
        }
        return impl_->last_stats;
      }

      id<MTLTexture> y_tex = CVMetalTextureGetTexture(cv_y_tex);
      id<MTLTexture> uv_tex = CVMetalTextureGetTexture(cv_uv_tex);
      if (!y_tex || !uv_tex) {
        CFRelease(cv_y_tex);
        CFRelease(cv_uv_tex);
        return impl_->last_stats;
      }

      id<MTLCommandBuffer> cmd_buf = [impl_->queue commandBuffer];
      if (!cmd_buf) {
        CFRelease(cv_y_tex);
        CFRelease(cv_uv_tex);
        return impl_->last_stats;
      }

      const shader_params_t params {
        .full_range = full_range ? 1u : 0u,
        .use_bt709 = buffer_uses_bt709_matrix(pixel_buffer) ? 1u : 0u,
        .transfer = (transfer == transfer_function_e::hlg) ? 1u : 0u,
        .num_groups = kNumGroups,
      };

      id<MTLComputeCommandEncoder> enc = [cmd_buf computeCommandEncoder];
      if (!enc) {
        CFRelease(cv_y_tex);
        CFRelease(cv_uv_tex);
        return impl_->last_stats;
      }

      // Pass 1: 256x144 grid -> 16x9 threadgroups of 16x16
      [enc setComputePipelineState:impl_->pass1_pso];
      [enc setTexture:y_tex atIndex:0];
      [enc setTexture:uv_tex atIndex:1];
      [enc setBytes:&params length:sizeof(params) atIndex:0];
      [enc setBuffer:slot.group_buf offset:0 atIndex:1];
      [enc setBuffer:slot.global_hist_buf offset:0 atIndex:2];
      [enc dispatchThreadgroups:MTLSizeMake(kNumGroupsX, kNumGroupsY, 1)
          threadsPerThreadgroup:MTLSizeMake(kGroupWidth, kGroupHeight, 1)];

      // Barrier between Pass 1 writes and Pass 2 reads within the same compute encoder
      [enc memoryBarrierWithScope:MTLBarrierScopeBuffers];

      // Pass 2: single 256-thread group reduces 144 group scalars + copies & clears 256-bin histogram
      [enc setComputePipelineState:impl_->pass2_pso];
      [enc setBytes:&params length:sizeof(params) atIndex:0];
      [enc setBuffer:slot.group_buf offset:0 atIndex:1];
      [enc setBuffer:slot.global_hist_buf offset:0 atIndex:2];
      [enc setBuffer:slot.output_buf offset:0 atIndex:3];
      [enc dispatchThreadgroups:MTLSizeMake(1, 1, 1)
          threadsPerThreadgroup:MTLSizeMake(256, 1, 1)];
      [enc endEncoding];

      slot.sequence = impl_->next_sequence++;
      if (wait_for_current) {
        [cmd_buf commit];
        [cmd_buf waitUntilCompleted];
        CFRelease(cv_y_tex);
        CFRelease(cv_uv_tex);
        slot.completion->succeeded.store(
          cmd_buf.status == MTLCommandBufferStatusCompleted,
          std::memory_order_release
        );
        impl_->harvest_slot(slot);
        ++impl_->next_submit;
      } else {
        [slot.last_cmd_buf release];
        slot.last_cmd_buf = [cmd_buf retain];
        slot.completion->succeeded.store(false, std::memory_order_relaxed);
        slot.completion->state.store(slot_completion_t::kPending, std::memory_order_release);

        // Keep CVMetalTextureRefs alive until GPU finishes reading the IOSurface.
        std::shared_ptr<slot_completion_t> completion = slot.completion;
        [cmd_buf addCompletedHandler:^(id<MTLCommandBuffer> completed_buf) {
          CFRelease(cv_y_tex);
          CFRelease(cv_uv_tex);
          completion->succeeded.store(
            completed_buf.status == MTLCommandBufferStatusCompleted,
            std::memory_order_release
          );
          completion->state.store(slot_completion_t::kReady, std::memory_order_release);
        }];

        [cmd_buf commit];
        ++impl_->next_submit;
      }

      CVMetalTextureCacheFlush(impl_->texture_cache, 0);
      return impl_->last_stats;
    }
  }

  void hdr_luminance_analyzer_t::reset() {
    if (!impl_) {
      return;
    }
    for (auto &slot : impl_->ring) {
      if (slot.last_cmd_buf) {
        [slot.last_cmd_buf waitUntilCompleted];
        [slot.last_cmd_buf release];
        slot.last_cmd_buf = nil;
      }
      // Allocate a fresh completion token so any still-unwinding async handler
      // from a previous command buffer can never race with subsequent slot reuse.
      slot.completion = std::make_shared<slot_completion_t>();
      slot.sequence = 0;
    }
    impl_->next_submit = 0;
    impl_->last_harvested_sequence = 0;
    impl_->last_stats.reset();
    if (impl_->texture_cache) {
      CVMetalTextureCacheFlush(impl_->texture_cache, 0);
    }
  }

}  // namespace video::macos_hdr
