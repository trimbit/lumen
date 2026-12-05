/**
 * @file tests/unit/test_clipboard_file_transfer.cpp
 * @brief Unit tests for Finder Cmd+C / Cmd+V clipboard file offers (kind 4 / kind 5) and nvhttp Range downloads.
 */
#include "src/clipboard.h"
#include "src/clipboard_file_offer.h"
#include "src/clipboard_file_pull.h"
#include "src/config.h"
#include "tests/tests_common.h"

#include <array>
#include <boost/asio.hpp>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
#include <future>
#include <map>
#include <mutex>
#include <nlohmann/json.hpp>
#include <random>
#include <Simple-Web-Server/server_http.hpp>
#include <thread>
#include <vector>

#ifndef _WIN32
  #include <unistd.h>
#endif

namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace {
  std::string utf8(const fs::path &p) {
    const auto s = p.u8string();
    return std::string(reinterpret_cast<const char *>(s.data()), s.size());
  }

  std::string raw_request(
    unsigned short port,
    const std::string &method,
    const std::string &path,
    const std::string &body = {},
    const std::string &extra_headers = {}
  ) {
    boost::asio::io_context io;
    boost::asio::ip::tcp::socket socket(io);
    socket.connect({boost::asio::ip::make_address("127.0.0.1"), port});
    std::string request = method + " " + path + " HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n" + extra_headers;
    if (method == "POST") {
      request += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    }
    request += "\r\n" + body;
    boost::asio::write(socket, boost::asio::buffer(request));
    std::string response;
    std::array<char, 65536> buffer {};
    boost::system::error_code error;
    do {
      const auto size = socket.read_some(boost::asio::buffer(buffer), error);
      response.append(buffer.data(), size);
    } while (!error);
    return response;
  }

  std::string body_of(const std::string &response) {
    const auto end = response.find("\r\n\r\n");
    return end == std::string::npos ? std::string {} : response.substr(end + 4);
  }

  class ClipboardFileOfferTest: public testing::Test {
  protected:
    fs::path root;
    bool previous_sync = false;

    void SetUp() override {
      previous_sync = config::input.clipboard_sync;
      config::input.clipboard_sync = true;
      root = fs::temp_directory_path() / ("lumen_cb_ft_test_" + std::to_string(std::random_device {}()));
      fs::create_directories(root / "dir" / "sub");
      write_file(root / "a.txt", "hello");
      write_file(root / "dir" / "b.bin", std::string(1000, 'x'));
      write_file(root / "dir" / "sub" / "c.txt", "");
      clipboard_file_offer::clear();
    }

    void TearDown() override {
      clipboard_file_offer::clear();
      std::error_code ec;
      fs::remove_all(root, ec);
      config::input.clipboard_sync = previous_sync;
    }

    static void write_file(const fs::path &p, const std::string &content) {
      std::ofstream out(p, std::ios::binary);
      out << content;
    }
  };
}  // namespace

