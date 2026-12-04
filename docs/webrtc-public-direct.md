# WebRTC (`/play`) 公网直连设计备忘

> **状态：核心传输层已落地，公网安全隔离与路由部署按需启用**
> - ✅ **已落地**：后端可配置 `webrtc_ice_servers` / `webrtc_turn_username` / `webrtc_turn_password` / `webrtc_turn_secret`（Coturn HMAC-SHA1 动态临时凭据）/ `webrtc_port_range`；前端 `/play` 动态消费 `iceServers`、`Force Relay` 开关、ICE 路径类型（`LAN`/`P2P`/`Relay`）展示；以及被动 RTCP REMB 统计日志（ABR 由丢包率驱动，默认关闭）。
> - ⏳ **规划留档（待有公网免 VPN 需求时再做）**：公网 `/play` 独立安全隔离入口、Trickle ICE 与路由器端端口映射落地。
> - ⚠️ **安全警告（切勿直接裸奔公网）**：当前 `/play`、WebRTC 信令与完整管理后台（`/api/config`、`/api/apps`、`/api/pin`、`/api/files/*` 等）共用同一 HTTPS 端口（`:47990`）与同一套 Web UI 登录凭据（持久化 Session Cookie / Basic Auth）。**在独立的公网安全隔离入口尚未落地前，严禁将 `:47990` 直接暴露到不受信任的公网**；如确需公网访问，请务必置于 VPN（Tailscale / WireGuard）之后，或在反向代理层严格限制仅放行 `/play` 及 `/api/webrtc/*` 并叠加独立强认证与限流。

---

## 1. 现状与目标

### 当前现状与剩余局限
- **已完成（传输层具备公网穿透基础）**：
  - 后端 [src/webrtc_transport.cpp](../src/webrtc_transport.cpp)（纯协议/ICE/TURN 凭据解析位于双端共用的 [src/webrtc/webrtc_protocol.cpp](../src/webrtc/webrtc_protocol.cpp)，RTCP REMB/RTX 位于 [src/webrtc/webrtc_rtp.cpp](../src/webrtc/webrtc_rtp.cpp)）已支持通过 `webrtc_ice_servers`、`webrtc_turn_username`、`webrtc_turn_password`、`webrtc_turn_secret`（Coturn REST HMAC-SHA1 动态临时凭据）及 `webrtc_port_range` 配置 STUN/TURN 与固定 ICE UDP 端口段；
  - 前端 [src_assets/common/assets/web/play/webrtc_session.js](../src_assets/common/assets/web/play/webrtc_session.js) 与 [PlayApp.vue](../src_assets/common/assets/web/play/PlayApp.vue) 已通过 `GET /api/webrtc/config` 动态消费 `iceServers`，支持 `Force Relay`（`iceTransportPolicy: 'relay'`）开关与实时 ICE 候选类型（`host` / `srflx` / `relay`）展示；
  - 后端支持被动解析 **RTCP REMB** 仅用于日志观测；ABR 默认关闭，开启后按丢包率驱动（与基地版一致）。
- **剩余局限（待后续按需补齐）**：
  - 默认未配置公网 STUN/TURN 时仍以局域网 / VPN（Tailscale、WireGuard）为主，且无独立公网 `/play` 权限隔离入口（`:47990` 同时提供管理后台与文件传输接口）；
  - `POST /api/webrtc/offer` 仍采用 Non-Trickle 模式等待 ICE gathering 完成后再返回 SDP Answer，公网 STUN/TURN 场景下首次建连耗时较长；
  - 浏览器直接访问本机自签证书时会出现告警（需配合 `web_cert` / `web_pkey` 或路由器反代终结正式证书）。

### 目标体验
- **免客户端、免 VPN 接入**：在任意外部设备上，打开正规 HTTPS 域名（无自签证书告警）并输入访问密码即可使用 `/play` 控制家中 Mac。
- **高直连率、零中转带宽成本**：利用家宽公网 IP + 路由器固定端口映射，使外部浏览器（含 5G CGNAT、酒店及多数企业 NAT）直接与家中 Mac 建立 P2P WebRTC 直连（预期直连率 **95%+**）。
- **安全边界清晰**：公网仅暴露 `/play` 与 WebRTC 信令接口，完整管理后台（配置修改、App 管理、配对等）继续锁定在内网 / VPN。
- **低侵入、低开销**：路由器侧走内核态转发（兼容硬件加速），不在嵌入式路由器上运行重型服务或用户态视频流中转。

---

## 2. 推荐架构：宿主侧公网固定入口 + 可选独立 TURN 兜底

相比双端都在 NAT 后的纯盲打洞方案（如标准 CrossDesk / RustDesk 默认路径，依赖两端互相猜洞，综合直连率约 70%–85%），当宿主路由器拥有公网 IPv4/IPv6 与 DDNS 时，采用“宿主侧公网固定端口入口”具有明显优势：

