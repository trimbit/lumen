/**
 * @file tests/unit/test_confighttp.cpp
 * @brief Test src/confighttp.cpp endpoints.
 */

// test includes
#include "../tests_common.h"

// standard includes
#include <array>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

// lib includes
#include <nlohmann/json.hpp>
#include <Simple-Web-Server/client_https.hpp>
#include <Simple-Web-Server/crypto.hpp>
#include <Simple-Web-Server/server_https.hpp>

// local includes
#include <src/clipboard.h>
#include <src/clipboard_file_offer.h>
#include <src/config.h>
#include <src/confighttp.h>
#include <src/crypto.h>
#include <src/web_files/web_files.h>
#include <src/httpcommon.h>
#include <src/network.h>
#include <src/process.h>
#include <src/utility.h>

namespace confighttp {
  using resp_https_t = std::shared_ptr<typename SimpleWeb::ServerBase<SimpleWeb::HTTPS>::Response>;
  using req_https_t = std::shared_ptr<typename SimpleWeb::ServerBase<SimpleWeb::HTTPS>::Request>;
  void getLoginPage(resp_https_t response, req_https_t request);
  void postLogin(resp_https_t response, req_https_t request);
  void postLogout(resp_https_t response, req_https_t request);
  void savePassword(resp_https_t response, req_https_t request);
  void redirectPlayTrailingSlash(resp_https_t response, req_https_t request);
  void getConfig(resp_https_t response, req_https_t request);
  void getLocale(resp_https_t response, req_https_t request);
  void getNodeModules(resp_https_t response, req_https_t request);
  void saveConfig(resp_https_t response, req_https_t request);
  void savePin(resp_https_t response, req_https_t request);
  void getWebRtcConfig(resp_https_t response, req_https_t request);
  void getWebRtcClipboardBlob(resp_https_t response, req_https_t request);
  void getWebRtcClipboardFileDownload(resp_https_t response, req_https_t request);
  void setFileTransferConfig(resp_https_t response, req_https_t request);
  void listFiles(resp_https_t response, req_https_t request);
  void downloadFile(resp_https_t response, req_https_t request);
  void initFileUpload(resp_https_t response, req_https_t request);
  void uploadFileChunk(resp_https_t response, req_https_t request);
  void finishFileUpload(resp_https_t response, req_https_t request);
  void abortFileUpload(resp_https_t response, req_https_t request);
  void clear_web_sessions();
  void reload_web_sessions();
  void reset_login_rate_limits();
}  // namespace confighttp

using namespace std::literals;

namespace {
  const std::string TEST_PRIVATE_KEY = R"(-----BEGIN PRIVATE KEY-----
MIIEvQIBADANBgkqhkiG9w0BAQEFAASCBKcwggSjAgEAAoIBAQDLePNlWN06FLlM
ujWzIX8UICO7SWfH5DXlafVjpxwi/WCkdO6FxixqRNGu71wMvJXFbDlNR8fqX2xo
+eq17J3uFKn+qdjmP3L38bkqxhoJ/nCrXkeGyCTQ+Daug63ZYSJeW2Mmf+LAR5/i
/fWYfXpSlbcf5XJQPEWvENpLqWu+NOU50dJXIEVYpUXRx2+x4ZbwkH7tVJm94L+C
OUyiJKQPyWgU2aFsyJGwHFfePfSUpfYHqbHZV/ILpY59VJairBwE99bx/mBvMI7a
hBmJTSDuDffJcPDhFF5kZa0UkQPrPvhXcQaSRti7v0VonEQj8pTSnGYr9ktWKk92
wxDyn9S3AgMBAAECggEAbEhQ14WELg2rUz7hpxPTaiV0fo4hEcrMN+u8sKzVF3Xa
QYsNCNoe9urq3/r39LtDxU3D7PGfXYYszmz50Jk8ruAGW8WN7XKkv3i/fxjv8JOc
6EYDMKJAnYkKqLLhCQddX/Oof2udg5BacVWPpvhX6a1NSEc2H6cDupfwZEWkVhMi
bCC3JcNmjFa8N7ow1/5VQiYVTjpxfV7GY1GRe7vMvBucdQKH3tUG5PYXKXytXw/j
KDLaECiYVT89KbApkI0zhy7I5g3LRq0Rs5fmYLCjVebbuAL1W5CJHFJeFOgMKvnO
QSl7MfHkTnzTzUqwkwXjgNMGsTosV4UloL9gXVF6GQKBgQD5fI771WETkpaKjWBe
6XUVSS98IOAPbTGpb8CIhSjzCuztNAJ+0ey1zklQHonMFbdmcWTkTJoF3ECqAos9
vxB4ROg+TdqGDcRrXa7Twtmhv66QvYxttkaK3CqoLX8CCTnjgXBCijo6sCpo6H1T
+y55bBDpxZjNFT5BV3+YPBfWQwKBgQDQyNt+saTqJqxGYV7zWQtOqKORRHAjaJpy
m5035pky5wORsaxQY8HxbsTIQp9jBSw3SQHLHN/NAXDl2k7VAw/axMc+lj9eW+3z
2Hv5LVgj37jnJYEpYwehvtR0B4jZnXLyLwShoBdRPkGlC5fs9+oWjQZoDwMLZfTg
eZVOJm6SfQKBgQDfxYcB/kuKIKsCLvhHaSJpKzF6JoqRi6FFlkScrsMh66TCxSmP
0n58O0Cqqhlyge/z5LVXyBVGOF2Pn6SAh4UgOr4MVAwyvNp2aprKuTQ2zhSnIjx4
k0sGdZ+VJOmMS/YuRwUHya+cwDHp0s3Gq77tja5F38PD/s/OD8sUIqJGvQKBgBfI
6ghy4GC0ayfRa+m5GSqq14dzDntaLU4lIDIAGS/NVYDBhunZk3yXq99Mh6/WJQVf
Uc77yRsnsN7ekeB+as33YONmZm2vd1oyLV1jpwjfMcdTZHV8jKAGh1l4ikSQRUoF
xTdMb5uXxg6xVWtvisFq63HrU+N2iAESmMnAYxRZAoGAVEFJRRjPrSIUTCCKRiTE
br+cHqy6S5iYRxGl9riKySBKeU16fqUACIvUqmqlx4Secj3/Hn/VzYEzkxcSPwGi
qMgdS0R+tacca7NopUYaaluneKYdS++DNlT/m+KVHqLynQr54z1qBlThg9KGrpmM
LGZkXtQpx6sX7v3Kq56PkNk=
-----END PRIVATE KEY-----)";

  const std::string TEST_PUBLIC_CERT = R"(-----BEGIN CERTIFICATE-----
