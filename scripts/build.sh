#!/bin/bash
set -euo pipefail

# Build-only entry point. This script deliberately never writes to the user's
# Lumen installation, Sunshine configuration, launchd services, or keychain.

LUMEN_DIR="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="${LUMEN_BUILD_DIR:-$LUMEN_DIR/build}"
RUNTIME_ASSETS_DIR="${LUMEN_RUNTIME_ASSETS_DIR:-$BUILD_DIR/assets}"
BUILD_TESTS="${LUMEN_BUILD_TESTS:-ON}"

RECONFIGURE=false
BUILD_WEB=true
WEB_ONLY=false

usage() {
    cat <<'EOF'
Usage: ./scripts/build.sh [options]

Incremental build script for Lumen on macOS Apple Silicon.
Automatically reuses CMake configuration, enables Ninja + ccache when installed,
and lowers compiler CPU priority to avoid stuttering active streams.

Options:
  --reconfigure   Force re-running CMake configure (cmake -S ... -B ...)
  --no-web        Skip building the Vite Web UI (C++ targets only)
  --web-only      Build only the Vite Web UI into $BUILD_DIR/assets/web
  --no-tests      Disable building test_sunshine (same as LUMEN_BUILD_TESTS=OFF)
  -h, --help      Show this help message
EOF
}

while [ "$#" -gt 0 ]; do
    case "$1" in
        --reconfigure) RECONFIGURE=true ;;
        --no-web) BUILD_WEB=false ;;
        --web-only) WEB_ONLY=true; BUILD_WEB=true ;;
        --no-tests) BUILD_TESTS=OFF ;;
        -h|--help) usage; exit 0 ;;
        *) usage >&2; echo "error: unknown option: $1" >&2; exit 1 ;;
    esac
    shift
done

build_web_ui() {
    local target_root="$1"
    if [ -z "$target_root" ] || [ "$target_root" = "/" ]; then
        echo "error: invalid web UI target directory: '$target_root'" >&2
        exit 1
    fi
    # Clear stale hashed bundles before rebuilding so old chunks do not accumulate
    # in build/assets/web or propagate into install.sh deployments/backups.
    rm -rf "$target_root/assets/web"
    mkdir -p "$target_root/assets/web"
    (
        cd "$LUMEN_DIR"
        if [ ! -f "node_modules/.package-lock.json" ] || [ "package-lock.json" -nt "node_modules/.package-lock.json" ]; then
            npm install --ignore-scripts
        fi
        SUNSHINE_BUILD_HOMEBREW="" \
        SUNSHINE_SOURCE_ASSETS_DIR="$LUMEN_DIR/src_assets" \
        SUNSHINE_ASSETS_DIR="$target_root" \
            nice -n 10 npm run build
    )
    local web_public="$LUMEN_DIR/src_assets/common/assets/web/public"
    if [ -d "$web_public" ]; then
        cp -Rf "$web_public/." "$target_root/assets/web/"
    fi
}

if [ "$WEB_ONLY" = true ]; then
    build_web_ui "$BUILD_DIR"
    echo "Web UI build complete: $BUILD_DIR/assets/web"
    exit 0
fi

SDK_PATH="$(xcrun --show-sdk-path 2>/dev/null)"
OPENSSL_PREFIX="$(brew --prefix openssl@3 2>/dev/null)"
TOTAL_CORES="$(sysctl -n hw.ncpu)"
DEFAULT_CORES="$(( TOTAL_CORES > 2 ? TOTAL_CORES - 2 : 1 ))"
NUM_CORES="${LUMEN_BUILD_JOBS:-$DEFAULT_CORES}"
CXX_HEADERS="$SDK_PATH/usr/include/c++/v1"

if [ ! -f "$CXX_HEADERS/__config" ]; then
    echo "error: macOS SDK C++ headers not found at $CXX_HEADERS" >&2
    exit 1
fi

EXISTING_GENERATOR=""
if [ -f "$BUILD_DIR/CMakeCache.txt" ]; then
    CACHED_SOURCE="$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "$BUILD_DIR/CMakeCache.txt")"
    if [ -n "$CACHED_SOURCE" ] && [ "$CACHED_SOURCE" != "$LUMEN_DIR" ]; then
        echo "error: $BUILD_DIR belongs to a different source tree:" >&2
        echo "       $CACHED_SOURCE" >&2
        echo "Set LUMEN_BUILD_DIR to a fresh directory for this worktree." >&2
        exit 1
    fi
    EXISTING_GENERATOR="$(sed -n 's/^CMAKE_GENERATOR:INTERNAL=//p' "$BUILD_DIR/CMakeCache.txt")"
fi

