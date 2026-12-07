#!/bin/bash
set -euo pipefail

# Explicit build-and-deploy entry point for macOS Apple Silicon.
# For compilation or tests, use scripts/build.sh; it never touches user state.

LUMEN_DIR="$(cd "$(dirname "$0")" && pwd)"
INSTALL_DIR="${LUMEN_INSTALL_DIR:-$HOME/.local/share/lumen}"
BIN_DIR="${LUMEN_BIN_DIR:-$HOME/.local/bin}"
CONFIG_DIR="${LUMEN_CONFIG_DIR:-$HOME/.config/sunshine}"
BUILD_DIR="${LUMEN_BUILD_DIR:-$LUMEN_DIR/build-deploy}"
SIGNING_IDENTITY="${LUMEN_SIGNING_IDENTITY:-Lumen Local Development}"
RESET_CONFIG=false
DEPLOY=false
WEB_ONLY=false
NO_WEB=false
RECONFIGURE=false

RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
BLUE='\033[0;34m'
NC='\033[0m'

info()  { echo -e "${BLUE}[INFO]${NC} $1"; }
ok()    { echo -e "${GREEN}[OK]${NC} $1"; }
warn()  { echo -e "${YELLOW}[WARN]${NC} $1"; }
error() { echo -e "${RED}[ERROR]${NC} $1" >&2; exit 1; }

unique_backup_path() {
    local prefix="$1"
    local ts="${2:-$(date +%Y%m%d%H%M%S)}"
    local candidate="${prefix}.backup-${ts}"
    local n=1
    while [ -e "$candidate" ] || [ -L "$candidate" ]; do
        candidate="${prefix}.backup-${ts}.${n}"
        n=$((n + 1))
    done
    printf '%s\n' "$candidate"
}

usage() {
    cat <<'EOF'
Usage: ./install.sh --deploy [options]

Build and explicitly deploy Lumen. Existing configuration, credentials, and
paired-client state are preserved by default.

Options:
  --deploy        Required flag to authorize deployment
  --web-only      Hot-deploy only the Web UI (~3s, no C++ build, no codesign, no restart)
  --no-web        Skip Web UI rebuild (incremental C++ deploy only, reuses installed assets)
  --reconfigure   Force re-running CMake configure in build-deploy/
  --reset-config  Replace only sunshine.conf and apps.json after timestamped backups
                  (never deletes sunshine_state.json)

For compilation and tests, use ./scripts/build.sh instead.
EOF
}

while [ "$#" -gt 0 ]; do
    case "$1" in
        --deploy) DEPLOY=true ;;
        --web-only) WEB_ONLY=true ;;
        --no-web) NO_WEB=true ;;
        --reconfigure) RECONFIGURE=true ;;
        --reset-config) RESET_CONFIG=true ;;
        -h|--help) usage; exit 0 ;;
        *) usage >&2; error "Unknown option: $1" ;;
    esac
    shift
done

[ "$DEPLOY" = true ] || error "Deployment requires the explicit --deploy flag. Use ./scripts/build.sh for compilation."
if [ "$WEB_ONLY" = true ] && [ "$NO_WEB" = true ]; then
    error "--web-only and --no-web cannot be combined."
fi