MIIC6zCCAdOgAwIBAgIBATANBgkqhkiG9w0BAQsFADA5MQswCQYDVQQGEwJJVDEW
MBQGA1UECgwNR2FtZXNPbldoYWxlczESMBAGA1UEAwwJbG9jYWxob3N0MB4XDTIy
MDQwOTA5MTYwNVoXDTQyMDQwNDA5MTYwNVowOTELMAkGA1UEBhMCSVQxFjAUBgNV
BAoMDUdhbWVzT25XaGFsZXMxEjAQBgNVBAMMCWxvY2FsaG9zdDCCASIwDQYJKoZI
hvcNAQEBBQADggEPADCCAQoCggEBAMt482VY3ToUuUy6NbMhfxQgI7tJZ8fkNeVp
9WOnHCL9YKR07oXGLGpE0a7vXAy8lcVsOU1Hx+pfbGj56rXsne4Uqf6p2OY/cvfx
uSrGGgn+cKteR4bIJND4Nq6DrdlhIl5bYyZ/4sBHn+L99Zh9elKVtx/lclA8Ra8Q
2kupa7405TnR0lcgRVilRdHHb7HhlvCQfu1Umb3gv4I5TKIkpA/JaBTZoWzIkbAc
V9499JSl9gepsdlX8guljn1UlqKsHAT31vH+YG8wjtqEGYlNIO4N98lw8OEUXmRl
rRSRA+s++FdxBpJG2Lu/RWicRCPylNKcZiv2S1YqT3bDEPKf1LcCAwEAATANBgkq
hkiG9w0BAQsFAAOCAQEAqPBqzvDjl89pZMll3Ge8RS7HeDuzgocrhOcT2jnk4ag7
/TROZuISjDp6+SnL3gPEt7E2OcFAczTg3l/wbT5PFb6vM96saLm4EP0zmLfK1FnM
JDRahKutP9rx6RO5OHqsUB+b4jA4W0L9UnXUoLKbjig501AUix0p52FBxu+HJ90r
HlLs3Vo6nj4Z/PZXrzaz8dtQ/KJMpd/g/9xlo6BKAnRk5SI8KLhO4hW6zG0QA56j
X4wnh1bwdiidqpcgyuKossLOPxbS786WmsesaAWPnpoY6M8aija+ALwNNuWWmyMg
9SVDV76xJzM36Uq7Kg3QJYTlY04WmPIdJHkCtXWf9g==
-----END CERTIFICATE-----)";

  class ConfigHttpTest: public testing::Test {
  protected:
    std::unique_ptr<SimpleWeb::Server<SimpleWeb::HTTPS>> server;
    std::unique_ptr<SimpleWeb::Client<SimpleWeb::HTTPS>> client;
    std::thread server_thread;
    unsigned short port = 0;

    std::string saved_username;
    std::string saved_password;
    std::string saved_salt;
    std::string saved_credentials_file;
    net::net_e saved_origin = net::PC;
    std::filesystem::path test_dir;
    std::filesystem::path cert_file;
    std::filesystem::path key_file;

    void SetUp() override {
      saved_username = config::sunshine.username;
      saved_password = config::sunshine.password;
      saved_salt = config::sunshine.salt;
      saved_credentials_file = config::sunshine.credentials_file;
      saved_origin = http::origin_web_ui_allowed;

      config::sunshine.username = "testuser";
      config::sunshine.salt = "testsalt";
      config::sunshine.password = util::hex(crypto::hash("testpass" + config::sunshine.salt)).to_string();
      http::origin_web_ui_allowed = net::PC;

      test_dir = std::filesystem::temp_directory_path() / "lumen_test_confighttp";
      std::filesystem::create_directories(test_dir);
      config::sunshine.credentials_file = (test_dir / "sunshine_state.json").string();
      confighttp::clear_web_sessions();
      confighttp::reset_login_rate_limits();

      cert_file = test_dir / "test_cert.pem";
      key_file = test_dir / "test_key.pem";
      {
        std::ofstream cert_out(cert_file);
        cert_out << TEST_PUBLIC_CERT;
      }
      {
        std::ofstream key_out(key_file);
        key_out << TEST_PRIVATE_KEY;
      }

      server = std::make_unique<SimpleWeb::Server<SimpleWeb::HTTPS>>(cert_file.string(), key_file.string());
      server->config.port = 0;
      server->config.reuse_address = true;
      server->config.timeout_request = 5;
      server->config.timeout_content = 30;
      server->config.max_request_streambuf_size = web_files::MAX_CHUNK_SIZE + 64 * 1024;
      server->resource["^/login/?$"]["GET"] = confighttp::getLoginPage;
      server->resource["^/api/login$"]["POST"] = confighttp::postLogin;
      server->resource["^/api/logout$"]["POST"] = confighttp::postLogout;
      server->resource["^/api/password$"]["POST"] = confighttp::savePassword;
      server->resource["^/play/$"]["GET"] = confighttp::redirectPlayTrailingSlash;
      server->resource["^/api/apps$"]["POST"] = confighttp::saveApp;
      server->resource["^/api/config$"]["GET"] = confighttp::getConfig;
      server->resource["^/api/config$"]["POST"] = confighttp::saveConfig;
      server->resource["^/api/configLocale$"]["GET"] = confighttp::getLocale;
      server->resource["^/api/pin$"]["POST"] = confighttp::savePin;
      server->resource["^/api/webrtc/config$"]["GET"] = confighttp::getWebRtcConfig;
      server->resource["^/api/webrtc/clipboard/blob/([A-Za-z0-9_\\-]{1,128})$"]["GET"] = confighttp::getWebRtcClipboardBlob;
      server->resource["^/api/webrtc/clipboard/file-transfer/([0-9a-f]{64})/([0-9]{1,6})$"]["GET"] = confighttp::getWebRtcClipboardFileDownload;
      server->resource["^/api/webrtc/clipboard/file-transfer/([0-9a-f]{64})$"]["GET"] = confighttp::getWebRtcClipboardFileDownload;
      server->resource["^/assets\\/.+$"]["GET"] = confighttp::getNodeModules;
      server->resource["^/api/files/config$"]["POST"] = confighttp::setFileTransferConfig;
      server->resource["^/api/files/list$"]["GET"] = confighttp::listFiles;
      server->resource["^/api/files/download$"]["GET"] = confighttp::downloadFile;
      server->resource["^/api/files/upload/init$"]["POST"] = confighttp::initFileUpload;
      server->resource["^/api/files/upload/chunk$"]["POST"] = confighttp::uploadFileChunk;
      server->resource["^/api/files/upload/finish$"]["POST"] = confighttp::finishFileUpload;
      server->resource["^/api/files/upload/abort$"]["POST"] = confighttp::abortFileUpload;

      server_thread = std::thread([this]() {
        server->start([this](const unsigned short assigned_port) {
          port = assigned_port;
        });
      });

      for (int i = 0; i < 100 && port == 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
      ASSERT_NE(port, 0) << "Server failed to start";

      client = std::make_unique<SimpleWeb::Client<SimpleWeb::HTTPS>>(std::format("localhost:{}", port), false);
      client->config.timeout = 5;
    }

    void TearDown() override {
      if (server) {
        server->stop();
      }
      if (server_thread.joinable()) {
        server_thread.join();
      }
      confighttp::clear_web_sessions();
      confighttp::reset_login_rate_limits();
      config::sunshine.username = saved_username;
      config::sunshine.password = saved_password;
      config::sunshine.salt = saved_salt;
      config::sunshine.credentials_file = saved_credentials_file;
      http::origin_web_ui_allowed = saved_origin;

      std::error_code ec;
      std::filesystem::remove_all(test_dir, ec);
    }

    static std::string create_auth_header(const std::string &username, const std::string &password) {
      return "Basic " + SimpleWeb::Crypto::Base64::encode(username + ":" + password);
    }

    SimpleWeb::CaseInsensitiveMultimap authenticated_json_headers() {
      SimpleWeb::CaseInsensitiveMultimap headers;
      headers.emplace("Authorization", create_auth_header("testuser", "testpass"));
      headers.emplace("Content-Type", "application/json");
      return headers;
    }

    class ScopedSaveAppAppsFile {
    public:
      explicit ScopedSaveAppAppsFile(std::string_view subdir):
          test_dir(std::filesystem::temp_directory_path() / "lumen_test_confighttp_apps" / subdir) {
        std::filesystem::create_directories(test_dir);
        config::stream.file_apps = (test_dir / "apps.json").string();
      }

      ScopedSaveAppAppsFile(const ScopedSaveAppAppsFile &) = delete;
      ScopedSaveAppAppsFile &operator=(const ScopedSaveAppAppsFile &) = delete;

      ~ScopedSaveAppAppsFile() noexcept {
        try {
          config::stream.file_apps = previous_file_apps;
          proc::proc = std::move(previous_proc);
          std::error_code ec;
          std::filesystem::remove_all(test_dir, ec);
        } catch (...) {
          ADD_FAILURE() << "Failed to restore apps.json path or process manager state";
        }
      }

      std::filesystem::path test_dir;
      std::string previous_file_apps {config::stream.file_apps};
      proc::proc_t previous_proc {std::move(proc::proc)};
    };
  };
}  // namespace

