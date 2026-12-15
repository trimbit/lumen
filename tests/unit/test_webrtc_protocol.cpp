/**
 * @file tests/unit/test_webrtc_protocol.cpp
 * @brief Host-independent unit tests for shared WebRTC protocol, SDP, ICE/TURN, and RTP/RTCP/RTX cores.
 */

#include "src/webrtc/webrtc_protocol.h"
#include "src/webrtc/webrtc_rtp.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
#include <limits>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

#if !defined(SUNSHINE_ENABLE_WEBRTC) || SUNSHINE_ENABLE_WEBRTC
  #include <rtc/rtc.hpp>
#endif

using namespace std::chrono_literals;

namespace {
  std::vector<std::byte> make_test_rtp_packet(
    std::uint8_t pt,
    bool marker,
    std::uint16_t seq,
    std::uint32_t ts,
    std::uint32_t ssrc,
    const std::vector<std::uint8_t> &payload
  ) {
    return webrtc::build_opus_rtp_packet(pt, marker, seq, ts, ssrc, payload.data(), payload.size());
  }

  std::vector<std::byte> make_test_remb_packet(
    std::uint32_t media_ssrc,
    std::uint8_t exp,
    std::uint32_t mantissa
  ) {
    std::vector<std::byte> pkt(24, std::byte {0});
    pkt[0] = static_cast<std::byte>(0x80u | 15u);  // V=2, FMT=15
    pkt[1] = static_cast<std::byte>(206u);  // PSFB
    webrtc::write_be16(pkt.data() + 2, 5u);  // 6 words - 1
    webrtc::write_be32(pkt.data() + 4, 0x11111111u);
    webrtc::write_be32(pkt.data() + 8, 0u);
    pkt[12] = static_cast<std::byte>('R');
    pkt[13] = static_cast<std::byte>('E');
    pkt[14] = static_cast<std::byte>('M');
    pkt[15] = static_cast<std::byte>('B');
    pkt[16] = static_cast<std::byte>(1u);  // 1 SSRC
    pkt[17] = static_cast<std::byte>(((exp & 0x3Fu) << 2) | ((mantissa >> 16) & 0x03u));
    pkt[18] = static_cast<std::byte>((mantissa >> 8) & 0xFFu);
    pkt[19] = static_cast<std::byte>(mantissa & 0xFFu);
    webrtc::write_be32(pkt.data() + 20, media_ssrc);
    return pkt;
  }

  std::vector<std::byte> make_test_nack_packet(
    std::uint32_t media_ssrc,
    std::uint16_t pid,
    std::uint16_t blp
  ) {
    std::vector<std::byte> pkt(16, std::byte {0});
    pkt[0] = static_cast<std::byte>(0x80u | 1u);  // V=2, FMT=1 (Generic NACK)
    pkt[1] = static_cast<std::byte>(205u);  // RTPFB
    webrtc::write_be16(pkt.data() + 2, 3u);  // 4 words - 1
    webrtc::write_be32(pkt.data() + 4, 0x22222222u);
    webrtc::write_be32(pkt.data() + 8, media_ssrc);
    webrtc::write_be16(pkt.data() + 12, pid);
    webrtc::write_be16(pkt.data() + 14, blp);
    return pkt;
  }

#if !defined(SUNSHINE_ENABLE_WEBRTC) || SUNSHINE_ENABLE_WEBRTC
  std::vector<std::byte> make_test_pli_packet(std::uint32_t media_ssrc, std::uint8_t fmt = 1u) {
    std::vector<std::byte> pkt(12, std::byte {0});
    pkt[0] = static_cast<std::byte>(0x80u | (fmt & 0x1Fu));
    pkt[1] = static_cast<std::byte>(206u);  // PSFB
    webrtc::write_be16(pkt.data() + 2, 2u);  // 3 words - 1
    webrtc::write_be32(pkt.data() + 4, 0x33333333u);
    webrtc::write_be32(pkt.data() + 8, media_ssrc);
    return pkt;
  }
#endif

  std::vector<std::byte> make_test_rr_packet(
    std::uint32_t sender_ssrc,
    std::uint32_t media_ssrc,
    std::uint8_t fraction_lost,
    std::int32_t cumulative_lost,
    std::uint32_t ext_highest_seq,
    std::uint32_t jitter,
    std::uint32_t lsr,
    std::uint32_t dlsr
  ) {
    std::vector<std::byte> pkt(32, std::byte {0});
    pkt[0] = static_cast<std::byte>(0x80u | 1u);  // V=2, RC=1
    pkt[1] = static_cast<std::byte>(201u);  // RR
    webrtc::write_be16(pkt.data() + 2, 7u);  // 8 words - 1
    webrtc::write_be32(pkt.data() + 4, sender_ssrc);
    webrtc::write_be32(pkt.data() + 8, media_ssrc);
    pkt[12] = static_cast<std::byte>(fraction_lost);
    const auto lost24 = static_cast<std::uint32_t>(cumulative_lost) & 0xFFFFFFu;
    pkt[13] = static_cast<std::byte>((lost24 >> 16) & 0xFFu);
    pkt[14] = static_cast<std::byte>((lost24 >> 8) & 0xFFu);
    pkt[15] = static_cast<std::byte>(lost24 & 0xFFu);
    webrtc::write_be32(pkt.data() + 16, ext_highest_seq);
    webrtc::write_be32(pkt.data() + 20, jitter);
    webrtc::write_be32(pkt.data() + 24, lsr);
    webrtc::write_be32(pkt.data() + 28, dlsr);
    return pkt;
  }
}  // namespace

