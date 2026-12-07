/**
 * @file tests/unit/test_web_files.cpp
 * @brief Unit tests for sandboxed Web UI file transfer (/api/files) including Windows safety checks.
 */

#include "src/web_files/web_files.h"

#ifdef _WIN32
  #include <windows.h>
  #ifndef SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE
    #define SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE 0x2
  #endif
#endif

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace {
  bool
  create_test_file_symlink(const fs::path &target, const fs::path &link, std::error_code &ec) {
#ifdef _WIN32
    // MinGW libstdc++ std::filesystem::create_symlink returns ENOSYS; call Win32 directly.
    if (CreateSymbolicLinkW(link.c_str(), target.c_str(), SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE) != 0) {
      ec.clear();
      return true;
    }
    DWORD err = GetLastError();
    if (err == ERROR_INVALID_PARAMETER) {
      if (CreateSymbolicLinkW(link.c_str(), target.c_str(), 0) != 0) {
        ec.clear();
        return true;
      }
      err = GetLastError();
    }
    ec = std::error_code(static_cast<int>(err), std::system_category());
    return false;
#else
    fs::create_symlink(target, link, ec);
    return !ec;
#endif
  }

  class WebFilesTest: public ::testing::Test {
  protected:
    void
    SetUp() override {
      const auto uniq = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
      base_tmp_ = fs::temp_directory_path() / ("sunshine_wf_test_" + uniq);
      root_dir_ = base_tmp_ / "home";
      outside_dir_ = base_tmp_ / "outside";
      fs::create_directories(root_dir_ / "Downloads");
      fs::create_directories(root_dir_ / "Desktop");
      fs::create_directories(root_dir_ / ".ssh");
      fs::create_directories(root_dir_ / ".config" / "sunshine");
      fs::create_directories(root_dir_ / "Library" / "Keychains");
      fs::create_directories(root_dir_ / "AppData" / "Roaming" / "Sunshine");
      fs::create_directories(root_dir_ / "AppData" / "Local");
      fs::create_directories(outside_dir_);

      write_text(root_dir_ / ".ssh" / "id_ed25519", "secret-key");
      write_text(root_dir_ / ".config" / "sunshine" / "sunshine_state.json", "{\"paired\":true}");
      write_text(root_dir_ / "AppData" / "Roaming" / "Sunshine" / "sunshine_state.json", "{\"paired\":true}");
      write_text(outside_dir_ / "outside.txt", "forbidden");
    }

    void
    TearDown() override {
      std::error_code ec;
      fs::remove_all(base_tmp_, ec);
    }

    static void
    write_text(const fs::path &p, const std::string &content) {
      std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
      ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
    }

    static std::string
    read_text(const fs::path &p) {
      std::ifstream ifs(p, std::ios::binary);
      return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    }

    fs::path base_tmp_;
    fs::path root_dir_;
    fs::path outside_dir_;
  };
}  // namespace

TEST_F(WebFilesTest, FilenameValidationWindowsReservedAndContentDisposition) {
  EXPECT_TRUE(web_files::is_valid_filename("季度总结 2026.docx"));
  EXPECT_TRUE(web_files::is_valid_filename("budget_v2.xlsx"));
  EXPECT_FALSE(web_files::is_valid_filename(""));
  EXPECT_FALSE(web_files::is_valid_filename("."));
  EXPECT_FALSE(web_files::is_valid_filename(".."));
  EXPECT_FALSE(web_files::is_valid_filename("../escape.pdf"));
  EXPECT_FALSE(web_files::is_valid_filename("sub/file.pdf"));
  EXPECT_FALSE(web_files::is_valid_filename("sub\\file.pdf"));
  EXPECT_FALSE(web_files::is_valid_filename(".lumen_upload_abc.part"));
  EXPECT_FALSE(web_files::is_valid_filename(std::string("bad\nname.txt")));

  // Windows reserved names, ADS colons, forbidden characters, trailing spaces/dots
  EXPECT_FALSE(web_files::is_valid_filename("CON"));
  EXPECT_FALSE(web_files::is_valid_filename("nul.txt"));
  EXPECT_FALSE(web_files::is_valid_filename("COM1.log"));
  EXPECT_FALSE(web_files::is_valid_filename("lpt9"));
  EXPECT_FALSE(web_files::is_valid_filename("bad:stream.txt"));
  EXPECT_FALSE(web_files::is_valid_filename("trailing."));
  EXPECT_FALSE(web_files::is_valid_filename("trailing "));
  EXPECT_FALSE(web_files::is_valid_filename("a<b.txt"));

  const auto cd = web_files::content_disposition_attachment("项目方案.pdf");
  EXPECT_NE(cd.find("attachment; filename=\""), std::string::npos);
  EXPECT_NE(cd.find("filename*=UTF-8''%E9%A1%B9%E7%9B%AE%E6%96%B9%E6%A1%88.pdf"), std::string::npos);
}

