/**
 * @file src/platform/macos/vd_helper.m
 * @brief Helper process to create and hold a CGVirtualDisplay.
 *
 * Spawned by Sunshine to create virtual displays in a clean process context.
 * Usage: vd_helper <stream_width> <stream_height> <fps> <logical_width>
 *                    <logical_height> <backing_width> <backing_height> <product_id> [hdr:0|1]
 * Outputs: "<displayID> <potentialEDR>" on stdout (or "0" on failure)
 * Stays alive holding the display until SIGTERM is received.
 *
 * CGVirtualDisplay creates the display object, then we:
 *   1. SLSConfigureDisplayEnabled activates it in WindowServer's display list
 *   2. CGConfigureDisplayMirrorOfDisplay(kCGNullDirectDisplay) forces extend mode
 *      (macOS may auto-mirror new displays, hiding them from CGGetActiveDisplayList)
 * Compiled with ARC (-fobjc-arc).
 */
#import <Foundation/Foundation.h>
#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#include <signal.h>
#include <math.h>
#include <string.h>
#include <unistd.h>
#include "virtual_display_identity.h"

// Private CGVirtualDisplay API interface declarations (macOS 14+)
@interface CGVirtualDisplayMode : NSObject
- (instancetype)initWithWidth:(unsigned int)width height:(unsigned int)height refreshRate:(double)refreshRate;
- (instancetype)initWithWidth:(unsigned int)width
                       height:(unsigned int)height
                  refreshRate:(double)refreshRate
             transferFunction:(unsigned int)transferFunction;
@end

@interface CGVirtualDisplaySettings : NSObject
@property (nonatomic) unsigned int hiDPI;
@property (nonatomic) BOOL isReference;
@property (retain, nonatomic) NSArray *modes;
@end

@interface CGVirtualDisplayDescriptor : NSObject
@property (retain, nonatomic) NSString *name;
@property (nonatomic) unsigned int vendorID;
@property (nonatomic) unsigned int productID;
@property (nonatomic) unsigned int serialNum;
@property (nonatomic) unsigned int maxPixelsWide;
@property (nonatomic) unsigned int maxPixelsHigh;
@property (nonatomic) CGSize sizeInMillimeters;
@property (nonatomic) CGPoint whitePoint;
@property (nonatomic) CGPoint redPrimary;
@property (nonatomic) CGPoint greenPrimary;
@property (nonatomic) CGPoint bluePrimary;
@property (retain, nonatomic) dispatch_queue_t queue;
@property (copy, nonatomic) void (^terminationHandler)(id, id);
- (void)setDispatchQueue:(dispatch_queue_t)queue;
@end

@interface CGVirtualDisplay : NSObject
@property (readonly, nonatomic) unsigned int displayID;
- (instancetype)initWithDescriptor:(CGVirtualDisplayDescriptor *)descriptor;
- (BOOL)applySettings:(CGVirtualDisplaySettings *)settings;
@end

// SkyLight private C functions for display configuration (linked directly)
extern CGError SLSBeginDisplayConfiguration(CGDisplayConfigRef *);
extern CGError SLSConfigureDisplayEnabled(CGDisplayConfigRef, CGDirectDisplayID, bool);
extern CGError SLSConfigureDisplayOrigin(CGDisplayConfigRef, CGDirectDisplayID, int32_t, int32_t);
extern CGError SLSCompleteDisplayConfiguration(CGDisplayConfigRef, CGConfigureOption, uint32_t);

// Static storage to keep objects alive (ARC retains static references)
static CGVirtualDisplay *keepAlive = nil;
static CGVirtualDisplayDescriptor *keepDesc = nil;
static BOOL currentHidpi = NO;
static BOOL currentHDR = NO;
static dispatch_source_t stdin_src = nil;
static dispatch_queue_t ctrl_queue = nil;

static volatile sig_atomic_t shouldExit = 0;

static BOOL handleInPlaceResize(int logicalWidth, int logicalHeight,
                                int backingWidth, int backingHeight,
                                int fps, BOOL hidpi, BOOL hdr);
static CGDisplayModeRef copyMatchingDisplayMode(CGDirectDisplayID displayID,
                                                int expectedLogicalWidth, int expectedLogicalHeight,
                                                int expectedPixelWidth, int expectedPixelHeight,
                                                int expectedFPS);

static double vdStartUptime = 0.0;
static long long vdElapsedMs(void) {
  if (vdStartUptime <= 0.0) {
    return 0;
  }
  return (long long)llround(([[NSProcessInfo processInfo] systemUptime] - vdStartUptime) * 1000.0);
}

// Stable display identity for ColorSync / WindowServer persistence.
// Full contract lives in virtual_display_identity.h — read it before touching
// any line that sets vendorID / productID / serialNum.
//
// Short version: macOS keys the persistent virtual-display identity by
// (vendorID, productID, serialNum) and writes one ICC profile plus one
// Device.mntr.* ColorSync entry per identity. A serialNum that varies per
// creation (arc4random(), PID, timestamps, connection counters, session IDs)
// makes EVERY connection look like a brand-new physical monitor, so profiles
// and cache entries grow without bound and ColorSync queries
// (ColorSyncXPCProfileCacheQuery, ColorSyncDeviceRegistryCopyInfo,
// ColorSyncXPCDeviceRegistryCopyAnyUserInfo) stall Activity Monitor,
// System Settings > Displays, and BetterDisplay until the cache is deleted.
//
// Therefore serialNum MUST stay a fixed constant per logical slot
// (lumen_vd_serial_for_slot(LUMEN_VD_PRIMARY_SLOT) == 0x4C554E01 today).
// productID stays deterministic per geometry (see virtual_display_geometry.cpp):
// native 1x keeps legacy 0x5678, HiDPI gets a stable geometry hash, so the
// same client resolution reuses the same device while different geometries
// get isolated mode preferences. Same (vendor, product, serial) => same
// macOS device. CGDirectDisplayID is a volatile runtime handle and is NOT
// identity — never persist it, never compare it across connections.
//
// Lumen manages a single virtual display today, so the primary slot is the
// only one used. If concurrent virtual displays are ever added, give each
// stable logical slot its own stable serial via lumen_vd_serial_for_slot()
// (slot 1 -> 0x4C554E02, slot 2 -> 0x4C554E03, ...). Do NOT invent per-launch
// randomness to "avoid collisions".
static void logDisplayIdentity(const char *stage, CGVirtualDisplayDescriptor *desc,
                               int maxWidth, int maxHeight) {
  fprintf(stderr,
          "[vd_helper] Identity %s: name=\"%s\" vendor=0x%04X (%u) product=0x%08X (%u) serial=0x%08X (%u) "
          "maxPixels=%dx%d sizeMM=%.0fx%.0f\n",
          stage, [desc.name UTF8String], desc.vendorID, desc.vendorID,
          desc.productID, desc.productID, desc.serialNum, desc.serialNum,
          maxWidth, maxHeight, desc.sizeInMillimeters.width, desc.sizeInMillimeters.height);
}

