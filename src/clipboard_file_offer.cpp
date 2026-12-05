/**
 * @file src/clipboard_file_offer.cpp
 * @brief Files copied on the host, offered to streaming clients for pasting.
 */
#include "clipboard_file_offer.h"

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstring>
#include <deque>
#include <mutex>
#include <set>
#include <stdexcept>
#include <system_error>
#include <unordered_map>
#include <utility>

#include "clipboard.h"
#include "config.h"
#include "crypto.h"
#include "logging.h"

#ifdef _WIN32
  #include <windows.h>

  #include "platform/windows/misc.h"
#else
  #include <fcntl.h>
  #include <sys/stat.h>
  #include <unistd.h>
#endif

using namespace std::literals;
namespace fs = std::filesystem;

namespace clipboard_file_offer {
  namespace {
    using clock_t = std::chrono::steady_clock;

    /// File identity recorded at registration time so swapped/modified files are never served under stale offers.
    struct identity_t {
      std::uint64_t volume = 0;
      std::uint64_t file_lo = 0;
      std::uint64_t file_hi = 0;
      std::uint64_t size = 0;
      std::int64_t mtime_ns = 0;

      bool operator==(const identity_t &) const = default;
    };

    struct source_t {
      fs::path path;  ///< Empty for folders
      identity_t identity;
    };

    struct stored_t {
      offer_t offer;
      std::vector<source_t> sources;  ///< Parallel to offer.entries
      clock_t::time_point expires_at;
    };

    std::mutex g_mu;
    std::unordered_map<std::string, stored_t> g_offers;
    std::deque<std::string> g_order;  ///< Offer ids, oldest first

    std::string make_id() {
      const auto random = crypto::rand(32);
      if (random.size() != 32) {
        throw std::runtime_error("clipboard_file_offer: CSPRNG failed");
      }
      static constexpr char kHex[] = "0123456789abcdef";
      std::string out;
      out.reserve(64);
      for (const auto byte : random) {
        const auto b = static_cast<std::uint8_t>(byte);
        out += kHex[b >> 4];
        out += kHex[b & 0xF];
      }
      return out;
    }

    /// Caller holds g_mu.
    void sweep_locked(clock_t::time_point now) {
      for (auto it = g_order.begin(); it != g_order.end();) {
        auto found = g_offers.find(*it);
        if (found == g_offers.end() || found->second.expires_at <= now) {
          if (found != g_offers.end()) {
            g_offers.erase(found);
          }
          it = g_order.erase(it);
        } else {
          ++it;
        }
      }
    }

    fs::path from_utf8(std::string_view s) {
      return fs::path(std::u8string(reinterpret_cast<const char8_t *>(s.data()), s.size()));
    }

    std::string to_utf8(const std::u8string &s) {
      return std::string(reinterpret_cast<const char *>(s.data()), s.size());
    }

    std::size_t utf16_units(std::string_view s) {
      std::size_t units = 0;
      for (unsigned char c : s) {
        if ((c & 0xC0) != 0x80) {
          units += (c >= 0xF0) ? 2 : 1;
        }
      }
      return units;
    }

