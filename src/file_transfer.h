/**
 * @file src/file_transfer.h
 * @brief Sandboxed HTTPS file browsing, chunked upload, and streaming download for Web UI.
 */
#pragma once

// standard includes
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

// lib includes
#include <nlohmann/json.hpp>

namespace file_transfer {
  inline constexpr std::uint64_t MAX_FILE_SIZE = 100ULL * 1024 * 1024;  // 100 MiB
  inline constexpr std::size_t DEFAULT_CHUNK_SIZE = 4 * 1024 * 1024;  // 4 MiB
  inline constexpr std::size_t MAX_CHUNK_SIZE = 8 * 1024 * 1024;  // 8 MiB
  inline constexpr std::size_t DOWNLOAD_CHUNK_SIZE = 256 * 1024;  // 256 KiB
  inline constexpr std::size_t MAX_ACTIVE_UPLOADS = 4;
  inline constexpr std::chrono::minutes UPLOAD_SESSION_TTL {10};
  inline constexpr std::chrono::minutes UPLOAD_SESSION_MAX_LIFETIME {30};
  inline constexpr std::size_t MAX_LIST_ENTRIES = 4000;
  inline constexpr std::string_view DEFAULT_SUBDIR = "Downloads/lumen/webplay";

  struct api_result_t {
    int http_status = 200;
    nlohmann::json body;
  };

  struct download_info_t {
    bool ok = false;
    int http_status = 200;
    std::string error;
    std::filesystem::path full_path;
    std::string filename;
    std::uint64_t size = 0;
#ifndef _WIN32
    std::shared_ptr<int> fd;
#endif
  };

  /**
   * @brief Build a safe RFC 5987 Content-Disposition attachment header value.
   */
  std::string content_disposition_attachment(std::string_view filename);

  /**
   * @brief Resolve the default sandbox root directory (typically $HOME).
   */
  std::filesystem::path default_root_dir();

  /**
   * @brief Validate a single leaf filename (rejects separators, traversal, control chars, reserved prefixes).
   */
  bool is_valid_filename(std::string_view filename);

  /**
   * @brief Core sandboxed file transfer service. Instantiable with a custom root for unit tests.
   */
  class transfer_service_t {
  public:
    explicit transfer_service_t(
      std::filesystem::path root_dir,
      std::uint64_t max_file_size = MAX_FILE_SIZE,
      std::chrono::milliseconds session_ttl = UPLOAD_SESSION_TTL,
      std::chrono::milliseconds max_session_lifetime = UPLOAD_SESSION_MAX_LIFETIME
    );

    ~transfer_service_t();

    transfer_service_t(const transfer_service_t &) = delete;
    transfer_service_t &operator=(const transfer_service_t &) = delete;

    const std::filesystem::path &root_dir() const noexcept {
      return root_dir_;
    }

    /**
     * @brief Configure the default transfer/upload directory (empty resets to ~/Downloads/lumen/webplay).
     * Creates the directory if needed inside the sandbox root.
     */
    api_result_t set_default_dir(std::string_view raw_dir);

    /**
     * @brief Return the current configured default directory string (empty means built-in default).
     */
    std::string configured_default_dir() const;

    /**
     * @brief List entries in a sandboxed directory (defaulting to configured default dir if empty).
     */
    api_result_t list_directory(std::string_view raw_path, bool include_hidden = false) const;

    /**
     * @brief Validate and collect metadata for streaming a file download.
     */
    download_info_t prepare_download(std::string_view raw_path) const;

    /**
     * @brief Initialize a chunked upload session and create its .part staging file.
     */
    api_result_t init_upload(std::string_view raw_dir, std::string_view filename, std::uint64_t total_size);

    /**
     * @brief Write a binary chunk into an active upload session at the given byte offset.
     */
    api_result_t write_chunk(std::string_view upload_id, std::uint64_t offset, const char *data, std::size_t length);

    /**
     * @brief Finalize an upload, atomically moving the .part file to a non-overwriting destination name.
     */
    api_result_t finish_upload(std::string_view upload_id);

    /**
     * @brief Abort an upload session and delete its .part file.
     */
    api_result_t abort_upload(std::string_view upload_id);

    /**
     * @brief Remove expired upload sessions and their temporary .part files.
     */
    std::size_t prune_expired();

    /**
     * @brief Remove untracked orphaned .lumen_upload_*.part files from the default upload directory.
     */
    std::size_t cleanup_orphaned_part_files();

    /**
     * @brief Abort and clean up all active upload sessions (called on server shutdown).
     */
    void cleanup_all();

  private:
    struct upload_session_t {
      std::string id;
      std::filesystem::path target_dir;
      std::string filename;
      std::filesystem::path temp_path;
      std::uint64_t total_size = 0;
      std::uint64_t received_bytes = 0;
      std::chrono::steady_clock::time_point created_at;
      std::chrono::steady_clock::time_point last_activity;
#ifndef _WIN32
      int fd = -1;
#else
      std::fstream stream;
#endif
      std::mutex mutex;
      bool finalized = false;
    };

    struct resolved_path_t {
      bool ok = false;
      int http_status = 400;
      std::string error;
      std::filesystem::path full_path;
      std::filesystem::path rel_path;
    };

    resolved_path_t resolve_existing_path(std::string_view raw_path) const;
    resolved_path_t resolve_or_create_dir(std::string_view raw_path) const;
    std::filesystem::path ensure_default_dir() const;
    bool is_within_root(const std::filesystem::path &canonical_target) const;
    bool is_blocked_relative_path(const std::filesystem::path &rel_path) const;
    bool is_blocked_dynamic_path(const std::filesystem::path &canonical_target) const;
    bool is_blocked_path(const std::filesystem::path &canonical_target, const std::filesystem::path &rel_path) const;
    bool is_write_blocked_path(const std::filesystem::path &canonical_target, const std::filesystem::path &rel_path) const;
    bool is_session_expired_locked(const upload_session_t &session, std::chrono::steady_clock::time_point now) const;
    static void close_session_handle_locked(upload_session_t &session);
    static bool is_session_handle_open_locked(const upload_session_t &session);
    std::filesystem::path move_temp_to_unique_target(
      const std::filesystem::path &temp_path,
      const std::filesystem::path &dir,
      std::string_view filename,
      std::error_code &ec
    ) const;
    std::size_t prune_expired_locked(std::chrono::steady_clock::time_point now);
    static void remove_temp_file(const std::filesystem::path &temp_path);

    std::filesystem::path root_dir_;
    std::uint64_t max_file_size_;
    std::chrono::milliseconds session_ttl_;
    std::chrono::milliseconds max_session_lifetime_;

    mutable std::mutex config_mutex_;
    std::string custom_default_dir_;

    mutable std::mutex sessions_mutex_;
    std::unordered_map<std::string, std::shared_ptr<upload_session_t>> sessions_;
  };

  /**
   * @brief Global singleton service rooted at the current user's home directory.
   */
  transfer_service_t &default_service();
}  // namespace file_transfer
