/**
 * @file src/platform/macos/sc_capture.m
 * @brief ScreenCaptureKit-based capture implementation for macOS 12.3+.
 * @details Captures both video AND system audio using Apple's ScreenCaptureKit API.
 */
#import "sc_capture.h"
#import "sc_capture_pacing.h"

// system includes
#import <Block.h>
#import <os/lock.h>
#import <time.h>

API_AVAILABLE(macos(12.3))
@implementation SCCapture {
  /// Guards the scalar capture settings and the skipped-frame counter, which are written from
  /// the capture and encoder threads and read on the ScreenCaptureKit sample queues.
  os_unfair_lock _stateLock;

  /// ScreenCaptureKit deliveries that carried no image content and were not forwarded downstream.
  NSUInteger _idleSampleBuffersSkipped;
  NSUInteger _statusIdleSkipped;
  NSUInteger _statusOtherSkipped;
  NSUInteger _nullPixelBufferSkipped;
  NSUInteger _pacedSkipped;
  NSInteger _lastOtherStatus;
  NSString *_lastCaptureConfigSummary;

  /// Phase-preserving fractional pacer used only when target FPS is below display Hz.
  macos_sck_fractional_pacer_t _fractionalPacer;
}

+ (BOOL)isAvailable {
    if (@available(macOS 12.3, *)) {
        return YES;
    }
    return NO;
}

+ (NSArray<NSDictionary *> *)displayNames {
    CGDirectDisplayID displays[kMaxDisplays];
    uint32_t count;
    if (CGGetActiveDisplayList(kMaxDisplays, displays, &count) != kCGErrorSuccess) {
        return [NSArray array];
    }

    NSMutableArray *result = [NSMutableArray array];

    for (uint32_t i = 0; i < count; i++) {
        [result addObject:@{
            @"id": [NSNumber numberWithUnsignedInt:displays[i]],
            @"name": [NSString stringWithFormat:@"%d", displays[i]],
            @"displayName": [self getDisplayName:displays[i]] ?: @"Unknown Display",
        }];
    }

    return [NSArray arrayWithArray:result];
}

+ (NSString *)getDisplayName:(CGDirectDisplayID)displayID {
    for (NSScreen *screen in [NSScreen screens]) {
        if ([screen.deviceDescription[@"NSScreenNumber"] isEqualToNumber:[NSNumber numberWithUnsignedInt:displayID]]) {
            return screen.localizedName;
        }
    }
    return nil;
}

- (instancetype)initWithDisplay:(CGDirectDisplayID)displayID
                      frameRate:(int)frameRate
                   captureAudio:(BOOL)captureAudio {
    self = [super init];
    if (self) {
        CGDisplayModeRef mode = CGDisplayCopyDisplayMode(displayID);

        _stateLock = (os_unfair_lock) OS_UNFAIR_LOCK_INIT;

        self.displayID = displayID;
        self.frameRate = frameRate;
        self.pixelFormat = kCVPixelFormatType_32BGRA;
        self.captureAudio = captureAudio;

        if (mode) {
            self.frameWidth = (int)CGDisplayModeGetPixelWidth(mode);
            self.frameHeight = (int)CGDisplayModeGetPixelHeight(mode);
            CFRelease(mode);
        } else {
            // Virtual displays may not have a CGDisplayMode
            self.frameWidth = (int)CGDisplayPixelsWide(displayID);
            self.frameHeight = (int)CGDisplayPixelsHigh(displayID);
        }
        self.sourceWidth = self.frameWidth;
        self.sourceHeight = self.frameHeight;

        // Create dispatch queues for video and audio processing.
        // Note: relative_priority must be in [QOS_MIN_RELATIVE_PRIORITY, 0]; positive values
        // cause dispatch_queue_attr_make_with_qos_class to return NULL (silently falling back
        // to default QoS). 0 is the highest relative priority within QOS_CLASS_USER_INTERACTIVE.
        dispatch_queue_attr_t qos = dispatch_queue_attr_make_with_qos_class(
            DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INTERACTIVE, 0);
        self.videoQueue = dispatch_queue_create("dev.lizardbyte.sunshine.videoQueue", qos);
        self.audioQueue = dispatch_queue_create("dev.lizardbyte.sunshine.audioQueue", qos);

        // Ensure display is awake before querying ScreenCaptureKit shareable content
        macos_wake_display();

        // Initialize ScreenCaptureKit
        dispatch_semaphore_t initSemaphore = dispatch_semaphore_create(0);
        __block BOOL initSuccess = NO;

        [SCShareableContent getShareableContentWithCompletionHandler:^(SCShareableContent *content, NSError *error) {
            if (error) {
                NSLog(@"[SCCapture] Failed to get shareable content: %@", error.localizedDescription);
            } else {
                self.shareableContent = content;
                initSuccess = YES;
            }
            dispatch_semaphore_signal(initSemaphore);
        }];

        dispatch_semaphore_wait(initSemaphore, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC));

        if (!initSuccess) {
            return nil;
        }
    }
    return self;
}

