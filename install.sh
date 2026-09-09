#!/bin/bash
set -euo pipefail

# Explicit build-and-deploy entry point for macOS Apple Silicon.
# For compilation or tests, use scripts/build.sh; it never touches user state.

LUMEN_DIR="$(cd "$(dirname "$0")" && pwd)"
INSTALL_DIR="${LUMEN_INSTALL_DIR:-$HOME/.local/share/lumen}"
BIN_DIR="${LUMEN_BIN_DIR:-$HOME/.local/bin}"
CONFIG_DIR="${LUMEN_CONFIG_DIR:-$HOME/.config/sunshine}"
BUILD_DIR="${LUMEN_BUILD_DIR:-$LUMEN_DIR/build}"
SIGNING_IDENTITY="${LUMEN_SIGNING_IDENTITY:-Lumen Local Development}"
RESET_CONFIG=false
DEPLOY=false

RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
BLUE='\033[0;34m'
NC='\033[0m'

info()  { echo -e "${BLUE}[INFO]${NC} $1"; }
ok()    { echo -e "${GREEN}[OK]${NC} $1"; }
warn()  { echo -e "${YELLOW}[WARN]${NC} $1"; }
error() { echo -e "${RED}[ERROR]${NC} $1" >&2; exit 1; }

usage() {
    cat <<'EOF'
Usage: ./install.sh --deploy [--reset-config]

Build and explicitly deploy Lumen. Existing configuration, credentials, and
paired-client state are preserved by default. --reset-config replaces only
sunshine.conf and apps.json after creating timestamped backups; it never
deletes sunshine_state.json.

For compilation and tests, use ./scripts/build.sh instead.
EOF
}

while [ "$#" -gt 0 ]; do
    case "$1" in
        --deploy) DEPLOY=true ;;
        --reset-config) RESET_CONFIG=true ;;
        -h|--help) usage; exit 0 ;;
        *) usage >&2; error "Unknown option: $1" ;;
    esac
    shift
done

[ "$DEPLOY" = true ] || error "Deployment requires the explicit --deploy flag. Use ./scripts/build.sh for compilation."

echo ""
echo "  ╦   ╦ ╦╔╦╗╔═╗╔╗╔"
echo "  ║   ║ ║║║║║╣ ║║║"
echo "  ╩═╝╚═╝╩ ╩╚═╝╝╚╝"
echo "  Native macOS Game Streaming"
echo ""

info "Running pre-flight checks..."
MACOS_MAJOR="$(sw_vers -productVersion | cut -d. -f1)"
[ "$MACOS_MAJOR" -ge 14 ] || error "Lumen requires macOS 14 or later."
[ "$(uname -m)" = "arm64" ] || error "Lumen requires Apple Silicon."
command -v brew >/dev/null || error "Homebrew is required. Install it before deploying Lumen."
command -v cmake >/dev/null || error "cmake is required."
command -v node >/dev/null || error "node is required."

DEPS=(cmake boost pkg-config openssl@3 opus llvm doxygen graphviz node icu4c@78 miniupnpc)
for dep in "${DEPS[@]}"; do
    if brew list "$dep" &>/dev/null; then
        ok "$dep"
    else
        info "Installing missing dependency: $dep"
        brew install "$dep"
    fi
done

info "Building deployable artifacts..."
LUMEN_BUILD_DIR="$BUILD_DIR" \
LUMEN_RUNTIME_ASSETS_DIR="$INSTALL_DIR/assets" \
LUMEN_BUILD_TESTS=OFF \
  "$LUMEN_DIR/scripts/build.sh"

[ -x "$BUILD_DIR/lumen" ] || error "Expected build output is missing: $BUILD_DIR/lumen"
[ -x "$BUILD_DIR/vd_helper" ] || error "Expected helper is missing: $BUILD_DIR/vd_helper"
[ -d "$BUILD_DIR/assets/web" ] || error "Expected Web UI assets are missing: $BUILD_DIR/assets/web"

mkdir -p "$INSTALL_DIR" "$BIN_DIR" "$CONFIG_DIR/scripts"

