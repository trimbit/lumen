/**
 * @file src/web_files/web_files.h
 * @brief Sandboxed HTTPS file browsing, chunked upload, and streaming download for Web Play UI.
 */
#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
  #include <windows.h>
#endif

#include <nlohmann/json.hpp>

namespace web_files {
  inline constexpr std::uint64_t MAX_FILE_SIZE = 100ULL * 1024 * 1024;  // 100 MiB
  inline constexpr std::size_t DEFAULT_CHUNK_SIZE = 4 * 1024 * 1024;  // 4 MiB
  inline constexpr std::size_t MAX_CHUNK_SIZE = 8 * 1024 * 1024;  // 8 MiB
  inline constexpr std::size_t DOWNLOAD_CHUNK_SIZE = 256 * 1024;  // 256 KiB
  inline constexpr std::size_t MAX_ACTIVE_UPLOADS = 4;
  inline constexpr std::chrono::minutes UPLOAD_SESSION_TTL { 10 };
  inline constexpr std::chrono::minutes UPLOAD_SESSION_MAX_LIFETIME { 30 };
  inline constexpr std::size_t MAX_LIST_ENTRIES = 4000;
  inline constexpr std::string_view DEFAULT_SUBDIR = "Downloads/lumen/webplay";
  inline constexpr std::string_view DEFAULT_SANDBOX_ROOT_SUBDIR = "Downloads/Lumen";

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
#ifdef _WIN32
    using native_handle_t = void *;  // HANDLE
    native_handle_t native_handle = INVALID_HANDLE_VALUE;
#else
    using native_handle_t = int;
    native_handle_t native_handle = -1;
#endif

    download_info_t() = default;
    ~download_info_t();
    download_info_t(const download_info_t &) = delete;
    download_info_t &operator=(const download_info_t &) = delete;
    download_info_t(download_info_t &&other) noexcept;
    download_info_t &operator=(download_info_t &&other) noexcept;