- (void)dealloc {
    [self stopCapture];
    [_sdrColorMatrix release];
    [_sdrColorSpaceName release];
    [_hdrColorSpaceName release];
    [_lastCaptureConfigSummary release];
    [super dealloc];
}

- (void)setFrameWidth:(int)frameWidth {
    os_unfair_lock_lock(&_stateLock);
    _frameWidth = frameWidth;
    os_unfair_lock_unlock(&_stateLock);
}

- (void)setFrameHeight:(int)frameHeight {
    os_unfair_lock_lock(&_stateLock);
    _frameHeight = frameHeight;
    os_unfair_lock_unlock(&_stateLock);
}

- (void)setPixelFormat:(OSType)pixelFormat {
    os_unfair_lock_lock(&_stateLock);
    _pixelFormat = pixelFormat;
    os_unfair_lock_unlock(&_stateLock);
}

- (void)setCaptureDynamicRange:(NSInteger)captureDynamicRange {
    os_unfair_lock_lock(&_stateLock);
    _captureDynamicRange = captureDynamicRange;
    os_unfair_lock_unlock(&_stateLock);
}

- (void)setSdrColorMatrix:(NSString *)sdrColorMatrix {
    NSString *copied = [sdrColorMatrix copy];
    os_unfair_lock_lock(&_stateLock);
    NSString *old = _sdrColorMatrix;
    _sdrColorMatrix = copied;
    os_unfair_lock_unlock(&_stateLock);
    [old release];
}

- (void)setSdrColorSpaceName:(NSString *)sdrColorSpaceName {
    NSString *copied = [sdrColorSpaceName copy];
    os_unfair_lock_lock(&_stateLock);
    NSString *old = _sdrColorSpaceName;
    _sdrColorSpaceName = copied;
    os_unfair_lock_unlock(&_stateLock);
    [old release];
}

- (void)setStopping:(BOOL)stopping {
    os_unfair_lock_lock(&_stateLock);
    _stopping = stopping;
    os_unfair_lock_unlock(&_stateLock);
}

- (void)setFrameWidth:(int)frameWidth frameHeight:(int)frameHeight {
    // Write the pair as one update: vt_encode_device_t calls this from the encoder thread while the
    // capture thread may be building an SCStreamConfiguration.
    os_unfair_lock_lock(&_stateLock);
    _frameWidth = frameWidth;
    _frameHeight = frameHeight;
    os_unfair_lock_unlock(&_stateLock);
}

- (NSUInteger)idleSampleBuffersSkipped {
    os_unfair_lock_lock(&_stateLock);
    NSUInteger skipped = _idleSampleBuffersSkipped;
    os_unfair_lock_unlock(&_stateLock);
    return skipped;
}

