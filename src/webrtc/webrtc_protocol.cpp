/**
 * @file src/webrtc/webrtc_protocol.cpp
 * @brief Host-independent WebRTC protocol, SDP inspection, ICE/TURN, and JSON parsing helpers.
 */

#if defined(_WIN32) && !defined(NOMINMAX)
  #define NOMINMAX
#endif

// local includes
#include "webrtc_protocol.h"

// standard includes
#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <limits>
#include <random>
#include <unordered_map>
#include <variant>

// lib includes
#include <nlohmann/json.hpp>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#if !defined(SUNSHINE_ENABLE_WEBRTC) || SUNSHINE_ENABLE_WEBRTC
  #include <rtc/rtc.hpp>
#endif

using namespace std::literals;

namespace webrtc {
  namespace {
    std::string join_fmtps(const std::vector<std::string> &fmtps) {
      std::string joined;
      for (const auto &f : fmtps) {
        if (!joined.empty()) {
          joined.push_back(';');
        }
        joined += f;
      }
      return joined;
    }

#if !defined(SUNSHINE_ENABLE_WEBRTC) || SUNSHINE_ENABLE_WEBRTC
    media_direction_e to_media_direction(rtc::Description::Direction dir) noexcept {
      switch (dir) {
        case rtc::Description::Direction::SendOnly:
          return media_direction_e::send_only;
        case rtc::Description::Direction::RecvOnly:
          return media_direction_e::recv_only;
        case rtc::Description::Direction::SendRecv:
          return media_direction_e::send_recv;
        case rtc::Description::Direction::Inactive:
          return media_direction_e::inactive;
        default:
          return media_direction_e::unknown;
      }
    }
#endif
  }  // namespace

