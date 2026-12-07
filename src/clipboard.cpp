/**
 * @file src/clipboard.cpp
 * @brief Foundation Sunshine compatible clipboard protocol primitives.
 */
#include "clipboard.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstring>
#include <mutex>
#include <nlohmann/json.hpp>
#include <openssl/rand.h>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace clipboard {
  namespace {
    constexpr std::uint8_t wire_version = 1;

    std::uint32_t read_le32(const std::uint8_t *p) {
      return static_cast<std::uint32_t>(p[0]) |
             (static_cast<std::uint32_t>(p[1]) << 8) |
             (static_cast<std::uint32_t>(p[2]) << 16) |
             (static_cast<std::uint32_t>(p[3]) << 24);
    }

    void append_le32(payload_t &out, std::uint32_t value) {
      out.push_back(static_cast<std::uint8_t>(value));
      out.push_back(static_cast<std::uint8_t>(value >> 8));
      out.push_back(static_cast<std::uint8_t>(value >> 16));
      out.push_back(static_cast<std::uint8_t>(value >> 24));
    }
  }  // namespace

  std::optional<frame_t>
    decode_frame(std::string_view bytes) {
    if (bytes.size() < wire_header_bytes || static_cast<std::uint8_t>(bytes[0]) != wire_version) {
      return std::nullopt;
    }

    const auto raw_kind = static_cast<std::uint8_t>(bytes[1]);
    if (raw_kind < static_cast<std::uint8_t>(kind_e::text) || raw_kind > static_cast<std::uint8_t>(kind_e::file_pull)) {
      return std::nullopt;
    }

    const auto *raw = reinterpret_cast<const std::uint8_t *>(bytes.data());
    const auto token = read_le32(raw + 2);
    const auto length = static_cast<std::size_t>(read_le32(raw + 6));
    if (length != bytes.size() - wire_header_bytes) {
      return std::nullopt;
    }

    return frame_t {
      static_cast<kind_e>(raw_kind),
      token,
      payload_t(raw + wire_header_bytes, raw + wire_header_bytes + length),
    };
  }

  payload_t
    encode_frame(kind_e kind, std::uint32_t token, const payload_t &payload) {
    if (payload.size() > max_control_payload_bytes - wire_header_bytes) {
      return {};
    }

    payload_t out;
    out.reserve(wire_header_bytes + payload.size());
    out.push_back(wire_version);
    out.push_back(static_cast<std::uint8_t>(kind));
    append_le32(out, token);
    append_le32(out, static_cast<std::uint32_t>(payload.size()));
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
  }

  namespace {
    constexpr auto echo_ttl = std::chrono::seconds(5);

    std::uint64_t hash_payload(kind_e kind, const payload_t &bytes) {
      constexpr std::uint64_t offset = 14695981039346656037ULL;
      constexpr std::uint64_t prime = 1099511628211ULL;
      std::uint64_t hash = (offset ^ static_cast<std::uint8_t>(kind)) * prime;
      for (auto byte : bytes) {
        hash = (hash ^ byte) * prime;
      }
      return hash;
    }
  }  // namespace

  struct echo_cache_t::impl_t {
    struct entry_t {
      kind_e kind;
      std::uint64_t hash;
      std::chrono::steady_clock::time_point expires;
    };

    std::deque<entry_t> entries;
  };

  echo_cache_t::echo_cache_t():
      impl_(std::make_unique<impl_t>()) {}

  echo_cache_t::~echo_cache_t() = default;

  void
    echo_cache_t::remember(kind_e kind, const payload_t &bytes) {
    const auto now = std::chrono::steady_clock::now();
    std::erase_if(impl_->entries, [now](const auto &entry) {
      return entry.expires <= now;
    });
    if (impl_->entries.size() >= 32) {
      impl_->entries.pop_front();
    }
    impl_->entries.push_back({kind, hash_payload(kind, bytes), now + echo_ttl});
  }

  bool
    echo_cache_t::suppress(item_t &item) {
    const auto now = std::chrono::steady_clock::now();
    std::erase_if(impl_->entries, [now](const auto &entry) {
      return entry.expires <= now;
    });

    auto suppress_flavor = [&](kind_e kind, std::optional<payload_t> &flavor) {
      if (!flavor) {
        return;
      }
      const auto hash = hash_payload(kind, *flavor);
      auto it = std::find_if(impl_->entries.begin(), impl_->entries.end(), [&](const auto &entry) {
        return entry.kind == kind && entry.hash == hash;
      });
      if (it != impl_->entries.end()) {
        impl_->entries.erase(it);
        flavor.reset();
      }
    };

    suppress_flavor(kind_e::text, item.text);
    suppress_flavor(kind_e::png, item.png);
    return item.text.has_value() || item.png.has_value();
  }

  struct compound_store_t::impl_t {
    struct key_t {
      session_id_t sid;
      std::uint32_t token;

      bool operator==(const key_t &) const = default;
    };

    struct key_hash_t {
      std::size_t operator()(const key_t &key) const {
        const auto sid_hash = std::hash<session_id_t> {}(key.sid);
        const auto token_hash = std::hash<std::uint32_t> {}(key.token);
        return sid_hash ^ (token_hash + 0x9e3779b9U + (sid_hash << 6) + (sid_hash >> 2));
      }
    };

    struct entry_t {
      item_t item;
      std::size_t bytes = 0;
      clock_t::time_point updated;
    };

    mutable std::mutex mutex;
    std::unordered_map<key_t, entry_t, key_hash_t> entries;
    std::size_t bytes = 0;
    std::size_t max_entries;
    std::size_t max_bytes;
    std::chrono::milliseconds ttl;
    clock_fn_t clock;

    void erase(typename decltype(entries)::iterator it) {
      bytes -= it->second.bytes;
      entries.erase(it);
    }

    void sweep_locked(clock_t::time_point now) {
      for (auto it = entries.begin(); it != entries.end();) {
        if (now - it->second.updated >= ttl) {
          bytes -= it->second.bytes;
          it = entries.erase(it);
        } else {
          ++it;
        }
      }
    }

    bool evict_oldest_except(const key_t *protected_key) {
      auto oldest = entries.end();
      for (auto it = entries.begin(); it != entries.end(); ++it) {
        if (protected_key && it->first == *protected_key) {
          continue;
        }
        if (oldest == entries.end() || it->second.updated < oldest->second.updated) {
          oldest = it;
        }
      }
      if (oldest == entries.end()) {
        return false;
      }
      erase(oldest);
      return true;
    }
  };

  compound_store_t::compound_store_t(
    std::size_t max_entries,
    std::size_t max_bytes,
    std::chrono::milliseconds ttl,
    clock_fn_t clock
  ):
      impl_(std::make_unique<impl_t>()) {
    impl_->max_entries = max_entries;
    impl_->max_bytes = max_bytes;
    impl_->ttl = ttl;
    impl_->clock = std::move(clock);
  }

  compound_store_t::~compound_store_t() = default;

  compound_result_t
    compound_store_t::add(session_id_t sid, std::uint32_t token, kind_e kind, payload_t bytes) {
    if (token == 0 || bytes.empty() || (kind != kind_e::text && kind != kind_e::png) ||
        bytes.size() > impl_->max_bytes || impl_->max_entries == 0) {
      return {false, false, {}};
    }

    std::lock_guard lock(impl_->mutex);
    const auto now = impl_->clock();
    impl_->sweep_locked(now);
    const impl_t::key_t key {sid, token};
    auto it = impl_->entries.find(key);
    const bool is_new = it == impl_->entries.end();
    const std::size_t previous_entry_bytes = is_new ? 0 : it->second.bytes;
    std::size_t previous_flavor_bytes = 0;
    if (!is_new) {
      const auto &previous_flavor = kind == kind_e::text ? it->second.item.text : it->second.item.png;
      previous_flavor_bytes = previous_flavor ? previous_flavor->size() : 0;
    }
    const std::size_t next_entry_bytes = previous_entry_bytes - previous_flavor_bytes + bytes.size();
    if (next_entry_bytes > impl_->max_bytes) {
      return {false, false, {}};
    }

    while (is_new && impl_->entries.size() >= impl_->max_entries) {
      if (!impl_->evict_oldest_except(nullptr)) {
        return {false, false, {}};
      }
    }
    while (impl_->bytes - previous_entry_bytes + next_entry_bytes > impl_->max_bytes) {
      if (!impl_->evict_oldest_except(is_new ? nullptr : &key)) {
        return {false, false, {}};
      }
    }

    if (is_new) {
      it = impl_->entries.emplace(key, impl_t::entry_t {}).first;
    }
    impl_->bytes -= it->second.bytes;
    if (kind == kind_e::text) {
      it->second.item.text = std::move(bytes);
    } else {
      it->second.item.png = std::move(bytes);
    }
    it->second.bytes = next_entry_bytes;
    it->second.updated = now;
    impl_->bytes += it->second.bytes;

    if (!it->second.item.text || !it->second.item.png) {
      return {true, false, {}};
    }
    compound_result_t result {true, true, std::move(it->second.item)};
    impl_->erase(it);
    return result;
  }

  void
    compound_store_t::erase_session(session_id_t sid) {
    std::lock_guard lock(impl_->mutex);
    for (auto it = impl_->entries.begin(); it != impl_->entries.end();) {
      if (it->first.sid == sid) {
        impl_->bytes -= it->second.bytes;
        it = impl_->entries.erase(it);
      } else {
        ++it;
      }
    }
  }

  void
    compound_store_t::sweep_expired() {
    std::lock_guard lock(impl_->mutex);
    impl_->sweep_locked(impl_->clock());
  }

  void
    compound_store_t::clear() {
    std::lock_guard lock(impl_->mutex);
    impl_->entries.clear();
    impl_->bytes = 0;
  }

  std::size_t
    compound_store_t::entry_count() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->entries.size();
  }

  std::size_t
    compound_store_t::byte_count() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->bytes;
  }

  struct bridge_t::impl_t {
    mutable std::mutex mutex;
    inbound_sink_t inbound_sink;
    session_stop_sink_t session_stop_sink;
    std::deque<outbound_msg_t> outbox;
    std::unordered_set<session_id_t> sessions;
  };

  bridge_t &
    bridge_t::instance() {
    static bridge_t bridge;
    return bridge;
  }

  bridge_t::bridge_t():
      impl_(std::make_unique<impl_t>()) {}

  bridge_t::~bridge_t() = default;

  void
    bridge_t::on_inbound(session_id_t sid, payload_t bytes) {
    inbound_sink_t sink;
    {
      std::lock_guard lock(impl_->mutex);
      sink = impl_->inbound_sink;
    }
    if (sink) {
      sink(sid, std::move(bytes));
    }
  }

  void
    bridge_t::set_inbound_sink(inbound_sink_t sink) {
    std::lock_guard lock(impl_->mutex);
    impl_->inbound_sink = std::move(sink);
  }

  void
    bridge_t::set_session_stop_sink(session_stop_sink_t sink) {
    std::lock_guard lock(impl_->mutex);
    impl_->session_stop_sink = std::move(sink);
  }

  void
    bridge_t::enqueue_outbound(session_id_t target, payload_t bytes) {
    std::lock_guard lock(impl_->mutex);
    impl_->outbox.push_back({target, std::move(bytes)});
  }

  void
    bridge_t::drain_outbound(std::deque<outbound_msg_t> &out) {
    std::lock_guard lock(impl_->mutex);
    out.insert(out.end(), std::make_move_iterator(impl_->outbox.begin()), std::make_move_iterator(impl_->outbox.end()));
    impl_->outbox.clear();
  }

  void
    bridge_t::session_started(session_id_t sid) {
    std::lock_guard lock(impl_->mutex);
    impl_->sessions.insert(sid);
  }

  void
    bridge_t::session_stopped(session_id_t sid) {
    session_stop_sink_t sink;
    {
      std::lock_guard lock(impl_->mutex);
      impl_->sessions.erase(sid);
      sink = impl_->session_stop_sink;
    }
    if (sink) {
      sink(sid);
    }
  }

  std::size_t
    bridge_t::session_count() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->sessions.size();
  }

  namespace {
    std::string make_blob_id() {
      std::uint8_t raw[16];
      if (RAND_bytes(raw, sizeof(raw)) != 1) {
        throw std::runtime_error("clipboard: RAND_bytes failed");
      }
      raw[6] = static_cast<std::uint8_t>((raw[6] & 0x0f) | 0x40);
      raw[8] = static_cast<std::uint8_t>((raw[8] & 0x3f) | 0x80);

      constexpr char hex[] = "0123456789abcdef";
      std::string id(36, '-');
      constexpr int slots[] = {0, 2, 4, 6, 9, 11, 14, 16, 19, 21, 24, 26, 28, 30, 32, 34};
      for (int i = 0; i < 16; ++i) {
        id[slots[i]] = hex[raw[i] >> 4];
        id[slots[i] + 1] = hex[raw[i] & 0x0f];
      }
      return id;
    }
  }  // namespace

  struct blob_store_t::impl_t {
    struct entry_t {
      payload_t bytes;
      std::string mime;
      clock_t::time_point expires_at;
    };

    std::mutex mutex;
    std::unordered_map<std::string, entry_t> blobs;
    std::deque<std::string> fifo;
    std::size_t bytes = 0;
    std::size_t max_blob;
    std::size_t max_store;
    std::chrono::milliseconds ttl;
    clock_fn_t clock;

    void sweep_locked(clock_t::time_point now) {
      while (!fifo.empty()) {
        auto it = blobs.find(fifo.front());
        if (it == blobs.end()) {
          fifo.pop_front();
          continue;
        }
        if (it->second.expires_at > now) {
          break;
        }
        bytes -= it->second.bytes.size();
        blobs.erase(it);
        fifo.pop_front();
      }
    }
  };

  blob_store_t::blob_store_t(
    std::size_t max_blob,
    std::size_t max_store,
    std::chrono::milliseconds ttl,
    clock_fn_t clock
  ):
      impl_(std::make_unique<impl_t>()) {
    impl_->max_blob = max_blob;
    impl_->max_store = max_store;
    impl_->ttl = ttl;
    impl_->clock = std::move(clock);
  }

  blob_store_t::~blob_store_t() = default;

  blob_put_result_t
    blob_store_t::put(payload_t bytes, std::string mime) {
    if (bytes.empty() || bytes.size() > impl_->max_blob || bytes.size() > impl_->max_store || !valid_mime(mime)) {
      return {{}, false, "invalid_or_too_large"};
    }

    std::lock_guard lock(impl_->mutex);
    const auto now = impl_->clock();
    impl_->sweep_locked(now);
    while (!impl_->fifo.empty() && impl_->bytes + bytes.size() > impl_->max_store) {
      auto it = impl_->blobs.find(impl_->fifo.front());
      impl_->fifo.pop_front();
      if (it != impl_->blobs.end()) {
        impl_->bytes -= it->second.bytes.size();
        impl_->blobs.erase(it);
      }
    }

    std::string id;
    try {
      do {
        id = make_blob_id();
      } while (impl_->blobs.contains(id));
    } catch (const std::exception &e) {
      return {{}, false, e.what()};
    }

    const auto size = bytes.size();
    impl_->fifo.push_back(id);
    impl_->blobs.emplace(id, impl_t::entry_t {
                               std::move(bytes),
                               std::move(mime),
                               now + impl_->ttl,
                             });
    impl_->bytes += size;
    return {id, true, {}};
  }

  blob_get_result_t
    blob_store_t::get(const std::string &id, bool consume) {
    std::lock_guard lock(impl_->mutex);
    impl_->sweep_locked(impl_->clock());
    auto it = impl_->blobs.find(id);
    if (it == impl_->blobs.end()) {
      return {false, {}, {}};
    }
    if (!consume) {
      return {true, it->second.bytes, it->second.mime};
    }

    blob_get_result_t result {true, std::move(it->second.bytes), std::move(it->second.mime)};
    impl_->bytes -= result.bytes.size();
    impl_->blobs.erase(it);
    return result;
  }

  void
    blob_store_t::sweep_expired() {
    std::lock_guard lock(impl_->mutex);
    impl_->sweep_locked(impl_->clock());
  }

  namespace {
    bool is_mime_token_char(unsigned char c) {
      if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
        return true;
      }
      switch (c) {
        case '!':
        case '#':
        case '$':
        case '&':
        case '^':
        case '_':
        case '.':
        case '+':
        case '-':
          return true;
        default:
          return false;
      }
    }

    bool is_mime_token(std::string_view s) {
      if (s.empty()) {
        return false;
      }
      for (unsigned char c : s) {
        if (!is_mime_token_char(c)) {
          return false;
        }
      }
      return true;
    }

    std::string_view trim_ows(std::string_view s) {
      while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) {
        s.remove_prefix(1);
      }
      while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) {
        s.remove_suffix(1);
      }
      return s;
    }

    std::string lower_mime_essence(std::string_view mime) {
      const auto semi = mime.find(';');
      const auto essence = trim_ows(semi == std::string_view::npos ? mime : mime.substr(0, semi));
      std::string out;
      out.reserve(essence.size());
      for (unsigned char c : essence) {
        out.push_back(static_cast<char>((c >= 'A' && c <= 'Z') ? (c - 'A' + 'a') : c));
      }
      return out;
    }
  }  // namespace

  bool
    valid_mime(std::string_view mime) {
    if (mime.empty() || mime.size() > 128) {
      return false;
    }
    if (mime.front() == ' ' || mime.front() == '\t' || mime.back() == ' ' || mime.back() == '\t') {
      return false;
    }
    const auto first_semi = mime.find(';');
    const auto media_type = trim_ows(first_semi == std::string_view::npos ? mime : mime.substr(0, first_semi));
    const auto slash = media_type.find('/');
    if (slash == std::string_view::npos || media_type.find('/', slash + 1) != std::string_view::npos) {
      return false;
    }
    if (!is_mime_token(media_type.substr(0, slash)) || !is_mime_token(media_type.substr(slash + 1))) {
      return false;
    }

    std::size_t pos = first_semi;
    while (pos != std::string_view::npos) {
      const auto next = mime.find(';', pos + 1);
      const auto raw_param = (next == std::string_view::npos)
        ? mime.substr(pos + 1)
        : mime.substr(pos + 1, next - pos - 1);
      const auto param = trim_ows(raw_param);
      const auto eq = param.find('=');
      if (eq == std::string_view::npos || param.find('=', eq + 1) != std::string_view::npos) {
        return false;
      }
      if (!is_mime_token(param.substr(0, eq)) || !is_mime_token(param.substr(eq + 1))) {
        return false;
      }
      pos = next;
    }

    const auto essence = lower_mime_essence(mime);
    return essence == "text/plain" ||
           essence == "image/png" ||
           essence == "image/jpeg" ||
           essence == "image/webp" ||
           essence == "image/gif" ||
           essence == file_offer_mime ||
           essence == "application/octet-stream";
  }

  blob_upload_error_e
    validate_blob_upload_headers(
      bool enabled,
      std::optional<std::string_view> content_length,
      std::optional<std::string_view> mime
    ) {
    if (!enabled) {
      return blob_upload_error_e::disabled;
    }
    if (!content_length || content_length->empty()) {
      return blob_upload_error_e::bad_content_length;
    }

    std::uint64_t length = 0;
    const auto *begin = content_length->data();
    const auto *end = begin + content_length->size();
    const auto parsed = std::from_chars(begin, end, length);
    if (parsed.ec != std::errc {} || parsed.ptr != end) {
      return blob_upload_error_e::bad_content_length;
    }
    if (length > max_blob_bytes) {
      return blob_upload_error_e::payload_too_large;
    }
    if (!mime || mime->empty()) {
      return blob_upload_error_e::missing_mime;
    }
    if (!valid_mime(*mime)) {
      return blob_upload_error_e::bad_mime;
    }
    return blob_upload_error_e::none;
  }

  namespace {
    blob_store_t blobs(
      max_blob_bytes,
      max_store_bytes,
      std::chrono::seconds(blob_ttl_seconds)
    );
  }  // namespace

  blob_put_result_t
    put_blob(payload_t bytes, std::string mime) {
    return blobs.put(std::move(bytes), std::move(mime));
  }

  blob_get_result_t
    get_blob(const std::string &id, bool consume) {
    return blobs.get(id, consume);
  }

  void
    sweep_expired_blobs() {
    blobs.sweep_expired();
  }

  std::optional<resolved_ref_t>
    resolve_ref_frame(const payload_t &ref_payload) {
    try {
      const auto meta = nlohmann::json::parse(ref_payload);
      if (!meta.is_object()) {
        return std::nullopt;
      }
      const auto id_it = meta.find("id");
      const auto mime_it = meta.find("mime");
      const auto size_it = meta.find("size");
      if (id_it == meta.end() || !id_it->is_string() ||
          mime_it == meta.end() || !mime_it->is_string() ||
          size_it == meta.end() ||
          (!size_it->is_number_unsigned() && (!size_it->is_number_integer() || size_it->get<std::int64_t>() < 0))) {
        return std::nullopt;
      }
      const auto id = id_it->get<std::string>();
      const auto mime = mime_it->get<std::string>();
      const auto declared_size = size_it->get<std::uint64_t>();
      if (id.empty() || id.size() > 128 || !valid_mime(mime) || declared_size > max_blob_bytes) {
        return std::nullopt;
      }

      auto blob = get_blob(id);
      if (!blob.found || blob.bytes.size() != declared_size) {
        return std::nullopt;
      }

      const auto ref_essence = lower_mime_essence(mime);
      if (!blob.mime.empty() && lower_mime_essence(blob.mime) != ref_essence) {
        return std::nullopt;
      }

      if (ref_essence.rfind("text/", 0) == 0) {
        return resolved_ref_t {kind_e::text, std::move(blob.bytes)};
      }
      if (ref_essence == "image/png") {
        return resolved_ref_t {kind_e::png, std::move(blob.bytes)};
      }
      if (ref_essence == file_offer_mime) {
        return resolved_ref_t {kind_e::file_offer, std::move(blob.bytes)};
      }
      return std::nullopt;
    } catch (const std::exception &) {
      return std::nullopt;
    }
  }

  std::vector<payload_t>
    encode_item_frames(item_t item, std::uint32_t token) {
    // Non-zero tokens pair a compound (text + PNG) clipboard item; single-flavor items must use token 0.
    const std::uint32_t effective_token = (item.text.has_value() && item.png.has_value()) ? token : 0;
    std::vector<payload_t> frames;
    frames.reserve(static_cast<std::size_t>(item.text.has_value()) + static_cast<std::size_t>(item.png.has_value()));

    auto encode_flavor = [&](kind_e kind, std::optional<payload_t> &flavor, std::string mime) {
      if (!flavor) {
        return true;
      }
      if (flavor->size() <= inline_threshold_bytes) {
        auto frame = encode_frame(kind, effective_token, *flavor);
        if (frame.empty()) {
          return false;
        }
        frames.push_back(std::move(frame));
        return true;
      }

      const auto size = flavor->size();
      auto stored = put_blob(std::move(*flavor), mime);
      if (!stored.ok) {
        return false;
      }
      nlohmann::json ref {
        {"id", stored.id},
        {"mime", mime},
        {"size", size},
      };
      const auto json = ref.dump();
      auto frame = encode_frame(kind_e::ref, effective_token, payload_t(json.begin(), json.end()));
      if (frame.empty()) {
        return false;
      }
      frames.push_back(std::move(frame));
      return true;
    };

    if (!encode_flavor(kind_e::text, item.text, "text/plain") ||
        !encode_flavor(kind_e::png, item.png, "image/png")) {
      return {};
    }
    return frames;
  }
}  // namespace clipboard
