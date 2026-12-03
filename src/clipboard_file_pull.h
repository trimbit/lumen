/**
 * @file src/clipboard_file_pull.h
 * @brief Files copied on a paired client, pulled chunk-by-chunk via clipboard kind 5 + nvhttp chunk POST.
 */
#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace clipboard_file_pull {
  /// Clipboard frame kind for a chunk pull request (host -> client).
  constexpr std::uint8_t kKindPull = 5;
  /// Largest chunk requested per ticket.
  constexpr std::uint64_t kMaxChunk = 4 * 1024 * 1024;
  /// Base timeout before upload-rate allowance.
  constexpr std::chrono::seconds kChunkTimeout {30};
  /// Minimum upload bandwidth assumed when scaling timeout for chunk length (64 KiB/s).
  constexpr std::uint64_t kMinUploadBytesPerSecond = 64 * 1024;
  /// Maximum concurrent in-flight chunk tickets across all sessions.
  constexpr std::size_t kMaxPending = 32;
  /// Safety bounds for automatic inbound kind 4 staging on macOS.
  constexpr std::size_t kMaxInboundEntries = 1000;
  constexpr std::uint64_t kMaxInboundTotalBytes = 100ULL * 1024 * 1024;
  constexpr std::size_t kMaxStagedOffers = 4;

  /// Paired nvhttp route pattern for client chunk responses.
  inline constexpr const char *kChunkRoute = "^/api/v1/file-transfer/chunk/([0-9a-f]{32})$";

  struct chunk_result_t {
    bool ok = false;
    int status = 200;
    std::string error;
    std::string data;
  };

  using chunk_callback_t = std::function<void(chunk_result_t)>;

  /// Hooks into session/clipboard transport (tests replace them).
  struct hooks_t {
    std::function<std::optional<std::string>(std::uint64_t sid)> session_client;
    std::function<void(std::uint64_t sid, std::vector<std::uint8_t> payload)> send;
    std::chrono::milliseconds chunk_timeout {0};
    bool reap = true;
  };

  void set_hooks(hooks_t hooks);
  void clear();
  void session_stopped(std::uint64_t sid);
  [[nodiscard]] std::size_t pending_count();

  std::chrono::milliseconds chunk_deadline(
    std::uint64_t length,
    std::chrono::milliseconds base = kChunkTimeout
  );

  /// Build the version 1 clipboard kind 5 pull frame.
  std::vector<std::uint8_t> make_pull_frame(
    std::string_view ticket,
    std::string_view id,
    std::uint32_t index,
    std::uint64_t offset,
    std::uint64_t length
  );

  /// Request a chunk asynchronously; `on_complete` fires when the chunk arrives, errors, times out, or cancels.
  /// Returns the generated 32-hex ticket when queued, or empty string if rejected synchronously.
  std::string request_chunk(
    std::uint64_t sid,
    std::string_view offer_id,
    std::uint32_t index,
    std::uint64_t offset,
    std::uint64_t length,
    chunk_callback_t on_complete
  );

  /// Remove a pending ticket from the in-flight table without invoking its callback.
  bool cancel_ticket(std::string_view ticket);

  /// Synchronous wrapper around `request_chunk` that honors an optional cancellation flag.
  chunk_result_t pull_chunk_sync(
    std::uint64_t sid,
    std::string_view offer_id,
    std::uint32_t index,
    std::uint64_t offset,
    std::uint64_t length,
    const std::atomic_bool *cancel = nullptr
  );

  struct http_reply_t {
    int status = 204;
    std::string status_text = "204 No Content";
    std::string body;
    bool is_json = false;
  };

  /// Transport-independent handler for POST /api/v1/file-transfer/chunk/<ticket>.
  http_reply_t handle_chunk_request(
    std::string_view client_uuid,
    std::string_view ticket,
    std::optional<std::string_view> error_header,
    std::string body
  );

  /// Serve POST /api/v1/file-transfer/chunk/<ticket> on a Simple-Web-Server instance.
  template<typename RespPtr, typename ReqPtr>
  void serve_chunk(RespPtr response, ReqPtr request, std::string client_uuid) {
    const auto reply_http = [&response](const http_reply_t &reply) {
      *response << "HTTP/1.1 " << reply.status_text << "\r\n"
                << "Cache-Control: no-store\r\n";
      if (reply.is_json) {
        *response << "Content-Type: application/json\r\n";
      }
      if (reply.status == 204) {
        *response << "\r\n";
      } else {
        *response << "Content-Length: " << reply.body.size() << "\r\n"
                  << "\r\n"
                  << reply.body;
      }
    };

    if (!request || request->path_match.size() < 2) {
      reply_http({404, "404 Not Found", "{\"error\":\"not_found\"}", true});
      return;
    }

    if (const auto len_it = request->header.find("Content-Length"); len_it != request->header.end()) {
      std::uint64_t content_len = 0;
      try {
        std::size_t consumed = 0;
        content_len = std::stoull(len_it->second, &consumed);
        if (consumed != len_it->second.size()) {
          content_len = kMaxChunk + 1;
        }
      } catch (...) {
        content_len = kMaxChunk + 1;
      }
      if (content_len > kMaxChunk) {
        reply_http({413, "413 Payload Too Large", "{\"error\":\"too_long\"}", true});
        return;
      }
    }

    std::optional<std::string> err_storage;
    std::optional<std::string_view> err_view;
    if (const auto err_it = request->header.find("X-File-Transfer-Error"); err_it != request->header.end()) {
      err_storage = err_it->second;
      err_view = *err_storage;
    }

    if (request->content.size() > kMaxChunk) {
      reply_http({413, "413 Payload Too Large", "{\"error\":\"too_long\"}", true});
      return;
    }

    const auto reply = handle_chunk_request(
      client_uuid,
      request->path_match[1].str(),
      err_view,
      request->content.string()
    );
    reply_http(reply);
  }

  template<typename Server, typename ClientUuidFn>
  void register_chunk_route(Server &server, ClientUuidFn &&client_uuid_fn) {
    server.resource[kChunkRoute]["POST"] = [fn = std::forward<ClientUuidFn>(client_uuid_fn)](auto resp, auto req) {
      std::string uuid = fn(req);
      serve_chunk(std::move(resp), std::move(req), std::move(uuid));
    };
  }

  struct inbound_entry_t {
    std::string path;
    std::uint64_t size = 0;
    bool dir = false;
    std::int64_t mtime = 0;
    std::vector<std::string> segments;
  };

  struct inbound_offer_t {
    std::string id;
    std::vector<inbound_entry_t> entries;
    std::uint64_t total_size = 0;
  };

  struct inbound_parse_result_t {
    std::optional<inbound_offer_t> offer;
    std::string error;
  };

  /// Parse and validate an inbound kind 4 JSON offer (rejects traversal, symlinks, bad UTF-8, or oversized totals).
  inbound_parse_result_t parse_inbound_offer(
    std::string_view payload,
    std::size_t max_entries = kMaxInboundEntries,
    std::uint64_t max_total_bytes = kMaxInboundTotalBytes
  );

  struct stage_result_t {
    bool ok = false;
    std::filesystem::path offer_dir;
    std::vector<std::string> top_level_paths;
    std::string error;
  };

  /// Default per-user temporary staging directory for inbound file offers.
  std::filesystem::path default_staging_root();

  /// Pull all files of a validated inbound offer into `staging_root/<offer.id>` and return top-level local paths.
  stage_result_t stage_inbound_offer(
    std::uint64_t sid,
    const inbound_offer_t &offer,
    const std::filesystem::path &staging_root,
    const std::atomic_bool *cancel = nullptr
  );

  /// Remove expired or excess staged offer subdirectories under `staging_root`.
  void sweep_staged_offers(
    const std::filesystem::path &staging_root,
    std::chrono::seconds ttl = std::chrono::hours(1),
    std::size_t max_keep = kMaxStagedOffers
  );
}  // namespace clipboard_file_pull
