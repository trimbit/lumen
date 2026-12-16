/**
 * @file src/web_files/web_files.cpp
 * @brief Sandboxed HTTPS file browsing, chunked upload, and streaming download for Web Play UI.
 */

#include "web_files.h"

#include "src/crypto.h"
#include "src/logging.h"
#include "src/platform/common.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <climits>
#include <cstdlib>
#include <initializer_list>
#include <unordered_set>
#include <vector>

#ifdef _WIN32
  #include <windows.h>
  #include <userenv.h>
  #include <wtsapi32.h>
#else
  #include <fcntl.h>
  #include <sys/stat.h>
  #include <unistd.h>
#endif
#ifdef __APPLE__
  #include <sys/stdio.h>
#endif

using namespace std::literals;

namespace web_files {
  namespace fs = std::filesystem;

  namespace {
    constexpr std::string_view kTempPrefix = ".lumen_upload_";
    constexpr std::string_view kTempSuffix = ".part";

    bool
    is_valid_utf8(std::string_view s) {
      std::size_t i = 0;
      const std::size_t n = s.size();
      while (i < n) {
        const auto c = static_cast<unsigned char>(s[i]);
        if (c <= 0x7F) {
          ++i;
        }
        else if ((c & 0xE0) == 0xC0) {
          if (i + 1 >= n || (static_cast<unsigned char>(s[i + 1]) & 0xC0) != 0x80 || c < 0xC2) {
            return false;
          }
          i += 2;
        }
        else if ((c & 0xF0) == 0xE0) {
          if (i + 2 >= n) {
            return false;
          }
          const auto c1 = static_cast<unsigned char>(s[i + 1]);
          const auto c2 = static_cast<unsigned char>(s[i + 2]);
          if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80 ||
              (c == 0xE0 && c1 < 0xA0) ||
              (c == 0xED && c1 >= 0xA0)) {
            return false;
          }
          i += 3;
        }
        else if ((c & 0xF8) == 0xF0) {
          if (i + 3 >= n) {
            return false;
          }
          const auto c1 = static_cast<unsigned char>(s[i + 1]);
          const auto c2 = static_cast<unsigned char>(s[i + 2]);
          const auto c3 = static_cast<unsigned char>(s[i + 3]);
          if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80 || (c3 & 0xC0) != 0x80 ||
              (c == 0xF0 && c1 < 0x90) ||
              (c == 0xF4 && c1 > 0x8F) ||
              c > 0xF4) {
            return false;
          }
          i += 4;
        }
        else {
          return false;
        }
      }
      return true;
    }

    std::string
    utf8_from_path(const fs::path &p) {
#ifdef _WIN32
      const std::wstring w = p.wstring();
      if (w.empty()) {
        return {};
      }
      const int needed = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
      if (needed <= 0) {
        return {};
      }
      std::string out(static_cast<std::size_t>(needed), '\0');
      if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w.data(), static_cast<int>(w.size()), out.data(), needed, nullptr, nullptr) <= 0) {
        return {};
      }
      return out;
#else
      return p.string();
