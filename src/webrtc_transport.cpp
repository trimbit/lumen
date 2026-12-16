/**
 * @file src/webrtc_transport.cpp
 * @brief Native WebRTC media/input/clipboard/mic transport reusing Lumen's Moonlight pipeline.
 */

// standard includes
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

// lib includes
#include <boost/asio/ip/address.hpp>
#include <nlohmann/json.hpp>
#include <rtc/rtc.hpp>

// local includes
#include "abr.h"
#include "audio.h"
#include "clipboard.h"
#include "config.h"
#include "crypto.h"
#include "globals.h"
#include "input.h"
#include "logging.h"
#include "network.h"
#include "platform/common.h"
#include "rtsp.h"
#include "stream.h"
#include "uuid.h"
#include "video.h"
#include "video_pacing.h"
#include "webrtc/webrtc_host.h"
#include "webrtc/webrtc_protocol.h"
#include "webrtc/webrtc_rtp.h"
#include "webrtc_transport.h"

using namespace std::literals;

extern "C" void juice_set_dscp_tagging_enabled(int enabled);

namespace webrtc {
  namespace {
    std::atomic<std::uint32_t> g_next_launch_session_id {0x80000001u};

    std::string format_cursor_hash_hex(std::uint64_t value) {
      static constexpr char kHex[] = "0123456789abcdef";
      std::string out(16, '0');
      for (int i = 15; i >= 0; --i) {
        out[static_cast<std::size_t>(i)] = kHex[value & 0xFU];
        value >>= 4U;
      }
      return out;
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

    std::mutex g_sessions_mutex;
    std::unordered_map<std::string, std::shared_ptr<managed_session_t>> g_sessions;
    int g_pending_sessions {0};

    void schedule_async_stop(std::string session_id) {
      std::thread([sid = std::move(session_id)]() {
        platf::set_thread_name("webrtc::cleanup");
        stop_session(sid);
      }).detach();
    }

    class webrtc_session_sink_t final: public session_sink_t, public std::enable_shared_from_this<webrtc_session_sink_t> {
    public:
      struct init_t {
        std::string session_id;
        std::uint32_t launch_session_id = 0;
        video_codec_e video_codec = video_codec_e::h264;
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
        std::uint8_t mid_ext_id = 0;
        std::uint8_t color_space_ext_id = 0;
        bool full_range = false;
        std::string video_mid;
        std::uint8_t audio_pt = 111;
        std::uint32_t audio_ssrc = 0;
        std::string cname;
      };

      explicit webrtc_session_sink_t(init_t cfg):
          cfg_ {std::move(cfg)},
          target_video_bitrate_kbps_ {std::max(1000, cfg_.initial_video_bitrate_kbps)},
          configured_total_bitrate_kbps_ {std::max(dynamic_param::min_bitrate_kbps, cfg_.configured_total_bitrate_kbps)},
          enable_abr_ {cfg_.enable_abr},
          enable_adaptive_resolution_ {cfg_.enable_adaptive_resolution},
          adaptive_res_ {cfg_.initial_width, cfg_.initial_height} {
        auto built = create_video_rtp_packetizer(video_rtp_packetizer_config_t {
          .use_hevc = (cfg_.video_codec == video_codec_e::hevc),
          .codec = cfg_.video_codec,
          .ssrc = cfg_.video_ssrc,
          .cname = cfg_.cname,
          .payload_type = cfg_.video_pt,
          .packetsize = cfg_.packetsize,
          .playout_delay_ext_id = cfg_.playout_delay_ext_id,
          .mid_ext_id = cfg_.mid_ext_id,
          .mid = cfg_.video_mid,
        });
        video_rtp_config_ = std::move(built.config);
        packetizer_ = std::move(built.packetizer);
        if (video_rtp_config_) {
          video_rtp_clock_.set_start_timestamp(video_rtp_config_->startTimestamp);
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
          {
            std::lock_guard flg {fast_abr_mutex_};
            (void) fast_abr_tracker_.evaluate(
              std::chrono::steady_clock::now(),
              video_packets_sent_.load(std::memory_order_relaxed),
              rtx_sent_count_.load(std::memory_order_relaxed),
              rtx_miss_count_.load(std::memory_order_relaxed)
            );
          }
          auto rtcp_handler = std::make_shared<video_rtcp_handler_t>(
            cfg_.video_ssrc,
            [self_weak](const std::vector<std::uint16_t> &seqs, const rtc::message_callback &) {
              if (auto self = self_weak.lock()) {
                self->handle_nack(seqs);
              }
            },
            [self_weak]() {
              if (auto self = self_weak.lock()) {
                const auto total = self->pli_received_count_.fetch_add(1, std::memory_order_relaxed) + 1;
                const bool dispatched = self->request_idr_throttled();
                BOOST_LOG(info) << "WebRTC ["sv << self->cfg_.session_id
                                << "]: RTCP PLI/FIR received (total="sv << total
                                << ", idr_dispatched="sv << (dispatched ? "yes"sv : "throttled"sv) << ")"sv;
              }
            },
            video_rtcp_handler_t::remb_callback_t {},
            [self_weak](const rtcp_rr_report_t &rr) {
              if (auto self = self_weak.lock()) {
                self->handle_rr(rr);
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
                  auto cached_frame_ts = now;
                  if (self->preopen_idr_frame_ts_ != std::chrono::steady_clock::time_point {} &&
                      self->preopen_idr_frame_ts_ <= now) {
                    cached_frame_ts = std::max(self->preopen_idr_frame_ts_, now - 50ms);
                  }
                  flushed_cached_idr = self->enqueue_video_frame_locked(
                    self->preopen_idr_.data(),
                    self->preopen_idr_.size(),
                    true,
                    false,
                    cached_frame_ts,
                    now
                  );
                  need_idr = self->preopen_pframe_seen_;
                  {
                    std::lock_guard glock {self->gate_mutex_};
                    if (need_idr) {
                      self->idr_gate_.require_idr(false, now);
                    } else {
                      self->idr_gate_.reset();
                    }
                  }
                } else {
                  std::lock_guard glock {self->gate_mutex_};
                  self->idr_gate_.require_idr(false, now);
                }
                self->preopen_idr_.clear();
                self->preopen_idr_.shrink_to_fit();
                self->preopen_idr_frame_ts_ = {};
                self->preopen_pframe_seen_ = false;
              }
              self->on_startup_video_open();
              if (flushed_cached_idr) {
                self->pacer_cv_.notify_one();
              }
              BOOST_LOG(info) << "WebRTC ["sv << self->cfg_.session_id
                              << "]: video track open (cached_idr="sv << (flushed_cached_idr ? "flushed"sv : "none"sv)
                              << ", request_idr="sv << (need_idr ? "yes"sv : "no"sv) << ")"sv;
              if (need_idr) {
                const bool sent = self->request_idr_now();
                std::lock_guard glock {self->gate_mutex_};
                self->idr_gate_.on_idr_dispatch_result(sent, std::chrono::steady_clock::now());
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
        std::chrono::steady_clock::time_point frame_ts,
        std::chrono::steady_clock::time_point enqueue_now,
        std::size_t exact_packets = 0
      ) {
        if (!data || size == 0) {
          return false;
        }
        const bool was_epoch_set = video_rtp_clock_.epoch_set();
        const std::uint32_t rtp_ts = video_rtp_clock_.next(frame_ts);
        if (!was_epoch_set && video_rtp_clock_.epoch_set()) {
          video_epoch_steady_ns_.store(
            std::chrono::duration_cast<std::chrono::nanoseconds>(video_rtp_clock_.epoch().time_since_epoch()).count(),
            std::memory_order_relaxed
          );
          video_epoch_ready_.store(true, std::memory_order_release);
        }

        const std::size_t approx_packets = exact_packets > 0 ?
                                             exact_packets :
                                             count_video_rtp_packets(cfg_.video_codec, data, size, cfg_.packetsize);

        queued_video_frame_t frame {};
        frame.data.assign(data, data + size);
        frame.is_idr = is_idr;
        frame.rtp_timestamp = rtp_ts;
        frame.enqueued_at = enqueue_now;
        frame.approx_packets = approx_packets;

        {
          std::lock_guard qlock {pacer_mutex_};
          // Dropping stale unpacketized frames on IDR backlog recovery guarantees contiguous RTP
          // sequence numbers (packetization happens strictly on pacer_thread_ right before transmit).
          if (is_idr && backlog_exceeded) {
            rtx_.reset(false);
            pacer_queue_.clear();
            pacer_queued_approx_packets_ = 0;
          }
          pacer_queued_approx_packets_ += frame.approx_packets;
          pacer_queue_.push_back(std::move(frame));
          pacer_queued_frames_.store(pacer_queue_.size(), std::memory_order_release);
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

        const auto enqueue_now = std::chrono::steady_clock::now();
        const auto frame_ts = frame_timestamp.value_or(enqueue_now);
        const std::size_t incoming_exact_packets = count_video_rtp_packets(cfg_.video_codec, data, size, cfg_.packetsize);
        const bool oversized_idr_candidate = is_idr && incoming_exact_packets > kWebRtcMaxReceiverFramePackets;
        int current_total_kbps = 0;
        if (oversized_idr_candidate) {
          if (auto ss = lock_stream_session()) {
            current_total_kbps = stream::session::current_total_bitrate_kbps(*ss);
          }
          if (current_total_kbps <= 0) {
            current_total_kbps = configured_total_bitrate_kbps_.load(std::memory_order_relaxed);
          }
        }

        bool should_notify_pacer = false;
        idr_gate_action_t action {};
        oversized_idr_action_t idr_guard_action {};
        std::chrono::milliseconds head_age {0};
        std::size_t queued_packets = 0;
        bool backlog_exceeded = false;
        const bool oversized_delta = !is_idr && incoming_exact_packets > kWebRtcMaxReceiverFramePackets;

        {
          std::lock_guard vlock {video_send_mutex_};
          if (closed_.load(std::memory_order_acquire)) {
            return;
          }
          if (!video_open_.load(std::memory_order_acquire)) {
            // Cache the most recent compliant IDR encoded while DTLS/SRTP is still finishing so
            // onOpen() can deliver an immediately decodable first frame without overflowing receiver buffers.
            constexpr std::size_t kMaxPreopenIdrBytes = 4 * 1024 * 1024;
            if (is_idr && size <= kMaxPreopenIdrBytes && incoming_exact_packets <= kWebRtcMaxReceiverFramePackets) {
              preopen_idr_.assign(data, data + size);
              preopen_idr_time_ = enqueue_now;
              preopen_idr_frame_ts_ = frame_ts;
              preopen_pframe_seen_ = false;
            } else if (!preopen_idr_.empty()) {
              preopen_pframe_seen_ = true;
            }
            return;
          }

          // Check pacing queue backlog and receiver single-frame packet ceiling BEFORE admitting.
          // Measure head-of-line frame age so freshly-enqueued 2K/4K IDR or scene-cut bursts
          // drain smoothly without tripping self-inflicted drops, while any frame exceeding
          // kWebRtcMaxReceiverFramePackets (below browser libwebrtc's 2048-slot PacketBuffer
          // hard limit across Chrome/Edge/Safari/mobile) is intercepted before packetization.
          {
            std::lock_guard qlock {pacer_mutex_};
            queued_packets = pacer_queued_approx_packets_;
            if (!pacer_queue_.empty()) {
              const auto raw_age = enqueue_now - pacer_queue_.front().enqueued_at;
              if (raw_age > std::chrono::steady_clock::duration::zero()) {
                head_age = std::chrono::duration_cast<std::chrono::milliseconds>(raw_age);
              }
              backlog_exceeded = is_pacer_backlog_exceeded(queued_packets, head_age);
            }
          }

          {
            std::lock_guard glock {gate_mutex_};
            idr_guard_action = oversized_idr_guard_.on_frame(
              is_idr,
              incoming_exact_packets,
              current_total_kbps,
              enqueue_now
            );
            if (idr_guard_action.drop_oversized_idr) {
              idr_gate_.require_idr(false, enqueue_now);
              action = {false, true, true};
            } else {
              action = idr_gate_.evaluate(is_idr, backlog_exceeded || oversized_delta, enqueue_now);
            }
          }

          if (action.log_backlog_drop) {
            std::lock_guard lock {pacer_mutex_};
            pacer_queue_.clear();
            pacer_queued_approx_packets_ = 0;
            pacer_queued_frames_.store(0, std::memory_order_release);
            rtx_.reset(false);  // Ignore late NACKs until the recovery IDR starts.
          }
          if (action.admit) {
            should_notify_pacer = enqueue_video_frame_locked(
              data,
              size,
              is_idr,
              backlog_exceeded,
              frame_ts,
              enqueue_now,
              incoming_exact_packets
            );
          }
        }

        if (idr_guard_action.drop_oversized_idr && idr_guard_action.apply_bitrate_kbps > 0) {
          if (auto ss = lock_stream_session()) {
            const auto key = stream::session::client_key(*ss);
            stream::session::set_session_bitrate(key, idr_guard_action.apply_bitrate_kbps, false, false);
          }
        }

        if (action.log_backlog_drop) {
          backlog_drop_count_.fetch_add(1, std::memory_order_relaxed);
          if (idr_guard_action.drop_oversized_idr) {
            BOOST_LOG(warning) << "WebRTC ["sv << cfg_.session_id
                               << "]: oversized IDR drop (pkts="sv << incoming_exact_packets
                               << ", bytes="sv << size
                               << ", backoff_kbps="sv << idr_guard_action.apply_bitrate_kbps
                               << ") -> requesting smaller IDR"sv;
          } else if (oversized_delta && !backlog_exceeded) {
            BOOST_LOG(warning) << "WebRTC ["sv << cfg_.session_id
                               << "]: oversized P-frame drop (pkts="sv << incoming_exact_packets
                               << ", bytes="sv << size
                               << ") -> requesting IDR"sv;
          } else {
            BOOST_LOG(warning) << "WebRTC ["sv << cfg_.session_id
                               << "]: pacing backlog drop (head_age="sv << head_age.count()
                               << "ms, queued_pkts="sv << queued_packets
                               << ") -> requesting IDR"sv;
          }
        }

        if (idr_guard_action.restoring_bitrate && idr_guard_action.apply_bitrate_kbps > 0) {
          if (auto ss = lock_stream_session()) {
            const auto key = stream::session::client_key(*ss);
            stream::session::set_session_bitrate(key, idr_guard_action.apply_bitrate_kbps, false, false);
            BOOST_LOG(info) << "WebRTC ["sv << cfg_.session_id
                            << "]: oversized-IDR recovery complete -> restored bitrate to "sv
                            << idr_guard_action.apply_bitrate_kbps << " Kbps"sv;
          }
        }

        if (action.dispatch_idr) {
          const bool sent = request_idr_throttled();
          std::lock_guard glock {gate_mutex_};
          idr_gate_.on_idr_dispatch_result(sent, std::chrono::steady_clock::now());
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

        auto rtp = build_opus_rtp_packet(
          cfg_.audio_pt,
          frame.marker,
          seq,
          ts,
          cfg_.audio_ssrc,
          data,
          size
        );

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
          if (decoded->token != 0) {
            msg["token"] = decoded->token;
          }
        } else if (decoded->kind == clipboard::kind_e::png) {
          msg["type"] = "clipboard_png";
          msg["base64"] = base64_encode(decoded->payload.data(), decoded->payload.size());
          if (decoded->token != 0) {
            msg["token"] = decoded->token;
          }
        } else if (decoded->kind == clipboard::kind_e::file_offer) {
          try {
            auto offer = nlohmann::json::parse(
              reinterpret_cast<const char *>(decoded->payload.data()),
              reinterpret_cast<const char *>(decoded->payload.data()) + decoded->payload.size()
            );
            if (!offer.is_object()) {
              return;
            }
            msg["type"] = "clipboard_file_offer";
            msg["offer"] = std::move(offer);
          } catch (...) {
            return;
          }
        } else if (decoded->kind == clipboard::kind_e::ref) {
          try {
            const auto ref = nlohmann::json::parse(
              reinterpret_cast<const char *>(decoded->payload.data()),
              reinterpret_cast<const char *>(decoded->payload.data()) + decoded->payload.size()
            );
            if (!ref.is_object()) {
              return;
            }
            const auto id = ref.value("id", std::string {});
            const auto mime = ref.value("mime", std::string {});
            const auto size = ref.value("size", std::uint64_t {0});
            if (id.empty() || id.size() > 128 || !clipboard::valid_mime(mime) ||
                size == 0 || size > clipboard::max_blob_bytes) {
              return;
            }
            msg["type"] = "clipboard_ref";
            msg["id"] = id;
            msg["mime"] = mime;
            msg["size"] = size;
            if (decoded->token != 0) {
              msg["token"] = decoded->token;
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
        if (closed_.load(std::memory_order_acquire)) {
          return;
        }
        on_startup_stream_started();
      }

      void close() override {
        if (closed_.exchange(true, std::memory_order_acq_rel)) {
          return;
        }

        const bool external_close = !stopping_by_manager_.load(std::memory_order_acquire);

        cancel_connect_timeout();
        on_startup_close();
        {
          std::lock_guard vlock {video_send_mutex_};
          video_open_.store(false, std::memory_order_release);
          preopen_idr_.clear();
          preopen_idr_.shrink_to_fit();
          preopen_idr_frame_ts_ = {};
          preopen_pframe_seen_ = false;
        }
        audio_open_.store(false, std::memory_order_release);

        {
          std::lock_guard qlock {pacer_mutex_};
          pacer_running_.store(false, std::memory_order_release);
        }
        pacer_cv_.notify_all();
        if (pacer_thread_.joinable() && pacer_thread_.get_id() != std::this_thread::get_id()) {
          pacer_thread_.join();
        }
        {
          std::lock_guard qlock {pacer_mutex_};
          rtx_.reset(false);
          pacer_queue_.clear();
          pacer_queued_approx_packets_ = 0;
          pacer_queued_frames_.store(0, std::memory_order_release);
        }

        BOOST_LOG(info) << "WebRTC ["sv << cfg_.session_id << "]: transport summary"
                        << " frames="sv << video_frames_sent_.load(std::memory_order_relaxed)
                        << " idrs="sv << video_idrs_sent_.load(std::memory_order_relaxed)
                        << " pli="sv << pli_received_count_.load(std::memory_order_relaxed)
                        << " nack="sv << nack_packets_received_.load(std::memory_order_relaxed)
                        << "("sv << nack_seqs_received_.load(std::memory_order_relaxed) << " seqs)"sv
                        << " rtx="sv << rtx_sent_count_.load(std::memory_order_relaxed)
                        << " rtx_built="sv << rtx_built_count_.load(std::memory_order_relaxed)
                        << " rtx_queued="sv << rtx_.queued.load(std::memory_order_relaxed)
                        << " rtx_dedup="sv << rtx_.duplicates.load(std::memory_order_relaxed)
                        << " rtx_dropped="sv << rtx_.dropped.load(std::memory_order_relaxed)
                        << " rtx_miss="sv << rtx_miss_count_.load(std::memory_order_relaxed)
                        << " pq_drop="sv << backlog_drop_count_.load(std::memory_order_relaxed)
                        << " preempt="sv << pacer_preempt_count_.load(std::memory_order_relaxed)
                        << " max_span_ms="sv << (static_cast<double>(pacer_session_max_span_us_.load(std::memory_order_relaxed)) / 1000.0)
                        << "(wait="sv << (static_cast<double>(pacer_session_max_wait_us_.load(std::memory_order_relaxed)) / 1000.0)
                        << ",send="sv << (static_cast<double>(pacer_session_max_send_us_.load(std::memory_order_relaxed)) / 1000.0)
                        << ",pkts="sv << pacer_session_max_pkts_.load(std::memory_order_relaxed) << ")"sv
                        << " startup_idr="sv << startup_reinforce_count_.load(std::memory_order_relaxed);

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

      void apply_startup_idr_action(
        const startup_idr_action_t &action,
        std::uint64_t gen,
        std::vector<task_pool_util::TaskPool::task_id_t> to_cancel
      ) {
        for (const auto &id : to_cancel) {
          task_pool.cancel(id);
        }
        if (!action.schedule_delays.empty() && !closed_.load(std::memory_order_acquire)) {
          auto self_weak = weak_from_this();
          std::vector<task_pool_util::TaskPool::task_id_t> added;
          added.reserve(action.schedule_delays.size());
          for (const auto delay : action.schedule_delays) {
            auto id = task_pool.pushDelayed([self_weak, gen]() {
              if (auto self = self_weak.lock()) {
                self->on_startup_idr_timer(gen);
              }
            }, delay).task_id;
            added.push_back(id);
          }
          std::vector<task_pool_util::TaskPool::task_id_t> stale_added;
          {
            std::lock_guard lg {startup_idr_mutex_};
            if (closed_.load(std::memory_order_acquire) || startup_idr_.generation() != gen) {
              stale_added = std::move(added);
            } else {
              startup_idr_task_ids_.insert(startup_idr_task_ids_.end(), added.begin(), added.end());
            }
          }
          for (const auto &id : stale_added) {
            task_pool.cancel(id);
          }
        }
        if (action.request_idr_now && !closed_.load(std::memory_order_acquire)) {
          request_idr_now();
        }
      }

      void on_startup_video_open() {
        startup_idr_action_t action {};
        std::uint64_t gen = 0;
        std::vector<task_pool_util::TaskPool::task_id_t> to_cancel;
        {
          std::lock_guard lg {startup_idr_mutex_};
          action = startup_idr_.on_video_open();
          gen = startup_idr_.generation();
          if (action.cancel_timers) {
            to_cancel.swap(startup_idr_task_ids_);
          }
        }
        apply_startup_idr_action(action, gen, std::move(to_cancel));
      }

      void on_startup_stream_started() {
        startup_idr_action_t action {};
        std::uint64_t gen = 0;
        std::vector<task_pool_util::TaskPool::task_id_t> to_cancel;
        {
          std::lock_guard lg {startup_idr_mutex_};
          action = startup_idr_.on_stream_started();
          gen = startup_idr_.generation();
          if (action.cancel_timers) {
            to_cancel.swap(startup_idr_task_ids_);
          }
        }
        apply_startup_idr_action(action, gen, std::move(to_cancel));
      }

      void on_startup_first_idr_sent() {
        startup_idr_action_t action {};
        std::uint64_t gen = 0;
        std::vector<task_pool_util::TaskPool::task_id_t> to_cancel;
        {
          std::lock_guard lg {startup_idr_mutex_};
          if (startup_idr_.first_idr_sent()) {
            return;
          }
          action = startup_idr_.on_first_idr_sent();
          gen = startup_idr_.generation();
          if (action.cancel_timers) {
            to_cancel.swap(startup_idr_task_ids_);
          }
        }
        apply_startup_idr_action(action, gen, std::move(to_cancel));
      }

      void on_startup_idr_timer(std::uint64_t gen) {
        if (closed_.load(std::memory_order_acquire)) {
          return;
        }
        startup_idr_action_t action {};
        std::size_t dispatched = 0;
        {
          std::lock_guard lg {startup_idr_mutex_};
          action = startup_idr_.on_timer_fired(gen);
          dispatched = startup_idr_.reinforcements_dispatched();
        }
        if (action.request_idr_now && !closed_.load(std::memory_order_acquire)) {
          startup_reinforce_count_.fetch_add(1, std::memory_order_relaxed);
          const bool sent = request_idr_now();
          BOOST_LOG(debug) << "WebRTC ["sv << cfg_.session_id
                           << "]: startup IDR reinforcement #"sv << dispatched
                           << " (dispatched="sv << (sent ? "yes"sv : "no"sv) << ")"sv;
        }
      }

      void on_startup_client_confirmed() {
        startup_idr_action_t action {};
        std::uint64_t gen = 0;
        std::vector<task_pool_util::TaskPool::task_id_t> to_cancel;
        {
          std::lock_guard lg {startup_idr_mutex_};
          if (startup_idr_.confirmed()) {
            return;
          }
          action = startup_idr_.on_client_confirmed();
          gen = startup_idr_.generation();
          if (action.cancel_timers) {
            to_cancel.swap(startup_idr_task_ids_);
          }
        }
        apply_startup_idr_action(action, gen, std::move(to_cancel));
      }

      void on_startup_close() {
        std::vector<task_pool_util::TaskPool::task_id_t> to_cancel;
        {
          std::lock_guard lg {startup_idr_mutex_};
          (void) startup_idr_.on_close();
          to_cancel.swap(startup_idr_task_ids_);
        }
        for (const auto &id : to_cancel) {
          task_pool.cancel(id);
        }
      }

      std::shared_ptr<stream::session_t> lock_stream_session() {
        std::lock_guard lg {session_ref_mutex_};
        return stream_session_.lock();
      }

      std::shared_ptr<rtc::DataChannel> get_control_dc() {
        std::lock_guard lg {dc_mutex_};
        return control_dc_;
      }

      bool request_idr_now() {
        if (auto ss = lock_stream_session()) {
          stream::session::request_idr(*ss);
          return true;
        }
        return false;
      }

      bool request_idr_throttled() {
        auto ss = lock_stream_session();
        if (!ss) {
          return false;
        }
        const auto now = std::chrono::steady_clock::now();
        {
          std::lock_guard lg {idr_mutex_};
          if (last_idr_request_ != std::chrono::steady_clock::time_point {} &&
              (now - last_idr_request_) < kWebRtcIdrThrottleInterval) {
            return false;
          }
          last_idr_request_ = now;
        }
        stream::session::request_idr(*ss);
        return true;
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
            const int req_kbps = std::clamp(json_int_or(msg, "bitrateKbps", 0), 1000, 500000);
            {
              std::lock_guard glock {gate_mutex_};
              oversized_idr_guard_.cancel();
            }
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
          } else if (type == "set_fps_cap") {
            const int raw_fps = json_int_or(msg, "fps", 0);
            const int req_fps = (raw_fps > 0) ? std::clamp(raw_fps, 1, 240) : 0;
            bool ok = false;
            if (auto ss = lock_stream_session()) {
              ok = stream::session::set_fps_cap(*ss, req_fps);
              if (ok) {
                if (req_fps > 0) {
                  BOOST_LOG(info) << "WebRTC ["sv << cfg_.session_id << "]: live FPS cap set to "sv << req_fps << " FPS"sv;
                } else {
                  BOOST_LOG(info) << "WebRTC ["sv << cfg_.session_id << "]: live FPS cap cleared"sv;
                }
              }
            }
            send_control_json({
              {"type", "fps_cap"},
              {"ok", ok},
              {"fps", req_fps},
            });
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
                abr_cfg.mode = abr::mode_e::balanced;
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
          } else if (type == "list_displays") {
            if (!list_displays_in_flight_.exchange(true, std::memory_order_acq_rel)) {
              auto self_weak = weak_from_this();
              std::thread([self_weak]() {
                auto self = self_weak.lock();
                if (!self) {
                  return;
                }
                auto reset_guard = util::fail_guard([&self]() {
                  self->list_displays_in_flight_.store(false, std::memory_order_release);
                });
                nlohmann::json displays_json = nlohmann::json::array();
                const auto disp_names = platf::display_names(platf::mem_type_e::unknown);
                const auto active_disp_name = video::active_display_name();
                int active_idx = -1;
                for (std::size_t i = 0; i < disp_names.size(); ++i) {
                  if (!active_disp_name.empty() && disp_names[i] == active_disp_name) {
                    active_idx = static_cast<int>(i);
                  }
                  displays_json.push_back({
                    {"index", static_cast<int>(i)},
                    {"name", disp_names[i]},
                  });
                }
                self->send_control_json({
                  {"type", "displays"},
                  {"displays", std::move(displays_json)},
                  {"activeIndex", active_idx},
                });
              }).detach();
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
          } else if (type == "host_action") {
            const auto action = json_string_or(msg, "action", "");
            bool ok = false;
            if (action == "wake_display") {
              platf::wake_display();
              ok = true;
            } else if (action == "sleep_display") {
#ifdef __APPLE__
              if (!host_action_in_flight_.exchange(true, std::memory_order_acq_rel)) {
                auto self_weak = weak_from_this();
                std::thread([self_weak]() {
                  auto reset_guard = util::fail_guard([self_weak]() {
                    if (auto self = self_weak.lock()) {
                      self->host_action_in_flight_.store(false, std::memory_order_release);
                    }
                  });
                  (void) std::system("/usr/bin/pmset displaysleepnow");
                }).detach();
                ok = true;
              }
#endif
            } else if (action == "sleep") {
#ifdef __APPLE__
              if (!host_action_in_flight_.exchange(true, std::memory_order_acq_rel)) {
                auto self_weak = weak_from_this();
                std::thread([self_weak]() {
                  auto reset_guard = util::fail_guard([self_weak]() {
                    if (auto self = self_weak.lock()) {
                      self->host_action_in_flight_.store(false, std::memory_order_release);
                    }
                  });
                  (void) std::system("/usr/bin/pmset sleepnow");
                }).detach();
                ok = true;
              }
#endif
            }
            BOOST_LOG(info) << "WebRTC ["sv << cfg_.session_id << "]: host_action="sv << action << " ok="sv << (ok ? "yes"sv : "no"sv);
            send_control_json({
              {"type", "host_action_result"},
              {"action", action},
              {"ok", ok},
            });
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
          } else if (type == "first_frame") {
            on_startup_client_confirmed();
          } else if (type == "stats") {
            auto ss = lock_stream_session();
            if (!ss) {
              return;
            }
            const auto stats = parse_control_stats_object(msg);
            if (stats.fps > 0.0) {
              last_stats_fps_.store(stats.fps, std::memory_order_relaxed);
            }
            if (stats.rtt_ms > 0.0) {
              last_stats_rtt_ms_.store(stats.rtt_ms, std::memory_order_relaxed);
            }
            if (stats.fps > 0.0 || (stats.video_width > 0 && stats.video_height > 0)) {
              on_startup_client_confirmed();
            }
            const auto now = std::chrono::steady_clock::now();
            if (stats.loss_pct >= kWebRtcPacerLossyClientLossPctThreshold) {
              std::lock_guard plock {pacer_path_mutex_};
              pacer_path_state_.on_client_loss_pct(stats.loss_pct, now);
            }
            if (last_stats_log_ == std::chrono::steady_clock::time_point {} || (now - last_stats_log_) >= 5s) {
              last_stats_log_ = now;
              const auto max_span_us = pacer_window_max_span_us_.exchange(0, std::memory_order_relaxed);
              const auto max_wait_us = pacer_window_max_wait_us_.exchange(0, std::memory_order_relaxed);
              const auto max_send_us = pacer_window_max_send_us_.exchange(0, std::memory_order_relaxed);
              const auto max_pkts = pacer_window_max_pkts_.exchange(0, std::memory_order_relaxed);
              BOOST_LOG(info) << "WebRTC stats ["sv << cfg_.session_id << "]: fps="sv << stats.fps
                              << " rx="sv << stats.rx_mbps << "Mbps target="sv << stream::session::current_total_bitrate_kbps(*ss)
                              << "Kbps rtt="sv << stats.rtt_ms << "ms dec="sv << stats.decode_ms
                              << "ms jb="sv << stats.jitter_buffer_ms << "ms jitter="sv << stats.jitter_ms << "ms loss="sv << stats.loss_pct << '%'
                              << " drop="sv << stats.frames_dropped << " frz="sv << stats.freeze_count
                              << " pli="sv << pli_received_count_.load(std::memory_order_relaxed)
                              << " nack="sv << nack_packets_received_.load(std::memory_order_relaxed)
                              << " rtx="sv << rtx_sent_count_.load(std::memory_order_relaxed)
                              << " rtx_built="sv << rtx_built_count_.load(std::memory_order_relaxed)
                              << " rtx_queued="sv << rtx_.queued.load(std::memory_order_relaxed)
                              << " rtx_dedup="sv << rtx_.duplicates.load(std::memory_order_relaxed)
                              << " rtx_dropped="sv << rtx_.dropped.load(std::memory_order_relaxed)
                              << " rtx_miss="sv << rtx_miss_count_.load(std::memory_order_relaxed)
                              << " pq_drop="sv << backlog_drop_count_.load(std::memory_order_relaxed)
                              << " preempt="sv << pacer_preempt_count_.load(std::memory_order_relaxed)
                              << " span_max="sv << (static_cast<double>(max_span_us) / 1000.0) << "ms"sv
                              << "(wait="sv << (static_cast<double>(max_wait_us) / 1000.0)
                              << ",send="sv << (static_cast<double>(max_send_us) / 1000.0)
                              << ",pkts="sv << max_pkts << ")"sv
                              << " ice="sv << (stats.ice_route.empty() ? "unknown"sv : std::string_view(stats.ice_route))
                              << " vid="sv << stats.video_width << 'x' << stats.video_height
                              << " ren="sv << stats.render_width << 'x' << stats.render_height << '@' << stats.dpr << 'x';
            }
            int effective_bitrate_kbps = stream::session::current_total_bitrate_kbps(*ss);
            if (is_abr_active()) {
              const auto key = stream::session::client_key(*ss);
              const auto action = abr::process_feedback(
                key,
                abr::network_feedback_t {
                  .packet_loss = stats.loss_pct,
                  .rtt_ms = stats.rtt_ms,
                  .decode_fps = stats.fps,
                  .dropped_frames = 0,
                  .current_bitrate_kbps = effective_bitrate_kbps,
                },
                now
              );
              if (action.new_bitrate_kbps > 0) {
                effective_bitrate_kbps = action.new_bitrate_kbps;
                BOOST_LOG(info) << "WebRTC ABR ["sv << cfg_.session_id << "] ("sv << action.reason
                                << ") -> "sv << action.new_bitrate_kbps << " Kbps"sv;
                apply_abr_bitrate_update(key, action);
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
                    .packet_loss_pct = stats.loss_pct,
                    .jitter_ms = stats.jitter_ms,
                    .fps = stats.fps,
                    .target_fps = cfg_.target_fps,
                    .is_hevc = (cfg_.video_codec != video_codec_e::h264),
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
            const auto frames = clipboard::encode_item_frames(std::move(item), 0);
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
            const auto frames = clipboard::encode_item_frames(std::move(item), 0);
            for (auto &frame : frames) {
              clipboard::bridge_t::instance().on_inbound(cfg_.launch_session_id, std::move(frame));
            }
          } else if (type == "clipboard_ref") {
            if (!cfg_.enable_clipboard || !config::input.clipboard_sync || !clipboard::available()) {
              return;
            }
            const auto id = json_string_or(msg, "id");
            const auto mime = json_string_or(msg, "mime");
            const auto size = msg.contains("size") && msg["size"].is_number_unsigned() ?
                                msg["size"].get<std::uint64_t>() :
                                std::uint64_t {0};
            const auto token = msg.contains("token") && msg["token"].is_number_unsigned() ?
                                 static_cast<std::uint32_t>(msg["token"].get<std::uint64_t>()) :
                                 std::uint32_t {0};
            if (id.empty() || id.size() > 128 || !clipboard::valid_mime(mime) ||
                size == 0 || size > clipboard::max_blob_bytes) {
              return;
            }
            nlohmann::json ref {
              {"id", id},
              {"mime", mime},
              {"size", size},
            };
            const auto ref_str = ref.dump();
            auto frame = clipboard::encode_frame(
              clipboard::kind_e::ref,
              token,
              clipboard::payload_t(ref_str.begin(), ref_str.end())
            );
            if (!frame.empty()) {
              clipboard::bridge_t::instance().on_inbound(cfg_.launch_session_id, std::move(frame));
            }
          }
        } catch (const std::exception &e) {
          BOOST_LOG(debug) << "WebRTC ["sv << cfg_.session_id << "]: control JSON error: "sv << e.what();
        }
      }

      void handle_incoming_mic_rtp(const rtc::binary &packet) {
        if (closed_.load(std::memory_order_acquire) || rtc::IsRtcp(packet)) {
          return;
        }
        const auto parsed = parse_rtp_packet(packet.data(), packet.size());
        if (!parsed || parsed->payload_size == 0) {
          return;
        }

        std::vector<std::uint8_t> opus(parsed->payload_size);
        std::memcpy(opus.data(), packet.data() + parsed->payload_offset, opus.size());
        stream::session::enqueue_webrtc_mic_packet(
          cfg_.launch_session_id,
          std::move(opus),
          parsed->seq,
          parsed->timestamp / 48u
        );
      }

      void handle_nack(const std::vector<std::uint16_t> &seqs) {
        if (closed_.load(std::memory_order_acquire)) {
          return;
        }
        nack_packets_received_.fetch_add(1, std::memory_order_relaxed);
        nack_seqs_received_.fetch_add(seqs.size(), std::memory_order_relaxed);

        const auto now = std::chrono::steady_clock::now();
        {
          std::lock_guard plock {pacer_path_mutex_};
          pacer_path_state_.on_nack(seqs.size(), now);
        }
        const auto rate = webrtc_rtx_pacing_rate_bps(target_video_bitrate_kbps_.load(std::memory_order_relaxed));
        std::size_t misses = 0;
        bool wake = false;
        {
          std::lock_guard lock {pacer_mutex_};
          if (!pacer_running_.load(std::memory_order_acquire)) {
            return;
          }
          const bool idle = rtx_.empty();
          for (const auto seq : seqs) {
            if (rtx_.enqueue(seq, rate, now) == rtx_queue_t::result::miss) {
              ++misses;
            }
          }
          wake = idle && !rtx_.empty();
        }
        if (wake) {
          pacer_cv_.notify_one();
        }
        if (misses) {
          rtx_miss_count_.fetch_add(misses, std::memory_order_relaxed);
          request_idr_throttled();
        }
        evaluate_fast_abr(now, nullptr);
      }

      void handle_rr(const rtcp_rr_report_t &rr) {
        if (closed_.load(std::memory_order_acquire)) {
          return;
        }
        const auto now = std::chrono::steady_clock::now();
        if (rr.fraction_lost >= kWebRtcPacerLossyRrFractionThreshold) {
          std::lock_guard plock {pacer_path_mutex_};
          pacer_path_state_.on_rr(rr.fraction_lost, now);
        }
        evaluate_fast_abr(now, &rr);
      }

      [[nodiscard]] bool is_abr_active() {
        if (!enable_abr_.load(std::memory_order_acquire)) {
          return false;
        }
        std::lock_guard glock {gate_mutex_};
        return !oversized_idr_guard_.backoff_active();
      }

      void apply_abr_bitrate_update(const std::string &key, const abr::action_t &action) {
        stream::session::set_session_bitrate(key, action.new_bitrate_kbps, false, false);
        send_control_json({
          {"type", "bitrate"},
          {"ok", true},
          {"bitrateKbps", action.new_bitrate_kbps},
          {"reason", action.reason},
        });
      }

      void evaluate_fast_abr(
        std::chrono::steady_clock::time_point now,
        const rtcp_rr_report_t *rr_opt
      ) {
        if (closed_.load(std::memory_order_acquire)) {
          return;
        }
        fast_abr_sample_t res {};
        {
          std::optional<rtcp_rr_report_t> rr_copy;
          if (rr_opt) {
            rr_copy = *rr_opt;
          }
          std::lock_guard lg {fast_abr_mutex_};
          res = fast_abr_tracker_.evaluate(
            now,
            video_packets_sent_.load(std::memory_order_relaxed),
            rtx_sent_count_.load(std::memory_order_relaxed),
            rtx_miss_count_.load(std::memory_order_relaxed),
            rr_copy,
            rr_opt ? current_ntp_timestamp() : 0ULL
          );
        }
        if (!res.ready || res.effective_loss_pct <= 2.0 || !is_abr_active()) {
          return;
        }
        auto ss = lock_stream_session();
        if (!ss) {
          return;
        }
        const auto key = stream::session::client_key(*ss);
        const int cur_bitrate = stream::session::current_total_bitrate_kbps(*ss);
        const auto dispatch = evaluate_fast_abr_sample(
          res,
          true,
          false,
          key,
          cur_bitrate,
          last_stats_rtt_ms_.load(std::memory_order_relaxed),
          last_stats_fps_.load(std::memory_order_relaxed),
          now
        );
        if (dispatch.action.new_bitrate_kbps > 0) {
          BOOST_LOG(info) << "WebRTC ABR ["sv << cfg_.session_id << "] [fast RTCP/RTX] ("sv << dispatch.action.reason
                          << ", loss="sv << res.effective_loss_pct
                          << "%, rr="sv << res.rr_loss_pct
                          << "%, rtx="sv << res.rtx_loss_pct
                          << "%, rtt="sv << dispatch.rtt_ms << "ms) -> "sv << dispatch.action.new_bitrate_kbps << " Kbps"sv;
          apply_abr_bitrate_update(key, dispatch.action);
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

        // Per RFC 3550 §6.4.1, RTCP SR's RTP timestamp must correspond to the exact same instant
        // as its NTP timestamp. Compute it from the shared video_epoch_ instead of reusing the
        // older capture-time last_rtp_ts (which lagged by variable encode + pacer delay).
        const auto ntp_now = current_ntp_timestamp();
        std::uint32_t sr_rtp_ts = last_rtp_ts;
        if (video_rtp_config_ && video_epoch_ready_.load(std::memory_order_acquire)) {
          const auto now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count();
          const auto epoch_ns = video_epoch_steady_ns_.load(std::memory_order_relaxed);
          const auto elapsed_us = std::max<std::int64_t>(0, (now_ns - epoch_ns) / 1000);
          sr_rtp_ts = video_rtp_config_->startTimestamp +
                      static_cast<std::uint32_t>((static_cast<std::uint64_t>(elapsed_us) * 90ULL) / 1000ULL);
        }

        auto sr = build_rtcp_sender_report(
          cfg_.video_ssrc,
          ntp_now,
          sr_rtp_ts,
          sr_packet_count_,
          sr_octet_count_
        );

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

        auto sr = build_rtcp_sender_report(
          cfg_.audio_ssrc,
          current_ntp_timestamp(),
          last_rtp_ts,
          audio_sr_packet_count_,
          audio_sr_octet_count_
        );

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

      [[nodiscard]] bool is_loss_free_path(std::chrono::steady_clock::time_point now) const noexcept {
        const auto warmup_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(kWebRtcPacerCleanWarmupDuration).count();
        if (warmup_ns > 0) {
          const auto now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count();
          const auto first_ns = first_video_frame_sent_ns_.load(std::memory_order_relaxed);
          if (first_ns == 0 || (now_ns - first_ns) < warmup_ns) {
            return false;
          }
        }
        std::lock_guard plock {pacer_path_mutex_};
        return pacer_path_state_.is_loss_free(now);
      }

      static void update_atomic_max(std::atomic<std::uint64_t> &target, std::uint64_t value) noexcept {
        auto prev = target.load(std::memory_order_relaxed);
        while (value > prev && !target.compare_exchange_weak(prev, value, std::memory_order_relaxed)) {
        }
      }

      void pacer_loop() {
        platf::set_thread_name("webrtc::pacer");
        platf::adjust_thread_priority(platf::thread_priority_e::critical);

        constexpr std::size_t kRtxStoreBatchSize = 32;
        std::chrono::steady_clock::time_point last_slow_frame_log {};
        std::chrono::steady_clock::time_point wire_next_send {};

        // Never wait with a packet removed from the queue. Recovery can invalidate
        // the entire generation until the instant a retransmit is submitted.
        // Wake immediately when a newer frame is queued and preemption is allowed.
        auto wait_for_wire = [this, &wire_next_send](bool allow_preempt) {
          if (wire_next_send > std::chrono::steady_clock::now() + kWebRtcPacerMinSleepDuration) {
            std::unique_lock lock {pacer_mutex_};
            pacer_cv_.wait_until(lock, wire_next_send, [this, allow_preempt]() {
              return !pacer_running_.load(std::memory_order_acquire) ||
                     (allow_preempt && !pacer_queue_.empty());
            });
          }
          return pacer_running_.load(std::memory_order_acquire);
        };

        auto send_rtx_chunk = [this, &wire_next_send, &wait_for_wire]() {
          if (!wait_for_wire(false)) {
            return;
          }
          const auto rate = webrtc_rtx_pacing_rate_bps(target_video_bitrate_kbps_.load(std::memory_order_relaxed));
          const auto budget = rtx_queue_t::chunk_budget(rate);
          const auto start = std::chrono::steady_clock::now();
          std::size_t bytes = 0;
          while (bytes < budget && pacer_running_.load(std::memory_order_acquire)) {
            std::unique_lock lock {pacer_mutex_};
            auto packet = rtx_.take(std::chrono::steady_clock::now(), cfg_.rtx_negotiated,
                                    cfg_.video_rtx_pt, cfg_.video_rtx_ssrc, rtx_seq_);
            if (!packet) {
              break;
            }
            lock.unlock();
            ++rtx_built_count_;
            bytes += packet->data.size();
            bool sent = false;
            try {
              sent = video_track_ && video_track_->isOpen() && video_track_->send(std::move(packet->data));
            } catch (const std::exception &e) {
              BOOST_LOG(debug) << "WebRTC ["sv << cfg_.session_id << "]: RTX send error: "sv << e.what();
            }
            const auto finished = std::chrono::steady_clock::now();
            if (sent) {
              ++rtx_sent_count_;
            }
            lock.lock();
            rtx_.finish(*packet, sent, finished);
          }
          wire_next_send = std::max(start, wire_next_send) + webrtc_wire_budget_duration(bytes, rate);
        };

        while (pacer_running_.load(std::memory_order_acquire)) {
          queued_video_frame_t frame {};
          bool next_frame_waiting = false;
          bool has_rtx = false;
          {
            std::unique_lock lk {pacer_mutex_};
            pacer_cv_.wait(lk, [this]() {
              return !pacer_running_.load(std::memory_order_acquire) ||
                     !rtx_.empty() ||
                     !pacer_queue_.empty();
            });
            if (!pacer_running_.load(std::memory_order_acquire)) {
              break;
            }
            if (pacer_queue_.empty()) {
              has_rtx = true;
            } else {
              frame = std::move(pacer_queue_.front());
              if (frame.is_idr) {
                rtx_.reset(true);
              }
              pacer_queue_.pop_front();
              pacer_queued_approx_packets_ = (pacer_queued_approx_packets_ > frame.approx_packets) ?
                                               (pacer_queued_approx_packets_ - frame.approx_packets) :
                                               0;
              next_frame_waiting = !pacer_queue_.empty();
              pacer_queued_frames_.store(pacer_queue_.size(), std::memory_order_release);
            }
          }

          if (has_rtx) {
            send_rtx_chunk();
            continue;
          }

          if (frame.data.empty() || !packetizer_) {
            continue;
          }

          // Packetize exclusively on the pacer thread immediately prior to transmission so
          // dropped/flushed unpacketized frames can never create RTP sequence number holes.
          auto raw_packets = packetize_video_frame(
            *packetizer_,
            cfg_.video_pt,
            frame.rtp_timestamp,
            frame.data.data(),
            frame.data.size()
          );

          std::vector<rtc::message_ptr> packets;
          packets.reserve(raw_packets.size());
          for (auto &pkt : raw_packets) {
            if (!pkt || pkt->size() < 12) {
              continue;
            }
            packets.push_back(std::move(pkt));
          }
          if (packets.empty()) {
            continue;
          }
          if (frame.is_idr && cfg_.color_space_ext_id > 0) {
            (void) stamp_idr_color_space_packet(
              *packets.back(),
              true,
              cfg_.color_space_ext_id,
              cfg_.full_range
            );
          }
          std::size_t total_wire_bytes = 0;
          for (const auto &pkt : packets) {
            total_wire_bytes += pkt->size();
          }

          const auto frame_send_start = std::chrono::steady_clock::now();
          const bool loss_free_path = is_loss_free_path(frame_send_start);
          const int target_bitrate_kbps = target_video_bitrate_kbps_.load(std::memory_order_relaxed);
          const bool waiting_now = next_frame_waiting || (pacer_queued_frames_.load(std::memory_order_acquire) > 0);
          const auto plan = plan_webrtc_frame_pacing(
            packets.size(),
            total_wire_bytes,
            target_bitrate_kbps,
            cfg_.target_fps,
            waiting_now,
            kWebRtcPacerUnpacedThresholdBytes,
            std::chrono::duration_cast<std::chrono::microseconds>(kWebRtcPacerMaxFrameSpread),
            loss_free_path,
            frame.is_idr
          );

          std::size_t bytes_sent = 0;
          std::uint32_t last_rtp_ts = frame.rtp_timestamp;
          bool next_frame_preempted = false;
          bool sent_any = false;
          std::uint64_t frame_wait_us = 0;
          std::uint64_t frame_send_us = 0;

          std::size_t chunk_start = 0;
          while (chunk_start < packets.size() && pacer_running_.load(std::memory_order_acquire)) {
            // Charge each chunk exactly once. When both queues have work, at
            // most one bounded RTX turn can precede a video turn. A new NACK
            // cannot restart the wait and steal the video turn.
            const auto wait_start = std::chrono::steady_clock::now();
            if (!rtx_.empty() && !(frame.is_idr && chunk_start == 0)) {
              send_rtx_chunk();
            }
            const auto remaining_bytes = total_wire_bytes - bytes_sent;
            const bool can_preempt = plan.paced && remaining_bytes <= plan.preempt_flush_bytes;
            if (can_preempt && pacer_queued_frames_.load(std::memory_order_acquire) > 0) {
              next_frame_preempted = true;
              pacer_preempt_count_.fetch_add(1, std::memory_order_relaxed);
            } else if (plan.paced) {
              if (!wait_for_wire(can_preempt)) {
                break;
              }
              if (can_preempt && pacer_queued_frames_.load(std::memory_order_acquire) > 0) {
                next_frame_preempted = true;
                pacer_preempt_count_.fetch_add(1, std::memory_order_relaxed);
              }
            } else if (chunk_start == 0 && total_wire_bytes > kWebRtcPacerBurstSpacingThresholdBytes) {
              // Respect brief wire-ceiling spacing (<=1.5ms clean / <=3.0ms lossy) left by a
              // preceding large burst or preempted flush so back-to-back >64 KB frames never
              // stack into a multi-hundred-KB 1GbE/Wi-Fi queue drop (0ms wait at steady cadence).
              if (!wait_for_wire(false)) {
                break;
              }
            }
            frame_wait_us += std::chrono::duration_cast<std::chrono::microseconds>(
              std::chrono::steady_clock::now() - wait_start
            ).count();
            const auto chunk_end = plan.paced && !next_frame_preempted ?
                                     std::min(packets.size(), chunk_start + plan.chunk_packets) : packets.size();
            const auto send_chunk_start = std::chrono::steady_clock::now();
            std::size_t chunk_wire_bytes = 0;
            for (std::size_t sub_start = chunk_start; sub_start < chunk_end; sub_start += kRtxStoreBatchSize) {
              if (!pacer_running_.load(std::memory_order_acquire)) {
                break;
              }
              const std::size_t sub_end = std::min(chunk_end, sub_start + kRtxStoreBatchSize);

              {
                std::lock_guard lg {pacer_mutex_};
                for (std::size_t i = sub_start; i < sub_end; ++i) {
                  const std::uint16_t orig_seq = read_be16(packets[i]->data() + 2);
                  rtx_.store(orig_seq, *packets[i]);
                }
              }

              for (std::size_t i = sub_start; i < sub_end; ++i) {
                auto &pkt = packets[i];
                const std::size_t wire_bytes = pkt->size();
                bytes_sent += wire_bytes;
                chunk_wire_bytes += wire_bytes;
                last_rtp_ts = read_be32(pkt->data() + 4);
                try {
                  if (video_track_ && video_track_->isOpen()) {
                    video_track_->send(static_cast<rtc::binary &&>(*pkt));
                    ++sr_packet_count_;
                    video_packets_sent_.fetch_add(1, std::memory_order_relaxed);
                    sr_octet_count_ += static_cast<std::uint32_t>(wire_bytes > 12 ? wire_bytes - 12 : 0);
                    sent_any = true;
                  }
                } catch (const std::exception &e) {
                  BOOST_LOG(debug) << "WebRTC ["sv << cfg_.session_id << "]: video send error: "sv << e.what();
                }
              }
            }
            const auto send_chunk_end = std::chrono::steady_clock::now();
            frame_send_us += static_cast<std::uint64_t>(std::max<std::int64_t>(
              0,
              std::chrono::duration_cast<std::chrono::microseconds>(send_chunk_end - send_chunk_start).count()
            ));
            if (plan.paced && !next_frame_preempted && plan.rate_bps > 0) {
              wire_next_send = std::max(wire_next_send, send_chunk_start) + webrtc_wire_budget_duration(chunk_wire_bytes, plan.rate_bps);
            } else {
              wire_next_send = compute_webrtc_burst_wire_deadline(
                send_chunk_start,
                send_chunk_end,
                chunk_wire_bytes,
                loss_free_path,
                target_bitrate_kbps
              );
            }

            chunk_start = chunk_end;
          }

          if (sent_any) {
            const auto frame_send_end = std::chrono::steady_clock::now();
            wire_next_send = clamp_webrtc_pacer_carryover(
              wire_next_send,
              frame_send_end,
              cfg_.target_fps,
              plan.paced,
              next_frame_preempted,
              loss_free_path
            );
            const auto end_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(frame_send_end.time_since_epoch()).count();
            std::int64_t expected_zero = 0;
            first_video_frame_sent_ns_.compare_exchange_strong(expected_zero, end_ns, std::memory_order_relaxed);
            const auto span_us = static_cast<std::uint64_t>(std::max<std::int64_t>(
              0,
              std::chrono::duration_cast<std::chrono::microseconds>(frame_send_end - frame_send_start).count()
            ));
            update_atomic_max(pacer_window_max_span_us_, span_us);
            update_atomic_max(pacer_session_max_span_us_, span_us);
            update_atomic_max(pacer_window_max_wait_us_, frame_wait_us);
            update_atomic_max(pacer_session_max_wait_us_, frame_wait_us);
            update_atomic_max(pacer_window_max_send_us_, frame_send_us);
            update_atomic_max(pacer_session_max_send_us_, frame_send_us);
            update_atomic_max(pacer_window_max_pkts_, static_cast<std::uint64_t>(packets.size()));
            update_atomic_max(pacer_session_max_pkts_, static_cast<std::uint64_t>(packets.size()));
            if (span_us >= static_cast<std::uint64_t>(kWebRtcPacerSlowFrameLogThreshold.count()) &&
                (last_slow_frame_log == std::chrono::steady_clock::time_point {} ||
                 (frame_send_end - last_slow_frame_log) >= kWebRtcPacerSlowFrameLogInterval)) {
              last_slow_frame_log = frame_send_end;
              BOOST_LOG(info) << "WebRTC pacer slow frame ["sv << cfg_.session_id << "]: span="sv
                              << (static_cast<double>(span_us) / 1000.0) << "ms (wait="sv
                              << (static_cast<double>(frame_wait_us) / 1000.0) << "ms, send="sv
                              << (static_cast<double>(frame_send_us) / 1000.0) << "ms, pkts="sv
                              << packets.size() << ", bytes="sv << total_wire_bytes
                              << ", idr="sv << (frame.is_idr ? 1 : 0)
                              << ", paced="sv << (plan.paced ? 1 : 0)
                              << ", preempt="sv << (next_frame_preempted ? 1 : 0) << ")"sv;
            }
            video_frames_sent_.fetch_add(1, std::memory_order_relaxed);
            if (frame.is_idr) {
              video_idrs_sent_.fetch_add(1, std::memory_order_relaxed);
              on_startup_first_idr_sent();
            }
            maybe_send_video_sr(last_rtp_ts);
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
      video_rtp_timestamp_clock_t video_rtp_clock_;
      std::atomic<bool> video_epoch_ready_ {false};
      std::atomic<std::int64_t> video_epoch_steady_ns_ {0};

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
            if (!ok && stream::total_active_session_count() > 1) {
              reply["reason"] = "multi_session";
            }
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

      std::mutex video_send_mutex_;
      std::vector<std::uint8_t> preopen_idr_;
      std::chrono::steady_clock::time_point preopen_idr_time_ {};
      std::chrono::steady_clock::time_point preopen_idr_frame_ts_ {};
      bool preopen_pframe_seen_ {false};

      std::mutex gate_mutex_;
      idr_recovery_gate_t idr_gate_;
      oversized_idr_guard_t oversized_idr_guard_;

      std::mutex startup_idr_mutex_;
      startup_idr_reinforcer_t startup_idr_;
      std::vector<task_pool_util::TaskPool::task_id_t> startup_idr_task_ids_;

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

      std::uint16_t rtx_seq_ {static_cast<std::uint16_t>(random_u32() & 0xFFFFu)};

      std::mutex idr_mutex_;
      std::chrono::steady_clock::time_point last_idr_request_ {};

      struct queued_video_frame_t {
        std::vector<std::uint8_t> data;
        bool is_idr = false;
        std::uint32_t rtp_timestamp = 0;
        std::chrono::steady_clock::time_point enqueued_at {};
        std::size_t approx_packets = 0;
      };

      std::mutex pacer_mutex_;
      std::condition_variable pacer_cv_;
      std::deque<queued_video_frame_t> pacer_queue_;
      rtx_queue_t rtx_;  // Guarded by pacer_mutex_; only the pacer sends packets.
      std::size_t pacer_queued_approx_packets_ {0};
      std::atomic<std::size_t> pacer_queued_frames_ {0};
      std::atomic<bool> pacer_running_ {false};
      std::thread pacer_thread_;

      std::atomic<std::uint64_t> video_frames_sent_ {0};
      std::atomic<std::uint64_t> video_packets_sent_ {0};
      std::atomic<std::int64_t> first_video_frame_sent_ns_ {0};
      std::atomic<std::uint64_t> video_idrs_sent_ {0};
      std::atomic<std::uint64_t> pli_received_count_ {0};
      std::atomic<std::uint64_t> nack_packets_received_ {0};
      std::atomic<std::uint64_t> nack_seqs_received_ {0};
      std::atomic<std::uint64_t> rtx_built_count_ {0};
      std::atomic<std::uint64_t> rtx_sent_count_ {0};
      std::atomic<std::uint64_t> rtx_miss_count_ {0};
      std::atomic<std::uint64_t> backlog_drop_count_ {0};
      std::atomic<std::uint64_t> pacer_preempt_count_ {0};
      std::atomic<std::uint64_t> pacer_window_max_span_us_ {0};
      std::atomic<std::uint64_t> pacer_session_max_span_us_ {0};
      std::atomic<std::uint64_t> pacer_window_max_wait_us_ {0};
      std::atomic<std::uint64_t> pacer_session_max_wait_us_ {0};
      std::atomic<std::uint64_t> pacer_window_max_send_us_ {0};
      std::atomic<std::uint64_t> pacer_session_max_send_us_ {0};
      std::atomic<std::uint64_t> pacer_window_max_pkts_ {0};
      std::atomic<std::uint64_t> pacer_session_max_pkts_ {0};
      std::atomic<bool> list_displays_in_flight_ {false};
      std::atomic<bool> host_action_in_flight_ {false};
      mutable std::mutex pacer_path_mutex_;
      pacer_path_state_t pacer_path_state_;
      std::atomic<std::uint64_t> startup_reinforce_count_ {0};

      std::uint32_t sr_packet_count_ = 0;
      std::uint32_t sr_octet_count_ = 0;
      std::chrono::steady_clock::time_point last_sr_time_ {};
      std::uint32_t audio_sr_packet_count_ = 0;
      std::uint32_t audio_sr_octet_count_ = 0;
      std::chrono::steady_clock::time_point last_audio_sr_time_ {};
      std::chrono::steady_clock::time_point last_stats_log_ {};

      std::atomic<bool> enable_abr_ {false};
      std::mutex fast_abr_mutex_;
      fast_abr_tracker_t fast_abr_tracker_;
      std::atomic<double> last_stats_fps_ {0.0};
      std::atomic<double> last_stats_rtt_ms_ {0.0};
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
    };
    std::optional<rtc::Description::Video> build_video_answer_description(
      const offer_video_info_t &video_info,
      const video_answer_sdp_options_t &opts
    ) {
      const int pt_raw =
        opts.codec == video_codec_e::av1 ? video_info.av1_pt :
        opts.codec == video_codec_e::hevc ? video_info.h265_pt :
        video_info.h264_pt;
      if (pt_raw < 0) {
        return std::nullopt;
      }
      const int rtx_pt_raw =
        opts.codec == video_codec_e::av1 ? video_info.av1_rtx_pt :
        opts.codec == video_codec_e::hevc ? video_info.h265_rtx_pt :
        video_info.h264_rtx_pt;
      const std::uint8_t video_pt = static_cast<std::uint8_t>(pt_raw);
      const bool rtx_negotiated = (rtx_pt_raw >= 0);
      const std::uint8_t video_rtx_pt = rtx_negotiated ? static_cast<std::uint8_t>(rtx_pt_raw) : 0u;

      rtc::Description::Video video_desc(video_info.mid, rtc::Description::Direction::SendOnly);
      if (opts.codec == video_codec_e::av1) {
        if (video_info.av1_fmtp.empty()) {
          video_desc.addAV1Codec(video_pt);
        } else {
          video_desc.addAV1Codec(video_pt, video_info.av1_fmtp);
        }
      } else if (opts.codec == video_codec_e::hevc) {
        video_desc.addH265Codec(video_pt, select_hevc_answer_fmtp(opts.width, opts.height, opts.fps, video_info.h265_fmtp));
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
        }
      }
      if (rtx_negotiated) {
        video_desc.addRtxCodec(video_rtx_pt, video_pt, 90000);
      }
      video_desc.addSSRC(opts.video_ssrc, opts.cname, opts.msid, "lumen-video");
      if (rtx_negotiated) {
        video_desc.addSSRC(opts.video_rtx_ssrc, opts.cname, opts.msid, "lumen-video");
        video_desc.addAttribute("ssrc-group:FID " + std::to_string(opts.video_ssrc) + " " + std::to_string(opts.video_rtx_ssrc));
      }
      if (video_info.playout_delay_ext_id > 0) {
        video_desc.addExtMap(rtc::Description::Entry::ExtMap(video_info.playout_delay_ext_id, std::string(kPlayoutDelayUri)));
      }
      if (video_info.mid_ext_id > 0) {
        video_desc.addExtMap(rtc::Description::Entry::ExtMap(video_info.mid_ext_id, std::string(kMidUri)));
      }
      if (video_info.color_space_ext_id > 0) {
        video_desc.addExtMap(rtc::Description::Entry::ExtMap(video_info.color_space_ext_id, std::string(kColorSpaceUri)));
      }
      return video_desc;
    }
  }  // namespace

  fast_abr_dispatch_result_t evaluate_fast_abr_sample(
    const fast_abr_sample_t &sample,
    bool abr_enabled,
    bool idr_backoff_active,
    const std::string &client_key,
    int current_bitrate_kbps,
    double fallback_rtt_ms,
    double decode_fps,
    std::chrono::steady_clock::time_point now
  ) {
    fast_abr_dispatch_result_t out {};
    out.rtt_ms = (sample.rtt_ms > 0.0) ? sample.rtt_ms : fallback_rtt_ms;
    if (!sample.ready || sample.effective_loss_pct <= 2.0) {
      return out;
    }
    if (!abr_enabled || idr_backoff_active || client_key.empty()) {
      return out;
    }
    out.fed_to_abr = true;
    out.action = abr::process_feedback(
      client_key,
      abr::network_feedback_t {
        .packet_loss = sample.effective_loss_pct,
        .rtt_ms = out.rtt_ms,
        .decode_fps = decode_fps,
        .dropped_frames = 0,
        .current_bitrate_kbps = current_bitrate_kbps,
      },
      now
    );
    return out;
  }

  std::string build_video_answer_media_sdp(
    const offer_video_info_t &video_info,
    const video_answer_sdp_options_t &opts
  ) {
    const auto desc = build_video_answer_description(video_info, opts);
    return desc ? desc->generateSdp("\r\n") : std::string {};
  }

  bool stamp_idr_color_space_packet(
    std::vector<std::byte> &packet,
    bool is_idr,
    std::uint8_t color_space_ext_id,
    bool full_range
  ) {
    if (!is_idr || color_space_ext_id == 0 || packet.size() < 12) {
      return false;
    }
    if ((std::to_integer<std::uint8_t>(packet[1]) & 0x80u) == 0u) {
      return false;
    }
    return stamp_color_space_extension(packet, color_space_ext_id, full_range);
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

  std::uint32_t video_rtp_timestamp_clock_t::next(std::chrono::steady_clock::time_point frame_ts) noexcept {
    if (!epoch_set_) {
      epoch_ = frame_ts;
      epoch_set_ = true;
      last_rtp_ts_ = start_timestamp_;
      return last_rtp_ts_;
    }
    const auto elapsed_us = std::chrono::duration_cast<std::chrono::microseconds>(frame_ts - epoch_).count();
    std::uint32_t candidate = start_timestamp_ +
                              static_cast<std::uint32_t>((static_cast<std::uint64_t>(std::max<std::int64_t>(0, elapsed_us)) * 90ULL) / 1000ULL);
    if (static_cast<std::int32_t>(candidate - last_rtp_ts_) <= 0) {
      candidate = static_cast<std::uint32_t>(last_rtp_ts_ + 1u);
    }
    last_rtp_ts_ = candidate;
    return candidate;
  }

  idr_gate_action_t idr_recovery_gate_t::evaluate(
    bool is_idr,
    bool backlog_exceeded,
    std::chrono::steady_clock::time_point now
  ) noexcept {
    const auto decision = gate_.evaluate(is_idr, backlog_exceeded);
    if (decision.admit) {
      idr_request_pending_ = false;
      last_dispatched_at_ = {};
      return {true, false, false};
    }

    if (decision.request_idr) {
      idr_request_pending_ = true;
      return {false, true, true};
    }

    const bool retry_due =
      idr_request_pending_ ||
      last_dispatched_at_ == std::chrono::steady_clock::time_point {} ||
      (now >= last_dispatched_at_ && (now - last_dispatched_at_) >= retry_interval_);
    if (retry_due) {
      idr_request_pending_ = true;
      return {false, false, true};
    }
    return {false, false, false};
  }

  void idr_recovery_gate_t::on_idr_dispatch_result(
    bool sent,
    std::chrono::steady_clock::time_point now
  ) noexcept {
    if (!gate_.dropping_until_idr()) {
      idr_request_pending_ = false;
      last_dispatched_at_ = {};
      return;
    }
    if (sent) {
      idr_request_pending_ = false;
      last_dispatched_at_ = now;
    } else {
      idr_request_pending_ = true;
    }
  }

  void idr_recovery_gate_t::require_idr(
    bool idr_already_requested,
    std::chrono::steady_clock::time_point now
  ) noexcept {
    gate_.require_idr();
    if (idr_already_requested) {
      idr_request_pending_ = false;
      last_dispatched_at_ = now;
    } else {
      idr_request_pending_ = true;
      last_dispatched_at_ = {};
    }
  }

  void idr_recovery_gate_t::reset() noexcept {
    gate_.reset();
    idr_request_pending_ = false;
    last_dispatched_at_ = {};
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

    const int eff_kbps = sample.current_bitrate_kbps;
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

  std::vector<ice_server_entry_t> configured_ice_servers() {
    return resolve_ice_servers(
      config::stream.webrtc_ice_servers,
      config::stream.webrtc_turn_username,
      config::stream.webrtc_turn_password,
      config::stream.webrtc_turn_secret,
      0
    );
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
    constexpr std::size_t kMaxConcurrentSessions = 8;
    offer_response_t resp {};

    if (req.sdp.empty()) {
      resp.status_code = 400;
      resp.error = "Missing SDP offer";
      return resp;
    }

    {
      std::lock_guard lg {g_sessions_mutex};
      if (g_sessions.size() >= kMaxConcurrentSessions) {
        resp.status_code = 429;
        resp.error = "Maximum concurrent WebRTC sessions reached";
        return resp;
      }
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

    const bool av1_allowed = (video::active_av1_mode >= 2) && (video_info.av1_pt >= 0);
    const bool hevc_allowed = (video::active_hevc_mode != 1) && (video_info.h265_pt >= 0);
    const bool h264_allowed = (video_info.h264_pt >= 0);
    const auto req_codec = to_lower_ascii(req.codec);
    video_codec_e selected_codec = video_codec_e::h264;
    if (req_codec == "av1") {
      if (av1_allowed) {
        selected_codec = video_codec_e::av1;
      } else if (hevc_allowed) {
        selected_codec = video_codec_e::hevc;
      } else if (h264_allowed) {
        selected_codec = video_codec_e::h264;
      } else {
        resp.status_code = 400;
        resp.error = "Requested AV1 codec is unavailable and browser offered no compatible fallback";
        return resp;
      }
    } else if (req_codec == "hevc" || req_codec == "h265") {
      if (hevc_allowed) {
        selected_codec = video_codec_e::hevc;
      } else if (h264_allowed) {
        selected_codec = video_codec_e::h264;
      } else if (av1_allowed) {
        selected_codec = video_codec_e::av1;
      } else {
        resp.status_code = 400;
        resp.error = "Requested HEVC codec is unavailable and browser did not offer H.264/AV1";
        return resp;
      }
    } else if (req_codec == "h264") {
      if (h264_allowed) {
        selected_codec = video_codec_e::h264;
      } else if (hevc_allowed) {
        selected_codec = video_codec_e::hevc;
      } else if (av1_allowed) {
        selected_codec = video_codec_e::av1;
      } else {
        resp.status_code = 400;
        resp.error = "Browser SDP offer did not include H.264";
        return resp;
      }
    } else {
      // "auto": prefer HEVC (broadest hardware low-latency decode), then AV1, then H.264
      if (hevc_allowed) {
        selected_codec = video_codec_e::hevc;
      } else if (av1_allowed) {
        selected_codec = video_codec_e::av1;
      } else if (h264_allowed) {
        selected_codec = video_codec_e::h264;
      } else {
        resp.status_code = 400;
        resp.error = "No compatible video codec (H.265/AV1/H.264) in SDP offer";
        return resp;
      }
    }

    int width = std::clamp(req.width, 320, 7680);
    int height = std::clamp(req.height, 240, 4320);
    width &= ~1;
    height &= ~1;
    config::cap_stream_resolution(width, height);
    const int fps = std::clamp(req.fps, 15, 240);
    const int bitrate_kbps = std::clamp(req.bitrate_kbps, dynamic_param::min_bitrate_kbps, 500000);
    double scale = (req.scale >= 1.0 && req.scale <= 2.0) ? req.scale : 1.0;
    const int packetsize = (req.packetsize >= 512 && req.packetsize <= 1392) ? req.packetsize : kDefaultPacketsize;

    // When another session is already streaming on the shared host display, adopt its resolution
    // and scale so the new WebRTC stream never stretches or crops the host frame into a mismatched aspect ratio.
    if (const auto running_sessions = stream::session::list_running_sessions(); !running_sessions.empty()) {
      const auto &primary = running_sessions.front();
      if (primary.width > 0 && primary.height > 0) {
        const int requested_w = width;
        const int requested_h = height;
        width = std::clamp(primary.width, 320, 7680) & ~1;
        height = std::clamp(primary.height, 240, 4320) & ~1;
        config::cap_stream_resolution(width, height);
        if (primary.scale >= 1.0 && primary.scale <= 2.0) {
          scale = primary.scale;
        }
        if (width != requested_w || height != requested_h) {
          BOOST_LOG(info) << "WebRTC: active session exists ("sv << primary.width << "x"sv << primary.height
                          << "), adopting active resolution instead of requested "sv
                          << requested_w << "x"sv << requested_h;
        }
      }
    }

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

    std::string scale_override_key = set_virtual_display_scale_override(launch_session->unique_id, scale);

    auto cleanup_scale_guard = util::fail_guard([&]() {
      clear_virtual_display_scale_override(scale_override_key);
    });

    // Configure libdatachannel PeerConnection and start async ICE gathering BEFORE
    // stream::prepare_host_session() so server ICE gathering overlaps with encoder probing
    // and macOS virtual display creation instead of running serially after them.
    // Sync libjuice DSCP/service-type tagging with runtime stream configuration before creating the PeerConnection.
    juice_set_dscp_tagging_enabled(config::stream.dscp_tagging ? 1 : 0);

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

    const std::uint8_t video_pt = static_cast<std::uint8_t>(
      selected_codec == video_codec_e::av1 ? video_info.av1_pt :
      selected_codec == video_codec_e::hevc ? video_info.h265_pt :
      video_info.h264_pt
    );
    const int rtx_pt_raw =
      selected_codec == video_codec_e::av1 ? video_info.av1_rtx_pt :
      selected_codec == video_codec_e::hevc ? video_info.h265_rtx_pt :
      video_info.h264_rtx_pt;
    const bool rtx_negotiated = (rtx_pt_raw >= 0);
    const std::uint8_t video_rtx_pt = rtx_negotiated ? static_cast<std::uint8_t>(rtx_pt_raw) : 0u;

    const bool has_opus = audio_info.present && audio_info.opus_pt >= 0;
    const bool enable_mic_track = has_opus &&
                                  req.enable_mic &&
                                  config::audio.stream_mic &&
                                  (audio_info.direction == media_direction_e::send_recv ||
                                   audio_info.direction == media_direction_e::send_only);

    try {
      pc = std::make_shared<rtc::PeerConnection>(rtc_cfg);

      auto video_desc = build_video_answer_description(
        video_info,
        video_answer_sdp_options_t {
          .codec = selected_codec,
          .width = width,
          .height = height,
          .fps = fps,
          .video_ssrc = video_ssrc,
          .video_rtx_ssrc = video_rtx_ssrc,
          .cname = video_cname,
          .msid = video_msid,
        }
      );

      if (!video_desc) {
        throw std::runtime_error("Missing video payload type for selected codec");
      }
      video_track = pc->addTrack(*video_desc);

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
    stream_cfg.monitor.videoFormat =
      (selected_codec == video_codec_e::av1) ? 2 :
      (selected_codec == video_codec_e::hevc ? 1 : 0);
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
    sink_cfg.video_codec = selected_codec;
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
    sink_cfg.mid_ext_id = video_info.mid_ext_id;
    sink_cfg.color_space_ext_id = video_info.color_space_ext_id;
    sink_cfg.full_range = req.full_range;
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
      if (g_sessions.size() >= kMaxConcurrentSessions) {
        resp.status_code = 429;
        resp.error = "Maximum concurrent WebRTC sessions reached";
        return resp;
      }
      g_sessions.emplace(session_id, managed);
    }
    cleanup_pc_guard.disable();
    cleanup_scale_guard.disable();

    const bool should_execute_app = (running_app_id() == 0 && resolved_appid > 0);
    {
      std::lock_guard slg {managed->startup_mutex};
      if (!managed->startup_cancelled.load(std::memory_order_acquire)) {
        managed->startup_thread = std::thread([managed, launch_session, resolved_appid, should_execute_app, remote_addr]() {
          platf::set_thread_name("webrtc::startup");
          if (managed->startup_cancelled.load(std::memory_order_acquire) || managed->sink->is_closed()) {
            return;
          }

          auto prep = prepare_host_session(launch_session, resolved_appid, should_execute_app);
          if (!prep.ok) {
            BOOST_LOG(error) << "WebRTC ["sv << managed->session_id
                             << "]: async host session preparation failed ("sv << prep.status_code
                             << "): "sv << prep.status_message;
            schedule_async_stop(managed->session_id);
            return;
          }

          if (managed->startup_cancelled.load(std::memory_order_acquire) || managed->sink->is_closed()) {
            release_pending_host_session(prep.pending_token, prep.configured_display, prep.launched_app);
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
            release_pending_host_session(prep.pending_token, prep.configured_display, prep.launched_app);
            BOOST_LOG(error) << "WebRTC ["sv << managed->session_id << "]: failed to start streaming session"sv;
            schedule_async_stop(managed->session_id);
            return;
          }

          managed->stream_started.store(true, std::memory_order_release);
          release_pending_host_session(prep.pending_token, false, false);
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
      .codec = (selected_codec == video_codec_e::av1) ? "av1" : (selected_codec == video_codec_e::hevc ? "hevc" : "h264"),
      .width = width,
      .height = height,
      .fps = fps,
      .scale = scale,
      .packetsize = packetsize,
      .force_relay = effective_force_relay,
      .audio_bitrate_kbps = audio_cfg.bitrate_kbps,
      .audio_packet_duration_ms = audio_cfg.packet_duration_ms,
      .audio_vbr = audio_cfg.vbr,
      .audio_silence_suppression = audio_cfg.silence_suppression,
    };

    BOOST_LOG(info) << "WebRTC ["sv << session_id << "]: session started codec="sv << resp.negotiated.codec
                    << " (pt="sv << static_cast<int>(video_pt)
                    << ", offered=["sv << video_info.offered_codecs << "], hevc_mode="sv << video::active_hevc_mode
                    << ", av1_mode="sv << video::active_av1_mode << ")"sv
                    << " "sv << width << 'x' << height << '@' << fps
                    << " bitrate="sv << bitrate_kbps << "Kbps (video="sv << stream_cfg.monitor.bitrate << "Kbps)"sv
                    << " audio="sv << audio_cfg.bitrate_kbps << "Kbps/"sv << audio_cfg.packet_duration_ms << "ms/"sv
                    << (audio_cfg.vbr ? "vbr"sv : "cbr"sv) << '/'
                    << (audio_cfg.silence_suppression ? "dtx"sv : "cont"sv)
                    << " range="sv << (req.full_range ? "full"sv : "limited"sv)
                    << " abr="sv << (req.enable_abr ? "on"sv : "off"sv)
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
    if (managed->host_prepared.exchange(false, std::memory_order_acq_rel)) {
      release_stopped_host_session();
    }
    clear_virtual_display_scale_override(managed->scale_override_key);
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