1. **绕开浏览器打洞天花板**：浏览器受安全沙箱限制，无法像原生客户端（如 UU 远程）那样执行暴力端口预测或 UPnP 自动开洞；但只要宿主一侧是公网固定端口映射，客户端仅需单向出站发包即可直接连通，无需拼 NAT 类型。
2. **路由器零重负载**：路由器只做固定 UDP 端口段的内核级 DNAT 转发与极轻的 HTTPS 入口隔离，不跑用户态音视频转发，不挤占有限的路由器闪存与 CPU。
3. **极端网络按需兜底**：仅在彻底封杀 UDP（仅放行 TCP 443）的企业防火墙环境下，才按需回退到部署在独立公网 VPS 上的 Coturn（TCP/TLS 443），平时直连不消耗 VPS 流量。

### 分工总览

| 角色 | 职责 | 备注 |
| --- | --- | --- |
| **Lumen 后端（Mac）** | 固定 WebRTC UDP 端口段、生成公网 ICE 候选、动态签发临时 TURN 凭据、隔离 `/play` 公网访问权限 | 复用现有 `VTCompressionSession` + `libdatachannel` 低延迟管线 |
| **Lumen 前端（`/play`）** | 消费服务端下发的 `iceServers`、提供 `Force Relay` 开关与 ICE 候选类型（`host`/`srflx`/`relay`）展示 | 保持现有本机直连零依赖能力不变 |
| **家用公网路由器** | 仅转发指定 UDP 端口段至宿主机，并提供（或转发）正规 HTTPS 证书入口 | 避让既有 VPN 端口；对透明代理白名单设备做回包直通豁免 |
| **独立公网 VPS（可选）** | 仅在需要穿透“禁 UDP”网络时运行 Coturn（TLS 443），或未来做多设备统一 WSS 信令门户 | 非必需，平时不经过媒体流量 |

---

## 3. 实施清单与进度

### 3.1 Lumen 后端改动
- ✅ **固定 ICE UDP 端口范围**（`src/config.h`、`src/config.cpp`、`src/webrtc/webrtc_protocol.cpp`、`src/webrtc_transport.cpp`）：
  - 已落地 `webrtc_port_range`（如 `48100-48120`），传入 `libdatachannel` 的 `rtc::Configuration::portRangeBegin` / `portRangeEnd`。
- ✅ **动态 ICE / STUN / TURN 配置与 RTCP REMB 解析**：
  - 已落地 `webrtc_ice_servers`、`webrtc_turn_username`、`webrtc_turn_password`、`webrtc_turn_secret`（Coturn HMAC-SHA1 共享密钥）；
  - 后端 `/api/webrtc/config` 按会话动态签发短期有效（带过期时间戳）的临时 TURN 凭据给前端，不在前端静态暴露共享密钥（`GET /api/config` 对敏感 TURN 密钥做脱敏处理）；
  - 后端 `rtc::Configuration::iceServers` 同步应用 STUN/TURN 配置及 `force_relay` 策略，并被动解析 RTCP REMB 用于诊断日志。
- ⏳ **公网安全隔离（待做）**（`src/confighttp.cpp`）：
  - 区分内网管理入口与公网 `/play` 入口（仅开放 `/play` 静态资源与 `/api/webrtc/*`，配合独立访问口令与速率限制，禁止通过公网入口访问 `/api/config`、`/api/apps`、`/api/pin`、`/api/files/*` 等高敏接口）。
- ⏳ **（进阶优化）Trickle ICE（待做）**：
  - 当前 `POST /api/webrtc/offer` 仍等待 ICE gathering 完成（[webrtc_session.js](../src_assets/common/assets/web/play/webrtc_session.js)、[webrtc_transport.cpp](../src/webrtc_transport.cpp)）。接入公网 STUN/TURN 后，可升级为 Trickle ICE 以缩短公网首次出图耗时。

### 3.2 Lumen 前端改动（`src_assets/common/assets/web/play/`）
- ✅ [webrtc_session.js](../src_assets/common/assets/web/play/webrtc_session.js)：已使用 `/api/webrtc/config` 返回的 `iceServers` 初始化 `RTCPeerConnection` 并支持 `iceTransportPolicy: 'relay'`。
- ✅ [PlayApp.vue](../src_assets/common/assets/web/play/PlayApp.vue)：
  - 设置面板已提供 `Force Relay` 开关（仅当服务端配置了 TURN 时生效）；
  - 实时统计浮层已展示当前生效的 ICE 链路类型（`LAN` / `P2P` / `Relay`，基于 `candidateType`：`host` / `srflx` / `relay`）。

### 3.3 路由器与网络部署注意事项
1. **正规 HTTPS 证书**：使用 DDNS 域名 + Let's Encrypt 正式证书（可由路由器反代终结，或由宿主机通过 ACME DNS-01 申请证书、路由器纯做端口转发以保持路由器零存储占用）。
2. **端口避让**：固定 WebRTC UDP 端口段避开路由器已有 VPN / 中继端口（如 WireGuard、AmneziaWG 常用的 `3478`、OpenVPN、Tailscale Peer Relay 等）。
3. **透明代理分流避坑（重要）**：
   - 若宿主机处于路由器透明代理白名单（特别是接管 UDP 透明代理的 Mix / TUN 模式），必须对宿主机 WebRTC 固定 UDP 端口段（`--sport <port_range>`）在代理标记链中显式豁免直出 WAN；
   - 否则公网入站回包或 STUN 探测包若被误送入代理节点，会导致探测到错误的海外代理 IP（直接打洞失败）或视频回包绕路暴增延迟。