#endif
    }

    std::string
    generic_utf8_from_path(const fs::path &p) {
      std::string out = utf8_from_path(p);
      std::replace(out.begin(), out.end(), '\\', '/');
      return out;
    }

    std::string
    trim_ascii(std::string_view input) {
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

    std::string
    to_lower_ascii(std::string_view input) {
      std::string out;
      out.reserve(input.size());
      for (unsigned char c : input) {
        out.push_back(static_cast<char>(std::tolower(c)));
      }
      return out;
    }

    bool
    is_reserved_windows_name(std::string_view segment) {
      while (!segment.empty() && (segment.back() == ' ' || segment.back() == '.')) {
        segment.remove_suffix(1);
      }
      if (segment.empty()) {
        return true;
      }

      const auto dot = segment.find('.');
      std::string_view base_view = segment.substr(0, dot);
      while (!base_view.empty() && base_view.back() == ' ') {
        base_view.remove_suffix(1);
      }
      if (base_view.empty()) {
        return false;
      }
      const std::string base = to_lower_ascii(base_view);

      static constexpr std::array reserved {
        "con",
        "prn",
        "aux",
        "nul",
        "conin$",
        "conout$",
        "com0",
        "com1",
        "com2",
        "com3",
        "com4",
        "com5",
        "com6",
        "com7",
        "com8",
        "com9",
        "com\xC2\xB9",
        "com\xC2\xB2",
        "com\xC2\xB3",
        "lpt0",
        "lpt1",
        "lpt2",
        "lpt3",
        "lpt4",
        "lpt5",
        "lpt6",
        "lpt7",
        "lpt8",
        "lpt9",
        "lpt\xC2\xB9",
        "lpt\xC2\xB2",
        "lpt\xC2\xB3",
      };

      return std::find(std::begin(reserved), std::end(reserved), base) != std::end(reserved);
    }

    bool
    has_control_chars(std::string_view input) {
      for (unsigned char c : input) {
        if (c < 0x20 || c == 0x7F) {
          return true;
        }
      }
      return false;
    }

    bool
    is_forbidden_filename_char(unsigned char c) {
      return c < 0x20 || c == 0x7F || c == '/' || c == '\\' ||
             c == '<' || c == '>' || c == ':' || c == '"' ||
             c == '|' || c == '?' || c == '*';
    }

    bool
    is_same_component(const fs::path &a, const fs::path &b) {
#if defined(__APPLE__) || defined(_WIN32)
      std::string sa = to_lower_ascii(utf8_from_path(a));
      std::string sb = to_lower_ascii(utf8_from_path(b));
  #ifdef _WIN32
      std::replace(sa.begin(), sa.end(), '\\', '/');
      std::replace(sb.begin(), sb.end(), '\\', '/');
  #endif
      return sa == sb;
#else
      return a == b;
#endif
    }

    std::vector<fs::path>
    path_components(const fs::path &p) {
      std::vector<fs::path> out;
      for (const auto &part : p.lexically_normal()) {
        const auto s = utf8_from_path(part);
        if (s.empty() || s == ".") {
          continue;
        }
        out.push_back(part);
      }
      return out;
    }

    bool
    is_same_or_descendant_path(const fs::path &base, const fs::path &target) {
      const auto base_parts = path_components(base);
      const auto target_parts = path_components(target);
      if (base_parts.empty() || target_parts.size() < base_parts.size()) {
        return false;
      }
      for (std::size_t i = 0; i < base_parts.size(); ++i) {
        if (!is_same_component(base_parts[i], target_parts[i])) {
          return false;
        }
      }
      for (std::size_t i = base_parts.size(); i < target_parts.size(); ++i) {
        if (utf8_from_path(target_parts[i]) == "..") {
          return false;
        }
      }
      return true;
    }

    std::optional<fs::path>
    relative_within_root(const fs::path &root_dir, const fs::path &target) {
      const auto root_parts = path_components(root_dir);
      const auto target_parts = path_components(target);
      if (root_parts.empty() || target_parts.size() < root_parts.size()) {
        return std::nullopt;
      }
      for (std::size_t i = 0; i < root_parts.size(); ++i) {
        if (!is_same_component(root_parts[i], target_parts[i])) {
          return std::nullopt;
        }
      }
      fs::path rel;
      for (std::size_t i = root_parts.size(); i < target_parts.size(); ++i) {
        if (utf8_from_path(target_parts[i]) == "..") {
          return std::nullopt;
        }
        rel /= target_parts[i];
      }
      return rel;
    }

    bool
    has_windows_drive_prefix(std::string_view s) {
      return s.size() >= 2 &&
             std::isalpha(static_cast<unsigned char>(s[0])) != 0 &&
             s[1] == ':';
    }

    bool
    is_unc_or_device_prefix(std::string_view s) {
      if (s.size() >= 2 &&
          (s[0] == '\\' || s[0] == '/') &&
          (s[1] == '\\' || s[1] == '/')) {
        return true;
      }
      return false;
    }

    bool
    build_lexically_sandboxed_candidate(
      const fs::path &root_dir,
      std::string_view raw,
      fs::path &out_candidate,
      int &out_status,
      std::string &out_error
    ) {
      if (!is_valid_utf8(raw)) {
        out_status = 400;
        out_error = "Invalid UTF-8 path";
        return false;
      }
      if (has_control_chars(raw)) {
        out_status = 400;
        out_error = "Invalid path";
        return false;
      }

      if (is_unc_or_device_prefix(raw)) {
        out_status = 403;
        out_error = "Access outside allowed root is forbidden";
        return false;
      }
      if (!raw.empty() && raw[0] == '\\') {
        out_status = 403;
        out_error = "Access outside allowed root is forbidden";
        return false;
      }
#ifdef _WIN32
      if (!raw.empty() && raw[0] == '/') {
        out_status = 403;
        out_error = "Access outside allowed root is forbidden";
        return false;
      }
#endif

      const std::string root_utf8 = utf8_from_path(root_dir);
      const bool root_has_drive = has_windows_drive_prefix(root_utf8);

      fs::path candidate;
      if (raw == "~") {
        candidate = root_dir;
      }
      else if (raw.starts_with("~/") || raw.starts_with("~\\")) {
        const std::string_view sub = raw.substr(2);
        if (sub.empty()) {
          candidate = root_dir;
        }
        else {
          if (sub[0] == '/' || sub[0] == '\\' || has_windows_drive_prefix(sub)) {
            out_status = 403;
            out_error = "Access outside allowed root is forbidden";
            return false;
          }
          std::string norm_sub(sub);
          std::replace(norm_sub.begin(), norm_sub.end(), '\\', '/');
          const fs::path sub_path = path_from_utf8(norm_sub);
          if (sub_path.empty()) {
            out_status = 400;
            out_error = "Invalid path";
            return false;
          }
          candidate = root_dir / sub_path;
        }
      }
      else if (has_windows_drive_prefix(raw)) {
        // Reject drive-relative paths like "C:foo" and any cross-drive path before touching the OS.
        if (raw.size() < 3 || (raw[2] != '\\' && raw[2] != '/')) {
          out_status = 403;
          out_error = "Access outside allowed root is forbidden";
          return false;
        }
        if (!root_has_drive ||
            std::tolower(static_cast<unsigned char>(raw[0])) !=
              std::tolower(static_cast<unsigned char>(root_utf8[0]))) {
          out_status = 403;
          out_error = "Access outside allowed root is forbidden";
          return false;
        }
        candidate = path_from_utf8(raw);
        if (candidate.empty()) {
          out_status = 400;
          out_error = "Invalid path";
          return false;
        }
      }
      else {
        const fs::path p = path_from_utf8(raw);
        if (p.empty()) {
          out_status = 400;
          out_error = "Invalid path";
          return false;
        }
        candidate = p.is_absolute() ? p : (root_dir / p);
      }

      const fs::path lex_candidate = candidate.lexically_normal();
      if (!is_same_or_descendant_path(root_dir, lex_candidate)) {
        out_status = 403;
        out_error = "Access outside allowed root is forbidden";
        return false;
      }

      out_candidate = lex_candidate;
      return true;
    }

    std::string
    generate_upload_id() {
      static constexpr char kHex[] = "0123456789abcdef";
      const std::string bytes = crypto::rand(16);
      std::string id;
      id.reserve(bytes.size() * 2);
      for (unsigned char b : bytes) {
        id.push_back(kHex[(b >> 4) & 0xF]);
        id.push_back(kHex[b & 0xF]);
      }
      return id;
    }

    std::int64_t
    file_time_to_epoch_ms(fs::file_time_type ftime) {
      const auto approx_sys = std::chrono::time_point_cast<std::chrono::milliseconds>(
        ftime - fs::file_time_type::clock::now() + std::chrono::system_clock::now()
      );
      return static_cast<std::int64_t>(approx_sys.time_since_epoch().count());
    }

    api_result_t
    make_error(int status, std::string message) {
      return api_result_t {
        status,
        nlohmann::json {
          { "status", false },
          { "error", std::move(message) },
        },
      };
    }

    bool
    is_temp_part_name(std::string_view name) {
      return name.size() > kTempPrefix.size() + kTempSuffix.size() &&
             name.starts_with(kTempPrefix) &&
             name.ends_with(kTempSuffix);
    }

    std::string
    percent_encode_rfc5987(std::string_view input) {
      static constexpr char kHex[] = "0123456789ABCDEF";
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
        }
        else {
          out.push_back('%');
          out.push_back(kHex[(c >> 4) & 0xF]);
          out.push_back(kHex[c & 0xF]);
        }
      }
      return out;
    }

    std::string
    ascii_filename_fallback(std::string_view filename) {
      std::string out;
      out.reserve(filename.size());
      for (unsigned char c : filename) {
        if (c >= 0x20 && c < 0x7F && c != '"' && c != '\\' && c != ';') {
          out.push_back(static_cast<char>(c));
        }
        else if (c >= 0x80) {
          out.push_back('_');
        }
      }
      if (out.empty() || std::all_of(out.begin(), out.end(), [](char c) { return c == '_' || c == '.'; })) {
        return "download";
      }
      return out;
    }

    std::vector<std::string>
    split_lowercase_segments(const fs::path &rel_path) {
      std::vector<std::string> segments;
      for (const auto &part : rel_path) {
        const auto s = utf8_from_path(part);
        if (s.empty() || s == ".") {
          continue;
        }
        segments.push_back(to_lower_ascii(s));
      }
      return segments;
    }

    bool
    matches_prefix(const std::vector<std::string> &segments, std::initializer_list<std::string_view> prefix) {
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

    bool
    has_reparse_point_component(const fs::path &root_dir, const fs::path &target) {
#ifdef _WIN32
      const auto root_parts = path_components(root_dir);
      const auto target_parts = path_components(target);
      if (root_parts.empty() || target_parts.size() < root_parts.size()) {
        return true;  // fail-closed: target does not match root prefix
      }
      for (std::size_t i = 0; i < root_parts.size(); ++i) {
        if (!is_same_component(root_parts[i], target_parts[i])) {
          return true;  // fail-closed: prefix mismatch (even case-insensitively)
        }
      }
      fs::path probe = root_dir.lexically_normal();
      for (std::size_t i = root_parts.size(); i < target_parts.size(); ++i) {
        const auto seg = utf8_from_path(target_parts[i]);
        if (seg == "..") {
          return true;  // fail-closed
        }
        probe /= target_parts[i];
        const DWORD attrs = GetFileAttributesW(probe.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES) {
          const DWORD err = GetLastError();
          if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
            break;
          }
          // Any unexpected Win32 attribute error (e.g. ACCESS_DENIED / CANT_ACCESS_FILE) -> fail-closed.
          return true;
        }
        if ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
          return true;
        }
      }
      return false;
#else
      (void) root_dir;
      (void) target;
      return false;
