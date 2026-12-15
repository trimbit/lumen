/**
 * @file src/platform/macos/misc.mm
 * @brief Miscellaneous definitions for macOS platform.
 */

// Required for IPV6_PKTINFO with Darwin headers
#ifndef __APPLE_USE_RFC_3542  // NOLINT(bugprone-reserved-identifier)
  #define __APPLE_USE_RFC_3542 1
#endif

// standard includes
#include <atomic>
#include <chrono>
#include <fcntl.h>
#include <ifaddrs.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <thread>

// platform includes
#include <AppKit/AppKit.h>
#include <arpa/inet.h>
#include <dlfcn.h>
#include <Foundation/Foundation.h>
#include <mach-o/dyld.h>
#include <net/if_dl.h>
#include <crt_externs.h>
#include <pwd.h>
#include <sys/qos.h>
#include <sys/sysctl.h>
#include <IOKit/pwr_mgt/IOPMLib.h>

// lib includes
#include <boost/asio/ip/address.hpp>
#include <boost/asio/ip/host_name.hpp>
#include <boost/process/v1.hpp>

// local includes
#include "misc.h"
#include "virtual_display.h"
#include "src/entry_handler.h"
#include "src/logging.h"
#include "src/platform/common.h"

extern "C" bool macos_wait_for_display_in_sck(uint32_t display_id, int timeout_ms);

using namespace std::literals;
namespace fs = std::filesystem;
namespace bp = boost::process::v1;

namespace platf {

// Even though the following two functions are available starting in macOS 10.15, they weren't
// actually in the Mac SDK until Xcode 12.2, the first to include the SDK for macOS 11
#if __MAC_OS_X_VERSION_MAX_ALLOWED < 110000  // __MAC_11_0
  // If they're not in the SDK then we can use our own function definitions.
  // Need to use weak import so that this will link in macOS 10.14 and earlier
  extern "C" bool CGPreflightScreenCaptureAccess(void) __attribute__((weak_import));
  extern "C" bool CGRequestScreenCaptureAccess(void) __attribute__((weak_import));
#endif

  namespace {
    auto screen_capture_allowed = std::atomic<bool> {false};
  }  // namespace

  // Return whether screen capture is allowed for this process.
  bool is_screen_capture_allowed() {
    return screen_capture_allowed;
  }

  std::unique_ptr<deinit_t> init() {
    // This will generate a warning about CGPreflightScreenCaptureAccess and
    // CGRequestScreenCaptureAccess being unavailable before macOS 10.15, but
    // we have a guard to prevent it from being called on those earlier systems.
    // Unfortunately the supported way to silence this warning, using @available,
    // produces linker errors for __isPlatformVersionAtLeast, so we have to use
    // a different method.
    // We also ignore "tautological-pointer-compare" because when compiling with
    // Xcode 12.2 and later, these functions are not weakly linked and will never
    // be null, and therefore generate this warning. Since we are weakly linking
    // when compiling with earlier Xcode versions, the check for null is
    // necessary, and so we ignore the warning.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunguarded-availability-new"
#pragma clang diagnostic ignored "-Wtautological-pointer-compare"
    if ([[NSProcessInfo processInfo] isOperatingSystemAtLeastVersion:((NSOperatingSystemVersion) {10, 15, 0})] &&
        // Double check that these weakly-linked symbols have been loaded:
        CGPreflightScreenCaptureAccess != nullptr && CGRequestScreenCaptureAccess != nullptr &&
        !CGPreflightScreenCaptureAccess()) {
      BOOST_LOG(error) << "No screen capture permission!"sv;
      BOOST_LOG(error) << "Please activate it in 'System Preferences' -> 'Privacy' -> 'Screen Recording'"sv;
      CGRequestScreenCaptureAccess();
      return nullptr;
    }
#pragma clang diagnostic pop
    // Record that we determined that we have the screen capture permission.
    screen_capture_allowed = true;
    return std::make_unique<deinit_t>();
  }

  fs::path appdata() {
    const char *homedir;
    if ((homedir = getenv("HOME")) == nullptr) {
      homedir = getpwuid(geteuid())->pw_dir;
    }

    return fs::path {homedir} / ".config/sunshine"sv;
  }

  using ifaddr_t = util::safe_ptr<ifaddrs, freeifaddrs>;

  ifaddr_t get_ifaddrs() {
    ifaddrs *p {nullptr};

    getifaddrs(&p);

    return ifaddr_t {p};
  }

  std::string from_sockaddr(const sockaddr *const ip_addr) {
    char data[INET6_ADDRSTRLEN] = {};

    auto family = ip_addr->sa_family;
    if (family == AF_INET6) {
      inet_ntop(AF_INET6, &((sockaddr_in6 *) ip_addr)->sin6_addr, data, INET6_ADDRSTRLEN);
    } else if (family == AF_INET) {
      inet_ntop(AF_INET, &((sockaddr_in *) ip_addr)->sin_addr, data, INET_ADDRSTRLEN);
    }

    return std::string {data};
  }

  std::pair<std::uint16_t, std::string> from_sockaddr_ex(const sockaddr *const ip_addr) {
    char data[INET6_ADDRSTRLEN] = {};

    auto family = ip_addr->sa_family;
    std::uint16_t port = 0;
    if (family == AF_INET6) {
      inet_ntop(AF_INET6, &((sockaddr_in6 *) ip_addr)->sin6_addr, data, INET6_ADDRSTRLEN);
      port = ((sockaddr_in6 *) ip_addr)->sin6_port;
    } else if (family == AF_INET) {
      inet_ntop(AF_INET, &((sockaddr_in *) ip_addr)->sin_addr, data, INET_ADDRSTRLEN);
      port = ((sockaddr_in *) ip_addr)->sin_port;
    }

    return {port, std::string {data}};
  }

