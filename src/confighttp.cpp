/**
 * @file src/confighttp.cpp
 * @brief Definitions for the Web UI Config HTTP server.
 *
 * @todo Authentication, better handling of routes common to nvhttp, cleanup
 */
#define BOOST_BIND_GLOBAL_PLACEHOLDERS

// standard includes
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <set>
#include <unordered_map>

#ifndef _WIN32
  #include <unistd.h>
#endif

// lib includes
#include <boost/algorithm/string.hpp>
#include <boost/asio/ssl/context.hpp>
#include <boost/filesystem.hpp>
#include <nlohmann/json.hpp>
#include <Simple-Web-Server/crypto.hpp>
#include <Simple-Web-Server/server_https.hpp>

#ifdef _WIN32
  #include "platform/windows/misc.h"

  #include <vector>
  #include <Windows.h>
#endif

// local includes
#include "clipboard.h"
#include "config.h"
#include "confighttp.h"
#include "crypto.h"
#include "display_device.h"
#include "file_handler.h"
#include "file_transfer.h"
#include "globals.h"
#include "httpcommon.h"
#include "logging.h"
#include "network.h"
#include "nvhttp.h"
#include "platform/common.h"
#include "process.h"
#include "stream.h"
#include "utility.h"
#include "uuid.h"
#include "video.h"
#include "webrtc_transport.h"

using namespace std::literals;

namespace confighttp {
  namespace fs = std::filesystem;

  class ConfigHttpsServer: public SimpleWeb::Server<SimpleWeb::HTTPS> {
  public:
    using SimpleWeb::Server<SimpleWeb::HTTPS>::Server;

    SSL_CTX *native_ssl_ctx() noexcept {
      return context.native_handle();
    }
  };

  using https_server_t = ConfigHttpsServer;

  class sni_cert_manager_t {
  public:
    void attach(SSL_CTX *base_ctx) {
      if (!base_ctx) {
        return;
      }
      refresh_if_needed(true);
      SSL_CTX_set_tlsext_servername_arg(base_ctx, this);
      SSL_CTX_set_tlsext_servername_callback(base_ctx, &sni_cert_manager_t::sni_callback);
    }

  private:
    static int sni_callback(SSL *ssl, [[maybe_unused]] int *ad, void *arg) {
      auto *self = static_cast<sni_cert_manager_t *>(arg);
      if (!self || !ssl) {
        return SSL_TLSEXT_ERR_OK;
      }
      auto ctx = self->current_context();
      if (ctx) {
        SSL_set_SSL_CTX(ssl, ctx->native_handle());
      }
      return SSL_TLSEXT_ERR_OK;
    }

    std::shared_ptr<boost::asio::ssl::context> current_context() {
      refresh_if_needed(false);
      std::lock_guard lg {mutex_};
      return web_ctx_;
    }

    void refresh_if_needed(bool force) {
      const auto now = std::chrono::steady_clock::now();
      std::string cert_path;
      std::string pkey_path;
      {
        std::lock_guard lg {mutex_};
        if (!force && last_check_ != std::chrono::steady_clock::time_point {} && (now - last_check_) < 5s) {
          return;
        }
        last_check_ = now;
        cert_path = config::nvhttp.web_cert;
        pkey_path = config::nvhttp.web_pkey;
      }

      if (cert_path.empty() || pkey_path.empty()) {
        std::lock_guard lg {mutex_};
        web_ctx_.reset();
        loaded_cert_path_.clear();
        loaded_pkey_path_.clear();
        warned_cert_path_.clear();
        warned_pkey_path_.clear();
        return;
      }

      std::error_code ec_cert;
      std::error_code ec_pkey;
      const bool cert_is_file = fs::is_regular_file(cert_path, ec_cert);
      const bool pkey_is_file = fs::is_regular_file(pkey_path, ec_pkey);
      if (ec_cert || ec_pkey || !cert_is_file || !pkey_is_file) {
        std::lock_guard lg {mutex_};
        web_ctx_.reset();
        loaded_cert_path_.clear();
        loaded_pkey_path_.clear();
        if (warned_cert_path_ != cert_path || warned_pkey_path_ != pkey_path) {
          warned_cert_path_ = cert_path;
          warned_pkey_path_ = pkey_path;
          BOOST_LOG(warning) << "Web UI SNI certificate/key is not a readable regular file: cert="sv << cert_path << ", pkey="sv << pkey_path;
        }
        return;
      }

      const auto cert_mtime = fs::last_write_time(cert_path, ec_cert);
      const auto pkey_mtime = fs::last_write_time(pkey_path, ec_pkey);
      if (ec_cert || ec_pkey) {
        BOOST_LOG(warning) << "Web UI SNI certificate/key not readable: cert="sv << cert_path << ", pkey="sv << pkey_path;
        return;
      }

      {
        std::lock_guard lg {mutex_};
        if (web_ctx_ &&
            loaded_cert_path_ == cert_path &&
            loaded_pkey_path_ == pkey_path &&
            loaded_cert_mtime_ == cert_mtime &&
            loaded_pkey_mtime_ == pkey_mtime) {
          return;
        }
      }

      try {
        auto new_ctx = std::make_shared<boost::asio::ssl::context>(boost::asio::ssl::context::tls_server);
        new_ctx->set_options(boost::asio::ssl::context::no_tlsv1 | boost::asio::ssl::context::no_tlsv1_1);
        new_ctx->use_certificate_chain_file(cert_path);
        new_ctx->use_private_key_file(pkey_path, boost::asio::ssl::context::pem);

        std::lock_guard lg {mutex_};
        web_ctx_ = std::move(new_ctx);
        loaded_cert_path_ = cert_path;
        loaded_pkey_path_ = pkey_path;
        warned_cert_path_.clear();
        warned_pkey_path_.clear();
        loaded_cert_mtime_ = cert_mtime;
        loaded_pkey_mtime_ = pkey_mtime;
        BOOST_LOG(info) << "Loaded Web UI SNI certificate from ["sv << cert_path << ']';
      } catch (const std::exception &e) {
        BOOST_LOG(warning) << "Failed to load Web UI SNI certificate ["sv << cert_path << "]: "sv << e.what();
      }
    }

    std::mutex mutex_;
    std::shared_ptr<boost::asio::ssl::context> web_ctx_;
    std::string loaded_cert_path_;
    std::string loaded_pkey_path_;
    std::string warned_cert_path_;
    std::string warned_pkey_path_;
    fs::file_time_type loaded_cert_mtime_ {};
    fs::file_time_type loaded_pkey_mtime_ {};
    std::chrono::steady_clock::time_point last_check_ {};
  };

  using args_t = SimpleWeb::CaseInsensitiveMultimap;
  using resp_https_t = std::shared_ptr<typename SimpleWeb::ServerBase<SimpleWeb::HTTPS>::Response>;
  using req_https_t = std::shared_ptr<typename SimpleWeb::ServerBase<SimpleWeb::HTTPS>::Request>;

  enum class op_e {
    ADD,  ///< Add client
    REMOVE  ///< Remove client
  };

  /**
   * @brief Log the request details.
   * @param request The HTTP request object.
   */
  void print_req(const req_https_t &request) {
    BOOST_LOG(debug) << "METHOD :: "sv << request->method;
    BOOST_LOG(debug) << "DESTINATION :: "sv << request->path;

    for (auto &[name, val] : request->header) {
      BOOST_LOG(debug) << name << " -- " << (boost::iequals(name, "Authorization") ? "CREDENTIALS REDACTED" : val);
    }

    BOOST_LOG(debug) << " [--] "sv;

    for (auto &[name, val] : request->parse_query_string()) {
      BOOST_LOG(debug) << name << " -- " << val;
    }

    BOOST_LOG(debug) << " [--] "sv;
  }

  /**
   * @brief Send a response.
   * @param response The HTTP response object.
   * @param output_tree The JSON tree to send.
   */
  void send_response(resp_https_t response, const nlohmann::json &output_tree) {
    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Content-Type", "application/json");
    headers.emplace("X-Frame-Options", "DENY");
    headers.emplace("Content-Security-Policy", "frame-ancestors 'none';");
    response->write(output_tree.dump(), headers);
  }

  /**
   * @brief Send a 401 Unauthorized response.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   */
  void send_unauthorized(resp_https_t response, req_https_t request) {
    auto address = net::addr_to_normalized_string(request->remote_endpoint().address());
    BOOST_LOG(info) << "Web UI: ["sv << address << "] -- not authorized"sv;

    constexpr SimpleWeb::StatusCode code = SimpleWeb::StatusCode::client_error_unauthorized;

    nlohmann::json tree;
    tree["status_code"] = code;
    tree["status"] = false;
    tree["error"] = "Unauthorized";

    const SimpleWeb::CaseInsensitiveMultimap headers {
      {"Content-Type", "application/json"},
      {"WWW-Authenticate", R"(Basic realm="Sunshine Gamestream Host", charset="UTF-8")"},
      {"X-Frame-Options", "DENY"},
      {"Content-Security-Policy", "frame-ancestors 'none';"}
    };

    response->write(code, tree.dump(), headers);
  }

  /**
   * @brief Send a redirect response.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   * @param path The path to redirect to.
   */
  void send_redirect(resp_https_t response, req_https_t request, const char *path) {
    auto address = net::addr_to_normalized_string(request->remote_endpoint().address());
    BOOST_LOG(info) << "Web UI: ["sv << address << "] -- not authorized"sv;
    const SimpleWeb::CaseInsensitiveMultimap headers {
      {"Location", path},
      {"X-Frame-Options", "DENY"},
      {"Content-Security-Policy", "frame-ancestors 'none';"}
    };
    response->write(SimpleWeb::StatusCode::redirection_temporary_redirect, headers);
  }

  /**
   * @brief Authenticate the user.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   * @return True if the user is authenticated, false otherwise.
   */
  bool authenticate(resp_https_t response, req_https_t request) {
    auto address = net::addr_to_normalized_string(request->remote_endpoint().address());
    auto ip_type = net::from_address(address);

    if (ip_type > http::origin_web_ui_allowed) {
      BOOST_LOG(info) << "Web UI: ["sv << address << "] -- denied"sv;
      response->write(SimpleWeb::StatusCode::client_error_forbidden);
      return false;
    }

    // If credentials are shown, redirect the user to a /welcome page
    if (config::sunshine.username.empty()) {
      send_redirect(response, request, "/welcome");
      return false;
    }

    auto fg = util::fail_guard([&]() {
      send_unauthorized(response, request);
    });

    auto auth = request->header.find("authorization");
    if (auth == request->header.end()) {
      return false;
    }

    auto &rawAuth = auth->second;
    if (!boost::istarts_with(rawAuth, "Basic "sv)) {
      return false;
    }
    auto authData = SimpleWeb::Crypto::Base64::decode(rawAuth.substr("Basic "sv.length()));

    const auto index = authData.find(':');
    if (index == std::string::npos || index + 1 >= authData.size()) {
      return false;
    }

    auto username = authData.substr(0, index);
    auto password = authData.substr(index + 1);
    auto hash = util::hex(crypto::hash(password + config::sunshine.salt)).to_string();

    if (!boost::iequals(username, config::sunshine.username) || hash != config::sunshine.password) {
      return false;
    }

    fg.disable();
    return true;
  }

