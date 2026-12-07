# Contributing to Lumen

Thank you for your interest in contributing to **Lumen**! Whether you are
reporting a bug, testing on a different Apple Silicon Mac or Moonlight client,
improving documentation, or submitting a pull request, your help is welcome.

---

## Prerequisites

- **Hardware:** Apple Silicon Mac (M1 / M2 / M3 / M4, `arm64`)
- **OS:** macOS 14 (Sonoma) or later (macOS 15+ required for HDR/EDR virtual
  displays)
- **Toolchain:** Xcode Command Line Tools (`xcode-select --install`)
- **Homebrew dependencies:**
  ```bash
  brew install cmake pkg-config boost openssl@3 opus miniupnpc node
  # Optional, strongly recommended for fast incremental builds:
  brew install ninja ccache
  ```

---

## Repository Hygiene & Vendored Dependencies

- Third-party C/C++ libraries in `third-party/` are committed directly as
  vendored trees (no Git submodules / no `.gitmodules`).
- **Never run `git submodule init`, `git submodule update`, or
  `--recurse-submodules`.**

---

## Building Locally

Always use `./scripts/build.sh` for development and verification. It writes
strictly to the current checkout's `build/` directory and **never** modifies
your deployed `Lumen.app`, `~/.config/sunshine/`, LaunchAgent, or code-signing
keychain.

```bash
# Full incremental build (C++ targets + Web UI + test_sunshine)
./scripts/build.sh

# Fast incremental C++ rebuild only (skips Vite Web UI)
./scripts/build.sh --no-web

# Fast Web UI rebuild only
./scripts/build.sh --web-only

# Force a fresh CMake configure
./scripts/build.sh --reconfigure
```

> **Important:** Do not run `./install.sh` for routine build/test verification.
> `./install.sh --deploy` is reserved for explicitly deploying Lumen to your
> local user environment.

---

## Running Tests

### 1. C++ Unit Tests (Isolated `HOME` Required)

Lumen's GoogleTest suite is built as `build/tests/test_sunshine`. **Never run
`test_sunshine` directly with your normal `$HOME`**, because tests read and
write `$HOME/.config/sunshine/` and can pollute your real configuration or
paired client credentials (`sunshine_state.json`).

Always use the safe wrapper script, which runs tests in a temporary isolated
`HOME`:

```bash
./scripts/test.sh

# Run a subset of tests with GoogleTest filters:
./scripts/test.sh --gtest_filter="*WebFiles*"
```

> Note: GoogleTest targets are not registered with CTest; running `ctest` will
> report "No tests were found" and does not execute the C++ test suite.

### 2. Web UI Unit Tests

```bash
node --test tests/web/*.mjs
```

### 3. Shared-Module Self-Check (Optional)

If your PR modifies shared modules (`src/audio_silence_gate.h`,
`src/web_files/*`, `src/webrtc/webrtc_protocol.*`, `src/webrtc/webrtc_rtp.*`,
`src_assets/common/assets/web/play/*`, `tests/web/*.mjs`, or `play.*` locale
entries), you can run the standalone Mac-side lock check and script tests:

```bash
python3 scripts/sync_lumen_shared.py --check-mac-only
python3 -m unittest tests/scripts/test_sync_lumen_shared.py
```

(Cross-repository sync to the maintainer's Windows tree is handled by
maintainers; external contributors do not need a sibling Windows checkout.)

---

## Live Testing Without Overwriting Your Deployed App

If you already run Lumen via a LaunchAgent (`com.lumen.stream`), unload it
first to avoid port `47990`/`48010` and `sunshine.lock` conflicts:

```bash
launchctl unload ~/Library/LaunchAgents/com.lumen.stream.plist

# Run the freshly built development binary directly from build/
./build/lumen
# Tip: pass -1 to test pairing without persisting changes to sunshine_state.json

# Restore your background service when finished
launchctl load ~/Library/LaunchAgents/com.lumen.stream.plist
```

---

## Pull Request Guidelines

1. **Keep PRs focused:** One logical fix or feature per PR makes review faster
   and safer.
2. **Follow repository formatting:** Respect `.clang-format` for C/C++/ObjC++
   and `.prettierrc.json` for Web UI files.
3. **Avoid compiler warnings:** Builds enable `-DBUILD_WERROR=ON` and
   `-DBUILD_DOCS=OFF`. Never omit `-DBUILD_DOCS=OFF` when invoking CMake
   manually.
4. **Test your changes:** Run `./scripts/build.sh`, `./scripts/test.sh`, and
   `node --test tests/web/*.mjs` before opening a PR. Mention your macOS
   version, Apple Silicon chip, and Moonlight/browser client tested in the PR
   description.
5. **Update documentation:** If you add or change configuration options,
   permissions, or user-visible behavior, update `README.md`, `README.zh-CN.md`,
   or the relevant document in `docs/`.
6. **Protect sensitive data:** Never commit credentials, TLS private keys,
   `sunshine_state.json`, or personal hostnames/IPs.

---

## Licensing

Lumen is licensed under the **GNU General Public License v3.0 only
(`GPL-3.0-only`)**. By submitting a pull request, you agree that your
contributions are licensed under `GPL-3.0-only` (see [LICENSE](LICENSE) and
[NOTICE](NOTICE)).

Do **not** introduce AGPL-3.0 or GPL-3.0-incompatible dependencies into the
repository.

---

## Code of Conduct

All contributors and participants are expected to follow our
[Code of Conduct](CODE_OF_CONDUCT.md). To report security issues privately, see
[SECURITY.md](SECURITY.md).
