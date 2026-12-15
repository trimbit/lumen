# Lumen Architecture & Technical Deep Dive

This document describes Lumen's macOS Apple Silicon streaming architecture,
subsystem internals, and key source files. For installation and user
configuration, see [README.md](../README.md).

---

## High-Level Pipeline Overview

```text
Moonlight or Browser (/play) Client connects (e.g., 2560x1440@120Hz)
  │
  ├─ Virtual Display (CGVirtualDisplay via vd_helper subprocess, macOS 14+)
  │    ├─ Activates display via SkyLight & enforces extend mode
  │    ├─ Selects Retina/HiDPI geometry & bounded ColorSync identity
  │    └─ Enables 10x (1000-nit) reference EDR on macOS 15+ when HDR requested
  │
  ├─ Video Pipeline
  │    ├─ ScreenCaptureKit (SCStream) captures virtual display (NV12 / P010 IOSurface)
  │    ├─ Optional 2-pass Metal luminance analyzer (HDR10+ / Dolby Vision RPU)
  │    ├─ Native VTCompressionSession (H.264 / HEVC / AV1, zero-copy CVPixelBuffer)
  │    ├─ Parallel capture/encode threads + bounded 2-frame async backpressure
  │    └─ Moonlight UDP (with dynamic/auto FEC & video pacing) or WebRTC DTLS-SRTP
  │
  ├─ Audio Pipeline
  │    ├─ Core Audio System Tap (macOS 14.2+, drift compensation & host mute)
  │    ├─ ScreenCaptureKit minimal SCStream fallback (macOS 12.3+)
  │    ├─ TPCircularBuffer → FEC-aligned silence gate → Opus → Network
  │    └─ Client microphone stream → mic_mixer → CoreAudio AUHAL virtual mic
  │
  ├─ Input & Desktop Services
  │    ├─ Keyboard: Moonlight keycodes / native Caps Lock & media keys → CGEventPost
  │    ├─ Mouse / Touch: Virtual display coordinates → CGWarpMouseCursorPosition
  │    ├─ Gamepad (optional): IOHIDUserDevice virtual HID reports → IOKit / SDL
  │    ├─ Clipboard & Files: Foundation 0x5508 pasteboard sync + /api/files/* sandbox
  │    └─ Web UI & Signaling: HTTPS listener on :47990
  │
  └─ Last client disconnects
       └─ vd_helper receives SIGTERM and destroys the virtual display
```

---

## Key Source Files

### macOS Platform Subsystem

| File(s) | Responsibility |
|---------|----------------|
| `src/platform/macos/vt_encoder.h` / `.mm` | Native `VTCompressionSession` encoder — async callback output, `kMaxInFlight = 2` backpressure, zero-copy IOSurface `CVPixelBuffer` submission, AVCC/HVCC → Annex-B framing, HDR10 ST.2086/CLLI metadata, `MaxKeyFrameInterval = INT_MAX`, live bitrate control, and race-free teardown |
| `src/platform/macos/av_audio.h` / `.mm` | Core Audio System Tap (macOS 14.2+) with clock drift compensation, host-mute support, and lock-free consumer wakeup (`audio_capture.h`, `audio_consumer_gate.h`, `coreaudio_helpers.h`), plus AVFoundation device capture |
| `src/platform/macos/sc_audio.h` / `.m` | ScreenCaptureKit system audio capture fallback (macOS 12.3+) — minimal `SCStream` converting non-interleaved Float32 PCM into `TPCircularBuffer` |
| `src/platform/macos/microphone.mm` | Unified audio source fallback chain (Core Audio Tap → ScreenCaptureKit → AVFoundation) plus client-mic CoreAudio AUHAL output mixer |
| `src/platform/macos/virtual_display.h` / `.m` & `vd_helper.m` | On-demand `CGVirtualDisplay` subprocess lifecycle, SkyLight activation, Retina/HiDPI geometry (`virtual_display_geometry.*`), and bounded ColorSync identity (`virtual_display_identity.h`) |
| `src/platform/macos/display.mm` & `sc_capture.h` / `.m` | Virtual display detection, zero-copy `CVPixelBuffer` capture, 10-bit EDR/HDR10 capture, and idle frame / dirty-rect filtering |
| `src/platform/macos/hdr_capture.h`, `hdr_dynamic_metadata.*`, `hdr_luminance_analyzer.*` | EDR mastering luminance derivation, zero-copy 2-pass Metal compute luminance analysis, HDR10+ ST 2094-40 Type-35 prefix SEI, and Dolby Vision 8.1/8.4 `UNSPEC62` RPU generation |
| `src/platform/macos/input.mm`, `keyboard_input.h`, `unicode_input.h` | Dynamic virtual display targeting, native Caps Lock toggle/input-source switching, volume/media transport keys, and Unicode input |
| `src/platform/macos/hid_gamepad.h` / `.m` | Optional virtual USB gamepad via `IOHIDUserDevice` with generic VID/PID for SDL IOKit HID compatibility |
| `src/platform/macos/clipboard.mm` | Bidirectional macOS pasteboard sync for Foundation `0x5508` (UTF-8 text, PNG images, and Finder file URLs) |
| `src/platform/macos/get_display_origin.m` | Utility to query a display's screen origin for app launch scripts |