#endif
    }

    bool
    has_reserved_segment(const fs::path &rel_path) {
      for (const auto &part : rel_path) {
        const std::string seg = utf8_from_path(part);
        if (seg.empty() || seg == "." || seg == "..") {
          continue;
        }
        if (is_reserved_windows_name(seg)) {
          return true;
        }
        if (seg.find(':') != std::string::npos) {
          return true;
        }
      }
      return false;
    }

    bool
    has_invalid_dir_segment(const fs::path &rel_path) {
      for (const auto &part : rel_path) {
        const std::string seg = utf8_from_path(part);
        if (seg.empty() || seg == "." || seg == "..") {
          continue;
        }
        if (seg.back() == ' ' || seg.back() == '.') {
          return true;
        }
        for (unsigned char c : seg) {
          if (is_forbidden_filename_char(c)) {
            return true;
          }
        }
        if (is_reserved_windows_name(seg)) {
          return true;
        }
      }
      return false;
    }

    std::optional<std::uint64_t>
    available_disk_bytes(const fs::path &dir) {
#ifdef _WIN32
      ULARGE_INTEGER free_bytes_available {};
      if (GetDiskFreeSpaceExW(dir.c_str(), &free_bytes_available, nullptr, nullptr)) {
        return static_cast<std::uint64_t>(free_bytes_available.QuadPart);
      }
#endif
      std::error_code ec;
      const auto space = fs::space(dir, ec);
      if (!ec) {
        return static_cast<std::uint64_t>(space.available);
      }
      return std::nullopt;
    }

#ifdef _WIN32
    std::string
    read_win_env_utf8(const wchar_t *name) {
      if (const wchar_t *val = _wgetenv(name); val && val[0] != L'\0') {
        return utf8_from_path(fs::path(val));
      }
      return {};
    }

    std::string
    try_interactive_user_profile_utf8() {
      const DWORD session_id = WTSGetActiveConsoleSessionId();
      if (session_id == 0xFFFFFFFFu) {
        return {};
      }
      HANDLE user_token = nullptr;
      if (!WTSQueryUserToken(session_id, &user_token) || !user_token) {
        return {};
      }
      DWORD len = 0;
      GetUserProfileDirectoryW(user_token, nullptr, &len);
      std::string result;
      if (len > 1) {
        std::wstring buf(static_cast<std::size_t>(len), L'\0');
        if (GetUserProfileDirectoryW(user_token, buf.data(), &len)) {
          while (!buf.empty() && buf.back() == L'\0') {
            buf.pop_back();
          }
          if (!buf.empty()) {
            result = utf8_from_path(fs::path(buf));
          }
        }
      }
      CloseHandle(user_token);
      return result;
    }

    bool
    is_windows_system_profile_dir(const fs::path &p) {
      const std::string lower = to_lower_ascii(generic_utf8_from_path(p));
      return lower.find("/system32/config/systemprofile") != std::string::npos ||
             lower.find("/syswow64/config/systemprofile") != std::string::npos;
    }
#endif

  }  // namespace

  fs::path
  path_from_utf8(std::string_view s) {
    if (s.empty() || !is_valid_utf8(s)) {
      return {};
    }
#ifdef _WIN32
    const int needed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) {
      return {};
    }
    std::wstring w(static_cast<std::size_t>(needed), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), w.data(), needed) <= 0) {
      return {};
    }
    return fs::path(std::move(w));
#else
    return fs::path(std::string(s));
