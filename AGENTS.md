# AGENTS.md

本文档供参与 Lumen 代码库开发的 Agent 及自动化工具参考。

## 依赖管理与子模块规范

1. **第三方依赖为普通 Vendored 目录**
   - `third-party/` 下的所有依赖均已作为普通 Git tree/文件直接提交并跟踪，不包含任何 mode 160000 的 gitlink。
   - 顶层 `.gitmodules` 已被清理移除，以避免工具误报“未初始化的子模块”。

2. **禁止执行子模块更新命令**
   - Agent **切勿** 执行 `git submodule init`、`git submodule update` 或带有 `--recurse-submodules` 的命令，除非仓库未来显式且有意地重新引入了 gitlink。
   - 执行此类命令不仅无意义，还可能导致依赖目录被意外覆盖或产生假性错误。

## 构建与测试指南

### 环境要求
- **操作系统**：macOS 14 (Sonoma) 或更高版本（需要 CGVirtualDisplay API）。
- **架构**：Apple Silicon (`arm64`)。
- **必要工具与依赖**（通过 Homebrew 安装）：
  - 构建工具：`cmake`、`llvm`、`pkg-config`、`doxygen`、`graphviz`、`node`
  - 运行时与库：`boost`、`openssl@3`、`opus`、`icu4c@78`、`miniupnpc`
  - 系统依赖：Xcode Command Line Tools（获取 SDK 路径及 C++ 头文件）

### 构建方式
1. **日常改代码后的快速增量构建（优先使用，几秒完成）**：
   `./scripts/build.sh` 已默认增量复用 `build/` 的 CMake 配置，自动启用 `ccache` + `Ninja`（新建目录时），并以 `nice -n 10` 及 `hw.ncpu - 2` 核构建避免影响串流；且 `PROJECT_VERSION` 仅作用于 `main.cpp` 与 `confighttp.cpp`，不再触发全量重编：
   ```bash
   ./scripts/build.sh --no-web     # 仅改 C++（跳过前端，~2-3 秒）
   ./scripts/build.sh --web-only   # 仅改前端（~1.5 秒）
   ./scripts/build.sh              # C++ + 前端 + 测试全量增量检查
   ./scripts/build.sh --reconfigure # 强制重新执行 cmake -S 配置
   ```
   也可直接调用底层增量命令：
   ```bash
   nice -n 10 cmake --build build --target sunshine test_sunshine --parallel 8
   ```

2. **开发构建隔离规范**：
   `./scripts/build.sh` 只写当前 worktree 的 `build/`。测试编译时禁止运行
   `./install.sh`，禁止修改 `~/.config/sunshine`、
   `~/.local/share/lumen`、LaunchAgent、代码签名或正在运行的 Lumen。

3. **显式部署到当前用户环境**（仅在用户明确要求部署时）：
   `./install.sh --deploy` 默认使用独立构建目录 `build-deploy/`（不破坏 `build/` 测试缓存）：
   ```bash
   ./install.sh --deploy --web-only  # 仅改前端：~2 秒热替换 Web UI，免编译 C++、免重签、免重启服务
   ./install.sh --deploy --no-web    # 仅改 C++：增量编排并重签 Lumen.app，跳过前端重建
   ./install.sh --deploy             # 完整增量构建并部署（含前端）
   ```

   升级默认保留配置、Web UI 凭据及配对状态。只有用户明确要求重置时
   才可使用 `./install.sh --deploy --reset-config`；该选项也不得删除
   `sunshine_state.json`。

4. **手动 CMake 构建**：
   ```bash
   SDK_PATH=$(xcrun --show-sdk-path)
   OPENSSL_PREFIX=$(brew --prefix openssl@3)

   mkdir -p build && cd build
   cmake -DCMAKE_BUILD_TYPE=Release \
     -DBUILD_DOCS=OFF \
     -DBUILD_WERROR=ON \
     -DOPENSSL_ROOT_DIR="$OPENSSL_PREFIX" \
     -DSUNSHINE_ASSETS_DIR="$PWD/assets" \
     -DSUNSHINE_ASSETS_DIR_DEF="$PWD/assets" \
     -DSUNSHINE_BUILD_HOMEBREW=OFF \
     -DSUNSHINE_ENABLE_TRAY=ON \
     -DBOOST_USE_STATIC=OFF \
     -DCMAKE_OSX_SYSROOT="$SDK_PATH" \
     -DCMAKE_CXX_FLAGS="-nostdinc++ -cxx-isystem $SDK_PATH/usr/include/c++/v1 -std=gnu++2b -I$OPENSSL_PREFIX/include" \
     -DCMAKE_C_FLAGS="-I$OPENSSL_PREFIX/include" \
     ..

   make sunshine web-ui vd_helper -j$(sysctl -n hw.ncpu)
   clang -framework CoreGraphics -o get_display_origin ../src/platform/macos/get_display_origin.m
   ```

每个 worktree 必须使用自己的构建目录。若 `CMakeCache.txt` 中的
`CMAKE_HOME_DIRECTORY` 指向其他 checkout，不得继续复用该目录。