if [ "$WEB_ONLY" = true ]; then
    [ -d "$INSTALL_DIR/assets" ] || error "Existing installation not found at $INSTALL_DIR/assets; run ./install.sh --deploy first."
    command -v node >/dev/null || error "node is required."
    command -v npm >/dev/null || error "npm is required."

    info "Hot-deploying Web UI to $INSTALL_DIR/assets/web..."
    LUMEN_BUILD_DIR="$BUILD_DIR" "$LUMEN_DIR/scripts/build.sh" --web-only
    [ -d "$BUILD_DIR/assets/web" ] || error "Expected Web UI assets are missing: $BUILD_DIR/assets/web"

    DEPLOY_ROOT="$(mktemp -d "$INSTALL_DIR/.deploy-web.XXXXXX")"
    trap 'rm -rf "$DEPLOY_ROOT"' EXIT
    STAGED_WEB="$DEPLOY_ROOT/web"
    mkdir -p "$STAGED_WEB"
    cp -Rf "$BUILD_DIR/assets/web/." "$STAGED_WEB/"

    WEB_BACKUP=""
    if [ -d "$INSTALL_DIR/assets/web" ]; then
        WEB_BACKUP="$(unique_backup_path "$INSTALL_DIR/assets.web")"
        mv "$INSTALL_DIR/assets/web" "$WEB_BACKUP"
    fi
    if ! mv "$STAGED_WEB" "$INSTALL_DIR/assets/web"; then
        if [ -n "$WEB_BACKUP" ] && [ -d "$WEB_BACKUP" ] && [ ! -e "$INSTALL_DIR/assets/web" ]; then
            mv "$WEB_BACKUP" "$INSTALL_DIR/assets/web" || true
        fi
        error "Failed to activate staged Web UI; previous version restored."
    fi
    ok "Web UI hot-deployed${WEB_BACKUP:+ (backup: $WEB_BACKUP)}"
    echo "Refresh your browser (Ctrl+F5 / Cmd+Shift+R) — no service restart required."
    exit 0
fi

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

INSTALLED_FORMULAE="$(brew list --formula -1 2>/dev/null || true)"
DEPS=(cmake boost pkg-config openssl@3 opus node miniupnpc)
MISSING_DEPS=()
for dep in "${DEPS[@]}"; do
    if printf '%s\n' "$INSTALLED_FORMULAE" | grep -qx "$dep"; then
        continue
    fi
    MISSING_DEPS+=("$dep")
done
if [ "${#MISSING_DEPS[@]}" -gt 0 ]; then
    info "Installing missing dependencies: ${MISSING_DEPS[*]}"
    brew install "${MISSING_DEPS[@]}"
fi
command -v cmake >/dev/null || error "cmake is required."
command -v node >/dev/null || error "node is required."
ok "All Homebrew dependencies present"

BUILD_ARGS=()
if [ "$RECONFIGURE" = true ]; then
    BUILD_ARGS+=(--reconfigure)
fi
if [ "$NO_WEB" = true ]; then
    if [ ! -d "$INSTALL_DIR/assets/web" ]; then
        warn "Existing Web UI not found in $INSTALL_DIR/assets/web; building Web UI anyway."
        NO_WEB=false
    else
        BUILD_ARGS+=(--no-web)
    fi
fi

info "Building deployable artifacts in $BUILD_DIR..."
LUMEN_BUILD_DIR="$BUILD_DIR" \
LUMEN_RUNTIME_ASSETS_DIR="$INSTALL_DIR/assets" \
LUMEN_BUILD_TESTS=OFF \
  "$LUMEN_DIR/scripts/build.sh" ${BUILD_ARGS[@]+"${BUILD_ARGS[@]}"}

[ -x "$BUILD_DIR/lumen" ] || error "Expected build output is missing: $BUILD_DIR/lumen"
[ -x "$BUILD_DIR/vd_helper" ] || error "Expected helper is missing: $BUILD_DIR/vd_helper"
if [ "$NO_WEB" = false ]; then
    [ -d "$BUILD_DIR/assets/web" ] || error "Expected Web UI assets are missing: $BUILD_DIR/assets/web"
fi

mkdir -p "$INSTALL_DIR" "$BIN_DIR" "$CONFIG_DIR/scripts"