#endif
  }

  download_info_t::~download_info_t() {
#ifdef _WIN32
    if (native_handle != nullptr && native_handle != INVALID_HANDLE_VALUE) {
      CloseHandle(native_handle);
      native_handle = INVALID_HANDLE_VALUE;
    }
#else
    if (native_handle >= 0) {
      ::close(native_handle);
      native_handle = -1;
    }
#endif
  }

  download_info_t::download_info_t(download_info_t &&other) noexcept
      : ok(other.ok),
        http_status(other.http_status),
        error(std::move(other.error)),
        full_path(std::move(other.full_path)),
        filename(std::move(other.filename)),
        size(other.size),
        native_handle(other.release_native_handle()) {}

  download_info_t &
  download_info_t::operator=(download_info_t &&other) noexcept {
    if (this != &other) {
#ifdef _WIN32
      if (native_handle != nullptr && native_handle != INVALID_HANDLE_VALUE) {
        CloseHandle(native_handle);
      }
#else
      if (native_handle >= 0) {
        ::close(native_handle);
      }
#endif
      ok = other.ok;
      http_status = other.http_status;
      error = std::move(other.error);
      full_path = std::move(other.full_path);
      filename = std::move(other.filename);
      size = other.size;
      native_handle = other.release_native_handle();
    }
    return *this;
  }

  download_info_t::native_handle_t
  download_info_t::release_native_handle() noexcept {
#ifdef _WIN32
    native_handle_t h = native_handle;
    native_handle = INVALID_HANDLE_VALUE;
    return h;
#else
    native_handle_t fd = native_handle;
    native_handle = -1;
    return fd;
#endif
  }

  std::string
  content_disposition_attachment(std::string_view filename) {
    const auto fallback = ascii_filename_fallback(filename);
    const auto encoded = percent_encode_rfc5987(filename);
    return "attachment; filename=\"" + fallback + "\"; filename*=UTF-8''" + encoded;
  }

  fs::path
  resolve_default_root_from_env(
    std::string_view userprofile,
    std::string_view homedrive,
    std::string_view homepath,
    std::string_view home,
    const fs::path &appdata_fallback
  ) {
    std::vector<fs::path> candidates;
    if (!userprofile.empty()) {
      candidates.push_back(path_from_utf8(userprofile));
    }
    if (!homedrive.empty() && !homepath.empty()) {
      candidates.push_back(path_from_utf8(std::string(homedrive) + std::string(homepath)));
    }
    if (!home.empty()) {
      candidates.push_back(path_from_utf8(home));
    }
    if (!appdata_fallback.empty()) {
      candidates.push_back(appdata_fallback.parent_path());
    }

    std::error_code ec;
    for (const auto &raw : candidates) {
      if (raw.empty()) {
        continue;
      }
      const auto canon = fs::weakly_canonical(raw, ec);
      if (!ec && !canon.empty()) {
        return canon;
      }
      return raw;
    }

    const auto cwd = fs::current_path(ec);
    return !ec ? cwd : fs::path(".");
  }

  fs::path
  default_root_dir(bool allow_home) {
    std::string userprofile;
    std::string homedrive;
    std::string homepath;
    fs::path home_root;
#ifdef _WIN32
    userprofile = try_interactive_user_profile_utf8();
    if (userprofile.empty()) {
      userprofile = read_win_env_utf8(L"USERPROFILE");
    }
    homedrive = read_win_env_utf8(L"HOMEDRIVE");
    homepath = read_win_env_utf8(L"HOMEPATH");
    const std::string home_utf8 = read_win_env_utf8(L"HOME");
    home_root = resolve_default_root_from_env(
      userprofile,
      homedrive,
      homepath,
      home_utf8,
      platf::appdata()
    );
#else
    const char *home_env = std::getenv("HOME");
    home_root = resolve_default_root_from_env(
      userprofile,
      homedrive,
      homepath,
      home_env ? std::string_view(home_env) : std::string_view {},
      platf::appdata()
    );
#endif
    if (allow_home) {
      return home_root;
    }
    const fs::path sandbox_root = home_root / path_from_utf8(DEFAULT_SANDBOX_ROOT_SUBDIR);
    std::error_code ec;
    const auto canon = fs::weakly_canonical(sandbox_root, ec);
    if (!ec && !canon.empty()) {
      return canon;
    }
    return sandbox_root;
  }

  bool
  is_valid_filename(std::string_view filename) {
    if (filename.empty() || filename.size() > 255) {
      return false;
    }
    if (filename == "." || filename == "..") {
      return false;
    }
    if (filename.front() == '.' || filename.back() == ' ' || filename.back() == '.') {
      return false;
    }
    if (filename.starts_with(kTempPrefix)) {
      return false;
    }
    if (!is_valid_utf8(filename)) {
      return false;
    }
    for (unsigned char c : filename) {
      if (is_forbidden_filename_char(c)) {
        return false;
      }
    }
    if (is_reserved_windows_name(filename)) {
      return false;
    }
    return true;
  }

  transfer_service_t::transfer_service_t(
    fs::path root_dir,
    std::uint64_t max_file_size,
    std::chrono::milliseconds session_ttl,
    std::chrono::milliseconds max_session_lifetime,
    std::string default_subdir
  )
      : default_subdir_(std::move(default_subdir)),
        max_file_size_(max_file_size),
        session_ttl_(session_ttl),
        max_session_lifetime_(std::max(session_ttl, max_session_lifetime)) {
    std::error_code ec;
    auto canonical = fs::weakly_canonical(root_dir, ec);
    root_dir_ = (!ec && !canonical.empty()) ? std::move(canonical) : std::move(root_dir);
  }

  fs::path
  transfer_service_t::root_dir() const {
    std::lock_guard<std::mutex> lock(config_mutex_);
    return root_dir_;
  }

  transfer_service_t::root_config_snapshot_t
  transfer_service_t::snapshot_root_config() const {
    std::lock_guard<std::mutex> lock(config_mutex_);
    return root_config_snapshot_t { root_dir_, default_subdir_ };
  }

  void
  transfer_service_t::set_root_dir(fs::path root_dir, std::string default_subdir) {
    std::lock_guard<std::mutex> lock(config_mutex_);
    std::error_code ec;
    auto canonical = fs::weakly_canonical(root_dir, ec);
    root_dir_ = (!ec && !canonical.empty()) ? std::move(canonical) : std::move(root_dir);
    default_subdir_ = std::move(default_subdir);
  }

  transfer_service_t::~transfer_service_t() {
    cleanup_all();
  }

  bool
  transfer_service_t::is_within_root(const fs::path &canonical_target) const {
    return is_same_or_descendant_path(root_dir(), canonical_target);
  }

  bool
  transfer_service_t::is_blocked_relative_path(const fs::path &rel_path) const {
    const auto segments = split_lowercase_segments(rel_path);
    if (segments.empty()) {
      return false;
    }
    for (const auto &seg : segments) {
      if (seg == ".env" || seg.starts_with(".env.")) {
        return true;
      }
    }
    return matches_prefix(segments, { ".ssh" }) ||
           matches_prefix(segments, { ".gnupg" }) ||
           matches_prefix(segments, { ".aws" }) ||
           matches_prefix(segments, { ".kube" }) ||
           matches_prefix(segments, { ".docker" }) ||
           matches_prefix(segments, { ".netrc" }) ||
           matches_prefix(segments, { ".git-credentials" }) ||
           matches_prefix(segments, { ".npmrc" }) ||
           matches_prefix(segments, { ".pypirc" }) ||
           matches_prefix(segments, { ".password-store" }) ||
           matches_prefix(segments, { ".azure" }) ||
           matches_prefix(segments, { ".zshrc" }) ||
           matches_prefix(segments, { ".zshenv" }) ||
           matches_prefix(segments, { ".zprofile" }) ||
           matches_prefix(segments, { ".zlogin" }) ||
           matches_prefix(segments, { ".zlogout" }) ||
           matches_prefix(segments, { ".bashrc" }) ||
           matches_prefix(segments, { ".bash_profile" }) ||
           matches_prefix(segments, { ".bash_login" }) ||
           matches_prefix(segments, { ".bash_logout" }) ||
           matches_prefix(segments, { ".profile" }) ||
           matches_prefix(segments, { ".shrc" }) ||
           matches_prefix(segments, { ".zsh_history" }) ||
           matches_prefix(segments, { ".bash_history" }) ||
           matches_prefix(segments, { ".sh_history" }) ||
           matches_prefix(segments, { ".cargo", "credentials" }) ||
           matches_prefix(segments, { ".cargo", "credentials.toml" }) ||
           matches_prefix(segments, { ".config" }) ||
           matches_prefix(segments, { ".local", "share", "lumen" }) ||
           matches_prefix(segments, { "appdata", "roaming", "sunshine" }) ||
           matches_prefix(segments, { "appdata", "local", "sunshine" }) ||
           matches_prefix(segments, { "appdata", "roaming", "lumen" }) ||
           matches_prefix(segments, { "appdata", "local", "lumen" }) ||
           matches_prefix(segments, { "ntuser.dat" }) ||
           matches_prefix(segments, { "ntuser.dat.log1" }) ||
           matches_prefix(segments, { "ntuser.dat.log2" }) ||
           matches_prefix(segments, { "library" });
  }

  void
  transfer_service_t::set_extra_blocked_paths(std::vector<fs::path> paths) {
    std::lock_guard<std::mutex> lock(config_mutex_);
    extra_blocked_paths_ = std::move(paths);
  }

  void
  transfer_service_t::set_extra_blocked_paths_provider(extra_blocked_paths_provider_t provider) {
    std::lock_guard<std::mutex> lock(config_mutex_);
    extra_blocked_paths_provider_ = std::move(provider);
  }

  bool
  transfer_service_t::has_extra_blocked_paths_provider() const {
    std::lock_guard<std::mutex> lock(config_mutex_);
    return static_cast<bool>(extra_blocked_paths_provider_);
  }

  bool
  transfer_service_t::is_blocked_dynamic_path(const fs::path &canonical_target) const {
    const fs::path appdata = platf::appdata();
    std::vector<fs::path> dynamic_paths;
    extra_blocked_paths_provider_t provider;
    fs::path root_dir;
    {
      std::lock_guard<std::mutex> lock(config_mutex_);
      root_dir = root_dir_;
      dynamic_paths.reserve(1 + extra_blocked_paths_.size());
      dynamic_paths.push_back(appdata);
      dynamic_paths.insert(dynamic_paths.end(), extra_blocked_paths_.begin(), extra_blocked_paths_.end());
      provider = extra_blocked_paths_provider_;
    }
    if (provider) {
      auto provided = provider();
      dynamic_paths.insert(
        dynamic_paths.end(),
        std::make_move_iterator(provided.begin()),
        std::make_move_iterator(provided.end())
      );
    }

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
      if (ec || canon.empty() || is_same_component(canon, fs::path {}) || canon == root_dir || !is_same_or_descendant_path(root_dir, canon)) {
        continue;
      }
      if (is_same_or_descendant_path(canon, canonical_target)) {
        return true;
      }
    }
    return false;
  }

  bool
  transfer_service_t::is_blocked_path(const fs::path &canonical_target, const fs::path &rel_path) const {
    return is_blocked_relative_path(rel_path) || is_blocked_dynamic_path(canonical_target);
  }

  bool
  transfer_service_t::is_write_blocked_path(const fs::path &canonical_target, const fs::path &rel_path) const {
    if (is_blocked_path(canonical_target, rel_path)) {
      return true;
    }
    const auto segments = split_lowercase_segments(rel_path);
    return matches_prefix(segments, { "library" }) || matches_prefix(segments, { "appdata" });
  }

  transfer_service_t::resolved_path_t
  transfer_service_t::resolve_or_create_dir(std::string_view raw_path) const {
    resolved_path_t res;
    if (has_control_chars(raw_path) || raw_path.find('#') != std::string_view::npos) {
      res.http_status = 400;
      res.error = "Invalid path";
      return res;
    }

    const auto [root_dir, default_subdir] = snapshot_root_config();
    const std::string trimmed = trim_ascii(raw_path);
    fs::path candidate;
    if (trimmed.empty()) {
      candidate = default_subdir.empty()
        ? root_dir
        : (root_dir / path_from_utf8(default_subdir)).lexically_normal();
    }
    else {
      if (!build_lexically_sandboxed_candidate(root_dir, trimmed, candidate, res.http_status, res.error)) {
        return res;
      }
    }

    const auto lex_rel = relative_within_root(root_dir, candidate);
    if (!lex_rel) {
      res.http_status = 403;
      res.error = "Access outside allowed root is forbidden";
      return res;
    }
    if (has_invalid_dir_segment(*lex_rel)) {
      res.http_status = 400;
      res.error = "Invalid or reserved directory path segment is not allowed";
      return res;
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

    if (has_reparse_point_component(root_dir, candidate)) {
      res.http_status = 403;
      res.error = "Reparse point or junction is not allowed";
      return res;
    }

    ec.clear();
    const auto weak_canon = fs::weakly_canonical(candidate, ec);
    if (ec || weak_canon.empty()) {
      res.http_status = 400;
      res.error = "Unable to resolve directory path";
      return res;
    }

    if (!is_same_or_descendant_path(root_dir, weak_canon)) {
      res.http_status = 403;
      res.error = "Access outside allowed root is forbidden";
      return res;
    }

    const auto rel_before = relative_within_root(root_dir, weak_canon);
    if (!rel_before) {
      res.http_status = 403;
      res.error = "Access outside allowed root is forbidden";
      return res;
    }
    if (has_invalid_dir_segment(*rel_before)) {
      res.http_status = 400;
      res.error = "Invalid or reserved directory path segment is not allowed";
      return res;
    }
    if (is_write_blocked_path(weak_canon, *rel_before)) {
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
    }
    else {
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
    if (ec || !is_same_or_descendant_path(root_dir, canonical) || has_reparse_point_component(root_dir, canonical)) {
      res.http_status = 403;
      res.error = "Access outside allowed root is forbidden";
      return res;
    }

    const auto rel_opt = relative_within_root(root_dir, canonical);
    if (!rel_opt || has_invalid_dir_segment(*rel_opt) || is_write_blocked_path(canonical, *rel_opt)) {
      res.http_status = 403;
      res.error = "Access to sensitive directory is forbidden";
      return res;
    }

    const std::string rel_generic = rel_opt->empty() ? std::string {} : generic_utf8_from_path(*rel_opt);
    if (has_control_chars(rel_generic) || rel_generic.find('#') != std::string_view::npos) {
      res.http_status = 400;
      res.error = "Invalid directory path characters";
      return res;
    }

    res.ok = true;
    res.http_status = 200;
    res.full_path = canonical;
    res.rel_path = *rel_opt;
    return res;
  }

  fs::path
  transfer_service_t::ensure_default_dir() const {
    std::string configured;
    fs::path root_dir;
    {
      std::lock_guard<std::mutex> lock(config_mutex_);
      configured = custom_default_dir_;
      root_dir = root_dir_;
    }

    if (!configured.empty()) {
      const auto resolved = resolve_or_create_dir(configured);
      if (resolved.ok) {
        return resolved.full_path;
      }
      BOOST_LOG(warning) << "WebFiles: configured default dir ["sv << configured << "] is invalid ("sv << resolved.error
                         << "), falling back to built-in default"sv;
    }

    const auto builtin = resolve_or_create_dir("");
    if (builtin.ok) {
      return builtin.full_path;
    }
    return root_dir;
  }

  void
  transfer_service_t::seed_configured_default_dir(std::string_view raw_dir) {
    if (raw_dir.empty() || has_control_chars(raw_dir) || raw_dir.find('#') != std::string_view::npos) {
      return;
    }
    std::lock_guard<std::mutex> lock(config_mutex_);
    custom_default_dir_ = trim_ascii(raw_dir);
  }

  void
  transfer_service_t::restore_configured_default_dir(std::string_view raw_dir) {
    if (has_control_chars(raw_dir) || raw_dir.find('#') != std::string_view::npos) {
      return;
    }
    std::lock_guard<std::mutex> lock(config_mutex_);
    custom_default_dir_ = trim_ascii(raw_dir);
  }

  std::string
  transfer_service_t::configured_default_dir() const {
    std::lock_guard<std::mutex> lock(config_mutex_);
    return custom_default_dir_;
  }

  api_result_t
  transfer_service_t::set_default_dir(std::string_view raw_dir) {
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
          { "status", true },
          { "defaultUploadDir", utf8_from_path(builtin.full_path) },
          { "defaultUploadRelPath", generic_utf8_from_path(builtin.rel_path) },
          { "configValue", "" },
          { "isCustomDefaultDir", false },
        },
      };
    }

    const auto resolved = resolve_or_create_dir(trimmed);
    if (!resolved.ok) {
      return make_error(resolved.http_status, resolved.error);
    }

    const std::string rel_str = generic_utf8_from_path(resolved.rel_path);
    bool is_builtin = false;
    std::string config_val;
    {
      std::lock_guard<std::mutex> lock(config_mutex_);
      is_builtin = (rel_str == default_subdir_);
      config_val = is_builtin ?
                     std::string {} :
                     (rel_str.empty() ? std::string("~") : ("~/" + rel_str));
      custom_default_dir_ = config_val;
    }

    return api_result_t {
      200,
      nlohmann::json {
        { "status", true },
        { "defaultUploadDir", utf8_from_path(resolved.full_path) },
        { "defaultUploadRelPath", rel_str },
        { "configValue", config_val },
        { "isCustomDefaultDir", !is_builtin },
      },
    };
  }

  transfer_service_t::resolved_path_t
  transfer_service_t::resolve_existing_path(std::string_view raw_path) const {
    resolved_path_t res;
    if (has_control_chars(raw_path)) {
      res.http_status = 400;
      res.error = "Invalid path";
      return res;
    }

    const fs::path root_dir = this->root_dir();
    fs::path candidate;
    if (raw_path.empty()) {
      candidate = ensure_default_dir().lexically_normal();
    }
    else {
      if (!build_lexically_sandboxed_candidate(root_dir, raw_path, candidate, res.http_status, res.error)) {
        return res;
      }
    }

    if (has_reparse_point_component(root_dir, candidate)) {
      res.http_status = 403;
      res.error = "Reparse point or junction is not allowed";
      return res;
    }

    std::error_code ec;
    auto sym_status = fs::symlink_status(candidate, ec);
    if ((ec || !fs::exists(sym_status)) && candidate == root_dir) {
      ec.clear();
      fs::create_directories(root_dir, ec);
      ec.clear();
      sym_status = fs::symlink_status(candidate, ec);
    }
    if (ec || !fs::exists(sym_status)) {
      res.http_status = 404;
      res.error = "Path not found";
      return res;
    }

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

    if (!is_same_or_descendant_path(root_dir, canonical) || has_reparse_point_component(root_dir, canonical)) {
      res.http_status = 403;
      res.error = "Access outside allowed root is forbidden";
      return res;
    }

    const auto rel_opt = relative_within_root(root_dir, canonical);
    if (!rel_opt) {
      res.http_status = 403;
      res.error = "Unable to resolve relative path";
      return res;
    }

    if (has_reserved_segment(*rel_opt)) {
      res.http_status = 400;
      res.error = "Reserved path segment is not allowed";
      return res;
    }

    if (is_blocked_path(canonical, *rel_opt)) {
      res.http_status = 403;
      res.error = "Access to sensitive directory is forbidden";
      return res;
    }

    res.ok = true;
    res.http_status = 200;
    res.full_path = canonical;
    res.rel_path = *rel_opt;
    return res;
  }

  api_result_t
  transfer_service_t::list_directory(std::string_view raw_path, bool include_hidden) const {
    const fs::path root_dir = this->root_dir();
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
      const auto name = utf8_from_path(entry_path.filename());
      if (name.empty() || !is_valid_utf8(name) || is_temp_part_name(name)) {
        continue;
      }
      if (!include_hidden && name.front() == '.') {
        continue;
      }
      if (has_reparse_point_component(root_dir, entry_path)) {
        continue;
      }

      std::error_code stat_ec;
      const auto canonical_entry = fs::canonical(entry_path, stat_ec);
      if (stat_ec || !is_same_or_descendant_path(root_dir, canonical_entry)) {
        continue;
      }
      const auto canonical_entry_str = utf8_from_path(canonical_entry);
      if (!is_valid_utf8(canonical_entry_str)) {
        continue;
      }
      const auto rel_entry = fs::relative(canonical_entry, root_dir, stat_ec);
      if (stat_ec || has_reserved_segment(rel_entry) || is_blocked_path(canonical_entry, rel_entry)) {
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
        { "name", item.name },
        { "path", item.path },
        { "isDir", item.is_dir },
        { "size", item.size },
        { "mtimeMs", item.mtime_ms },
      });
    }

    const auto default_dir = ensure_default_dir();
    const auto default_rel = relative_within_root(root_dir, default_dir);
    const std::string default_rel_str = default_rel ? generic_utf8_from_path(*default_rel) : std::string {};
    const bool is_custom_default = !configured_default_dir().empty();

    nlohmann::json shortcuts = nlohmann::json::array();
    shortcuts.push_back(nlohmann::json {
      { "key", "default" },
      { "path", utf8_from_path(default_dir) },
    });

    const std::array<std::pair<const char *, const char *>, 3> candidate_shortcuts { {
      { "downloads", "Downloads" },
      { "desktop", "Desktop" },
      { "documents", "Documents" },
    } };
    for (const auto &[key, subdir] : candidate_shortcuts) {
      std::error_code sc_ec;
      const auto p = root_dir / subdir;
      if (fs::exists(p, sc_ec) && fs::is_directory(p, sc_ec) && !has_reparse_point_component(root_dir, p)) {
        const auto canon = fs::canonical(p, sc_ec);
        if (!sc_ec && is_same_or_descendant_path(root_dir, canon) && canon != default_dir) {
          shortcuts.push_back(nlohmann::json {
            { "key", key },
            { "path", utf8_from_path(canon) },
          });
        }
      }
    }
    if (root_dir != default_dir) {
      shortcuts.push_back(nlohmann::json {
        { "key", "home" },
        { "path", utf8_from_path(root_dir) },
      });
    }

    std::string parent_path;
    if (resolved.full_path != root_dir) {
      const auto p = resolved.full_path.parent_path();
      if (is_same_or_descendant_path(root_dir, p)) {
        parent_path = utf8_from_path(p);
      }
    }

    return api_result_t {
      200,
      nlohmann::json {
        { "status", true },
        { "root", utf8_from_path(root_dir) },
        { "path", utf8_from_path(resolved.full_path) },
        { "relPath", generic_utf8_from_path(resolved.rel_path) },
        { "parent", parent_path },
        { "defaultUploadDir", utf8_from_path(default_dir) },
        { "defaultUploadRelPath", default_rel_str },
        { "isCustomDefaultDir", is_custom_default },
        { "maxFileSize", max_file_size_ },
        { "chunkSize", DEFAULT_CHUNK_SIZE },
        { "truncated", truncated },
        { "shortcuts", std::move(shortcuts) },
        { "entries", std::move(entries) },
      },
    };
  }

  download_info_t
  transfer_service_t::prepare_download(std::string_view raw_path) const {
    download_info_t info;
    if (raw_path.empty()) {
      info.http_status = 400;
      info.error = "File path is required";
      return info;
    }

    const fs::path root_dir = this->root_dir();
    const auto resolved = resolve_existing_path(raw_path);
    if (!resolved.ok) {
      info.http_status = resolved.http_status;
      info.error = resolved.error;
      return info;
    }

    const auto filename = utf8_from_path(resolved.full_path.filename());
    if (is_temp_part_name(filename)) {
      info.http_status = 403;
      info.error = "Temporary staging file cannot be downloaded";
      return info;
    }

#ifdef _WIN32
    HANDLE raw_handle = CreateFileW(
      resolved.full_path.c_str(),
      GENERIC_READ,
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
      nullptr,
      OPEN_EXISTING,
      FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN,
      nullptr
    );
    if (raw_handle == INVALID_HANDLE_VALUE) {
      const DWORD err = GetLastError();
      if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
        info.http_status = 404;
        info.error = "Path not found";
      }
      else if (err == ERROR_ACCESS_DENIED) {
        info.http_status = 403;
        info.error = "Permission denied";
      }
      else {
        info.http_status = 500;
        info.error = "Failed to open file for reading";
      }
      return info;
    }

    BY_HANDLE_FILE_INFORMATION file_info {};
    if (!GetFileInformationByHandle(raw_handle, &file_info)) {
      CloseHandle(raw_handle);
      info.http_status = 500;
      info.error = "Unable to inspect file metadata";
      return info;
    }
    if ((file_info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
      CloseHandle(raw_handle);
      info.http_status = 403;
      info.error = "Symlink or reparse target is not allowed";
      return info;
    }
    if ((file_info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
      CloseHandle(raw_handle);
      info.http_status = 400;
      info.error = "Target path is not a regular file";
      return info;
    }

    {
      auto strip_win32_extended_prefix = [](std::wstring p) -> std::wstring {
        if (p.starts_with(L"\\\\?\\UNC\\")) {
          return L"\\\\" + p.substr(8);
        }
        if (p.starts_with(L"\\\\?\\")) {
          return p.substr(4);
        }
        return p;
      };
      const DWORD final_len = GetFinalPathNameByHandleW(raw_handle, nullptr, 0, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
      if (final_len == 0) {
        CloseHandle(raw_handle);
        info.http_status = 403;
        info.error = "Unable to verify opened file path";
        return info;
      }
      std::wstring final_buf(static_cast<std::size_t>(final_len), L'\0');
      const DWORD written = GetFinalPathNameByHandleW(
        raw_handle,
        final_buf.data(),
        final_len,
        FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
      if (written == 0 || written >= final_len) {
        CloseHandle(raw_handle);
        info.http_status = 403;
        info.error = "Unable to verify opened file path";
        return info;
      }
      final_buf.resize(static_cast<std::size_t>(written));
      const fs::path actual_path = fs::path(strip_win32_extended_prefix(std::move(final_buf))).lexically_normal();
      if (!is_same_or_descendant_path(root_dir, actual_path)) {
        CloseHandle(raw_handle);
        info.http_status = 403;
        info.error = "Access outside allowed root is forbidden";
        return info;
      }
      const auto actual_rel = relative_within_root(root_dir, actual_path);
      if (!actual_rel || is_blocked_path(actual_path, *actual_rel)) {
        CloseHandle(raw_handle);
        info.http_status = 403;
        info.error = "Access to sensitive directory is forbidden";
        return info;
      }
      if (is_temp_part_name(utf8_from_path(actual_path.filename()))) {
        CloseHandle(raw_handle);
        info.http_status = 403;
        info.error = "Temporary staging file cannot be downloaded";
        return info;
      }
    }

    LARGE_INTEGER file_size {};
    if (!GetFileSizeEx(raw_handle, &file_size) || file_size.QuadPart < 0) {
      CloseHandle(raw_handle);
      info.http_status = 500;
      info.error = "Invalid file size";
      return info;
    }

    info.ok = true;
    info.http_status = 200;
    info.full_path = resolved.full_path;
    info.filename = filename;
    info.size = static_cast<std::uint64_t>(file_size.QuadPart);
    info.native_handle = raw_handle;
    return info;
#else
    int raw_fd = -1;
    do {
      raw_fd = ::open(resolved.full_path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    } while (raw_fd < 0 && errno == EINTR);

    if (raw_fd < 0) {
      if (errno == ELOOP) {
        info.http_status = 403;
        info.error = "Symlink target is not allowed";
      }
      else if (errno == EACCES || errno == EPERM) {
        info.http_status = 403;
        info.error = "Permission denied";
      }
      else if (errno == ENOENT) {
        info.http_status = 404;
        info.error = "Path not found";
      }
      else {
        info.http_status = 500;
        info.error = "Failed to open file for reading";
      }
      return info;
    }

    struct stat st {};
    if (::fstat(raw_fd, &st) != 0) {
      ::close(raw_fd);
      info.http_status = 500;
      info.error = "Unable to inspect file metadata";
      return info;
    }
    if (!S_ISREG(st.st_mode)) {
      ::close(raw_fd);
      info.http_status = 400;
      info.error = "Target path is not a regular file";
      return info;
    }
    if (st.st_size < 0) {
      ::close(raw_fd);
      info.http_status = 500;
      info.error = "Invalid file size";
      return info;
    }

  #ifdef __APPLE__
    char actual_path_buf[PATH_MAX] {};
    if (::fcntl(raw_fd, F_GETPATH, actual_path_buf) != 0 || actual_path_buf[0] == '\0') {
      ::close(raw_fd);
      info.http_status = 403;
      info.error = "Unable to verify canonical file path";
      return info;
    }
    {
      std::error_code path_ec;
      const fs::path actual_path = fs::weakly_canonical(fs::path(actual_path_buf), path_ec);
      if (path_ec || !is_same_or_descendant_path(root_dir, actual_path)) {
        ::close(raw_fd);
        info.http_status = 403;
        info.error = "Access outside allowed root is forbidden";
        return info;
      }
      const auto actual_rel = fs::relative(actual_path, root_dir, path_ec);
      if (path_ec || is_blocked_path(actual_path, actual_rel)) {
        ::close(raw_fd);
        info.http_status = 403;
        info.error = "Access to sensitive directory is forbidden";
        return info;
      }
      if (is_temp_part_name(utf8_from_path(actual_path.filename()))) {
        ::close(raw_fd);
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
    info.native_handle = raw_fd;
    return info;
#endif
  }

  fs::path
  transfer_service_t::move_temp_to_unique_target(
    const fs::path &temp_path,
    const fs::path &dir,
    std::string_view filename,
    std::error_code &ec
  ) const {
    ec.clear();
    const fs::path raw_name = path_from_utf8(filename);
    const std::string stem = utf8_from_path(raw_name.stem());
    const std::string ext = utf8_from_path(raw_name.extension());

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
      if (MoveFileExW(temp_path.c_str(), candidate.c_str(), 0)) {
        ec.clear();
        return true;
      }
      const DWORD err = GetLastError();
      if (err == ERROR_FILE_EXISTS || err == ERROR_ALREADY_EXISTS) {
        return false;
      }
      ec = std::error_code(static_cast<int>(err), std::system_category());
      return true;
#endif
    };

    fs::path candidate = dir / raw_name;
    if (try_move_exclusive(candidate)) {
      return candidate;
    }

    for (int idx = 1; idx <= 9999; ++idx) {
      candidate = dir / path_from_utf8(stem + " (" + std::to_string(idx) + ")" + ext);
      if (try_move_exclusive(candidate)) {
        return candidate;
      }
    }

    for (int attempt = 0; attempt < 8; ++attempt) {
      candidate = dir / path_from_utf8(stem + "_" + generate_upload_id().substr(0, 8) + ext);
      if (try_move_exclusive(candidate)) {
        return candidate;
      }
    }

    ec = std::make_error_code(std::errc::file_exists);
    return {};
  }

  void
  transfer_service_t::remove_temp_file(const fs::path &temp_path) {
    if (temp_path.empty()) {
      return;
    }
    std::error_code ec;
    fs::remove(temp_path, ec);
  }

  bool
  transfer_service_t::is_session_expired_locked(
    const upload_session_t &session,
    std::chrono::steady_clock::time_point now
  ) const {
    return (now - session.last_activity > session_ttl_) ||
           (now - session.created_at > max_session_lifetime_);
  }

  void
  transfer_service_t::close_session_handle_locked(upload_session_t &session) {
#ifdef _WIN32
    if (session.handle != INVALID_HANDLE_VALUE) {
      CloseHandle(session.handle);
      session.handle = INVALID_HANDLE_VALUE;
    }
#else
    if (session.fd >= 0) {
      ::close(session.fd);
      session.fd = -1;
    }
#endif
  }

  bool
  transfer_service_t::is_session_handle_open_locked(const upload_session_t &session) {
#ifdef _WIN32
    return session.handle != INVALID_HANDLE_VALUE;
#else
    return session.fd >= 0;
#endif
  }

  std::size_t
  transfer_service_t::prune_expired_locked(std::chrono::steady_clock::time_point now) {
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
      }
      else {
        ++it;
      }
    }
    return removed;
  }

  std::size_t
  transfer_service_t::prune_expired() {
    std::lock_guard<std::mutex> lock(sessions_mutex_);
    return prune_expired_locked(std::chrono::steady_clock::now());
  }

  std::size_t
  transfer_service_t::cleanup_orphaned_part_files() {
    std::unordered_set<std::string> active_temps;
    {
      std::lock_guard<std::mutex> lock(sessions_mutex_);
      for (const auto &[id, session] : sessions_) {
        std::lock_guard<std::mutex> slock(session->mutex);
        if (!session->temp_path.empty()) {
          active_temps.insert(utf8_from_path(session->temp_path));
        }
      }
    }

    const auto [root_dir, default_subdir] = snapshot_root_config();
    std::vector<fs::path> scan_dirs;
    auto add_dir_if_valid = [&](const fs::path &dir) {
      std::error_code ec;
      if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec) || has_reparse_point_component(root_dir, dir)) {
        return;
      }
      const auto canon = fs::canonical(dir, ec);
      if (ec || !is_same_or_descendant_path(root_dir, canon)) {
        return;
      }
      if (std::find(scan_dirs.begin(), scan_dirs.end(), canon) == scan_dirs.end()) {
        scan_dirs.push_back(canon);
      }
    };

    add_dir_if_valid(default_subdir.empty() ? root_dir : (root_dir / path_from_utf8(default_subdir)));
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
        const auto name = utf8_from_path(entry_path.filename());
        if (!is_temp_part_name(name)) {
          continue;
        }
        if (active_temps.contains(utf8_from_path(entry_path))) {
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

  void
  transfer_service_t::cleanup_all() {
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

  api_result_t
  transfer_service_t::init_upload(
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

    if (const auto avail = available_disk_bytes(resolved.full_path); avail && *avail < total_size) {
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
    session->temp_path = resolved.full_path / path_from_utf8(std::string(kTempPrefix) + session->id + std::string(kTempSuffix));
    session->total_size = total_size;
    session->received_bytes = 0;
    session->created_at = now;
    session->last_activity = now;

#ifdef _WIN32
    HANDLE h = CreateFileW(
      session->temp_path.c_str(),
      GENERIC_WRITE,
      0,
      nullptr,
      CREATE_NEW,
      FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
      nullptr
    );
    if (h == INVALID_HANDLE_VALUE) {
      return make_error(500, "Failed to create upload staging file");
    }
    session->handle = h;
#else
    int raw_fd = -1;
    do {
      raw_fd = ::open(session->temp_path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    } while (raw_fd < 0 && errno == EINTR);
    if (raw_fd < 0) {
      return make_error(500, "Failed to create upload staging file");
    }
    session->fd = raw_fd;
#endif

    const std::string upload_id = session->id;
    sessions_.emplace(upload_id, std::move(session));

    return api_result_t {
      200,
      nlohmann::json {
        { "status", true },
        { "uploadId", upload_id },
        { "chunkSize", DEFAULT_CHUNK_SIZE },
        { "maxFileSize", max_file_size_ },
      },
    };
  }

  api_result_t
  transfer_service_t::write_chunk(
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
      }
      else if (offset > session->received_bytes) {
        return make_error(409, "Chunk offset skips unreceived bytes");
      }
      else if (length > session->total_size || offset > session->total_size - length) {
        return make_error(400, "Chunk exceeds declared file size");
      }
      else {
        bool write_ok = true;
        bool disk_full = false;
        if (length > 0 && data != nullptr) {
#ifdef _WIN32
          LARGE_INTEGER li {};
          li.QuadPart = static_cast<LONGLONG>(offset);
          if (!SetFilePointerEx(session->handle, li, nullptr, FILE_BEGIN)) {
            write_ok = false;
          }
          else {
            std::size_t written_total = 0;
            while (written_total < length) {
              const DWORD to_write = static_cast<DWORD>(std::min<std::size_t>(length - written_total, 0x7FFFFFFFu));
              DWORD written = 0;
              if (!WriteFile(session->handle, data + written_total, to_write, &written, nullptr) || written == 0) {
                write_ok = false;
                disk_full = (GetLastError() == ERROR_DISK_FULL);
                break;
              }
              written_total += written;
            }
          }
#else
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
              disk_full = (errno == ENOSPC);
              break;
            }
            if (n == 0) {
              write_ok = false;
              break;
            }
            written += static_cast<std::size_t>(n);
          }
#endif
        }

        if (!write_ok) {
          close_session_handle_locked(*session);
          session->finalized = true;
          temp_to_remove = session->temp_path;
          drop_session = true;
          fail_status = disk_full ? 507 : 500;
          fail_error = disk_full ? "Insufficient disk space" : "Failed to write upload chunk";
        }
        else {
          session->received_bytes = std::max(session->received_bytes, offset + static_cast<std::uint64_t>(length));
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
        { "status", true },
        { "receivedBytes", received_bytes },
        { "totalSize", total_size },
      },
    };
  }

  api_result_t
  transfer_service_t::finish_upload(std::string_view upload_id) {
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
      }
      else if (session->received_bytes != session->total_size) {
        return make_error(400, "Upload is incomplete");
      }
      else {
        session_id = session->id;
        target_dir = session->target_dir;
        filename = session->filename;
        temp_path = session->temp_path;
        total_size = session->total_size;

#ifdef _WIN32
        if (session->handle != INVALID_HANDLE_VALUE) {
          flush_ok = (FlushFileBuffers(session->handle) != 0);
          if (!CloseHandle(session->handle)) {
            flush_ok = false;
          }
          session->handle = INVALID_HANDLE_VALUE;
        }
#else
        if (session->fd >= 0) {
          const int close_rc = ::close(session->fd);
          session->fd = -1;
          flush_ok = (close_rc == 0);
        }
#endif
        session->finalized = true;
      }
    }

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

    const fs::path root_dir = this->root_dir();
    std::error_code dir_ec;
    const auto canon_dir = fs::canonical(target_dir, dir_ec);
    const auto rel_dir = dir_ec ? fs::path() : fs::relative(canon_dir, root_dir, dir_ec);
    if (dir_ec || !fs::is_directory(canon_dir, dir_ec) || !is_same_or_descendant_path(root_dir, canon_dir) ||
        has_reparse_point_component(root_dir, canon_dir) || has_reserved_segment(rel_dir) ||
        is_write_blocked_path(canon_dir, rel_dir)) {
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

    const auto rel = relative_within_root(root_dir, final_path);

    BOOST_LOG(info) << "WebFiles: uploaded ["sv << utf8_from_path(final_path) << "] ("sv << total_size << " bytes)"sv;

    return api_result_t {
      200,
      nlohmann::json {
        { "status", true },
        { "path", utf8_from_path(final_path) },
        { "relPath", rel ? generic_utf8_from_path(*rel) : utf8_from_path(final_path.filename()) },
        { "filename", utf8_from_path(final_path.filename()) },
        { "size", total_size },
      },
    };
  }

  api_result_t
  transfer_service_t::abort_upload(std::string_view upload_id) {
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
        { "status", true },
        { "aborted", aborted },
      },
    };
  }

  transfer_service_t &
  default_service() {
#ifdef _WIN32
    static std::mutex g_service_mutex;
    static std::unique_ptr<transfer_service_t> g_interactive_service;
    static std::unique_ptr<transfer_service_t> g_system_fallback;
    std::lock_guard<std::mutex> lock(g_service_mutex);
    if (g_interactive_service) {
      return *g_interactive_service;
    }
    auto root = default_root_dir(false);
    if (!is_windows_system_profile_dir(root)) {
      g_interactive_service = std::make_unique<transfer_service_t>(
        std::move(root),
        MAX_FILE_SIZE,
        UPLOAD_SESSION_TTL,
        UPLOAD_SESSION_MAX_LIFETIME,
        std::string {}
      );
      return *g_interactive_service;
    }
    if (!g_system_fallback) {
      g_system_fallback = std::make_unique<transfer_service_t>(
        std::move(root),
        MAX_FILE_SIZE,
        UPLOAD_SESSION_TTL,
        UPLOAD_SESSION_MAX_LIFETIME,
        std::string {}
      );
    }
    return *g_system_fallback;
#else
    static transfer_service_t instance(
      default_root_dir(false),
      MAX_FILE_SIZE,
      UPLOAD_SESSION_TTL,
      UPLOAD_SESSION_MAX_LIFETIME,
      std::string {}
    );
    return instance;
#endif
  }
}  // namespace web_files