### 测试说明
- **C++ 单元测试**：基于 GoogleTest（内置于 `third-party/googletest`），由 CMake 选项 `BUILD_TESTS` 控制（默认开启；gcov 覆盖率埋点默认关闭，可按需开启 `-DENABLE_COVERAGE=ON`）。
- 测试源码位于 `tests/`，构建后生成测试可执行文件 `test_sunshine`。
- 当前 CMake 没有向 CTest 注册测试；`ctest` 显示 “No tests were found” 不代表测试通过。
- **运行 C++ 测试推荐使用安全脚本**：
  ```bash
  ./scripts/test.sh
  # 或者传入 gtest 过滤参数：
  ./scripts/test.sh --gtest_filter="*BindAddress*"
  ```
- **运行前端单元测试**：
  ```bash
  node --test tests/web/*.mjs
  ```
- **运行 C++ 测试必须隔离环境**：严禁直接在宿主默认环境下执行 `test_sunshine`！测试代码会读取并写入 `$HOME/.config/sunshine/`，导致 mock 数据污染宿主机真实配置与客户端凭据。若手动执行，必须显式隔离 `HOME`：
  ```bash
  HOME=$(mktemp -d /tmp/lumen-test-home.XXXXXX) ./build/tests/test_sunshine
  ```

## 实机联调、前台测试与服务管理

在开发阶段实测 Lumen 服务或使用 Moonlight 客户端联调时，请注意宿主机常驻后台服务与开发实例的冲突。

### 1. 后台常驻服务冲突排查
- 宿主机系统通常存在 LaunchAgent 后台常驻服务 `com.lumen.stream`（对应 plist 位于 `~/Library/LaunchAgents/com.lumen.stream.plist`）。
- 该后台服务常驻占用 HTTPS Web 端口（`47990`）、RTSP 端口（`48010`）以及文件锁 `~/.config/sunshine/sunshine.lock`。
- **若两个实例同时运行，会导致端口占用失败或状态冲突**。

### 2. 本地开发版零侵入实测（无需覆盖安装）
若仅想验证当前代码改动（不影响生产部署）：
```bash
# 1. 临时停用后台常驻服务以释放端口与文件锁
launchctl unload ~/Library/LaunchAgents/com.lumen.stream.plist

# 2. 前台启动当前 worktree 构建的二进制
./build/lumen

# 小技巧：如果想做无痕配对测试，加上 -1 参数（以首次启动模式运行，退出后不持久化配对状态）
./build/lumen -1

# 3. 实测结束（Ctrl+C 退出）后，恢复后台服务
launchctl load ~/Library/LaunchAgents/com.lumen.stream.plist
```

### 3. 生产部署与热重启服务
当改动完成需要作为日常生产版本运行时：
```bash
# 1. 执行安全部署
./install.sh --deploy

# 2. 通知后台常驻服务热重启并加载最新应用
launchctl kickstart -k gui/$(id -u)/com.lumen.stream
```

## 部署与备份还原机制

### 自动时间戳备份与一键秒级还原
每次执行部署命令时，脚本在替换生产前会自动在 `~/.local/share/lumen/` 下生成带时间戳的备份（同秒重复部署会自动追加 `.1`/`.2` 后缀避让冲突，且替换失败时自动回滚）：
- 完整部署（`./install.sh --deploy`）：
  - `~/.local/share/lumen/Lumen.app.backup-YYYYMMDDHHMMSS`
  - `~/.local/share/lumen/assets.backup-YYYYMMDDHHMMSS`
- 仅前端热部署（`./install.sh --deploy --web-only`）：
  - `~/.local/share/lumen/assets.web.backup-YYYYMMDDHHMMSS`

如果部署后发现异常需要立刻回滚还原：
```bash
cd ~/.local/share/lumen
# 1. 查看最新备份时间戳
ls -ld *.backup-*

# 2a. 完整部署还原（替换为实际时间戳）
rm -rf Lumen.app assets
mv Lumen.app.backup-20260909XXXXXX Lumen.app
mv assets.backup-20260909XXXXXX assets
launchctl kickstart -k gui/$(id -u)/com.lumen.stream

# 2b. 仅前端 --web-only 还原（免重启服务，刷新浏览器即可）
rm -rf assets/web
mv assets.web.backup-20260909XXXXXX assets/web
```
**客户端配对信息与 TLS 证书保存在 `~/.config/sunshine/sunshine_state.json`，还原过程中不受任何影响，Moonlight 客户端依然可以直接秒连。**

## 资源路径（Assets）规范与历史遗毒解析

### 1. 历史遗毒解析
- **毒路径一：`/usr/local/assets`**：
  上游 Sunshine 原生 `cmake/compile_definitions/unix.cmake` 中，若 `SUNSHINE_ASSETS_DIR` 为相对路径，CMake 会自动将其拼上 `${CMAKE_INSTALL_PREFIX}`（即 `/usr/local`）。macOS 下该目录根本不存在，导致旧版编译出的开发版二进制运行时 Web UI 直接 404，默认图片与 `apps.json` 模板全部丢失。
