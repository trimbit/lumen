/**
 * @file src/platform/macos/virtual_display.m
 * @brief CGVirtualDisplay-based virtual display management for macOS 14+.
 *
 * Spawns a helper subprocess (vd_helper) to create and hold the virtual display.
 * This avoids process-level state in Sunshine (TCC, frameworks, etc.) that prevents
 * CGVirtualDisplay from registering with WindowServer when created in-process.
 *
 * This file is compiled with ARC (-fobjc-arc). See macos.cmake.
 */
#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#include <errno.h>
#include <fcntl.h>
#include <libproc.h>
#include <limits.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdatomic.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "virtual_display.h"

extern char **environ;

typedef struct {
  bool valid;
  int stream_width;
  int stream_height;
  int fps;
  int logical_width;
  int logical_height;
  int backing_width;
  int backing_height;
  uint32_t product_id;
  bool enable_hdr;
} vd_params_t;

// Lifecycle & IPC state protected by vd_mutex; display_id/edr_headroom readable lock-free.
static pthread_mutex_t vd_mutex = PTHREAD_MUTEX_INITIALIZER;
static pid_t vd_helper_pid = 0;
static _Atomic uint32_t vd_display_id = 0;
static _Atomic double vd_edr_headroom = 1.0;
static int vd_ctrl_pipe_write = -1;
static int vd_ctrl_pipe_read = -1;
static vd_params_t vd_last_params = {0};
static dispatch_source_t vd_destroy_timer = nil;
static uint64_t vd_destroy_gen = 0;

static void cancel_pending_destroy_locked(void) {
  ++vd_destroy_gen;
  if (vd_destroy_timer) {
    dispatch_source_cancel(vd_destroy_timer);
    vd_destroy_timer = nil;
  }
}

static bool is_warm_display_healthy_locked(uint32_t displayID) {
  if (vd_helper_pid <= 0 || displayID == 0 || !vd_last_params.valid) {
    return false;
  }

  // Verify vd_helper process is still alive (non-blocking).
  int status = 0;
  pid_t waited = waitpid(vd_helper_pid, &status, WNOHANG);
  if (waited != 0) {
    NSLog(@"[Sunshine] Warm virtual display %u helper (pid=%d) already exited; will recreate",
          displayID, vd_helper_pid);
    if (vd_ctrl_pipe_write != -1) {
      close(vd_ctrl_pipe_write);
      vd_ctrl_pipe_write = -1;
    }
    if (vd_ctrl_pipe_read != -1) {
      close(vd_ctrl_pipe_read);
      vd_ctrl_pipe_read = -1;
    }
    vd_helper_pid = 0;
    atomic_store_explicit(&vd_display_id, 0, memory_order_release);
    atomic_store_explicit(&vd_edr_headroom, 1.0, memory_order_release);
    vd_last_params.valid = false;
    return false;
  }

  // Verify WindowServer still lists the display as active (e.g. survived sleep/wake).
  CGDirectDisplayID activeDisplays[32];
  uint32_t displayCount = 0;
  BOOL found = NO;
  if (CGGetActiveDisplayList(32, activeDisplays, &displayCount) == kCGErrorSuccess) {
    for (uint32_t i = 0; i < displayCount; i++) {
      if (activeDisplays[i] == displayID) {
        found = YES;
        break;
      }
    }
  }
  if (!found) {
    NSLog(@"[Sunshine] Warm virtual display %u missing from CGGetActiveDisplayList; will recreate", displayID);
    return false;
  }

  CGDisplayModeRef mode = CGDisplayCopyDisplayMode(displayID);
  if (!mode) {
    return false;
  }
  const size_t logicalW = CGDisplayModeGetWidth(mode);
  const size_t logicalH = CGDisplayModeGetHeight(mode);
  const size_t pixelW = CGDisplayModeGetPixelWidth(mode);
  const size_t pixelH = CGDisplayModeGetPixelHeight(mode);
  CFRelease(mode);

  if (logicalW != (size_t)vd_last_params.logical_width ||
      logicalH != (size_t)vd_last_params.logical_height ||
      pixelW != (size_t)vd_last_params.backing_width ||
      pixelH != (size_t)vd_last_params.backing_height) {
    NSLog(@"[Sunshine] Warm virtual display %u mode drifted (%zux%zu / %zux%zu); will recreate",
          displayID, logicalW, logicalH, pixelW, pixelH);
    return false;
  }

  return true;
}

