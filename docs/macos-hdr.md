# macOS Virtual Display HDR / EDR Guide

Lumen supports end-to-end HDR streaming on **Apple Silicon Macs running macOS 15 or newer**, combining an on-demand HDR/EDR `CGVirtualDisplay`, `ScreenCaptureKit` Rec.2100 capture, a zero-copy 2-pass Metal luminance analyzer, and native `VTCompressionSession` encoding.

---

## 1. Supported Formats & Negotiation

| Format | Transport / Metadata | Requirements |
|---|---|---|
| **HDR10 (PQ)** | BT.2020 + ST 2084 PQ, in-band ST.2086 MDCV & CLLI | Client HDR enabled (10-bit HEVC) |
| **HDR10+** | ST 2094-40 Type-35 prefix SEI via Metal per-frame analysis | HEVC PQ; default dynamic format when client supports it or omits `dynamicHdrCaps` |
| **HLG** | BT.2020 + ARIB STD-B67 (`dynamicRangeMode=2`) | Client requests HLG (`dynamicRange=2`); `UNSPEC62` stripped |
| **Dolby Vision 8.1 / 8.4** | `UNSPEC62` RPU (`X-SS-Dynamic-HDR: 4` / `5`) | Client reports `dynamicHdrCaps` + `dolbyVisionDirectSurface=1` (e.g., Moonlight macOS Enhanced / Moonlight V+ on DV-capable display), **4:2:0 chroma**, Limited Range |
| **YUV 4:4:4 10-bit HDR** | `HEVC_Main44410_AutoLevel` | Client requests `chromaSamplingType=1` + HDR (automatically falls back from DV to HDR10+ / HDR10) |

---

## 2. How Virtual Display HDR Works

Implemented in `src/platform/macos/vd_helper.m`, `src/platform/macos/virtual_display.m`, and `src/platform/macos/display.mm`:

1. **On-demand HDR activation (`capture_dynamic_range_macos = auto`)**:
   - When the client requests HDR on Apple Silicon macOS 15+, `vd_helper` sets `CGVirtualDisplayMode` `transferFunction = 1`, `CGVirtualDisplaySettings.isReference = YES`, and Display P3 primaries on the descriptor.
   - Reference mode provides **`10x` (1000 cd/m²) EDR headroom** with a **100 cd/m² SDR white reference** across both Native 1x and HiDPI 2x modes.
   - When the client requests SDR (or on non-HDR-capable hosts), `vd_helper` uses the standard SDR descriptor and restores `potEDR = 1.0x`.
2. **Stable ColorSync identity**:
   - HDR flags never alter `(vendorID = 0xF0F0, productID, serialNum = 0x4C554E01)`, so switching between SDR and HDR on the same geometry reuses the same macOS display identity without accumulating duplicate ColorSync ICC profiles.
3. **Three-tier fallback ladder**:
   - `(HiDPI, HDR)` → `(1x, HDR, productID=0x5678)` → `(1x, SDR, productID=0x5678)`.
4. **Headless-safe EDR reporting**:
   - `vd_helper` measures `maximumPotentialExtendedDynamicRangeColorComponentValue` directly and reports it back to `display.mm`, avoiding `[NSScreen screens]` refresh races right after display creation.

---

## 3. Configuration (`sunshine.conf` / Web UI)

In `sunshine.conf` (or Web UI → Configuration → VideoToolbox Encoder):

```ini
# Dynamic range mode:
#   auto (default)  - follow client HDR request with Rec.2100 canonical capture
#   sdr             - force SDR virtual display and capture
#   hdr_local       - capture ScreenCaptureKit .hdrLocalDisplay
#   hdr_canonical   - capture ScreenCaptureKit .hdrCanonicalDisplay when client requests 10-bit
capture_dynamic_range_macos = auto

# Optional mastering luminance overrides in cd/m² (-1 derives peak = 100 * maxEDRRatio):
# hdr_max_luminance_macos = -1   # range: -1 or 0..10000
# hdr_min_luminance_macos = -1   # range: -1 or 0..100
# hdr_max_cll_macos = -1         # range: -1 or 0..10000
# hdr_max_fall_macos = -1        # range: -1 or 0..10000
```

---

## 4. Client Compatibility

- **Moonlight macOS Enhanced / Moonlight V+**:
  - Sends `x-ss-video[0].dynamicHdrCaps`, `dolbyVisionDirectSurface`, `dynamicHdrPreference`, and client brightness triad; negotiates Dolby Vision 8.1/8.4 (when using 4:2:0 and DV-capable display), HDR10+, or plain HDR10/HLG via `X-SS-Dynamic-HDR` and `X-SS-Dynamic-HDR-Fallback`.
- **Standard Moonlight / VoidLink (iOS / iPadOS / Apple TV)**:
  - Standard clients that omit `dynamicHdrCaps` receive standard **HDR10 (BT.2020 + PQ + ST.2086)** along with compatible HDR10+ prefix SEIs (`X-SS-Dynamic-HDR: 1`), without Dolby Vision RPU negotiation.
  - **Recommended client settings**: Use **4:2:0** and **Limited (Video) Color Range** (`Full Color Range = Off`) when streaming HDR to iOS/Apple clients for accurate black levels and contrast; disable YUV 4:4:4 when testing Dolby Vision.

---

## 5. Practical Behavior & Known Limitations

### Desktop SDR White vs. HDR Highlights
- Because the HDR virtual display uses `isReference = YES` (100 cd/m² SDR white reference, 1000 cd/m² EDR peak), ordinary macOS desktop UI (Finder, white toolbars, SDR webpages) intentionally remains at ~100 cd/m² while only HDR/EDR content scales up to 1000 cd/m². Viewing an SDR-only desktop in HDR mode will not look brighter than SDR—test with actual HDR content.

### Local Video Players
- **IINA**: By default IINA tone-maps HDR down to SDR. Enable **Settings → Video/Audio → Enable HDR support** (`enableHdrSupport = true`) and disable **Enable tone mapping** (`enableToneMapping = false`).
- **QuickTime Player / Infuse / Native `AVPlayer` / Metal apps**: Render EDR natively without extra flags (`hvc1` codec tag recommended for QuickTime Player compatibility).

### Browsers & Streaming Services
- **Non-DRM Web HDR (HTML5 `<video>`, Jellyfin Web, YouTube, etc.)**:
  - Works in both Safari and Chrome on the HDR virtual display when playing real HDR10/AV1/HEVC streams.
  - In Chrome, ensure **Use hardware acceleration when available** is ON and `chrome://flags/#force-color-profile` is set to **Default**.
  - YouTube web players may still default to `bt709` SDR depending on upload codec availability, explicit `HDR` quality selection in the gear menu, or browser `video-dynamic-range` media-query support.
  - Avoid third-party software dimming, color-table filters, or mirroring the virtual display to an SDR monitor—any of these can clamp EDR headroom back to `1.0x`.
- **Hardware DRM / HDCP Streams (Netflix, Apple TV+, Disney+, Prime Video, etc.)**:
  - `CGVirtualDisplay` is a software framebuffer and does not provide a physical HDCP 2.2 hardware link (`AppleSEPHDCPManager` / `AppleHDCPInterface` only attach to physical display ports).
  - Services that require FairPlay / Widevine L1 + HDCP 2.2 will withhold 4K/HDR or fall back to SDR on a software virtual display. Use a physical HDMI/DP dummy plug supporting HDCP 2.2 + HDR10, or play DRM content natively on the client device.
