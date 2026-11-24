/**
 * @file tests/unit/test_nvhttp.cpp
 * @brief Test nvhttp pairing retry eviction, duplicate certificate replacement, and codec flags.
 */

// test includes
#include "../tests_common.h"

// standard includes
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <future>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

// lib includes
#include <Simple-Web-Server/client_http.hpp>
#include <Simple-Web-Server/server_http.hpp>

// local includes
#include <src/config.h>
#include <src/crypto.h>
#include <src/httpcommon.h>
#include <src/nvhttp.h>
#include <src/platform/common.h>
#include <src/utility.h>
#include <src/video.h>

using namespace std::literals;

namespace {
  const std::string TEST_SERVER_PRIVATE_KEY = R"(-----BEGIN PRIVATE KEY-----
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

  const std::string TEST_SERVER_PUBLIC_CERT = R"(-----BEGIN CERTIFICATE-----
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

  std::string to_crlf_pem(std::string pem) {
    std::string out;
    out.reserve(pem.size() + 32);
    for (const char ch : pem) {
      if (ch == '\n') {
        out.push_back('\r');
      }
      out.push_back(ch);
    }
    return out;
  }

  class PairingRetryHttpTest: public testing::Test {
  protected:
    std::unique_ptr<SimpleWeb::Server<SimpleWeb::HTTP>> server;
    std::thread server_thread;
    unsigned short port = 0;
    bool saved_pin_stdin = false;

