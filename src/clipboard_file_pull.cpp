/**
 * @file src/clipboard_file_pull.cpp
 * @brief Chunked pull relay and staging for inbound client clipboard file offers (kind 4 / kind 5).
 */
#include "clipboard_file_pull.h"

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <condition_variable>
#include <limits>
#include <mutex>
#include <set>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <utility>

#include <nlohmann/json.hpp>

#include "clipboard.h"
#include "clipboard_file_offer.h"
#include "config.h"
#include "crypto.h"
#include "logging.h"

#ifndef _WIN32
  #include <cerrno>
  #include <fcntl.h>
  #include <sys/stat.h>
  #include <unistd.h>
#else
  #include <fstream>
#endif

using namespace std::literals;
namespace fs = std::filesystem;

namespace stream::session {
  std::optional<std::string> session_client_uuid(std::uint64_t launch_session_id);
}  // namespace stream::session

namespace clipboard_file_pull {
  namespace {
    using clock_t = std::chrono::steady_clock;

    struct pending_t {
      chunk_callback_t on_complete;
      std::uint64_t sid = 0;
      std::string client_uuid;
      std::uint64_t length = 0;
      clock_t::time_point deadline;
    };

    std::mutex g_mu;
    std::unordered_map<std::string, pending_t> g_pending;
    hooks_t g_hooks;

    std::optional<std::string> real_session_client(std::uint64_t sid) {
      return stream::session::session_client_uuid(sid);
    }

    void real_send(std::uint64_t sid, std::vector<std::uint8_t> payload) {
      clipboard::bridge_t::instance().enqueue_outbound(sid, std::move(payload));
    }

    /// Caller holds g_mu.
    hooks_t hooks_locked() {
      hooks_t out = g_hooks;
      if (!out.session_client) {
        out.session_client = real_session_client;
      }
      if (!out.send) {
        out.send = real_send;
      }
      return out;
    }

    std::string make_ticket() {
      const auto random = crypto::rand(16);
      if (random.size() != 16) {
        throw std::runtime_error("clipboard_file_pull: CSPRNG failed");
      }
      static constexpr char kHex[] = "0123456789abcdef";
      std::string out;
      out.reserve(32);
      for (const auto byte : random) {
        const auto b = static_cast<std::uint8_t>(byte);
        out += kHex[b >> 4];
        out += kHex[b & 0xF];
      }
      return out;
    }

    class reaper_t {
    public:
      reaper_t():
          thread_([this]() {
            run();
          }) {}

      ~reaper_t() {
        {
          std::lock_guard lk(mu_);
          stop_ = true;
        }
        cv_.notify_all();
        if (thread_.joinable()) {
          thread_.join();
        }
      }

      void wake() {
        cv_.notify_all();
      }

    private:
      void run() {
        std::unique_lock lk(mu_);
        while (!stop_) {
          cv_.wait_for(lk, 500ms);
          if (stop_) {
            break;
          }
          lk.unlock();
          expire(clock_t::now());
          lk.lock();
        }
      }

      static void expire(clock_t::time_point now) {
        std::vector<pending_t> expired;
        {
          std::lock_guard lk(g_mu);
          if (!g_hooks.reap) {
            return;
          }
          for (auto it = g_pending.begin(); it != g_pending.end();) {
            if (it->second.deadline <= now) {
              expired.push_back(std::move(it->second));
              it = g_pending.erase(it);
            } else {
              ++it;
            }
          }
        }
        for (auto &p : expired) {
          BOOST_LOG(warning) << "Clipboard file transfer: chunk request timed out"sv;
          if (p.on_complete) {
            p.on_complete({false, 504, "timeout", {}});
          }
        }
      }

      std::mutex mu_;
      std::condition_variable cv_;
      bool stop_ = false;
      std::thread thread_;
    };

    void ensure_reaper() {
      static reaper_t reaper;
      reaper.wake();
    }