TEST(WebRtcProtocolTest, AsciiBinaryBase64AndNtpHelpers) {
  EXPECT_EQ(webrtc::to_lower_ascii("HeVc-H264"), "hevc-h264");
  EXPECT_EQ(webrtc::trim_ascii(" \t\r\nhello world \n "), "hello world");
  EXPECT_TRUE(webrtc::iequals_ascii("Goog-REMB", "goog-remb"));
  EXPECT_FALSE(webrtc::iequals_ascii("abc", "abcd"));
  EXPECT_TRUE(webrtc::ends_with_icase("device.LOCAL", ".local"));
  EXPECT_FALSE(webrtc::ends_with_icase("a", ".local"));

  std::byte buf[8] {};
  webrtc::write_be16(buf, 0xABCDu);
  EXPECT_EQ(webrtc::read_be16(buf), 0xABCDu);
  webrtc::write_be32(buf, 0x12345678u);
  EXPECT_EQ(webrtc::read_be32(buf), 0x12345678u);
  webrtc::write_be64(buf, 0x0102030405060708ULL);
  EXPECT_EQ(webrtc::read_be32(buf), 0x01020304u);
  EXPECT_EQ(webrtc::read_be32(buf + 4), 0x05060708u);

  const std::vector<std::uint8_t> raw {'L', 'u', 'm', 'e', 'n', 0x00, 0xFF, 0x7F};
  const std::string encoded = webrtc::base64_encode(raw.data(), raw.size());
  EXPECT_EQ(encoded, "THVtZW4A/38=");
  const auto decoded = webrtc::base64_decode(encoded);
  ASSERT_TRUE(decoded.has_value());
  EXPECT_EQ(*decoded, raw);
  EXPECT_FALSE(webrtc::base64_decode("bad$char!").has_value());

  const std::uint64_t ntp = webrtc::current_ntp_timestamp();
  EXPECT_GT(ntp >> 32, 3900000000ULL);
}

TEST(WebRtcProtocolTest, SameOriginAndAuthorityParsing) {
  EXPECT_TRUE(webrtc::is_same_origin("https://localhost:47990", "localhost:47990"));
  EXPECT_TRUE(webrtc::is_same_origin("HTTPS://Example.COM:443", "example.com"));
  EXPECT_TRUE(webrtc::is_same_origin("https://[::1]:47990", "[::1]:47990"));
  EXPECT_FALSE(webrtc::is_same_origin("http://localhost:47990", "localhost:47990"));
  EXPECT_FALSE(webrtc::is_same_origin("https://evil.com", "localhost:47990"));
  EXPECT_FALSE(webrtc::is_same_origin("https://localhost:47990/path", "localhost:47990"));
  EXPECT_FALSE(webrtc::is_same_origin("https://user@localhost:47990", "localhost:47990"));
  EXPECT_FALSE(webrtc::parse_authority("::1").valid);
  EXPECT_FALSE(webrtc::parse_authority("host:abc").valid);
}

TEST(WebRtcProtocolTest, SdpCleaningFmtpAndProfileRanking) {
  EXPECT_EQ(webrtc::parse_apt_from_fmtps({"apt=96", "rtx-time=3000"}), 96);
  EXPECT_EQ(webrtc::parse_apt_from_fmtps({"foo=bar;apt=102;baz=1"}), 102);
  EXPECT_EQ(webrtc::parse_apt_from_fmtps({"rtx-time=3000"}), -1);

  EXPECT_TRUE(webrtc::has_rtcp_fb({" nack ", "GOOG-REMB"}, "goog-remb"));
  EXPECT_FALSE(webrtc::has_rtcp_fb({"nack pli"}, "goog-remb"));

  EXPECT_EQ(webrtc::h264_profile_rank("profile-level-id=640032;packetization-mode=1"), 4);
  EXPECT_EQ(webrtc::h264_profile_rank("profile-level-id=4d0032;packetization-mode=1"), 3);
  EXPECT_EQ(webrtc::h264_profile_rank("profile-level-id=42e01f;packetization-mode=1"), 2);
  EXPECT_EQ(webrtc::h264_profile_rank("packetization-mode=1"), 1);

  EXPECT_EQ(webrtc::hevc_profile_rank("level-id=153;profile-id=1;tier-flag=0"), 3);
  EXPECT_EQ(webrtc::hevc_profile_rank("level-id=153;tier-flag=0"), 2);
  EXPECT_EQ(webrtc::hevc_profile_rank(""), 2);
  EXPECT_EQ(webrtc::hevc_profile_rank("profile-id=2"), 1);
  EXPECT_EQ(webrtc::hevc_profile_rank("profile-id=4"), 1);
  EXPECT_EQ(webrtc::hevc_profile_rank("profile-id=10"), 1);

  EXPECT_EQ(webrtc::kHevcFmtp, "level-id=153;profile-id=1;tier-flag=0;tx-mode=SRST");
  EXPECT_EQ(webrtc::select_hevc_answer_fmtp(1920, 1080, 60), "level-id=153;profile-id=1;tier-flag=0;tx-mode=SRST");
  EXPECT_EQ(webrtc::select_hevc_answer_fmtp(3840, 2160, 60), "level-id=153;profile-id=1;tier-flag=0;tx-mode=SRST");
  EXPECT_EQ(webrtc::select_hevc_answer_fmtp(3840, 2160, 120), "level-id=156;profile-id=1;tier-flag=0;tx-mode=SRST");
  EXPECT_EQ(webrtc::select_hevc_answer_fmtp(2560, 1440, 240), "level-id=156;profile-id=1;tier-flag=0;tx-mode=SRST");
  EXPECT_EQ(webrtc::select_hevc_answer_fmtp(3840, 2160, 144), "level-id=183;profile-id=1;tier-flag=0;tx-mode=SRST");
  EXPECT_EQ(webrtc::select_hevc_answer_fmtp(7680, 4320, 30), "level-id=180;profile-id=1;tier-flag=0;tx-mode=SRST");
  EXPECT_EQ(webrtc::select_hevc_answer_fmtp(7680, 4320, 60), "level-id=183;profile-id=1;tier-flag=0;tx-mode=SRST");
  EXPECT_EQ(webrtc::select_hevc_answer_fmtp(7680, 4320, 120), "level-id=186;profile-id=1;tier-flag=0;tx-mode=SRST");

  const std::string sdp =
    "v=0\r\n"
    "o=- 1 2 IN IP4 127.0.0.1\r\n"
    "a=candidate:1 1 udp 1 abc.local 5000 typ host\r\n"
    "a=candidate:2 1 udp 2 10.0.0.5 5001 typ host\r\n";
  const std::string stripped = webrtc::strip_mdns_candidates(sdp);
  EXPECT_EQ(stripped.find(".local"), std::string::npos);
  EXPECT_NE(stripped.find("10.0.0.5"), std::string::npos);
}