    void SetUp() override {
      saved_pin_stdin = config::sunshine.flags[config::flag::PIN_STDIN];
      config::sunshine.flags[config::flag::PIN_STDIN] = false;
      nvhttp::test_support::reset_pairing_sessions();
      nvhttp::setup(TEST_SERVER_PRIVATE_KEY, TEST_SERVER_PUBLIC_CERT);

      server = std::make_unique<SimpleWeb::Server<SimpleWeb::HTTP>>();
      server->config.address = "127.0.0.1";
      server->config.port = 0;
      server->config.reuse_address = true;
      server->resource["^/pair$"]["GET"] = [](auto resp, auto req) {
        nvhttp::test_support::pair_http(std::move(resp), std::move(req));
      };

      server_thread = std::thread([this]() {
        server->start([this](const unsigned short assigned_port) {
          port = assigned_port;
        });
      });

      for (int i = 0; i < 100 && port == 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
      ASSERT_NE(port, 0);
    }

    void TearDown() override {
      nvhttp::test_support::reset_pairing_sessions();
      if (server) {
        server->stop();
      }
      if (server_thread.joinable()) {
        server_thread.join();
      }
      config::sunshine.flags[config::flag::PIN_STDIN] = saved_pin_stdin;
    }

    std::string server_certificate_target(const std::string_view unique_id) const {
      const auto cert_hex = util::hex_vec(TEST_SERVER_PUBLIC_CERT, true);
      return std::format(
        "/pair?uniqueid={}&devicename=roth&updateState=1&phrase=getservercert&salt=00112233445566778899aabbccddeeff&clientcert={}",
        unique_id,
        cert_hex
      );
    }

    std::string request(const std::string &target) const {
      SimpleWeb::Client<SimpleWeb::HTTP> client(std::format("127.0.0.1:{}", port));
      client.config.timeout = 5;
      const auto response = client.request("GET", target);
      return response ? response->content.string() : std::string {};
    }

    nvhttp::PAIR_PHASE wait_for_pairing_session(const std::string_view unique_id) const {
      nvhttp::PAIR_PHASE phase = nvhttp::PAIR_PHASE::NONE;
      for (int i = 0; i < 100; ++i) {
        if (nvhttp::test_support::has_pairing_session(unique_id, &phase)) {
          return phase;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
      return phase;
    }
  };

  class ClientAuthorizationTest: public testing::Test {
  protected:
    std::filesystem::path state_dir;
    std::string saved_file_state;
    std::string saved_unique_id;
    bool saved_fresh_state = false;

    void SetUp() override {
      saved_file_state = config::nvhttp.file_state;
      saved_unique_id = http::unique_id;
      saved_fresh_state = config::sunshine.flags[config::flag::FRESH_STATE];

      state_dir = std::filesystem::temp_directory_path() / "lumen_test_nvhttp_client_auth";
      std::filesystem::remove_all(state_dir);
      std::filesystem::create_directories(state_dir);

      config::nvhttp.file_state = (state_dir / "sunshine_state.json").string();
      config::sunshine.flags[config::flag::FRESH_STATE] = false;
      http::unique_id = "test-host-unique-id";
      nvhttp::test_support::reset_client_state();
    }

    void TearDown() override {
      nvhttp::test_support::reset_client_state();
      config::nvhttp.file_state = saved_file_state;
      config::sunshine.flags[config::flag::FRESH_STATE] = saved_fresh_state;
      http::unique_id = saved_unique_id;
      std::error_code ec;
      std::filesystem::remove_all(state_dir, ec);
    }
  };

  enum class codec_e {
    hevc = 1,
    av1 = 2,
  };

  struct flags_case_t {
    codec_e codec;
    int mode;
    bool yuv444;
    bool dynamic_range;
    bool dynamic_range_yuv444;
    std::uint32_t expected;
  };

  constexpr std::uint32_t HEVC_MASK = SCM_HEVC | SCM_HEVC_MAIN10 | SCM_HEVC_REXT8_444 | SCM_HEVC_REXT10_444;
  constexpr std::uint32_t AV1_MASK = SCM_AV1_MAIN8 | SCM_AV1_MAIN10 | SCM_AV1_HIGH8_444 | SCM_AV1_HIGH10_444;

  class CodecProbeStateTest: public testing::Test {
  protected:
    void SetUp() override {
      hevc_mode_ = video::active_hevc_mode;
      av1_mode_ = video::active_av1_mode;
      yuv444_ = video::last_encoder_probe_supported_yuv444_for_codec;
      dynamic_range_ = video::last_encoder_probe_supported_dynamic_range_for_codec;
      dynamic_range_yuv444_ = video::last_encoder_probe_supported_dynamic_range_yuv444_for_codec;
    }

    void TearDown() override {
      video::active_hevc_mode = hevc_mode_;
      video::active_av1_mode = av1_mode_;
      video::last_encoder_probe_supported_yuv444_for_codec = yuv444_;
      video::last_encoder_probe_supported_dynamic_range_for_codec = dynamic_range_;
      video::last_encoder_probe_supported_dynamic_range_yuv444_for_codec = dynamic_range_yuv444_;
    }

  private:
    int hevc_mode_ = 0;
    int av1_mode_ = 0;
    std::array<bool, 3> yuv444_ {};
    std::array<bool, 3> dynamic_range_ {};
    std::array<bool, 3> dynamic_range_yuv444_ {};
  };

  class CodecModeFlagsTest: public CodecProbeStateTest, public testing::WithParamInterface<flags_case_t> {};
  using CodecProbeAdvertisementTest = CodecProbeStateTest;
}  // namespace

TEST_F(PairingRetryHttpTest, RetriedGetservercertReplacesAbandonedHandshakeAndProtectsPendingPin) {
  std::packaged_task<std::string()> first_task {[this]() {
    return request(server_certificate_target("retry"));
  }};
  auto first_future = first_task.get_future();
  std::thread first_thread {std::move(first_task)};

  ASSERT_EQ(wait_for_pairing_session("retry"), nvhttp::PAIR_PHASE::NONE);

  // A stray getservercert while PIN approval is still pending must not displace it.
  EXPECT_NE(request(server_certificate_target("retry")).find("status_code=\"409\""), std::string::npos);

  ASSERT_TRUE(nvhttp::pin("5338", "Test client"));
  EXPECT_NE(first_future.get().find("status_code=\"200\""), std::string::npos);
  first_thread.join();

  // The session is now mid-handshake (GETSERVERCERT); retrying getservercert must evict it cleanly.
  std::packaged_task<std::string()> retry_task {[this]() {
    return request(server_certificate_target("retry"));
  }};
  auto retry_future = retry_task.get_future();
  std::thread retry_thread {std::move(retry_task)};

  for (int i = 0; i < 100; ++i) {
    nvhttp::PAIR_PHASE phase = nvhttp::PAIR_PHASE::GETSERVERCERT;
    if (nvhttp::test_support::has_pairing_session("retry", &phase) && phase == nvhttp::PAIR_PHASE::NONE) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  nvhttp::PAIR_PHASE current_phase = nvhttp::PAIR_PHASE::GETSERVERCERT;
  ASSERT_TRUE(nvhttp::test_support::has_pairing_session("retry", &current_phase));
  ASSERT_EQ(current_phase, nvhttp::PAIR_PHASE::NONE);

  ASSERT_TRUE(nvhttp::pin("5338", "Test client"));
  EXPECT_NE(retry_future.get().find("status_code=\"200\""), std::string::npos);
  retry_thread.join();
}

TEST_F(ClientAuthorizationTest, CanonicalizesCertificatesAndFailsClosedOnDuplicates) {
  const auto paired_credentials = crypto::gen_creds("Sunshine Paired Client", 2048);
  const auto uuid = nvhttp::test_support::add_client("paired", to_crlf_pem(paired_credentials.x509));

  EXPECT_TRUE(nvhttp::test_support::add_client("invalid", "not a certificate").empty());
  ASSERT_FALSE(uuid.empty());
  EXPECT_EQ(nvhttp::test_support::get_cert_by_uuid(uuid), paired_credentials.x509);
  EXPECT_TRUE(nvhttp::test_support::authorize_client_certificate(paired_credentials.x509));

  EXPECT_FALSE(nvhttp::test_support::duplicate_client("missing"));
  ASSERT_TRUE(nvhttp::test_support::duplicate_client(uuid));
  EXPECT_FALSE(nvhttp::test_support::authorize_client_certificate(paired_credentials.x509));
}

TEST_F(ClientAuthorizationTest, RePairingReplacesDuplicateCertificateIdentity) {
  const auto paired_credentials = crypto::gen_creds("Sunshine Paired Client", 2048);
  const auto other_credentials = crypto::gen_creds("Sunshine Other Client", 2048);
  const auto original_uuid = nvhttp::test_support::add_client("original", paired_credentials.x509);
  const auto other_uuid = nvhttp::test_support::add_client("other", other_credentials.x509);
  ASSERT_FALSE(original_uuid.empty());
  ASSERT_FALSE(other_uuid.empty());
  ASSERT_TRUE(nvhttp::test_support::duplicate_client(original_uuid));
  ASSERT_EQ(nvhttp::get_all_clients().size(), 3U);
  EXPECT_FALSE(nvhttp::test_support::authorize_client_certificate(paired_credentials.x509));

  const auto repaired_uuid = nvhttp::test_support::add_client("repaired", to_crlf_pem(paired_credentials.x509));

  ASSERT_FALSE(repaired_uuid.empty());
  EXPECT_NE(repaired_uuid, original_uuid);
  EXPECT_EQ(nvhttp::get_all_clients().size(), 2U);
  EXPECT_EQ(nvhttp::test_support::get_cert_by_uuid(repaired_uuid), paired_credentials.x509);
  EXPECT_TRUE(nvhttp::test_support::authorize_client_certificate(paired_credentials.x509));
  EXPECT_TRUE(nvhttp::test_support::authorize_client_certificate(other_credentials.x509));

  nvhttp::test_support::reset_client_state();
  nvhttp::test_support::reload_client_state();
  EXPECT_EQ(nvhttp::get_all_clients().size(), 2U);
  EXPECT_TRUE(nvhttp::test_support::authorize_client_certificate(paired_credentials.x509));
  EXPECT_TRUE(nvhttp::test_support::authorize_client_certificate(other_credentials.x509));
}

TEST_F(CodecProbeAdvertisementTest, Probed8Bit444Without10Bit444AdvertisesOnly8Bit444) {
  video::encoder_t encoder {"test"sv, {}, {}, {}, {}, 0};
  for (auto *codec : {&encoder.h264, &encoder.hevc, &encoder.av1}) {
    (*codec)[video::encoder_t::PASSED] = true;
    (*codec)[video::encoder_t::YUV444] = true;
    (*codec)[video::encoder_t::DYNAMIC_RANGE] = true;
    (*codec)[video::encoder_t::DYNAMIC_RANGE_YUV444] = false;
  }

  video::active_hevc_mode = 5;
  video::active_av1_mode = 5;
  video::reset_encoder_probe_results();
  video::record_encoder_probe_results(encoder);

  constexpr std::uint32_t expected = SCM_H264 | SCM_H264_HIGH8_444 |
                                     SCM_HEVC | SCM_HEVC_MAIN10 | SCM_HEVC_REXT8_444 |
                                     SCM_AV1_MAIN8 | SCM_AV1_MAIN10 | SCM_AV1_HIGH8_444;
  const auto flags = nvhttp::get_codec_mode_flags();
  EXPECT_EQ(expected, flags);
  EXPECT_EQ(0u, flags & (SCM_HEVC_REXT10_444 | SCM_AV1_HIGH10_444));
}

TEST_P(CodecModeFlagsTest, AdvertisesOnlyProbedAndConfiguredModes) {
  using enum codec_e;
  const auto &c = GetParam();
  const auto index = static_cast<std::size_t>(std::to_underlying(c.codec));

  video::active_hevc_mode = c.codec == hevc ? c.mode : 1;
  video::active_av1_mode = c.codec == av1 ? c.mode : 1;
  video::last_encoder_probe_supported_yuv444_for_codec = {};
  video::last_encoder_probe_supported_dynamic_range_for_codec = {};
  video::last_encoder_probe_supported_dynamic_range_yuv444_for_codec = {};
  video::last_encoder_probe_supported_yuv444_for_codec[index] = c.yuv444;
  video::last_encoder_probe_supported_dynamic_range_for_codec[index] = c.dynamic_range;
  video::last_encoder_probe_supported_dynamic_range_yuv444_for_codec[index] = c.dynamic_range_yuv444;

  const auto mask = c.codec == hevc ? HEVC_MASK : AV1_MASK;
  EXPECT_EQ(c.expected, nvhttp::get_codec_mode_flags() & mask);
}

INSTANTIATE_TEST_SUITE_P(
  CodecModeFlagsTests,
  CodecModeFlagsTest,
  testing::Values(
    flags_case_t {codec_e::hevc, 5, true, true, false, SCM_HEVC | SCM_HEVC_MAIN10 | SCM_HEVC_REXT8_444},
    flags_case_t {codec_e::av1, 5, true, true, false, SCM_AV1_MAIN8 | SCM_AV1_MAIN10 | SCM_AV1_HIGH8_444},
    flags_case_t {codec_e::hevc, 5, true, false, true, SCM_HEVC | SCM_HEVC_REXT8_444 | SCM_HEVC_REXT10_444},
    flags_case_t {codec_e::av1, 5, true, false, true, SCM_AV1_MAIN8 | SCM_AV1_HIGH8_444 | SCM_AV1_HIGH10_444},
    flags_case_t {codec_e::hevc, 4, false, true, true, SCM_HEVC | SCM_HEVC_REXT10_444},
    flags_case_t {codec_e::av1, 4, false, true, true, SCM_AV1_MAIN8 | SCM_AV1_HIGH10_444},
    flags_case_t {codec_e::hevc, 3, true, true, true, SCM_HEVC | SCM_HEVC_MAIN10 | SCM_HEVC_REXT8_444},
    flags_case_t {codec_e::av1, 3, true, true, true, SCM_AV1_MAIN8 | SCM_AV1_MAIN10 | SCM_AV1_HIGH8_444}
  )
);
