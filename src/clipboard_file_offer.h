/**
 * @file src/clipboard_file_offer.h
 * @brief Files copied on the host (e.g., macOS Finder Cmd+C), offered to streaming clients via clipboard kind 4.
 *
 * Adapted from Foundation Sunshine's src/file_transfer/file_transfer.{h,cpp} and file_transfer_http.{h,cpp},
 * with a distinct namespace and filename so Lumen's Web UI file drawer (src/file_transfer.{h,cpp}) stays isolated.
 */
#pragma once

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

namespace clipboard_file_offer {
  /// Maximum entries (files and folders) one offer may list.
  constexpr std::size_t kMaxEntries = 10000;
  /// Longest relative path in UTF-16 code units (Windows FILEDESCRIPTORW MAX_PATH limit for cross-OS clients).
  constexpr std::size_t kMaxRelativePathUnits = 259;
  /// How long an offer stays downloadable after registration.
  constexpr std::chrono::seconds kOfferTtl {60 * 60};
  /// Maximum concurrent offers retained; registering another drops the oldest.
  constexpr std::size_t kMaxOffers = 8;
  /// Streaming read chunk size for HTTP downloads.
  constexpr std::size_t kDownloadChunkBytes = 256 * 1024;

  /// Paired nvhttp route patterns.
  inline constexpr const char *kDownloadRoute = "^/api/v1/file-transfer/([0-9a-f]{64})/([0-9]{1,6})$";
  inline constexpr const char *kSingleFileRoute = "^/api/v1/file-transfer/([0-9a-f]{64})$";

  struct entry_t {
    std::string path;  ///< Relative to the offer, '/'-separated, UTF-8
    std::uint64_t size = 0;  ///< 0 for folders
    bool dir = false;
    std::int64_t mtime = 0;  ///< Seconds since Unix epoch, 0 when unknown
  };

  struct offer_t {
    std::string id;
    std::string source;  ///< "clipboard" or "send"
    std::vector<entry_t> entries;
    std::uint64_t total_size = 0;
  };

  struct register_result_t {
    std::optional<offer_t> offer;
    std::string error;  ///< "no_paths", "not_found", "unreadable", "bad_name", "unsupported", "too_many_entries", "path_too_long", "duplicate_name", "no_user", "internal"
    std::string detail;
    std::string cause;
  };

  /// Register absolute UTF-8 paths and remember the offer under a random 64-hex id.
  register_result_t register_paths(const std::vector<std::string> &paths, std::string type = "clipboard");

  /// Build the Foundation v2 offer JSON payload.
  nlohmann::json offer_json(const offer_t &offer);

  /// Forget all registered offers (tests / shutdown).
  void clear();

  /// Owning handle to an opened source file for range-capable streaming downloads.
  class open_file_t {
  public:
#ifdef _WIN32
    using native_t = void *;
#else
    using native_t = int;
#endif
    open_file_t() = default;
    open_file_t(native_t native, std::uint64_t size);
    ~open_file_t();
    open_file_t(open_file_t &&other) noexcept;
    open_file_t &operator=(open_file_t &&other) noexcept;
    open_file_t(const open_file_t &) = delete;
    open_file_t &operator=(const open_file_t &) = delete;

    [[nodiscard]] bool valid() const;
    [[nodiscard]] std::uint64_t size() const {
      return size_;
    }

    /**
     * @brief Read up to `length` bytes starting at `offset` without mutating file offset state.
     * @return Bytes read (>0), 0 on EOF, or -1 on error.
     */
    std::ptrdiff_t read_at(std::uint64_t offset, char *buffer, std::size_t length) const;

    native_t release();

  private:
    void close();
#ifdef _WIN32
    native_t native_ = nullptr;
#else
    native_t native_ = -1;
#endif
    std::uint64_t size_ = 0;
  };

  struct open_result_t {
    open_file_t file;
    int status = 200;
    std::string error;  ///< "not_found", "gone", "changed", "no_user"
  };