  std::string to_lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
      out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
  }

  std::string_view trim_ascii(std::string_view s) noexcept {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) {
      s.remove_prefix(1);
    }
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
      s.remove_suffix(1);
    }
    return s;
  }

  bool iequals_ascii(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) {
      return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
      if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) {
        return false;
      }
    }
    return true;
  }

  bool ends_with_icase(std::string_view text, std::string_view suffix) noexcept {
    if (text.size() < suffix.size()) {
      return false;
    }
    return iequals_ascii(text.substr(text.size() - suffix.size()), suffix);
  }

  std::uint16_t read_be16(const std::byte *p) noexcept {
    return static_cast<std::uint16_t>(
      (static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(p[0])) << 8) |
      static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(p[1]))
    );
  }

  std::uint32_t read_be32(const std::byte *p) noexcept {
    return (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[0])) << 24) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[1])) << 16) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[2])) << 8) |
           static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[3]));
  }

  void write_be16(std::byte *p, std::uint16_t v) noexcept {
    p[0] = static_cast<std::byte>((v >> 8) & 0xFF);
    p[1] = static_cast<std::byte>(v & 0xFF);
  }

  void write_be32(std::byte *p, std::uint32_t v) noexcept {
    p[0] = static_cast<std::byte>((v >> 24) & 0xFF);
    p[1] = static_cast<std::byte>((v >> 16) & 0xFF);
    p[2] = static_cast<std::byte>((v >> 8) & 0xFF);
    p[3] = static_cast<std::byte>(v & 0xFF);
  }

  void write_be64(std::byte *p, std::uint64_t v) noexcept {
    write_be32(p, static_cast<std::uint32_t>(v >> 32));
    write_be32(p + 4, static_cast<std::uint32_t>(v & 0xFFFFFFFFULL));
  }

  std::uint64_t current_ntp_timestamp() {
    constexpr std::uint64_t kNtpUnixEpochDelta = 2208988800ULL;
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    const auto secs = std::chrono::duration_cast<std::chrono::seconds>(now);
    const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(now - secs);
    const std::uint64_t ntp_secs = static_cast<std::uint64_t>(secs.count()) + kNtpUnixEpochDelta;
    const std::uint64_t ntp_frac = (static_cast<std::uint64_t>(ns.count()) << 32) / 1000000000ULL;
    return (ntp_secs << 32) | (ntp_frac & 0xFFFFFFFFULL);
  }

  std::string base64_encode(const std::uint8_t *data, std::size_t size) {
    static constexpr char kTable[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((size + 2) / 3) * 4);
    std::size_t i = 0;
    while (i + 3 <= size) {
      const std::uint32_t n = (static_cast<std::uint32_t>(data[i]) << 16) |
                              (static_cast<std::uint32_t>(data[i + 1]) << 8) |
                              static_cast<std::uint32_t>(data[i + 2]);
      out.push_back(kTable[(n >> 18) & 0x3F]);
      out.push_back(kTable[(n >> 12) & 0x3F]);
      out.push_back(kTable[(n >> 6) & 0x3F]);
      out.push_back(kTable[n & 0x3F]);
      i += 3;
    }
    if (i < size) {
      std::uint32_t n = static_cast<std::uint32_t>(data[i]) << 16;
      if (i + 1 < size) {
        n |= static_cast<std::uint32_t>(data[i + 1]) << 8;
      }
      out.push_back(kTable[(n >> 18) & 0x3F]);
      out.push_back(kTable[(n >> 12) & 0x3F]);
      out.push_back(i + 1 < size ? kTable[(n >> 6) & 0x3F] : '=');
      out.push_back('=');
    }
    return out;
  }

  std::optional<std::vector<std::uint8_t>> base64_decode(std::string_view input) {
    auto decode_char = [](unsigned char c) -> int {
      if (c >= 'A' && c <= 'Z') {
        return c - 'A';
      }
      if (c >= 'a' && c <= 'z') {
        return c - 'a' + 26;
      }
      if (c >= '0' && c <= '9') {
        return c - '0' + 52;
      }
      if (c == '+') {
        return 62;
      }
      if (c == '/') {
        return 63;
      }
      return -1;
    };

    std::vector<std::uint8_t> out;
    out.reserve((input.size() * 3) / 4);
    std::uint32_t val = 0;
    int valb = -8;
    for (unsigned char c : input) {
      if (std::isspace(c)) {
        continue;
      }
      if (c == '=') {
        break;
      }
      const int d = decode_char(c);
      if (d < 0) {
        return std::nullopt;
      }
      val = (val << 6) | static_cast<std::uint32_t>(d);
      valb += 6;
      if (valb >= 0) {
        out.push_back(static_cast<std::uint8_t>((val >> valb) & 0xFF));
        valb -= 8;
      }
    }
    return out;
  }

  std::uint32_t random_u32() {
    static thread_local std::mt19937 rng {std::random_device {}()};
    return rng();
  }

  normalized_authority_t parse_authority(std::string_view authority) {
    normalized_authority_t res;
    authority = trim_ascii(authority);
    if (authority.empty()) {
      return res;
    }
    for (unsigned char c : authority) {
      if (std::isspace(c) || c == '/' || c == '?' || c == '#' || c == '@') {
        return res;
      }
    }

    if (authority.front() == '[') {
      const auto close_bracket = authority.find(']');
      if (close_bracket == std::string_view::npos || close_bracket == 1) {
        return res;
      }
      res.host = to_lower_ascii(authority.substr(0, close_bracket + 1));
      const auto rest = authority.substr(close_bracket + 1);
      if (!rest.empty()) {
        if (rest.front() != ':' || rest.size() == 1) {
          return res;
        }
        res.port = std::string(rest.substr(1));
      }
    } else {
      const auto colon = authority.rfind(':');
      if (colon != std::string_view::npos && authority.find(':') == colon) {
        if (colon == 0 || colon + 1 >= authority.size()) {
          return res;
        }
        res.host = to_lower_ascii(authority.substr(0, colon));
        res.port = std::string(authority.substr(colon + 1));
      } else if (colon != std::string_view::npos) {
        // Unbracketed IPv6 without explicit port is not valid in URL authority
        return res;
      } else {
        res.host = to_lower_ascii(authority);
      }
    }

    if (!res.port.empty()) {
      for (unsigned char c : res.port) {
        if (!std::isdigit(c)) {
          return {};
        }
      }
      if (res.port == "443") {
        res.port.clear();
      }
    }

    res.valid = !res.host.empty();
    return res;
  }

  bool is_same_origin(std::string_view origin, std::string_view host) {
    origin = trim_ascii(origin);
    host = trim_ascii(host);
    if (origin.empty() || host.empty()) {
      return false;
    }

    constexpr std::string_view kHttpsPrefix = "https://"sv;
    if (origin.size() <= kHttpsPrefix.size() || !iequals_ascii(origin.substr(0, kHttpsPrefix.size()), kHttpsPrefix)) {
      return false;
    }

    const auto origin_auth = parse_authority(origin.substr(kHttpsPrefix.size()));
    const auto host_auth = parse_authority(host);
    if (!origin_auth.valid || !host_auth.valid) {
      return false;
    }

    return origin_auth.host == host_auth.host && origin_auth.port == host_auth.port;
  }

  std::string strip_mdns_candidates(std::string_view sdp) {
    std::string out;
    out.reserve(sdp.size());

    std::size_t pos = 0;
    while (pos < sdp.size()) {
      const auto lf = sdp.find('\n', pos);
      const std::size_t end = (lf == std::string_view::npos) ? sdp.size() : lf + 1;
      const std::string_view raw_line = sdp.substr(pos, end - pos);
      std::string_view line = raw_line;
      while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) {
        line.remove_suffix(1);
      }

      bool drop = false;
      if (line.starts_with("a=candidate:"sv)) {
        std::size_t cur = 0;
        while (cur < line.size()) {
          while (cur < line.size() && line[cur] == ' ') {
            ++cur;
          }
          const std::size_t tok_start = cur;
          while (cur < line.size() && line[cur] != ' ') {
            ++cur;
          }
          const std::string_view tok = line.substr(tok_start, cur - tok_start);
          if (ends_with_icase(tok, ".local"sv)) {
            drop = true;
            break;
          }
        }
      }

      if (!drop) {
        out.append(raw_line.data(), raw_line.size());
      }
      pos = end;
    }

    return out;
  }

  int parse_apt_from_fmtps(const std::vector<std::string> &fmtps) {
    for (const auto &fmtp : fmtps) {
      const auto pos = fmtp.find("apt=");
      if (pos == std::string::npos) {
        continue;
      }
      std::size_t idx = pos + 4;
      int val = 0;
      bool has_digit = false;
      while (idx < fmtp.size() && std::isdigit(static_cast<unsigned char>(fmtp[idx]))) {
        val = val * 10 + (fmtp[idx] - '0');
        has_digit = true;
        ++idx;
      }
      if (has_digit) {
        return val;
      }
    }
    return -1;
  }

  bool has_rtcp_fb(const std::vector<std::string> &fbs, std::string_view token) {
    for (const auto &fb : fbs) {
      const std::string_view sv = trim_ascii(fb);
      if (iequals_ascii(sv, token)) {
        return true;
      }
    }
    return false;
  }

  int h264_profile_rank(const std::string &lower_fmtp) {
    const auto pos = lower_fmtp.find("profile-level-id=");
    if (pos == std::string::npos || pos + 19 > lower_fmtp.size()) {
      return 1;
    }
    const auto profile_idc = lower_fmtp.substr(pos + 17, 2);
    if (profile_idc == "64") {
      return 4;  // High Profile (CABAC + 8x8dct)
    }
    if (profile_idc == "4d") {
      return 3;  // Main Profile
    }
    if (profile_idc == "42") {
      return 2;  // Baseline / Constrained Baseline
    }
    return 1;
  }

  int hevc_profile_rank(std::string_view lower_fmtp) {
    std::size_t pos = 0;
    while (pos < lower_fmtp.size()) {
      const std::size_t semi = lower_fmtp.find(';', pos);
      const std::size_t end = (semi == std::string_view::npos) ? lower_fmtp.size() : semi;
      const std::string_view token = trim_ascii(lower_fmtp.substr(pos, end - pos));
      const std::size_t eq = token.find('=');
      if (eq != std::string_view::npos) {
        const std::string_view key = trim_ascii(token.substr(0, eq));
        if (iequals_ascii(key, "profile-id"sv)) {
          const std::string_view val = trim_ascii(token.substr(eq + 1));
          if (val == "1"sv) {
            return 3;  // Main Profile (8-bit 4:2:0)
          }
          return val.empty() ? 2 : 1;
        }
      }
      pos = (semi == std::string_view::npos) ? lower_fmtp.size() : (semi + 1);
    }
    return 2;  // Unspecified profile-id defaults to Main in RFC 7798
  }

  std::string select_hevc_answer_fmtp(int width, int height, int fps, [[maybe_unused]] std::string_view offer_fmtp) {
    const auto w = static_cast<std::uint64_t>(std::max(width, 1));
    const auto h = static_cast<std::uint64_t>(std::max(height, 1));
    const auto f = static_cast<std::uint64_t>(std::max(fps, 1));
    const std::uint64_t luma_samples = w * h;
    const std::uint64_t samples_per_sec =
      (luma_samples > std::numeric_limits<std::uint64_t>::max() / f) ?
        std::numeric_limits<std::uint64_t>::max() :
        (luma_samples * f);

    int level = 153;  // Level 5.1 floor (e.g. up to 4K60)
    if (luma_samples > 8912896ULL) {
      if (samples_per_sec > 2139095040ULL) {
        level = 186;  // Level 6.2
      } else if (samples_per_sec > 1069547520ULL) {
        level = 183;  // Level 6.1
      } else {
        level = 180;  // Level 6.0
      }
    } else if (samples_per_sec > 1069547520ULL) {
      level = 183;  // Level 6.1 (e.g. 4K144/240)
    } else if (samples_per_sec > 534773760ULL) {
      level = 156;  // Level 5.2 (e.g. 4K120 / 1440p240)
    }

    return "level-id=" + std::to_string(level) + ";profile-id=1;tier-flag=0;tx-mode=SRST";
  }

