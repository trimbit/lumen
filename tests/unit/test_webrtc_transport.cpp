/**
 * @file tests/unit/test_webrtc_transport.cpp
 * @brief Unit tests for WebRTC transport helpers, RFC 4588 RTX, frame gating, ABR RTT inflation, and Origin checks.
 */

#include "src/abr.h"
#include "src/config.h"
#include "src/rtsp.h"
#include "src/stream.h"
#include "src/webrtc_transport.h"
#include "tests/tests_common.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <thread>
#include <vector>

#if !defined(SUNSHINE_ENABLE_WEBRTC) || SUNSHINE_ENABLE_WEBRTC
  #include <rtc/rtc.hpp>
#endif

#ifdef __APPLE__
  #include <sys/socket.h>
#endif

extern "C" {
  void juice_set_dscp_tagging_enabled(int enabled);
  int juice_get_dscp_tagging_enabled(void);
#if defined(__APPLE__) && defined(SO_NET_SERVICE_TYPE)
  int udp_diffserv_to_apple_service_type(int ds);
  int udp_select_multiplexed_apple_service_type(int current_service_type, int ds);
#endif
}

using namespace std::chrono_literals;

namespace {
  std::vector<std::byte> make_rtp_packet(
    std::uint8_t pt,
    bool marker,
    std::uint16_t seq,
    std::uint32_t ts,
    std::uint32_t ssrc,
    const std::vector<std::uint8_t> &payload
  ) {
    std::vector<std::byte> pkt(12 + payload.size());
    pkt[0] = static_cast<std::byte>(0x80);  // V=2, no padding, no ext, CC=0
    pkt[1] = static_cast<std::byte>((marker ? 0x80u : 0x00u) | (pt & 0x7Fu));
    pkt[2] = static_cast<std::byte>((seq >> 8) & 0xFFu);
    pkt[3] = static_cast<std::byte>(seq & 0xFFu);
    pkt[4] = static_cast<std::byte>((ts >> 24) & 0xFFu);
    pkt[5] = static_cast<std::byte>((ts >> 16) & 0xFFu);
    pkt[6] = static_cast<std::byte>((ts >> 8) & 0xFFu);
    pkt[7] = static_cast<std::byte>(ts & 0xFFu);
    pkt[8] = static_cast<std::byte>((ssrc >> 24) & 0xFFu);
    pkt[9] = static_cast<std::byte>((ssrc >> 16) & 0xFFu);
    pkt[10] = static_cast<std::byte>((ssrc >> 8) & 0xFFu);
    pkt[11] = static_cast<std::byte>(ssrc & 0xFFu);
    for (std::size_t i = 0; i < payload.size(); ++i) {
      pkt[12 + i] = static_cast<std::byte>(payload[i]);
    }
    return pkt;
  }

  std::uint16_t read_u16_be(const std::vector<std::byte> &buf, std::size_t off) {
    return static_cast<std::uint16_t>(
      (static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(buf[off])) << 8) |
      static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(buf[off + 1]))
    );
  }

  std::uint32_t read_u32_be(const std::vector<std::byte> &buf, std::size_t off) {
    return (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(buf[off])) << 24) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(buf[off + 1])) << 16) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(buf[off + 2])) << 8) |
           static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(buf[off + 3]));
  }
}  // namespace

TEST(WebRtcTransportTest, StripsMdnsLocalCandidatesFromSdp) {
  const std::string sdp =
    "v=0\r\n"
    "o=- 12345 2 IN IP4 127.0.0.1\r\n"
    "m=video 9 UDP/TLS/RTP/SAVPF 96\r\n"
    "a=candidate:1 1 udp 2122260223 192.168.1.50 54321 typ host\r\n"
    "a=candidate:2 1 udp 2122194687 abcdef-1234.local 54322 typ host\r\n"
    "a=candidate:3 1 udp 2122129151 UPPER-HOST.LOCAL 54323 typ host\r\n"
    "a=candidate:4 1 udp 1686052607 203.0.113.5 54324 typ srflx raddr hidden.local rport 54324\r\n"
    "a=candidate:5 1 udp 2122262783 fd00::10 54325 typ host\r\n"
    "a=end-of-candidates\r\n";

  const std::string cleaned = webrtc::strip_mdns_candidates(sdp);
  EXPECT_NE(cleaned.find("192.168.1.50"), std::string::npos);
  EXPECT_NE(cleaned.find("fd00::10"), std::string::npos);
  EXPECT_NE(cleaned.find("a=end-of-candidates"), std::string::npos);
  EXPECT_EQ(cleaned.find("abcdef-1234.local"), std::string::npos);
  EXPECT_EQ(cleaned.find("UPPER-HOST.LOCAL"), std::string::npos);
  EXPECT_EQ(cleaned.find("hidden.local"), std::string::npos);
}

TEST(WebRtcTransportTest, UnifiedSessionCountCombinesRtspAndWebRtc) {
  EXPECT_EQ(stream::combined_session_count(0, 0), 0);
  EXPECT_EQ(stream::combined_session_count(1, 0), 1);
  EXPECT_EQ(stream::combined_session_count(0, 1), 1);
  EXPECT_EQ(stream::combined_session_count(1, 1), 2);
  EXPECT_EQ(stream::combined_session_count(2, 3), 5);
  EXPECT_EQ(stream::combined_session_count(-1, 2), 2);
  EXPECT_EQ(stream::combined_session_count(2, -5), 2);
  EXPECT_EQ(
    stream::total_active_session_count(),
    stream::combined_session_count(rtsp_stream::session_count(), webrtc::session_count())
  );
}

TEST(WebRtcTransportTest, DroppingUntilIdrGatingPreservesContiguousSequence) {
  webrtc::frame_gate_t gate;
  EXPECT_FALSE(gate.dropping_until_idr());

  // Normal P-frame without backlog is admitted.
  auto d1 = gate.evaluate(false, false);
  EXPECT_TRUE(d1.admit);
  EXPECT_FALSE(d1.request_idr);
  EXPECT_FALSE(gate.dropping_until_idr());

  // P-frame under backlog triggers drop + IDR request and latches dropping_until_idr_.
  auto d2 = gate.evaluate(false, true);
  EXPECT_FALSE(d2.admit);
  EXPECT_TRUE(d2.request_idr);
  EXPECT_TRUE(gate.dropping_until_idr());

  // Subsequent P-frames are silently dropped even after backlog drains.
  auto d3 = gate.evaluate(false, false);
  EXPECT_FALSE(d3.admit);
  EXPECT_FALSE(d3.request_idr);
  EXPECT_TRUE(gate.dropping_until_idr());

  // Next IDR clears dropping_until_idr_ and is admitted even if backlog flag was still set.
  auto d4 = gate.evaluate(true, true);
  EXPECT_TRUE(d4.admit);
  EXPECT_FALSE(d4.request_idr);
  EXPECT_FALSE(gate.dropping_until_idr());

  // Following normal P-frame is admitted again.
  auto d5 = gate.evaluate(false, false);
  EXPECT_TRUE(d5.admit);
  EXPECT_FALSE(d5.request_idr);

  // Explicitly requiring an IDR (e.g. initial track open) suppresses P-frames until an IDR arrives.
  gate.require_idr();
  EXPECT_TRUE(gate.dropping_until_idr());
  auto d6 = gate.evaluate(false, false);
  EXPECT_FALSE(d6.admit);
  EXPECT_FALSE(d6.request_idr);
  auto d7 = gate.evaluate(true, false);
  EXPECT_TRUE(d7.admit);
  EXPECT_FALSE(gate.dropping_until_idr());
}

TEST(WebRtcTransportTest, PacerBacklogUsesHeadOfLineAgeInsteadOfTightPacketCap) {
  // Empty queue never triggers backlog even if caller passes a large duration.
  EXPECT_FALSE(webrtc::is_pacer_backlog_exceeded(0, 500ms));

  // Freshly-enqueued 2K/4K IDR (~550 packets = ~616KB) must not self-trigger a backlog drop
  // on the next 144Hz P-frame (6-7ms later) or while draining within the head-age budget.
  EXPECT_FALSE(webrtc::is_pacer_backlog_exceeded(550, 7ms));
  EXPECT_FALSE(webrtc::is_pacer_backlog_exceeded(550, 50ms));
  EXPECT_FALSE(webrtc::is_pacer_backlog_exceeded(550, 120ms));

  // Sustained congestion where the head-of-line packet ages past 120ms triggers backlog.
  EXPECT_TRUE(webrtc::is_pacer_backlog_exceeded(40, 121ms));
  EXPECT_TRUE(webrtc::is_pacer_backlog_exceeded(550, 121ms));

  // Extreme OOM-guard cap uses unified kWebRtcPacerMaxQueuedPackets (8192) default.
  EXPECT_EQ(webrtc::kWebRtcPacerMaxHeadAge, 120ms);
  EXPECT_EQ(webrtc::kWebRtcPacerMaxQueuedPackets, 8192u);
  EXPECT_FALSE(webrtc::is_pacer_backlog_exceeded(webrtc::kWebRtcPacerMaxQueuedPackets, 1ms));
  EXPECT_TRUE(webrtc::is_pacer_backlog_exceeded(webrtc::kWebRtcPacerMaxQueuedPackets + 1u, 1ms));
}

TEST(WebRtcTransportTest, IdrRecoveryGateRetriesThrottledAndStalledRequestsWithoutDeadlock) {
  webrtc::idr_recovery_gate_t gate(500ms);
  const auto t0 = std::chrono::steady_clock::time_point {} + 10s;

  // Normal P-frame passes straight through.
  const auto a0 = gate.evaluate(false, false, t0);
  EXPECT_TRUE(a0.admit);
  EXPECT_FALSE(a0.log_backlog_drop);
  EXPECT_FALSE(a0.dispatch_idr);

  // Backlog drop latches dropping_until_idr_ and requests an IDR (logging once).
  const auto a1 = gate.evaluate(false, true, t0 + 7ms);
  EXPECT_FALSE(a1.admit);
  EXPECT_TRUE(a1.log_backlog_drop);
  EXPECT_TRUE(a1.dispatch_idr);
  EXPECT_TRUE(gate.dropping_until_idr());
  EXPECT_TRUE(gate.idr_request_pending());

  // Simulate request_idr_throttled() rejecting the dispatch inside the 300ms cooldown window.
  gate.on_idr_dispatch_result(false, t0 + 7ms);
  EXPECT_TRUE(gate.idr_request_pending());

  // Subsequent P-frames keep retrying dispatch silently (without re-logging backlog drop).
  const auto a2 = gate.evaluate(false, false, t0 + 14ms);
  EXPECT_FALSE(a2.admit);
  EXPECT_FALSE(a2.log_backlog_drop);
  EXPECT_TRUE(a2.dispatch_idr);
  gate.on_idr_dispatch_result(false, t0 + 14ms);
  EXPECT_TRUE(gate.idr_request_pending());

  // Once the throttle window expires and dispatch succeeds, subsequent P-frames wait quietly.
  const auto a3 = gate.evaluate(false, false, t0 + 310ms);
  EXPECT_FALSE(a3.admit);
  EXPECT_FALSE(a3.log_backlog_drop);
  EXPECT_TRUE(a3.dispatch_idr);
  gate.on_idr_dispatch_result(true, t0 + 310ms);
  EXPECT_FALSE(gate.idr_request_pending());

  const auto a4 = gate.evaluate(false, false, t0 + 400ms);
  EXPECT_FALSE(a4.admit);
  EXPECT_FALSE(a4.log_backlog_drop);
  EXPECT_FALSE(a4.dispatch_idr);

  // If the in-flight IDR never arrives within retry_interval_ (500ms), retry automatically.
  const auto a5 = gate.evaluate(false, false, t0 + 810ms);
  EXPECT_FALSE(a5.admit);
  EXPECT_FALSE(a5.log_backlog_drop);
  EXPECT_TRUE(a5.dispatch_idr);
  gate.on_idr_dispatch_result(true, t0 + 810ms);
  EXPECT_FALSE(gate.idr_request_pending());

  // Arrival of the IDR clears both dropping_until_idr_ and pending state.
  const auto a6 = gate.evaluate(true, false, t0 + 820ms);
  EXPECT_TRUE(a6.admit);
  EXPECT_FALSE(a6.log_backlog_drop);
  EXPECT_FALSE(a6.dispatch_idr);
  EXPECT_FALSE(gate.dropping_until_idr());
  EXPECT_FALSE(gate.idr_request_pending());

  // Late failed dispatch notification after IDR arrival must not re-arm pending state.
  gate.on_idr_dispatch_result(false, t0 + 821ms);
  EXPECT_FALSE(gate.dropping_until_idr());
  EXPECT_FALSE(gate.idr_request_pending());
}

