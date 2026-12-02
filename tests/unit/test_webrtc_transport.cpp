/**
 * @file tests/unit/test_webrtc_transport.cpp
 * @brief Unit tests for WebRTC transport helpers, RFC 4588 RTX, frame gating, ABR RTT inflation, and Origin checks.
 */

#include "src/abr.h"
#include "src/rtsp.h"
#include "src/stream.h"
#include "src/webrtc_transport.h"
#include "tests/tests_common.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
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

TEST(WebRtcTransportTest, AbrRttInflationTriggersBitrateReduction) {
  const std::string client = "test-webrtc-rtt-client";
  abr::cleanup(client);

  abr::config_t cfg;
  cfg.enabled = true;
  cfg.min_bitrate_kbps = 2000;
  cfg.max_bitrate_kbps = 40000;
  cfg.mode = abr::mode_e::low_latency;
  abr::enable(client, cfg, 30000, 50000);

  const auto t0 = std::chrono::steady_clock::time_point {} + 10s;

  // Establish 10ms baseline RTT with 0% loss.
  auto base = abr::process_feedback(client, {.packet_loss = 0.0, .rtt_ms = 10.0}, t0);
  EXPECT_EQ(base.new_bitrate_kbps, 0);

  // First inflated RTT tick (40ms): holds steady without probing up.
  auto spike1 = abr::process_feedback(client, {.packet_loss = 0.0, .rtt_ms = 40.0}, t0 + 1s);
  EXPECT_EQ(spike1.new_bitrate_kbps, 0);

  // Second consecutive inflated RTT tick (42ms): triggers RTT inflation bitrate drop.
  auto spike2 = abr::process_feedback(client, {.packet_loss = 0.0, .rtt_ms = 42.0}, t0 + 2s);
  EXPECT_LT(spike2.new_bitrate_kbps, 30000);
  EXPECT_GT(spike2.new_bitrate_kbps, 0);
  EXPECT_EQ(spike2.reason, "fallback: rtt_inflation");

  // Severe RTT spike (120ms) bypasses cooldown with emergency drop.
  auto severe = abr::process_feedback(client, {.packet_loss = 0.0, .rtt_ms = 120.0}, t0 + 3s);
  EXPECT_LT(severe.new_bitrate_kbps, spike2.new_bitrate_kbps);
  EXPECT_GT(severe.new_bitrate_kbps, 0);
  EXPECT_EQ(severe.reason, "fallback: rtt_emergency_drop");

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