- (void)getSkipStatsIdle:(NSUInteger *)idleCount
             otherStatus:(NSUInteger *)otherStatusCount
                  nullPb:(NSUInteger *)nullPbCount
                   paced:(NSUInteger *)pacedCount
         lastOtherStatus:(NSInteger *)lastOtherStatus {
    os_unfair_lock_lock(&_stateLock);
    if (idleCount) *idleCount = _statusIdleSkipped;
    if (otherStatusCount) *otherStatusCount = _statusOtherSkipped;
    if (nullPbCount) *nullPbCount = _nullPixelBufferSkipped;
    if (pacedCount) *pacedCount = _pacedSkipped;
    if (lastOtherStatus) *lastOtherStatus = _lastOtherStatus;
    os_unfair_lock_unlock(&_stateLock);
}

- (NSString *)lastCaptureConfigSummary {
    os_unfair_lock_lock(&_stateLock);
    NSString *copy = [_lastCaptureConfigSummary copy];
    os_unfair_lock_unlock(&_stateLock);
    return [copy autorelease];
}

- (SCDisplay *)findDisplayWithID:(CGDirectDisplayID)displayID {
    for (SCDisplay *display in self.shareableContent.displays) {
        if (display.displayID == displayID) {
            return display;
        }
    }
    return nil;
}

- (SCDisplay *)findDisplayWithIDRetrying:(CGDirectDisplayID)displayID {
    // First try with cached content
    SCDisplay *display = [self findDisplayWithID:displayID];
    if (display) return display;

    // Virtual displays may not appear immediately or display may be asleep — wake and retry
    const NSTimeInterval backoffSeconds[3] = {0.2, 0.4, 0.8};
    for (int attempt = 1; attempt <= 3; attempt++) {
        NSLog(@"[SCCapture] Display %u not found in SCShareableContent, waking display and refreshing (attempt %d/3)", displayID, attempt);
        macos_wake_display();
        [NSThread sleepForTimeInterval:backoffSeconds[attempt - 1]];

        dispatch_semaphore_t sem = dispatch_semaphore_create(0);
        __block BOOL success = NO;

        [SCShareableContent getShareableContentWithCompletionHandler:^(SCShareableContent *content, NSError *error) {
            if (!error && content) {
                self.shareableContent = content;
                success = YES;
            }
            dispatch_semaphore_signal(sem);
        }];

        dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC));

        if (success) {
            display = [self findDisplayWithID:displayID];
            if (display) {
                NSLog(@"[SCCapture] Found display %u after refresh", displayID);
                return display;
            }
        }
    }

    return nil;
}