    std::string fold_ascii(std::string s) {
      std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
      });
      return s;
    }

    std::int64_t unix_mtime(const fs::path &p) {
#ifdef _WIN32
      std::error_code ec;
      const auto t = fs::last_write_time(p, ec);
      if (ec) {
        return 0;
      }
      const auto sys = std::chrono::clock_cast<std::chrono::system_clock>(t);
      return std::chrono::duration_cast<std::chrono::seconds>(sys.time_since_epoch()).count();
#else
      struct stat st {};
      if (::lstat(p.c_str(), &st) != 0) {
        return 0;
      }
  #ifdef __APPLE__
      return static_cast<std::int64_t>(st.st_mtimespec.tv_sec);
  #else
      return static_cast<std::int64_t>(st.st_mtim.tv_sec);
  #endif
#endif
    }

    bool is_link_like(const fs::path &path) {
      std::error_code ec;
      if (fs::is_symlink(fs::symlink_status(path, ec))) {
        return true;
      }
#ifdef _WIN32
      WIN32_FIND_DATAW data {};
      HANDLE find = FindFirstFileW(path.c_str(), &data);
      if (find == INVALID_HANDLE_VALUE) {
        return false;
      }
      FindClose(find);
      if (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
        return data.dwReserved0 == IO_REPARSE_TAG_MOUNT_POINT || data.dwReserved0 == IO_REPARSE_TAG_SYMLINK;
      }
#endif
      return false;
    }

    template<class F>
    bool as_user(F &&body) {
#ifdef _WIN32
      if (!platf::is_running_as_system()) {
        body();
        return true;
      }
      HANDLE token = platf::retrieve_interactive_users_token(false);
      if (token == nullptr) {
        return false;
      }
      const auto ec = platf::impersonate_current_user(token, [&]() {
        body();
      });
      CloseHandle(token);
      return !ec;
#else
      body();
      return true;
#endif
    }

    struct listing_t {
      std::vector<entry_t> entries;
      std::vector<source_t> sources;
      std::uint64_t total = 0;
      std::string error;
      std::string detail;
      std::string cause;
    };

