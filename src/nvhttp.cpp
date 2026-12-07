/**
 * @file src/nvhttp.cpp
 * @brief Definitions for the nvhttp (GameStream) server.
 */
// macros
#define BOOST_BIND_GLOBAL_PLACEHOLDERS

// standard includes
#include <algorithm>
#include <filesystem>
#include <format>
#include <mutex>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>

// lib includes
#include <boost/asio/ssl/context.hpp>
#include <boost/asio/ssl/context_base.hpp>
#include <boost/property_tree/json_parser.hpp>
#include <boost/property_tree/ptree.hpp>
#include <boost/property_tree/xml_parser.hpp>
#include <Simple-Web-Server/server_http.hpp>

// local includes
#include "abr.h"
#include "clipboard.h"
#include "clipboard_file_offer.h"
#include "clipboard_file_pull.h"
#include "config.h"
#include "display_device.h"
#include "entry_handler.h"
#include "file_handler.h"
#include "globals.h"
#include "hdr_negotiation.h"
#include "httpcommon.h"
#include "logging.h"
#include "network.h"
#include "nvhttp.h"
#include "platform/common.h"
#include "process.h"
#include "rtsp.h"
#include "stream.h"
#include "system_tray.h"
#include "utility.h"
#include "uuid.h"
#include "video.h"
#include "webrtc_transport.h"

using namespace std::literals;

namespace nvhttp {

  static constexpr std::string_view EMPTY_PROPERTY_TREE_ERROR_MSG = "Property tree is empty. Probably, control flow got interrupted by an unexpected C++ exception. This is a bug in Sunshine. Moonlight-qt will report Malformed XML (missing root element)."sv;

  namespace fs = std::filesystem;
  namespace pt = boost::property_tree;

  crypto::cert_chain_t cert_chain;

  class SunshineHTTPSServer: public SimpleWeb::ServerBase<SunshineHTTPS> {
  public:
    SunshineHTTPSServer(const std::string &certification_file, const std::string &private_key_file):
        ServerBase<SunshineHTTPS>::ServerBase(443),
        context(boost::asio::ssl::context::tls_server) {
      // Disabling TLS 1.0 and 1.1 (see RFC 8996)
      context.set_options(boost::asio::ssl::context::no_tlsv1);
      context.set_options(boost::asio::ssl::context::no_tlsv1_1);
      context.use_certificate_chain_file(certification_file);
      context.use_private_key_file(private_key_file, boost::asio::ssl::context::pem);
    }

    std::function<int(SSL *)> verify;
    std::function<void(std::shared_ptr<Response>, std::shared_ptr<Request>)> on_verify_failed;

  protected:
    boost::asio::ssl::context context;

    void after_bind() override {
      if (verify) {
        context.set_verify_mode(boost::asio::ssl::verify_peer | boost::asio::ssl::verify_fail_if_no_peer_cert | boost::asio::ssl::verify_client_once);
        context.set_verify_callback([](int verified, boost::asio::ssl::verify_context &ctx) {
          // To respond with an error message, a connection must be established
          return 1;
        });
      }
    }

    // This is Server<HTTPS>::accept() with SSL validation support added
    void accept() override {
      auto connection = create_connection(*io_service, context);

      acceptor->async_accept(connection->socket->lowest_layer(), [this, connection](const SimpleWeb::error_code &ec) {
        auto lock = connection->handler_runner->continue_lock();
        if (!lock) {
          return;
        }

        if (ec != SimpleWeb::error::operation_aborted) {
          this->accept();
        }

        auto session = std::make_shared<Session>(config.max_request_streambuf_size, connection);

        if (!ec) {
          boost::asio::ip::tcp::no_delay option(true);
          SimpleWeb::error_code ec;
          session->connection->socket->lowest_layer().set_option(option, ec);

          session->connection->set_timeout(config.timeout_request);
          session->connection->socket->async_handshake(boost::asio::ssl::stream_base::server, [this, session](const SimpleWeb::error_code &ec) {
            session->connection->cancel_timeout();
            auto lock = session->connection->handler_runner->continue_lock();
            if (!lock) {
              return;
            }
            if (!ec) {
              if (verify && !verify(session->connection->socket->native_handle())) {
                this->write(session, on_verify_failed);
              } else {
                this->read(session);
              }
            } else if (this->on_error) {
              this->on_error(session->request, ec);
            }
          });
        } else if (this->on_error) {
          this->on_error(session->request, ec);
        }
      });
    }
  };

  using https_server_t = SunshineHTTPSServer;
  using http_server_t = SimpleWeb::Server<SimpleWeb::HTTP>;

  struct conf_intern_t {
    std::string servercert;
    std::string pkey;
  } conf_intern;

  struct named_cert_t {
    std::string name;
    std::string uuid;
    std::string cert;
    std::string unique_id;
    double scale = 0.0;
  };

  struct client_t {
    std::vector<named_cert_t> named_devices;
  };

  // uniqueID, session
  std::unordered_map<std::string, pair_session_t> map_id_sess;

  std::recursive_mutex &map_id_sess_mutex() {
    static std::recursive_mutex mutex;
    return mutex;
  }

  std::recursive_mutex &client_auth_mutex() {
    static std::recursive_mutex mutex;
    return mutex;
  }

  client_t client_root;
  std::atomic<uint32_t> session_id_counter;

  using args_t = SimpleWeb::CaseInsensitiveMultimap;
  using resp_https_t = std::shared_ptr<typename SimpleWeb::ServerBase<SunshineHTTPS>::Response>;
  using req_https_t = std::shared_ptr<typename SimpleWeb::ServerBase<SunshineHTTPS>::Request>;
  using resp_http_t = std::shared_ptr<typename SimpleWeb::ServerBase<SimpleWeb::HTTP>::Response>;
  using req_http_t = std::shared_ptr<typename SimpleWeb::ServerBase<SimpleWeb::HTTP>::Request>;

  enum class op_e {
    ADD,  ///< Add certificate
    REMOVE  ///< Remove certificate
  };

  std::string get_arg(const args_t &args, const char *name, const char *default_value = nullptr) {
    auto it = args.find(name);
    if (it == std::end(args)) {
      if (default_value != nullptr) {
        return std::string(default_value);
      }

      throw std::out_of_range(name);
    }
    return it->second;
  }

  void save_state() {
    std::lock_guard lock {client_auth_mutex()};
    pt::ptree root;

    if (fs::exists(config::nvhttp.file_state)) {
      try {
        pt::read_json(config::nvhttp.file_state, root);
      } catch (std::exception &e) {
        BOOST_LOG(error) << "Couldn't read "sv << config::nvhttp.file_state << ": "sv << e.what();
        return;
      }
    }

    root.erase("root"s);

    root.put("root.uniqueid", http::unique_id);
    client_t &client = client_root;
    pt::ptree node;

    pt::ptree named_cert_nodes;
    for (auto &named_cert : client.named_devices) {
      pt::ptree named_cert_node;
      named_cert_node.put("name"s, named_cert.name);
      named_cert_node.put("cert"s, named_cert.cert);
      named_cert_node.put("uuid"s, named_cert.uuid);
      if (!named_cert.unique_id.empty()) {
        named_cert_node.put("unique_id"s, named_cert.unique_id);
      }
      if (named_cert.scale > 0.0) {
        named_cert_node.put("scale"s, named_cert.scale);
      }
      named_cert_nodes.push_back(std::make_pair(""s, named_cert_node));
    }
    root.add_child("root.named_devices"s, named_cert_nodes);

    try {
      pt::write_json(config::nvhttp.file_state, root);
    } catch (std::exception &e) {
      BOOST_LOG(error) << "Couldn't write "sv << config::nvhttp.file_state << ": "sv << e.what();
      return;
    }
  }

  /**
   * @brief Convert a PEM certificate to Sunshine's canonical OpenSSL serialization.
   */
  std::string canonical_certificate_pem(const std::string_view cert_pem) {
    auto certificate = crypto::x509(cert_pem);
    return certificate ? crypto::pem(certificate) : std::string {};
  }

  /**
   * @brief Rebuild the GameStream trust stores from paired-client records.
   *
   * @note The caller must hold `client_auth_mutex()`.
   */
  void rebuild_client_cert_chain() {
    cert_chain.clear();
    for (const auto &named_cert : client_root.named_devices) {
      auto certificate = crypto::x509(named_cert.cert);
      if (!certificate) {
        BOOST_LOG(warning) << "Ignoring invalid paired-client certificate"sv;
        continue;
      }

      cert_chain.add(std::move(certificate));
    }
  }

  /**
   * @brief Check whether a certificate matches exactly one paired-client record.
   *
   * @note The caller must hold `client_auth_mutex()`.
   */
  bool is_unique_paired_client(const X509 *certificate) {
    bool matched = false;
    for (const auto &named_cert : client_root.named_devices) {
      if (auto stored_certificate = crypto::x509(named_cert.cert); !stored_certificate || X509_cmp(stored_certificate.get(), certificate) != 0) {
        continue;
      }
      if (matched) {
        return false;
      }
      matched = true;
    }
    return matched;
  }

  /**
   * @brief Verify a client certificate against the exact paired identity.
   *
   * @note The caller must hold `client_auth_mutex()`.
   */
  const char *verify_client_certificate(X509 *certificate) {
    if (const auto verification_error = cert_chain.verify(certificate); verification_error) {
      return verification_error;
    }
    return is_unique_paired_client(certificate) ? nullptr : "Client certificate identity is duplicated or unknown";
  }