static bool params_match_locked(int stream_width, int stream_height, int fps,
                                int logical_width, int logical_height,
                                int backing_width, int backing_height,
                                uint32_t product_id, bool enable_hdr) {
  return vd_last_params.valid &&
         vd_last_params.stream_width == stream_width &&
         vd_last_params.stream_height == stream_height &&
         vd_last_params.fps == fps &&
         vd_last_params.logical_width == logical_width &&
         vd_last_params.logical_height == logical_height &&
         vd_last_params.backing_width == backing_width &&
         vd_last_params.backing_height == backing_height &&
         vd_last_params.product_id == product_id &&
         vd_last_params.enable_hdr == enable_hdr;
}

static bool write_all(int fd, const char *data, size_t len) {
  size_t written = 0;
  while (written < len) {
    ssize_t n = write(fd, data + written, len - written);
    if (n < 0) {
      if (errno == EINTR) {
        continue;
      }
      return false;
    }
    if (n == 0) {
      return false;
    }
    written += (size_t)n;
  }
  return true;
}

static ssize_t read_line_with_timeout(int fd, char *buf, size_t buf_size, int timeout_ms) {
  if (fd < 0 || !buf || buf_size < 2) {
    return -1;
  }

  struct timespec start_ts;
  clock_gettime(CLOCK_MONOTONIC, &start_ts);
  const int64_t deadline_ms =
    (int64_t)start_ts.tv_sec * 1000LL + (int64_t)start_ts.tv_nsec / 1000000LL + (int64_t)timeout_ms;

  size_t pos = 0;
  while (pos + 1 < buf_size) {
    struct timespec now_ts;
    clock_gettime(CLOCK_MONOTONIC, &now_ts);
    const int64_t now_ms =
      (int64_t)now_ts.tv_sec * 1000LL + (int64_t)now_ts.tv_nsec / 1000000LL;
    const int64_t rem_ms = deadline_ms - now_ms;
    if (rem_ms <= 0) {
      break;
    }

    struct pollfd pfd;
    pfd.fd = fd;
    pfd.events = POLLIN;
    pfd.revents = 0;
    const int wait_ms = rem_ms > INT_MAX ? INT_MAX : (int)rem_ms;
    int pr = poll(&pfd, 1, wait_ms);
    if (pr < 0) {
      if (errno == EINTR) {
        continue;
      }
      return -1;
    }
    if (pr == 0) {
      break;
    }
    if (pfd.revents & (POLLIN | POLLHUP)) {
      char ch = 0;
      ssize_t r = read(fd, &ch, 1);
      if (r < 0) {
        if (errno == EINTR) {
          continue;
        }
        return -1;
      }
      if (r == 0) {
        break;
      }
      if (ch == '\n') {
        buf[pos] = '\0';
        return (ssize_t)pos;
      }
      if (ch != '\r') {
        buf[pos++] = ch;
      }
    } else if (pfd.revents & (POLLERR | POLLNVAL)) {
      return -1;
    }
  }
  buf[pos] = '\0';
  return pos > 0 ? (ssize_t)pos : 0;
}

// Get the path to the vd_helper binary (same directory as sunshine)
static NSString *helperPath(void) {
  NSString *mainExe = [[NSBundle mainBundle] executablePath];
  if (!mainExe) {
    // Fallback: use /proc/self or _NSGetExecutablePath
    char buf[4096];
    uint32_t size = sizeof(buf);
    if (_NSGetExecutablePath(buf, &size) == 0) {
      mainExe = [[NSString stringWithUTF8String:buf] stringByResolvingSymlinksInPath];
    }
  }
  if (!mainExe) return nil;
  NSString *dir = [mainExe stringByDeletingLastPathComponent];
  return [dir stringByAppendingPathComponent:@"vd_helper"];
}