  /**
   * @brief Send a 404 Not Found response.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   * @param error_message The error message to include in the response.
   */
  void not_found(resp_https_t response, [[maybe_unused]] req_https_t request, const std::string &error_message = "Not Found") {
    constexpr SimpleWeb::StatusCode code = SimpleWeb::StatusCode::client_error_not_found;

    nlohmann::json tree;
    tree["status_code"] = code;
    tree["error"] = error_message;

    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Content-Type", "application/json");
    headers.emplace("X-Frame-Options", "DENY");
    headers.emplace("Content-Security-Policy", "frame-ancestors 'none';");

    response->write(code, tree.dump(), headers);
  }

  /**
   * @brief Send a 400 Bad Request response.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   * @param error_message The error message to include in the response.
   */
  void bad_request(resp_https_t response, [[maybe_unused]] req_https_t request, const std::string &error_message = "Bad Request") {
    constexpr SimpleWeb::StatusCode code = SimpleWeb::StatusCode::client_error_bad_request;

    nlohmann::json tree;
    tree["status_code"] = code;
    tree["status"] = false;
    tree["error"] = error_message;

    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Content-Type", "application/json");
    headers.emplace("X-Frame-Options", "DENY");
    headers.emplace("Content-Security-Policy", "frame-ancestors 'none';");

    response->write(code, tree.dump(), headers);
  }

  /**
   * @brief Validate the request content type and send bad request when mismatch.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   * @param contentType The expected content type
   */
  bool check_content_type(resp_https_t response, req_https_t request, const std::string_view &contentType) {
    auto requestContentType = request->header.find("content-type");
    if (requestContentType == request->header.end()) {
      bad_request(response, request, "Content type not provided");
      return false;
    }
    // Extract the media type part before any parameters (e.g., charset)
    std::string actualContentType = requestContentType->second;
    size_t semicolonPos = actualContentType.find(';');
    if (semicolonPos != std::string::npos) {
      actualContentType = actualContentType.substr(0, semicolonPos);
    }

    // Trim whitespace and convert to lowercase for case-insensitive comparison
    boost::algorithm::trim(actualContentType);
    boost::algorithm::to_lower(actualContentType);

    std::string expectedContentType(contentType);
    boost::algorithm::to_lower(expectedContentType);

    if (actualContentType != expectedContentType) {
      bad_request(response, request, "Content type mismatch");
      return false;
    }
    return true;
  }

  /**
   * @brief Validates the application index and sends error response if invalid.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   * @param index The application index/id.
   */
  bool check_app_index(resp_https_t response, req_https_t request, int index) {
    std::string file = file_handler::read_file(config::stream.file_apps.c_str());
    nlohmann::json file_tree = nlohmann::json::parse(file);
    if (const auto &apps = file_tree["apps"]; index < 0 || index >= static_cast<int>(apps.size())) {
      std::string error;
      if (const int max_index = static_cast<int>(apps.size()) - 1; max_index < 0) {
        error = "No applications found";
      } else {
        error = std::format("'index' {} out of range, max index is {}", index, max_index);
      }
      bad_request(std::move(response), std::move(request), error);
      return false;
    }
    return true;
  }

  /**
   * @brief Get the index page.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   * @todo combine these functions into a single function that accepts the page, i.e "index", "pin", "apps"
   */
  void getIndexPage(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }

    print_req(request);