- (dispatch_semaphore_t)captureVideo:(VideoFrameCallbackBlock)videoCallback
                       audioCallback:(AudioSampleCallbackBlock)audioCallback {
    @synchronized(self) {
        // Stop any existing capture before starting a new one
        if (self.stream) {
            dispatch_semaphore_t stopSem = dispatch_semaphore_create(0);
            [self.stream stopCaptureWithCompletionHandler:^(NSError *error) {
                dispatch_semaphore_signal(stopSem);
            }];
            dispatch_semaphore_wait(stopSem, dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC));
            self.stream = nil;
        }

        self.stopping = NO;  // Reset stopping flag for new capture cycle
        self.videoCallback = videoCallback;
        self.audioCallback = audioCallback;
        self.captureSignal = dispatch_semaphore_create(0);

        SCDisplay *display = [self findDisplayWithIDRetrying:self.displayID];
        if (!display) {
            NSLog(@"[SCCapture] Display not found after retries: %u", self.displayID);
            return nil;
        }

        // Create content filter for the display
        SCContentFilter *filter = [[SCContentFilter alloc] initWithDisplay:display excludingWindows:@[]];

        // Configure the stream
        SCStreamConfiguration *config = [[SCStreamConfiguration alloc] init];

        // Snapshot the settings as one consistent set: vt_encode_device_t can change the capture
        // size/format from the encoder thread while the capture thread starts a new stream.
        int captureWidth;
        int captureHeight;
        int captureSourceWidth;
        int captureSourceHeight;
        int captureFrameRate;
        OSType capturePixelFormat;
        BOOL captureShowsCursor;
        NSInteger captureDynamicRange;
        NSString *captureSdrColorMatrix = nil;
        NSString *captureSdrColorSpaceName = nil;

        os_unfair_lock_lock(&_stateLock);
        captureWidth = _frameWidth;
        captureHeight = _frameHeight;
        captureSourceWidth = _sourceWidth;
        captureSourceHeight = _sourceHeight;
        captureFrameRate = _frameRate;
        capturePixelFormat = _pixelFormat;
        captureShowsCursor = _showsCursor;
        captureDynamicRange = _captureDynamicRange;
        captureSdrColorMatrix = [_sdrColorMatrix copy];
        captureSdrColorSpaceName = [_sdrColorSpaceName copy];
        os_unfair_lock_unlock(&_stateLock);

        double displayHz = 0.0;
        CGDisplayModeRef currentMode = CGDisplayCopyDisplayMode(self.displayID);
        if (currentMode) {
            displayHz = CGDisplayModeGetRefreshRate(currentMode);
            CFRelease(currentMode);
        }
        if (displayHz <= 0.0) {
            for (NSScreen *screen in [NSScreen screens]) {
                NSNumber *screenNumber = screen.deviceDescription[@"NSScreenNumber"];
                if (screenNumber && screenNumber.unsignedIntValue == self.displayID) {
                    if (@available(macOS 12.0, *)) {
                        displayHz = (double) screen.maximumFramesPerSecond;
                    }
                    break;
                }
            }
        }

        const macos_sck_pacing_plan_t pacingPlan = macos_sck_resolve_pacing(captureFrameRate, displayHz);
        os_unfair_lock_lock(&_stateLock);
        if (pacingPlan.mode == MACOS_SCK_PACING_FRACTIONAL) {
            macos_sck_fractional_pacer_reset(&_fractionalPacer, pacingPlan.target_interval_ns, pacingPlan.tolerance_ns);
        } else {
            macos_sck_fractional_pacer_reset(&_fractionalPacer, 0, 0);
        }
        os_unfair_lock_unlock(&_stateLock);

        config.width = captureWidth;
        config.height = captureHeight;
        if (pacingPlan.mode == MACOS_SCK_PACING_FIXED_DIVISOR && pacingPlan.min_interval_sec > 0.0) {
            config.minimumFrameInterval = CMTimeMakeWithSeconds(pacingPlan.min_interval_sec, 1000000);
        } else {
            // Use kCMTimeZero for native-rate capture (prevents vblank jitter drops on
            // CGVirtualDisplay/CVDisplayLink) and for software-paced fractional rates.
            config.minimumFrameInterval = kCMTimeZero;
        }
        config.pixelFormat = capturePixelFormat;
        // Apple's SCStreamConfiguration.queueDepth header specifies a maximum of 8 frames.
        // Idle capture-pool slots release their CMSampleBufferRef immediately (via av_img_t::release_backing),
        // keeping simultaneously retained SCK IOSurfaces <= 4 (well within queueDepth=8).
        config.queueDepth = 8;
        config.showsCursor = captureShowsCursor;

        // An HDR picture needs the dynamic range and an explicit Rec.2100 color space together. Asking
        // for the dynamic range alone leaves ScreenCaptureKit tagging frames with the display's SDR ICC
        // profile, which is a silent failure: the stream would carry SDR pixels under HDR labels. Only
        // Apple Silicon on macOS 15 or newer can deliver an HDR capture at all, which the caller has
        // already checked.
        const char *appliedColorSpace = "<display>";
        const char *appliedColorMatrix = "<default>";
        if (captureDynamicRange != 0) {
#if defined(__MAC_15_0) && __MAC_OS_X_VERSION_MAX_ALLOWED >= __MAC_15_0
            if (@available(macOS 15.0, *)) {
                config.captureDynamicRange = (SCCaptureDynamicRange) captureDynamicRange;
                if (self.hdrColorSpaceName.length > 0) {
                    config.colorSpaceName = (__bridge CFStringRef) self.hdrColorSpaceName;
                    appliedColorSpace = self.hdrColorSpaceName.UTF8String ?: "<unset>";
                }
                NSLog(@"[SCCapture] HDR capture requested: dynamicRange=%ld colorSpace=%s", (long) captureDynamicRange,
                      self.hdrColorSpaceName.UTF8String ?: "<unset>");
            } else {
                NSLog(@"[SCCapture] HDR capture requested, but ScreenCaptureKit needs macOS 15 or newer; capturing SDR");
            }
#else
            NSLog(@"[SCCapture] HDR capture requested, but built without macOS 15 SDK; capturing SDR");
#endif
        } else {
            // SCStreamConfiguration.colorMatrix is documented for 420v/420f only; align it with the
            // session's negotiated YCbCr matrix so ScreenCaptureKit converts on the GPU in one pass
            // instead of forcing VideoToolbox to run a per-frame VTPixelTransfer matrix conversion.
            const BOOL is420_8bit = (capturePixelFormat == kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange ||
                                     capturePixelFormat == kCVPixelFormatType_420YpCbCr8BiPlanarFullRange);
            if (is420_8bit && captureSdrColorMatrix.length > 0) {
                config.colorMatrix = (__bridge CFStringRef) captureSdrColorMatrix;
                appliedColorMatrix = captureSdrColorMatrix.UTF8String ?: "<default>";
            }
            if (captureSdrColorSpaceName.length > 0) {
                config.colorSpaceName = (__bridge CFStringRef) captureSdrColorSpaceName;
                appliedColorSpace = captureSdrColorSpaceName.UTF8String ?: "<display>";
            }
        }
        const char *pacingLabel = (pacingPlan.mode == MACOS_SCK_PACING_NATIVE_ZERO) ? "zero" :
                                  (pacingPlan.mode == MACOS_SCK_PACING_FRACTIONAL) ? "fractional" : "divisor";
        const char fourcc[5] = {
            (char) ((capturePixelFormat >> 24) & 0xFF),
            (char) ((capturePixelFormat >> 16) & 0xFF),
            (char) ((capturePixelFormat >> 8) & 0xFF),
            (char) (capturePixelFormat & 0xFF),
            '\0',
        };
        NSString *summary = [NSString stringWithFormat:
            @"source=%dx%d -> target=%dx%d at %dHz (display=%.2fHz, minInterval=%s/%.3fms, qdepth=%ld, pixfmt=%s, colorSpace=%s, colorMatrix=%s)",
            captureSourceWidth, captureSourceHeight, captureWidth, captureHeight, captureFrameRate,
            displayHz, pacingLabel, pacingPlan.min_interval_sec * 1000.0, (long) config.queueDepth,
            fourcc, appliedColorSpace, appliedColorMatrix];
        NSString *summaryCopy = [summary copy];
        os_unfair_lock_lock(&_stateLock);
        NSString *oldSummary = _lastCaptureConfigSummary;
        _lastCaptureConfigSummary = summaryCopy;
        os_unfair_lock_unlock(&_stateLock);
        [oldSummary release];
        NSLog(@"[SCCapture] %@", summary);
        [captureSdrColorMatrix release];
        [captureSdrColorSpaceName release];

        // Enable audio capture - this is the key feature!
        if (self.captureAudio) {
            config.capturesAudio = YES;
            config.excludesCurrentProcessAudio = YES;  // Don't capture our own audio
            config.sampleRate = 48000;
            config.channelCount = 2;
        }

        // Create and configure the stream
        NSError *error = nil;
        self.stream = [[SCStream alloc] initWithFilter:filter configuration:config delegate:self];

        if (!self.stream) {
            NSLog(@"[SCCapture] Failed to create SCStream");
            return nil;
        }

        // Add video output
        if (![self.stream addStreamOutput:self type:SCStreamOutputTypeScreen sampleHandlerQueue:self.videoQueue error:&error]) {
            NSLog(@"[SCCapture] Failed to add video output: %@", error.localizedDescription);
            return nil;
        }

        // Add audio output if enabled
        if (self.captureAudio) {
            if (![self.stream addStreamOutput:self type:SCStreamOutputTypeAudio sampleHandlerQueue:self.audioQueue error:&error]) {
                NSLog(@"[SCCapture] Failed to add audio output: %@", error.localizedDescription);
                // Continue without audio - video is more important
            } else {
                NSLog(@"[SCCapture] System audio capture enabled!");
            }
        }

        // Start capture
        dispatch_semaphore_t startSemaphore = dispatch_semaphore_create(0);
        __block BOOL startSuccess = NO;

        [self.stream startCaptureWithCompletionHandler:^(NSError *startError) {
            if (startError) {
                NSLog(@"[SCCapture] Failed to start capture: %@", startError.localizedDescription);
            } else {
                NSLog(@"[SCCapture] Capture started successfully with%@ audio", self.captureAudio ? @"" : @"out");
                startSuccess = YES;
            }
            dispatch_semaphore_signal(startSemaphore);
        }];

        dispatch_semaphore_wait(startSemaphore, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC));

        if (!startSuccess) {
            return nil;
        }

        return self.captureSignal;
    }
}