TEST_F(ClipboardFileOfferTest, ListsFilesAndFoldersParentsFirstAndBuildsKind4Frame) {
  std::vector<std::uint8_t> frame;
  const auto result = clipboard_file_offer::build_clipboard_offer_frame(
    {utf8(root / "a.txt"), utf8(root / "dir")},
    frame,
    "clipboard"
  );
  ASSERT_TRUE(result.offer) << result.error;
  ASSERT_FALSE(frame.empty());

  const auto decoded = clipboard::decode_frame(
    std::string_view(reinterpret_cast<const char *>(frame.data()), frame.size())
  );
  ASSERT_TRUE(decoded.has_value());
  EXPECT_EQ(decoded->kind, clipboard::kind_e::file_offer);
  EXPECT_EQ(decoded->token, 0U);

  const auto json = nlohmann::json::parse(decoded->payload);
  EXPECT_EQ(json["version"], 2);
  EXPECT_EQ(json["type"], "files");
  EXPECT_EQ(json["source"], "clipboard");
  EXPECT_EQ(json["id"], result.offer->id);
  EXPECT_TRUE(clipboard_file_offer::is_valid_id(result.offer->id));
  EXPECT_EQ(json["total_size"], 1005U);
  ASSERT_EQ(json["files"].size(), 5U);
  EXPECT_EQ(json["files"][0]["path"], "a.txt");
  EXPECT_EQ(json["files"][1]["path"], "dir");
  EXPECT_TRUE(json["files"][1]["dir"]);

  std::map<std::string, std::size_t> pos;
  for (std::size_t i = 0; i < result.offer->entries.size(); ++i) {
    pos[result.offer->entries[i].path] = i;
  }
  ASSERT_TRUE(pos.contains("dir/sub"));
  ASSERT_TRUE(pos.contains("dir/sub/c.txt"));
  ASSERT_TRUE(pos.contains("dir/b.bin"));
  EXPECT_LT(pos["dir/sub"], pos["dir/sub/c.txt"]);
  EXPECT_FALSE(json.contains("download_url"));
}

TEST_F(ClipboardFileOfferTest, SingleSendOfferKeepsSingleFileCompatFields) {
  const auto sent = clipboard_file_offer::register_paths({utf8(root / "a.txt")}, "send").offer;
  ASSERT_TRUE(sent);
  const auto json = clipboard_file_offer::offer_json(*sent);
  EXPECT_EQ(json["type"], "file");
  EXPECT_EQ(json["name"], "a.txt");
  EXPECT_EQ(json["size"], 5);
  EXPECT_EQ(json["mime"], "application/octet-stream");
  EXPECT_EQ(json["download_url"], "/api/v1/file-transfer/" + sent->id);
  EXPECT_TRUE(clipboard_file_offer::is_single_file(sent->id));

  const auto folder = clipboard_file_offer::register_paths({utf8(root / "dir")}, "send").offer;
  ASSERT_TRUE(folder);
  EXPECT_EQ(clipboard_file_offer::offer_json(*folder)["type"], "files");
  EXPECT_FALSE(clipboard_file_offer::is_single_file(folder->id));
}

TEST_F(ClipboardFileOfferTest, RejectsInvalidOrUnsafePathsAndUnchangedFileInvariants) {
  EXPECT_EQ(clipboard_file_offer::register_paths({}, "clipboard").error, "no_paths");
  EXPECT_EQ(clipboard_file_offer::register_paths({utf8(root / "missing")}, "clipboard").error, "not_found");
  EXPECT_EQ(clipboard_file_offer::register_paths({"relative/a.txt"}, "clipboard").error, "not_found");

  fs::create_directories(root / "other");
  write_file(root / "other" / "a.txt", "x");
  EXPECT_EQ(
    clipboard_file_offer::register_paths({utf8(root / "a.txt"), utf8(root / "other" / "a.txt")}, "clipboard").error,
    "duplicate_name"
  );

  // Symlink directly selected is unsupported; symlink inside a folder is skipped.
  std::error_code ec;
  fs::create_symlink(root / "a.txt", root / "link.txt", ec);
  if (!ec) {
    EXPECT_EQ(clipboard_file_offer::register_paths({utf8(root / "link.txt")}, "clipboard").error, "unsupported");
    fs::create_symlink(root / "a.txt", root / "dir" / "inner_link.txt", ec);
    const auto with_inner_link = clipboard_file_offer::register_paths({utf8(root / "dir")}, "clipboard");
    ASSERT_TRUE(with_inner_link.offer) << with_inner_link.error;
    for (const auto &entry : with_inner_link.offer->entries) {
      EXPECT_EQ(entry.path.find("inner_link"), std::string::npos);
    }
  }

  // Open only while unchanged (size, mtime, inode).
  const auto reg = clipboard_file_offer::register_paths({utf8(root / "a.txt")}, "clipboard").offer;
  ASSERT_TRUE(reg);
  EXPECT_TRUE(clipboard_file_offer::open_entry(reg->id, "0").file.valid());

  write_file(root / "a.txt", "hello, changed!");
  EXPECT_EQ(clipboard_file_offer::open_entry(reg->id, "0").error, "changed");

  fs::remove(root / "a.txt");
  EXPECT_EQ(clipboard_file_offer::open_entry(reg->id, "0").error, "gone");
}