  std::string paired_client_uuid_from_request(const req_https_t &request) {
    auto *sock = request ? request->get_socket() : nullptr;
    if (!sock) {
      return {};
    }
    SSL *ssl = sock->native_handle();
    if (!ssl) {
      return {};
    }
    crypto::x509_t x509 {
#if OPENSSL_VERSION_MAJOR >= 3
      SSL_get1_peer_certificate(ssl)
#else
      SSL_get_peer_certificate(ssl)
#endif
    };
    if (!x509) {
      return {};
    }
    std::lock_guard lock {client_auth_mutex()};
    for (const auto &named_cert : client_root.named_devices) {
      if (auto stored = crypto::x509(named_cert.cert); stored && X509_cmp(stored.get(), x509.get()) == 0) {
        return named_cert.uuid;
      }
    }
    return {};
  }

  void load_state() {
    if (!fs::exists(config::nvhttp.file_state)) {
      BOOST_LOG(info) << "File "sv << config::nvhttp.file_state << " doesn't exist"sv;
      http::unique_id = uuid_util::uuid_t::generate().string();
      return;
    }

    pt::ptree tree;
    try {
      pt::read_json(config::nvhttp.file_state, tree);
    } catch (std::exception &e) {
      BOOST_LOG(error) << "Couldn't read "sv << config::nvhttp.file_state << ": "sv << e.what();

      return;
    }

    auto unique_id_p = tree.get_optional<std::string>("root.uniqueid");
    if (!unique_id_p) {
      // This file doesn't contain moonlight credentials
      http::unique_id = uuid_util::uuid_t::generate().string();
      return;
    }
    http::unique_id = std::move(*unique_id_p);

    auto root = tree.get_child("root");
    client_t client;

    // Import from old format
    if (root.get_child_optional("devices")) {
      auto device_nodes = root.get_child("devices");
      for (auto &[_, device_node] : device_nodes) {
        auto uniqID = device_node.get<std::string>("uniqueid");

        if (device_node.count("certs")) {
          for (auto &[_, el] : device_node.get_child("certs")) {
            named_cert_t named_cert;
            named_cert.name = ""s;
            named_cert.cert = el.get_value<std::string>();
            named_cert.uuid = uuid_util::uuid_t::generate().string();
            named_cert.unique_id = uniqID;
            client.named_devices.emplace_back(named_cert);
          }
        }
      }
    }

    if (root.count("named_devices")) {
      for (auto &[_, el] : root.get_child("named_devices")) {
        named_cert_t named_cert;
        named_cert.name = el.get_child("name").get_value<std::string>();
        named_cert.cert = el.get_child("cert").get_value<std::string>();
        named_cert.uuid = el.get_child("uuid").get_value<std::string>();
        if (el.count("unique_id")) {
          named_cert.unique_id = el.get_child("unique_id").get_value<std::string>();
        }
        if (el.count("scale")) {
          named_cert.scale = el.get_child("scale").get_value<double>();
        }
        client.named_devices.emplace_back(named_cert);
      }
    }

    for (auto &named_cert : client.named_devices) {
      auto canonical_certificate = canonical_certificate_pem(named_cert.cert);
      if (!canonical_certificate.empty()) {
        named_cert.cert = std::move(canonical_certificate);
      }
    }

    {
      std::lock_guard lock {client_auth_mutex()};
      client_root = std::move(client);
      rebuild_client_cert_chain();
    }

    // Populate client scale overrides into config
    for (const auto &dev : client_root.named_devices) {
      if (dev.scale >= 1.0 && dev.scale <= 2.0) {
        config::set_virtual_display_scale_override(dev.uuid, dev.scale);
        config::set_virtual_display_scale_override(dev.name, dev.scale);
        config::set_virtual_display_scale_override(dev.unique_id, dev.scale);
        BOOST_LOG(info) << "Loaded client scale override: "sv << dev.name << " ("sv << dev.uuid << ") -> "sv << dev.scale;
      }
    }
  }

  /**
   * @brief Add authorized client data.
   *
   * A completed pairing replaces all records with the same exact X.509 identity so legacy duplicate
   * records cannot make the newly paired client fail authorization.
   */
  std::string add_authorized_client(const std::string &name, std::string &&cert, std::string unique_id = {}) {
    auto certificate = crypto::x509(cert);
    if (!certificate) {
      return {};
    }

    named_cert_t named_cert;
    named_cert.name = name;
    named_cert.cert = crypto::pem(certificate);
    named_cert.uuid = uuid_util::uuid_t::generate().string();
    named_cert.unique_id = std::move(unique_id);
    const auto uuid = named_cert.uuid;

    std::lock_guard lock {client_auth_mutex()};
    std::erase_if(client_root.named_devices, [&certificate, &named_cert](const named_cert_t &existing_client) {
      auto existing_certificate = crypto::x509(existing_client.cert);
      if (existing_certificate && X509_cmp(existing_certificate.get(), certificate.get()) == 0) {
        if (named_cert.unique_id.empty() && !existing_client.unique_id.empty()) {
          named_cert.unique_id = existing_client.unique_id;
        }
        if (named_cert.scale == 0.0 && existing_client.scale > 0.0) {
          named_cert.scale = existing_client.scale;
        }
        return true;
      }
      return false;
    });
    client_root.named_devices.emplace_back(std::move(named_cert));
    rebuild_client_cert_chain();

    if (!config::sunshine.flags[config::flag::FRESH_STATE]) {
      save_state();
    }
    return uuid;
  }

  std::shared_ptr<rtsp_stream::launch_session_t> make_launch_session(bool host_audio, const args_t &args) {
    auto launch_session = std::make_shared<rtsp_stream::launch_session_t>();

    launch_session->id = ++session_id_counter;

    auto rikey = util::from_hex_vec(get_arg(args, "rikey"), true);
    std::copy(rikey.cbegin(), rikey.cend(), std::back_inserter(launch_session->gcm_key));

    launch_session->host_audio = host_audio;
    std::stringstream mode = std::stringstream(get_arg(args, "mode", "0x0x0"));
    // Split mode by the char "x", to populate width/height/fps
    int x = 0;
    std::string segment;
    while (std::getline(mode, segment, 'x')) {
      if (x == 0) {
        launch_session->width = atoi(segment.c_str());
      }
      if (x == 1) {
        launch_session->height = atoi(segment.c_str());
      }
      if (x == 2) {
        launch_session->fps = atoi(segment.c_str());
      }
      x++;
    }
    // Cap the session resolution up front so downstream consumers (e.g. the display device
    // configuration that switches the host display mode) target the actual streamed size
    // instead of the uncapped client request.
    config::cap_stream_resolution(launch_session->width, launch_session->height);
    launch_session->unique_id = (get_arg(args, "uniqueid", "unknown"));
    launch_session->appid = (int) util::from_view(get_arg(args, "appid", "unknown"));
    launch_session->enable_sops = util::from_view(get_arg(args, "sops", "0"));
    launch_session->surround_info = (int) util::from_view(get_arg(args, "surroundAudioInfo", "196610"));
    launch_session->surround_params = (get_arg(args, "surroundParams", ""));
    launch_session->continuous_audio = util::from_view(get_arg(args, "continuousAudio", "0"));
    launch_session->gcmap = (int) util::from_view(get_arg(args, "gcmap", "0"));
    launch_session->enable_hdr = util::from_view(get_arg(args, "hdrMode", "0"));
    {
      const auto find_arg = [&args](const std::string &key) -> std::optional<std::string_view> {
        const auto it = args.find(key);
        if (it == args.end()) {
          return std::nullopt;
        }
        return it->second;
      };
      const auto brightness = hdr::parse_client_brightness_triad(
        find_arg("maxBrightness"s),
        find_arg("minBrightness"s),
        find_arg("maxAverageBrightness"s)
      );
      if (brightness.reported) {
        launch_session->client_max_brightness = brightness.max_nits;
        launch_session->client_min_brightness = brightness.min_nits;
        launch_session->client_max_average_brightness = brightness.max_average_nits;
        BOOST_LOG(info) << "Client reported HDR display luminance: max="sv << brightness.max_nits
                        << " nits, min="sv << brightness.min_nits
                        << " nits, maxAvg="sv << brightness.max_average_nits << " nits"sv;
      }
    }

    // Encrypted RTSP is enabled with client reported corever >= 1
    auto corever = util::from_view(get_arg(args, "corever", "0"));
    if (corever >= 1) {
      launch_session->rtsp_cipher = crypto::cipher::gcm_t {
        launch_session->gcm_key,
        false
      };
      launch_session->rtsp_iv_counter = 0;
    }
    launch_session->rtsp_url_scheme = launch_session->rtsp_cipher ? "rtspenc://"s : "rtsp://"s;

    // Generate the unique identifiers for this connection that we will send later during RTSP handshake
    unsigned char raw_payload[8];
    RAND_bytes(raw_payload, sizeof(raw_payload));
    launch_session->av_ping_payload = util::hex_vec(raw_payload);
    RAND_bytes((unsigned char *) &launch_session->control_connect_data, sizeof(launch_session->control_connect_data));

    launch_session->iv.resize(16);
    uint32_t prepend_iv = util::endian::big<uint32_t>((int) util::from_view(get_arg(args, "rikeyid")));
    auto prepend_iv_p = (uint8_t *) &prepend_iv;
    std::copy(prepend_iv_p, prepend_iv_p + sizeof(prepend_iv), std::begin(launch_session->iv));
    return launch_session;
  }

  void remove_session(const pair_session_t &sess) {
    std::scoped_lock lock {map_id_sess_mutex()};
    map_id_sess.erase(sess.client.uniqueID);
  }