// Clean up any stale orphaned vd_helper processes owned by the current user
static void cleanup_existing_vd_helpers(void) {
  pid_t pids[1024];
  int bytes = proc_listpids(PROC_ALL_PIDS, 0, pids, sizeof(pids));
  if (bytes <= 0) return;
  int count = bytes / (int)sizeof(pid_t);
  pid_t my_pid = getpid();
  uid_t my_uid = getuid();

  for (int i = 0; i < count; i++) {
    pid_t p = pids[i];
    if (p <= 1 || p == my_pid) continue;

    struct proc_bsdinfo bsdinfo;
    if (proc_pidinfo(p, PROC_PIDTBSDINFO, 0, &bsdinfo, sizeof(bsdinfo)) <= 0) continue;
    if (bsdinfo.pbi_uid != my_uid) continue;

    char path[PROC_PIDPATHINFO_MAXSIZE];
    if (proc_pidpath(p, path, sizeof(path)) > 0) {
      const char *slash = strrchr(path, '/');
      const char *base = slash ? (slash + 1) : path;
      if (strcmp(base, "vd_helper") == 0) {
        NSLog(@"[Sunshine] Found stale vd_helper (pid=%d), terminating with SIGKILL", p);
        kill(p, SIGKILL);
        int status;
        waitpid(p, &status, 0);
      }
    }
  }
}

// Terminate a helper process reliably with SIGTERM, stdin EOF, and SIGKILL fallback
static void terminate_helper_process(pid_t pid, uint32_t display_id) {
  if (pid <= 0) return;

  NSLog(@"[Sunshine] Destroying virtual display %u (terminating vd_helper pid=%d)", display_id, pid);

  // Close stdin/stdout control pipes to signal EOF to vd_helper
  if (vd_ctrl_pipe_write != -1) {
    close(vd_ctrl_pipe_write);
    vd_ctrl_pipe_write = -1;
  }
  if (vd_ctrl_pipe_read != -1) {
    close(vd_ctrl_pipe_read);
    vd_ctrl_pipe_read = -1;
  }

  kill(pid, SIGTERM);

  int status;
  bool exited = false;
  for (int i = 0; i < 75; i++) {
    pid_t waited = waitpid(pid, &status, WNOHANG);
    if (waited == pid || (waited == -1 && errno == ECHILD)) {
      exited = true;
      break;
    }
    usleep(20000); // 20ms
  }

  if (!exited) {
    NSLog(@"[Sunshine] vd_helper (pid=%d) did not terminate within 1.5s, sending SIGKILL", pid);
    kill(pid, SIGKILL);
    waitpid(pid, &status, 0);
  }

  NSLog(@"[Sunshine] Destroyed virtual display %u (vd_helper pid=%d exited)", display_id, pid);
  const char *home = getenv("HOME");
  if (home && home[0] != '\0') {
    NSString *vdIdPath = [[[NSString stringWithUTF8String:home]
      stringByAppendingPathComponent:@".config/sunshine"]
      stringByAppendingPathComponent:@"sunshine_vd_id"];
    [[NSFileManager defaultManager] removeItemAtPath:vdIdPath error:nil];
  }
}

static NSString *virtual_display_id_file_path(void) {
  const char *home = getenv("HOME");
  if (!home || home[0] == '\0') {
    return nil;
  }
  NSString *dir = [[NSString stringWithUTF8String:home] stringByAppendingPathComponent:@".config/sunshine"];
  return [dir stringByAppendingPathComponent:@"sunshine_vd_id"];
}

static void write_virtual_display_id_file(uint32_t display_id) {
  NSString *path = virtual_display_id_file_path();
  if (!path) {
    return;
  }
  NSString *dir = [path stringByDeletingLastPathComponent];
  [[NSFileManager defaultManager] createDirectoryAtPath:dir
                            withIntermediateDirectories:YES
                                             attributes:nil
                                                  error:nil];
  [@(display_id).stringValue writeToFile:path atomically:YES encoding:NSUTF8StringEncoding error:nil];
}