TEST(WebRtcTransportTest, Rfc4588RtxEncapsulationAndCooldown) {
  const std::vector<std::uint8_t> payload {0xDE, 0xAD, 0xBE, 0xEF, 0x42};
  auto orig = make_rtp_packet(96, true, 0x1234, 0xAABBCCDDu, 0x11223344u, payload);

  // Add abs-send-time extension first to verify RTX preserves RTP header extensions before OSN.
  ASSERT_TRUE(webrtc::stamp_abs_send_time_extension(orig, 3, 0x00345678u));
  ASSERT_EQ(orig.size(), 12u + 8u + payload.size());

  auto rtx_opt = webrtc::rtx_cache_t::encapsulate_rfc4588(orig, 97, 0x55667788u, 0x99AA);
  ASSERT_TRUE(rtx_opt.has_value());
  const auto &rtx = *rtx_opt;
  ASSERT_EQ(rtx.size(), orig.size() + 2u);

  // Marker bit preserved, PT = 97, seq = 0x99AA, SSRC = 0x55667788.
  EXPECT_EQ(std::to_integer<std::uint8_t>(rtx[1]), 0x80u | 97u);
  EXPECT_EQ(read_u16_be(rtx, 2), 0x99AAu);
  EXPECT_EQ(read_u32_be(rtx, 8), 0x55667788u);

  // 2-byte big-endian OSN immediately follows the 12-byte RTP header + 8-byte extension block.
  EXPECT_EQ(read_u16_be(rtx, 20), 0x1234u);
  for (std::size_t i = 0; i < payload.size(); ++i) {
    EXPECT_EQ(std::to_integer<std::uint8_t>(rtx[22 + i]), payload[i]);
  }

  // Test cache cooldown (30ms) and cache miss detection.
  webrtc::rtx_cache_t cache(64, 30ms);
  const auto t0 = std::chrono::steady_clock::time_point {} + 1s;
  cache.store(0x1234, orig, t0);

  std::uint16_t rtx_seq = 500;
  bool missed = false;
  auto first = cache.build_rtx(0x1234, 97, 0x55667788u, rtx_seq, true, missed, t0 + 5ms);
  ASSERT_TRUE(first.has_value());
  EXPECT_FALSE(missed);
  EXPECT_EQ(rtx_seq, 501u);
  EXPECT_EQ(read_u16_be(*first, 2), 500u);
  EXPECT_EQ(read_u16_be(*first, 20), 0x1234u);

  // Within 30ms cooldown -> suppressed, not a cache miss.
  auto throttled = cache.build_rtx(0x1234, 97, 0x55667788u, rtx_seq, true, missed, t0 + 20ms);
  EXPECT_FALSE(throttled.has_value());
  EXPECT_FALSE(missed);
  EXPECT_EQ(rtx_seq, 501u);

  // After 30ms cooldown -> retransmitted with next RTX seq.
  auto second = cache.build_rtx(0x1234, 97, 0x55667788u, rtx_seq, true, missed, t0 + 36ms);
  ASSERT_TRUE(second.has_value());
  EXPECT_FALSE(missed);
  EXPECT_EQ(rtx_seq, 502u);
  EXPECT_EQ(read_u16_be(*second, 2), 501u);

  // Missing sequence -> cache miss.
  auto missing = cache.build_rtx(0x4321, 97, 0x55667788u, rtx_seq, true, missed, t0 + 40ms);
  EXPECT_FALSE(missing.has_value());
  EXPECT_TRUE(missed);
}

TEST(WebRtcTransportTest, AbsSendTimeStampsAndUpdatesInPlace) {
  auto pkt = make_rtp_packet(96, false, 1, 90000, 0x12345678u, {0x01, 0x02});
  ASSERT_TRUE(webrtc::stamp_abs_send_time_extension(pkt, 4, 0x00112233u));
  ASSERT_EQ(pkt.size(), 12u + 8u + 2u);
  EXPECT_EQ(std::to_integer<std::uint8_t>(pkt[0]) & 0x10u, 0x10u);
  EXPECT_EQ(read_u16_be(pkt, 12), 0xBEDEu);
  EXPECT_EQ(read_u16_be(pkt, 14), 1u);
  EXPECT_EQ(std::to_integer<std::uint8_t>(pkt[16]), (4u << 4) | 2u);
  EXPECT_EQ(std::to_integer<std::uint8_t>(pkt[17]), 0x11u);
  EXPECT_EQ(std::to_integer<std::uint8_t>(pkt[18]), 0x22u);
  EXPECT_EQ(std::to_integer<std::uint8_t>(pkt[19]), 0x33u);

  // Updating in-place must not change packet size or payload.
  ASSERT_TRUE(webrtc::stamp_abs_send_time_extension(pkt, 4, 0x00AABBCCu));
  ASSERT_EQ(pkt.size(), 22u);
  EXPECT_EQ(std::to_integer<std::uint8_t>(pkt[17]), 0xAAu);
  EXPECT_EQ(std::to_integer<std::uint8_t>(pkt[18]), 0xBBu);
  EXPECT_EQ(std::to_integer<std::uint8_t>(pkt[19]), 0xCCu);
  EXPECT_EQ(std::to_integer<std::uint8_t>(pkt[20]), 0x01u);
  EXPECT_EQ(std::to_integer<std::uint8_t>(pkt[21]), 0x02u);
}

TEST(WebRtcTransportTest, AbrFollowsFoundationPacketLossPolicyNotRttJitter) {
  const std::string client = "test-webrtc-loss-abr-client";
  abr::cleanup(client);

  abr::config_t cfg;
  cfg.enabled = true;
  cfg.min_bitrate_kbps = 2000;
  cfg.max_bitrate_kbps = 40000;
  cfg.mode = abr::mode_e::balanced;
  abr::enable(client, cfg, 30000, 50000);

  const auto t0 = std::chrono::steady_clock::time_point {} + 10s;

  // Wireless RTT spikes with 0% loss must NOT trigger false bitrate drops.
  EXPECT_EQ(abr::process_feedback(client, {.packet_loss = 0.0, .rtt_ms = 10.0}, t0).new_bitrate_kbps, 0);
  EXPECT_EQ(abr::process_feedback(client, {.packet_loss = 0.0, .rtt_ms = 60.0}, t0 + 3s).new_bitrate_kbps, 0);
  EXPECT_EQ(abr::process_feedback(client, {.packet_loss = 0.0, .rtt_ms = 120.0}, t0 + 6s).new_bitrate_kbps, 0);

  // Moderate packet loss (>2%) drops by 10% -> 27000 Kbps.
  const auto mod = abr::process_feedback(client, {.packet_loss = 3.0, .rtt_ms = 25.0}, t0 + 9s);
  EXPECT_EQ(mod.new_bitrate_kbps, 27000);
  EXPECT_EQ(mod.reason, "fallback: moderate_drop");

  // Emergency packet loss (>5%) drops immediately by 30% -> 18900 Kbps.
  const auto emerg = abr::process_feedback(client, {.packet_loss = 6.0, .rtt_ms = 25.0}, t0 + 10s);
  EXPECT_EQ(emerg.new_bitrate_kbps, 18900);
  EXPECT_EQ(emerg.reason, "fallback: emergency_drop");

  abr::cleanup(client);
}

TEST(WebRtcTransportTest, CreateSessionHandlesSparseExtmapOfferWithoutThrowing) {
  webrtc::offer_request_t req {};
  req.sdp =
    "v=0\r\n"
    "o=- 987654 2 IN IP4 127.0.0.1\r\n"
    "s=-\r\n"
    "t=0 0\r\n"
    "m=video 9 UDP/TLS/RTP/SAVPF 120\r\n"
    "c=IN IP4 0.0.0.0\r\n"
    "a=mid:0\r\n"
    "a=recvonly\r\n"
    "a=extmap:2 http://www.webrtc.org/experiments/rtp-hdrext/abs-send-time\r\n"
    "a=extmap:5 http://www.webrtc.org/experiments/rtp-hdrext/playout-delay\r\n"
    "a=rtpmap:120 VP8/90000\r\n";
  // Must NOT throw std::invalid_argument("extmap not found"); must return clean 400.
  const auto resp = webrtc::create_session(req);
  EXPECT_FALSE(resp.ok);
  EXPECT_EQ(resp.status_code, 400);
  EXPECT_NE(resp.error.find("No compatible video codec"), std::string::npos);
}

TEST(WebRtcTransportTest, SameOriginValidation) {
  EXPECT_TRUE(webrtc::is_same_origin("https://localhost:47990", "localhost:47990"));
  EXPECT_TRUE(webrtc::is_same_origin("HTTPS://MyHost.Example:47990", "myhost.example:47990"));
  EXPECT_TRUE(webrtc::is_same_origin("https://192.168.1.10:47990", "192.168.1.10:47990"));
  EXPECT_TRUE(webrtc::is_same_origin("https://[::1]:47990", "[::1]:47990"));
  EXPECT_TRUE(webrtc::is_same_origin("https://lumen.example", "lumen.example:443"));
  EXPECT_TRUE(webrtc::is_same_origin("https://lumen.example:443", "lumen.example"));

  EXPECT_FALSE(webrtc::is_same_origin("http://localhost:47990", "localhost:47990"));
  EXPECT_FALSE(webrtc::is_same_origin("https://localhost:47991", "localhost:47990"));
  EXPECT_FALSE(webrtc::is_same_origin("https://evil.example:47990", "localhost:47990"));
  EXPECT_FALSE(webrtc::is_same_origin("https://evil.example@localhost:47990", "localhost:47990"));
  EXPECT_FALSE(webrtc::is_same_origin("https://localhost:47990/play", "localhost:47990"));
  EXPECT_FALSE(webrtc::is_same_origin("null", "localhost:47990"));
  EXPECT_FALSE(webrtc::is_same_origin("", "localhost:47990"));
  EXPECT_FALSE(webrtc::is_same_origin("https://localhost:47990", ""));
}

TEST(WebRtcTransportTest, ParsePortRangeValidAndInvalid) {
  const auto r1 = webrtc::parse_port_range("48100-48120");
  ASSERT_TRUE(r1.has_value());
  EXPECT_EQ(r1->begin, 48100);
  EXPECT_EQ(r1->end, 48120);

  const auto r2 = webrtc::parse_port_range(" 48150 ");
  ASSERT_TRUE(r2.has_value());
  EXPECT_EQ(r2->begin, 48150);
  EXPECT_EQ(r2->end, 48150);

  EXPECT_FALSE(webrtc::parse_port_range("").has_value());
  EXPECT_FALSE(webrtc::parse_port_range("80-443").has_value());
  EXPECT_FALSE(webrtc::parse_port_range("48120-48100").has_value());
  EXPECT_FALSE(webrtc::parse_port_range("48100-70000").has_value());
  EXPECT_FALSE(webrtc::parse_port_range("48100-48110-48120").has_value());
  EXPECT_FALSE(webrtc::parse_port_range("abc-def").has_value());
}

TEST(WebRtcTransportTest, GenerateTurnRestCredentialsDeterministicHmacSha1) {
  const auto [user1, cred1] = webrtc::generate_turn_rest_credentials("my-shared-secret", 1700000000, 3600, "lumen");
  EXPECT_EQ(user1, "1700003600:lumen");
  EXPECT_EQ(cred1.size(), 28u);  // Base64 of 20-byte SHA-1 digest
  // Known-answer RFC 2104 HMAC-SHA1("my-shared-secret", "1700003600:lumen")
  EXPECT_EQ(cred1, "QpnxArA9gwUccwY8NgU8kWBSJho=");

  const auto [user2, cred2] = webrtc::generate_turn_rest_credentials("my-shared-secret", 1700000000, 3600, "lumen");
  EXPECT_EQ(user1, user2);
  EXPECT_EQ(cred1, cred2);

  const auto [user3, cred3] = webrtc::generate_turn_rest_credentials("different-secret", 1700000000, 3600, "lumen");
  EXPECT_EQ(user1, user3);
  EXPECT_NE(cred1, cred3);

  const auto [empty_u, empty_c] = webrtc::generate_turn_rest_credentials("", 1700000000);
  EXPECT_TRUE(empty_u.empty());
  EXPECT_TRUE(empty_c.empty());
}

TEST(WebRtcTransportTest, ResolveIceServersSupportsStaticInlineAndEphemeralSecret) {
  const std::string spec =
    "stun:stun.example.com:3478, "
    "turn:inlineuser:inlinepass@turn.example.com:3478?transport=udp; "
    "turns:turn.example.com:443?transport=tcp "
    "invalid://ignored.example";

  // Without shared secret: inline creds win over static fallback, clean URLs emitted.
  const auto static_list = webrtc::resolve_ice_servers(spec, "staticu", "staticp", "", 1700000000);
  ASSERT_EQ(static_list.size(), 3u);
  EXPECT_EQ(static_list[0].url, "stun:stun.example.com:3478");
  EXPECT_FALSE(static_list[0].is_turn);
  EXPECT_TRUE(static_list[0].username.empty());

  EXPECT_EQ(static_list[1].url, "turn:turn.example.com:3478?transport=udp");
  EXPECT_TRUE(static_list[1].is_turn);
  EXPECT_EQ(static_list[1].username, "inlineuser");
  EXPECT_EQ(static_list[1].credential, "inlinepass");

  EXPECT_EQ(static_list[2].url, "turns:turn.example.com:443?transport=tcp");
  EXPECT_TRUE(static_list[2].is_turn);
  EXPECT_EQ(static_list[2].username, "staticu");
  EXPECT_EQ(static_list[2].credential, "staticp");

  // With Coturn shared secret: all TURN entries receive ephemeral time-limited credentials.
  const auto secret_list = webrtc::resolve_ice_servers(spec, "staticu", "staticp", "coturn-secret", 1700000000);
  ASSERT_EQ(secret_list.size(), 3u);
  EXPECT_TRUE(secret_list[0].username.empty());
  EXPECT_EQ(secret_list[1].username, "1700003600:lumen");
  EXPECT_EQ(secret_list[2].username, "1700003600:lumen");
  EXPECT_EQ(secret_list[1].credential, secret_list[2].credential);
  EXPECT_EQ(secret_list[1].credential.size(), 28u);
}

