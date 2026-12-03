/**
 * @file tests/unit/test_file_transfer.cpp
 * @brief Unit tests for sandboxed Web UI file transfer (browsing, chunked upload, download validation).
 */

#include "src/file_transfer.h"
#include "tests/tests_common.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace {
  class FileTransferTest: public ::testing::Test {
  protected:
    void SetUp() override {
      const auto uniq = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
      base_tmp_ = fs::temp_directory_path() / ("lumen_ft_test_" + uniq);
      root_dir_ = base_tmp_ / "home";
      outside_dir_ = base_tmp_ / "outside";
      fs::create_directories(root_dir_ / "Downloads");
      fs::create_directories(root_dir_ / "Desktop");
      fs::create_directories(root_dir_ / ".ssh");
      fs::create_directories(root_dir_ / ".config" / "sunshine");
      fs::create_directories(root_dir_ / "Library" / "Keychains");
      fs::create_directories(outside_dir_);

      write_text(root_dir_ / ".ssh" / "id_ed25519", "secret-key");
      write_text(root_dir_ / ".config" / "sunshine" / "sunshine_state.json", "{\"paired\":true}");
      write_text(outside_dir_ / "outside.txt", "forbidden");
    }

    void TearDown() override {
      std::error_code ec;
      fs::remove_all(base_tmp_, ec);
    }

    static void write_text(const fs::path &p, const std::string &content) {
      std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
      ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
    }

    static std::string read_text(const fs::path &p) {
      std::ifstream ifs(p, std::ios::binary);
      return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    }

    fs::path base_tmp_;
    fs::path root_dir_;
    fs::path outside_dir_;
  };
}  // namespace

TEST_F(FileTransferTest, FilenameValidationAndContentDisposition) {
  EXPECT_TRUE(file_transfer::is_valid_filename("季度总结 2026.docx"));
  EXPECT_TRUE(file_transfer::is_valid_filename("budget_v2.xlsx"));
  EXPECT_FALSE(file_transfer::is_valid_filename(""));
  EXPECT_FALSE(file_transfer::is_valid_filename("."));
  EXPECT_FALSE(file_transfer::is_valid_filename(".."));
  EXPECT_FALSE(file_transfer::is_valid_filename("../escape.pdf"));
  EXPECT_FALSE(file_transfer::is_valid_filename("sub/file.pdf"));
  EXPECT_FALSE(file_transfer::is_valid_filename("sub\\file.pdf"));
  EXPECT_FALSE(file_transfer::is_valid_filename(".lumen_upload_abc.part"));
  EXPECT_FALSE(file_transfer::is_valid_filename(std::string("bad\nname.txt")));

  const auto cd = file_transfer::content_disposition_attachment("项目方案.pdf");
  EXPECT_NE(cd.find("attachment; filename=\""), std::string::npos);
  EXPECT_NE(cd.find("filename*=UTF-8''%E9%A1%B9%E7%9B%AE%E6%96%B9%E6%A1%88.pdf"), std::string::npos);
}

TEST_F(FileTransferTest, ListDirectoryDefaultsAndFiltersSensitiveAndHidden) {
  const auto default_webplay = root_dir_ / "Downloads" / "lumen" / "webplay";
  fs::create_directories(default_webplay);
  write_text(default_webplay / "older.pdf", "old");
  const auto older_time = fs::file_time_type::clock::now() - 5min;
  fs::last_write_time(default_webplay / "older.pdf", older_time);

  write_text(default_webplay / "newer.docx", "new-content");
  write_text(default_webplay / ".hidden.txt", "secret-dot");
  write_text(default_webplay / ".lumen_upload_1234.part", "staging");

  file_transfer::transfer_service_t svc(root_dir_);
  const auto res = svc.list_directory("", false);
  ASSERT_EQ(res.http_status, 200);
  EXPECT_TRUE(res.body["status"].get<bool>());
  EXPECT_EQ(res.body["relPath"].get<std::string>(), "Downloads/lumen/webplay");
  EXPECT_EQ(res.body["defaultUploadRelPath"].get<std::string>(), "Downloads/lumen/webplay");
  EXPECT_FALSE(res.body["isCustomDefaultDir"].get<bool>());

  const auto &entries = res.body["entries"];
  ASSERT_EQ(entries.size(), 2u);
  EXPECT_EQ(entries[0]["name"].get<std::string>(), "newer.docx");
  EXPECT_EQ(entries[1]["name"].get<std::string>(), "older.pdf");

  // With include_hidden=true, .hidden.txt appears but .lumen_upload_*.part stays hidden.
  const auto res_hidden = svc.list_directory("Downloads/lumen/webplay", true);
  ASSERT_EQ(res_hidden.http_status, 200);
  EXPECT_EQ(res_hidden.body["entries"].size(), 3u);

  // Listing home with include_hidden=true must still hide .ssh, .config/sunshine is inside .config.
  const auto home_hidden = svc.list_directory("~", true);
  ASSERT_EQ(home_hidden.http_status, 200);
  for (const auto &entry : home_hidden.body["entries"]) {
    EXPECT_NE(entry["name"].get<std::string>(), ".ssh");
  }
}

