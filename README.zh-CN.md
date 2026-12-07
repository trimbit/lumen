# Lumen

**专为 Apple Silicon 打造的 macOS 原生游戏与桌面串流服务端。**

[![Platform](https://img.shields.io/badge/macOS-14%2B%20Apple%20Silicon-000000?logo=apple)](https://github.com/trimbit/lumen)
[![Latest Release](https://img.shields.io/github/v/release/trimbit/lumen)](https://github.com/trimbit/lumen/releases)
[![CI](https://github.com/trimbit/lumen/actions/workflows/ci.yml/badge.svg)](https://github.com/trimbit/lumen/actions/workflows/ci.yml)
[![License: GPL-3.0-only](https://img.shields.io/badge/License-GPL--3.0--only-blue.svg)](LICENSE)

[English](README.md) | **简体中文**

Lumen 是面向 macOS 深度重构的 [LizardByte/Sunshine](https://github.com/LizardByte/Sunshine) 分支（经由 [saxlamen/Lumen](https://github.com/saxlamen/Lumen) 演进而来），围绕 Apple Silicon 原生音视频与虚拟屏栈重写核心管线。无需繁琐配置即可将 Mac 画面与系统声音低延迟串流至任意 [Moonlight](https://moonlight-stream.org/) 客户端或现代浏览器（`/play`）。

---

## 核心特性

- **原生 VideoToolbox 硬件编码** — 基于 `VTCompressionSession` 的零拷贝 IOSurface 管线，支持 H.264（修复 Apple Silicon 全帧 IDR 缺陷）、HEVC（含 4:4:4 10-bit）与 AV1，采集与编码并行解耦（M4 上 1440p120 HEVC 平均编码延迟约 4.8 ms）。
- **按需 SDR & HDR/EDR 虚拟显示器** — 连接时自动按客户端分辨率、刷新率与 Retina/HiDPI 缩放创建 `CGVirtualDisplay`，断开自动销毁；macOS 15+ 支持按需开启 10x（1000 nit）参考级 EDR 与 HDR10、HDR10+、HLG、Dolby Vision 8.1/8.4 协商（详见 [HDR 指南](docs/macos-hdr.md)）。
- **零配置原生系统音频** — 优先使用 Core Audio System Tap（macOS 14.2+，带时钟漂移补偿与宿主机静音），自动回退 ScreenCaptureKit，宿主机串流无需安装 BlackHole。
- **内置 WebRTC 浏览器客户端（`/play`）** — 访问 `https://<host>:47990/play` 即可免客户端串流，支持 AV1/H.265/H.264 最高 **500 Mbps**、画面适配模式（`contain`/`cover`/`fill`）、内置与自定义场景预设、iOS 风格触控/触控笔透传、自定义虚拟按键浮层、剪贴板同步、麦克风回传、沙箱文件传输与 PWA 全屏。
- **弱网自适应与静止节能** — 支持流中动态码率（ABR）、动态/自动 Reed-Solomon 视频 FEC、大帧 UDP 平滑发包、多级静止降帧（`5 → 0.25 FPS`）以及与 FEC 对齐的音频静音门控。
- **完整桌面体验** — 支持 Foundation（`0x5508`）双向文本/图片/Finder 文件剪贴板同步、客户端麦克风混音（AUHAL）、原生 macOS Caps Lock/媒体键以及可选虚拟 HID 手柄。

---

## 系统要求

- **Apple Silicon Mac**（M1 / M2 / M3 / M4，`arm64`）
- **macOS 14 (Sonoma) 或更高版本**（HDR/EDR 虚拟屏需 macOS 15+）
- **Xcode Command Line Tools**（`xcode-select --install`）与 **[Homebrew](https://brew.sh/)** *（仅源码编译需要；预编译 Release 已内置全部运行时依赖库）*
- **客户端**：[Moonlight](https://moonlight-stream.org/) 或任意支持 WebRTC 的现代浏览器

---

## 5 分钟快速开始

### 方式一：直接下载预编译 Release（免装 Homebrew）

1. 前往 [GitHub Releases](https://github.com/trimbit/lumen/releases) 下载 `Lumen-v*-macos-arm64.dmg`（或 `.zip`），将 **`Lumen.app`** 拖入 **`/Applications`**（应用程序）。
2. 由于预编译包为临时自签（未经过 Apple 公证），首次运行前先移除隔离属性：
   ```bash
   xattr -cr /Applications/Lumen.app
   ```
3. 启动 **`/Applications/Lumen.app`**，浏览器打开 **https://localhost:47990**（或 **https://localhost:47990/play**）。

### 方式二：源码编译部署（推荐，支持持久化证书免重授权）

```bash
git clone https://github.com/trimbit/lumen.git
cd lumen
./install.sh --deploy
```

`./install.sh --deploy` 会自动完成以下流程：
1. 检查 macOS 版本、Apple Silicon 架构，并自动通过 Homebrew 补装缺失依赖（`cmake`、`pkg-config`、`boost`、`openssl@3`、`opus`、`miniupnpc`、`node`）。
2. 在独立的 `build-deploy/` 目录以低优先级（`nice -n 10`）增量编译，不影响正常串流。
3. 打包、签名并校验 `~/.local/share/lumen/Lumen.app`（Bundle ID：`io.github.trimbit.lumen`），替换前自动创建带时间戳的备份。
4. 安装只读启动命令 `~/.local/bin/lumen`，默认完整保留已有配置、凭据与已配对设备（`sunshine_state.json`）。

启动 Lumen 并开始配对：

```bash
lumen   # 或 ~/.local/bin/lumen
```

1. 浏览器打开 **https://localhost:47990** 登录（首次访问需确认本地自签证书）。
2. 使用 Moonlight 输入 PIN 配对，或直接打开 **https://localhost:47990/play** 进行浏览器串流。

> **升级提示（Bundle ID 变更）：** Lumen 现使用独立的 macOS Bundle ID `io.github.trimbit.lumen`。如果你从旧版 `dev.lizardbyte.lumen` 升级，请在“隐私与安全性”中选中旧 `Lumen` 点 **`-`** 删除，再点 **`+`** 添加新的 `Lumen.app` 并重启服务；`~/.config/sunshine/sunshine_state.json` 及已配对客户端不受影响。

---

## macOS 权限清单

在 **系统设置 → 隐私与安全性** 中为 **`Lumen.app`**（Release 版位于 `/Applications/Lumen.app`，源码部署版位于 `~/.local/share/lumen/Lumen.app`）授予以下权限：

| 权限项 | 是否必需 | 用途 |
|--------|----------|------|
| **录屏与系统录音** | 必需 | 通过 `ScreenCaptureKit` 采集画面，并通过 Core Audio System Tap（macOS 14.2+）原生采集桌面声音 |
| **辅助功能** | 必需 | 注入远程键盘、鼠标与媒体键输入（`CGEventPost`） |
| **麦克风** | 可选 | 仅在显式采集物理/虚拟麦克风输入设备时需要 |

> **小技巧（源码部署）：** 点 **`+`** 弹出选文件框后，按 **`⌘ + Shift + G`** 输入 `~/.local/share/lumen` 即可选中隐藏目录里的 `Lumen.app`。勾选屏幕录制权限后**务必重启一次 Lumen** 使新授权生效。

---

## 持久化代码签名（升级免重授权）

macOS 将 TCC 隐私权限绑定到应用的代码签名特征。临时签名（`codesign --sign -`）每次重编都会变化，导致权限失效。建议一次性创建本地自签代码签名证书：

1. 打开 **钥匙串访问** → 菜单 **钥匙串访问 → 证书助理 → 创建证书…**
2. **名称**填 `Lumen Local Development`，**身份类型**选 `自签名根证书`，**证书类型**选 `代码签名`，保存到 `登录` 钥匙串。
3. 执行 `./install.sh --deploy`（或通过 `LUMEN_SIGNING_IDENTITY="你的证书名" ./install.sh --deploy` 指定自定义证书）。

后续每次升级均复用同一证书签名，macOS 会自动保留全部已授权限。

---

## 后台常驻服务（LaunchAgent）

使用模板文件 [docs/launchagent/com.lumen.stream.plist.example](docs/launchagent/com.lumen.stream.plist.example)：

```bash
cp docs/launchagent/com.lumen.stream.plist.example ~/Library/LaunchAgents/com.lumen.stream.plist
# 将 ~/Library/LaunchAgents/com.lumen.stream.plist 中的 YOUR_USERNAME 替换为你的 macOS 用户名
launchctl load -w ~/Library/LaunchAgents/com.lumen.stream.plist

# 通过 ./install.sh --deploy 升级后热重启服务：
launchctl kickstart -k gui/$(id -u)/com.lumen.stream
```

---

## 关键配置参考

配置目录位于 `~/.config/sunshine/`（沿用 Sunshine 兼容路径）：
- `sunshine.conf` — 服务端与串流参数
- `apps.json` — Moonlight 与 `/play` 中显示的应用列表
- `sunshine_state.json` 与 `credentials/` — Web UI 凭据哈希、TLS 密钥与已配对客户端证书（**切勿随意删除 `sunshine_state.json`**，否则所有客户端需重新配对）

### 代码默认值 vs. 推荐配置（`sunshine.conf`）

| 配置项 | 代码默认值 | 推荐/示例值 | 说明 |
|--------|------------|-------------|------|
| `audio_sink` | *（空）* | `system` | Core Audio System Tap（macOS 14.2+），自动回退 ScreenCaptureKit |
| `virtual_display` | `enabled` | `enabled` | 按需创建与销毁 `CGVirtualDisplay` 虚拟屏 |
| `virtual_display_scale` | `1.0` | `1.25` | Retina/HiDPI 缩放倍率（支持 `virtual_display_scale_clients` 按客户端覆盖） |
| `max_bitrate` | `0`*（不限）* | `80000` | 宿主机码率上限（kbps，`0` 表示遵循客户端请求） |
| `upnp` | `disabled` | `disabled` | 自动 UPnP 端口映射（出于安全默认关闭，需手动开启） |
| `capture_dynamic_range_macos` | `auto` | `auto` | `auto` \| `sdr` \| `hdr_local` \| `hdr_canonical`（详见 [HDR 指南](docs/macos-hdr.md)） |
| `web_file_transfer_dir` | `~/Downloads/Lumen` | `~/Downloads/Lumen` | `/play` HTTPS 文件传输默认沙箱根目录 |
| `web_files_allow_home` | `disabled` | `disabled` | 显式设为 `enabled` 才开放 `$HOME` 浏览（仍受敏感路径黑名单保护） |
| `stream_mic` / `clipboard_sync` | `enabled` | `enabled` | 客户端麦克风 AUHAL 混音与 Foundation `0x5508` 剪贴板/文件同步 |
| `auto_bitrate` / `auto_fec` | `disabled` | `disabled` | 面向标准 Moonlight 客户端的宿主机端 ABR / 自动视频 FEC |
| `dscp_tagging` | `enabled` | `enabled` | 音视频 UDP 包 DSCP QoS 标记（若路由器丢包可设为 `disabled`） |
| `minimum_fps_target` | `0` | `0` | `0` 表示启用多级静止降帧（`5 FPS` → `0.25 FPS`） |
| `video_pacing_threshold` | `65536` | `65536` | 触发大帧 UDP 平滑发包的字节阈值（`0` 关闭） |

WebRTC 与自定义 TLS 证书配置（`web_cert`、`web_pkey`、`webrtc_ice_servers`、`webrtc_turn_secret`、`webrtc_port_range`）详见 [docs/webrtc-public-direct.md](docs/webrtc-public-direct.md)。

> **网络安全提示：** `:47990` 同时承载 `/play` 与管理后台/文件传输接口（`/api/config`、`/api/files/*`）。请仅在局域网或 VPN（WireGuard / Tailscale）中使用，切勿直接裸露到公网。

---

## 可选：虚拟手柄配置（AMFI）

键鼠、音视频、HDR 与 `/play` 在系统默认安全设置下即可完整使用。仅**虚拟 HID 手柄**（`IOHIDUserDevice`）需要受限权限 `com.apple.developer.hid.virtual.device`，本地签名构建需关闭 **AMFI**（**无需关闭 SIP**）：

1. 彻底关机后长按电源键进入 **恢复模式（Recovery Mode）**，打开 **终端**。
2. 执行 `nvram boot-args="amfi_get_out_of_my_way=1"` 后正常重启。
3. 重新执行 `./install.sh --deploy`（脚本会自动检测 AMFI 状态并附加 `hid_entitlements.plist`）。
4. 如需恢复系统默认状态，在恢复模式终端执行 `nvram -d boot-args`。

---

## 完整卸载步骤

```bash
# 1. 停止并移除 LaunchAgent（如已安装）
launchctl unload ~/Library/LaunchAgents/com.lumen.stream.plist 2>/dev/null || true
rm -f ~/Library/LaunchAgents/com.lumen.stream.plist

# 2. 删除应用包、资源、历史备份与启动命令
rm -rf ~/.local/share/lumen ~/.local/bin/lumen

# 3. 可选：删除配置、日志与已配对设备状态
rm -rf ~/.config/sunshine
```

若此前为手柄功能关闭过 AMFI，请进入恢复模式执行 `nvram -d boot-args`。

---

## 法律与安全免责声明

- **Apple 私有 API 风险：** 按需虚拟屏依赖未公开的 `CGVirtualDisplay` 与 `SkyLight` 接口，未来 macOS 系统更新可能更改或失效，不作兼容性保证。
- **AMFI 全局安全提示：** 关闭 AMFI（`amfi_get_out_of_my_way=1`）会降低整个系统的代码签名校验强度（即使 SIP 仍保持开启）。仅在明确需要虚拟手柄并充分了解风险时启用。
- **净室 HDR 互操作与商标声明：** Lumen 的 HDR10+ 与 Dolby Vision 8.1/8.4 协商及元数据生成为独立净室互操作实现。Apple、macOS、Apple Silicon、Dolby Vision、HDR10+、Moonlight、LizardByte、Sunshine、Valve、Steam 均为各自权利人的商标；Lumen 为独立开源项目，与上述任何实体无隶属或背书关系。

---

## 文档索引

- [架构与技术详解](docs/architecture.md) — 采集/编码/音频/输入管线、虚拟屏机制、VideoToolbox、ABR/FEC 与源码清单
- [macOS HDR / EDR 指南](docs/macos-hdr.md) — HDR10、HDR10+、HLG、Dolby Vision、播放器配置与 HDCP 限制
- [WebRTC 远程与公网部署指南](docs/webrtc-public-direct.md) — STUN/TURN、固定端口段、反代安全隔离与威胁边界
- [LaunchAgent 配置模板](docs/launchagent/com.lumen.stream.plist.example) — macOS 后台常驻服务示例
- [Windows 伴生版（foundation-sunshine）](https://github.com/trimbit/foundation-sunshine) — 共享 Lumen `/play` WebRTC 客户端与沙箱文件传输的 Windows 伴生构建
- [贡献指南](CONTRIBUTING.md) · [AI Agent 协作规范](AGENTS.md) · [安全策略](SECURITY.md) · [更新日志](CHANGELOG.md) · [双端共用同步（维护者文档）](docs/dual-platform-sync.md)

---

## 致谢与许可证

Lumen 基于 [LizardByte/Sunshine](https://github.com/LizardByte/Sunshine)、[saxlamen/Lumen](https://github.com/saxlamen/Lumen)、[Moonlight](https://moonlight-stream.org/)、[libdatachannel](https://github.com/paullouisageneau/libdatachannel) 与 [TPCircularBuffer](https://github.com/michaeltyson/TPCircularBuffer) 构建。

本项目采用 **[GPL-3.0-only](LICENSE)** 许可证发布；GPLv3 §5(a) 修改声明与第三方许可归属请见 [NOTICE](NOTICE)。