    std::string content = file_handler::read_file(WEB_DIR "index.html");
    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Content-Type", "text/html; charset=utf-8");
    headers.emplace("X-Frame-Options", "DENY");
    headers.emplace("Content-Security-Policy", "frame-ancestors 'none';");
    response->write(content, headers);
  }

  void getPlayPage(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }

    print_req(request);

    std::string content = file_handler::read_file(WEB_DIR "play.html");
    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Content-Type", "text/html; charset=utf-8");
    headers.emplace("X-Frame-Options", "DENY");
    headers.emplace("Content-Security-Policy", "frame-ancestors 'none';");
    response->write(content, headers);
  }

  void redirectPlayTrailingSlash(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }

    print_req(request);

    const SimpleWeb::CaseInsensitiveMultimap headers {
      {"Location", "/play"},
      {"X-Frame-Options", "DENY"},
      {"Content-Security-Policy", "frame-ancestors 'none';"}
    };
    response->write(SimpleWeb::StatusCode::redirection_temporary_redirect, headers);
  }

  void getManifest(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }

    print_req(request);

    std::string content = file_handler::read_file(WEB_DIR "manifest.webmanifest");
    if (content.empty()) {
      not_found(response, request, "Manifest not found");
      return;
    }
    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Content-Type", "application/manifest+json");
    headers.emplace("X-Frame-Options", "DENY");
    headers.emplace("Content-Security-Policy", "frame-ancestors 'none';");
    response->write(content, headers);
  }

  bool check_same_origin(resp_https_t response, req_https_t request) {
    auto reject_forbidden = [&](std::string_view message) {
      nlohmann::json err {
        {"status", false},
        {"error", message},
      };
      SimpleWeb::CaseInsensitiveMultimap headers {
        {"Content-Type", "application/json"},
        {"X-Content-Type-Options", "nosniff"},
        {"X-Frame-Options", "DENY"},
        {"Content-Security-Policy", "frame-ancestors 'none';"},
      };
      response->write(SimpleWeb::StatusCode::client_error_forbidden, err.dump(), headers);
    };

    const auto origin_range = request->header.equal_range("origin");
    const auto origin_count = std::distance(origin_range.first, origin_range.second);
    if (origin_count > 1) {
      reject_forbidden("Duplicate Origin header rejected");
      return false;
    }
    if (origin_count == 1) {
      const auto host_range = request->header.equal_range("host");
      const auto host_count = std::distance(host_range.first, host_range.second);
      if (host_count != 1) {
        reject_forbidden("Invalid Host header");
        return false;
      }
      if (!webrtc::is_same_origin(origin_range.first->second, host_range.first->second)) {
        reject_forbidden("Cross-origin request rejected");
        return false;
      }
    }

    const auto sec_fetch_range = request->header.equal_range("sec-fetch-site");
    const auto sec_fetch_count = std::distance(sec_fetch_range.first, sec_fetch_range.second);
    if (sec_fetch_count > 1) {
      reject_forbidden("Duplicate Sec-Fetch-Site header rejected");
      return false;
    }
    if (sec_fetch_count == 1 &&
        !boost::iequals(sec_fetch_range.first->second, "same-origin") &&
        !boost::iequals(sec_fetch_range.first->second, "none")) {
      reject_forbidden("Cross-site request rejected");
      return false;
    }

    return true;
  }

  void getWebRtcConfig(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }
    if (!check_same_origin(response, request)) {
      return;
    }

    print_req(request);

    nlohmann::json apps_json = nlohmann::json::array();
    const auto &apps = proc::proc.get_apps();
    for (std::size_t i = 0; i < apps.size(); ++i) {
      nlohmann::json app_obj {
        {"name", apps[i].name},
        {"index", static_cast<int>(i)},
      };
      try {
        app_obj["id"] = std::stoi(apps[i].id);
      } catch (...) {
      }
      apps_json.push_back(std::move(app_obj));
    }

    nlohmann::json codecs = nlohmann::json::array();
    if (video::active_hevc_mode != 1) {
      codecs.push_back("hevc");
    }
    codecs.push_back("h264");

    nlohmann::json displays = nlohmann::json::array();
    const auto disp_names = platf::display_names(platf::mem_type_e::unknown);
    for (std::size_t i = 0; i < disp_names.size(); ++i) {
      displays.push_back({
        {"index", static_cast<int>(i)},
        {"name", disp_names[i]},
      });
    }

    nlohmann::json ice_servers_json = nlohmann::json::array();
    bool has_turn_relay = false;
    for (const auto &entry : webrtc::configured_ice_servers()) {
      nlohmann::json ice_obj {
        {"urls", entry.url},
      };
      if (entry.is_turn) {
        has_turn_relay = true;
        if (!entry.username.empty()) {
          ice_obj["username"] = entry.username;
        }
        if (!entry.credential.empty()) {
          ice_obj["credential"] = entry.credential;
        }
      }
      ice_servers_json.push_back(std::move(ice_obj));
    }

    nlohmann::json out {
      {"apps", std::move(apps_json)},
      {"codecs", std::move(codecs)},
      {"displays", std::move(displays)},
      {"hostCursor", display_cursor},
      {"activeSessions", stream::total_active_session_count()},
      {"micEnabled", config::audio.stream_mic},
      {"clipboardEnabled", config::input.clipboard_sync && clipboard::available()},
      {"defaultPacketsize", webrtc::kDefaultPacketsize},
      {"iceServers", std::move(ice_servers_json)},
      {"hasTurnRelay", has_turn_relay},
    };
    send_response(response, out);
  }

  void postWebRtcOffer(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }
    if (!check_same_origin(response, request)) {
      return;
    }
    if (!check_content_type(response, request, "application/json")) {
      return;
    }

    print_req(request);

    nlohmann::json body;
    try {
      body = nlohmann::json::parse(request->content.string());
    } catch (const std::exception &e) {
      bad_request(response, request, std::string("Invalid JSON body: ") + e.what());
      return;
    }

    webrtc::offer_request_t offer_req {};
    try {
      offer_req.sdp = body.value("sdp", std::string {});
      offer_req.type = body.value("type", std::string("offer"));
      offer_req.width = body.value("width", 1920);
      offer_req.height = body.value("height", 1080);
      offer_req.fps = body.value("fps", 60);
      offer_req.bitrate_kbps = body.value("bitrateKbps", 20000);
      offer_req.scale = body.value("scale", 1.0);
      offer_req.codec = body.value("codec", std::string("auto"));
      offer_req.appid = body.value("appid", 0);
      offer_req.enable_mic = body.value("enableMic", false);
      offer_req.enable_clipboard = body.value("enableClipboard", true);
      offer_req.host_audio = body.value("hostAudio", false);
      offer_req.audio_bitrate_kbps = body.value("audioBitrateKbps", 64);
      offer_req.audio_packet_duration_ms = body.value("audioPacketDurationMs", 20);
      offer_req.audio_vbr = body.value("audioVbr", true);
      offer_req.audio_silence_suppression = body.value("audioSilenceSuppression", true);
      offer_req.full_range = body.value("fullRange", false);
      offer_req.enable_abr = body.value("enableAbr", false);
      offer_req.force_relay = body.value("forceRelay", false);
      offer_req.packetsize = body.value("packetsize", 0);
    } catch (const std::exception &e) {
      bad_request(response, request, std::string("Invalid WebRTC offer field: ") + e.what());
      return;
    }
    try {
      offer_req.remote_address = net::addr_to_normalized_string(request->remote_endpoint().address());
    } catch (...) {
    }
    try {
      offer_req.local_address = net::addr_to_normalized_string(request->local_endpoint().address());
    } catch (...) {
    }

    webrtc::offer_response_t result {};
    try {
      result = webrtc::create_session(offer_req);
    } catch (const std::exception &e) {
      BOOST_LOG(error) << "WebRTC offer handler exception: "sv << e.what();
      result.ok = false;
      result.status_code = 500;
      result.error = std::string("WebRTC internal error: ") + e.what();
    }
    if (!result.ok) {
      SimpleWeb::StatusCode status = SimpleWeb::StatusCode::server_error_internal_server_error;
      if (result.status_code == 400) {
        status = SimpleWeb::StatusCode::client_error_bad_request;
      } else if (result.status_code == 403) {
        status = SimpleWeb::StatusCode::client_error_forbidden;
      } else if (result.status_code == 404) {
        status = SimpleWeb::StatusCode::client_error_not_found;
      } else if (result.status_code == 503) {
        status = SimpleWeb::StatusCode::server_error_service_unavailable;
      }

      nlohmann::json err {
        {"status", false},
        {"error", result.error},
      };
      SimpleWeb::CaseInsensitiveMultimap headers {
        {"Content-Type", "application/json"},
        {"X-Frame-Options", "DENY"},
        {"Content-Security-Policy", "frame-ancestors 'none';"},
      };
      response->write(status, err.dump(), headers);
      return;
    }

    nlohmann::json out {
      {"sessionId", result.session_id},
      {"sdp", result.sdp},
      {"type", result.type},
      {"negotiated", {
                       {"codec", result.negotiated.codec},
                       {"width", result.negotiated.width},
                       {"height", result.negotiated.height},
                       {"fps", result.negotiated.fps},
                       {"scale", result.negotiated.scale},
                       {"packetsize", result.negotiated.packetsize},
                       {"remb", result.negotiated.remb},
                       {"forceRelay", result.negotiated.force_relay},
                       {"audioBitrateKbps", result.negotiated.audio_bitrate_kbps},
                       {"audioPacketDurationMs", result.negotiated.audio_packet_duration_ms},
                       {"audioVbr", result.negotiated.audio_vbr},
                       {"audioSilenceSuppression", result.negotiated.audio_silence_suppression},
                     }},
    };
    send_response(response, out);
  }

  void postWebRtcStop(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }
    if (!check_same_origin(response, request)) {
      return;
    }

    print_req(request);

    std::string session_id;
    try {
      const auto raw = request->content.string();
      if (!raw.empty()) {
        const auto body = nlohmann::json::parse(raw);
        session_id = body.value("sessionId", std::string {});
      }
    } catch (const std::exception &e) {
      bad_request(response, request, std::string("Invalid JSON body: ") + e.what());
      return;
    }

    if (session_id.empty()) {
      bad_request(response, request, "Missing sessionId");
      return;
    }

    webrtc::stop_session(session_id);

    nlohmann::json out {
      {"status", true},
    };
    send_response(response, out);
  }

  /**
   * @brief Get the PIN page.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   */
  void getPinPage(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }

    print_req(request);

    std::string content = file_handler::read_file(WEB_DIR "pin.html");
    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Content-Type", "text/html; charset=utf-8");
    headers.emplace("X-Frame-Options", "DENY");
    headers.emplace("Content-Security-Policy", "frame-ancestors 'none';");
    response->write(content, headers);
  }

  /**
   * @brief Get the apps page.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   */
  void getAppsPage(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }

    print_req(request);

    std::string content = file_handler::read_file(WEB_DIR "apps.html");
    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Content-Type", "text/html; charset=utf-8");
    headers.emplace("X-Frame-Options", "DENY");
    headers.emplace("Content-Security-Policy", "frame-ancestors 'none';");
    headers.emplace("Access-Control-Allow-Origin", "https://images.igdb.com/");
    response->write(content, headers);
  }

  /**
   * @brief Get the clients page.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   */
  void getClientsPage(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }

    print_req(request);

    std::string content = file_handler::read_file(WEB_DIR "clients.html");
    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Content-Type", "text/html; charset=utf-8");
    headers.emplace("X-Frame-Options", "DENY");
    headers.emplace("Content-Security-Policy", "frame-ancestors 'none';");
    response->write(content, headers);
  }

  /**
   * @brief Get the configuration page.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   */
  void getConfigPage(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }

    print_req(request);

    std::string content = file_handler::read_file(WEB_DIR "config.html");
    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Content-Type", "text/html; charset=utf-8");
    headers.emplace("X-Frame-Options", "DENY");
    headers.emplace("Content-Security-Policy", "frame-ancestors 'none';");
    response->write(content, headers);
  }

  /**
   * @brief Get the featured apps page.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   */
  void getFeaturedPage(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }

    print_req(request);

    std::string content = file_handler::read_file(WEB_DIR "featured.html");
    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Content-Type", "text/html; charset=utf-8");
    headers.emplace("X-Frame-Options", "DENY");
    headers.emplace("Content-Security-Policy", "frame-ancestors 'none';");
    response->write(content, headers);
  }

  /**
   * @brief Get the password page.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   */
  void getPasswordPage(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }

    print_req(request);

    std::string content = file_handler::read_file(WEB_DIR "password.html");
    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Content-Type", "text/html; charset=utf-8");
    headers.emplace("X-Frame-Options", "DENY");
    headers.emplace("Content-Security-Policy", "frame-ancestors 'none';");
    response->write(content, headers);
  }

  /**
   * @brief Get the welcome page.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   */
  void getWelcomePage(resp_https_t response, req_https_t request) {
    print_req(request);
    if (!config::sunshine.username.empty()) {
      send_redirect(response, request, "/");
      return;
    }
    std::string content = file_handler::read_file(WEB_DIR "welcome.html");
    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Content-Type", "text/html; charset=utf-8");
    headers.emplace("X-Frame-Options", "DENY");
    headers.emplace("Content-Security-Policy", "frame-ancestors 'none';");
    response->write(content, headers);
  }

  /**
   * @brief Get the troubleshooting page.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   */
  void getTroubleshootingPage(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }

    print_req(request);

    std::string content = file_handler::read_file(WEB_DIR "troubleshooting.html");
    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Content-Type", "text/html; charset=utf-8");
    headers.emplace("X-Frame-Options", "DENY");
    headers.emplace("Content-Security-Policy", "frame-ancestors 'none';");
    response->write(content, headers);
  }

  /**
   * @brief Get the favicon image.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   * @todo combine function with getSunshineLogoImage and possibly getNodeModules
   * @todo use mime_types map
   */
  void getFaviconImage(resp_https_t response, req_https_t request) {
    print_req(request);

    std::ifstream in(WEB_DIR "images/sunshine.ico", std::ios::binary);
    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Content-Type", "image/x-icon");
    headers.emplace("X-Frame-Options", "DENY");
    headers.emplace("Content-Security-Policy", "frame-ancestors 'none';");
    response->write(SimpleWeb::StatusCode::success_ok, in, headers);
  }

  /**
   * @brief Get the Sunshine logo image.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   * @todo combine function with getFaviconImage and possibly getNodeModules
   * @todo use mime_types map
   */
  void getSunshineLogoImage(resp_https_t response, req_https_t request) {
    print_req(request);

    std::ifstream in(WEB_DIR "images/logo-sunshine-45.png", std::ios::binary);
    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Content-Type", "image/png");
    headers.emplace("X-Frame-Options", "DENY");
    headers.emplace("Content-Security-Policy", "frame-ancestors 'none';");
    response->write(SimpleWeb::StatusCode::success_ok, in, headers);
  }

  void getSunshinePlayingSvg(resp_https_t response, req_https_t request) {
    print_req(request);

    std::ifstream in(WEB_DIR "images/sunshine-playing.svg", std::ios::binary);
    if (!in) {
      not_found(response, request);
      return;
    }
    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Content-Type", "image/svg+xml");
    headers.emplace("X-Frame-Options", "DENY");
    headers.emplace("Content-Security-Policy", "frame-ancestors 'none';");
    response->write(SimpleWeb::StatusCode::success_ok, in, headers);
  }

  void getSunshinePlayingPng(resp_https_t response, req_https_t request) {
    print_req(request);

    std::ifstream in(WEB_DIR "images/sunshine-playing.png", std::ios::binary);
    if (!in) {
      not_found(response, request);
      return;
    }
    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Content-Type", "image/png");
    headers.emplace("X-Frame-Options", "DENY");
    headers.emplace("Content-Security-Policy", "frame-ancestors 'none';");
    response->write(SimpleWeb::StatusCode::success_ok, in, headers);
  }

  /**
   * @brief Check if a path is a child of another path.
   * @param base The base path.
   * @param query The path to check.
   * @return True if the path is a child of the base path, false otherwise.
   */
  bool isChildPath(fs::path const &base, fs::path const &query) {
    auto relPath = fs::relative(base, query);
    return *(relPath.begin()) != fs::path("..");
  }

  /**
   * @brief Get an asset from the node_modules directory.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   */
  void getNodeModules(resp_https_t response, req_https_t request) {
    print_req(request);
    fs::path webDirPath(WEB_DIR);
    fs::path nodeModulesPath(webDirPath / "assets");

    // .relative_path is needed to shed any leading slash that might exist in the request path
    auto filePath = fs::weakly_canonical(webDirPath / fs::path(request->path).relative_path());

    // Don't do anything if file does not exist or is outside the assets directory
    if (!isChildPath(filePath, nodeModulesPath)) {
      BOOST_LOG(warning) << "Someone requested a path " << filePath << " that is outside the assets folder";
      bad_request(response, request);
      return;
    }
    if (!fs::exists(filePath)) {
      not_found(response, request);
      return;
    }

    auto relPath = fs::relative(filePath, webDirPath);
    // get the mime type from the file extension mime_types map
    // remove the leading period from the extension
    auto mimeType = mime_types.find(relPath.extension().string().substr(1));
    // check if the extension is in the map at the x position
    if (mimeType == mime_types.end()) {
      bad_request(response, request);
      return;
    }

    // if it is, set the content type to the mime type
    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Content-Type", mimeType->second);
    headers.emplace("X-Frame-Options", "DENY");
    headers.emplace("Content-Security-Policy", "frame-ancestors 'none';");
    std::ifstream in(filePath.string(), std::ios::binary);
    response->write(SimpleWeb::StatusCode::success_ok, in, headers);
  }

  /**
   * @brief Get the list of available applications.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * @api_examples{/api/apps| GET| null}
   */
  void getApps(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }

    print_req(request);

    try {
      std::string content = file_handler::read_file(config::stream.file_apps.c_str());
      nlohmann::json file_tree = nlohmann::json::parse(content);

      // Legacy versions of Sunshine used strings for boolean and integers, let's convert them
      // List of keys to convert to boolean
      std::vector<std::string> boolean_keys = {
        "exclude-global-prep-cmd",
        "elevated",
        "auto-detach",
        "wait-all"
      };

      // List of keys to convert to integers
      std::vector<std::string> integer_keys = {
        "exit-timeout"
      };

      // Walk fileTree and convert true/false strings to boolean or integer values
      for (auto &app : file_tree["apps"]) {
        for (const auto &key : boolean_keys) {
          if (app.contains(key) && app[key].is_string()) {
            app[key] = app[key] == "true";
          }
        }
        for (const auto &key : integer_keys) {
          if (app.contains(key) && app[key].is_string()) {
            app[key] = std::stoi(app[key].get<std::string>());
          }
        }
        if (app.contains("prep-cmd")) {
          for (auto &prep : app["prep-cmd"]) {
            if (prep.contains("elevated") && prep["elevated"].is_string()) {
              prep["elevated"] = prep["elevated"] == "true";
            }
          }
        }
      }

      send_response(response, file_tree);
    } catch (std::exception &e) {
      BOOST_LOG(warning) << "GetApps: "sv << e.what();
      bad_request(response, request, e.what());
    }
  }

  /**
   * @brief Remove object members whose values are JSON null.
   *
   * @param object JSON object to mutate.
   * @param members Member names to inspect.
   */
  void erase_null_members(nlohmann::json &object, std::initializer_list<const char *> members) {
    for (const char *member : members) {
      if (object.contains(member) && object[member].is_null()) {
        object.erase(member);
      }
    }
  }

  /**
   * @brief Drop empty or invalid prep-cmd arrays and null prep-command members.
   *
   * @param input_tree Application JSON from the save request, mutated in place.
   */
  void normalize_prep_cmd_field(nlohmann::json &input_tree) {
    if (!input_tree.contains("prep-cmd")) {
      return;
    }
    if (!input_tree["prep-cmd"].is_array() || input_tree["prep-cmd"].empty()) {
      input_tree.erase("prep-cmd");
      return;
    }

    for (auto &cmd : input_tree["prep-cmd"]) {
      if (!cmd.is_object()) {
        continue;
      }
      erase_null_members(cmd, {"do", "undo", "elevated"});
    }
  }

  /**
   * @brief Drop empty or invalid detached command arrays.
   *
   * @param input_tree Application JSON from the save request, mutated in place.
   */
  void normalize_detached_field(nlohmann::json &input_tree) {
    if (!input_tree.contains("detached")) {
      return;
    }
    if (!input_tree["detached"].is_array() || input_tree["detached"].empty()) {
      input_tree.erase("detached");
    }
  }

  /**
   * @brief Trim cover paths and omit missing, non-string, empty, or whitespace-only values.
   *
   * @param input_tree Application JSON from the save request, mutated in place.
   */
  void normalize_image_path_field(nlohmann::json &input_tree) {
    std::string image_path;
    if (input_tree.contains("image-path") && input_tree["image-path"].is_string()) {
      image_path = input_tree["image-path"].get<std::string>();
    }
    boost::trim(image_path);
    if (image_path.empty()) {
      input_tree.erase("image-path");
      return;
    }
    input_tree["image-path"] = image_path;
  }

  /**
   * @brief Omit null optional application fields and normalize empty collections and cover paths.
   *
   * Required `name`/`index` handling stays with the caller. Explicit `false` and `0` values are kept.
   * Null `do`, `undo`, and `elevated` members are removed from preparation-command objects.
   * Missing, non-string, empty, or whitespace-only image-path values are omitted from the saved
   * application. Nonempty string values are trimmed before saving.
   *
   * @param input_tree Application JSON from the save request, mutated in place.
   */
  void normalize_optional_app_fields(nlohmann::json &input_tree) {
    erase_null_members(input_tree, {
                                     "prep-cmd",
                                     "detached",
                                     "exclude-global-prep-cmd",
                                     "elevated",
                                     "auto-detach",
                                     "wait-all",
                                     "exit-timeout",
                                     "cmd",
                                     "output",
                                     "working-dir",
                                     "image-path",
                                   });
    normalize_prep_cmd_field(input_tree);
    normalize_detached_field(input_tree);
    normalize_image_path_field(input_tree);
  }

  /**
   * @brief Save an application. To save a new application the index must be `-1`. To update an existing application, you must provide the current index of the application.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   * The body for the post request should be JSON serialized in the following format:
   * @code{.json}
   * {
   *   "name": "Application Name",
   *   "output": "Log Output Path",
   *   "cmd": "Command to run the application",
   *   "index": -1,
   *   "exclude-global-prep-cmd": false,
   *   "elevated": false,
   *   "auto-detach": true,
   *   "wait-all": true,
   *   "exit-timeout": 5,
   *   "prep-cmd": [
   *     {
   *       "do": "Command to prepare",
   *       "undo": "Command to undo preparation",
   *       "elevated": false
   *     }
   *   ],
   *   "detached": [
   *     "Detached command"
   *   ],
   *   "image-path": "Full path to the application image. Must be a png file."
   * }
   * @endcode
   *
   * Missing, non-string, empty, or whitespace-only image-path values are omitted
   * from the saved application. Nonempty string values are trimmed before saving.
   * Null optional fields are omitted before persistence; explicit `false` and `0` are preserved.
   *
   * @api_examples{/api/apps| POST| {"name":"Hello, World!","index":-1}}
   */
  void saveApp(resp_https_t response, req_https_t request) {
    if (!check_content_type(response, request, "application/json")) {
      return;
    }
    if (!authenticate(response, request)) {
      return;
    }

    print_req(request);

    std::stringstream ss;
    ss << request->content.rdbuf();
    try {
      // TODO: Input Validation
      nlohmann::json output_tree;
      nlohmann::json input_tree = nlohmann::json::parse(ss);
      std::string file = file_handler::read_file(config::stream.file_apps.c_str());
      BOOST_LOG(info) << file;
      nlohmann::json file_tree = nlohmann::json::parse(file);

      normalize_optional_app_fields(input_tree);

      auto &apps_node = file_tree["apps"];
      int index = input_tree["index"].get<int>();  // this will intentionally cause exception if the provided value is the wrong type

      input_tree.erase("index");

      if (index == -1) {
        apps_node.push_back(input_tree);
      } else {
        nlohmann::json newApps = nlohmann::json::array();
        for (size_t i = 0; i < apps_node.size(); ++i) {
          if (i == index) {
            newApps.push_back(input_tree);
          } else {
            newApps.push_back(apps_node[i]);
          }
        }
        file_tree["apps"] = newApps;
      }

      // Sort the apps array by name
      std::sort(apps_node.begin(), apps_node.end(), [](const nlohmann::json &a, const nlohmann::json &b) {
        return a["name"].get<std::string>() < b["name"].get<std::string>();
      });

      file_handler::write_file(config::stream.file_apps.c_str(), file_tree.dump(4));
      proc::refresh(config::stream.file_apps);

      output_tree["status"] = true;
      send_response(response, output_tree);
    } catch (std::exception &e) {
      BOOST_LOG(warning) << "SaveApp: "sv << e.what();
      bad_request(response, request, e.what());
    }
  }

  /**
   * @brief Close the currently running application.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * @api_examples{/api/apps/close| POST| null}
   */
  void closeApp(resp_https_t response, req_https_t request) {
    if (!check_content_type(response, request, "application/json")) {
      return;
    }
    if (!authenticate(response, request)) {
      return;
    }

    print_req(request);

    proc::proc.terminate();
    webrtc::terminate_sessions();

    nlohmann::json output_tree;
    output_tree["status"] = true;
    send_response(response, output_tree);
  }

  /**
   * @brief Delete an application.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * @api_examples{/api/apps/9999| DELETE| null}
   */
  void deleteApp(resp_https_t response, req_https_t request) {
    // Skip check_content_type() for this endpoint since the request body is not used.

    if (!authenticate(response, request)) {
      return;
    }

    print_req(request);

    try {
      nlohmann::json output_tree;
      nlohmann::json new_apps = nlohmann::json::array();
      const int index = std::stoi(request->path_match[1]);

      if (!check_app_index(response, request, index)) {
        return;
      }

      std::string file = file_handler::read_file(config::stream.file_apps.c_str());
      nlohmann::json file_tree = nlohmann::json::parse(file);
      auto &apps = file_tree["apps"];

      for (size_t i = 0; i < apps.size(); ++i) {
        if (i != index) {
          new_apps.push_back(apps[i]);
        }
      }
      file_tree["apps"] = new_apps;

      file_handler::write_file(config::stream.file_apps.c_str(), file_tree.dump(4));
      proc::refresh(config::stream.file_apps);

      output_tree["status"] = true;
      output_tree["result"] = std::format("application {} deleted", index);
      send_response(response, output_tree);
    } catch (std::exception &e) {
      BOOST_LOG(warning) << "DeleteApp: "sv << e.what();
      bad_request(response, request, e.what());
    }
  }

  /**
   * @brief Get the list of paired clients.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * @api_examples{/api/clients/list| GET| null}
   */
  void getClients(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }

    print_req(request);

    const nlohmann::json named_certs = nvhttp::get_all_clients();

    nlohmann::json output_tree;
    output_tree["named_certs"] = named_certs;
    output_tree["status"] = true;
    send_response(response, output_tree);
  }

  /**
   * @brief Unpair a client.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   * The body for the post request should be JSON serialized in the following format:
   * @code{.json}
   * {
   *  "uuid": "<uuid>"
   * }
   * @endcode
   *
   * @api_examples{/api/unpair| POST| {"uuid":"1234"}}
   */
  void unpair(resp_https_t response, req_https_t request) {
    if (!check_content_type(response, request, "application/json")) {
      return;
    }
    if (!authenticate(response, request)) {
      return;
    }

    print_req(request);

    std::stringstream ss;
    ss << request->content.rdbuf();

    try {
      // TODO: Input Validation
      nlohmann::json output_tree;
      const nlohmann::json input_tree = nlohmann::json::parse(ss);
      const std::string uuid = input_tree.value("uuid", "");
      output_tree["status"] = nvhttp::unpair_client(uuid);
      send_response(response, output_tree);
    } catch (std::exception &e) {
      BOOST_LOG(warning) << "Unpair: "sv << e.what();
      bad_request(response, request, e.what());
    }
  }

  /**
   * @brief Set client UI scale factor.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   * The body for the post request should be JSON serialized in the following format:
   * @code{.json}
   * {
   *  "uuid": "<uuid>",
   *  "scale": 1.5
   * }
   * @endcode
   *
   * @api_examples{/api/clients/scale| POST| {"uuid":"1234","scale":1.5}}
   */
  void setClientScale(resp_https_t response, req_https_t request) {
    if (!check_content_type(response, request, "application/json")) {
      return;
    }
    if (!authenticate(response, request)) {
      return;
    }

    print_req(request);

    std::stringstream ss;
    ss << request->content.rdbuf();

    try {
      nlohmann::json output_tree;
      const nlohmann::json input_tree = nlohmann::json::parse(ss);
      const std::string uuid = input_tree.value("uuid", "");
      const double scale = input_tree.value("scale", 0.0);
      output_tree["status"] = nvhttp::set_client_scale(uuid, scale);
      send_response(response, output_tree);
    } catch (std::exception &e) {
      BOOST_LOG(warning) << "Set client scale: "sv << e.what();
      bad_request(response, request, e.what());
    }
  }

  /**
   * @brief Unpair all clients.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * @api_examples{/api/clients/unpair-all| POST| null}
   */
  void unpairAll(resp_https_t response, req_https_t request) {
    if (!check_content_type(response, request, "application/json")) {
      return;
    }
    if (!authenticate(response, request)) {
      return;
    }

    print_req(request);

    nvhttp::erase_all_clients();
    proc::proc.terminate();
    webrtc::terminate_sessions();

    nlohmann::json output_tree;
    output_tree["status"] = true;
    send_response(response, output_tree);
  }

  namespace {
    std::mutex config_file_mutex;
    constexpr std::string_view CONFIG_SECRET_MASK = "********";

    bool is_masked_config_key(std::string_view key) {
      return key == "webrtc_turn_password"sv || key == "webrtc_turn_secret"sv;
    }

    bool has_control_chars(std::string_view input) {
      for (unsigned char c : input) {
        if (c < 0x20 || c == 0x7F) {
          return true;
        }
      }
      return false;
    }

    bool is_valid_config_key(std::string_view key) {
      if (key.empty() || has_control_chars(key)) {
        return false;
      }
      if (std::isspace(static_cast<unsigned char>(key.front())) || std::isspace(static_cast<unsigned char>(key.back()))) {
        return false;
      }
      return key.find('=') == std::string_view::npos && key.find('#') == std::string_view::npos;
    }

    bool has_config_value_injection(std::string_view value) {
      return has_control_chars(value) || value.find('#') != std::string_view::npos;
    }

    void write_config_file_atomic(const std::string &path, const std::string &contents) {
      const fs::path target(path);
      const fs::path temp = fs::path(path + ".tmp");
      if (file_handler::write_file(temp.string().c_str(), contents) == 0) {
        std::error_code ec;
        fs::rename(temp, target, ec);
        if (!ec) {
          return;
        }
        fs::remove(temp, ec);
      }
      file_handler::write_file(path.c_str(), contents);
    }
  }  // namespace

  /**
   * @brief Get the configuration settings.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * @api_examples{/api/config| GET| null}
   */
  void getConfig(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }

    print_req(request);

    nlohmann::json output_tree;
    output_tree["status"] = true;
    output_tree["platform"] = SUNSHINE_PLATFORM;
    output_tree["version"] = PROJECT_VERSION;

    std::unordered_map<std::string, std::string> vars;
    {
      std::lock_guard<std::mutex> lock(config_file_mutex);
      vars = config::parse_config(file_handler::read_file(config::sunshine.config_file.c_str()));
    }

    for (auto &[name, value] : vars) {
      if (is_masked_config_key(name) && !value.empty()) {
        output_tree[name] = std::string(CONFIG_SECRET_MASK);
      } else {
        output_tree[name] = std::move(value);
      }
    }

    send_response(response, output_tree);
  }

  /**
   * @brief Get the locale setting. This endpoint does not require authentication.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * @api_examples{/api/configLocale| GET| null}
   */
  void getLocale(resp_https_t response, req_https_t request) {
    // we need to return the locale whether authenticated or not

    print_req(request);

    nlohmann::json output_tree;
    output_tree["status"] = true;
    output_tree["locale"] = config::sunshine.locale;
    send_response(response, output_tree);
  }

  /**
   * @brief Save the configuration settings.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   * The body for the post request should be JSON serialized in the following format:
   * @code{.json}
   * {
   *   "key": "value"
   * }
   * @endcode
   *
   * @attention{It is recommended to ONLY save the config settings that differ from the default behavior.}
   *
   * @api_examples{/api/config| POST| {"key":"value"}}
   */
  void saveConfig(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }
    if (!check_content_type(response, request, "application/json")) {
      return;
    }

    print_req(request);

    std::stringstream ss;
    ss << request->content.rdbuf();
    try {
      nlohmann::json output_tree;
      nlohmann::json input_tree = nlohmann::json::parse(ss);
      if (!input_tree.is_object()) {
        bad_request(response, request, "Configuration payload must be a JSON object");
        return;
      }

      for (const auto &[k, v] : input_tree.items()) {
        if (!is_valid_config_key(k)) {
          bad_request(response, request, "Invalid configuration key");
          return;
        }
        if (v.is_null()) {
          continue;
        }
        if (v.is_string()) {
          const auto str_val = v.get<std::string>();
          if (!str_val.empty() && has_config_value_injection(str_val)) {
            bad_request(response, request, "Invalid characters in configuration value");
            return;
          }
        } else {
          const auto dumped = v.dump();
          if (has_control_chars(dumped)) {
            bad_request(response, request, "Invalid control characters in configuration value");
            return;
          }
        }
      }

      std::string requested_ft_dir;
      if (input_tree.contains("web_file_transfer_dir") && !input_tree["web_file_transfer_dir"].is_null()) {
        if (!input_tree["web_file_transfer_dir"].is_string()) {
          bad_request(response, request, "web_file_transfer_dir must be a string");
          return;
        }
        requested_ft_dir = input_tree["web_file_transfer_dir"].get<std::string>();
      }

      bool bitrate_cap_changed = false;
      {
        std::lock_guard<std::mutex> lock(config_file_mutex);
        const auto existing_vars = config::parse_config(file_handler::read_file(config::sunshine.config_file.c_str()));

        std::string effective_ft_dir = config::stream.web_file_transfer_dir;
        if (requested_ft_dir != config::stream.web_file_transfer_dir) {
          const auto ft_res = file_transfer::default_service().set_default_dir(requested_ft_dir);
          if (ft_res.http_status != 200) {
            bad_request(response, request, ft_res.body.value("error", "Invalid web_file_transfer_dir"));
            return;
          }
          effective_ft_dir = ft_res.body.value("configValue", std::string {});
          if (has_config_value_injection(effective_ft_dir)) {
            bad_request(response, request, "Invalid characters in web_file_transfer_dir");
            return;
          }
        }

        std::stringstream config_stream;
        for (const auto &[k, v] : input_tree.items()) {
          if (k == "web_file_transfer_dir") {
            continue;
          }
          if (v.is_null()) {
            continue;
          }
          if (v.is_string()) {
            std::string val = v.get<std::string>();
            if (val.empty()) {
              continue;
            }
            if (is_masked_config_key(k) && val == CONFIG_SECRET_MASK) {
              auto it = existing_vars.find(k);
              if (it == existing_vars.end() || it->second.empty() || has_config_value_injection(it->second)) {
                continue;
              }
              val = it->second;
            }
            config_stream << k << " = " << val << std::endl;
          } else {
            config_stream << k << " = " << v.dump() << std::endl;
          }
        }
        if (!effective_ft_dir.empty()) {
          config_stream << "web_file_transfer_dir = " << effective_ft_dir << std::endl;
        }

        write_config_file_atomic(config::sunshine.config_file, config_stream.str());
        config::stream.web_file_transfer_dir = effective_ft_dir;

        int next_max_bitrate = 0;
        if (const auto it = input_tree.find("max_bitrate"); it != input_tree.end() && !it->is_null()) {
          constexpr auto kMaxInt = std::numeric_limits<int>::max();
          if (it->is_number_unsigned()) {
            const auto v = it->get<std::uint64_t>();
            if (v > 0) {
              next_max_bitrate = static_cast<int>(std::min<std::uint64_t>(v, static_cast<std::uint64_t>(kMaxInt)));
            }
          } else if (it->is_number_integer()) {
            const auto v = it->get<std::int64_t>();
            if (v > 0) {
              next_max_bitrate = static_cast<int>(std::min<std::int64_t>(v, kMaxInt));
            }
          } else if (it->is_number_float()) {
            const double d = it->get<double>();
            if (std::isfinite(d) && d > 0.0 && std::trunc(d) == d) {
              next_max_bitrate = (d >= static_cast<double>(kMaxInt)) ? kMaxInt : static_cast<int>(d);
            }
          } else if (it->is_string()) {
            std::string_view sv = it->get_ref<const std::string &>();
            while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) {
              sv.remove_prefix(1);
            }
            while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) {
              sv.remove_suffix(1);
            }
            if (!sv.empty() && sv.front() == '+') {
              sv.remove_prefix(1);
            }
            if (!sv.empty()) {
              std::int64_t parsed = 0;
              const auto [end, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), parsed);
              if (ec == std::errc {} && end == sv.data() + sv.size() && parsed > 0) {
                next_max_bitrate = static_cast<int>(std::min<std::int64_t>(parsed, kMaxInt));
              } else if (ec == std::errc::result_out_of_range && end == sv.data() + sv.size() && sv.front() != '-') {
                next_max_bitrate = kMaxInt;
              }
            }
          }
        }
        if (next_max_bitrate != config::host_max_bitrate_kbps()) {
          BOOST_LOG(info) << "Host bitrate ceiling updated: "sv << config::host_max_bitrate_kbps()
                          << " -> "sv << next_max_bitrate << " Kbps (0 = none)"sv;
          config::set_host_max_bitrate_kbps(next_max_bitrate);
          bitrate_cap_changed = true;
        }
      }

      if (bitrate_cap_changed) {
        stream::session::apply_host_bitrate_cap();
      }

      output_tree["status"] = true;
      send_response(response, output_tree);
    } catch (std::exception &e) {
      BOOST_LOG(warning) << "SaveConfig: "sv << e.what();
      bad_request(response, request, e.what());
    }
  }

  /**
   * @brief Get an application's image.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * @note{The index in the url path is the application index.}
   *
   * @api_examples{/api/covers/9999 | GET| null}
   */
  void getCover(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }

    print_req(request);

    try {
      const int index = std::stoi(request->path_match[1]);
      if (!check_app_index(response, request, index)) {
        return;
      }

      std::string file = file_handler::read_file(config::stream.file_apps.c_str());
      nlohmann::json file_tree = nlohmann::json::parse(file);
      auto &apps = file_tree["apps"];

      auto &app = apps[index];

      // Get the image path from the app configuration
      std::string app_image_path;
      if (app.contains("image-path") && !app["image-path"].is_null()) {
        app_image_path = app["image-path"];
      }

      // Use validate_app_image_path to resolve and validate the path
      // This handles extension validation, PNG signature validation, and path resolution
      std::string validated_path = proc::validate_app_image_path(app_image_path);

      // Check if we got the default image path (means validation failed or no image configured)
      if (validated_path == DEFAULT_APP_IMAGE_PATH) {
        BOOST_LOG(debug) << "Application at index " << index << " does not have a valid cover image";
        not_found(response, request, "Cover image not found");
        return;
      }

      // Open and stream the validated file
      std::ifstream in(validated_path, std::ios::binary);
      if (!in) {
        BOOST_LOG(warning) << "Unable to read cover image file: " << validated_path;
        bad_request(response, request, "Unable to read cover image file");
        return;
      }

      SimpleWeb::CaseInsensitiveMultimap headers;
      headers.emplace("Content-Type", "image/png");
      headers.emplace("X-Frame-Options", "DENY");
      headers.emplace("Content-Security-Policy", "frame-ancestors 'none';");

      response->write(SimpleWeb::StatusCode::success_ok, in, headers);
    } catch (std::exception &e) {
      BOOST_LOG(warning) << "GetCover: "sv << e.what();
      bad_request(response, request, e.what());
    }
  }

  /**
   * @brief Upload a cover image.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   * The body for the post request should be JSON serialized in the following format:
   * @code{.json}
   * {
   *   "key": "igdb_<game_id>",
   *   "url": "https://images.igdb.com/igdb/image/upload/t_cover_big_2x/<slug>.png"
   * }
   * @endcode
   *
   * @api_examples{/api/covers/upload| POST| {"key":"igdb_1234","url":"https://images.igdb.com/igdb/image/upload/t_cover_big_2x/abc123.png"}}
   */
  void uploadCover(resp_https_t response, req_https_t request) {
    if (!check_content_type(response, request, "application/json")) {
      return;
    }
    if (!authenticate(response, request)) {
      return;
    }

    std::stringstream ss;
    ss << request->content.rdbuf();
    try {
      nlohmann::json output_tree;
      nlohmann::json input_tree = nlohmann::json::parse(ss);

      std::string key = input_tree.value("key", "");
      if (key.empty()) {
        bad_request(response, request, "Cover key is required");
        return;
      }
      std::string url = input_tree.value("url", "");

      const std::string coverdir = platf::appdata().string() + "/covers/";
      file_handler::make_directory(coverdir);

      std::basic_string path = coverdir + http::url_escape(key) + ".png";
      if (!url.empty()) {
        if (http::url_get_host(url) != "images.igdb.com") {
          bad_request(response, request, "Only images.igdb.com is allowed");
          return;
        }
        if (!http::download_file(url, path)) {
          bad_request(response, request, "Failed to download cover");
          return;
        }
      } else {
        auto data = SimpleWeb::Crypto::Base64::decode(input_tree.value("data", ""));

        std::ofstream imgfile(path);
        imgfile.write(data.data(), static_cast<int>(data.size()));
      }
      output_tree["status"] = true;
      output_tree["path"] = path;
      send_response(response, output_tree);
    } catch (std::exception &e) {
      BOOST_LOG(warning) << "UploadCover: "sv << e.what();
      bad_request(response, request, e.what());
    }
  }

  /**
   * @brief Get the logs from the log file.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * @api_examples{/api/logs| GET| null}
   */
  void getLogs(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }

    print_req(request);

    std::string content = file_handler::read_file(config::sunshine.log_file.c_str());
    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Content-Type", "text/plain");
    headers.emplace("X-Frame-Options", "DENY");
    headers.emplace("Content-Security-Policy", "frame-ancestors 'none';");
    response->write(SimpleWeb::StatusCode::success_ok, content, headers);
  }

  /**
   * @brief Update existing credentials.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   * The body for the post request should be JSON serialized in the following format:
   * @code{.json}
   * {
   *   "currentUsername": "Current Username",
   *   "currentPassword": "Current Password",
   *   "newUsername": "New Username",
   *   "newPassword": "New Password",
   *   "confirmNewPassword": "Confirm New Password"
   * }
   * @endcode
   *
   * @api_examples{/api/password| POST| {"currentUsername":"admin","currentPassword":"admin","newUsername":"admin","newPassword":"admin","confirmNewPassword":"admin"}}
   */
  void savePassword(resp_https_t response, req_https_t request) {
    if (!check_content_type(response, request, "application/json")) {
      return;
    }
    if (!config::sunshine.username.empty() && !authenticate(response, request)) {
      return;
    }

    print_req(request);

    std::vector<std::string> errors = {};
    std::stringstream ss;
    std::stringstream config_stream;
    ss << request->content.rdbuf();
    try {
      // TODO: Input Validation
      nlohmann::json output_tree;
      nlohmann::json input_tree = nlohmann::json::parse(ss);
      std::string username = input_tree.value("currentUsername", "");
      std::string newUsername = input_tree.value("newUsername", "");
      std::string password = input_tree.value("currentPassword", "");
      std::string newPassword = input_tree.value("newPassword", "");
      std::string confirmPassword = input_tree.value("confirmNewPassword", "");
      if (newUsername.empty()) {
        newUsername = username;
      }
      if (newUsername.empty()) {
        errors.emplace_back("Invalid Username");
      } else {
        auto hash = util::hex(crypto::hash(password + config::sunshine.salt)).to_string();
        if (config::sunshine.username.empty() || (boost::iequals(username, config::sunshine.username) && hash == config::sunshine.password)) {
          if (newPassword.empty() || newPassword != confirmPassword) {
            errors.emplace_back("Password Mismatch");
          } else {
            http::save_user_creds(config::sunshine.credentials_file, newUsername, newPassword);
            http::reload_user_creds(config::sunshine.credentials_file);
            output_tree["status"] = true;
          }
        } else {
          errors.emplace_back("Invalid Current Credentials");
        }
      }

      if (!errors.empty()) {
        // join the errors array
        std::string error = std::accumulate(errors.begin(), errors.end(), std::string(), [](const std::string &a, const std::string &b) {
          return a.empty() ? b : a + ", " + b;
        });
        bad_request(response, request, error);
        return;
      }

      send_response(response, output_tree);
    } catch (std::exception &e) {
      BOOST_LOG(warning) << "SavePassword: "sv << e.what();
      bad_request(response, request, e.what());
    }
  }

  /**
   * @brief Send a pin code to the host. The pin is generated from the Moonlight client during the pairing process.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   * The body for the post request should be JSON serialized in the following format:
   * @code{.json}
   * {
   *   "pin": "<pin>",
   *   "name": "Friendly Client Name"
   * }
   * @endcode
   *
   * @api_examples{/api/pin| POST| {"pin":"1234","name":"My PC"}}
   */
  void savePin(resp_https_t response, req_https_t request) {
    if (!check_content_type(response, request, "application/json")) {
      return;
    }
    if (!authenticate(response, request)) {
      return;
    }

    print_req(request);

    std::stringstream ss;
    ss << request->content.rdbuf();
    try {
      nlohmann::json output_tree;
      nlohmann::json input_tree = nlohmann::json::parse(ss);
      const std::string name = input_tree.value("name", "");
      const std::string pin = input_tree.value("pin", "");

      int _pin = 0;
      _pin = std::stoi(pin);
      if (_pin < 0 || _pin > 9999) {
        bad_request(response, request, "PIN must be between 0000 and 9999");
      }

      output_tree["status"] = nvhttp::pin(pin, name);
      send_response(response, output_tree);
    } catch (std::exception &e) {
      BOOST_LOG(warning) << "SavePin: "sv << e.what();
      bad_request(response, request, e.what());
    }
  }

  /**
   * @brief Reset the display device persistence.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * @api_examples{/api/reset-display-device-persistence| POST| null}
   */
  void resetDisplayDevicePersistence(resp_https_t response, req_https_t request) {
    if (!check_content_type(response, request, "application/json")) {
      return;
    }
    if (!authenticate(response, request)) {
      return;
    }

    print_req(request);

    nlohmann::json output_tree;
    output_tree["status"] = display_device::reset_persistence();
    send_response(response, output_tree);
  }

  /**
   * @brief Restart Sunshine.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * @api_examples{/api/restart| POST| null}
   */
  void restart(resp_https_t response, req_https_t request) {
    if (!check_content_type(response, request, "application/json")) {
      return;
    }
    if (!authenticate(response, request)) {
      return;
    }

    print_req(request);

    // We may not return from this call
    platf::restart();
  }

  /**
   * @brief Get ViGEmBus driver version and installation status.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * @api_examples{/api/vigembus/status| GET| null}
   */
  void getViGEmBusStatus(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }

    print_req(request);

    nlohmann::json output_tree;

