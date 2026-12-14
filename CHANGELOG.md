# Changelog

All notable changes to Lumen will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [0.2.1] - 2026-12-14

### Added
- **WebRTC macOS Link-Layer QoS**: Set `SO_NET_SERVICE_TYPE` (`NET_SERVICE_TYPE_VI`
  for video, `NET_SERVICE_TYPE_VO` for audio) alongside RFC 8837 DSCP tagging in
  `libjuice`, matching the Moonlight transport path on macOS Wi-Fi.
- **Release Signing & Provenance Attestation**: Added pinned macOS signing and
  GitHub build provenance attestation support to the release workflow.

## [0.2.0] - 2026-12-13

### Added
- **WebRTC Background FPS Cap & Temporary Bitrate Scaling**: Added a background
  FPS limit option in `/play` with per-session WebRTC FPS capping and automatic
  temporary encoder bitrate scaling while backgrounded.
- **Expanded `/play` Virtual Buttons & Zoom Presets**: Expanded the on-screen
  virtual button key selector to cover the full server keyboard and added quick
  zoom presets.
- **Pipeline Stage Telemetry**: Added stage timing and split backpressure/JIT
  statistics for diagnosing macOS capture-to-encode latency.

### Changed
- **VideoToolbox Encoding & Rate-Control Tuning**:
  - Disabled the macOS `RealTime` governor on high-pixel-rate HEVC streams,
    aligned SDR colorimetry, enabled H.264 low-latency rate control, and tuned
    JIT lead and 4K micro-idle P-frame thresholds.
  - Inlined HEVC SEI/UNSPEC62 metadata, improved micro-idle sustain, and scaled
    HEVC `DataRateLimits` to `1.40x` at high bitrates.
- **Stream Transport & Dynamic FEC Performance**: Optimized macOS UDP
  `send_batch`, packet pacing, Reed-Solomon caching, and dynamic FEC bitrate
  re-budgeting; avoided LAN pacing jitter on zero-loss paths and deduplicated
  active FEC logging.
- **Documentation**: Rewrote `README.md` / `README.zh-CN.md` structure to
  clarify prebuilt Release installation, TCC permission setup, client options,
  and security boundaries.

### Fixed
- **H.264 & VideoToolbox Rate-Control Stability**: Omitted H.264
  `DataRateLimits` to avoid the Apple Silicon scene-cut latch bug, fixed
  VideoToolbox rate-control frame drops, and prevented spurious HDR10+
  activation.
- **Session Teardown & HTTPS Responsiveness**: Prevented port `47984` HTTPS
  hangs on session teardown and TLS close, made microphone redirect
  initialization lazy and bounded, and moved RTSP session cleanup to an async
  reaper.
- **macOS Tray Thread Safety**: Dispatched `tray_update` AppKit UI mutations
  onto the main queue.

## [0.1.0] - 2026-12-07

### Added
- **Standalone macOS Apple Silicon Releases**: Added automated GitHub Actions
  release workflow (`.github/workflows/release.yml`) bundling all Homebrew
  runtime libraries into `Lumen.app/Contents/Frameworks/` and publishing
  `.dmg`, `.zip`, and `SHA256SUMS.txt` on `v*` tags.
- **Native macOS VideoToolbox Pipeline (`VTCompressionSession`)**: Zero-copy
  IOSurface `CVPixelBuffer` capture-to-encode pipeline supporting H.264 (with
  Apple Silicon reference-buffer IDR fix), HEVC (including 4:4:4 10-bit), and
  AV1 (hardware-capable Apple Silicon), bounded 2-frame async backpressure,
  monotonic wall-clock PTS, parallel capture/encode threads, and mid-stream
  bitrate updates without session teardown.
- **On-Demand SDR & HDR/EDR Virtual Displays (`vd_helper`)**: Automatic
  `CGVirtualDisplay` creation and teardown per streaming session, HiDPI/Retina
  scaling (global and per-client overrides), bounded ColorSync display identity
  to prevent ICC profile buildup, and macOS 15+ 10x (1000-nit) reference EDR
  mode with HDR10, HDR10+ (Metal luminance analyzer), HLG, and Dolby Vision
  8.1/8.4 negotiation.