TEST_F(ClipboardFileOfferTest, ParsesRangesAndValidatesInboundRelativePaths) {
  bool unsatisfiable = false;
  EXPECT_EQ(clipboard_file_offer::parse_range("bytes=10-", 100, unsatisfiable), 10u);
  EXPECT_FALSE(unsatisfiable);
  EXPECT_FALSE(clipboard_file_offer::parse_range("bytes=0-", 0, unsatisfiable));
  EXPECT_FALSE(unsatisfiable);
  EXPECT_FALSE(clipboard_file_offer::parse_range("bytes=100-", 100, unsatisfiable));
  EXPECT_TRUE(unsatisfiable);
  EXPECT_FALSE(clipboard_file_offer::parse_range("bytes=1-5", 100, unsatisfiable));
  EXPECT_FALSE(unsatisfiable);
  EXPECT_FALSE(clipboard_file_offer::parse_range("bytes=-5", 100, unsatisfiable));
  EXPECT_FALSE(unsatisfiable);

  EXPECT_TRUE(clipboard_file_offer::validate_inbound_relative_path("dir/sub/file.txt").has_value());
  EXPECT_FALSE(clipboard_file_offer::validate_inbound_relative_path("/etc/passwd").has_value());
  EXPECT_FALSE(clipboard_file_offer::validate_inbound_relative_path("../secret").has_value());
  EXPECT_FALSE(clipboard_file_offer::validate_inbound_relative_path("dir/../secret").has_value());
  EXPECT_FALSE(clipboard_file_offer::validate_inbound_relative_path("dir\\file.txt").has_value());
  EXPECT_FALSE(clipboard_file_offer::validate_inbound_relative_path("C:file.txt").has_value());
  EXPECT_FALSE(clipboard_file_offer::validate_inbound_relative_path("dir/").has_value());
}