#ifdef _WIN32
    std::string version_str;
    bool installed = false;
    bool version_compatible = false;

    // Check if ViGEmBus driver exists
    std::filesystem::path driver_path = std::filesystem::path(std::getenv("SystemRoot") ? std::getenv("SystemRoot") : "C:\\Windows") / "System32" / "drivers" / "ViGEmBus.sys";

    if (std::filesystem::exists(driver_path)) {
      installed = platf::getFileVersionInfo(driver_path, version_str);
      if (installed) {
        // Parse version string to check compatibility (>= 1.17.0.0)
        std::vector<std::string> version_parts;
        std::stringstream ss(version_str);
        std::string part;
        while (std::getline(ss, part, '.')) {
          version_parts.push_back(part);
        }

        if (version_parts.size() >= 2) {
          int major = std::stoi(version_parts[0]);
          int minor = std::stoi(version_parts[1]);
          version_compatible = (major > 1) || (major == 1 && minor >= 17);
        }
      }
    }

    output_tree["installed"] = installed;
    output_tree["version"] = version_str;
    output_tree["version_compatible"] = version_compatible;
    output_tree["packaged_version"] = VIGEMBUS_PACKAGED_VERSION;
#else
    output_tree["error"] = "ViGEmBus is only available on Windows";
    output_tree["installed"] = false;
    output_tree["version"] = "";
    output_tree["version_compatible"] = false;
    output_tree["packaged_version"] = "";
