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
#include <thread>
#include <vector>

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

  // Extreme OOM-guard cap still bounds memory even if packets arrived in a single instant.
  EXPECT_FALSE(webrtc::is_pacer_backlog_exceeded(2048, 1ms));
  EXPECT_TRUE(webrtc::is_pacer_backlog_exceeded(2049, 1ms));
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


