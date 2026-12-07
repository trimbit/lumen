/**
 * @file tests/tests_environment.h
 * @brief Declarations for SunshineEnvironment.
 */
#pragma once

#include <filesystem>
#include "tests_common.h"

struct SunshineEnvironment: testing::Environment {
  void SetUp() override {
    mail::man = std::make_shared<safe::mail_raw_t>();
    const auto log_path = std::filesystem::temp_directory_path() / "test_sunshine.log";
    deinit_log = logging::init(0, log_path.string());
  }

  void TearDown() override {
    deinit_log = {};
    mail::man = {};
  }

  std::unique_ptr<logging::deinit_t> deinit_log;
};