TEST_F(FileTransferTest, AutoCreatesDefaultSubdirAndSupportsCustomDefaultDir) {
  file_transfer::transfer_service_t svc(root_dir_);

  // Built-in Downloads/lumen/webplay does not exist yet; first browse/upload auto-creates it.
  const auto expected_default = root_dir_ / "Downloads" / "lumen" / "webplay";
  EXPECT_FALSE(fs::exists(expected_default));

  const auto list_res = svc.list_directory("", false);
  ASSERT_EQ(list_res.http_status, 200);
  EXPECT_TRUE(fs::is_directory(expected_default));
  EXPECT_EQ(list_res.body["relPath"].get<std::string>(), "Downloads/lumen/webplay");

  // Reject custom default directories outside root or inside sensitive directories.
  EXPECT_EQ(svc.set_default_dir("../outside").http_status, 403);
  EXPECT_EQ(svc.set_default_dir(outside_dir_.string()).http_status, 403);
  EXPECT_EQ(svc.set_default_dir("~/.config/sunshine").http_status, 403);
  EXPECT_EQ(svc.set_default_dir("~/.ssh/keys").http_status, 403);

  // Set a non-existent custom folder under ~/Desktop; it should be auto-created and become default.
  const auto set_res = svc.set_default_dir("~/Desktop/office_inbox");
  ASSERT_EQ(set_res.http_status, 200);
  EXPECT_TRUE(fs::is_directory(root_dir_ / "Desktop" / "office_inbox"));
  EXPECT_EQ(set_res.body["defaultUploadRelPath"].get<std::string>(), "Desktop/office_inbox");
  EXPECT_EQ(set_res.body["configValue"].get<std::string>(), "~/Desktop/office_inbox");
  EXPECT_TRUE(set_res.body["isCustomDefaultDir"].get<bool>());

  // Uploading with empty dir should now land inside ~/Desktop/office_inbox.
  const std::string doc = "meeting notes";
  const auto up = svc.init_upload("", "notes.docx", doc.size());
  ASSERT_EQ(up.http_status, 200);
  const auto uid = up.body["uploadId"].get<std::string>();
  ASSERT_EQ(svc.write_chunk(uid, 0, doc.data(), doc.size()).http_status, 200);
  const auto fin = svc.finish_upload(uid);
  ASSERT_EQ(fin.http_status, 200);
  EXPECT_EQ(fin.body["relPath"].get<std::string>(), "Desktop/office_inbox/notes.docx");
  EXPECT_EQ(read_text(root_dir_ / "Desktop" / "office_inbox" / "notes.docx"), doc);

  // Resetting with empty string restores built-in ~/Downloads/lumen/webplay.
  const auto reset_res = svc.set_default_dir("");
  ASSERT_EQ(reset_res.http_status, 200);
  EXPECT_EQ(reset_res.body["defaultUploadRelPath"].get<std::string>(), "Downloads/lumen/webplay");
  EXPECT_FALSE(reset_res.body["isCustomDefaultDir"].get<bool>());
}

TEST_F(FileTransferTest, BlocksTraversalSymlinkEscapeAndSensitiveDirectories) {
  std::error_code ec;
  fs::create_symlink(outside_dir_ / "outside.txt", root_dir_ / "Downloads" / "escape_link.txt", ec);
  ASSERT_FALSE(ec);
  fs::create_symlink(outside_dir_ / "does_not_exist.txt", root_dir_ / "Downloads" / "broken_link.txt", ec);
  ASSERT_FALSE(ec);

  file_transfer::transfer_service_t svc(root_dir_);

  EXPECT_EQ(svc.list_directory("../outside").http_status, 403);
  EXPECT_EQ(svc.list_directory(outside_dir_.string()).http_status, 403);
  EXPECT_EQ(svc.list_directory(".ssh").http_status, 403);
  EXPECT_EQ(svc.list_directory(".config/sunshine").http_status, 403);
  EXPECT_EQ(svc.list_directory("Library/Keychains").http_status, 403);

  EXPECT_EQ(svc.prepare_download((outside_dir_ / "outside.txt").string()).http_status, 403);
  EXPECT_EQ(svc.prepare_download("Downloads/escape_link.txt").http_status, 403);
  EXPECT_EQ(svc.prepare_download("Downloads/broken_link.txt").http_status, 403);
  EXPECT_EQ(svc.prepare_download(".config/sunshine/sunshine_state.json").http_status, 403);

  EXPECT_EQ(svc.init_upload(".config/sunshine", "evil.json", 16).http_status, 403);
  EXPECT_EQ(svc.init_upload(outside_dir_.string(), "evil.txt", 16).http_status, 403);
}