static void logLiveDisplayIdentity(uint32_t displayID) {
  // CGDisplayVendorNumber/ModelNumber/SerialNumber reflect what WindowServer
  // and ColorSync actually use as the persistent device key. They must be
  // identical across connections for the same logical display.
  uint32_t liveVendor = CGDisplayVendorNumber(displayID);
  uint32_t liveProduct = CGDisplayModelNumber(displayID);
  uint32_t liveSerial = CGDisplaySerialNumber(displayID);
  fprintf(stderr,
          "[vd_helper] Identity live: displayID=%u vendor=0x%04X (%u) product=0x%08X (%u) serial=0x%08X (%u)\n",
          displayID, liveVendor, liveVendor, liveProduct, liveProduct, liveSerial, liveSerial);
}

static unsigned int roundToEven(double value) {
  unsigned int rounded = (unsigned int)floor(value / 2.0 + 0.5) * 2;
  return rounded < 2 ? 2 : rounded;
}

static void setupShutdownHandlers(void) {
  // ARC 下事件源必须保持强引用，确保函数返回后仍能处理信号和父进程退出。
  // Ignore standard signal termination so GCD sources can process them cleanly
  signal(SIGTERM, SIG_IGN);
  signal(SIGINT, SIG_IGN);
  signal(SIGHUP, SIG_IGN);

  dispatch_queue_t queue = dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_HIGH, 0);

  void (^handleShutdown)(const char *) = ^(const char *reason) {
    if (!shouldExit) {
      fprintf(stderr, "[vd_helper] Shutting down (%s)\n", reason);
      shouldExit = 1;
      CFRunLoopRef mainLoop = CFRunLoopGetMain();
      if (mainLoop) {
        CFRunLoopStop(mainLoop);
        CFRunLoopWakeUp(mainLoop);
      }
      // Safety fallback: force exit after 1.5s if main thread is blocked
      dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(1.5 * NSEC_PER_SEC)), queue, ^{
        fprintf(stderr, "[vd_helper] Forced exit timeout reached\n");
        _exit(0);
      });
    }
  };

  static dispatch_source_t sigterm_src;
  sigterm_src = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, SIGTERM, 0, queue);
  if (sigterm_src) {
    dispatch_source_set_event_handler(sigterm_src, ^{
      handleShutdown("SIGTERM");
    });
    dispatch_resume(sigterm_src);
  }

  static dispatch_source_t sigint_src;
  sigint_src = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, SIGINT, 0, queue);
  if (sigint_src) {
    dispatch_source_set_event_handler(sigint_src, ^{
      handleShutdown("SIGINT");
    });
    dispatch_resume(sigint_src);
  }

  static dispatch_source_t sighup_src;
  sighup_src = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, SIGHUP, 0, queue);
  if (sighup_src) {
    dispatch_source_set_event_handler(sighup_src, ^{
      handleShutdown("SIGHUP");
    });
    dispatch_resume(sighup_src);
  }

  // Prepare stdin command/EOF source; resumed in main() only after initial display creation succeeds
  // so handleInPlaceResize never races with initial setup on keepAlive/keepDesc.
  ctrl_queue = dispatch_queue_create("com.lumen.vd_helper.ctrl", DISPATCH_QUEUE_SERIAL);
  static char cmd_buf[512];
  static size_t cmd_len = 0;
  static BOOL cmd_overflow = NO;
  stdin_src = dispatch_source_create(DISPATCH_SOURCE_TYPE_READ, STDIN_FILENO, 0, ctrl_queue);
  if (stdin_src) {
    dispatch_source_set_event_handler(stdin_src, ^{
      char chunk[256];
      ssize_t n = read(STDIN_FILENO, chunk, sizeof(chunk));
      if (n <= 0) {
        handleShutdown("stdin EOF / parent closed pipe");
        return;
      }
      for (ssize_t i = 0; i < n; ++i) {
        char ch = chunk[i];
        if (ch == '\n') {
          cmd_buf[cmd_len] = '\0';
          if (cmd_overflow) {
            fprintf(stderr, "[vd_helper] Control command exceeded buffer limit\n");
            fprintf(stdout, "ERR\n");
            fflush(stdout);
          } else if (cmd_len > 0) {
            int logW = 0, logH = 0, backW = 0, backH = 0, reqFps = 0, reqHidpi = 0, reqHdr = 0;
            if (sscanf(cmd_buf, "RESIZE %d %d %d %d %d %d %d",
                       &logW, &logH, &backW, &backH, &reqFps, &reqHidpi, &reqHdr) == 7) {
              BOOL resized = handleInPlaceResize(logW, logH, backW, backH, reqFps, reqHidpi != 0, reqHdr != 0);
              if (resized && keepAlive && keepAlive.displayID != 0) {
                fprintf(stdout, "OK %u\n", keepAlive.displayID);
              } else {
                fprintf(stdout, "ERR\n");
              }
            } else {
              fprintf(stderr, "[vd_helper] Malformed control command: %s\n", cmd_buf);
              fprintf(stdout, "ERR\n");
            }
            fflush(stdout);
          }
          cmd_len = 0;
          cmd_overflow = NO;
        } else if (ch != '\r') {
          if (cmd_len + 1 < sizeof(cmd_buf)) {
            cmd_buf[cmd_len++] = ch;
          } else {
            cmd_overflow = YES;
          }
        }
      }
    });
  }
}

static BOOL checkDisplayInList(uint32_t targetID, uint32_t *outCount) {
  CGDirectDisplayID activeDisplays[32];
  uint32_t displayCount = 0;
  if (CGGetActiveDisplayList(32, activeDisplays, &displayCount) == kCGErrorSuccess) {
    if (outCount) *outCount = displayCount;
    for (uint32_t i = 0; i < displayCount; i++) {
      if (activeDisplays[i] == targetID) return YES;
    }
  }
  return NO;
}