  bool evict_abandoned_pair_session(const std::string &unique_id) {
    std::scoped_lock lock {map_id_sess_mutex()};
    const auto sess_it = map_id_sess.find(unique_id);
    if (sess_it == map_id_sess.end() || sess_it->second.last_phase == PAIR_PHASE::NONE) {
      return false;
    }

    map_id_sess.erase(sess_it);
    return true;
  }

  void fail_pair(pair_session_t &sess, pt::ptree &tree, const std::string status_msg) {
    tree.put("root.paired", 0);
    tree.put("root.<xmlattr>.status_code", 400);
    tree.put("root.<xmlattr>.status_message", status_msg);
    remove_session(sess);  // Security measure, delete the session when something went wrong and force a re-pair
  }

  void getservercert(pair_session_t &sess, pt::ptree &tree, const std::string &pin) {
    if (sess.last_phase != PAIR_PHASE::NONE) {
      fail_pair(sess, tree, "Out of order call to getservercert");
      return;
    }
    sess.last_phase = PAIR_PHASE::GETSERVERCERT;

    if (sess.async_insert_pin.salt.size() < 32) {
      fail_pair(sess, tree, "Salt too short");
      return;
    }

    std::string_view salt_view {sess.async_insert_pin.salt.data(), 32};

    auto salt = util::from_hex<std::array<uint8_t, 16>>(salt_view, true);

    auto key = crypto::gen_aes_key(salt, pin);
    sess.cipher_key = std::make_unique<crypto::aes_t>(key);

    tree.put("root.paired", 1);
    tree.put("root.plaincert", util::hex_vec(conf_intern.servercert, true));
    tree.put("root.<xmlattr>.status_code", 200);
  }

  void clientchallenge(pair_session_t &sess, pt::ptree &tree, const std::string &challenge) {
    if (sess.last_phase != PAIR_PHASE::GETSERVERCERT) {
      fail_pair(sess, tree, "Out of order call to clientchallenge");
      return;
    }
    sess.last_phase = PAIR_PHASE::CLIENTCHALLENGE;

    if (!sess.cipher_key) {
      fail_pair(sess, tree, "Cipher key not set");
      return;
    }
    crypto::cipher::ecb_t cipher(*sess.cipher_key, false);

    std::vector<uint8_t> decrypted;
    cipher.decrypt(challenge, decrypted);

    auto x509 = crypto::x509(conf_intern.servercert);
    auto sign = crypto::signature(x509);
    auto serversecret = crypto::rand(16);

    decrypted.insert(std::end(decrypted), std::begin(sign), std::end(sign));
    decrypted.insert(std::end(decrypted), std::begin(serversecret), std::end(serversecret));

    auto hash = crypto::hash({(char *) decrypted.data(), decrypted.size()});
    auto serverchallenge = crypto::rand(16);

    std::string plaintext;
    plaintext.reserve(hash.size() + serverchallenge.size());

    plaintext.insert(std::end(plaintext), std::begin(hash), std::end(hash));
    plaintext.insert(std::end(plaintext), std::begin(serverchallenge), std::end(serverchallenge));

    std::vector<uint8_t> encrypted;
    cipher.encrypt(plaintext, encrypted);

    sess.serversecret = std::move(serversecret);
    sess.serverchallenge = std::move(serverchallenge);

    tree.put("root.paired", 1);
    tree.put("root.challengeresponse", util::hex_vec(encrypted, true));
    tree.put("root.<xmlattr>.status_code", 200);
  }

  void serverchallengeresp(pair_session_t &sess, pt::ptree &tree, const std::string &encrypted_response) {
    if (sess.last_phase != PAIR_PHASE::CLIENTCHALLENGE) {
      fail_pair(sess, tree, "Out of order call to serverchallengeresp");
      return;
    }
    sess.last_phase = PAIR_PHASE::SERVERCHALLENGERESP;

    if (!sess.cipher_key || sess.serversecret.empty()) {
      fail_pair(sess, tree, "Cipher key or serversecret not set");
      return;
    }

    std::vector<uint8_t> decrypted;
    crypto::cipher::ecb_t cipher(*sess.cipher_key, false);

    cipher.decrypt(encrypted_response, decrypted);

    sess.clienthash = std::move(decrypted);

    auto serversecret = sess.serversecret;
    auto sign = crypto::sign256(crypto::pkey(conf_intern.pkey), serversecret);

    serversecret.insert(std::end(serversecret), std::begin(sign), std::end(sign));

    tree.put("root.pairingsecret", util::hex_vec(serversecret, true));
    tree.put("root.paired", 1);
    tree.put("root.<xmlattr>.status_code", 200);
  }

  void clientpairingsecret(pair_session_t &sess, std::shared_ptr<safe::queue_t<crypto::x509_t>> &add_cert, pt::ptree &tree, const std::string &client_pairing_secret) {
    if (sess.last_phase != PAIR_PHASE::SERVERCHALLENGERESP) {
      fail_pair(sess, tree, "Out of order call to clientpairingsecret");
      return;
    }
    sess.last_phase = PAIR_PHASE::CLIENTPAIRINGSECRET;

    auto &client = sess.client;

    if (client_pairing_secret.size() <= 16) {
      fail_pair(sess, tree, "Client pairing secret too short");
      return;
    }

    std::string_view secret {client_pairing_secret.data(), 16};
    std::string_view sign {client_pairing_secret.data() + secret.size(), client_pairing_secret.size() - secret.size()};

    auto x509 = crypto::x509(client.cert);
    if (!x509) {
      fail_pair(sess, tree, "Invalid client certificate");
      return;
    }
    auto x509_sign = crypto::signature(x509);

    std::string data;
    data.reserve(sess.serverchallenge.size() + x509_sign.size() + secret.size());

    data.insert(std::end(data), std::begin(sess.serverchallenge), std::end(sess.serverchallenge));
    data.insert(std::end(data), std::begin(x509_sign), std::end(x509_sign));
    data.insert(std::end(data), std::begin(secret), std::end(secret));

    auto hash = crypto::hash(data);

    // if hash not correct, probably MITM
    bool same_hash = hash.size() == sess.clienthash.size() && std::equal(hash.begin(), hash.end(), sess.clienthash.begin());
    auto verify = crypto::verify256(crypto::x509(client.cert), secret, sign);
    if (same_hash && verify) {
      tree.put("root.paired", 1);
      add_cert->raise(crypto::x509(client.cert));

      // The client is now successfully paired and will be authorized to connect
      add_authorized_client(client.name, std::move(client.cert), std::move(client.uniqueID));
    } else {
      tree.put("root.paired", 0);
    }

    remove_session(sess);
    tree.put("root.<xmlattr>.status_code", 200);
  }

  template<class T>
  struct tunnel;

  template<>
  struct tunnel<SunshineHTTPS> {
    static auto constexpr to_string = "HTTPS"sv;
  };

  template<>
  struct tunnel<SimpleWeb::HTTP> {
    static auto constexpr to_string = "NONE"sv;
  };

  template<class T>
  void print_req(std::shared_ptr<typename SimpleWeb::ServerBase<T>::Request> request) {
    BOOST_LOG(debug) << "TUNNEL :: "sv << tunnel<T>::to_string;

    BOOST_LOG(debug) << "METHOD :: "sv << request->method;
    BOOST_LOG(debug) << "DESTINATION :: "sv << request->path;

    for (auto &[name, val] : request->header) {
      BOOST_LOG(debug) << name << " -- " << val;
    }

    BOOST_LOG(debug) << " [--] "sv;

    for (auto &[name, val] : request->parse_query_string()) {
      BOOST_LOG(debug) << name << " -- " << val;
    }

    BOOST_LOG(debug) << " [--] "sv;
  }

  template<class T>
  void not_found(std::shared_ptr<typename SimpleWeb::ServerBase<T>::Response> response, std::shared_ptr<typename SimpleWeb::ServerBase<T>::Request> request) {
    print_req<T>(request);

    pt::ptree tree;
    tree.put("root.<xmlattr>.status_code", 404);

    std::ostringstream data;

    pt::write_xml(data, tree);
    response->write(data.str());

    *response
      << "HTTP/1.1 404 NOT FOUND\r\n"
      << data.str();

    response->close_connection_after_response = true;
  }

