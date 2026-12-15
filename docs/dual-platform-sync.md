# Dual-Platform Shared Module Sync (Maintainer Guide)

> **Maintainer-Only Tooling (Optional for External Contributors)**
>
> This document describes the maintainer workflow for synchronizing
> platform-agnostic modules from this repository (macOS `lumen`) to a separate
> downstream Windows repository (`foundation-sunshine`, branch `lumen-main`).
>
> **External contributors do NOT need a Windows checkout.** If you edit any of
> the shared modules listed below, you can verify lockfile consistency locally
> with:
>
> ```bash
> python3 scripts/sync_lumen_shared.py --check-mac-only
> python3 -m unittest tests/scripts/test_sync_lumen_shared.py
> ```

---

## 1. Repository Roles & Sync Model

- **Single Source of Truth (macOS `lumen`):**
  All cross-platform shared modules are authored, tested, and committed in this
  repository first, then synchronized one-way to the downstream Windows tree.
- **Lockfile-Verified Sync (No Submodules):**
  `scripts/sync_lumen_shared.py` and `.lumen-shared.lock.json` (SHA-256
  fingerprints) track managed files without introducing Git submodules or a
  third repository.
- **Custom Windows Checkout Path:**
  Maintainers can pass `--win-repo /path/to/foundation-sunshine` or set the
  `LUMEN_WIN_REPO` environment variable when running cross-repo diff/sync
  commands.

---

## 2. Shared Scope vs. Platform-Specific Boundaries

### Managed Shared Modules (`scripts/sync_lumen_shared.py`, 51 entries)

1. **C++ Pure Logic & Protocol Cores (9 files, 1:1 byte-identical):**
   - `src/audio_silence_gate.h`
   - `src/web_files/web_files.h`, `src/web_files/web_files.cpp`,
     `tests/unit/test_web_files.cpp`
   - `src/webrtc/webrtc_protocol.h`, `src/webrtc/webrtc_protocol.cpp`
   - `src/webrtc/webrtc_rtp.h`, `src/webrtc/webrtc_rtp.cpp`
   - `tests/unit/test_webrtc_protocol.cpp`
2. **Modular `/play` Web Client Core (29 files, 1:1 byte-identical):**
   - `src_assets/common/assets/web/play/*` → `src_assets/common/play/src/*`
   - Includes `PlayApp.vue`, `PlayConnectForm.vue`, `PlayHudBar.vue`,
     `PlayQuickSettingsDrawer.vue`, `PlayStatusOverlays.vue`,
     `play_settings.js`, `play_clipboard.js`, `CustomButtons*.vue`,
     `custom_buttons*.js/css`, `FileTransferDrawer.vue`,
     `HudCustomizerDrawer.vue`, `PlayDrawer.vue`, `cursor_controller.js`,
     `reconnect_controller.js`, `webrtc_session.js`, `webgl_renderer.js`,
     `input_handler.js`, `moonlight_input.js`, `file_transfer.js`,
     `hud_config.js`, and `play_ui.css`.
3. **Web UI Unit Tests (11 files, deterministic import-path rewrite):**
   - `tests/web/*.mjs` (rewrites `../../src_assets/common/assets/web/play/` to
     `../../src_assets/common/play/src/` on sync).
4. **Localized `play.*` Keys (2 files, structured JSON merge):**
   - Extracts the `play` subtree from
     `src_assets/common/assets/web/public/assets/locale/{en,zh}.json` and merges
     it into the Windows `play` locale files while preserving Windows-only
     top-level keys (such as `navbar`).

### Platform-Specific Isolation Boundaries (Never Overwritten)

- **macOS-only:** `src_assets/common/assets/web/play.html` (mounts the navbar
  via `<template #navbar><navbar /></template>` for single-Vite `--web-only`
  builds), `src/webrtc/webrtc_host.{h,cpp}`, and all macOS capture, virtual
  display, VideoToolbox, Core Audio, idle throttling, and ABR implementations.
- **Windows-only (protected by sync script):**
  `src_assets/common/play/src/{main.js,PlayNavbar.vue,play_base.css,play_i18n.js,play_session_guard.js}`,
  `tests/web/test_play_shell.mjs`, Windows `src/webrtc/webrtc_host.{h,cpp}`,
  `src/webrtc/clipboard_wire.{h,cpp}`, `src/confighttp/{webrtc,web_files,play}.{h,cpp}`,
  and Windows NVENC/VDD/VRR subsystems.

---

## 3. `/api/webrtc/config` Cross-Platform Contract

Both macOS and Windows backends return the following JSON schema from
`GET /api/webrtc/config` (retaining legacy top-level fields for backward
compatibility):

- `status`: `true`
- `platform`: `"macos"` | `"windows"` | `"linux"` | `"unknown"`
- `apps`: `Array<{ name: string, index: number, id?: number }>` (`id` is always an integer)
- `displays`: `Array<{ index: number, name: string, label?: string, primary?: boolean }>`
- `activeDisplayIndex`: `number` (`0..N-1` when actively capturing, `-1` when idle/unknown)
- `capabilities`:
  - `hidpiScale`: macOS `true` / Windows `true`
  - `localCursor`: macOS `true` / Windows `false`
  - `adaptiveResolution`: macOS `true` / Windows `false`
  - `virtualDisplay`: macOS `false` / Windows `true`
  - `mic`: mirrors `micEnabled`
  - `clipboard`: mirrors `clipboardEnabled`
  - `fileTransfer`: `true`

The `/play` frontend isolates host navigation shells via `<slot name="navbar" />`
and conditionally renders platform-specific options from `capabilities` with
safe fallbacks for older backends.

---

## 4. Verification & Maintainer Sync Commands

```bash
# Contributors & maintainers (macOS repository only):
./scripts/build.sh
./scripts/test.sh
node --test tests/web/*.mjs
python3 scripts/sync_lumen_shared.py --check-mac-only
python3 -m unittest tests/scripts/test_sync_lumen_shared.py

# Maintainers with a local downstream Windows checkout:
export LUMEN_WIN_REPO=/path/to/foundation-sunshine
python3 scripts/sync_lumen_shared.py --diff-win
python3 scripts/sync_lumen_shared.py --sync
python3 scripts/sync_lumen_shared.py --check

# Verify synced Windows Web UI tests and bundle:
(cd "$LUMEN_WIN_REPO" && node --test tests/web/*.mjs)
(cd "$LUMEN_WIN_REPO/src_assets/common/play" && npm run build)
```