  std::string get_mac_address(const std::string_view &address) {
    auto ifaddrs = get_ifaddrs();

    for (auto pos = ifaddrs.get(); pos != nullptr; pos = pos->ifa_next) {
      if (pos->ifa_addr && address == from_sockaddr(pos->ifa_addr)) {
        BOOST_LOG(verbose) << "Looking for MAC of "sv << pos->ifa_name;

        struct ifaddrs *ifap, *ifaptr;
        unsigned char *ptr;
        std::string mac_address;

        if (getifaddrs(&ifap) == 0) {
          for (ifaptr = ifap; ifaptr != nullptr; ifaptr = (ifaptr)->ifa_next) {
            if (!strcmp((ifaptr)->ifa_name, pos->ifa_name) && (((ifaptr)->ifa_addr)->sa_family == AF_LINK)) {
              ptr = (unsigned char *) LLADDR((struct sockaddr_dl *) (ifaptr)->ifa_addr);
              char buff[100];

              snprintf(buff, sizeof(buff), "%02x:%02x:%02x:%02x:%02x:%02x", *ptr, *(ptr + 1), *(ptr + 2), *(ptr + 3), *(ptr + 4), *(ptr + 5));
              mac_address = buff;
              break;
            }
          }

          freeifaddrs(ifap);

          if (ifaptr != nullptr) {
            BOOST_LOG(verbose) << "Found MAC of "sv << pos->ifa_name << ": "sv << mac_address;
            return mac_address;
          }
        }
      }
    }

    BOOST_LOG(warning) << "Unable to find MAC address for "sv << address;
    return "00:00:00:00:00:00"s;
  }

  bp::child run_command(bool elevated, bool interactive, const std::string &cmd, boost::filesystem::path &working_dir, const bp::environment &env, FILE *file, std::error_code &ec, bp::group *group) {
    // clang-format off
    if (!group) {
      if (!file) {
        return bp::child(cmd, env, bp::start_dir(working_dir), bp::std_in < bp::null, bp::std_out > bp::null, bp::std_err > bp::null, bp::limit_handles, ec);
      }
      else {
        return bp::child(cmd, env, bp::start_dir(working_dir), bp::std_in < bp::null, bp::std_out > file, bp::std_err > file, bp::limit_handles, ec);
      }
    }
    else {
      if (!file) {
        return bp::child(cmd, env, bp::start_dir(working_dir), bp::std_in < bp::null, bp::std_out > bp::null, bp::std_err > bp::null, bp::limit_handles, ec, *group);
      }
      else {
        return bp::child(cmd, env, bp::start_dir(working_dir), bp::std_in < bp::null, bp::std_out > file, bp::std_err > file, bp::limit_handles, ec, *group);
      }
    }
    // clang-format on
  }

  /**
   * @brief Open a url in the default web browser.
   * @param url The url to open.
   */
  void open_url(const std::string &url) {
    boost::filesystem::path working_dir;
    std::string cmd = R"(open ")" + url + R"(")";

    boost::process::v1::environment _env = boost::this_process::environment();
    std::error_code ec;
    auto child = run_command(false, false, cmd, working_dir, _env, nullptr, ec, nullptr);
    if (ec) {
      BOOST_LOG(warning) << "Couldn't open url ["sv << url << "]: System: "sv << ec.message();
    } else {
      BOOST_LOG(info) << "Opened url ["sv << url << "]"sv;
      child.detach();
    }
  }

  void adjust_thread_priority(thread_priority_e priority) {
    qos_class_t mac_priority;

    switch (priority) {
      case thread_priority_e::low:
        mac_priority = QOS_CLASS_UTILITY;
        break;
      case thread_priority_e::normal:
        mac_priority = QOS_CLASS_DEFAULT;
        break;
      case thread_priority_e::high:
        mac_priority = QOS_CLASS_USER_INITIATED;
        break;
      case thread_priority_e::critical:
        mac_priority = QOS_CLASS_USER_INTERACTIVE;
        break;
      default:
        BOOST_LOG(error) << "Unknown thread priority: "sv << (int) priority;
        return;
    }

    // https://github.com/apple/darwin-libpthread/blob/main/include/sys/qos.h
    pthread_set_qos_class_self_np(mac_priority, 0);
  }

  void set_thread_name(const std::string &name) {
    pthread_setname_np(name.c_str());
  }

  void enable_mouse_keys() {
    // Unimplemented
  }

  std::optional<double> seconds_since_last_local_input() {
    const CFTimeInterval elapsed = CGEventSourceSecondsSinceLastEventType(
      kCGEventSourceStateCombinedSessionState,
      kCGAnyInputEventType
    );
    if (elapsed >= 0.0 && elapsed < 1e9) {
      return static_cast<double>(elapsed);
    }
    return std::nullopt;
  }

  namespace {
    std::mutex power_assertion_mutex;
    IOPMAssertionID display_sleep_assertion = kIOPMNullAssertionID;
    IOPMAssertionID system_sleep_assertion = kIOPMNullAssertionID;
    id<NSObject> latency_critical_activity = nil;
  }