  template<class T>
  void pair(std::shared_ptr<safe::queue_t<crypto::x509_t>> &add_cert, std::shared_ptr<typename SimpleWeb::ServerBase<T>::Response> response, std::shared_ptr<typename SimpleWeb::ServerBase<T>::Request> request) {
    print_req<T>(request);

    pt::ptree tree;

    auto fg = util::fail_guard([&]() {
      std::ostringstream data;

      pt::write_xml(data, tree);
      response->write(data.str());
      response->close_connection_after_response = true;
    });

    auto args = request->parse_query_string();
    if (args.find("uniqueid"s) == std::end(args)) {
      tree.put("root.<xmlattr>.status_code", 400);
      tree.put("root.<xmlattr>.status_message", "Missing uniqueid parameter");

      return;
    }

    auto uniqID {get_arg(args, "uniqueid")};

    args_t::const_iterator it;
    if (it = args.find("phrase"); it != std::end(args)) {
      if (it->second == "getservercert"sv) {
        auto make_session = [&]() {
          pair_session_t fresh_sess;
          fresh_sess.client.uniqueID = uniqID;
          fresh_sess.client.cert = util::from_hex_vec(get_arg(args, "clientcert"), true);
          fresh_sess.async_insert_pin.salt = get_arg(args, "salt");
          BOOST_LOG(debug) << fresh_sess.client.cert;
          return fresh_sess;
        };

        std::scoped_lock lock {map_id_sess_mutex()};
        if (auto existing = map_id_sess.find(uniqID); existing != map_id_sess.end()) {
          if (existing->second.last_phase == PAIR_PHASE::NONE) {
            tree.put("root.paired", 0);
            tree.put("root.<xmlattr>.status_code", 409);
            tree.put("root.<xmlattr>.status_message", "A pairing session with this uniqueid already exists");
            return;
          }
          // The previous handshake was abandoned mid-flight; evict it so the retry can proceed.
          map_id_sess.erase(existing);
        }

        auto ptr = map_id_sess.emplace(uniqID, make_session()).first;

        if (config::sunshine.flags[config::flag::PIN_STDIN]) {
          std::string pin;

          std::cout << "Please insert pin: "sv;
          std::getline(std::cin, pin);

          getservercert(ptr->second, tree, pin);
          return;
        } else {
#if defined SUNSHINE_TRAY && SUNSHINE_TRAY >= 1
          system_tray::update_tray_require_pin();
#endif
          ptr->second.async_insert_pin.response = std::move(response);

          fg.disable();
          return;
        }
      } else if (it->second == "pairchallenge"sv) {
        tree.put("root.paired", 1);
        tree.put("root.<xmlattr>.status_code", 200);
        return;
      }
    }

    std::scoped_lock lock {map_id_sess_mutex()};
    auto sess_it = map_id_sess.find(uniqID);
    if (sess_it == std::end(map_id_sess)) {
      tree.put("root.<xmlattr>.status_code", 400);
      tree.put("root.<xmlattr>.status_message", "Invalid uniqueid");

      return;
    }

    if (it = args.find("clientchallenge"); it != std::end(args)) {
      auto challenge = util::from_hex_vec(it->second, true);
      clientchallenge(sess_it->second, tree, challenge);
    } else if (it = args.find("serverchallengeresp"); it != std::end(args)) {
      auto encrypted_response = util::from_hex_vec(it->second, true);
      serverchallengeresp(sess_it->second, tree, encrypted_response);
    } else if (it = args.find("clientpairingsecret"); it != std::end(args)) {
      auto pairingsecret = util::from_hex_vec(it->second, true);
      clientpairingsecret(sess_it->second, add_cert, tree, pairingsecret);
    } else {
      tree.put("root.<xmlattr>.status_code", 404);
      tree.put("root.<xmlattr>.status_message", "Invalid pairing request");
    }
  }

  bool pin(std::string pin, std::string name) {
    pt::ptree tree;
    // ensure pin is 4 digits
    if (pin.size() != 4) {
      tree.put("root.paired", 0);
      tree.put("root.<xmlattr>.status_code", 400);
      tree.put(
        "root.<xmlattr>.status_message",
        std::format("Pin must be 4 digits, {} provided", pin.size())
      );
      return false;
    }

    // ensure all pin characters are numeric
    if (!std::all_of(pin.begin(), pin.end(), ::isdigit)) {
      tree.put("root.paired", 0);
      tree.put("root.<xmlattr>.status_code", 400);
      tree.put("root.<xmlattr>.status_message", "Pin must be numeric");
      return false;
    }

    decltype(pair_session_t::async_insert_pin.response) async_response;
    {
      std::scoped_lock lock {map_id_sess_mutex()};
      const auto sess_it = std::ranges::find_if(map_id_sess, [](const auto &entry) {
        return entry.second.last_phase == PAIR_PHASE::NONE;
      });
      if (sess_it == map_id_sess.end()) {
        return false;
      }

      auto &sess = sess_it->second;
      sess.client.name = std::move(name);
      async_response = std::move(sess.async_insert_pin.response);
      sess.async_insert_pin.response = std::decay_t<decltype(async_response.left())>();
      getservercert(sess, tree, pin);
    }

    // response to the request for pin
    std::ostringstream data;
    pt::write_xml(data, tree);

    if (async_response.has_left() && async_response.left()) {
      async_response.left()->close_connection_after_response = true;
      async_response.left()->write(data.str());
    } else if (async_response.has_right() && async_response.right()) {
      async_response.right()->close_connection_after_response = true;
      async_response.right()->write(data.str());
    } else {
      return false;
    }

    // response to the current request
    return true;
  }

  uint32_t get_codec_mode_flags() {
    uint32_t codec_mode_flags = SCM_H264;
    if (video::last_encoder_probe_supported_yuv444_for_codec[0]) {
      codec_mode_flags |= SCM_H264_HIGH8_444;
    }
    if (video::active_hevc_mode >= 2) {
      codec_mode_flags |= SCM_HEVC;
      if (video::last_encoder_probe_supported_yuv444_for_codec[1]) {
        codec_mode_flags |= SCM_HEVC_REXT8_444;
      }
    }
    if ((video::active_hevc_mode == 3 || video::active_hevc_mode == 5) && video::last_encoder_probe_supported_dynamic_range_for_codec[1]) {
      codec_mode_flags |= SCM_HEVC_MAIN10;
    }
    if ((video::active_hevc_mode == 4 || video::active_hevc_mode == 5) && video::last_encoder_probe_supported_dynamic_range_yuv444_for_codec[1]) {
      codec_mode_flags |= SCM_HEVC_REXT10_444;
    }
    if (video::active_av1_mode >= 2) {
      codec_mode_flags |= SCM_AV1_MAIN8;
      if (video::last_encoder_probe_supported_yuv444_for_codec[2]) {
        codec_mode_flags |= SCM_AV1_HIGH8_444;
      }
    }
    if ((video::active_av1_mode == 3 || video::active_av1_mode == 5) && video::last_encoder_probe_supported_dynamic_range_for_codec[2]) {
      codec_mode_flags |= SCM_AV1_MAIN10;
    }
    if ((video::active_av1_mode == 4 || video::active_av1_mode == 5) && video::last_encoder_probe_supported_dynamic_range_yuv444_for_codec[2]) {
      codec_mode_flags |= SCM_AV1_HIGH10_444;
    }
    return codec_mode_flags;
  }

  template<class T>
  void serverinfo(std::shared_ptr<typename SimpleWeb::ServerBase<T>::Response> response, std::shared_ptr<typename SimpleWeb::ServerBase<T>::Request> request) {
    print_req<T>(request);

    int pair_status = 0;
    if constexpr (std::is_same_v<SunshineHTTPS, T>) {
      auto args = request->parse_query_string();
      auto clientID = args.find("uniqueid"s);

      if (clientID != std::end(args)) {
        pair_status = 1;
      }
    }

    auto local_endpoint = request->local_endpoint();

    pt::ptree tree;

    tree.put("root.<xmlattr>.status_code", 200);
    tree.put("root.hostname", config::nvhttp.sunshine_name);

    tree.put("root.appversion", VERSION);
    tree.put("root.GfeVersion", GFE_VERSION);
    tree.put("root.uniqueid", http::unique_id);
    tree.put("root.HttpsPort", net::map_port(PORT_HTTPS));
    tree.put("root.ExternalPort", net::map_port(PORT_HTTP));
    tree.put("root.MaxLumaPixelsHEVC", video::active_hevc_mode > 1 ? "1869449984" : "0");

    // Only include the MAC address for requests sent from paired clients over HTTPS.
    // For HTTP requests, use a placeholder MAC address that Moonlight knows to ignore.
    if constexpr (std::is_same_v<SunshineHTTPS, T>) {
      tree.put("root.mac", platf::get_mac_address(net::addr_to_normalized_string(local_endpoint.address())));
    } else {
      tree.put("root.mac", "00:00:00:00:00:00");
    }

    // Moonlight clients track LAN IPv6 addresses separately from LocalIP which is expected to
    // always be an IPv4 address. If we return that same IPv6 address here, it will clobber the
    // stored LAN IPv4 address. To avoid this, we need to return an IPv4 address in this field
    // when we get a request over IPv6.
    //
    // HACK: We should return the IPv4 address of local interface here, but we don't currently
    // have that implemented. For now, we will emulate the behavior of GFE+GS-IPv6-Forwarder,
    // which returns 127.0.0.1 as LocalIP for IPv6 connections. Moonlight clients with IPv6
    // support know to ignore this bogus address.
    if (local_endpoint.address().is_v6() && !local_endpoint.address().to_v6().is_v4_mapped()) {
      tree.put("root.LocalIP", "127.0.0.1");
    } else {
      tree.put("root.LocalIP", net::addr_to_normalized_string(local_endpoint.address()));
    }

    tree.put("root.ServerCodecModeSupport", get_codec_mode_flags());

    auto current_appid = proc::proc.running();
    tree.put("root.PairStatus", pair_status);
    tree.put("root.currentgame", current_appid);
    tree.put("root.state", current_appid > 0 ? "SUNSHINE_SERVER_BUSY" : "SUNSHINE_SERVER_FREE");

    std::ostringstream data;

    pt::write_xml(data, tree);
    response->write(data.str());
    response->close_connection_after_response = true;
  }

  nlohmann::json get_all_clients() {
    std::lock_guard lock {client_auth_mutex()};
    nlohmann::json named_cert_nodes = nlohmann::json::array();
    client_t &client = client_root;
    for (auto &named_cert : client.named_devices) {
      nlohmann::json named_cert_node;
      named_cert_node["name"] = named_cert.name;
      named_cert_node["uuid"] = named_cert.uuid;
      named_cert_node["scale"] = named_cert.scale;
      named_cert_nodes.push_back(named_cert_node);
    }

    return named_cert_nodes;
  }