TEST(WebRtcProtocolTest, JsonHelpersControlStatsAudioIdentityAndIce) {
  const nlohmann::json j = {
    {"s", "ok"},
    {"i", 42},
    {"u", 99u},
    {"f", 3.5},
    {"b", true},
    {"nullField", nullptr},
  };
  EXPECT_EQ(webrtc::json_string_or(j, "s", "d"), "ok");
  EXPECT_EQ(webrtc::json_string_or(j, "nullField", "d"), "d");
  EXPECT_EQ(webrtc::json_int_or(j, "i", -1), 42);
  EXPECT_EQ(webrtc::json_int_or(j, "u", -1), 99);
  EXPECT_EQ(webrtc::json_int_or(j, "f", -1), 3);
  EXPECT_EQ(webrtc::json_int_or(j, "nullField", -1), -1);
  EXPECT_DOUBLE_EQ(webrtc::json_double_or(j, "f", 0.0), 3.5);
  EXPECT_TRUE(webrtc::json_bool_or(j, "b", false));
  EXPECT_FALSE(webrtc::json_bool_or(j, "nullField", false));

  const auto stats = webrtc::parse_control_stats_json(
    R"({"rttMs":12.5,"lossPct":null,"fps":59.9,"videoWidth":1920,"videoHeight":1080,"iceRoute":"relay"})"
  );
  ASSERT_TRUE(stats.has_value());
  EXPECT_DOUBLE_EQ(stats->rtt_ms, 12.5);
  EXPECT_DOUBLE_EQ(stats->loss_pct, 0.0);
  EXPECT_EQ(stats->video_width, 1920);
  EXPECT_EQ(stats->ice_route, "relay");
  EXPECT_FALSE(webrtc::parse_control_stats_json("not json").has_value());
  EXPECT_FALSE(webrtc::parse_control_stats_json("[1,2,3]").has_value());

  const auto a40 = webrtc::normalize_audio_settings(256, 40, true, false);
  EXPECT_EQ(a40.packet_duration_ms, 40);
  EXPECT_EQ(a40.bitrate_kbps, 128);
  EXPECT_FALSE(a40.silence_suppression);

  EXPECT_EQ(webrtc::sanitize_client_id("  valid_Client-1234  "), "valid_Client-1234");
  EXPECT_EQ(webrtc::sanitize_client_id("short"), "");
  EXPECT_EQ(webrtc::sanitize_client_id("bad/client!id"), "");
  EXPECT_EQ(webrtc::normalize_custom_screen_mode(3), 3);
  EXPECT_EQ(webrtc::normalize_custom_screen_mode(9), -1);

  const auto id = webrtc::resolve_launch_identity("browser_id_01", "fallback-uuid");
  EXPECT_EQ(id.client_cert_uuid, "browser_id_01");
  EXPECT_EQ(id.client_name, "Web-browser_");
  EXPECT_EQ(id.unique_id, "webrtc-browser_id_01");

  const auto pr = webrtc::parse_port_range("48100-48120");
  ASSERT_TRUE(pr.has_value());
  EXPECT_EQ(pr->begin, 48100u);
  EXPECT_EQ(pr->end, 48120u);
  EXPECT_FALSE(webrtc::parse_port_range("80-90").has_value());
  EXPECT_FALSE(webrtc::parse_port_range("48200-48100").has_value());

  const auto creds_600 = webrtc::generate_turn_rest_credentials("topsecret", 1700000000, 600, "lumen");
  EXPECT_EQ(creds_600.first, "1700000600:lumen");
  EXPECT_FALSE(creds_600.second.empty());
  const auto creds_default = webrtc::generate_turn_rest_credentials("topsecret", 1700000000, 3600, "lumen");
  EXPECT_EQ(creds_default.first, "1700003600:lumen");

  const auto ice = webrtc::resolve_ice_servers(
    "stun:stun.example.com:3478, turn://inlineu:inlinep@turn.example.com:3478?transport=udp",
    "staticu",
    "staticp",
    "topsecret",
    1700000000
  );
  ASSERT_EQ(ice.size(), 2u);
  EXPECT_EQ(ice[0].url, "stun:stun.example.com:3478");
  EXPECT_FALSE(ice[0].is_turn);
  EXPECT_EQ(ice[1].url, "turn:turn.example.com:3478?transport=udp");
  EXPECT_TRUE(ice[1].is_turn);
  EXPECT_EQ(ice[1].username, creds_default.first);
  EXPECT_EQ(ice[1].credential, creds_default.second);
}