- (void)stopCapture {
    @synchronized(self) {
        // Reject queued frame deliveries before tearing anything down
        self.stopping = YES;

        if (self.stream) {
            dispatch_semaphore_t stopSemaphore = dispatch_semaphore_create(0);

            [self.stream stopCaptureWithCompletionHandler:^(NSError *error) {
                if (error) {
                    NSLog(@"[SCCapture] Error stopping capture: %@", error.localizedDescription);
                }
                dispatch_semaphore_signal(stopSemaphore);
            }];

            dispatch_semaphore_wait(stopSemaphore, dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC));
            self.stream = nil;
        }

        if (self.captureSignal) {
            dispatch_semaphore_signal(self.captureSignal);
            self.captureSignal = nil;
        }

        self.videoCallback = nil;
        self.audioCallback = nil;
    }
}

- (void)updateShowsCursor:(BOOL)showsCursor {
    @synchronized(self) {
        os_unfair_lock_lock(&_stateLock);
        _showsCursor = showsCursor;
        os_unfair_lock_unlock(&_stateLock);
        // If stream is already running, we need to restart it to apply the new setting
        if (self.stream) {
            // Save current callback blocks
            VideoFrameCallbackBlock vidCb = self.videoCallback;
            AudioSampleCallbackBlock audCb = self.audioCallback;

            // Stop current capture
            dispatch_semaphore_t stopSem = dispatch_semaphore_create(0);
            [self.stream stopCaptureWithCompletionHandler:^(NSError *error) {
                if (error) {
                    NSLog(@"[SCCapture] Error stopping capture for cursor update: %@", error.localizedDescription);
                }
                dispatch_semaphore_signal(stopSem);
            }];
            dispatch_semaphore_wait(stopSem, dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC));
            self.stream = nil;

            // Restart with same callbacks
            if (vidCb) {
                [self captureVideo:vidCb audioCallback:audCb];
            }
        }
    }
}

