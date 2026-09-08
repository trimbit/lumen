#!/bin/bash
set -euo pipefail

# Build-only entry point. This script deliberately never writes to the user's
# Lumen installation, Sunshine configuration, launchd services, or keychain.

LUMEN_DIR="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="${LUMEN_BUILD_DIR:-$LUMEN_DIR/build}"
RUNTIME_ASSETS_DIR="${LUMEN_RUNTIME_ASSETS_DIR:-$BUILD_DIR/assets}"
BUILD_TESTS="${LUMEN_BUILD_TESTS:-ON}"

SDK_PATH="$(xcrun --show-sdk-path 2>/dev/null)"
OPENSSL_PREFIX="$(brew --prefix openssl@3 2>/dev/null)"
NUM_CORES="${LUMEN_BUILD_JOBS:-$(sysctl -n hw.ncpu)}"
CXX_HEADERS="$SDK_PATH/usr/include/c++/v1"

if [ ! -f "$CXX_HEADERS/__config" ]; then
    echo "error: macOS SDK C++ headers not found at $CXX_HEADERS" >&2
    exit 1
fi

if [ -f "$BUILD_DIR/CMakeCache.txt" ]; then
    CACHED_SOURCE="$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "$BUILD_DIR/CMakeCache.txt")"
    if [ -n "$CACHED_SOURCE" ] && [ "$CACHED_SOURCE" != "$LUMEN_DIR" ]; then
        echo "error: $BUILD_DIR belongs to a different source tree:" >&2
        echo "       $CACHED_SOURCE" >&2
        echo "Set LUMEN_BUILD_DIR to a fresh directory for this worktree." >&2
        exit 1
    fi
fi

cmake -S "$LUMEN_DIR" -B "$BUILD_DIR" \
  -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_DOCS=OFF \
  -DBUILD_TESTS="$BUILD_TESTS" \
  -DBUILD_WERROR=ON \
  -DOPENSSL_ROOT_DIR="$OPENSSL_PREFIX" \
  -DSUNSHINE_ASSETS_DIR="$BUILD_DIR/assets" \
  -DSUNSHINE_ASSETS_DIR_DEF="$RUNTIME_ASSETS_DIR" \
  -DSUNSHINE_BUILD_HOMEBREW=OFF \
  -DSUNSHINE_ENABLE_TRAY=ON \
  -DBOOST_USE_STATIC=OFF \
  -DCMAKE_OSX_SYSROOT="$SDK_PATH" \
  -DCMAKE_CXX_FLAGS="-nostdinc++ -cxx-isystem $CXX_HEADERS -std=gnu++2b -I$OPENSSL_PREFIX/include" \
  -DCMAKE_C_FLAGS="-I$OPENSSL_PREFIX/include"

BUILD_TARGETS=(sunshine web-ui vd_helper)
if [ "$BUILD_TESTS" = "ON" ]; then
    BUILD_TARGETS+=(test_sunshine)
fi
cmake --build "$BUILD_DIR" --target "${BUILD_TARGETS[@]}" --parallel "$NUM_CORES"

clang -framework CoreGraphics -o "$BUILD_DIR/get_display_origin" \
  "$LUMEN_DIR/src/platform/macos/get_display_origin.m"

echo "Build complete: $BUILD_DIR"
echo "No installed application or user configuration was modified."
if [ "$BUILD_TESTS" = "ON" ]; then
    echo "Test executable: $BUILD_DIR/tests/test_sunshine"
fi