  bool set_client_scale(const std::string_view uuid, double scale) {
    if (scale != 0.0 && (scale < 1.0 || scale > 2.0)) {
      BOOST_LOG(warning) << "Invalid client scale factor: "sv << scale;
      return false;
    }

    std::lock_guard lock {client_auth_mutex()};
    client_t &client = client_root;
    for (auto &named_cert : client.named_devices) {
      if (named_cert.uuid == uuid) {
        named_cert.scale = scale;

        if (scale >= 1.0 && scale <= 2.0) {
          config::set_virtual_display_scale_override(named_cert.uuid, scale);
          config::set_virtual_display_scale_override(named_cert.name, scale);
          config::set_virtual_display_scale_override(named_cert.unique_id, scale);
        } else {
          config::erase_virtual_display_scale_override(named_cert.uuid);
          config::erase_virtual_display_scale_override(named_cert.name);
          config::erase_virtual_display_scale_override(named_cert.unique_id);
        }

        save_state();
        BOOST_LOG(info) << "Updated client [" << named_cert.name << " (" << named_cert.uuid
                        << ")] virtual display UI scale to " << scale;
        return true;
      }
    }

    BOOST_LOG(warning) << "Client with uuid [" << uuid << "] not found to set scale";
    return false;
  }

  void applist(resp_https_t response, req_https_t request) {
    print_req<SunshineHTTPS>(request);

    pt::ptree tree;

    auto g = util::fail_guard([&]() {
      std::ostringstream data;

      pt::write_xml(data, tree);
      response->write(data.str());
      response->close_connection_after_response = true;
    });

    auto &apps = tree.add_child("root", pt::ptree {});

    apps.put("<xmlattr>.status_code", 200);

    for (auto &proc : proc::proc.get_apps()) {
      pt::ptree app;

      app.put("IsHdrSupported"s, video::active_hevc_mode >= 3 ? 1 : 0);
      app.put("AppTitle"s, proc.name);
      app.put("ID", proc.id);

      apps.push_back(std::make_pair("App", std::move(app)));
    }
  }

  void identify_launch_session_client(
    const req_https_t &request,
    const std::shared_ptr<rtsp_stream::launch_session_t> &launch_session
  ) {
    if (!launch_session) {
      return;
    }

    // Identify connecting client from TLS peer certificate or query uniqueid
    try {
      auto socket = request ? request->get_socket() : nullptr;
      if (socket) {
        SSL *ssl = socket->native_handle();
        if (ssl) {
#if OPENSSL_VERSION_MAJOR >= 3
          X509 *peer = SSL_get1_peer_certificate(ssl);
#else
          X509 *peer = SSL_get_peer_certificate(ssl);
#endif
          if (peer) {
            crypto::x509_t peer_x509 {peer};
            std::lock_guard lock {client_auth_mutex()};
            for (auto &dev : client_root.named_devices) {
              auto dev_x509 = crypto::x509(dev.cert);
              if (dev_x509 && X509_cmp(peer_x509.get(), dev_x509.get()) == 0) {
                launch_session->client_name = dev.name;
                launch_session->client_uuid = dev.uuid;
                if (dev.unique_id.empty() && !launch_session->unique_id.empty() && launch_session->unique_id != "unknown") {
                  dev.unique_id = launch_session->unique_id;
                  save_state();
                }
                if (dev.scale >= 1.0 && dev.scale <= 2.0) {
                  config::set_virtual_display_scale_override(launch_session->unique_id, dev.scale);
                }
                break;
              }
            }
          }
        }
      }
    } catch (...) {
    }

    // Fallback match by unique_id if peer cert wasn't matched
    if (launch_session->client_uuid.empty() && launch_session->client_name.empty() &&
        !launch_session->unique_id.empty() && launch_session->unique_id != "unknown") {
      std::lock_guard lock {client_auth_mutex()};
      for (auto &dev : client_root.named_devices) {
        if (!dev.unique_id.empty() && dev.unique_id == launch_session->unique_id) {
          launch_session->client_name = dev.name;
          launch_session->client_uuid = dev.uuid;
          if (dev.scale >= 1.0 && dev.scale <= 2.0) {
            config::set_virtual_display_scale_override(launch_session->unique_id, dev.scale);
          }
          break;
        }
      }
    }
  }

  void launch(bool &host_audio, resp_https_t response, req_https_t request) {
    print_req<SunshineHTTPS>(request);

    pt::ptree tree;
    bool revert_display_configuration {false};
    bool launched_app {false};
    std::uint64_t pending_host_token {0};
    auto g = util::fail_guard([&]() {
      std::ostringstream data;

      if (tree.empty()) {
        BOOST_LOG(error) << EMPTY_PROPERTY_TREE_ERROR_MSG;
      }

      pt::write_xml(data, tree);
      response->write(data.str());
      response->close_connection_after_response = true;

      if (pending_host_token != 0 || revert_display_configuration) {
        stream::release_pending_host_session(pending_host_token, revert_display_configuration, launched_app);
      }
    });

    auto args = request->parse_query_string();
    if (
      args.find("rikey"s) == std::end(args) ||
      args.find("rikeyid"s) == std::end(args) ||
      args.find("localAudioPlayMode"s) == std::end(args) ||
      args.find("appid"s) == std::end(args)
    ) {
      tree.put("root.resume", 0);
      tree.put("root.<xmlattr>.status_code", 400);
      tree.put("root.<xmlattr>.status_message", "Missing a required launch parameter");

      return;
    }

    auto appid = util::from_view(get_arg(args, "appid"));

    auto current_appid = proc::proc.running();
    if (current_appid > 0) {
      tree.put("root.resume", 0);
      tree.put("root.<xmlattr>.status_code", 400);
      tree.put("root.<xmlattr>.status_message", "An app is already running on this host");

      return;
    }

    host_audio = util::from_view(get_arg(args, "localAudioPlayMode"));
    auto launch_session = make_launch_session(host_audio, args);
    identify_launch_session_client(request, launch_session);

    auto encryption_mode = net::encryption_mode_for_address(request->remote_endpoint().address());
    if (!launch_session->rtsp_cipher && encryption_mode == config::ENCRYPTION_MODE_MANDATORY) {
      BOOST_LOG(error) << "Rejecting client that cannot comply with mandatory encryption requirement"sv;

      tree.put("root.<xmlattr>.status_code", 403);
      tree.put("root.<xmlattr>.status_message", "Encryption is mandatory for this host but unsupported by the client");
      tree.put("root.gamesession", 0);

      return;
    }

    auto prep = stream::prepare_host_session(launch_session, static_cast<int>(appid), appid > 0);
    if (!prep.ok) {
      tree.put("root.<xmlattr>.status_code", prep.status_code);
      tree.put("root.<xmlattr>.status_message", prep.status_message);
      tree.put("root.gamesession", 0);
      return;
    }
    revert_display_configuration = prep.configured_display;
    launched_app = prep.launched_app;
    pending_host_token = prep.pending_token;

    tree.put("root.<xmlattr>.status_code", 200);
    tree.put(
      "root.sessionUrl0",
      std::format(
        "{}{}:{}",
        launch_session->rtsp_url_scheme,
        net::addr_to_url_escaped_string(request->local_endpoint().address()),
        static_cast<int>(net::map_port(rtsp_stream::RTSP_SETUP_PORT))
      )
    );
    tree.put("root.gamesession", 1);

    rtsp_stream::launch_session_raise(launch_session);

    // Stream was started successfully, we will revert the config when the app or session terminates
    revert_display_configuration = false;
    launched_app = false;
    pending_host_token = 0;
  }

  void resume(bool &host_audio, resp_https_t response, req_https_t request) {
    print_req<SunshineHTTPS>(request);

    pt::ptree tree;
    bool revert_display_configuration {false};
    std::uint64_t pending_host_token {0};
    auto g = util::fail_guard([&]() {
      std::ostringstream data;

      if (tree.empty()) {
        BOOST_LOG(error) << EMPTY_PROPERTY_TREE_ERROR_MSG;
      }

      pt::write_xml(data, tree);
      response->write(data.str());
      response->close_connection_after_response = true;

      if (pending_host_token != 0 || revert_display_configuration) {
        stream::release_pending_host_session(pending_host_token, revert_display_configuration, false);
      }
    });

    auto current_appid = proc::proc.running();
    if (current_appid == 0) {
      tree.put("root.resume", 0);
      tree.put("root.<xmlattr>.status_code", 503);
      tree.put("root.<xmlattr>.status_message", "No running app to resume");

      return;
    }

    auto args = request->parse_query_string();
    if (
      args.find("rikey"s) == std::end(args) ||
      args.find("rikeyid"s) == std::end(args)
    ) {
      tree.put("root.resume", 0);
      tree.put("root.<xmlattr>.status_code", 400);
      tree.put("root.<xmlattr>.status_message", "Missing a required resume parameter");

      return;
    }

    // Newer Moonlight clients send localAudioPlayMode on /resume too,
    // so we should use it if it's present in the args and there are
    // no active sessions we could be interfering with.
    const bool no_active_sessions {stream::total_active_session_count() == 0};
    if (no_active_sessions && args.find("localAudioPlayMode"s) != std::end(args)) {
      host_audio = util::from_view(get_arg(args, "localAudioPlayMode"));
    }
    const auto launch_session = make_launch_session(host_audio, args);
    identify_launch_session_client(request, launch_session);

    auto encryption_mode = net::encryption_mode_for_address(request->remote_endpoint().address());
    if (!launch_session->rtsp_cipher && encryption_mode == config::ENCRYPTION_MODE_MANDATORY) {
      BOOST_LOG(error) << "Rejecting client that cannot comply with mandatory encryption requirement"sv;

      tree.put("root.<xmlattr>.status_code", 403);
      tree.put("root.<xmlattr>.status_message", "Encryption is mandatory for this host but unsupported by the client");
      tree.put("root.gamesession", 0);

      return;
    }

    auto prep = stream::prepare_host_session(launch_session, 0, false);
    if (!prep.ok) {
      tree.put("root.resume", 0);
      tree.put("root.<xmlattr>.status_code", prep.status_code);
      tree.put("root.<xmlattr>.status_message", prep.status_message);
      return;
    }
    revert_display_configuration = prep.configured_display;
    pending_host_token = prep.pending_token;

    tree.put("root.<xmlattr>.status_code", 200);
    tree.put(
      "root.sessionUrl0",
      std::format(
        "{}{}:{}",
        launch_session->rtsp_url_scheme,
        net::addr_to_url_escaped_string(request->local_endpoint().address()),
        static_cast<int>(net::map_port(rtsp_stream::RTSP_SETUP_PORT))
      )
    );
    tree.put("root.resume", 1);

    rtsp_stream::launch_session_raise(launch_session);

    revert_display_configuration = false;
    pending_host_token = 0;
  }