    std::string fold_ascii(std::string s) {
      std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
      });
      return s;
    }

    bool write_all_fd(
#ifndef _WIN32
      int fd,
#else
      std::ofstream &out,
#endif
      const char *data,
      std::size_t len
    ) {
#ifndef _WIN32
      std::size_t written = 0;
      while (written < len) {
        const ssize_t n = ::write(fd, data + written, len - written);
        if (n < 0) {
          if (errno == EINTR) {
            continue;
          }
          return false;
        }
        written += static_cast<std::size_t>(n);
      }
      return true;
#else
      out.write(data, static_cast<std::streamsize>(len));
      return static_cast<bool>(out);
#endif
    }

    std::string utf8_string(const fs::path &p) {
      const auto u8 = p.u8string();
      return std::string(reinterpret_cast<const char *>(u8.data()), u8.size());
    }
  }  // namespace

  void set_hooks(hooks_t hooks) {
    std::lock_guard lk(g_mu);
    g_hooks = std::move(hooks);
  }

  void clear() {
    std::unordered_map<std::string, pending_t> pending;
    {
      std::lock_guard lk(g_mu);
      pending.swap(g_pending);
    }
    for (auto &[ticket, p] : pending) {
      (void) ticket;
      if (p.on_complete) {
        p.on_complete({false, 503, "cancelled", {}});
      }
    }
  }

  void session_stopped(std::uint64_t sid) {
    std::vector<pending_t> ended;
    {
      std::lock_guard lk(g_mu);
      for (auto it = g_pending.begin(); it != g_pending.end();) {
        if (it->second.sid == sid) {
          ended.push_back(std::move(it->second));
          it = g_pending.erase(it);
        } else {
          ++it;
        }
      }
    }
    if (!ended.empty()) {
      BOOST_LOG(info) << "Clipboard file transfer: session "sv << sid
                      << " ended with "sv << ended.size() << " chunk request(s) waiting"sv;
    }
    for (auto &p : ended) {
      if (p.on_complete) {
        p.on_complete({false, 410, "no_session", {}});
      }
    }
  }

  std::size_t pending_count() {
    std::lock_guard lk(g_mu);
    return g_pending.size();
  }

  std::chrono::milliseconds chunk_deadline(std::uint64_t length, std::chrono::milliseconds base) {
    return base + std::chrono::milliseconds((length * 1000 + kMinUploadBytesPerSecond - 1) / kMinUploadBytesPerSecond);
  }

  std::vector<std::uint8_t> make_pull_frame(
    std::string_view ticket,
    std::string_view id,
    std::uint32_t index,
    std::uint64_t offset,
    std::uint64_t length
  ) {
    const auto json = nlohmann::json {
      {"ticket", ticket},
      {"id", id},
      {"index", index},
      {"offset", offset},
      {"length", length},
    }
                        .dump();
    std::vector<std::uint8_t> frame;
    frame.reserve(10 + json.size());
    frame.push_back(1);
    frame.push_back(kKindPull);
    for (int i = 0; i < 4; ++i) {
      frame.push_back(0);
    }
    const auto size = static_cast<std::uint32_t>(json.size());
    for (int i = 0; i < 4; ++i) {
      frame.push_back(static_cast<std::uint8_t>(size >> (8 * i)));
    }
    frame.insert(frame.end(), json.begin(), json.end());
    return frame;
  }

  std::string request_chunk(
    std::uint64_t sid,
    std::string_view offer_id,
    std::uint32_t index,
    std::uint64_t offset,
    std::uint64_t length,
    chunk_callback_t on_complete
  ) {
    if (!on_complete) {
      return {};
    }
    if (!config::input.clipboard_sync) {
      on_complete({false, 403, "clipboard_sync_disabled", {}});
      return {};
    }
    if (!clipboard_file_offer::is_valid_id(offer_id) || length == 0 || length > kMaxChunk) {
      on_complete({false, 400, "bad_request", {}});
      return {};
    }

    hooks_t hooks;
    {
      std::lock_guard lk(g_mu);
      hooks = hooks_locked();
    }
    const auto client = hooks.session_client(sid);
    if (!client) {
      on_complete({false, 410, "no_session", {}});
      return {};
    }

    std::string ticket;
    bool busy = false;
    {
      std::lock_guard lk(g_mu);
      if (g_pending.size() >= kMaxPending) {
        busy = true;
      } else {
        ticket = make_ticket();
        const auto timeout = hooks.chunk_timeout.count() > 0 ?
                               chunk_deadline(length, hooks.chunk_timeout) :
                               chunk_deadline(length);
        g_pending.emplace(ticket, pending_t {on_complete, sid, *client, length, clock_t::now() + timeout});
      }
    }
    if (busy) {
      on_complete({false, 503, "busy", {}});
      return {};
    }
    ensure_reaper();

    if (hooks.session_client(sid) != client) {
      chunk_callback_t cancelled;
      {
        std::lock_guard lk(g_mu);
        if (const auto it = g_pending.find(ticket); it != g_pending.end()) {
          cancelled = std::move(it->second.on_complete);
          g_pending.erase(it);
        }
      }
      if (cancelled) {
        cancelled({false, 410, "no_session", {}});
      }
      return {};
    }

    hooks.send(sid, make_pull_frame(ticket, offer_id, index, offset, length));
    return ticket;
  }

  bool cancel_ticket(std::string_view ticket) {
    if (ticket.empty()) {
      return false;
    }
    std::lock_guard lk(g_mu);
    return g_pending.erase(std::string(ticket)) > 0;
  }

  chunk_result_t pull_chunk_sync(
    std::uint64_t sid,
    std::string_view offer_id,
    std::uint32_t index,
    std::uint64_t offset,
    std::uint64_t length,
    const std::atomic_bool *cancel
  ) {
    struct wait_state_t {
      std::mutex mu;
      std::condition_variable cv;
      bool done = false;
      chunk_result_t result;
    };
    auto waiter = std::make_shared<wait_state_t>();

    const std::string ticket = request_chunk(sid, offer_id, index, offset, length, [waiter](chunk_result_t res) {
      {
        std::lock_guard lk(waiter->mu);
        waiter->result = std::move(res);
        waiter->done = true;
      }
      waiter->cv.notify_all();
    });

    std::unique_lock lk(waiter->mu);
    while (!waiter->done) {
      if (cancel && cancel->load(std::memory_order_acquire)) {
        lk.unlock();
        cancel_ticket(ticket);
        return {false, 503, "cancelled", {}};
      }
      waiter->cv.wait_for(lk, 100ms);
    }
    return std::move(waiter->result);
  }

  http_reply_t handle_chunk_request(
    std::string_view client_uuid,
    std::string_view ticket,
    std::optional<std::string_view> error_header,
    std::string body
  ) {
    pending_t pending;
    {
      std::lock_guard lk(g_mu);
      const auto it = g_pending.find(std::string(ticket));
      if (it == g_pending.end() || it->second.client_uuid != client_uuid) {
        return {404, "404 Not Found", "{\"error\":\"not_found\"}", true};
      }
      pending = std::move(it->second);
      g_pending.erase(it);
    }

    if (pending.deadline <= clock_t::now()) {
      if (pending.on_complete) {
        pending.on_complete({false, 504, "timeout", {}});
      }
      return {410, "410 Gone", "{\"error\":\"expired\"}", true};
    }

    if (!config::input.clipboard_sync) {
      if (pending.on_complete) {
        pending.on_complete({false, 503, "clipboard_sync_disabled", {}});
      }
      return {403, "403 Forbidden", "{\"error\":\"clipboard_sync_disabled\"}", true};
    }

    if (error_header) {
      std::string word(*error_header, 0, std::min<std::size_t>(error_header->size(), 32));
      for (auto &c : word) {
        if (!((c >= 'a' && c <= 'z') || c == '_')) {
          c = '_';
        }
      }
      if (pending.on_complete) {
        pending.on_complete({false, 502, word.empty() ? "client_error" : word, {}});
      }
      return {204, "204 No Content", {}, false};
    }

    if (body.size() > pending.length) {
      if (pending.on_complete) {
        pending.on_complete({false, 502, "too_long", {}});
      }
      return {413, "413 Payload Too Large", "{\"error\":\"too_long\"}", true};
    }

    if (pending.on_complete) {
      pending.on_complete({true, 200, {}, std::move(body)});
    }
    return {204, "204 No Content", {}, false};
  }

  inbound_parse_result_t parse_inbound_offer(
    std::string_view payload,
    std::size_t max_entries,
    std::uint64_t max_total_bytes
  ) {
    inbound_parse_result_t result;
    try {
      const auto json = nlohmann::json::parse(payload);
      if (!json.is_object()) {
        result.error = "bad_json";
        return result;
      }

      const auto id_it = json.find("id");
      const auto files_it = json.find("files");
      if (id_it == json.end() || !id_it->is_string() ||
          files_it == json.end() || !files_it->is_array() ||
          files_it->empty() || files_it->size() > max_entries) {
        result.error = "bad_offer";
        return result;
      }

      const auto id = id_it->get<std::string>();
      if (!clipboard_file_offer::is_valid_id(id)) {
        result.error = "bad_id";
        return result;
      }

      inbound_offer_t offer;
      offer.id = id;
      offer.entries.reserve(files_it->size());

      std::set<std::string> seen_paths;
      std::set<std::string> file_paths;
      std::set<std::string> dir_paths;

      for (const auto &raw_entry : *files_it) {
        if (!raw_entry.is_object()) {
          result.error = "bad_entry";
          return result;
        }
        const auto path_it = raw_entry.find("path");
        if (path_it == raw_entry.end() || !path_it->is_string()) {
          result.error = "bad_path";
          return result;
        }
        const auto path = path_it->get<std::string>();
        auto segments = clipboard_file_offer::validate_inbound_relative_path(path);
        if (!segments) {
          result.error = "unsafe_path";
          return result;
        }

        const bool dir = raw_entry.value("dir", false);
        std::uint64_t size = 0;
        if (!dir) {
          if (const auto size_it = raw_entry.find("size"); size_it != raw_entry.end()) {
            if (!size_it->is_number_unsigned() && (!size_it->is_number_integer() || size_it->get<std::int64_t>() < 0)) {
              result.error = "bad_size";
              return result;
            }
            size = size_it->get<std::uint64_t>();
          }
          if (size > max_total_bytes || offer.total_size > max_total_bytes - size) {
            result.error = "too_large";
            return result;
          }
        }

        const auto folded = fold_ascii(path);
        if (!seen_paths.insert(folded).second) {
          result.error = "duplicate_path";
          return result;
        }

        // Prevent a file and a descendant path under the same prefix from colliding.
        std::string prefix;
        for (std::size_t i = 0; i + 1 < segments->size(); ++i) {
          if (!prefix.empty()) {
            prefix += '/';
          }
          prefix += fold_ascii((*segments)[i]);
          if (file_paths.contains(prefix)) {
            result.error = "path_conflict";
            return result;
          }
          dir_paths.insert(prefix);
        }
        if (dir) {
          if (file_paths.contains(folded)) {
            result.error = "path_conflict";
            return result;
          }
          dir_paths.insert(folded);
        } else {
          if (dir_paths.contains(folded)) {
            result.error = "path_conflict";
            return result;
          }
          file_paths.insert(folded);
        }

        inbound_entry_t entry;
        entry.path = path;
        entry.size = size;
        entry.dir = dir;
        entry.mtime = raw_entry.value("mtime", std::int64_t {0});
        entry.segments = std::move(*segments);
        offer.total_size += size;
        offer.entries.push_back(std::move(entry));
      }

      result.offer = std::move(offer);
      return result;
    } catch (const std::exception &) {
      result.error = "bad_json";
      return result;
    }
  }

  fs::path default_staging_root() {
    std::error_code ec;
    auto base = fs::temp_directory_path(ec);
    if (ec || base.empty()) {
      base = "/tmp";
    }
#ifndef _WIN32
    return base / ("lumen-clipboard-" + std::to_string(static_cast<unsigned long>(::geteuid())));
#else
    return base / "lumen-clipboard";
#endif
  }

  namespace {
    bool is_staging_root_safe(const fs::path &staging_root, bool require_exists) {
#ifndef _WIN32
      struct stat st {};
      if (::lstat(staging_root.c_str(), &st) != 0) {
        return !require_exists && errno == ENOENT;
      }
      if (!S_ISDIR(st.st_mode)) {
        return false;
      }
      if (st.st_uid != ::geteuid()) {
        return false;
      }
      return true;
#else
      std::error_code ec;
      const auto status = fs::symlink_status(staging_root, ec);
      if (ec) {
        return !require_exists && !fs::exists(staging_root, ec);
      }
      if (!fs::exists(status)) {
        return !require_exists;
      }
      return fs::is_directory(status) && !fs::is_symlink(status);
#endif
    }
  }  // namespace

  void sweep_staged_offers(const fs::path &staging_root, std::chrono::seconds ttl, std::size_t max_keep) {
    if (!is_staging_root_safe(staging_root, true)) {
      return;
    }
    std::error_code ec;
    const auto now = fs::file_time_type::clock::now();
    std::vector<std::pair<fs::file_time_type, fs::path>> valid_dirs;
    for (const auto &entry : fs::directory_iterator(staging_root, ec)) {
      if (ec) {
        break;
      }
      const auto name = utf8_string(entry.path().filename());
      if (!clipboard_file_offer::is_valid_id(name)) {
        continue;
      }
      std::error_code item_ec;
      const auto mtime = entry.last_write_time(item_ec);
      if (!item_ec && now - mtime > ttl) {
        fs::remove_all(entry.path(), item_ec);
        continue;
      }
      valid_dirs.emplace_back(item_ec ? fs::file_time_type {} : mtime, entry.path());
    }
    if (valid_dirs.size() > max_keep) {
      std::sort(valid_dirs.begin(), valid_dirs.end(), [](const auto &lhs, const auto &rhs) {
        return lhs.first < rhs.first;
      });
      const std::size_t to_remove = valid_dirs.size() - max_keep;
      for (std::size_t i = 0; i < to_remove; ++i) {
        std::error_code rm_ec;
        fs::remove_all(valid_dirs[i].second, rm_ec);
      }
    }
  }

  stage_result_t stage_inbound_offer(
    std::uint64_t sid,
    const inbound_offer_t &offer,
    const fs::path &staging_root,
    const std::atomic_bool *cancel
  ) {
    stage_result_t result;
    if (!clipboard_file_offer::is_valid_id(offer.id) || offer.entries.empty()) {
      result.error = "bad_offer";
      return result;
    }

    if (!is_staging_root_safe(staging_root, false)) {
      result.error = "staging_root_unsafe";
      return result;
    }
    std::error_code ec;
    fs::create_directories(staging_root, ec);
    if (ec) {
      result.error = "staging_root_failed";
      return result;
    }
    if (!is_staging_root_safe(staging_root, true)) {
      result.error = "staging_root_unsafe";
      return result;
    }
    fs::permissions(staging_root, fs::perms::owner_all, fs::perm_options::replace, ec);
    sweep_staged_offers(staging_root);

    const fs::path offer_dir = staging_root / offer.id;
    fs::remove_all(offer_dir, ec);
    ec.clear();
    if (!fs::create_directories(offer_dir, ec) || ec) {
      result.error = "offer_dir_failed";
      return result;
    }
    fs::permissions(offer_dir, fs::perms::owner_all, fs::perm_options::replace, ec);

    auto cleanup_on_fail = [&](std::string err) {
      std::error_code rm_ec;
      fs::remove_all(offer_dir, rm_ec);
      result.ok = false;
      result.error = std::move(err);
      return result;
    };

    std::set<std::string> seen_tops;
    std::vector<std::string> top_paths;

    for (std::size_t idx = 0; idx < offer.entries.size(); ++idx) {
      if (cancel && cancel->load(std::memory_order_acquire)) {
        return cleanup_on_fail("cancelled");
      }
      const auto &entry = offer.entries[idx];
      if (entry.segments.empty()) {
        return cleanup_on_fail("bad_path");
      }
      if (seen_tops.insert(fold_ascii(entry.segments.front())).second) {
        top_paths.push_back(utf8_string(offer_dir / fs::path(std::u8string(reinterpret_cast<const char8_t *>(entry.segments.front().data()), entry.segments.front().size()))));
      }

      fs::path target = offer_dir;
      for (const auto &seg : entry.segments) {
        target /= fs::path(std::u8string(reinterpret_cast<const char8_t *>(seg.data()), seg.size()));
      }

      if (entry.dir) {
        fs::create_directories(target, ec);
        if (ec) {
          return cleanup_on_fail("mkdir_failed");
        }
        continue;
      }

      fs::create_directories(target.parent_path(), ec);
      if (ec) {
        return cleanup_on_fail("mkdir_failed");
      }

#ifndef _WIN32
      const int fd = ::open(target.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
      if (fd < 0) {
        return cleanup_on_fail("create_failed");
      }
      clipboard_file_offer::open_file_t guard(fd, entry.size);
#else
      std::ofstream out(target, std::ios::binary | std::ios::trunc);
      if (!out.is_open()) {
        return cleanup_on_fail("create_failed");
      }
#endif

      std::uint64_t offset = 0;
      while (offset < entry.size) {
        if (cancel && cancel->load(std::memory_order_acquire)) {
          return cleanup_on_fail("cancelled");
        }
        const std::uint64_t want = std::min<std::uint64_t>(kMaxChunk, entry.size - offset);
        const auto chunk = pull_chunk_sync(
          sid,
          offer.id,
          static_cast<std::uint32_t>(idx),
          offset,
          want,
          cancel
        );
        if (!chunk.ok || chunk.data.size() != want) {
          return cleanup_on_fail(chunk.error.empty() ? "chunk_failed" : chunk.error);
        }
        if (!write_all_fd(
#ifndef _WIN32
              fd,
#else
              out,
#endif
              chunk.data.data(),
              chunk.data.size()
            )) {
          return cleanup_on_fail("write_failed");
        }
        offset += want;
      }
    }

    result.ok = true;
    result.offer_dir = offer_dir;
    result.top_level_paths = std::move(top_paths);
    return result;
  }
}  // namespace clipboard_file_pull