TEST_F(WebFilesTest, ResolvesDefaultRootPrioritizingUserProfile) {
  const fs::path p_user = root_dir_ / "Desktop";
  const fs::path p_home = root_dir_ / "Downloads";
  EXPECT_EQ(
    web_files::resolve_default_root_from_env(p_user.string(), "C:", "\\ignored", p_home.string(), {}),
    fs::weakly_canonical(p_user));

  // Fallback to HOMEDRIVE+HOMEPATH before POSIX HOME when USERPROFILE is empty
  const fs::path drive_combined = fs::weakly_canonical(p_home);
  EXPECT_EQ(
    web_files::resolve_default_root_from_env("", "", "", p_home.string(), {}),
    drive_combined);
}

TEST_F(WebFilesTest, ListDirectoryDefaultsAndFiltersSensitiveAndHidden) {
  const auto default_webplay = root_dir_ / "Downloads" / "lumen" / "webplay";
  fs::create_directories(default_webplay);
  write_text(default_webplay / "older.pdf", "old");
  const auto older_time = fs::file_time_type::clock::now() - 5min;
  fs::last_write_time(default_webplay / "older.pdf", older_time);

  write_text(default_webplay / "newer.docx", "new-content");
  write_text(default_webplay / ".hidden.txt", "secret-dot");
  write_text(default_webplay / ".lumen_upload_1234.part", "staging");

  web_files::transfer_service_t svc(root_dir_);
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

  const auto res_hidden = svc.list_directory("Downloads/lumen/webplay", true);
  ASSERT_EQ(res_hidden.http_status, 200);
  EXPECT_EQ(res_hidden.body["entries"].size(), 3u);

  const auto home_hidden = svc.list_directory("~", true);
  ASSERT_EQ(home_hidden.http_status, 200);
  for (const auto &entry : home_hidden.body["entries"]) {
    EXPECT_NE(entry["name"].get<std::string>(), ".ssh");
  }
}

