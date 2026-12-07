# Security Policy

## Supported Versions

Security fixes are provided for the latest release and the active `main` branch
of Lumen on **Apple Silicon Macs running macOS 14 (Sonoma) or later**.

| Version | Supported |
|---------|-----------|
| `main` / latest release | Yes |
| Older tags / forks | No |

## Reporting a Vulnerability

**Please do not report security vulnerabilities through public GitHub issues,
discussions, or pull requests.**

Instead, report vulnerabilities privately through **GitHub Security Advisories**:

- https://github.com/trimbit/lumen/security/advisories/new

To help us reproduce and resolve the issue quickly, please include:
- Lumen version or exact Git commit SHA (`git rev-parse HEAD`)
- macOS version and Apple Silicon hardware model
- Affected component (e.g., Web UI `:47990`, WebRTC `/play`, `/api/files/*`,
  RTSP/Moonlight pairing, virtual display helper, or installer)
- Step-by-step reproduction instructions or minimal proof of concept
- Expected security impact and any suggested remediation

### Response Expectations

- **Acknowledgment:** Within **72 hours** of submission
- **Initial Triage & Severity Assessment:** Within **7 days**
- **Remediation & Coordinated Disclosure:** We aim to prepare a fix and publish
  a security advisory within **30 days** for confirmed vulnerabilities,
  coordinating disclosure timing with the reporter.

## Security Model & Known Risk Boundaries

Lumen is a local-first remote desktop and game streaming server. Understanding
its trust boundaries is essential when deploying it on your network:

### 1. HTTPS Web UI & Control Port (`:47990`)
- Port `47990` serves **both** the built-in WebRTC client (`/play`,
  `/api/webrtc/*`) **and** full administrative APIs (`/api/config`, `/api/apps`,
  `/api/pin`, `/api/files/*`) behind the same HTTPS listener and login session.
- **Do not expose `:47990` directly to the public internet.** Keep it restricted
  to a trusted LAN or private VPN (such as WireGuard or Tailscale). If remote
  browser access without VPN is required, place a reverse proxy in front of
  Lumen that strictly restricts public access to `/play` and `/api/webrtc/*`
  with independent strong authentication and rate limiting (see
  [docs/webrtc-public-direct.md](docs/webrtc-public-direct.md)).

### 2. WebRTC (`/play`) & ICE/TURN Credentials
- WebRTC media and data channels are encrypted end-to-end with DTLS-SRTP.
- When TURN is enabled with `webrtc_turn_secret`, Lumen issues short-lived
  HMAC-SHA1 ephemeral credentials to `/play` clients and masks stored TURN
  secrets in `GET /api/config`.
- UPnP automatic port forwarding defaults to **`disabled`** (`upnp = disabled`)
  and must be enabled explicitly if desired.

### 3. Sandboxed Web File Transfer (`web_files`)
- The `/play` HTTPS file transfer API (`/api/files/*`) is confined by default to
  **`~/Downloads/Lumen`** (overridable via `web_file_transfer_dir`).
- Browsing outside the transfer root (full `$HOME` access) is **disabled by
  default** and requires explicit opt-in via `web_files_allow_home = enabled`.
- Even when `web_files_allow_home` is enabled, Lumen enforces canonical path
  resolution, rejects symlink escapes outside the allowed root, blocks Windows
  reserved filenames, and maintains a sensitive-path blacklist protecting
  `.ssh`, `.gnupg`, `.aws`, `.kube`, `.docker`, `.config/sunshine`,
  `Library/Keychains`, `Library/LaunchAgents`, shell history files, and active
  TLS certificate/key and `sunshine_state.json` paths.

### 4. Optional Virtual Gamepad & AMFI Boundary
- Keyboard, mouse, audio, video, HDR virtual displays, and WebRTC streaming all
  work with standard macOS security settings intact.
- Only the **optional virtual HID gamepad** (`IOHIDUserDevice`) requires the
  restricted `com.apple.developer.hid.virtual.device` entitlement, which macOS
  permits on locally signed builds only when **AMFI** (Apple Mobile File
  Integrity) is disabled via Recovery Mode (`nvram boot-args="amfi_get_out_of_my_way=1"`).
- **Important:** While SIP (System Integrity Protection) does **not** need to be
  disabled, disabling AMFI weakens macOS code-signing enforcement system-wide.
  Only disable AMFI if you explicitly need virtual gamepad support and accept
  that trade-off.

### 5. Local Credentials & Pairing State
- Paired Moonlight client certificates, TLS keys, and Web UI credential hashes
  are stored in `~/.config/sunshine/sunshine_state.json` and
  `~/.config/sunshine/credentials/`. Protect `~/.config/sunshine/` with
  user-only filesystem permissions and never include these files in bug reports
  or commits.