# Stage everything before replacing the current installation. The app bundle is
# the only supported runtime; loose fallback binaries are intentionally avoided.
DEPLOY_ROOT="$(mktemp -d "$INSTALL_DIR/.deploy.XXXXXX")"
trap 'rm -rf "$DEPLOY_ROOT"' EXIT
STAGED_APP="$DEPLOY_ROOT/Lumen.app"
STAGED_ASSETS="$DEPLOY_ROOT/assets"
mkdir -p "$STAGED_APP/Contents/MacOS"
cp -f "$LUMEN_DIR/src_assets/macos/assets/Info.plist" "$STAGED_APP/Contents/Info.plist"
cp -f "$BUILD_DIR/lumen" "$STAGED_APP/Contents/MacOS/sunshine"
cp -f "$BUILD_DIR/vd_helper" "$STAGED_APP/Contents/MacOS/vd_helper"
if [ -f "$BUILD_DIR/get_display_origin" ]; then
    cp -f "$BUILD_DIR/get_display_origin" "$STAGED_APP/Contents/MacOS/get_display_origin"
fi
if [ "$NO_WEB" = false ]; then
    mkdir -p "$STAGED_ASSETS"
    cp -Rf "$BUILD_DIR/assets/." "$STAGED_ASSETS/"
    # Vite can omit public files in some Homebrew configurations.
    WEB_PUBLIC="$LUMEN_DIR/src_assets/common/assets/web/public"
    if [ -d "$WEB_PUBLIC" ]; then
        mkdir -p "$STAGED_ASSETS/web"
        cp -Rf "$WEB_PUBLIC/." "$STAGED_ASSETS/web/"
    fi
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
    cat <<EOF
  Note: Ad-hoc signatures change on every rebuild, which resets macOS TCC
  permissions (Screen Recording, Accessibility, System Audio, Microphone).
  To keep permissions intact across upgrades, create a persistent self-signed
  Code Signing certificate:
    1. Open Keychain Access -> Certificate Assistant -> Create a Certificate...
    2. Name: '$SIGNING_IDENTITY' (or set LUMEN_SIGNING_IDENTITY="<Cert Name>")
    3. Identity Type: Self Signed Root
    4. Certificate Type: Code Signing
    5. Re-run: ./install.sh --deploy
EOF
    if [ "$AMFI_OFF" = true ]; then
        codesign --force --deep --sign - --entitlements "$STAGED_ENTITLEMENTS" "$STAGED_APP"
    else
        codesign --force --deep --sign - "$STAGED_APP"
    fi
fi
codesign --verify --deep --strict --verbose=2 "$STAGED_APP"

DEPLOY_TIMESTAMP="$(date +%Y%m%d%H%M%S)"
APP_BACKUP=""
ASSETS_BACKUP=""
rollback_swap() {
    if [ -n "$APP_BACKUP" ] && [ -d "$APP_BACKUP" ] && [ ! -e "$INSTALL_DIR/Lumen.app" ]; then
        mv "$APP_BACKUP" "$INSTALL_DIR/Lumen.app" || true
    fi
    if [ -n "$ASSETS_BACKUP" ] && [ -d "$ASSETS_BACKUP" ] && [ ! -e "$INSTALL_DIR/assets" ]; then
        mv "$ASSETS_BACKUP" "$INSTALL_DIR/assets" || true
    fi
}
if [ -d "$INSTALL_DIR/Lumen.app" ]; then
    APP_BACKUP="$(unique_backup_path "$INSTALL_DIR/Lumen.app" "$DEPLOY_TIMESTAMP")"
    mv "$INSTALL_DIR/Lumen.app" "$APP_BACKUP"
fi
if [ "$NO_WEB" = false ]; then
    if [ -d "$INSTALL_DIR/assets" ]; then
        ASSETS_BACKUP="$(unique_backup_path "$INSTALL_DIR/assets" "$DEPLOY_TIMESTAMP")"
        mv "$INSTALL_DIR/assets" "$ASSETS_BACKUP"
    fi
fi
for legacy_binary in sunshine vd_helper get_display_origin; do
    if [ -e "$INSTALL_DIR/$legacy_binary" ]; then
        mv "$INSTALL_DIR/$legacy_binary" "$(unique_backup_path "$INSTALL_DIR/$legacy_binary" "$DEPLOY_TIMESTAMP")"
    fi