TEST_F(WebFilesTest, AutoCreatesDefaultSubdirAndSupportsCustomDefaultDir) {
  web_files::transfer_service_t svc(root_dir_);

  const auto expected_default = root_dir_ / "Downloads" / "lumen" / "webplay";
  EXPECT_FALSE(fs::exists(expected_default));

  const auto list_res = svc.list_directory("", false);
  ASSERT_EQ(list_res.http_status, 200);
  EXPECT_TRUE(fs::is_directory(expected_default));
  EXPECT_EQ(list_res.body["relPath"].get<std::string>(), "Downloads/lumen/webplay");

  EXPECT_EQ(svc.set_default_dir("../outside").http_status, 403);
  EXPECT_EQ(svc.set_default_dir(outside_dir_.string()).http_status, 403);
  EXPECT_EQ(svc.set_default_dir("~/.config/sunshine").http_status, 403);
  EXPECT_EQ(svc.set_default_dir("~/.ssh/keys").http_status, 403);
  EXPECT_EQ(svc.set_default_dir("~/AppData/Roaming/Sunshine").http_status, 403);
  EXPECT_EQ(svc.set_default_dir("~/Downloads/CON").http_status, 400);

  const auto set_res = svc.set_default_dir("~/Desktop/office_inbox");
  ASSERT_EQ(set_res.http_status, 200);
  EXPECT_TRUE(fs::is_directory(root_dir_ / "Desktop" / "office_inbox"));
  EXPECT_EQ(set_res.body["defaultUploadRelPath"].get<std::string>(), "Desktop/office_inbox");
  EXPECT_EQ(set_res.body["configValue"].get<std::string>(), "~/Desktop/office_inbox");
  EXPECT_TRUE(set_res.body["isCustomDefaultDir"].get<bool>());

  const std::string doc = "meeting notes";
  const auto up = svc.init_upload("", "notes.docx", doc.size());
  ASSERT_EQ(up.http_status, 200);
  const auto uid = up.body["uploadId"].get<std::string>();
  ASSERT_EQ(svc.write_chunk(uid, 0, doc.data(), doc.size()).http_status, 200);
  const auto fin = svc.finish_upload(uid);
  ASSERT_EQ(fin.http_status, 200);
  EXPECT_EQ(fin.body["relPath"].get<std::string>(), "Desktop/office_inbox/notes.docx");
  EXPECT_EQ(read_text(root_dir_ / "Desktop" / "office_inbox" / "notes.docx"), doc);

  const auto reset_res = svc.set_default_dir("");
  ASSERT_EQ(reset_res.http_status, 200);
  EXPECT_EQ(reset_res.body["defaultUploadRelPath"].get<std::string>(), "Downloads/lumen/webplay");
  EXPECT_FALSE(reset_res.body["isCustomDefaultDir"].get<bool>());
}

TEST_F(WebFilesTest, BlocksTraversalSymlinkEscapeAndSensitiveDirectories) {
  std::error_code ec1;
  std::error_code ec2;
  const bool symlinks_created =
    create_test_file_symlink(outside_dir_ / "outside.txt", root_dir_ / "Downloads" / "escape_link.txt", ec1) &&
    create_test_file_symlink(outside_dir_ / "does_not_exist.txt", root_dir_ / "Downloads" / "broken_link.txt", ec2);
#ifndef _WIN32
  ASSERT_TRUE(symlinks_created) << ec1.message() << " / " << ec2.message();
#else
  const DWORD win_err = static_cast<DWORD>(ec1 ? ec1.value() : ec2.value());
  if (!symlinks_created) {
    ASSERT_EQ(win_err, ERROR_PRIVILEGE_NOT_HELD) << ec1.message() << " / " << ec2.message();
  }
#endif

  web_files::transfer_service_t svc(root_dir_);

  EXPECT_EQ(svc.list_directory("../outside").http_status, 403);
  EXPECT_EQ(svc.list_directory(outside_dir_.string()).http_status, 403);
  EXPECT_EQ(svc.list_directory(".ssh").http_status, 403);
  EXPECT_EQ(svc.list_directory(".config/sunshine").http_status, 403);
  EXPECT_EQ(svc.list_directory("Library/Keychains").http_status, 403);
  EXPECT_EQ(svc.list_directory("AppData/Roaming/Sunshine").http_status, 403);

  EXPECT_EQ(svc.prepare_download((outside_dir_ / "outside.txt").string()).http_status, 403);
  if (symlinks_created) {
    EXPECT_EQ(svc.prepare_download("Downloads/escape_link.txt").http_status, 403);
    EXPECT_EQ(svc.prepare_download("Downloads/broken_link.txt").http_status, 403);
  }
  EXPECT_EQ(svc.prepare_download(".config/sunshine/sunshine_state.json").http_status, 403);
  EXPECT_EQ(svc.prepare_download("AppData/Roaming/Sunshine/sunshine_state.json").http_status, 403);

  EXPECT_EQ(svc.init_upload(".config/sunshine", "evil.json", 16).http_status, 403);
  EXPECT_EQ(svc.init_upload("AppData/Local", "evil.json", 16).http_status, 403);
  EXPECT_EQ(svc.init_upload("Downloads", "CON.txt", 16).http_status, 400);
  EXPECT_EQ(svc.init_upload(outside_dir_.string(), "evil.txt", 16).http_status, 403);

  // Dynamic sensitive path blocking (host-injected extra blocked paths and provider)
  const auto custom_tls = root_dir_ / "custom_tls";
  fs::create_directories(custom_tls);
  const auto custom_key = custom_tls / "server.key";
  const auto custom_cert = custom_tls / "server.crt";
  write_text(custom_key, "PRIVATE KEY");
  write_text(custom_cert, "CERTIFICATE");

  svc.set_extra_blocked_paths({ custom_key });
  EXPECT_EQ(svc.prepare_download("custom_tls/server.key").http_status, 403);
  EXPECT_EQ(svc.prepare_download("custom_tls/server.crt").http_status, 200);
  {
    const auto listed = svc.list_directory("custom_tls", true);
    ASSERT_EQ(listed.http_status, 200);
    ASSERT_EQ(listed.body["entries"].size(), 1u);
    EXPECT_EQ(listed.body["entries"][0]["name"].get<std::string>(), "server.crt");
  }

  svc.set_extra_blocked_paths({});
  EXPECT_FALSE(svc.has_extra_blocked_paths_provider());
  svc.set_extra_blocked_paths_provider([&]() {
    return std::vector<fs::path> { custom_key, custom_cert };
  });
  EXPECT_TRUE(svc.has_extra_blocked_paths_provider());
  EXPECT_EQ(svc.prepare_download("custom_tls/server.key").http_status, 403);
  EXPECT_EQ(svc.prepare_download("custom_tls/server.crt").http_status, 403);
  {
    const auto listed = svc.list_directory("custom_tls", true);
    ASSERT_EQ(listed.http_status, 200);
    EXPECT_TRUE(listed.body["entries"].empty());
  }
  svc.set_extra_blocked_paths_provider({});
  EXPECT_FALSE(svc.has_extra_blocked_paths_provider());
}

