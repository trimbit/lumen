/**
 * @file src/platform/macos/clipboard.mm
 * @brief Bidirectional macOS pasteboard bridge for Foundation Sunshine clients.
 */
#include "src/clipboard.h"

#include "src/logging.h"

#include <algorithm>
#import <AppKit/AppKit.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <thread>
#include <utility>

namespace clipboard {
  using namespace std::literals;

  namespace {
    constexpr auto poll_interval = std::chrono::milliseconds(500);
    constexpr std::size_t max_text_bytes = 1ULL * 1024 * 1024;
    constexpr std::uint8_t png_signature[] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};

    struct inbound_t {
      session_id_t sid;
      payload_t bytes;
    };

    struct state_t {
      std::mutex mutex;
      std::condition_variable wake;
      std::deque<inbound_t> inbound;
      std::thread worker;
      bool running = false;
      std::atomic_bool ready {false};
    } state;

    echo_cache_t echoes;
    compound_store_t compounds(
      max_compound_entries,
      max_compound_bytes,
      std::chrono::seconds(compound_ttl_seconds)
    );
    NSInteger last_change_count = -1;

    bool looks_like_png(const payload_t &bytes) {
      return bytes.size() >= sizeof(png_signature) &&
             std::equal(std::begin(png_signature), std::end(png_signature), bytes.begin());
    }

    bool valid_utf8_text(const payload_t &bytes) {
      if (bytes.empty() || bytes.size() > max_text_bytes || std::find(bytes.begin(), bytes.end(), 0) != bytes.end()) {
        return false;
      }
      NSString *text = [[NSString alloc] initWithBytes:bytes.data()
                                                length:bytes.size()
                                              encoding:NSUTF8StringEncoding];
      return text != nil;
    }

    NSData *to_data(const payload_t &bytes) {
      return [NSData dataWithBytes:bytes.data() length:bytes.size()];
    }

    bool write_pasteboard(const payload_t *text_bytes, const payload_t *png_bytes) {
      if (text_bytes && !valid_utf8_text(*text_bytes)) {
        return false;
      }
      if (png_bytes && (!looks_like_png(*png_bytes) || png_bytes->size() > max_blob_bytes)) {
        return false;
      }

      NSPasteboard *pasteboard = [NSPasteboard generalPasteboard];
      NSMutableArray<NSPasteboardType> *types = [NSMutableArray arrayWithCapacity:2];
      if (text_bytes) {
        [types addObject:NSPasteboardTypeString];
      }
      if (png_bytes) {
        [types addObject:NSPasteboardTypePNG];
      }
      if (types.count == 0) {
        return false;
      }

      [pasteboard declareTypes:types owner:nil];
      bool ok = true;
      if (text_bytes) {
        NSString *text = [[NSString alloc] initWithBytes:text_bytes->data()
                                                  length:text_bytes->size()
                                                encoding:NSUTF8StringEncoding];
        const bool text_ok = text != nil && [pasteboard setString:text forType:NSPasteboardTypeString];
        ok = text_ok;
        if (text_ok) {
          echoes.remember(kind_e::text, *text_bytes);
        }
      }
      if (png_bytes) {
        const bool png_ok = [pasteboard setData:to_data(*png_bytes) forType:NSPasteboardTypePNG];
        ok = png_ok && ok;
        if (png_ok) {
          echoes.remember(kind_e::png, *png_bytes);
        }
      }
      last_change_count = pasteboard.changeCount;
      return ok;
    }

    std::optional<payload_t> pasteboard_text(NSPasteboard *pasteboard) {
      NSString *text = [pasteboard stringForType:NSPasteboardTypeString];
      if (!text) {
        return std::nullopt;
      }
      NSData *data = [text dataUsingEncoding:NSUTF8StringEncoding allowLossyConversion:NO];
      if (!data || data.length == 0 || data.length > max_text_bytes) {
        return std::nullopt;
      }
      const auto *begin = static_cast<const std::uint8_t *>(data.bytes);
      return payload_t(begin, begin + data.length);
    }

    std::optional<payload_t> pasteboard_png(NSPasteboard *pasteboard) {
      NSData *data = [pasteboard dataForType:NSPasteboardTypePNG];
      if (!data) {
        NSData *tiff = [pasteboard dataForType:NSPasteboardTypeTIFF];
        if (tiff) {
          NSBitmapImageRep *bitmap = [NSBitmapImageRep imageRepWithData:tiff];
          data = [bitmap representationUsingType:NSBitmapImageFileTypePNG properties:@ {}];
        }
      }
      if (!data || data.length == 0 || data.length > max_blob_bytes) {
        return std::nullopt;
      }
      const auto *begin = static_cast<const std::uint8_t *>(data.bytes);
      payload_t bytes(begin, begin + data.length);
      if (!looks_like_png(bytes)) {
        return std::nullopt;
      }
      return bytes;
    }

