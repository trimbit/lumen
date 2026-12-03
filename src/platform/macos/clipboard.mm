/**
 * @file src/platform/macos/clipboard.mm
 * @brief Bidirectional macOS pasteboard bridge for Foundation Sunshine clients.
 */
#include "src/clipboard.h"
#include "src/clipboard_file_offer.h"
#include "src/clipboard_file_pull.h"
#include "src/logging.h"

#include <algorithm>
#import <AppKit/AppKit.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace clipboard {
  using namespace std::literals;

  namespace {
    constexpr auto poll_interval = std::chrono::milliseconds(500);
    constexpr auto file_echo_ttl = std::chrono::seconds(5);
    constexpr std::size_t max_text_bytes = 1ULL * 1024 * 1024;
    constexpr std::uint8_t png_signature[] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};

    struct inbound_t {
      session_id_t sid;
      payload_t bytes;
    };

    struct stager_job_t {
      session_id_t sid = 0;
      clipboard_file_pull::inbound_offer_t offer;
      std::uint64_t generation = 0;
    };

    struct state_t {
      std::mutex mutex;
      std::condition_variable wake;
      std::deque<inbound_t> inbound;
      std::deque<std::vector<std::string>> staged_files;
      std::thread worker;
      bool running = false;
      std::atomic_bool ready {false};

      std::mutex stager_mutex;
      std::condition_variable stager_wake;
      std::optional<stager_job_t> pending_job;
      std::uint64_t latest_generation = 0;
      std::atomic_bool stager_cancel {false};
      bool stager_running = false;
      std::thread stager;
    } state;

    echo_cache_t echoes;
    compound_store_t compounds(
      max_compound_entries,
      max_compound_bytes,
      std::chrono::seconds(compound_ttl_seconds)
    );
    NSInteger last_change_count = -1;

    struct file_echo_entry_t {
      std::vector<std::string> normalized_paths;
      std::chrono::steady_clock::time_point expires;
    };
    std::deque<file_echo_entry_t> file_echoes;

    std::vector<std::string> normalize_path_set(const std::vector<std::string> &paths) {
      std::vector<std::string> out;
      out.reserve(paths.size());
      for (const auto &p : paths) {
        std::error_code ec;
        const auto canonical = std::filesystem::weakly_canonical(std::filesystem::path(p), ec);
        if (!ec && !canonical.empty()) {
          const auto u8 = canonical.u8string();
          out.emplace_back(reinterpret_cast<const char *>(u8.data()), u8.size());
        } else {
          out.push_back(p);
        }
      }
      std::sort(out.begin(), out.end());
      return out;
    }

    void remember_file_echo(const std::vector<std::string> &paths) {
      const auto now = std::chrono::steady_clock::now();
      std::erase_if(file_echoes, [now](const auto &entry) {
        return entry.expires <= now;
      });
      if (file_echoes.size() >= 16) {
        file_echoes.pop_front();
      }
      file_echoes.push_back({normalize_path_set(paths), now + file_echo_ttl});
    }

    bool suppress_file_echo(const std::vector<std::string> &paths) {
      const auto now = std::chrono::steady_clock::now();
      std::erase_if(file_echoes, [now](const auto &entry) {
        return entry.expires <= now;
      });
      const auto normalized = normalize_path_set(paths);
      const auto it = std::find_if(file_echoes.begin(), file_echoes.end(), [&](const auto &entry) {
        return entry.normalized_paths == normalized;
      });
      if (it != file_echoes.end()) {
        file_echoes.erase(it);
        return true;
      }
      return false;
    }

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

    bool write_file_urls_to_pasteboard(const std::vector<std::string> &paths) {
      if (paths.empty()) {
        return false;
      }
      NSMutableArray<NSURL *> *urls = [NSMutableArray arrayWithCapacity:paths.size()];
      for (const auto &p : paths) {
        NSString *ns_path = [NSString stringWithUTF8String:p.c_str()];
        if (!ns_path) {
          return false;
        }
        NSURL *url = [NSURL fileURLWithPath:ns_path];
        if (!url) {
          return false;
        }
        [urls addObject:url];
      }
      NSPasteboard *pasteboard = [NSPasteboard generalPasteboard];
      [pasteboard clearContents];
      if (![pasteboard writeObjects:urls]) {
        last_change_count = pasteboard.changeCount;
        return false;
      }
      remember_file_echo(paths);
      last_change_count = pasteboard.changeCount;
      return true;
    }

    std::optional<std::vector<std::string>> extract_pasteboard_file_paths(NSPasteboard *pasteboard) {
      if (!pasteboard || ![pasteboard availableTypeFromArray:@[NSPasteboardTypeFileURL]]) {
        return std::nullopt;
      }
      NSArray<NSURL *> *urls = [pasteboard readObjectsForClasses:@[[NSURL class]]
                                                       options:@{NSPasteboardURLReadingFileURLsOnlyKey: @YES}];
      std::vector<std::string> paths;
      if (urls) {
        paths.reserve(urls.count);
        for (NSURL *url in urls) {
          if (!url.isFileURL) {
            continue;
          }
          // Finder may place file:///.file/id=... reference URLs on NSPasteboard; resolve to POSIX path.
          NSURL *resolved = url.filePathURL ?: url;
          NSString *ns_path = resolved.path;
          if (!ns_path || ns_path.length == 0) {
            continue;
          }
          const char *utf8 = ns_path.UTF8String;
          if (utf8 && *utf8 != '\0') {
            paths.emplace_back(utf8);
          }
        }
      }
      return paths;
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
      if (auto file_paths = extract_pasteboard_file_paths(pasteboard)) {
        if (file_paths->empty() || suppress_file_echo(*file_paths)) {
          return;
        }
        if (bridge_t::instance().session_count() == 0) {
          return;
        }
        std::vector<std::uint8_t> frame;
        const auto reg = clipboard_file_offer::build_clipboard_offer_frame(*file_paths, frame, "clipboard");
        if (!reg.offer || frame.empty()) {
          BOOST_LOG(warning) << "Clipboard file offer skipped: "sv << reg.error
                             << (reg.detail.empty() ? ""s : " ("s + reg.detail + ")"s);
          return;
        }
        bridge_t::instance().enqueue_outbound(broadcast_session, std::move(frame));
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

    void stager_main() {
      const auto staging_root = clipboard_file_pull::default_staging_root();
      for (;;) {
        stager_job_t job;
        {
          std::unique_lock lock(state.stager_mutex);
          state.stager_wake.wait(lock, [] {
            return !state.stager_running || state.pending_job.has_value();
          });
          if (!state.stager_running) {
            break;
          }
          job = std::move(*state.pending_job);
          state.pending_job.reset();
          state.stager_cancel.store(false, std::memory_order_release);
        }

        const auto staged = clipboard_file_pull::stage_inbound_offer(
          job.sid,
          job.offer,
          staging_root,
          &state.stager_cancel
        );
        if (!staged.ok || staged.top_level_paths.empty()) {
          if (staged.error != "cancelled") {
            BOOST_LOG(warning) << "Inbound clipboard file offer failed ("sv << staged.error << ")"sv;
          }
          continue;
        }

        {
          std::lock_guard lock(state.stager_mutex);
          if (!state.stager_running || job.generation != state.latest_generation) {
            continue;
          }
        }
        {
          std::lock_guard lock(state.mutex);
          if (!state.running) {
            continue;
          }
          state.staged_files.push_back(staged.top_level_paths);
        }
        state.wake.notify_one();
      }
    }

    void enqueue_inbound_file_offer(session_id_t sid, const payload_t &payload) {
      const std::string_view json_view(reinterpret_cast<const char *>(payload.data()), payload.size());
      const auto parsed = clipboard_file_pull::parse_inbound_offer(json_view);
      if (!parsed.offer) {
        BOOST_LOG(warning) << "Discarding invalid inbound clipboard file offer ("sv << parsed.error << ")"sv;
        return;
      }

      {
        std::lock_guard lock(state.stager_mutex);
        if (!state.stager_running) {
          return;
        }
        state.pending_job = stager_job_t {sid, *parsed.offer, ++state.latest_generation};
        state.stager_cancel.store(true, std::memory_order_release);
      }
      state.stager_wake.notify_one();
    }

    void apply_inbound(const inbound_t &inbound) {
      std::string_view raw(reinterpret_cast<const char *>(inbound.bytes.data()), inbound.bytes.size());
      auto frame = decode_frame(raw);
      if (!frame) {
        BOOST_LOG(warning) << "Discarding malformed clipboard frame"sv;
        return;
      }
      if (frame->kind == kind_e::file_offer) {
        enqueue_inbound_file_offer(inbound.sid, frame->payload);
        return;
      }
      if (frame->kind == kind_e::file_pull) {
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
        BOOST_LOG(info) << "macOS clipboard sync started (Foundation protocol, text + PNG + files)"sv;
      }

      for (;;) {
        std::deque<inbound_t> inbound;
        std::deque<std::vector<std::string>> staged_files;
        {
          std::unique_lock lock(state.mutex);
          state.wake.wait_for(lock, poll_interval, [] {
            return !state.running || !state.inbound.empty() || !state.staged_files.empty();
          });
          if (!state.running) {
            break;
          }
          inbound.swap(state.inbound);
          staged_files.swap(state.staged_files);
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
          for (const auto &paths : staged_files) {
            write_file_urls_to_pasteboard(paths);
          }
          compounds.sweep_expired();
        }
      }
      state.ready.store(false, std::memory_order_release);
    }
  }  // namespace

  void start() {
    {
      std::lock_guard stager_lock(state.stager_mutex);
      if (!state.stager_running) {
        state.stager_running = true;
        state.stager_cancel.store(false, std::memory_order_release);
        state.stager = std::thread(stager_main);
      }
    }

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
      clipboard_file_pull::session_stopped(sid);
    });
    state.worker = std::thread(worker_main);
  }

  void stop() {
    bridge_t::instance().set_inbound_sink({});
    bridge_t::instance().set_session_stop_sink({});
    {
      std::lock_guard stager_lock(state.stager_mutex);
      state.stager_running = false;
      state.pending_job.reset();
      state.stager_cancel.store(true, std::memory_order_release);
    }
    state.stager_wake.notify_all();
    clipboard_file_pull::clear();

    {
      std::lock_guard lock(state.mutex);
      if (state.running) {
        state.running = false;
        state.inbound.clear();
        state.staged_files.clear();
      }
    }
    state.wake.notify_one();
    if (state.worker.joinable()) {
      state.worker.join();
    }
    if (state.stager.joinable()) {
      state.stager.join();
    }
    clipboard_file_pull::clear();
    compounds.clear();
    file_echoes.clear();
    clipboard_file_offer::clear();
  }

  bool available() {
    return state.ready.load(std::memory_order_acquire);
  }
}  // namespace clipboard

