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
1. **Agent 和日常开发使用的纯构建脚本**：
   ```bash
   ./scripts/build.sh
   ```

   此脚本只写当前 worktree 的 `build/`。测试编译时禁止运行
   `./install.sh`，禁止修改 `~/.config/sunshine`、
   `~/.local/share/lumen`、LaunchAgent、代码签名或正在运行的 Lumen。

2. **显式部署到当前用户环境**（仅在用户明确要求部署时）：
   ```bash
   ./install.sh --deploy
   ```

   升级默认保留配置、Web UI 凭据及配对状态。只有用户明确要求重置时
   才可使用 `./install.sh --deploy --reset-config`；该选项也不得删除
   `sunshine_state.json`。

3. **手动 CMake 构建**：
   ```bash
   SDK_PATH=$(xcrun --show-sdk-path)
   OPENSSL_PREFIX=$(brew --prefix openssl@3)

   mkdir -p build && cd build
   cmake -DCMAKE_BUILD_TYPE=Release \
     -DBUILD_DOCS=OFF \
     -DBUILD_WERROR=ON \
     -DHOMEBREW_ALLOW_FETCHCONTENT=ON \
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
   ```

每个 worktree 必须使用自己的构建目录。若 `CMakeCache.txt` 中的
`CMAKE_HOME_DIRECTORY` 指向其他 checkout，不得继续复用该目录。

### 测试说明
- 测试套件基于 GoogleTest（内置于 `third-party/googletest`），由 CMake 选项 `BUILD_TESTS` 控制（默认开启）。
- 测试源码位于 `tests/`，构建后生成测试可执行文件 `test_sunshine`。
- 当前 CMake 没有向 CTest 注册测试；`ctest` 显示 “No tests were found” 不代表测试通过。
- **运行测试推荐使用安全脚本**：
  ```bash
  ./scripts/test.sh
  # 或者传入 gtest 过滤参数：
  ./scripts/test.sh --gtest_filter="*BindAddress*"
  ```
- **运行测试必须隔离环境**：严禁直接在宿主默认环境下执行 `test_sunshine`！测试代码会读取并写入 `$HOME/.config/sunshine/`，导致 mock 数据污染宿主机真实配置与客户端凭据。若手动执行，必须显式隔离 `HOME`：
  ```bash
  HOME=$(mktemp -d /tmp/lumen-test-home.XXXXXX) ./build/tests/test_sunshine
  ```