  /// True when offer `id` is a single regular file (eligible for GET /api/v1/file-transfer/<id>).
  [[nodiscard]] bool is_single_file(std::string_view id);

  /// Open entry `index` of offer `id`, verifying inode/volume/size/mtime still match registration.
  open_result_t open_entry(std::string_view id, std::string_view index);

  /// True iff `id` is 64 lowercase hexadecimal characters.
  [[nodiscard]] bool is_valid_id(std::string_view id);

  /// Parse an HTTP Range header ("bytes=N-"). Only open-ended single ranges are honoured;
  /// other forms return nullopt and send the whole file. Sets `unsatisfiable` when N >= size (except N==0,size==0).
  std::optional<std::uint64_t> parse_range(std::string_view header, std::uint64_t size, bool &unsatisfiable);

  /// Normalize an absolute input path without "." or "..", or nullopt if invalid/relative.
  std::optional<std::filesystem::path> input_path(std::string_view raw);

  /// Build relative offer path `<root_name>/<below>` with '/' separators, checking UTF-16 length limit.
  std::optional<std::string> relative_path(const std::filesystem::path &root_name, const std::filesystem::path &below);

  /// True when `text` is well-formed UTF-8 without NUL bytes.
  [[nodiscard]] bool valid_utf8(std::string_view text);

  /// Validate a relative path from an inbound kind 4 offer and split into clean path segments.
  std::optional<std::vector<std::string>> validate_inbound_relative_path(std::string_view path);

  /// Encode `offer` into an inline clipboard kind 4 (file_offer) frame, or a kind 3 (ref) blob frame when it exceeds the inline threshold.
  std::vector<std::uint8_t> encode_offer_frame(const offer_t &offer);

  /// Register `paths` and encode a clipboard kind 4 / kind 3 ref wire frame into `frame_out`.
  register_result_t build_clipboard_offer_frame(
    const std::vector<std::string> &paths,
    std::vector<std::uint8_t> &frame_out,
    std::string type = "clipboard"
  );

  struct download_prep_t {
    bool ready = false;
    int status_code = 200;
    std::string status_text = "200 OK";
    std::string error_body;
    open_file_t file;
    std::uint64_t total_size = 0;
    std::uint64_t offset = 0;
    std::uint64_t remaining = 0;
  };

  /// Transport-independent preparation for GET /api/v1/file-transfer/<id>[/<index>].
  download_prep_t prepare_http_download(
    std::string_view id,
    std::optional<std::string_view> index_text,
    std::optional<std::string_view> range_header
  );

  namespace detail {
    struct download_stream_state_t {
      open_file_t file;
      std::vector<char> buffer;
      std::uint64_t offset = 0;
      std::uint64_t remaining = 0;
    };

    template<typename RespPtr>
    struct download_chunk_sender_t: std::enable_shared_from_this<download_chunk_sender_t<RespPtr>> {
      using resp_element_t = typename std::pointer_traits<RespPtr>::element_type;
      std::weak_ptr<resp_element_t> weak_response;
      std::shared_ptr<download_stream_state_t> state;

      template<typename ErrorCode>
      void on_sent(const ErrorCode &ec) {
        auto resp = weak_response.lock();
        if (!resp) {
          return;
        }
        if (ec) {
          resp->close_connection_after_response = true;
          return;
        }
        if (state->remaining == 0) {
          return;
        }
        if constexpr (requires(resp_element_t &r) { r.reset_timeout(); }) {
          resp->reset_timeout();
        }

        const auto to_read = static_cast<std::size_t>(
          std::min<std::uint64_t>(state->remaining, state->buffer.size())
        );
        const auto bytes_read = state->file.read_at(state->offset, state->buffer.data(), to_read);
        if (bytes_read <= 0) {
          resp->close_connection_after_response = true;
          return;
        }

        state->offset += static_cast<std::uint64_t>(bytes_read);
        state->remaining -= static_cast<std::uint64_t>(bytes_read);
        resp->write(state->buffer.data(), static_cast<std::streamsize>(bytes_read));
        auto self = this->shared_from_this();
        resp->send([self](const ErrorCode &next_ec) {
          self->on_sent(next_ec);
        });
      }
    };
  }  // namespace detail