- **毒路径二：硬编码宿主 `$HOME/.local/share/lumen/assets`**：
  旧版安装脚本在编译期将当前用户的特定主目录烤死到二进制中，导致不同 worktree 或其他用户无法实现构建自包含。

### 2. 当前资源路径规范
- **开发构建（`./scripts/build.sh`）**：
  必须传入绝对路径 `-DSUNSHINE_ASSETS_DIR="$BUILD_DIR/assets"` 及 `-DSUNSHINE_ASSETS_DIR_DEF="$BUILD_DIR/assets"`，且显式设置 `-DSUNSHINE_BUILD_HOMEBREW=OFF`。生成的 `build/lumen` 二进制完全自包含，直接读取当前 worktree 下的 `build/assets`。
- **生产部署（`./install.sh --deploy`）**：
  部署脚本显式通过环境变量 `LUMEN_RUNTIME_ASSETS_DIR="$INSTALL_DIR/assets"` 驱动编译，并将资源一同同步至应用支持目录中。

## 权限与代码签名规范

1. **持久签名身份保证 TCC 权限不丢**：
   - macOS 屏幕录制（Screen Recording）与辅助功能（Accessibility）权限是强绑定应用的签名特征（CDHash / Designated Requirement）的。
   - 生产部署严格打包为标准 `Lumen.app`（Bundle ID: `dev.lizardbyte.lumen`），并使用持久化证书 `Lumen Local Development` 签名。
   - 只要使用此持久证书签名，更新可执行文件后系统 TCC 权限依旧有效，无需用户重新授权。
   - **日常开发构建（`./scripts/build.sh`）禁止去重签或破坏生产 `Lumen.app` 的签名。**
2. **AMFI 与虚拟手柄**：
   - 虚拟手柄的 HID 权限（`hid_entitlements.plist`）在系统启用 AMFI 时会导致进程被 macOS 内核 SIGKILL 杀死。
   - `install.sh` 会自动检测 `nvram boot-args` 是否包含 `amfi_get_out_of_my_way=1`，仅在关闭 AMFI 时附加该权限。
3. **严禁在自动化脚本中弹出 GUI 或阻塞交互**：
   - 严禁调用 `open "x-apple.systempreferences:..."` 或使用 `read` 等待终端输入。

## Mac / Win 双端共用代码同步

本仓库（Mac `lumen`）是 Mac / Win 双端共用代码的唯一源头；Win 仓（`../foundation-sunshine`）通过单向同步脚本和指纹锁保持一致：

```bash
python3 scripts/sync_lumen_shared.py --check     # 校验双仓共用文件与 .lumen-shared.lock.json 一致性
python3 scripts/sync_lumen_shared.py --diff-win  # 查看 Mac 与 Win 共用模块的逐行差异
python3 scripts/sync_lumen_shared.py --sync      # 单向同步共用模块与 play.* 多语言到 Win 并更新锁文件
python3 -m unittest tests/scripts/test_sync_lumen_shared.py
```

- **共用范围**：`src/audio_silence_gate.h`、`src/web_files/web_files.{h,cpp}`、`src/webrtc/webrtc_protocol.{h,cpp}`、`src/webrtc/webrtc_rtp.{h,cpp}`、`tests/unit/test_web_files.cpp`、`tests/unit/test_webrtc_protocol.cpp`、`src_assets/common/assets/web/play/*`、`tests/web/*.mjs` 及 `locale/{en,zh}.json` 中的 `play` 节点。
- **隔离边界**：Mac 薄壳（`play.html`、`src/webrtc/webrtc_host.{h,cpp}`）与 Win 薄壳（`main.js`、`PlayNavbar.vue`、`play_base.css`、`play_i18n.js`、`play_session_guard.js`、`src/webrtc/webrtc_host.{h,cpp}` 及 `locale` 非 `play` 键）各自维护，同步脚本严禁覆盖。

## Agent 操作红线（破坏性操作清单）

所有参与 Lumen 项目的 Agent 必须严格遵守以下红线：
1. 🔴 **严禁删除或重置 `~/.config/sunshine/sunshine_state.json`**：该文件存放已配对设备秘钥及 HTTPS 证书，删除后所有 Moonlight 客户端均无法连接；
2. 🔴 **严禁在无 `--deploy` 意图下运行 `./install.sh`**；开发验证必须使用 `./scripts/build.sh`；
3. 🔴 **严禁不带沙箱直接执行 `./build/tests/test_sunshine`**；必须使用 `./scripts/test.sh`；
4. 🔴 **严禁执行 `git submodule update` / `git submodule init`**；依赖已被转换为普通的 vendored 代码；
5. 🔴 **严禁在编译中丢弃 `-DBUILD_DOCS=OFF`**；否则会产生未跟踪的 Doxygen 垃圾文件（如 `docs/doxyconfig-*`）。
