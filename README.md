# Lumen

[![Platform](https://img.shields.io/badge/macOS-14%2B%20Apple%20Silicon-000000?logo=apple)](https://github.com/trimbit/lumen)
[![Latest Release](https://img.shields.io/github/v/release/trimbit/lumen)](https://github.com/trimbit/lumen/releases)
[![CI](https://img.shields.io/github/actions/workflow/status/trimbit/lumen/ci.yml?label=CI)](https://github.com/trimbit/lumen/actions/workflows/ci.yml)
[![License: GPL-3.0-only](https://img.shields.io/badge/License-GPL--3.0--only-blue.svg)](LICENSE)

**English** | [简体中文](README.zh-CN.md)

## What Is This

Lumen is an open-source, self-hosted streaming host for Apple Silicon macOS, forked from [LizardByte/Sunshine](https://github.com/LizardByte/Sunshine) (via [saxlamen/Lumen](https://github.com/saxlamen/Lumen)). It works with [Moonlight](https://moonlight-stream.org/) clients and includes a built-in WebRTC browser client at `/play`, intended for LAN, VPN, or self-hosted TURN setups.

For Windows hosts, a separate fork of `AlkaidLab/foundation-sunshine` at [trimbit/foundation-sunshine](https://github.com/trimbit/foundation-sunshine) ports Lumen's `/play` web client and file transfer module onto that upstream server.

---

## Why This Exists

The remote streaming market is a funny place: you bring your own computer, pay your own power bill, and run on your own network—yet still pay someone a toll for "high framerate" and "original quality," only to lose in latency and image quality to a free, open-source ecosystem that has run for over a decade from GameStream to Sunshine.

After going in circles, it makes more sense to come back to Moonlight. The ecosystem is already mature on Windows, while macOS has far more gaps—so I built on `LizardByte/Sunshine` and `saxlamen/Lumen`, drawing from `AlkaidLab/foundation-sunshine` to fill them in myself: made for my own use, open-sourced along the way.

---

## What You Can Do

- **Stream your Mac desktop and games to other devices**: Connect from Windows, Linux, iPad, iPhone, Android, or another Mac via Moonlight or any modern web browser with low-latency video and system audio.
- **Run headless without extra display or audio tools**: Automatically creates a virtual display matching the client's resolution on headless Macs (such as a Mac mini or clamshell MacBook) and captures system audio without installing a virtual audio driver.
- **Connect from a browser with zero client install (`/play`)**: Stream on devices where installing Moonlight is inconvenient, with display fit modes, scene presets, and customizable on-screen controls.
- **Handle remote desktop workflows**: Sync text, images, and Finder files bidirectionally with Foundation-compatible clients, or use `/play` for clipboard sync and host file upload/download.

---

## What Changed

### Virtual Display & Video Encoding
- Spawns an isolated `vd_helper` subprocess to create a `CGVirtualDisplay` matching the client's resolution, refresh rate, and HiDPI scale on connect, and tears it down on disconnect; supports HDR virtual displays on macOS 15+.
- Runs capture and encoding in parallel with zero-copy IOSurface submission into VideoToolbox (`VTCompressionSession`), supporting H.264, HEVC (including 4:4:4 10-bit), and AV1, with mid-stream bitrate updates.
- Supports mid-stream adaptive bitrate (ABR), dynamic video FEC, UDP large-frame pacing, and staged idle FPS ramp-down (`5 → 0.25 FPS`).

### System Audio
- Defaults to Core Audio System Tap on macOS 14.2+ for native system audio capture (with clock drift compensation and host mute) without a virtual audio driver; falls back automatically to ScreenCaptureKit on earlier versions.
- Includes FEC-aligned audio silence gating to avoid unnecessary packets during silence.

### Built-In Web Client (`/play`)
- Streams over WebRTC at `https://<host>:47990/play` without installing a Moonlight client.
- Supports AV1 / H.265 / H.264 (up to 500 Mbps), display fit modes, scene presets, customizable on-screen buttons, clipboard sync, sandboxed file transfer (`/api/files/*`), PWA fullscreen, and self-hosted STUN/TURN (including Coturn HMAC-SHA1 ephemeral credentials).

### Desktop Input & Clipboard
- Supports Foundation (`0x5508`) bidirectional clipboard sync for UTF-8 text, PNG images, and Finder files/folders.
- Native macOS Caps Lock / input-source and media key handling, plus virtual display cursor confinement.

---

## How to Use

### Requirements
- Apple Silicon Mac (M1 / M2 / M3 / M4, `arm64`)
- macOS 14 or later (macOS 15+ for HDR virtual displays)
- Source builds require Xcode Command Line Tools (`xcode-select --install`) and [Homebrew](https://brew.sh/); prebuilt Releases bundle runtime libraries and do not require Homebrew
- **Networking**: Self-hosted only with no relay servers; connect directly on LAN, or handle remote networking yourself (e.g., Tailscale, ZeroTier, EasyTier, WireGuard, or self-hosted STUN/TURN)

### 1. Install

#### Prebuilt Release
1. Download `Lumen-v*-macos-arm64.dmg` (or `.zip`) from [Releases](https://github.com/trimbit/lumen/releases) and move `Lumen.app` into `/Applications`.
2. Prebuilt packages are ad-hoc signed (not notarized); clear the quarantine attribute before first launch:
   ```bash
   xattr -cr /Applications/Lumen.app
   ```
3. Launch `/Applications/Lumen.app` and open `https://localhost:47990` to create your admin login.

#### Build from Source
```bash
git clone https://github.com/trimbit/lumen.git
cd lumen
./install.sh --deploy
```

The script installs missing Homebrew dependencies, builds incrementally in `build-deploy/`, and deploys `~/.local/share/lumen/Lumen.app` (keeping timestamped backups before replacing prior installs) while preserving existing `sunshine.conf`, `apps.json`, and `sunshine_state.json`. Launch with:

```bash
lumen   # or ~/.local/bin/lumen
```

### 2. Grant macOS Permissions

In **System Settings → Privacy & Security**, grant permissions to `Lumen.app` (`/Applications/Lumen.app` for Releases, `~/.local/share/lumen/Lumen.app` for source builds):

- **Screen & System Audio Recording** (required): display capture and native system audio
- **Accessibility** (required): remote keyboard, mouse, and media key input
- **Microphone** (optional): only when capturing a microphone input device

For source builds, click `+` in the file picker, press **`⌘ + Shift + G`**, and enter `~/.local/share/lumen` to locate `Lumen.app`. **Restart Lumen** after granting Screen Recording for the permission to take effect.

### 3. Connect & Recommended Clients

- **Moonlight clients**: Add your Mac's LAN or overlay-network IP in the client, start pairing, and enter the PIN at `https://localhost:47990/pin`. Recommended clients:
  - **iOS / iPadOS / tvOS**: [VoidLink](https://github.com/The-Fried-Fish/VoidLink-previously-moonlight-zwm) (enhanced keyboard/mouse, touch, and HDR support on Apple devices)
  - **Android / Desktop (enhanced)**: [Moonlight V+](https://github.com/qiin2333/moonlight-vplus) (supports Foundation extensions such as bidirectional clipboard sync)
  - **Cross-platform**: [Official Moonlight](https://moonlight-stream.org/) (Windows / macOS / Linux / mobile)
- **Built-in web client (zero install)**: Open `https://<mac-ip>:47990/play` in a browser on the client device, accept the self-signed HTTPS certificate warning on first visit, and sign in with your admin account.

### 4. Persistent Code Signing & LaunchAgent (Optional)

macOS binds TCC permissions to an app's code signature. For source deployments, open **Keychain Access → Certificate Assistant → Create a Certificate…**, create a `Self Signed Root` `Code Signing` certificate named `Lumen Local Development` in the `login` keychain, and re-run `./install.sh --deploy` (or set `LUMEN_SIGNING_IDENTITY="Cert Name"`). Subsequent rebuilds will preserve granted permissions. For GitHub Releases, configuring `LUMEN_MACOS_CODESIGN_P12_B64` and `LUMEN_MACOS_CODESIGN_PASS` repository secrets signs release artifacts with the same pinned certificate across upgrades (falling back to ad-hoc signing when unset), and release builds publish GitHub build provenance attestations verifiable via `gh attestation verify`.

To run Lumen in the background at login, use [docs/launchagent/com.lumen.stream.plist.example](docs/launchagent/com.lumen.stream.plist.example):

```bash
cp docs/launchagent/com.lumen.stream.plist.example ~/Library/LaunchAgents/com.lumen.stream.plist
# Replace YOUR_USERNAME in ~/Library/LaunchAgents/com.lumen.stream.plist
# For prebuilt Releases, also change ProgramArguments to /Applications/Lumen.app/Contents/MacOS/sunshine
launchctl load -w ~/Library/LaunchAgents/com.lumen.stream.plist

# Restart after upgrading:
launchctl kickstart -k gui/$(id -u)/com.lumen.stream
```

### 5. Configuration

Runtime files are stored in `~/.config/sunshine/` (`sunshine.conf`, `apps.json`, `sunshine_state.json`, and `credentials/`). Common `sunshine.conf` options:

| Option | Default | Example | Description |
|--------|---------|---------|-------------|
| `audio_sink` | *(empty)* | `system` | Core Audio System Tap (macOS 14.2+), with ScreenCaptureKit fallback |
| `virtual_display` | `enabled` | `enabled` | On-demand virtual display lifecycle |
| `virtual_display_scale` | `1.0` | `1.25` | HiDPI scale (per-client overrides via `virtual_display_scale_clients`) |
| `max_bitrate` | `0` *(unlimited)* | `80000` | Host bitrate cap in kbps |
| `upnp` | `disabled` | `disabled` | Automatic UPnP port forwarding (disabled by default) |
| `capture_dynamic_range_macos` | `auto` | `auto` | `auto` \| `sdr` \| `hdr_local` \| `hdr_canonical` ([HDR Guide](docs/macos-hdr.md)) |
| `web_file_transfer_dir` | `~/Downloads/Lumen` | `~/Downloads/Lumen` | Default sandbox root for `/play` file transfer |
| `web_files_allow_home` | `disabled` | `disabled` | Set to `enabled` to allow browsing `$HOME` (with sensitive path blacklist) |
| `auto_bitrate` / `auto_fec` | `disabled` | `disabled` | Host-side ABR / auto FEC for standard Moonlight clients |
| `minimum_fps_target` | `0` | `0` | `0` enables staged idle ramp-down (`5 → 0.25 FPS`) |

WebRTC TURN and custom TLS certificate options are documented in [docs/webrtc-public-direct.md](docs/webrtc-public-direct.md).

### 6. Uninstall

For prebuilt Releases, delete `/Applications/Lumen.app`. For source deployments:

```bash
launchctl unload ~/Library/LaunchAgents/com.lumen.stream.plist 2>/dev/null || true
rm -f ~/Library/LaunchAgents/com.lumen.stream.plist
rm -rf ~/.local/share/lumen ~/.local/bin/lumen
# Optionally remove configuration and paired client state:
# rm -rf ~/.config/sunshine
```

---

## Notes

- **Network Security**: Port `:47990` serves `/play`, administration APIs, and file transfer. Keep it on LAN or VPN rather than exposing it directly to the public internet.
- **State File**: Do not delete `~/.config/sunshine/sunshine_state.json` unless you intend to reset Web UI credentials and unpair all clients.
- **Apple Private APIs**: On-demand virtual displays rely on undocumented `CGVirtualDisplay` and `SkyLight` APIs, which future macOS updates may alter or break.
- **Experimental Modules**: The repository also includes inherited or experimental modules (such as the `IOHIDUserDevice` virtual gamepad requiring AMFI disabled, client microphone pass-through requiring `blackhole-2ch`, HDR10+ / Dolby Vision dynamic metadata negotiation, and touch/pen input) that have not been broadly verified across hardware. Disabling AMFI (`amfi_get_out_of_my_way=1`) weakens system-wide code-signing enforcement and is not required for standard keyboard, mouse, audio, or `/play` streaming.
- **Docs & License**: See [Architecture](docs/architecture.md), [macOS HDR](docs/macos-hdr.md), [WebRTC & TURN](docs/webrtc-public-direct.md), [Windows Port](https://github.com/trimbit/foundation-sunshine), [Contributing](CONTRIBUTING.md), [Security Policy](SECURITY.md), and [Changelog](CHANGELOG.md). Licensed under **[GPL-3.0-only](LICENSE)**; modification notices, third-party licenses, and trademark notices are in [NOTICE](NOTICE).