  /// Stream a file download (or JSON error) onto a Simple-Web-Server Response/Request pair.
  template<typename RespPtr, typename ReqPtr>
  void serve_download(RespPtr response, ReqPtr request) {
    if (!request || request->path_match.size() < 2) {
      static constexpr auto kNotFound = "{\"error\":\"not_found\"}";
      *response << "HTTP/1.1 404 Not Found\r\n"
                << "Content-Type: application/json\r\n"
                << "Cache-Control: no-store\r\n"
                << "Content-Length: " << std::char_traits<char>::length(kNotFound) << "\r\n"
                << "\r\n"
                << kNotFound;
      return;
    }

    const std::string id = request->path_match[1].str();
    std::optional<std::string> index_storage;
    std::optional<std::string_view> index_view;
    if (request->path_match.size() >= 3 && request->path_match[2].matched) {
      index_storage = request->path_match[2].str();
      index_view = *index_storage;
    }

    std::optional<std::string_view> range_view;
    if (const auto range_it = request->header.find("Range"); range_it != request->header.end()) {
      range_view = range_it->second;
    }

    auto prep = prepare_http_download(id, index_view, range_view);
    if (!prep.ready) {
      *response << "HTTP/1.1 " << prep.status_text << "\r\n"
                << "Content-Type: application/json\r\n"
                << "Cache-Control: no-store\r\n";
      if (prep.status_code == 416) {
        *response << "Content-Range: bytes */" << prep.total_size << "\r\n";
      }
      *response << "Content-Length: " << prep.error_body.size() << "\r\n"
                << "\r\n"
                << prep.error_body;
      return;
    }

    *response << "HTTP/1.1 " << prep.status_text << "\r\n"
              << "Content-Type: application/octet-stream\r\n"
              << "Content-Length: " << prep.remaining << "\r\n"
              << "Accept-Ranges: bytes\r\n"
              << "X-Content-Type-Options: nosniff\r\n"
              << "Cache-Control: no-store\r\n";
    if (prep.offset != 0) {
      *response << "Content-Range: bytes " << prep.offset << "-" << (prep.total_size - 1) << "/" << prep.total_size << "\r\n";
    }
    *response << "\r\n";

    if (prep.remaining == 0) {
      return;
    }

    auto state = std::make_shared<detail::download_stream_state_t>();
    state->file = std::move(prep.file);
    state->buffer.resize(kDownloadChunkBytes);
    state->offset = prep.offset;
    state->remaining = prep.remaining;

    auto sender = std::make_shared<detail::download_chunk_sender_t<RespPtr>>();
    sender->weak_response = response;
    sender->state = std::move(state);
    response->send([sender](const auto &ec) {
      sender->on_sent(ec);
    });
  }

  /// Register GET /api/v1/file-transfer/<id>/<index> and GET /api/v1/file-transfer/<id> on a paired HTTP/HTTPS server.
  template<typename Server>
  void register_download_routes(Server &server) {
    server.resource[kDownloadRoute]["GET"] = [](auto resp, auto req) {
      serve_download(std::move(resp), std::move(req));
    };
    server.resource[kSingleFileRoute]["GET"] = [](auto resp, auto req) {
      serve_download(std::move(resp), std::move(req));
    };
  }

#if defined(__APPLE__) && defined(SUNSHINE_TESTS)
  /// Test helper implemented in clipboard.mm: writes file URLs onto a private unique NSPasteboard and extracts them.
  std::optional<std::vector<std::string>> test_extract_pasteboard_file_paths(
    const std::vector<std::string> &paths,
    bool use_file_reference_urls = false
  );
#endif
}  // namespace clipboard_file_offer