  void cancel(resp_https_t response, req_https_t request) {
    print_req<SunshineHTTPS>(request);

    pt::ptree tree;
    auto g = util::fail_guard([&]() {
      std::ostringstream data;

      pt::write_xml(data, tree);
      response->write(data.str());
      response->close_connection_after_response = true;
    });

    tree.put("root.cancel", 1);
    tree.put("root.<xmlattr>.status_code", 200);

    rtsp_stream::terminate_sessions();
    webrtc::terminate_sessions();
    stream::clear_pending_host_sessions();

    if (proc::proc.running() > 0) {
      proc::proc.terminate();
    }

    // The config needs to be reverted regardless of whether "proc::proc.terminate()" was called or not.
    display_device::revert_configuration();
  }

  void appasset(resp_https_t response, req_https_t request) {
    print_req<SunshineHTTPS>(request);

    auto args = request->parse_query_string();
    auto app_image = proc::proc.get_app_image((int) util::from_view(get_arg(args, "appid")));

    std::ifstream in(app_image, std::ios::binary);
    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Content-Type", "image/png");
    response->write(SimpleWeb::StatusCode::success_ok, in, headers);
    response->close_connection_after_response = true;
  }

  void upload_clipboard_blob(resp_https_t response, req_https_t request) {
    const auto content_length_it = request->header.find("Content-Length");
    const auto mime_it = request->header.find("X-Clipboard-Mime");
    const auto validation = clipboard::validate_blob_upload_headers(
      config::input.clipboard_sync,
      content_length_it == request->header.end() ? std::nullopt : std::optional<std::string_view>(content_length_it->second),
      mime_it == request->header.end() ? std::nullopt : std::optional<std::string_view>(mime_it->second));
    if (validation != clipboard::blob_upload_error_e::none) {
      auto status = SimpleWeb::StatusCode::client_error_bad_request;
      std::string_view error = "bad_content_length";
      switch (validation) {
        case clipboard::blob_upload_error_e::disabled:
          status = SimpleWeb::StatusCode::client_error_forbidden;
          error = "clipboard_sync_disabled";
          break;
        case clipboard::blob_upload_error_e::payload_too_large:
          status = SimpleWeb::StatusCode::client_error_payload_too_large;
          error = "payload_too_large";
          break;
        case clipboard::blob_upload_error_e::missing_mime:
          error = "missing_mime";
          break;
        case clipboard::blob_upload_error_e::bad_mime:
          error = "bad_mime";
          break;
        case clipboard::blob_upload_error_e::bad_content_length:
        case clipboard::blob_upload_error_e::none:
          break;
      }
      response->write(status, nlohmann::json({{"error", error}}).dump());
      return;
    }

    // Content-Length has been validated before making a second in-memory copy.
    std::stringstream stream;
    stream << request->content.rdbuf();
    auto body = stream.str();
    if (body.empty()) {
      response->write(SimpleWeb::StatusCode::client_error_bad_request,
        R"({"error":"empty_body"})");
      return;
    }
    if (body.size() > clipboard::max_blob_bytes) {
      response->write(SimpleWeb::StatusCode::client_error_payload_too_large,
        R"({"error":"payload_too_large"})");
      return;
    }

    clipboard::payload_t bytes(body.begin(), body.end());
    auto result = clipboard::put_blob(std::move(bytes), mime_it->second);
    if (!result.ok) {
      response->write(SimpleWeb::StatusCode::server_error_internal_server_error,
        R"({"error":"blob_store_failed"})");
      return;
    }

    nlohmann::json reply {
      {"id", result.id},
      {"size", body.size()},
      {"expires_in", clipboard::blob_ttl_seconds},
    };
    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Content-Type", "application/json");
    response->write(SimpleWeb::StatusCode::success_ok, reply.dump(), headers);
  }

  void get_clipboard_blob(resp_https_t response, req_https_t request) {
    if (!config::input.clipboard_sync) {
      response->write(SimpleWeb::StatusCode::client_error_forbidden,
        R"({"error":"clipboard_sync_disabled"})");
      return;
    }
    const auto id = request->path_match.size() >= 2 ? request->path_match[1].str() : std::string {};
    auto result = clipboard::get_blob(id);
    if (!result.found) {
      response->write(SimpleWeb::StatusCode::client_error_not_found,
        R"({"error":"not_found"})");
      return;
    }

    SimpleWeb::CaseInsensitiveMultimap headers;
    headers.emplace("Content-Type", result.mime);
    headers.emplace("Content-Disposition", "attachment");
    headers.emplace("Content-Security-Policy", "default-src 'none'; sandbox; frame-ancestors 'none';");
    headers.emplace("X-Content-Type-Options", "nosniff");
    headers.emplace("X-Frame-Options", "DENY");
    headers.emplace("Cache-Control", "no-store");
    const std::string body(result.bytes.begin(), result.bytes.end());
    response->write(SimpleWeb::StatusCode::success_ok, body, headers);
  }

  namespace {
    SimpleWeb::CaseInsensitiveMultimap abr_json_headers() {
      SimpleWeb::CaseInsensitiveMultimap headers;
      headers.emplace("Content-Type", "application/json");
      return headers;
    }

    void write_abr_json(
      const resp_https_t &response,
      SimpleWeb::StatusCode status,
      const nlohmann::json &body
    ) {
      response->write(status, body.dump(), abr_json_headers());
    }
  }  // namespace

  void abr_capabilities(resp_https_t response, req_https_t request) {
    print_req<SunshineHTTPS>(request);
    nlohmann::json reply {
      {"supported", true},
      {"version", 1},
      {"features", nlohmann::json::array({"fallback_threshold", "bitrate_cap"})},
      {"llmEnabled", false},
      {"hostMaxBitrate", config::host_max_bitrate_kbps()},
    };
    write_abr_json(response, SimpleWeb::StatusCode::success_ok, reply);
  }

  void abr_configure(resp_https_t response, req_https_t request) {
    print_req<SunshineHTTPS>(request);
    try {
      const auto client_addr = net::addr_to_normalized_string(request->remote_endpoint().address());
      const auto session_info = stream::session::find_running_session_by_address(client_addr);
      if (!session_info) {
        write_abr_json(
          response,
          SimpleWeb::StatusCode::client_error_bad_request,
          {{"success", false}, {"error", "No active streaming session for this client"}}
        );
        return;
      }

      std::stringstream ss;
      ss << request->content.rdbuf();
      const auto body = nlohmann::json::parse(ss.str());
      const bool enabled = body.value("enabled", false);

      if (!enabled) {
        abr::disable(session_info->client_key);
        stream::session::set_session_client_abr_active(session_info->client_key, false);
        write_abr_json(
          response,
          SimpleWeb::StatusCode::success_ok,
          {{"success", true}, {"enabled", false}}
        );
        return;
      }

      const std::string mode_str = body.value("mode", std::string("balanced"));
      const auto parsed_mode = abr::parse_mode(mode_str);
      if (!parsed_mode) {
        write_abr_json(
          response,
          SimpleWeb::StatusCode::client_error_bad_request,
          {{"success", false}, {"error", "Invalid mode: must be 'balanced', 'quality', or 'lowLatency'"}}
        );
        return;
      }

      const int min_bitrate = body.value("minBitrate", 0);
      const int max_bitrate = body.value("maxBitrate", 0);
      if (min_bitrate < 0 || max_bitrate < 0) {
        write_abr_json(
          response,
          SimpleWeb::StatusCode::client_error_bad_request,
          {{"success", false}, {"error", "minBitrate and maxBitrate must be non-negative"}}
        );
        return;
      }
      if (min_bitrate > 0 && max_bitrate > 0 && min_bitrate > max_bitrate) {
        write_abr_json(
          response,
          SimpleWeb::StatusCode::client_error_bad_request,
          {{"success", false}, {"error", "minBitrate must not exceed maxBitrate"}}
        );
        return;
      }

      const int host_max = config::host_max_bitrate_kbps();
      int effective_max = max_bitrate;
      if (host_max > 0) {
        effective_max = (max_bitrate > 0) ? std::min(max_bitrate, host_max) : host_max;
      } else if (effective_max <= 0) {
        effective_max = 150000;
      }
      int effective_min = (min_bitrate > 0) ?
                            std::max(min_bitrate, dynamic_param::min_bitrate_kbps) :
                            std::min(2000, effective_max);
      if (effective_min > effective_max) {
        effective_min = effective_max;
      }

      const bool capped_by_host = host_max > 0 && max_bitrate > 0 && effective_max < max_bitrate;
      const bool inherited_host_cap = host_max > 0 && max_bitrate <= 0;

      int initial_bitrate = session_info->total_bitrate_kbps > 0 ?
                              session_info->total_bitrate_kbps :
                              effective_max;
      initial_bitrate = std::clamp(initial_bitrate, effective_min, effective_max);

      abr::config_t cfg;
      cfg.enabled = true;
      cfg.min_bitrate_kbps = effective_min;
      cfg.max_bitrate_kbps = effective_max;
      cfg.mode = *parsed_mode;
      cfg.client_min_kbps = min_bitrate;
      cfg.client_max_kbps = max_bitrate;
      abr::enable(session_info->client_key, cfg, initial_bitrate, host_max);
      stream::session::set_session_client_abr_active(session_info->client_key, true);

      bool bitrate_applied = true;
      if (session_info->total_bitrate_kbps > 0 && session_info->total_bitrate_kbps > effective_max) {
        bitrate_applied = stream::session::set_session_bitrate(session_info->client_key, effective_max, true, false);
      }

      nlohmann::json reply {
        {"success", true},
        {"enabled", true},
        {"mode", std::string(abr::mode_to_string(*parsed_mode))},
        {"minBitrate", effective_min},
        {"maxBitrate", effective_max},
        {"initialBitrate", initial_bitrate},
        {"requestedMaxBitrate", max_bitrate},
        {"hostMaxBitrate", host_max},
        {"maxBitrateCapped", capped_by_host},
        {"maxBitrateInheritedFromHost", inherited_host_cap},
        {"bitrateApplied", bitrate_applied},
      };
      if (!bitrate_applied) {
        reply["bitrateApplyError"] = "ABR configured, but failed to apply bitrate to the active session";
      }
      BOOST_LOG(info) << "ABR configured for " << session_info->client_key
                      << " (mode=" << abr::mode_to_string(*parsed_mode)
                      << ", range=[" << effective_min << "," << effective_max << "] Kbps, initial=" << initial_bitrate << " Kbps)";
      write_abr_json(response, SimpleWeb::StatusCode::success_ok, reply);
    } catch (const nlohmann::json::exception &e) {
      BOOST_LOG(warning) << "ABR configure: JSON parse error: " << e.what();
      write_abr_json(
        response,
        SimpleWeb::StatusCode::client_error_bad_request,
        {{"success", false}, {"error", "Invalid JSON body"}}
      );
    } catch (const std::exception &e) {
      BOOST_LOG(error) << "ABR configure error: " << e.what();
      write_abr_json(
        response,
        SimpleWeb::StatusCode::server_error_internal_server_error,
        {{"success", false}, {"error", e.what()}}
      );
    }
  }