TEST_F(ConfigHttpTest, SaveAppNormalizesOptionalImagePath) {
  using json = nlohmann::json;
  ScopedSaveAppAppsFile apps_file("save_app_image_path");
  const auto headers = authenticated_json_headers();

  const std::array<std::pair<json, std::string>, 7> cases {{
    {json::object(), ""},
    {json {{"image-path", nullptr}}, ""},
    {json {{"image-path", 42}}, ""},
    {json {{"image-path", ""}}, ""},
    {json {{"image-path", " \t "}}, ""},
    {json {{"image-path", "  /covers/cover.png  "}}, "/covers/cover.png"},
    {json {{"image-path", "/covers/cover.png"}}, "/covers/cover.png"},
  }};

  for (const auto &[fields, expected_path] : cases) {
    for (const int index : {-1, 0}) {
      SCOPED_TRACE(fields.dump() + " index=" + std::to_string(index));
      json initial {{"env", json::object()}, {"apps", json::array()}};
      if (index == 0) {
        initial["apps"].push_back({{"name", "Before"}, {"image-path", "old.png"}});
      }
      {
        std::ofstream file(config::stream.file_apps);
        file << initial.dump();
      }

      json input = fields;
      input["name"] = "Image test";
      input["index"] = index;
      const auto response = client->request("POST", "/api/apps", input.dump(), headers);
      ASSERT_EQ(response->status_code, "200 OK");
      EXPECT_TRUE(json::parse(response->content.string()).at("status").get<bool>());

      std::ifstream file(config::stream.file_apps);
      const auto saved = json::parse(file);
      json expected {{"name", "Image test"}};
      if (!expected_path.empty()) {
        expected["image-path"] = expected_path;
      }
      EXPECT_EQ(saved.at("apps"), json::array({expected}));
      EXPECT_EQ(saved.at("env"), initial.at("env"));
    }
  }
}

TEST_F(ConfigHttpTest, SaveAppOmitsNullOptionalFieldsAndPreservesConfiguredValues) {
  using json = nlohmann::json;
  ScopedSaveAppAppsFile apps_file("save_app_optional_fields");
  {
    std::ofstream file(config::stream.file_apps);
    file << json {{"env", json::object()}, {"apps", json::array()}}.dump();
  }
  const auto headers = authenticated_json_headers();

  json null_fields {
    {"name", "Null optional"},
    {"index", -1},
    {"prep-cmd", nullptr},
    {"detached", nullptr},
    {"exclude-global-prep-cmd", nullptr},
    {"elevated", nullptr},
    {"auto-detach", nullptr},
    {"wait-all", nullptr},
    {"exit-timeout", nullptr},
    {"cmd", nullptr},
    {"output", nullptr},
    {"working-dir", nullptr},
    {"image-path", nullptr},
  };
  auto null_response = client->request("POST", "/api/apps", null_fields.dump(), headers);
  ASSERT_EQ(null_response->status_code, "200 OK");
  {
    std::ifstream file(config::stream.file_apps);
    const auto saved = json::parse(file);
    ASSERT_EQ(saved.at("apps").size(), 1U);
    EXPECT_EQ(saved.at("apps").at(0), (json {{"name", "Null optional"}}));
  }

  json configured {
    {"name", "Configured"},
    {"index", -1},
    {"prep-cmd", json::array({json {{"do", "prepare"}, {"undo", "restore"}, {"elevated", false}}})},
    {"detached", json::array({"background"})},
    {"exclude-global-prep-cmd", false},
    {"elevated", false},
    {"auto-detach", false},
    {"wait-all", false},
    {"exit-timeout", 0},
    {"cmd", "launch --argument"},
    {"output", "/logs/app.log"},
    {"working-dir", "/apps"},
    {"image-path", "/covers/cover.png"},
  };
  auto configured_response = client->request("POST", "/api/apps", configured.dump(), headers);
  ASSERT_EQ(configured_response->status_code, "200 OK");
  {
    std::ifstream file(config::stream.file_apps);
    const auto saved = json::parse(file);
    ASSERT_EQ(saved.at("apps").size(), 2U);
    json expected = configured;
    expected.erase("index");
    EXPECT_EQ(saved.at("apps").at(0), expected);
  }

  json nested_null_prep {
    {"name", "Prep null members"},
    {"index", -1},
    {"prep-cmd", json::array({json {{"do", "prepare"}, {"undo", nullptr}, {"elevated", nullptr}}})},
  };
  auto nested_response = client->request("POST", "/api/apps", nested_null_prep.dump(), headers);
  ASSERT_EQ(nested_response->status_code, "200 OK");
  {
    std::ifstream file(config::stream.file_apps);
    const auto saved = json::parse(file);
    ASSERT_EQ(saved.at("apps").size(), 3U);
    const auto &app = saved.at("apps").at(2);
    ASSERT_TRUE(app.contains("prep-cmd"));
    ASSERT_EQ(app.at("prep-cmd").size(), 1U);
    EXPECT_EQ(app.at("prep-cmd").at(0), (json {{"do", "prepare"}}));
    EXPECT_FALSE(app.at("prep-cmd").at(0).contains("undo"));
    EXPECT_FALSE(app.at("prep-cmd").at(0).contains("elevated"));
  }
}