#if defined(__APPLE__) && defined(SUNSHINE_TESTS)
namespace clipboard_file_offer {
  std::optional<std::vector<std::string>> test_extract_pasteboard_file_paths(
    const std::vector<std::string> &paths,
    bool use_file_reference_urls
  ) {
    @autoreleasepool {
      NSPasteboard *pb = [NSPasteboard pasteboardWithUniqueName];
      if (!pb) {
        return std::nullopt;
      }
      NSMutableArray<NSURL *> *urls = [NSMutableArray arrayWithCapacity:paths.size()];
      for (const auto &p : paths) {
        NSString *ns_path = [NSString stringWithUTF8String:p.c_str()];
        if (!ns_path) {
          [pb releaseGlobally];
          return std::nullopt;
        }
        NSURL *url = [NSURL fileURLWithPath:ns_path];
        if (use_file_reference_urls) {
          NSURL *ref = [url fileReferenceURL];
          if (ref) {
            url = ref;
          }
        }
        if (url) {
          [urls addObject:url];
        }
      }
      [pb clearContents];
      if (![pb writeObjects:urls]) {
        [pb releaseGlobally];
        return std::nullopt;
      }
      auto extracted = clipboard::extract_pasteboard_file_paths(pb);
      [pb releaseGlobally];
      return extracted;
    }
  }
}  // namespace clipboard_file_offer
#endif