- **Native System Audio & Client Microphone**: Zero-config macOS system audio
  capture via Core Audio System Tap (macOS 14.2+) with clock drift compensation
  and host mute, automatic ScreenCaptureKit fallback, FEC-aligned audio silence
  gating, and client-to-host microphone mixing via CoreAudio AUHAL.
- **Built-In WebRTC Browser Client (`/play`)**: Browser streaming over HTTPS
  with AV1/H.265/H.264 up to 500 Mbps, display fit modes (`contain`/`cover`/`fill`),
  built-in and custom scene presets, configurable Opus audio, STUN/TURN with
  Coturn HMAC-SHA1 ephemeral credentials, remote/local cursor sync, iOS-style
  touch/pen passthrough, customizable on-screen button overlays, floating HUD
  themes, clipboard sync, microphone passthrough, and PWA fullscreen support.
- **Sandboxed Web File Transfer & Foundation Clipboard Sync**: Chunked HTTPS
  upload/download in `/play` defaulting to `~/Downloads/Lumen` (with explicit
  `web_files_allow_home = enabled` opt-in for `$HOME` access), plus
  bidirectional Foundation `0x5508` text, PNG, and Finder file/folder sync.
- **Adaptive Bitrate, Dynamic/Auto FEC & Idle Optimizations**: Host-ceiling
  preserving ABR, sliding-window Reed-Solomon dynamic/auto video FEC, large-frame
  UDP video pacing, and staged idle FPS ramp-down (`5 FPS` -> `0.25 FPS`).
- **Native macOS Input & Optional Virtual HID Gamepad**: Native Caps Lock /
  input-source and media-key handling, plus optional `IOHIDUserDevice` virtual
  USB controller support.
- **Open-Source Governance & Bilingual Documentation**: Added English
  `README.md`, Simplified Chinese `README.zh-CN.md`, `docs/architecture.md`,
  `docs/launchagent/com.lumen.stream.plist.example`, `SECURITY.md`,
  `CONTRIBUTING.md`, `CODE_OF_CONDUCT.md`, `CHANGELOG.md`, and expanded
  GPLv3 §5(a) / third-party `NOTICE`.

### Changed
- **Pure `GPL-3.0-only` Licensing**: Removed AGPL-licensed `libdisplaydevice`
  and `@lizardbyte/shared-web` dependencies so the entire project builds and
  ships cleanly under `GPL-3.0-only`.
- **Dedicated macOS Bundle Identifier**: Updated `CFBundleIdentifier` to
  `io.github.trimbit.lumen` (existing users upgrading from
  `dev.lizardbyte.lumen` will need to re-grant macOS Privacy & Security TCC
  permissions once).
- **Streamlined Homebrew Build Dependencies**: `install.sh --deploy` now
  installs only the required Homebrew formulas without unnecessary `icu4c@78`
  or `llvm` dependencies.
- **macOS Startup & Xcode 16 Compatibility Fixes**:
  - Lazily initialize `/api/files/*` sandbox cleanup on first file-transfer
    request so macOS `~/Downloads` TCC prompts never block Web UI startup on
    port `47990`.
  - Replaced floating-point `std::from_chars` in `hdr_capture.h` and
    `hdr_negotiation.h` with strict `std::strtod` parsing for Xcode 16 /
    macOS 15 Apple libc++ compatibility.
- **Safer Out-of-the-Box Defaults**:
  - `upnp` now defaults to `disabled` (explicit opt-in).
  - `/play` Web file transfer defaults to `~/Downloads/Lumen` instead of
    exposing `$HOME` automatically; full `$HOME` browsing requires
    `web_files_allow_home = enabled`.

### Security
- Hardened `/api/files/*` sandbox with canonical path enforcement, symlink
  escape rejection, and sensitive-path blacklisting.
- Masked TURN shared secrets in `GET /api/config` and issued short-lived
  HMAC-SHA1 TURN credentials per `/play` session.
- Documented security boundaries for `:47990`, WebRTC public deployment, and
  optional AMFI configuration in `SECURITY.md` and
  `docs/webrtc-public-direct.md`.