/**
 * Force the virtual display into "extend" mode (not mirrored).
 * macOS may auto-mirror new displays, which hides them from CGGetActiveDisplayList.
 * This un-mirrors the display and positions it to the right of the main display.
 */
static void forceExtendMode(CGDirectDisplayID virtualID) {
  CGDirectDisplayID mainDisplay = CGMainDisplayID();

  // Check if main display is now mirroring our virtual display
  CGDirectDisplayID mainMirrorTarget = CGDisplayMirrorsDisplay(mainDisplay);
  if (mainMirrorTarget == virtualID) {
    fprintf(stderr, "[vd_helper] Main display is mirroring us (%u), un-mirroring main\n", virtualID);
    CGDisplayConfigRef config = NULL;
    CGBeginDisplayConfiguration(&config);
    if (config) {
      CGConfigureDisplayMirrorOfDisplay(config, mainMirrorTarget, kCGNullDirectDisplay);
      CGCompleteDisplayConfiguration(config, kCGConfigureForAppOnly);
    }
  }

  // Check if our display is in a mirror set
  if (CGDisplayIsInMirrorSet(virtualID)) {
    fprintf(stderr, "[vd_helper] Display %u is in mirror set, un-mirroring\n", virtualID);
    CGDisplayConfigRef config = NULL;
    CGBeginDisplayConfiguration(&config);
    if (config) {
      CGConfigureDisplayMirrorOfDisplay(config, virtualID, kCGNullDirectDisplay);
      CGCompleteDisplayConfiguration(config, kCGConfigureForAppOnly);
    }
  }

  // Also check if virtual display is mirroring main
  CGDirectDisplayID virtualMirrorTarget = CGDisplayMirrorsDisplay(virtualID);
  if (virtualMirrorTarget != 0) {
    fprintf(stderr, "[vd_helper] Display %u mirrors %u, un-mirroring\n", virtualID, virtualMirrorTarget);
    CGDisplayConfigRef config = NULL;
    CGBeginDisplayConfiguration(&config);
    if (config) {
      CGConfigureDisplayMirrorOfDisplay(config, virtualID, kCGNullDirectDisplay);
      CGCompleteDisplayConfiguration(config, kCGConfigureForAppOnly);
    }
  }

  // Position it to the right of main display
  {
    CGDisplayConfigRef config = NULL;
    CGBeginDisplayConfiguration(&config);
    if (config) {
      CGRect mainBounds = CGDisplayBounds(mainDisplay);
      int32_t originX = (int32_t)llround(mainBounds.origin.x + mainBounds.size.width);
      int32_t originY = (int32_t)llround(mainBounds.origin.y);
      CGConfigureDisplayOrigin(config, virtualID, originX, originY);
      CGCompleteDisplayConfiguration(config, kCGConfigureForAppOnly);
    }
  }

  // If the virtual display became the main display, restore the original
  CGDirectDisplayID newMain = CGMainDisplayID();
  if (newMain == virtualID && newMain != mainDisplay) {
    fprintf(stderr, "[vd_helper] Virtual display became main, restoring original main %u\n", mainDisplay);
    CGDisplayConfigRef config = NULL;
    CGBeginDisplayConfiguration(&config);
    if (config) {
      CGRect mainBounds = CGDisplayBounds(mainDisplay);
      CGConfigureDisplayOrigin(config, mainDisplay, (int32_t)llround(mainBounds.origin.x), (int32_t)llround(mainBounds.origin.y));
      CGCompleteDisplayConfiguration(config, kCGConfigureForAppOnly);
    }
  }
}

static CGVirtualDisplay *createDisplay(CGVirtualDisplayDescriptor *desc, CGVirtualDisplaySettings *settings) {
  CGVirtualDisplay *display = [[CGVirtualDisplay alloc] initWithDescriptor:desc];
  if (!display) {
    fprintf(stderr, "[vd_helper] initWithDescriptor returned nil (trying background thread)\n");
    __block CGVirtualDisplay *bgDisplay = nil;
    dispatch_semaphore_t sem = dispatch_semaphore_create(0);
    dispatch_async(dispatch_get_global_queue(0, 0), ^{
      bgDisplay = [[CGVirtualDisplay alloc] initWithDescriptor:desc];
      if (bgDisplay && ![bgDisplay applySettings:settings]) {
        bgDisplay = nil;
      }
      dispatch_semaphore_signal(sem);
    });
    dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 5LL * NSEC_PER_SEC));
    display = bgDisplay;
  } else if (![display applySettings:settings]) {
    fprintf(stderr, "[vd_helper] applySettings returned failure\n");
    display = nil;
  }
  return display;
}

static void deactivateDisplay(CGDirectDisplayID displayID) {
  CGDisplayConfigRef config = NULL;
  if (SLSBeginDisplayConfiguration(&config) == kCGErrorSuccess && config) {
    SLSConfigureDisplayEnabled(config, displayID, false);
    SLSCompleteDisplayConfiguration(config, kCGConfigureForSession, 0);
  }
}