#if !defined(SUNSHINE_ENABLE_WEBRTC) || SUNSHINE_ENABLE_WEBRTC
  void inspect_offer(
    const rtc::Description &desc,
    offer_video_info_t &video_info,
    offer_audio_info_t &audio_info
  ) {
    const int count = desc.mediaCount();
    for (int i = 0; i < count; ++i) {
      auto var = desc.media(i);
      if (!std::holds_alternative<const rtc::Description::Media *>(var)) {
        continue;
      }
      const auto *media = std::get<const rtc::Description::Media *>(var);
      if (!media) {
        continue;
      }

      if (media->type() == "video" && !video_info.present) {
        video_info.present = true;
        video_info.mid = media->mid();

        std::unordered_map<int, int> apt_to_rtx;
        int best_av1_rank = -1;
        int best_h265_rank = -1;
        int best_h264_rank = -1;
        int fallback_h264_pt = -1;
        std::string fallback_h264_fmtp;

        for (int pt : media->payloadTypes()) {
          if (!media->hasPayloadType(pt)) {
            continue;
          }
          const rtc::Description::Media::RtpMap *rm = nullptr;
          try {
            rm = media->rtpMap(pt);
          } catch (...) {
            continue;
          }
          if (!rm) {
            continue;
          }
          if (!iequals_ascii(rm->format, "rtx") &&
              !iequals_ascii(rm->format, "red") &&
              !iequals_ascii(rm->format, "ulpfec") &&
              !iequals_ascii(rm->format, "flexfec-03")) {
            if (!video_info.offered_codecs.empty()) {
              video_info.offered_codecs += ',';
            }
            video_info.offered_codecs += rm->format;
            video_info.offered_codecs += '(';
            video_info.offered_codecs += std::to_string(pt);
            video_info.offered_codecs += ')';
          }
          if (iequals_ascii(rm->format, "rtx")) {
            const int apt = parse_apt_from_fmtps(rm->fmtps);
            if (apt >= 0 && !apt_to_rtx.contains(apt)) {
              apt_to_rtx[apt] = pt;
            }
          } else if (iequals_ascii(rm->format, "AV1")) {
            const std::string joined_fmtp = join_fmtps(rm->fmtps);
            const auto lower_fmtp = to_lower_ascii(joined_fmtp);
            // Prefer Main 8-bit profile=0 (or default unspecified profile) over High/Professional profiles
            // since standard SDR WebRTC streams emit 8-bit 4:2:0 AV1 Main.
            int rank = 2;
            if (lower_fmtp.find("profile=0") != std::string::npos) {
              rank = 3;
            } else if (lower_fmtp.find("profile=1") != std::string::npos ||
                       lower_fmtp.find("profile=2") != std::string::npos) {
              rank = 1;
            }
            if (rank > best_av1_rank) {
              best_av1_rank = rank;
              video_info.av1_pt = pt;
              video_info.av1_fmtp = joined_fmtp;
              video_info.av1_remb = has_rtcp_fb(rm->rtcpFbs, "goog-remb"sv);
            }
          } else if (iequals_ascii(rm->format, "H265") || iequals_ascii(rm->format, "HEVC")) {
            const std::string joined_fmtp = join_fmtps(rm->fmtps);
            const auto lower_fmtp = to_lower_ascii(joined_fmtp);
            const int rank = hevc_profile_rank(lower_fmtp);
            if (rank > best_h265_rank) {
              best_h265_rank = rank;
              video_info.h265_pt = pt;
              video_info.h265_fmtp = joined_fmtp;
              video_info.h265_remb = has_rtcp_fb(rm->rtcpFbs, "goog-remb"sv);
            }
          } else if (iequals_ascii(rm->format, "H264")) {
            const std::string joined_fmtp = join_fmtps(rm->fmtps);
            const auto lower_fmtp = to_lower_ascii(joined_fmtp);
            const bool pm1 = lower_fmtp.find("packetization-mode=1") != std::string::npos;
            const bool remb = has_rtcp_fb(rm->rtcpFbs, "goog-remb"sv);
            if (pm1) {
              const int rank = h264_profile_rank(lower_fmtp);
              if (rank > best_h264_rank) {
                best_h264_rank = rank;
                video_info.h264_pt = pt;
                video_info.h264_fmtp = joined_fmtp;
                video_info.h264_remb = remb;
              }
            } else if (fallback_h264_pt < 0) {
              fallback_h264_pt = pt;
              fallback_h264_fmtp = joined_fmtp;
              video_info.h264_remb = remb;
            }
          }
        }

        if (video_info.h264_pt < 0 && fallback_h264_pt >= 0) {
          video_info.h264_pt = fallback_h264_pt;
          video_info.h264_fmtp = fallback_h264_fmtp;
        }

        if (video_info.av1_pt >= 0 && apt_to_rtx.contains(video_info.av1_pt)) {
          video_info.av1_rtx_pt = apt_to_rtx[video_info.av1_pt];
        }
        if (video_info.h265_pt >= 0 && apt_to_rtx.contains(video_info.h265_pt)) {
          video_info.h265_rtx_pt = apt_to_rtx[video_info.h265_pt];
        }
        if (video_info.h264_pt >= 0 && apt_to_rtx.contains(video_info.h264_pt)) {
          video_info.h264_rtx_pt = apt_to_rtx[video_info.h264_pt];
        }

        for (int id = 1; id <= 14; ++id) {
          const rtc::Description::Entry::ExtMap *ext = nullptr;
          try {
            ext = media->extMap(id);
          } catch (...) {
            continue;
          }
          if (!ext) {
            continue;
          }
          if (ext->uri == kPlayoutDelayUri) {
            video_info.playout_delay_ext_id = static_cast<std::uint8_t>(id);
          } else if (ext->uri == kAbsSendTimeUri) {
            video_info.abs_send_time_ext_id = static_cast<std::uint8_t>(id);
          } else if (ext->uri == kMidUri) {
            video_info.mid_ext_id = static_cast<std::uint8_t>(id);
          } else if (ext->uri == kColorSpaceUri) {
            video_info.color_space_ext_id = static_cast<std::uint8_t>(id);
          }
        }
      } else if (media->type() == "audio" && !audio_info.present) {
        audio_info.present = true;
        audio_info.mid = media->mid();
        audio_info.direction = to_media_direction(media->direction());
        for (int pt : media->payloadTypes()) {
          if (!media->hasPayloadType(pt)) {
            continue;
          }
          const rtc::Description::Media::RtpMap *rm = nullptr;
          try {
            rm = media->rtpMap(pt);
          } catch (...) {
            continue;
          }
          if (rm && iequals_ascii(rm->format, "opus")) {
            audio_info.opus_pt = pt;
            break;
          }
        }
      }
    }
  }