TEST_F(ConfigHttpTest, AuthPrecedesContentTypeAndHandlesMalformedAuthorizationHeader) {
  // Unauthenticated POST with wrong/missing Content-Type must return 401 (not 400).
  {
    const auto resp = client->request("POST", "/api/config", "{}");
    EXPECT_EQ(resp->status_code, "401 Unauthorized");
  }
  {
    const auto resp = client->request("POST", "/api/files/upload/init", "{}");
    EXPECT_EQ(resp->status_code, "401 Unauthorized");
  }
  // /play/ trailing slash redirect requires authentication.
  {
    const auto resp = client->request("GET", "/play/");
    EXPECT_EQ(resp->status_code, "401 Unauthorized");
  }
  // Short / non-Basic Authorization headers must safely return 401 without throwing.
  {
    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Authorization", "x");
    const auto resp = client->request("GET", "/api/files/list", "", headers);
    EXPECT_EQ(resp->status_code, "401 Unauthorized");
  }
  {
    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Authorization", "Bearer invalidtoken");
    const auto resp = client->request("GET", "/api/files/list", "", headers);
    EXPECT_EQ(resp->status_code, "401 Unauthorized");
  }
}

TEST_F(ConfigHttpTest, FileTransferEndpointsEnforceSameOriginAndRejectDuplicateHeaders) {
  const std::string same_origin = std::format("https://localhost:{}", port);

  // Cross-origin Origin rejected on GET /api/files/list and GET /api/files/download
  {
    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Authorization", create_auth_header("testuser", "testpass"));
    headers.emplace("Origin", "https://evil.example:47990");
    const auto resp = client->request("GET", "/api/files/list", "", headers);
    EXPECT_EQ(resp->status_code, "403 Forbidden");
  }
  {
    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Authorization", create_auth_header("testuser", "testpass"));
    headers.emplace("Sec-Fetch-Site", "cross-site");
    const auto resp = client->request("GET", "/api/files/download?path=Downloads/any.txt", "", headers);
    EXPECT_EQ(resp->status_code, "403 Forbidden");
  }
  // Duplicate Origin or Sec-Fetch-Site headers rejected
  {
    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Authorization", create_auth_header("testuser", "testpass"));
    headers.emplace("Origin", same_origin);
    headers.emplace("Origin", "https://evil.example:47990");
    const auto resp = client->request("GET", "/api/files/list", "", headers);
    EXPECT_EQ(resp->status_code, "403 Forbidden");
  }
  {
    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Authorization", create_auth_header("testuser", "testpass"));
    headers.emplace("Sec-Fetch-Site", "same-origin");
    headers.emplace("Sec-Fetch-Site", "cross-site");
    const auto resp = client->request("GET", "/api/files/list", "", headers);
    EXPECT_EQ(resp->status_code, "403 Forbidden");
  }
  // Cross-origin POST /api/files/config rejected
  {
    auto headers = authenticated_json_headers();
    headers.emplace("Origin", "https://evil.example");
    const auto resp = client->request("POST", "/api/files/config", R"({"defaultDir":""})", headers);
    EXPECT_EQ(resp->status_code, "403 Forbidden");
  }
}