TEST(WebRtcRtpTest, RtcpParsersSenderReportOpusAndAnnexBSplit) {
  const auto remb_pkt = make_test_remb_packet(0x12345678u, 4u, 100000u);
  const auto remb = webrtc::parse_rtcp_remb_bps(remb_pkt.data(), remb_pkt.size(), 0x12345678u);
  ASSERT_TRUE(remb.has_value());
  EXPECT_EQ(*remb, 1600000ULL);
  EXPECT_FALSE(webrtc::parse_rtcp_remb_bps(remb_pkt.data(), remb_pkt.size(), 0x99999999u).has_value());

  // PID=65535 with BLP bits 0 and 2 -> 65535, 0, 2 (wraparound test)
  const auto nack_pkt = make_test_nack_packet(0x12345678u, 65535u, 0x0005u);
  const auto seqs = webrtc::parse_rtcp_nack_seqs(nack_pkt.data(), nack_pkt.size(), 0x12345678u);
  ASSERT_EQ(seqs.size(), 3u);
  EXPECT_EQ(seqs[0], 65535u);
  EXPECT_EQ(seqs[1], 0u);
  EXPECT_EQ(seqs[2], 2u);
  EXPECT_TRUE(webrtc::parse_rtcp_nack_seqs(nack_pkt.data(), nack_pkt.size(), 0xDEADBEEFu).empty());

  const auto rr_pkt = make_test_rr_packet(0xAAAAu, 0x12345678u, 12u, -5, 999u, 44u, 0x11223344u, 0x55667788u);
  const auto rr = webrtc::parse_rtcp_receiver_report(rr_pkt.data(), rr_pkt.size(), 0x12345678u);
  ASSERT_TRUE(rr.has_value());
  EXPECT_EQ(rr->sender_ssrc, 0xAAAAu);
  EXPECT_EQ(rr->fraction_lost, 12u);
  EXPECT_EQ(rr->cumulative_lost, -5);
  EXPECT_EQ(rr->extended_highest_seq, 999u);
  EXPECT_EQ(rr->jitter, 44u);
  EXPECT_EQ(rr->lsr, 0x11223344u);
  EXPECT_EQ(rr->dlsr, 0x55667788u);

  const auto sr = webrtc::build_rtcp_sender_report(0x10203040u, 0x0102030405060708ULL, 90000u, 10u, 12000u);
  ASSERT_EQ(sr.size(), 28u);
  EXPECT_EQ(std::to_integer<std::uint8_t>(sr[0]), 0x80u);
  EXPECT_EQ(std::to_integer<std::uint8_t>(sr[1]), 200u);
  EXPECT_EQ(webrtc::read_be16(sr.data() + 2), 6u);
  EXPECT_EQ(webrtc::read_be32(sr.data() + 4), 0x10203040u);
  EXPECT_EQ(webrtc::read_be32(sr.data() + 16), 90000u);
  EXPECT_EQ(webrtc::read_be32(sr.data() + 20), 10u);
  EXPECT_EQ(webrtc::read_be32(sr.data() + 24), 12000u);

  const std::vector<std::uint8_t> opus_payload {0xF8u, 0x01u, 0x02u, 0x03u};
  auto opus_rtp = make_test_rtp_packet(111u, true, 77u, 48000u, 0xCAFEBABEu, opus_payload);
  const auto parsed = webrtc::parse_rtp_packet(opus_rtp.data(), opus_rtp.size());
  ASSERT_TRUE(parsed.has_value());
  EXPECT_EQ(parsed->payload_type, 111u);
  EXPECT_TRUE(parsed->marker);
  EXPECT_EQ(parsed->seq, 77u);
  EXPECT_EQ(parsed->timestamp, 48000u);
  EXPECT_EQ(parsed->ssrc, 0xCAFEBABEu);
  EXPECT_EQ(parsed->payload_offset, 12u);
  EXPECT_EQ(parsed->payload_size, 4u);

  const std::vector<std::uint8_t> annexb {
    0x00, 0x00, 0x00, 0x01, 0x67, 0x42, 0x1F,
    0x00, 0x00, 0x01, 0x68, 0xCE,
    0x00, 0x00, 0x00, 0x01, 0x65, 0x88, 0x84, 0x21
  };
  const auto nals = webrtc::split_annexb_nal_units(annexb.data(), annexb.size());
  ASSERT_EQ(nals.size(), 3u);
  EXPECT_EQ(nals[0].start_code_len, 4u);
  EXPECT_EQ(nals[0].size, 3u);
  EXPECT_EQ(nals[0].data[0], 0x67u);
  EXPECT_EQ(nals[1].start_code_len, 3u);
  EXPECT_EQ(nals[1].size, 2u);
  EXPECT_EQ(nals[1].data[0], 0x68u);
  EXPECT_EQ(nals[2].start_code_len, 4u);
  EXPECT_EQ(nals[2].size, 4u);
  EXPECT_EQ(nals[2].data[0], 0x65u);
}