#endif

  offer_inspect_result_t inspect_offer_sdp(std::string_view sdp) {
    offer_inspect_result_t out {};
#if !defined(SUNSHINE_ENABLE_WEBRTC) || SUNSHINE_ENABLE_WEBRTC
    if (sdp.empty()) {
      return out;
    }
    try {
      const std::string cleaned = strip_mdns_candidates(sdp);
      rtc::Description desc(cleaned, rtc::Description::Type::Offer);
      offer_video_info_t video_info {};
      offer_audio_info_t audio_info {};
      inspect_offer(desc, video_info, audio_info);
      out.valid = true;
      out.has_video = video_info.present;
      out.has_audio = audio_info.present;
      out.av1_pt = video_info.av1_pt;
      out.h265_pt = video_info.h265_pt;
      out.h264_pt = video_info.h264_pt;
      out.opus_pt = audio_info.opus_pt;
    } catch (...) {
      out.valid = false;
    }
#else
    (void) sdp;
#endif
    return out;
  }

  std::string json_string_or(const nlohmann::json &obj, const char *key, std::string def) {
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_string()) {
      return def;
    }
    return it->get<std::string>();
  }

  int json_int_or(const nlohmann::json &obj, const char *key, int def) {
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_number()) {
      return def;
    }
    if (it->is_number_integer()) {
      const auto v = it->get<std::int64_t>();
      return static_cast<int>(std::clamp<std::int64_t>(v, std::numeric_limits<int>::min(), std::numeric_limits<int>::max()));
    }
    if (it->is_number_unsigned()) {
      const auto v = it->get<std::uint64_t>();
      return static_cast<int>(std::min<std::uint64_t>(v, static_cast<std::uint64_t>(std::numeric_limits<int>::max())));
    }
    const double d = it->get<double>();
    if (!std::isfinite(d)) {
      return def;
    }
    return static_cast<int>(std::clamp(d, static_cast<double>(std::numeric_limits<int>::min()), static_cast<double>(std::numeric_limits<int>::max())));
  }

  double json_double_or(const nlohmann::json &obj, const char *key, double def) {
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_number()) {
      return def;
    }
    const double d = it->get<double>();
    return std::isfinite(d) ? d : def;
  }

  bool json_bool_or(const nlohmann::json &obj, const char *key, bool def) {
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_boolean()) {
      return def;
    }
    return it->get<bool>();
  }

  control_stats_t parse_control_stats_object(const nlohmann::json &msg) {
    control_stats_t stats {};
    stats.rtt_ms = json_double_or(msg, "rttMs", 0.0);
    stats.loss_pct = json_double_or(msg, "lossPct", 0.0);
    stats.jitter_ms = json_double_or(msg, "jitterMs", 0.0);
    stats.decode_ms = json_double_or(msg, "decodeMs", 0.0);
    stats.jitter_buffer_ms = json_double_or(msg, "jitterBufferMs", 0.0);
    stats.frames_dropped = json_int_or(msg, "framesDropped", 0);
    stats.freeze_count = json_int_or(msg, "freezeCount", 0);
    stats.fps = json_double_or(msg, "fps", 0.0);
    stats.rx_mbps = json_double_or(msg, "bitrateMbps", 0.0);
    stats.video_width = json_int_or(msg, "videoWidth", 0);
    stats.video_height = json_int_or(msg, "videoHeight", 0);
    stats.render_width = json_int_or(msg, "renderWidth", 0);
    stats.render_height = json_int_or(msg, "renderHeight", 0);
    stats.dpr = json_double_or(msg, "dpr", 1.0);
    stats.ice_route = json_string_or(msg, "iceRoute", {});
    return stats;
  }

  std::optional<control_stats_t> parse_control_stats_json(std::string_view text) noexcept {
    if (text.empty()) {
      return std::nullopt;
    }
    try {
      const auto msg = nlohmann::json::parse(text);
      if (!msg.is_object()) {
        return std::nullopt;
      }
      return parse_control_stats_object(msg);
    } catch (...) {
      return std::nullopt;
    }
  }

  audio_settings_t normalize_audio_settings(
    int bitrate_kbps,
    int packet_duration_ms,
    bool vbr,
    bool silence_suppression
  ) noexcept {
    audio_settings_t out {};
    if (packet_duration_ms <= 0) {
      out.packet_duration_ms = 20;
    } else if (packet_duration_ms <= 10) {
      out.packet_duration_ms = 10;
    } else if (packet_duration_ms <= 20) {
      out.packet_duration_ms = 20;
    } else {
      out.packet_duration_ms = 40;
    }

    // Keep 40ms Opus packets well within VPN/WebRTC MTU even with VBR peaks + RTP/SRTP overhead.
    const int max_bitrate_kbps = (out.packet_duration_ms >= 40) ? 128 : 192;
    if (bitrate_kbps <= 0) {
      out.bitrate_kbps = 64;
    } else {
      out.bitrate_kbps = std::clamp(bitrate_kbps, 24, max_bitrate_kbps);
    }

    out.vbr = vbr;
    out.silence_suppression = silence_suppression;
    return out;
  }

  std::string sanitize_client_id(std::string_view raw_client_id) {
    const auto trimmed = trim_ascii(raw_client_id);
    if (trimmed.size() < 8 || trimmed.size() > 64) {
      return {};
    }
    for (unsigned char ch : trimmed) {
      const bool ok = (ch >= 'a' && ch <= 'z') ||
                      (ch >= 'A' && ch <= 'Z') ||
                      (ch >= '0' && ch <= '9') ||
                      ch == '-' || ch == '_';
      if (!ok) {
        return {};
      }
    }
    return std::string(trimmed);
  }

  int normalize_custom_screen_mode(int mode) noexcept {
    if (mode >= 0 && mode <= 4) {
      return mode;
    }
    return -1;
  }

  launch_identity_t resolve_launch_identity(std::string_view raw_client_id, std::string_view fallback_session_id) {
    std::string effective = sanitize_client_id(raw_client_id);
    if (effective.empty()) {
      effective = std::string(trim_ascii(fallback_session_id));
    }
    launch_identity_t out;
    out.client_cert_uuid = effective;
    out.client_name = "Web-" + effective.substr(0, std::min<std::size_t>(8, effective.size()));
    out.unique_id = "webrtc-" + effective;
    return out;
  }

  std::optional<port_range_t> parse_port_range(std::string_view text) {
    text = trim_ascii(text);
    if (text.empty()) {
      return std::nullopt;
    }

    auto parse_u16 = [](std::string_view sv) -> std::optional<std::uint16_t> {
      sv = trim_ascii(sv);
      if (sv.empty()) {
        return std::nullopt;
      }
      std::uint32_t val = 0;
      for (char ch : sv) {
        if (ch < '0' || ch > '9') {
          return std::nullopt;
        }
        val = val * 10u + static_cast<std::uint32_t>(ch - '0');
        if (val > 65535u) {
          return std::nullopt;
        }
      }
      if (val < 1024u) {
        return std::nullopt;
      }
      return static_cast<std::uint16_t>(val);
    };

    const auto dash = text.find('-');
    if (dash == std::string_view::npos) {
      const auto port = parse_u16(text);
      if (!port) {
        return std::nullopt;
      }
      return port_range_t {*port, *port};
    }

    if (text.find('-', dash + 1) != std::string_view::npos) {
      return std::nullopt;
    }

    const auto begin = parse_u16(text.substr(0, dash));
    const auto end = parse_u16(text.substr(dash + 1));
    if (!begin || !end || *begin > *end) {
      return std::nullopt;
    }
    return port_range_t {*begin, *end};
  }

  std::pair<std::string, std::string> generate_turn_rest_credentials(
    std::string_view secret,
    std::int64_t now_epoch_sec,
    std::int64_t ttl_sec,
    std::string_view user_tag
  ) {
    if (secret.empty()) {
      return {};
    }
    if (ttl_sec <= 0) {
      ttl_sec = 3600;
    }
    if (now_epoch_sec <= 0) {
      now_epoch_sec = std::chrono::duration_cast<std::chrono::seconds>(
                        std::chrono::system_clock::now().time_since_epoch()
      )
                        .count();
    }

    const std::int64_t expiry = now_epoch_sec + ttl_sec;
    std::string username = std::to_string(expiry);
    if (!user_tag.empty()) {
      username.push_back(':');
      username.append(user_tag.data(), user_tag.size());
    }

    std::array<unsigned char, EVP_MAX_MD_SIZE> digest {};
    unsigned int digest_len = 0;
    if (!HMAC(
          EVP_sha1(),
          secret.data(),
          static_cast<int>(secret.size()),
          reinterpret_cast<const unsigned char *>(username.data()),
          username.size(),
          digest.data(),
          &digest_len
        ) ||
        digest_len == 0) {
      return {};
    }

    std::string credential(((digest_len + 2u) / 3u) * 4u, '\0');
    const int encoded_len = EVP_EncodeBlock(
      reinterpret_cast<unsigned char *>(credential.data()),
      digest.data(),
      static_cast<int>(digest_len)
    );
    if (encoded_len <= 0) {
      return {};
    }
    credential.resize(static_cast<std::size_t>(encoded_len));
    return {std::move(username), std::move(credential)};
  }

  std::vector<ice_server_entry_t> resolve_ice_servers(
    std::string_view servers_spec,
    std::string_view static_username,
    std::string_view static_password,
    std::string_view turn_secret,
    std::int64_t now_epoch_sec
  ) {
    std::vector<ice_server_entry_t> out;
    if (servers_spec.empty()) {
      return out;
    }

    std::pair<std::string, std::string> ephemeral_creds;
    if (!turn_secret.empty()) {
      ephemeral_creds = generate_turn_rest_credentials(turn_secret, now_epoch_sec);
    }

    std::size_t pos = 0;
    while (pos < servers_spec.size()) {
      while (pos < servers_spec.size()) {
        const unsigned char c = static_cast<unsigned char>(servers_spec[pos]);
        if (c == ',' || c == ';' || std::isspace(c)) {
          ++pos;
        } else {
          break;
        }
      }
      if (pos >= servers_spec.size()) {
        break;
      }

      std::size_t end = pos;
      while (end < servers_spec.size()) {
        const unsigned char c = static_cast<unsigned char>(servers_spec[end]);
        if (c == ',' || c == ';' || std::isspace(c)) {
          break;
        }
        ++end;
      }

      std::string_view token = servers_spec.substr(pos, end - pos);
      pos = end;

      const auto colon = token.find(':');
      if (colon == std::string_view::npos || colon == 0 || colon + 1 >= token.size()) {
        continue;
      }

      const std::string scheme = to_lower_ascii(token.substr(0, colon));
      const bool is_stun = (scheme == "stun" || scheme == "stuns");
      const bool is_turn = (scheme == "turn" || scheme == "turns");
      if (!is_stun && !is_turn) {
        continue;
      }

      std::string_view rest = token.substr(colon + 1);
      if (rest.size() >= 2 && rest[0] == '/' && rest[1] == '/') {
        rest.remove_prefix(2);
      }
      if (rest.empty()) {
        continue;
      }

      // Extract optional inline user:pass@ prefix so browser RTCIceServer.urls stays clean
      std::string inline_user;
      std::string inline_pass;
      const auto query_pos = rest.find('?');
      const std::string_view authority_part = (query_pos == std::string_view::npos) ? rest : rest.substr(0, query_pos);
      const auto at_pos = authority_part.rfind('@');
      if (at_pos != std::string_view::npos) {
        const std::string_view userinfo = authority_part.substr(0, at_pos);
        const auto sep = userinfo.find(':');
        if (sep != std::string_view::npos) {
          inline_user.assign(userinfo.substr(0, sep));
          inline_pass.assign(userinfo.substr(sep + 1));
        } else {
          inline_user.assign(userinfo);
        }
        rest.remove_prefix(at_pos + 1);
      }
      if (rest.empty()) {
        continue;
      }

      ice_server_entry_t entry;
      entry.url = scheme + ":" + std::string(rest);
      entry.is_turn = is_turn;

      if (is_turn) {
        if (!ephemeral_creds.first.empty() && !ephemeral_creds.second.empty()) {
          entry.username = ephemeral_creds.first;
          entry.credential = ephemeral_creds.second;
        } else if (!inline_user.empty() || !inline_pass.empty()) {
          entry.username = std::move(inline_user);
          entry.credential = std::move(inline_pass);
        } else {
          entry.username.assign(static_username);
          entry.credential.assign(static_password);
        }
      }

      out.push_back(std::move(entry));
    }

    return out;
  }
}  // namespace webrtc