TEST_F(ClipboardFileOfferTest, ServesFullAndRangeDownloadsOverHttpListener) {
  std::string content(600000, '\0');
  for (std::size_t i = 0; i < content.size(); ++i) {
    content[i] = static_cast<char>((i * 7 + 3) & 0xFF);
  }
  write_file(root / "big.bin", content);

  const auto offer = clipboard_file_offer::register_paths({utf8(root / "big.bin")}, "clipboard").offer;
  ASSERT_TRUE(offer);
  const auto empty_offer = clipboard_file_offer::register_paths({utf8(root / "dir" / "sub" / "c.txt")}, "send").offer;
  ASSERT_TRUE(empty_offer);

  SimpleWeb::Server<SimpleWeb::HTTP> server;
  clipboard_file_offer::register_download_routes(server);
  server.config.address = "127.0.0.1";
  server.config.port = 0;
  std::promise<unsigned short> ready;
  auto bound = ready.get_future();
  std::thread listener([&]() {
    server.start([&](unsigned short p) {
      ready.set_value(p);
    });
  });
  auto stop_guard = util::fail_guard([&]() {
    server.stop();
    if (listener.joinable()) {
      listener.join();
    }
  });
  ASSERT_EQ(bound.wait_for(10s), std::future_status::ready);
  const auto port = bound.get();

  const std::string path = "/api/v1/file-transfer/" + offer->id + "/0";
  const auto full_resp = raw_request(port, "GET", path);
  EXPECT_TRUE(full_resp.starts_with("HTTP/1.1 200")) << full_resp.substr(0, 200);
  EXPECT_NE(full_resp.find("Accept-Ranges: bytes"), std::string::npos);
  EXPECT_EQ(body_of(full_resp), content);

  const auto range_resp = raw_request(port, "GET", path, {}, "Range: bytes=262144-\r\n");
  EXPECT_TRUE(range_resp.starts_with("HTTP/1.1 206")) << range_resp.substr(0, 200);
  EXPECT_NE(range_resp.find("Content-Range: bytes 262144-599999/600000"), std::string::npos);
  EXPECT_EQ(body_of(range_resp), content.substr(262144));

  const auto past_resp = raw_request(port, "GET", path, {}, "Range: bytes=600000-\r\n");
  EXPECT_TRUE(past_resp.starts_with("HTTP/1.1 416")) << past_resp.substr(0, 200);
  EXPECT_NE(past_resp.find("Content-Range: bytes */600000"), std::string::npos);

  // Single-file compatibility route /api/v1/file-transfer/<id>.
  const auto single_resp = raw_request(port, "GET", "/api/v1/file-transfer/" + offer->id);
  EXPECT_TRUE(single_resp.starts_with("HTTP/1.1 200")) << single_resp.substr(0, 200);
  EXPECT_EQ(body_of(single_resp), content);

  // Empty 0-byte file succeeds with 200 OK and Content-Length: 0.
  const auto empty_resp = raw_request(port, "GET", "/api/v1/file-transfer/" + empty_offer->id);
  EXPECT_TRUE(empty_resp.starts_with("HTTP/1.1 200")) << empty_resp.substr(0, 200);
  EXPECT_EQ(body_of(empty_resp), "");

  // Disabled clipboard_sync returns 403.
  config::input.clipboard_sync = false;
  const auto disabled_resp = raw_request(port, "GET", path);
  EXPECT_TRUE(disabled_resp.starts_with("HTTP/1.1 403")) << disabled_resp.substr(0, 200);
}

TEST_F(ClipboardFileOfferTest, LargeOfferFrameFallsBackToKind3BlobRefAndResolves) {
  const auto big_dir = root / "many_files";
  fs::create_directories(big_dir);
  // Create enough files with ~75-char names so the offer JSON exceeds the 60 KB inline threshold.
  const std::string prefix(70, 'f');
  for (int i = 0; i < 650; ++i) {
    write_file(big_dir / (prefix + "_" + std::to_string(i) + ".txt"), "x");
  }

  std::vector<std::uint8_t> frame;
  const auto res = clipboard_file_offer::build_clipboard_offer_frame({utf8(big_dir)}, frame, "clipboard");
  ASSERT_TRUE(res.offer.has_value()) << res.error;
  ASSERT_FALSE(frame.empty());

  const auto decoded = clipboard::decode_frame(
    std::string_view(reinterpret_cast<const char *>(frame.data()), frame.size())
  );
  ASSERT_TRUE(decoded.has_value());
  EXPECT_EQ(decoded->kind, clipboard::kind_e::ref);
  EXPECT_EQ(decoded->token, 0U);

  const auto ref_meta = nlohmann::json::parse(decoded->payload);
  EXPECT_EQ(ref_meta.at("mime"), clipboard::file_offer_mime);
  EXPECT_GT(ref_meta.at("size").get<std::size_t>(), clipboard::inline_threshold_bytes);

  const auto resolved = clipboard::resolve_ref_frame(decoded->payload);
  ASSERT_TRUE(resolved.has_value());
  EXPECT_EQ(resolved->kind, clipboard::kind_e::file_offer);

  const std::string_view offer_view(reinterpret_cast<const char *>(resolved->bytes.data()), resolved->bytes.size());
  const auto parsed = clipboard_file_pull::parse_inbound_offer(offer_view);
  ASSERT_TRUE(parsed.offer.has_value()) << parsed.error;
  EXPECT_EQ(parsed.offer->id, res.offer->id);
  EXPECT_EQ(parsed.offer->entries.size(), 651U);
  EXPECT_TRUE(clipboard_file_offer::open_entry(res.offer->id, "1").file.valid());
}