#endif

    send_response(response, output_tree);
  }

  /**
   * @brief Install ViGEmBus driver with elevated permissions.
   * @param response The HTTP response object.
   * @param request The HTTP request object.
   *
   * @api_examples{/api/vigembus/install| POST| null}
   */
  void installViGEmBus(resp_https_t response, req_https_t request) {
    if (!check_content_type(response, request, "application/json")) {
      return;
    }
    if (!authenticate(response, request)) {
      return;
    }

    print_req(request);

    nlohmann::json output_tree;

#ifdef _WIN32
    // Get the path to the vigembus installer
    const std::filesystem::path installer_path = platf::appdata().parent_path() / "scripts" / "vigembus_installer.exe";

    if (!std::filesystem::exists(installer_path)) {
      output_tree["status"] = false;
      output_tree["error"] = "ViGEmBus installer not found";
      send_response(response, output_tree);
      return;
    }

    // Run the installer with elevated permissions
    std::error_code ec;
    boost::filesystem::path working_dir = boost::filesystem::path(installer_path.string()).parent_path();
    boost::process::v1::environment env = boost::this_process::environment();

    // Run with elevated permissions, non-interactive
    const std::string install_cmd = std::format("{} /quiet", installer_path.string());
    auto child = platf::run_command(true, false, install_cmd, working_dir, env, nullptr, ec, nullptr);

    if (ec) {
      output_tree["status"] = false;
      output_tree["error"] = "Failed to start installer: " + ec.message();
      send_response(response, output_tree);
      return;
    }

    // Wait for the installer to complete
    child.wait(ec);

    if (ec) {
      output_tree["status"] = false;
      output_tree["error"] = "Installer failed: " + ec.message();
    } else {
      int exit_code = child.exit_code();
      output_tree["status"] = (exit_code == 0);
      output_tree["exit_code"] = exit_code;
      if (exit_code != 0) {
        output_tree["error"] = std::format("Installer exited with code {}", exit_code);
      }
    }
#else
    output_tree["status"] = false;
    output_tree["error"] = "ViGEmBus installation is only available on Windows";
#endif

    send_response(response, output_tree);
  }

  SimpleWeb::StatusCode status_code_from_int(int code) {
    switch (code) {
      case 200:
        return SimpleWeb::StatusCode::success_ok;
      case 400:
        return SimpleWeb::StatusCode::client_error_bad_request;
      case 401:
        return SimpleWeb::StatusCode::client_error_unauthorized;
      case 403:
        return SimpleWeb::StatusCode::client_error_forbidden;
      case 404:
        return SimpleWeb::StatusCode::client_error_not_found;
      case 409:
        return SimpleWeb::StatusCode::client_error_conflict;
      case 413:
        return SimpleWeb::StatusCode::client_error_payload_too_large;
      case 429:
        return SimpleWeb::StatusCode::client_error_too_many_requests;
      case 507:
        return SimpleWeb::StatusCode::server_error_insufficient_storage;
      default:
        return SimpleWeb::StatusCode::server_error_internal_server_error;
    }
  }

  void send_file_transfer_result(resp_https_t response, const file_transfer::api_result_t &result) {
    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Content-Type", "application/json");
    headers.emplace("X-Content-Type-Options", "nosniff");
    headers.emplace("Cache-Control", "no-store");
    headers.emplace("X-Frame-Options", "DENY");
    headers.emplace("Content-Security-Policy", "frame-ancestors 'none';");
    response->write(
      status_code_from_int(result.http_status),
      result.body.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace),
      headers
    );
  }

  void setFileTransferConfig(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }
    if (!check_same_origin(response, request)) {
      return;
    }
    if (!check_content_type(response, request, "application/json")) {
      return;
    }

    try {
      std::stringstream ss;
      ss << request->content.rdbuf();
      const auto input = nlohmann::json::parse(ss);
      if (!input.is_object()) {
        bad_request(response, request, "Request body must be a JSON object");
        return;
      }
      const std::string requested_dir = input.value("defaultDir", "");
      if (has_config_value_injection(requested_dir)) {
        bad_request(response, request, "Invalid characters in directory path");
        return;
      }

      std::lock_guard<std::mutex> lock(config_file_mutex);
      const auto res = file_transfer::default_service().set_default_dir(requested_dir);
      if (res.http_status == 200) {
        const std::string config_val = res.body.value("configValue", std::string {});
        if (has_config_value_injection(config_val)) {
          bad_request(response, request, "Invalid characters in resolved directory path");
          return;
        }
        config::stream.web_file_transfer_dir = config_val;

        auto vars = config::parse_config(file_handler::read_file(config::sunshine.config_file.c_str()));
        if (config_val.empty()) {
          vars.erase("web_file_transfer_dir");
        } else {
          vars["web_file_transfer_dir"] = config_val;
        }
        std::stringstream config_stream;
        for (const auto &[k, v] : vars) {
          if (v.empty() || !is_valid_config_key(k) || has_control_chars(v)) {
            continue;
          }
          config_stream << k << " = " << v << std::endl;
        }
        write_config_file_atomic(config::sunshine.config_file, config_stream.str());
      }
      send_file_transfer_result(response, res);
    } catch (const std::exception &e) {
      bad_request(response, request, e.what());
    }
  }

  void listFiles(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }
    if (!check_same_origin(response, request)) {
      return;
    }
    try {
      const auto query = request->parse_query_string();
      std::string raw_path;
      if (auto it = query.find("path"); it != query.end()) {
        raw_path = it->second;
      }
      bool include_hidden = false;
      if (auto it = query.find("hidden"); it != query.end()) {
        include_hidden = (it->second == "1" || it->second == "true");
      }
      send_file_transfer_result(response, file_transfer::default_service().list_directory(raw_path, include_hidden));
    } catch (const std::exception &e) {
      bad_request(response, request, e.what());
    }
  }

  void downloadFile(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }
    if (!check_same_origin(response, request)) {
      return;
    }
    const auto query = request->parse_query_string();
    std::string raw_path;
    if (auto it = query.find("path"); it != query.end()) {
      raw_path = it->second;
    }

    const auto info = file_transfer::default_service().prepare_download(raw_path);
    if (!info.ok) {
      send_file_transfer_result(
        response,
        file_transfer::api_result_t {
          info.http_status,
          nlohmann::json {
            {"status", false},
            {"error", info.error},
          },
        }
      );
      return;
    }

    struct stream_state_t {
#ifndef _WIN32
      std::shared_ptr<int> fd;
#else
      std::ifstream ifs;
#endif
      std::vector<char> buffer;
      std::uint64_t remaining = 0;
    };

    auto state = std::make_shared<stream_state_t>();