TEST(WebRtcRtpTest, AbsSendTimeRtxCacheClockUnwrapperAndGate) {
  auto pkt = make_test_rtp_packet(96u, true, 500u, 90000u, 0x11223344u, {0x65u, 0xAAu, 0xBBu});
  ASSERT_TRUE(webrtc::stamp_abs_send_time_extension(pkt, 3u, 0x123456u));
  EXPECT_EQ(pkt.size(), 12u + 8u + 3u);
  ASSERT_TRUE(webrtc::stamp_abs_send_time_extension(pkt, 3u, 0x654321u));
  EXPECT_EQ(pkt.size(), 12u + 8u + 3u);  // updated in-place

  webrtc::rtx_packet_cache_t cache(32, 30ms);
  const auto t0 = std::chrono::steady_clock::time_point {1000ms};
  cache.store(500u, pkt, t0);
  std::uint16_t rtx_seq = 10u;
  bool missed = false;
  const auto rtx = cache.build_rtx(500u, 97u, 0x55667788u, rtx_seq, true, missed, t0);
  ASSERT_TRUE(rtx.has_value());
  EXPECT_FALSE(missed);
  EXPECT_EQ(rtx_seq, 11u);
  EXPECT_EQ(rtx->size(), pkt.size() + 2u);
  EXPECT_EQ(webrtc::read_be16(rtx->data() + 2), 10u);
  EXPECT_EQ(webrtc::read_be32(rtx->data() + 8), 0x55667788u);
  EXPECT_EQ(webrtc::read_be16(rtx->data() + 20), 500u);  // OSN after 12B fixed + 8B ext

  // Cooldown suppresses immediate duplicate retransmit
  EXPECT_FALSE(cache.build_rtx(500u, 97u, 0x55667788u, rtx_seq, true, missed, t0 + 10ms).has_value());
  EXPECT_FALSE(missed);

  webrtc::rtp_timestamp_unwrapper_t unwrapper(48000u);
  EXPECT_EQ(unwrapper.to_timestamp_ms(0xFFFFFF00u), 0u);
  EXPECT_EQ(unwrapper.to_timestamp_ms(0x000002C0u), 20u);  // +960 samples across 32-bit wrap

  webrtc::audio_rtp_clock_t clock(1000u, 100ms);
  const auto f0 = clock.next(20, t0);
  EXPECT_EQ(f0.timestamp, 1000u);
  EXPECT_TRUE(f0.marker);
  const auto f1 = clock.next(20, t0 + 20ms);
  EXPECT_EQ(f1.timestamp, 1960u);
  EXPECT_FALSE(f1.marker);
  const auto f2 = clock.next(20, t0 + 220ms);
  EXPECT_TRUE(f2.marker);
  EXPECT_GT(f2.timestamp, f1.timestamp + 960u);
}

TEST(WebRtcRtpTest, ColorSpaceExtensionStampsAndUpdatesAcrossLayouts) {
  // Plain RTP packet without prior extensions: 4B color-space requires 2 words (8B body + 4B hdr = 12B).
  const std::vector<std::uint8_t> payload {0x65u, 0x01u, 0x02u, 0x03u, 0x04u};
  auto pkt = make_test_rtp_packet(98u, true, 100u, 90000u, 0xAABBCCDDu, payload);

  EXPECT_FALSE(webrtc::stamp_color_space_extension(pkt, 0u, true));
  EXPECT_FALSE(webrtc::stamp_color_space_extension(pkt, 15u, true));
  EXPECT_EQ(pkt.size(), 12u + payload.size());

  ASSERT_TRUE(webrtc::stamp_color_space_extension(pkt, 6u, true));
  ASSERT_EQ(pkt.size(), 12u + 12u + payload.size());
  EXPECT_EQ(std::to_integer<std::uint8_t>(pkt[0]) & 0x10u, 0x10u);
  EXPECT_EQ(webrtc::read_be16(pkt.data() + 12), 0xBEDEu);
  EXPECT_EQ(webrtc::read_be16(pkt.data() + 14), 2u);
  EXPECT_EQ(std::to_integer<std::uint8_t>(pkt[16]), (6u << 4) | 3u);
  EXPECT_EQ(std::to_integer<std::uint8_t>(pkt[17]), 1u);
  EXPECT_EQ(std::to_integer<std::uint8_t>(pkt[18]), 1u);
  EXPECT_EQ(std::to_integer<std::uint8_t>(pkt[19]), 1u);
  EXPECT_EQ(std::to_integer<std::uint8_t>(pkt[20]), 0x20u);  // Full range (2 << 4)

  // In-place update to limited range keeps exact packet size and payload.
  ASSERT_TRUE(webrtc::stamp_color_space_extension(pkt, 6u, false));
  ASSERT_EQ(pkt.size(), 12u + 12u + payload.size());
  EXPECT_EQ(std::to_integer<std::uint8_t>(pkt[20]), 0x10u);  // Limited range (1 << 4)
  const auto parsed_plain = webrtc::parse_rtp_packet(pkt.data(), pkt.size());
  ASSERT_TRUE(parsed_plain.has_value());
  EXPECT_EQ(parsed_plain->payload_offset, 24u);
  EXPECT_EQ(parsed_plain->payload_size, payload.size());

  // Packet with an exact 1-word (0 free bytes) extension grows by 2 words when appending 4B color-space.
  auto pkt_full_word = make_test_rtp_packet(98u, false, 101u, 90000u, 0xAABBCCDDu, payload);
  ASSERT_TRUE(webrtc::stamp_abs_send_time_extension(pkt_full_word, 3u, 0x112233u));
  ASSERT_EQ(pkt_full_word.size(), 12u + 8u + payload.size());
  ASSERT_TRUE(webrtc::stamp_color_space_extension(pkt_full_word, 6u, true));
  ASSERT_EQ(pkt_full_word.size(), 12u + 16u + payload.size());
  EXPECT_EQ(webrtc::read_be16(pkt_full_word.data() + 14), 3u);
  const auto parsed_grown = webrtc::parse_rtp_packet(pkt_full_word.data(), pkt_full_word.size());
  ASSERT_TRUE(parsed_grown.has_value());
  EXPECT_EQ(parsed_grown->payload_offset, 28u);
  EXPECT_EQ(parsed_grown->payload_size, payload.size());
}