### Core & Cross-Platform Modules

| File(s) | Responsibility |
|---------|----------------|
| `src/video.h` / `.cpp` & `src/cbs.h` / `.cpp` | Native `VTCompressionSession` integration (`h264_vt`/`hevc_vt`/`av1_vt`), raw-buffer CBS VUI validation/patching, `PARALLEL_ENCODING`, and staged idle FPS ramp-down |
| `src/audio_silence_gate.h` & `src/audio.h` / `.cpp` | Cross-platform `silence_gate_t` (`1000 ms` initial warmup, `500 ms` silence hangover, 4-packet audio FEC block alignment, `CONTINUOUS_AUDIO` bypass) |
| `src/abr.*`, `src/video_fec.*`, `src/video_pacing.h` | Adaptive bitrate (host ceiling clamping/restoration), sliding-window Reed-Solomon dynamic/auto video FEC, and UDP large-frame video pacing |
| `src/hdr_negotiation.h` | Dynamic HDR RTSP negotiation (`X-SS-Dynamic-HDR`) |
| `src/clipboard.*`, `src/clipboard_file_offer.*`, `src/clipboard_file_pull.*` | Foundation `0x5508` clipboard protocol and paired mTLS chunked file offer/pull endpoints |
| `src/web_files/web_files.h` / `.cpp` | Zero-host-dependency sandboxed HTTPS `/api/files/*` transfer core (canonical path checks, symlink escape rejection, Windows reserved-name filtering, injected sensitive-path blacklist) |
| `src/webrtc/webrtc_protocol.*`, `webrtc_rtp.*`, `webrtc_host.*`, `src/webrtc_transport.*` | `libdatachannel` WebRTC transport split into pure protocol/SDP/ICE/TURN and RTP/RTCP/RTX cores plus a macOS host session bridge |
| `src_assets/common/assets/web/play/*` & `play.html` | Modular Vue 3 `/play` WebRTC client consuming `/api/webrtc/config` (`platform`, `apps`, `capabilities`) |
| `cmake/compile_definitions/macos.cmake` & `cmake/dependencies/common.cmake` | macOS frameworks (ScreenCaptureKit, VideoToolbox, Core Audio, Metal, IOKit), helper targets, and Opus include path fix |

---

## Subsystem Details

### 1. Virtual Display System (`CGVirtualDisplay`)

Lumen creates virtual displays on demand via Apple's private `CGVirtualDisplay`
API (macOS 14+), eliminating third-party virtual display apps.

**Why a dedicated subprocess (`vd_helper`)?** Creating a `CGVirtualDisplay`
directly inside the main streaming daemon hits TCC and WindowServer context
constraints. Spawning `vd_helper` isolates display ownership in a clean process:

1. Builds a `CGVirtualDisplayDescriptor` matching the requested resolution and
   geometry-derived Retina backing mode first so WindowServer selects the
   target HiDPI mode immediately upon creation.
2. Creates the `CGVirtualDisplay` and activates it via `SLSConfigureDisplayEnabled`
   (SkyLight private API).
3. Forces extend mode (macOS may otherwise auto-mirror new virtual displays,
   hiding them from `CGGetActiveDisplayList`).
4. Validates the resulting logical/pixel dimensions (`CGDisplaySetDisplayMode`
   is kept only as a native 1x fallback; HiDPI never relies on post-create mode
   switching).
