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
#include <libproc.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#include "virtual_display.h"

extern char **environ;

// State protected by mutex
static pthread_mutex_t vd_mutex = PTHREAD_MUTEX_INITIALIZER;
static pid_t vd_helper_pid = 0;
static uint32_t vd_display_id = 0;
static double vd_edr_headroom = 1.0;
static int vd_ctrl_pipe_write = -1;
static int vd_ctrl_pipe_read = -1;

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
      if (strstr(path, "vd_helper") != NULL) {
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
  for (int i = 0; i < 15; i++) {
    pid_t waited = waitpid(pid, &status, WNOHANG);
    if (waited == pid || (waited == -1 && errno == ECHILD)) {
      exited = true;
      break;
    }
    usleep(100000); // 100ms
  }

  if (!exited) {
    NSLog(@"[Sunshine] vd_helper (pid=%d) did not terminate within 1.5s, sending SIGKILL", pid);
    kill(pid, SIGKILL);
    waitpid(pid, &status, 0);
  }

  NSLog(@"[Sunshine] Destroyed virtual display %u (vd_helper pid=%d exited)", display_id, pid);
  [[NSFileManager defaultManager] removeItemAtPath:@"/tmp/sunshine_vd_id" error:nil];
}

uint32_t virtual_display_create(int stream_width, int stream_height, int fps,
                                int logical_width, int logical_height,
                                int backing_width, int backing_height,
                                uint32_t product_id, bool enable_hdr) {
  pthread_mutex_lock(&vd_mutex);

  // Destroy existing display first if active
  if (vd_helper_pid > 0) {
    terminate_helper_process(vd_helper_pid, vd_display_id);
    vd_helper_pid = 0;
    vd_display_id = 0;
    vd_edr_headroom = 1.0;
  }

  // Clean up any stale orphaned vd_helper processes from previous runs/crashes
  cleanup_existing_vd_helpers();

  NSString *helper = helperPath();
  if (!helper) {
    NSLog(@"[Sunshine] Could not determine vd_helper path");
    pthread_mutex_unlock(&vd_mutex);
    return 0;
  }

  if (![[NSFileManager defaultManager] isExecutableFileAtPath:helper]) {
    NSLog(@"[Sunshine] vd_helper not found at: %@", helper);
    pthread_mutex_unlock(&vd_mutex);
    return 0;
  }

  NSLog(@"[Sunshine] Spawning vd_helper: %@ stream=%dx%d logical=%dx%d backing=%dx%d fps=%d product=%u hdr=%s",
        helper, stream_width, stream_height, logical_width, logical_height,
        backing_width, backing_height, fps, product_id, enable_hdr ? "yes" : "no");

  // Pipe for reading displayID from child's stdout
  int outpipe[2];
  if (pipe(outpipe) != 0) {
    NSLog(@"[Sunshine] pipe() for stdout failed: %s", strerror(errno));
    pthread_mutex_unlock(&vd_mutex);
    return 0;
  }

  // Pipe for monitoring parent lifecycle via child's stdin
  int inpipe[2];
  if (pipe(inpipe) != 0) {
    NSLog(@"[Sunshine] pipe() for stdin failed: %s", strerror(errno));
    close(outpipe[0]);
    close(outpipe[1]);
    pthread_mutex_unlock(&vd_mutex);
    return 0;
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
    pthread_mutex_unlock(&vd_mutex);
    return 0;
  }

  vd_ctrl_pipe_write = inpipe[1];
  vd_ctrl_pipe_read = outpipe[0];
  NSLog(@"[Sunshine] vd_helper spawned (pid=%d)", pid);

  // Read displayID from child's stdout (with timeout)
  char buf[64] = {0};
  ssize_t n = 0;
  fd_set readfds;
  struct timeval tv;
  tv.tv_sec = 10;
  tv.tv_usec = 0;
  FD_ZERO(&readfds);
  FD_SET(vd_ctrl_pipe_read, &readfds);

  int sel = select(vd_ctrl_pipe_read + 1, &readfds, NULL, NULL, &tv);
  if (sel > 0) {
    n = read(vd_ctrl_pipe_read, buf, sizeof(buf) - 1);
  }

  if (n <= 0) {
    NSLog(@"[Sunshine] vd_helper produced no output, killing");
    terminate_helper_process(pid, 0);
    pthread_mutex_unlock(&vd_mutex);
    return 0;
  }

  char *endptr = NULL;
  uint32_t displayID = (uint32_t)strtoul(buf, &endptr, 10);
  if (displayID == 0) {
    NSLog(@"[Sunshine] vd_helper returned displayID=0, killing");
    terminate_helper_process(pid, 0);
    pthread_mutex_unlock(&vd_mutex);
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
  vd_display_id = displayID;
  vd_edr_headroom = measuredEDR;

  NSLog(@"[Sunshine] Virtual display %u created via vd_helper (pid=%d, edr_headroom=%.2fx)", displayID, pid, measuredEDR);

  // Write display ID to file so launch scripts can find the virtual display
  [@(displayID).stringValue writeToFile:@"/tmp/sunshine_vd_id" atomically:YES encoding:NSUTF8StringEncoding error:nil];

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

  pthread_mutex_unlock(&vd_mutex);
  return displayID;
}

uint32_t virtual_display_resize(int stream_width, int stream_height, int fps,
                                int logical_width, int logical_height,
                                int backing_width, int backing_height,
                                uint32_t product_id, bool enable_hdr) {
  pthread_mutex_lock(&vd_mutex);
  const bool hidpi = (logical_width != stream_width || logical_height != stream_height) ||
                     (backing_width != logical_width || backing_height != logical_height);

  if (vd_helper_pid > 0 && vd_ctrl_pipe_write != -1 && vd_ctrl_pipe_read != -1 && !hidpi) {
    char cmd[128];
    int len = snprintf(cmd, sizeof(cmd), "RESIZE %d %d %d %d %d %d %d\n",
                       logical_width, logical_height, backing_width, backing_height,
                       fps, hidpi ? 1 : 0, enable_hdr ? 1 : 0);
    if (len > 0 && write(vd_ctrl_pipe_write, cmd, (size_t)len) == len) {
      char resp[64] = {0};
      fd_set readfds;
      struct timeval tv;
      tv.tv_sec = 3;
      tv.tv_usec = 0;
      FD_ZERO(&readfds);
      FD_SET(vd_ctrl_pipe_read, &readfds);
      int sel = select(vd_ctrl_pipe_read + 1, &readfds, NULL, NULL, &tv);
      if (sel > 0) {
        ssize_t n = read(vd_ctrl_pipe_read, resp, sizeof(resp) - 1);
        if (n > 0 && strncmp(resp, "OK ", 3) == 0) {
          uint32_t newID = (uint32_t)strtoul(resp + 3, NULL, 10);
          if (newID != 0) {
            vd_display_id = newID;
            NSLog(@"[Sunshine] Resized virtual display %u in-place to %dx%d@%d",
                  newID, backing_width, backing_height, fps);
            pthread_mutex_unlock(&vd_mutex);
            return newID;
          }
        }
      }
    }
  }
  pthread_mutex_unlock(&vd_mutex);

  // Fallback: recreate virtual display (e.g. HiDPI, >4K, or first-time create)
  return virtual_display_create(stream_width, stream_height, fps,
                                logical_width, logical_height,
                                backing_width, backing_height,
                                product_id, enable_hdr);
}

void virtual_display_destroy(void) {
  pthread_mutex_lock(&vd_mutex);

  if (vd_helper_pid > 0) {
    terminate_helper_process(vd_helper_pid, vd_display_id);
    vd_helper_pid = 0;
    vd_display_id = 0;
    vd_edr_headroom = 1.0;
  }

  pthread_mutex_unlock(&vd_mutex);
}

uint32_t virtual_display_get_id(void) {
  pthread_mutex_lock(&vd_mutex);
  uint32_t result = vd_display_id;
  pthread_mutex_unlock(&vd_mutex);
  return result;
}

double virtual_display_get_edr_headroom(void) {
  pthread_mutex_lock(&vd_mutex);
  double result = vd_edr_headroom;
  pthread_mutex_unlock(&vd_mutex);
  return result;
}