TEST_F(WebFilesTest, ChunkedUploadRetryDuplicateRenameAndDownload) {
  web_files::transfer_service_t svc(root_dir_, 1024 * 1024);

  const std::string payload = "Hello Sunshine WebFiles Document Content 0123456789!";
  const auto init = svc.init_upload("Downloads", "合同.pdf", payload.size());
  ASSERT_EQ(init.http_status, 200);
  const auto upload_id = init.body["uploadId"].get<std::string>();

  const std::size_t split = 15;
  const auto c1 = svc.write_chunk(upload_id, 0, payload.data(), split);
  ASSERT_EQ(c1.http_status, 200);
  EXPECT_EQ(c1.body["receivedBytes"].get<std::uint64_t>(), split);

  EXPECT_EQ(svc.write_chunk(upload_id, split + 5, "x", 1).http_status, 409);
  EXPECT_EQ(svc.finish_upload(upload_id).http_status, 400);

  const auto c1_retry = svc.write_chunk(upload_id, 0, payload.data(), split);
  ASSERT_EQ(c1_retry.http_status, 200);

  const auto c2 = svc.write_chunk(upload_id, split, payload.data() + split, payload.size() - split);
  ASSERT_EQ(c2.http_status, 200);
  EXPECT_EQ(c2.body["receivedBytes"].get<std::uint64_t>(), payload.size());

  const auto fin = svc.finish_upload(upload_id);
  ASSERT_EQ(fin.http_status, 200);
  EXPECT_EQ(fin.body["filename"].get<std::string>(), "合同.pdf");
  EXPECT_EQ(read_text(root_dir_ / "Downloads" / "合同.pdf"), payload);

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

  auto dl = svc.prepare_download("Downloads/合同.pdf");
  EXPECT_TRUE(dl.ok);
  EXPECT_EQ(dl.size, payload.size());
  EXPECT_EQ(dl.filename, "合同.pdf");
#ifndef _WIN32
  EXPECT_GE(dl.native_handle, 0);
#endif
}

