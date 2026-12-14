/**
 * @file src/platform/macos/sc_capture.h
 * @brief Declarations for ScreenCaptureKit-based capture on macOS 12.3+.
 * @details This implementation captures both video AND system audio using ScreenCaptureKit.
 */
#pragma once

#import <AppKit/AppKit.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#import <CoreMedia/CoreMedia.h>

API_AVAILABLE(macos(12.3))
@interface SCCapture : NSObject <SCStreamDelegate, SCStreamOutput>

#define kMaxDisplays 32

@property (nonatomic, assign) CGDirectDisplayID displayID;
@property (nonatomic, assign) int frameRate;
@property (nonatomic, assign) OSType pixelFormat;

/// The dynamic range to capture, held as the raw `SCCaptureDynamicRange` values ScreenCaptureKit
/// defines: 0 is SDR, 1 is the local-display HDR picture and 2 is the canonical Rec.2100 picture. Raw
/// numbers keep this header compiling on deployment targets that predate the enum, and
/// `platf::macos_hdr::capture_dynamic_range_e` names the same three modes. A freshly allocated capture
/// object asks for 0, which is the behaviour this platform has always had.
@property (nonatomic, assign) NSInteger captureDynamicRange;

/// The color space captured frames are tagged with, normally `kCGColorSpaceITUR_2100_PQ`, and nil when
/// no color space is to be set. The dynamic range above is not enough by itself: without an explicit
/// Rec.2100 color space ScreenCaptureKit returns frames tagged with the display's SDR ICC profile,
/// which is a silent failure rather than an error. This is set once while the capture object is being
/// created and never changes, so the capture path reads it without the state lock.
@property (nonatomic, copy) NSString *hdrColorSpaceName;

/// Optional YCbCr conversion matrix for SDR 4:2:0 capture (`420v`/`420f`), e.g.
/// `kCGDisplayStreamYCbCrMatrix_ITU_R_709_2` or `kCGDisplayStreamYCbCrMatrix_ITU_R_601_4`.
/// Ignored when capturing HDR or non-4:2:0 pixel formats.
@property (nonatomic, copy) NSString *sdrColorMatrix;

/// Optional CGColorSpace name for SDR capture (e.g. `kCGColorSpaceSRGB`) so wide-gamut displays
/// convert to standard sRGB/Rec.709 gamut on the GPU instead of attaching display ICC profiles.
/// Ignored when capturing HDR.
@property (nonatomic, copy) NSString *sdrColorSpaceName;
@property (nonatomic, assign) int frameWidth;
@property (nonatomic, assign) int frameHeight;
@property (nonatomic, assign) int sourceWidth;
@property (nonatomic, assign) int sourceHeight;
@property (nonatomic, assign) BOOL captureAudio;
@property (nonatomic, assign) BOOL showsCursor;

@property (nonatomic, strong) SCStream *stream;
@property (nonatomic, strong) SCShareableContent *shareableContent;
@property (nonatomic, strong) dispatch_queue_t videoQueue;
@property (nonatomic, strong) dispatch_queue_t audioQueue;

typedef bool (^VideoFrameCallbackBlock)(CMSampleBufferRef);
typedef void (^AudioSampleCallbackBlock)(CMSampleBufferRef);

@property (nonatomic, copy) VideoFrameCallbackBlock videoCallback;
@property (nonatomic, copy) AudioSampleCallbackBlock audioCallback;
@property (nonatomic, strong) dispatch_semaphore_t captureSignal;
@property (nonatomic, assign) BOOL stopping;

+ (NSArray<NSDictionary *> *)displayNames;
+ (NSString *)getDisplayName:(CGDirectDisplayID)displayID;
+ (BOOL)isAvailable;

- (instancetype)initWithDisplay:(CGDirectDisplayID)displayID
                      frameRate:(int)frameRate
                   captureAudio:(BOOL)captureAudio;

- (void)setFrameWidth:(int)frameWidth frameHeight:(int)frameHeight;

/// Number of ScreenCaptureKit deliveries that carried no image and were not forwarded downstream.
- (NSUInteger)idleSampleBuffersSkipped;
/// Granular ScreenCaptureKit skip breakdown: status==Idle, other non-Complete status, null pixelBuffer on Complete, and fractional-pacer drops.
- (void)getSkipStatsIdle:(NSUInteger *)idleCount
             otherStatus:(NSUInteger *)otherStatusCount
                  nullPb:(NSUInteger *)nullPbCount
                   paced:(NSUInteger *)pacedCount
         lastOtherStatus:(NSInteger *)lastOtherStatus;
/// Human-readable summary of the active SCStreamConfiguration (for sunshine.log).
- (NSString *)lastCaptureConfigSummary;
- (dispatch_semaphore_t)captureVideo:(VideoFrameCallbackBlock)videoCallback
                         audioCallback:(AudioSampleCallbackBlock)audioCallback;
- (void)stopCapture;
- (void)updateShowsCursor:(BOOL)showsCursor;

@end

#ifdef __cplusplus
extern "C" {
#endif
void macos_wake_display(void);
bool macos_wait_for_display_in_sck(uint32_t display_id, int timeout_ms);
#ifdef __cplusplus
}
#endif