TEST(WebRtcRtpTest, FastAbrTrackerHandlesStaticDesktopRtxRrAndRtt) {
  webrtc::fast_abr_tracker_t tracker;
  const auto t0 = std::chrono::steady_clock::time_point {1000ms};

  // First call establishes baseline.
  const auto s0 = tracker.evaluate(t0, 100u, 0u, 0u);
  EXPECT_FALSE(s0.ready);

  // Elapsed < 200ms is not ready even with >= 40 packets.
  const auto s_short = tracker.evaluate(t0 + 150ms, 160u, 10u, 0u);
  EXPECT_FALSE(s_short.ready);

  // Elapsed >= 200ms but delta_packets < 40 (static desktop) must suppress drops.
  webrtc::fast_abr_tracker_t static_tracker;
  EXPECT_FALSE(static_tracker.evaluate(t0, 100u, 0u, 0u).ready);
  const auto s_static = static_tracker.evaluate(t0 + 300ms, 115u, 6u, 2u);
  EXPECT_FALSE(s_static.ready);
  EXPECT_EQ(s_static.delta_packets, 15u);

  // >= 200ms and >= 40 packets computes RTX ratio and RR loss + compact NTP RTT.
  // Set lsr = 0x10000000, now_compact = 0x10008000 (0.5s), dlsr = 0x00004000 (0.25s) -> RTT = 250ms.
  webrtc::rtcp_rr_report_t rr1 {};
  rr1.fraction_lost = 26u;  // 26 * 100 / 256 = 10.15625%
  rr1.extended_highest_seq = 200u;
  rr1.lsr = 0x10000000u;
  rr1.dlsr = 0x00004000u;
  const std::uint64_t ntp1 = std::uint64_t {0x10008000u} << 16;

  const auto s1 = tracker.evaluate(t0 + 250ms, 200u, 5u, 1u, rr1, ntp1);
  ASSERT_TRUE(s1.ready);
  EXPECT_EQ(s1.delta_packets, 100u);
  EXPECT_DOUBLE_EQ(s1.rtx_loss_pct, 6.0);
  EXPECT_NEAR(s1.rr_loss_pct, 26.0 * 100.0 / 256.0, 1e-9);
  EXPECT_NEAR(s1.effective_loss_pct, s1.rr_loss_pct, 1e-9);
  EXPECT_NEAR(s1.rtt_ms, 250.0, 1e-6);

  // Duplicate and backwards RR extended_highest_seq are ignored; high RTX ratio drives effective_loss_pct.
  const auto s2 = tracker.evaluate(t0 + 500ms, 300u, 15u, 3u, rr1, ntp1);
  ASSERT_TRUE(s2.ready);
  EXPECT_EQ(s2.delta_packets, 100u);
  EXPECT_DOUBLE_EQ(s2.rr_loss_pct, 0.0);
  EXPECT_DOUBLE_EQ(s2.rtt_ms, 0.0);
  EXPECT_DOUBLE_EQ(s2.rtx_loss_pct, 12.0);
  EXPECT_DOUBLE_EQ(s2.effective_loss_pct, 12.0);

  webrtc::rtcp_rr_report_t rr_backwards = rr1;
  rr_backwards.extended_highest_seq = 150u;
  rr_backwards.fraction_lost = 128u;
  const auto s3 = tracker.evaluate(t0 + 750ms, 400u, 15u, 3u, rr_backwards, ntp1);
  ASSERT_TRUE(s3.ready);
  EXPECT_DOUBLE_EQ(s3.rr_loss_pct, 0.0);
  EXPECT_DOUBLE_EQ(s3.effective_loss_pct, 0.0);

  // RR arriving during an unready sub-tick is retained until the window becomes ready.
  webrtc::rtcp_rr_report_t rr_sub {};
  rr_sub.fraction_lost = 16u;
  rr_sub.extended_highest_seq = 420u;
  rr_sub.lsr = 0xFFFF8000u;  // Wraparound across 2^32 boundary
  rr_sub.dlsr = 0x00004000u;  // 0.25s
  const std::uint64_t ntp_wrap = std::uint64_t {0x00008000u} << 16;  // 1.0s after lsr -> RTT = 750ms
  EXPECT_FALSE(tracker.evaluate(t0 + 850ms, 420u, 15u, 3u, rr_sub, ntp_wrap).ready);
  const auto s4 = tracker.evaluate(t0 + 1000ms, 460u, 15u, 3u);
  ASSERT_TRUE(s4.ready);
  EXPECT_NEAR(s4.rr_loss_pct, 16.0 * 100.0 / 256.0, 1e-9);
  EXPECT_NEAR(s4.rtt_ms, 750.0, 1e-6);

  // Clamp/reject invalid or wrapped RTT cases cleanly.
  EXPECT_DOUBLE_EQ(webrtc::fast_abr_tracker_t::compute_rr_rtt_ms(0u, 0u, 0x10000000u), 0.0);
  EXPECT_DOUBLE_EQ(webrtc::fast_abr_tracker_t::compute_rr_rtt_ms(0x10000000u, 0u, 0u), 0.0);
  EXPECT_DOUBLE_EQ(webrtc::fast_abr_tracker_t::compute_rr_rtt_ms(0x10001000u, 0u, 0x10000000u), 0.0);
  EXPECT_DOUBLE_EQ(webrtc::fast_abr_tracker_t::compute_rr_rtt_ms(0x10000000u, 0x00010000u, 0x10008000u), 0.0);
  EXPECT_DOUBLE_EQ(webrtc::fast_abr_tracker_t::compute_rr_rtt_ms(0x10000000u, 0u, 0x50000000u), 0.0);
}