# Stage everything before replacing the current installation. The app bundle is
# the only supported runtime; loose fallback binaries are intentionally avoided.
DEPLOY_ROOT="$(mktemp -d "$INSTALL_DIR/.deploy.XXXXXX")"
trap 'rm -rf "$DEPLOY_ROOT"' EXIT
STAGED_APP="$DEPLOY_ROOT/Lumen.app"
STAGED_ASSETS="$DEPLOY_ROOT/assets"
mkdir -p "$STAGED_APP/Contents/MacOS" "$STAGED_ASSETS"
cp -f "$LUMEN_DIR/src_assets/macos/assets/Info.plist" "$STAGED_APP/Contents/Info.plist"
cp -f "$BUILD_DIR/lumen" "$STAGED_APP/Contents/MacOS/sunshine"
cp -f "$BUILD_DIR/vd_helper" "$STAGED_APP/Contents/MacOS/vd_helper"
if [ -f "$BUILD_DIR/get_display_origin" ]; then
    cp -f "$BUILD_DIR/get_display_origin" "$STAGED_APP/Contents/MacOS/get_display_origin"
fi
cp -Rf "$BUILD_DIR/assets/." "$STAGED_ASSETS/"

# Vite can omit public files in some Homebrew configurations.
WEB_PUBLIC="$LUMEN_DIR/src_assets/common/assets/web/public"
if [ -d "$WEB_PUBLIC" ]; then
    mkdir -p "$STAGED_ASSETS/web"
    cp -Rf "$WEB_PUBLIC/." "$STAGED_ASSETS/web/"
fi

STAGED_ENTITLEMENTS="$DEPLOY_ROOT/hid_entitlements.plist"
cat > "$STAGED_ENTITLEMENTS" <<'PLIST'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>com.apple.developer.hid.virtual.device</key>
    <true/>
</dict>
</plist>
PLIST

AMFI_OFF=false
if nvram boot-args 2>/dev/null | grep -q "amfi_get_out_of_my_way=1"; then
    AMFI_OFF=true
fi

# A rebuilt executable needs a new signature over its new bytes, but the
# persistent identity itself is reused; permissions do not need reconfiguration.
AVAILABLE_IDENTITIES="$(security find-identity -v -p codesigning 2>/dev/null || true)"
if [[ "$AVAILABLE_IDENTITIES" == *"\"$SIGNING_IDENTITY\""* ]]; then
    if [ "$AMFI_OFF" = true ]; then
        codesign --force --deep --sign "$SIGNING_IDENTITY" --timestamp=none \
            --entitlements "$STAGED_ENTITLEMENTS" "$STAGED_APP"
    else
        codesign --force --deep --sign "$SIGNING_IDENTITY" --timestamp=none "$STAGED_APP"
    fi
    ok "Signed staged app with persistent identity: $SIGNING_IDENTITY"
else
    warn "Persistent identity '$SIGNING_IDENTITY' not found; using an ad-hoc signature"
    codesign --force --deep --sign - "$STAGED_APP"
fi
codesign --verify --deep --strict --verbose=2 "$STAGED_APP"

DEPLOY_TIMESTAMP="$(date +%Y%m%d%H%M%S)"
if [ -d "$INSTALL_DIR/Lumen.app" ]; then
    mv "$INSTALL_DIR/Lumen.app" "$INSTALL_DIR/Lumen.app.backup-$DEPLOY_TIMESTAMP"
fi
if [ -d "$INSTALL_DIR/assets" ]; then
    mv "$INSTALL_DIR/assets" "$INSTALL_DIR/assets.backup-$DEPLOY_TIMESTAMP"
fi
for legacy_binary in sunshine vd_helper get_display_origin; do
    if [ -e "$INSTALL_DIR/$legacy_binary" ]; then
        mv "$INSTALL_DIR/$legacy_binary" "$INSTALL_DIR/$legacy_binary.backup-$DEPLOY_TIMESTAMP"
    fi
done
mv "$STAGED_APP" "$INSTALL_DIR/Lumen.app"
mv "$STAGED_ASSETS" "$INSTALL_DIR/assets"
cp -f "$STAGED_ENTITLEMENTS" "$INSTALL_DIR/hid_entitlements.plist"
ok "Installed and verified Lumen.app"

# Example launch scripts are code supplied by this release, not user state.
for script in "$LUMEN_DIR/scripts/"*.sh; do
    [ "$(basename "$script")" = "build.sh" ] && continue
    cp -f "$script" "$CONFIG_DIR/scripts/"
