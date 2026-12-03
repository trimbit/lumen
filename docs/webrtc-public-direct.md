# WebRTC (`/play`) 公网直连设计备忘

> **状态：规划留档（暂不实施）**
> 本文记录 Lumen 内置 WebRTC 浏览器客户端（`/play`）未来扩展到公网直连的架构思路、代码改动清单与路由器侧避坑要点，待有实际外网免 VPN 访问需求时再落地。

---

## 1. 现状与目标

### 当前局限
Lumen `/play` 目前基于纯局域网 / VPN（如 Tailscale、WireGuard）假设实现：
- 后端 [src/webrtc_transport.cpp](../src/webrtc_transport.cpp) 中 `rtc_cfg.iceServers = {}`，未配置 STUN/TURN，且未固定 ICE UDP 端口范围；
- 前端 [src_assets/common/assets/web/play/webrtc_session.js](../src_assets/common/assets/web/play/webrtc_session.js) 中 `new RTCPeerConnection({ iceServers: [] })`；
- 浏览器需直接访问本机自签 HTTPS `https://<host>:47990/play`，无公网地址时无法寻址，且即使仅反代 HTTPS 端口，WebRTC UDP 媒体流也会因缺少公网候选而 `ICE failed`。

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

## 3. 未来实施清单

### 3.1 Lumen 后端改动
- **固定 ICE UDP 端口范围**（`src/config.h`、`src/config.cpp`、`src/webrtc_transport.cpp`）：
  - 新增配置项（例如 `webrtc_port_range`，如 `48100-48120`），传入 `libdatachannel` 的 `rtc::Configuration::portRangeBegin` / `portRangeEnd`。
- **动态 ICE / STUN / TURN 配置**：
  - 新增配置项支持 STUN/TURN 地址及可选 Coturn `turn_secret`（HMAC-SHA1 共享密钥）；
  - 后端 `/api/webrtc/config` 按会话动态签发短期有效（带过期时间戳）的临时 TURN 凭据给前端，不在前端静态暴露密钥；
  - 后端 `rtc::Configuration::iceServers` 同步应用 STUN/TURN 配置（或支持显式配置公网/DDNS 反射地址），确保 SDP Answer 包含公网可达候选。
- **公网安全隔离**（`src/confighttp.cpp`）：
  - 支持区分内网管理入口与公网 `/play` 入口（仅开放 `/play` 静态资源与 `/api/webrtc/*`，配合独立访问口令/限流，禁止通过公网入口访问 `/api/config`、`/api/apps`、`/api/pin` 等管理接口）。
- **（进阶优化）Trickle ICE**：
  - 当前 `POST /api/webrtc/offer` 需等待完整 ICE gathering 完成（[webrtc_session.js](../src_assets/common/assets/web/play/webrtc_session.js)、[webrtc_transport.cpp](../src/webrtc_transport.cpp)）。接入公网 STUN/TURN 后，可升级为 Trickle ICE 以缩短公网首次出图耗时。

### 3.2 Lumen 前端改动（`src_assets/common/assets/web/play/`）
- [webrtc_session.js](../src_assets/common/assets/web/play/webrtc_session.js)：用 `/api/webrtc/config` 返回的 `iceServers` 初始化 `RTCPeerConnection`，替代当前硬编码 `[]`。
- [PlayApp.vue](../src_assets/common/assets/web/play/PlayApp.vue)：
  - 设置面板新增 `Force Relay` 开关（将 `iceTransportPolicy` 切换为 `'relay'`，便于调试或应对异常直连链路）；
  - 实时统计浮层展示当前生效的 `candidateType`（`host` / `srflx` / `relay`），一眼区分局域网直连、公网直连或中转。

### 3.3 路由器与网络部署注意事项
1. **正规 HTTPS 证书**：使用 DDNS 域名 + Let's Encrypt 正式证书（可由路由器反代终结，或由宿主机通过 ACME DNS-01 申请证书、路由器纯做端口转发以保持路由器零存储占用）。
2. **端口避让**：固定 WebRTC UDP 端口段避开路由器已有 VPN / 中继端口（如 WireGuard、AmneziaWG 常用的 `3478`、OpenVPN、Tailscale Peer Relay 等）。
3. **透明代理分流避坑（重要）**：
   - 若宿主机处于路由器透明代理白名单（特别是接管 UDP 透明代理的 Mix / TUN 模式），必须对宿主机 WebRTC 固定 UDP 端口段（`--sport <port_range>`）在代理标记链中显式豁免直出 WAN；
   - 否则公网入站回包或 STUN 探测包若被误送入代理节点，会导致探测到错误的海外代理 IP（直接打洞失败）或视频回包绕路暴增延迟。
4. **不在嵌入式路由器跑用户态 TURN**：20–50 Mbps 高刷串流走路由器用户态会绕过硬件加速并吃满路由 CPU；仅用内核 DNAT 转发直连流，中转兜底统一放独立 VPS。
5. **家宽无 443 端口的权衡**：家宽公网访问通常需携带高位端口号；若未来有强需求在严苛企业网下无端口访问（443）或跨多台内网主机统一按设备 ID 寻址，可在独立公网 VPS 部署极轻量的 WSS 信令门户 + 静态前端作为可选接入层。
