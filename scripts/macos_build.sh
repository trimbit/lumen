#!/usr/bin/env bash
set -euo pipefail

# Legacy Sunshine script. Redirect to Lumen's isolated scripts/build.sh which
# configures correct SDK C++ flags and disables in-tree docs generation.
echo "Notice: scripts/macos_build.sh is deprecated. Redirecting to ./scripts/build.sh ..." >&2
exec "$(cd "$(dirname "$0")" && pwd)/build.sh" "$@"
