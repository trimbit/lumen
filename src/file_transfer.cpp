/**
 * @file src/file_transfer.cpp
 * @brief Sandboxed HTTPS file browsing, chunked upload, and streaming download for Web UI.
 */

// standard includes
#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <unordered_set>
#include <vector>

#ifndef _WIN32
  #include <fcntl.h>
  #include <sys/stat.h>
  #include <unistd.h>
#endif
#ifdef __APPLE__
  #include <sys/stdio.h>
#endif

// local includes
#include "config.h"
#include "confighttp.h"
#include "file_transfer.h"
#include "logging.h"
#include "platform/common.h"

using namespace std::literals;

namespace file_transfer {
  namespace fs = std::filesystem;

  namespace {
    constexpr std::string_view TEMP_PREFIX = ".lumen_upload_";
    constexpr std::string_view TEMP_SUFFIX = ".part";

    std::string trim_ascii(std::string_view input) {
      std::size_t start = 0;
      while (start < input.size() && std::isspace(static_cast<unsigned char>(input[start]))) {
        ++start;
      }
      std::size_t end = input.size();
      while (end > start && std::isspace(static_cast<unsigned char>(input[end - 1]))) {
        --end;
      }
      return std::string(input.substr(start, end - start));
    }

    std::string to_lower_ascii(std::string_view input) {
      std::string out;
      out.reserve(input.size());
      for (unsigned char c : input) {
        out.push_back(static_cast<char>(std::tolower(c)));
      }
      return out;
    }

    bool has_control_chars(std::string_view input) {
      for (unsigned char c : input) {
        if (c < 0x20 || c == 0x7F) {
          return true;
        }
      }
      return false;
    }

    bool is_same_or_descendant_path(const fs::path &base, const fs::path &target) {
      auto base_it = base.begin();
      auto target_it = target.begin();
      for (; base_it != base.end(); ++base_it, ++target_it) {
        if (target_it == target.end()) {
          return false;
        }
#if defined(__APPLE__) || defined(_WIN32)
        if (to_lower_ascii(base_it->string()) != to_lower_ascii(target_it->string())) {
          return false;
        }
#else
        if (*base_it != *target_it) {
          return false;
        }
#endif
      }
      return true;
    }