  void abr_feedback(resp_https_t response, req_https_t request) {
    try {
      const auto client_addr = net::addr_to_normalized_string(request->remote_endpoint().address());
      const auto session_info = stream::session::find_running_session_by_address(client_addr);
      if (!session_info) {
        write_abr_json(
          response,
          SimpleWeb::StatusCode::client_error_bad_request,
          {{"error", "No active streaming session for this client"}}
        );
        return;
      }

      if (!abr::is_enabled(session_info->client_key)) {
        write_abr_json(
          response,
          SimpleWeb::StatusCode::client_error_bad_request,
          {{"error", "ABR not enabled for this client"}}
        );
        return;
      }

      std::stringstream ss;
      ss << request->content.rdbuf();
      const auto body = nlohmann::json::parse(ss.str());

      abr::network_feedback_t fb;
      fb.packet_loss = body.value("packetLoss", 0.0);
      fb.rtt_ms = body.value("rttMs", 0.0);
      fb.decode_fps = body.value("decodeFps", 0.0);
      fb.dropped_frames = body.value("droppedFrames", 0);
      fb.current_bitrate_kbps = body.value("currentBitrate", session_info->total_bitrate_kbps);

      const auto action = abr::process_feedback(session_info->client_key, fb);
      BOOST_LOG(debug) << "ABR feedback from " << session_info->client_key
                       << ": loss=" << fb.packet_loss << "%, rtt=" << fb.rtt_ms
                       << "ms, cur=" << fb.current_bitrate_kbps << " Kbps -> reason="
                       << action.reason << ", new=" << action.new_bitrate_kbps << " Kbps";
      bool bitrate_applied = true;
      if (action.new_bitrate_kbps > 0) {
        bitrate_applied = stream::session::set_session_bitrate(session_info->client_key, action.new_bitrate_kbps, true, false);
        if (bitrate_applied) {
          BOOST_LOG(info) << "ABR adjusted bitrate for " << session_info->client_key
                          << " -> " << action.new_bitrate_kbps << " Kbps (" << action.reason << ")";
        }
      }

      nlohmann::json reply {
        {"bitrateApplied", bitrate_applied},
        {"reason", action.reason},
      };
      if (action.new_bitrate_kbps > 0 && bitrate_applied) {
        reply["newBitrate"] = action.new_bitrate_kbps;
      }
      if (!bitrate_applied) {
        reply["bitrateApplyError"] = "Failed to apply ABR bitrate update to the active session";
      }
      write_abr_json(response, SimpleWeb::StatusCode::success_ok, reply);
    } catch (const nlohmann::json::exception &) {
      write_abr_json(
        response,
        SimpleWeb::StatusCode::client_error_bad_request,
        {{"error", "Invalid JSON body"}}
      );
    } catch (const std::exception &e) {
      BOOST_LOG(error) << "ABR feedback error: " << e.what();
      write_abr_json(
        response,
        SimpleWeb::StatusCode::server_error_internal_server_error,
        {{"error", e.what()}}
      );
    }
  }

  void change_bitrate(resp_https_t response, req_https_t request) {
    print_req<SunshineHTTPS>(request);

    pt::ptree tree;
    auto fg = util::fail_guard([&]() {
      std::ostringstream data;
      pt::write_xml(data, tree);
      response->write(data.str());
      response->close_connection_after_response = true;
    });

    try {
      auto args = request->parse_query_string();
      const auto bitrate_it = args.find("bitrate");
      if (bitrate_it == args.end() || bitrate_it->second.empty()) {
        tree.put("root.bitrate", 0);
        tree.put("root.<xmlattr>.status_code", 400);
        tree.put("root.<xmlattr>.status_message", "Missing bitrate parameter");
        return;
      }

      std::size_t parsed_len = 0;
      const int bitrate = std::stoi(bitrate_it->second, &parsed_len);
      if (parsed_len != bitrate_it->second.size() || bitrate <= 0 || bitrate > dynamic_param::max_bitrate_kbps) {
        tree.put("root.bitrate", 0);
        tree.put("root.<xmlattr>.status_code", 400);
        tree.put("root.<xmlattr>.status_message", "Invalid bitrate value. Must be between 1 and 800000 Kbps");
        return;
      }

      const auto clientname_it = args.find("clientname");
      const std::string client_name = (clientname_it != args.end()) ? clientname_it->second : std::string {};
      const auto client_addr = net::addr_to_normalized_string(request->remote_endpoint().address());
      const auto session_info = stream::session::find_running_session_by_client_or_address(client_name, client_addr);
      if (!session_info) {
        tree.put("root.bitrate", 0);
        tree.put("root.<xmlattr>.status_code", 404);
        tree.put("root.<xmlattr>.status_message", "No active streaming session found");
        return;
      }

      if (!stream::session::set_session_bitrate(session_info->client_key, bitrate, true)) {
        tree.put("root.bitrate", 0);
        tree.put("root.<xmlattr>.status_code", 400);
        tree.put("root.<xmlattr>.status_message", "Failed to apply bitrate change");
        return;
      }

      const auto updated = stream::session::find_running_session_by_client_or_address(client_name, client_addr);
      const int effective = updated ? updated->total_bitrate_kbps : bitrate;
      abr::update_current_bitrate(session_info->client_key, bitrate, config::host_max_bitrate_kbps());

      tree.put("root.bitrate", 1);
      tree.put("root.<xmlattr>.status_code", 200);
      tree.put("root.<xmlattr>.bitrate", effective);
      tree.put("root.<xmlattr>.clientname", session_info->client_key);
      tree.put("root.<xmlattr>.status_message", "Bitrate change request sent to client session");

      BOOST_LOG(info) << "NVHTTP API: /bitrate updated " << session_info->client_key
                      << " -> requested=" << bitrate << " Kbps, effective=" << effective << " Kbps";
    } catch (const std::invalid_argument &) {
      tree.put("root.bitrate", 0);
      tree.put("root.<xmlattr>.status_code", 400);
      tree.put("root.<xmlattr>.status_message", "Invalid bitrate parameter");
    } catch (const std::out_of_range &) {
      tree.put("root.bitrate", 0);
      tree.put("root.<xmlattr>.status_code", 400);
      tree.put("root.<xmlattr>.status_message", "Bitrate parameter out of range");
    } catch (const std::exception &e) {
      BOOST_LOG(warning) << "ChangeBitrate: "sv << e.what();
      tree.put("root.bitrate", 0);
      tree.put("root.<xmlattr>.status_code", 500);
      tree.put("root.<xmlattr>.status_message", "Internal server error");
    }
  }

  void setup(const std::string &pkey, const std::string &cert) {
    conf_intern.pkey = pkey;
    conf_intern.servercert = cert;
  }