#ifndef _WIN32
    if (!info.fd || *info.fd < 0) {
      send_file_transfer_result(
        response,
        file_transfer::api_result_t {
          500,
          nlohmann::json {
            {"status", false},
            {"error", "Failed to open file for reading"},
          },
        }
      );
      return;
    }
    state->fd = info.fd;
#else
    state->ifs.open(info.full_path, std::ios::binary);
    if (!state->ifs.is_open()) {
      send_file_transfer_result(
        response,
        file_transfer::api_result_t {
          500,
          nlohmann::json {
            {"status", false},
            {"error", "Failed to open file for reading"},
          },
        }
      );
      return;
    }
#endif
    state->buffer.resize(file_transfer::DOWNLOAD_CHUNK_SIZE);
    state->remaining = info.size;

    *response << "HTTP/1.1 200 OK\r\n"
              << "Content-Type: application/octet-stream\r\n"
              << "Content-Length: " << info.size << "\r\n"
              << "Content-Disposition: " << file_transfer::content_disposition_attachment(info.filename) << "\r\n"
              << "X-Content-Type-Options: nosniff\r\n"
              << "Cache-Control: no-store\r\n"
              << "X-Frame-Options: DENY\r\n"
              << "Content-Security-Policy: frame-ancestors 'none';\r\n"
              << "\r\n";

    struct chunk_sender_t: std::enable_shared_from_this<chunk_sender_t> {
      std::weak_ptr<typename SimpleWeb::ServerBase<SimpleWeb::HTTPS>::Response> weak_response;
      std::shared_ptr<stream_state_t> state;

      void on_sent(const SimpleWeb::error_code &ec) {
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

        const auto to_read = static_cast<std::size_t>(
          std::min<std::uint64_t>(state->remaining, state->buffer.size())
        );
        std::streamsize bytes_read = 0;
#ifndef _WIN32
        ssize_t n = -1;
        do {
          n = ::read(*state->fd, state->buffer.data(), to_read);
        } while (n < 0 && errno == EINTR);
        bytes_read = (n > 0) ? static_cast<std::streamsize>(n) : 0;
#else
        state->ifs.read(state->buffer.data(), static_cast<std::streamsize>(to_read));
        bytes_read = state->ifs.gcount();
#endif
        if (bytes_read <= 0) {
          resp->close_connection_after_response = true;
          return;
        }
        state->remaining -= static_cast<std::uint64_t>(bytes_read);
        resp->write(state->buffer.data(), bytes_read);
        auto self = shared_from_this();
        resp->send([self](const SimpleWeb::error_code &next_ec) {
          self->on_sent(next_ec);
        });
      }
    };

    auto sender = std::make_shared<chunk_sender_t>();
    sender->weak_response = response;
    sender->state = std::move(state);
    response->send([sender](const SimpleWeb::error_code &ec) {
      sender->on_sent(ec);
    });
  }

  void initFileUpload(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }
    if (!check_same_origin(response, request)) {
      return;
    }
    if (!check_content_type(response, request, "application/json")) {
      return;
    }

    try {
      std::stringstream ss;
      ss << request->content.rdbuf();
      const auto input = nlohmann::json::parse(ss);

      const std::string dir = input.value("dir", "");
      const std::string filename = input.value("filename", "");
      if (!input.contains("size") || !input["size"].is_number_unsigned()) {
        bad_request(response, request, "Valid unsigned size is required");
        return;
      }
      const auto size = input["size"].get<std::uint64_t>();
      send_file_transfer_result(response, file_transfer::default_service().init_upload(dir, filename, size));
    } catch (const std::exception &e) {
      bad_request(response, request, e.what());
    }
  }

  void uploadFileChunk(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }
    if (!check_same_origin(response, request)) {
      return;
    }
    if (!check_content_type(response, request, "application/octet-stream")) {
      return;
    }

    const auto query = request->parse_query_string();
    auto id_it = query.find("uploadId");
    auto offset_it = query.find("offset");
    if (id_it == query.end() || offset_it == query.end()) {
      bad_request(response, request, "uploadId and offset query parameters are required");
      return;
    }

    const std::string &offset_str = offset_it->second;
    if (offset_str.empty() || !std::all_of(offset_str.begin(), offset_str.end(), [](unsigned char c) {
          return std::isdigit(c) != 0;
        })) {
      bad_request(response, request, "Invalid offset");
      return;
    }

    std::uint64_t offset = 0;
    try {
      std::size_t pos = 0;
      offset = std::stoull(offset_str, &pos);
      if (pos != offset_str.size()) {
        bad_request(response, request, "Invalid offset");
        return;
      }
    } catch (const std::exception &) {
      bad_request(response, request, "Invalid offset");
      return;
    }

    const auto content_size = request->content.size();
    if (content_size > file_transfer::MAX_CHUNK_SIZE) {
      send_file_transfer_result(
        response,
        file_transfer::api_result_t {
          413,
          nlohmann::json {
            {"status", false},
            {"error", "Chunk exceeds maximum allowed size"},
          },
        }
      );
      return;
    }

    std::string chunk;
    chunk.resize(content_size);
    if (content_size > 0) {
      request->content.read(chunk.data(), static_cast<std::streamsize>(content_size));
      const auto actually_read = static_cast<std::size_t>(request->content.gcount());
      chunk.resize(actually_read);
    }

    send_file_transfer_result(
      response,
      file_transfer::default_service().write_chunk(id_it->second, offset, chunk.data(), chunk.size())
    );
  }

  void finishFileUpload(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }
    if (!check_same_origin(response, request)) {
      return;
    }
    if (!check_content_type(response, request, "application/json")) {
      return;
    }

    try {
      std::stringstream ss;
      ss << request->content.rdbuf();
      const auto input = nlohmann::json::parse(ss);
      const std::string upload_id = input.value("uploadId", "");
      send_file_transfer_result(response, file_transfer::default_service().finish_upload(upload_id));
    } catch (const std::exception &e) {
      bad_request(response, request, e.what());
    }
  }

  void abortFileUpload(resp_https_t response, req_https_t request) {
    if (!authenticate(response, request)) {
      return;
    }
    if (!check_same_origin(response, request)) {
      return;
    }
    if (!check_content_type(response, request, "application/json")) {
      return;
    }

    try {
      std::stringstream ss;
      ss << request->content.rdbuf();
      const auto input = nlohmann::json::parse(ss);
      const std::string upload_id = input.value("uploadId", "");
      send_file_transfer_result(response, file_transfer::default_service().abort_upload(upload_id));
    } catch (const std::exception &e) {
      bad_request(response, request, e.what());
    }
  }

  void start() {
    platf::set_thread_name("confighttp");
    auto shutdown_event = mail::man->event<bool>(mail::shutdown);

    auto port_https = net::map_port(PORT_HTTPS);
    auto address_family = net::af_from_enum_string(config::sunshine.address_family);

    https_server_t server {config::nvhttp.cert, config::nvhttp.pkey};
    server.on_error = [](req_https_t request, const SimpleWeb::error_code &ec) {
      if (ec == boost::asio::error::eof ||
          ec == boost::asio::error::operation_aborted ||
          ec == boost::asio::ssl::error::stream_truncated) {
        return;
      }
      const auto msg = ec.message();
      if (msg.find("certificate unknown") != std::string::npos ||
          msg.find("tlsv1 alert") != std::string::npos) {
        BOOST_LOG(debug) << "Web UI HTTPS client TLS alert on ["sv << (request ? request->path : std::string {}) << "]: "sv << msg;
        return;
      }
      BOOST_LOG(warning) << "Web UI HTTPS error on ["sv << (request ? request->path : std::string {}) << "]: "sv << msg;
    };
    sni_cert_manager_t sni_cert_manager;
    sni_cert_manager.attach(server.native_ssl_ctx());
    server.default_resource["DELETE"] = [](resp_https_t response, req_https_t request) {
      bad_request(response, request);
    };
    server.default_resource["PATCH"] = [](resp_https_t response, req_https_t request) {
      bad_request(response, request);
    };
    server.default_resource["POST"] = [](resp_https_t response, req_https_t request) {
      bad_request(response, request);
    };
    server.default_resource["PUT"] = [](resp_https_t response, req_https_t request) {
      bad_request(response, request);
    };
    server.default_resource["GET"] = [](resp_https_t response, req_https_t request) {
      not_found(response, request);
    };
    server.resource["^/$"]["GET"] = getIndexPage;
    server.resource["^/play$"]["GET"] = getPlayPage;
    server.resource["^/play/$"]["GET"] = redirectPlayTrailingSlash;
    server.resource["^/manifest\\.webmanifest$"]["GET"] = getManifest;
    server.resource["^/pin/?$"]["GET"] = getPinPage;
    server.resource["^/apps/?$"]["GET"] = getAppsPage;
    server.resource["^/clients/?$"]["GET"] = getClientsPage;
    server.resource["^/config/?$"]["GET"] = getConfigPage;
    server.resource["^/featured/?$"]["GET"] = getFeaturedPage;
    server.resource["^/password/?$"]["GET"] = getPasswordPage;
    server.resource["^/welcome/?$"]["GET"] = getWelcomePage;
    server.resource["^/troubleshooting/?$"]["GET"] = getTroubleshootingPage;
    server.resource["^/api/pin$"]["POST"] = savePin;
    server.resource["^/api/apps$"]["GET"] = getApps;
    server.resource["^/api/logs$"]["GET"] = getLogs;
    server.resource["^/api/apps$"]["POST"] = saveApp;
    server.resource["^/api/config$"]["GET"] = getConfig;
    server.resource["^/api/config$"]["POST"] = saveConfig;
    server.resource["^/api/configLocale$"]["GET"] = getLocale;
    server.resource["^/api/restart$"]["POST"] = restart;
    server.resource["^/api/reset-display-device-persistence$"]["POST"] = resetDisplayDevicePersistence;
    server.resource["^/api/vigembus/status$"]["GET"] = getViGEmBusStatus;
    server.resource["^/api/vigembus/install$"]["POST"] = installViGEmBus;
    server.resource["^/api/password$"]["POST"] = savePassword;
    server.resource["^/api/apps/([0-9]+)$"]["DELETE"] = deleteApp;
    server.resource["^/api/clients/unpair-all$"]["POST"] = unpairAll;
    server.resource["^/api/clients/list$"]["GET"] = getClients;
    server.resource["^/api/clients/scale$"]["POST"] = setClientScale;
    server.resource["^/api/clients/unpair$"]["POST"] = unpair;
    server.resource["^/api/apps/close$"]["POST"] = closeApp;
    server.resource["^/api/covers/upload$"]["POST"] = uploadCover;
    server.resource["^/api/covers/([0-9]+)$"]["GET"] = getCover;
    server.resource["^/api/webrtc/config$"]["GET"] = getWebRtcConfig;
    server.resource["^/api/webrtc/offer$"]["POST"] = postWebRtcOffer;
    server.resource["^/api/webrtc/stop$"]["POST"] = postWebRtcStop;
    server.resource["^/api/files/config$"]["POST"] = setFileTransferConfig;
    server.resource["^/api/files/list$"]["GET"] = listFiles;
    server.resource["^/api/files/download$"]["GET"] = downloadFile;
    server.resource["^/api/files/upload/init$"]["POST"] = initFileUpload;
    server.resource["^/api/files/upload/chunk$"]["POST"] = uploadFileChunk;
    server.resource["^/api/files/upload/finish$"]["POST"] = finishFileUpload;
    server.resource["^/api/files/upload/abort$"]["POST"] = abortFileUpload;

    if (!config::stream.web_file_transfer_dir.empty()) {
      const auto init_dir_res = file_transfer::default_service().set_default_dir(config::stream.web_file_transfer_dir);
      if (init_dir_res.http_status != 200) {
        BOOST_LOG(warning) << "FileTransfer: ignoring invalid web_file_transfer_dir ["sv
                           << config::stream.web_file_transfer_dir << "]: "sv
                           << init_dir_res.body.value("error", "unknown error");
      }
    }
    const auto orphans_removed = file_transfer::default_service().cleanup_orphaned_part_files();
    if (orphans_removed > 0) {
      BOOST_LOG(info) << "FileTransfer: cleaned up "sv << orphans_removed << " orphaned .part staging file(s)"sv;
    }
    server.resource["^/images/sunshine.ico$"]["GET"] = getFaviconImage;
    server.resource["^/images/logo-sunshine-45.png$"]["GET"] = getSunshineLogoImage;
    server.resource["^/images/sunshine-playing.svg$"]["GET"] = getSunshinePlayingSvg;
    server.resource["^/images/sunshine-playing.png$"]["GET"] = getSunshinePlayingPng;
    server.resource["^/assets\\/.+$"]["GET"] = getNodeModules;
    server.config.reuse_address = true;
    server.config.thread_pool_size = 4;
    server.config.max_request_streambuf_size = file_transfer::MAX_CHUNK_SIZE + 64 * 1024;
    const auto bind_address = net::get_bind_address(address_family);
    server.config.address = bind_address;
    server.config.port = port_https;

    auto accept_and_run = [&](auto *server) {
      try {
        platf::set_thread_name("confighttp::tcp");
        server->start([bind_address](unsigned short port) {
          const auto url_host = bind_address.find(':') == std::string::npos ? bind_address : '[' + bind_address + ']';
          BOOST_LOG(info) << "Configuration UI listening at [https://"sv << url_host << ':' << port << ']';
        });
      } catch (boost::system::system_error &err) {
        // It's possible the exception gets thrown after calling server->stop() from a different thread
        if (shutdown_event->peek()) {
          return;
        }

        BOOST_LOG(fatal) << "Couldn't start Configuration HTTPS server on port ["sv << port_https << "]: "sv << err.what();
        shutdown_event->raise(true);
        return;
      }
    };
    std::thread tcp {accept_and_run, &server};

    // Wait for any event
    shutdown_event->view();

    webrtc::terminate_sessions();
    file_transfer::default_service().cleanup_all();
    server.stop();

    tcp.join();
  }
}  // namespace confighttp