TEST_F(ConfigHttpTest, ConfigMasksTurnSecretsPreservesOnSentinelAndRejectsInjection) {
  using json = nlohmann::json;

  const std::string saved_config_file = config::sunshine.config_file;
  const std::string saved_ft_dir = config::stream.web_file_transfer_dir;
  const auto tmp_conf = test_dir / "sunshine_mask_test.conf";
  config::sunshine.config_file = tmp_conf.string();
  config::stream.web_file_transfer_dir.clear();
  auto restore_cfg = util::fail_guard([&]() {
    config::sunshine.config_file = saved_config_file;
    config::stream.web_file_transfer_dir = saved_ft_dir;
  });

  const auto headers = authenticated_json_headers();

  // Save secrets via POST /api/config
  {
    json payload {
      {"sunshine_name", "MyLumen"},
      {"webrtc_turn_secret", "top-secret-hmac"},
      {"webrtc_turn_password", "static-turn-pw"},
    };
    const auto resp = client->request("POST", "/api/config", payload.dump(), headers);
    ASSERT_EQ(resp->status_code, "200 OK");
  }

  // GET /api/config must mask both secrets
  {
    SimpleWeb::CaseInsensitiveMultimap auth_only;
    auth_only.emplace("Authorization", create_auth_header("testuser", "testpass"));
    const auto resp = client->request("GET", "/api/config", "", auth_only);
    ASSERT_EQ(resp->status_code, "200 OK");
    const auto body = json::parse(resp->content.string());
    EXPECT_EQ(body.at("sunshine_name").get<std::string>(), "MyLumen");
    EXPECT_EQ(body.at("webrtc_turn_secret").get<std::string>(), "********");
    EXPECT_EQ(body.at("webrtc_turn_password").get<std::string>(), "********");
  }

  // Re-posting masked sentinel must preserve the real secrets on disk
  {
    json payload {
      {"sunshine_name", "MyLumen2"},
      {"webrtc_turn_secret", "********"},
      {"webrtc_turn_password", "********"},
    };
    const auto resp = client->request("POST", "/api/config", payload.dump(), headers);
    ASSERT_EQ(resp->status_code, "200 OK");

    std::ifstream ifs(tmp_conf);
    const std::string raw((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    const auto parsed = config::parse_config(raw);
    EXPECT_EQ(parsed.at("sunshine_name"), "MyLumen2");
    EXPECT_EQ(parsed.at("webrtc_turn_secret"), "top-secret-hmac");
    EXPECT_EQ(parsed.at("webrtc_turn_password"), "static-turn-pw");
  }

  // Omitting secret clears it
  {
    json payload {
      {"sunshine_name", "MyLumen3"},
    };
    const auto resp = client->request("POST", "/api/config", payload.dump(), headers);
    ASSERT_EQ(resp->status_code, "200 OK");

    std::ifstream ifs(tmp_conf);
    const std::string raw((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    const auto parsed = config::parse_config(raw);
    EXPECT_EQ(parsed.find("webrtc_turn_secret"), parsed.end());
    EXPECT_EQ(parsed.find("webrtc_turn_password"), parsed.end());
  }

  // Reject newline & comment line injection without modifying config file
  {
    json bad_nl {{"sunshine_name", "Good\norigin_web_ui_allowed = wan"}};
    const auto resp = client->request("POST", "/api/config", bad_nl.dump(), headers);
    EXPECT_EQ(resp->status_code, "400 Bad Request");
  }
  {
    json bad_hash {{"sunshine_name", "Good #injected"}};
    const auto resp = client->request("POST", "/api/config", bad_hash.dump(), headers);
    EXPECT_EQ(resp->status_code, "400 Bad Request");
  }
  // Reject invalid web_file_transfer_dir before writing to sunshine.conf
  {
    json bad_dir {{"sunshine_name", "ShouldNotSave"}, {"web_file_transfer_dir", "~/.ssh"}};
    const auto resp = client->request("POST", "/api/config", bad_dir.dump(), headers);
    EXPECT_EQ(resp->status_code, "400 Bad Request");

    std::ifstream ifs(tmp_conf);
    const std::string raw((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    const auto parsed = config::parse_config(raw);
    EXPECT_EQ(parsed.at("sunshine_name"), "MyLumen3");
    EXPECT_EQ(parsed.find("web_file_transfer_dir"), parsed.end());
  }
}

TEST_F(ConfigHttpTest, FileTransferHttpUploadOffsetValidationDownloadAndConfigInjection) {
  using json = nlohmann::json;

  const std::string same_origin = std::format("https://localhost:{}", port);
  const auto &ft_root = web_files::default_service().root_dir();
  const auto subdir_rel = std::format("Downloads/lumen_confighttp_test_{}", port);
  const auto subdir_full = ft_root / subdir_rel;
  std::filesystem::create_directories(subdir_full);

  const std::string saved_config_file = config::sunshine.config_file;
  const std::string saved_ft_dir = config::stream.web_file_transfer_dir;
  const auto tmp_conf = test_dir / "sunshine_ft_test.conf";
  config::sunshine.config_file = tmp_conf.string();

  auto cleanup_guard = util::fail_guard([&]() {
    config::sunshine.config_file = saved_config_file;
    config::stream.web_file_transfer_dir = saved_ft_dir;
    std::error_code ec;
    std::filesystem::remove_all(subdir_full, ec);
  });

  auto json_headers = authenticated_json_headers();
  json_headers.emplace("Origin", same_origin);
  json_headers.emplace("Sec-Fetch-Site", "same-origin");

  // Reject newline injection in POST /api/files/config
  {
    json bad_req {{"defaultDir", subdir_rel + "\norigin_web_ui_allowed = wan"}};
    const auto resp = client->request("POST", "/api/files/config", bad_req.dump(), json_headers);
    EXPECT_EQ(resp->status_code, "400 Bad Request");
  }

  // Upload init -> reject negative offset -> upload chunk -> finish -> download via HTTP
  const std::string payload = "Hello secure streaming download!";
  std::string upload_id;
  {
    json init_req {
      {"dir", subdir_rel},
      {"filename", "report.txt"},
      {"size", payload.size()},
    };
    const auto resp = client->request("POST", "/api/files/upload/init", init_req.dump(), json_headers);
    ASSERT_EQ(resp->status_code, "200 OK");
    upload_id = json::parse(resp->content.string()).at("uploadId").get<std::string>();
    ASSERT_FALSE(upload_id.empty());
  }

  SimpleWeb::CaseInsensitiveMultimap bin_headers;
  bin_headers.emplace("Authorization", create_auth_header("testuser", "testpass"));
  bin_headers.emplace("Content-Type", "application/octet-stream");
  bin_headers.emplace("Origin", same_origin);
  bin_headers.emplace("Sec-Fetch-Site", "same-origin");

  // Negative offset must return 400 (must not wrap around in stoull)
  {
    const auto resp = client->request(
      "POST",
      std::format("/api/files/upload/chunk?uploadId={}&offset=-1", upload_id),
      "x",
      bin_headers
    );
    EXPECT_EQ(resp->status_code, "400 Bad Request");
  }

  // Valid chunk write
  {
    const auto resp = client->request(
      "POST",
      std::format("/api/files/upload/chunk?uploadId={}&offset=0", upload_id),
      payload,
      bin_headers
    );
    ASSERT_EQ(resp->status_code, "200 OK");
  }

  // Finish upload
  std::string uploaded_rel;
  {
    json fin_req {{"uploadId", upload_id}};
    const auto resp = client->request("POST", "/api/files/upload/finish", fin_req.dump(), json_headers);
    ASSERT_EQ(resp->status_code, "200 OK");
    const auto body = json::parse(resp->content.string());
    uploaded_rel = body.at("relPath").get<std::string>();
  }

  // Download file via fd-backed streaming endpoint
  {
    SimpleWeb::CaseInsensitiveMultimap dl_headers;
    dl_headers.emplace("Authorization", create_auth_header("testuser", "testpass"));
    dl_headers.emplace("Origin", same_origin);
    dl_headers.emplace("Sec-Fetch-Site", "same-origin");
    const auto resp = client->request(
      "GET",
      "/api/files/download?path=" + SimpleWeb::Percent::encode(uploaded_rel),
      "",
      dl_headers
    );
    ASSERT_EQ(resp->status_code, "200 OK");
    EXPECT_EQ(resp->content.string(), payload);
    auto nosniff = resp->header.find("X-Content-Type-Options");
    ASSERT_NE(nosniff, resp->header.end());
    EXPECT_EQ(nosniff->second, "nosniff");
    auto cd = resp->header.find("Content-Disposition");
    ASSERT_NE(cd, resp->header.end());
    EXPECT_NE(cd->second.find("attachment;"), std::string::npos);
  }
}

TEST_F(ConfigHttpTest, SaveConfigHotUpdatesMaxBitrateForTrimmedOverflowAndFloatValues) {
  using nlohmann::json;
  const std::string saved_config_file = config::sunshine.config_file;
  const int saved_max_bitrate = config::host_max_bitrate_kbps();
  const auto tmp_conf = test_dir / "max_bitrate_hot.conf";
  config::sunshine.config_file = tmp_conf.string();
  config::set_host_max_bitrate_kbps(0);

  auto cleanup_guard = util::fail_guard([&]() {
    config::sunshine.config_file = saved_config_file;
    config::set_host_max_bitrate_kbps(saved_max_bitrate);
  });

  const std::string same_origin = std::format("https://localhost:{}", port);
  auto headers = authenticated_json_headers();
  headers.emplace("Origin", same_origin);
  headers.emplace("Sec-Fetch-Site", "same-origin");

  // Trimmed numeric string updates host_max_bitrate_kbps.
  {
    const auto resp = client->request("POST", "/api/config", json {{"max_bitrate", " 50000 "}}.dump(), headers);
    ASSERT_EQ(resp->status_code, "200 OK");
    EXPECT_EQ(config::host_max_bitrate_kbps(), 50000);
  }

  // Integer-valued JSON float updates host_max_bitrate_kbps.
  {
    const auto resp = client->request("POST", "/api/config", json {{"max_bitrate", 60000.0}}.dump(), headers);
    ASSERT_EQ(resp->status_code, "200 OK");
    EXPECT_EQ(config::host_max_bitrate_kbps(), 60000);
  }

  // Overflowing positive numeric string clamps to INT_MAX instead of dropping to 0.
  {
    const auto resp = client->request("POST", "/api/config", json {{"max_bitrate", "99999999999999999999999"}}.dump(), headers);
    ASSERT_EQ(resp->status_code, "200 OK");
    EXPECT_EQ(config::host_max_bitrate_kbps(), std::numeric_limits<int>::max());
  }

  // Zero resets ceiling to 0 (unlimited).
  {
    const auto resp = client->request("POST", "/api/config", json {{"max_bitrate", 0}}.dump(), headers);
    ASSERT_EQ(resp->status_code, "200 OK");
    EXPECT_EQ(config::host_max_bitrate_kbps(), 0);
  }
}

namespace {
  std::string extract_session_cookie_value(const SimpleWeb::CaseInsensitiveMultimap &headers) {
    const auto it = headers.find("set-cookie");
    if (it == headers.end()) {
      return {};
    }
    constexpr std::string_view prefix = "lumen_session=";
    const auto pos = it->second.find(prefix);
    if (pos == std::string::npos) {
      return {};
    }
    const auto start = pos + prefix.size();
    const auto end = it->second.find(';', start);
    return it->second.substr(start, end == std::string::npos ? std::string::npos : end - start);
  }
}  // namespace

TEST_F(ConfigHttpTest, SessionLoginPersistsAcrossReloadAndSupportsLogout) {
  using nlohmann::json;
  const std::string same_origin = std::format("https://localhost:{}", port);

  // Browser navigation to protected page redirects to /login?next=... without Basic challenge.
  {
    SimpleWeb::CaseInsensitiveMultimap headers {
      {"Accept", "text/html,application/xhtml+xml"},
      {"Sec-Fetch-Mode", "navigate"},
    };
    const auto resp = client->request("GET", "/play/", "", headers);
    EXPECT_EQ(resp->status_code, "307 Temporary Redirect");
    const auto loc = resp->header.find("location");
    ASSERT_NE(loc, resp->header.end());
    EXPECT_EQ(loc->second, "/login?next=/play/");
    EXPECT_EQ(resp->header.find("www-authenticate"), resp->header.end());
  }

  // Browser fetch to API gets 401 without WWW-Authenticate header so the browser never pops a Basic dialog.
  {
    SimpleWeb::CaseInsensitiveMultimap headers {
      {"Sec-Fetch-Mode", "cors"},
      {"Origin", same_origin},
    };
    const auto resp = client->request("GET", "/api/config", "", headers);
    EXPECT_EQ(resp->status_code, "401 Unauthorized");
    EXPECT_EQ(resp->header.find("www-authenticate"), resp->header.end());
  }

  // Invalid credentials rejected with 401 and no WWW-Authenticate header.
  {
    SimpleWeb::CaseInsensitiveMultimap headers {
      {"Content-Type", "application/json"},
      {"Origin", same_origin},
      {"Sec-Fetch-Site", "same-origin"},
    };
    const auto resp = client->request(
      "POST",
      "/api/login",
      json {{"username", "testuser"}, {"password", "wrongpass"}, {"rememberMe", true}}.dump(),
      headers
    );
    EXPECT_EQ(resp->status_code, "401 Unauthorized");
    EXPECT_EQ(resp->header.find("www-authenticate"), resp->header.end());
  }

  // Valid login issues a persistent HttpOnly Secure SameSite=Lax cookie.
  std::string session_token;
  {
    SimpleWeb::CaseInsensitiveMultimap headers {
      {"Content-Type", "application/json"},
      {"Origin", same_origin},
      {"Sec-Fetch-Site", "same-origin"},
    };
    const auto resp = client->request(
      "POST",
      "/api/login",
      json {{"username", "testuser"}, {"password", "testpass"}, {"rememberMe", true}}.dump(),
      headers
    );
    ASSERT_EQ(resp->status_code, "200 OK");
    const auto set_cookie = resp->header.find("set-cookie");
    ASSERT_NE(set_cookie, resp->header.end());
    EXPECT_NE(set_cookie->second.find("HttpOnly"), std::string::npos);
    EXPECT_NE(set_cookie->second.find("Secure"), std::string::npos);
    EXPECT_NE(set_cookie->second.find("SameSite=Lax"), std::string::npos);
    EXPECT_NE(set_cookie->second.find("Max-Age=2592000"), std::string::npos);
    session_token = extract_session_cookie_value(resp->header);
    ASSERT_EQ(session_token.size(), 64U);
  }

  // Session store file must exist and store only hashed tokens, never the raw cookie token.
  {
    const auto store_path = confighttp::session_store_path();
    ASSERT_TRUE(std::filesystem::exists(store_path));
    std::ifstream in(store_path);
    const std::string raw_file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_EQ(raw_file.find(session_token), std::string::npos);
  }

  // Authenticated cookie works on API and /login redirects safely without open redirects.
  {
    SimpleWeb::CaseInsensitiveMultimap headers {
      {"Cookie", "lumen_session=" + session_token},
    };
    const auto api_resp = client->request("GET", "/api/config", "", headers);
    EXPECT_EQ(api_resp->status_code, "200 OK");

    const auto login_next = client->request("GET", "/login?next=/play", "", headers);
    EXPECT_EQ(login_next->status_code, "307 Temporary Redirect");
    const auto loc = login_next->header.find("location");
    ASSERT_NE(loc, login_next->header.end());
    EXPECT_EQ(loc->second, "/play");

    const auto login_evil = client->request("GET", "/login?next=//evil.example/phish", "", headers);
    EXPECT_EQ(login_evil->status_code, "307 Temporary Redirect");
    const auto evil_loc = login_evil->header.find("location");
    ASSERT_NE(evil_loc, login_evil->header.end());
    EXPECT_EQ(evil_loc->second, "/");
  }

  // Simulating a server restart reloads persisted sessions from disk and keeps the cookie valid.
  confighttp::reload_web_sessions();
  {
    SimpleWeb::CaseInsensitiveMultimap headers {
      {"Cookie", "lumen_session=" + session_token},
    };
    const auto api_resp = client->request("GET", "/api/config", "", headers);
    EXPECT_EQ(api_resp->status_code, "200 OK");
  }

  // Logout revokes the session server-side and clears the cookie.
  {
    SimpleWeb::CaseInsensitiveMultimap headers {
      {"Cookie", "lumen_session=" + session_token},
      {"Origin", same_origin},
      {"Sec-Fetch-Site", "same-origin"},
    };
    const auto logout_resp = client->request("POST", "/api/logout", "", headers);
    ASSERT_EQ(logout_resp->status_code, "200 OK");
    const auto set_cookie = logout_resp->header.find("set-cookie");
    ASSERT_NE(set_cookie, logout_resp->header.end());
    EXPECT_NE(set_cookie->second.find("Max-Age=0"), std::string::npos);
  }

  // Reusing the revoked cookie is rejected.
  {
    SimpleWeb::CaseInsensitiveMultimap headers {
      {"Cookie", "lumen_session=" + session_token},
    };
    const auto api_resp = client->request("GET", "/api/config", "", headers);
    EXPECT_EQ(api_resp->status_code, "401 Unauthorized");
  }
}

TEST_F(ConfigHttpTest, PasswordChangeInvalidatesSessionsAndWriteEndpointsEnforceCsrf) {
  using nlohmann::json;
  const std::string same_origin = std::format("https://localhost:{}", port);

  // Obtain a session cookie.
  std::string session_token;
  {
    SimpleWeb::CaseInsensitiveMultimap headers {
      {"Content-Type", "application/json"},
      {"Origin", same_origin},
      {"Sec-Fetch-Site", "same-origin"},
    };
    const auto resp = client->request(
      "POST",
      "/api/login",
      json {{"username", "testuser"}, {"password", "testpass"}, {"rememberMe", true}}.dump(),
      headers
    );
    ASSERT_EQ(resp->status_code, "200 OK");
    session_token = extract_session_cookie_value(resp->header);
    ASSERT_EQ(session_token.size(), 64U);
  }

  // Cross-origin POST using a valid session cookie must be rejected by CSRF same-origin protection.
  {
    SimpleWeb::CaseInsensitiveMultimap headers {
      {"Content-Type", "application/json"},
      {"Cookie", "lumen_session=" + session_token},
      {"Origin", "https://evil.example:47990"},
    };
    const auto resp = client->request("POST", "/api/config", json {{"max_bitrate", "0"}}.dump(), headers);
    EXPECT_EQ(resp->status_code, "403 Forbidden");
  }

  // Changing password clears all active sessions.
  {
    SimpleWeb::CaseInsensitiveMultimap headers {
      {"Content-Type", "application/json"},
      {"Cookie", "lumen_session=" + session_token},
      {"Origin", same_origin},
      {"Sec-Fetch-Site", "same-origin"},
    };
    const auto resp = client->request(
      "POST",
      "/api/password",
      json {
        {"currentUsername", "testuser"},
        {"currentPassword", "testpass"},
        {"newUsername", "testuser"},
        {"newPassword", "newpass123"},
        {"confirmNewPassword", "newpass123"},
      }
        .dump(),
      headers
    );
    ASSERT_EQ(resp->status_code, "200 OK");
    const auto set_cookie = resp->header.find("set-cookie");
    ASSERT_NE(set_cookie, resp->header.end());
    EXPECT_NE(set_cookie->second.find("Max-Age=0"), std::string::npos);
  }

  // Old session cookie is no longer valid after password rotation.
  {
    SimpleWeb::CaseInsensitiveMultimap headers {
      {"Cookie", "lumen_session=" + session_token},
    };
    const auto resp = client->request("GET", "/api/config", "", headers);
    EXPECT_EQ(resp->status_code, "401 Unauthorized");
  }

  // Logging in with the new password succeeds.
  {
    SimpleWeb::CaseInsensitiveMultimap headers {
      {"Content-Type", "application/json"},
      {"Origin", same_origin},
      {"Sec-Fetch-Site", "same-origin"},
    };
    const auto resp = client->request(
      "POST",
      "/api/login",
      json {{"username", "testuser"}, {"password", "newpass123"}, {"rememberMe", false}}.dump(),
      headers
    );
    ASSERT_EQ(resp->status_code, "200 OK");
    const auto set_cookie = resp->header.find("set-cookie");
    ASSERT_NE(set_cookie, resp->header.end());
    EXPECT_EQ(set_cookie->second.find("Max-Age="), std::string::npos);
    const std::string new_token = extract_session_cookie_value(resp->header);
    ASSERT_EQ(new_token.size(), 64U);

    SimpleWeb::CaseInsensitiveMultimap auth_headers {{"Cookie", "lumen_session=" + new_token}};
    const auto api_resp = client->request("GET", "/api/config", "", auth_headers);
    EXPECT_EQ(api_resp->status_code, "200 OK");
  }
}

TEST_F(ConfigHttpTest, WebRtcConfigReturnsPlatformCapabilitiesAndIntegerAppIds) {
  using json = nlohmann::json;

  SimpleWeb::CaseInsensitiveMultimap headers;
  headers.emplace("Authorization", create_auth_header("testuser", "testpass"));
  headers.emplace("Sec-Fetch-Site", "same-origin");

  const auto resp = client->request("GET", "/api/webrtc/config", "", headers);
  ASSERT_EQ(resp->status_code, "200 OK");
  const auto body = json::parse(resp->content.string());

  EXPECT_TRUE(body.at("status").get<bool>());
  EXPECT_EQ(body.at("platform").get<std::string>(), "macos");

  ASSERT_TRUE(body.contains("apps") && body.at("apps").is_array());
  for (const auto &app : body.at("apps")) {
    ASSERT_TRUE(app.is_object());
    EXPECT_TRUE(app.contains("name") && app.at("name").is_string());
    EXPECT_TRUE(app.contains("index") && app.at("index").is_number_integer());
    if (app.contains("id")) {
      EXPECT_TRUE(app.at("id").is_number_integer());
    }
  }

  ASSERT_TRUE(body.contains("capabilities") && body.at("capabilities").is_object());
  const auto &caps = body.at("capabilities");
  EXPECT_TRUE(caps.at("hidpiScale").get<bool>());
  EXPECT_TRUE(caps.at("localCursor").get<bool>());
  EXPECT_TRUE(caps.at("adaptiveResolution").get<bool>());
  EXPECT_FALSE(caps.at("virtualDisplay").get<bool>());
  EXPECT_TRUE(caps.at("fileTransfer").get<bool>());
  EXPECT_EQ(caps.at("mic").get<bool>(), body.at("micEnabled").get<bool>());
  EXPECT_EQ(caps.at("clipboard").get<bool>(), body.at("clipboardEnabled").get<bool>());
}

TEST_F(ConfigHttpTest, ClipboardBlobAndFileDownloadEnforceSameOriginAndSandboxHeaders) {
  const std::string same_origin = std::format("https://localhost:{}", port);
  const bool saved_clipboard_sync = config::input.clipboard_sync;
  config::input.clipboard_sync = true;
  auto restore_cb = util::fail_guard([&]() {
    config::input.clipboard_sync = saved_clipboard_sync;
    clipboard_file_offer::clear();
  });

  // Store a valid clipboard blob
  const std::string text_payload = "hello clipboard blob";
  auto stored = clipboard::put_blob(
    clipboard::payload_t(text_payload.begin(), text_payload.end()),
    "text/plain; charset=utf-8"
  );
  ASSERT_TRUE(stored.ok);

  // Same-origin blob fetch succeeds with sandbox/attachment security headers
  {
    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Authorization", create_auth_header("testuser", "testpass"));
    headers.emplace("Origin", same_origin);
    headers.emplace("Sec-Fetch-Site", "same-origin");
    const auto resp = client->request("GET", "/api/webrtc/clipboard/blob/" + stored.id, "", headers);
    ASSERT_EQ(resp->status_code, "200 OK");
    EXPECT_EQ(resp->content.string(), text_payload);
    EXPECT_EQ(resp->header.find("Content-Disposition")->second, "attachment");
    EXPECT_EQ(
      resp->header.find("Content-Security-Policy")->second,
      "default-src 'none'; sandbox; frame-ancestors 'none';"
    );
    EXPECT_EQ(resp->header.find("X-Content-Type-Options")->second, "nosniff");
    EXPECT_EQ(resp->header.find("X-Frame-Options")->second, "DENY");
  }

  // Cross-origin blob fetch is rejected with 403
  {
    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Authorization", create_auth_header("testuser", "testpass"));
    headers.emplace("Origin", "https://evil.example");
    const auto resp = client->request("GET", "/api/webrtc/clipboard/blob/" + stored.id, "", headers);
    EXPECT_EQ(resp->status_code, "403 Forbidden");
  }

  // Register a clipboard file offer and verify headers + same-origin check
  const auto offer_file = test_dir / "offer_sample.txt";
  {
    std::ofstream ofs(offer_file, std::ios::binary);
    ofs << "clipboard-file-payload";
  }
  const auto reg = clipboard_file_offer::register_paths({offer_file.string()});
  ASSERT_TRUE(reg.offer.has_value());

  {
    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Authorization", create_auth_header("testuser", "testpass"));
    headers.emplace("Origin", same_origin);
    headers.emplace("Sec-Fetch-Site", "same-origin");
    const auto resp = client->request("GET", "/api/webrtc/clipboard/file-transfer/" + reg.offer->id, "", headers);
    ASSERT_EQ(resp->status_code, "200 OK");
    EXPECT_EQ(resp->content.string(), "clipboard-file-payload");
    EXPECT_EQ(resp->header.find("Content-Disposition")->second, "attachment");
    EXPECT_EQ(
      resp->header.find("Content-Security-Policy")->second,
      "default-src 'none'; sandbox; frame-ancestors 'none';"
    );
    EXPECT_EQ(resp->header.find("X-Content-Type-Options")->second, "nosniff");
    EXPECT_EQ(resp->header.find("X-Frame-Options")->second, "DENY");
  }

  {
    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Authorization", create_auth_header("testuser", "testpass"));
    headers.emplace("Origin", "https://evil.example");
    const auto resp = client->request("GET", "/api/webrtc/clipboard/file-transfer/" + reg.offer->id, "", headers);
    EXPECT_EQ(resp->status_code, "403 Forbidden");
  }
}

TEST_F(ConfigHttpTest, BasicAuthRateLimitsInvalidAttemptsAndResetsOnSuccess) {
  SimpleWeb::CaseInsensitiveMultimap bad_headers;
  bad_headers.emplace("Authorization", create_auth_header("testuser", "wrongpass"));

  SimpleWeb::CaseInsensitiveMultimap good_headers;
  good_headers.emplace("Authorization", create_auth_header("testuser", "testpass"));

  // A couple of failures followed by a valid request resets the counter.
  for (int i = 0; i < 3; ++i) {
    const auto resp = client->request("GET", "/api/config", "", bad_headers);
    EXPECT_EQ(resp->status_code, "401 Unauthorized");
  }
  {
    const auto resp = client->request("GET", "/api/config", "", good_headers);
    ASSERT_EQ(resp->status_code, "200 OK");
  }

  // Ten consecutive failed Basic Auth attempts lock out the IP with 429.
  for (int i = 0; i < 10; ++i) {
    const auto resp = client->request("GET", "/api/config", "", bad_headers);
    EXPECT_EQ(resp->status_code, "401 Unauthorized");
  }
  {
    const auto resp = client->request("GET", "/api/config", "", bad_headers);
    EXPECT_EQ(resp->status_code, "429 Too Many Requests");
  }
  {
    // Even valid credentials are rejected while locked out.
    const auto resp = client->request("GET", "/api/config", "", good_headers);
    EXPECT_EQ(resp->status_code, "429 Too Many Requests");
  }
}

TEST_F(ConfigHttpTest, SavePinReturns400AndDoesNotProceedWhenOutOfRange) {
  const auto headers = authenticated_json_headers();
  {
    const auto resp = client->request("POST", "/api/pin", R"({"pin":"10000","name":"TestClient"})", headers);
    EXPECT_EQ(resp->status_code, "400 Bad Request");
  }
  {
    const auto resp = client->request("POST", "/api/pin", R"({"pin":"-5","name":"TestClient"})", headers);
    EXPECT_EQ(resp->status_code, "400 Bad Request");
  }
}

TEST_F(ConfigHttpTest, ConfigMasksInlineTurnCredentialsAndPreservesOnSave) {
  using json = nlohmann::json;

  const std::string saved_config_file = config::sunshine.config_file;
  const std::string saved_ft_dir = config::stream.web_file_transfer_dir;
  const auto tmp_conf = test_dir / "sunshine_inline_turn_mask.conf";
  config::sunshine.config_file = tmp_conf.string();
  config::stream.web_file_transfer_dir.clear();
  auto restore_cfg = util::fail_guard([&]() {
    config::sunshine.config_file = saved_config_file;
    config::stream.web_file_transfer_dir = saved_ft_dir;
  });

  const std::string raw_ice =
    "stun:stun.example.com:3478, "
    "turn:alice:s3cr3t@turn.example.com:3478?transport=udp, "
    "turns://bob:p@ss:word@turn2.example.com:5349?transport=tcp";
  const std::string expected_masked =
    "stun:stun.example.com:3478, "
    "turn:alice:********@turn.example.com:3478?transport=udp, "
    "turns://bob:********@turn2.example.com:5349?transport=tcp";

  const auto headers = authenticated_json_headers();
  {
    json payload {{"webrtc_ice_servers", raw_ice}};
    const auto resp = client->request("POST", "/api/config", payload.dump(), headers);
    ASSERT_EQ(resp->status_code, "200 OK");
  }

  // GET /api/config masks inline TURN passwords while leaving STUN and hosts intact
  {
    SimpleWeb::CaseInsensitiveMultimap auth_only;
    auth_only.emplace("Authorization", create_auth_header("testuser", "testpass"));
    const auto resp = client->request("GET", "/api/config", "", auth_only);
    ASSERT_EQ(resp->status_code, "200 OK");
    const auto body = json::parse(resp->content.string());
    EXPECT_EQ(body.at("webrtc_ice_servers").get<std::string>(), expected_masked);
  }

  // Re-posting the masked value preserves original credentials on disk
  {
    json payload {{"webrtc_ice_servers", expected_masked}, {"sunshine_name", "KeepTurn"}};
    const auto resp = client->request("POST", "/api/config", payload.dump(), headers);
    ASSERT_EQ(resp->status_code, "200 OK");

    std::ifstream ifs(tmp_conf);
    const std::string raw((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    const auto parsed = config::parse_config(raw);
    EXPECT_EQ(parsed.at("webrtc_ice_servers"), raw_ice);
    EXPECT_EQ(parsed.at("sunshine_name"), "KeepTurn");
  }
}

TEST_F(ConfigHttpTest, NodeModulesHandlesNonRegularAndEmptyExtensionSafely) {
  // Missing extension or traversal under /assets/ must return 400 or 404 without crashing
  {
    const auto resp = client->request("GET", "/assets/../index.html");
    EXPECT_EQ(resp->status_code, "400 Bad Request");
  }
  {
    const auto resp = client->request("GET", "/assets/nonexistent_no_ext");
    EXPECT_EQ(resp->status_code, "404 Not Found");
  }
  {
    const auto resp = client->request("GET", "/api/configLocale");
    EXPECT_EQ(resp->status_code, "200 OK");
  }
}