    void publish_local_change() {
      NSPasteboard *pasteboard = [NSPasteboard generalPasteboard];
      if ([pasteboard availableTypeFromArray:@[NSPasteboardTypeFileURL]]) {
        return;
      }

      item_t item {
        pasteboard_text(pasteboard),
        pasteboard_png(pasteboard),
      };
      if (!item.text && !item.png) {
        return;
      }
      if (!echoes.suppress(item)) {
        return;
      }

      std::uint32_t token = 0;
      if (item.text && item.png) {
        arc4random_buf(&token, sizeof(token));
        if (token == 0) {
          token = 1;
        }
      }

      auto frames = encode_item_frames(std::move(item), token);
      if (frames.empty()) {
        BOOST_LOG(warning) << "Clipboard item could not be encoded"sv;
        return;
      }
      for (auto &frame : frames) {
        bridge_t::instance().enqueue_outbound(broadcast_session, std::move(frame));
      }
    }

    void apply_resolved(session_id_t sid, kind_e kind, std::uint32_t token, payload_t bytes) {
      if (kind != kind_e::text && kind != kind_e::png) {
        return;
      }
      if (token == 0) {
        if (kind == kind_e::text) {
          write_pasteboard(&bytes, nullptr);
        } else {
          write_pasteboard(nullptr, &bytes);
        }
        return;
      }

      auto result = compounds.add(sid, token, kind, std::move(bytes));
      if (!result.accepted) {
        BOOST_LOG(warning) << "Clipboard compound item rejected for session "sv << sid;
      } else if (result.complete) {
        write_pasteboard(&*result.item.text, &*result.item.png);
      }
    }

    void apply_inbound(const inbound_t &inbound) {
      std::string_view raw(reinterpret_cast<const char *>(inbound.bytes.data()), inbound.bytes.size());
      auto frame = decode_frame(raw);
      if (!frame) {
        BOOST_LOG(warning) << "Discarding malformed clipboard frame"sv;
        return;
      }
      if (frame->kind == kind_e::file_offer) {
        return;
      }
      if (frame->kind != kind_e::ref) {
        apply_resolved(inbound.sid, frame->kind, frame->token, std::move(frame->payload));
        return;
      }

      try {
        auto meta = nlohmann::json::parse(frame->payload);
        const auto id = meta.at("id").get<std::string>();
        const auto mime = meta.at("mime").get<std::string>();
        const auto declared_size = meta.at("size").get<std::size_t>();
        if (id.empty() || id.size() > 128 || declared_size > max_blob_bytes) {
          return;
        }
        auto blob = get_blob(id);
        if (!blob.found || blob.bytes.size() != declared_size) {
          return;
        }
        if (mime.rfind("text/", 0) == 0) {
          apply_resolved(inbound.sid, kind_e::text, frame->token, std::move(blob.bytes));
        } else if (mime == "image/png") {
          apply_resolved(inbound.sid, kind_e::png, frame->token, std::move(blob.bytes));
        }
      } catch (const std::exception &e) {
        BOOST_LOG(warning) << "Discarding malformed clipboard reference: "sv << e.what();
      }
    }

    void worker_main() {
      @autoreleasepool {
        last_change_count = [NSPasteboard generalPasteboard].changeCount;
        state.ready.store(true, std::memory_order_release);
        BOOST_LOG(info) << "macOS clipboard sync started (Foundation protocol, text + PNG)"sv;
      }

      for (;;) {
        std::deque<inbound_t> inbound;
        {
          std::unique_lock lock(state.mutex);
          state.wake.wait_for(lock, poll_interval, [] {
            return !state.running || !state.inbound.empty();
          });
          if (!state.running) {
            break;
          }
          inbound.swap(state.inbound);
        }

        @autoreleasepool {
          NSPasteboard *pasteboard = [NSPasteboard generalPasteboard];
          if (pasteboard.changeCount != last_change_count) {
            last_change_count = pasteboard.changeCount;
            publish_local_change();
          }
          for (const auto &message : inbound) {
            apply_inbound(message);
          }
          compounds.sweep_expired();
        }
      }
      state.ready.store(false, std::memory_order_release);
    }
  }  // namespace

  void
    start() {
    std::lock_guard lock(state.mutex);
    if (state.running) {
      return;
    }
    state.running = true;
    state.ready.store(true, std::memory_order_release);
    bridge_t::instance().set_inbound_sink([](session_id_t sid, payload_t bytes) {
      {
        std::lock_guard lock(state.mutex);
        if (!state.running) {
          return;
        }
        state.inbound.push_back({sid, std::move(bytes)});
      }
      state.wake.notify_one();
    });
    bridge_t::instance().set_session_stop_sink([](session_id_t sid) {
      compounds.erase_session(sid);
    });
    state.worker = std::thread(worker_main);
  }

  void
    stop() {
    bridge_t::instance().set_inbound_sink({});
    bridge_t::instance().set_session_stop_sink({});
    {
      std::lock_guard lock(state.mutex);
      if (!state.running) {
        return;
      }
      state.running = false;
      state.inbound.clear();
    }
    state.wake.notify_one();
    if (state.worker.joinable()) {
      state.worker.join();
    }
    compounds.clear();
  }

  bool
    available() {
    return state.ready.load(std::memory_order_acquire);
  }
}  // namespace clipboard