static BOOL validateDisplay(CGDirectDisplayID displayID, int expectedLogicalWidth, int expectedLogicalHeight,
                            int expectedPixelWidth, int expectedPixelHeight, int expectedFPS, BOOL hidpi,
                            BOOL logDetails) {
  CGDisplayModeRef mode = CGDisplayCopyDisplayMode(displayID);
  if (!mode) {
    if (logDetails) {
      fprintf(stderr, "[vd_helper] Virtual display actual: no current display mode\n");
    }
    return NO;
  }

  const size_t logicalWidth = CGDisplayModeGetWidth(mode);
  const size_t logicalHeight = CGDisplayModeGetHeight(mode);
  const size_t pixelWidth = CGDisplayModeGetPixelWidth(mode);
  const size_t pixelHeight = CGDisplayModeGetPixelHeight(mode);
  const double refresh = CGDisplayModeGetRefreshRate(mode);
  const size_t pixelsWide = CGDisplayPixelsWide(displayID);
  const size_t pixelsHigh = CGDisplayPixelsHigh(displayID);
  if (logDetails) {
    fprintf(stderr, "[vd_helper] Virtual display actual: logical=%zux%zu pixel=%zux%zu CGDisplayPixels=%zux%zu refresh=%.3f hidpi=%s\n",
            logicalWidth, logicalHeight, pixelWidth, pixelHeight, pixelsWide, pixelsHigh, refresh, hidpi ? "yes" : "no");
  }
  CFRelease(mode);

  // On macOS 26, CGDisplayPixelsWide/High report the logical drawable size
  // for a HiDPI virtual display even though the current mode correctly
  // reports the 2x backing size. The mode's pixel dimensions are therefore
  // authoritative; keep CGDisplayPixels in the diagnostic log above.
  const BOOL modeDimensionsMatch = logicalWidth == (size_t)expectedLogicalWidth &&
                                   logicalHeight == (size_t)expectedLogicalHeight &&
                                   pixelWidth == (size_t)expectedPixelWidth &&
                                   pixelHeight == (size_t)expectedPixelHeight;
  const BOOL displayPixelsMatch = pixelsWide == (size_t)expectedPixelWidth &&
                                  pixelsHigh == (size_t)expectedPixelHeight;
  if (logDetails && !displayPixelsMatch && !(hidpi && pixelsWide == (size_t)expectedLogicalWidth &&
                                             pixelsHigh == (size_t)expectedLogicalHeight)) {
    fprintf(stderr, "[vd_helper] CGDisplayPixels dimensions are neither logical nor backing size\n");
  }
  const BOOL dimensionsMatch = modeDimensionsMatch && (hidpi || displayPixelsMatch);
  const BOOL refreshMatches = refresh <= 0.0 || fabs(refresh - expectedFPS) < 0.5;
  if (!dimensionsMatch || !refreshMatches) {
    if (logDetails) {
      fprintf(stderr, "[vd_helper] Virtual display mode validation failed: requested logical=%dx%d pixel=%dx%d refresh=%d\n",
              expectedLogicalWidth, expectedLogicalHeight, expectedPixelWidth, expectedPixelHeight, expectedFPS);
    }
    return NO;
  }
  return hidpi ? (pixelWidth != logicalWidth) : (pixelWidth == logicalWidth);
}

static BOOL waitForDisplayValidation(CGDirectDisplayID displayID, int expectedLogicalWidth, int expectedLogicalHeight,
                                     int expectedPixelWidth, int expectedPixelHeight, int expectedFPS, BOOL hidpi,
                                     int minSettleMs, int maxWaitMs, BOOL checkMirror) {
  int elapsedMs = 0;
  int unmirrorSettleRemainingMs = 0;
  int unmirrorAttempts = 0;
  const int stepMs = 25;

  while (elapsedMs < maxWaitMs) {
    usleep((useconds_t)stepMs * 1000u);
    elapsedMs += stepMs;
    if (unmirrorSettleRemainingMs > 0) {
      unmirrorSettleRemainingMs = (unmirrorSettleRemainingMs > stepMs) ? (unmirrorSettleRemainingMs - stepMs) : 0;
    }

    BOOL mirrored = NO;
    if (checkMirror && (CGDisplayIsInMirrorSet(displayID) || CGDisplayMirrorsDisplay(displayID) != 0)) {
      mirrored = YES;
      if (unmirrorAttempts < 2 && unmirrorSettleRemainingMs == 0) {
        fprintf(stderr, "[vd_helper +%lldms] Mirror detected at %dms, forcing extend mode\n", vdElapsedMs(), elapsedMs);
        forceExtendMode(displayID);
        unmirrorAttempts++;
        unmirrorSettleRemainingMs = 150;
        continue;
      }
    }

    if (elapsedMs < minSettleMs || unmirrorSettleRemainingMs > 0 || mirrored) {
      continue;
    }

    if (checkDisplayInList(displayID, NULL)) {
      if (validateDisplay(displayID, expectedLogicalWidth, expectedLogicalHeight,
                          expectedPixelWidth, expectedPixelHeight, expectedFPS, hidpi, NO)) {
        return validateDisplay(displayID, expectedLogicalWidth, expectedLogicalHeight,
                               expectedPixelWidth, expectedPixelHeight, expectedFPS, hidpi, YES);
      }

      // On macOS versions that initialize a HiDPI virtual display in its LoDPI twin
      // (logical == backing) even when HiDPI was requested in settings, break out as soon
      // as WindowServer has synthesized the target HiDPI mode so tryLegacyModeSelection()
      // can switch immediately instead of burning the remaining 1000ms wait budget.
      if (hidpi) {
        CGDisplayModeRef cur = CGDisplayCopyDisplayMode(displayID);
        BOOL inLodpiTwin = NO;
        if (cur) {
          inLodpiTwin = (CGDisplayModeGetWidth(cur) == (size_t)expectedPixelWidth &&
                         CGDisplayModeGetHeight(cur) == (size_t)expectedPixelHeight &&
                         CGDisplayModeGetPixelWidth(cur) == (size_t)expectedPixelWidth &&
                         CGDisplayModeGetPixelHeight(cur) == (size_t)expectedPixelHeight);
          CFRelease(cur);
        }
        if (inLodpiTwin) {
          CGDisplayModeRef synthesized = copyMatchingDisplayMode(
            displayID, expectedLogicalWidth, expectedLogicalHeight,
            expectedPixelWidth, expectedPixelHeight, expectedFPS
          );
          if (synthesized) {
            CFRelease(synthesized);
            fprintf(stderr, "[vd_helper +%lldms] Display active in LoDPI twin with HiDPI mode ready; switching early\n",
                    vdElapsedMs());
            return NO;
          }
        }
      }
    }
  }

  return validateDisplay(displayID, expectedLogicalWidth, expectedLogicalHeight,
                         expectedPixelWidth, expectedPixelHeight, expectedFPS, hidpi, YES);
}

