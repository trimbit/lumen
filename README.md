# Lumen

**Native macOS game & desktop streaming server, engineered for Apple Silicon.**

[![Platform](https://img.shields.io/badge/macOS-14%2B%20Apple%20Silicon-000000?logo=apple)](https://github.com/trimbit/lumen)
[![Latest Release](https://img.shields.io/github/v/release/trimbit/lumen)](https://github.com/trimbit/lumen/releases)
[![CI](https://github.com/trimbit/lumen/actions/workflows/ci.yml/badge.svg)](https://github.com/trimbit/lumen/actions/workflows/ci.yml)
[![License: GPL-3.0-only](https://img.shields.io/badge/License-GPL--3.0--only-blue.svg)](LICENSE)

**English** | [简体中文](README.zh-CN.md)

Lumen is a macOS-focused fork of [LizardByte/Sunshine](https://github.com/LizardByte/Sunshine) (via [saxlamen/Lumen](https://github.com/saxlamen/Lumen)) rebuilt around Apple Silicon's native media and display stack. Stream your Mac to any [Moonlight](https://moonlight-stream.org/) client or modern web browser (`/play`) with zero-config system audio, on-demand HDR virtual displays, and low-latency VideoToolbox hardware encoding.

---

## Highlights

- **Native VideoToolbox Hardware Encoding** — Direct `VTCompressionSession` zero-copy IOSurface pipeline supporting H.264 (with Apple Silicon P-frame reference fix), HEVC (including 4:4:4 10-bit), and AV1, with parallel capture/encode (~4.8 ms average encode latency at 1440p120 HEVC on M4).
- **On-Demand SDR & HDR/EDR Virtual Displays** — Automatically creates and destroys a `CGVirtualDisplay` matching each client's resolution, refresh rate, and Retina/HiDPI scale. On macOS 15+, activates 10x (1000-nit) reference EDR with HDR10, HDR10+, HLG, and Dolby Vision 8.1/8.4 negotiation ([HDR Guide](docs/macos-hdr.md)).
- **Zero-Config Native System Audio** — Captures desktop audio via Core Audio System Tap (macOS 14.2+) with drift compensation and host mute, falling back automatically to ScreenCaptureKit—no BlackHole required for host audio.
- **Built-In WebRTC Browser Client (`/play`)** — Stream directly in any modern browser over `https://<host>:47990/play` with AV1/H.265/H.264 up to **500 Mbps**, display fit modes (`contain`/`cover`/`fill`), built-in & custom scene presets, iOS-style touch/pen passthrough, customizable on-screen buttons, clipboard sync, mic passthrough, sandboxed file transfer, and PWA fullscreen.
- **Network & Power Optimizations** — Mid-stream Adaptive Bitrate (ABR), dynamic/auto Reed-Solomon video FEC, UDP large-frame pacing, staged idle FPS ramp-down (`5 → 0.25 FPS`), and FEC-aligned audio silence gating.
- **Full Desktop Integration** — Bidirectional Foundation (`0x5508`) clipboard & Finder file sync, client microphone streaming (AUHAL mixer), native macOS Caps Lock/media keys, and optional virtual HID gamepad.

---

## System Requirements

- **Apple Silicon Mac** (M1 / M2 / M3 / M4, `arm64`)
- **macOS 14 (Sonoma) or later** (macOS 15+ required for HDR/EDR virtual displays)
- **Xcode Command Line Tools** (`xcode-select --install`) and **[Homebrew](https://brew.sh/)** *(only required when building from source; prebuilt Releases bundle all runtime libraries)*
- **Client:** [Moonlight](https://moonlight-stream.org/) app or any modern WebRTC-capable browser

---

## 5-Minute Quick Start

### Option A: Download Prebuilt Release (No Homebrew Required)

1. Download `Lumen-v*-macos-arm64.dmg` (or `.zip`) from [GitHub Releases](https://github.com/trimbit/lumen/releases) and drag **`Lumen.app`** into **`/Applications`**.
2. Because Releases are ad-hoc signed (not Apple notarized), clear the quarantine attribute once:
   ```bash
   xattr -cr /Applications/Lumen.app
   ```
3. Launch **`/Applications/Lumen.app`**, then open **https://localhost:47990** (or **https://localhost:47990/play**).

### Option B: Build from Source (Recommended for Persistent Signing)

```bash
git clone https://github.com/trimbit/lumen.git
cd lumen
./install.sh --deploy
```

`./install.sh --deploy` automatically:
1. Checks macOS version, Apple Silicon architecture, and installs missing Homebrew dependencies (`cmake`, `pkg-config`, `boost`, `openssl@3`, `opus`, `miniupnpc`, `node`).
2. Builds incrementally in `build-deploy/` at lowered CPU priority (`nice -n 10`).
3. Packages, signs, and verifies `~/.local/share/lumen/Lumen.app` (`io.github.trimbit.lumen`) with automatic timestamped backups before replacing any prior installation.
4. Installs a read-only `~/.local/bin/lumen` launcher and preserves existing configs, credentials, and paired clients (`sunshine_state.json`).

Start Lumen and pair your client:

```bash
lumen   # or ~/.local/bin/lumen
```

1. Open **https://localhost:47990** and sign in (accept the local self-signed TLS certificate on first visit).
2. Pair via Moonlight PIN, or open **https://localhost:47990/play** to stream directly in your browser.

> **Upgrade Note (Bundle ID Change):** Lumen uses the dedicated macOS Bundle ID `io.github.trimbit.lumen`. If upgrading from an older local build using `dev.lizardbyte.lumen`, remove the old `Lumen` entry (`-`) and re-add the new `Lumen.app` (`+`) in Privacy & Security, then restart Lumen. Your `~/.config/sunshine/sunshine_state.json` and paired Moonlight clients remain intact.

---

## macOS Permissions

Grant permissions to **`Lumen.app`** (`/Applications/Lumen.app` for Releases, or `~/.local/share/lumen/Lumen.app` for source builds) in **System Settings → Privacy & Security**:

| Permission | Required | Purpose |
|------------|----------|---------|
| **Screen & System Audio Recording** | Yes | Capturing the display via `ScreenCaptureKit` and native desktop audio via Core Audio System Tap (macOS 14.2+) |
| **Accessibility** | Yes | Injecting remote keyboard, mouse, and media key input (`CGEventPost`) |
| **Microphone** | Optional | Capturing a physical/virtual mic input device when explicitly configured |

> **Tip (Source Builds):** In the macOS file picker after clicking **`+`**, press **`⌘ + Shift + G`** and enter `~/.local/share/lumen` to select `Lumen.app` inside the hidden `.local` directory. **Restart Lumen** after granting Screen Recording so macOS picks up the new permission.

---

## Persistent Code Signing (Keep Permissions Across Upgrades)

macOS ties TCC permissions to an app's code signature. Ad-hoc signatures (`codesign --sign -`) change on every rebuild and force you to re-grant permissions. Create a local self-signed certificate once:

1. Open **Keychain Access** → menu **Keychain Access → Certificate Assistant → Create a Certificate…**
2. Set **Name** to `Lumen Local Development`, **Identity Type** to `Self Signed Root`, **Certificate Type** to `Code Signing`, and create it in your `login` keychain.
3. Run `./install.sh --deploy` (or specify a custom certificate with `LUMEN_SIGNING_IDENTITY="Your Cert" ./install.sh --deploy`).

Subsequent upgrades reuse the same certificate identity so macOS preserves all granted permissions.

---

## Run in Background (LaunchAgent)

Use the template at [docs/launchagent/com.lumen.stream.plist.example](docs/launchagent/com.lumen.stream.plist.example):

```bash
cp docs/launchagent/com.lumen.stream.plist.example ~/Library/LaunchAgents/com.lumen.stream.plist
# Replace YOUR_USERNAME in ~/Library/LaunchAgents/com.lumen.stream.plist
launchctl load -w ~/Library/LaunchAgents/com.lumen.stream.plist

# Restart after upgrading with ./install.sh --deploy:
launchctl kickstart -k gui/$(id -u)/com.lumen.stream
```

---

## Configuration Reference

Lumen stores runtime configuration in `~/.config/sunshine/` (retained for upstream Sunshine compatibility):
- `sunshine.conf` — Host & streaming settings
- `apps.json` — Launcher applications shown in Moonlight and `/play`
- `sunshine_state.json` & `credentials/` — Web UI credential hashes, TLS keys, and paired client certificates (**never delete `sunshine_state.json`** unless intentionally unpairing all clients)

### Code Defaults vs. Recommended Settings (`sunshine.conf`)

| Setting | Code Default | Recommended / Example | Description |
|---------|--------------|-----------------------|-------------|
| `audio_sink` | *(empty)* | `system` | Core Audio System Tap (macOS 14.2+) with ScreenCaptureKit fallback |
| `virtual_display` | `enabled` | `enabled` | On-demand `CGVirtualDisplay` creation per session |
| `virtual_display_scale` | `1.0` | `1.25` | Retina/HiDPI scale (`virtual_display_scale_clients` for per-client overrides) |
| `max_bitrate` | `0` *(unlimited)* | `80000` | Host bitrate cap in kbps (`0` defers to client request) |
| `upnp` | `disabled` | `disabled` | Automatic UPnP port forwarding (**opt-in** for security) |
| `capture_dynamic_range_macos` | `auto` | `auto` | `auto` \| `sdr` \| `hdr_local` \| `hdr_canonical` ([HDR Guide](docs/macos-hdr.md)) |
| `web_file_transfer_dir` | `~/Downloads/Lumen` | `~/Downloads/Lumen` | Default sandbox root for `/play` HTTPS file transfer |
| `web_files_allow_home` | `disabled` | `disabled` | Opt-in (`enabled`) to allow `/play` browsing across `$HOME` with path blacklists |
| `stream_mic` / `clipboard_sync` | `enabled` | `enabled` | Client mic AUHAL mixer & Foundation `0x5508` clipboard/file sync |
| `auto_bitrate` / `auto_fec` | `disabled` | `disabled` | Host-driven ABR / auto video FEC fallback for standard Moonlight clients |
| `dscp_tagging` | `enabled` | `enabled` | DSCP QoS packet marking (disable if Wi-Fi routers drop tagged packets) |
| `minimum_fps_target` | `0` | `0` | `0` enables staged idle ramp-down (`5 FPS` → `0.25 FPS`) |
| `video_pacing_threshold` | `65536` | `65536` | Frame byte threshold for UDP large-frame pacing (`0` disables) |

Optional WebRTC & TLS settings (`web_cert`, `web_pkey`, `webrtc_ice_servers`, `webrtc_turn_secret`, `webrtc_port_range`) are documented in [docs/webrtc-public-direct.md](docs/webrtc-public-direct.md).

> **Network Security:** Port `:47990` serves both `/play` and administrative APIs (`/api/config`, `/api/files/*`). Keep `:47990` on LAN or VPN (WireGuard/Tailscale) rather than exposing it directly to the public internet.

---

## Optional Virtual Gamepad Setup

Keyboard, mouse, audio, HDR, and `/play` work with standard macOS security. Only the **virtual HID gamepad** (`IOHIDUserDevice`) requires the restricted `com.apple.developer.hid.virtual.device` entitlement, which macOS permits on locally signed builds only with **AMFI** disabled (**SIP stays enabled**):

1. Shut down your Mac, hold the power button to enter **Recovery Mode**, and open **Terminal**.
2. Run `nvram boot-args="amfi_get_out_of_my_way=1"` and reboot normally.
3. Re-run `./install.sh --deploy` (it automatically detects AMFI state and attaches `hid_entitlements.plist`).
4. To undo later, run `nvram -d boot-args` in Recovery Mode.

---

## Complete Uninstall

```bash
# 1. Stop and remove LaunchAgent (if installed)
launchctl unload ~/Library/LaunchAgents/com.lumen.stream.plist 2>/dev/null || true
rm -f ~/Library/LaunchAgents/com.lumen.stream.plist

# 2. Remove installed app bundle, assets, backups, and launcher
rm -rf ~/.local/share/lumen ~/.local/bin/lumen

# 3. Optional: remove configuration, logs, and paired client state
rm -rf ~/.config/sunshine
```

If you previously disabled AMFI for gamepad support, boot into Recovery Mode and run `nvram -d boot-args`.

---

## Legal & Security Disclaimers

- **Apple Private APIs:** On-demand virtual displays rely on undocumented Apple frameworks (`CGVirtualDisplay` and `SkyLight`). Future macOS updates may alter or break these APIs without notice.
- **AMFI Security Warning:** Disabling AMFI (`amfi_get_out_of_my_way=1`) weakens macOS code-signing enforcement system-wide (even though SIP remains enabled). Only enable this if you explicitly need virtual gamepad support and understand the risk.
- **Clean-Room HDR Interoperability & Trademarks:** Lumen's HDR10+ and Dolby Vision 8.1/8.4 signaling/metadata generation is an independent clean-room interoperability implementation. Apple, macOS, Apple Silicon, Dolby Vision, HDR10+, Moonlight, LizardByte, Sunshine, Valve, and Steam are trademarks of their respective owners; Lumen is not affiliated with or endorsed by any of them.

---

## Documentation

- [Architecture & Technical Deep Dive](docs/architecture.md) — Pipelines, virtual display internals, VideoToolbox, ABR/FEC, and file breakdown
- [macOS HDR / EDR Guide](docs/macos-hdr.md) — HDR10, HDR10+, HLG, Dolby Vision, player settings, and HDCP limitations
- [WebRTC Remote & Public Deployment Guide](docs/webrtc-public-direct.md) — STUN/TURN, port ranges, reverse proxy isolation, and threat boundaries
- [LaunchAgent Example](docs/launchagent/com.lumen.stream.plist.example) — macOS background daemon template
- [Windows Companion Build](https://github.com/trimbit/foundation-sunshine) — Companion `AlkaidLab/foundation-sunshine` build sharing Lumen's `/play` WebRTC client and sandboxed file transfer
- [Contributing Guide](CONTRIBUTING.md) · [AI Agent Guidelines](AGENTS.md) · [Security Policy](SECURITY.md) · [Changelog](CHANGELOG.md) · [Dual-Platform Sync (Maintainers)](docs/dual-platform-sync.md)

---

## Acknowledgments & License

Lumen builds on [LizardByte/Sunshine](https://github.com/LizardByte/Sunshine), [saxlamen/Lumen](https://github.com/saxlamen/Lumen), [Moonlight](https://moonlight-stream.org/), [libdatachannel](https://github.com/paullouisageneau/libdatachannel), and [TPCircularBuffer](https://github.com/michaeltyson/TPCircularBuffer).

Licensed under **[GPL-3.0-only](LICENSE)**. See [NOTICE](NOTICE) for GPLv3 §5(a) modification notices and third-party attributions.