#pragma mark - SCStreamDelegate

- (void)stream:(SCStream *)stream didStopWithError:(NSError *)error {
    NSLog(@"[SCCapture] Stream stopped with error: %@", error.localizedDescription);
    macos_wake_display();
    if (self.captureSignal) {
        dispatch_semaphore_signal(self.captureSignal);
    }
}

#pragma mark - SCStreamOutput

- (void)stream:(SCStream *)stream
    didOutputSampleBuffer:(CMSampleBufferRef)sampleBuffer
                   ofType:(SCStreamOutputType)type {

    if (type == SCStreamOutputTypeScreen) {
        NSInteger frameStatus = SCFrameStatusComplete;
        CFArrayRef attachmentsArray = CMSampleBufferGetSampleAttachmentsArray(sampleBuffer, false);
        if (attachmentsArray && CFArrayGetCount(attachmentsArray) > 0) {
            CFDictionaryRef attachments = (CFDictionaryRef) CFArrayGetValueAtIndex(attachmentsArray, 0);
            if (attachments && CFGetTypeID(attachments) == CFDictionaryGetTypeID()) {
                NSNumber *statusValue = (NSNumber *) CFDictionaryGetValue(attachments, (__bridge const void *) SCStreamFrameInfoStatus);
                if (statusValue && [statusValue isKindOfClass:[NSNumber class]]) {
                    frameStatus = statusValue.integerValue;
                }
            }
        }

        if (frameStatus != SCFrameStatusComplete) {
            os_unfair_lock_lock(&_stateLock);
            ++_idleSampleBuffersSkipped;
            if (frameStatus == SCFrameStatusIdle) {
                ++_statusIdleSkipped;
            } else {
                ++_statusOtherSkipped;
                _lastOtherStatus = frameStatus;
            }
            os_unfair_lock_unlock(&_stateLock);
            return;
        }

        CVPixelBufferRef pixelBuffer = CMSampleBufferGetImageBuffer(sampleBuffer);
        if (!pixelBuffer) {
            os_unfair_lock_lock(&_stateLock);
            ++_idleSampleBuffersSkipped;
            ++_nullPixelBufferSkipped;
            os_unfair_lock_unlock(&_stateLock);
            return;
        }

        os_unfair_lock_lock(&_stateLock);
        const bool pacingEnabled = _fractionalPacer.interval_ns > 0;
        os_unfair_lock_unlock(&_stateLock);

        if (pacingEnabled) {
            const int64_t uptimeNs = (int64_t) clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
            const CMTime hostNow = CMClockGetTime(CMClockGetHostTimeClock());
            const CMTime samplePts = CMSampleBufferGetPresentationTimeStamp(sampleBuffer);
            const bool ptsValid = CMTIME_IS_NUMERIC(hostNow) && CMTIME_IS_NUMERIC(samplePts);
            const int64_t ptsAgeNs = macos_sck_pts_age_ns(
                ptsValid ? CMTimeGetSeconds(hostNow) : 0.0,
                ptsValid ? CMTimeGetSeconds(samplePts) : 0.0,
                ptsValid);
            const int64_t frameNs = uptimeNs - ptsAgeNs;

            os_unfair_lock_lock(&_stateLock);
            const bool shouldForward = macos_sck_fractional_pacer_should_accept(
                &_fractionalPacer,
                frameNs);
            if (!shouldForward) {
                ++_pacedSkipped;
            }
            os_unfair_lock_unlock(&_stateLock);
            if (!shouldForward) {
                return;
            }
        }

        // ScreenCaptureKit HLG quirk (macOS 26 Apple Silicon): SCK applies the HLG OETF accurately
        // but leaves ColorPrimaries and TransferFunction unset while tagging YCbCrMatrix as ITU_R_709_2
        // (matching the actual 709 YCbCr coefficients it wrote). Tag CP=ITU_R_2020 and TF=ITU_R_2100_HLG
        // while deliberately preserving YCbCrMatrix=ITU_R_709_2 so VideoToolbox's pixel transfer converts
        // 709->2020 cleanly and the Metal luminance analyzer reads the buffer's actual YCbCr matrix.
        if (self.hdrColorSpaceName.length > 0 &&
            [self.hdrColorSpaceName isEqualToString:(NSString *) kCGColorSpaceITUR_2100_HLG]) {
            if (!CVBufferHasAttachment(pixelBuffer, kCVImageBufferColorPrimariesKey)) {
                CVBufferSetAttachment(pixelBuffer,
                                      kCVImageBufferColorPrimariesKey,
                                      kCVImageBufferColorPrimaries_ITU_R_2020,
                                      kCVAttachmentMode_ShouldPropagate);
            }
            if (!CVBufferHasAttachment(pixelBuffer, kCVImageBufferTransferFunctionKey)) {
                CVBufferSetAttachment(pixelBuffer,
                                      kCVImageBufferTransferFunctionKey,
                                      kCVImageBufferTransferFunction_ITU_R_2100_HLG,
                                      kCVAttachmentMode_ShouldPropagate);
            }
        }

        // Take our own reference to the callback under the lock, then deliver outside of it:
        // stopCapture can be called from another thread at any point and releases the callback.
        VideoFrameCallbackBlock callback = nil;
        CMSampleBufferRef delivered = NULL;

        @synchronized(self) {
            if (!self.stopping && self.videoCallback) {
                callback = Block_copy(self.videoCallback);
                delivered = (CMSampleBufferRef) CFRetain(sampleBuffer);
            }
        }

        if (!callback || !delivered) {
            return;
        }

        bool continueCapture = callback(delivered) ? true : false;

        CFRelease(delivered);
        Block_release(callback);

        if (!continueCapture) {
            self.stopping = YES;
            dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
                [self stopCapture];
            });
        }
    } else if (type == SCStreamOutputTypeAudio) {
        AudioSampleCallbackBlock callback = nil;

        @synchronized(self) {
            if (!self.stopping && self.audioCallback) {
                callback = Block_copy(self.audioCallback);
            }
        }

        if (!callback) {
            return;
        }

        callback(sampleBuffer);
        Block_release(callback);
    }
}