4. **不在嵌入式路由器跑用户态 TURN**：20–50 Mbps 高刷串流走路由器用户态会绕过硬件加速并吃满路由 CPU；仅用内核 DNAT 转发直连流，中转兜底统一放独立 VPS 或宿主机本机。
5. **家宽无 443 端口的权衡**：家宽公网访问通常需携带高位端口号；若未来有强需求在严苛企业网下无端口访问（443）或跨多台内网主机统一按设备 ID 寻址，可在独立公网 VPS 部署极轻量的 WSS 信令门户 + 静态前端作为可选接入层。

---

## 4. 专项变体：纯 IP 零第三方痕迹 + 同 IP TCP 兜底

若核心诉求是**外部网络不开任何代理/VPN，直接通过纯公网 IP 访问网页串流，且尽量不向上级路由暴露域名与第三方 IP**，可在上述架构上做以下收敛：

### 4.1 纯 IP、零第三方痕迹模式
- **不依赖域名与任何第三方 STUN/TURN**：
  - 浏览器直接访问 `https://<公网IP>:<端口>/play`，不触发 DNS 查询，TLS 握手中也不包含域名 SNI；
  - 浏览器端 `RTCPeerConnection({ iceServers: [] })` 保持为空（不向外发任何公共 STUN/TURN 请求）；
  - Lumen 后端固定一小段 UDP 端口并主动注入宿主机当前公网 IP 候选，客户端全程只与宿主机所在的 **1 个公网 IP** 通信。
- **上级路由的可见性边界（实事求是）**：
  - **不可见**：无域名/DNS/SNI、看不到 `/play` 路径、看不到登录密码、屏幕画面、音频、键鼠与剪贴板（全程 TLS + WebRTC DTLS-SRTP 加密），且无任何第三方 IP 记录；
  - **仍可见（网络层物理元数据）**：目标公网 IP、目标端口号，以及“1 条加密 TCP + 持续加密 UDP”的协议类型与流量大小特征。
- **使用代价**：家宽动态公网 IP 难以自动签发受信任的纯 IP HTTPS 证书，浏览器首次打开需点一次自签证书“继续前往”（画面与键鼠正常，仅 PWA 安装与部分高敏 API 权限会稍受限制）；公网 IP 变化时需自行获取最新 IP。

### 4.2 封死 UDP 时的同 IP TCP 兜底
- **底层约束（已实测代码确认）**：
  - Lumen 当前编译的 `libdatachannel` 默认使用 `libjuice` 后端（`USE_NICE=OFF`），其 [icetransport.cpp](../third-party/libdatachannel/src/impl/icetransport.cpp) 中 `enableIceTcp` 仅支持 `JUICE_ICE_TCP_MODE_ACTIVE`（不支持服务端被动监听 ICE-TCP），且 `libjuice` 明确不支持 TURN-TCP / TURN-TLS；由于浏览器侧也仅作 TCP 主动方，无法仅靠开关参数让浏览器直接用 WebRTC TCP 连接 Lumen。
- **可选落地方案**：
  1. **推荐方案：Mac 本机轻量 TURN-over-TCP 入口（改动最小，复用现有 `/play`）**
     - 在 **Mac 本机**（非路由器）运行一个极轻量的 TURN-over-TCP 监听服务，路由器多映射 **1 个 TCP 端口**至 Mac；
     - 平时优先走 UDP 直连；当外部网络彻底封杀 UDP 时，浏览器回退到 **同一个公网 IP 的该 TCP 端口**，数据包到达 Mac 后在本机回环经 UDP 转交给 Lumen；
     - 优点：不经过任何外部服务器（上级路由仍只看到同一公网 IP 且全为加密 TCP 流量），完整复用现有 WebRTC 媒体与控制通道。
  2. **备选方案：单端口 HTTPS / WebSocket + WebCodecs**
     - 绕开 WebRTC，直接复用打开网页的同 1 个 HTTPS TCP 端口经 WSS 推送编码帧并在浏览器用 WebCodecs 播放；路由器总共只需映射 1 个 TCP 端口、完全无 UDP 特征，但需另建一套传输、音画同步与丢帧逻辑，工程量远大于方案 1。
- **TCP 串流客观权衡**：网络稳定、近零丢包时，TCP 体验与 UDP 接近（远程办公足够）；一旦跨省/弱网出现丢包，TCP 队头阻塞会引发明显卡顿或延迟飙升。因此最佳策略为 **默认 UDP 直连优先，封死 UDP 时自动回退同 IP TCP**。