// Must be called with vd_mutex held.
static uint32_t virtual_display_create_locked(int stream_width, int stream_height, int fps,
                                              int logical_width, int logical_height,
                                              int backing_width, int backing_height,
                                              uint32_t product_id, bool enable_hdr) {
  // Destroy existing display first if active
  if (vd_helper_pid > 0) {
    terminate_helper_process(vd_helper_pid, atomic_load_explicit(&vd_display_id, memory_order_relaxed));
    vd_helper_pid = 0;
    atomic_store_explicit(&vd_display_id, 0, memory_order_release);
    atomic_store_explicit(&vd_edr_headroom, 1.0, memory_order_release);
    vd_last_params.valid = false;
  }

  // Clean up any stale orphaned vd_helper processes from previous runs/crashes
  cleanup_existing_vd_helpers();

  NSString *helper = helperPath();
  if (!helper) {
    NSLog(@"[Sunshine] Could not determine vd_helper path");
    return 0;
  }

  if (![[NSFileManager defaultManager] isExecutableFileAtPath:helper]) {
    NSLog(@"[Sunshine] vd_helper not found at: %@", helper);
    return 0;
  }

  NSLog(@"[Sunshine] Spawning vd_helper: %@ stream=%dx%d logical=%dx%d backing=%dx%d fps=%d product=%u hdr=%s",
        helper, stream_width, stream_height, logical_width, logical_height,
        backing_width, backing_height, fps, product_id, enable_hdr ? "yes" : "no");

  // Pipe for reading displayID from child's stdout
  int outpipe[2];
  if (pipe(outpipe) != 0) {
    NSLog(@"[Sunshine] pipe() for stdout failed: %s", strerror(errno));
    return 0;
  }

  // Pipe for monitoring parent lifecycle and sending resize commands via child's stdin
  int inpipe[2];
  if (pipe(inpipe) != 0) {
    NSLog(@"[Sunshine] pipe() for stdin failed: %s", strerror(errno));
    close(outpipe[0]);
    close(outpipe[1]);
    return 0;
  }

  // Suppress SIGPIPE on parent's write end so a crashed vd_helper returns EPIPE instead of killing Lumen.
  if (fcntl(inpipe[1], F_SETNOSIGPIPE, 1) != 0) {
    NSLog(@"[Sunshine] fcntl(F_SETNOSIGPIPE) failed: %s", strerror(errno));
  }

  // Build argv
  char streamWidthStr[16], streamHeightStr[16], fpsStr[16];
  char logicalWidthStr[16], logicalHeightStr[16], backingWidthStr[16], backingHeightStr[16], productIDStr[16];
  snprintf(streamWidthStr, sizeof(streamWidthStr), "%d", stream_width);
  snprintf(streamHeightStr, sizeof(streamHeightStr), "%d", stream_height);
  snprintf(fpsStr, sizeof(fpsStr), "%d", fps);
  snprintf(logicalWidthStr, sizeof(logicalWidthStr), "%d", logical_width);
  snprintf(logicalHeightStr, sizeof(logicalHeightStr), "%d", logical_height);
  snprintf(backingWidthStr, sizeof(backingWidthStr), "%d", backing_width);
  snprintf(backingHeightStr, sizeof(backingHeightStr), "%d", backing_height);
  snprintf(productIDStr, sizeof(productIDStr), "%u", product_id);
  const char *hdrStr = enable_hdr ? "1" : "0";

  const char *argv[] = {
    [helper fileSystemRepresentation],
    streamWidthStr,
    streamHeightStr,
    fpsStr,
    logicalWidthStr,
    logicalHeightStr,
    backingWidthStr,
    backingHeightStr,
    productIDStr,
    hdrStr,
    NULL
  };

  // Set up posix_spawn file actions
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  // Child's stdout -> outpipe write end
  posix_spawn_file_actions_adddup2(&actions, outpipe[1], STDOUT_FILENO);
  posix_spawn_file_actions_addclose(&actions, outpipe[0]);
  posix_spawn_file_actions_addclose(&actions, outpipe[1]);
  // Child's stdin -> inpipe read end
  posix_spawn_file_actions_adddup2(&actions, inpipe[0], STDIN_FILENO);
  posix_spawn_file_actions_addclose(&actions, inpipe[0]);
  posix_spawn_file_actions_addclose(&actions, inpipe[1]);

  // 仅继承显式映射的管道和标准错误，避免辅助进程占住服务端口与实例锁。
  posix_spawn_file_actions_addinherit_np(&actions, STDERR_FILENO);
  posix_spawnattr_t attributes;
  int err = posix_spawnattr_init(&attributes);
  pid_t pid;
  if (err == 0) {
    err = posix_spawnattr_setflags(&attributes, POSIX_SPAWN_CLOEXEC_DEFAULT);
    if (err == 0) {
      err = posix_spawn(&pid, argv[0], &actions, &attributes, (char *const *)argv, environ);
    }
    posix_spawnattr_destroy(&attributes);
  }
  posix_spawn_file_actions_destroy(&actions);

  // Close child's ends in parent
  close(outpipe[1]);
  close(inpipe[0]);

  if (err != 0) {
    NSLog(@"[Sunshine] posix_spawn failed: %s", strerror(err));
    close(outpipe[0]);
    close(inpipe[1]);
    return 0;
  }

  vd_ctrl_pipe_write = inpipe[1];
  vd_ctrl_pipe_read = outpipe[0];
  NSLog(@"[Sunshine] vd_helper spawned (pid=%d)", pid);

  // Read full displayID line from child's stdout (with 10s timeout via poll)
  char buf[64] = {0};
  ssize_t n = read_line_with_timeout(vd_ctrl_pipe_read, buf, sizeof(buf), 10000);
  if (n <= 0) {
    NSLog(@"[Sunshine] vd_helper produced no output, killing");
    terminate_helper_process(pid, 0);
    return 0;
  }

  char *endptr = NULL;
  uint32_t displayID = (uint32_t)strtoul(buf, &endptr, 10);
  if (displayID == 0) {
    NSLog(@"[Sunshine] vd_helper returned displayID=0, killing");
    terminate_helper_process(pid, 0);
    return 0;
  }

  double measuredEDR = 1.0;
  if (endptr && *endptr != '\0') {
    char *edrEnd = NULL;
    double parsedEDR = strtod(endptr, &edrEnd);
    if (edrEnd != endptr && isfinite(parsedEDR) && parsedEDR > 1.0) {
      measuredEDR = parsedEDR;
    }
  }

  vd_helper_pid = pid;
  atomic_store_explicit(&vd_display_id, displayID, memory_order_release);
  atomic_store_explicit(&vd_edr_headroom, measuredEDR, memory_order_release);
  vd_last_params = (vd_params_t){
    .valid = true,
    .stream_width = stream_width,
    .stream_height = stream_height,
    .fps = fps,
    .logical_width = logical_width,
    .logical_height = logical_height,
    .backing_width = backing_width,
    .backing_height = backing_height,
    .product_id = product_id,
    .enable_hdr = enable_hdr,
  };

  NSLog(@"[Sunshine] Virtual display %u created via vd_helper (pid=%d, edr_headroom=%.2fx)", displayID, pid, measuredEDR);

  // Write display ID to file so launch scripts can find the virtual display
  write_virtual_display_id_file(displayID);

  // Verify from parent process too
  CGDirectDisplayID activeDisplays[32];
  uint32_t displayCount = 0;
  if (CGGetActiveDisplayList(32, activeDisplays, &displayCount) == kCGErrorSuccess) {
    BOOL found = NO;
    for (uint32_t i = 0; i < displayCount; i++) {
      if (activeDisplays[i] == displayID) { found = YES; break; }
    }
    NSLog(@"[Sunshine] Parent sees display %u: %@ in CGGetActiveDisplayList (%u total)",
          displayID, found ? @"FOUND" : @"NOT found", displayCount);
  }

  return displayID;
}