// Compatibility fallback for WindowServer versions that create a HiDPI
// display in its LoDPI twin even when the preferred entry was supplied in
// the settings array. Retries across both direct and transactional CG display
// configuration so cold-boot / post-wake WindowServer delays do not prematurely
// downgrade a requested HiDPI session to 1x SDR.
static CGDisplayModeRef copyMatchingDisplayMode(CGDirectDisplayID displayID,
                                                int expectedLogicalWidth, int expectedLogicalHeight,
                                                int expectedPixelWidth, int expectedPixelHeight,
                                                int expectedFPS) {
  NSDictionary *opts = @{(NSString *)kCGDisplayShowDuplicateLowResolutionModes: @YES};
  CFArrayRef allModes = CGDisplayCopyAllDisplayModes(displayID, (CFDictionaryRef)opts);
  if (!allModes) return NULL;

  CGDisplayModeRef best = NULL;
  for (CFIndex i = 0; i < CFArrayGetCount(allModes); ++i) {
    CGDisplayModeRef mode = (CGDisplayModeRef)CFArrayGetValueAtIndex(allModes, i);
    if (CGDisplayModeGetWidth(mode) == (size_t)expectedLogicalWidth &&
        CGDisplayModeGetHeight(mode) == (size_t)expectedLogicalHeight &&
        CGDisplayModeGetPixelWidth(mode) == (size_t)expectedPixelWidth &&
        CGDisplayModeGetPixelHeight(mode) == (size_t)expectedPixelHeight) {
      const double rate = CGDisplayModeGetRefreshRate(mode);
      if (!best) {
        best = (CGDisplayModeRef)CFRetain(mode);
      }
      if (expectedFPS <= 0 || rate <= 0.0 || fabs(rate - (double)expectedFPS) <= 1.5) {
        if (best != mode) {
          CFRelease(best);
          best = (CGDisplayModeRef)CFRetain(mode);
        }
        break;
      }
    }
  }
  CFRelease(allModes);
  return best;
}

static BOOL waitForModeMatch(CGDirectDisplayID displayID,
                             int expectedLogicalWidth, int expectedLogicalHeight,
                             int expectedPixelWidth, int expectedPixelHeight,
                             int maxWaitMs) {
  for (int waitedMs = 0; waitedMs <= maxWaitMs; waitedMs += 25) {
    CGDisplayModeRef cur = CGDisplayCopyDisplayMode(displayID);
    if (cur) {
      const BOOL matched =
        CGDisplayModeGetWidth(cur) == (size_t)expectedLogicalWidth &&
        CGDisplayModeGetHeight(cur) == (size_t)expectedLogicalHeight &&
        CGDisplayModeGetPixelWidth(cur) == (size_t)expectedPixelWidth &&
        CGDisplayModeGetPixelHeight(cur) == (size_t)expectedPixelHeight;
      CFRelease(cur);
      if (matched) {
        return YES;
      }
    }
    if (waitedMs >= maxWaitMs) {
      break;
    }
    usleep(25000);
  }
  return NO;
}

static BOOL tryLegacyModeSelection(CGDirectDisplayID displayID,
                                   int expectedLogicalWidth, int expectedLogicalHeight,
                                   int expectedPixelWidth, int expectedPixelHeight,
                                   int expectedFPS) {
  for (int attempt = 1; attempt <= 3; ++attempt) {
    CGDisplayModeRef wanted = copyMatchingDisplayMode(
      displayID, expectedLogicalWidth, expectedLogicalHeight,
      expectedPixelWidth, expectedPixelHeight, expectedFPS
    );
    if (!wanted) {
      usleep(150000);
      continue;
    }

    CGError modeErr = kCGErrorFailure;
    if (attempt == 2) {
      CGDisplayConfigRef cfg = NULL;
      modeErr = CGBeginDisplayConfiguration(&cfg);
      if (modeErr == kCGErrorSuccess && cfg) {
        modeErr = CGConfigureDisplayWithDisplayMode(cfg, displayID, wanted, NULL);
        if (modeErr == kCGErrorSuccess) {
          modeErr = CGCompleteDisplayConfiguration(cfg, kCGConfigureForSession);
        } else {
          CGCancelDisplayConfiguration(cfg);
        }
      }
      fprintf(stderr, "[vd_helper] HiDPI transactional mode switch (attempt %d): %d\n", attempt, modeErr);
    } else {
      modeErr = CGDisplaySetDisplayMode(displayID, wanted, NULL);
      fprintf(stderr, "[vd_helper] HiDPI compatibility mode switch (attempt %d): %d\n", attempt, modeErr);
    }
    CFRelease(wanted);

    if (waitForModeMatch(displayID, expectedLogicalWidth, expectedLogicalHeight,
                         expectedPixelWidth, expectedPixelHeight, 800)) {
      return YES;
    }
  }
  return NO;
}

static id makeDisplayMode(Class modeClass, unsigned int width, unsigned int height, double fps, BOOL hdr) {
  if (hdr && [modeClass instancesRespondToSelector:@selector(initWithWidth:height:refreshRate:transferFunction:)]) {
    // SkyLight virtualDisplayApplyWithDictionary maps transferFunction=1 to Depth=12, Colorimetry=16, EOTF=2 (ST 2084 PQ).
    // Note: this replaces SDR color modes on the virtual display, so it MUST ONLY be used when hdr == YES.
    return [[modeClass alloc] initWithWidth:width height:height refreshRate:fps transferFunction:1];
  }
  return [[modeClass alloc] initWithWidth:width height:height refreshRate:fps];
}

static CGVirtualDisplaySettings *makeSettings(int logicalWidth, int logicalHeight,
                                              int backingWidth, int backingHeight,
                                              int maxPixelsWidth, int maxPixelsHeight,
                                              int fps, BOOL hidpi, BOOL hdr) {
  CGVirtualDisplaySettings *settings = [[CGVirtualDisplaySettings alloc] init];
  settings.hiDPI = hidpi ? 1 : 0;
  if (hdr && [settings respondsToSelector:@selector(setIsReference:)]) {
    // Reference mode unlocks full 10x (1000-nit) reference EDR headroom instead of 5x (500-nit).
    settings.isReference = YES;
  }
  Class modeClass = NSClassFromString(@"CGVirtualDisplayMode");
  NSMutableArray *modes = [NSMutableArray array];

  // The desired backing mode is normally first: on macOS 26 this is the
  // preferred mode and programmatic mode changes are unreliable/no-op.
  [modes addObject:makeDisplayMode(modeClass, (unsigned int)backingWidth, (unsigned int)backingHeight, (double)fps, hdr)];
  if (hidpi) {
    // Keep the descriptor's maximum pixel mode in the list as well. On
    // macOS 26 this extra headroom is what makes WindowServer synthesize the
    // first (preferred) mode as a real 2x HiDPI mode instead of accepting it
    // as a raw 1x mode.
    if (maxPixelsWidth != backingWidth || maxPixelsHeight != backingHeight) {
      [modes addObject:makeDisplayMode(modeClass, (unsigned int)maxPixelsWidth, (unsigned int)maxPixelsHeight, (double)fps, hdr)];
    }
    // Keep a rich, geometry-derived list so WindowServer synthesizes the
    // HiDPI variants. This has no resolution whitelist; every entry derives
    // from this session's maximum pixel geometry.
    const double ratios[] = {0.9, 0.8, 0.75, 2.0 / 3.0, 0.5};
    for (size_t i = 0; i < sizeof(ratios) / sizeof(ratios[0]); ++i) {
      unsigned int width = roundToEven(maxPixelsWidth * ratios[i]);
      unsigned int height = roundToEven(maxPixelsHeight * ratios[i]);
      if (width == (unsigned int)backingWidth && height == (unsigned int)backingHeight) continue;
      [modes addObject:makeDisplayMode(modeClass, width, height, (double)fps, hdr)];
    }
    // Explicitly include the logical-size entry. Besides documenting the
    // requested desktop geometry, this is needed for some fractional sizes
    // (for example 854x480) where WindowServer will not synthesize the 2x
    // pair from the generic ratio list alone.
    [modes addObject:makeDisplayMode(modeClass, (unsigned int)logicalWidth, (unsigned int)logicalHeight, (double)fps, hdr)];
  }
  settings.modes = modes;
  return settings;
}