TEST_F(WebFilesTest, EmptyFileSizeLimitAbortExpiryAndConcurrency) {
  web_files::transfer_service_t svc(root_dir_, 64, 15ms, 80ms);

  EXPECT_EQ(svc.init_upload("Downloads", "big.pptx", 65).http_status, 413);

  const auto empty_init = svc.init_upload("Downloads", "empty.txt", 0);
  ASSERT_EQ(empty_init.http_status, 200);
  const auto empty_fin = svc.finish_upload(empty_init.body["uploadId"].get<std::string>());
  ASSERT_EQ(empty_fin.http_status, 200);
  EXPECT_TRUE(fs::exists(root_dir_ / "Downloads" / "empty.txt"));
  EXPECT_EQ(fs::file_size(root_dir_ / "Downloads" / "empty.txt"), 0u);

  const auto ab_init = svc.init_upload("Downloads", "cancelled.docx", 10);
  ASSERT_EQ(ab_init.http_status, 200);
  const auto ab_id = ab_init.body["uploadId"].get<std::string>();
  const auto ab_part = root_dir_ / "Downloads" / (".lumen_upload_" + ab_id + ".part");
  EXPECT_TRUE(fs::exists(ab_part));
  ASSERT_EQ(svc.abort_upload(ab_id).http_status, 200);
  EXPECT_FALSE(fs::exists(ab_part));

  const auto exp_init = svc.init_upload("Downloads", "stale.pdf", 10);
  ASSERT_EQ(exp_init.http_status, 200);
  const auto exp_id = exp_init.body["uploadId"].get<std::string>();
  const auto exp_part = root_dir_ / "Downloads" / (".lumen_upload_" + exp_id + ".part");
  EXPECT_TRUE(fs::exists(exp_part));
  std::this_thread::sleep_for(30ms);
  EXPECT_EQ(svc.prune_expired(), 1u);
  EXPECT_FALSE(fs::exists(exp_part));

  EXPECT_EQ(svc.list_directory("Downloads\nfoo").http_status, 400);
  EXPECT_EQ(svc.prepare_download("Downloads/a\rb.txt").http_status, 400);
  EXPECT_EQ(svc.set_default_dir("Downloads/a#comment").http_status, 400);
}

TEST_F(WebFilesTest, ConcurrentInitFinishAndPruneHasNoAbBaDeadlock) {
  web_files::transfer_service_t svc(root_dir_, 1024 * 1024, 500ms);
  std::atomic<bool> stop { false };
  std::atomic<int> completed { 0 };

  auto worker = [&](int tid) {
    const std::string data = "worker-payload-" + std::to_string(tid);
    for (int i = 0; i < 40; ++i) {
      const auto init = svc.init_upload("Downloads", "concurrent.txt", data.size());
      if (init.http_status == 429) {
        std::this_thread::yield();
        continue;
      }
      ASSERT_EQ(init.http_status, 200);
      const auto uid = init.body["uploadId"].get<std::string>();
      const auto wr = svc.write_chunk(uid, 0, data.data(), data.size());
      ASSERT_EQ(wr.http_status, 200);
      const auto fin = svc.finish_upload(uid);
      ASSERT_EQ(fin.http_status, 200);
      EXPECT_EQ(read_text(fin.body["path"].get<std::string>()), data);
      ++completed;
    }
  };

  std::thread pruner([&]() {
    while (!stop.load()) {
      svc.prune_expired();
      std::this_thread::yield();
    }
  });

  std::vector<std::thread> workers;
  for (int t = 0; t < 4; ++t) {
    workers.emplace_back(worker, t);
  }
  for (auto &w : workers) {
    w.join();
  }
  stop.store(true);
  pruner.join();

  EXPECT_GT(completed.load(), 0);
}