    /**
     * @brief Transfer ownership of the opened native file descriptor/HANDLE to caller (e.g., Beast write_native_file).
     */
    native_handle_t
    release_native_handle() noexcept;
  };

  /**
   * @brief Convert a UTF-8 string into a filesystem path (returns empty path on invalid UTF-8).
   */
  std::filesystem::path
  path_from_utf8(std::string_view utf8);

  /**
   * @brief Build a safe RFC 5987 Content-Disposition attachment header value.
   */
  std::string
  content_disposition_attachment(std::string_view filename);

  /**
   * @brief Resolve the default sandbox root directory from explicit environment candidates.
   */
  std::filesystem::path
  resolve_default_root_from_env(
    std::string_view userprofile,
    std::string_view homedrive,
    std::string_view homepath,
    std::string_view home,
    const std::filesystem::path &appdata_fallback
  );

  /**
   * @brief Resolve the default sandbox root directory (~/Downloads/Lumen by default, or full home when allow_home is true).
   */
  std::filesystem::path
  default_root_dir(bool allow_home = false);

  /**
   * @brief Validate a single leaf filename (rejects separators, traversal, dotfiles,
   *        Windows reserved device names, forbidden characters, and staging names).
   */
  bool
  is_valid_filename(std::string_view filename);

  /**
   * @brief Core sandboxed file transfer service. Instantiable with a custom root for unit tests.
   */
  class transfer_service_t {
  public:
    explicit transfer_service_t(
      std::filesystem::path root_dir,
      std::uint64_t max_file_size = MAX_FILE_SIZE,
      std::chrono::milliseconds session_ttl = UPLOAD_SESSION_TTL,
      std::chrono::milliseconds max_session_lifetime = UPLOAD_SESSION_MAX_LIFETIME,
      std::string default_subdir = std::string(DEFAULT_SUBDIR)
    );

    ~transfer_service_t();

    transfer_service_t(const transfer_service_t &) = delete;
    transfer_service_t &operator=(const transfer_service_t &) = delete;

    using extra_blocked_paths_provider_t = std::function<std::vector<std::filesystem::path>()>;

    std::filesystem::path
    root_dir() const;

    /**
     * @brief Update the sandbox root directory and built-in default subdirectory.
     */
    void
    set_root_dir(std::filesystem::path root_dir, std::string default_subdir = std::string(DEFAULT_SUBDIR));

    /**
     * @brief Set static extra sensitive paths (files or directories) to block in addition to built-in rules and appdata.
     */
    void
    set_extra_blocked_paths(std::vector<std::filesystem::path> paths);

    /**
     * @brief Set a dynamic provider returning host-specific sensitive paths (e.g., config/cert/state files).
     */
    void
    set_extra_blocked_paths_provider(extra_blocked_paths_provider_t provider);

    /**
     * @brief Return true if a dynamic extra blocked paths provider has been registered.
     */
    bool
    has_extra_blocked_paths_provider() const;

    api_result_t
    set_default_dir(std::string_view raw_dir);

    /**
     * @brief Seed initial configured default directory from loaded config without mutating disk until needed.
     */
    void
    seed_configured_default_dir(std::string_view raw_dir);

    /**
     * @brief Restore previously configured default directory (including clearing to empty on rollback).
     */
    void
    restore_configured_default_dir(std::string_view raw_dir);

    std::string
    configured_default_dir() const;

    api_result_t
    list_directory(std::string_view raw_path, bool include_hidden = false) const;

    download_info_t
    prepare_download(std::string_view raw_path) const;

    api_result_t
    init_upload(std::string_view raw_dir, std::string_view filename, std::uint64_t total_size);

    api_result_t
    write_chunk(std::string_view upload_id, std::uint64_t offset, const char *data, std::size_t length);

    api_result_t
    finish_upload(std::string_view upload_id);

    api_result_t
    abort_upload(std::string_view upload_id);

    std::size_t
    prune_expired();

    std::size_t
    cleanup_orphaned_part_files();

    void
    cleanup_all();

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
#ifdef _WIN32
      HANDLE handle = INVALID_HANDLE_VALUE;
#else
      int fd = -1;
#endif
      std::mutex mutex;
      bool finalized = false;
    };

    struct root_config_snapshot_t {
      std::filesystem::path root_dir;
      std::string default_subdir;
    };

    struct resolved_path_t {
      bool ok = false;
      int http_status = 400;
      std::string error;
      std::filesystem::path full_path;
      std::filesystem::path rel_path;
    };

    root_config_snapshot_t
    snapshot_root_config() const;

    resolved_path_t
    resolve_existing_path(std::string_view raw_path) const;
    resolved_path_t
    resolve_or_create_dir(std::string_view raw_path) const;
    std::filesystem::path
    ensure_default_dir() const;
    bool
    is_within_root(const std::filesystem::path &canonical_target) const;
    bool
    is_blocked_relative_path(const std::filesystem::path &rel_path) const;
    bool
    is_blocked_dynamic_path(const std::filesystem::path &canonical_target) const;
    bool
    is_blocked_path(const std::filesystem::path &canonical_target, const std::filesystem::path &rel_path) const;
    bool
    is_write_blocked_path(const std::filesystem::path &canonical_target, const std::filesystem::path &rel_path) const;
    bool
    is_session_expired_locked(const upload_session_t &session, std::chrono::steady_clock::time_point now) const;
    static void
    close_session_handle_locked(upload_session_t &session);
    static bool
    is_session_handle_open_locked(const upload_session_t &session);
    std::filesystem::path
    move_temp_to_unique_target(
      const std::filesystem::path &temp_path,
      const std::filesystem::path &dir,
      std::string_view filename,
      std::error_code &ec
    ) const;
    std::size_t
    prune_expired_locked(std::chrono::steady_clock::time_point now);
    static void
    remove_temp_file(const std::filesystem::path &temp_path);

    std::filesystem::path root_dir_;
    std::string default_subdir_;
    std::uint64_t max_file_size_;
    std::chrono::milliseconds session_ttl_;
    std::chrono::milliseconds max_session_lifetime_;

    mutable std::mutex config_mutex_;
    std::string custom_default_dir_;
    std::vector<std::filesystem::path> extra_blocked_paths_;
    extra_blocked_paths_provider_t extra_blocked_paths_provider_;

    mutable std::mutex sessions_mutex_;
    std::unordered_map<std::string, std::shared_ptr<upload_session_t>> sessions_;
  };

  /**
   * @brief Global singleton service rooted at the current user's home/USERPROFILE directory.
   */
  transfer_service_t &
  default_service();
}  // namespace web_files