  void start() {
    platf::set_thread_name("nvhttp");
    auto shutdown_event = mail::man->event<bool>(mail::shutdown);

    auto port_http = net::map_port(PORT_HTTP);
    auto port_https = net::map_port(PORT_HTTPS);
    auto address_family = net::af_from_enum_string(config::sunshine.address_family);

    bool clean_slate = config::sunshine.flags[config::flag::FRESH_STATE];

    if (!clean_slate) {
      load_state();
    }

    auto pkey = file_handler::read_file(config::nvhttp.pkey.c_str());
    auto cert = file_handler::read_file(config::nvhttp.cert.c_str());
    setup(pkey, cert);

    auto add_cert = std::make_shared<safe::queue_t<crypto::x509_t>>(30);

    // resume doesn't always get the parameter "localAudioPlayMode"
    // launch will store it in host_audio
    bool host_audio {};

    https_server_t https_server {config::nvhttp.cert, config::nvhttp.pkey};
    http_server_t http_server;

    // Verify certificates after establishing connection
    https_server.verify = [add_cert](SSL *ssl) {
      crypto::x509_t x509 {
#if OPENSSL_VERSION_MAJOR >= 3
        SSL_get1_peer_certificate(ssl)
#else
        SSL_get_peer_certificate(ssl)
#endif
      };
      if (!x509) {
        BOOST_LOG(info) << "unknown -- denied"sv;
        return 0;
      }

      int verified = 0;

      auto fg = util::fail_guard([&]() {
        char subject_name[256];

        X509_NAME_oneline(X509_get_subject_name(x509.get()), subject_name, sizeof(subject_name));

        BOOST_LOG(debug) << subject_name << " -- "sv << (verified ? "verified"sv : "denied"sv);
      });

      while (add_cert->peek()) {
        char subject_name[256];

        auto cert = add_cert->pop();
        X509_NAME_oneline(X509_get_subject_name(cert.get()), subject_name, sizeof(subject_name));

        BOOST_LOG(debug) << "Added cert ["sv << subject_name << ']';
      }

      std::lock_guard lock {client_auth_mutex()};
      auto err_str = verify_client_certificate(x509.get());
      if (err_str) {
        BOOST_LOG(warning) << "SSL Verification error :: "sv << err_str;

        return verified;
      }

      verified = 1;

      return verified;
    };

    https_server.on_verify_failed = [](resp_https_t resp, req_https_t req) {
      pt::ptree tree;
      auto g = util::fail_guard([&]() {
        std::ostringstream data;

        pt::write_xml(data, tree);
        resp->write(data.str());
        resp->close_connection_after_response = true;
      });

      tree.put("root.<xmlattr>.status_code"s, 401);
      tree.put("root.<xmlattr>.query"s, req->path);
      tree.put("root.<xmlattr>.status_message"s, "The client is not authorized. Certificate verification failed."s);
    };

    https_server.default_resource["GET"] = not_found<SunshineHTTPS>;
    https_server.resource["^/serverinfo$"]["GET"] = serverinfo<SunshineHTTPS>;
    https_server.resource["^/pair$"]["GET"] = [&add_cert](auto resp, auto req) {
      pair<SunshineHTTPS>(add_cert, resp, req);
    };
    https_server.resource["^/applist$"]["GET"] = applist;
    https_server.resource["^/appasset$"]["GET"] = appasset;
    https_server.resource["^/launch$"]["GET"] = [&host_audio](auto resp, auto req) {
      launch(host_audio, resp, req);
    };
    https_server.resource["^/resume$"]["GET"] = [&host_audio](auto resp, auto req) {
      resume(host_audio, resp, req);
    };
    https_server.resource["^/cancel$"]["GET"] = cancel;
    https_server.resource["^/api/v1/clipboard/blob$"]["POST"] = upload_clipboard_blob;
    https_server.resource["^/api/v1/clipboard/blob/([A-Za-z0-9_\\-]{1,128})$"]["GET"] = get_clipboard_blob;
    clipboard_file_offer::register_download_routes(https_server);
    clipboard_file_pull::register_chunk_route(https_server, [](const req_https_t &req) {
      return paired_client_uuid_from_request(req);
    });
    https_server.resource["^/api/abr/capabilities$"]["GET"] = abr_capabilities;
    https_server.resource["^/api/abr$"]["POST"] = abr_configure;
    https_server.resource["^/api/abr/feedback$"]["POST"] = abr_feedback;
    https_server.resource["^/bitrate$"]["GET"] = change_bitrate;

    https_server.config.reuse_address = true;
    // Simple-Web-Server rejects oversized fixed and chunked bodies while
    // receiving them, before endpoint handlers are invoked.
    https_server.config.max_request_streambuf_size = clipboard::max_blob_bytes;
    https_server.config.address = net::get_bind_address(address_family);
    https_server.config.port = port_https;

    http_server.default_resource["GET"] = not_found<SimpleWeb::HTTP>;
    http_server.resource["^/serverinfo$"]["GET"] = serverinfo<SimpleWeb::HTTP>;
    http_server.resource["^/pair$"]["GET"] = [&add_cert](auto resp, auto req) {
      pair<SimpleWeb::HTTP>(add_cert, resp, req);
    };

    http_server.config.reuse_address = true;
    http_server.config.address = net::get_bind_address(address_family);
    http_server.config.port = port_http;

    auto accept_and_run = [&](auto *http_server) {
      std::string name = "nvhttp::" + std::to_string(http_server->config.port);
      platf::set_thread_name(name);

      constexpr int max_bind_attempts = 11;
      for (int attempt = 1; attempt <= max_bind_attempts; ++attempt) {
        try {
          http_server->start();
          return;
        } catch (boost::system::system_error &err) {
          // It's possible the exception gets thrown after calling http_server->stop() from a different thread
          if (shutdown_event->peek()) {
            return;
          }

          if (err.code() == boost::asio::error::address_in_use && attempt < max_bind_attempts) {
            BOOST_LOG(warning) << "HTTP server port ["sv << http_server->config.port
                               << "] temporarily in use ("sv << err.what()
                               << "), retrying ("sv << attempt << '/' << (max_bind_attempts - 1) << ')';
            http_server->stop();
            std::this_thread::sleep_for(300ms);
            continue;
          }

          BOOST_LOG(fatal) << "Couldn't start http server on ports ["sv << port_https << ", "sv << port_http << "]: "sv << err.what();
          int zero = 0;
          lifetime::desired_exit_code.compare_exchange_strong(zero, 1);
          shutdown_event->raise(true);
          return;
        }
      }
    };
    std::thread ssl {accept_and_run, &https_server};
    std::thread tcp {accept_and_run, &http_server};

    // Wait for any event
    shutdown_event->view();

    https_server.stop();
    http_server.stop();
    clipboard_file_offer::clear();
    clipboard_file_pull::clear();

    ssl.join();
    tcp.join();
  }

  void erase_all_clients() {
    std::lock_guard lock {client_auth_mutex()};
    client_root = {};
    cert_chain.clear();
    save_state();
  }

  bool unpair_client(const std::string_view uuid) {
    std::lock_guard lock {client_auth_mutex()};
    bool removed = false;
    for (auto it = client_root.named_devices.begin(); it != client_root.named_devices.end();) {
      if ((*it).uuid == uuid) {
        it = client_root.named_devices.erase(it);
        removed = true;
      } else {
        ++it;
      }
    }

    rebuild_client_cert_chain();
    save_state();
    return removed;
  }

#ifdef SUNSHINE_TESTS
  namespace test_support {
    void pair_http(
      std::shared_ptr<typename SimpleWeb::ServerBase<SimpleWeb::HTTP>::Response> response,
      std::shared_ptr<typename SimpleWeb::ServerBase<SimpleWeb::HTTP>::Request> request
    ) {
      static auto test_add_cert = std::make_shared<safe::queue_t<crypto::x509_t>>(30);
      pair<SimpleWeb::HTTP>(test_add_cert, std::move(response), std::move(request));
    }

    void reset_pairing_sessions() {
      std::scoped_lock lock {map_id_sess_mutex()};
      map_id_sess.clear();
    }

    bool has_pairing_session(const std::string_view unique_id, PAIR_PHASE *phase_out) {
      std::scoped_lock lock {map_id_sess_mutex()};
      const auto it = map_id_sess.find(std::string {unique_id});
      if (it == map_id_sess.end()) {
        return false;
      }
      if (phase_out) {
        *phase_out = it->second.last_phase;
      }
      return true;
    }

    void reset_client_state() {
      std::lock_guard lock {client_auth_mutex()};
      client_root = {};
      cert_chain.clear();
    }

    std::string add_client(const std::string &name, std::string cert) {
      return add_authorized_client(name, std::move(cert));
    }

    bool duplicate_client(const std::string_view uuid) {
      std::lock_guard lock {client_auth_mutex()};
      const auto client_it = std::ranges::find(client_root.named_devices, uuid, &named_cert_t::uuid);
      if (client_it == client_root.named_devices.end()) {
        return false;
      }

      auto duplicate = *client_it;
      duplicate.uuid = uuid_util::uuid_t::generate().string();
      client_root.named_devices.emplace_back(std::move(duplicate));
      rebuild_client_cert_chain();
      if (!config::sunshine.flags[config::flag::FRESH_STATE]) {
        save_state();
      }
      return true;
    }

    bool authorize_client_certificate(const std::string_view cert) {
      auto certificate = crypto::x509(cert);
      if (!certificate) {
        return false;
      }

      std::lock_guard lock {client_auth_mutex()};
      return verify_client_certificate(certificate.get()) == nullptr;
    }

    std::string get_cert_by_uuid(const std::string_view uuid) {
      std::lock_guard lock {client_auth_mutex()};
      for (const auto &named_cert : client_root.named_devices) {
        if (named_cert.uuid == uuid) {
          return named_cert.cert;
        }
      }
      return {};
    }

    void reload_client_state() {
      load_state();
    }
  }  // namespace test_support
#endif
}  // namespace nvhttp