TEST_F(WebFilesTest, RejectsUncDeviceCrossDriveAndOracleBeforeFilesystem) {
  web_files::transfer_service_t svc(root_dir_, 1024 * 1024);

  const std::vector<std::string> forbidden_paths {
    R"(\\attacker\share\file.txt)",
    "//attacker/share/file.txt",
    R"(\\?\C:\Windows\System32)",
    R"(\\.\PhysicalDrive0)",
    R"(\Windows\System32)",
    R"(Z:\definitely_missing_drive\file.txt)",
    "C:relative_drive_path",
    (outside_dir_ / "definitely_does_not_exist_oracle.txt").string(),
    "~/../../etc/passwd",
    R"(~\..\..\etc\passwd)",
  };

  for (const auto &bad : forbidden_paths) {
    EXPECT_EQ(svc.list_directory(bad).http_status, 403) << "list_directory failed for: " << bad;
    EXPECT_EQ(svc.prepare_download(bad).http_status, 403) << "prepare_download failed for: " << bad;
    EXPECT_EQ(svc.set_default_dir(bad).http_status, 403) << "set_default_dir failed for: " << bad;
    EXPECT_EQ(svc.init_upload(bad, "ok.txt", 4).http_status, 403) << "init_upload failed for: " << bad;
  }

  // Invalid UTF-8 must fail closed with 400
  const std::string bad_utf8("\xFF\xFE/test", 7);
  EXPECT_EQ(svc.list_directory(bad_utf8).http_status, 400);
  EXPECT_EQ(svc.prepare_download(bad_utf8).http_status, 400);
  EXPECT_EQ(svc.set_default_dir(bad_utf8).http_status, 400);
}

TEST_F(WebFilesTest, ReservedNamesDirSegmentsTildeBackslashAndConfigRollback) {
  web_files::transfer_service_t svc(root_dir_, 1024 * 1024);

  // Reserved Windows names including space-before-dot, CONIN$/CONOUT$, COM0/LPT0, and superscripts
  for (std::string_view reserved : { "CON .txt", "CONIN$", "CONOUT$", "CONIN$.txt", "COM0", "LPT0", "COM\xC2\xB9", "LPT\xC2\xB3" }) {
    EXPECT_FALSE(web_files::is_valid_filename(reserved)) << "should reject reserved filename: " << reserved;
    EXPECT_EQ(svc.init_upload("Downloads", reserved, 4).http_status, 400) << "init_upload should reject: " << reserved;
  }

  // Invalid directory segments rejected upfront with 400 (never 500)
  EXPECT_EQ(svc.set_default_dir("Downloads/bad<dir>").http_status, 400);
  EXPECT_EQ(svc.set_default_dir("Downloads/trailing.").http_status, 400);
  EXPECT_EQ(svc.set_default_dir("Downloads/CON .txt").http_status, 400);

  // Backslash tilde prefix (~\Downloads) is recognized and does not create a literal '~' folder
  const auto tilde_bs = svc.set_default_dir(R"(~\Downloads)");
  ASSERT_EQ(tilde_bs.http_status, 200);
  EXPECT_EQ(tilde_bs.body["defaultUploadRelPath"].get<std::string>(), "Downloads");
  EXPECT_FALSE(fs::exists(root_dir_ / "~"));

  // restore_configured_default_dir rolls back to empty cleanly
  svc.restore_configured_default_dir("");
  EXPECT_TRUE(svc.configured_default_dir().empty());
}