#ifdef _WIN32
    std::int64_t filetime_to_unix_ns(const FILETIME &ft) {
      const auto ticks = (static_cast<std::int64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
      return (ticks - 116444736000000000LL) * 100;
    }

    bool identity_of(HANDLE h, identity_t &out) {
      BY_HANDLE_FILE_INFORMATION info {};
      if (!GetFileInformationByHandle(h, &info) || (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        return false;
      }
      out.volume = info.dwVolumeSerialNumber;
      out.file_lo = (static_cast<std::uint64_t>(info.nFileIndexHigh) << 32) | info.nFileIndexLow;
      out.file_hi = 0;
      out.size = (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
      out.mtime_ns = filetime_to_unix_ns(info.ftLastWriteTime);
      FILE_ID_INFO id {};
      if (GetFileInformationByHandleEx(h, FileIdInfo, &id, sizeof(id))) {
        out.volume = id.VolumeSerialNumber;
        std::memcpy(&out.file_lo, id.FileId.Identifier, 8);
        std::memcpy(&out.file_hi, id.FileId.Identifier + 8, 8);
      }
      return true;
    }
#else
    bool identity_of(int fd, identity_t &out) {
      struct stat st {};
      if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        return false;
      }
      out.volume = static_cast<std::uint64_t>(st.st_dev);
      out.file_lo = static_cast<std::uint64_t>(st.st_ino);
      out.file_hi = 0;
      out.size = static_cast<std::uint64_t>(st.st_size);
  #ifdef __APPLE__
      const auto &mt = st.st_mtimespec;
  #else
      const auto &mt = st.st_mtim;
  #endif
      out.mtime_ns = static_cast<std::int64_t>(mt.tv_sec) * 1000000000LL + mt.tv_nsec;
      return true;
    }
#endif

    bool missing(const std::error_code &ec) {
#ifdef _WIN32
      if (ec.category() == std::system_category() && (ec.value() == ERROR_FILE_NOT_FOUND || ec.value() == ERROR_PATH_NOT_FOUND)) {
        return true;
      }
#endif
      return ec == std::errc::no_such_file_or_directory;
    }

    std::string describe(const std::error_code &ec) {
      return "system error " + std::to_string(ec.value()) + ": " + ec.message();
    }

    open_file_t open_source(const fs::path &source, identity_t &identity, std::error_code *why = nullptr) {
      const auto fail = [why](std::error_code ec) {
        if (why != nullptr) {
          *why = ec;
        }
        return open_file_t {};
      };
#ifdef _WIN32
      HANDLE h = CreateFileW(
        source.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_SEQUENTIAL_SCAN,
        nullptr
      );
      if (h == INVALID_HANDLE_VALUE) {
        return fail(std::error_code(static_cast<int>(GetLastError()), std::system_category()));
      }
      open_file_t file(h, 0);
      if (!identity_of(h, identity)) {
        return fail(std::make_error_code(std::errc::not_supported));
      }
      return open_file_t(file.release(), identity.size);
#else
      const int fd = ::open(source.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW);
      if (fd < 0) {
        return fail(std::error_code(errno, std::generic_category()));
      }
      open_file_t file(fd, 0);
      if (!identity_of(fd, identity)) {
        return fail(std::make_error_code(std::errc::not_supported));
      }
      const int flags = ::fcntl(fd, F_GETFL);
      if (flags >= 0) {
        ::fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
      }
      return open_file_t(file.release(), identity.size);
#endif
    }

    bool add_entry(listing_t &out, std::string rel, const fs::path &source, bool dir) {
      if (out.entries.size() >= kMaxEntries) {
        out.error = "too_many_entries";
        return false;
      }
      if (!valid_utf8(rel)) {
        out.error = "bad_name";
        out.detail = rel;
        return false;
      }
      source_t src;
      entry_t e;
      if (!dir) {
        std::error_code why;
        if (!open_source(source, src.identity, &why).valid()) {
          out.error = missing(why) ? "not_found" : "unreadable";
          out.detail = to_utf8(source.u8string());
          out.cause = describe(why);
          return false;
        }
        src.path = source;
        e.size = src.identity.size;
        const auto ns = src.identity.mtime_ns;
        e.mtime = ns / 1000000000LL - (ns % 1000000000LL < 0 ? 1 : 0);
      } else {
        e.mtime = unix_mtime(source);
      }
      e.path = std::move(rel);
      e.dir = dir;
      out.total += e.size;
      out.entries.push_back(std::move(e));
      out.sources.push_back(std::move(src));
      return true;
    }

    void list_as_user(const std::vector<std::string> &paths, listing_t &out) noexcept {
      try {
        std::set<std::string> top_names;
        for (const auto &raw : paths) {
          const auto input = input_path(raw);
          if (!input) {
            out.error = "not_found";
            out.detail = raw;
            return;
          }
          fs::path in = *input;
          if (in.filename().empty() && in.has_relative_path()) {
            in = in.parent_path();
          }
          const fs::path name = in.filename();
          if (name.empty()) {
            out.error = "unsupported";
            out.detail = raw;
            return;
          }
          if (!top_names.insert(fold_ascii(to_utf8(name.u8string()))).second) {
            out.error = "duplicate_name";
            out.detail = raw;
            return;
          }

          if (is_link_like(in)) {
            out.error = "unsupported";
            out.detail = raw;
            return;
          }
          std::error_code ec;
          const auto st = fs::status(in, ec);
          if (ec || !fs::exists(st)) {
            out.error = !ec || missing(ec) ? "not_found" : "unreadable";
            out.detail = raw;
            if (ec) {
              out.cause = describe(ec);
            }
            return;
          }
          auto top = relative_path(name, {});
          if (!top) {
            out.error = "path_too_long";
            out.detail = raw;
            return;
          }

          if (fs::is_regular_file(st)) {
            if (!add_entry(out, *top, in, false)) {
              return;
            }
            continue;
          }
          if (!fs::is_directory(st)) {
            out.error = "unsupported";
            out.detail = raw;
            return;
          }

          if (!add_entry(out, *top, in, true)) {
            return;
          }
          fs::recursive_directory_iterator it(in, fs::directory_options::none, ec);
          const fs::recursive_directory_iterator end;
          fs::path last = in;
          for (; !ec && it != end; it.increment(ec)) {
            const auto &entry = *it;
            last = entry.path();
            if (is_link_like(entry.path())) {
              it.disable_recursion_pending();
              continue;
            }
            std::error_code entry_ec;
            const bool dir = entry.is_directory(entry_ec);
            const bool file = !dir && entry.is_regular_file(entry_ec);
            if (entry_ec) {
              out.error = "unreadable";
              out.detail = to_utf8(entry.path().u8string());
              return;
            }
            if (!dir && !file) {
              continue;
            }
            auto rel = relative_path(name, entry.path().lexically_relative(in));
            if (!rel) {
              out.error = "path_too_long";
              out.detail = to_utf8(entry.path().u8string());
              return;
            }
            if (!add_entry(out, std::move(*rel), entry.path(), dir)) {
              return;
            }
          }
          if (ec) {
            out.error = missing(ec) ? "not_found" : "unreadable";
            out.detail = to_utf8(last.u8string());
            out.cause = describe(ec);
            return;
          }
        }
      } catch (...) {
        out.error = "internal";
      }
    }

    std::string status_text_for(int status_code) {
      switch (status_code) {
        case 200:
          return "200 OK";
        case 206:
          return "206 Partial Content";
        case 403:
          return "403 Forbidden";
        case 404:
          return "404 Not Found";
        case 409:
          return "409 Conflict";
        case 410:
          return "410 Gone";
        case 416:
          return "416 Range Not Satisfiable";
        case 503:
          return "503 Service Unavailable";
        default:
          return std::to_string(status_code) + " Error";
      }
    }
  }  // namespace

  bool valid_utf8(std::string_view text) {
    for (std::size_t i = 0; i < text.size();) {
      const auto c = static_cast<unsigned char>(text[i]);
      if (c == 0) {
        return false;
      }
      if (c < 0x80) {
        ++i;
        continue;
      }
      std::size_t extra = 0;
      std::uint32_t cp = 0;
      if ((c & 0xE0) == 0xC0) {
        extra = 1;
        cp = c & 0x1F;
      } else if ((c & 0xF0) == 0xE0) {
        extra = 2;
        cp = c & 0x0F;
      } else if ((c & 0xF8) == 0xF0) {
        extra = 3;
        cp = c & 0x07;
      } else {
        return false;
      }
      if (text.size() - i <= extra) {
        return false;
      }
      for (std::size_t k = 1; k <= extra; ++k) {
        const auto cc = static_cast<unsigned char>(text[i + k]);
        if ((cc & 0xC0) != 0x80) {
          return false;
        }
        cp = (cp << 6) | (cc & 0x3F);
      }
      if ((extra == 1 && cp < 0x80) ||
          (extra == 2 && cp < 0x800) ||
          (extra == 3 && (cp < 0x10000 || cp > 0x10FFFF)) ||
          (cp >= 0xD800 && cp <= 0xDFFF)) {
        return false;
      }
      i += extra + 1;
    }
    return true;
  }

  std::optional<std::vector<std::string>> validate_inbound_relative_path(std::string_view path) {
    if (path.empty() || path.size() > 1024 || !valid_utf8(path)) {
      return std::nullopt;
    }
    if (path.front() == '/' || path.back() == '/' || path.find_first_of("\\:") != std::string_view::npos) {
      return std::nullopt;
    }

    std::vector<std::string> segments;
    std::size_t start = 0;
    while (start <= path.size()) {
      const auto slash = path.find('/', start);
      const auto len = (slash == std::string_view::npos) ? (path.size() - start) : (slash - start);
      const auto seg = path.substr(start, len);
      if (seg.empty() || seg == "." || seg == "..") {
        return std::nullopt;
      }
      segments.emplace_back(seg);
      if (slash == std::string_view::npos) {
        break;
      }
      start = slash + 1;
    }
    if (segments.empty() || utf16_units(path) > kMaxRelativePathUnits) {
      return std::nullopt;
    }
    return segments;
  }

  std::optional<fs::path> input_path(std::string_view raw) {
#ifdef _WIN32
    const auto separator = [](char c) {
      return c == '\\' || c == '/';
    };
    if (raw.size() > 2 && separator(raw[0]) && separator(raw[1])) {
      std::string text(raw);
      std::replace(text.begin(), text.end(), '/', '\\');
      while (text.size() > 2 && text.back() == '\\') {
        text.pop_back();
      }
      std::size_t parts = 0;
      for (std::size_t at = 2; at <= text.size();) {
        const auto end = std::min(text.find('\\', at), text.size());
        const auto part = std::string_view(text).substr(at, end - at);
        if (part.empty() || part == "." || part == "..") {
          return std::nullopt;
        }
        ++parts;
        at = end + 1;
      }
      if (parts < 2) {
        return std::nullopt;
      }
      return from_utf8(text);
    }
#endif
    if (raw.empty() || !valid_utf8(raw)) {
      return std::nullopt;
    }
    fs::path path = from_utf8(raw).lexically_normal();
    if (!path.is_absolute()) {
      return std::nullopt;
    }
    return path;
  }

  std::optional<std::string> relative_path(const fs::path &root_name, const fs::path &below) {
    std::string out;
    const auto add = [&out](const fs::path &part) -> bool {
      for (const auto &component : part) {
        const auto text = to_utf8(component.u8string());
        if (text.empty() || text == "." || text == ".." || text.find_first_of("/\\:") != std::string::npos) {
          return false;
        }
        if (!out.empty()) {
          out += '/';
        }
        out += text;
      }
      return true;
    };
    if (root_name.empty() || !add(root_name) || !add(below)) {
      return std::nullopt;
    }
    if (utf16_units(out) > kMaxRelativePathUnits) {
      return std::nullopt;
    }
    return out;
  }

  register_result_t register_paths(const std::vector<std::string> &paths, std::string type) {
    register_result_t result;
    if (paths.empty()) {
      result.error = "no_paths";
      return result;
    }

    listing_t listing;
    if (!as_user([&]() {
          list_as_user(paths, listing);
        })) {
      result.error = "no_user";
      return result;
    }
    if (!listing.error.empty()) {
      result.error = std::move(listing.error);
      result.detail = std::move(listing.detail);
      result.cause = std::move(listing.cause);
      return result;
    }

    offer_t offer;
    offer.id = make_id();
    offer.source = (type == "send") ? "send" : "clipboard";
    offer.entries = std::move(listing.entries);
    offer.total_size = listing.total;

    {
      std::lock_guard lk(g_mu);
      const auto now = clock_t::now();
      sweep_locked(now);
      while (g_order.size() >= kMaxOffers) {
        g_offers.erase(g_order.front());
        g_order.pop_front();
      }
      g_offers.emplace(offer.id, stored_t {offer, std::move(listing.sources), now + kOfferTtl});
      g_order.push_back(offer.id);
    }

    BOOST_LOG(info) << "Clipboard file transfer: offered "sv << offer.entries.size()
                    << " entries ("sv << offer.total_size << " bytes)"sv;
    result.offer = std::move(offer);
    return result;
  }

  nlohmann::json offer_json(const offer_t &offer) {
    nlohmann::json files = nlohmann::json::array();
    for (const auto &e : offer.entries) {
      files.push_back({{"path", e.path}, {"size", e.size}, {"dir", e.dir}, {"mtime", e.mtime}});
    }
    const bool single = offer.source == "send" && offer.entries.size() == 1 && !offer.entries.front().dir;
    nlohmann::json out {
      {"version", 2},
      {"id", offer.id},
      {"type", single ? "file" : "files"},
      {"source", offer.source},
      {"total_size", offer.total_size},
      {"expires_in", std::chrono::duration_cast<std::chrono::seconds>(kOfferTtl).count()},
      {"files", std::move(files)},
    };
    if (single) {
      out["name"] = offer.entries.front().path;
      out["size"] = offer.entries.front().size;
      out["mime"] = "application/octet-stream";
      out["download_url"] = "/api/v1/file-transfer/" + offer.id;
    }
    return out;
  }

  void clear() {
    std::lock_guard lk(g_mu);
    g_offers.clear();
    g_order.clear();
  }

  open_file_t::open_file_t(native_t native, std::uint64_t size):
      native_(native),
      size_(size) {}

  open_file_t::~open_file_t() {
    close();
  }

  open_file_t::open_file_t(open_file_t &&other) noexcept:
      native_(other.release()),
      size_(other.size_) {}

  open_file_t &open_file_t::operator=(open_file_t &&other) noexcept {
    if (this != &other) {
      close();
      size_ = other.size_;
      native_ = other.release();
    }
    return *this;
  }

  bool open_file_t::valid() const {
#ifdef _WIN32
    return native_ != nullptr && native_ != INVALID_HANDLE_VALUE;
#else
    return native_ >= 0;
#endif
  }

  std::ptrdiff_t open_file_t::read_at(std::uint64_t offset, char *buffer, std::size_t length) const {
    if (!valid() || !buffer || length == 0) {
      return 0;
    }
#ifdef _WIN32
    LARGE_INTEGER li {};
    li.QuadPart = static_cast<LONGLONG>(offset);
    if (!SetFilePointerEx(native_, li, nullptr, FILE_BEGIN)) {
      return -1;
    }
    DWORD read_bytes = 0;
    const DWORD to_read = static_cast<DWORD>(std::min<std::size_t>(length, std::numeric_limits<DWORD>::max()));
    if (!ReadFile(native_, buffer, to_read, &read_bytes, nullptr)) {
      return -1;
    }
    return static_cast<std::ptrdiff_t>(read_bytes);
#else
    ssize_t n = -1;
    do {
      n = ::pread(native_, buffer, length, static_cast<off_t>(offset));
    } while (n < 0 && errno == EINTR);
    return static_cast<std::ptrdiff_t>(n);
#endif
  }

  open_file_t::native_t open_file_t::release() {
    auto native = native_;
#ifdef _WIN32
    native_ = nullptr;
#else
    native_ = -1;
#endif
    return native;
  }

  void open_file_t::close() {
    if (!valid()) {
      return;
    }
#ifdef _WIN32
    CloseHandle(native_);
    native_ = nullptr;
#else
    ::close(native_);
    native_ = -1;
#endif
  }

  open_result_t open_entry(std::string_view id, std::string_view index_text) {
    open_result_t result;
    std::size_t index = 0;
    const auto [end, err] = std::from_chars(index_text.data(), index_text.data() + index_text.size(), index);
    if (!is_valid_id(id) || err != std::errc {} || end != index_text.data() + index_text.size()) {
      result.status = 404;
      result.error = "not_found";
      return result;
    }

    source_t source;
    {
      std::lock_guard lk(g_mu);
      sweep_locked(clock_t::now());
      const auto it = g_offers.find(std::string(id));
      if (it == g_offers.end() || index >= it->second.offer.entries.size() || it->second.offer.entries[index].dir) {
        result.status = 404;
        result.error = "not_found";
        return result;
      }
      source = it->second.sources[index];
    }

    open_file_t file;
    identity_t now;
    const bool user = as_user([&]() {
      file = open_source(source.path, now);
    });
    if (!user) {
      result.status = 503;
      result.error = "no_user";
      return result;
    }
    if (!file.valid()) {
      result.status = 410;
      result.error = "gone";
      return result;
    }
    if (now != source.identity) {
      result.status = 409;
      result.error = "changed";
      return result;
    }
    result.file = std::move(file);
    return result;
  }

  bool is_valid_id(std::string_view id) {
    return id.size() == 64 && std::all_of(id.begin(), id.end(), [](char c) {
      return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
  }

  bool is_single_file(std::string_view id) {
    if (!is_valid_id(id)) {
      return false;
    }
    std::lock_guard lk(g_mu);
    sweep_locked(clock_t::now());
    const auto it = g_offers.find(std::string(id));
    return it != g_offers.end() && it->second.offer.entries.size() == 1 && !it->second.offer.entries.front().dir;
  }

  std::optional<std::uint64_t> parse_range(std::string_view header, std::uint64_t size, bool &unsatisfiable) {
    unsatisfiable = false;
    constexpr auto prefix = "bytes="sv;
    if (!header.starts_with(prefix) || !header.ends_with('-')) {
      return std::nullopt;
    }
    const auto number = header.substr(prefix.size(), header.size() - prefix.size() - 1);
    std::uint64_t start = 0;
    const auto [end, err] = std::from_chars(number.data(), number.data() + number.size(), start);
    if (number.empty() || err != std::errc {} || end != number.data() + number.size()) {
      return std::nullopt;
    }
    if (start >= size) {
      if (start == 0) {
        return std::nullopt;
      }
      unsatisfiable = true;
      return std::nullopt;
    }
    return start;
  }

  std::vector<std::uint8_t> encode_offer_frame(const offer_t &offer) {
    const auto json_str = offer_json(offer).dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    clipboard::payload_t payload(json_str.begin(), json_str.end());
    if (payload.size() <= clipboard::inline_threshold_bytes) {
      return clipboard::encode_frame(clipboard::kind_e::file_offer, 0, payload);
    }
    if (payload.size() > clipboard::max_blob_bytes) {
      return {};
    }

    const auto size = payload.size();
    auto stored = clipboard::put_blob(std::move(payload), std::string(clipboard::file_offer_mime));
    if (!stored.ok) {
      return {};
    }
    nlohmann::json ref {
      {"id", stored.id},
      {"mime", clipboard::file_offer_mime},
      {"size", size},
    };
    const auto ref_json = ref.dump();
    return clipboard::encode_frame(
      clipboard::kind_e::ref,
      0,
      clipboard::payload_t(ref_json.begin(), ref_json.end())
    );
  }

  register_result_t build_clipboard_offer_frame(
    const std::vector<std::string> &paths,
    std::vector<std::uint8_t> &frame_out,
    std::string type
  ) {
    frame_out.clear();
    auto res = register_paths(paths, std::move(type));
    if (!res.offer) {
      return res;
    }
    frame_out = encode_offer_frame(*res.offer);
    if (frame_out.empty()) {
      {
        std::lock_guard lk(g_mu);
        g_offers.erase(res.offer->id);
        std::erase(g_order, res.offer->id);
      }
      res.offer.reset();
      res.error = "offer_too_large";
    }
    return res;
  }

  download_prep_t prepare_http_download(
    std::string_view id,
    std::optional<std::string_view> index_text,
    std::optional<std::string_view> range_header
  ) {
    download_prep_t prep;
    const auto fail = [&prep](int status, std::string_view word) {
      prep.ready = false;
      prep.status_code = status;
      prep.status_text = status_text_for(status);
      prep.error_body = nlohmann::json {{"error", word}}.dump();
      return std::move(prep);
    };

    if (!config::input.clipboard_sync) {
      return fail(403, "clipboard_sync_disabled");
    }

    const bool single_route = !index_text.has_value();
    if (single_route && !is_single_file(id)) {
      return fail(404, "not_found");
    }

    auto opened = open_entry(id, single_route ? "0"sv : *index_text);
    if (!opened.file.valid()) {
      return fail(opened.status, opened.error);
    }

    const auto size = opened.file.size();
    std::uint64_t offset = 0;
    if (range_header) {
      bool unsatisfiable = false;
      if (const auto start = parse_range(*range_header, size, unsatisfiable)) {
        offset = *start;
      } else if (unsatisfiable) {
        prep.total_size = size;
        return fail(416, "range_not_satisfiable");
      }
    }

    prep.ready = true;
    prep.status_code = (offset != 0) ? 206 : 200;
    prep.status_text = status_text_for(prep.status_code);
    prep.file = std::move(opened.file);
    prep.total_size = size;
    prep.offset = offset;
    prep.remaining = size - offset;
    return prep;
  }
}  // namespace clipboard_file_offer