done
if ! mv "$STAGED_APP" "$INSTALL_DIR/Lumen.app"; then
    rollback_swap
    error "Failed to activate staged Lumen.app; previous installation restored."
fi
if [ "$NO_WEB" = false ]; then
    if ! mv "$STAGED_ASSETS" "$INSTALL_DIR/assets"; then
        rm -rf "$INSTALL_DIR/Lumen.app" || true
        rollback_swap
        error "Failed to activate staged assets; previous installation restored."
    fi
fi
cp -f "$STAGED_ENTITLEMENTS" "$INSTALL_DIR/hid_entitlements.plist"
ok "Installed and verified Lumen.app"

# Example app launch scripts are code supplied by this release, not user state.
for script in "$LUMEN_DIR/scripts/"launch_*.sh; do
    [ -f "$script" ] || continue
    cp -f "$script" "$CONFIG_DIR/scripts/"
done
chmod +x "$CONFIG_DIR/scripts/"launch_*.sh 2>/dev/null || true

write_default_config() {
    local destination="$1"
    local temporary
    temporary="$(mktemp "$CONFIG_DIR/.sunshine.conf.XXXXXX")"
    cat > "$temporary" <<'CONF'
# Lumen Configuration
audio_sink = system
max_bitrate = 80000
virtual_display = enabled
upnp = disabled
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
    if [ -n "${LUMEN_INIT_USER:-}" ] && [ -n "${LUMEN_INIT_PASS:-}" ]; then
        info "Configuring Web UI credentials from LUMEN_INIT_USER/LUMEN_INIT_PASS..."
        "$INSTALL_DIR/Lumen.app/Contents/MacOS/sunshine" --creds "$LUMEN_INIT_USER" "$LUMEN_INIT_PASS"
        ok "Configured initial Web UI credentials"
    elif [ -t 0 ]; then
        echo ""
        info "Setting up Web UI credentials..."
        LUMEN_USER=""
        LUMEN_PASS=""
        printf "  Username: "
        read -r LUMEN_USER || true
        printf "  Password: "
        read -rs LUMEN_PASS || true
        echo ""
        if [ -n "$LUMEN_USER" ] && [ -n "$LUMEN_PASS" ]; then
            "$INSTALL_DIR/Lumen.app/Contents/MacOS/sunshine" --creds "$LUMEN_USER" "$LUMEN_PASS"
        else
            warn "Skipped credentials; configure them via https://localhost:47990/welcome or '$INSTALL_DIR/Lumen.app/Contents/MacOS/sunshine --creds <user> <pass>'"
        fi
    else
        warn "Non-interactive shell without existing credentials; skipping prompt. Configure via https://localhost:47990/welcome, '$INSTALL_DIR/Lumen.app/Contents/MacOS/sunshine --creds <user> <pass>', or LUMEN_INIT_USER/LUMEN_INIT_PASS."
    fi
else
    ok "Preserved Web UI credentials and paired-client state"
fi

# The launcher is read-only: deployment signs once, startup only verifies and runs.
ESCAPED_APP_PATH="$(printf '%q' "$INSTALL_DIR/Lumen.app")"
cat > "$BIN_DIR/lumen" <<LAUNCHER
#!/bin/bash
set -e
APP=${ESCAPED_APP_PATH}
BINARY="\$APP/Contents/MacOS/sunshine"

if [ ! -x "\$BINARY" ]; then
    echo "Lumen executable not found: \$BINARY" >&2
    exit 1
fi

if ! codesign --verify --deep --strict "\$APP" 2>/dev/null; then
    echo "Lumen signature verification failed; run ./install.sh --deploy from a trusted checkout." >&2
    exit 1
fi

exec "\$BINARY" "\$@"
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