TEST_F(WebFilesTest, ConcurrencyLimitsChunkLimitsZeroByteHeartbeatAbsoluteTtlAndCleanup) {
  web_files::transfer_service_t svc(root_dir_, 128, 150ms, 350ms);

  // Fill all MAX_ACTIVE_UPLOADS slots -> 5th returns 429
  std::vector<std::string> ids;
  for (std::size_t i = 0; i < web_files::MAX_ACTIVE_UPLOADS; ++i) {
    const auto r = svc.init_upload("Downloads", "slot_" + std::to_string(i) + ".bin", 16);
    ASSERT_EQ(r.http_status, 200);
    ids.push_back(r.body["uploadId"].get<std::string>());
  }
  EXPECT_EQ(svc.init_upload("Downloads", "overflow.bin", 16).http_status, 429);

  // Chunk exceeding MAX_CHUNK_SIZE -> 413; exceeding declared total_size -> 400
  EXPECT_EQ(svc.write_chunk(ids[0], 0, nullptr, web_files::MAX_CHUNK_SIZE + 1).http_status, 413);
  EXPECT_EQ(svc.write_chunk(ids[0], 0, "01234567890123456", 17).http_status, 400);

  // cleanup_all removes all active .part files and frees slots
  svc.cleanup_all();
  for (const auto &id : ids) {
    EXPECT_FALSE(fs::exists(root_dir_ / "Downloads" / (".lumen_upload_" + id + ".part")));
  }

  // Zero-byte write_chunk must NOT refresh last_activity
  const auto hb = svc.init_upload("Downloads", "heartbeat.bin", 16);
  ASSERT_EQ(hb.http_status, 200);
  const auto hb_id = hb.body["uploadId"].get<std::string>();
  std::this_thread::sleep_for(60ms);
  ASSERT_EQ(svc.write_chunk(hb_id, 0, "", 0).http_status, 200);
  std::this_thread::sleep_for(120ms);
  EXPECT_EQ(svc.prune_expired(), 1u);

  // Absolute max_session_lifetime expires session even with active non-empty chunks
  const auto abs_up = svc.init_upload("Downloads", "long.bin", 100);
  ASSERT_EQ(abs_up.http_status, 200);
  const auto abs_id = abs_up.body["uploadId"].get<std::string>();
  const char byte = 'a';
  for (int i = 0; i < 6; ++i) {
    std::this_thread::sleep_for(70ms);
    const auto res = svc.write_chunk(abs_id, static_cast<std::uint64_t>(i), &byte, 1);
    if (res.http_status == 404) {
      break;
    }
  }
  std::this_thread::sleep_for(80ms);
  const auto post_abs = svc.write_chunk(abs_id, 6, &byte, 1);
  EXPECT_EQ(post_abs.http_status, 404);

  // Orphaned .part file cleanup deletes untracked .part while preserving active & normal files
  const auto default_dir = root_dir_ / "Downloads" / "lumen" / "webplay";
  fs::create_directories(default_dir);
  write_text(default_dir / ".lumen_upload_orphaned_deadbeef.part", "stale");
  write_text(default_dir / "keep.txt", "keep");
  const auto active = svc.init_upload("", "active.txt", 4);
  ASSERT_EQ(active.http_status, 200);
  const auto active_id = active.body["uploadId"].get<std::string>();
  const auto active_part = default_dir / (".lumen_upload_" + active_id + ".part");

  EXPECT_EQ(svc.cleanup_orphaned_part_files(), 1u);
  EXPECT_FALSE(fs::exists(default_dir / ".lumen_upload_orphaned_deadbeef.part"));
  EXPECT_TRUE(fs::exists(default_dir / "keep.txt"));
  EXPECT_TRUE(fs::exists(active_part));
  svc.cleanup_all();
}

TEST_F(WebFilesTest, DefaultRootTightenedToDownloadsLumenAndAllowHomeMode) {
  const auto restricted_root = web_files::default_root_dir(false);
  const auto home_root = web_files::default_root_dir(true);
  EXPECT_EQ(restricted_root, fs::weakly_canonical(home_root / "Downloads" / "Lumen"));

  // Sandbox service rooted at a non-existent Downloads/Lumen creates it on demand
  const auto custom_lumen_root = root_dir_ / "fresh_home" / "Downloads" / "Lumen";
  EXPECT_FALSE(fs::exists(custom_lumen_root));
  web_files::transfer_service_t svc(
    custom_lumen_root,
    web_files::MAX_FILE_SIZE,
    web_files::UPLOAD_SESSION_TTL,
    web_files::UPLOAD_SESSION_MAX_LIFETIME,
    std::string {}
  );
  const auto listed = svc.list_directory("", false);
  ASSERT_EQ(listed.http_status, 200);
  EXPECT_TRUE(fs::is_directory(custom_lumen_root));
  EXPECT_EQ(listed.body["relPath"].get<std::string>(), "");
  EXPECT_EQ(listed.body["defaultUploadRelPath"].get<std::string>(), "");

  // Cannot escape to parent ~/Downloads or ~
  EXPECT_EQ(svc.list_directory("..").http_status, 403);
  EXPECT_EQ(svc.list_directory("../..").http_status, 403);

  // Switching root via set_root_dir preserves custom root capability
  svc.set_root_dir(root_dir_, std::string(web_files::DEFAULT_SUBDIR));
  EXPECT_EQ(svc.root_dir(), fs::weakly_canonical(root_dir_));
  const auto switched = svc.list_directory("", false);
  ASSERT_EQ(switched.http_status, 200);
  EXPECT_EQ(switched.body["relPath"].get<std::string>(), "Downloads/lumen/webplay");
}

