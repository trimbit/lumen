#!/bin/bash
set -euo pipefail

# Safe test runner that strictly isolates HOME to prevent pollution of host user state.

LUMEN_DIR="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="${LUMEN_BUILD_DIR:-$LUMEN_DIR/build}"
TEST_HOME="$(mktemp -d /tmp/lumen-test-home.XXXXXX)"
trap 'rm -rf "$TEST_HOME"' EXIT

if [ ! -x "$BUILD_DIR/tests/test_sunshine" ]; then
    echo "test_sunshine executable not found at $BUILD_DIR/tests/test_sunshine."
    echo "Building tests first via scripts/build.sh..."
    LUMEN_BUILD_TESTS=ON "$LUMEN_DIR/scripts/build.sh"
fi

echo "Running tests with isolated HOME=$TEST_HOME ..."
HOME="$TEST_HOME" "$BUILD_DIR/tests/test_sunshine" "$@"