TEST_F(ClipboardFileOfferTest, DownloadChunkSenderRefreshesConnectionTimeoutPerChunk) {
  std::string content(clipboard_file_offer::kDownloadChunkBytes * 2 + 17, 'Z');
  write_file(root / "streamed.bin", content);
  const auto offer = clipboard_file_offer::register_paths({utf8(root / "streamed.bin")}, "clipboard").offer;
  ASSERT_TRUE(offer);
  auto prep = clipboard_file_offer::prepare_http_download(offer->id, "0", std::nullopt);
  ASSERT_TRUE(prep.ready);

  struct fake_response_t {
    int timeout_resets = 0;
    bool close_connection_after_response = false;
    std::string written;

    void reset_timeout() {
      ++timeout_resets;
    }
    void write(const char *data, std::streamsize n) {
      written.append(data, static_cast<std::size_t>(n));
    }
    void send(std::function<void(int)> cb) {
      cb(0);
    }
  };

  auto fake_resp = std::make_shared<fake_response_t>();
  auto state = std::make_shared<clipboard_file_offer::detail::download_stream_state_t>();
  state->file = std::move(prep.file);
  state->buffer.resize(clipboard_file_offer::kDownloadChunkBytes);
  state->offset = 0;
  state->remaining = prep.remaining;

  auto sender = std::make_shared<clipboard_file_offer::detail::download_chunk_sender_t<std::shared_ptr<fake_response_t>>>();
  sender->weak_response = fake_resp;
  sender->state = std::move(state);
  sender->on_sent(0);

  EXPECT_EQ(fake_resp->written, content);
  EXPECT_EQ(fake_resp->timeout_resets, 3);
  EXPECT_FALSE(fake_resp->close_connection_after_response);
}

#ifdef __APPLE__
TEST_F(ClipboardFileOfferTest, ExtractsMacOsPasteboardFileUrlsIncludingFileReferenceUrls) {
  const auto p1 = utf8(root / "a.txt");
  const auto p2 = utf8(root / "dir");

  const auto normal = clipboard_file_offer::test_extract_pasteboard_file_paths({p1, p2}, false);
  if (!normal) {
    GTEST_SKIP() << "NSPasteboard daemon unavailable in this headless environment";
  }
  ASSERT_EQ(normal->size(), 2U);
  EXPECT_EQ(fs::weakly_canonical((*normal)[0]), fs::weakly_canonical(root / "a.txt"));
  EXPECT_EQ(fs::weakly_canonical((*normal)[1]), fs::weakly_canonical(root / "dir"));

  const auto file_refs = clipboard_file_offer::test_extract_pasteboard_file_paths({p1}, true);
  ASSERT_TRUE(file_refs.has_value());
  ASSERT_EQ(file_refs->size(), 1U);
  EXPECT_EQ(fs::weakly_canonical((*file_refs)[0]), fs::weakly_canonical(root / "a.txt"));
}
#endif

namespace {
  class ClipboardFilePullTest: public testing::Test {
  protected:
    SimpleWeb::Server<SimpleWeb::HTTP> server;
    std::thread listener;
    unsigned short port = 0;
    bool previous_sync = false;
    std::string session_client = "client-uuid-7";
    fs::path staging_root;

    std::mutex mu;
    std::condition_variable cv;
    std::deque<std::pair<std::uint64_t, std::vector<std::uint8_t>>> sent;