uint32_t virtual_display_create_ex(int stream_width, int stream_height, int fps,
                                   int logical_width, int logical_height,
                                   int backing_width, int backing_height,
                                   uint32_t product_id, bool enable_hdr,
                                   bool *out_reused) {
  if (out_reused) {
    *out_reused = false;
  }

  pthread_mutex_lock(&vd_mutex);
  cancel_pending_destroy_locked();

  const uint32_t existingID = atomic_load_explicit(&vd_display_id, memory_order_acquire);
  if (params_match_locked(stream_width, stream_height, fps,
                          logical_width, logical_height,
                          backing_width, backing_height,
                          product_id, enable_hdr) &&
      is_warm_display_healthy_locked(existingID)) {
    NSLog(@"[Sunshine] Reusing warm virtual display %u (%dx%d@%dHz, hdr=%s)",
          existingID, stream_width, stream_height, fps, enable_hdr ? "yes" : "no");
    if (out_reused) {
      *out_reused = true;
    }
    pthread_mutex_unlock(&vd_mutex);
    return existingID;
  }

  uint32_t displayID = virtual_display_create_locked(stream_width, stream_height, fps,
                                                     logical_width, logical_height,
                                                     backing_width, backing_height,
                                                     product_id, enable_hdr);
  pthread_mutex_unlock(&vd_mutex);
  return displayID;
}