if [ -n "${LUMEN_CMAKE_GENERATOR:-}" ]; then
    if [ -n "$EXISTING_GENERATOR" ] && [ "$LUMEN_CMAKE_GENERATOR" != "$EXISTING_GENERATOR" ]; then
        echo "error: $BUILD_DIR was configured with generator '$EXISTING_GENERATOR', cannot switch to '$LUMEN_CMAKE_GENERATOR' in place." >&2
        echo "       Remove $BUILD_DIR (or set a fresh LUMEN_BUILD_DIR) to switch generators." >&2
        exit 1
    fi
    CMAKE_GEN="$LUMEN_CMAKE_GENERATOR"
elif [ -n "$EXISTING_GENERATOR" ]; then
    CMAKE_GEN="$EXISTING_GENERATOR"
elif command -v ninja >/dev/null 2>&1; then
    CMAKE_GEN="Ninja"
else
    CMAKE_GEN="Unix Makefiles"
fi

CCACHE_BIN=""
if [ -z "${LUMEN_DISABLE_CCACHE:-}" ] && command -v ccache >/dev/null 2>&1; then
    CCACHE_BIN="$(command -v ccache)"
fi

CMAKE_FILES_SIG="$(
    find "$LUMEN_DIR/cmake" -name '*.cmake' -type f 2>/dev/null | sort | while IFS= read -r f; do
        stat -f '%m:%z:%N' "$f"
    done
    stat -f '%m:%z:%N' "$LUMEN_DIR/CMakeLists.txt" "$LUMEN_DIR/tests/CMakeLists.txt"
)"

STAMP_FILE="$BUILD_DIR/.lumen-configure.stamp"
CURRENT_STAMP="$(printf '%s\n' \
    "dir=$LUMEN_DIR" \
    "assets=$RUNTIME_ASSETS_DIR" \
    "tests=$BUILD_TESTS" \
    "sdk=$SDK_PATH" \
    "openssl=$OPENSSL_PREFIX" \
    "gen=$CMAKE_GEN" \
    "ccache=$CCACHE_BIN" \
    "$CMAKE_FILES_SIG" | shasum -a 256 | awk '{print $1}')"

NEED_CONFIGURE=false
if [ "$RECONFIGURE" = true ] || [ ! -f "$BUILD_DIR/CMakeCache.txt" ] || [ ! -f "$STAMP_FILE" ]; then
    NEED_CONFIGURE=true
elif [ "$(cat "$STAMP_FILE" 2>/dev/null || true)" != "$CURRENT_STAMP" ]; then
    NEED_CONFIGURE=true
fi

if [ "$NEED_CONFIGURE" = true ]; then
    CMAKE_EXTRA_ARGS=(-G "$CMAKE_GEN")
    if [ -n "$CCACHE_BIN" ]; then
        CMAKE_EXTRA_ARGS+=(
            "-DCMAKE_C_COMPILER_LAUNCHER=$CCACHE_BIN"
            "-DCMAKE_CXX_COMPILER_LAUNCHER=$CCACHE_BIN"
        )
    fi
    cmake -S "$LUMEN_DIR" -B "$BUILD_DIR" \
      "${CMAKE_EXTRA_ARGS[@]}" \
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
    printf '%s\n' "$CURRENT_STAMP" > "$STAMP_FILE"
else
    echo "Reusing CMake configuration in $BUILD_DIR ($CMAKE_GEN, jobs=$NUM_CORES${CCACHE_BIN:+, ccache})"
fi

BUILD_TARGETS=(sunshine vd_helper)
if [ "$BUILD_TESTS" = "ON" ]; then
    BUILD_TARGETS+=(test_sunshine)
fi
nice -n 10 cmake --build "$BUILD_DIR" --target "${BUILD_TARGETS[@]}" --parallel "$NUM_CORES"

if [ "$BUILD_WEB" = true ]; then
    build_web_ui "$BUILD_DIR"
fi

DISPLAY_ORIGIN_SRC="$LUMEN_DIR/src/platform/macos/get_display_origin.m"
DISPLAY_ORIGIN_BIN="$BUILD_DIR/get_display_origin"
if [ ! -x "$DISPLAY_ORIGIN_BIN" ] || [ "$DISPLAY_ORIGIN_SRC" -nt "$DISPLAY_ORIGIN_BIN" ]; then
    clang -framework CoreGraphics -o "$DISPLAY_ORIGIN_BIN" "$DISPLAY_ORIGIN_SRC"
fi

echo "Build complete: $BUILD_DIR"
echo "No installed application or user configuration was modified."
if [ "$BUILD_TESTS" = "ON" ]; then
    echo "Test executable: $BUILD_DIR/tests/test_sunshine"
fi
