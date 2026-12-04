/**
 * @file src/webrtc_transport.cpp
 * @brief Native WebRTC media/input/clipboard/mic transport reusing Lumen's Moonlight pipeline.
 */

// standard includes
#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <limits>
#include <mutex>
#include <random>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

// lib includes
#include <boost/asio/ip/address.hpp>
#include <nlohmann/json.hpp>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <rtc/rtc.hpp>

// local includes
#include "abr.h"
#include "audio.h"
#include "clipboard.h"
#include "config.h"
#include "crypto.h"
#include "display_device.h"
#include "globals.h"
#include "input.h"
#include "logging.h"
#include "network.h"
#include "platform/common.h"
#include "process.h"
#include "rtsp.h"
#include "stream.h"
#include "uuid.h"
#include "video.h"
#include "webrtc_transport.h"

using namespace std::literals;

namespace webrtc {
  namespace {
    constexpr std::string_view kPlayoutDelayUri = "http://www.webrtc.org/experiments/rtp-hdrext/playout-delay"sv;
    constexpr std::string_view kAbsSendTimeUri = "http://www.webrtc.org/experiments/rtp-hdrext/abs-send-time"sv;
    constexpr std::string_view kMidUri = "urn:ietf:params:rtp-hdrext:sdes:mid"sv;
    constexpr std::string_view kHevcFmtp = "level-id=153;profile-id=1;tier-flag=0;tx-mode=SRST"sv;
    constexpr std::string_view kOpusFmtp = "stereo=1;sprop-stereo=1;useinbandfec=1;minptime=10;maxaveragebitrate=510000"sv;

    std::string to_lower_ascii(std::string_view s) {
      std::string out;
      out.reserve(s.size());
      for (unsigned char c : s) {
        out.push_back(static_cast<char>(std::tolower(c)));
      }
      return out;
    }