static CGVirtualDisplayDescriptor *makeDescriptor(int maxWidth, int maxHeight, uint32_t productID, BOOL hdr) {
  CGVirtualDisplayDescriptor *desc = [[CGVirtualDisplayDescriptor alloc] init];
  desc.name = @"Sunshine Virtual Display";
  desc.vendorID = LUMEN_VD_VENDOR_ID;
  desc.productID = productID;
  // Stable serial — see the identity contract above. Do NOT replace with
  // arc4random()/PID/time or incorporate HDR/depth flags. Lumen owns a single
  // display: primary slot only.
  desc.serialNum = lumen_vd_serial_for_slot(LUMEN_VD_PRIMARY_SLOT);
  desc.maxPixelsWide = (unsigned int)maxWidth;
  desc.maxPixelsHigh = (unsigned int)maxHeight;
  // Fixed 27" monitor physical size is metadata only. It prevents the
  // density validation from rejecting normal 4K/8K virtual framebuffers.
  desc.sizeInMillimeters = CGSizeMake(597, 336);
  desc.whitePoint = CGPointMake(0.3127, 0.3290);
  if (hdr) {
    // Display P3 primaries for wide-gamut HDR/EDR virtual display.
    desc.redPrimary = CGPointMake(0.680, 0.320);
    desc.greenPrimary = CGPointMake(0.265, 0.690);
    desc.bluePrimary = CGPointMake(0.150, 0.060);
  } else {
    // Standard sRGB primaries (untouched SDR path).
    desc.redPrimary = CGPointMake(0.64, 0.33);
    desc.greenPrimary = CGPointMake(0.30, 0.60);
    desc.bluePrimary = CGPointMake(0.15, 0.06);
  }
  [desc setDispatchQueue:dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_HIGH, 0)];
  desc.terminationHandler = ^(id s, id d) {
    fprintf(stderr, "[vd_helper] Virtual display terminated by system\n");
  };
  return desc;
}

static double measurePotentialEDR(CGDirectDisplayID displayID, BOOL expectHDR) {
  double potEDR = 1.0;
  double curEDR = 1.0;
  double refEDR = 0.0;
  BOOL foundScreen = NO;

  // Pump the main runloop briefly so AppKit processes display reconfiguration notifications
  // and populates NSScreen.screens with accurate EDR headroom values.
  for (int attempt = 0; attempt < 15; ++attempt) {
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.1, false);
    for (NSScreen *screen in [NSScreen screens]) {
      NSNumber *num = screen.deviceDescription[@"NSScreenNumber"];
      if (num && num.unsignedIntValue == displayID) {
        foundScreen = YES;
        if (@available(macOS 10.15, *)) {
          potEDR = screen.maximumPotentialExtendedDynamicRangeColorComponentValue;
          curEDR = screen.maximumExtendedDynamicRangeColorComponentValue;
          if (@available(macOS 11.0, *)) {
            refEDR = screen.maximumReferenceExtendedDynamicRangeColorComponentValue;
          }
        }
        break;
      }
    }
    if (foundScreen && (!expectHDR || potEDR > 1.0)) {
      break;
    }
  }

  if (!isfinite(potEDR) || potEDR < 1.0) {
    potEDR = 1.0;
  }
  fprintf(stderr,
          "[vd_helper] Display %u NSScreen=%s expectHDR=%s potEDR=%.2f curEDR=%.2f refEDR=%.2f\n",
          displayID, foundScreen ? "found" : "missing", expectHDR ? "yes" : "no", potEDR, curEDR, refEDR);
  return potEDR;
}

