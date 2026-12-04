# Mac / Win 双端共用代码与同步架构

本文档记录 Lumen Mac 仓（本仓库 `lumen`）与 Win 仓（同级目录 `../foundation-sunshine`）之间的共用代码边界、接口契约与日常单向同步流程。

---

## 1. 仓库定位与协作原则

- **唯一共用代码源（Mac 仓）**：`lumen`（分支 `main`）
  - 所有跨平台共用模块均在 Mac 仓修改、测试并提交，再单向同步到 Win 仓。
- **目标下游（Win 仓）**：`../foundation-sunshine`（分支 `lumen-main`）
  - 基于上游 `AlkaidLab/foundation-sunshine` 维护少量线性扩展 commit，并通过 `.github/workflows/lumen-auto-sync.yml`（每 3 天自动检查或手动 `workflow_dispatch`）rebase 上游新版本、编译 `sunshine.exe` + `/play` 并打包发布。
- **不建第三仓**：以 `scripts/sync_lumen_shared.py` + `.lumen-shared.lock.json`（SHA-256 指纹锁）替代多仓 submodule，避免双端联调切换成本与上游 rebase 冲突面。

---

## 2. 共用范围 vs 各自维护边界

### 100% 共用（由 `scripts/sync_lumen_shared.py` 托管，共 51 项）
1. **C++ 纯逻辑 / 协议核（9 个文件，1:1 逐字节一致）**：
   - `src/audio_silence_gate.h`
   - `src/web_files/web_files.h`、`src/web_files/web_files.cpp`、`tests/unit/test_web_files.cpp`
   - `src/webrtc/webrtc_protocol.h`、`src/webrtc/webrtc_protocol.cpp`
   - `src/webrtc/webrtc_rtp.h`、`src/webrtc/webrtc_rtp.cpp`
   - `tests/unit/test_webrtc_protocol.cpp`
2. **前端 `/play` 共用内芯（29 个文件，1:1 逐字节一致）**：
   - `src_assets/common/assets/web/play/*` → `src_assets/common/play/src/*`
   - 包含模块化后的 `PlayApp.vue`、`PlayConnectForm.vue`、`PlayHudBar.vue`、`PlayQuickSettingsDrawer.vue`、`PlayStatusOverlays.vue`、`play_settings.js`、`play_clipboard.js`、`CustomButtonsOverlay.vue`、`CustomButtonsToolbar.vue`、`CustomButtonsProfilePanel.vue`、`CustomButtonsPaletteDrawer.vue`、`CustomButtonsInspector.vue`、`CustomButtonsTransferModal.vue`、`custom_buttons*.js/css`、`FileTransferDrawer.vue`、`HudCustomizerDrawer.vue`、`PlayDrawer.vue`、`cursor_controller.js`、`reconnect_controller.js`、`webrtc_session.js`、`webgl_renderer.js`、`input_handler.js`、`moonlight_input.js`、`file_transfer.js`、`hud_config.js`、`play_ui.css`。
3. **前端单元测试（11 个文件，确定性路径重写）**：
   - `tests/web/*.mjs`（同步时将 `../../src_assets/common/assets/web/play/` 改写为 `../../src_assets/common/play/src/`）。
4. **多语言 `play.*` 词条（2 个文件，结构化合并）**：
   - 从 Mac `src_assets/common/assets/web/public/assets/locale/{en,zh}.json` 提取 `play` 节点合并至 Win `src_assets/common/play/src/locale/{en,zh}.json`，完整保留 Win 独有的 `navbar` 等顶层键。

### 各自维护、严禁覆盖的隔离边界
- **Mac 独有**：`src_assets/common/assets/web/play.html`（通过 `<template #navbar><navbar /></template>` 挂载导航栏，保住单一 Vite 与 ~1.5s `--web-only` 构建）、`src/webrtc/webrtc_host.{h,cpp}`、macOS 虚拟屏 / VideoToolbox / Core Audio / 微动降帧 / 自研 ABR。
- **Win 独有（脚本硬保护）**：`src_assets/common/play/src/{main.js,PlayNavbar.vue,play_base.css,play_i18n.js,play_session_guard.js}`、`tests/web/test_play_shell.mjs`、`src/webrtc/webrtc_host.{h,cpp}`、`src/webrtc/webrtc_abr.{h,cpp}`、`src/webrtc/clipboard_wire.{h,cpp}`、`src/confighttp/{webrtc,web_files,play}.{h,cpp}`、上游 NVENC / VDD / VRR 降帧与 `streaming/abr`。

---

## 3. `/api/webrtc/config` 双端契约

两端 `GET /api/webrtc/config` 统一返回以下结构（并保留旧顶层字段向后兼容）：

- `status`: `true`
- `platform`: `"macos"` | `"windows"` | `"linux"` | `"unknown"`
- `apps`: `Array<{ name: string, index: number, id?: number }>`（`id` 双端统一为整数）
- `capabilities`:
  - `hidpiScale`: Mac `true` / Win `true`
  - `localCursor`: Mac `true` / Win `false`
  - `adaptiveResolution`: Mac `true` / Win `false`
  - `virtualDisplay`: Mac `false` / Win `true`
  - `mic`: 同 `micEnabled`
  - `clipboard`: 同 `clipboardEnabled`
  - `fileTransfer`: `true`

前端通过 `<slot name="navbar" />` 隔离导航外壳，通过 `capabilities` 自动显隐平台差异选项，并对未返回 `capabilities` 的老后端提供安全回退。

---

## 4. 日常同步与验证命令

```bash
# 1. 在 Mac 仓开发并验证
./scripts/build.sh
./scripts/test.sh
node --test tests/web/*.mjs

# 2. 查看与 Win 仓差异并一键同步
python3 scripts/sync_lumen_shared.py --diff-win
python3 scripts/sync_lumen_shared.py --sync
python3 scripts/sync_lumen_shared.py --check
python3 -m unittest tests/scripts/test_sync_lumen_shared.py

# 3. 在 Win 仓验证前端单测与独立 /play Vite 构建
(cd ../foundation-sunshine && node --test tests/web/*.mjs)
(cd ../foundation-sunshine/src_assets/common/play && npm run build)
```

> 如需指定自定义 Win 仓路径，可传入 `--win-repo /path/to/foundation-sunshine` 或设置环境变量 `LUMEN_WIN_REPO`。