done
chmod +x "$CONFIG_DIR/scripts/"*.sh 2>/dev/null || true

write_default_config() {
    local destination="$1"
    local temporary
    temporary="$(mktemp "$CONFIG_DIR/.sunshine.conf.XXXXXX")"
    cat > "$temporary" <<'CONF'
# Lumen Configuration
audio_sink = system
max_bitrate = 80000
virtual_display = enabled
upnp = enabled
CONF
    mv "$temporary" "$destination"
}

write_default_apps() {
    local destination="$1"
    local temporary
    temporary="$(mktemp "$CONFIG_DIR/.apps.json.XXXXXX")"
    cat > "$temporary" <<'APPS'
{
  "env": {
    "PATH": "$(PATH):$(HOME)/.local/bin"
  },
  "apps": [
    {
      "name": "Desktop"
    }
  ]
}
APPS
    mv "$temporary" "$destination"
}

if [ "$RESET_CONFIG" = true ]; then
    CONFIG_TIMESTAMP="$(date +%Y%m%d%H%M%S)"
    [ ! -f "$CONFIG_DIR/sunshine.conf" ] || cp -p "$CONFIG_DIR/sunshine.conf" "$CONFIG_DIR/sunshine.conf.backup-$CONFIG_TIMESTAMP"
    [ ! -f "$CONFIG_DIR/apps.json" ] || cp -p "$CONFIG_DIR/apps.json" "$CONFIG_DIR/apps.json.backup-$CONFIG_TIMESTAMP"
    write_default_config "$CONFIG_DIR/sunshine.conf"
    write_default_apps "$CONFIG_DIR/apps.json"
    ok "Reset configuration after creating timestamped backups"
else
    if [ ! -f "$CONFIG_DIR/sunshine.conf" ]; then
        write_default_config "$CONFIG_DIR/sunshine.conf"
        ok "Created default sunshine.conf"
    else
        ok "Preserved existing sunshine.conf"
    fi
    if [ ! -f "$CONFIG_DIR/apps.json" ]; then
        write_default_apps "$CONFIG_DIR/apps.json"
        ok "Created default apps.json"
    else
        ok "Preserved existing apps.json"
    fi
fi

# Credentials and paired clients are persistent state. Upgrades never delete or
# replace sunshine_state.json.
STATE_FILE="$CONFIG_DIR/sunshine_state.json"
if [ ! -f "$STATE_FILE" ]; then
    echo ""
    info "Setting up Web UI credentials..."
    printf "  Username: "
    read -r LUMEN_USER
    printf "  Password: "
    read -rs LUMEN_PASS
    echo ""
    if [ -n "$LUMEN_USER" ] && [ -n "$LUMEN_PASS" ]; then
        "$INSTALL_DIR/Lumen.app/Contents/MacOS/sunshine" --creds "$LUMEN_USER" "$LUMEN_PASS"
    else
        warn "Skipped credentials; configure them before using the Web UI"
    fi
else
    ok "Preserved Web UI credentials and paired-client state"
fi

# The launcher is read-only: deployment signs once, startup only verifies and runs.
cat > "$BIN_DIR/lumen" <<'LAUNCHER'
#!/bin/bash
set -e
APP="$HOME/.local/share/lumen/Lumen.app"
BINARY="$APP/Contents/MacOS/sunshine"

if [ ! -x "$BINARY" ]; then
    echo "Lumen executable not found: $BINARY" >&2
    exit 1
fi

if ! codesign --verify --deep --strict "$APP" 2>/dev/null; then
    echo "Lumen signature verification failed; run ./install.sh --deploy from a trusted checkout." >&2
    exit 1
fi

exec "$BINARY" "$@"
LAUNCHER
chmod +x "$BIN_DIR/lumen"
ok "Installed read-only launcher to $BIN_DIR/lumen"

echo ""
echo -e "${GREEN}Lumen installed successfully.${NC}"
echo "  App:     $INSTALL_DIR/Lumen.app"
echo "  Config:  $CONFIG_DIR/sunshine.conf"
echo "  Web UI:  https://localhost:47990"
echo ""
echo "Existing configuration and state were preserved unless --reset-config was supplied."