5. Writes the display ID to stdout (consumed by Lumen) and `~/.config/sunshine/sunshine_vd_id`
   (usable by app launch scripts such as `scripts/launch_dolphin.sh`).
6. Stays alive holding the display reference until terminated with `SIGTERM`.

**Physical Dimensions & ColorSync Identity:** `CGVirtualDisplay` rejects
excessive pixel densities relative to declared physical size, so Lumen declares
a fixed 27-inch equivalent (`597×336 mm`) purely as display metadata. To prevent
macOS ColorSync from accumulating duplicate ICC profiles across sessions,
native 1x modes share a single product ID (`0x5678`), while HiDPI modes derive
a deterministic product ID from `(logical, backing)` geometry alone (excluding
refresh rate and HDR state).

### 2. Native System Audio Capture

1. **Primary — Core Audio System Tap (`av_audio.mm`, macOS 14.2+):** Captures
   desktop audio directly with clock drift compensation, host-audio mute
   support, and lock-free consumer wakeup (`audio_consumer_gate.h`) into
   `TPCircularBuffer`.
2. **Fallback — ScreenCaptureKit (`sc_audio.m`, macOS 12.3+):** Opens a minimal
   `64×64@1fps` `SCStream` with `capturesAudio = YES` and
   `excludesCurrentProcessAudio = YES`, interleaving Float32 stereo PCM into
   `TPCircularBuffer`.
3. **Explicit Device Capture — AVFoundation:** Used when `audio_sink` specifies
   a physical or virtual audio input device.

### 3. Native VideoToolbox Encoder & Parallel Pipeline

Lumen encodes directly with Apple's native `VTCompressionSession` API
(`src/platform/macos/vt_encoder.{h,mm}`), replacing FFmpeg's `videotoolboxenc`
wrapper:

- **Zero-copy IOSurface submission:** Passes ScreenCaptureKit `CVPixelBuffer`s
  directly (`NV12` 8-bit video/full range, `P010` 10-bit HDR10) with native
  AVCC/HVCC → Annex-B conversion and raw-buffer CBS VUI patching.
- **Parallel capture & encode (`PARALLEL_ENCODING`):** Decouples frame capture
  from encoding so encoder variance does not stall capture callbacks.
- **Bounded async backpressure (`kMaxInFlight = 2`) & monotonic wall-clock
  PTS:** Prevents queue buildup and latency ratcheting across
  `120Hz → 60Hz → 1Hz idle → 120Hz` transitions.
- **On-demand IDR only (`MaxKeyFrameInterval = INT_MAX`):** Prevents Apple
  Silicon VideoToolbox from inserting unsolicited periodic keyframes every ~2s.
- **Apple Silicon H.264 reference buffer fix:** Setting
  `kVTCompressionPropertyKey_ReferenceBufferCount = 1` on Apple Silicon H.264
  forces every frame to become an IDR (~10x frame size), whereas leaving it
  unset can stall M1 after the initial IDR. Lumen sets
  `ReferenceBufferCount = max(2, numRefFrames)` for H.264 and `1` for HEVC.

### 4. Adaptive Bitrate (ABR), Dynamic/Auto FEC & Video Pacing

- **Live VideoToolbox Bitrate Control:** Applies `VTSessionSetProperty` updates
  for `AverageBitRate` without tearing down the encoder. HEVC adds sustained
  (1 second) and peak (200 ms) `DataRateLimits`, falling back to the sustained
  window if dual limits are unsupported. H.264 uses `AverageBitRate` alone.
- **WebRTC pacing:** A 50 ms spread target yields to the 700/350 Mbps clean/lossy
  paced rate ceilings. The pacer serves at most one RTX turn (2 ms rounded to
  whole packets, up to a 24 KiB burst target) per video chunk under contention.
  History holds 4096 packets; pending repairs expire after 32 ms and are limited
  to 32 ms of serialization or 256 packets. An IDR retires the previous chain.
  `rtx` counts successful track handoffs; `rtx_queued`, `rtx_built`, `rtx_dedup`,
  `rtx_dropped` and `rtx_miss` distinguish demand from actual retransmission.
  `/play` acknowledges the first displayed frame independently of stats polling.