static BOOL tryCreateActivateAndValidate(const char *stage,
                                         int streamWidth, int streamHeight, int fps,
                                         int logicalWidth, int logicalHeight,
                                         int backingWidth, int backingHeight,
                                         uint32_t productID, BOOL hidpi, BOOL hdr,
                                         uint32_t *outDisplayID, double *outPotentialEDR) {
  // For native 1x displays, reserve up to 4K descriptor headroom so in-place applySettings:
  // can dynamically resize up or down without destroying the display. Keep HiDPI descriptors
  // strictly sized to backingWidth x backingHeight so macOS 26 HiDPI mode synthesis stays exact.
  const int maxPixelsWidth = hidpi ? backingWidth : (backingWidth > 3840 ? backingWidth : 3840);
  const int maxPixelsHeight = hidpi ? backingHeight : (backingHeight > 2160 ? backingHeight : 2160);
  CGVirtualDisplayDescriptor *desc = makeDescriptor(maxPixelsWidth, maxPixelsHeight, productID, hdr);
  CGVirtualDisplaySettings *settings = makeSettings(logicalWidth, logicalHeight, backingWidth, backingHeight,
                                                    maxPixelsWidth, maxPixelsHeight, fps, hidpi, hdr);
  logDisplayIdentity(stage, desc, maxPixelsWidth, maxPixelsHeight);
  fprintf(stderr,
          "[vd_helper] Geometry (%s): stream=%dx%d@%d logical=%dx%d backing=%dx%d hidpi=%s hdr=%s modes=%lu\n",
          stage, streamWidth, streamHeight, fps, logicalWidth, logicalHeight,
          backingWidth, backingHeight, hidpi ? "yes" : "no", hdr ? "yes" : "no",
          (unsigned long)[settings.modes count]);

  CGVirtualDisplay *display = createDisplay(desc, settings);
  if (!display || display.displayID == 0) {
    return NO;
  }

  keepAlive = display;
  keepDesc = desc;
  uint32_t resultID = display.displayID;
  fprintf(stderr, "[vd_helper +%lldms] Display %u created (%s), activating...\n", vdElapsedMs(), resultID, stage);
  logLiveDisplayIdentity(resultID);

  CGDisplayConfigRef cgConfig = NULL;
  CGError err = SLSBeginDisplayConfiguration(&cgConfig);
  fprintf(stderr, "[vd_helper +%lldms] SLSBeginDisplayConfiguration: %d\n", vdElapsedMs(), err);
  if (err == kCGErrorSuccess && cgConfig) {
    err = SLSConfigureDisplayEnabled(cgConfig, resultID, true);
    fprintf(stderr, "[vd_helper +%lldms] SLSConfigureDisplayEnabled(%u, true): %d\n", vdElapsedMs(), resultID, err);
    CGDirectDisplayID mainDisplay = CGMainDisplayID();
    CGRect mainBounds = CGDisplayBounds(mainDisplay);
    SLSConfigureDisplayOrigin(cgConfig, resultID,
                              (int32_t)llround(mainBounds.origin.x + mainBounds.size.width),
                              (int32_t)llround(mainBounds.origin.y));
    CGError completeErr = SLSCompleteDisplayConfiguration(cgConfig, kCGConfigureForSession, 0);
    fprintf(stderr, "[vd_helper +%lldms] SLSCompleteDisplayConfiguration: %d\n", vdElapsedMs(), completeErr);
  }

  BOOL valid = waitForDisplayValidation(resultID, logicalWidth, logicalHeight,
                                        backingWidth, backingHeight, fps, hidpi,
                                        100, 1000, YES);
  if (hidpi && !valid) {
    tryLegacyModeSelection(resultID, logicalWidth, logicalHeight, backingWidth, backingHeight, fps);
    valid = validateDisplay(resultID, logicalWidth, logicalHeight, backingWidth, backingHeight, fps, hidpi, YES);
  }
  if (!valid && !hidpi) {
    // Compatibility fallback for older WindowServer versions. Never use
    // this path for HiDPI: macOS 26 ignores/rejects virtual-display mode
    // switching, so HiDPI must be selected during creation.
    NSDictionary *opts = @{(NSString *)kCGDisplayShowDuplicateLowResolutionModes: @YES};
    CFArrayRef allModes = CGDisplayCopyAllDisplayModes(resultID, (CFDictionaryRef)opts);
    if (allModes) {
      for (CFIndex i = 0; i < CFArrayGetCount(allModes); ++i) {
        CGDisplayModeRef mode = (CGDisplayModeRef)CFArrayGetValueAtIndex(allModes, i);
        if (CGDisplayModeGetWidth(mode) == (size_t)logicalWidth && CGDisplayModeGetHeight(mode) == (size_t)logicalHeight &&
            CGDisplayModeGetPixelWidth(mode) == (size_t)backingWidth && CGDisplayModeGetPixelHeight(mode) == (size_t)backingHeight) {
          CGError modeErr = CGDisplaySetDisplayMode(resultID, mode, NULL);
          fprintf(stderr, "[vd_helper] Native 1x compatibility mode switch: %d\n", modeErr);
          break;
        }
      }
      CFRelease(allModes);
    }
    valid = waitForDisplayValidation(resultID, logicalWidth, logicalHeight,
                                     backingWidth, backingHeight, fps, NO,
                                     50, 500, NO);
  }

  if (valid) {
    currentHidpi = hidpi;
    currentHDR = hdr;
    uint32_t count = 0;
    BOOL found = checkDisplayInList(resultID, &count);
    fprintf(stderr, "[vd_helper] Display %u - %s in active list (%u total)\n", resultID, found ? "FOUND" : "NOT found", count);
    double potEDR = hdr ? measurePotentialEDR(resultID, YES) : 1.0;
    if (outDisplayID) *outDisplayID = resultID;
    if (outPotentialEDR) *outPotentialEDR = potEDR;
    return YES;
  }

  fprintf(stderr, "[vd_helper] Requested display mode validation failed (%s)\n", stage);
  deactivateDisplay(resultID);
  keepAlive = nil;
  keepDesc = nil;
  return NO;
}

static BOOL handleInPlaceResize(int logicalWidth, int logicalHeight,
                                int backingWidth, int backingHeight,
                                int fps, BOOL hidpi, BOOL hdr) {
  if (shouldExit || !keepAlive || !keepDesc || keepAlive.displayID == 0) {
    return NO;
  }
  if (hidpi || currentHidpi || hdr != currentHDR) {
    fprintf(stderr, "[vd_helper] In-place resize skipped (hidpi/hdr change requires recreate)\n");
    return NO;
  }
  if (logicalWidth <= 0 || logicalHeight <= 0 ||
      backingWidth <= 0 || backingHeight <= 0 || fps <= 0 ||
      (unsigned int)backingWidth > keepDesc.maxPixelsWide ||
      (unsigned int)backingHeight > keepDesc.maxPixelsHigh) {
    fprintf(stderr, "[vd_helper] In-place resize logical=%dx%d backing=%dx%d invalid or exceeds descriptor max %ux%u\n",
            logicalWidth, logicalHeight, backingWidth, backingHeight, keepDesc.maxPixelsWide, keepDesc.maxPixelsHigh);
    return NO;
  }

  CGVirtualDisplaySettings *settings = makeSettings(logicalWidth, logicalHeight,
                                                    backingWidth, backingHeight,
                                                    (int)keepDesc.maxPixelsWide, (int)keepDesc.maxPixelsHigh,
                                                    fps, NO, hdr);
  if (![keepAlive applySettings:settings]) {
    fprintf(stderr, "[vd_helper] In-place applySettings failed for %dx%d@%d\n", backingWidth, backingHeight, fps);
    return NO;
  }

  const CGDirectDisplayID displayID = keepAlive.displayID;
  BOOL valid = waitForDisplayValidation(displayID, logicalWidth, logicalHeight,
                                        backingWidth, backingHeight, fps, NO,
                                        50, 300, NO);
  if (!valid) {
    NSDictionary *opts = @{(NSString *)kCGDisplayShowDuplicateLowResolutionModes: @YES};
    CFArrayRef allModes = CGDisplayCopyAllDisplayModes(displayID, (CFDictionaryRef)opts);
    if (allModes) {
      for (CFIndex i = 0; i < CFArrayGetCount(allModes); ++i) {
        CGDisplayModeRef mode = (CGDisplayModeRef)CFArrayGetValueAtIndex(allModes, i);
        if (CGDisplayModeGetWidth(mode) == (size_t)logicalWidth &&
            CGDisplayModeGetHeight(mode) == (size_t)logicalHeight &&
            CGDisplayModeGetPixelWidth(mode) == (size_t)backingWidth &&
            CGDisplayModeGetPixelHeight(mode) == (size_t)backingHeight) {
          CGDisplaySetDisplayMode(displayID, mode, NULL);
          break;
        }
      }
      CFRelease(allModes);
    }
    valid = waitForDisplayValidation(displayID, logicalWidth, logicalHeight,
                                     backingWidth, backingHeight, fps, NO,
                                     50, 300, NO);
  }

  if (valid) {
    fprintf(stderr, "[vd_helper] In-place resize succeeded: display=%u %dx%d@%d\n",
            displayID, backingWidth, backingHeight, fps);
  }
  return valid;
}

