# Lumen

**Native macOS game streaming, built for Apple Silicon.**

Lumen is a fork of [Sunshine](https://github.com/SunshineStream/Sunshine) that fixes macOS support from the ground up. Stream your Mac's display to any [Moonlight](https://moonlight-stream.org/) client — TV, phone, tablet, another PC — with native system audio, automatic virtual display management, and hardware-accelerated encoding.

Tested on **M4 Mac Mini (16GB RAM)** — native macOS `VTCompressionSession` hardware encoding (~4.8ms average per-frame encode latency at 1440p120 HEVC with zero lag ratchet).

---

## Why Lumen?

Upstream Sunshine has significant issues on macOS:

| Problem | Sunshine (upstream) | Lumen |
|---------|-------------------|-------|
| **Build on macOS** | Fails with C++ toolchain errors on modern Xcode/CLT | Builds cleanly with automated dependency management |
| **System audio** | No capture — requires BlackHole virtual audio device | Native Core Audio System Tap (macOS 14.2+) with ScreenCaptureKit fallback — zero-config, no extra software |
| **Virtual displays** | Manual setup with BetterDisplay ($15 app) | Automatic — creates/destroys virtual displays on connect/disconnect |
| **Gamepad support** | None on macOS | Virtual HID gamepad via IOHIDUserDevice (works with Dolphin, Steam, etc.) |
| **H.264 encoding** | All-IDR bug on Apple Silicon (every frame is a keyframe) | Fixed — proper P-frame generation, 3x bandwidth reduction |
| **Encoder performance** | Capture and encode on same thread | Parallel capture/encode pipeline |

---

## Features

- **Zero-config system audio** — Captures desktop audio natively via macOS Core Audio System Tap (macOS 14.2+, with drift compensation, host-mute support, and lock-free wakeup), falling back automatically to ScreenCaptureKit. No BlackHole, no Soundflower, no virtual audio devices required for host audio.

- **Automatic virtual displays** — When a Moonlight client connects, Lumen creates a virtual display matching the client's requested resolution and refresh rate (e.g., 4K@60Hz). When the last client disconnects, the virtual display is destroyed. No third-party display managers needed.

- **Hardware-accelerated encoding** — Native macOS `VTCompressionSession` H.264 and HEVC encoding (directly submitting IOSurface `CVPixelBuffer`s without FFmpeg `videotoolboxenc`). On Apple M4, 1440p120 HEVC encodes in ~4.8ms average with bounded 2-frame async backpressure and zero lag ratchet across framerate transitions.

- **Native macOS keyboard & media keys** — Supports native Caps Lock state toggling / input-source switching and volume/media transport keys (`src/platform/macos/keyboard_input.h`, `input.mm`).

- **Virtual gamepad** — Creates a system-wide virtual HID gamepad that appears as a real controller to any application. Works with SDL-based games, Dolphin Emulator, Steam, Ryujinx, and more. Requires one-time security configuration (see [Gamepad Setup](#gamepad-setup-optional)).

- **Client microphone streaming** — Receives client microphone audio and routes/mixes it into a virtual macOS microphone device (e.g., BlackHole 2ch or configured `virtual_sink`) via CoreAudio AUHAL (`stream_mic = enabled`).

- **Bidirectional clipboard sync & cross-device file copy/paste** — Foundation Sunshine (`0x5508`) text, PNG, and Finder `Cmd+C` / `Cmd+V` file/folder synchronization (`kind 4` / `kind 5` offers + paired HTTPS `Range` downloads) with the macOS pasteboard (`clipboard_sync = enabled`).

- **Adaptive bitrate, dynamic FEC, video pacing & idle bandwidth savings** — Mid-stream native `VTCompressionSession` bitrate updates (`AverageBitRate` + `1.5x/2.0s DataRateLimits`), host `max_bitrate` ABR ceiling recomputation & range restoration (`apply_host_ceiling`), sliding-window auto video FEC with hysteresis backoff (`0%` on zero-loss LAN with trailing zero-padding omitted), large-frame UDP video pacing (`video_pacing_threshold`), staged idle FPS ramp-down, and FEC-aligned audio silence gating.

- **On-demand HDR/EDR virtual displays & dynamic HDR** — Apple Silicon macOS 15+ creates an on-demand 10x (1000-nit) EDR virtual display when clients request HDR (`capture_dynamic_range_macos = auto`), supporting HDR10, HDR10+, HLG, Dolby Vision 8.1/8.4, and HEVC 4:4:4 10-bit with seamless SDR fallback (see [macOS HDR/EDR Guide](docs/macos-hdr.md)).

- **Low latency** — Native async `VTCompressionSession` pipeline with bounded 2-frame in-flight backpressure, zero B-frame reordering, and monotonic wall-clock PTS for consistent latency across 120Hz/60Hz/idle transitions.

- **Built-in WebRTC browser client (`/play`)** — Stream directly to any modern web browser via `https://<host>:47990/play` with hardware-decoded H.265/H.264 video, configurable stereo Opus audio (bitrate, packet duration, VBR, silence suppression with RTP clock resync), configurable STUN/TURN ICE (including Coturn HMAC-SHA1 ephemeral credentials), optional packet-loss-driven ABR (off by default, aligned with Foundation Sunshine) & optional weak-network adaptive encode-resolution scaling (preserves host virtual display layout), toggleable remote/local synced macOS cursor mode (hash-cached native cursor shapes without mutating Moonlight host cursor config), Moonlight-compatible binary input (`input::passthrough`), iOS-style native touch/pen passthrough with momentum scrolling, customizable on-screen button overlays with profiles & import/export, clipboard sync, microphone passthrough, sandboxed HTTPS file transfer (drag-and-drop chunked upload up to 100 MiB + streaming download drawer defaulting to `~/Downloads/lumen/webplay`, retaining `$HOME` browsing with hardened sensitive-path blacklists and write restrictions), customizable floating HUD & Obsidian/Violet theme appearance (accent color, panel opacity & blur, presets, movable layout), and PWA fullscreen support. Reuses Lumen's multi-session capture/encode pipeline so Moonlight clients and web browsers can connect simultaneously and coexist on the same virtual display.

---

## Requirements

- **macOS 14 (Sonoma) or later** — required for CGVirtualDisplay API
- **Apple Silicon Mac** (M1/M2/M3/M4) — ARM64 only
- **Moonlight client** on your target device — [moonlight-stream.org](https://moonlight-stream.org/)

---

## Quick Install

```bash
git clone https://github.com/saxlamen/Lumen.git
cd Lumen
./install.sh --deploy
```

The install script is an explicit deployment command. It handles everything:
1. Checks macOS version, architecture, and that Homebrew (`brew`) is installed
2. Installs any missing build dependencies via Homebrew:
   - `cmake` — build system
   - `boost` — C++ utility libraries (Asio, Log, Process, Locale)
   - `pkg-config` — library path resolution
   - `openssl@3` — TLS/SSL for HTTPS web UI and RTSP
   - `opus` — audio codec for streaming
   - `llvm` — Clang/LLVM toolchain
   - `doxygen` — documentation generation (build requirement)
   - `graphviz` — documentation graphs (build requirement)
   - `node` — web UI build (Vue 3 + Vite)
   - `icu4c@78` — Unicode support (Boost.Locale dependency)
   - `miniupnpc` — UPnP port mapping for NAT traversal
3. Detects the correct macOS SDK path and C++ header location
4. Configures cmake with all necessary flags (see [macOS Build Fixes](#macos-build-fixes) for why this is needed)
5. Builds incrementally in `build-deploy/` via `scripts/build.sh` (`nice -n 10`, defaulting to `hw.ncpu - 2` parallel jobs so active streams stay smooth)
6. Stages, signs, verifies, and installs `Lumen.app` and assets to `~/.local/share/lumen/` (with automatic timestamped backups)
7. Creates default configuration only when no existing configuration is present
8. Creates a read-only `lumen` launch command in `~/.local/bin/`

Upgrades preserve `sunshine.conf`, `apps.json`, Web UI credentials, and paired
clients. Use `./install.sh --deploy --reset-config` only when you intentionally want new
default configuration; timestamped backups are created first.

After installation, grant these macOS permissions when prompted:
- **Screen Recording** (System Settings > Privacy & Security > Screen Recording)
- **Accessibility** (System Settings > Privacy & Security > Accessibility)

---

## Homebrew Installation

> **Note:** The legacy `saxlamen/lumen-local` Homebrew tap is deprecated/unavailable upstream; prefer building from source with `./install.sh --deploy`.

For users with an existing Homebrew setup, Lumen previously shipped as a tap:

```bash
# Add the Lumen tap
brew tap saxlamen/lumen-local

# Install Lumen (builds from source)
brew install saxlamen/lumen-local/lumen
```

### Managing the Service

```bash
# Start Lumen at login
brew services start lumen

# Stop the service
brew services stop lumen

# Restart after config changes
brew services restart lumen
```

### Upgrading

When a new version is pushed to GitHub, simply run:

```bash
brew upgrade saxlamen/lumen-local/lumen
```

### Uninstall

```bash
brew uninstall saxlamen/lumen-local/lumen
brew untap saxlamen/lumen-local
```

### How It Works

The Homebrew formula (`packaging/lumen.rb`):
1. Clones the Lumen GitHub repository
2. Installs build dependencies via Homebrew
3. Runs cmake with appropriate flags for Homebrew's environment
4. Builds the `sunshine` binary and `vd_helper`
5. Installs to `/opt/homebrew/opt/lumen/bin/`
6. Signs binaries with `codesign` for Gatekeeper compatibility
7. Sets up a launchd service for background operation

### Configuration

After installation, edit `~/.config/sunshine/sunshine.conf` for runtime settings. The Homebrew-installed binary reads from this same location as the git-based install.

---

## Usage

### Start Lumen

```bash
lumen
```

Or if `~/.local/bin` isn't in your PATH:

```bash
~/.local/bin/lumen
```

### Pair with Moonlight

1. Open the Lumen web UI at **https://localhost:47990**
2. Log in with the credentials you set during installation
3. Open Moonlight on your client device
4. Moonlight will discover Lumen automatically via mDNS
5. Enter the PIN shown in Moonlight into the Lumen web UI
6. Connect — a virtual display is created automatically at your client's resolution

### Stop Lumen

Press `Ctrl+C` in the terminal, or quit from the system tray icon.

---

## Configuration

Config files live in `~/.config/sunshine/`:

| File | Purpose |
|------|---------|
| `sunshine.conf` | Runtime settings (bitrate, audio source, encoder, etc.) |
| `apps.json` | Applications visible in Moonlight's app list |
| `credentials/` | TLS certificates for HTTPS and client pairing (auto-generated) |

### Key Settings (sunshine.conf)

```ini
# Audio source — "system" uses Core Audio System Tap (macOS 14.2+) with ScreenCaptureKit fallback (recommended)
audio_sink = system

# Stream client microphone into a virtual macOS mic device (e.g., BlackHole 2ch)
stream_mic = enabled

# Maximum streaming bitrate in kbps
max_bitrate = 80000

# Host-driven adaptive bitrate / auto video FEC fallback (for standard Moonlight clients)
auto_bitrate = disabled
auto_fec = disabled

# Deep-idle minimum framerate (0 = staged ramp-down: 5 FPS after 2s -> 0.25 FPS after 10s)
minimum_fps_target = 0

# Minimum encoded frame size in bytes before UDP large-frame video pacing kicks in (0 disables; default 65536)
video_pacing_threshold = 65536

# Bidirectional Foundation clipboard sync (text, PNG, and cross-device files)
clipboard_sync = enabled

# Virtual display — "enabled" creates displays on-demand (recommended)
virtual_display = enabled

# Stream pixels per macOS logical point; 1.25 gives a larger, crisp Retina UI
virtual_display_scale = 1.25

# Optional per-client overrides. Use the Moonlight uniqueid from the Sunshine log.
# The global value above remains the default for clients not listed here.
virtual_display_scale_clients = 0123456789ABCDEF=1.5,ABCDEF0123456789=1.0

# UPnP port mapping for remote access
upnp = enabled

# Optional encode resolution cap (<width>x<height>); preserves aspect ratio
# max_stream_resolution = 2560x1440

# Mark audio/video packets with DSCP QoS tags (disable if Wi-Fi routers drop tagged packets)
dscp_tagging = enabled

# macOS HDR/EDR virtual display & ScreenCaptureKit dynamic range: auto (default) | sdr | hdr_local | hdr_canonical
capture_dynamic_range_macos = auto
# Optional HDR10 mastering overrides in cd/m² (-1 derives peak from host EDR headroom)
# hdr_max_luminance_macos = -1
# hdr_min_luminance_macos = -1
# hdr_max_cll_macos = -1
# hdr_max_fall_macos = -1

# Optional trusted TLS cert/key for the Web UI & /play WebRTC signaling (SNI-switched on :47990;
# leaves Moonlight pairing cert/pkey untouched so existing paired clients stay valid)
# web_cert = /path/to/fullchain.pem
# web_pkey = /path/to/privkey.pem

# Optional WebRTC (/play) ICE / STUN / TURN & UDP port range settings
# webrtc_ice_servers = stun:stun.example.com:3478,turn:turn.example.com:3478?transport=udp
# webrtc_turn_username =
# webrtc_turn_password =
# webrtc_turn_secret =
# webrtc_port_range = 48100-48120

# Optional default directory for /play sandboxed HTTPS file transfer (default: ~/Downloads/lumen/webplay).
# Browsing stays rooted at $HOME with hardened blacklists blocking credential/keychain/launchd/history
# paths (e.g. .ssh, .gnupg, .aws, .kube, .docker, .config/sunshine, Library/Keychains, Library/LaunchAgents,
# shell history files, and active Lumen cert/state paths); uploads additionally block Library/* and dotfiles.
# web_file_transfer_dir = ~/Downloads/lumen/webplay
```

### Adding Apps (apps.json)

Apps appear in Moonlight's launcher. Example for Dolphin Emulator:

```json
{
  "name": "Dolphin Emulator",
  "detached": [
    "~/.config/sunshine/scripts/launch_dolphin.sh"
  ],
  "prep-cmd": [
    {
      "do": "",
      "undo": "osascript -e 'tell application \"Dolphin\" to quit'"
    }
  ]
}
```

Launch scripts can use the virtual display position file (`/tmp/sunshine_vd_id`) to move app windows to the streaming display automatically. See `scripts/launch_dolphin.sh` for an example.

---

## Gamepad Setup (Optional)

Virtual gamepad support requires a one-time security configuration because it uses Apple's IOHIDUserDevice API with a restricted entitlement. **This is only needed if you want gamepad/controller support.** Keyboard and mouse input work without this step.

### Why This Is Needed

macOS restricts the creation of virtual HID devices to prevent malicious software from injecting fake input. Lumen creates a virtual gamepad that appears as a real USB controller to the system — this requires the `com.apple.developer.hid.virtual.device` entitlement, which Apple only allows with AMFI (Apple Mobile File Integrity) disabled.

**SIP (System Integrity Protection) does NOT need to be disabled** — only AMFI. This is a less invasive change that specifically allows ad-hoc signed binaries to use restricted entitlements.

### Steps

1. **Shut down your Mac** completely (not restart)

2. **Boot into Recovery Mode:**
   - **Apple Silicon:** Hold the **power button** until "Loading startup options" appears
   - Select **Options** > **Continue**

3. **Open Terminal** from the **Utilities** menu in Recovery Mode

4. **Disable AMFI** (allows restricted entitlements on ad-hoc signed binaries):
   ```bash
   nvram boot-args="amfi_get_out_of_my_way=1"
   ```

5. **Restart** your Mac normally

6. **Deploy Lumen normally.** `install.sh --deploy` signs the staged `Lumen.app` with the
   existing persistent `Lumen Local Development` identity and verifies the
   complete bundle before replacing the installed version.

That's it. The gamepad will now appear in any application as a generic USB controller. You can verify it's working by connecting from Moonlight with a controller and checking System Information > USB.

### Important Notes

- **AMFI disable persists across reboots** — you only need to do this once
- A normal build does not modify or sign the installed application.
- A deployed executable is signed once by `install.sh` with the same persistent
  identity. You do not need to recreate the identity or grant permissions again.
- The `lumen` launcher verifies the installed signature but never modifies it.
- **To re-enable AMFI later:** boot into Recovery Mode and run `nvram -d boot-args`
- **Without AMFI disabled, Lumen still works fully** — you just won't have gamepad support. Keyboard, mouse, virtual displays, audio, and all other features work normally.
- **Security note:** Disabling AMFI reduces one layer of macOS security. Only do this if you understand the implications and need gamepad support.

---

## Building From Source

For development and agent verification, use the build-only entry point:

```bash
./scripts/build.sh
```

It writes only to the current worktree's `build/` directory and never changes
the installed application, user configuration, credentials, launchd services,
or code-signing state. It also compiles `build/tests/test_sunshine`; execute C++
tests safely with `./scripts/test.sh` (which isolates `HOME` to prevent mock test
files from polluting `~/.config/sunshine`), and run Web UI unit tests with
`node --test tests/web/*.mjs`. Set `LUMEN_BUILD_TESTS=OFF` only when a
binary-only build is intentional.

To configure the same build manually:

### Prerequisites

```bash
# Install Homebrew if not already installed
/bin/bash -c "$(curl -fsSL https://raw.githubusercontent.com/Homebrew/install/HEAD/install.sh)"

# Install all build dependencies
brew install cmake boost pkg-config openssl@3 opus llvm doxygen graphviz node icu4c@78 miniupnpc
```

### Build

```bash
cd Lumen

# Detect macOS SDK path
SDK_PATH=$(xcrun --show-sdk-path)

mkdir -p build && cd build

cmake -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_DOCS=OFF \
  -DBUILD_WERROR=ON \
  -DOPENSSL_ROOT_DIR=$(brew --prefix openssl@3) \
  -DSUNSHINE_ASSETS_DIR="$PWD/assets" \
  -DSUNSHINE_ASSETS_DIR_DEF="$PWD/assets" \
  -DSUNSHINE_BUILD_HOMEBREW=OFF \
  -DSUNSHINE_ENABLE_TRAY=ON \
  -DBOOST_USE_STATIC=OFF \
  -DCMAKE_OSX_SYSROOT="$SDK_PATH" \
  -DCMAKE_CXX_FLAGS="-nostdinc++ -cxx-isystem $SDK_PATH/usr/include/c++/v1 -std=gnu++2b -I$(brew --prefix openssl@3)/include" \
  -DCMAKE_C_FLAGS="-I$(brew --prefix openssl@3)/include" \
  ..

make sunshine web-ui vd_helper -j$(sysctl -n hw.ncpu)
clang -framework CoreGraphics -o get_display_origin ../src/platform/macos/get_display_origin.m
```

### Run (Development & Live Testing)

If a background Lumen LaunchAgent (`com.lumen.stream`) is already running on macOS, unload it first to prevent port `47990`/`48010` and `sunshine.lock` conflicts:

```bash
# 1. Unload background service temporarily
launchctl unload ~/Library/LaunchAgents/com.lumen.stream.plist

# 2. Run local development binary
cd build
./lumen

# 3. When finished, restore background service
launchctl load ~/Library/LaunchAgents/com.lumen.stream.plist
```

---

## Networking

| Port | Protocol | Purpose |
|------|----------|---------|
| 47984-47990 | TCP | Control, RTSP, Web UI & `/play` signaling (HTTPS) |
| 47998-48010 | UDP | Moonlight video/audio streaming |
| 47990 | HTTPS | Web configuration UI, `/play` client, and file transfer APIs |
| Ephemeral / `webrtc_port_range` | UDP | WebRTC (`/play`) ICE media & data channels (configurable via `webrtc_port_range`, e.g. `48100-48120`) |

> **Security Note:** `:47990` currently serves both `/play` and full administrative/file-transfer endpoints behind the same HTTPS listener. Keep `:47990` on LAN/VPN rather than exposing it directly to the public internet (see [docs/webrtc-public-direct.md](docs/webrtc-public-direct.md)).

Lumen supports **UPnP** for automatic port mapping. For manual port forwarding, open the ports above on your router.

mDNS/DNS-SD is used for automatic discovery on the local network — Moonlight will find Lumen without any configuration.

---

## Troubleshooting

| Problem | Solution |
|---------|----------|
| "No screen capture permission" | Grant Screen Recording in System Settings > Privacy & Security |
| No audio in stream | Ensure `audio_sink = system` in `sunshine.conf` and System Audio Recording / Screen Recording permissions are granted |
| Black screen / no video | Check that the virtual display was created (look for "Created virtual display" in logs) |
| Gamepad not detected | Ensure AMFI is disabled and binary is signed (see [Gamepad Setup](#gamepad-setup-optional)) |
| High latency or stutter | Check Wi-Fi/network loss, try toggling `dscp_tagging = disabled` if your router drops tagged packets, or cap resolution via `max_stream_resolution` (native `VTCompressionSession` HEVC encodes 1440p120 in ~4.8ms avg on M4) |
| Build fails with C++ include errors | The install script handles this automatically. If building manually, ensure `-nostdinc++` and `-cxx-isystem` flags point to your SDK's C++ headers (see [macOS Build Fixes](#macos-build-fixes)). |
| `libminiupnpc` not found | Run `brew install miniupnpc` |
| App opens on wrong display | Launch scripts should use `/tmp/sunshine_vd_id` to find the virtual display position. See `scripts/launch_dolphin.sh`. |
| HDR looks flat / desktop looks like SDR | macOS Reference EDR keeps SDR UI at ~100 nits; test with real HDR content (e.g., IINA with *Enable HDR support* ON and *Enable tone mapping* OFF). DRM platforms (Netflix/Apple TV+) require physical HDCP and fall back to SDR on virtual displays. See [docs/macos-hdr.md](docs/macos-hdr.md). |

### Viewing Logs

Lumen outputs logs to the terminal. To save logs to a file:

```bash
lumen 2>&1 | tee ~/lumen.log
```

---

## Technical Details

### Architecture Overview

```
Moonlight Client connects (e.g. 1920x1080@60Hz)
  │
  ├─ Virtual Display created via CGVirtualDisplay (private API, macOS 14+)
  │    └─ vd_helper subprocess holds display reference
  │    └─ Display appears in System Settings > Displays
  │
  ├─ Video Pipeline
  │    └─ ScreenCaptureKit (SCStream) captures virtual display at client's requested fps
  │    └─ IOSurface CVPixelBuffer (NV12/P010) → Native VTCompressionSession (H.264/HEVC hardware encoder)
  │    └─ Parallel encode pipeline (capture thread decoupled from encode thread, bounded 2-frame async backpressure)
  │    └─ Network stream → Moonlight client
  │
  ├─ Audio Pipeline
  │    └─ Core Audio System Tap (macOS 14.2+, preferred, with drift compensation & host mute)
  │    └─ ScreenCaptureKit minimal SCStream fallback (macOS 12.3+, 64x64@1fps video + audio)
  │    └─ TPCircularBuffer (lock-free consumer wakeup) → FEC-aligned silence gate → Opus encoding → Network stream
  │
  ├─ Input Pipeline
  │    └─ Keyboard: Moonlight keycodes → macOS virtual keycodes / native Caps Lock & media keys → CGEventPost
  │    └─ Mouse: Absolute/relative → CGWarpMouseCursorPosition (virtual display coords)
  │    └─ Gamepad: IOHIDUserDevice virtual HID reports → SDL/Game Controller framework
  │
  └─ Client disconnects
       └─ Virtual display destroyed (vd_helper SIGTERM'd)
```

### What We Changed (Key macOS & Core Files)

#### Key macOS Platform Files

| File | Purpose |
|------|---------|
| `src/platform/macos/vt_encoder.h` / `.mm` | Native macOS `VTCompressionSession` encoder — async callback output, `kMaxInFlight = 2` backpressure, zero-copy IOSurface `CVPixelBuffer` submission, AVCC/HVCC → Annex-B conversion, HDR10 ST.2086/CLL metadata, `MaxKeyFrameInterval = INT_MAX`, live bitrate control, and race-free teardown |
| `src/platform/macos/av_audio.h` / `.mm` | Core Audio System Tap (macOS 14.2+) with drift compensation, host-mute support, and lock-free consumer wakeup (`audio_capture.h`, `audio_consumer_gate.h`, `coreaudio_helpers.h`), plus AVFoundation device capture |
| `src/platform/macos/sc_audio.h` / `.m` | ScreenCaptureKit system audio capture fallback (macOS 12.3+) — creates minimal SCStream for audio, handles non-interleaved → interleaved conversion via `TPCircularBuffer` |
| `src/platform/macos/virtual_display.h` / `.m` & `vd_helper.m` | On-demand `CGVirtualDisplay` lifecycle management via standalone subprocess, SkyLight activation, Retina/HiDPI geometry (`virtual_display_geometry.*`), and stable display identity (`virtual_display_identity.h`) |
| `src/platform/macos/hid_gamepad.h` / `.m` | Virtual HID gamepad via `IOHIDUserDevice` — creates system-wide controller with generic VID/PID for SDL compatibility |
| `src/platform/macos/keyboard_input.h`, `unicode_input.h` | Native macOS Caps Lock state/input-source handling, volume/media transport key mapping, and Unicode input helpers |
| `src/platform/macos/hdr_capture.h` | ScreenCaptureKit EDR/HDR10 mastering luminance derivation and metadata helpers |
| `src/hdr_negotiation.h` & `src/platform/macos/hdr_dynamic_metadata.h` / `.cpp` | Foundation-Sunshine / MoonlightEnhanced dynamic HDR negotiation (`X-SS-Dynamic-HDR`), HDR10+ ST 2094-40 T.35 SEI, and Dolby Vision 8.1/8.4 `UNSPEC62` RPU generation |
| `src/platform/macos/hdr_luminance_analyzer.h` / `.mm` | Zero-copy 2-pass Metal compute luminance analyzer for scene-adaptive dynamic HDR metadata |
| `src/platform/macos/clipboard.mm` | Bidirectional macOS pasteboard sync for Foundation `0x5508` clipboard protocol (text, PNG, and Finder `NSPasteboardTypeFileURL` `kind 4` / `kind 5` file copy/paste) |
| `src/platform/macos/get_display_origin.m` | Helper utility to query a display's screen coordinates — used by app launch scripts to position windows on the virtual display |

#### Key Modified Core & Build Files

| File | Change |
|------|--------|
| `src/audio_silence_gate.h` & `src/audio.h` / `.cpp` | Extracted cross-platform `silence_gate_t` (`1000 ms` initial warmup, `500 ms` silence hangover, 4-packet audio FEC block alignment, `CONTINUOUS_AUDIO` bypass) wired into `encodeThread` |
| `src/web_files/web_files.h` / `.cpp` | Zero-host-dependency sandboxed HTTPS `/api/files/*` transfer core (chunked upload/download, Windows reserved-name filtering, injected sensitive-path blacklist), shared byte-for-byte with Win |
| `src/webrtc/webrtc_protocol.*`, `webrtc_rtp.*`, `webrtc_host.*` & `src/webrtc_transport.*` | Browser WebRTC (`/play`) transport split into byte-for-byte shared pure protocol/SDP/ICE/TURN & RTP/RTCP/RTX cores (`webrtc_protocol.*`, `webrtc_rtp.*`) plus a thin macOS host session layer (`webrtc_host.*`) |
| `src_assets/common/assets/web/play/*` & `scripts/sync_lumen_shared.py` | Modular `/play` web client (`PlayApp.vue`, `CustomButtonsOverlay.vue`, sub-panels, auto-reconnect, cursor mode, adaptive resolution) plus one-way Mac → Win sync tool and `.lumen-shared.lock.json` |
| `src/platform/macos/microphone.mm` | Unified audio source selection: Core Audio System Tap (`av_audio.mm`) → ScreenCaptureKit (`sc_audio.m`) → AVFoundation fallback chain, plus client-mic AUHAL mixer output |
| `src/platform/macos/display.mm` & `sc_capture.h` / `.m` | Virtual display detection, zero-copy `CVPixelBuffer` delivery to native VT encoder, optional 10-bit EDR/HDR10 capture, and idle frame filtering |
| `src/platform/macos/input.mm` | Dynamic virtual display targeting, native Caps Lock toggle/input switching, and volume/media keys |
| `src/video.h` / `.cpp` & `src/cbs.h` / `.cpp` | Replaced legacy FFmpeg `videotoolboxenc` (and removed `nv12_zero_device`) with native `VTCompressionSession` (`h264_vt`/`hevc_vt`/`av1_vt`), raw-buffer CBS VUI validation/patching, `PARALLEL_ENCODING`, and staged idle FPS ramp-down |
| `src/config.h` / `.cpp` & `src/display_device.h` / `.cpp` | Added macOS virtual display, scaling, HDR10, ABR/FEC, clipboard, and mic configuration plus virtual display lifecycle hooks |
| `src/platform/common.h` | Declared `virtual_display_create/destroy/get_id` and native platform encoder interfaces |
| `cmake/compile_definitions/macos.cmake` | Added ScreenCaptureKit, VideoToolbox, Core Audio, IOKit linking; native `vt_encoder`, `av_audio.mm`, `sc_audio`, `hid_gamepad`, `virtual_display`, and `vd_helper` targets |
| `cmake/dependencies/common.cmake` | Fixed Opus include path (parent directory for `opus/opus_multistream.h`) |

### Virtual Display System (CGVirtualDisplay)

Lumen uses Apple's private `CGVirtualDisplay` API (available on macOS 14+) to create virtual displays on demand. This eliminates the need for third-party tools like BetterDisplay.

**Why a subprocess?** CGVirtualDisplay doesn't work when created directly in the Sunshine process. The TCC (Transparency, Consent, and Control) framework and WindowServer registration require a clean process context. Lumen spawns `vd_helper` as a subprocess that:

1. Creates a `CGVirtualDisplayDescriptor` with the requested resolution
2. Creates a geometry-derived mode list with the desired Retina backing mode first, so WindowServer selects the requested HiDPI mode during creation
3. Creates a `CGVirtualDisplay` object and applies the modes
4. Activates the display via `SLSConfigureDisplayEnabled` (SkyLight private function)
5. Forces extend mode — macOS may auto-mirror new displays, hiding them from `CGGetActiveDisplayList`
6. Validates the actual logical/pixel mode. `CGDisplaySetDisplayMode` is retained only as a native 1x compatibility fallback; HiDPI never depends on post-create mode switching
7. Writes the display ID to stdout (read by Sunshine) and `/tmp/sunshine_vd_id` (read by app launch scripts)
8. Stays alive holding the display reference until SIGTERM

**Physical dimensions matter.** CGVirtualDisplay rejects displays where the pixel density exceeds a threshold relative to the declared physical size. Lumen uses a fixed 27-inch equivalent (597x336mm) as display metadata; it does not participate in UI scaling. If a requested Retina backing size exceeds safe limits or is rejected by WindowServer, the helper logs the exact geometry, cleans up, and retries the same client resolution as a native 1x display.

**Bounded stable display identity.** To prevent macOS ColorSync from accumulating duplicate ICC display profiles across sessions, native 1x geometries reuse a single shared product ID (`0x5678`) across resolutions and refresh rates, while HiDPI modes derive a deterministic product ID from the `(logical, backing)` geometry pair only (excluding refresh rate).

### Native System Audio Capture (Core Audio Tap & ScreenCaptureKit Fallback)

Lumen captures macOS system audio natively without requiring BlackHole or other virtual loopback devices:

1. **Primary path — Core Audio System Tap (macOS 14.2+, `src/platform/macos/av_audio.mm`):** Uses macOS Core Audio process taps to capture desktop audio directly with clock drift compensation, host-audio mute support, and lock-free consumer wakeup (`audio_consumer_gate.h`) into `TPCircularBuffer`.
2. **Automatic fallback — ScreenCaptureKit (macOS 12.3+, `src/platform/macos/sc_audio.m`):** Creates a minimal 64x64@1fps `SCStream` with `capturesAudio = YES` and `excludesCurrentProcessAudio = YES`, interleaves Float32 stereo PCM into `TPCircularBuffer`, and feeds the Opus encoder.
3. **Device capture — AVFoundation:** Used when `audio_sink` points to an explicit physical or virtual audio input device.

### Native VideoToolbox Encoder & H.264 Fix

Lumen encodes directly via Apple's native `VTCompressionSession` API (`src/platform/macos/vt_encoder.{h,mm}`), completely replacing FFmpeg's `videotoolboxenc` wrapper and removing the legacy `nv12_zero_device` path:

- **Zero-copy IOSurface submission:** Submits ScreenCaptureKit `CVPixelBuffer`s directly (`NV12` 8-bit video/full range, `P010` 10-bit HDR10) with native AVCC/HVCC → Annex-B framing, raw-buffer CBS VUI validation/patching (`src/cbs.{h,cpp}`), and async-safe `flush()` during encoder probing.
- **Bounded async backpressure (`kMaxInFlight = 2`) & monotonic PTS:** Prevents encoder queue buildup and latency ratcheting across `120Hz → 60Hz → 1Hz idle → 120Hz` transitions, with race-free session teardown.
- **On-demand IDR only (`MaxKeyFrameInterval = INT_MAX`):** Sets `kVTCompressionPropertyKey_MaxKeyFrameInterval` to `INT_MAX` and `MaxKeyFrameIntervalDuration` to `0.0` so Apple Silicon VideoToolbox does not emit unsolicited periodic IDRs every ~2 seconds.
- **HDR10 static metadata:** Packs SMPTE ST.2086 mastering display color volume and Content Light Level (`MaxCLL`/`MaxFALL`) metadata directly onto the `VTCompressionSession`.
- **Apple Silicon H.264 reference buffer fix:** Setting `kVTCompressionPropertyKey_ReferenceBufferCount = 1` on Apple Silicon H.264 causes every frame to become an IDR keyframe (~10x frame size, 2–3x bitrate overshoot), while leaving it unset can stall M1 after the initial IDR. Lumen explicitly sets `ReferenceBufferCount = max(2, numRefFrames)` for H.264 and defaults to `1` for HEVC.

### Virtual HID Gamepad

Lumen creates a virtual USB gamepad using `IOHIDUserDeviceCreateWithProperties()`. The device appears as a generic USB gamepad with:

- **VID/PID:** `0x1209`/`0x5853` (generic, not matching any known controller)
- **Usage Page:** Generic Desktop (0x01), Usage: Joystick (0x04)
- **Buttons:** 16 digital buttons mapped to standard gamepad layout
- **Axes:** 4 analog axes (2 sticks) + 2 triggers

**Why generic VID/PID?** SDL (used by most games/emulators) has a list of known Xbox/PlayStation VID/PIDs. When SDL sees a known VID/PID, it assumes the macOS Game Controller framework handles it and skips its own IOKit HID backend. Since virtual HID devices get `IOHIDEventDummyService` (not recognized by Game Controller framework), this creates a dead zone — SDL won't see the controller through either path. Using a generic VID/PID forces SDL to use its IOKit HID backend directly. Games and emulators like Dolphin can then manually map the buttons.

### macOS Build Fixes

Building upstream Sunshine on modern macOS (15+) with Command Line Tools fails due to several issues:

1. **Empty C++ include directory:** The Command Line Tools install at `/Library/Developer/CommandLineTools/usr/include/c++/v1/` contains only a `__cxx_version` marker file. The actual C++ standard library headers are in the SDK at `$SDK_PATH/usr/include/c++/v1/`.

2. **Fix:** CMake flags `-nostdinc++ -cxx-isystem $SDK_PATH/usr/include/c++/v1` tell the compiler to ignore the empty default path and use the SDK headers instead.

3. **OpenSSL headers:** Homebrew installs OpenSSL to a non-standard location (`/opt/homebrew/opt/openssl@3/`). The upstream CMake configuration doesn't add this to the include path on macOS, requiring explicit `-I` flags in both `CMAKE_CXX_FLAGS` and `CMAKE_C_FLAGS`.

4. **Opus include path:** The code uses `#include <opus/opus_multistream.h>` but the Opus pkg-config reports the directory containing the headers directly (without the `opus/` subdirectory). Fixed in `common.cmake` by using the parent directory.

5. **`CMAKE_OSX_SYSROOT`:** Must be set explicitly to the current SDK path to avoid picking up a stale or mismatched SDK.

The install script detects all of these automatically and configures the build correctly.

### Parallel Encoding Pipeline

Lumen enables `PARALLEL_ENCODING` for the VideoToolbox encoder, which decouples the capture and encode threads. Without this flag, frame capture blocks until the previous frame finishes encoding. With it enabled:

- Capture thread delivers frames to a queue continuously
- Encode thread processes frames from the queue independently
- This eliminates frame drops caused by encoder stalls and improves overall throughput

### Adaptive Bitrate (ABR) & Dynamic/Auto Video FEC

Lumen supports mid-stream **Adaptive Bitrate** and **Dynamic/Auto Forward Error Correction (FEC)** for both **Moonlight V+ (6.5.0+/6.5.4)** and standard Moonlight clients such as **VoidLink**:

- **Live VideoToolbox Bitrate Control:** Uses `VTSessionSetProperty` directly on the native `VTCompressionSession` to update `kVTCompressionPropertyKey_AverageBitRate` together with a `1.5x / 2.0s` `kVTCompressionPropertyKey_DataRateLimits` window, enforcing the target rate seamlessly without tearing down the session or starving forced IDR keyframes.
- **Dynamic & Auto FEC (`src/video_fec.*`) & Video Pacing (`src/video_pacing.h`):**
  - Negotiates Foundation `a=x-ss-video[0].fecControlVersion:1`, `x-ml-video.fecPercentage` (`-2`=Host, `-1`=Auto, `0–100%` fixed), `x-ml-video.fecSummaryVersion:1`, and control packets `0x5510` (FEC summary) and `0x5506` (`type=4` live FEC changes).
  - Maintains a zero-heap-allocation 10-second sliding peak-loss window with doubling hysteresis backoff (up to 160s) before releasing redundant parity, selecting the lowest Reed-Solomon redundancy percentage meeting the `0.001` frame-failure target (`0%` on zero-loss LAN links).
  - When effective video FEC is `0%`, omits trailing zero-padding on the final video shard (`src/stream.cpp`), and smoothly paces large encoded frames above `video_pacing_threshold` bytes (`65536` default) across the frame interval (`src/video_pacing.h`).
- **Adaptive Bitrate (`src/abr.*`, `src/nvhttp.cpp`, `src/confighttp.cpp`, `src/stream.cpp`):**
  - Implements Foundation ABR HTTPS endpoints (`/api/abr/capabilities`, `/api/abr`, `/api/abr/feedback`), runtime `GET /bitrate`, capability `bitrate_callback (0x4000)`, and bidirectional `0x5506` (`type=2`) bitrate synchronization.
  - Preserves client-requested `client_min_kbps` / `client_max_kbps` bounds across host `max_bitrate` ceiling changes (`abr::apply_host_ceiling`), automatically clamping active sessions when lowered and restoring the original client ABR range when raised or removed while preserving WebRTC `remb_cap_kbps` capping.
  - Provides Web UI Advanced options (`auto_fec`, `auto_bitrate`) for host-driven fallback using standard `IDX_LOSS_STATS` (`0x0201`) and post-warmup `IDX_REQUEST_IDR_FRAME`/`IDX_INVALIDATE_REF_FRAMES` recovery signals for VoidLink and standard clients.

### macOS Full HDR/EDR Stack & Network Controls

- **Virtual Display HDR/EDR + ScreenCaptureKit + Native VideoToolbox HDR (`vd_helper.m`, `hdr_capture.h`, `hdr_negotiation.h`, `hdr_dynamic_metadata.*`, `hdr_luminance_analyzer.mm`, `sc_capture.m`, `display.mm`, `vt_encoder.mm`):** Set `capture_dynamic_range_macos` (`auto`, `sdr`, `hdr_local`, or `hdr_canonical`, default `auto`). When a client requests HDR on Apple Silicon macOS 15+, `vd_helper` creates an on-demand HDR/EDR virtual display (Display P3 primaries, PQ transfer function, reference 10x / 1000-nit headroom for both Native 1x and HiDPI 2x, keeping ColorSync identity invariant) with automatic SDR fallback. Supports **HDR10 (ST 2084 PQ)**, **HLG (ARIB STD-B67)**, **HDR10+ (ST 2094-40 per-frame prefix SEI)**, **Dolby Vision Profile 8.1 & 8.4 (UNSPEC62 RPU)** via Foundation-Sunshine / MoonlightEnhanced RTSP negotiation (`X-SS-Dynamic-HDR`), real-time zero-copy Metal luminance analysis, 10-bit Full/Video range, and hardware **HEVC 4:4:4 10-bit / 8-bit** (dynamically probed). Peak mastering luminance (`hdr_max_luminance_macos`, default `-1`) is automatically derived from the captured display's EDR headroom (`100 cd/m² × maxEDRRatio`) alongside optional `hdr_min_luminance_macos`, `hdr_max_cll_macos`, and `hdr_max_fall_macos` overrides. See [macOS HDR/EDR Guide](docs/macos-hdr.md) for client compatibility, player/browser setup, and HDCP/DRM limitations.
- **Network & Resolution Controls (`src/config.*`, `src/stream.cpp`, `src/nvhttp.cpp`, `src/rtsp.cpp`):** Use `dscp_tagging` (default `enabled`) to toggle DSCP QoS packet marking on audio/video sockets, and `max_stream_resolution` (`<width>x<height>`) to cap client-requested stream dimensions with even aspect-ratio scaling.

### Idle Bandwidth & Power Optimizations

- **Staged Idle FPS Ramp-Down, SCK Idle Filtering & Micro-Motion Throttling (`src/video.cpp`, `src/input.cpp`, `src/platform/macos/sc_capture.m`, `display.mm`, `vt_encoder.mm`):** When `minimum_fps_target` is `0` (default), static screens step down smoothly from active keep-alive to 5 FPS after 2 seconds and to 0.25 FPS (1 frame every 4 seconds) after 10 seconds, while preserving `Complete` ScreenCaptureKit frames and ignoring idle callbacks without new frame content. Sporadic low-frequency repaints (such as a blinking text caret) are encoded without pulling duplicate pacing back to 40 FPS, and when user input is idle, high-frequency tiny-area animations (e.g. a sidebar spinner detected via `SCStreamFrameInfoDirtyRects` or tiny non-IDR P-frame size) stay throttled at the idle cadence while waking immediately on user input or substantial visual change.
- **FEC-Aligned Audio Silence Gate (`src/audio_silence_gate.h`, `src/audio.{h,cpp}`):** Unless the client requests `CONTINUOUS_AUDIO`, `silence_gate_t` in `encodeThread` holds a `1000 ms` initial warmup window (clearing the client's 500 ms initial audio sync drop window) and a `500 ms` trailing hangover (`1e-4f` / ~`-80 dBFS` threshold), then stops Opus encoding and UDP/4:2 RS FEC transmission cleanly on a 4-packet `RTPA_DATA_SHARDS` boundary and wakes immediately with zero delay on non-silent audio.

### Client Microphone Streaming & Mixer

- **Client-to-Host Microphone (`src/mic_mixer.*`, `src/platform/macos/microphone.mm`, `src/stream.cpp`):** Controlled by `stream_mic` (default `enabled`). Decodes incoming client microphone streams, mixes audio in `mic_mixer`, and outputs via CoreAudio AUHAL to a virtual macOS microphone device (e.g., `BlackHole 2ch` via `brew install blackhole-2ch`, or a custom `virtual_sink`), while excluding that device from host system-audio capture to prevent feedback loops.

### Bidirectional Clipboard Sync & Cross-Device File Transfer

- **Foundation `0x5508` Clipboard & File Offer/Pull Protocol (`src/clipboard.*`, `src/clipboard_file_offer.*`, `src/clipboard_file_pull.*`, `src/platform/macos/clipboard.mm`, `src/nvhttp.cpp`):** Controlled by `clipboard_sync` (default `enabled`). Synchronizes UTF-8 text, PNG images, and Finder `Cmd+C` / `Cmd+V` file/folder offers (`kind 4` / `kind 5`) between the macOS pasteboard and paired Moonlight clients. Host-copied files and folders are offered via `kind_e::file_offer` (`kind 4`) and served directly over paired mTLS HTTPS (`GET /api/v1/file-transfer/<id>/<index>` and single-file compatibility `GET /api/v1/file-transfer/<id>`) with `Range: bytes=N-` (`206 Partial Content`) resume and inode/mtime/size integrity checks; inbound client file offers are pulled chunk-by-chunk (`kind 5` + `POST /api/v1/file-transfer/chunk/<ticket>`), validated against path traversal, and staged safely for Finder paste with echo suppression.

### Browser WebRTC Streaming (`/play`) & Sandboxed Web File Transfer

- **WebRTC Protocol/RTP Core & Host Boundary (`src/webrtc/webrtc_protocol.*`, `src/webrtc/webrtc_rtp.*`, `src/webrtc/webrtc_host.*`, `src/webrtc_transport.*`):** Native `libdatachannel` WebRTC streaming with SDP/ICE/TURN credential negotiation, RTX retransmission cache, RTCP NACK/PLI/FIR/RR/REMB feedback (REMB parsed for diagnostics only), Opus audio, low-latency input/clipboard channels, weak-network adaptive resolution, and local cursor shape sync. Zero-host-dependency protocol and RTP/RTCP/RTX logic lives under `src/webrtc/` and is shared byte-for-byte with the Windows build.
- **Modular `/play` Web Client (`src_assets/common/assets/web/play/*`, `src_assets/common/assets/web/play.html`):** Capability-driven Vue 3 client consuming `/api/webrtc/config` (`platform`, integer `apps[].id`, and `capabilities` feature flags) with `<slot name="navbar" />` shell isolation, modular settings/HUD/quick-drawer/custom-buttons components, auto-reconnect, touch & local cursor modes, and `node --test tests/web/*.mjs` unit coverage.
- **Sandboxed HTTPS File Transfer (`src/web_files/web_files.*`, `src/confighttp.cpp`):** Rooted at `$HOME` with canonical path enforcement, symlink/reparse checks, Windows reserved-name filtering, and host-injected sensitive-path blacklists (`sunshine_state.json`, TLS keys/certs, config/credentials).

### Mac / Win Dual-Platform Shared Sync

- This repository (`lumen`) is the single source of truth for shared modules synced to the sibling Windows fork (`../foundation-sunshine`, branch `lumen-main`).
- Sync, drift checks, and `play.*` locale merging are automated via `scripts/sync_lumen_shared.py` (`--check`, `--diff-win`, `--sync`) and locked by `.lumen-shared.lock.json` (51 managed entries). See [docs/dual-platform-sync.md](docs/dual-platform-sync.md) for the exact architecture boundary and workflow.

---

## Acknowledgments

- [SunshineStream/Sunshine](https://github.com/SunshineStream/Sunshine) — the upstream project this is forked from
- [Moonlight](https://moonlight-stream.org/) — the open-source game streaming client
- [TPCircularBuffer](https://github.com/michaeltyson/TPCircularBuffer) — lock-free ring buffer used for audio delivery

---

## License

Lumen is licensed under the same terms as Sunshine (GPLv3). See [LICENSE](LICENSE) for details.
