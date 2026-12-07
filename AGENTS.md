# AGENTS.md

Guidelines for AI coding agents and automated contributors working in the
**Lumen** repository (`https://github.com/trimbit/lumen`).

---

## 1. Vendored Dependencies (No Submodules)

- All third-party C/C++ dependencies under `third-party/` are committed directly
  as regular Git trees (no `160000` gitlinks, no `.gitmodules`).
- **NEVER** run `git submodule init`, `git submodule update`, or any command
  with `--recurse-submodules`. Doing so is unnecessary and can produce spurious
  errors or corrupt vendored trees.
- License policy: Lumen is pure **`GPL-3.0-only`**. Never re-introduce AGPL or
  GPL-3.0-incompatible dependencies.

---

## 2. Build & Test Workflow

### Environment Prerequisites
- **OS / Arch:** macOS 14 (Sonoma) or later on Apple Silicon (`arm64`)
- **System Tools:** Xcode Command Line Tools (`xcode-select --install`)
- **Homebrew Packages:** `cmake`, `pkg-config`, `boost`, `openssl@3`, `opus`,
  `miniupnpc`, `node` (plus optional `ninja` and `ccache` for fast incremental
  builds; `icu4c@78`, `llvm`, `doxygen`, and `graphviz` are **not** required
  when `-DBUILD_DOCS=OFF`).

### Fast Incremental Development Builds
Always use `./scripts/build.sh` for compilation and verification. It writes
strictly to the current checkout's `build/` directory, automatically enables
`Ninja` + `ccache` when available, runs at `nice -n 10` (`hw.ncpu - 2` cores),
and **never** modifies `~/.config/sunshine/`, `~/.local/share/lumen/`,
LaunchAgents, code-signing identities, or a running Lumen instance:

```bash
./scripts/build.sh --no-web       # C++ targets + test_sunshine only
./scripts/build.sh --web-only     # Vite Web UI only
./scripts/build.sh                # Full incremental build (C++ + Web UI + tests)
./scripts/build.sh --reconfigure  # Force fresh CMake configure
```

- Every checkout / worktree **must** use its own `build/` directory. If
  `build/CMakeCache.txt` records a `CMAKE_HOME_DIRECTORY` belonging to another
  checkout, do not reuse it.
- When invoking CMake manually, **always** pass `-DBUILD_DOCS=OFF`,
  `-DSUNSHINE_BUILD_HOMEBREW=OFF`, and absolute `-DSUNSHINE_ASSETS_DIR` /
  `-DSUNSHINE_ASSETS_DIR_DEF` paths pointing to `$BUILD_DIR/assets` (avoiding
  upstream Sunshine's `/usr/local/assets` fallback and avoiding hardcoded user
  paths in dev builds).

### Running Tests (Isolated `HOME` Required)
- **C++ Unit Tests (GoogleTest):** Built as `build/tests/test_sunshine`.
  - **NEVER** run `./build/tests/test_sunshine` directly with the host's real
    `$HOME`—tests read and write `$HOME/.config/sunshine/` and can overwrite
    real configuration or paired client state.
  - Always use the isolated wrapper script:
    ```bash
    ./scripts/test.sh
    ./scripts/test.sh --gtest_filter="*WebFiles*"
    ```
    (Or explicitly isolate `HOME=$(mktemp -d /tmp/lumen-test-home.XXXXXX) ./build/tests/test_sunshine`.)
  - Note: Tests are not registered with CTest; `ctest` reporting "No tests were
    found" does not mean tests passed.
- **Web UI Unit Tests:**
  ```bash
  node --test tests/web/*.mjs
  ```
- **Shared-Module Lockfile Check (when editing `src/audio_silence_gate.h`,
  `src/web_files/*`, `src/webrtc/webrtc_{protocol,rtp}.*`,
  `src_assets/common/assets/web/play/*`, `tests/web/*.mjs`, or `play.*`
  locales):**
  ```bash
  python3 scripts/sync_lumen_shared.py --check-mac-only
  python3 -m unittest tests/scripts/test_sync_lumen_shared.py
  ```
  (Cross-repository sync to a downstream Windows tree is maintainer-only; see
  [docs/dual-platform-sync.md](docs/dual-platform-sync.md).)