- **Dynamic & Auto Video FEC (`src/video_fec.*`):** Supports Foundation FEC
  negotiation (`a=x-ss-video[0].fecControlVersion:1`, `0x5510`, `0x5506`) and
  host-side `auto_fec` fallback via a zero-allocation 10-second sliding
  peak-loss window with doubling hysteresis backoff (up to 160s), reaching `0%`
  parity on lossless LAN links and omitting trailing zero-padding on final
  shards.
- **UDP Large-Frame Video Pacing (`src/video_pacing.h`):** Smoothly spreads
  UDP bursts for encoded frames exceeding `video_pacing_threshold` bytes
  (default `65536`) across the frame interval.
- **ABR Host Ceiling Preservation (`src/abr.*`):** Preserves client
  `client_min_kbps` / `client_max_kbps` bounds across runtime `max_bitrate`
  changes while respecting WebRTC caps.

### 5. HDR / EDR Stack

See [docs/macos-hdr.md](macos-hdr.md) for the complete macOS 15+ HDR/EDR
architecture, supported formats (HDR10, HDR10+, HLG, Dolby Vision 8.1/8.4,
HEVC 4:4:4 10-bit), player configuration, and HDCP/DRM limitations.

### 6. Idle Bandwidth & Power Optimizations

- **Staged Idle FPS Ramp-Down & Micro-Motion Throttling:** With
  `minimum_fps_target = 0`, static screens ramp down to 5 FPS after 2 seconds
  and 0.25 FPS (1 frame every 4 seconds) after 10 seconds. Idle ScreenCaptureKit
  callbacks without new content are ignored, and tiny non-interactive dirty
  regions (e.g., blinking carets or sidebar spinners) stay throttled until user
  input or substantial visual change arrives.
- **FEC-Aligned Audio Silence Gate (`src/audio_silence_gate.h`):** Unless the
  client sets `CONTINUOUS_AUDIO`, holds a `1000 ms` initial warmup and `500 ms`
  trailing hangover (`~-80 dBFS`), then halts Opus + 4:2 RS FEC output cleanly
  on a 4-packet `RTPA_DATA_SHARDS` boundary with zero-delay wakeup.

### 7. Virtual HID Gamepad (`IOHIDUserDevice`)

When AMFI is disabled and `hid_entitlements.plist` is attached, Lumen exposes a
generic virtual USB gamepad (`VID 0x1209` / `PID 0x5853`, 16 digital buttons,
4 stick axes + 2 triggers). A generic VID/PID is chosen deliberately so SDL uses
its IOKit HID backend directly instead of deferring to Apple's Game Controller
framework (which ignores `IOHIDEventDummyService`).

### 8. Browser WebRTC (`/play`) & Sandboxed File Transfer

- **WebRTC Core (`src/webrtc/`):** Uses `libdatachannel` (`libjuice` ICE,
  `libsrtp`, `usrsctp`) for AV1/H.265/H.264 video up to 500 Mbps, configurable
  Opus audio, RTX retransmission cache, RTCP NACK/PLI/FIR/RR handling,
  input/clipboard data channels, and remote/local synced cursor shapes. See
  [docs/webrtc-public-direct.md](webrtc-public-direct.md) for STUN/TURN and
  remote deployment details.
- **Sandboxed File Transfer (`src/web_files/`):** Confined by default to
  `~/Downloads/Lumen` (`web_file_transfer_dir`). Optional `$HOME` browsing
  requires explicit `web_files_allow_home = enabled` and enforces canonical path
  validation, symlink escape checks, and a sensitive-path blacklist.

### 9. macOS Build Fixes

Building Sunshine derivatives with modern macOS Command Line Tools requires
working around several toolchain quirks (handled automatically by
`scripts/build.sh`):

1. **SDK C++ Headers:** `/Library/Developer/CommandLineTools/usr/include/c++/v1/`
   may contain only a marker file; Lumen passes `-nostdinc++ -cxx-isystem "$SDK_PATH/usr/include/c++/v1"`
   and `-DCMAKE_OSX_SYSROOT="$SDK_PATH"`.
2. **OpenSSL 3 Headers:** Explicitly adds `$(brew --prefix openssl@3)/include`
   to C/C++ flags and sets `OPENSSL_ROOT_DIR`.
3. **Opus Include Path:** `cmake/dependencies/common.cmake` resolves the parent
   include directory so `#include <opus/opus_multistream.h>` compiles cleanly.

For maintainer details on cross-platform shared modules, see
[docs/dual-platform-sync.md](dual-platform-sync.md).
