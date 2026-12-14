# Lumen

[![Platform](https://img.shields.io/badge/macOS-14%2B%20Apple%20Silicon-000000?logo=apple)](https://github.com/trimbit/lumen)
[![Latest Release](https://img.shields.io/github/v/release/trimbit/lumen)](https://github.com/trimbit/lumen/releases)
[![CI](https://img.shields.io/github/actions/workflow/status/trimbit/lumen/ci.yml?label=CI)](https://github.com/trimbit/lumen/actions/workflows/ci.yml)
[![License: GPL-3.0-only](https://img.shields.io/badge/License-GPL--3.0--only-blue.svg)](LICENSE)

[English](README.md) | **简体中文**

## 这是什么

Lumen 是一个运行于 Apple Silicon macOS 的开源自托管串流服务端，派生自 [LizardByte/Sunshine](https://github.com/LizardByte/Sunshine)（经由 [saxlamen/Lumen](https://github.com/saxlamen/Lumen)）。支持 [Moonlight](https://moonlight-stream.org/) 客户端，并内置基于 WebRTC 的浏览器客户端 `/play`，适用于局域网或自建 VPN / TURN 环境。

如果希望在 Windows 宿主机上使用本仓库的 `/play` 网页端与文件传输模块，另有一个基于 `AlkaidLab/foundation-sunshine` 维护的独立移植仓库 [trimbit/foundation-sunshine](https://github.com/trimbit/foundation-sunshine)。

---

## 为什么做

现在的远程串流市场挺有意思：用自己的电脑、耗自己的电、走自己的网，却要给别人交“高帧率”“原画质”的过路费；交完钱，延迟、画质还打不过一套十几年来从 GameStream 延续到 Sunshine 的免费开源生态。

绕了一圈，不如回到 Moonlight。这套生态在 Windows 上已经很成熟了，但 macOS 上缺的比较多，故基于 `LizardByte/Sunshine` 和 `saxlamen/Lumen`，参考 `AlkaidLab/foundation-sunshine` 自己补齐——做来自用，顺手开源。

---

## 能做什么

- **跨设备远程访问 Mac 桌面与游戏**：在 Windows、Linux、iPad、iPhone、Android 或另一台 Mac 上，通过 Moonlight 或任意现代浏览器低延迟串流本机画面与系统声音。
- **无物理显示器与免虚拟声卡使用**：宿主机未接显示器（如 Mac mini / 合盖 MacBook）时按客户端分辨率自动创建并管理虚拟屏；无需安装 BlackHole 等第三方虚拟声卡即可传输系统音频。
- **浏览器免安装直连（`/play`）**：在不便安装 Moonlight 的设备上直接通过浏览器串流，并可使用屏幕虚拟按键、画面适配与场景预设。
- **远程日常办公协作**：支持通过兼容 Foundation 协议的客户端双向同步文本、图片和 Finder 文件剪贴板，或通过 `/play` 网页端进行剪贴板同步与宿主机文件上传/下载。

---

## 做了什么

### 虚拟显示与视频编码
- 通过独立子进程 `vd_helper` 在客户端连接时按请求的分辨率、刷新率与 HiDPI 缩放创建 `CGVirtualDisplay`，断开后自动销毁；macOS 15+ 支持按需开启 HDR 虚拟屏。
- 采集与编码线程并行，IOSurface 零拷贝直入 VideoToolbox（`VTCompressionSession`），支持 H.264、HEVC（含 4:4:4 10-bit）与 AV1，支持推流中动态调整码率。
- 支持流中自适应码率（ABR）、动态视频 FEC、大帧 UDP 平滑发包以及静止画面多级降帧（`5 → 0.25 FPS`）。

### 系统音频
- macOS 14.2+ 默认使用 Core Audio System Tap 采集桌面系统音频（支持时钟漂移补偿与宿主机静音），无需安装虚拟声卡；旧版本系统自动回退至 ScreenCaptureKit。
- 内置与 FEC 对齐的音频静音门控，静音期间自动降低无效发包。

### 内置网页客户端（`/play`）
- 浏览器访问 `https://<host>:47990/play` 即可建立 WebRTC 串流，无需安装 Moonlight 客户端。
- 支持 AV1 / H.265 / H.264（码率上限 500 Mbps）、画面适配模式、场景预设、自定义虚拟按键、剪贴板同步、沙箱文件传输（`/api/files/*`）与 PWA 全屏，支持配置自建 STUN/TURN（含 Coturn HMAC-SHA1 短期动态凭据）。

### 桌面输入与剪贴板
- 支持 Foundation（`0x5508`）双向剪贴板同步（UTF-8 文本、PNG 图片及 Finder 文件/文件夹）。
- 原生处理 macOS Caps Lock / 输入法切换与媒体键，支持虚拟屏光标限位。

---

## 怎么使用

### 环境要求
- Apple Silicon Mac（M1 / M2 / M3 / M4，`arm64`）
- macOS 14 或更高版本（HDR 虚拟屏需要 macOS 15+）
- 源码编译需安装 Xcode Command Line Tools（`xcode-select --install`）与 [Homebrew](https://brew.sh/)；预编译 Release 已内置运行时动态库，无需安装 Homebrew
- **网络连接**：仅提供自托管服务端，不内置中转服务器；局域网可直接连接，跨网访问请自行解决组网（如 Tailscale、ZeroTier、EasyTier、WireGuard 等，或自建 STUN/TURN）

### 1. 安装

#### 预编译包
1. 从 [Releases](https://github.com/trimbit/lumen/releases) 下载 `Lumen-v*-macos-arm64.dmg`（或 `.zip`），将 `Lumen.app` 移入 `/Applications`。
2. 预编译包为临时签名（未经 Apple 公证），首次运行前移除隔离属性：
   ```bash
   xattr -cr /Applications/Lumen.app
   ```
3. 启动 `/Applications/Lumen.app`，浏览器打开 `https://localhost:47990` 完成初始化账号设置。

#### 源码编译部署
```bash
git clone https://github.com/trimbit/lumen.git
cd lumen
./install.sh --deploy
```

脚本会自动安装缺失的 Homebrew 依赖，在 `build-deploy/` 中增量编译并部署至 `~/.local/share/lumen/Lumen.app`（替换前自动保留时间戳备份），默认保留原有 `sunshine.conf`、`apps.json` 与 `sunshine_state.json`。部署后运行：

```bash
lumen   # 或 ~/.local/bin/lumen
```

### 2. 授予 macOS 权限

打开 **系统设置 → 隐私与安全性**，为 `Lumen.app`（Release 版位于 `/Applications/Lumen.app`，源码版位于 `~/.local/share/lumen/Lumen.app`）开启：

- **录屏与系统录音**（必需）：画面采集与原生系统音频
- **辅助功能**（必需）：远程键鼠与媒体键输入
- **麦克风**（可选）：仅在需要麦克风输入时开启

源码版在文件选择器点击 `+` 后，按 **`⌘ + Shift + G`** 输入 `~/.local/share/lumen` 即可选中隐藏目录中的 `Lumen.app`。授权完成后须**重启 Lumen** 使其生效。

### 3. 连接与推荐客户端

- **Moonlight 系客户端**：在客户端添加 Mac 的局域网或组网 IP，发起配对后在 `https://localhost:47990/pin` 输入 PIN 码即可连接。推荐客户端：
  - **iOS / iPadOS / tvOS**：[VoidLink](https://github.com/The-Fried-Fish/VoidLink-previously-moonlight-zwm)（针对 Apple 设备键鼠、触控与 HDR 优化）
  - **Android / 桌面增强**：[Moonlight V+](https://github.com/qiin2333/moonlight-vplus)（配套支持 Foundation 剪贴板同步等扩展特性）
  - **全平台通用**：[Moonlight 官方客户端](https://moonlight-stream.org/)（Windows / macOS / Linux / 移动端）
- **内置网页端（免安装）**：在客户端浏览器访问 `https://<Mac的IP>:47990/play`，首次打开放行自签名 HTTPS 证书警告，使用初始化账号登录即可串流。

### 4. 持久化签名与后台运行（可选）

macOS 的隐私权限绑定于代码签名。源码部署时，可在 **钥匙串访问 → 证书助理 → 创建证书** 中创建一个名称为 `Lumen Local Development`、身份类型为 `自签名根证书`、证书类型为 `代码签名` 的本地证书存入 `登录` 钥匙串，随后重跑 `./install.sh --deploy`（或通过 `LUMEN_SIGNING_IDENTITY="证书名"` 指定），之后重编升级无需重新勾选权限。GitHub Releases 同时支持通过仓库 Secret（`LUMEN_MACOS_CODESIGN_P12_B64`、`LUMEN_MACOS_CODESIGN_PASS`）使用固定证书签名以跨版本保留 TCC 权限（未配置时自动回退临时签名），并附带可用 `gh attestation verify` 校验的构建溯源证明。

如需开机自启后台常驻，参考模板 [docs/launchagent/com.lumen.stream.plist.example](docs/launchagent/com.lumen.stream.plist.example)：

```bash
cp docs/launchagent/com.lumen.stream.plist.example ~/Library/LaunchAgents/com.lumen.stream.plist
# 将其中的 YOUR_USERNAME 替换为当前 macOS 用户名
# 预编译版还需将 ProgramArguments 改为 /Applications/Lumen.app/Contents/MacOS/sunshine
launchctl load -w ~/Library/LaunchAgents/com.lumen.stream.plist

# 升级部署后重启服务：
launchctl kickstart -k gui/$(id -u)/com.lumen.stream
```

### 5. 常用配置

运行配置存放于 `~/.config/sunshine/`（含 `sunshine.conf`、`apps.json`、`sunshine_state.json` 及 `credentials/`）。常用 `sunshine.conf` 配置项：

| 配置项 | 默认值 | 示例 | 说明 |
|--------|--------|------|------|
| `audio_sink` | *(空)* | `system` | Core Audio System Tap（macOS 14.2+），自动回退 ScreenCaptureKit |
| `virtual_display` | `enabled` | `enabled` | 按需创建与销毁虚拟显示器 |
| `virtual_display_scale` | `1.0` | `1.25` | 虚拟屏 HiDPI 缩放（按客户端覆盖见 `virtual_display_scale_clients`） |
| `max_bitrate` | `0` *(不限)* | `80000` | 宿主机码率上限（kbps） |
| `upnp` | `disabled` | `disabled` | 自动 UPnP 端口映射（默认关闭） |
| `capture_dynamic_range_macos` | `auto` | `auto` | `auto` \| `sdr` \| `hdr_local` \| `hdr_canonical`（见 [HDR 文档](docs/macos-hdr.md)） |
| `web_file_transfer_dir` | `~/Downloads/Lumen` | `~/Downloads/Lumen` | `/play` 文件传输默认根目录 |
| `web_files_allow_home` | `disabled` | `disabled` | 设为 `enabled` 时允许浏览 `$HOME`（内置敏感路径黑名单） |
| `auto_bitrate` / `auto_fec` | `disabled` | `disabled` | 面向标准 Moonlight 客户端的宿主机端 ABR / 自动 FEC |
| `minimum_fps_target` | `0` | `0` | 设为 `0` 时启用静止降帧（`5 → 0.25 FPS`） |

WebRTC TURN 与自定义 TLS 证书配置见 [docs/webrtc-public-direct.md](docs/webrtc-public-direct.md)。

### 6. 卸载

预编译版直接删除 `/Applications/Lumen.app`；源码部署版执行：

```bash
launchctl unload ~/Library/LaunchAgents/com.lumen.stream.plist 2>/dev/null || true
rm -f ~/Library/LaunchAgents/com.lumen.stream.plist
rm -rf ~/.local/share/lumen ~/.local/bin/lumen
# 如需一并清理配置与配对状态：
# rm -rf ~/.config/sunshine
```

---

## 注意事项

- **网络安全**：`:47990` 同时提供 `/play`、管理后台与文件传输接口，请仅在局域网或 VPN 内访问，勿直接暴露于公网。
- **状态文件保护**：请勿随意删除 `~/.config/sunshine/sunshine_state.json`，该文件保存 Web 登录凭据与已配对客户端证书。
- **Apple 私有 API 依赖**：按需虚拟显示器依赖未公开的 `CGVirtualDisplay` 与 `SkyLight` 接口，未来 macOS 系统更新可能导致行为变化或失效。
- **实验性模块**：仓库另包含部分继承或实验性代码（如依赖关闭 AMFI 的 `IOHIDUserDevice` 虚拟手柄、需另装 `blackhole-2ch` 的客户端麦克风回传、HDR10+ / Dolby Vision 动态元数据协商、触控与压感笔输入等），尚未在多设备环境中充分验证；关闭 AMFI（`amfi_get_out_of_my_way=1`）会弱化系统全局代码签名校验，常规键鼠、音视频及 `/play` 串流无需更改该项。
- **文档与许可**：更多细节见 [架构说明](docs/architecture.md)、[macOS HDR](docs/macos-hdr.md)、[WebRTC 与 TURN](docs/webrtc-public-direct.md)、[Windows 移植仓](https://github.com/trimbit/foundation-sunshine)、[贡献指南](CONTRIBUTING.md)、[安全策略](SECURITY.md) 与 [更新日志](CHANGELOG.md)。本项目采用 **[GPL-3.0-only](LICENSE)** 许可，修改声明、第三方许可及商标归属见 [NOTICE](NOTICE)。
