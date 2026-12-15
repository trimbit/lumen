# WebRTC (`/play`) Remote & Public Deployment Guide

This guide explains how to configure Lumen's built-in WebRTC browser client
(`/play`) for remote access—covering VPN access, optional STUN/TURN traversal,
fixed UDP port ranges, custom TLS certificates, and essential security
boundaries.

> **Security Warning — Do Not Expose `:47990` Directly to the Public Internet**
>
> Port `:47990` serves **both** the `/play` browser client (`/play`,
> `/api/webrtc/*`) **and** full administrative and file-transfer endpoints
> (`/api/config`, `/api/apps`, `/api/pin`, `/api/files/*`) behind the same
> HTTPS listener and Web UI credentials.
>
> **Recommended:** Access Lumen remotely over a private VPN (such as WireGuard
> or Tailscale). If you must expose `/play` without a VPN, place an HTTPS
> reverse proxy in front of Lumen that **strictly allowlists only `/play` and
> `/api/webrtc/*`** and enforces independent strong authentication and rate
> limiting.

---

## 1. Configuration Options (`sunshine.conf`)

Lumen supports configurable ICE servers, ephemeral Coturn TURN credentials,
fixed ICE UDP port ranges, and a dedicated Web UI TLS certificate (SNI-switched
on `:47990` so your Moonlight pairing certificate remains untouched):

```ini
# Optional trusted TLS certificate for the Web UI and /play signaling
# (leaves Moonlight pairing cert/pkey untouched so paired clients stay valid)
web_cert = /path/to/fullchain.pem
web_pkey = /path/to/privkey.pem

# Optional fixed UDP port range for libdatachannel ICE media & data channels
webrtc_port_range = 48100-48120

# Optional comma-separated STUN / TURN servers
webrtc_ice_servers = stun:stun.example.com:3478,turn:turn.example.com:3478?transport=udp

# Option A (Recommended for TURN): Coturn REST API HMAC-SHA1 shared secret.
# Lumen issues short-lived per-session credentials via /api/webrtc/config and
# masks the shared secret in GET /api/config.
webrtc_turn_secret = your-coturn-static-auth-secret

# Option B (Alternative): Static TURN username/password
# webrtc_turn_username =
# webrtc_turn_password =
```

In the `/play` browser UI:
- `/api/webrtc/config` supplies the configured `iceServers` dynamically to
  `RTCPeerConnection`.
- The settings panel exposes a **Force Relay** toggle (`iceTransportPolicy: 'relay'`)
  when a TURN server is configured.
- The live statistics HUD displays the active ICE path type (`LAN` / `P2P` /
  `Relay`, derived from the selected candidate pair `host` / `srflx` / `relay`).

---

## 2. Deployment Topologies

### Option A: Private VPN (Recommended)

Running WireGuard or Tailscale between your Mac and client devices is the
simplest and safest setup:
- No public ports need to be opened on your router (`upnp` remains `disabled`).
- No STUN/TURN server is required; WebRTC connects directly over the VPN
  interface.
- Administrative endpoints on `:47990` remain unreachable from the public
  internet.

### Option B: Reverse Proxy + Fixed UDP Port Range (+ Optional External TURN)

When you need browser access from devices that cannot install a VPN client, and
your host network has a public IPv4/IPv6 address with DDNS:

| Component | Role |
|-----------|------|
| **Lumen Host (Mac)** | Configures `webrtc_port_range` (e.g., `48100-48120`), optional `webrtc_ice_servers` / `webrtc_turn_secret`, and `web_cert` / `web_pkey` if terminating TLS directly |
| **Reverse Proxy** | Terminates a trusted HTTPS certificate (e.g., Let's Encrypt), **only** forwards `/play` and `/api/webrtc/*` to Lumen, blocks `/api/config`, `/api/apps`, `/api/pin`, and `/api/files/*`, and adds rate limiting / extra auth |
| **Router NAT** | Performs kernel-level UDP port forwarding for `webrtc_port_range` directly to the Mac so remote browsers (including mobile CGNAT) can connect directly without media relay overhead |
| **External TURN Server (Optional)** | A Coturn instance on a public VPS (e.g., TLS on TCP 443) used **only** as a fallback when a client is behind a firewall that blocks all outbound UDP |

#### Router & Network Notes

1. **Use Trusted HTTPS Certificates:** Browsers show interstitial warnings and
   restrict PWA installation and some clipboard/media APIs on untrusted
   self-signed certificates. Use a domain with an ACME/Let's Encrypt certificate
   terminated at your reverse proxy or loaded via `web_cert` / `web_pkey`.
2. **Avoid Running User-Space TURN on Low-Power Routers:** High-bitrate
   streaming (20–100+ Mbps) relayed through a user-space daemon on an embedded
   router bypasses hardware NAT acceleration and saturates router CPU. Keep the
   router doing kernel-level UDP forwarding only, and host optional Coturn on an
   external VPS.
3. **Outbound Proxy / VPN Routing Conflicts:** If the Mac host routes outbound
   traffic through a split-tunnel VPN or transparent proxy, make sure the
   configured `webrtc_port_range` UDP source ports bypass that tunnel. Otherwise
   STUN probes may discover the VPN exit IP instead of your WAN IP, causing ICE
   connectivity checks to fail or media traffic to hairpin through the tunnel.

---

## 3. Technical Limitations & Protocol Notes

- **Non-Trickle ICE:** `POST /api/webrtc/offer` waits for ICE candidate
  gathering to complete before returning the SDP answer. When public STUN/TURN
  servers are configured, initial connection establishment can take a few extra
  seconds compared to LAN-only connections.
- **UDP-Blocked Networks & ICE-TCP:** Lumen builds `libdatachannel` with its
  default `libjuice` ICE backend (`USE_NICE=OFF`), which does not provide a
  passive server-side ICE-TCP listener or direct TURN-TCP/TLS on the server
  side. Because browsers also act as active TCP peers, clients behind networks
  that block all UDP must rely on a TURN relay (such as Coturn listening on
  TCP/TLS 443) that bridges client TCP/TLS traffic to UDP on the host side.
- **TCP vs. UDP Trade-Off:** Even when bridged via TURN-over-TCP/TLS, packet
  loss on TCP introduces head-of-line blocking and latency spikes. Keep direct
  UDP as the default path and reserve relay/TCP for restrictive firewalls.
- **Congestion Control:** Packet-loss- and RTT-driven adaptive bitrate (ABR)
  and adaptive encode-resolution scaling are driven by WebRTC DataChannel
  telemetry stats and are available as opt-in toggles in the `/play` settings
  drawer.