    std::string_view trim_ascii(std::string_view s) {
      while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) {
        s.remove_prefix(1);
      }
      while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
        s.remove_suffix(1);
      }
      return s;
    }

    bool iequals_ascii(std::string_view a, std::string_view b) {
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

    bool ends_with_icase(std::string_view text, std::string_view suffix) {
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

    std::atomic<std::uint32_t> g_next_launch_session_id {0x80000001u};

    struct normalized_authority_t {
      std::string host;
      std::string port;
      bool valid = false;
    };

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

    struct offer_video_info_t {
      bool present = false;
      std::string mid = "0";
      int h265_pt = -1;
      int h265_rtx_pt = -1;
      bool h265_remb = false;
      int h264_pt = -1;
      std::string h264_fmtp;
      int h264_rtx_pt = -1;
      bool h264_remb = false;
      std::string offered_codecs;
      std::uint8_t playout_delay_ext_id = 0;
      std::uint8_t abs_send_time_ext_id = 0;
      std::uint8_t mid_ext_id = 0;
    };

    bool has_rtcp_fb(const std::vector<std::string> &fbs, std::string_view token) {
      for (const auto &fb : fbs) {
        std::string_view sv = fb;
        while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) {
          sv.remove_prefix(1);
        }
        while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) {
          sv.remove_suffix(1);
        }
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

    struct offer_audio_info_t {
      bool present = false;
      std::string mid = "1";
      int opus_pt = -1;
      rtc::Description::Direction direction = rtc::Description::Direction::RecvOnly;
    };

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
            } else if ((iequals_ascii(rm->format, "H265") || iequals_ascii(rm->format, "HEVC")) && video_info.h265_pt < 0) {
              video_info.h265_pt = pt;
              video_info.h265_remb = has_rtcp_fb(rm->rtcpFbs, "goog-remb"sv);
            } else if (iequals_ascii(rm->format, "H264")) {
              std::string joined_fmtp;
              for (const auto &f : rm->fmtps) {
                if (!joined_fmtp.empty()) {
                  joined_fmtp.push_back(';');
                }
                joined_fmtp += f;
              }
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
            }
          }
        } else if (media->type() == "audio" && !audio_info.present) {
          audio_info.present = true;
          audio_info.mid = media->mid();
          audio_info.direction = media->direction();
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

    int resolve_appid(int requested_appid) {
      const auto &apps = proc::proc.get_apps();
      if (apps.empty()) {
        return 0;
      }

      if (requested_appid > 0) {
        const auto target_str = std::to_string(requested_appid);
        for (const auto &app : apps) {
          if (app.id == target_str) {
            return requested_appid;
          }
        }
      }

      if (requested_appid >= 0 && static_cast<std::size_t>(requested_appid) < apps.size()) {
        try {
          return std::stoi(apps[static_cast<std::size_t>(requested_appid)].id);
        } catch (...) {
        }
      }

      try {
        return std::stoi(apps.front().id);
      } catch (...) {
        return 0;
      }
    }

    host_cursor_override_t g_host_cursor_override;

    std::string format_cursor_hash_hex(std::uint64_t value) {
      static constexpr char kHex[] = "0123456789abcdef";
      std::string out(16, '0');
      for (int i = 15; i >= 0; --i) {
        out[static_cast<std::size_t>(i)] = kHex[value & 0xFU];
        value >>= 4U;
      }
      return out;
    }

    bool apply_session_host_cursor_pref(std::string_view session_id, session_cursor_pref_e pref) {
      bool effective = true;
      bool changed = false;
      {
        std::lock_guard lg {display_cursor_mutex};
        const bool prev = display_cursor;
        effective = g_host_cursor_override.set_session_pref(session_id, pref, prev);
        display_cursor = effective;
        changed = (effective != prev);
      }
      if (changed) {
        mail::man->event<bool>(mail::switch_cursor)->raise(effective);
      }
      return effective;
    }

    void release_session_host_cursor_pref(std::string_view session_id) {
      std::optional<bool> restored;
      bool changed = false;
      {
        std::lock_guard lg {display_cursor_mutex};
        const bool prev = display_cursor;
        restored = g_host_cursor_override.clear_session(session_id, prev);
        if (restored.has_value()) {
          display_cursor = *restored;
          changed = (*restored != prev);
        }
      }
      if (changed && restored.has_value()) {
        BOOST_LOG(info) << "WebRTC ["sv << session_id << "]: restored host cursor="sv
                        << (*restored ? "on"sv : "off"sv);
        mail::man->event<bool>(mail::switch_cursor)->raise(*restored);
      }
    }

    class webrtc_session_sink_t;

    struct managed_session_t {
      std::string session_id;
      std::string scale_override_key;
      std::shared_ptr<stream::session_t> stream_session;
      std::shared_ptr<webrtc_session_sink_t> sink;
      std::atomic<bool> host_prepared {false};
      std::atomic<bool> stream_started {false};
      std::atomic<bool> startup_cancelled {false};
      std::mutex startup_mutex;
      std::thread startup_thread;
    };

    std::string json_string_or(const nlohmann::json &obj, const char *key, std::string def = {}) {
      const auto it = obj.find(key);
      if (it == obj.end() || !it->is_string()) {
        return def;
      }
      return it->get<std::string>();
    }

    int json_int_or(const nlohmann::json &obj, const char *key, int def = 0) {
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

    double json_double_or(const nlohmann::json &obj, const char *key, double def = 0.0) {
      const auto it = obj.find(key);
      if (it == obj.end() || !it->is_number()) {
        return def;
      }
      const double d = it->get<double>();
      return std::isfinite(d) ? d : def;
    }

    bool json_bool_or(const nlohmann::json &obj, const char *key, bool def = false) {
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

    std::mutex g_sessions_mutex;
    std::unordered_map<std::string, std::shared_ptr<managed_session_t>> g_sessions;
    int g_pending_sessions {0};

    void schedule_async_stop(std::string session_id) {
      std::thread([sid = std::move(session_id)]() {
        platf::set_thread_name("webrtc::cleanup");
        stop_session(sid);
      }).detach();
    }

    class video_rtcp_handler_t final: public rtc::MediaHandler {
    public:
      using nack_callback_t = std::function<void(const std::vector<std::uint16_t> &, const rtc::message_callback &)>;
      using pli_callback_t = std::function<void()>;
      using remb_callback_t = std::function<void(std::uint64_t)>;

      video_rtcp_handler_t(
        std::uint32_t media_ssrc,
        nack_callback_t on_nack,
        pli_callback_t on_pli,
        remb_callback_t on_remb = {}
      ):
          media_ssrc_ {media_ssrc},
          on_nack_ {std::move(on_nack)},
          on_pli_ {std::move(on_pli)},
          on_remb_ {std::move(on_remb)} {}

      void outgoing(rtc::message_vector &messages, [[maybe_unused]] const rtc::message_callback &send) override {
        for (auto &msg : messages) {
          if (msg && rtc::IsRtcp(*msg)) {
            msg->type = rtc::Message::Control;
          }
        }
      }

      void incoming(rtc::message_vector &messages, const rtc::message_callback &send) override {
        for (const auto &msg : messages) {
          if (!msg || !rtc::IsRtcp(*msg)) {
            continue;
          }

          std::size_t offset = 0;
          while (offset + sizeof(rtc::RtcpHeader) <= msg->size()) {
            const auto *hdr = reinterpret_cast<const rtc::RtcpHeader *>(msg->data() + offset);
            const std::size_t pkt_len = hdr->lengthInBytes();
            if (pkt_len < sizeof(rtc::RtcpHeader) || offset + pkt_len > msg->size()) {
              break;
            }

            const std::uint8_t pt = hdr->payloadType();
            const std::uint8_t fmt = hdr->reportCount();

            if (pt == 205 && fmt == 1 && pkt_len >= sizeof(rtc::RtcpFbHeader) + sizeof(rtc::RtcpNackPart)) {
              // Generic NACK (RFC 4585)
              const auto *fb = reinterpret_cast<const rtc::RtcpFbHeader *>(msg->data() + offset);
              if (fb->mediaSourceSSRC() == media_ssrc_) {
                std::vector<std::uint16_t> seqs;
                const std::size_t fci_bytes = pkt_len - sizeof(rtc::RtcpFbHeader);
                const std::size_t fci_count = fci_bytes / sizeof(rtc::RtcpNackPart);
                const auto *parts = reinterpret_cast<const rtc::RtcpNackPart *>(msg->data() + offset + sizeof(rtc::RtcpFbHeader));
                for (std::size_t i = 0; i < fci_count; ++i) {
                  auto part = parts[i];
                  auto expanded = part.getSequenceNumbers();
                  seqs.insert(seqs.end(), expanded.begin(), expanded.end());
                }
                if (!seqs.empty() && on_nack_) {
                  on_nack_(seqs, send);
                }
              }
            } else if (pt == 206 && (fmt == 1 || fmt == 4) && pkt_len >= sizeof(rtc::RtcpFbHeader)) {
              // PLI (fmt=1) or FIR (fmt=4)
              const auto *fb = reinterpret_cast<const rtc::RtcpFbHeader *>(msg->data() + offset);
              if (fb->mediaSourceSSRC() == media_ssrc_ && on_pli_) {
                on_pli_();
              }
            } else if (pt == 206 && fmt == 15 && on_remb_) {
              // Receiver Estimated Maximum Bitrate (REMB)
              if (const auto remb_bps = parse_rtcp_remb_bps(msg->data() + offset, pkt_len, media_ssrc_)) {
                on_remb_(*remb_bps);
              }
            }

            offset += pkt_len;
          }
        }
      }

    private:
      std::uint32_t media_ssrc_;
      nack_callback_t on_nack_;
      pli_callback_t on_pli_;
      remb_callback_t on_remb_;
    };

    class webrtc_session_sink_t final: public session_sink_t, public std::enable_shared_from_this<webrtc_session_sink_t> {
    public:
      struct init_t {
        std::string session_id;
        std::uint32_t launch_session_id = 0;
        bool use_hevc = false;
        bool enable_mic = false;
        bool enable_clipboard = true;
        bool enable_abr = false;
        bool enable_adaptive_resolution = false;
        int initial_width = 1920;
        int initial_height = 1080;
        int target_fps = 60;
        double scale = 1.0;
        int packetsize = 1120;
        int initial_video_bitrate_kbps = 15000;
        int configured_total_bitrate_kbps = 20000;
        std::uint8_t video_pt = 96;
        std::uint8_t video_rtx_pt = 0;
        bool rtx_negotiated = false;
        std::uint32_t video_ssrc = 0;
        std::uint32_t video_rtx_ssrc = 0;
        std::uint8_t playout_delay_ext_id = 0;
        std::uint8_t abs_send_time_ext_id = 0;
        std::uint8_t mid_ext_id = 0;
        std::string video_mid;
        std::uint8_t audio_pt = 111;
        std::uint32_t audio_ssrc = 0;
        std::string cname;
      };

      explicit webrtc_session_sink_t(init_t cfg):
          cfg_ {std::move(cfg)},
          target_video_bitrate_kbps_ {std::max(1000, cfg_.initial_video_bitrate_kbps)},
          configured_total_bitrate_kbps_ {std::max(dynamic_param::min_bitrate_kbps, cfg_.configured_total_bitrate_kbps)},
          video_rtp_config_ {std::make_shared<rtc::RtpPacketizationConfig>(
            cfg_.video_ssrc,
            cfg_.cname,
            cfg_.video_pt,
            rtc::RtpPacketizer::VideoClockRate
          )},
          rtx_cache_ {512, 30ms},
          enable_abr_ {cfg_.enable_abr || config::stream.auto_bitrate},
          enable_adaptive_resolution_ {cfg_.enable_adaptive_resolution},
          adaptive_res_ {cfg_.initial_width, cfg_.initial_height} {
        video_rtp_config_->playoutDelayId = cfg_.playout_delay_ext_id;
        video_rtp_config_->playoutDelayMin = 0;
        video_rtp_config_->playoutDelayMax = 0;  // min=0/max=0 enables Chromium zero-latency render path
        if (cfg_.mid_ext_id > 0 && !cfg_.video_mid.empty() && cfg_.video_mid.size() <= 16) {
          video_rtp_config_->midId = cfg_.mid_ext_id;
          video_rtp_config_->mid = cfg_.video_mid;
        }

        const auto max_frag = static_cast<std::size_t>(std::clamp(cfg_.packetsize, 512, 1200));
        if (cfg_.use_hevc) {
          packetizer_ = std::make_shared<rtc::H265RtpPacketizer>(
            rtc::NalUnit::Separator::StartSequence,
            video_rtp_config_,
            max_frag
          );
        } else {
          packetizer_ = std::make_shared<rtc::H264RtpPacketizer>(
            rtc::NalUnit::Separator::StartSequence,
            video_rtp_config_,
            max_frag
          );
        }
      }

      ~webrtc_session_sink_t() override {
        close();
      }

      [[nodiscard]] bool has_peer_failed() const noexcept {
        return peer_failed_.load(std::memory_order_acquire);
      }

      void start_connect_timeout() {
        if (closed_.load(std::memory_order_acquire) || ever_connected_.load(std::memory_order_acquire)) {
          return;
        }
        auto self_weak = weak_from_this();
        std::lock_guard lg {connect_timeout_mutex_};
        if (connect_timeout_task_id_) {
          return;
        }
        connect_timeout_task_id_ = task_pool.pushDelayed([self_weak]() {
          if (auto s = self_weak.lock()) {
            {
              std::lock_guard tlg {s->connect_timeout_mutex_};
              s->connect_timeout_task_id_.reset();
            }
            if (!s->closed_.load(std::memory_order_acquire) &&
                !s->ever_connected_.load(std::memory_order_acquire)) {
              BOOST_LOG(warning) << "WebRTC ["sv << s->cfg_.session_id
                                 << "]: PeerConnection failed to reach Connected within 30s, stopping session"sv;
              schedule_async_stop(s->cfg_.session_id);
            }
          }
        }, 30s).task_id;
      }

      void bind_stream_session(std::weak_ptr<stream::session_t> stream_session) {
        std::lock_guard lg {session_ref_mutex_};
        stream_session_ = std::move(stream_session);
      }

      void bind_peer_and_tracks(
        std::shared_ptr<rtc::PeerConnection> pc,
        std::shared_ptr<rtc::Track> video_track,
        std::shared_ptr<rtc::Track> audio_track
      ) {
        pc_ = std::move(pc);
        video_track_ = std::move(video_track);
        audio_track_ = std::move(audio_track);

        auto self_weak = weak_from_this();

        if (video_track_) {
          auto rtcp_handler = std::make_shared<video_rtcp_handler_t>(
            cfg_.video_ssrc,
            [self_weak](const std::vector<std::uint16_t> &seqs, const rtc::message_callback &send) {
              if (auto self = self_weak.lock()) {
                self->handle_nack(seqs, send);
              }
            },
            [self_weak]() {
              if (auto self = self_weak.lock()) {
                self->request_idr_throttled();
              }
            },
            [self_weak](std::uint64_t remb_bps) {
              if (auto self = self_weak.lock()) {
                self->handle_remb(remb_bps);
              }
            }
          );
          video_track_->setMediaHandler(rtcp_handler);
          video_track_->onOpen([self_weak]() {
            if (auto self = self_weak.lock()) {
              bool need_idr = true;
              bool flushed_cached_idr = false;
              {
                std::lock_guard vlock {self->video_send_mutex_};
                if (self->closed_.load(std::memory_order_acquire)) {
                  return;
                }
                self->video_open_.store(true, std::memory_order_release);
                const auto now = std::chrono::steady_clock::now();
                const bool has_fresh_idr =
                  !self->preopen_idr_.empty() &&
                  self->preopen_idr_time_ != std::chrono::steady_clock::time_point {} &&
                  (now - self->preopen_idr_time_) < 3s;
                if (has_fresh_idr) {
                  flushed_cached_idr = self->enqueue_video_frame_locked(
                    self->preopen_idr_.data(),
                    self->preopen_idr_.size(),
                    true,
                    false,
                    now
                  );
                  need_idr = self->preopen_pframe_seen_;
                  {
                    std::lock_guard glock {self->gate_mutex_};
                    if (need_idr) {
                      self->frame_gate_.require_idr();
                    } else {
                      self->frame_gate_.reset();
                    }
                  }
                } else {
                  std::lock_guard glock {self->gate_mutex_};
                  self->frame_gate_.require_idr();
                }
                self->preopen_idr_.clear();
                self->preopen_idr_.shrink_to_fit();
                self->preopen_pframe_seen_ = false;
              }
              if (flushed_cached_idr) {
                self->pacer_cv_.notify_one();
              }
              {
                std::lock_guard lg {self->remb_mutex_};
                const auto now = std::chrono::steady_clock::now();
                self->remb_controller_.mark_started(now);
                self->last_send_rate_sample_time_ = now;
                self->last_send_rate_sample_bytes_ = self->total_video_wire_bytes_sent_.load(std::memory_order_relaxed);
              }
              BOOST_LOG(info) << "WebRTC ["sv << self->cfg_.session_id
                              << "]: video track open (cached_idr="sv << (flushed_cached_idr ? "flushed"sv : "none"sv)
                              << ", request_idr="sv << (need_idr ? "yes"sv : "no"sv) << ")"sv;
              if (need_idr) {
                self->request_idr_now();
              }
            }
          });
          video_track_->onClosed([self_weak]() {
            if (auto self = self_weak.lock()) {
              self->video_open_.store(false, std::memory_order_release);
            }
          });
        }

        if (audio_track_) {
          audio_track_->onOpen([self_weak]() {
            if (auto self = self_weak.lock()) {
              self->audio_open_.store(true, std::memory_order_release);
              BOOST_LOG(info) << "WebRTC ["sv << self->cfg_.session_id << "]: audio track open"sv;
            }
          });
          audio_track_->onClosed([self_weak]() {
            if (auto self = self_weak.lock()) {
              self->audio_open_.store(false, std::memory_order_release);
            }
          });
          if (cfg_.enable_mic && config::audio.stream_mic) {
            audio_track_->onMessage(
              [self_weak](rtc::binary message) {
                if (auto self = self_weak.lock()) {
                  self->handle_incoming_mic_rtp(message);
                }
              },
              nullptr
            );
          }
        }

        if (pc_) {
          pc_->onDataChannel([self_weak](std::shared_ptr<rtc::DataChannel> dc) {
            if (auto self = self_weak.lock()) {
              self->attach_datachannel(std::move(dc));
            }
          });
          pc_->onStateChange([self_weak](rtc::PeerConnection::State state) {
            auto self = self_weak.lock();
            if (!self) {
              return;
            }
            BOOST_LOG(info) << "WebRTC ["sv << self->cfg_.session_id << "]: PeerConnection state="sv << state;
            if (state == rtc::PeerConnection::State::Connected) {
              self->ever_connected_.store(true, std::memory_order_release);
              self->cancel_connect_timeout();
              const auto prev = self->disconnect_gen_.fetch_add(1, std::memory_order_acq_rel);
              if (prev > 0 && !self->closed_.load(std::memory_order_acquire)) {
                BOOST_LOG(info) << "WebRTC ["sv << self->cfg_.session_id << "]: ICE recovered within grace period, requesting IDR"sv;
                self->request_idr_now();
              }
            } else if (state == rtc::PeerConnection::State::Disconnected) {
              if (!self->closed_.load(std::memory_order_acquire)) {
                const auto gen = self->disconnect_gen_.fetch_add(1, std::memory_order_acq_rel) + 1;
                std::thread([self_weak, gen]() {
                  for (int i = 0; i < 20; ++i) {
                    std::this_thread::sleep_for(250ms);
                    auto s = self_weak.lock();
                    if (!s || s->closed_.load(std::memory_order_acquire) ||
                        s->disconnect_gen_.load(std::memory_order_acquire) != gen) {
                      return;
                    }
                  }
                  if (auto s = self_weak.lock()) {
                    if (!s->closed_.load(std::memory_order_acquire) &&
                        s->disconnect_gen_.load(std::memory_order_acquire) == gen) {
                      BOOST_LOG(warning) << "WebRTC ["sv << s->cfg_.session_id << "]: ICE still disconnected after 5s grace period, stopping session"sv;
                      schedule_async_stop(s->cfg_.session_id);
                    }
                  }
                }).detach();
              }
            } else if (state == rtc::PeerConnection::State::Failed ||
                       state == rtc::PeerConnection::State::Closed) {
              self->peer_failed_.store(true, std::memory_order_release);
              self->cancel_connect_timeout();
              if (!self->closed_.load(std::memory_order_acquire)) {
                schedule_async_stop(self->cfg_.session_id);
              }
            }
          });
        }

        pacer_running_.store(true, std::memory_order_release);
        pacer_thread_ = std::thread([this]() {
          pacer_loop();
        });
      }

      bool enqueue_video_frame_locked(
        const std::uint8_t *data,
        std::size_t size,
        bool is_idr,
        bool backlog_exceeded,
        std::chrono::steady_clock::time_point now
      ) {
        // Convert steady_clock timestamp to 90 kHz RTP clock.
        if (!video_epoch_set_) {
          video_epoch_ = now;
          video_epoch_set_ = true;
        }
        const auto elapsed_us = std::chrono::duration_cast<std::chrono::microseconds>(now - video_epoch_).count();
        const std::uint32_t rtp_ts = video_rtp_config_->startTimestamp +
                                     static_cast<std::uint32_t>((static_cast<std::uint64_t>(std::max<std::int64_t>(0, elapsed_us)) * 90ULL) / 1000ULL);

        auto frame_msg = rtc::make_message(size);
        std::memcpy(frame_msg->data(), data, size);
        frame_msg->frameInfo = std::make_shared<rtc::FrameInfo>(rtp_ts);
        frame_msg->frameInfo->payloadType = cfg_.video_pt;

        rtc::message_vector packets;
        packets.push_back(std::move(frame_msg));
        packetizer_->outgoing(packets, [](rtc::message_ptr) {});

        if (packets.empty()) {
          return false;
        }

        {
          std::lock_guard qlock {pacer_mutex_};
          if (is_idr && backlog_exceeded && !pacer_queue_.empty()) {
            pacer_queue_.clear();
            queued_bytes_ = 0;
          }
          for (auto &pkt : packets) {
            if (!pkt || pkt->size() < 12) {
              continue;
            }
            queued_bytes_ += pkt->size();
            pacer_queue_.push_back(std::move(pkt));
          }
        }
        return true;
      }

      void send_video(
        const std::uint8_t *data,
        std::size_t size,
        bool is_idr,
        std::optional<std::chrono::steady_clock::time_point> frame_timestamp
      ) override {
        if (closed_.load(std::memory_order_acquire) || !data || size == 0) {
          return;
        }

        const auto now = frame_timestamp.value_or(std::chrono::steady_clock::now());
        bool should_notify_pacer = false;
        bool should_request_idr = false;

        {
          std::lock_guard vlock {video_send_mutex_};
          if (closed_.load(std::memory_order_acquire)) {
            return;
          }
          if (!video_open_.load(std::memory_order_acquire)) {
            // Cache the most recent IDR encoded while DTLS/SRTP is still finishing so onOpen()
            // can deliver an immediately decodable first frame without waiting for a new encode.
            constexpr std::size_t kMaxPreopenIdrBytes = 4 * 1024 * 1024;
            if (is_idr && size <= kMaxPreopenIdrBytes) {
              preopen_idr_.assign(data, data + size);
              preopen_idr_time_ = now;
              preopen_pframe_seen_ = false;
            } else if (!preopen_idr_.empty()) {
              preopen_pframe_seen_ = true;
            }
            return;
          }

          // Check pacing queue backlog BEFORE assigning RTP sequence numbers.
          // Only trigger a drop when truly backed up (>80ms or >300 queued packets)
          // so normal IDR/scroll frames never trip a self-inflicted IDR storm.
          bool backlog_exceeded = false;
          {
            std::lock_guard qlock {pacer_mutex_};
            const double pacing_bps = effective_pacing_bps();
            const double queued_ms = pacing_bps > 0.0 ?
                                       (static_cast<double>(queued_bytes_) * 8000.0 / pacing_bps) :
                                       0.0;
            if (queued_ms > 80.0 || pacer_queue_.size() > 300) {
              backlog_exceeded = true;
            }
          }

          frame_gate_decision_t decision {};
          {
            std::lock_guard glock {gate_mutex_};
            decision = frame_gate_.evaluate(is_idr, backlog_exceeded);
          }

          if (!decision.admit) {
            should_request_idr = decision.request_idr;
          } else {
            should_notify_pacer = enqueue_video_frame_locked(data, size, is_idr, backlog_exceeded, now);
          }
        }

        if (should_request_idr) {
          BOOST_LOG(warning) << "WebRTC ["sv << cfg_.session_id << "]: pacing backlog drop -> requesting IDR"sv;
          request_idr_throttled();
          return;
        }
        if (should_notify_pacer) {
          pacer_cv_.notify_one();
        }
      }

      void send_audio(
        const std::uint8_t *data,
        std::size_t size,
        int packet_duration_ms
      ) override {
        if (closed_.load(std::memory_order_acquire) || !audio_open_.load(std::memory_order_acquire) || !audio_track_ || !data || size == 0) {
          return;
        }

        const std::uint16_t seq = audio_seq_++;
        const auto frame = audio_rtp_clock_.next(packet_duration_ms);
        const std::uint32_t ts = frame.timestamp;

        rtc::binary rtp(12 + size);
        rtp[0] = static_cast<std::byte>(0x80);  // V=2
        rtp[1] = static_cast<std::byte>((frame.marker ? 0x80u : 0x00u) | (cfg_.audio_pt & 0x7Fu));
        write_be16(rtp.data() + 2, seq);
        write_be32(rtp.data() + 4, ts);
        write_be32(rtp.data() + 8, cfg_.audio_ssrc);
        std::memcpy(rtp.data() + 12, data, size);

        try {
          if (audio_track_->isOpen()) {
            audio_track_->send(std::move(rtp));
            ++audio_sr_packet_count_;
            audio_sr_octet_count_ += static_cast<std::uint32_t>(size);
            maybe_send_audio_rtcp_sr(ts, frame.marker);
          }
        } catch (const std::exception &e) {
          BOOST_LOG(debug) << "WebRTC ["sv << cfg_.session_id << "]: audio send error: "sv << e.what();
        }
      }

      void send_clipboard(const clipboard::payload_t &wire_bytes) override {
        if (closed_.load(std::memory_order_acquire) || !cfg_.enable_clipboard) {
          return;
        }
        auto dc = get_control_dc();
        if (!dc || !dc->isOpen()) {
          return;
        }

        const auto decoded = clipboard::decode_frame(
          std::string_view(reinterpret_cast<const char *>(wire_bytes.data()), wire_bytes.size())
        );
        if (!decoded) {
          return;
        }

        nlohmann::json msg;
        if (decoded->kind == clipboard::kind_e::text) {
          msg["type"] = "clipboard_text";
          msg["text"] = std::string(reinterpret_cast<const char *>(decoded->payload.data()), decoded->payload.size());
        } else if (decoded->kind == clipboard::kind_e::png) {
          msg["type"] = "clipboard_png";
          msg["base64"] = base64_encode(decoded->payload.data(), decoded->payload.size());
        } else if (decoded->kind == clipboard::kind_e::ref) {
          try {
            const auto ref = nlohmann::json::parse(
              reinterpret_cast<const char *>(decoded->payload.data()),
              reinterpret_cast<const char *>(decoded->payload.data()) + decoded->payload.size()
            );
            const auto id = ref.value("id", std::string {});
            if (id.empty()) {
              return;
            }
            const auto blob = clipboard::get_blob(id, false);
            if (!blob.found) {
              return;
            }
            if (blob.mime == "image/png") {
              msg["type"] = "clipboard_png";
              msg["base64"] = base64_encode(blob.bytes.data(), blob.bytes.size());
            } else if (blob.mime == "text/plain") {
              msg["type"] = "clipboard_text";
              msg["text"] = std::string(reinterpret_cast<const char *>(blob.bytes.data()), blob.bytes.size());
            } else {
              return;
            }
          } catch (...) {
            return;
          }
        } else {
          return;
        }

        try {
          dc->send(msg.dump());
        } catch (const std::exception &e) {
          BOOST_LOG(debug) << "WebRTC ["sv << cfg_.session_id << "]: clipboard send error: "sv << e.what();
        }
      }

      void on_bitrate_updated(int video_bitrate_kbps) override {
        if (video_bitrate_kbps > 0) {
          target_video_bitrate_kbps_.store(video_bitrate_kbps, std::memory_order_relaxed);
        }
      }

      [[nodiscard]] bool abr_enabled() const noexcept override {
        return enable_abr_.load(std::memory_order_relaxed);
      }

      void mark_stopping_by_manager() noexcept {
        stopping_by_manager_.store(true, std::memory_order_release);
      }

      [[nodiscard]] bool is_closed() const noexcept {
        return closed_.load(std::memory_order_acquire);
      }

      void notify_stream_started() {
        if (video_open_.load(std::memory_order_acquire) && !closed_.load(std::memory_order_acquire)) {
          request_idr_now();
        }
      }

      void close() override {
        if (closed_.exchange(true, std::memory_order_acq_rel)) {
          return;
        }

        const bool external_close = !stopping_by_manager_.load(std::memory_order_acquire);

        cancel_connect_timeout();
        {
          std::lock_guard vlock {video_send_mutex_};
          video_open_.store(false, std::memory_order_release);
          preopen_idr_.clear();
          preopen_idr_.shrink_to_fit();
          preopen_pframe_seen_ = false;
        }
        audio_open_.store(false, std::memory_order_release);

        pacer_running_.store(false, std::memory_order_release);
        pacer_cv_.notify_all();
        if (pacer_thread_.joinable() && pacer_thread_.get_id() != std::this_thread::get_id()) {
          pacer_thread_.join();
        }

        {
          std::lock_guard lg {resize_mutex_};
          resize_stopping_ = true;
          has_pending_resize_ = false;
        }
        resize_cv_.notify_all();
        if (resize_thread_.joinable() && resize_thread_.get_id() != std::this_thread::get_id()) {
          resize_thread_.join();
        }

        {
          std::lock_guard lg {cursor_sync_mutex_};
          cursor_sync_stopping_ = true;
          cursor_sync_enabled_ = false;
        }
        cursor_sync_cv_.notify_all();
        if (cursor_sync_thread_.joinable() && cursor_sync_thread_.get_id() != std::this_thread::get_id()) {
          cursor_sync_thread_.join();
        }
        release_session_host_cursor_pref(cfg_.session_id);

        if (pc_) {
          try {
            pc_->resetCallbacks();
          } catch (...) {
          }
        }

        std::shared_ptr<rtc::DataChannel> old_control_dc;
        std::shared_ptr<rtc::DataChannel> old_motion_dc;
        {
          std::lock_guard lg {dc_mutex_};
          old_control_dc = std::move(control_dc_);
          old_motion_dc = std::move(motion_dc_);
        }
        if (old_control_dc) {
          try {
            old_control_dc->resetCallbacks();
            old_control_dc->close();
          } catch (...) {
          }
        }
        if (old_motion_dc) {
          try {
            old_motion_dc->resetCallbacks();
            old_motion_dc->close();
          } catch (...) {
          }
        }

        if (video_track_) {
          try {
            video_track_->close();
          } catch (...) {
          }
        }
        if (audio_track_) {
          try {
            audio_track_->close();
          } catch (...) {
          }
        }
        if (pc_) {
          try {
            pc_->close();
          } catch (...) {
          }
        }

        if (external_close) {
          schedule_async_stop(cfg_.session_id);
        }
      }

    private:
      void cancel_connect_timeout() {
        std::optional<task_pool_util::TaskPool::task_id_t> id;
        {
          std::lock_guard lg {connect_timeout_mutex_};
          id = connect_timeout_task_id_;
          connect_timeout_task_id_.reset();
        }
        if (id) {
          task_pool.cancel(*id);
        }
      }

      double effective_pacing_bps() const noexcept {
        const double target_bps = static_cast<double>(target_video_bitrate_kbps_.load(std::memory_order_relaxed)) * 1000.0;
        // Never trickle frames slower than 40 Mbps so even large IDR frames clear in <10ms
        // while avoiding single-shot UDP bursts over VPN tunnels.
        return std::max(40'000'000.0, target_bps * 4.0);
      }

      std::shared_ptr<stream::session_t> lock_stream_session() {
        std::lock_guard lg {session_ref_mutex_};
        return stream_session_.lock();
      }

      std::shared_ptr<rtc::DataChannel> get_control_dc() {
        std::lock_guard lg {dc_mutex_};
        return control_dc_;
      }

      void request_idr_now() {
        if (auto ss = lock_stream_session()) {
          stream::session::request_idr(*ss);
        }
      }

      void request_idr_throttled() {
        const auto now = std::chrono::steady_clock::now();
        {
          std::lock_guard lg {idr_mutex_};
          if (last_idr_request_ != std::chrono::steady_clock::time_point {} &&
              (now - last_idr_request_) < 300ms) {
            return;
          }
          last_idr_request_ = now;
        }
        request_idr_now();
      }

      void attach_datachannel(std::shared_ptr<rtc::DataChannel> dc) {
        if (!dc) {
          return;
        }
        const auto label = dc->label();
        BOOST_LOG(info) << "WebRTC ["sv << cfg_.session_id << "]: DataChannel opened label="sv << label;

        auto self_weak = weak_from_this();
        if (label == "control") {
          std::shared_ptr<rtc::DataChannel> prev_dc;
          {
            std::lock_guard lg {dc_mutex_};
            if (closed_.load(std::memory_order_acquire)) {
              try {
                dc->resetCallbacks();
                dc->close();
              } catch (...) {
              }
              return;
            }
            prev_dc = std::exchange(control_dc_, dc);
          }
          if (prev_dc && prev_dc != dc) {
            try {
              prev_dc->resetCallbacks();
              prev_dc->close();
            } catch (...) {
            }
          }
          dc->onMessage(
            [self_weak](rtc::binary data) {
              if (auto self = self_weak.lock()) {
                self->handle_binary_input(data);
              }
            },
            [self_weak](rtc::string text) {
              if (auto self = self_weak.lock()) {
                self->handle_control_json(text);
              }
            }
          );
        } else if (label == "motion") {
          std::shared_ptr<rtc::DataChannel> prev_dc;
          {
            std::lock_guard lg {dc_mutex_};
            if (closed_.load(std::memory_order_acquire)) {
              try {
                dc->resetCallbacks();
                dc->close();
              } catch (...) {
              }
              return;
            }
            prev_dc = std::exchange(motion_dc_, dc);
          }
          if (prev_dc && prev_dc != dc) {
            try {
              prev_dc->resetCallbacks();
              prev_dc->close();
            } catch (...) {
            }
          }
          dc->onMessage(
            [self_weak](rtc::binary data) {
              if (auto self = self_weak.lock()) {
                self->handle_binary_input(data);
              }
            },
            nullptr
          );
        }
      }

      void handle_binary_input(const rtc::binary &data) {
        if (closed_.load(std::memory_order_acquire) || data.empty()) {
          return;
        }
        auto ss = lock_stream_session();
        if (!ss) {
          return;
        }
        auto inp = stream::session::get_input(*ss);
        if (!inp) {
          return;
        }
        std::vector<std::uint8_t> bytes(data.size());
        std::memcpy(bytes.data(), data.data(), data.size());
        input::passthrough(inp, std::move(bytes));
      }

      void handle_control_json(const rtc::string &text) {
        if (closed_.load(std::memory_order_acquire) || text.empty()) {
          return;
        }
        try {
          nlohmann::json msg = nlohmann::json::parse(text);
          if (!msg.is_object()) {
            return;
          }
          const auto type = json_string_or(msg, "type");
          if (type == "idr") {
            request_idr_throttled();
          } else if (type == "resize") {
            const int req_w = json_int_or(msg, "width", 0);
            const int req_h = json_int_or(msg, "height", 0);
            std::optional<double> req_scale;
            if (const auto it = msg.find("scale"); it != msg.end() && it->is_number()) {
              const double s = it->get<double>();
              if (std::isfinite(s) && s >= 1.0 && s <= 2.0) {
                req_scale = s;
              }
            }
            const bool has_dims = (req_w >= 640 && req_h >= 360);
            if (has_dims || req_scale.has_value()) {
              schedule_resize(has_dims ? req_w : 0, has_dims ? req_h : 0, req_scale);
            }
          } else if (type == "set_scale") {
            if (const auto it = msg.find("scale"); it != msg.end() && it->is_number()) {
              const double req_scale = it->get<double>();
              if (std::isfinite(req_scale) && req_scale >= 1.0 && req_scale <= 2.0) {
                schedule_resize(0, 0, req_scale);
              }
            }
          } else if (type == "set_bitrate") {
            const int req_kbps = std::clamp(json_int_or(msg, "bitrateKbps", 0), 1000, 150000);
            if (auto ss = lock_stream_session()) {
              const auto key = stream::session::client_key(*ss);
              const bool ok = stream::session::set_session_bitrate(key, req_kbps, false);
              const int actual = stream::session::current_total_bitrate_kbps(*ss);
              if (ok) {
                configured_total_bitrate_kbps_.store(req_kbps, std::memory_order_relaxed);
                abr::update_current_bitrate(key, req_kbps, config::host_max_bitrate_kbps());
                BOOST_LOG(info) << "WebRTC ["sv << cfg_.session_id << "]: live bitrate set to "sv << actual << " Kbps"sv;
              }
              send_control_json({
                {"type", "bitrate"},
                {"ok", ok},
                {"bitrateKbps", actual},
              });
            }
          } else if (type == "set_abr") {
            const bool enabled = json_bool_or(msg, "enabled", false);
            enable_abr_.store(enabled, std::memory_order_release);
            if (auto ss = lock_stream_session()) {
              const auto key = stream::session::client_key(*ss);
              if (enabled) {
                const int cur = stream::session::current_total_bitrate_kbps(*ss);
                const int ceil_kbps = std::max(cur, configured_total_bitrate_kbps_.load(std::memory_order_relaxed));
                abr::config_t abr_cfg;
                abr_cfg.enabled = true;
                abr_cfg.min_bitrate_kbps = std::min(2000, ceil_kbps);
                abr_cfg.max_bitrate_kbps = ceil_kbps;
                abr_cfg.client_min_kbps = 0;
                abr_cfg.client_max_kbps = ceil_kbps;
                abr_cfg.mode = abr::mode_e::low_latency;
                abr::enable(key, abr_cfg, cur, config::host_max_bitrate_kbps());
              } else {
                abr::disable(key);
              }
            }
            BOOST_LOG(info) << "WebRTC ["sv << cfg_.session_id << "]: live ABR="sv << (enabled ? "on"sv : "off"sv);
            send_control_json({
              {"type", "abr"},
              {"enabled", enabled},
            });
          } else if (type == "set_adaptive_resolution") {
            const bool enabled = json_bool_or(msg, "enabled", false);
            enable_adaptive_resolution_.store(enabled, std::memory_order_release);
            resolution_step_t cur {};
            resolution_step_t base {};
            bool was_scaled = false;
            {
              std::lock_guard lg {adaptive_res_mutex_};
              base = adaptive_res_.base_step();
              was_scaled = adaptive_res_.is_scaled();
              if (!enabled && was_scaled) {
                adaptive_res_.reset_to_base();
              }
              cur = adaptive_res_.current_step();
            }
            BOOST_LOG(info) << "WebRTC ["sv << cfg_.session_id << "]: adaptive resolution="sv
                            << (enabled ? "on"sv : "off"sv);
            if (!enabled && was_scaled) {
              schedule_adaptive_scale(base.width, base.height, base.width, base.height, false, "disabled");
            } else {
              send_control_json({
                {"type", "adaptive_resolution"},
                {"enabled", enabled},
                {"scaled", enabled && cur != base},
                {"width", cur.width},
                {"height", cur.height},
                {"baseWidth", base.width},
                {"baseHeight", base.height},
                {"reason", enabled ? "enabled" : "disabled"},
              });
            }
          } else if (type == "switch_display") {
            const int idx = json_int_or(msg, "index", -1);
            if (idx >= 0) {
              BOOST_LOG(info) << "WebRTC ["sv << cfg_.session_id << "]: switching display to index="sv << idx;
              mail::man->event<int>(mail::switch_display)->raise(idx);
              send_control_json({
                {"type", "display_switched"},
                {"index", idx},
              });
            }
          } else if (type == "set_cursor_mode") {
            const auto mode_str = msg.contains("mode") && msg["mode"].is_string() ? msg["mode"].get<std::string>() : std::string("remote");
            const bool local_mode = (mode_str == "local");
            const bool sync_shape = msg.contains("syncShape") ? json_bool_or(msg, "syncShape", local_mode) : local_mode;
            const bool show = apply_session_host_cursor_pref(
              cfg_.session_id,
              local_mode ? session_cursor_pref_e::hide : session_cursor_pref_e::show
            );
            set_cursor_shape_sync(local_mode && sync_shape);
            BOOST_LOG(info) << "WebRTC ["sv << cfg_.session_id << "]: cursor mode="sv
                            << (local_mode ? "local"sv : "remote"sv)
                            << " host_cursor="sv << (show ? "on"sv : "off"sv)
                            << " sync_shape="sv << ((local_mode && sync_shape) ? "on"sv : "off"sv);
            send_control_json({
              {"type", "host_cursor"},
              {"enabled", show},
            });
            send_control_json({
              {"type", "cursor_mode"},
              {"mode", local_mode ? "local" : "remote"},
              {"hostCursor", show},
              {"syncShape", local_mode && sync_shape},
            });
          } else if (type == "set_host_cursor") {
            bool requested = true;
            {
              std::lock_guard lg {display_cursor_mutex};
              requested = msg.contains("enabled") ? json_bool_or(msg, "enabled", display_cursor) : !display_cursor;
            }
            const bool show = apply_session_host_cursor_pref(
              cfg_.session_id,
              requested ? session_cursor_pref_e::show : session_cursor_pref_e::hide
            );
            if (msg.contains("syncShape")) {
              set_cursor_shape_sync(json_bool_or(msg, "syncShape", !requested));
            } else if (requested) {
              set_cursor_shape_sync(false);
            }
            BOOST_LOG(info) << "WebRTC ["sv << cfg_.session_id << "]: host cursor="sv << (show ? "on"sv : "off"sv);
            send_control_json({
              {"type", "host_cursor"},
              {"enabled", show},
            });
          } else if (type == "stats") {
            auto ss = lock_stream_session();
            if (!ss) {
              return;
            }
            const auto stats = parse_control_stats_object(msg);
            const auto now = std::chrono::steady_clock::now();
            int remb_cap_kbps = 0;
            int last_remb_kbps = 0;
            {
              std::lock_guard lg {remb_mutex_};
              remb_cap_kbps = remb_controller_.fresh_cap_kbps(now);
              last_remb_kbps = remb_controller_.last_remb_kbps();
            }
            if (last_stats_log_ == std::chrono::steady_clock::time_point {} || (now - last_stats_log_) >= 5s) {
              last_stats_log_ = now;
              BOOST_LOG(info) << "WebRTC stats ["sv << cfg_.session_id << "]: fps="sv << stats.fps
                              << " rx="sv << stats.rx_mbps << "Mbps target="sv << stream::session::current_total_bitrate_kbps(*ss)
                              << "Kbps remb="sv << last_remb_kbps << "Kbps rtt="sv << stats.rtt_ms << "ms dec="sv << stats.decode_ms
                              << "ms jb="sv << stats.jitter_buffer_ms << "ms jitter="sv << stats.jitter_ms << "ms loss="sv << stats.loss_pct << '%'
                              << " drop="sv << stats.frames_dropped << " frz="sv << stats.freeze_count
                              << " ice="sv << (stats.ice_route.empty() ? "unknown"sv : std::string_view(stats.ice_route))
                              << " vid="sv << stats.video_width << 'x' << stats.video_height
                              << " ren="sv << stats.render_width << 'x' << stats.render_height << '@' << stats.dpr << 'x';
            }
            int effective_bitrate_kbps = stream::session::current_total_bitrate_kbps(*ss);
            if (enable_abr_.load(std::memory_order_acquire)) {
              const auto key = stream::session::client_key(*ss);
              const auto action = abr::process_feedback(
                key,
                abr::network_feedback_t {
                  .packet_loss = stats.loss_pct,
                  .rtt_ms = stats.rtt_ms,
                  .decode_fps = stats.fps,
                  .dropped_frames = 0,
                  .current_bitrate_kbps = effective_bitrate_kbps,
                  .remb_cap_kbps = remb_cap_kbps,
                },
                now
              );
              if (action.new_bitrate_kbps > 0) {
                effective_bitrate_kbps = action.new_bitrate_kbps;
                BOOST_LOG(info) << "WebRTC ABR ["sv << cfg_.session_id << "] ("sv << action.reason
                                << ") -> "sv << action.new_bitrate_kbps << " Kbps"sv;
                stream::session::set_session_bitrate(key, action.new_bitrate_kbps, false, false);
                send_control_json({
                  {"type", "bitrate"},
                  {"ok", true},
                  {"bitrateKbps", action.new_bitrate_kbps},
                  {"reason", action.reason},
                });
              }
            }
            if (enable_adaptive_resolution_.load(std::memory_order_acquire)) {
              adaptive_resolution_decision_t res_decision {};
              {
                std::lock_guard lg {adaptive_res_mutex_};
                res_decision = adaptive_res_.evaluate(
                  adaptive_resolution_sample_t {
                    .current_bitrate_kbps = effective_bitrate_kbps,
                    .configured_bitrate_kbps = configured_total_bitrate_kbps_.load(std::memory_order_relaxed),
                    .remb_cap_kbps = remb_cap_kbps,
                    .packet_loss_pct = stats.loss_pct,
                    .jitter_ms = stats.jitter_ms,
                    .fps = stats.fps,
                    .target_fps = cfg_.target_fps,
                    .is_hevc = cfg_.use_hevc,
                  },
                  now
                );
              }
              if (res_decision.changed) {
                BOOST_LOG(info) << "WebRTC AdaptiveRes ["sv << cfg_.session_id << "] ("sv << res_decision.reason
                                << ") -> "sv << res_decision.width << 'x' << res_decision.height
                                << " (base "sv << res_decision.base_width << 'x' << res_decision.base_height << ')';
                schedule_adaptive_scale(
                  res_decision.width,
                  res_decision.height,
                  res_decision.base_width,
                  res_decision.base_height,
                  res_decision.scaled,
                  res_decision.reason
                );
              }
            }
          } else if (type == "clipboard_text") {
            if (!cfg_.enable_clipboard || !config::input.clipboard_sync || !clipboard::available()) {
              return;
            }
            const auto content = json_string_or(msg, "text");
            if (content.size() > clipboard::max_blob_bytes) {
              return;
            }
            clipboard::item_t item;
            item.text = clipboard::payload_t(content.begin(), content.end());
            const auto frames = clipboard::encode_item_frames(std::move(item), clipboard_token_++);
            for (auto &frame : frames) {
              clipboard::bridge_t::instance().on_inbound(cfg_.launch_session_id, std::move(frame));
            }
          } else if (type == "clipboard_png") {
            if (!cfg_.enable_clipboard || !config::input.clipboard_sync || !clipboard::available()) {
              return;
            }
            const auto b64 = json_string_or(msg, "base64");
            constexpr std::size_t kMaxBase64Bytes = ((clipboard::max_blob_bytes + 2) / 3) * 4 + 64;
            if (b64.empty() || b64.size() > kMaxBase64Bytes) {
              return;
            }
            auto decoded = base64_decode(b64);
            if (!decoded || decoded->empty() || decoded->size() > clipboard::max_blob_bytes) {
              return;
            }
            clipboard::item_t item;
            item.png = std::move(*decoded);
            const auto frames = clipboard::encode_item_frames(std::move(item), clipboard_token_++);
            for (auto &frame : frames) {
              clipboard::bridge_t::instance().on_inbound(cfg_.launch_session_id, std::move(frame));
            }
          }
        } catch (const std::exception &e) {
          BOOST_LOG(debug) << "WebRTC ["sv << cfg_.session_id << "]: control JSON error: "sv << e.what();
        }
      }

      void handle_incoming_mic_rtp(const rtc::binary &packet) {
        if (closed_.load(std::memory_order_acquire) || packet.size() < 12 || rtc::IsRtcp(packet)) {
          return;
        }
        const auto b0 = std::to_integer<std::uint8_t>(packet[0]);
        if ((b0 >> 6) != 2) {
          return;
        }
        const bool has_padding = (b0 & 0x20) != 0;
        const bool has_ext = (b0 & 0x10) != 0;
        const std::size_t cc = b0 & 0x0F;

        std::size_t header_len = 12 + cc * 4;
        if (packet.size() < header_len) {
          return;
        }
        if (has_ext) {
          if (packet.size() < header_len + 4) {
            return;
          }
          const std::size_t ext_words = read_be16(packet.data() + header_len + 2);
          header_len += 4 + ext_words * 4;
          if (packet.size() < header_len) {
            return;
          }
        }

        std::size_t payload_end = packet.size();
        if (has_padding) {
          const std::size_t pad = std::to_integer<std::uint8_t>(packet.back());
          if (pad == 0 || pad > payload_end - header_len) {
            return;
          }
          payload_end -= pad;
        }
        if (payload_end <= header_len) {
          return;
        }

        const std::uint16_t seq = read_be16(packet.data() + 2);
        const std::uint32_t ts = (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(packet[4])) << 24) |
                                 (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(packet[5])) << 16) |
                                 (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(packet[6])) << 8) |
                                 static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(packet[7]));

        std::vector<std::uint8_t> opus(payload_end - header_len);
        std::memcpy(opus.data(), packet.data() + header_len, opus.size());
        stream::session::enqueue_webrtc_mic_packet(
          cfg_.launch_session_id,
          std::move(opus),
          seq,
          ts / 48u
        );
      }

      void handle_nack(const std::vector<std::uint16_t> &seqs, const rtc::message_callback &send) {
        if (closed_.load(std::memory_order_acquire) || !send) {
          return;
        }
        bool any_cache_miss = false;
        const auto now = std::chrono::steady_clock::now();

        std::vector<std::vector<std::byte>> to_send;
        to_send.reserve(seqs.size());
        {
          std::lock_guard lg {rtx_mutex_};
          for (const auto seq : seqs) {
            bool missed = false;
            auto pkt = rtx_cache_.build_rtx(
              seq,
              cfg_.video_rtx_pt,
              cfg_.video_rtx_ssrc,
              rtx_seq_,
              cfg_.rtx_negotiated,
              missed,
              now
            );
            if (missed) {
              any_cache_miss = true;
            }
            if (pkt) {
              if (cfg_.abs_send_time_ext_id > 0) {
                stamp_abs_send_time_extension(*pkt, cfg_.abs_send_time_ext_id, current_abs_send_time_24bit());
              }
              to_send.push_back(std::move(*pkt));
            }
          }
        }

        for (auto &pkt : to_send) {
          auto msg = rtc::make_message(pkt.begin(), pkt.end(), rtc::Message::Binary);
          try {
            send(std::move(msg));
          } catch (...) {
          }
        }

        if (any_cache_miss) {
          request_idr_throttled();
        }
      }

      void maybe_send_video_sr(std::uint32_t last_rtp_ts) {
        const auto now = std::chrono::steady_clock::now();
        if (last_sr_time_ != std::chrono::steady_clock::time_point {} && (now - last_sr_time_) < 500ms) {
          return;
        }
        if (!video_track_ || !video_track_->isOpen()) {
          return;
        }
        last_sr_time_ = now;

        rtc::binary sr(28);
        sr[0] = static_cast<std::byte>(0x80);  // V=2, RC=0
        sr[1] = static_cast<std::byte>(200);  // PT=SR
        write_be16(sr.data() + 2, 6);  // length in 32-bit words minus 1 (28/4 - 1 = 6)
        write_be32(sr.data() + 4, cfg_.video_ssrc);
        write_be64(sr.data() + 8, current_ntp_timestamp());
        write_be32(sr.data() + 16, last_rtp_ts);
        write_be32(sr.data() + 20, sr_packet_count_);
        write_be32(sr.data() + 24, sr_octet_count_);

        try {
          video_track_->send(std::move(sr));
        } catch (...) {
        }
      }

      void maybe_send_audio_rtcp_sr(std::uint32_t last_rtp_ts, bool force = false) {
        const auto now = std::chrono::steady_clock::now();
        if (!force && last_audio_sr_time_ != std::chrono::steady_clock::time_point {} && (now - last_audio_sr_time_) < 500ms) {
          return;
        }
        if (!audio_track_ || !audio_track_->isOpen()) {
          return;
        }
        last_audio_sr_time_ = now;

        rtc::binary sr(28);
        sr[0] = static_cast<std::byte>(0x80);  // V=2, RC=0
        sr[1] = static_cast<std::byte>(200);  // PT=SR
        write_be16(sr.data() + 2, 6);
        write_be32(sr.data() + 4, cfg_.audio_ssrc);
        write_be64(sr.data() + 8, current_ntp_timestamp());
        write_be32(sr.data() + 16, last_rtp_ts);
        write_be32(sr.data() + 20, audio_sr_packet_count_);
        write_be32(sr.data() + 24, audio_sr_octet_count_);

        try {
          audio_track_->send(std::move(sr));
        } catch (...) {
        }
      }

      void send_control_json(const nlohmann::json &obj) {
        auto dc = get_control_dc();
        if (!dc || !dc->isOpen()) {
          return;
        }
        try {
          dc->send(obj.dump());
        } catch (...) {
        }
      }

      void pacer_loop() {
        platf::set_thread_name("webrtc::pacer");
        platf::adjust_thread_priority(platf::thread_priority_e::high);

        constexpr std::size_t kBurstPackets = 4;
        auto next_send_time = std::chrono::steady_clock::now();
        std::vector<rtc::message_ptr> batch;
        batch.reserve(kBurstPackets);

        while (pacer_running_.load(std::memory_order_acquire)) {
          batch.clear();
          bool queue_drained = false;
          {
            std::unique_lock lk {pacer_mutex_};
            pacer_cv_.wait(lk, [this]() {
              return !pacer_running_.load(std::memory_order_acquire) || !pacer_queue_.empty();
            });
            if (!pacer_running_.load(std::memory_order_acquire)) {
              break;
            }
            // Send small/normal frames (<=8 packets) immediately without extra timer sleeps;
            // pace larger IDR/burst frames in 4-packet batches at >=40 Mbps.
            const std::size_t take = (pacer_queue_.size() <= 8) ? pacer_queue_.size() : kBurstPackets;
            for (std::size_t i = 0; i < take && !pacer_queue_.empty(); ++i) {
              auto p = std::move(pacer_queue_.front());
              pacer_queue_.pop_front();
              if (p) {
                queued_bytes_ = (queued_bytes_ >= p->size()) ? (queued_bytes_ - p->size()) : 0;
                batch.push_back(std::move(p));
              }
            }
            queue_drained = pacer_queue_.empty();
          }

          if (batch.empty()) {
            continue;
          }

          const auto now = std::chrono::steady_clock::now();
          if (!queue_drained && next_send_time > now) {
            std::this_thread::sleep_until(next_send_time);
          } else if (now - next_send_time > 5ms || queue_drained) {
            next_send_time = now;
          }

          std::size_t batch_wire_bytes = 0;
          std::uint32_t last_rtp_ts = 0;
          bool sent_any = false;
          for (auto &pkt : batch) {
            if (!pkt || pkt->size() < 12) {
              continue;
            }
            if (cfg_.abs_send_time_ext_id > 0) {
              stamp_abs_send_time_extension(*pkt, cfg_.abs_send_time_ext_id, current_abs_send_time_24bit());
            }
            const std::size_t wire_bytes = pkt->size();
            batch_wire_bytes += wire_bytes;

            const std::uint16_t orig_seq = read_be16(pkt->data() + 2);
            last_rtp_ts = (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>((*pkt)[4])) << 24) |
                          (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>((*pkt)[5])) << 16) |
                          (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>((*pkt)[6])) << 8) |
                          static_cast<std::uint32_t>(std::to_integer<std::uint8_t>((*pkt)[7]));

            {
              std::lock_guard lg {rtx_mutex_};
              rtx_cache_.store(orig_seq, *pkt);
            }

            try {
              if (video_track_ && video_track_->isOpen()) {
                video_track_->send(*pkt);
                total_video_wire_bytes_sent_.fetch_add(wire_bytes, std::memory_order_relaxed);
                ++sr_packet_count_;
                sr_octet_count_ += static_cast<std::uint32_t>(wire_bytes > 12 ? wire_bytes - 12 : 0);
                sent_any = true;
              }
            } catch (const std::exception &e) {
              BOOST_LOG(debug) << "WebRTC ["sv << cfg_.session_id << "]: video send error: "sv << e.what();
            }
          }

          if (sent_any) {
            maybe_send_video_sr(last_rtp_ts);
          }

          if (!queue_drained && batch_wire_bytes > 0) {
            const double pacing_bps = effective_pacing_bps();
            const auto interval_ns = static_cast<std::int64_t>((static_cast<double>(batch_wire_bytes) * 8.0 * 1e9) / pacing_bps);
            next_send_time += std::chrono::nanoseconds(std::max<std::int64_t>(interval_ns, 0));
          }
        }
      }

      init_t cfg_;
      std::atomic<bool> closed_ {false};
      std::atomic<bool> stopping_by_manager_ {false};
      std::atomic<bool> video_open_ {false};
      std::atomic<bool> audio_open_ {false};
      std::atomic<bool> peer_failed_ {false};
      std::atomic<bool> ever_connected_ {false};
      std::atomic<int> target_video_bitrate_kbps_;
      std::atomic<int> configured_total_bitrate_kbps_;

      std::mutex connect_timeout_mutex_;
      std::optional<task_pool_util::TaskPool::task_id_t> connect_timeout_task_id_;

      std::mutex session_ref_mutex_;
      std::weak_ptr<stream::session_t> stream_session_;

      std::shared_ptr<rtc::PeerConnection> pc_;
      std::shared_ptr<rtc::Track> video_track_;
      std::shared_ptr<rtc::Track> audio_track_;

      std::mutex dc_mutex_;
      std::shared_ptr<rtc::DataChannel> control_dc_;
      std::shared_ptr<rtc::DataChannel> motion_dc_;

      std::shared_ptr<rtc::RtpPacketizationConfig> video_rtp_config_;
      std::shared_ptr<rtc::RtpPacketizer> packetizer_;
      bool video_epoch_set_ = false;
      std::chrono::steady_clock::time_point video_epoch_ {};

      void resize_loop() {
        platf::set_thread_name("webrtc::resize");
        while (true) {
          int w = 0;
          int h = 0;
          double target_scale = 1.0;
          bool is_adaptive_scale = false;
          int adaptive_base_w = 0;
          int adaptive_base_h = 0;
          bool adaptive_scaled = false;
          std::string adaptive_reason;
          {
            std::unique_lock lk {resize_mutex_};
            resize_cv_.wait(lk, [this]() {
              return resize_stopping_ || closed_.load(std::memory_order_acquire) || has_pending_resize_;
            });
            if (resize_stopping_ || closed_.load(std::memory_order_acquire)) {
              return;
            }
            w = pending_resize_w_;
            h = pending_resize_h_;
            target_scale = pending_resize_scale_.value_or(cfg_.scale);
            is_adaptive_scale = pending_resize_is_adaptive_;
            adaptive_base_w = pending_adaptive_base_w_;
            adaptive_base_h = pending_adaptive_base_h_;
            adaptive_scaled = pending_adaptive_scaled_;
            adaptive_reason = std::move(pending_adaptive_reason_);
            pending_resize_w_ = 0;
            pending_resize_h_ = 0;
            pending_resize_scale_.reset();
            pending_resize_is_adaptive_ = false;
            pending_adaptive_reason_.clear();
            has_pending_resize_ = false;
          }
          auto ss = lock_stream_session();
          if (closed_.load(std::memory_order_acquire)) {
            return;
          }
          if (!ss) {
            continue;
          }
          if (is_adaptive_scale) {
            const bool ok = stream::session::scale_encode_resolution(*ss, w, h);
            if (!ok) {
              std::lock_guard alg {adaptive_res_mutex_};
              adaptive_res_.reset_to_base();
              const auto base = adaptive_res_.base_step();
              w = base.width;
              h = base.height;
              adaptive_scaled = false;
            }
            if (closed_.load(std::memory_order_acquire)) {
              return;
            }
            send_control_json({
              {"type", "adaptive_resolution"},
              {"ok", ok},
              {"enabled", enable_adaptive_resolution_.load(std::memory_order_acquire)},
              {"scaled", ok && adaptive_scaled},
              {"width", w},
              {"height", h},
              {"baseWidth", adaptive_base_w},
              {"baseHeight", adaptive_base_h},
              {"reason", adaptive_reason},
            });
            continue;
          }
          const bool ok = stream::session::resize_session(*ss, w, h, target_scale);
          if (ok) {
            {
              std::lock_guard lg {resize_mutex_};
              cfg_.scale = target_scale;
            }
            {
              std::lock_guard alg {adaptive_res_mutex_};
              adaptive_res_.set_base_resolution(w, h);
            }
          }
          if (closed_.load(std::memory_order_acquire)) {
            return;
          }
          auto dc = get_control_dc();
          if (dc && dc->isOpen()) {
            nlohmann::json reply {
              {"type", "resized"},
              {"ok", ok},
              {"width", w},
              {"height", h},
              {"scale", target_scale},
            };
            try {
              dc->send(reply.dump());
            } catch (...) {
            }
          }
        }
      }

      void schedule_resize(int width, int height, std::optional<double> scale = std::nullopt) {
        {
          std::lock_guard lg {resize_mutex_};
          if (resize_stopping_ || closed_.load(std::memory_order_acquire)) {
            return;
          }
          if (width > 0 && height > 0) {
            pending_resize_w_ = width;
            pending_resize_h_ = height;
          }
          if (scale.has_value()) {
            pending_resize_scale_ = *scale;
          }
          pending_resize_is_adaptive_ = false;
          has_pending_resize_ = true;
          if (!resize_thread_.joinable()) {
            resize_thread_ = std::thread([this]() {
              resize_loop();
            });
          }
        }
        resize_cv_.notify_one();
      }

      void schedule_adaptive_scale(
        int width,
        int height,
        int base_width,
        int base_height,
        bool scaled,
        std::string reason
      ) {
        {
          std::lock_guard lg {resize_mutex_};
          if (resize_stopping_ || closed_.load(std::memory_order_acquire)) {
            return;
          }
          // Never overwrite an explicit user virtual-display resize that is already queued.
          if (has_pending_resize_ && !pending_resize_is_adaptive_) {
            return;
          }
          pending_resize_w_ = width;
          pending_resize_h_ = height;
          pending_resize_scale_.reset();
          pending_resize_is_adaptive_ = true;
          pending_adaptive_base_w_ = base_width;
          pending_adaptive_base_h_ = base_height;
          pending_adaptive_scaled_ = scaled;
          pending_adaptive_reason_ = std::move(reason);
          has_pending_resize_ = true;
          if (!resize_thread_.joinable()) {
            resize_thread_ = std::thread([this]() {
              resize_loop();
            });
          }
        }
        resize_cv_.notify_one();
      }

      void handle_remb(std::uint64_t remb_bps) {
        if (closed_.load(std::memory_order_acquire) || !video_open_.load(std::memory_order_acquire)) {
          return;
        }

        auto ss = lock_stream_session();
        if (!ss) {
          return;
        }

        const auto now = std::chrono::steady_clock::now();
        const int cur_bitrate = stream::session::current_total_bitrate_kbps(*ss);
        const int configured_total = configured_total_bitrate_kbps_.load(std::memory_order_relaxed);
        const int host_cap = config::host_max_bitrate_kbps();
        const int host_max = (host_cap > 0) ?
                               std::min(configured_total, host_cap) :
                               configured_total;
        const int max_bitrate = std::max(dynamic_param::min_bitrate_kbps, std::max(host_max, cur_bitrate));
        const int min_bitrate = std::min(2000, max_bitrate);

        remb_decision_t decision {};
        {
          std::lock_guard lg {remb_mutex_};
          const std::uint64_t total_bytes = total_video_wire_bytes_sent_.load(std::memory_order_relaxed);
          double recent_send_kbps = 0.0;
          if (last_send_rate_sample_time_ != std::chrono::steady_clock::time_point {}) {
            const auto dt_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - last_send_rate_sample_time_).count();
            if (dt_ms >= 200) {
              const std::uint64_t delta_bytes = (total_bytes >= last_send_rate_sample_bytes_) ?
                                                  (total_bytes - last_send_rate_sample_bytes_) :
                                                  0;
              recent_send_kbps = (static_cast<double>(delta_bytes) * 8.0) / static_cast<double>(dt_ms);
              last_send_rate_kbps_ = recent_send_kbps;
              last_send_rate_sample_time_ = now;
              last_send_rate_sample_bytes_ = total_bytes;
            } else {
              recent_send_kbps = last_send_rate_kbps_;
            }
          } else {
            last_send_rate_sample_time_ = now;
            last_send_rate_sample_bytes_ = total_bytes;
          }

          decision = remb_controller_.on_remb(
            remb_bps,
            cur_bitrate,
            min_bitrate,
            max_bitrate,
            recent_send_kbps,
            now
          );
        }

        if (!enable_abr_.load(std::memory_order_acquire)) {
          return;
        }

        if (decision.new_bitrate_kbps > 0) {
          const auto key = stream::session::client_key(*ss);
          BOOST_LOG(info) << "WebRTC REMB ["sv << cfg_.session_id << "]: est="sv << decision.smoothed_remb_kbps
                          << "Kbps -> bitrate "sv << decision.new_bitrate_kbps << "Kbps"sv;
          stream::session::set_session_bitrate(key, decision.new_bitrate_kbps, false, false);
          abr::sync_bitrate(key, decision.new_bitrate_kbps, now);
          send_control_json({
            {"type", "bitrate"},
            {"ok", true},
            {"bitrateKbps", decision.new_bitrate_kbps},
            {"reason", "remb"},
            {"rembKbps", decision.smoothed_remb_kbps},
          });
        }
      }

      std::mutex video_send_mutex_;
      std::vector<std::uint8_t> preopen_idr_;
      std::chrono::steady_clock::time_point preopen_idr_time_ {};
      bool preopen_pframe_seen_ {false};

      std::mutex gate_mutex_;
      frame_gate_t frame_gate_;

      std::mutex remb_mutex_;
      remb_controller_t remb_controller_;
      std::atomic<std::uint64_t> total_video_wire_bytes_sent_ {0};
      std::chrono::steady_clock::time_point last_send_rate_sample_time_ {};
      std::uint64_t last_send_rate_sample_bytes_ = 0;
      double last_send_rate_kbps_ = 0.0;

      std::mutex resize_mutex_;
      std::condition_variable resize_cv_;
      int pending_resize_w_ {0};
      int pending_resize_h_ {0};
      std::optional<double> pending_resize_scale_;
      bool pending_resize_is_adaptive_ {false};
      int pending_adaptive_base_w_ {0};
      int pending_adaptive_base_h_ {0};
      bool pending_adaptive_scaled_ {false};
      std::string pending_adaptive_reason_;
      bool has_pending_resize_ {false};
      bool resize_stopping_ {false};
      std::thread resize_thread_;

      std::mutex rtx_mutex_;
      rtx_cache_t rtx_cache_;
      std::uint16_t rtx_seq_ {static_cast<std::uint16_t>(random_u32() & 0xFFFFu)};

      std::mutex idr_mutex_;
      std::chrono::steady_clock::time_point last_idr_request_ {};

      std::mutex pacer_mutex_;
      std::condition_variable pacer_cv_;
      std::deque<rtc::message_ptr> pacer_queue_;
      std::size_t queued_bytes_ = 0;
      std::atomic<bool> pacer_running_ {false};
      std::thread pacer_thread_;

      std::uint32_t sr_packet_count_ = 0;
      std::uint32_t sr_octet_count_ = 0;
      std::chrono::steady_clock::time_point last_sr_time_ {};
      std::uint32_t audio_sr_packet_count_ = 0;
      std::uint32_t audio_sr_octet_count_ = 0;
      std::chrono::steady_clock::time_point last_audio_sr_time_ {};
      std::chrono::steady_clock::time_point last_stats_log_ {};

      std::atomic<bool> enable_abr_ {false};
      std::atomic<bool> enable_adaptive_resolution_ {false};
      std::mutex adaptive_res_mutex_;
      adaptive_resolution_controller_t adaptive_res_;
      std::atomic<std::uint64_t> disconnect_gen_ {0};

      void set_cursor_shape_sync(bool enabled) {
        {
          std::lock_guard lg {cursor_sync_mutex_};
          if (cursor_sync_stopping_ || closed_.load(std::memory_order_acquire)) {
            return;
          }
          cursor_sync_enabled_ = enabled;
          if (enabled) {
            ++cursor_sync_epoch_;
            if (!cursor_sync_thread_.joinable()) {
              cursor_sync_thread_ = std::thread([this]() {
                cursor_sync_loop();
              });
            }
          }
        }
        cursor_sync_cv_.notify_all();
      }

      void cursor_sync_loop() {
        platf::set_thread_name("webrtc::cursor");
        std::uint64_t last_token = 0;
        std::uint64_t seen_epoch = 0;
        std::unordered_map<std::uint64_t, bool> sent_hashes;

        while (true) {
          std::uint64_t active_epoch = 0;
          {
            std::unique_lock lk {cursor_sync_mutex_};
            cursor_sync_cv_.wait(lk, [this]() {
              return cursor_sync_stopping_ || closed_.load(std::memory_order_acquire) || cursor_sync_enabled_;
            });
            if (cursor_sync_stopping_ || closed_.load(std::memory_order_acquire)) {
              return;
            }
            active_epoch = cursor_sync_epoch_;
          }

          if (active_epoch != seen_epoch) {
            seen_epoch = active_epoch;
            last_token = 0;
            sent_hashes.clear();
          }

          auto dc = get_control_dc();
          if (dc && dc->isOpen()) {
            if (auto shape = platf::capture_system_cursor(last_token)) {
              if (!shape->visible) {
                send_control_json({
                  {"type", "cursor_shape"},
                  {"visible", false},
                });
              } else if (!shape->png.empty() && shape->width > 0 && shape->height > 0) {
                const auto hash_hex = format_cursor_hash_hex(shape->hash);
                const bool cached = sent_hashes.find(shape->hash) != sent_hashes.end();
                if (cached) {
                  send_control_json({
                    {"type", "cursor_shape"},
                    {"visible", true},
                    {"hash", hash_hex},
                  });
                } else {
                  if (sent_hashes.size() >= 64) {
                    sent_hashes.clear();
                  }
                  sent_hashes.emplace(shape->hash, true);
                  send_control_json({
                    {"type", "cursor_shape"},
                    {"visible", true},
                    {"hash", hash_hex},
                    {"width", shape->width},
                    {"height", shape->height},
                    {"hotX", shape->hot_x},
                    {"hotY", shape->hot_y},
                    {"pngBase64", base64_encode(shape->png.data(), shape->png.size())},
                  });
                }
              }
            }
          }

          std::unique_lock lk {cursor_sync_mutex_};
          cursor_sync_cv_.wait_for(lk, 33ms, [this, active_epoch]() {
            return cursor_sync_stopping_ ||
                   closed_.load(std::memory_order_acquire) ||
                   !cursor_sync_enabled_ ||
                   cursor_sync_epoch_ != active_epoch;
          });
          if (cursor_sync_stopping_ || closed_.load(std::memory_order_acquire)) {
            return;
          }
        }
      }

      std::mutex cursor_sync_mutex_;
      std::condition_variable cursor_sync_cv_;
      bool cursor_sync_enabled_ {false};
      bool cursor_sync_stopping_ {false};
      std::uint64_t cursor_sync_epoch_ {0};
      std::thread cursor_sync_thread_;

      std::uint16_t audio_seq_ {static_cast<std::uint16_t>(random_u32() & 0xFFFFu)};
      audio_rtp_clock_t audio_rtp_clock_ {random_u32()};
      std::atomic<std::uint32_t> clipboard_token_ {1};
    };
  }  // namespace

  bool host_cursor_override_t::compute_effective_locked() const noexcept {
    bool any_hide = false;
    for (const auto &[_, pref] : prefs_) {
      if (pref == session_cursor_pref_e::show) {
        return true;
      }
      if (pref == session_cursor_pref_e::hide) {
        any_hide = true;
      }
    }
    return any_hide ? false : saved_base_cursor_;
  }

  bool host_cursor_override_t::set_session_pref(
    std::string_view session_id,
    session_cursor_pref_e pref,
    bool current_display_cursor
  ) {
    if (pref == session_cursor_pref_e::none) {
      const auto restored = clear_session(session_id, current_display_cursor);
      return restored.value_or(current_display_cursor);
    }
    if (!has_saved_base_) {
      has_saved_base_ = true;
      saved_base_cursor_ = current_display_cursor;
    }
    prefs_[std::string(session_id)] = pref;
    return compute_effective_locked();
  }

  std::optional<bool> host_cursor_override_t::clear_session(
    std::string_view session_id,
    bool current_display_cursor
  ) {
    const auto it = prefs_.find(std::string(session_id));
    if (it == prefs_.end()) {
      return std::nullopt;
    }
    prefs_.erase(it);
    if (prefs_.empty()) {
      const bool base = has_saved_base_ ? saved_base_cursor_ : current_display_cursor;
      has_saved_base_ = false;
      return base;
    }
    return compute_effective_locked();
  }

  std::vector<resolution_step_t> build_resolution_ladder(int base_width, int base_height) {
    const int bw = std::clamp(base_width, 640, 7680) & ~1;
    const int bh = std::clamp(base_height, 360, 4320) & ~1;
    std::vector<resolution_step_t> ladder;
    ladder.push_back(resolution_step_t {bw, bh});

    const int base_short = std::min(bw, bh);
    if (base_short <= 720) {
      return ladder;
    }

    // Standard short-edge anchors keep 16:9, 16:10, ultrawide, and portrait aspect ratios clean
    // while keeping text legible down to a 720p short-edge floor.
    constexpr std::array<int, 4> kShortEdgeAnchors {1440, 1080, 900, 720};
    int prev_short = base_short;
    for (const int anchor : kShortEdgeAnchors) {
      if (anchor >= prev_short) {
        continue;
      }
      // Require at least ~15% short-edge reduction so adjacent steps are meaningfully distinct.
      if (static_cast<double>(anchor) > static_cast<double>(prev_short) * 0.86) {
        continue;
      }
      const double ratio = static_cast<double>(anchor) / static_cast<double>(base_short);
      const int w = std::max(640, static_cast<int>(std::lround(static_cast<double>(bw) * ratio)) & ~1);
      const int h = std::max(360, static_cast<int>(std::lround(static_cast<double>(bh) * ratio)) & ~1);
      if (w >= ladder.back().width && h >= ladder.back().height) {
        continue;
      }
      ladder.push_back(resolution_step_t {w, h});
      prev_short = std::min(w, h);
    }
    return ladder;
  }

  int min_bitrate_kbps_for_resolution(int width, int height, int fps, bool is_hevc) noexcept {
    const double mp = (static_cast<double>(std::max(width, 1)) * static_cast<double>(std::max(height, 1))) / 1'000'000.0;
    const double fps_factor = std::clamp(static_cast<double>(std::max(fps, 1)) / 60.0, 0.65, 1.45);
    const double codec_factor = is_hevc ? 0.72 : 1.0;
    const int kbps = static_cast<int>(std::lround(mp * 1550.0 * fps_factor * codec_factor));
    return std::max(1500, kbps);
  }

  adaptive_resolution_controller_t::adaptive_resolution_controller_t(
    int base_width,
    int base_height,
    std::chrono::milliseconds down_hold,
    std::chrono::milliseconds up_hold,
    std::chrono::milliseconds cooldown
  ):
      down_hold_(down_hold),
      up_hold_(up_hold),
      cooldown_(cooldown),
      ladder_(build_resolution_ladder(base_width, base_height)) {}

  void adaptive_resolution_controller_t::set_base_resolution(int base_width, int base_height) {
    ladder_ = build_resolution_ladder(base_width, base_height);
    current_index_ = 0;
    pending_dir_ = 0;
    dir_since_ = {};
    last_sample_ = {};
    last_change_ = {};
  }

  void adaptive_resolution_controller_t::reset_to_base() noexcept {
    current_index_ = 0;
    pending_dir_ = 0;
    dir_since_ = {};
  }

  resolution_step_t adaptive_resolution_controller_t::current_step() const noexcept {
    if (ladder_.empty()) {
      return {};
    }
    return ladder_[std::min(current_index_, ladder_.size() - 1)];
  }

  resolution_step_t adaptive_resolution_controller_t::base_step() const noexcept {
    return ladder_.empty() ? resolution_step_t {} : ladder_.front();
  }

  adaptive_resolution_decision_t adaptive_resolution_controller_t::evaluate(
    const adaptive_resolution_sample_t &sample,
    std::chrono::steady_clock::time_point now
  ) {
    adaptive_resolution_decision_t out {};
    const auto base = base_step();
    const auto cur = current_step();
    out.width = cur.width;
    out.height = cur.height;
    out.base_width = base.width;
    out.base_height = base.height;
    out.scaled = current_index_ > 0;

    if (ladder_.size() <= 1) {
      return out;
    }

    const int eff_kbps = (sample.remb_cap_kbps > 0 && sample.current_bitrate_kbps > 0) ?
                           std::min(sample.current_bitrate_kbps, sample.remb_cap_kbps) :
                           (sample.remb_cap_kbps > 0 ? sample.remb_cap_kbps : sample.current_bitrate_kbps);
    const int down_threshold = min_bitrate_kbps_for_resolution(cur.width, cur.height, sample.target_fps, sample.is_hevc);
    const bool bitrate_starved = eff_kbps > 0 && eff_kbps < down_threshold;
    const bool bitrate_already_reduced =
      sample.configured_bitrate_kbps <= 0 ||
      sample.current_bitrate_kbps <= static_cast<int>(sample.configured_bitrate_kbps * 0.78);
    const bool severe_congestion =
      bitrate_already_reduced &&
      (sample.packet_loss_pct >= 5.0 || (sample.jitter_ms >= 60.0 && sample.packet_loss_pct >= 2.0));
    const bool can_downscale = current_index_ + 1 < ladder_.size();
    const bool strained = can_downscale && (bitrate_starved || severe_congestion);

    bool clear = false;
    if (current_index_ > 0) {
      const auto &higher = ladder_[current_index_ - 1];
      const int higher_min = min_bitrate_kbps_for_resolution(higher.width, higher.height, sample.target_fps, sample.is_hevc);
      // 45% hysteresis buffer above the higher tier's floor prevents fuzzy/sharp oscillation.
      const int up_threshold = static_cast<int>(std::lround(static_cast<double>(higher_min) * 1.45));
      const bool active_video = sample.fps >= std::min(15.0, static_cast<double>(std::max(sample.target_fps, 1)) * 0.4);
      const bool clean_link = sample.packet_loss_pct <= 1.0 && sample.jitter_ms <= 35.0;
      const bool plenty_budget = eff_kbps >= up_threshold;
      clear = active_video && clean_link && plenty_budget;
    }

    const int dir = strained ? -1 : (clear ? 1 : 0);
    // Reset timer if direction changed or feedback had a long gap (>4s) so idle gaps do not accumulate hold time.
    const bool stale_gap = last_sample_ != std::chrono::steady_clock::time_point {} && (now - last_sample_) > 4s;
    if (dir != pending_dir_ || dir == 0 || stale_gap || dir_since_ == std::chrono::steady_clock::time_point {}) {
      pending_dir_ = dir;
      dir_since_ = (dir != 0) ? now : std::chrono::steady_clock::time_point {};
    }
    last_sample_ = now;

    if (dir == 0) {
      return out;
    }

    const auto required_hold = (dir < 0) ? down_hold_ : up_hold_;
    if ((now - dir_since_) < required_hold) {
      return out;
    }
    if (last_change_ != std::chrono::steady_clock::time_point {}) {
      const auto required_cooldown = (dir < 0) ? cooldown_ : std::max(cooldown_, up_hold_);
      if ((now - last_change_) < required_cooldown) {
        return out;
      }
    }

    if (dir < 0 && current_index_ + 1 < ladder_.size()) {
      ++current_index_;
      out.reason = bitrate_starved ? "low_bitrate_downscale" : "congestion_downscale";
    } else if (dir > 0 && current_index_ > 0) {
      --current_index_;
      out.reason = "network_recovered_upscale";
    } else {
      return out;
    }

    last_change_ = now;
    pending_dir_ = 0;
    dir_since_ = {};

    const auto next = current_step();
    out.changed = true;
    out.width = next.width;
    out.height = next.height;
    out.scaled = current_index_ > 0;
    return out;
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

  offer_inspect_result_t inspect_offer_sdp(std::string_view sdp) {
    offer_inspect_result_t out {};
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
      out.h265_pt = video_info.h265_pt;
      out.h264_pt = video_info.h264_pt;
      out.opus_pt = audio_info.opus_pt;
    } catch (...) {
      out.valid = false;
    }
    return out;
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

  audio_rtp_frame_t audio_rtp_clock_t::next(
    int packet_duration_ms,
    std::chrono::steady_clock::time_point now
  ) noexcept {
    const int clamped_ms = std::max(1, packet_duration_ms);
    const std::uint32_t step = static_cast<std::uint32_t>(clamped_ms * 48);
    if (!initialized_) {
      initialized_ = true;
      last_send_time_ = now;
      last_step_samples_ = step;
      const std::uint32_t ts = next_timestamp_;
      next_timestamp_ = static_cast<std::uint32_t>(ts + step);
      return {ts, true};
    }

    const auto effective_gap = std::max(gap_threshold_, std::chrono::milliseconds(clamped_ms * 3));
    const auto elapsed = now - last_send_time_;
    if (elapsed >= effective_gap) {
      const std::uint32_t prev_ts = static_cast<std::uint32_t>(next_timestamp_ - last_step_samples_);
      const auto elapsed_us = std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count();
      const std::uint64_t raw_samples =
        (static_cast<std::uint64_t>(std::max<std::int64_t>(0, elapsed_us)) * 48ULL + 500ULL) / 1000ULL;
      const std::uint64_t step_u64 = static_cast<std::uint64_t>(step);
      const std::uint64_t rounded_frames = (raw_samples + step_u64 / 2ULL) / step_u64;
      const std::uint64_t advance_samples = std::max<std::uint64_t>(last_step_samples_, rounded_frames * step_u64);
      const std::uint32_t ts = static_cast<std::uint32_t>(prev_ts + static_cast<std::uint32_t>(advance_samples));
      next_timestamp_ = static_cast<std::uint32_t>(ts + step);
      last_send_time_ = now;
      last_step_samples_ = step;
      return {ts, true};
    }

    const std::uint32_t ts = next_timestamp_;
    next_timestamp_ = static_cast<std::uint32_t>(ts + step);
    last_send_time_ = now;
    last_step_samples_ = step;
    return {ts, false};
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

  std::vector<ice_server_entry_t> configured_ice_servers() {
    return resolve_ice_servers(
      config::stream.webrtc_ice_servers,
      config::stream.webrtc_turn_username,
      config::stream.webrtc_turn_password,
      config::stream.webrtc_turn_secret,
      0
    );
  }

  std::optional<std::uint64_t> parse_rtcp_remb_bps(
    const std::byte *packet,
    std::size_t length,
    std::uint32_t expected_media_ssrc
  ) {
    // Minimum REMB packet: 4B RTCP header + 4B sender SSRC + 4B media SSRC (0) + 4B "REMB" + 4B (num_ssrc + exp/mantissa)
    if (!packet || length < 20) {
      return std::nullopt;
    }

    const auto b0 = std::to_integer<std::uint8_t>(packet[0]);
    const auto pt = std::to_integer<std::uint8_t>(packet[1]);
    const std::uint8_t version = (b0 >> 6) & 0x03u;
    const std::uint8_t fmt = b0 & 0x1Fu;
    if (version != 2u || pt != 206u || fmt != 15u) {
      return std::nullopt;
    }

    if (std::to_integer<std::uint8_t>(packet[12]) != 'R' ||
        std::to_integer<std::uint8_t>(packet[13]) != 'E' ||
        std::to_integer<std::uint8_t>(packet[14]) != 'M' ||
        std::to_integer<std::uint8_t>(packet[15]) != 'B') {
      return std::nullopt;
    }

    const std::size_t num_ssrc = std::to_integer<std::uint8_t>(packet[16]);
    if (length < 20u + num_ssrc * 4u) {
      return std::nullopt;
    }

    if (expected_media_ssrc != 0 && num_ssrc > 0) {
      bool matched = false;
      for (std::size_t i = 0; i < num_ssrc; ++i) {
        const std::size_t off = 20u + i * 4u;
        const std::uint32_t ssrc = (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(packet[off])) << 24) |
                                   (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(packet[off + 1])) << 16) |
                                   (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(packet[off + 2])) << 8) |
                                   static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(packet[off + 3]));
        if (ssrc == expected_media_ssrc) {
          matched = true;
          break;
        }
      }
      if (!matched) {
        return std::nullopt;
      }
    }

    const auto b17 = std::to_integer<std::uint8_t>(packet[17]);
    const auto b18 = std::to_integer<std::uint8_t>(packet[18]);
    const auto b19 = std::to_integer<std::uint8_t>(packet[19]);
    const std::uint8_t exp = (b17 >> 2) & 0x3Fu;
    const std::uint32_t mantissa = ((static_cast<std::uint32_t>(b17 & 0x03u)) << 16) |
                                   (static_cast<std::uint32_t>(b18) << 8) |
                                   static_cast<std::uint32_t>(b19);

    if (mantissa == 0) {
      return std::uint64_t {0};
    }

    // Clamp shift to prevent UB / overflow (anything above 10 Gbps is capped).
    constexpr std::uint64_t kMaxBps = 10'000'000'000ULL;
    if (exp >= 46u) {
      return kMaxBps;
    }
    const std::uint64_t raw = static_cast<std::uint64_t>(mantissa) << exp;
    return std::min(raw, kMaxBps);
  }

  remb_controller_t::remb_controller_t(
    std::chrono::milliseconds warmup,
    std::chrono::milliseconds cooldown
  ):
      warmup_ {warmup},
      cooldown_ {cooldown} {}

  void remb_controller_t::mark_started(std::chrono::steady_clock::time_point now) {
    started_ = true;
    start_time_ = now;
  }

  remb_decision_t remb_controller_t::on_remb(
    std::uint64_t remb_bps,
    int current_bitrate_kbps,
    int min_bitrate_kbps,
    int max_bitrate_kbps,
    double recent_send_kbps,
    std::chrono::steady_clock::time_point now
  ) {
    if (remb_bps == 0) {
      return {};
    }

    if (!started_) {
      mark_started(now);
    }

    const int raw_kbps = static_cast<int>(std::clamp<std::uint64_t>(remb_bps / 1000ULL, 100ULL, 1'000'000ULL));
    const bool sudden_drop = has_remb_ && last_raw_kbps_ > 0 &&
                             static_cast<double>(raw_kbps) <= static_cast<double>(last_raw_kbps_) * 0.80;

    if (!has_remb_) {
      smoothed_kbps_ = static_cast<double>(raw_kbps);
    } else if (static_cast<double>(raw_kbps) < smoothed_kbps_) {
      smoothed_kbps_ = smoothed_kbps_ * 0.50 + static_cast<double>(raw_kbps) * 0.50;
    } else {
      smoothed_kbps_ = smoothed_kbps_ * 0.80 + static_cast<double>(raw_kbps) * 0.20;
    }

    last_raw_kbps_ = raw_kbps;
    has_remb_ = true;
    last_remb_time_ = now;

    const int smoothed_int = static_cast<int>(std::lround(smoothed_kbps_));
    if (now - start_time_ < warmup_) {
      return {0, smoothed_int};
    }
    if (has_adjusted_ && (now - last_adjust_time_) < cooldown_) {
      return {0, smoothed_int};
    }
    if (current_bitrate_kbps <= min_bitrate_kbps || max_bitrate_kbps < min_bitrate_kbps) {
      return {0, smoothed_int};
    }

    const bool below_target = smoothed_kbps_ < static_cast<double>(current_bitrate_kbps) * 0.85;
    const bool actively_loaded = recent_send_kbps >= smoothed_kbps_ * 0.70;
    if (!below_target || (!actively_loaded && !sudden_drop)) {
      return {0, smoothed_int};
    }

    const int proposed = std::clamp(
      static_cast<int>(std::lround(smoothed_kbps_ * 0.90)),
      min_bitrate_kbps,
      max_bitrate_kbps
    );
    if (proposed >= current_bitrate_kbps) {
      return {0, smoothed_int};
    }
    if ((current_bitrate_kbps - proposed) < 250 && proposed != min_bitrate_kbps) {
      return {0, smoothed_int};
    }

    has_adjusted_ = true;
    last_adjust_time_ = now;
    return {proposed, smoothed_int};
  }

  int remb_controller_t::fresh_cap_kbps(
    std::chrono::steady_clock::time_point now,
    std::chrono::milliseconds max_age
  ) const {
    if (!started_ || !has_remb_ || (now - start_time_) < warmup_ || (now - last_remb_time_) > max_age) {
      return 0;
    }
    // Allow 15% probe headroom above smoothed REMB so ABR can smoothly probe upward as network recovers.
    return std::max(100, static_cast<int>(std::lround(smoothed_kbps_ * 1.15)));
  }

  frame_gate_decision_t frame_gate_t::evaluate(bool is_idr, bool backlog_exceeded) noexcept {
    if (is_idr) {
      dropping_until_idr_ = false;
      return {true, false};
    }

    if (dropping_until_idr_) {
      return {false, false};
    }

    if (backlog_exceeded) {
      dropping_until_idr_ = true;
      return {false, true};
    }

    return {true, false};
  }

  std::uint32_t current_abs_send_time_24bit() {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    const auto secs = std::chrono::duration_cast<std::chrono::seconds>(now);
    const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(now - secs);
    const std::uint32_t sec_mod64 = static_cast<std::uint32_t>(secs.count()) & 0x3Fu;
    const std::uint32_t frac18 = static_cast<std::uint32_t>((static_cast<std::uint64_t>(ns.count()) << 18) / 1000000000ULL) & 0x3FFFFu;
    return (sec_mod64 << 18) | frac18;
  }

  bool stamp_abs_send_time_extension(
    std::vector<std::byte> &rtp_packet,
    std::uint8_t ext_id,
    std::uint32_t abs_send_time_24bit
  ) {
    if (ext_id == 0 || ext_id > 14 || rtp_packet.size() < 12) {
      return false;
    }

    const auto b0 = std::to_integer<std::uint8_t>(rtp_packet[0]);
    if ((b0 >> 6) != 2) {
      return false;
    }
    const std::size_t cc = b0 & 0x0Fu;
    const bool has_ext = (b0 & 0x10u) != 0;
    const std::size_t fixed_hdr_len = 12 + cc * 4;
    if (rtp_packet.size() < fixed_hdr_len) {
      return false;
    }

    const std::byte ast_hdr = static_cast<std::byte>((ext_id << 4) | 2u);  // len = 3 bytes -> L = 2
    const std::byte ast_b0 = static_cast<std::byte>((abs_send_time_24bit >> 16) & 0xFFu);
    const std::byte ast_b1 = static_cast<std::byte>((abs_send_time_24bit >> 8) & 0xFFu);
    const std::byte ast_b2 = static_cast<std::byte>(abs_send_time_24bit & 0xFFu);

    if (!has_ext) {
      rtp_packet[0] = static_cast<std::byte>(b0 | 0x10u);
      const std::array<std::byte, 8> ext_block {
        static_cast<std::byte>(0xBE),
        static_cast<std::byte>(0xDE),
        static_cast<std::byte>(0x00),
        static_cast<std::byte>(0x01),
        ast_hdr,
        ast_b0,
        ast_b1,
        ast_b2,
      };
      rtp_packet.insert(rtp_packet.begin() + static_cast<std::ptrdiff_t>(fixed_hdr_len), ext_block.begin(), ext_block.end());
      return true;
    }

    if (rtp_packet.size() < fixed_hdr_len + 4) {
      return false;
    }

    const std::uint16_t profile = read_be16(rtp_packet.data() + fixed_hdr_len);
    if (profile != 0xBEDEu) {
      return false;
    }
    const std::uint16_t ext_words = read_be16(rtp_packet.data() + fixed_hdr_len + 2);
    const std::size_t ext_body_start = fixed_hdr_len + 4;
    const std::size_t ext_body_len = static_cast<std::size_t>(ext_words) * 4;
    if (rtp_packet.size() < ext_body_start + ext_body_len) {
      return false;
    }

    std::size_t cursor = ext_body_start;
    const std::size_t ext_body_end = ext_body_start + ext_body_len;
    std::size_t used_end = ext_body_start;
    while (cursor < ext_body_end) {
      const auto elem = std::to_integer<std::uint8_t>(rtp_packet[cursor]);
      if (elem == 0x00) {
        ++cursor;
        continue;
      }
      const std::uint8_t id = elem >> 4;
      if (id == 15) {
        break;
      }
      const std::size_t len = static_cast<std::size_t>(elem & 0x0Fu) + 1;
      if (cursor + 1 + len > ext_body_end) {
        return false;
      }
      if (id == ext_id && len == 3) {
        rtp_packet[cursor + 1] = ast_b0;
        rtp_packet[cursor + 2] = ast_b1;
        rtp_packet[cursor + 3] = ast_b2;
        return true;
      }
      cursor += 1 + len;
      used_end = cursor;
    }

    if (ext_body_end - used_end >= 4) {
      rtp_packet[used_end] = ast_hdr;
      rtp_packet[used_end + 1] = ast_b0;
      rtp_packet[used_end + 2] = ast_b1;
      rtp_packet[used_end + 3] = ast_b2;
      return true;
    }

    // Grow extension block by 1 word (4 bytes).
    write_be16(rtp_packet.data() + fixed_hdr_len + 2, static_cast<std::uint16_t>(ext_words + 1));
    const std::array<std::byte, 4> zeros {
      static_cast<std::byte>(0),
      static_cast<std::byte>(0),
      static_cast<std::byte>(0),
      static_cast<std::byte>(0),
    };
    rtp_packet.insert(rtp_packet.begin() + static_cast<std::ptrdiff_t>(ext_body_end), zeros.begin(), zeros.end());
    rtp_packet[used_end] = ast_hdr;
    rtp_packet[used_end + 1] = ast_b0;
    rtp_packet[used_end + 2] = ast_b1;
    rtp_packet[used_end + 3] = ast_b2;
    return true;
  }

  rtx_cache_t::rtx_cache_t(std::size_t capacity, std::chrono::milliseconds cooldown):
      capacity_ {std::max<std::size_t>(1, capacity)},
      cooldown_ {cooldown},
      slots_(capacity_) {}

  void rtx_cache_t::store(
    std::uint16_t orig_seq,
    std::vector<std::byte> rtp_packet,
    [[maybe_unused]] std::chrono::steady_clock::time_point now
  ) {
    auto &slot = slots_[orig_seq % capacity_];
    slot.seq = orig_seq;
    slot.packet = std::move(rtp_packet);
    slot.last_retransmit = {};
    slot.valid = true;
  }

  std::optional<std::vector<std::byte>> rtx_cache_t::encapsulate_rfc4588(
    const std::vector<std::byte> &orig_rtp,
    std::uint8_t rtx_payload_type,
    std::uint32_t rtx_ssrc,
    std::uint16_t rtx_seq
  ) {
    if (orig_rtp.size() < 12) {
      return std::nullopt;
    }
    const auto b0 = std::to_integer<std::uint8_t>(orig_rtp[0]);
    if ((b0 >> 6) != 2) {
      return std::nullopt;
    }
    const std::size_t cc = b0 & 0x0Fu;
    const bool has_ext = (b0 & 0x10u) != 0;
    std::size_t hdr_len = 12 + cc * 4;
    if (orig_rtp.size() < hdr_len) {
      return std::nullopt;
    }
    if (has_ext) {
      if (orig_rtp.size() < hdr_len + 4) {
        return std::nullopt;
      }
      const std::size_t ext_words = read_be16(orig_rtp.data() + hdr_len + 2);
      hdr_len += 4 + ext_words * 4;
      if (orig_rtp.size() < hdr_len) {
        return std::nullopt;
      }
    }

    const std::uint16_t orig_seq = read_be16(orig_rtp.data() + 2);
    const std::size_t payload_len = orig_rtp.size() - hdr_len;

    std::vector<std::byte> rtx(orig_rtp.size() + 2);
    std::memcpy(rtx.data(), orig_rtp.data(), hdr_len);

    // Keep marker bit, replace payload type, sequence number, and SSRC.
    const auto orig_b1 = std::to_integer<std::uint8_t>(orig_rtp[1]);
    rtx[1] = static_cast<std::byte>((orig_b1 & 0x80u) | (rtx_payload_type & 0x7Fu));
    write_be16(rtx.data() + 2, rtx_seq);
    write_be32(rtx.data() + 8, rtx_ssrc);

    // Insert 2-byte big-endian Original Sequence Number (OSN) per RFC 4588.
    write_be16(rtx.data() + hdr_len, orig_seq);

    if (payload_len > 0) {
      std::memcpy(rtx.data() + hdr_len + 2, orig_rtp.data() + hdr_len, payload_len);
    }
    return rtx;
  }

  std::optional<std::vector<std::byte>> rtx_cache_t::build_rtx(
    std::uint16_t orig_seq,
    std::uint8_t rtx_payload_type,
    std::uint32_t rtx_ssrc,
    std::uint16_t &rtx_seq_io,
    bool use_rtx_encapsulation,
    bool &missed_cache,
    std::chrono::steady_clock::time_point now
  ) {
    auto &slot = slots_[orig_seq % capacity_];
    if (!slot.valid || slot.seq != orig_seq) {
      missed_cache = true;
      return std::nullopt;
    }

    missed_cache = false;
    if (slot.last_retransmit != std::chrono::steady_clock::time_point {} &&
        (now - slot.last_retransmit) < cooldown_) {
      return std::nullopt;
    }

    slot.last_retransmit = now;
    if (!use_rtx_encapsulation) {
      return slot.packet;
    }

    return encapsulate_rfc4588(slot.packet, rtx_payload_type, rtx_ssrc, rtx_seq_io++);
  }

  int session_count() {
    std::lock_guard lg {g_sessions_mutex};
    int active = g_pending_sessions;
    for (const auto &[_, managed] : g_sessions) {
      if (managed && managed->host_prepared.load(std::memory_order_acquire)) {
        ++active;
      }
    }
    return active;
  }

  offer_response_t create_session(const offer_request_t &req) {
    offer_response_t resp {};

    if (req.sdp.empty()) {
      resp.status_code = 400;
      resp.error = "Missing SDP offer";
      return resp;
    }

    const std::string cleaned_sdp = strip_mdns_candidates(req.sdp);
    std::optional<rtc::Description> remote_desc;
    try {
      remote_desc.emplace(cleaned_sdp, rtc::Description::Type::Offer);
    } catch (const std::exception &e) {
      resp.status_code = 400;
      resp.error = std::string("Invalid SDP offer: ") + e.what();
      return resp;
    }

    offer_video_info_t video_info {};
    offer_audio_info_t audio_info {};
    inspect_offer(*remote_desc, video_info, audio_info);
    if (!video_info.present) {
      resp.status_code = 400;
      resp.error = "SDP offer contains no video media section";
      return resp;
    }

    const bool hevc_allowed = (video::active_hevc_mode != 1) && (video_info.h265_pt >= 0);
    const auto req_codec = to_lower_ascii(req.codec);
    bool use_hevc = false;
    if (req_codec == "hevc" || req_codec == "h265") {
      use_hevc = hevc_allowed;
      if (!use_hevc && video_info.h264_pt < 0) {
        resp.status_code = 400;
        resp.error = "Requested HEVC codec is unavailable and browser did not offer H.264";
        return resp;
      }
    } else if (req_codec == "h264") {
      use_hevc = false;
      if (video_info.h264_pt < 0) {
        if (hevc_allowed) {
          use_hevc = true;
        } else {
          resp.status_code = 400;
          resp.error = "Browser SDP offer did not include H.264";
          return resp;
        }
      }
    } else {
      // "auto": prefer HEVC if browser & host support it, else H.264
      if (hevc_allowed) {
        use_hevc = true;
      } else if (video_info.h264_pt >= 0) {
        use_hevc = false;
      } else {
        resp.status_code = 400;
        resp.error = "No compatible video codec (H.265/H.264) in SDP offer";
        return resp;
      }
    }

    int width = std::clamp(req.width, 320, 7680);
    int height = std::clamp(req.height, 240, 4320);
    width &= ~1;
    height &= ~1;
    config::cap_stream_resolution(width, height);
    const int fps = std::clamp(req.fps, 15, 240);
    const int bitrate_kbps = std::clamp(req.bitrate_kbps, dynamic_param::min_bitrate_kbps, 150000);
    const double scale = (req.scale >= 1.0 && req.scale <= 2.0) ? req.scale : 1.0;
    const int packetsize = (req.packetsize >= 512 && req.packetsize <= 1392) ? req.packetsize : kDefaultPacketsize;

    const std::string session_id = uuid_util::uuid_t::generate().string();
    const std::uint32_t launch_session_id = g_next_launch_session_id.fetch_add(1, std::memory_order_relaxed);
    const int resolved_appid = resolve_appid(req.appid);

    auto launch_session = std::make_shared<rtsp_stream::launch_session_t>();
    launch_session->id = launch_session_id;
    launch_session->unique_id = "webrtc-" + session_id;
    launch_session->client_uuid = session_id;
    launch_session->client_name = "Web-" + session_id.substr(0, std::min<std::size_t>(8, session_id.size()));
    launch_session->width = width;
    launch_session->height = height;
    launch_session->fps = fps;
    launch_session->gcmap = 0;
    launch_session->appid = resolved_appid;
    const auto audio_cfg = normalize_audio_settings(
      req.audio_bitrate_kbps,
      req.audio_packet_duration_ms,
      req.audio_vbr,
      req.audio_silence_suppression
    );

    launch_session->host_audio = req.host_audio;
    launch_session->surround_info = (0x3 << 16) | 2;
    launch_session->continuous_audio = !audio_cfg.silence_suppression;
    launch_session->enable_hdr = false;
    launch_session->enable_sops = false;
    launch_session->enable_mic = req.enable_mic && config::audio.stream_mic;
    const auto raw_key = crypto::rand(16);
    const auto raw_iv = crypto::rand(16);
    launch_session->gcm_key.assign(raw_key.begin(), raw_key.end());
    launch_session->iv.assign(raw_iv.begin(), raw_iv.end());
    launch_session->av_ping_payload = "WEBRTC";
    launch_session->control_connect_data = launch_session_id;

    std::string scale_override_key;
    if (scale >= 1.0 && scale <= 2.0) {
      scale_override_key = config::normalize_virtual_display_client_id(launch_session->unique_id);
      if (!scale_override_key.empty()) {
        config::set_virtual_display_scale_override(scale_override_key, scale);
      }
    }

    auto cleanup_scale_guard = util::fail_guard([&]() {
      if (!scale_override_key.empty()) {
        config::erase_virtual_display_scale_override(scale_override_key);
      }
    });

    // Configure libdatachannel PeerConnection and start async ICE gathering BEFORE
    // stream::prepare_host_session() so server ICE gathering overlaps with encoder probing
    // and macOS virtual display creation instead of running serially after them.
    rtc::Configuration rtc_cfg;
    const auto resolved_ice = configured_ice_servers();
    bool has_turn_relay = false;
    for (const auto &entry : resolved_ice) {
      if (entry.url.starts_with("stuns:")) {
        // libdatachannel only supports stun:/turn:/turns:; stuns: is still forwarded to browsers.
        continue;
      }
      try {
        rtc::IceServer server(entry.url);
        if (entry.is_turn) {
          if (entry.url.starts_with("turns:")) {
            // Preserve TLS even when browser-style "?transport=tcp" query param is present.
            server.relayType = rtc::IceServer::RelayType::TurnTls;
          }
          if (!entry.username.empty()) {
            server.username = entry.username;
          }
          if (!entry.credential.empty()) {
            server.password = entry.credential;
          }
          has_turn_relay = true;
        }
        rtc_cfg.iceServers.push_back(std::move(server));
      } catch (const std::exception &e) {
        BOOST_LOG(warning) << "WebRTC ["sv << session_id << "]: ignoring invalid ICE server '"sv
                           << entry.url << "': "sv << e.what();
      }
    }
    const bool effective_force_relay = req.force_relay && has_turn_relay;
    if (effective_force_relay) {
      rtc_cfg.iceTransportPolicy = rtc::TransportPolicy::Relay;
    }
    if (!config::stream.webrtc_port_range.empty()) {
      if (const auto range = parse_port_range(config::stream.webrtc_port_range)) {
        rtc_cfg.portRangeBegin = range->begin;
        rtc_cfg.portRangeEnd = range->end;
      } else {
        BOOST_LOG(warning) << "WebRTC ["sv << session_id << "]: ignoring invalid webrtc_port_range '"sv
                           << config::stream.webrtc_port_range << "'"sv;
      }
    }
    rtc_cfg.disableAutoNegotiation = true;
    if (!config::sunshine.bind_address.empty()) {
      rtc_cfg.bindAddress = config::sunshine.bind_address;
    } else if (!req.local_address.empty()) {
      try {
        auto parsed = boost::asio::ip::make_address(req.local_address);
        auto norm = net::normalize_address(parsed);
        // Do not pin libjuice to loopback when external ICE servers are configured (e.g. local HTTPS reverse proxy).
        if (!norm.is_unspecified() && (rtc_cfg.iceServers.empty() || !norm.is_loopback())) {
          rtc_cfg.bindAddress = norm.to_string();
        }
      } catch (...) {
      }
    }

    std::shared_ptr<rtc::PeerConnection> pc;
    std::shared_ptr<rtc::Track> video_track;
    std::shared_ptr<rtc::Track> audio_track;

    // Use separate CNAME/MSID for video and audio so WebRTC RtpStreamsSynchronizer
    // does not force video jitter buffer to match high-latency OS audio sinks (e.g. Linux/UOS PulseAudio).
    const std::string cname_base = "lumen-" + session_id.substr(0, std::min<std::size_t>(8, session_id.size()));
    const std::string video_cname = cname_base + "-v";
    const std::string audio_cname = cname_base + "-a";
    const std::string video_msid = "lumen-video-stream";
    const std::string audio_msid = "lumen-audio-stream";
    const std::uint32_t video_ssrc = random_u32() | 1u;
    const std::uint32_t video_rtx_ssrc = (video_ssrc + 1u) | 1u;
    const std::uint32_t audio_ssrc = (video_rtx_ssrc + 1u) | 1u;

    const std::uint8_t video_pt = static_cast<std::uint8_t>(use_hevc ? video_info.h265_pt : video_info.h264_pt);
    const int rtx_pt_raw = use_hevc ? video_info.h265_rtx_pt : video_info.h264_rtx_pt;
    const bool rtx_negotiated = (rtx_pt_raw >= 0);
    const std::uint8_t video_rtx_pt = rtx_negotiated ? static_cast<std::uint8_t>(rtx_pt_raw) : 0u;
    const bool remb_negotiated = use_hevc ? video_info.h265_remb : video_info.h264_remb;

    const bool has_opus = audio_info.present && audio_info.opus_pt >= 0;
    const bool enable_mic_track = has_opus &&
                                  req.enable_mic &&
                                  config::audio.stream_mic &&
                                  (audio_info.direction == rtc::Description::Direction::SendRecv ||
                                   audio_info.direction == rtc::Description::Direction::SendOnly);

    try {
      pc = std::make_shared<rtc::PeerConnection>(rtc_cfg);

      rtc::Description::Video video_desc(video_info.mid, rtc::Description::Direction::SendOnly);
      if (use_hevc) {
        video_desc.addH265Codec(video_pt, std::string(kHevcFmtp));
      } else {
        const std::string fmtp = video_info.h264_fmtp.empty() ?
                                   rtc::DEFAULT_H264_VIDEO_PROFILE :
                                   video_info.h264_fmtp;
        video_desc.addH264Codec(video_pt, fmtp);
      }
      if (video_desc.hasPayloadType(video_pt)) {
        if (auto *rm = video_desc.rtpMap(video_pt)) {
          rm->addFeedback("nack");
          rm->addFeedback("nack pli");
          rm->addFeedback("ccm fir");
          if (remb_negotiated) {
            rm->addFeedback("goog-remb");
          }
        }
      }
      if (rtx_negotiated) {
        video_desc.addRtxCodec(video_rtx_pt, video_pt, 90000);
      }
      video_desc.addSSRC(video_ssrc, video_cname, video_msid, "lumen-video");
      if (rtx_negotiated) {
        video_desc.addSSRC(video_rtx_ssrc, video_cname, video_msid, "lumen-video");
        video_desc.addAttribute("ssrc-group:FID " + std::to_string(video_ssrc) + " " + std::to_string(video_rtx_ssrc));
      }
      if (video_info.playout_delay_ext_id > 0) {
        video_desc.addExtMap(rtc::Description::Entry::ExtMap(video_info.playout_delay_ext_id, std::string(kPlayoutDelayUri)));
      }
      if (video_info.abs_send_time_ext_id > 0) {
        video_desc.addExtMap(rtc::Description::Entry::ExtMap(video_info.abs_send_time_ext_id, std::string(kAbsSendTimeUri)));
      }
      if (video_info.mid_ext_id > 0) {
        video_desc.addExtMap(rtc::Description::Entry::ExtMap(video_info.mid_ext_id, std::string(kMidUri)));
      }

      video_track = pc->addTrack(video_desc);

      if (has_opus) {
        const auto audio_dir = enable_mic_track ?
                                 rtc::Description::Direction::SendRecv :
                                 rtc::Description::Direction::SendOnly;
        rtc::Description::Audio audio_desc(audio_info.mid, audio_dir);
        audio_desc.addOpusCodec(audio_info.opus_pt, std::string(kOpusFmtp));
        audio_desc.addSSRC(audio_ssrc, audio_cname, audio_msid, "lumen-audio");
        audio_track = pc->addTrack(audio_desc);
      }
    } catch (const std::exception &e) {
      BOOST_LOG(error) << "WebRTC ["sv << session_id << "]: PeerConnection setup failed: "sv << e.what();
      resp.status_code = 500;
      resp.error = std::string("WebRTC PeerConnection setup failed: ") + e.what();
      return resp;
    }

    // Build standard stream::config_t reusing Lumen's Moonlight pipeline
    stream::config_t stream_cfg {};
    stream_cfg.audio.channels = 2;
    stream_cfg.audio.mask = 0x3;
    stream_cfg.audio.packetDuration = audio_cfg.packet_duration_ms;
    stream_cfg.audio.bitrate = audio_cfg.bitrate_kbps * 1000;
    stream_cfg.audio.flags[audio::config_t::HIGH_QUALITY] = false;
    stream_cfg.audio.flags[audio::config_t::CONTINUOUS_AUDIO] = !audio_cfg.silence_suppression;
    stream_cfg.audio.flags[audio::config_t::ENABLE_VBR] = audio_cfg.vbr;
    stream_cfg.audio.flags[audio::config_t::HOST_AUDIO] = req.host_audio;

    stream_cfg.monitor.width = width;
    stream_cfg.monitor.height = height;
    stream_cfg.monitor.framerate = fps;
    stream_cfg.monitor.framerateX100 = fps * 100;
    stream_cfg.monitor.bitrate = dynamic_param::compute_video_bitrate_kbps(
      bitrate_kbps,
      0,
      stream_cfg.audio.channels,
      false,
      config::host_max_bitrate_kbps()
    );
    stream_cfg.monitor.slicesPerFrame = 1;
    stream_cfg.monitor.numRefFrames = 1;
    stream_cfg.monitor.encoderCscMode = req.full_range ? 0x3 : 0x2;  // BT.709 full vs limited range
    stream_cfg.monitor.videoFormat = use_hevc ? 1 : 0;
    stream_cfg.monitor.dynamicRange = 0;
    stream_cfg.monitor.chromaSamplingType = 0;
    stream_cfg.monitor.enableIntraRefresh = 0;

    stream_cfg.packetsize = packetsize;
    stream_cfg.minRequiredFecPackets = 0;
    stream_cfg.mlFeatureFlags = 0;
    stream_cfg.controlProtocolType = 0;
    stream_cfg.audioQosType = 0;
    stream_cfg.videoQosType = 0;
    stream_cfg.encryptionFlagsEnabled = 0;
    stream_cfg.configuredBitrateKbps = bitrate_kbps;

    webrtc_session_sink_t::init_t sink_cfg {};
    sink_cfg.session_id = session_id;
    sink_cfg.launch_session_id = launch_session_id;
    sink_cfg.use_hevc = use_hevc;
    sink_cfg.enable_mic = enable_mic_track;
    sink_cfg.enable_clipboard = req.enable_clipboard;
    sink_cfg.enable_abr = req.enable_abr;
    sink_cfg.enable_adaptive_resolution = req.enable_adaptive_resolution;
    sink_cfg.initial_width = width;
    sink_cfg.initial_height = height;
    sink_cfg.target_fps = fps;
    sink_cfg.scale = scale;
    sink_cfg.packetsize = packetsize;
    sink_cfg.initial_video_bitrate_kbps = stream_cfg.monitor.bitrate;
    sink_cfg.configured_total_bitrate_kbps = bitrate_kbps;
    sink_cfg.video_pt = video_pt;
    sink_cfg.video_rtx_pt = video_rtx_pt;
    sink_cfg.rtx_negotiated = rtx_negotiated;
    sink_cfg.video_ssrc = video_ssrc;
    sink_cfg.video_rtx_ssrc = video_rtx_ssrc;
    sink_cfg.playout_delay_ext_id = video_info.playout_delay_ext_id;
    sink_cfg.abs_send_time_ext_id = video_info.abs_send_time_ext_id;
    sink_cfg.mid_ext_id = video_info.mid_ext_id;
    sink_cfg.video_mid = video_info.mid;
    sink_cfg.audio_pt = has_opus ? static_cast<std::uint8_t>(audio_info.opus_pt) : 0u;
    sink_cfg.audio_ssrc = audio_ssrc;
    sink_cfg.cname = video_cname;

    auto sink = std::make_shared<webrtc_session_sink_t>(std::move(sink_cfg));
    auto stream_session = stream::session::alloc(stream_cfg, *launch_session);
    sink->bind_stream_session(stream_session);
    stream::session::attach_webrtc(*stream_session, sink);

    struct gather_state_t {
      std::mutex mutex;
      std::condition_variable cv;
      bool done {false};
      std::optional<std::chrono::steady_clock::time_point> settle_deadline;
    };
    auto gather_state = std::make_shared<gather_state_t>();
    const bool has_external_ice = !rtc_cfg.iceServers.empty();

    pc->onGatheringStateChange([gather_state](rtc::PeerConnection::GatheringState state) {
      if (state == rtc::PeerConnection::GatheringState::Complete) {
        {
          std::lock_guard lg {gather_state->mutex};
          gather_state->done = true;
        }
        gather_state->cv.notify_all();
      }
    });
    pc->onLocalCandidate([gather_state, has_external_ice, has_turn_relay, effective_force_relay](rtc::Candidate cand) {
      const auto type = cand.type();
      std::optional<std::chrono::milliseconds> settle_window;
      if (effective_force_relay) {
        if (type == rtc::Candidate::Type::Relayed) {
          settle_window = 150ms;
        }
      } else if (!has_external_ice) {
        if (type == rtc::Candidate::Type::Host) {
          settle_window = 50ms;
        }
      } else {
        if (type == rtc::Candidate::Type::Relayed) {
          settle_window = 150ms;
        } else if (type == rtc::Candidate::Type::ServerReflexive) {
          settle_window = has_turn_relay ? 350ms : 150ms;
        }
      }
      if (!settle_window) {
        return;
      }
      const auto target = std::chrono::steady_clock::now() + *settle_window;
      bool tightened = false;
      {
        std::lock_guard lg {gather_state->mutex};
        if (!gather_state->settle_deadline || target < *gather_state->settle_deadline) {
          gather_state->settle_deadline = target;
          tightened = true;
        }
      }
      if (tightened) {
        gather_state->cv.notify_all();
      }
    });

    sink->bind_peer_and_tracks(pc, video_track, audio_track);

    auto cleanup_pc_guard = util::fail_guard([&]() {
      if (pc) {
        pc->onGatheringStateChange(nullptr);
        pc->onLocalCandidate(nullptr);
      }
      sink->mark_stopping_by_manager();
      sink->close();
    });

    const auto gather_start = std::chrono::steady_clock::now();
    try {
      pc->setRemoteDescription(*remote_desc);
      pc->setLocalDescription(rtc::Description::Type::Answer);
    } catch (const std::exception &e) {
      resp.status_code = 500;
      resp.error = std::string("WebRTC SDP negotiation failed: ") + e.what();
      return resp;
    }

    const std::string remote_addr = !req.remote_address.empty() ? req.remote_address : "127.0.0.1";
    auto managed = std::make_shared<managed_session_t>();
    managed->session_id = session_id;
    managed->scale_override_key = scale_override_key;
    managed->stream_session = stream_session;
    managed->sink = sink;

    // Register the session and kick off host preparation + stream startup asynchronously so
    // the HTTP SDP Answer returns immediately once server ICE gathering settles (~5-50ms on LAN).
    // Browser ICE connectivity checks and DTLS/SRTP handshake now overlap completely with
    // macOS virtual display creation instead of waiting serially behind it.
    {
      std::lock_guard lg {g_sessions_mutex};
      g_sessions.emplace(session_id, managed);
    }
    cleanup_pc_guard.disable();
    cleanup_scale_guard.disable();

    const bool should_execute_app = (proc::proc.running() == 0 && resolved_appid > 0);
    {
      std::lock_guard slg {managed->startup_mutex};
      if (!managed->startup_cancelled.load(std::memory_order_acquire)) {
        managed->startup_thread = std::thread([managed, launch_session, resolved_appid, should_execute_app, remote_addr]() {
          platf::set_thread_name("webrtc::startup");
          if (managed->startup_cancelled.load(std::memory_order_acquire) || managed->sink->is_closed()) {
            return;
          }

          auto prep = stream::prepare_host_session(launch_session, resolved_appid, should_execute_app, true);
          if (!prep.ok) {
            BOOST_LOG(error) << "WebRTC ["sv << managed->session_id
                             << "]: async host session preparation failed ("sv << prep.status_code
                             << "): "sv << prep.status_message;
            schedule_async_stop(managed->session_id);
            return;
          }

          if (managed->startup_cancelled.load(std::memory_order_acquire) || managed->sink->is_closed()) {
            stream::release_pending_host_session(prep.pending_token, prep.configured_display, prep.launched_app);
            return;
          }

          // Mark host_prepared before releasing prep.pending_token so total_active_session_count()
          // never observes a zero-count gap while transitioning from pending to active.
          managed->host_prepared.store(true, std::memory_order_release);

          int start_rc = -1;
          try {
            start_rc = stream::session::start(*managed->stream_session, remote_addr);
          } catch (const std::exception &e) {
            BOOST_LOG(error) << "WebRTC ["sv << managed->session_id << "]: stream::session::start threw: "sv << e.what();
            start_rc = -1;
          }

          if (start_rc != 0) {
            managed->host_prepared.store(false, std::memory_order_release);
            stream::release_pending_host_session(prep.pending_token, prep.configured_display, prep.launched_app);
            BOOST_LOG(error) << "WebRTC ["sv << managed->session_id << "]: failed to start streaming session"sv;
            schedule_async_stop(managed->session_id);
            return;
          }

          managed->stream_started.store(true, std::memory_order_release);
          stream::release_pending_host_session(prep.pending_token, false, false);
          managed->sink->notify_stream_started();
        });
      }
    }

    const auto hard_deadline = gather_start + (has_external_ice ? 2500ms : 800ms);
    {
      std::unique_lock lk {gather_state->mutex};
      while (!gather_state->done && !sink->has_peer_failed()) {
        const auto now = std::chrono::steady_clock::now();
        const auto target_deadline = gather_state->settle_deadline ?
                                       std::min(*gather_state->settle_deadline, hard_deadline) :
                                       hard_deadline;
        if (now >= target_deadline) {
          break;
        }
        gather_state->cv.wait_until(lk, target_deadline);
      }
    }
    pc->onGatheringStateChange(nullptr);
    pc->onLocalCandidate(nullptr);

    auto is_peer_failed = [&]() {
      const auto st = pc->state();
      return sink->has_peer_failed() ||
             st == rtc::PeerConnection::State::Failed ||
             st == rtc::PeerConnection::State::Closed;
    };

    auto local_desc = pc->localDescription();
    if (!local_desc || is_peer_failed()) {
      stop_session(session_id);
      resp.status_code = 500;
      resp.error = !local_desc ? "Failed to generate WebRTC SDP answer" : "WebRTC PeerConnection failed during setup";
      return resp;
    }

    sink->start_connect_timeout();

    resp.ok = true;
    resp.status_code = 200;
    resp.session_id = session_id;
    resp.sdp = local_desc->generateSdp();
    resp.type = "answer";
    resp.negotiated = negotiated_params_t {
      .codec = use_hevc ? "hevc" : "h264",
      .width = width,
      .height = height,
      .fps = fps,
      .scale = scale,
      .packetsize = packetsize,
      .remb = remb_negotiated,
      .force_relay = effective_force_relay,
      .audio_bitrate_kbps = audio_cfg.bitrate_kbps,
      .audio_packet_duration_ms = audio_cfg.packet_duration_ms,
      .audio_vbr = audio_cfg.vbr,
      .audio_silence_suppression = audio_cfg.silence_suppression,
    };

    BOOST_LOG(info) << "WebRTC ["sv << session_id << "]: session started codec="sv << resp.negotiated.codec
                    << " (pt="sv << static_cast<int>(video_pt)
                    << ", offered=["sv << video_info.offered_codecs << "], hevc_mode="sv << video::active_hevc_mode << ")"sv
                    << " "sv << width << 'x' << height << '@' << fps
                    << " bitrate="sv << bitrate_kbps << "Kbps (video="sv << stream_cfg.monitor.bitrate << "Kbps)"sv
                    << " audio="sv << audio_cfg.bitrate_kbps << "Kbps/"sv << audio_cfg.packet_duration_ms << "ms/"sv
                    << (audio_cfg.vbr ? "vbr"sv : "cbr"sv) << '/'
                    << (audio_cfg.silence_suppression ? "dtx"sv : "cont"sv)
                    << " range="sv << (req.full_range ? "full"sv : "limited"sv)
                    << " abr="sv << (req.enable_abr ? "on"sv : "off"sv)
                    << " remb="sv << (remb_negotiated ? "on"sv : "off"sv)
                    << " rtx="sv << (rtx_negotiated ? "on"sv : "off"sv)
                    << " ice="sv << rtc_cfg.iceServers.size()
                    << (effective_force_relay ? "(relay)"sv : ""sv)
                    << " mic="sv << (enable_mic_track ? "on"sv : "off"sv);
    return resp;
  }

  bool stop_session(const std::string &session_id) {
    std::shared_ptr<managed_session_t> managed;
    {
      std::lock_guard lg {g_sessions_mutex};
      auto it = g_sessions.find(session_id);
      if (it == g_sessions.end()) {
        return false;
      }
      managed = std::move(it->second);
      g_sessions.erase(it);
    }

    BOOST_LOG(info) << "WebRTC ["sv << session_id << "]: stopping session"sv;

    managed->startup_cancelled.store(true, std::memory_order_release);

    if (managed->sink) {
      managed->sink->mark_stopping_by_manager();
      managed->sink->close();
    }

    std::thread startup_to_join;
    {
      std::lock_guard slg {managed->startup_mutex};
      if (managed->startup_thread.joinable()) {
        startup_to_join = std::move(managed->startup_thread);
      }
    }
    if (startup_to_join.joinable()) {
      if (startup_to_join.get_id() != std::this_thread::get_id()) {
        startup_to_join.join();
      } else {
        startup_to_join.detach();
      }
    }

    if (managed->stream_session && managed->stream_started.load(std::memory_order_acquire)) {
      stream::session::stop(*managed->stream_session);
      stream::session::join(*managed->stream_session);
    }
    if (!managed->scale_override_key.empty()) {
      config::erase_virtual_display_scale_override(managed->scale_override_key);
    }
    return true;
  }

  void terminate_sessions() {
    std::vector<std::string> ids;
    {
      std::lock_guard lg {g_sessions_mutex};
      ids.reserve(g_sessions.size());
      for (const auto &[id, _] : g_sessions) {
        ids.push_back(id);
      }
    }
    for (const auto &id : ids) {
      stop_session(id);
    }
  }
}  // namespace webrtc