int main(int argc, const char *argv[]) {
  @autoreleasepool {
    vdStartUptime = [[NSProcessInfo processInfo] systemUptime];
    if (argc != 9 && argc != 10) {
      fprintf(stdout, "0\n");
      fflush(stdout);
      return 1;
    }

    int streamWidth = atoi(argv[1]);
    int streamHeight = atoi(argv[2]);
    int fps = atoi(argv[3]);
    int logicalWidth = atoi(argv[4]);
    int logicalHeight = atoi(argv[5]);
    int backingWidth = atoi(argv[6]);
    int backingHeight = atoi(argv[7]);
    uint32_t productID = (uint32_t)strtoul(argv[8], NULL, 10);
    BOOL enableHDR = NO;
    if (argc == 10) {
      if (strcmp(argv[9], "1") == 0) {
        enableHDR = YES;
      } else if (strcmp(argv[9], "0") != 0) {
        fprintf(stderr, "[vd_helper] Invalid hdr argument: %s (expected 0 or 1)\n", argv[9]);
        fprintf(stdout, "0\n");
        fflush(stdout);
        return 1;
      }
    }

    if (streamWidth <= 0 || streamHeight <= 0 || logicalWidth <= 0 || logicalHeight <= 0 ||
        backingWidth <= 0 || backingHeight <= 0 || fps <= 0 || productID == 0) {
      fprintf(stdout, "0\n");
      fflush(stdout);
      return 1;
    }

    // Runtime availability check
    if (!NSClassFromString(@"CGVirtualDisplay")) {
      fprintf(stderr, "[vd_helper] CGVirtualDisplay API not available\n");
      fprintf(stdout, "0\n");
      fflush(stdout);
      return 1;
    }

    Class modeClass = NSClassFromString(@"CGVirtualDisplayMode");
    if (enableHDR && ![modeClass instancesRespondToSelector:@selector(initWithWidth:height:refreshRate:transferFunction:)]) {
      fprintf(stderr, "[vd_helper] CGVirtualDisplayMode transferFunction selector unavailable; falling back to SDR\n");
      enableHDR = NO;
    }

    // Initialize NSApplication
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];

    // Set up shutdown handlers (GCD signal sources & stdin EOF monitoring)
    setupShutdownHandlers();

    const BOOL hidpi = (logicalWidth != streamWidth || logicalHeight != streamHeight) ||
                       (backingWidth != logicalWidth || backingHeight != logicalHeight);

    uint32_t resultID = 0;
    double potEDR = 1.0;

    // Attempt 1: requested (hidpi, enableHDR)
    BOOL ok = tryCreateActivateAndValidate("descriptor",
                                           streamWidth, streamHeight, fps,
                                           logicalWidth, logicalHeight,
                                           backingWidth, backingHeight,
                                           productID, hidpi, enableHDR,
                                           &resultID, &potEDR);

    // Attempt 2: if HiDPI + HDR failed, try native 1x HDR on legacy productID 0x5678
    if (!ok && hidpi && enableHDR) {
      fprintf(stderr, "[vd_helper] HiDPI HDR creation failed; falling back to native %dx%d 1x HDR\n",
              streamWidth, streamHeight);
      ok = tryCreateActivateAndValidate("fallback-1x-hdr",
                                        streamWidth, streamHeight, fps,
                                        streamWidth, streamHeight,
                                        streamWidth, streamHeight,
                                        0x5678, NO, YES,
                                        &resultID, &potEDR);
    }

    // Attempt 3: if HiDPI or HDR failed, fall back to guaranteed native 1x SDR on 0x5678
    if (!ok && (hidpi || enableHDR)) {
      fprintf(stderr, "[vd_helper] Falling back to native %dx%d 1x SDR\n", streamWidth, streamHeight);
      ok = tryCreateActivateAndValidate("fallback-1x-sdr",
                                        streamWidth, streamHeight, fps,
                                        streamWidth, streamHeight,
                                        streamWidth, streamHeight,
                                        0x5678, NO, NO,
                                        &resultID, &potEDR);
    }

    if (ok && resultID != 0) {
      if (stdin_src) {
        dispatch_resume(stdin_src);
      }
      fprintf(stdout, "%u %.4f\n", resultID, potEDR);
      fflush(stdout);

      while (!shouldExit) {
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.5, false);
      }
      // Cancel stdin control source and drain any in-flight handleInPlaceResize before releasing display objects.
      if (stdin_src) {
        dispatch_source_cancel(stdin_src);
      }
      if (ctrl_queue) {
        dispatch_sync(ctrl_queue, ^{});
      }
      fprintf(stderr, "[vd_helper] Shutting down, releasing display %u\n", resultID);
      keepAlive = nil;
      keepDesc = nil;
      return 0;
    }

    fprintf(stderr, "[vd_helper] Failed to create a validated virtual display\n");
    fprintf(stdout, "0\n");
    fflush(stdout);
    return 1;
  }
  return 0;
}