  // AppKit requires [NSApplication sharedApplication] and setActivationPolicy: on the main thread.
  void configure_accessory_app() {
    auto apply_policy = ^{
      @autoreleasepool {
        NSApplication *app = [NSApplication sharedApplication];
        if (app != nil && [app activationPolicy] != NSApplicationActivationPolicyAccessory) {
          [app setActivationPolicy:NSApplicationActivationPolicyAccessory];
        }
      }
    };
    if ([NSThread isMainThread]) {
      apply_policy();
    } else {
      BOOST_LOG(warning) << "configure_accessory_app() called off main thread; dispatching to main queue"sv;
      dispatch_async(dispatch_get_main_queue(), apply_policy);
    }
  }

  void wake_display() {
    // 1. Declare local user activity with fresh assertion ID
    IOPMAssertionID fresh_id = kIOPMNullAssertionID;
    IOReturn res = IOPMAssertionDeclareUserActivity(
      CFSTR("Lumen Wake Up Display"),
      kIOPMUserActiveLocal,
      &fresh_id
    );
    if (res == kIOReturnSuccess) {
      BOOST_LOG(info) << "Wake up display succeeded (assertion id: "sv << fresh_id << ")"sv;
    } else {
      BOOST_LOG(warning) << "Wake up display failed (error code: "sv << res << ")"sv;
    }

    // 2. Create UserIsActive assertion (officially documented to power on display if off)
    IOPMAssertionID user_active_id = kIOPMNullAssertionID;
    if (IOPMAssertionCreateWithName(
          CFSTR("UserIsActive"),
          kIOPMUserActiveLocal,
          CFSTR("Lumen User Is Active"),
          &user_active_id) == kIOReturnSuccess) {
      dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC), dispatch_get_global_queue(QOS_CLASS_BACKGROUND, 0), ^{
        IOPMAssertionRelease(user_active_id);
      });
    }

    // 3. Spawn caffeinate -u -t 2 asynchronously to let Apple's privileged utility force display wake
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
      system("/usr/bin/caffeinate -u -t 2 >/dev/null 2>&1 &");
    });

    // 4. Synthesize a micro mouse move event to trigger window server user activity
    CGPoint loc = CGPointZero;
    if (CGEventRef locEvent = CGEventCreate(NULL)) {
      loc = CGEventGetLocation(locEvent);
      CFRelease(locEvent);
    }
    if (CGEventRef moveEvent = CGEventCreateMouseEvent(NULL, kCGEventMouseMoved, loc, kCGMouseButtonLeft)) {
      CGEventPost(kCGHIDEventTap, moveEvent);
      CFRelease(moveEvent);
    }
  }

  extern "C" void macos_wake_display(void) {
    platf::wake_display();
  }

  bool is_screen_locked() {
    CFDictionaryRef session = CGSessionCopyCurrentDictionary();
    if (session) {
      CFTypeRef lockedValue = CFDictionaryGetValue(session, CFSTR("CGSSessionScreenIsLocked"));
      bool isLocked = (lockedValue != NULL &&
                       CFGetTypeID(lockedValue) == CFBooleanGetTypeID() &&
                       CFBooleanGetValue((CFBooleanRef)lockedValue));
      CFRelease(session);
      return isLocked;
    }
    return false;
  }

  void streaming_will_start() {
    ::virtual_display_cancel_destroy();

    // 1. Explicitly wake up the display if it is sleeping (e.g., at lock screen or idle sleep)
    wake_display();

    std::lock_guard lg {power_assertion_mutex};

    // 2. Prevent macOS App Nap and timer/dispatch-queue coalescing during active streaming.
    // IOPMAssertionTypePreventUserIdleDisplaySleep/SystemSleep alone do NOT disable App Nap.
    if (latency_critical_activity == nil) {
      @autoreleasepool {
        id<NSObject> token = [[NSProcessInfo processInfo]
          beginActivityWithOptions:(NSActivityUserInitiated | NSActivityLatencyCritical)
                            reason:@"Lumen real-time game streaming"];
        if (token != nil) {
  #if !__has_feature(objc_arc)
          [token retain];
  #endif
          latency_critical_activity = token;
          BOOST_LOG(info) << "Acquired macOS latency-critical activity assertion (App Nap disabled)"sv;
        }
      }
    }

    // 3. Prevent display idle sleep while streaming is active
    if (display_sleep_assertion == kIOPMNullAssertionID) {
      CFStringRef reason = CFSTR("Lumen game streaming active");
      IOReturn res = IOPMAssertionCreateWithName(
        kIOPMAssertionTypePreventUserIdleDisplaySleep,
        kIOPMAssertionLevelOn,
        reason,
        &display_sleep_assertion
      );
      if (res == kIOReturnSuccess) {
        BOOST_LOG(info) << "Acquired display sleep prevention assertion (id="sv << display_sleep_assertion << ")"sv;
      } else {
        BOOST_LOG(warning) << "Failed to acquire display sleep prevention assertion: "sv << res;
      }
    }

    // 4. Prevent system idle sleep while streaming is active
    if (system_sleep_assertion == kIOPMNullAssertionID) {
      CFStringRef reason = CFSTR("Lumen game streaming active");
      IOReturn res = IOPMAssertionCreateWithName(
        kIOPMAssertionTypePreventUserIdleSystemSleep,
        kIOPMAssertionLevelOn,
        reason,
        &system_sleep_assertion
      );
      if (res == kIOReturnSuccess) {
        BOOST_LOG(info) << "Acquired system idle sleep prevention assertion (id="sv << system_sleep_assertion << ")"sv;
      } else {
        BOOST_LOG(warning) << "Failed to acquire system idle sleep prevention assertion: "sv << res;
      }
    }
  }

  void streaming_will_stop() {
    // Keep the virtual display warm for 30 minutes after disconnect so quick reconnects
    // reuse it in 0ms; power assertions are still released immediately below so macOS can sleep.
    constexpr int kVirtualDisplayKeepAliveSeconds = 30 * 60;
    ::virtual_display_schedule_destroy(kVirtualDisplayKeepAliveSeconds);

    std::lock_guard lg {power_assertion_mutex};

    if (latency_critical_activity != nil) {
      @autoreleasepool {
        [[NSProcessInfo processInfo] endActivity:latency_critical_activity];
  #if !__has_feature(objc_arc)
        [latency_critical_activity release];
  #endif
        latency_critical_activity = nil;
        BOOST_LOG(info) << "Released macOS latency-critical activity assertion"sv;
      }
    }

    // Release power assertions when streaming ends
    if (display_sleep_assertion != kIOPMNullAssertionID) {
      IOPMAssertionRelease(display_sleep_assertion);
      display_sleep_assertion = kIOPMNullAssertionID;
      BOOST_LOG(info) << "Released display sleep prevention assertion"sv;
    }

    if (system_sleep_assertion != kIOPMNullAssertionID) {
      IOPMAssertionRelease(system_sleep_assertion);
      system_sleep_assertion = kIOPMNullAssertionID;
      BOOST_LOG(info) << "Released system idle sleep prevention assertion"sv;
    }
  }

  std::uint32_t virtual_display_create(int stream_width, int stream_height, int fps,
                                       int logical_width, int logical_height,
                                       int backing_width, int backing_height,
                                       std::uint32_t product_id,
                                       bool enable_hdr) {
    return ::virtual_display_create(stream_width, stream_height, fps,
                                    logical_width, logical_height,
                                    backing_width, backing_height, product_id, enable_hdr);
  }

  std::uint32_t virtual_display_resize(int stream_width, int stream_height, int fps,
                                       int logical_width, int logical_height,
                                       int backing_width, int backing_height,
                                       std::uint32_t product_id,
                                       bool enable_hdr) {
    return ::virtual_display_resize(stream_width, stream_height, fps,
                                    logical_width, logical_height,
                                    backing_width, backing_height, product_id, enable_hdr);
  }

  void virtual_display_destroy() {
    ::virtual_display_destroy();
  }

  std::uint32_t virtual_display_get_id() {
    return ::virtual_display_get_id();
  }

  double virtual_display_get_edr_headroom() {
    return ::virtual_display_get_edr_headroom();
  }

  bool wait_for_virtual_display_ready(std::uint32_t display_id, int timeout_ms) {
    return ::macos_wait_for_display_in_sck(display_id, timeout_ms);
  }

  bool macos_platform_supports_hdr_capture() {
#if defined(__MAC_15_0) && __MAC_OS_X_VERSION_MAX_ALLOWED >= __MAC_15_0
    if (@available(macOS 15.0, *)) {
      int arm64 {};
      size_t size = sizeof(arm64);
      if (sysctlbyname("hw.optional.arm64", &arm64, &size, nullptr, 0) != 0) {
        BOOST_LOG(warning) << "Could not read hw.optional.arm64; assuming this machine cannot capture HDR"sv;
        return false;
      }
      return arm64 != 0;
    }
#endif
    return false;
  }

  void restart() {
    uid_t uid = getuid();
    const char *home = getenv("HOME");
    char plist_path[4096];
    std::string service_name = "homebrew.mxcl.lumen";
    snprintf(plist_path, sizeof(plist_path), "%s/Library/LaunchAgents/com.lumen.stream.plist", home ? home : "");
    if (home && access(plist_path, F_OK) == 0) {
      service_name = "com.lumen.stream";
    }

    // 由 launchd 完整执行重启，避免提前退出与 KeepAlive 自动拉起发生竞态。
    // 多线程进程不能在 fork 后运行 system/exit，否则可能卡在继承的锁上。
    std::string target = "gui/" + std::to_string(uid) + "/" + service_name;
    char executable[] = "/bin/launchctl";
    char command[] = "kickstart";
    char option[] = "-k";
    char *args[] = {executable, command, option, target.data(), nullptr};

    posix_spawnattr_t attributes;
    int spawn_error = posix_spawnattr_init(&attributes);
    if (spawn_error != 0) {
      BOOST_LOG(error) << "初始化服务重启失败：" << strerror(spawn_error);
      return;
    }
    auto cleanup = util::fail_guard([&attributes]() {
      posix_spawnattr_destroy(&attributes);
    });

    // 不向重启进程传递监听端口和虚拟显示器管道等文件描述符。
    spawn_error = posix_spawnattr_setflags(&attributes, POSIX_SPAWN_CLOEXEC_DEFAULT);
    pid_t pid;
    if (spawn_error == 0) {
      spawn_error = posix_spawn(&pid, executable, nullptr, &attributes, args, *_NSGetEnviron());
    }
    if (spawn_error != 0) {
      BOOST_LOG(error) << "启动服务重启失败：" << strerror(spawn_error);
      return;
    }

    // 成功时本进程会被 launchd 替换；失败时保留服务并回收子进程。
    std::thread([pid, target]() {
      int status;
      pid_t result;
      do {
        result = waitpid(pid, &status, 0);
      } while (result < 0 && errno == EINTR);
      if (result < 0) {
        BOOST_LOG(error) << "等待服务重启命令失败：" << strerror(errno);
      } else if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        BOOST_LOG(error) << "服务重启失败：" << target << "，退出状态：" << status;
      }
    }).detach();
  }

  void quit() {
    // Do launchctl cleanup synchronously before shutting down without invoking a shell.
    const char *home = getenv("HOME");
    char plist_path[4096];
    std::string service_name = "homebrew.mxcl.lumen";
    snprintf(plist_path, sizeof(plist_path), "%s/Library/LaunchAgents/com.lumen.stream.plist", home ? home : "");
    if (home && access(plist_path, F_OK) == 0) {
      service_name = "com.lumen.stream";
    }

    std::string target = "gui/" + std::to_string(getuid()) + "/" + service_name;
    char executable[] = "/bin/launchctl";
    char command[] = "bootout";
    char *args[] = {executable, command, target.data(), nullptr};

    posix_spawnattr_t attributes;
    if (posix_spawnattr_init(&attributes) == 0) {
      auto attr_cleanup = util::fail_guard([&attributes]() {
        posix_spawnattr_destroy(&attributes);
      });

      posix_spawn_file_actions_t file_actions;
      const bool have_file_actions = (posix_spawn_file_actions_init(&file_actions) == 0);
      auto fa_cleanup = util::fail_guard([&file_actions, have_file_actions]() {
        if (have_file_actions) {
          posix_spawn_file_actions_destroy(&file_actions);
        }
      });
      if (have_file_actions) {
        posix_spawn_file_actions_addopen(&file_actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
      }

      if (posix_spawnattr_setflags(&attributes, POSIX_SPAWN_CLOEXEC_DEFAULT) == 0) {
        pid_t pid = 0;
        if (posix_spawn(
              &pid,
              executable,
              have_file_actions ? &file_actions : nullptr,
              &attributes,
              args,
              *_NSGetEnviron()
            ) == 0) {
          int status = 0;
          pid_t result;
          do {
            result = waitpid(pid, &status, 0);
          } while (result < 0 && errno == EINTR);
        }
      }
    }

    lifetime::exit_sunshine(0, true);
  }

  int set_env(const std::string &name, const std::string &value) {
    return setenv(name.c_str(), value.c_str(), 1);
  }

  int unset_env(const std::string &name) {
    return unsetenv(name.c_str());
  }

  bool request_process_group_exit(std::uintptr_t native_handle) {
    if (killpg((pid_t) native_handle, SIGTERM) == 0 || errno == ESRCH) {
      BOOST_LOG(debug) << "Successfully sent SIGTERM to process group: "sv << native_handle;
      return true;
    } else {
      BOOST_LOG(warning) << "Unable to send SIGTERM to process group ["sv << native_handle << "]: "sv << errno;
      return false;
    }
  }

  bool process_group_running(std::uintptr_t native_handle) {
    return waitpid(-((pid_t) native_handle), nullptr, WNOHANG) >= 0;
  }

  struct sockaddr_in to_sockaddr(boost::asio::ip::address_v4 address, uint16_t port) {
    struct sockaddr_in saddr_v4 = {};

    saddr_v4.sin_family = AF_INET;
    saddr_v4.sin_port = htons(port);

    auto addr_bytes = address.to_bytes();
    memcpy(&saddr_v4.sin_addr, addr_bytes.data(), sizeof(saddr_v4.sin_addr));

    return saddr_v4;
  }

  struct sockaddr_in6 to_sockaddr(boost::asio::ip::address_v6 address, uint16_t port) {
    struct sockaddr_in6 saddr_v6 = {};

    saddr_v6.sin6_family = AF_INET6;
    saddr_v6.sin6_port = htons(port);
    saddr_v6.sin6_scope_id = address.scope_id();

    auto addr_bytes = address.to_bytes();
    memcpy(&saddr_v6.sin6_addr, addr_bytes.data(), sizeof(saddr_v6.sin6_addr));

    return saddr_v6;
  }

  namespace {
    // Private Darwin XNU ABI (bsd/sys/socket_private.h, available since macOS 10.11 / Darwin 15).
    // Resolved dynamically via dlsym so builds never depend on private SDK headers and fall back
    // cleanly if unavailable or rejected at runtime.
    struct darwin_msghdr_x {
      void *msg_name;
      socklen_t msg_namelen;
      struct iovec *msg_iov;
      int msg_iovlen;
      void *msg_control;
      socklen_t msg_controllen;
      int msg_flags;
      size_t msg_datalen;
    };
    static_assert(sizeof(darwin_msghdr_x) == sizeof(struct msghdr) + sizeof(size_t));

    using sendmsg_x_fn_t = ssize_t (*)(int s, const darwin_msghdr_x *msgp, unsigned int cnt, int flags);

    sendmsg_x_fn_t resolve_sendmsg_x() {
      static const sendmsg_x_fn_t fn = reinterpret_cast<sendmsg_x_fn_t>(dlsym(RTLD_DEFAULT, "sendmsg_x"));
      return fn;
    }

    std::atomic<bool> sendmsg_x_unsupported {false};

    // Bounded retry policy for macOS UDP transmit pressure.
    // On Darwin, transient NIC/mbuf ring exhaustion returns ENOBUFS (55) rather than EAGAIN;
    // poll(POLLOUT) returns immediately writable for UDP sockets in that state, so ENOBUFS uses
    // a short bounded exponential microsecond sleep instead of spinning or silently dropping.
    constexpr int kMaxSendTransientRetries = 8;
    constexpr int kMaxSendIntrRetries = 4;
    constexpr auto kInitialEnobufsBackoff = std::chrono::microseconds {50};
    constexpr auto kMaxEnobufsBackoff = std::chrono::microseconds {500};
    constexpr auto kMaxSendRetryBudget = std::chrono::milliseconds {4};
    constexpr int kPollOutTimeoutMs = 2;

    struct pktinfo_cmsg_t {
      union {
        char buf[std::max(CMSG_SPACE(sizeof(struct in_pktinfo)), CMSG_SPACE(sizeof(struct in6_pktinfo)))];
        struct cmsghdr alignment;
      } storage {};
      socklen_t len = 0;
    };

    void prepare_pktinfo_cmsg(
      const boost::asio::ip::address &source_address,
      const boost::asio::ip::address &target_address,
      pktinfo_cmsg_t &out
    ) {
      out.len = 0;
      if (source_address.is_unspecified() || source_address.is_v6() != target_address.is_v6()) {
        return;
      }

      struct msghdr tmp = {};
      tmp.msg_control = out.storage.buf;
      tmp.msg_controllen = static_cast<socklen_t>(sizeof(out.storage.buf));
      auto *pktinfo_cm = CMSG_FIRSTHDR(&tmp);
      if (!pktinfo_cm) {
        return;
      }

      if (source_address.is_v6()) {
        struct in6_pktinfo pktInfo {};
        struct sockaddr_in6 saddr_v6 = to_sockaddr(source_address.to_v6(), 0);
        pktInfo.ipi6_addr = saddr_v6.sin6_addr;
        pktInfo.ipi6_ifindex = 0;

        out.len = static_cast<socklen_t>(CMSG_SPACE(sizeof(pktInfo)));
        pktinfo_cm->cmsg_level = IPPROTO_IPV6;
        pktinfo_cm->cmsg_type = IPV6_PKTINFO;
        pktinfo_cm->cmsg_len = static_cast<socklen_t>(CMSG_LEN(sizeof(pktInfo)));
        memcpy(CMSG_DATA(pktinfo_cm), &pktInfo, sizeof(pktInfo));
      } else {
        struct in_pktinfo pktInfo {};
        struct sockaddr_in saddr_v4 = to_sockaddr(source_address.to_v4(), 0);
        pktInfo.ipi_spec_dst = saddr_v4.sin_addr;
        pktInfo.ipi_ifindex = 0;

        out.len = static_cast<socklen_t>(CMSG_SPACE(sizeof(pktInfo)));
        pktinfo_cm->cmsg_level = IPPROTO_IP;
        pktinfo_cm->cmsg_type = IP_PKTINFO;
        pktinfo_cm->cmsg_len = static_cast<socklen_t>(CMSG_LEN(sizeof(pktInfo)));
        memcpy(CMSG_DATA(pktinfo_cm), &pktInfo, sizeof(pktInfo));
      }
    }

    struct send_retry_state_t {
      int transient_retries = 0;
      int intr_retries = 0;
      std::chrono::microseconds enobufs_backoff = kInitialEnobufsBackoff;
      std::chrono::steady_clock::time_point first_retry_at {};

      void reset() {
        transient_retries = 0;
        intr_retries = 0;
        enobufs_backoff = kInitialEnobufsBackoff;
        first_retry_at = {};
      }
    };

    bool wait_for_send_retry(int sockfd, int err, send_retry_state_t &state) {
      if (err == EINTR) {
        if (state.intr_retries >= kMaxSendIntrRetries) {
          return false;
        }
        ++state.intr_retries;
        return true;
      }

      if (err != ENOBUFS && err != EAGAIN && err != EWOULDBLOCK) {
        return false;
      }

      if (state.transient_retries >= kMaxSendTransientRetries) {
        return false;
      }

      const auto now = std::chrono::steady_clock::now();
      if (state.transient_retries == 0) {
        state.first_retry_at = now;
      } else if (now - state.first_retry_at >= kMaxSendRetryBudget) {
        return false;
      }

      ++state.transient_retries;

      if (err == ENOBUFS) {
        std::this_thread::sleep_for(state.enobufs_backoff);
        state.enobufs_backoff = std::min(state.enobufs_backoff * 2, kMaxEnobufsBackoff);
        return true;
      }

      struct pollfd pfd {};
      pfd.fd = sockfd;
      pfd.events = POLLOUT;
      const int poll_ret = poll(&pfd, 1, kPollOutTimeoutMs);
      if (poll_ret < 0 && errno != EINTR) {
        BOOST_LOG(warning) << "poll() failed: "sv << errno;
        return false;
      }
      return true;
    }
  }  // namespace

  bool send_batch(batched_send_info_t &send_info) {
    if (send_info.block_count == 0) {
      return true;
    }

    if (sendmsg_x_unsupported.load(std::memory_order_relaxed)) {
      return false;
    }

    const auto sendmsg_x_fn = resolve_sendmsg_x();
    if (!sendmsg_x_fn) {
      sendmsg_x_unsupported.store(true, std::memory_order_relaxed);
      return false;
    }

    const auto sockfd = static_cast<int>(send_info.native_socket);

    // Prepare destination sockaddr and optional IP_PKTINFO/IPV6_PKTINFO once per batch.
    struct sockaddr_in taddr_v4 = {};
    struct sockaddr_in6 taddr_v6 = {};
    void *target_name = nullptr;
    socklen_t target_namelen = 0;
    if (send_info.target_address.is_v6()) {
      taddr_v6 = to_sockaddr(send_info.target_address.to_v6(), send_info.target_port);
      target_name = &taddr_v6;
      target_namelen = sizeof(taddr_v6);
    } else {
      taddr_v4 = to_sockaddr(send_info.target_address.to_v4(), send_info.target_port);
      target_name = &taddr_v4;
      target_namelen = sizeof(taddr_v4);
    }

    pktinfo_cmsg_t cmsg {};
    prepare_pktinfo_cmsg(send_info.source_address, send_info.target_address, cmsg);

    const bool has_headers = send_info.headers != nullptr && send_info.header_size > 0;

    constexpr size_t kMaxChunk = 64;
    darwin_msghdr_x msgs[kMaxChunk];
    struct iovec iovs[kMaxChunk][2];

    size_t total_sent = 0;
    for (size_t chunk_offset = 0; chunk_offset < send_info.block_count; chunk_offset += kMaxChunk) {
      const size_t chunk_count = std::min(kMaxChunk, send_info.block_count - chunk_offset);

      for (size_t i = 0; i < chunk_count; ++i) {
        const size_t block_idx = send_info.block_offset + chunk_offset + i;
        const auto payload_desc = send_info.buffer_for_payload_offset(
          static_cast<ptrdiff_t>(block_idx * send_info.payload_size)
        );
        if (!payload_desc.buffer || payload_desc.size < send_info.payload_size) {
          BOOST_LOG(warning) << "send_batch() encountered out-of-range payload offset for block "sv << block_idx;
          return total_sent > 0;
        }

        int iovlen = 0;
        if (has_headers) {
          iovs[i][iovlen].iov_base = const_cast<char *>(send_info.headers + block_idx * send_info.header_size);
          iovs[i][iovlen].iov_len = send_info.header_size;
          ++iovlen;
        }
        iovs[i][iovlen].iov_base = const_cast<char *>(payload_desc.buffer);
        iovs[i][iovlen].iov_len = send_info.payload_size;
        ++iovlen;

        msgs[i].msg_name = target_name;
        msgs[i].msg_namelen = target_namelen;
        msgs[i].msg_iov = iovs[i];
        msgs[i].msg_iovlen = iovlen;
        msgs[i].msg_control = cmsg.len > 0 ? cmsg.storage.buf : nullptr;
        msgs[i].msg_controllen = cmsg.len;
        msgs[i].msg_flags = 0;
        msgs[i].msg_datalen = 0;
      }

      size_t sent_in_chunk = 0;
      send_retry_state_t retry_state;
      while (sent_in_chunk < chunk_count) {
        const auto remaining = static_cast<unsigned int>(chunk_count - sent_in_chunk);
        const ssize_t ret = sendmsg_x_fn(sockfd, &msgs[sent_in_chunk], remaining, 0);
        if (ret > 0) {
          sent_in_chunk += static_cast<size_t>(ret);
          total_sent += static_cast<size_t>(ret);
          retry_state.reset();
          continue;
        }

        const int err = (ret < 0) ? errno : EAGAIN;
        if (total_sent == 0 && (err == ENOSYS || err == EOPNOTSUPP || err == ENOTSUP)) {
          sendmsg_x_unsupported.store(true, std::memory_order_relaxed);
          BOOST_LOG(warning) << "sendmsg_x() unavailable (errno="sv << err << "), falling back to per-packet sendmsg()"sv;
          return false;
        }

        if (wait_for_send_retry(sockfd, err, retry_state)) {
          continue;
        }

        BOOST_LOG(warning) << "sendmsg_x() failed after sending "sv << total_sent
                           << "/"sv << send_info.block_count << " packets: errno="sv << err;
        // Return true if any packets were already sent so the caller does not duplicate them;
        // return false only if zero packets left the socket and fallback send() might succeed.
        return total_sent > 0;
      }
    }

    return true;
  }

  bool send(send_info_t &send_info) {
    auto sockfd = (int) send_info.native_socket;
    struct msghdr msg = {};

    // Convert the target address into a sockaddr
    struct sockaddr_in taddr_v4 = {};
    struct sockaddr_in6 taddr_v6 = {};
    if (send_info.target_address.is_v6()) {
      taddr_v6 = to_sockaddr(send_info.target_address.to_v6(), send_info.target_port);

      msg.msg_name = (struct sockaddr *) &taddr_v6;
      msg.msg_namelen = sizeof(taddr_v6);
    } else {
      taddr_v4 = to_sockaddr(send_info.target_address.to_v4(), send_info.target_port);

      msg.msg_name = (struct sockaddr *) &taddr_v4;
      msg.msg_namelen = sizeof(taddr_v4);
    }

    pktinfo_cmsg_t cmsg {};
    prepare_pktinfo_cmsg(send_info.source_address, send_info.target_address, cmsg);
    msg.msg_control = cmsg.len > 0 ? cmsg.storage.buf : nullptr;
    msg.msg_controllen = cmsg.len;

    struct iovec iovs[2] = {};
    int iovlen = 0;
    if (send_info.header && send_info.header_size > 0) {
      iovs[iovlen].iov_base = (void *) send_info.header;
      iovs[iovlen].iov_len = send_info.header_size;
      iovlen++;
    }
    iovs[iovlen].iov_base = (void *) send_info.payload;
    iovs[iovlen].iov_len = send_info.payload_size;
    iovlen++;

    msg.msg_iov = iovs;
    msg.msg_iovlen = iovlen;

    send_retry_state_t retry_state;
    while (true) {
      const auto bytes_sent = sendmsg(sockfd, &msg, 0);
      if (bytes_sent >= 0) {
        return true;
      }

      const int err = errno;
      if (wait_for_send_retry(sockfd, err, retry_state)) {
        continue;
      }

      BOOST_LOG(warning) << "sendmsg() failed: "sv << err;
      return false;
    }
  }

#ifdef SUNSHINE_TESTS
  bool test_macos_send_retry_policy(int simulated_errno, int fail_count, int &attempts_out) {
    send_retry_state_t state;
    attempts_out = 0;
    for (int i = 0; i < fail_count; ++i) {
      ++attempts_out;
      if (!wait_for_send_retry(-1, simulated_errno, state)) {
        return false;
      }
    }
    ++attempts_out;
    return true;
  }
#endif

  // We can't track QoS state separately for each destination on this OS,
  // so we keep a ref count to only disable QoS options when all clients
  // are disconnected.
  static std::atomic<int> qos_ref_count = 0;

  class qos_t: public deinit_t {
  public:
    qos_t(int sockfd, std::vector<std::tuple<int, int, int>> options):
        sockfd(sockfd),
        options(options) {
      qos_ref_count++;
    }

    virtual ~qos_t() {
      if (--qos_ref_count == 0) {
        for (const auto &tuple : options) {
          auto reset_val = std::get<2>(tuple);
          if (setsockopt(sockfd, std::get<0>(tuple), std::get<1>(tuple), &reset_val, sizeof(reset_val)) < 0) {
            BOOST_LOG(warning) << "Failed to reset option: "sv << errno;
          }
        }
      }
    }

  private:
    int sockfd;
    std::vector<std::tuple<int, int, int>> options;
  };

  /**
   * @brief Enables QoS on the given socket for traffic to the specified destination.
   * @param native_socket The native socket handle.
   * @param address The destination address for traffic sent on this socket.
   * @param port The destination port for traffic sent on this socket.
   * @param data_type The type of traffic sent on this socket.
   * @param dscp_tagging Specifies whether to enable DSCP tagging on outgoing traffic.
   */
  std::unique_ptr<deinit_t> enable_socket_qos(uintptr_t native_socket, boost::asio::ip::address &address, uint16_t port, qos_data_type_e data_type, bool dscp_tagging) {
    int sockfd = (int) native_socket;
    std::vector<std::tuple<int, int, int>> reset_options;

    // We can use SO_NET_SERVICE_TYPE to set link-layer prioritization without DSCP tagging
    int service_type = 0;
    switch (data_type) {
      case qos_data_type_e::video:
        service_type = NET_SERVICE_TYPE_VI;
        break;
      case qos_data_type_e::audio:
        service_type = NET_SERVICE_TYPE_VO;
        break;
      default:
        BOOST_LOG(error) << "Unknown traffic type: "sv << (int) data_type;
        break;
    }

    if (service_type) {
      if (setsockopt(sockfd, SOL_SOCKET, SO_NET_SERVICE_TYPE, &service_type, sizeof(service_type)) == 0) {
        // Reset SO_NET_SERVICE_TYPE to best-effort when QoS is disabled
        reset_options.emplace_back(std::make_tuple(SOL_SOCKET, SO_NET_SERVICE_TYPE, NET_SERVICE_TYPE_BE));
      } else {
        BOOST_LOG(error) << "Failed to set SO_NET_SERVICE_TYPE: "sv << errno;
      }
    }

    if (dscp_tagging) {
      int level;
      int option;
      if (address.is_v6()) {
        level = IPPROTO_IPV6;
        option = IPV6_TCLASS;
      } else {
        level = IPPROTO_IP;
        option = IP_TOS;
      }

      // The specific DSCP values here are chosen to be consistent with Windows,
      // except that we use CS6 instead of CS7 for audio traffic.
      int dscp = 0;
      switch (data_type) {
        case qos_data_type_e::video:
          dscp = 40;
          break;
        case qos_data_type_e::audio:
          dscp = 48;
          break;
        default:
          BOOST_LOG(error) << "Unknown traffic type: "sv << (int) data_type;
          break;
      }

      if (dscp) {
        // Shift to put the DSCP value in the correct position in the TOS field
        dscp <<= 2;

        if (setsockopt(sockfd, level, option, &dscp, sizeof(dscp)) == 0) {
          // Reset TOS to -1 when QoS is disabled
          reset_options.emplace_back(std::make_tuple(level, option, -1));
        } else {
          BOOST_LOG(error) << "Failed to set TOS/TCLASS: "sv << errno;
        }
      }
    }

    return std::make_unique<qos_t>(sockfd, reset_options);
  }

  std::string get_host_name() {
    try {
      return boost::asio::ip::host_name();
    } catch (boost::system::system_error &err) {
      BOOST_LOG(error) << "Failed to get hostname: "sv << err.what();
      return "Sunshine"s;
    }
  }

  class macos_high_precision_timer: public high_precision_timer {
  public:
    void sleep_for(const std::chrono::nanoseconds &duration) override {
      std::this_thread::sleep_for(duration);
    }

    operator bool() override {
      return true;
    }
  };

  std::unique_ptr<high_precision_timer> create_high_precision_timer() {
    return std::make_unique<macos_high_precision_timer>();
  }
}  // namespace platf

namespace dyn {
  void *handle(const std::vector<const char *> &libs) {
    void *handle;

    for (auto lib : libs) {
      handle = dlopen(lib, RTLD_LAZY | RTLD_LOCAL);
      if (handle) {
        return handle;
      }
    }

    std::stringstream ss;
    ss << "Couldn't find any of the following libraries: ["sv << libs.front();
    std::for_each(std::begin(libs) + 1, std::end(libs), [&](auto lib) {
      ss << ", "sv << lib;
    });

    ss << ']';

    BOOST_LOG(error) << ss.str();

    return nullptr;
  }

  int load(void *handle, const std::vector<std::tuple<apiproc *, const char *>> &funcs, bool strict) {
    int err = 0;
    for (auto &func : funcs) {
      TUPLE_2D_REF(fn, name, func);

      *fn = (void (*)()) dlsym(handle, name);

      if (!*fn && strict) {
        BOOST_LOG(error) << "Couldn't find function: "sv << name;

        err = -1;
      }
    }

    return err;
  }
}  // namespace dyn
