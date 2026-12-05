/**
 * @file src/clipboard.h
 * @brief Foundation Sunshine compatible clipboard transport and blob store.
 */
#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace clipboard {
  using payload_t = std::vector<std::uint8_t>;
  using session_id_t = std::uint64_t;

  constexpr session_id_t broadcast_session = 0;
  constexpr std::size_t max_control_payload_bytes = 65500;
  constexpr std::size_t wire_header_bytes = 10;
  constexpr std::size_t inline_threshold_bytes = 60000;
  constexpr std::size_t max_blob_bytes = 64ULL * 1024 * 1024;
  constexpr std::size_t max_store_bytes = 256ULL * 1024 * 1024;
  constexpr std::string_view file_offer_mime = "application/vnd.sunshine.file-offer+json";
  constexpr int blob_ttl_seconds = 60;
  constexpr std::size_t max_compound_entries = 64;
  constexpr std::size_t max_compound_bytes = 100ULL * 1024 * 1024;
  constexpr int compound_ttl_seconds = 5;

  enum class kind_e : std::uint8_t {
    text = 1,
    png = 2,
    ref = 3,
    file_offer = 4,
    file_pull = 5,
  };

  struct frame_t {
    kind_e kind;
    std::uint32_t token;
    payload_t payload;
  };

  std::optional<frame_t> decode_frame(std::string_view bytes);
  payload_t encode_frame(kind_e kind, std::uint32_t token, const payload_t &payload);

  struct item_t {
    std::optional<payload_t> text;
    std::optional<payload_t> png;
  };

  struct compound_result_t {
    bool accepted;
    bool complete;
    item_t item;
  };

  class compound_store_t {
  public:
    using clock_t = std::chrono::steady_clock;
    using clock_fn_t = std::function<clock_t::time_point()>;

    compound_store_t(
      std::size_t max_entries,
      std::size_t max_bytes,
      std::chrono::milliseconds ttl,
      clock_fn_t clock = []() {
        return clock_t::now();
      }
    );
    ~compound_store_t();

    compound_result_t add(session_id_t sid, std::uint32_t token, kind_e kind, payload_t bytes);
    void erase_session(session_id_t sid);
    void sweep_expired();
    void clear();
    std::size_t entry_count() const;
    std::size_t byte_count() const;

    compound_store_t(const compound_store_t &) = delete;
    compound_store_t &operator=(const compound_store_t &) = delete;

  private:
    struct impl_t;
    std::unique_ptr<impl_t> impl_;
  };

  /** Tracks recently applied remote flavors and removes only matching echoes. */
  class echo_cache_t {
  public:
    echo_cache_t();
    ~echo_cache_t();

    void remember(kind_e kind, const payload_t &bytes);
    bool suppress(item_t &item);

    echo_cache_t(const echo_cache_t &) = delete;
    echo_cache_t &operator=(const echo_cache_t &) = delete;

  private:
    struct impl_t;
    std::unique_ptr<impl_t> impl_;
  };

  struct outbound_msg_t {
    session_id_t target;
    payload_t bytes;
  };

  class bridge_t {
  public:
    using inbound_sink_t = std::function<void(session_id_t, payload_t)>;
    using session_stop_sink_t = std::function<void(session_id_t)>;

    static bridge_t &instance();

    void on_inbound(session_id_t sid, payload_t bytes);
    void set_inbound_sink(inbound_sink_t sink);
    void set_session_stop_sink(session_stop_sink_t sink);
    void enqueue_outbound(session_id_t target, payload_t bytes);
    void drain_outbound(std::deque<outbound_msg_t> &out);
    void session_started(session_id_t sid);
    void session_stopped(session_id_t sid);
    std::size_t session_count() const;

    bridge_t(const bridge_t &) = delete;
    bridge_t &operator=(const bridge_t &) = delete;

  private:
    bridge_t();
    ~bridge_t();
    struct impl_t;
    std::unique_ptr<impl_t> impl_;
  };

  struct blob_put_result_t {
    std::string id;
    bool ok;
    std::string error;
  };

  struct blob_get_result_t {
    bool found;
    payload_t bytes;
    std::string mime;
  };

  class blob_store_t {
  public:
    using clock_t = std::chrono::steady_clock;
    using clock_fn_t = std::function<clock_t::time_point()>;

    blob_store_t(
      std::size_t max_blob,
      std::size_t max_store,
      std::chrono::milliseconds ttl,
      clock_fn_t clock = []() {
        return clock_t::now();
      }
    );
    ~blob_store_t();

    blob_put_result_t put(payload_t bytes, std::string mime);
    blob_get_result_t get(const std::string &id, bool consume = false);
    void sweep_expired();

    blob_store_t(const blob_store_t &) = delete;
    blob_store_t &operator=(const blob_store_t &) = delete;

  private:
    struct impl_t;
    std::unique_ptr<impl_t> impl_;
  };

  enum class blob_upload_error_e {
    none,
    disabled,
    bad_content_length,
    payload_too_large,
    missing_mime,
    bad_mime,
  };

  bool valid_mime(std::string_view mime);
  blob_upload_error_e validate_blob_upload_headers(
    bool enabled,
    std::optional<std::string_view> content_length,
    std::optional<std::string_view> mime
  );

  blob_put_result_t put_blob(payload_t bytes, std::string mime);
  blob_get_result_t get_blob(const std::string &id, bool consume = false);
  void sweep_expired_blobs();

  struct resolved_ref_t {
    kind_e kind;
    payload_t bytes;
  };

  /** Parse a kind 3 reference payload, fetch its blob, and map its MIME to text, png, or file_offer. */
  std::optional<resolved_ref_t> resolve_ref_frame(const payload_t &ref_payload);

  /** Encode every present flavor, using a blob REF when it is too large to inline. */
  std::vector<payload_t> encode_item_frames(item_t item, std::uint32_t token);

  /** Start/stop the macOS user-session pasteboard bridge. */
  void start();
  void stop();
  bool available();
}  // namespace clipboard