    bool is_valid_utf8(std::string_view s) {
      std::size_t i = 0;
      const std::size_t n = s.size();
      while (i < n) {
        const auto c = static_cast<unsigned char>(s[i]);
        if (c <= 0x7F) {
          ++i;
        } else if ((c & 0xE0) == 0xC0) {
          if (i + 1 >= n || (static_cast<unsigned char>(s[i + 1]) & 0xC0) != 0x80 || c < 0xC2) {
            return false;
          }
          i += 2;
        } else if ((c & 0xF0) == 0xE0) {
          if (i + 2 >= n) {
            return false;
          }
          const auto c1 = static_cast<unsigned char>(s[i + 1]);
          const auto c2 = static_cast<unsigned char>(s[i + 2]);
          if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80) {
            return false;
          }
          if ((c == 0xE0 && c1 < 0xA0) || (c == 0xED && c1 >= 0xA0)) {
            return false;
          }
          i += 3;
        } else if ((c & 0xF8) == 0xF0) {
          if (i + 3 >= n) {
            return false;
          }
          const auto c1 = static_cast<unsigned char>(s[i + 1]);
          const auto c2 = static_cast<unsigned char>(s[i + 2]);
          const auto c3 = static_cast<unsigned char>(s[i + 3]);
          if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80 || (c3 & 0xC0) != 0x80) {
            return false;
          }
          if ((c == 0xF0 && c1 < 0x90) || (c == 0xF4 && c1 >= 0x90) || c > 0xF4) {
            return false;
          }
          i += 4;
        } else {
          return false;
        }
      }
      return true;
    }

    std::string generate_upload_id() {
      static constexpr char HEX[] = "0123456789abcdef";
      std::random_device rd;
      std::array<std::uint32_t, 4> words {rd(), rd(), rd(), rd()};
      std::string id;
      id.reserve(32);
      for (std::uint32_t w : words) {
        for (int shift = 28; shift >= 0; shift -= 4) {
          id.push_back(HEX[(w >> shift) & 0xF]);
        }
      }
      return id;
    }

    std::int64_t file_time_to_epoch_ms(fs::file_time_type ftime) {
      const auto approx_sys = std::chrono::time_point_cast<std::chrono::milliseconds>(
        ftime - fs::file_time_type::clock::now() + std::chrono::system_clock::now()
      );
      return static_cast<std::int64_t>(approx_sys.time_since_epoch().count());
    }

    api_result_t make_error(int status, std::string message) {
      return api_result_t {
        status,
        nlohmann::json {
          {"status", false},
          {"error", std::move(message)},
        },
      };
    }

    bool is_temp_part_name(std::string_view name) {
      return name.size() > TEMP_PREFIX.size() + TEMP_SUFFIX.size() &&
             name.starts_with(TEMP_PREFIX) &&
             name.ends_with(TEMP_SUFFIX);
    }

    std::string percent_encode_rfc5987(std::string_view input) {
      static constexpr char HEX[] = "0123456789ABCDEF";
      std::string out;
      out.reserve(input.size() * 3);
      for (unsigned char c : input) {
        const bool unreserved =
          (c >= 'A' && c <= 'Z') ||
          (c >= 'a' && c <= 'z') ||
          (c >= '0' && c <= '9') ||
          c == '!' || c == '#' || c == '$' || c == '&' || c == '+' ||
          c == '-' || c == '.' || c == '^' || c == '_' || c == '`' ||
          c == '|' || c == '~';
        if (unreserved) {
          out.push_back(static_cast<char>(c));
        } else {
          out.push_back('%');
          out.push_back(HEX[(c >> 4) & 0xF]);
          out.push_back(HEX[c & 0xF]);
        }
      }
      return out;
    }

    std::string ascii_filename_fallback(std::string_view filename) {
      std::string out;
      out.reserve(filename.size());
      for (unsigned char c : filename) {
        if (c >= 0x20 && c < 0x7F && c != '"' && c != '\\' && c != ';') {
          out.push_back(static_cast<char>(c));
        } else if (c >= 0x80) {
          out.push_back('_');
        }
      }
      if (out.empty() || std::all_of(out.begin(), out.end(), [](char c) { return c == '_' || c == '.'; })) {
        return "download";
      }
      return out;
    }

    std::vector<std::string> split_lowercase_segments(const fs::path &rel_path) {
      std::vector<std::string> segments;
      for (const auto &part : rel_path) {
        const auto s = part.string();
        if (s.empty() || s == ".") {
          continue;
        }
        segments.push_back(to_lower_ascii(s));
      }
      return segments;
    }

    bool matches_prefix(const std::vector<std::string> &segments, std::initializer_list<std::string_view> prefix) {
      if (segments.size() < prefix.size()) {
        return false;
      }
      std::size_t idx = 0;
      for (std::string_view expected : prefix) {
        if (segments[idx++] != expected) {
          return false;
        }
      }
      return true;
    }
  }  // namespace

  std::string content_disposition_attachment(std::string_view filename) {
    const auto fallback = ascii_filename_fallback(filename);
    const auto encoded = percent_encode_rfc5987(filename);
    return "attachment; filename=\"" + fallback + "\"; filename*=UTF-8''" + encoded;
  }

  fs::path default_root_dir() {
    std::error_code ec;
    if (const char *home = std::getenv("HOME"); home && home[0] != '\0') {
      auto canonical = fs::weakly_canonical(fs::path(home), ec);
      if (!ec && !canonical.empty()) {
        return canonical;
      }
      return fs::path(home);
    }
    auto fallback = platf::appdata().parent_path();
    auto canonical = fs::weakly_canonical(fallback, ec);
    return (!ec && !canonical.empty()) ? canonical : fallback;
  }

  bool is_valid_filename(std::string_view filename) {
    if (filename.empty() || filename.size() > 255) {
      return false;
    }
    if (filename == "." || filename == "..") {
      return false;
    }
    // Reject hidden dotfiles (e.g. .zshenv, .bashrc, .gitconfig, .lumen_upload_*.part) for upload safety.
    if (filename.front() == '.') {
      return false;
    }
    if (filename.starts_with(TEMP_PREFIX)) {
      return false;
    }
    if (!is_valid_utf8(filename)) {
      return false;
    }
    for (unsigned char c : filename) {
      if (c < 0x20 || c == 0x7F || c == '/' || c == '\\') {
        return false;
      }
    }
    return true;
  }

  transfer_service_t::transfer_service_t(
    fs::path root_dir,
    std::uint64_t max_file_size,
    std::chrono::milliseconds session_ttl,
    std::chrono::milliseconds max_session_lifetime
  ):
      max_file_size_(max_file_size),
      session_ttl_(session_ttl),
      max_session_lifetime_(std::max(session_ttl, max_session_lifetime)) {
    std::error_code ec;
    auto canonical = fs::weakly_canonical(root_dir, ec);
    root_dir_ = (!ec && !canonical.empty()) ? std::move(canonical) : std::move(root_dir);
  }

  transfer_service_t::~transfer_service_t() {
    cleanup_all();
  }

  bool transfer_service_t::is_within_root(const fs::path &canonical_target) const {
    auto root_it = root_dir_.begin();
    auto target_it = canonical_target.begin();
    for (; root_it != root_dir_.end(); ++root_it, ++target_it) {
      if (target_it == canonical_target.end() || *root_it != *target_it) {
        return false;
      }
    }
    return true;
  }

  bool transfer_service_t::is_blocked_relative_path(const fs::path &rel_path) const {
    const auto segments = split_lowercase_segments(rel_path);
    if (segments.empty()) {
      return false;
    }
    return matches_prefix(segments, {".ssh"}) ||
           matches_prefix(segments, {".gnupg"}) ||
           matches_prefix(segments, {".aws"}) ||
           matches_prefix(segments, {".kube"}) ||
           matches_prefix(segments, {".docker"}) ||
           matches_prefix(segments, {".netrc"}) ||
           matches_prefix(segments, {".git-credentials"}) ||
           matches_prefix(segments, {".npmrc"}) ||
           matches_prefix(segments, {".pypirc"}) ||
           matches_prefix(segments, {".password-store"}) ||
           matches_prefix(segments, {".azure"}) ||
           matches_prefix(segments, {".zsh_history"}) ||
           matches_prefix(segments, {".bash_history"}) ||
           matches_prefix(segments, {".sh_history"}) ||
           matches_prefix(segments, {".cargo", "credentials"}) ||
           matches_prefix(segments, {".cargo", "credentials.toml"}) ||
           matches_prefix(segments, {".config", "sunshine"}) ||
           matches_prefix(segments, {".config", "gcloud"}) ||
           matches_prefix(segments, {".config", "gh"}) ||
           matches_prefix(segments, {".config", "op"}) ||
           matches_prefix(segments, {".local", "share", "lumen"}) ||
           matches_prefix(segments, {"library", "keychains"}) ||
           matches_prefix(segments, {"library", "launchagents"}) ||
           matches_prefix(segments, {"library", "launchdaemons"}) ||
           matches_prefix(segments, {"library", "cookies"}) ||
           matches_prefix(segments, {"library", "mail"}) ||
           matches_prefix(segments, {"library", "messages"}) ||
           matches_prefix(segments, {"library", "safari"}) ||
           matches_prefix(segments, {"library", "application support", "lumen"}) ||
           matches_prefix(segments, {"library", "application support", "sunshine"});
  }

  bool transfer_service_t::is_blocked_dynamic_path(const fs::path &canonical_target) const {
    const fs::path appdata = platf::appdata();
    const std::array<fs::path, 9> dynamic_paths {{
      appdata,
      fs::path(config::sunshine.credentials_file),
      confighttp::session_store_path(),
      fs::path(config::sunshine.config_file),
      fs::path(config::nvhttp.file_state),
      fs::path(config::nvhttp.pkey),
      fs::path(config::nvhttp.cert),
      fs::path(config::nvhttp.web_pkey),
      fs::path(config::nvhttp.web_cert),
    }};

    for (const auto &raw_entry : dynamic_paths) {
      if (raw_entry.empty()) {
        continue;
      }
      fs::path candidate = raw_entry;
      if (candidate.is_relative()) {
        if (appdata.empty()) {
          continue;
        }
        candidate = appdata / candidate;
      }
      std::error_code ec;
      const auto canon = fs::weakly_canonical(candidate, ec);
      if (ec || canon.empty() || canon == root_dir_ || !is_within_root(canon)) {
        continue;
      }
      if (is_same_or_descendant_path(canon, canonical_target)) {
        return true;
      }
    }
    return false;
  }

  bool transfer_service_t::is_blocked_path(const fs::path &canonical_target, const fs::path &rel_path) const {
    return is_blocked_relative_path(rel_path) || is_blocked_dynamic_path(canonical_target);
  }

  bool transfer_service_t::is_write_blocked_path(const fs::path &canonical_target, const fs::path &rel_path) const {
    if (is_blocked_path(canonical_target, rel_path)) {
      return true;
    }
    const auto segments = split_lowercase_segments(rel_path);
    return matches_prefix(segments, {"library"});
  }

  transfer_service_t::resolved_path_t transfer_service_t::resolve_or_create_dir(std::string_view raw_path) const {
    resolved_path_t res;
    if (has_control_chars(raw_path) || raw_path.find('#') != std::string_view::npos) {
      res.http_status = 400;
      res.error = "Invalid path";
      return res;
    }

    const std::string trimmed = trim_ascii(raw_path);
    fs::path candidate;
    if (trimmed.empty()) {
      candidate = root_dir_ / fs::path(DEFAULT_SUBDIR);
    } else if (trimmed == "~") {
      candidate = root_dir_;
    } else if (trimmed.starts_with("~/")) {
      candidate = root_dir_ / fs::path(trimmed.substr(2));
    } else {
      fs::path p(trimmed);
      candidate = p.is_absolute() ? std::move(p) : (root_dir_ / p);
    }

    // Walk up to the nearest existing ancestor to catch broken symlinks before weakly_canonical.
    std::error_code ec;
    for (fs::path probe = candidate; !probe.empty();) {
      ec.clear();
      const auto sym_status = fs::symlink_status(probe, ec);
      if (!ec && fs::exists(sym_status)) {
        if (fs::is_symlink(sym_status)) {
          const auto target_status = fs::status(probe, ec);
          if (ec || !fs::exists(target_status)) {
            res.http_status = 403;
            res.error = "Broken symlink is not allowed";
            return res;
          }
        }
        break;
      }
      const auto parent = probe.parent_path();
      if (parent == probe) {
        break;
      }
      probe = parent;
    }

    ec.clear();
    const auto weak_canon = fs::weakly_canonical(candidate, ec);
    if (ec || weak_canon.empty()) {
      res.http_status = 400;
      res.error = "Unable to resolve directory path";
      return res;
    }

    if (!is_within_root(weak_canon)) {
      res.http_status = 403;
      res.error = "Access outside allowed root is forbidden";
      return res;
    }

    const auto rel_before = weak_canon.lexically_relative(root_dir_);
    if (is_write_blocked_path(weak_canon, rel_before)) {
      res.http_status = 403;
      res.error = "Access to sensitive directory is forbidden";
      return res;
    }

    ec.clear();
    if (fs::exists(weak_canon, ec)) {
      if (!fs::is_directory(weak_canon, ec)) {
        res.http_status = 400;
        res.error = "Target path is not a directory";
        return res;
      }
    } else {
      ec.clear();
      fs::create_directories(weak_canon, ec);
      if (ec) {
        res.http_status = 500;
        res.error = "Failed to create directory: " + ec.message();
        return res;
      }
    }

    ec.clear();
    const auto canonical = fs::canonical(weak_canon, ec);
    if (ec || !is_within_root(canonical)) {
      res.http_status = 403;
      res.error = "Access outside allowed root is forbidden";
      return res;
    }

    const auto rel = fs::relative(canonical, root_dir_, ec);
    if (ec || is_write_blocked_path(canonical, rel)) {
      res.http_status = 403;
      res.error = "Access to sensitive directory is forbidden";
      return res;
    }

    const std::string rel_generic = (rel == ".") ? std::string {} : rel.generic_string();
    if (has_control_chars(rel_generic) || rel_generic.find('#') != std::string::npos) {
      res.http_status = 400;
      res.error = "Invalid directory path characters";
      return res;
    }

    res.ok = true;
    res.http_status = 200;
    res.full_path = canonical;
    res.rel_path = (rel == ".") ? fs::path() : rel;
    return res;
  }

  fs::path transfer_service_t::ensure_default_dir() const {
    std::string configured;
    {
      std::lock_guard<std::mutex> lock(config_mutex_);
      configured = custom_default_dir_;
    }

    if (!configured.empty()) {
      const auto resolved = resolve_or_create_dir(configured);
      if (resolved.ok) {
        return resolved.full_path;
      }
      BOOST_LOG(warning) << "FileTransfer: configured default dir ["sv << configured << "] is invalid ("sv << resolved.error << "), falling back to built-in default"sv;
    }

    const auto builtin = resolve_or_create_dir("");
    if (builtin.ok) {
      return builtin.full_path;
    }
    return root_dir_;
  }

  std::string transfer_service_t::configured_default_dir() const {
    std::lock_guard<std::mutex> lock(config_mutex_);
    return custom_default_dir_;
  }

  api_result_t transfer_service_t::set_default_dir(std::string_view raw_dir) {
    if (has_control_chars(raw_dir) || raw_dir.find('#') != std::string_view::npos) {
      return make_error(400, "Invalid path");
    }
    const std::string trimmed = trim_ascii(raw_dir);
    if (trimmed.empty()) {
      const auto builtin = resolve_or_create_dir("");
      if (!builtin.ok) {
        return make_error(builtin.http_status, builtin.error);
      }
      {
        std::lock_guard<std::mutex> lock(config_mutex_);
        custom_default_dir_.clear();
      }
      return api_result_t {
        200,
        nlohmann::json {
          {"status", true},
          {"defaultUploadDir", builtin.full_path.string()},
          {"defaultUploadRelPath", builtin.rel_path.generic_string()},
          {"configValue", ""},
          {"isCustomDefaultDir", false},
        },
      };
    }

    const auto resolved = resolve_or_create_dir(trimmed);
    if (!resolved.ok) {
      return make_error(resolved.http_status, resolved.error);
    }

    const std::string rel_str = resolved.rel_path.generic_string();
    const bool is_builtin = (rel_str == DEFAULT_SUBDIR);
    const std::string config_val = is_builtin
                                     ? std::string {}
                                     : (rel_str.empty() ? std::string("~") : ("~/" + rel_str));

    {
      std::lock_guard<std::mutex> lock(config_mutex_);
      custom_default_dir_ = config_val;
    }

    return api_result_t {
      200,
      nlohmann::json {
        {"status", true},
        {"defaultUploadDir", resolved.full_path.string()},
        {"defaultUploadRelPath", rel_str},
        {"configValue", config_val},
        {"isCustomDefaultDir", !is_builtin},
      },
    };
  }

  transfer_service_t::resolved_path_t transfer_service_t::resolve_existing_path(std::string_view raw_path) const {
    resolved_path_t res;
    if (has_control_chars(raw_path)) {
      res.http_status = 400;
      res.error = "Invalid path";
      return res;
    }

    fs::path candidate;
    if (raw_path.empty()) {
      candidate = ensure_default_dir();
    } else if (raw_path == "~") {
      candidate = root_dir_;
    } else if (raw_path.starts_with("~/")) {
      candidate = root_dir_ / fs::path(raw_path.substr(2));
    } else {
      fs::path p(raw_path);
      candidate = p.is_absolute() ? std::move(p) : (root_dir_ / p);
    }

    std::error_code ec;
    const auto sym_status = fs::symlink_status(candidate, ec);
    if (ec || !fs::exists(sym_status)) {
      res.http_status = 404;
      res.error = "Path not found";
      return res;
    }

    // Reject broken symlinks explicitly.
    if (fs::is_symlink(sym_status)) {
      const auto target_status = fs::status(candidate, ec);
      if (ec || !fs::exists(target_status)) {
        res.http_status = 403;
        res.error = "Broken symlink is not allowed";
        return res;
      }
    }

    const auto canonical = fs::canonical(candidate, ec);
    if (ec) {
      res.http_status = 404;
      res.error = "Unable to resolve path";
      return res;
    }

    if (!is_within_root(canonical)) {
      res.http_status = 403;
      res.error = "Access outside allowed root is forbidden";
      return res;
    }

    const auto rel = fs::relative(canonical, root_dir_, ec);
    if (ec) {
      res.http_status = 403;
      res.error = "Unable to resolve relative path";
      return res;
    }

    if (is_blocked_path(canonical, rel)) {
      res.http_status = 403;
      res.error = "Access to sensitive directory is forbidden";
      return res;
    }

    res.ok = true;
    res.http_status = 200;
    res.full_path = canonical;
    res.rel_path = (rel == ".") ? fs::path() : rel;
    return res;
  }

  api_result_t transfer_service_t::list_directory(std::string_view raw_path, bool include_hidden) const {
    const auto resolved = resolve_existing_path(raw_path);
    if (!resolved.ok) {
      return make_error(resolved.http_status, resolved.error);
    }

    std::error_code ec;
    if (!fs::is_directory(resolved.full_path, ec)) {
      return make_error(400, "Target path is not a directory");
    }

    struct entry_item_t {
      std::string name;
      std::string path;
      bool is_dir = false;
      std::uint64_t size = 0;
      std::int64_t mtime_ms = 0;
    };

    std::vector<entry_item_t> items;
    auto it = fs::directory_iterator(resolved.full_path, fs::directory_options::skip_permission_denied, ec);
    if (ec) {
      return make_error(403, "Permission denied reading directory");
    }

    bool truncated = false;
    for (; it != fs::directory_iterator(); it.increment(ec)) {
      if (ec) {
        ec.clear();
        continue;
      }
      const auto &dir_entry = *it;
      const auto entry_path = dir_entry.path();
      const auto name = entry_path.filename().string();
      if (name.empty() || !is_valid_utf8(name)) {
        continue;
      }
      if (is_temp_part_name(name)) {
        continue;
      }
      if (!include_hidden && name.front() == '.') {
        continue;
      }

      std::error_code stat_ec;
      const auto canonical_entry = fs::canonical(entry_path, stat_ec);
      if (stat_ec || !is_within_root(canonical_entry)) {
        continue;
      }
      const auto canonical_entry_str = canonical_entry.string();
      if (!is_valid_utf8(canonical_entry_str)) {
        continue;
      }
      const auto rel_entry = fs::relative(canonical_entry, root_dir_, stat_ec);
      if (stat_ec || is_blocked_path(canonical_entry, rel_entry)) {
        continue;
      }

      const auto status = fs::status(canonical_entry, stat_ec);
      if (stat_ec) {
        continue;
      }
      const bool is_dir = fs::is_directory(status);
      const bool is_reg = fs::is_regular_file(status);
      if (!is_dir && !is_reg) {
        continue;
      }

      if (items.size() >= MAX_LIST_ENTRIES) {
        truncated = true;
        break;
      }

      std::uint64_t size = 0;
      if (is_reg) {
        size = fs::file_size(canonical_entry, stat_ec);
        if (stat_ec) {
          size = 0;
          stat_ec.clear();
        }
      }

      std::int64_t mtime_ms = 0;
      const auto ftime = fs::last_write_time(canonical_entry, stat_ec);
      if (!stat_ec) {
        mtime_ms = file_time_to_epoch_ms(ftime);
      }

      items.push_back(entry_item_t {
        name,
        canonical_entry_str,
        is_dir,
        size,
        mtime_ms,
      });
    }

    // Sort newest modified first so freshly exported office docs always appear at the top.
    std::sort(items.begin(), items.end(), [](const entry_item_t &a, const entry_item_t &b) {
      if (a.mtime_ms != b.mtime_ms) {
        return a.mtime_ms > b.mtime_ms;
      }
      if (a.is_dir != b.is_dir) {
        return a.is_dir > b.is_dir;
      }
      return to_lower_ascii(a.name) < to_lower_ascii(b.name);
    });

    nlohmann::json entries = nlohmann::json::array();
    for (const auto &item : items) {
      entries.push_back(nlohmann::json {
        {"name", item.name},
        {"path", item.path},
        {"isDir", item.is_dir},
        {"size", item.size},
        {"mtimeMs", item.mtime_ms},
      });
    }

    const auto default_dir = ensure_default_dir();
    std::error_code def_rel_ec;
    const auto default_rel = fs::relative(default_dir, root_dir_, def_rel_ec);
    const std::string default_rel_str = (!def_rel_ec && default_rel != ".") ? default_rel.generic_string() : std::string {};
    const bool is_custom_default = !configured_default_dir().empty();

    nlohmann::json shortcuts = nlohmann::json::array();
    shortcuts.push_back(nlohmann::json {
      {"key", "default"},
      {"path", default_dir.string()},
    });

    const std::array<std::pair<const char *, const char *>, 3> candidate_shortcuts {{
      {"downloads", "Downloads"},
      {"desktop", "Desktop"},
      {"documents", "Documents"},
    }};
    for (const auto &[key, subdir] : candidate_shortcuts) {
      std::error_code sc_ec;
      const auto p = root_dir_ / subdir;
      if (fs::exists(p, sc_ec) && fs::is_directory(p, sc_ec)) {
        const auto canon = fs::canonical(p, sc_ec);
        if (!sc_ec && is_within_root(canon) && canon != default_dir) {
          shortcuts.push_back(nlohmann::json {
            {"key", key},
            {"path", canon.string()},
          });
        }
      }
    }
    if (root_dir_ != default_dir) {
      shortcuts.push_back(nlohmann::json {
        {"key", "home"},
        {"path", root_dir_.string()},
      });
    }

    std::string parent_path;
    if (resolved.full_path != root_dir_) {
      const auto p = resolved.full_path.parent_path();
      if (is_within_root(p)) {
        parent_path = p.string();
      }
    }

    return api_result_t {
      200,
      nlohmann::json {
        {"status", true},
        {"root", root_dir_.string()},
        {"path", resolved.full_path.string()},
        {"relPath", resolved.rel_path.generic_string()},
        {"parent", parent_path},
        {"defaultUploadDir", default_dir.string()},
        {"defaultUploadRelPath", default_rel_str},
        {"isCustomDefaultDir", is_custom_default},
        {"maxFileSize", max_file_size_},
        {"chunkSize", DEFAULT_CHUNK_SIZE},
        {"truncated", truncated},
        {"shortcuts", std::move(shortcuts)},
        {"entries", std::move(entries)},
      },
    };
  }

  download_info_t transfer_service_t::prepare_download(std::string_view raw_path) const {
    download_info_t info;
    if (raw_path.empty()) {
      info.http_status = 400;
      info.error = "File path is required";
      return info;
    }

    const auto resolved = resolve_existing_path(raw_path);
    if (!resolved.ok) {
      info.http_status = resolved.http_status;
      info.error = resolved.error;
      return info;
    }

    const auto filename = resolved.full_path.filename().string();
    if (is_temp_part_name(filename)) {
      info.http_status = 403;
      info.error = "Temporary staging file cannot be downloaded";
      return info;
    }

#ifndef _WIN32
    int raw_fd = -1;
    do {
      raw_fd = ::open(resolved.full_path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    } while (raw_fd < 0 && errno == EINTR);

    if (raw_fd < 0) {
      if (errno == ELOOP) {
        info.http_status = 403;
        info.error = "Symlink target is not allowed";
      } else if (errno == EACCES || errno == EPERM) {
        info.http_status = 403;
        info.error = "Permission denied";
      } else if (errno == ENOENT) {
        info.http_status = 404;
        info.error = "Path not found";
      } else {
        info.http_status = 500;
        info.error = "Failed to open file for reading";
      }
      return info;
    }

    auto fd_guard = std::shared_ptr<int>(new int(raw_fd), [](int *p) {
      if (p) {
        if (*p >= 0) {
          ::close(*p);
        }
        delete p;
      }
    });

    struct stat st {};
    if (::fstat(raw_fd, &st) != 0) {
      info.http_status = 500;
      info.error = "Unable to inspect file metadata";
      return info;
    }
    if (!S_ISREG(st.st_mode)) {
      info.http_status = 400;
      info.error = "Target path is not a regular file";
      return info;
    }
    if (st.st_size < 0) {
      info.http_status = 500;
      info.error = "Invalid file size";
      return info;
    }

  #ifdef __APPLE__
    char actual_path_buf[PATH_MAX] {};
    if (::fcntl(raw_fd, F_GETPATH, actual_path_buf) == 0 && actual_path_buf[0] != '\0') {
      std::error_code path_ec;
      const fs::path actual_path = fs::weakly_canonical(fs::path(actual_path_buf), path_ec);
      if (path_ec || !is_within_root(actual_path)) {
        info.http_status = 403;
        info.error = "Access outside allowed root is forbidden";
        return info;
      }
      const auto actual_rel = fs::relative(actual_path, root_dir_, path_ec);
      if (path_ec || is_blocked_path(actual_path, actual_rel)) {
        info.http_status = 403;
        info.error = "Access to sensitive directory is forbidden";
        return info;
      }
      if (is_temp_part_name(actual_path.filename().string())) {
        info.http_status = 403;
        info.error = "Temporary staging file cannot be downloaded";
        return info;
      }
    }
  #endif

    info.ok = true;
    info.http_status = 200;
    info.full_path = resolved.full_path;
    info.filename = filename;
    info.size = static_cast<std::uint64_t>(st.st_size);
    info.fd = std::move(fd_guard);
    return info;
#else
    std::error_code ec;
    if (!fs::is_regular_file(resolved.full_path, ec)) {
      info.http_status = 400;
      info.error = "Target path is not a regular file";
      return info;
    }

    const auto size = fs::file_size(resolved.full_path, ec);
    if (ec) {
      info.http_status = 500;
      info.error = "Unable to read file size";
      return info;
    }

    info.ok = true;
    info.http_status = 200;
    info.full_path = resolved.full_path;
    info.filename = filename;
    info.size = size;
    return info;
#endif
  }

  fs::path transfer_service_t::move_temp_to_unique_target(
    const fs::path &temp_path,
    const fs::path &dir,
    std::string_view filename,
    std::error_code &ec
  ) const {
    ec.clear();
    const fs::path raw_name {std::string(filename)};
    const std::string stem = raw_name.stem().string();
    const std::string ext = raw_name.extension().string();

    auto try_move_exclusive = [&](const fs::path &candidate) -> bool {
#ifdef __APPLE__
      if (::renamex_np(temp_path.c_str(), candidate.c_str(), RENAME_EXCL) == 0) {
        ec.clear();
        return true;
      }
      if (errno == EEXIST) {
        return false;
      }
      ec = std::error_code(errno, std::generic_category());
      return true;
#elif !defined(_WIN32)
      if (::link(temp_path.c_str(), candidate.c_str()) == 0) {
        ::unlink(temp_path.c_str());
        ec.clear();
        return true;
      }
      if (errno == EEXIST) {
        return false;
      }
      if (errno == EPERM || errno == EOPNOTSUPP || errno == EXDEV) {
        std::error_code check_ec;
        if (fs::exists(candidate, check_ec) || fs::is_symlink(candidate, check_ec)) {
          return false;
        }
        fs::rename(temp_path, candidate, ec);
        return true;
      }
      ec = std::error_code(errno, std::generic_category());
      return true;
#else
      std::error_code check_ec;
      if (fs::exists(candidate, check_ec) || fs::is_symlink(candidate, check_ec)) {
        return false;
      }
      fs::rename(temp_path, candidate, ec);
      return true;
#endif
    };

    fs::path candidate = dir / raw_name;
    if (try_move_exclusive(candidate)) {
      return candidate;
    }

    for (int idx = 1; idx <= 9999; ++idx) {
      candidate = dir / (stem + " (" + std::to_string(idx) + ")" + ext);
      if (try_move_exclusive(candidate)) {
        return candidate;
      }
    }

    for (int attempt = 0; attempt < 8; ++attempt) {
      candidate = dir / (stem + "_" + generate_upload_id().substr(0, 8) + ext);
      if (try_move_exclusive(candidate)) {
        return candidate;
      }
    }

    ec = std::make_error_code(std::errc::file_exists);
    return {};
  }

  void transfer_service_t::remove_temp_file(const fs::path &temp_path) {
    if (temp_path.empty()) {
      return;
    }
    std::error_code ec;
    fs::remove(temp_path, ec);
  }

  bool transfer_service_t::is_session_expired_locked(
    const upload_session_t &session,
    std::chrono::steady_clock::time_point now
  ) const {
    return (now - session.last_activity > session_ttl_) ||
           (now - session.created_at > max_session_lifetime_);
  }

  void transfer_service_t::close_session_handle_locked(upload_session_t &session) {
#ifndef _WIN32
    if (session.fd >= 0) {
      ::close(session.fd);
      session.fd = -1;
    }
#else
    if (session.stream.is_open()) {
      session.stream.close();
    }
#endif
  }

  bool transfer_service_t::is_session_handle_open_locked(const upload_session_t &session) {
#ifndef _WIN32
    return session.fd >= 0;
#else
    return session.stream.is_open();
#endif
  }

  std::size_t transfer_service_t::prune_expired_locked(std::chrono::steady_clock::time_point now) {
    std::size_t removed = 0;
    for (auto it = sessions_.begin(); it != sessions_.end();) {
      auto session = it->second;
      bool expired = false;
      fs::path temp_to_remove;
      {
        std::lock_guard<std::mutex> slock(session->mutex);
        if (!session->finalized && is_session_expired_locked(*session, now)) {
          expired = true;
          close_session_handle_locked(*session);
          session->finalized = true;
          temp_to_remove = session->temp_path;
        }
      }
      if (expired) {
        remove_temp_file(temp_to_remove);
        it = sessions_.erase(it);
        ++removed;
      } else {
        ++it;
      }
    }
    return removed;
  }

  std::size_t transfer_service_t::prune_expired() {
    std::lock_guard<std::mutex> lock(sessions_mutex_);
    return prune_expired_locked(std::chrono::steady_clock::now());
  }

  std::size_t transfer_service_t::cleanup_orphaned_part_files() {
    std::unordered_set<std::string> active_temps;
    {
      std::lock_guard<std::mutex> lock(sessions_mutex_);
      for (const auto &[id, session] : sessions_) {
        std::lock_guard<std::mutex> slock(session->mutex);
        if (!session->temp_path.empty()) {
          active_temps.insert(session->temp_path.string());
        }
      }
    }

    std::vector<fs::path> scan_dirs;
    auto add_dir_if_valid = [&](const fs::path &dir) {
      std::error_code ec;
      if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) {
        return;
      }
      const auto canon = fs::canonical(dir, ec);
      if (ec || !is_within_root(canon)) {
        return;
      }
      if (std::find(scan_dirs.begin(), scan_dirs.end(), canon) == scan_dirs.end()) {
        scan_dirs.push_back(canon);
      }
    };

    add_dir_if_valid(root_dir_ / fs::path(DEFAULT_SUBDIR));
    const std::string configured = configured_default_dir();
    if (!configured.empty()) {
      const auto resolved = resolve_existing_path(configured);
      if (resolved.ok) {
        add_dir_if_valid(resolved.full_path);
      }
    }

    std::size_t removed = 0;
    for (const auto &dir : scan_dirs) {
      std::error_code ec;
      auto it = fs::directory_iterator(dir, fs::directory_options::skip_permission_denied, ec);
      if (ec) {
        continue;
      }
      for (; it != fs::directory_iterator(); it.increment(ec)) {
        if (ec) {
          ec.clear();
          continue;
        }
        const auto entry_path = it->path();
        const auto name = entry_path.filename().string();
        if (!is_temp_part_name(name)) {
          continue;
        }
        if (active_temps.contains(entry_path.string())) {
          continue;
        }
        std::error_code st_ec;
        const auto st = fs::symlink_status(entry_path, st_ec);
        if (st_ec || fs::is_symlink(st) || !fs::is_regular_file(st)) {
          continue;
        }
        fs::remove(entry_path, st_ec);
        if (!st_ec) {
          ++removed;
        }
      }
    }
    return removed;
  }

  void transfer_service_t::cleanup_all() {
    std::unordered_map<std::string, std::shared_ptr<upload_session_t>> leftover;
    {
      std::lock_guard<std::mutex> lock(sessions_mutex_);
      leftover.swap(sessions_);
    }
    for (auto &[id, session] : leftover) {
      fs::path temp_to_remove;
      {
        std::lock_guard<std::mutex> slock(session->mutex);
        if (!session->finalized) {
          close_session_handle_locked(*session);
          session->finalized = true;
          temp_to_remove = session->temp_path;
        }
      }
      remove_temp_file(temp_to_remove);
    }
  }

  api_result_t transfer_service_t::init_upload(
    std::string_view raw_dir,
    std::string_view filename,
    std::uint64_t total_size
  ) {
    if (!is_valid_filename(filename)) {
      return make_error(400, "Invalid filename");
    }
    if (total_size > max_file_size_) {
      return make_error(413, "File exceeds maximum allowed size");
    }

    const auto resolved = resolve_existing_path(raw_dir);
    if (!resolved.ok) {
      return make_error(resolved.http_status, resolved.error);
    }

    if (is_write_blocked_path(resolved.full_path, resolved.rel_path)) {
      return make_error(403, "Upload to sensitive directory is forbidden");
    }

    std::error_code ec;
    if (!fs::is_directory(resolved.full_path, ec)) {
      return make_error(400, "Upload destination is not a directory");
    }

    const auto space = fs::space(resolved.full_path, ec);
    if (!ec && space.available < total_size) {
      return make_error(507, "Insufficient disk space");
    }

    const auto now = std::chrono::steady_clock::now();
    std::lock_guard<std::mutex> lock(sessions_mutex_);
    prune_expired_locked(now);

    if (sessions_.size() >= MAX_ACTIVE_UPLOADS) {
      return make_error(429, "Too many concurrent uploads");
    }

    auto session = std::make_shared<upload_session_t>();
    session->id = generate_upload_id();
    session->target_dir = resolved.full_path;
    session->filename = std::string(filename);
    session->temp_path = resolved.full_path / (std::string(TEMP_PREFIX) + session->id + std::string(TEMP_SUFFIX));
    session->total_size = total_size;
    session->received_bytes = 0;
    session->created_at = now;
    session->last_activity = now;

#ifndef _WIN32
    int raw_fd = -1;
    do {
      raw_fd = ::open(session->temp_path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    } while (raw_fd < 0 && errno == EINTR);
    if (raw_fd < 0) {
      return make_error(500, "Failed to create upload staging file");
    }
    session->fd = raw_fd;
#else
    session->stream.open(session->temp_path, std::ios::binary | std::ios::out | std::ios::trunc);
    if (!session->stream.is_open()) {
      return make_error(500, "Failed to create upload staging file");
    }
#endif

    const std::string upload_id = session->id;
    sessions_.emplace(upload_id, std::move(session));

    return api_result_t {
      200,
      nlohmann::json {
        {"status", true},
        {"uploadId", upload_id},
        {"chunkSize", DEFAULT_CHUNK_SIZE},
        {"maxFileSize", max_file_size_},
      },
    };
  }

  api_result_t transfer_service_t::write_chunk(
    std::string_view upload_id,
    std::uint64_t offset,
    const char *data,
    std::size_t length
  ) {
    if (upload_id.empty()) {
      return make_error(400, "uploadId is required");
    }
    if (length > MAX_CHUNK_SIZE) {
      return make_error(413, "Chunk exceeds maximum allowed size");
    }

    std::shared_ptr<upload_session_t> session;
    {
      std::lock_guard<std::mutex> lock(sessions_mutex_);
      auto it = sessions_.find(std::string(upload_id));
      if (it == sessions_.end()) {
        return make_error(404, "Upload session not found");
      }
      session = it->second;
    }

    const auto now = std::chrono::steady_clock::now();
    bool drop_session = false;
    fs::path temp_to_remove;
    int fail_status = 500;
    std::string fail_error;
    std::uint64_t received_bytes = 0;
    std::uint64_t total_size = 0;

    {
      std::lock_guard<std::mutex> slock(session->mutex);
      if (session->finalized || !is_session_handle_open_locked(*session)) {
        return make_error(409, "Upload session is no longer active");
      }

      if (is_session_expired_locked(*session, now)) {
        close_session_handle_locked(*session);
        session->finalized = true;
        temp_to_remove = session->temp_path;
        drop_session = true;
        fail_status = 404;
        fail_error = "Upload session expired";
      } else if (offset > session->received_bytes) {
        return make_error(409, "Chunk offset skips unreceived bytes");
      } else if (length > session->total_size || offset > session->total_size - length) {
        return make_error(400, "Chunk exceeds declared file size");
      } else {
        bool write_ok = true;
        int write_errno = 0;
        if (length > 0 && data != nullptr) {
#ifndef _WIN32
          std::size_t written = 0;
          while (written < length) {
            const ssize_t n = ::pwrite(
              session->fd,
              data + written,
              length - written,
              static_cast<off_t>(offset + written)
            );
            if (n < 0) {
              if (errno == EINTR) {
                continue;
              }
              write_ok = false;
              write_errno = errno;
              break;
            }
            if (n == 0) {
              write_ok = false;
              write_errno = EIO;
              break;
            }
            written += static_cast<std::size_t>(n);
          }
#else
          session->stream.seekp(static_cast<std::streamoff>(offset), std::ios::beg);
          session->stream.write(data, static_cast<std::streamsize>(length));
          write_ok = session->stream.good();
#endif
        }

        if (!write_ok) {
          close_session_handle_locked(*session);
          session->finalized = true;
          temp_to_remove = session->temp_path;
          drop_session = true;
          fail_status = (write_errno == ENOSPC) ? 507 : 500;
          fail_error = (write_errno == ENOSPC) ? "Insufficient disk space" : "Failed to write upload chunk";
        } else {
          session->received_bytes = std::max(session->received_bytes, offset + static_cast<std::uint64_t>(length));
          // Do not let 0-byte heartbeat requests extend upload TTL indefinitely.
          if (length > 0) {
            session->last_activity = now;
          }
          received_bytes = session->received_bytes;
          total_size = session->total_size;
        }
      }
    }

    if (drop_session) {
      remove_temp_file(temp_to_remove);
      std::lock_guard<std::mutex> lock(sessions_mutex_);
      auto it = sessions_.find(session->id);
      if (it != sessions_.end() && it->second == session) {
        sessions_.erase(it);
      }
      return make_error(fail_status, std::move(fail_error));
    }

    return api_result_t {
      200,
      nlohmann::json {
        {"status", true},
        {"receivedBytes", received_bytes},
        {"totalSize", total_size},
      },
    };
  }

  api_result_t transfer_service_t::finish_upload(std::string_view upload_id) {
    if (upload_id.empty()) {
      return make_error(400, "uploadId is required");
    }

    std::shared_ptr<upload_session_t> session;
    {
      std::lock_guard<std::mutex> lock(sessions_mutex_);
      auto it = sessions_.find(std::string(upload_id));
      if (it == sessions_.end()) {
        return make_error(404, "Upload session not found");
      }
      session = it->second;
    }

    const auto now = std::chrono::steady_clock::now();
    std::string session_id;
    fs::path target_dir;
    std::string filename;
    fs::path temp_path;
    std::uint64_t total_size = 0;
    bool flush_ok = true;
    bool expired = false;

    {
      std::lock_guard<std::mutex> slock(session->mutex);
      if (session->finalized) {
        return make_error(409, "Upload session already finalized");
      }
      if (is_session_expired_locked(*session, now)) {
        close_session_handle_locked(*session);
        session->finalized = true;
        session_id = session->id;
        temp_path = session->temp_path;
        expired = true;
      } else if (session->received_bytes != session->total_size) {
        return make_error(400, "Upload is incomplete");
      } else {
        session_id = session->id;
        target_dir = session->target_dir;
        filename = session->filename;
        temp_path = session->temp_path;
        total_size = session->total_size;

#ifndef _WIN32
        if (session->fd >= 0) {
          const int close_rc = ::close(session->fd);
          session->fd = -1;
          flush_ok = (close_rc == 0);
        }
#else
        if (session->stream.is_open()) {
          session->stream.flush();
          flush_ok = session->stream.good();
          session->stream.close();
        }
#endif
        session->finalized = true;
      }
    }

    // session->mutex is released before acquiring sessions_mutex_ to maintain strict lock ordering.
    auto erase_session = [&]() {
      std::lock_guard<std::mutex> lock(sessions_mutex_);
      auto it = sessions_.find(session_id);
      if (it != sessions_.end() && it->second == session) {
        sessions_.erase(it);
      }
    };

    if (expired) {
      remove_temp_file(temp_path);
      erase_session();
      return make_error(404, "Upload session expired");
    }

    if (!flush_ok) {
      remove_temp_file(temp_path);
      erase_session();
      return make_error(500, "Failed to flush uploaded file");
    }

    // Re-validate destination directory immediately before final move to mitigate TOCTOU symlink swap.
    std::error_code dir_ec;
    const auto canon_dir = fs::canonical(target_dir, dir_ec);
    const auto rel_dir = dir_ec ? fs::path() : fs::relative(canon_dir, root_dir_, dir_ec);
    if (dir_ec || !fs::is_directory(canon_dir, dir_ec) || !is_within_root(canon_dir) || is_write_blocked_path(canon_dir, rel_dir)) {
      remove_temp_file(temp_path);
      erase_session();
      return make_error(403, "Upload destination is no longer valid");
    }

    fs::path final_path;
    std::error_code move_ec;
    {
      std::lock_guard<std::mutex> lock(sessions_mutex_);
      final_path = move_temp_to_unique_target(temp_path, canon_dir, filename, move_ec);
      auto it = sessions_.find(session_id);
      if (it != sessions_.end() && it->second == session) {
        sessions_.erase(it);
      }
    }

    if (move_ec) {
      remove_temp_file(temp_path);
      return make_error(500, "Failed to finalize uploaded file: " + move_ec.message());
    }

    std::error_code rel_ec;
    const auto rel = fs::relative(final_path, root_dir_, rel_ec);

    BOOST_LOG(info) << "FileTransfer: uploaded ["sv << final_path.string() << "] ("sv << total_size << " bytes)"sv;

    return api_result_t {
      200,
      nlohmann::json {
        {"status", true},
        {"path", final_path.string()},
        {"relPath", rel_ec ? final_path.filename().string() : rel.generic_string()},
        {"filename", final_path.filename().string()},
        {"size", total_size},
      },
    };
  }

  api_result_t transfer_service_t::abort_upload(std::string_view upload_id) {
    if (upload_id.empty()) {
      return make_error(400, "uploadId is required");
    }

    bool aborted = false;
    fs::path temp_to_remove;
    {
      std::lock_guard<std::mutex> lock(sessions_mutex_);
      auto it = sessions_.find(std::string(upload_id));
      if (it != sessions_.end()) {
        auto session = it->second;
        std::lock_guard<std::mutex> slock(session->mutex);
        if (!session->finalized) {
          close_session_handle_locked(*session);
          session->finalized = true;
          temp_to_remove = session->temp_path;
          sessions_.erase(it);
          aborted = true;
        }
      }
    }

    if (aborted) {
      remove_temp_file(temp_to_remove);
    }

    return api_result_t {
      200,
      nlohmann::json {
        {"status", true},
        {"aborted", aborted},
      },
    };
  }

  transfer_service_t &default_service() {
    static transfer_service_t instance(default_root_dir());
    return instance;
  }
}  // namespace file_transfer