---

## 3. Explicit Local Deployment & Live Testing

### Non-Invasive Live Testing
To test a freshly built binary without overwriting an installed `Lumen.app`
(if a user LaunchAgent `com.lumen.stream` is loaded, unload it first to avoid
port `47990`/`48010` and `sunshine.lock` conflicts):

```bash
launchctl unload ~/Library/LaunchAgents/com.lumen.stream.plist 2>/dev/null || true
./build/lumen          # pass -1 for ephemeral pairing without saving state
launchctl load ~/Library/LaunchAgents/com.lumen.stream.plist 2>/dev/null || true
```

### Explicit Deployment (Only When Requested by the User)
`./install.sh --deploy` builds in an isolated `build-deploy/` directory,
packages `~/.local/share/lumen/Lumen.app` (Bundle ID:
`io.github.trimbit.lumen`), signs it with `LUMEN_SIGNING_IDENTITY`
(default: `Lumen Local Development`, falling back to ad-hoc if absent), and
creates automatic timestamped backups (`*.backup-<TIMESTAMP>`) with rollback on
failure:

```bash
./install.sh --deploy             # Full incremental deploy (C++ + Web UI)
./install.sh --deploy --no-web    # Incremental C++ deploy only
./install.sh --deploy --web-only  # Hot-deploy Web UI only (no codesign/restart)
```

Upgrades preserve `sunshine.conf`, `apps.json`, Web UI credentials, and
`sunshine_state.json`. Only use `--reset-config` when explicitly instructed by
the user (and even then, `sunshine_state.json` is never deleted).

Rollback from a timestamped backup if needed:
```bash
cd ~/.local/share/lumen
ls -ld *.backup-*
# Full rollback (replace <TIMESTAMP> with the actual backup suffix):
rm -rf Lumen.app assets
mv Lumen.app.backup-<TIMESTAMP> Lumen.app
mv assets.backup-<TIMESTAMP> assets
launchctl kickstart -k gui/$(id -u)/com.lumen.stream 2>/dev/null || true
```

---

## 4. Permissions, Code Signing & Non-Interactive Automation

- **TCC Permission Stability:** macOS Screen Recording, Accessibility, System
  Audio Recording, and Microphone permissions bind to the bundle's code
  signature and Bundle ID (`io.github.trimbit.lumen`). Development builds
  (`scripts/build.sh`) must never modify or re-sign an installed `Lumen.app`.
- **AMFI & Virtual Gamepad:** `hid_entitlements.plist`
  (`com.apple.developer.hid.virtual.device`) causes macOS to `SIGKILL` locally
  signed binaries unless AMFI is disabled (`amfi_get_out_of_my_way=1`).
  `install.sh --deploy` detects `nvram boot-args` automatically and attaches
  the entitlement only when AMFI is disabled.
- **No GUI Popups or Blocking Prompts in Automation:** Never invoke
  `open "x-apple.systempreferences:..."` or hang on interactive `read` prompts
  in automated scripts/workflows. (`install.sh --deploy` guards its optional
  initial-credential prompt with `[ -t 0 ]` and supports non-interactive
  `LUMEN_INIT_USER` / `LUMEN_INIT_PASS`.)

---

## 5. Hard Red Lines (Never Violate)

1. **NEVER delete or reset `~/.config/sunshine/sunshine_state.json`** — it
   stores paired Moonlight client keys and TLS state.
2. **NEVER run `./install.sh`** unless the user explicitly asks to deploy. Use
   `./scripts/build.sh` for all development and test builds.
3. **NEVER run `./build/tests/test_sunshine` without an isolated `HOME`** —
   always use `./scripts/test.sh`.
4. **NEVER run `git submodule init`, `git submodule update`, or
   `--recurse-submodules`** — dependencies are vendored directly.
5. **NEVER omit `-DBUILD_DOCS=OFF`** in manual CMake invocations — otherwise
   Doxygen generates untracked files under `docs/`.