TEST(WebRtcTransportTest, ParseRtcpRembBpsDecodesStandardPacketAndValidatesSsrc) {
  auto make_remb = [](std::uint8_t exp, std::uint32_t mantissa, std::uint32_t target_ssrc) {
    std::vector<std::byte> pkt(24, std::byte {0});
    pkt[0] = static_cast<std::byte>(0x80u | 15u);  // V=2, FMT=15
    pkt[1] = static_cast<std::byte>(206u);  // PT=206 (PSFB)
    pkt[2] = static_cast<std::byte>(0x00u);
    pkt[3] = static_cast<std::byte>(5u);  // length = 5 (24 bytes)
    // Unique ID "REMB"
    pkt[12] = static_cast<std::byte>('R');
    pkt[13] = static_cast<std::byte>('E');
    pkt[14] = static_cast<std::byte>('M');
    pkt[15] = static_cast<std::byte>('B');
    pkt[16] = static_cast<std::byte>(1u);  // num_ssrc = 1
    pkt[17] = static_cast<std::byte>(((exp & 0x3Fu) << 2) | ((mantissa >> 16) & 0x03u));
    pkt[18] = static_cast<std::byte>((mantissa >> 8) & 0xFFu);
    pkt[19] = static_cast<std::byte>(mantissa & 0xFFu);
    pkt[20] = static_cast<std::byte>((target_ssrc >> 24) & 0xFFu);
    pkt[21] = static_cast<std::byte>((target_ssrc >> 16) & 0xFFu);
    pkt[22] = static_cast<std::byte>((target_ssrc >> 8) & 0xFFu);
    pkt[23] = static_cast<std::byte>(target_ssrc & 0xFFu);
    return pkt;
  };

  // 10,000,000 bps = 156250 * 2^6
  const auto pkt = make_remb(6, 156250, 0x11223344u);
  const auto matched = webrtc::parse_rtcp_remb_bps(pkt.data(), pkt.size(), 0x11223344u);
  ASSERT_TRUE(matched.has_value());
  EXPECT_EQ(*matched, 10'000'000ULL);

  // SSRC mismatch is rejected.
  EXPECT_FALSE(webrtc::parse_rtcp_remb_bps(pkt.data(), pkt.size(), 0x55667788u).has_value());

  // Wildcard SSRC (0) accepts any SSRC list.
  const auto wildcard = webrtc::parse_rtcp_remb_bps(pkt.data(), pkt.size(), 0u);
  ASSERT_TRUE(wildcard.has_value());
  EXPECT_EQ(*wildcard, 10'000'000ULL);

  // Truncated or corrupted magic is rejected.
  EXPECT_FALSE(webrtc::parse_rtcp_remb_bps(pkt.data(), 19, 0u).has_value());
  auto bad_magic = pkt;
  bad_magic[12] = static_cast<std::byte>('X');
  EXPECT_FALSE(webrtc::parse_rtcp_remb_bps(bad_magic.data(), bad_magic.size(), 0u).has_value());

  // Extreme exponent is safely clamped without UB.
  const auto huge = make_remb(60, 1000, 0x11223344u);
  const auto clamped = webrtc::parse_rtcp_remb_bps(huge.data(), huge.size(), 0x11223344u);
  ASSERT_TRUE(clamped.has_value());
  EXPECT_EQ(*clamped, 10'000'000'000ULL);
}

TEST(WebRtcTransportTest, AudioRtpClockPreservesCadenceAndResyncsAfterSilenceGap) {
  const auto t0 = std::chrono::steady_clock::now();
  webrtc::audio_rtp_clock_t clock(1000u, 100ms);

  // First packet marks start of initial talkspurt (RFC 3550 M=1).
  const auto f0 = clock.next(10, t0);
  EXPECT_EQ(f0.timestamp, 1000u);
  EXPECT_TRUE(f0.marker);

  // Continuous 10ms packets advance strictly by 480 samples despite small scheduling jitter.
  const auto f1 = clock.next(10, t0 + 12ms);
  EXPECT_EQ(f1.timestamp, 1480u);
  EXPECT_FALSE(f1.marker);

  const auto f2 = clock.next(10, t0 + 19ms);
  EXPECT_EQ(f2.timestamp, 1960u);
  EXPECT_FALSE(f2.marker);

  // After a 10-second silence-suppression gap, RTP timestamp jumps by 480,000 samples with M=1.
  const auto f3 = clock.next(10, t0 + 19ms + 10000ms);
  EXPECT_EQ(f3.timestamp, 1960u + 480000u);
  EXPECT_TRUE(f3.marker);

  // Subsequent active packets resume clean 480-sample cadence with M=0.
  const auto f4 = clock.next(10, t0 + 19ms + 10010ms);
  EXPECT_EQ(f4.timestamp, 1960u + 480480u);
  EXPECT_FALSE(f4.marker);

  // Verify unsigned 32-bit wraparound across a silence gap.
  webrtc::audio_rtp_clock_t wrap_clock(0xFFFFFF00u, 100ms);
  const auto w0 = wrap_clock.next(10, t0);
  EXPECT_EQ(w0.timestamp, 0xFFFFFF00u);
  EXPECT_TRUE(w0.marker);

  const auto w1 = wrap_clock.next(10, t0 + 1000ms);
  EXPECT_EQ(w1.timestamp, static_cast<std::uint32_t>(0xFFFFFF00u + 48000u));
  EXPECT_TRUE(w1.marker);

  // 40ms packet duration scales gap threshold to 120ms so 110ms jitter stays continuous without M=1.
  webrtc::audio_rtp_clock_t clock40(5000u, 100ms);
  const auto p0 = clock40.next(40, t0);
  EXPECT_EQ(p0.timestamp, 5000u);
  EXPECT_TRUE(p0.marker);

  const auto p1 = clock40.next(40, t0 + 110ms);
  EXPECT_EQ(p1.timestamp, 5000u + 1920u);
  EXPECT_FALSE(p1.marker);

  const auto p2 = clock40.next(40, t0 + 110ms + 400ms);
  EXPECT_EQ(p2.timestamp, 5000u + 1920u + 19200u);
  EXPECT_TRUE(p2.marker);
}

TEST(WebRtcTransportTest, NormalizeAudioSettingsClampsAndSnapsValues) {
  const auto def = webrtc::normalize_audio_settings(0, 0, true, true);
  EXPECT_EQ(def.bitrate_kbps, 64);
  EXPECT_EQ(def.packet_duration_ms, 20);
  EXPECT_TRUE(def.vbr);
  EXPECT_TRUE(def.silence_suppression);

  const auto low = webrtc::normalize_audio_settings(8, 5, false, false);
  EXPECT_EQ(low.bitrate_kbps, 24);
  EXPECT_EQ(low.packet_duration_ms, 10);
  EXPECT_FALSE(low.vbr);
  EXPECT_FALSE(low.silence_suppression);

  // 40ms frames cap bitrate to 128 kbps to stay MTU-friendly under VBR + SRTP.
  const auto high40 = webrtc::normalize_audio_settings(512, 60, true, false);
  EXPECT_EQ(high40.bitrate_kbps, 128);
  EXPECT_EQ(high40.packet_duration_ms, 40);
  EXPECT_TRUE(high40.vbr);
  EXPECT_FALSE(high40.silence_suppression);

  const auto high20 = webrtc::normalize_audio_settings(512, 20, true, false);
  EXPECT_EQ(high20.bitrate_kbps, 192);
  EXPECT_EQ(high20.packet_duration_ms, 20);
  EXPECT_TRUE(high20.vbr);
  EXPECT_FALSE(high20.silence_suppression);

  const auto mid = webrtc::normalize_audio_settings(96, 15, false, true);
  EXPECT_EQ(mid.bitrate_kbps, 96);
  EXPECT_EQ(mid.packet_duration_ms, 20);
}

TEST(WebRtcTransportTest, RtxCacheEvictsOldestSlotAndHandlesWraparound) {
  webrtc::rtx_cache_t cache(4, 30ms);
  const auto t0 = std::chrono::steady_clock::time_point {} + 10s;
  const std::vector<std::uint16_t> seqs {65534, 65535, 0, 1};
  for (std::uint16_t s : seqs) {
    cache.store(s, make_rtp_packet(96, false, s, 90000u + s, 0x11223344u, {static_cast<std::uint8_t>(s & 0xFFu)}), t0);
  }

  std::uint16_t rtx_seq = 100;
  bool missed = false;
  for (std::uint16_t s : seqs) {
    auto pkt = cache.build_rtx(s, 97, 0x55667788u, rtx_seq, true, missed, t0 + 1ms);
    ASSERT_TRUE(pkt.has_value());
    EXPECT_FALSE(missed);
    EXPECT_EQ(read_u16_be(*pkt, 12), s);
  }

  // Storing seq 2 overwrites slot (2 % 4 == 2), evicting seq 65534 (65534 % 4 == 2).
  cache.store(2, make_rtp_packet(96, true, 2, 90002u, 0x11223344u, {0xAA, 0xBB}), t0 + 2ms);

  auto evicted = cache.build_rtx(65534, 97, 0x55667788u, rtx_seq, true, missed, t0 + 50ms);
  EXPECT_FALSE(evicted.has_value());
  EXPECT_TRUE(missed);

  auto fresh = cache.build_rtx(2, 97, 0x55667788u, rtx_seq, true, missed, t0 + 50ms);
  ASSERT_TRUE(fresh.has_value());
  EXPECT_FALSE(missed);
  EXPECT_EQ(read_u16_be(*fresh, 12), 2u);
}

TEST(WebRtcTransportTest, InspectOfferSdpLeavesOpusPtNegativeWhenMissing) {
  const std::string no_opus_sdp =
    "v=0\r\n"
    "o=- 123456 2 IN IP4 127.0.0.1\r\n"
    "s=-\r\n"
    "t=0 0\r\n"
    "m=video 9 UDP/TLS/RTP/SAVPF 96\r\n"
    "c=IN IP4 0.0.0.0\r\n"
    "a=mid:0\r\n"
    "a=recvonly\r\n"
    "a=rtpmap:96 H264/90000\r\n"
    "a=fmtp:96 level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=42e01f\r\n"
    "m=audio 9 UDP/TLS/RTP/SAVPF 0 9\r\n"
    "c=IN IP4 0.0.0.0\r\n"
    "a=mid:1\r\n"
    "a=recvonly\r\n"
    "a=rtpmap:0 PCMU/8000\r\n"
    "a=rtpmap:9 G722/8000\r\n";

  const auto r1 = webrtc::inspect_offer_sdp(no_opus_sdp);
  EXPECT_TRUE(r1.valid);
  EXPECT_TRUE(r1.has_video);
  EXPECT_EQ(r1.h264_pt, 96);
  EXPECT_TRUE(r1.has_audio);
  EXPECT_EQ(r1.opus_pt, -1);

  const std::string with_opus_sdp =
    "v=0\r\n"
    "o=- 123456 2 IN IP4 127.0.0.1\r\n"
    "s=-\r\n"
    "t=0 0\r\n"
    "m=video 9 UDP/TLS/RTP/SAVPF 96\r\n"
    "c=IN IP4 0.0.0.0\r\n"
    "a=mid:0\r\n"
    "a=recvonly\r\n"
    "a=rtpmap:96 H264/90000\r\n"
    "m=audio 9 UDP/TLS/RTP/SAVPF 109\r\n"
    "c=IN IP4 0.0.0.0\r\n"
    "a=mid:1\r\n"
    "a=recvonly\r\n"
    "a=rtpmap:109 opus/48000/2\r\n";

  const auto r2 = webrtc::inspect_offer_sdp(with_opus_sdp);
  EXPECT_TRUE(r2.valid);
  EXPECT_TRUE(r2.has_audio);
  EXPECT_EQ(r2.opus_pt, 109);
}

TEST(WebRtcTransportTest, ParseControlStatsJsonToleratesNullAndWrongTypes) {
  const std::string payload =
    R"({"type":"stats","rttMs":null,"lossPct":"bad","jitterMs":1.5,"decodeMs":null,)"
    R"("jitterBufferMs":4.2,"framesDropped":null,"freezeCount":"3","fps":60.0,)"
    R"("bitrateMbps":12.5,"videoWidth":1920,"videoHeight":"1080","renderWidth":1920,)"
    R"("renderHeight":1080,"dpr":null,"iceRoute":123})";

  const auto parsed = webrtc::parse_control_stats_json(payload);
  ASSERT_TRUE(parsed.has_value());
  EXPECT_DOUBLE_EQ(parsed->rtt_ms, 0.0);
  EXPECT_DOUBLE_EQ(parsed->loss_pct, 0.0);
  EXPECT_DOUBLE_EQ(parsed->jitter_ms, 1.5);
  EXPECT_DOUBLE_EQ(parsed->decode_ms, 0.0);
  EXPECT_DOUBLE_EQ(parsed->jitter_buffer_ms, 4.2);
  EXPECT_EQ(parsed->frames_dropped, 0);
  EXPECT_EQ(parsed->freeze_count, 0);
  EXPECT_DOUBLE_EQ(parsed->fps, 60.0);
  EXPECT_DOUBLE_EQ(parsed->rx_mbps, 12.5);
  EXPECT_EQ(parsed->video_width, 1920);
  EXPECT_EQ(parsed->video_height, 0);
  EXPECT_EQ(parsed->render_width, 1920);
  EXPECT_EQ(parsed->render_height, 1080);
  EXPECT_DOUBLE_EQ(parsed->dpr, 1.0);
  EXPECT_TRUE(parsed->ice_route.empty());

  EXPECT_FALSE(webrtc::parse_control_stats_json("{broken").has_value());
  EXPECT_FALSE(webrtc::parse_control_stats_json("[1,2,3]").has_value());
  EXPECT_FALSE(webrtc::parse_control_stats_json("").has_value());
}

TEST(WebRtcTransportTest, VirtualDisplayScaleOverridesThreadSafeAccess) {
  const std::string key = "webrtc-scale-concurrency-test";
  config::erase_virtual_display_scale_override(key);

  std::thread writer([&]() {
    for (int i = 0; i < 200; ++i) {
      config::set_virtual_display_scale_override(key, (i % 2 == 0) ? 1.5 : 2.0);
      config::erase_virtual_display_scale_override(key);
    }
    config::set_virtual_display_scale_override(key, 1.75);
  });
  std::thread reader([&]() {
    for (int i = 0; i < 200; ++i) {
      const double v = config::virtual_display_scale_for_client(key);
      EXPECT_GE(v, 1.0);
      EXPECT_LE(v, 2.0);
    }
  });
  writer.join();
  reader.join();

  EXPECT_DOUBLE_EQ(config::virtual_display_scale_for_client(key), 1.75);
  config::erase_virtual_display_scale_override(key);
}

TEST(WebRtcTransportTest, HostCursorOverrideRestoresBaselineAndRespectsMultiSession) {
  webrtc::host_cursor_override_t mgr;

  // Baseline host cursor is ON (true). Session A switches to local cursor (hides host cursor).
  EXPECT_FALSE(mgr.set_session_pref("s1", webrtc::session_cursor_pref_e::hide, true));
  EXPECT_EQ(mgr.active_override_count(), 1u);

  // Session B joins in remote cursor mode: host cursor must become visible so B is not blinded.
  EXPECT_TRUE(mgr.set_session_pref("s2", webrtc::session_cursor_pref_e::show, false));
  EXPECT_EQ(mgr.active_override_count(), 2u);

  // Session B leaves: Session A is still hiding host cursor -> effective returns to false.
  const auto after_b = mgr.clear_session("s2", true);
  ASSERT_TRUE(after_b.has_value());
  EXPECT_FALSE(*after_b);
  EXPECT_EQ(mgr.active_override_count(), 1u);

  // Session A leaves: all WebRTC overrides cleared -> baseline (true) is restored for Moonlight.
  const auto after_a = mgr.clear_session("s1", false);
  ASSERT_TRUE(after_a.has_value());
  EXPECT_TRUE(*after_a);
  EXPECT_EQ(mgr.active_override_count(), 0u);

  // Clearing an unknown session is a no-op.
  EXPECT_FALSE(mgr.clear_session("unknown", true).has_value());

  // Preserves false baseline as well if host config originally had cursor disabled.
  EXPECT_TRUE(mgr.set_session_pref("s3", webrtc::session_cursor_pref_e::show, false));
  const auto after_s3 = mgr.clear_session("s3", true);
  ASSERT_TRUE(after_s3.has_value());
  EXPECT_FALSE(*after_s3);
}

TEST(WebRtcTransportTest, BuildResolutionLadderPreservesAspectAndFloor) {
  const auto uhd = webrtc::build_resolution_ladder(3840, 2160);
  ASSERT_EQ(uhd.size(), 5u);
  EXPECT_EQ(uhd[0], (webrtc::resolution_step_t {3840, 2160}));
  EXPECT_EQ(uhd[1], (webrtc::resolution_step_t {2560, 1440}));
  EXPECT_EQ(uhd[2], (webrtc::resolution_step_t {1920, 1080}));
  EXPECT_EQ(uhd[3], (webrtc::resolution_step_t {1600, 900}));
  EXPECT_EQ(uhd[4], (webrtc::resolution_step_t {1280, 720}));

  // 16:10 laptop/monitor preserves 16:10 aspect ratio down to 720p short edge
  const auto qhd1610 = webrtc::build_resolution_ladder(2560, 1600);
  ASSERT_GE(qhd1610.size(), 3u);
  EXPECT_EQ(qhd1610.front(), (webrtc::resolution_step_t {2560, 1600}));
  EXPECT_EQ(qhd1610.back(), (webrtc::resolution_step_t {1152, 720}));

  // Portrait mobile screen scales by short edge cleanly
  const auto portrait = webrtc::build_resolution_ladder(1080, 1920);
  ASSERT_EQ(portrait.size(), 3u);
  EXPECT_EQ(portrait[0], (webrtc::resolution_step_t {1080, 1920}));
  EXPECT_EQ(portrait[1], (webrtc::resolution_step_t {900, 1600}));
  EXPECT_EQ(portrait[2], (webrtc::resolution_step_t {720, 1280}));

  // 720p base stays single step (does not downscale below legible text floor)
  const auto hd = webrtc::build_resolution_ladder(1280, 720);
  ASSERT_EQ(hd.size(), 1u);
}

TEST(WebRtcTransportTest, AdaptiveResolutionDownscalesOnStarvationAndRecoversWithHysteresis) {
  using namespace std::chrono_literals;
  webrtc::adaptive_resolution_controller_t ctrl(2560, 1440, 3000ms, 10000ms, 5000ms);
  const auto t0 = std::chrono::steady_clock::now();

  // Normal mobile/VPN jitter (30ms) with plenty of bitrate must NOT trigger downscale.
  for (int sec = 0; sec <= 5; ++sec) {
    const auto d = ctrl.evaluate(
      webrtc::adaptive_resolution_sample_t {
        .current_bitrate_kbps = 12000,
        .configured_bitrate_kbps = 20000,
        .packet_loss_pct = 0.5,
        .jitter_ms = 30.0,
        .fps = 60.0,
        .target_fps = 60,
        .is_hevc = true,
      },
      t0 + std::chrono::seconds(sec)
    );
    EXPECT_FALSE(d.changed);
    EXPECT_FALSE(ctrl.is_scaled());
  }

  // Sustained low bitrate (2.5 Mbps for 1440p HEVC) for >= 3s triggers downscale to 1080p.
  webrtc::adaptive_resolution_decision_t down {};
  for (int sec = 6; sec <= 10; ++sec) {
    down = ctrl.evaluate(
      webrtc::adaptive_resolution_sample_t {
        .current_bitrate_kbps = 2500,
        .configured_bitrate_kbps = 20000,
        .packet_loss_pct = 1.0,
        .jitter_ms = 20.0,
        .fps = 58.0,
        .target_fps = 60,
        .is_hevc = true,
      },
      t0 + std::chrono::seconds(sec)
    );
    if (down.changed) {
      break;
    }
  }
  ASSERT_TRUE(down.changed);
  EXPECT_TRUE(down.scaled);
  EXPECT_EQ(down.width, 1920);
  EXPECT_EQ(down.height, 1080);
  EXPECT_EQ(down.base_width, 2560);
  EXPECT_EQ(down.base_height, 1440);

  // Bitrate hovering right at 1440p floor (4.5 Mbps) must NOT bounce back up due to 45% hysteresis.
  for (int sec = 15; sec <= 30; ++sec) {
    const auto stay = ctrl.evaluate(
      webrtc::adaptive_resolution_sample_t {
        .current_bitrate_kbps = 4500,
        .configured_bitrate_kbps = 20000,
        .packet_loss_pct = 0.0,
        .jitter_ms = 15.0,
        .fps = 60.0,
        .target_fps = 60,
        .is_hevc = true,
      },
      t0 + std::chrono::seconds(sec)
    );
    EXPECT_FALSE(stay.changed);
  }
  EXPECT_TRUE(ctrl.is_scaled());

  // Idle screen (0 fps) with high bitrate must NOT upscale prematurely.
  for (int sec = 31; sec <= 45; ++sec) {
    const auto idle = ctrl.evaluate(
      webrtc::adaptive_resolution_sample_t {
        .current_bitrate_kbps = 18000,
        .configured_bitrate_kbps = 20000,
        .packet_loss_pct = 0.0,
        .jitter_ms = 10.0,
        .fps = 1.0,
        .target_fps = 60,
        .is_hevc = true,
      },
      t0 + std::chrono::seconds(sec)
    );
    EXPECT_FALSE(idle.changed);
  }

  // Active clean stream with ample bandwidth (>= 1.45x 1440p floor) for >= 10s recovers to 2560x1440.
  webrtc::adaptive_resolution_decision_t up {};
  for (int sec = 46; sec <= 60; ++sec) {
    up = ctrl.evaluate(
      webrtc::adaptive_resolution_sample_t {
        .current_bitrate_kbps = 12000,
        .configured_bitrate_kbps = 20000,
        .packet_loss_pct = 0.2,
        .jitter_ms = 22.0,
        .fps = 60.0,
        .target_fps = 60,
        .is_hevc = true,
      },
      t0 + std::chrono::seconds(sec)
    );
    if (up.changed) {
      break;
    }
  }
  ASSERT_TRUE(up.changed);
  EXPECT_FALSE(up.scaled);
  EXPECT_EQ(up.width, 2560);
  EXPECT_EQ(up.height, 1440);
}

TEST(WebRtcTransportTest, FrameAwarePacerSmallFramesUnpacedAndPreemptedWhenNextWaiting) {
  // Small frames <= 24 KB send immediately with zero sleeps.
  const auto small = webrtc::plan_webrtc_frame_pacing(16, 19 * 1024, 30000, 60, false);
  EXPECT_FALSE(small.paced);
  EXPECT_EQ(small.chunk_packets, 16u);

  const auto boundary = webrtc::plan_webrtc_frame_pacing(20, webrtc::kWebRtcPacerUnpacedThresholdBytes, 30000, 60, false);
  EXPECT_FALSE(boundary.paced);
  EXPECT_EQ(boundary.chunk_packets, 20u);

  // Single-packet frames never pace.
  const auto single = webrtc::plan_webrtc_frame_pacing(1, 32 * 1024, 30000, 60, false);
  EXPECT_FALSE(single.paced);
  EXPECT_EQ(single.chunk_packets, 1u);

  // Medium frames within 2x avg_frame_bytes (30 Mbps @ 60fps -> ~125 KB) preempt immediately when next frame is queued.
  const auto preempted = webrtc::plan_webrtc_frame_pacing(80, 96 * 1024, 30000, 60, true);
  EXPECT_FALSE(preempted.paced);
  EXPECT_EQ(preempted.chunk_packets, 80u);

  // Low-bitrate WAN (5 Mbps @ 60fps, avg ~10.4 KB): preemption budget stays bounded at 24 KB so
  // a 96 KB IDR is NOT flushed unpaced at line rate just because the next P-frame arrived
  // (capped at 25ms max spread -> ~31.5 Mbps).
  const auto wan_waiting = webrtc::plan_webrtc_frame_pacing(80, 96 * 1024, 5000, 60, true);
  EXPECT_TRUE(wan_waiting.paced);
  EXPECT_EQ(wan_waiting.preempt_flush_bytes, webrtc::kWebRtcPacerUnpacedThresholdBytes);
  EXPECT_EQ(wan_waiting.target_spread, webrtc::kWebRtcPacerMaxFrameSpread);
  EXPECT_LE(wan_waiting.rate_bps, 32'000'000ULL);

  // Oversized bursts (> 256 KB) still enforce pacing even on high-bitrate links when a next frame is queued.
  const auto oversized_waiting = webrtc::plan_webrtc_frame_pacing(500, 600 * 1024, 30000, 60, true);
  EXPECT_TRUE(oversized_waiting.paced);
  EXPECT_LE(oversized_waiting.rate_bps, webrtc::kWebRtcPacerLossyMaxWireRateBps);

  // Defensive bounds: unpaced_threshold_bytes > 256 KB must not invert std::clamp bounds, and
  // bitrate_kbps == 0 safely clamps to the 1 Mbps floor.
  const auto large_thresh = webrtc::plan_webrtc_frame_pacing(
    260, 300 * 1024, 30000, 60, false, 384 * 1024,
    std::chrono::duration_cast<std::chrono::microseconds>(webrtc::kWebRtcPacerMaxFrameSpread), true
  );
  EXPECT_FALSE(large_thresh.paced);
  EXPECT_EQ(large_thresh.preempt_flush_bytes, 384u * 1024u);

  const auto zero_bitrate = webrtc::plan_webrtc_frame_pacing(40, 48 * 1024, 0, 60, false);
  EXPECT_TRUE(zero_bitrate.paced);
  EXPECT_LE(zero_bitrate.target_spread, webrtc::kWebRtcPacerMaxFrameSpread);
}

TEST(WebRtcTransportTest, FrameAwarePacerScalesProportionallyAcrossWanAndHighBitrateLan) {
  // Low-bitrate WAN (5 Mbps @ 60fps): NO 240/350 Mbps hard floor!
  // Lossy path paces at 5x = 25 Mbps; 40 KB frame spreads ~13.1ms (no line-rate blast).
  const auto wan_lossy = webrtc::plan_webrtc_frame_pacing(34, 40 * 1024, 5000, 60, false);
  EXPECT_TRUE(wan_lossy.paced);
  EXPECT_EQ(wan_lossy.rate_bps, 25'000'000ULL);
  EXPECT_GE(wan_lossy.target_spread, 12ms);
  EXPECT_LE(wan_lossy.target_spread, 15ms);

  // Clean low-bitrate WAN (5 Mbps @ 60fps, avg ~10.4 KB): clean unpaced threshold stays 24 KB
  // (does not inflate to 64 KB), and 40 KB burst paces proportionally at 8x = 40 Mbps (~8.2ms).
  const auto wan_clean = webrtc::plan_webrtc_frame_pacing(
    34, 40 * 1024, 5000, 60, false, webrtc::kWebRtcPacerUnpacedThresholdBytes,
    std::chrono::duration_cast<std::chrono::microseconds>(webrtc::kWebRtcPacerMaxFrameSpread), true
  );
  EXPECT_TRUE(wan_clean.paced);
  EXPECT_EQ(wan_clean.rate_bps, 40'000'000ULL);
  EXPECT_GE(wan_clean.target_spread, 7ms);
  EXPECT_LE(wan_clean.target_spread, 10ms);

  // Ultra-low-bitrate cellular (2 Mbps @ 30fps): 60 KB IDR clamps cleanly at 25ms max spread (~19.7 Mbps).
  const auto cellular_idr = webrtc::plan_webrtc_frame_pacing(
    50, 60 * 1024, 2000, 30, false, webrtc::kWebRtcPacerUnpacedThresholdBytes,
    std::chrono::duration_cast<std::chrono::microseconds>(webrtc::kWebRtcPacerMaxFrameSpread), false, true
  );
  EXPECT_TRUE(cellular_idr.paced);
  EXPECT_EQ(cellular_idr.target_spread, webrtc::kWebRtcPacerMaxFrameSpread);
  EXPECT_LT(cellular_idr.rate_bps, 22'000'000ULL);

  // C02 (1080p60 15M, avg ~31.25 KB -> lossy 1.25x unpaced ~39 KB): steady 31 KB goes unpaced,
  // while 60 KB spike paces at 5x = 75 Mbps (~6.55ms).
  const auto c02_steady = webrtc::plan_webrtc_frame_pacing(26, 31 * 1024, 15000, 60, false);
  EXPECT_FALSE(c02_steady.paced);
  const auto c02_spike = webrtc::plan_webrtc_frame_pacing(50, 60 * 1024, 15000, 60, false);
  EXPECT_TRUE(c02_spike.paced);
  EXPECT_GT(c02_spike.chunk_packets, 0u);
  EXPECT_LT(c02_spike.chunk_packets, 50u);
  EXPECT_EQ(c02_spike.rate_bps, 75'000'000ULL);
  EXPECT_LE(c02_spike.target_spread, 7ms);

  // C05 (1080p60 30M, avg 62.5 KB -> lossy 1.25x unpaced 78 KB): 84 KB spike paces at 5x = 150 Mbps (~4.6ms).
  const auto c05_lossy = webrtc::plan_webrtc_frame_pacing(70, 84 * 1024, 30000, 60, false);
  EXPECT_TRUE(c05_lossy.paced);
  EXPECT_EQ(c05_lossy.rate_bps, 150'000'000ULL);
  EXPECT_LE(c05_lossy.rate_bps, webrtc::kWebRtcPacerLossyMaxWireRateBps);

  // Clean zero-loss path skips pacing for steady C05 frames (<= 125 KB = 2x avg_frame_bytes)
  // while pacing 240 KB - 2.44 MB scene-cut spikes smoothly within <= frame_interval/2 (or 900 Mbps wire ceiling).
  const auto c05_clean_steady = webrtc::plan_webrtc_frame_pacing(
    90, 110 * 1024, 30000, 60, false, webrtc::kWebRtcPacerUnpacedThresholdBytes,
    std::chrono::duration_cast<std::chrono::microseconds>(webrtc::kWebRtcPacerMaxFrameSpread), true
  );
  EXPECT_FALSE(c05_clean_steady.paced);
  EXPECT_EQ(c05_clean_steady.chunk_packets, 90u);

  const auto c05_clean_spike = webrtc::plan_webrtc_frame_pacing(
    200, 240 * 1024, 30000, 60, false, webrtc::kWebRtcPacerUnpacedThresholdBytes,
    std::chrono::duration_cast<std::chrono::microseconds>(webrtc::kWebRtcPacerMaxFrameSpread), true
  );
  EXPECT_TRUE(c05_clean_spike.paced);
  EXPECT_EQ(c05_clean_spike.rate_bps, 240'000'000ULL);
  EXPECT_LE(c05_clean_spike.target_spread, 8334us);

  // 1.35 MB scene cut at 30M clean caps at 900 Mbps wire ceiling (~12.1ms, well below 25ms).
  const auto c05_cut_1350k = webrtc::plan_webrtc_frame_pacing(
    1115, 1364451, 30000, 60, false, webrtc::kWebRtcPacerUnpacedThresholdBytes,
    std::chrono::duration_cast<std::chrono::microseconds>(webrtc::kWebRtcPacerMaxFrameSpread), true
  );
  EXPECT_TRUE(c05_cut_1350k.paced);
  EXPECT_LE(c05_cut_1350k.rate_bps, webrtc::kWebRtcPacerCleanMaxWireRateBps);
  EXPECT_LE(c05_cut_1350k.target_spread, 13ms);

  // Extreme 2.44 MB monster scene-cut spike respects 900 Mbps clean wire ceiling (~21.7ms <= 25ms).
  const auto monster = webrtc::plan_webrtc_frame_pacing(
    1996, 2440000, 30000, 60, false, webrtc::kWebRtcPacerUnpacedThresholdBytes,
    std::chrono::duration_cast<std::chrono::microseconds>(webrtc::kWebRtcPacerMaxFrameSpread), true
  );
  EXPECT_TRUE(monster.paced);
  EXPECT_LE(monster.rate_bps, webrtc::kWebRtcPacerCleanMaxWireRateBps);
  EXPECT_GE(monster.target_spread, webrtc::webrtc_wire_budget_duration(2440000, webrtc::kWebRtcPacerCleanMaxWireRateBps));

  EXPECT_EQ(webrtc::webrtc_wire_budget_duration(240 * 1024, c05_clean_spike.rate_bps), c05_clean_spike.target_spread);

  // Steady 4K120 150M frame (156 KB avg) transmits unpaced on BOTH clean (<= 256 KB) AND lossy (<= 192 KB) paths!
  const auto s04_steady = webrtc::plan_webrtc_frame_pacing(
    130, 156 * 1024, 150000, 120, false, webrtc::kWebRtcPacerUnpacedThresholdBytes,
    std::chrono::duration_cast<std::chrono::microseconds>(webrtc::kWebRtcPacerMaxFrameSpread), true
  );
  EXPECT_FALSE(s04_steady.paced);
  EXPECT_EQ(s04_steady.chunk_packets, 130u);

  const auto s04_lossy_steady = webrtc::plan_webrtc_frame_pacing(
    130, 156 * 1024, 150000, 120, false, webrtc::kWebRtcPacerUnpacedThresholdBytes,
    std::chrono::duration_cast<std::chrono::microseconds>(webrtc::kWebRtcPacerMaxFrameSpread), false
  );
  EXPECT_FALSE(s04_lossy_steady.paced);

  // Lossy 4K120 150M spike (350 KB) scales lossy ceiling to 750 Mbps (~3.82ms <= 4.16ms = frame_interval/2),
  // preventing the old 350 Mbps lossy cliff backlog meltdown!
  const auto s04_lossy_spike = webrtc::plan_webrtc_frame_pacing(
    290, 350 * 1024, 150000, 120, false, webrtc::kWebRtcPacerUnpacedThresholdBytes,
    std::chrono::duration_cast<std::chrono::microseconds>(webrtc::kWebRtcPacerMaxFrameSpread), false, false
  );
  EXPECT_TRUE(s04_lossy_spike.paced);
  EXPECT_EQ(s04_lossy_spike.rate_bps, webrtc::kWebRtcPacerLossyHighBitrateMaxWireRateBps);
  EXPECT_LE(s04_lossy_spike.target_spread, 4167us);

  // Large 4K120 150M clean scene-cut spike (400 KB > 256 KB) paces at 900 Mbps (~3.64ms <= 4.16ms = frame_interval/2).
  const auto c10_spike = webrtc::plan_webrtc_frame_pacing(
    340, 400 * 1024, 150000, 120, false, webrtc::kWebRtcPacerUnpacedThresholdBytes,
    std::chrono::duration_cast<std::chrono::microseconds>(webrtc::kWebRtcPacerMaxFrameSpread), true
  );
  EXPECT_TRUE(c10_spike.paced);
  EXPECT_EQ(c10_spike.rate_bps, webrtc::kWebRtcPacerCleanMaxWireRateBps);
  EXPECT_LE(c10_spike.target_spread, 4167us);

  // High-refresh 240fps 100M lossy: 100M * 5 = 500 Mbps ceiling; 80 KB spike paces at 500 Mbps (~1.31ms).
  const auto fps240 = webrtc::plan_webrtc_frame_pacing(68, 80 * 1024, 100000, 240, false);
  EXPECT_TRUE(fps240.paced);
  EXPECT_EQ(fps240.rate_bps, 500'000'000ULL);
  EXPECT_LE(fps240.target_spread, 2084us);
}

TEST(WebRtcTransportTest, WireCeilingWinsWhenFrameCannotFitInMaxSpread) {
  for (bool clean : {false, true}) {
    const auto plan = webrtc::plan_webrtc_frame_pacing(4500, 5000000, 150000, 120, false,
                                                       webrtc::kWebRtcPacerUnpacedThresholdBytes, 25ms, clean);
    const auto ceiling = clean ?
                           webrtc::kWebRtcPacerCleanMaxWireRateBps :
                           webrtc::webrtc_lossy_wire_rate_ceiling_bps(150000);
    EXPECT_TRUE(plan.paced);
    EXPECT_LE(plan.rate_bps, ceiling);
    EXPECT_GE(plan.target_spread, webrtc::webrtc_wire_budget_duration(5000000, ceiling));
  }
}

TEST(WebRtcTransportTest, PacerPathHysteresisIgnoresTinyNackAndRecoversFast) {
  webrtc::pacer_path_state_t state;
  const auto t0 = std::chrono::steady_clock::time_point {} + 100s;
  EXPECT_TRUE(state.is_loss_free(t0));

  // Single tiny transient NACK (e.g. S03 3 seqs) must NOT flip the path into lossy mode.
  state.on_nack(3, t0);
  EXPECT_TRUE(state.is_loss_free(t0 + 10ms));

  // Another isolated tiny NACK > 1.0s later still stays loss-free.
  state.on_nack(5, t0 + 1500ms);
  EXPECT_TRUE(state.is_loss_free(t0 + 1600ms));

  // Two NACK feedback events within 1.0s enter lossy mode and recover cleanly after 2.0s.
  state.on_nack(4, t0 + 2000ms);
  EXPECT_FALSE(state.is_loss_free(t0 + 2001ms));
  EXPECT_FALSE(state.is_loss_free(t0 + 3999ms));
  EXPECT_TRUE(state.is_loss_free(t0 + 4000ms));

  // Single large NACK burst (>= 64 seqs) immediately enters lossy mode for 2.0s.
  state.on_nack(75, t0 + 10s);
  EXPECT_FALSE(state.is_loss_free(t0 + 11s));
  EXPECT_TRUE(state.is_loss_free(t0 + 12s));

  // RTCP RR < 2% (fraction_lost < 5) and client loss < 2.0% stay loss-free; >= 2% enters lossy for 2.0s.
  state.on_rr(4, t0 + 20s);
  state.on_client_loss_pct(1.9, t0 + 20s);
  EXPECT_TRUE(state.is_loss_free(t0 + 20s));

  state.on_rr(5, t0 + 21s);
  EXPECT_FALSE(state.is_loss_free(t0 + 22s));
  EXPECT_TRUE(state.is_loss_free(t0 + 23s));

  state.on_client_loss_pct(2.0, t0 + 30s);
  EXPECT_FALSE(state.is_loss_free(t0 + 31s));
  EXPECT_TRUE(state.is_loss_free(t0 + 32s));
}

TEST(WebRtcTransportTest, PacerCarryoverClearsOnUnpacedOrPreemptAndClampsToHalfInterval) {
  const auto now = std::chrono::steady_clock::time_point {} + 50s;
  // Small (<= 64 KB) unpaced/preempted sends produce zero wire spacing.
  EXPECT_EQ(webrtc::compute_webrtc_burst_wire_deadline(now, now + 200us, 64 * 1024, true),
            std::chrono::steady_clock::time_point {});

  // Large (> 64 KB) unpaced/preempted burst charges ONLY wire-ceiling spacing (900 Mbps clean),
  // preventing back-to-back multi-hundred-KB collisions while staying capped at <= 1.5ms clean / <= 3.0ms lossy.
  const auto burst_clean = webrtc::compute_webrtc_burst_wire_deadline(now, now + 500us, 128 * 1024, true);
  EXPECT_GT(burst_clean, now + 500us);
  EXPECT_LE(burst_clean - (now + 500us), webrtc::kWebRtcPacerCleanBurstCarryoverCap);
  const auto burst_clean_huge = webrtc::compute_webrtc_burst_wire_deadline(now, now + 500us, 512 * 1024, true);
  EXPECT_EQ(burst_clean_huge, now + 500us + webrtc::kWebRtcPacerCleanBurstCarryoverCap);
  const auto burst_lossy_huge = webrtc::compute_webrtc_burst_wire_deadline(now, now + 500us, 512 * 1024, false);
  EXPECT_EQ(burst_lossy_huge, now + 500us + webrtc::kWebRtcPacerLossyBurstCarryoverCap);

  // Unpaced or preempted frames clamp any remaining carryover to <= 1.5ms clean / <= 3.0ms lossy,
  // and clear expired deadlines to zero.
  EXPECT_EQ(webrtc::clamp_webrtc_pacer_carryover(now - 1ms, now, 60, false, false, true),
            std::chrono::steady_clock::time_point {});
  EXPECT_EQ(webrtc::clamp_webrtc_pacer_carryover(now + 40ms, now, 60, false, false, true),
            now + webrtc::kWebRtcPacerCleanBurstCarryoverCap);
  EXPECT_EQ(webrtc::clamp_webrtc_pacer_carryover(now + 40ms, now, 60, true, true, true),
            now + webrtc::kWebRtcPacerCleanBurstCarryoverCap);
  EXPECT_EQ(webrtc::clamp_webrtc_pacer_carryover(now + 40ms, now, 60, true, true, false),
            now + webrtc::kWebRtcPacerLossyBurstCarryoverCap);

  // Normally paced 60fps frame caps carryover at frame_interval/2 (~8.33ms).
  const auto capped_60 = webrtc::clamp_webrtc_pacer_carryover(now + 35ms, now, 60, true, false, true);
  EXPECT_LE(capped_60 - now, 8334us);
  EXPECT_GE(capped_60 - now, 8333us);

  // Normally paced 120fps frame caps carryover at frame_interval/2 (~4.16ms), preserving tighter deadlines.
  const auto capped_120 = webrtc::clamp_webrtc_pacer_carryover(now + 20ms, now, 120, true, false, true);
  EXPECT_LE(capped_120 - now, 4167us);
  EXPECT_EQ(webrtc::clamp_webrtc_pacer_carryover(now + 1ms, now, 120, true, false, true), now + 1ms);
}

TEST(WebRtcTransportTest, RtxReservationSurvivesQueueAndSendUntilSuccessfulHandoff) {
  using result = webrtc::rtx_queue_t::result;
  webrtc::rtx_queue_t q;
  const auto t = std::chrono::steady_clock::now();
  const auto rate = webrtc::webrtc_rtx_pacing_rate_bps(11300);
  std::uint16_t rtx_seq = 9;
  q.store(42, make_rtp_packet(96, true, 42, 90000, 11, {1, 2}));
  EXPECT_EQ(q.enqueue(42, rate, t), result::queued);
  EXPECT_EQ(q.enqueue(42, rate, t + 20ms), result::duplicate);
  auto pkt = q.take(t + 22ms, true, 97, 12, rtx_seq);
  ASSERT_TRUE(pkt);
  EXPECT_EQ(rtx_seq, 10);
  EXPECT_EQ(q.enqueue(42, rate, t + 24ms), result::duplicate);
  q.finish(*pkt, true, t + 25ms);
  EXPECT_EQ(q.enqueue(42, rate, t + 39ms), result::duplicate);
  EXPECT_EQ(q.enqueue(42, rate, t + 40ms), result::queued);
  pkt = q.take(t + 41ms, false, 0, 0, rtx_seq);
  ASSERT_TRUE(pkt);
  q.finish(*pkt, false, t + 42ms);
  EXPECT_EQ(q.enqueue(42, rate, t + 43ms), result::queued);
  EXPECT_EQ(q.duplicates.load(), 3u);
}

TEST(WebRtcTransportTest, RtxBurstHasIndependentWireAndAgeBudgetsAndRetiresOnIdr) {
  using result = webrtc::rtx_queue_t::result;
  webrtc::rtx_queue_t q;
  const auto t = std::chrono::steady_clock::now();
  const auto rate = webrtc::webrtc_rtx_pacing_rate_bps(11300);
  const std::vector<std::byte> data(1200);
  for (int i = 0; i < 900; ++i) {
    q.store(i, data);
    q.enqueue(i, rate, t);
  }
  EXPECT_GT(q.queued.load(), 0u);
  EXPECT_LT(q.queued.load(), 160u);
  EXPECT_EQ(q.queued.load() + q.dropped.load(), 900u);
  EXPECT_LE(webrtc::webrtc_wire_budget_duration(q.chunk_budget(rate) + data.size(), rate), 3ms);
  std::uint16_t seq = 0;
  EXPECT_FALSE(q.take(t + 33ms, false, 0, 0, seq));
  EXPECT_EQ(q.enqueue(1, rate, t + 34ms), result::queued);
  q.reset(false);
  EXPECT_TRUE(q.empty());
  EXPECT_EQ(q.enqueue(1, rate, t + 35ms), result::dropped);
  q.reset(true);
  q.store(900, data);
  EXPECT_EQ(q.enqueue(1, rate, t + 36ms), result::dropped);
  EXPECT_EQ(q.enqueue(900, rate, t + 36ms), result::queued);
  auto next = q.take(t + 37ms, false, 0, 0, seq);
  ASSERT_TRUE(next);
  EXPECT_EQ(next->seq, 900);

  // High-bitrate 4K120 (150 Mbps -> 350 Mbps RTX wire ceiling) admits a full 900-packet burst within 32ms.
  webrtc::rtx_queue_t q_hi;
  const auto hi_rate = webrtc::webrtc_rtx_pacing_rate_bps(150000);
  for (int i = 0; i < 900; ++i) {
    q_hi.store(i, data);
    q_hi.enqueue(i, hi_rate, t);
  }
  EXPECT_EQ(q_hi.queued.load(), 900u);
  EXPECT_EQ(q_hi.dropped.load(), 0u);
}

TEST(WebRtcTransportTest, RtxPacingBudgetScalesWithBitrateAndCapsAtLossyCeiling) {
  // Low-bitrate WAN (5 Mbps): RTX paces at 4x = 20 Mbps (no hardcoded 250 Mbps blast).
  EXPECT_EQ(webrtc::webrtc_rtx_pacing_rate_bps(5000), 20'000'000ULL);
  // 30 Mbps LAN: RTX paces at 4x = 120 Mbps.
  EXPECT_EQ(webrtc::webrtc_rtx_pacing_rate_bps(30000), 120'000'000ULL);
  // High-bitrate 150 Mbps: RTX caps at kWebRtcPacerLossyMaxWireRateBps (350 Mbps).
  EXPECT_EQ(webrtc::webrtc_rtx_pacing_rate_bps(150000), webrtc::kWebRtcPacerLossyMaxWireRateBps);

  // Wire serialization duration helper
  EXPECT_EQ(webrtc::webrtc_wire_budget_duration(0, 20'000'000ULL), 0ns);
  EXPECT_EQ(webrtc::webrtc_wire_budget_duration(24 * 1024, 0), 0ns);
  // 24 KB at 20 Mbps = 24576 * 8 / 20e6 = 9.8304ms
  EXPECT_EQ(webrtc::webrtc_wire_budget_duration(24 * 1024, 20'000'000ULL), 9'830'400ns);
}

TEST(WebRtcTransportTest, VideoRtpTimestampClockEnforcesStrictMonotonicityAcrossJitterAndWrap) {
  const auto t0 = std::chrono::steady_clock::time_point {} + 100s;
  webrtc::video_rtp_timestamp_clock_t clock(0xFFFFFF00u);
  EXPECT_FALSE(clock.epoch_set());

  const std::uint32_t ts0 = clock.next(t0);
  EXPECT_TRUE(clock.epoch_set());
  EXPECT_EQ(ts0, 0xFFFFFF00u);

  // Normal +10ms = +900 ticks (wraps cleanly across 32-bit boundary).
  const std::uint32_t ts1 = clock.next(t0 + 10ms);
  EXPECT_EQ(static_cast<std::int32_t>(ts1 - ts0), 900);

  // Duplicate timestamp (e.g. same capture instant) must strictly advance by +1 tick.
  const std::uint32_t ts2 = clock.next(t0 + 10ms);
  EXPECT_EQ(static_cast<std::int32_t>(ts2 - ts1), 1);

  // Backwards timestamp (e.g. capture frame arriving after preopen_idr or synthetic duplicate)
  // must never move backwards.
  const std::uint32_t ts3 = clock.next(t0 + 5ms);
  EXPECT_EQ(static_cast<std::int32_t>(ts3 - ts2), 1);

  // Next real frame at +20ms snaps right back to exact 90kHz clock (+1800 from epoch).
  const std::uint32_t ts4 = clock.next(t0 + 20ms);
  EXPECT_EQ(static_cast<std::int32_t>(ts4 - ts0), 1800);
}

TEST(WebRtcTransportTest, RtxCacheCapacityCoversLargeBurstWindowWithoutEviction) {
  EXPECT_GE(webrtc::kWebRtcRtxCacheCapacity, 2048u);
  webrtc::rtx_cache_t cache(webrtc::kWebRtcRtxCacheCapacity, webrtc::kWebRtcRtxCooldown);
  const auto t0 = std::chrono::steady_clock::time_point {} + 10s;

  // Store 3500 packets spanning 16-bit sequence wraparound (2 back-to-back ~2MB spikes).
  constexpr std::uint16_t kStartSeq = 64000u;
  constexpr std::size_t kBurstPackets = 3500u;
  for (std::size_t i = 0; i < kBurstPackets; ++i) {
    const auto seq = static_cast<std::uint16_t>(kStartSeq + i);
    cache.store(seq, make_rtp_packet(96, false, seq, 90000u + static_cast<std::uint32_t>(i), 0x11223344u, {0x42}), t0);
  }

  std::uint16_t rtx_seq = 1u;
  bool missed = false;
  // Oldest packet in the 3500-packet burst must still hit cleanly.
  auto first_hit = cache.build_rtx(kStartSeq, 97, 0x55667788u, rtx_seq, true, missed, t0 + 1ms);
  ASSERT_TRUE(first_hit.has_value());
  EXPECT_FALSE(missed);
  EXPECT_EQ(read_u16_be(*first_hit, 12), kStartSeq);

  // Cooldown suppresses immediate duplicate within kWebRtcRtxCooldown, then allows fast LAN retry.
  auto suppressed = cache.build_rtx(kStartSeq, 97, 0x55667788u, rtx_seq, true, missed, t0 + 5ms);
  EXPECT_FALSE(suppressed.has_value());
  EXPECT_FALSE(missed);

  auto retried = cache.build_rtx(kStartSeq, 97, 0x55667788u, rtx_seq, true, missed, t0 + 1ms + webrtc::kWebRtcRtxCooldown);
  ASSERT_TRUE(retried.has_value());
  EXPECT_FALSE(missed);

  // Latest wrapped packet also hits cleanly.
  const auto last_seq = static_cast<std::uint16_t>(kStartSeq + kBurstPackets - 1u);
  auto last_hit = cache.build_rtx(last_seq, 97, 0x55667788u, rtx_seq, true, missed, t0 + 2ms);
  ASSERT_TRUE(last_hit.has_value());
  EXPECT_FALSE(missed);
  EXPECT_EQ(read_u16_be(*last_hit, 12), last_seq);
}

TEST(WebRtcTransportTest, RembPathRemovedNegotiatedDefaultsFalse) {
  webrtc::negotiated_params_t params {};
  EXPECT_FALSE(params.remb);
}

TEST(WebRtcTransportTest, LibjuiceDscpToggleAndAppleServiceTypeAntiThrashing) {
  const int initial = juice_get_dscp_tagging_enabled();
  juice_set_dscp_tagging_enabled(0);
  EXPECT_EQ(juice_get_dscp_tagging_enabled(), 0);
  juice_set_dscp_tagging_enabled(1);
  EXPECT_EQ(juice_get_dscp_tagging_enabled(), 1);
  juice_set_dscp_tagging_enabled(initial);

#if defined(__APPLE__) && defined(SO_NET_SERVICE_TYPE)
  // Consistent DSCP -> SO_NET_SERVICE_TYPE mapping across RFC 8837 WebRTC and macOS misc.mm values.
  EXPECT_EQ(udp_diffserv_to_apple_service_type(0 << 2), NET_SERVICE_TYPE_BE);   // STUN
  EXPECT_EQ(udp_diffserv_to_apple_service_type(10 << 2), NET_SERVICE_TYPE_BE);  // SCTP AF11
  EXPECT_EQ(udp_diffserv_to_apple_service_type(36 << 2), NET_SERVICE_TYPE_VI);  // WebRTC Video AF42
  EXPECT_EQ(udp_diffserv_to_apple_service_type(40 << 2), NET_SERVICE_TYPE_VI);  // misc.mm Video CS5
  EXPECT_EQ(udp_diffserv_to_apple_service_type(46 << 2), NET_SERVICE_TYPE_VO);  // WebRTC Audio EF
  EXPECT_EQ(udp_diffserv_to_apple_service_type(48 << 2), NET_SERVICE_TYPE_VO);  // misc.mm Audio CS6

  // Multiplexed socket anti-thrashing state transitions:
  // STUN <-> SCTP stays BE (zero setsockopt churn).
  EXPECT_EQ(udp_select_multiplexed_apple_service_type(NET_SERVICE_TYPE_BE, 0 << 2), NET_SERVICE_TYPE_BE);
  EXPECT_EQ(udp_select_multiplexed_apple_service_type(NET_SERVICE_TYPE_BE, 10 << 2), NET_SERVICE_TYPE_BE);
  // Video promotes BE -> VI and stays pinned at VI across Audio, SCTP, and STUN packets.
  EXPECT_EQ(udp_select_multiplexed_apple_service_type(NET_SERVICE_TYPE_BE, 36 << 2), NET_SERVICE_TYPE_VI);
  EXPECT_EQ(udp_select_multiplexed_apple_service_type(NET_SERVICE_TYPE_VI, 46 << 2), NET_SERVICE_TYPE_VI);
  EXPECT_EQ(udp_select_multiplexed_apple_service_type(NET_SERVICE_TYPE_VI, 10 << 2), NET_SERVICE_TYPE_VI);
  EXPECT_EQ(udp_select_multiplexed_apple_service_type(NET_SERVICE_TYPE_VI, 0 << 2), NET_SERVICE_TYPE_VI);
  // Audio-only socket promotes BE -> VO, ignores BE control packets, and switches to VI if video begins.
  EXPECT_EQ(udp_select_multiplexed_apple_service_type(NET_SERVICE_TYPE_BE, 46 << 2), NET_SERVICE_TYPE_VO);
  EXPECT_EQ(udp_select_multiplexed_apple_service_type(NET_SERVICE_TYPE_VO, 0 << 2), NET_SERVICE_TYPE_VO);
  EXPECT_EQ(udp_select_multiplexed_apple_service_type(NET_SERVICE_TYPE_VO, 10 << 2), NET_SERVICE_TYPE_VO);
  EXPECT_EQ(udp_select_multiplexed_apple_service_type(NET_SERVICE_TYPE_VO, 36 << 2), NET_SERVICE_TYPE_VI);
#endif
}

TEST(WebRtcTransportTest, StartupIdrReinforcerHandlesColdStartRacesAndBoundsDispatches) {
  // Ordering A: video track opens BEFORE stream::session::start finishes (observed cold-start race).
  {
    webrtc::startup_idr_reinforcer_t r(250ms, 200ms, 550ms);
    const auto a_open = r.on_video_open();
    EXPECT_FALSE(a_open.request_idr_now);
    EXPECT_TRUE(a_open.schedule_delays.empty());

    const auto a_start = r.on_stream_started();
    EXPECT_TRUE(a_start.request_idr_now);
    ASSERT_EQ(a_start.schedule_delays.size(), 2u);
    const auto pre_gen = r.generation();

    // First IDR transmits -> pre-IDR timers cancelled, 2 bounded post-IDR follow-ups armed.
    const auto a_idr = r.on_first_idr_sent();
    EXPECT_TRUE(a_idr.cancel_timers);
    ASSERT_EQ(a_idr.schedule_delays.size(), 2u);
    EXPECT_EQ(a_idr.schedule_delays[0], 200ms);
    EXPECT_EQ(a_idr.schedule_delays[1], 550ms);
    const auto post_gen = r.generation();
    EXPECT_NE(post_gen, pre_gen);

    // Stale pre-IDR timer firing must be ignored.
    EXPECT_FALSE(r.on_timer_fired(pre_gen).request_idr_now);
    EXPECT_EQ(r.reinforcements_dispatched(), 0u);

    // Post-IDR bounded follow-ups dispatch cleanly.
    EXPECT_TRUE(r.on_timer_fired(post_gen).request_idr_now);
    EXPECT_TRUE(r.on_timer_fired(post_gen).request_idr_now);
    EXPECT_EQ(r.reinforcements_dispatched(), 2u);

    // Subsequent IDRs during steady state never re-arm startup reinforcement.
    const auto a_idr2 = r.on_first_idr_sent();
    EXPECT_FALSE(a_idr2.request_idr_now);
    EXPECT_TRUE(a_idr2.schedule_delays.empty());
  }

  // Ordering B: stream starts before video track opens, client confirms early via stats.
  {
    webrtc::startup_idr_reinforcer_t r(250ms, 200ms, 550ms);
    EXPECT_TRUE(r.on_stream_started().schedule_delays.empty());
    const auto a_open = r.on_video_open();
    ASSERT_EQ(a_open.schedule_delays.size(), 2u);

    const auto a_idr = r.on_first_idr_sent();
    ASSERT_EQ(a_idr.schedule_delays.size(), 2u);
    const auto post_gen = r.generation();

    const auto a_confirm = r.on_client_confirmed();
    EXPECT_TRUE(a_confirm.cancel_timers);
    EXPECT_TRUE(r.confirmed());

    // Any timer firing after client confirmation must be suppressed.
    EXPECT_FALSE(r.on_timer_fired(post_gen).request_idr_now);
    EXPECT_EQ(r.reinforcements_dispatched(), 0u);
  }

  // Close cancels all timers and prevents any further IDR dispatches.
  {
    webrtc::startup_idr_reinforcer_t r(250ms, 200ms, 550ms);
    (void) r.on_stream_started();
    (void) r.on_video_open();
    const auto gen = r.generation();
    const auto a_close = r.on_close();
    EXPECT_TRUE(a_close.cancel_timers);
    EXPECT_FALSE(r.on_timer_fired(gen).request_idr_now);
    EXPECT_TRUE(r.on_first_idr_sent().schedule_delays.empty());
  }
}

TEST(WebRtcTransportUnit, OversizedDeltaFrameLimitStaysBelowChromeH26xPacketBuffer) {
  // Browser libwebrtc PacketBuffer / H26xPacketBuffer::kBufferSize is 2048 RTP packets across
  // Chrome, Edge, Safari/WebKit, iOS/Android mobile browsers, and Firefox; keep >=248-slot headroom.
  static_assert(webrtc::kWebRtcMaxReceiverFramePackets <= 1850);
  static_assert(webrtc::kWebRtcMaxReceiverFramePackets >= 1600);

  webrtc::idr_recovery_gate_t gate {150ms};
  const auto t0 = std::chrono::steady_clock::now();

  // Normal delta frame within limit is admitted.
  const auto ok = gate.evaluate(false, false, t0);
  EXPECT_TRUE(ok.admit);
  EXPECT_FALSE(ok.dispatch_idr);

  // Oversized delta frame (> kWebRtcMaxReceiverFramePackets) is dropped pre-packetization and triggers IDR.
  const auto drop = gate.evaluate(false, true, t0 + 16ms);
  EXPECT_FALSE(drop.admit);
  EXPECT_TRUE(drop.log_backlog_drop);
  EXPECT_TRUE(drop.dispatch_idr);
  gate.on_idr_dispatch_result(true, t0 + 16ms);

  // Subsequent delta frames stay gated until recovery IDR arrives; recovery IDR is admitted immediately.
  const auto gated = gate.evaluate(false, false, t0 + 32ms);
  EXPECT_FALSE(gated.admit);
  const auto idr = gate.evaluate(true, false, t0 + 33ms);
  EXPECT_TRUE(idr.admit);
  EXPECT_FALSE(idr.dispatch_idr);
}

TEST(WebRtcTransportUnit, ExactVideoRtpPacketCountMatchesLibDataChannelPacketizer) {
  auto make_annexb = [](const std::vector<std::vector<std::uint8_t>> &nalus) {
    std::vector<std::uint8_t> out;
    for (std::size_t i = 0; i < nalus.size(); ++i) {
      if (i % 2 == 0) {
        out.insert(out.end(), {0x00, 0x00, 0x00, 0x01});
      } else {
        out.insert(out.end(), {0x00, 0x00, 0x01});
      }
      out.insert(out.end(), nalus[i].begin(), nalus[i].end());
    }
    return out;
  };

  for (const int mtu : {1120, 1200}) {
    for (const auto codec : {webrtc::video_codec_e::h264, webrtc::video_codec_e::hevc}) {
      auto built = webrtc::create_video_rtp_packetizer(webrtc::video_rtp_packetizer_config_t {
        .use_hevc = (codec == webrtc::video_codec_e::hevc),
        .codec = codec,
        .ssrc = 0x12345678u,
        .cname = "test",
        .payload_type = 96,
        .packetsize = mtu,
      });
      ASSERT_TRUE(built.packetizer);

      for (const std::size_t slice_size : {std::size_t {64}, std::size_t {1119}, std::size_t {1120}, std::size_t {1121}, std::size_t {1199}, std::size_t {1200}, std::size_t {1201}, std::size_t {2399}, std::size_t {2400}, std::size_t {2401}, std::size_t {35000}}) {
        std::vector<std::uint8_t> param_set(24, 0x42);
        std::vector<std::uint8_t> slice(slice_size, 0x55);
        if (codec == webrtc::video_codec_e::hevc) {
          param_set[0] = 0x42;
          param_set[1] = 0x01;
          slice[0] = 0x26;
          slice[1] = 0x01;
        } else {
          param_set[0] = 0x67;
          slice[0] = 0x65;
        }
        const auto frame = make_annexb({param_set, slice});
        const auto exact = webrtc::count_video_rtp_packets(codec, frame.data(), frame.size(), mtu);
        const auto actual = webrtc::packetize_video_frame(*built.packetizer, 96, 90000, frame.data(), frame.size());
        EXPECT_EQ(exact, actual.size()) << "codec=" << static_cast<int>(codec)
                                        << " mtu=" << mtu << " slice_size=" << slice_size;
      }
    }

    // AV1 TemporalUnit with SequenceHeader OBU + Frame OBU
    auto av1_built = webrtc::create_video_rtp_packetizer(webrtc::video_rtp_packetizer_config_t {
      .use_hevc = false,
      .codec = webrtc::video_codec_e::av1,
      .ssrc = 0x87654321u,
      .cname = "test-av1",
      .payload_type = 98,
      .packetsize = mtu,
    });
    ASSERT_TRUE(av1_built.packetizer);
    std::vector<std::uint8_t> av1_tu = {0x12, 0x00};  // TD OBU
    // Sequence Header OBU (type=1, has_size=1 => 0x0A), len=8
    av1_tu.push_back(0x0A);
    av1_tu.push_back(8);
    av1_tu.insert(av1_tu.end(), 8, 0x11);
    // Frame OBU (type=6, has_size=1 => 0x32), len=3000 (2-byte LEB128: 0xB8 0x17)
    av1_tu.push_back(0x32);
    av1_tu.push_back(0xB8);
    av1_tu.push_back(0x17);
    av1_tu.insert(av1_tu.end(), 3000, 0x22);
    const auto av1_exact = webrtc::count_video_rtp_packets(webrtc::video_codec_e::av1, av1_tu.data(), av1_tu.size(), mtu);
    const auto av1_actual = webrtc::packetize_video_frame(*av1_built.packetizer, 98, 90000, av1_tu.data(), av1_tu.size());
    EXPECT_EQ(av1_exact, av1_actual.size()) << "av1 mtu=" << mtu;
  }
}

TEST(WebRtcTransportUnit, OversizedIdrGuardStepsDownBitrateAndRestoresOnCompliantIdr) {
  const auto t0 = std::chrono::steady_clock::time_point {} + 10s;
  webrtc::oversized_idr_guard_t guard {1800, 2000, 3, 3000ms};

  // Normal IDR passes untouched.
  const auto ok0 = guard.on_frame(true, 1500, 80000, t0);
  EXPECT_FALSE(ok0.drop_oversized_idr);
  EXPECT_EQ(ok0.apply_bitrate_kbps, 0);
  EXPECT_FALSE(guard.backoff_active());

  // 1st oversized IDR: drop + halve 80M -> 40M.
  const auto b1 = guard.on_frame(true, 2100, 80000, t0 + 16ms);
  EXPECT_TRUE(b1.drop_oversized_idr);
  EXPECT_TRUE(b1.request_idr);
  EXPECT_EQ(b1.apply_bitrate_kbps, 40000);
  EXPECT_FALSE(b1.restoring_bitrate);
  EXPECT_TRUE(guard.backoff_active());
  EXPECT_EQ(guard.saved_bitrate_kbps(), 80000);

  // 2nd consecutive oversized IDR: drop + halve 40M -> 20M.
  const auto b2 = guard.on_frame(true, 1950, 40000, t0 + 180ms);
  EXPECT_TRUE(b2.drop_oversized_idr);
  EXPECT_EQ(b2.apply_bitrate_kbps, 20000);

  // Compliant IDR arrives: admit + restore original 80M immediately.
  const auto rec = guard.on_frame(true, 950, 20000, t0 + 340ms);
  EXPECT_FALSE(rec.drop_oversized_idr);
  EXPECT_TRUE(rec.restoring_bitrate);
  EXPECT_EQ(rec.apply_bitrate_kbps, 80000);
  EXPECT_FALSE(guard.backoff_active());

  // Timeout auto-restore when no compliant IDR arrives within 3s.
  const auto b_timeout = guard.on_frame(true, 2200, 60000, t0 + 1000ms);
  EXPECT_EQ(b_timeout.apply_bitrate_kbps, 30000);
  EXPECT_EQ(guard.on_frame(false, 100, 30000, t0 + 2500ms).apply_bitrate_kbps, 0);
  const auto restored = guard.on_frame(false, 100, 30000, t0 + 4000ms);
  EXPECT_TRUE(restored.restoring_bitrate);
  EXPECT_EQ(restored.apply_bitrate_kbps, 60000);
  EXPECT_FALSE(guard.backoff_active());

  // Explicit user set_bitrate cancels saved restore so stale bitrate never clobbers user choice.
  (void) guard.on_frame(true, 2200, 60000, t0 + 5000ms);
  EXPECT_TRUE(guard.backoff_active());
  guard.cancel();
  EXPECT_FALSE(guard.backoff_active());
  const auto after_cancel = guard.on_frame(true, 800, 25000, t0 + 5200ms);
  EXPECT_FALSE(after_cancel.restoring_bitrate);
  EXPECT_EQ(after_cancel.apply_bitrate_kbps, 0);
}

#if !defined(SUNSHINE_ENABLE_WEBRTC) || SUNSHINE_ENABLE_WEBRTC
namespace {
  std::vector<std::byte> make_rtcp_rr_packet(
    std::uint32_t sender_ssrc,
    std::uint32_t media_ssrc,
    std::uint8_t fraction_lost,
    std::uint32_t ext_highest_seq,
    std::uint32_t lsr,
    std::uint32_t dlsr
  ) {
    std::vector<std::byte> rr(32, std::byte {0});
    rr[0] = static_cast<std::byte>(0x81);  // V=2, RC=1
    rr[1] = static_cast<std::byte>(201);   // PT=RR
    webrtc::write_be16(rr.data() + 2, 7);
    webrtc::write_be32(rr.data() + 4, sender_ssrc);
    webrtc::write_be32(rr.data() + 8, media_ssrc);
    rr[12] = static_cast<std::byte>(fraction_lost);
    webrtc::write_be32(rr.data() + 16, ext_highest_seq);
    webrtc::write_be32(rr.data() + 24, lsr);
    webrtc::write_be32(rr.data() + 28, dlsr);
    return rr;
  }

  std::vector<std::byte> make_rtcp_nack_packet(
    std::uint32_t sender_ssrc,
    std::uint32_t media_ssrc,
    std::uint16_t pid,
    std::uint16_t blp
  ) {
    std::vector<std::byte> nack(16, std::byte {0});
    nack[0] = static_cast<std::byte>(0x81);  // V=2, FMT=1
    nack[1] = static_cast<std::byte>(205);   // PT=RTPFB
    webrtc::write_be16(nack.data() + 2, 3);
    webrtc::write_be32(nack.data() + 4, sender_ssrc);
    webrtc::write_be32(nack.data() + 8, media_ssrc);
    webrtc::write_be16(nack.data() + 12, pid);
    webrtc::write_be16(nack.data() + 14, blp);
    return nack;
  }

  std::map<std::uint8_t, std::vector<std::uint8_t>> parse_one_byte_rtp_extensions(
    const std::vector<std::byte> &pkt
  ) {
    std::map<std::uint8_t, std::vector<std::uint8_t>> out;
    if (pkt.size() < 16) {
      return out;
    }
    const auto b0 = std::to_integer<std::uint8_t>(pkt[0]);
    if ((b0 & 0x10u) == 0u) {
      return out;
    }
    const std::size_t cc = b0 & 0x0Fu;
    const std::size_t ext_hdr = 12u + cc * 4u;
    if (ext_hdr + 4u > pkt.size() || read_u16_be(pkt, ext_hdr) != 0xBEDEu) {
      return out;
    }
    const std::size_t ext_words = read_u16_be(pkt, ext_hdr + 2u);
    const std::size_t body_start = ext_hdr + 4u;
    const std::size_t body_end = body_start + ext_words * 4u;
    if (body_end > pkt.size()) {
      return out;
    }
    std::size_t cursor = body_start;
    while (cursor < body_end) {
      const auto elem = std::to_integer<std::uint8_t>(pkt[cursor]);
      if (elem == 0x00u) {
        ++cursor;
        continue;
      }
      const std::uint8_t id = elem >> 4;
      if (id == 15u) {
        break;
      }
      const std::size_t len = static_cast<std::size_t>(elem & 0x0Fu) + 1u;
      if (cursor + 1u + len > body_end) {
        break;
      }
      std::vector<std::uint8_t> val(len);
      for (std::size_t i = 0; i < len; ++i) {
        val[i] = std::to_integer<std::uint8_t>(pkt[cursor + 1u + i]);
      }
      out[id] = std::move(val);
      cursor += 1u + len;
    }
    return out;
  }
}  // namespace

TEST(WebRtcTransportTest, VideoRtcpHandlerDispatchesReceiverReportAndNackToFastAbr) {
  constexpr std::uint32_t kVideoSsrc = 0x12345678u;
  constexpr std::uint32_t kPeerSsrc = 0x87654321u;

  std::vector<std::uint16_t> got_nacks;
  std::vector<webrtc::rtcp_rr_report_t> got_rrs;
  int pli_count = 0;

  webrtc::video_rtcp_handler_t handler(
    kVideoSsrc,
    [&](const std::vector<std::uint16_t> &seqs, const rtc::message_callback &) {
      got_nacks.insert(got_nacks.end(), seqs.begin(), seqs.end());
    },
    [&]() {
      ++pli_count;
    },
    webrtc::video_rtcp_handler_t::remb_callback_t {},
    [&](const webrtc::rtcp_rr_report_t &rr) {
      got_rrs.push_back(rr);
    }
  );

  // Build compact NTP timestamps where RTT ~= 25 ms (1638 compact NTP ticks = 25 ms).
  const std::uint64_t now_ntp = (0x10000000ULL << 32) | (3000ULL << 16);
  const std::uint32_t now_compact = webrtc::fast_abr_tracker_t::compact_ntp(now_ntp);
  const std::uint32_t dlsr = 655u;  // ~10 ms
  const std::uint32_t lsr = now_compact - (1638u + dlsr);

  // Fraction lost 26/256 ~= 10.16% (> 5% emergency threshold).
  auto rr_bytes = make_rtcp_rr_packet(kPeerSsrc, kVideoSsrc, 26u, 500u, lsr, dlsr);
  auto other_rr_bytes = make_rtcp_rr_packet(kPeerSsrc, 0xCAFEBABEu, 50u, 999u, lsr, dlsr);
  auto nack_bytes = make_rtcp_nack_packet(kPeerSsrc, kVideoSsrc, 480u, 0x0005u);  // 480, 481, 483

  rtc::message_vector incoming_msgs;
  auto msg_rr = rtc::make_message(rr_bytes.size(), rtc::Message::Control);
  std::memcpy(msg_rr->data(), rr_bytes.data(), rr_bytes.size());
  auto msg_other = rtc::make_message(other_rr_bytes.size(), rtc::Message::Control);
  std::memcpy(msg_other->data(), other_rr_bytes.data(), other_rr_bytes.size());
  auto msg_nack = rtc::make_message(nack_bytes.size(), rtc::Message::Control);
  std::memcpy(msg_nack->data(), nack_bytes.data(), nack_bytes.size());
  incoming_msgs.push_back(std::move(msg_rr));
  incoming_msgs.push_back(std::move(msg_other));
  incoming_msgs.push_back(std::move(msg_nack));

  handler.incoming(incoming_msgs, [](rtc::message_ptr) {});

  ASSERT_EQ(got_rrs.size(), 1u);
  EXPECT_EQ(got_rrs[0].media_ssrc, kVideoSsrc);
  EXPECT_EQ(got_rrs[0].fraction_lost, 26u);
  EXPECT_EQ(got_rrs[0].extended_highest_seq, 500u);
  EXPECT_EQ(got_rrs[0].lsr, lsr);
  EXPECT_EQ(got_rrs[0].dlsr, dlsr);
  EXPECT_EQ(got_nacks, (std::vector<std::uint16_t> {480u, 481u, 483u}));
  EXPECT_EQ(pli_count, 0);

  const std::string client = "test-webrtc-fast-abr-rr";
  abr::cleanup(client);
  abr::config_t cfg;
  cfg.enabled = true;
  cfg.min_bitrate_kbps = 2000;
  cfg.max_bitrate_kbps = 60000;
  cfg.mode = abr::mode_e::balanced;
  abr::enable(client, cfg, 50000, 100000);

  webrtc::fast_abr_tracker_t tracker(std::chrono::milliseconds(200), 40);
  const auto t0 = std::chrono::steady_clock::time_point {} + 10s;
  EXPECT_FALSE(tracker.evaluate(t0, 0, 0, 0).ready);

  const auto sample = tracker.evaluate(t0 + 250ms, 120, 0, 0, got_rrs[0], now_ntp);
  ASSERT_TRUE(sample.ready);
  EXPECT_GT(sample.effective_loss_pct, 10.0);
  EXPECT_NEAR(sample.rtt_ms, 25.0, 0.5);

  const auto res = webrtc::evaluate_fast_abr_sample(
    sample,
    true,
    false,
    client,
    50000,
    80.0,
    60.0,
    t0 + 250ms
  );
  EXPECT_TRUE(res.fed_to_abr);
  EXPECT_NEAR(res.rtt_ms, 25.0, 0.5);
  EXPECT_EQ(res.action.new_bitrate_kbps, 35000);  // 50000 * 0.7
  EXPECT_EQ(res.action.reason, "fallback: emergency_drop");

  abr::cleanup(client);
}

TEST(WebRtcTransportTest, FastAbrThresholdProtectsStaticDesktopAndProbeUpCadence) {
  const std::string client = "test-webrtc-fast-abr-nack";
  abr::cleanup(client);
  abr::config_t cfg;
  cfg.enabled = true;
  cfg.min_bitrate_kbps = 2000;
  cfg.max_bitrate_kbps = 60000;
  cfg.mode = abr::mode_e::balanced;
  abr::enable(client, cfg, 40000, 100000);

  webrtc::fast_abr_tracker_t tracker(std::chrono::milliseconds(200), 40);
  const auto t0 = std::chrono::steady_clock::time_point {} + 20s;
  EXPECT_FALSE(tracker.evaluate(t0, 0, 0, 0).ready);

  // Static desktop (< 40 delta packets) must not trigger even after >200ms with RTX activity.
  const auto idle = tracker.evaluate(t0 + 500ms, 20, 4, 1);
  EXPECT_FALSE(idle.ready);
  EXPECT_FALSE(webrtc::evaluate_fast_abr_sample(idle, true, false, client, 40000, 15.0, 60.0, t0 + 500ms).fed_to_abr);

  // <= 2.0% loss (e.g., 1/100 = 1.0% or 0%) must NOT feed abr::process_feedback so 1Hz probe-up cadence stays intact.
  const auto low_loss = tracker.evaluate(t0 + 800ms, 100, 1, 0);
  ASSERT_TRUE(low_loss.ready);
  EXPECT_DOUBLE_EQ(low_loss.effective_loss_pct, 1.0);
  EXPECT_FALSE(webrtc::evaluate_fast_abr_sample(low_loss, true, false, client, 40000, 15.0, 60.0, t0 + 800ms).fed_to_abr);

  // Repeated 0% fast evaluations must not advance ABR stable_ticks into a premature probe-up.
  for (int i = 1; i <= 5; ++i) {
    const auto clean = tracker.evaluate(
      t0 + 800ms + std::chrono::milliseconds(250 * i),
      static_cast<std::uint64_t>(100 + 60 * i),
      1,
      0
    );
    ASSERT_TRUE(clean.ready);
    EXPECT_DOUBLE_EQ(clean.effective_loss_pct, 0.0);
    EXPECT_FALSE(webrtc::evaluate_fast_abr_sample(clean, true, false, client, 40000, 15.0, 60.0, t0 + 800ms + std::chrono::milliseconds(250 * i)).fed_to_abr);
  }
  EXPECT_EQ(abr::process_feedback(client, {.packet_loss = 0.0, .rtt_ms = 15.0, .decode_fps = 60.0, .current_bitrate_kbps = 40000}, t0 + 3s).new_bitrate_kbps, 0);

  // NACK/RTX ratio > 2.0% (4/100 = 4.0%) with 0% RR triggers moderate drop (10%) and uses fallback_rtt_ms.
  webrtc::rtcp_rr_report_t clean_rr {};
  clean_rr.fraction_lost = 0;
  clean_rr.extended_highest_seq = 900;
  const auto rtx_spike = tracker.evaluate(t0 + 8500ms, 500, 4, 1, clean_rr, 0);
  ASSERT_TRUE(rtx_spike.ready);
  EXPECT_DOUBLE_EQ(rtx_spike.rr_loss_pct, 0.0);
  EXPECT_DOUBLE_EQ(rtx_spike.rtx_loss_pct, 4.0);
  EXPECT_DOUBLE_EQ(rtx_spike.effective_loss_pct, 4.0);

  // Guardrails: disabled ABR or active oversized-IDR backoff suppresses fast ABR dispatch.
  EXPECT_FALSE(webrtc::evaluate_fast_abr_sample(rtx_spike, false, false, client, 40000, 18.0, 60.0, t0 + 8500ms).fed_to_abr);
  EXPECT_FALSE(webrtc::evaluate_fast_abr_sample(rtx_spike, true, true, client, 40000, 18.0, 60.0, t0 + 8500ms).fed_to_abr);

  const auto mod = webrtc::evaluate_fast_abr_sample(rtx_spike, true, false, client, 40000, 18.0, 60.0, t0 + 8500ms);
  EXPECT_TRUE(mod.fed_to_abr);
  EXPECT_DOUBLE_EQ(mod.rtt_ms, 18.0);
  EXPECT_EQ(mod.action.new_bitrate_kbps, 36000);  // 40000 * 0.9
  EXPECT_EQ(mod.action.reason, "fallback: moderate_drop");

  abr::cleanup(client);
}

TEST(WebRtcTransportTest, Hevc4k120AndColorSpaceSdpAnswerNegotiation) {
  const std::string offer_sdp =
    "v=0\r\n"
    "o=- 123456 2 IN IP4 127.0.0.1\r\n"
    "s=-\r\n"
    "t=0 0\r\n"
    "m=video 9 UDP/TLS/RTP/SAVPF 98 99 100 101\r\n"
    "c=IN IP4 0.0.0.0\r\n"
    "a=mid:0\r\n"
    "a=recvonly\r\n"
    "a=extmap:5 http://www.webrtc.org/experiments/rtp-hdrext/playout-delay\r\n"
    "a=extmap:3 urn:ietf:params:rtp-hdrext:sdes:mid\r\n"
    "a=extmap:7 http://www.webrtc.org/experiments/rtp-hdrext/color-space\r\n"
    "a=rtpmap:98 H265/90000\r\n"
    "a=fmtp:98 profile-id=2;level-id=153\r\n"
    "a=rtpmap:99 rtx/90000\r\n"
    "a=fmtp:99 apt=98\r\n"
    "a=rtpmap:100 H265/90000\r\n"
    "a=fmtp:100 profile-id=1;tier-flag=0;level-id=153\r\n"
    "a=rtpmap:101 rtx/90000\r\n"
    "a=fmtp:101 apt=100\r\n";

  const rtc::Description offer(offer_sdp, rtc::Description::Type::Offer);
  webrtc::offer_video_info_t video_info {};
  webrtc::offer_audio_info_t audio_info {};
  webrtc::inspect_offer(offer, video_info, audio_info);

  EXPECT_TRUE(video_info.present);
  EXPECT_EQ(video_info.h265_pt, 100);
  EXPECT_EQ(video_info.h265_rtx_pt, 101);
  EXPECT_EQ(video_info.color_space_ext_id, 7u);

  const std::string answer_4k120 = webrtc::build_video_answer_media_sdp(
    video_info,
    webrtc::video_answer_sdp_options_t {
      .codec = webrtc::video_codec_e::hevc,
      .width = 3840,
      .height = 2160,
      .fps = 120,
      .video_ssrc = 0x11111111u,
      .video_rtx_ssrc = 0x22222222u,
      .cname = "test-v",
      .msid = "lumen-video-stream",
    }
  );
  EXPECT_NE(answer_4k120.find("a=fmtp:100 level-id=156;profile-id=1;tier-flag=0;tx-mode=SRST"), std::string::npos);
  EXPECT_NE(answer_4k120.find("a=fmtp:101 apt=100"), std::string::npos);
  EXPECT_NE(answer_4k120.find("a=extmap:7 http://www.webrtc.org/experiments/rtp-hdrext/color-space"), std::string::npos);

  auto no_cs_info = video_info;
  no_cs_info.color_space_ext_id = 0;
  const std::string answer_1080p60 = webrtc::build_video_answer_media_sdp(
    no_cs_info,
    webrtc::video_answer_sdp_options_t {
      .codec = webrtc::video_codec_e::hevc,
      .width = 1920,
      .height = 1080,
      .fps = 60,
    }
  );
  EXPECT_NE(answer_1080p60.find("a=fmtp:100 level-id=153;profile-id=1;tier-flag=0;tx-mode=SRST"), std::string::npos);
  EXPECT_EQ(answer_1080p60.find("color-space"), std::string::npos);
}

TEST(WebRtcTransportTest, IdrColorSpacePacketStampsOnlyMarkerIdrPacketsWithExistingExtensions) {
  auto built = webrtc::create_video_rtp_packetizer(webrtc::video_rtp_packetizer_config_t {
    .use_hevc = true,
    .codec = webrtc::video_codec_e::hevc,
    .ssrc = 0x12345678u,
    .cname = "test",
    .payload_type = 100,
    .packetsize = 1200,
    .playout_delay_ext_id = 5,
    .mid_ext_id = 3,
    .mid = "0",
  });
  ASSERT_TRUE(built.packetizer);

  // Build an Annex-B IDR larger than 1200B so multiple RTP packets are emitted (non-marker + marker).
  std::vector<std::uint8_t> idr_frame = {0x00, 0x00, 0x00, 0x01, 0x26, 0x01};
  idr_frame.insert(idr_frame.end(), 2800, 0xAB);
  auto idr_packets = webrtc::packetize_video_frame(*built.packetizer, 100, 90000, idr_frame.data(), idr_frame.size());
  ASSERT_GE(idr_packets.size(), 3u);

  const auto orig_first_size = idr_packets.front()->size();
  const auto orig_last_parsed = webrtc::parse_rtp_packet(idr_packets.back()->data(), idr_packets.back()->size());
  ASSERT_TRUE(orig_last_parsed.has_value());
  ASSERT_TRUE(orig_last_parsed->marker);
  const std::vector<std::byte> orig_last_payload(
    idr_packets.back()->begin() + static_cast<std::ptrdiff_t>(orig_last_parsed->payload_offset),
    idr_packets.back()->begin() + static_cast<std::ptrdiff_t>(orig_last_parsed->payload_offset + orig_last_parsed->payload_size)
  );

  // Non-marker packet, ext_id=0, and P-frame must never be stamped.
  EXPECT_FALSE(webrtc::stamp_idr_color_space_packet(*idr_packets.front(), true, 7, true));
  EXPECT_EQ(idr_packets.front()->size(), orig_first_size);
  EXPECT_FALSE(webrtc::stamp_idr_color_space_packet(*idr_packets.back(), false, 7, true));
  EXPECT_FALSE(webrtc::stamp_idr_color_space_packet(*idr_packets.back(), true, 0, true));

  // Marker-bearing IDR packet gets color-space stamped while preserving playout-delay, mid, and payload.
  ASSERT_TRUE(webrtc::stamp_idr_color_space_packet(*idr_packets.back(), true, 7, true));
  const auto stamped_parsed = webrtc::parse_rtp_packet(idr_packets.back()->data(), idr_packets.back()->size());
  ASSERT_TRUE(stamped_parsed.has_value());
  EXPECT_EQ(stamped_parsed->payload_size, orig_last_payload.size());
  EXPECT_TRUE(std::equal(
    orig_last_payload.begin(),
    orig_last_payload.end(),
    idr_packets.back()->begin() + static_cast<std::ptrdiff_t>(stamped_parsed->payload_offset)
  ));

  const auto exts = parse_one_byte_rtp_extensions(*idr_packets.back());
  ASSERT_TRUE(exts.contains(5));
  ASSERT_TRUE(exts.contains(3));
  ASSERT_TRUE(exts.contains(7));
  EXPECT_EQ(exts.at(3), (std::vector<std::uint8_t> {'0'}));
  EXPECT_EQ(exts.at(7), (std::vector<std::uint8_t> {0x01u, 0x01u, 0x01u, 0x20u}));

  // Updating in place for Limited Range flips RangeID from 2 (0x20) to 1 (0x10).
  ASSERT_TRUE(webrtc::stamp_idr_color_space_packet(*idr_packets.back(), true, 7, false));
  const auto exts_limited = parse_one_byte_rtp_extensions(*idr_packets.back());
  ASSERT_TRUE(exts_limited.contains(7));
  EXPECT_EQ(exts_limited.at(7), (std::vector<std::uint8_t> {0x01u, 0x01u, 0x01u, 0x10u}));

  // Verify zero-copy move cast pattern used by pacer_loop transfers buffer ownership cleanly.
  const auto *orig_ptr = idr_packets.back()->data();
  const auto orig_size = idr_packets.back()->size();
  rtc::binary moved = static_cast<rtc::binary &&>(*idr_packets.back());
  EXPECT_EQ(moved.data(), orig_ptr);
  EXPECT_EQ(moved.size(), orig_size);
  EXPECT_TRUE(idr_packets.back()->empty());
}
#endif