uint32_t virtual_display_create(int stream_width, int stream_height, int fps,
                                int logical_width, int logical_height,
                                int backing_width, int backing_height,
                                uint32_t product_id, bool enable_hdr) {
  return virtual_display_create_ex(stream_width, stream_height, fps,
                                   logical_width, logical_height,
                                   backing_width, backing_height,
                                   product_id, enable_hdr, NULL);
}

uint32_t virtual_display_resize_ex(int stream_width, int stream_height, int fps,
                                   int logical_width, int logical_height,
                                   int backing_width, int backing_height,
                                   uint32_t product_id, bool enable_hdr,
                                   bool *out_recreated) {
  if (out_recreated) {
    *out_recreated = false;
  }

  pthread_mutex_lock(&vd_mutex);
  cancel_pending_destroy_locked();
  // Never spawn a fresh virtual display if the active display was already destroyed (e.g. concurrent disconnect).
  if (vd_helper_pid <= 0) {
    pthread_mutex_unlock(&vd_mutex);
    return 0;
  }

  const bool hidpi = (logical_width != stream_width || logical_height != stream_height) ||
                     (backing_width != logical_width || backing_height != logical_height);

  if (vd_ctrl_pipe_write != -1 && vd_ctrl_pipe_read != -1 && !hidpi) {
    char cmd[128];
    int len = snprintf(cmd, sizeof(cmd), "RESIZE %d %d %d %d %d %d %d\n",
                       logical_width, logical_height, backing_width, backing_height,
                       fps, hidpi ? 1 : 0, enable_hdr ? 1 : 0);
    if (len > 0 && (size_t)len < sizeof(cmd) && write_all(vd_ctrl_pipe_write, cmd, (size_t)len)) {
      char resp[64] = {0};
      ssize_t n = read_line_with_timeout(vd_ctrl_pipe_read, resp, sizeof(resp), 3000);
      if (n > 0 && strncmp(resp, "OK ", 3) == 0) {
        uint32_t newID = (uint32_t)strtoul(resp + 3, NULL, 10);
        if (newID != 0) {
          atomic_store_explicit(&vd_display_id, newID, memory_order_release);
          vd_last_params = (vd_params_t){
            .valid = true,
            .stream_width = stream_width,
            .stream_height = stream_height,
            .fps = fps,
            .logical_width = logical_width,
            .logical_height = logical_height,
            .backing_width = backing_width,
            .backing_height = backing_height,
            .product_id = product_id,
            .enable_hdr = enable_hdr,
          };
          NSLog(@"[Sunshine] Resized virtual display %u in-place to %dx%d@%d",
                newID, backing_width, backing_height, fps);
          pthread_mutex_unlock(&vd_mutex);
          return newID;
        }
      }
    }
  }

  // Fallback: recreate virtual display while still holding vd_mutex so destroy() cannot interleave.
  const vd_params_t prev_params = vd_last_params;
  if (out_recreated) {
    *out_recreated = true;
  }
  uint32_t newID = virtual_display_create_locked(stream_width, stream_height, fps,
                                                 logical_width, logical_height,
                                                 backing_width, backing_height,
                                                 product_id, enable_hdr);
  if (newID == 0 && prev_params.valid) {
    NSLog(@"[Sunshine] Virtual display resize recreate failed; restoring previous %dx%d@%d",
          prev_params.stream_width, prev_params.stream_height, prev_params.fps);
    virtual_display_create_locked(prev_params.stream_width, prev_params.stream_height, prev_params.fps,
                                  prev_params.logical_width, prev_params.logical_height,
                                  prev_params.backing_width, prev_params.backing_height,
                                  prev_params.product_id, prev_params.enable_hdr);
  }
  pthread_mutex_unlock(&vd_mutex);
  return newID;
}