#if !defined(SUNSHINE_ENABLE_WEBRTC) || SUNSHINE_ENABLE_WEBRTC
TEST(WebRtcRtpTest, VideoPacketizerAndRtcpHandlerDispatchCallbacks) {
  auto h264 = webrtc::create_video_rtp_packetizer(webrtc::video_rtp_packetizer_config_t {
    .use_hevc = false,
    .ssrc = 0x12345678u,
    .cname = "test-cname",
    .payload_type = 96u,
    .packetsize = 1200,
    .playout_delay_ext_id = 5u,
    .mid_ext_id = 1u,
    .mid = "0",
  });
  ASSERT_TRUE(h264.config != nullptr);
  ASSERT_TRUE(h264.packetizer != nullptr);

  const std::vector<std::uint8_t> h264_au {
    0x00, 0x00, 0x00, 0x01, 0x67, 0x42, 0x00, 0x1F,
    0x00, 0x00, 0x00, 0x01, 0x68, 0xCE, 0x3C, 0x80,
    0x00, 0x00, 0x00, 0x01, 0x65, 0x88, 0x84, 0x21, 0xAA, 0xBB
  };
  const auto pkts = webrtc::packetize_video_frame(*h264.packetizer, 96u, 90000u, h264_au.data(), h264_au.size());
  EXPECT_FALSE(pkts.empty());

  // Verify AV1 SDP inspection prefers Main profile=0 over High profile=1 and maps RTX apt= properly.
  const std::string av1_sdp =
    "v=0\r\n"
    "o=- 1 2 IN IP4 127.0.0.1\r\n"
    "s=-\r\n"
    "t=0 0\r\n"
    "m=video 9 UDP/TLS/RTP/SAVPF 47 48 45 46 102\r\n"
    "c=IN IP4 0.0.0.0\r\n"
    "a=mid:0\r\n"
    "a=recvonly\r\n"
    "a=rtpmap:47 AV1/90000\r\n"
    "a=fmtp:47 profile=1\r\n"
    "a=rtpmap:48 rtx/90000\r\n"
    "a=fmtp:48 apt=47\r\n"
    "a=rtpmap:45 AV1/90000\r\n"
    "a=fmtp:45 profile=0\r\n"
    "a=rtcp-fb:45 goog-remb\r\n"
    "a=rtpmap:46 rtx/90000\r\n"
    "a=fmtp:46 apt=45\r\n"
    "a=rtpmap:102 H264/90000\r\n"
    "a=fmtp:102 packetization-mode=1;profile-level-id=42e01f\r\n";
  const auto av1_res = webrtc::inspect_offer_sdp(av1_sdp);
  EXPECT_TRUE(av1_res.valid);
  EXPECT_EQ(av1_res.av1_pt, 45);
  EXPECT_EQ(av1_res.h264_pt, 102);

  rtc::Description av1_desc(av1_sdp, rtc::Description::Type::Offer);
  webrtc::offer_video_info_t av1_video {};
  webrtc::offer_audio_info_t av1_audio {};
  webrtc::inspect_offer(av1_desc, av1_video, av1_audio);
  EXPECT_EQ(av1_video.av1_pt, 45);
  EXPECT_EQ(av1_video.av1_rtx_pt, 46);
  EXPECT_TRUE(av1_video.av1_remb);

  // Verify HEVC SDP inspection prefers profile-id=1 over profile-id=2/4, matches RTX apt=,
  // and accepts color-space extmap IDs 1..14 while ignoring >14.
  const std::string hevc_sdp =
    "v=0\r\n"
    "o=- 1 2 IN IP4 127.0.0.1\r\n"
    "s=-\r\n"
    "t=0 0\r\n"
    "m=video 9 UDP/TLS/RTP/SAVPF 100 101 102 103\r\n"
    "c=IN IP4 0.0.0.0\r\n"
    "a=mid:0\r\n"
    "a=recvonly\r\n"
    "a=extmap:1 urn:ietf:params:rtp-hdrext:sdes:mid\r\n"
    "a=extmap:5 http://www.webrtc.org/experiments/rtp-hdrext/playout-delay\r\n"
    "a=extmap:6 http://www.webrtc.org/experiments/rtp-hdrext/color-space\r\n"
    "a=rtpmap:100 H265/90000\r\n"
    "a=fmtp:100 level-id=153;profile-id=2;tier-flag=0;tx-mode=SRST\r\n"
    "a=rtpmap:101 rtx/90000\r\n"
    "a=fmtp:101 apt=100\r\n"
    "a=rtpmap:102 H265/90000\r\n"
    "a=fmtp:102 level-id=153;profile-id=1;tier-flag=0;tx-mode=SRST\r\n"
    "a=rtcp-fb:102 goog-remb\r\n"
    "a=rtpmap:103 rtx/90000\r\n"
    "a=fmtp:103 apt=102\r\n";
  rtc::Description hevc_desc(hevc_sdp, rtc::Description::Type::Offer);
  webrtc::offer_video_info_t hevc_video {};
  webrtc::offer_audio_info_t hevc_audio {};
  webrtc::inspect_offer(hevc_desc, hevc_video, hevc_audio);
  EXPECT_EQ(hevc_video.h265_pt, 102);
  EXPECT_EQ(hevc_video.h265_rtx_pt, 103);
  EXPECT_EQ(hevc_video.h265_fmtp, "level-id=153;profile-id=1;tier-flag=0;tx-mode=SRST");
  EXPECT_TRUE(hevc_video.h265_remb);
  EXPECT_EQ(hevc_video.color_space_ext_id, 6u);

  const std::string color_ext15_sdp =
    "v=0\r\n"
    "o=- 1 2 IN IP4 127.0.0.1\r\n"
    "s=-\r\n"
    "t=0 0\r\n"
    "m=video 9 UDP/TLS/RTP/SAVPF 100\r\n"
    "c=IN IP4 0.0.0.0\r\n"
    "a=mid:0\r\n"
    "a=recvonly\r\n"
    "a=extmap:15 http://www.webrtc.org/experiments/rtp-hdrext/color-space\r\n"
    "a=rtpmap:100 HEVC/90000\r\n";
  rtc::Description ext15_desc(color_ext15_sdp, rtc::Description::Type::Offer);
  webrtc::offer_video_info_t ext15_video {};
  webrtc::offer_audio_info_t ext15_audio {};
  webrtc::inspect_offer(ext15_desc, ext15_video, ext15_audio);
  EXPECT_EQ(ext15_video.h265_pt, 100);
  EXPECT_EQ(ext15_video.color_space_ext_id, 0u);

  // Verify stamping color-space onto a packet produced with pre-existing mid + playout-delay extensions.
  auto hevc_pktzr = webrtc::create_video_rtp_packetizer(webrtc::video_rtp_packetizer_config_t {
    .codec = webrtc::video_codec_e::hevc,
    .ssrc = 0x33445566u,
    .cname = "lumen-hevc",
    .payload_type = 102u,
    .packetsize = 1200,
    .playout_delay_ext_id = 5u,
    .mid_ext_id = 1u,
    .mid = "0",
  });
  ASSERT_TRUE(hevc_pktzr.packetizer != nullptr);
  const std::vector<std::uint8_t> hevc_au {
    0x00, 0x00, 0x00, 0x01, 0x40, 0x01, 0xAA, 0xBB,
    0x00, 0x00, 0x00, 0x01, 0x26, 0x01, 0xCC, 0xDD
  };
  auto hevc_pkts = webrtc::packetize_video_frame(*hevc_pktzr.packetizer, 102u, 90000u, hevc_au.data(), hevc_au.size());
  ASSERT_FALSE(hevc_pkts.empty());
  std::vector<std::byte> wire_pkt(*hevc_pkts.front());
  const auto before_cs = webrtc::parse_rtp_packet(wire_pkt.data(), wire_pkt.size());
  ASSERT_TRUE(before_cs.has_value());
  ASSERT_TRUE(webrtc::stamp_color_space_extension(wire_pkt, hevc_video.color_space_ext_id, true));
  const auto after_cs = webrtc::parse_rtp_packet(wire_pkt.data(), wire_pkt.size());
  ASSERT_TRUE(after_cs.has_value());
  EXPECT_EQ(after_cs->payload_size, before_cs->payload_size);
  EXPECT_GT(after_cs->payload_offset, before_cs->payload_offset);
  ASSERT_TRUE(webrtc::stamp_abs_send_time_extension(wire_pkt, 3u, 0x112233u));
  const auto after_ast = webrtc::parse_rtp_packet(wire_pkt.data(), wire_pkt.size());
  ASSERT_TRUE(after_ast.has_value());
  EXPECT_EQ(after_ast->payload_size, before_cs->payload_size);

  auto av1_pktzr = webrtc::create_video_rtp_packetizer(webrtc::video_rtp_packetizer_config_t {
    .codec = webrtc::video_codec_e::av1,
    .ssrc = 0x22334455u,
    .cname = "lumen-av1",
    .payload_type = 45u,
    .packetsize = 1200,
  });
  ASSERT_TRUE(av1_pktzr.config != nullptr);
  ASSERT_TRUE(av1_pktzr.packetizer != nullptr);
  // Minimal Temporal Unit: TD OBU (0x12 0x00) + Sequence Header OBU (type=1, has_size=1, len=4) + Frame OBU (type=6, has_size=1, len=4)
  const std::vector<std::uint8_t> av1_tu {
    0x12, 0x00,
    0x0A, 0x04, 0x00, 0x00, 0x00, 0x00,
    0x32, 0x04, 0xAA, 0xBB, 0xCC, 0xDD
  };
  const auto av1_pkts = webrtc::packetize_video_frame(*av1_pktzr.packetizer, 45u, 90000u, av1_tu.data(), av1_tu.size());
  EXPECT_FALSE(av1_pkts.empty());

  std::vector<std::uint16_t> got_nacks;
  int pli_count = 0;
  std::uint64_t got_remb = 0;
  std::optional<webrtc::rtcp_rr_report_t> got_rr;

  webrtc::video_rtcp_handler_t handler(
    0x12345678u,
    [&](const std::vector<std::uint16_t> &seqs, const rtc::message_callback &) {
      got_nacks = seqs;
    },
    [&]() {
      ++pli_count;
    },
    [&](std::uint64_t bps) {
      got_remb = bps;
    },
    [&](const webrtc::rtcp_rr_report_t &rr) {
      got_rr = rr;
    }
  );

  // Compound RTCP packet carrying NACK + PLI + REMB + RR
  const auto nack = make_test_nack_packet(0x12345678u, 100u, 0x0002u);  // 100, 102
  const auto pli = make_test_pli_packet(0x12345678u, 1u);
  const auto remb = make_test_remb_packet(0x12345678u, 3u, 50000u);  // 400000 bps
  const auto rr = make_test_rr_packet(0xBBBBu, 0x12345678u, 7u, 12, 105u, 18u, 1u, 2u);

  std::vector<std::byte> compound;
  compound.insert(compound.end(), nack.begin(), nack.end());
  compound.insert(compound.end(), pli.begin(), pli.end());
  compound.insert(compound.end(), remb.begin(), remb.end());
  compound.insert(compound.end(), rr.begin(), rr.end());

  rtc::message_vector incoming_msgs;
  incoming_msgs.push_back(rtc::make_message(compound.begin(), compound.end(), rtc::Message::Control));
  handler.incoming(incoming_msgs, [](rtc::message_ptr) {});

  ASSERT_EQ(got_nacks.size(), 2u);
  EXPECT_EQ(got_nacks[0], 100u);
  EXPECT_EQ(got_nacks[1], 102u);
  EXPECT_EQ(pli_count, 1);
  EXPECT_EQ(got_remb, 400000ULL);
  ASSERT_TRUE(got_rr.has_value());
  EXPECT_EQ(got_rr->fraction_lost, 7u);
  EXPECT_EQ(got_rr->cumulative_lost, 12);
}
#endif
