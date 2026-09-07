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
1. **一键构建与安装脚本**：
   ```bash
   ./install.sh
   ```

2. **手动 CMake 构建**：
   ```bash
   SDK_PATH=$(xcrun --show-sdk-path)
   OPENSSL_PREFIX=$(brew --prefix openssl@3)

   mkdir -p build && cd build
   cmake -DCMAKE_BUILD_TYPE=Release \
     -DBUILD_WERROR=ON \
     -DHOMEBREW_ALLOW_FETCHCONTENT=ON \
     -DOPENSSL_ROOT_DIR="$OPENSSL_PREFIX" \
     -DSUNSHINE_ASSETS_DIR=sunshine/assets \
     -DSUNSHINE_BUILD_HOMEBREW=ON \
     -DSUNSHINE_ENABLE_TRAY=ON \
     -DBOOST_USE_STATIC=OFF \
     -DCMAKE_OSX_SYSROOT="$SDK_PATH" \
     -DCMAKE_CXX_FLAGS="-nostdinc++ -cxx-isystem $SDK_PATH/usr/include/c++/v1 -std=gnu++2b -I$OPENSSL_PREFIX/include" \
     -DCMAKE_C_FLAGS="-I$OPENSSL_PREFIX/include" \
     ..

   make sunshine web-ui vd_helper -j$(sysctl -n hw.ncpu)
   ```

### 测试说明
- 测试套件基于 GoogleTest（内置于 `third-party/googletest`），由 CMake 选项 `BUILD_TESTS` 控制（默认开启）。
- 测试源码位于 `tests/`，构建后生成测试可执行文件 `test_sunshine`。
- 在构建目录中可运行 `ctest` 或直接执行 `./tests/test_sunshine`。