@end

bool macos_wait_for_display_in_sck(uint32_t display_id, int timeout_ms) {
    if (display_id == 0) {
        return false;
    }
    if (timeout_ms <= 0) {
        return true;
    }

    @autoreleasepool {
        const NSTimeInterval startTime = [[NSProcessInfo processInfo] systemUptime];
        const NSTimeInterval deadline = startTime + ((NSTimeInterval) timeout_ms / 1000.0);
        NSTimeInterval lastWakeTime = startTime;

        if (@available(macOS 12.3, *)) {
            while (YES) {
                const NSTimeInterval now = [[NSProcessInfo processInfo] systemUptime];
                const NSTimeInterval remaining = deadline - now;
                if (remaining <= 0.0) {
                    break;
                }

                dispatch_semaphore_t sem = dispatch_semaphore_create(0);
                __block BOOL found = NO;
                [SCShareableContent getShareableContentWithCompletionHandler:^(SCShareableContent *content, NSError *error) {
                    if (!error && content) {
                        for (SCDisplay *display in content.displays) {
                            if (display.displayID == (CGDirectDisplayID) display_id &&
                                display.width > 0 && display.height > 0) {
                                found = YES;
                                break;
                            }
                        }
                    }
                    dispatch_semaphore_signal(sem);
                }];

                const NSTimeInterval waitSec = remaining < 2.0 ? remaining : 2.0;
                const long waitRes = dispatch_semaphore_wait(
                    sem,
                    dispatch_time(DISPATCH_TIME_NOW, (int64_t) (waitSec * (NSTimeInterval) NSEC_PER_SEC)));
                dispatch_release(sem);

                if (waitRes == 0 && found) {
                    const long long elapsedMs = (long long) ((([[NSProcessInfo processInfo] systemUptime] - startTime) * 1000.0) + 0.5);
                    NSLog(@"[SCCapture] Virtual display %u ready in SCShareableContent after %lldms", display_id, elapsedMs);
                    return true;
                }

                const NSTimeInterval after = [[NSProcessInfo processInfo] systemUptime];
                if (after >= deadline) {
                    break;
                }
                if (after - lastWakeTime >= 0.5) {
                    macos_wake_display();
                    lastWakeTime = after;
                }
                const NSTimeInterval sleepSec = (deadline - after) < 0.08 ? (deadline - after) : 0.08;
                if (sleepSec > 0.0) {
                    [NSThread sleepForTimeInterval:sleepSec];
                }
            }
            return false;
        }

        // Pre-macOS 12.3 fallback: wait until CGGetActiveDisplayList reports the display.
        while ([[NSProcessInfo processInfo] systemUptime] < deadline) {
            CGDirectDisplayID activeDisplays[kMaxDisplays];
            uint32_t displayCount = 0;
            if (CGGetActiveDisplayList(kMaxDisplays, activeDisplays, &displayCount) == kCGErrorSuccess) {
                for (uint32_t i = 0; i < displayCount; i++) {
                    if (activeDisplays[i] == (CGDirectDisplayID) display_id) {
                        [NSThread sleepForTimeInterval:0.15];
                        return true;
                    }
                }
            }
            [NSThread sleepForTimeInterval:0.05];
        }
        return false;
    }
}