    void SetUp() override {
      previous_sync = config::input.clipboard_sync;
      config::input.clipboard_sync = true;
      staging_root = fs::temp_directory_path() / ("lumen_cb_stage_test_" + std::to_string(std::random_device {}()));

      clipboard_file_pull::set_hooks({
        [this](std::uint64_t sid) -> std::optional<std::string> {
          if (sid == 7) {
            return session_client;
          }
          return std::nullopt;
        },
        [this](std::uint64_t sid, std::vector<std::uint8_t> payload) {
          std::lock_guard lk(mu);
          sent.emplace_back(sid, std::move(payload));
          cv.notify_all();
        },
        {},
        true,
      });

      clipboard_file_pull::register_chunk_route(server, [this](const auto &) {
        return session_client;
      });
      server.config.address = "127.0.0.1";
      server.config.port = 0;
      std::promise<unsigned short> ready;
      auto bound = ready.get_future();
      listener = std::thread([&]() {
        server.start([&](unsigned short p) {
          ready.set_value(p);
        });
      });
      ASSERT_EQ(bound.wait_for(10s), std::future_status::ready);
      port = bound.get();
    }

    void TearDown() override {
      clipboard_file_pull::clear();
      server.stop();
      if (listener.joinable()) {
        listener.join();
      }
      clipboard_file_pull::set_hooks({});
      std::error_code ec;
      fs::remove_all(staging_root, ec);
      config::input.clipboard_sync = previous_sync;
    }

    std::pair<std::uint64_t, nlohmann::json> next_pull_frame() {
      std::unique_lock lk(mu);
      EXPECT_TRUE(cv.wait_for(lk, 5s, [this]() {
        return !sent.empty();
      }));
      if (sent.empty()) {
        return {};
      }
      auto [sid, frame] = std::move(sent.front());
      sent.pop_front();
      EXPECT_EQ(frame[0], 1);
      EXPECT_EQ(frame[1], clipboard_file_pull::kKindPull);
      return {sid, nlohmann::json::parse(frame.begin() + 10, frame.end())};
    }

    std::string post_chunk(const std::string &ticket, const std::string &body, const std::string &headers = {}) {
      return raw_request(port, "POST", "/api/v1/file-transfer/chunk/" + ticket, body, headers);
    }
  };
}  // namespace

TEST_F(ClipboardFilePullTest, ParsesValidAndRejectsUnsafeInboundOffers) {
  const std::string valid_json = R"({
    "version": 2,
    "id": "0b5e3a8c1d2f4a6b8c9d0e1f2a3b4c5d0b5e3a8c1d2f4a6b8c9d0e1f2a3b4c5d",
    "type": "files",
    "files": [
      {"path": "bundle", "size": 0, "dir": true, "mtime": 1700000000},
      {"path": "bundle/hello.txt", "size": 5, "dir": false, "mtime": 1700000000}
    ]
  })";
  const auto parsed = clipboard_file_pull::parse_inbound_offer(valid_json);
  ASSERT_TRUE(parsed.offer) << parsed.error;
  EXPECT_EQ(parsed.offer->entries.size(), 2U);
  EXPECT_EQ(parsed.offer->total_size, 5U);

  const std::string traversal_json = R"({
    "id": "0b5e3a8c1d2f4a6b8c9d0e1f2a3b4c5d0b5e3a8c1d2f4a6b8c9d0e1f2a3b4c5d",
    "files": [{"path": "bundle/../../escape.txt", "size": 5, "dir": false}]
  })";
  EXPECT_FALSE(clipboard_file_pull::parse_inbound_offer(traversal_json).offer.has_value());

  const std::string conflict_json = R"({
    "id": "0b5e3a8c1d2f4a6b8c9d0e1f2a3b4c5d0b5e3a8c1d2f4a6b8c9d0e1f2a3b4c5d",
    "files": [
      {"path": "item", "size": 5, "dir": false},
      {"path": "item/child.txt", "size": 5, "dir": false}
    ]
  })";
  EXPECT_FALSE(clipboard_file_pull::parse_inbound_offer(conflict_json).offer.has_value());
}