uint32_t virtual_display_resize(int stream_width, int stream_height, int fps,
                                int logical_width, int logical_height,
                                int backing_width, int backing_height,
                                uint32_t product_id, bool enable_hdr) {
  return virtual_display_resize_ex(stream_width, stream_height, fps,
                                   logical_width, logical_height,
                                   backing_width, backing_height,
                                   product_id, enable_hdr, NULL);
}

void virtual_display_destroy(void) {
  pthread_mutex_lock(&vd_mutex);
  cancel_pending_destroy_locked();

  if (vd_helper_pid > 0) {
    terminate_helper_process(vd_helper_pid, atomic_load_explicit(&vd_display_id, memory_order_relaxed));
    vd_helper_pid = 0;
    atomic_store_explicit(&vd_display_id, 0, memory_order_release);
    atomic_store_explicit(&vd_edr_headroom, 1.0, memory_order_release);
    vd_last_params.valid = false;
  }

  pthread_mutex_unlock(&vd_mutex);
}

void virtual_display_schedule_destroy(int delay_seconds) {
  if (delay_seconds <= 0) {
    virtual_display_destroy();
    return;
  }

  pthread_mutex_lock(&vd_mutex);
  if (vd_helper_pid <= 0) {
    cancel_pending_destroy_locked();
    pthread_mutex_unlock(&vd_mutex);
    return;
  }

  cancel_pending_destroy_locked();
  const uint64_t expected_gen = vd_destroy_gen;
  const uint32_t current_id = atomic_load_explicit(&vd_display_id, memory_order_relaxed);
  NSLog(@"[Sunshine] Keeping virtual display %u alive for %ds for fast reconnect",
        current_id, delay_seconds);

  dispatch_queue_t q = dispatch_get_global_queue(QOS_CLASS_UTILITY, 0);
  dispatch_source_t timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, q);
  if (timer) {
    dispatch_source_set_timer(
      timer,
      dispatch_time(DISPATCH_TIME_NOW, (int64_t)delay_seconds * (int64_t)NSEC_PER_SEC),
      DISPATCH_TIME_FOREVER,
      (uint64_t)NSEC_PER_SEC
    );
    dispatch_source_set_event_handler(timer, ^{
      pthread_mutex_lock(&vd_mutex);
      if (vd_destroy_gen == expected_gen) {
        if (vd_destroy_timer) {
          dispatch_source_cancel(vd_destroy_timer);
          vd_destroy_timer = nil;
        }
        if (vd_helper_pid > 0) {
          const uint32_t expired_id = atomic_load_explicit(&vd_display_id, memory_order_relaxed);
          NSLog(@"[Sunshine] Virtual display %u keep-alive (%ds) expired; destroying",
                expired_id, delay_seconds);
          terminate_helper_process(vd_helper_pid, expired_id);
          vd_helper_pid = 0;
          atomic_store_explicit(&vd_display_id, 0, memory_order_release);
          atomic_store_explicit(&vd_edr_headroom, 1.0, memory_order_release);
          vd_last_params.valid = false;
        }
      }
      pthread_mutex_unlock(&vd_mutex);
    });
    vd_destroy_timer = timer;
    dispatch_resume(timer);
  }
  pthread_mutex_unlock(&vd_mutex);
}

void virtual_display_cancel_destroy(void) {
  pthread_mutex_lock(&vd_mutex);
  cancel_pending_destroy_locked();
  pthread_mutex_unlock(&vd_mutex);
}

uint32_t virtual_display_get_id(void) {
  return atomic_load_explicit(&vd_display_id, memory_order_acquire);
}

double virtual_display_get_edr_headroom(void) {
  return atomic_load_explicit(&vd_edr_headroom, memory_order_acquire);
}