TEST_F(FileTransferTest, ChunkedUploadRetryDuplicateRenameAndDownload) {
  file_transfer::transfer_service_t svc(root_dir_, 1024 * 1024);

  const std::string payload = "Hello Lumen Office Document Content 0123456789!";
  const auto init = svc.init_upload("Downloads", "合同.pdf", payload.size());
  ASSERT_EQ(init.http_status, 200);
  const auto upload_id = init.body["uploadId"].get<std::string>();

  // Write chunk 1
  const std::size_t split = 15;
  const auto c1 = svc.write_chunk(upload_id, 0, payload.data(), split);
  ASSERT_EQ(c1.http_status, 200);
  EXPECT_EQ(c1.body["receivedBytes"].get<std::uint64_t>(), split);

  // Skipped offset must be rejected
  EXPECT_EQ(svc.write_chunk(upload_id, split + 5, "x", 1).http_status, 409);

  // Incomplete finish must be rejected
  EXPECT_EQ(svc.finish_upload(upload_id).http_status, 400);

  // Retry chunk 1 idempotently at offset 0
  const auto c1_retry = svc.write_chunk(upload_id, 0, payload.data(), split);
  ASSERT_EQ(c1_retry.http_status, 200);

  // Write chunk 2
  const auto c2 = svc.write_chunk(upload_id, split, payload.data() + split, payload.size() - split);
  ASSERT_EQ(c2.http_status, 200);
  EXPECT_EQ(c2.body["receivedBytes"].get<std::uint64_t>(), payload.size());

  const auto fin = svc.finish_upload(upload_id);
  ASSERT_EQ(fin.http_status, 200);
  EXPECT_EQ(fin.body["filename"].get<std::string>(), "合同.pdf");
  EXPECT_EQ(read_text(root_dir_ / "Downloads" / "合同.pdf"), payload);

  // Uploading same filename again must auto-rename without overwriting original
  const std::string payload2 = "Second version";
  const auto init2 = svc.init_upload("Downloads", "合同.pdf", payload2.size());
  ASSERT_EQ(init2.http_status, 200);
  const auto id2 = init2.body["uploadId"].get<std::string>();
  ASSERT_EQ(svc.write_chunk(id2, 0, payload2.data(), payload2.size()).http_status, 200);
  const auto fin2 = svc.finish_upload(id2);
  ASSERT_EQ(fin2.http_status, 200);
  EXPECT_EQ(fin2.body["filename"].get<std::string>(), "合同 (1).pdf");
  EXPECT_EQ(read_text(root_dir_ / "Downloads" / "合同.pdf"), payload);
  EXPECT_EQ(read_text(root_dir_ / "Downloads" / "合同 (1).pdf"), payload2);

  // Prepare download succeeds for uploaded file
  const auto dl = svc.prepare_download("Downloads/合同.pdf");
  EXPECT_TRUE(dl.ok);
  EXPECT_EQ(dl.size, payload.size());
  EXPECT_EQ(dl.filename, "合同.pdf");
}

TEST_F(FileTransferTest, EmptyFileSizeLimitAbortAndExpiryCleanup) {
  file_transfer::transfer_service_t svc(root_dir_, 64, 15ms);

  // Exceeds max_file_size -> 413
  EXPECT_EQ(svc.init_upload("Downloads", "big.pptx", 65).http_status, 413);

  // 0-byte empty file upload works
  const auto empty_init = svc.init_upload("Downloads", "empty.txt", 0);
  ASSERT_EQ(empty_init.http_status, 200);
  const auto empty_fin = svc.finish_upload(empty_init.body["uploadId"].get<std::string>());
  ASSERT_EQ(empty_fin.http_status, 200);
  EXPECT_TRUE(fs::exists(root_dir_ / "Downloads" / "empty.txt"));
  EXPECT_EQ(fs::file_size(root_dir_ / "Downloads" / "empty.txt"), 0u);

  // Abort removes .part file
  const auto ab_init = svc.init_upload("Downloads", "cancelled.docx", 10);
  ASSERT_EQ(ab_init.http_status, 200);
  const auto ab_id = ab_init.body["uploadId"].get<std::string>();
  const auto ab_part = root_dir_ / "Downloads" / (".lumen_upload_" + ab_id + ".part");
  EXPECT_TRUE(fs::exists(ab_part));
  ASSERT_EQ(svc.abort_upload(ab_id).http_status, 200);
  EXPECT_FALSE(fs::exists(ab_part));

  // Expired session is pruned along with its .part file
  const auto exp_init = svc.init_upload("Downloads", "stale.pdf", 10);
  ASSERT_EQ(exp_init.http_status, 200);
  const auto exp_id = exp_init.body["uploadId"].get<std::string>();
  const auto exp_part = root_dir_ / "Downloads" / (".lumen_upload_" + exp_id + ".part");
  EXPECT_TRUE(fs::exists(exp_part));
  std::this_thread::sleep_for(30ms);
  EXPECT_EQ(svc.prune_expired(), 1u);
  EXPECT_FALSE(fs::exists(exp_part));
}