TEST_F(ClipboardFilePullTest, StagesInboundOfferViaKind5PullAndChunkRoute) {
  const std::string id = "0b5e3a8c1d2f4a6b8c9d0e1f2a3b4c5d0b5e3a8c1d2f4a6b8c9d0e1f2a3b4c5d";
  const std::string offer_json = nlohmann::json {
    {"version", 2},
    {"id", id},
    {"type", "files"},
    {"files", {
      {{"path", "docs"}, {"size", 0}, {"dir", true}},
      {{"path", "docs/readme.txt"}, {"size", 11}, {"dir", false}},
    }},
  }.dump();

  const auto parsed = clipboard_file_pull::parse_inbound_offer(offer_json);
  ASSERT_TRUE(parsed.offer) << parsed.error;

  auto stage_fut = std::async(std::launch::async, [&]() {
    return clipboard_file_pull::stage_inbound_offer(7, *parsed.offer, staging_root);
  });

  const auto [sid, pull_req] = next_pull_frame();
  EXPECT_EQ(sid, 7U);
  EXPECT_EQ(pull_req["id"], id);
  EXPECT_EQ(pull_req["index"], 1);
  EXPECT_EQ(pull_req["offset"], 0);
  EXPECT_EQ(pull_req["length"], 11);

  const auto ticket = pull_req["ticket"].get<std::string>();
  const auto resp = post_chunk(ticket, "hello lumen");
  EXPECT_TRUE(resp.starts_with("HTTP/1.1 204")) << resp;

  // Ticket is single-use.
  EXPECT_TRUE(post_chunk(ticket, "again").starts_with("HTTP/1.1 404"));

  const auto staged = stage_fut.get();
  ASSERT_TRUE(staged.ok) << staged.error;
  ASSERT_EQ(staged.top_level_paths.size(), 1U);

  std::ifstream ifs(staged.offer_dir / "docs" / "readme.txt", std::ios::binary);
  const std::string disk_bytes((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
  EXPECT_EQ(disk_bytes, "hello lumen");
}

TEST_F(ClipboardFilePullTest, EnforcesClientIdentityErrorsAndSessionStopCancellation) {
  const std::string id = "0b5e3a8c1d2f4a6b8c9d0e1f2a3b4c5d0b5e3a8c1d2f4a6b8c9d0e1f2a3b4c5d";

  // Wrong client identity leaves ticket intact and gets 404.
  auto fut1 = std::async(std::launch::async, [&]() {
    return clipboard_file_pull::pull_chunk_sync(7, id, 0, 0, 4);
  });
  const auto ticket1 = next_pull_frame().second["ticket"].get<std::string>();
  const auto mismatch_reply = clipboard_file_pull::handle_chunk_request("wrong-uuid", ticket1, std::nullopt, "abcd");
  EXPECT_EQ(mismatch_reply.status, 404);
  EXPECT_EQ(clipboard_file_pull::pending_count(), 1U);

  // Ending session 7 cancels waiting ticket immediately with no_session.
  clipboard_file_pull::session_stopped(7);
  const auto res1 = fut1.get();
  EXPECT_FALSE(res1.ok);
  EXPECT_EQ(res1.status, 410);
  EXPECT_EQ(res1.error, "no_session");
  EXPECT_EQ(clipboard_file_pull::pending_count(), 0U);

  // Client error header propagates to pull caller.
  auto fut2 = std::async(std::launch::async, [&]() {
    return clipboard_file_pull::pull_chunk_sync(7, id, 0, 0, 4);
  });
  const auto ticket2 = next_pull_frame().second["ticket"].get<std::string>();
  const auto err_reply = post_chunk(ticket2, "", "X-File-Transfer-Error: changed\r\n");
  EXPECT_TRUE(err_reply.starts_with("HTTP/1.1 204"));
  const auto res2 = fut2.get();
  EXPECT_FALSE(res2.ok);
  EXPECT_EQ(res2.status, 502);
  EXPECT_EQ(res2.error, "changed");
}

TEST_F(ClipboardFilePullTest, CancelRemovesPendingTicketAndBusyCallbackDoesNotDeadlock) {
  const std::string id = "0b5e3a8c1d2f4a6b8c9d0e1f2a3b4c5d0b5e3a8c1d2f4a6b8c9d0e1f2a3b4c5d";

  // Cancelling pull_chunk_sync removes the ticket from g_pending immediately.
  std::atomic_bool cancel {false};
  auto fut = std::async(std::launch::async, [&]() {
    return clipboard_file_pull::pull_chunk_sync(7, id, 0, 0, 16, &cancel);
  });
  (void) next_pull_frame();
  EXPECT_EQ(clipboard_file_pull::pending_count(), 1U);
  cancel.store(true, std::memory_order_release);
  const auto cancelled = fut.get();
  EXPECT_FALSE(cancelled.ok);
  EXPECT_EQ(cancelled.status, 503);
  EXPECT_EQ(cancelled.error, "cancelled");
  EXPECT_EQ(clipboard_file_pull::pending_count(), 0U);

  // Fill kMaxPending tickets, then verify 503 busy callback can safely re-enter pending_count() without deadlocking.
  for (std::size_t i = 0; i < clipboard_file_pull::kMaxPending; ++i) {
    const auto ticket = clipboard_file_pull::request_chunk(7, id, 0, 0, 16, [](clipboard_file_pull::chunk_result_t) {});
    ASSERT_FALSE(ticket.empty());
  }
  EXPECT_EQ(clipboard_file_pull::pending_count(), clipboard_file_pull::kMaxPending);

  bool busy_called = false;
  std::size_t observed_pending = 0;
  int observed_status = 0;
  const auto rejected_ticket = clipboard_file_pull::request_chunk(
    7,
    id,
    0,
    0,
    16,
    [&](clipboard_file_pull::chunk_result_t res) {
      busy_called = true;
      observed_status = res.status;
      observed_pending = clipboard_file_pull::pending_count();
    }
  );
  EXPECT_TRUE(rejected_ticket.empty());
  EXPECT_TRUE(busy_called);
  EXPECT_EQ(observed_status, 503);
  EXPECT_EQ(observed_pending, clipboard_file_pull::kMaxPending);
}

TEST_F(ClipboardFilePullTest, RejectsOversizedChunkedBodyBeforeCopyingContent) {
  const std::string ticket = "0123456789abcdef0123456789abcdef";
  boost::asio::io_context io;
  boost::asio::ip::tcp::socket socket(io);
  socket.connect({boost::asio::ip::make_address("127.0.0.1"), port});

  // Send a Transfer-Encoding: chunked body exceeding kMaxChunk (4 MiB + 16 bytes) without Content-Length.
  const std::string header =
    "POST /api/v1/file-transfer/chunk/" + ticket + " HTTP/1.1\r\n"
    "Host: localhost\r\n"
    "Connection: close\r\n"
    "Transfer-Encoding: chunked\r\n\r\n";
  boost::asio::write(socket, boost::asio::buffer(header));

  const std::size_t chunk_sz = 1024 * 1024;
  const std::string chunk_hdr = "100000\r\n";
  const std::string chunk_data(chunk_sz, 'A');
  for (int i = 0; i < 4; ++i) {
    boost::asio::write(socket, boost::asio::buffer(chunk_hdr));
    boost::asio::write(socket, boost::asio::buffer(chunk_data));
    boost::asio::write(socket, boost::asio::buffer("\r\n", 2));
  }
  const std::string tail = "10\r\n0123456789abcdef\r\n0\r\n\r\n";
  boost::asio::write(socket, boost::asio::buffer(tail));

  std::string response;
  std::array<char, 4096> buffer {};
  boost::system::error_code error;
  do {
    const auto n = socket.read_some(boost::asio::buffer(buffer), error);
    response.append(buffer.data(), n);
  } while (!error);

  EXPECT_TRUE(response.starts_with("HTTP/1.1 413")) << response.substr(0, 200);
}