TEST_F(WebFilesTest, BlocksHomeModeLibraryShellDotfilesEnvAndConfigSecrets) {
  const std::vector<std::string> sensitive_files {
    "Library/Application Support/SecretApp/db.sqlite",
    "Library/Group Containers/group.example/data.plist",
    "Library/Preferences/com.example.secret.plist",
    "Library/Cookies/Cookies.binarycookies",
    "Library/Keychains/login.keychain-db",
    ".zshrc",
    ".zshenv",
    ".zprofile",
    ".bashrc",
    ".bash_profile",
    ".profile",
    ".env",
    ".env.local",
    "Downloads/project/.env",
    "Downloads/project/.env.production",
    ".config/gh/hosts.yml",
    ".config/custom_app/credentials.json",
  };

  for (const auto &rel : sensitive_files) {
    const auto full = root_dir_ / rel;
    fs::create_directories(full.parent_path());
    write_text(full, "secret");
  }
  fs::create_directories(root_dir_ / "Downloads/project");
  write_text(root_dir_ / "Downloads/project/readme.txt", "ok");

  web_files::transfer_service_t svc(root_dir_);

  for (const auto &rel : sensitive_files) {
    EXPECT_EQ(svc.prepare_download(rel).http_status, 403) << "should block download: " << rel;
  }
  EXPECT_EQ(svc.list_directory("Library").http_status, 403);
  EXPECT_EQ(svc.list_directory("Library/Application Support").http_status, 403);
  EXPECT_EQ(svc.list_directory("Library/Group Containers").http_status, 403);
  EXPECT_EQ(svc.list_directory("Library/Preferences").http_status, 403);
  EXPECT_EQ(svc.list_directory(".config").http_status, 403);
  EXPECT_EQ(svc.init_upload("Library/Preferences", "evil.plist", 8).http_status, 403);
  EXPECT_EQ(svc.init_upload(".config/custom_app", "evil.json", 8).http_status, 403);

  // Listing home with include_hidden=true must omit Library, .config, shell dotfiles, and .env*
  const auto home_list = svc.list_directory("~", true);
  ASSERT_EQ(home_list.http_status, 200);
  for (const auto &entry : home_list.body["entries"]) {
    const auto name = entry["name"].get<std::string>();
    EXPECT_NE(name, "Library");
    EXPECT_NE(name, ".config");
    EXPECT_NE(name, ".zshrc");
    EXPECT_NE(name, ".zshenv");
    EXPECT_NE(name, ".zprofile");
    EXPECT_NE(name, ".bashrc");
    EXPECT_NE(name, ".bash_profile");
    EXPECT_NE(name, ".profile");
    EXPECT_NE(name, ".env");
    EXPECT_NE(name, ".env.local");
  }

  // Listing Downloads/project with include_hidden=true must omit .env* while keeping readme.txt
  const auto proj_list = svc.list_directory("Downloads/project", true);
  ASSERT_EQ(proj_list.http_status, 200);
  ASSERT_EQ(proj_list.body["entries"].size(), 1u);
  EXPECT_EQ(proj_list.body["entries"][0]["name"].get<std::string>(), "readme.txt");
  EXPECT_EQ(svc.prepare_download("Downloads/project/readme.txt").http_status, 200);
}
