/**
 * @file src/platform/macos/input.mm
 * @brief Definitions for macOS input handling.
 */
// standard includes
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

// platform includes
#include <ApplicationServices/ApplicationServices.h>
#import <AppKit/AppKit.h>
#import <Carbon/Carbon.h>
#include <CoreFoundation/CoreFoundation.h>
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <ImageIO/ImageIO.h>
#include <IOKit/hidsystem/IOLLEvent.h>
#include <IOKit/hidsystem/ev_keymap.h>
#include <mach/mach.h>

// local includes
#include "src/config.h"
#include "src/display_device.h"
#include "src/input.h"
#include "src/logging.h"
#include "src/platform/common.h"
#include "src/utility.h"
#include "src/platform/macos/gamepad.h"
#include "src/platform/macos/hid_gamepad.h"
#include "src/platform/macos/keyboard_input.h"
#include "src/platform/macos/touch_input.h"
#include "src/platform/macos/unicode_input.h"

// Maximum number of gamepads supported
#define MAX_GAMEPADS 4

/**
 * @brief Delay for a double click, in milliseconds.
 * @todo Make this configurable.
 */
constexpr std::chrono::milliseconds MULTICLICK_DELAY_MS(500);

namespace platf {
  using namespace std::literals;

  constexpr int WHEEL_DELTA = 120;
  constexpr double DEFAULT_SCROLLWHEEL_SCALING = 0.3125;
  constexpr int DEFAULT_SCROLL_LINES_PER_DETENT = 5;

  enum class gamepad_mode_e { NONE, HID, EMULATION };

  struct macos_keyboard_state_t {
    CGEventSourceRef source {};
    CGEventFlags kb_flags {};
    macos::caps_lock_state_t caps_lock {};
    std::string last_non_ascii_source_id;
    bool alive {true};
    std::mutex mutex;
  };

  struct macos_input_t {
  public:
    CGDirectDisplayID display {};
    CGFloat displayScaling {};
    CGEventSourceRef source {};

    // A client-relative mouse stream starts before the system cursor has
    // necessarily entered the virtual display. Keep the last point in the
    // virtual display's logical coordinate space so the first relative move
    // is not repeatedly clamped to the display's upper-left corner.
    CGPoint virtual_mouse_location {};
    CGDirectDisplayID virtual_mouse_display {};
    bool virtual_mouse_location_valid {};
    std::mutex virtual_mouse_mutex;

    // keyboard related stuff
    std::shared_ptr<macos_keyboard_state_t> keyboard;

    // mouse related stuff
    CGEventRef mouse_event {};  // mouse event source
    bool mouse_down[3] {};  // mouse button status
    std::chrono::steady_clock::steady_clock::time_point last_mouse_event[3][2];  // timestamp of last mouse events

    // macOS scroll speed configuration
    double scrollwheel_scaling {DEFAULT_SCROLLWHEEL_SCALING};
    int scroll_lines_per_detent {DEFAULT_SCROLL_LINES_PER_DETENT};

    // gamepad support: HID mode (virtual HID device) with emulation fallback
    bool hid_available {};
    gamepad_mode_e gamepad_modes[MAX_GAMEPADS] {};
    HIDGamepad *hid_gamepads[MAX_GAMEPADS] {};
    MacOSGamepad *emulation_gamepads[MAX_GAMEPADS] {};
  };

  // A struct to hold a Windows keycode to Mac virtual keycode mapping.
  struct KeyCodeMap {
    int win_keycode;
    int mac_keycode;
  };

  // Customized less operator for using std::lower_bound() on a KeyCodeMap array.
  bool operator<(const KeyCodeMap &a, const KeyCodeMap &b) {
    return a.win_keycode < b.win_keycode;
  }

  // clang-format off
const KeyCodeMap kKeyCodesMap[] = {
  { 0x08 /* VKEY_BACK */,                      kVK_Delete              },
  { 0x09 /* VKEY_TAB */,                       kVK_Tab                 },
  { 0x0A /* VKEY_BACKTAB */,                   0x21E4                  },
  { 0x0C /* VKEY_CLEAR */,                     kVK_ANSI_KeypadClear    },
  { 0x0D /* VKEY_RETURN */,                    kVK_Return              },
  { 0x10 /* VKEY_SHIFT */,                     kVK_Shift               },
  { 0x11 /* VKEY_CONTROL */,                   kVK_Control             },
  { 0x12 /* VKEY_MENU */,                      kVK_Option              },
  { 0x13 /* VKEY_PAUSE */,                     -1                      },
  { 0x14 /* VKEY_CAPITAL */,                   kVK_CapsLock            },
  { 0x15 /* VKEY_KANA */,                      kVK_JIS_Kana            },
  { 0x15 /* VKEY_HANGUL */,                    -1                      },
  { 0x17 /* VKEY_JUNJA */,                     -1                      },
  { 0x18 /* VKEY_FINAL */,                     -1                      },
  { 0x19 /* VKEY_HANJA */,                     -1                      },
  { 0x19 /* VKEY_KANJI */,                     -1                      },
  { 0x1B /* VKEY_ESCAPE */,                    kVK_Escape              },
  { 0x1C /* VKEY_CONVERT */,                   -1                      },
  { 0x1D /* VKEY_NONCONVERT */,                -1                      },
  { 0x1E /* VKEY_ACCEPT */,                    -1                      },
  { 0x1F /* VKEY_MODECHANGE */,                -1                      },
  { 0x20 /* VKEY_SPACE */,                     kVK_Space               },
  { 0x21 /* VKEY_PRIOR */,                     kVK_PageUp              },
  { 0x22 /* VKEY_NEXT */,                      kVK_PageDown            },
  { 0x23 /* VKEY_END */,                       kVK_End                 },
  { 0x24 /* VKEY_HOME */,                      kVK_Home                },
  { 0x25 /* VKEY_LEFT */,                      kVK_LeftArrow           },
  { 0x26 /* VKEY_UP */,                        kVK_UpArrow             },
  { 0x27 /* VKEY_RIGHT */,                     kVK_RightArrow          },
  { 0x28 /* VKEY_DOWN */,                      kVK_DownArrow           },
  { 0x29 /* VKEY_SELECT */,                    -1                      },
  { 0x2A /* VKEY_PRINT */,                     -1                      },
  { 0x2B /* VKEY_EXECUTE */,                   -1                      },
  { 0x2C /* VKEY_SNAPSHOT */,                  -1                      },
  { 0x2D /* VKEY_INSERT */,                    kVK_Help                },
  { 0x2E /* VKEY_DELETE */,                    kVK_ForwardDelete       },
  { 0x2F /* VKEY_HELP */,                      kVK_Help                },
  { 0x30 /* VKEY_0 */,                         kVK_ANSI_0              },
  { 0x31 /* VKEY_1 */,                         kVK_ANSI_1              },
  { 0x32 /* VKEY_2 */,                         kVK_ANSI_2              },
  { 0x33 /* VKEY_3 */,                         kVK_ANSI_3              },
  { 0x34 /* VKEY_4 */,                         kVK_ANSI_4              },
  { 0x35 /* VKEY_5 */,                         kVK_ANSI_5              },
  { 0x36 /* VKEY_6 */,                         kVK_ANSI_6              },
  { 0x37 /* VKEY_7 */,                         kVK_ANSI_7              },
  { 0x38 /* VKEY_8 */,                         kVK_ANSI_8              },
  { 0x39 /* VKEY_9 */,                         kVK_ANSI_9              },
  { 0x41 /* VKEY_A */,                         kVK_ANSI_A              },
  { 0x42 /* VKEY_B */,                         kVK_ANSI_B              },
  { 0x43 /* VKEY_C */,                         kVK_ANSI_C              },
  { 0x44 /* VKEY_D */,                         kVK_ANSI_D              },
  { 0x45 /* VKEY_E */,                         kVK_ANSI_E              },
  { 0x46 /* VKEY_F */,                         kVK_ANSI_F              },
  { 0x47 /* VKEY_G */,                         kVK_ANSI_G              },
  { 0x48 /* VKEY_H */,                         kVK_ANSI_H              },
  { 0x49 /* VKEY_I */,                         kVK_ANSI_I              },
  { 0x4A /* VKEY_J */,                         kVK_ANSI_J              },
  { 0x4B /* VKEY_K */,                         kVK_ANSI_K              },
  { 0x4C /* VKEY_L */,                         kVK_ANSI_L              },
  { 0x4D /* VKEY_M */,                         kVK_ANSI_M              },
  { 0x4E /* VKEY_N */,                         kVK_ANSI_N              },
  { 0x4F /* VKEY_O */,                         kVK_ANSI_O              },
  { 0x50 /* VKEY_P */,                         kVK_ANSI_P              },
  { 0x51 /* VKEY_Q */,                         kVK_ANSI_Q              },
  { 0x52 /* VKEY_R */,                         kVK_ANSI_R              },
  { 0x53 /* VKEY_S */,                         kVK_ANSI_S              },
  { 0x54 /* VKEY_T */,                         kVK_ANSI_T              },
  { 0x55 /* VKEY_U */,                         kVK_ANSI_U              },
  { 0x56 /* VKEY_V */,                         kVK_ANSI_V              },
  { 0x57 /* VKEY_W */,                         kVK_ANSI_W              },
  { 0x58 /* VKEY_X */,                         kVK_ANSI_X              },
  { 0x59 /* VKEY_Y */,                         kVK_ANSI_Y              },
  { 0x5A /* VKEY_Z */,                         kVK_ANSI_Z              },
  { 0x5B /* VKEY_LWIN */,                      kVK_Command             },
  { 0x5C /* VKEY_RWIN */,                      kVK_RightCommand        },
  { 0x5D /* VKEY_APPS */,                      kVK_RightCommand        },
  { 0x5F /* VKEY_SLEEP */,                     -1                      },
  { 0x60 /* VKEY_NUMPAD0 */,                   kVK_ANSI_Keypad0        },
  { 0x61 /* VKEY_NUMPAD1 */,                   kVK_ANSI_Keypad1        },
  { 0x62 /* VKEY_NUMPAD2 */,                   kVK_ANSI_Keypad2        },
  { 0x63 /* VKEY_NUMPAD3 */,                   kVK_ANSI_Keypad3        },
  { 0x64 /* VKEY_NUMPAD4 */,                   kVK_ANSI_Keypad4        },
  { 0x65 /* VKEY_NUMPAD5 */,                   kVK_ANSI_Keypad5        },
  { 0x66 /* VKEY_NUMPAD6 */,                   kVK_ANSI_Keypad6        },
  { 0x67 /* VKEY_NUMPAD7 */,                   kVK_ANSI_Keypad7        },
  { 0x68 /* VKEY_NUMPAD8 */,                   kVK_ANSI_Keypad8        },
  { 0x69 /* VKEY_NUMPAD9 */,                   kVK_ANSI_Keypad9        },
  { 0x6A /* VKEY_MULTIPLY */,                  kVK_ANSI_KeypadMultiply },
  { 0x6B /* VKEY_ADD */,                       kVK_ANSI_KeypadPlus     },
  { 0x6C /* VKEY_SEPARATOR */,                 -1                      },
  { 0x6D /* VKEY_SUBTRACT */,                  kVK_ANSI_KeypadMinus    },
  { 0x6E /* VKEY_DECIMAL */,                   kVK_ANSI_KeypadDecimal  },
  { 0x6F /* VKEY_DIVIDE */,                    kVK_ANSI_KeypadDivide   },
  { 0x70 /* VKEY_F1 */,                        kVK_F1                  },
  { 0x71 /* VKEY_F2 */,                        kVK_F2                  },
  { 0x72 /* VKEY_F3 */,                        kVK_F3                  },
  { 0x73 /* VKEY_F4 */,                        kVK_F4                  },
  { 0x74 /* VKEY_F5 */,                        kVK_F5                  },
  { 0x75 /* VKEY_F6 */,                        kVK_F6                  },
  { 0x76 /* VKEY_F7 */,                        kVK_F7                  },
  { 0x77 /* VKEY_F8 */,                        kVK_F8                  },
  { 0x78 /* VKEY_F9 */,                        kVK_F9                  },
  { 0x79 /* VKEY_F10 */,                       kVK_F10                 },
  { 0x7A /* VKEY_F11 */,                       kVK_F11                 },
  { 0x7B /* VKEY_F12 */,                       kVK_F12                 },
  { 0x7C /* VKEY_F13 */,                       kVK_F13                 },
  { 0x7D /* VKEY_F14 */,                       kVK_F14                 },
  { 0x7E /* VKEY_F15 */,                       kVK_F15                 },
  { 0x7F /* VKEY_F16 */,                       kVK_F16                 },
  { 0x80 /* VKEY_F17 */,                       kVK_F17                 },
  { 0x81 /* VKEY_F18 */,                       kVK_F18                 },
  { 0x82 /* VKEY_F19 */,                       kVK_F19                 },
  { 0x83 /* VKEY_F20 */,                       kVK_F20                 },
  { 0x84 /* VKEY_F21 */,                       -1                      },
  { 0x85 /* VKEY_F22 */,                       -1                      },
  { 0x86 /* VKEY_F23 */,                       -1                      },
  { 0x87 /* VKEY_F24 */,                       -1                      },
  { 0x90 /* VKEY_NUMLOCK */,                   -1                      },
  { 0x91 /* VKEY_SCROLL */,                    -1                      },
  { 0xA0 /* VKEY_LSHIFT */,                    kVK_Shift               },
  { 0xA1 /* VKEY_RSHIFT */,                    kVK_RightShift          },
  { 0xA2 /* VKEY_LCONTROL */,                  kVK_Control             },
  { 0xA3 /* VKEY_RCONTROL */,                  kVK_RightControl        },
  { 0xA4 /* VKEY_LMENU */,                     kVK_Option              },
  { 0xA5 /* VKEY_RMENU */,                     kVK_RightOption         },
  { 0xA6 /* VKEY_BROWSER_BACK */,              -1                      },
  { 0xA7 /* VKEY_BROWSER_FORWARD */,           -1                      },
  { 0xA8 /* VKEY_BROWSER_REFRESH */,           -1                      },
  { 0xA9 /* VKEY_BROWSER_STOP */,              -1                      },
  { 0xAA /* VKEY_BROWSER_SEARCH */,            -1                      },
  { 0xAB /* VKEY_BROWSER_FAVORITES */,         -1                      },
  { 0xAC /* VKEY_BROWSER_HOME */,              -1                      },
  { 0xAD /* VKEY_VOLUME_MUTE */,               -1                      },
  { 0xAE /* VKEY_VOLUME_DOWN */,               -1                      },
  { 0xAF /* VKEY_VOLUME_UP */,                 -1                      },
  { 0xB0 /* VKEY_MEDIA_NEXT_TRACK */,          -1                      },
  { 0xB1 /* VKEY_MEDIA_PREV_TRACK */,          -1                      },
  { 0xB2 /* VKEY_MEDIA_STOP */,                -1                      },
  { 0xB3 /* VKEY_MEDIA_PLAY_PAUSE */,          -1                      },
  { 0xB4 /* VKEY_MEDIA_LAUNCH_MAIL */,         -1                      },
  { 0xB5 /* VKEY_MEDIA_LAUNCH_MEDIA_SELECT */, -1                      },
  { 0xB6 /* VKEY_MEDIA_LAUNCH_APP1 */,         -1                      },
  { 0xB7 /* VKEY_MEDIA_LAUNCH_APP2 */,         -1                      },
  { 0xBA /* VKEY_OEM_1 */,                     kVK_ANSI_Semicolon      },
  { 0xBB /* VKEY_OEM_PLUS */,                  kVK_ANSI_Equal          },
  { 0xBC /* VKEY_OEM_COMMA */,                 kVK_ANSI_Comma          },
  { 0xBD /* VKEY_OEM_MINUS */,                 kVK_ANSI_Minus          },
  { 0xBE /* VKEY_OEM_PERIOD */,                kVK_ANSI_Period         },
  { 0xBF /* VKEY_OEM_2 */,                     kVK_ANSI_Slash          },
  { 0xC0 /* VKEY_OEM_3 */,                     kVK_ANSI_Grave          },
  { 0xDB /* VKEY_OEM_4 */,                     kVK_ANSI_LeftBracket    },
  { 0xDC /* VKEY_OEM_5 */,                     kVK_ANSI_Backslash      },
  { 0xDD /* VKEY_OEM_6 */,                     kVK_ANSI_RightBracket   },
  { 0xDE /* VKEY_OEM_7 */,                     kVK_ANSI_Quote          },
  { 0xDF /* VKEY_OEM_8 */,                     -1                      },
  { 0xE2 /* VKEY_OEM_102 */,                   kVK_ISO_Section         },
  { 0xE5 /* VKEY_PROCESSKEY */,                -1                      },
  { 0xE7 /* VKEY_PACKET */,                    -1                      },
  { 0xF6 /* VKEY_ATTN */,                      -1                      },
  { 0xF7 /* VKEY_CRSEL */,                     -1                      },
  { 0xF8 /* VKEY_EXSEL */,                     -1                      },
  { 0xF9 /* VKEY_EREOF */,                     -1                      },
  { 0xFA /* VKEY_PLAY */,                      -1                      },
  { 0xFB /* VKEY_ZOOM */,                      -1                      },
  { 0xFC /* VKEY_NONAME */,                    -1                      },
  { 0xFD /* VKEY_PA1 */,                       -1                      },
  { 0xFE /* VKEY_OEM_CLEAR */,                 kVK_ANSI_KeypadClear    }
};
  // clang-format on

  int keysym(int keycode) {
    KeyCodeMap key_map {};

    key_map.win_keycode = keycode;
    const KeyCodeMap *temp_map = std::lower_bound(
      kKeyCodesMap,
      kKeyCodesMap + sizeof(kKeyCodesMap) / sizeof(kKeyCodesMap[0]),
      key_map
    );

    if (temp_map >= kKeyCodesMap + sizeof(kKeyCodesMap) / sizeof(kKeyCodesMap[0]) ||
        temp_map->win_keycode != keycode || temp_map->mac_keycode == -1) {
      return -1;
    }

    return temp_map->mac_keycode;
  }

  static void wake_display_if_asleep() {
    static auto last_wake_check = std::chrono::steady_clock::time_point {};
    auto now = std::chrono::steady_clock::now();
    if (now - last_wake_check > 500ms) {
      last_wake_check = now;
      if (CGDisplayIsAsleep(CGMainDisplayID())) {
        wake_display();
      }
    }
  }

  struct modifier_flags_t {
    CGEventFlags generic {};
    CGEventFlags device {};
    CGEventFlags all_devices {};
  };

  bool modifier_flags_for_key(int key, modifier_flags_t &flags) {
    switch (key) {
      case kVK_Shift:
        flags = {kCGEventFlagMaskShift, NX_DEVICELSHIFTKEYMASK, NX_DEVICELSHIFTKEYMASK | NX_DEVICERSHIFTKEYMASK};
        return true;
      case kVK_RightShift:
        flags = {kCGEventFlagMaskShift, NX_DEVICERSHIFTKEYMASK, NX_DEVICELSHIFTKEYMASK | NX_DEVICERSHIFTKEYMASK};
        return true;
      case kVK_Command:
        flags = {kCGEventFlagMaskCommand, NX_DEVICELCMDKEYMASK, NX_DEVICELCMDKEYMASK | NX_DEVICERCMDKEYMASK};
        return true;
      case kVK_RightCommand:
        flags = {kCGEventFlagMaskCommand, NX_DEVICERCMDKEYMASK, NX_DEVICELCMDKEYMASK | NX_DEVICERCMDKEYMASK};
        return true;
      case kVK_Option:
        flags = {kCGEventFlagMaskAlternate, NX_DEVICELALTKEYMASK, NX_DEVICELALTKEYMASK | NX_DEVICERALTKEYMASK};
        return true;
      case kVK_RightOption:
        flags = {kCGEventFlagMaskAlternate, NX_DEVICERALTKEYMASK, NX_DEVICELALTKEYMASK | NX_DEVICERALTKEYMASK};
        return true;
      case kVK_Control:
        flags = {kCGEventFlagMaskControl, NX_DEVICELCTLKEYMASK, NX_DEVICELCTLKEYMASK | NX_DEVICERCTLKEYMASK};
        return true;
      case kVK_RightControl:
        flags = {kCGEventFlagMaskControl, NX_DEVICERCTLKEYMASK, NX_DEVICELCTLKEYMASK | NX_DEVICERCTLKEYMASK};
        return true;
      default:
        return false;
    }
  }

  CGEventFlags event_flags_for_modifiers(uint8_t modifiers) {
    CGEventFlags flags = 0;
    if (modifiers & MODIFIER_SHIFT) {
      flags |= kCGEventFlagMaskShift | NX_DEVICELSHIFTKEYMASK;
    }
    if (modifiers & MODIFIER_CTRL) {
      flags |= kCGEventFlagMaskControl | NX_DEVICELCTLKEYMASK;
    }
    if (modifiers & MODIFIER_ALT) {
      flags |= kCGEventFlagMaskAlternate | NX_DEVICELALTKEYMASK;
    }
    if (modifiers & MODIFIER_META) {
      flags |= kCGEventFlagMaskCommand | NX_DEVICELCMDKEYMASK;
    }
    return flags;
  }

  static_assert(macos::MAC_NX_KEYTYPE_SOUND_UP == NX_KEYTYPE_SOUND_UP);
  static_assert(macos::MAC_NX_KEYTYPE_SOUND_DOWN == NX_KEYTYPE_SOUND_DOWN);
  static_assert(macos::MAC_NX_KEYTYPE_MUTE == NX_KEYTYPE_MUTE);
  static_assert(macos::MAC_NX_KEYTYPE_PLAY == NX_KEYTYPE_PLAY);
  static_assert(macos::MAC_NX_KEYTYPE_NEXT == NX_KEYTYPE_NEXT);
  static_assert(macos::MAC_NX_KEYTYPE_PREVIOUS == NX_KEYTYPE_PREVIOUS);

  static void post_media_key(int media_key, bool release) {
    @autoreleasepool {
      const NSEventModifierFlags state_flags = release ? 0xb00 : 0xa00;
      const NSInteger data1 = (static_cast<NSInteger>(media_key) << 16) | static_cast<NSInteger>(state_flags);
      NSEvent *event = [NSEvent otherEventWithType:NSEventTypeSystemDefined
                                          location:NSZeroPoint
                                     modifierFlags:state_flags
                                         timestamp:0
                                      windowNumber:0
                                           context:nil
                                           subtype:8
                                             data1:data1
                                             data2:-1];
      if (!event || ![event CGEvent]) {
        BOOST_LOG(error) << "keyboard_update: Failed to create macOS media key event."sv;
        return;
      }

      CGEventPost(kCGHIDEventTap, [event CGEvent]);
    }
  }

  static void post_caps_lock_flags_changed(macos_keyboard_state_t &kb, bool locked) {
    kb.kb_flags = macos::apply_alpha_shift(kb.kb_flags, locked, kCGEventFlagMaskAlphaShift);
    CGEventRef event = CGEventCreateKeyboardEvent(kb.source, kVK_CapsLock, locked);
    if (!event) {
      BOOST_LOG(error) << "keyboard_update: Failed to create macOS Caps Lock event."sv;
      return;
    }

    CGEventSetIntegerValueField(event, kCGKeyboardEventKeycode, kVK_CapsLock);
    CGEventSetType(event, kCGEventFlagsChanged);
    CGEventSetFlags(event, kb.kb_flags);
    CGEventPost(kCGHIDEventTap, event);
    CFRelease(event);
  }

  static void switch_roman_input_source_or_toggle_caps(const std::shared_ptr<macos_keyboard_state_t> &kb) {
    std::weak_ptr<macos_keyboard_state_t> weak_kb = kb;
    dispatch_async(dispatch_get_main_queue(), ^{
      auto locked_kb = weak_kb.lock();
      if (!locked_kb) {
        return;
      }

      @autoreleasepool {
        TISInputSourceRef current = TISCopyCurrentKeyboardInputSource();
        if (!current) {
          return;
        }

        CFBooleanRef current_ascii_ref = static_cast<CFBooleanRef>(
          TISGetInputSourceProperty(current, kTISPropertyInputSourceIsASCIICapable)
        );
        const bool current_is_ascii = (current_ascii_ref == kCFBooleanTrue);

        CFStringRef current_id_ref = static_cast<CFStringRef>(
          TISGetInputSourceProperty(current, kTISPropertyInputSourceID)
        );
        std::string current_id;
        if (current_id_ref) {
          if (const char *utf8 = [(NSString *) current_id_ref UTF8String]) {
            current_id = utf8;
          }
        }

        std::string preferred_non_ascii_id;
        {
          std::lock_guard lock {locked_kb->mutex};
          if (!locked_kb->alive) {
            CFRelease(current);
            return;
          }
          if (!current_is_ascii && !current_id.empty()) {
            locked_kb->last_non_ascii_source_id = current_id;
          }
          preferred_non_ascii_id = locked_kb->last_non_ascii_source_id;
        }

        NSDictionary *filter = @{
          (NSString *) kTISPropertyInputSourceCategory: (NSString *) kTISCategoryKeyboardInputSource,
          (NSString *) kTISPropertyInputSourceIsSelectCapable: @YES,
          (NSString *) kTISPropertyInputSourceIsEnabled: @YES,
        };
        CFArrayRef list = TISCreateInputSourceList((CFDictionaryRef) filter, false);

        TISInputSourceRef ascii_target = nullptr;
        TISInputSourceRef first_non_ascii = nullptr;
        TISInputSourceRef preferred_non_ascii = nullptr;

        if (list) {
          const CFIndex count = CFArrayGetCount(list);
          for (CFIndex i = 0; i < count; ++i) {
            auto src = static_cast<TISInputSourceRef>(
              const_cast<void *>(CFArrayGetValueAtIndex(list, i))
            );
            CFBooleanRef ascii_ref = static_cast<CFBooleanRef>(
              TISGetInputSourceProperty(src, kTISPropertyInputSourceIsASCIICapable)
            );
            if (ascii_ref == kCFBooleanTrue) {
              if (!ascii_target) {
                ascii_target = src;
              }
            } else {
              if (!first_non_ascii) {
                first_non_ascii = src;
              }
              if (!preferred_non_ascii_id.empty()) {
                CFStringRef id_ref = static_cast<CFStringRef>(
                  TISGetInputSourceProperty(src, kTISPropertyInputSourceID)
                );
                if (id_ref) {
                  const char *utf8 = [(NSString *) id_ref UTF8String];
                  if (utf8 && preferred_non_ascii_id == utf8) {
                    preferred_non_ascii = src;
                  }
                }
              }
            }
          }
        }

        TISInputSourceRef target = nullptr;
        if (ascii_target && (preferred_non_ascii || first_non_ascii)) {
          target = current_is_ascii ? (preferred_non_ascii ? preferred_non_ascii : first_non_ascii) : ascii_target;
        }

        if (target) {
          const OSStatus status = TISSelectInputSource(target);
          CFStringRef target_id_ref = static_cast<CFStringRef>(
            TISGetInputSourceProperty(target, kTISPropertyInputSourceID)
          );
          const char *target_id = target_id_ref ? [(NSString *) target_id_ref UTF8String] : "(unknown)";
          BOOST_LOG(info) << "keyboard_update: Caps Lock short tap switched input source to "sv
                          << (target_id ? target_id : "(unknown)") << " (status="sv << status << ")"sv;
        } else {
          // Single-layout / ASCII-only system: fall back to toggling Caps Lock directly.
          std::lock_guard lock {locked_kb->mutex};
          if (locked_kb->alive && locked_kb->source) {
            const bool system_caps_locked =
              (CGEventSourceFlagsState(kCGEventSourceStateCombinedSessionState) & kCGEventFlagMaskAlphaShift) != 0;
            const auto now = std::chrono::steady_clock::now();
            const bool current_locked = locked_kb->caps_lock.effective_locked(system_caps_locked, now);
            const auto action = locked_kb->caps_lock.set_locked(!current_locked, now);
            post_caps_lock_flags_changed(*locked_kb, action.locked);
          }
        }

        if (list) {
          CFRelease(list);
        }
        CFRelease(current);
      }
    });
  }

  static void schedule_caps_lock_long_press(
    const std::shared_ptr<macos_keyboard_state_t> &kb,
    std::uint64_t generation
  ) {
    std::weak_ptr<macos_keyboard_state_t> weak_kb = kb;
    const auto delay_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
      macos::caps_lock_state_t::LONG_PRESS_THRESHOLD
    ).count();
    dispatch_after(
      dispatch_time(DISPATCH_TIME_NOW, static_cast<int64_t>(delay_ns)),
      dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0),
      ^{
        auto locked_kb = weak_kb.lock();
        if (!locked_kb) {
          return;
        }

        std::lock_guard lock {locked_kb->mutex};
        if (!locked_kb->alive || !locked_kb->source) {
          return;
        }

        const bool system_caps_locked =
          (CGEventSourceFlagsState(kCGEventSourceStateCombinedSessionState) & kCGEventFlagMaskAlphaShift) != 0;
        const auto now = std::chrono::steady_clock::now();
        const auto action = locked_kb->caps_lock.handle_long_press_timeout(generation, system_caps_locked, now);
        if (action.effect == macos::caps_lock_effect_e::emit_caps_lock) {
          BOOST_LOG(info) << "keyboard_update: Caps Lock long press toggled state="sv << action.locked;
          post_caps_lock_flags_changed(*locked_kb, action.locked);
        }
      }
    );
  }

  void keyboard_update(input_t &input, uint16_t modcode, bool release, uint8_t flags, uint8_t modifiers) {
    wake_display_if_asleep();
    auto macos_input = ((macos_input_t *) input.get());
    auto &kb = macos_input->keyboard;

    const int media_key = macos::media_key_type_for_win_keycode(modcode);
    if (media_key >= 0) {
      BOOST_LOG(info) << "keyboard_update: got modcode=0x"sv << std::hex << modcode
                      << ", media_key="sv << std::dec << media_key << ", release="sv << release;
      std::lock_guard lock {kb->mutex};
      post_media_key(media_key, release);
      return;
    }

    auto key = keysym(modcode);

    BOOST_LOG(info) << "keyboard_update: got modcode=0x"sv << std::hex << modcode << ", translated=0x" << std::hex << key << ", release=" << release;

    if (key < 0) {
      return;
    }

    if (key == kVK_CapsLock) {
      macos::caps_lock_action_t action {};
      {
        std::lock_guard lock {kb->mutex};
        const bool system_caps_locked =
          (CGEventSourceFlagsState(kCGEventSourceStateCombinedSessionState) & kCGEventFlagMaskAlphaShift) != 0;
        const auto now = std::chrono::steady_clock::now();
        action = kb->caps_lock.handle_key(release, system_caps_locked, now);
        kb->kb_flags = macos::apply_alpha_shift(kb->kb_flags, action.locked, kCGEventFlagMaskAlphaShift);
        if (action.effect == macos::caps_lock_effect_e::emit_caps_lock) {
          BOOST_LOG(info) << "keyboard_update: Caps Lock toggled state="sv << action.locked;
          post_caps_lock_flags_changed(*kb, action.locked);
        }
      }

      if (action.effect == macos::caps_lock_effect_e::schedule_long_press) {
        schedule_caps_lock_long_press(kb, action.generation);
      } else if (action.effect == macos::caps_lock_effect_e::switch_input_source) {
        switch_roman_input_source_or_toggle_caps(kb);
      }
      return;
    }

    std::lock_guard lock {kb->mutex};
    const bool system_caps_locked =
      (CGEventSourceFlagsState(kCGEventSourceStateCombinedSessionState) & kCGEventFlagMaskAlphaShift) != 0;
    const auto now = std::chrono::steady_clock::now();
    const bool caps_locked = kb->caps_lock.effective_locked(system_caps_locked, now);
    kb->kb_flags = macos::apply_alpha_shift(
      kb->kb_flags,
      caps_locked,
      kCGEventFlagMaskAlphaShift
    );

    CGEventRef event = nullptr;
    modifier_flags_t modifier_flags;

    if (modifier_flags_for_key(key, modifier_flags)) {
      event = CGEventCreateKeyboardEvent(kb->source, key, !release);
      if (!event) {
        BOOST_LOG(error) << "keyboard_update: Failed to create macOS modifier event."sv;
        return;
      }

      CGEventSetIntegerValueField(event, kCGKeyboardEventKeycode, key);
      if (release) {
        kb->kb_flags &= ~modifier_flags.device;
        if ((kb->kb_flags & modifier_flags.all_devices) == 0) {
          kb->kb_flags &= ~modifier_flags.generic;
        }
      } else {
        kb->kb_flags |= modifier_flags.generic | modifier_flags.device;
      }

      CGEventSetType(event, kCGEventFlagsChanged);
    } else {
      event = CGEventCreateKeyboardEvent(kb->source, key, !release);
      if (!event) {
        BOOST_LOG(error) << "keyboard_update: Failed to create macOS keyboard event."sv;
        return;
      }

      CGEventSetType(event, release ? kCGEventKeyUp : kCGEventKeyDown);
    }

    // iOS software-keyboard text can arrive as a burst of overlapping physical-key
    // events. Use the modifier snapshot carried by each character packet so one
    // character's Shift state cannot leak into the following characters.
    const auto event_flags = (flags & SS_KBE_FLAG_NON_NORMALIZED) && !modifier_flags_for_key(key, modifier_flags) ?
                               event_flags_for_modifiers(modifiers) :
                               kb->kb_flags;
    CGEventSetFlags(event, event_flags);
    CGEventPost(kCGSessionEventTap, event);
    CFRelease(event);
  }

  void cancel_pending_keyboard_state(input_t &input) {
    auto *macos_input = static_cast<macos_input_t *>(input.get());
    if (!macos_input || !macos_input->keyboard) {
      return;
    }
    std::lock_guard lock {macos_input->keyboard->mutex};
    macos_input->keyboard->caps_lock.reset();
  }

  void unicode(input_t &input, char *utf8, int size) {
    if (!utf8 || size <= 0) {
      return;
    }

    auto text = CFStringCreateWithBytes(
      kCFAllocatorDefault,
      reinterpret_cast<const UInt8 *>(utf8),
      static_cast<CFIndex>(size),
      kCFStringEncodingUTF8,
      false
    );
    if (!text) {
      BOOST_LOG(warning) << "unicode: Ignoring invalid UTF-8 text input."sv;
      return;
    }

    auto length = CFStringGetLength(text);
    std::vector<UniChar> characters(static_cast<std::size_t>(length));
    if (length > 0) {
      CFStringGetCharacters(text, CFRangeMake(0, length), characters.data());
    }
    CFRelease(text);

    if (characters.empty()) {
      return;
    }

    auto macos_input = static_cast<macos_input_t *>(input.get());
    auto &kb = macos_input->keyboard;
    std::lock_guard lock {kb->mutex};
    auto key_down = CGEventCreateKeyboardEvent(kb->source, 0, true);
    auto key_up = CGEventCreateKeyboardEvent(kb->source, 0, false);
    if (!key_down || !key_up) {
      if (key_down) {
        CFRelease(key_down);
      }
      if (key_up) {
        CFRelease(key_up);
      }
      BOOST_LOG(error) << "unicode: Failed to create macOS keyboard events."sv;
      return;
    }

    CGEventSetFlags(key_down, kb->kb_flags);
    CGEventSetFlags(key_up, kb->kb_flags);
    for (const auto &[offset, chunk_length] : macos::unicode_chunks<UniChar>(characters)) {
      const auto *chunk = characters.data() + offset;
      CGEventKeyboardSetUnicodeString(key_down, chunk_length, chunk);
      CGEventKeyboardSetUnicodeString(key_up, chunk_length, chunk);
      CGEventPost(kCGSessionEventTap, key_down);
      CGEventPost(kCGSessionEventTap, key_up);
    }

    CFRelease(key_down);
    CFRelease(key_up);
  }

  int alloc_gamepad(input_t &input, const gamepad_id_t &id, const gamepad_arrival_t &metadata, feedback_queue_t feedback_queue) {
    auto macos_input = static_cast<macos_input_t *>(input.get());

    // Find an available slot
    for (int i = 0; i < MAX_GAMEPADS; i++) {
      if (macos_input->gamepad_modes[i] != gamepad_mode_e::NONE) {
        continue;
      }

      // Try HID mode first if available
      if (macos_input->hid_available) {
        HIDGamepad *hid = [[HIDGamepad alloc] initWithIndex:i];
        if ([hid createDevice]) {
          macos_input->hid_gamepads[i] = hid;
          macos_input->gamepad_modes[i] = gamepad_mode_e::HID;
          BOOST_LOG(info) << "Gamepad "sv << i << " allocated (HID virtual device mode)"sv;
          return i;
        }
        [hid release];
        BOOST_LOG(warning) << "Gamepad "sv << i << ": HID creation failed, falling back to emulation"sv;
      }

      // Fallback to keyboard/mouse emulation
      macos_input->emulation_gamepads[i] = [[MacOSGamepad alloc] initWithIndex:i];
      macos_input->gamepad_modes[i] = gamepad_mode_e::EMULATION;
      BOOST_LOG(info) << "Gamepad "sv << i << " allocated (keyboard/mouse emulation mode)"sv;
      return i;
    }

    BOOST_LOG(warning) << "No available gamepad slots"sv;
    return -1;
  }

  void free_gamepad(input_t &input, int nr) {
    auto macos_input = static_cast<macos_input_t *>(input.get());

    if (nr < 0 || nr >= MAX_GAMEPADS) {
      return;
    }

    switch (macos_input->gamepad_modes[nr]) {
      case gamepad_mode_e::HID:
        if (macos_input->hid_gamepads[nr]) {
          [macos_input->hid_gamepads[nr] disconnect];
          [macos_input->hid_gamepads[nr] release];
          macos_input->hid_gamepads[nr] = nil;
        }
        break;
      case gamepad_mode_e::EMULATION:
        if (macos_input->emulation_gamepads[nr]) {
          [macos_input->emulation_gamepads[nr] disconnect];
          [macos_input->emulation_gamepads[nr] release];
          macos_input->emulation_gamepads[nr] = nil;
        }
        break;
      case gamepad_mode_e::NONE:
        return;
    }

    macos_input->gamepad_modes[nr] = gamepad_mode_e::NONE;
    BOOST_LOG(info) << "Gamepad "sv << nr << " freed"sv;
  }

  void gamepad_update(input_t &input, int nr, const gamepad_state_t &gamepad_state) {
    auto macos_input = static_cast<macos_input_t *>(input.get());

    if (nr < 0 || nr >= MAX_GAMEPADS) {
      return;
    }

    switch (macos_input->gamepad_modes[nr]) {
      case gamepad_mode_e::HID:
        [macos_input->hid_gamepads[nr] updateState:gamepad_state.buttonFlags
                                        leftStickX:gamepad_state.lsX
                                        leftStickY:gamepad_state.lsY
                                       rightStickX:gamepad_state.rsX
                                       rightStickY:gamepad_state.rsY
                                       leftTrigger:gamepad_state.lt
                                      rightTrigger:gamepad_state.rt];
        break;
      case gamepad_mode_e::EMULATION:
        [macos_input->emulation_gamepads[nr] updateState:gamepad_state.buttonFlags
                                              leftStickX:gamepad_state.lsX
                                              leftStickY:gamepad_state.lsY
                                             rightStickX:gamepad_state.rsX
                                             rightStickY:gamepad_state.rsY
                                             leftTrigger:gamepad_state.lt
                                            rightTrigger:gamepad_state.rt];
        break;
      case gamepad_mode_e::NONE:
        break;
    }
  }

  static CGPoint clamp_point_to_bounds(double x, double y, CGRect bounds) {
    const double min_x = static_cast<double>(bounds.origin.x);
    const double min_y = static_cast<double>(bounds.origin.y);
    const double max_x = bounds.size.width >= 1.0 ? (min_x + static_cast<double>(bounds.size.width) - 1.0) : min_x;
    const double max_y = bounds.size.height >= 1.0 ? (min_y + static_cast<double>(bounds.size.height) - 1.0) : min_y;
    const double safe_x = std::isfinite(x) ? x : min_x;
    const double safe_y = std::isfinite(y) ? y : min_y;
    return CGPoint {
      std::clamp(safe_x, min_x, max_x),
      std::clamp(safe_y, min_y, max_y),
    };
  }

  // returns current mouse location:
  util::point_t get_mouse_loc(input_t &input) {
    // Creating a new event every time to avoid any reuse risk
    const auto macos_input = static_cast<macos_input_t *>(input.get());
    const auto snapshot_event = CGEventCreate(macos_input->source);
    const auto current = CGEventGetLocation(snapshot_event);
    CFRelease(snapshot_event);

    const auto vd_id = virtual_display_get_id();
    std::lock_guard lock {macos_input->virtual_mouse_mutex};
    if (vd_id) {
      const auto bounds = CGDisplayBounds((CGDirectDisplayID)vd_id);
      if (macos_input->virtual_mouse_display != (CGDirectDisplayID)vd_id) {
        macos_input->virtual_mouse_display = (CGDirectDisplayID)vd_id;
        macos_input->virtual_mouse_location_valid = false;
      }
      if (!macos_input->virtual_mouse_location_valid) {
        macos_input->virtual_mouse_location = CGRectContainsPoint(bounds, current) ? current : bounds.origin;
        macos_input->virtual_mouse_location_valid = true;
      }
      return util::point_t {
        macos_input->virtual_mouse_location.x,
        macos_input->virtual_mouse_location.y
      };
    }

    macos_input->virtual_mouse_display = 0;
    macos_input->virtual_mouse_location_valid = false;
    return util::point_t {
      current.x,
      current.y
    };
  }

  void post_mouse(
    input_t &input,
    const CGMouseButton button,
    const CGEventType type,
    const util::point_t raw_location,
    const util::point_t previous_location,
    const int click_count
  ) {
    if (type != kCGEventMouseMoved) {
      BOOST_LOG(info) << "mouse_button_event: btn="sv << button << ", type="sv << type << ", location:("sv << raw_location.x << ","sv << raw_location.y << "), clicks="sv << click_count;
    } else {
      BOOST_LOG(debug) << "mouse_event: "sv << button << ", type: "sv << type << ", location:"sv << raw_location.x << ":"sv << raw_location.y << " click_count: "sv << click_count;
    }

    const auto macos_input = static_cast<macos_input_t *>(input.get());
    const auto event = macos_input->mouse_event;

    // Use virtual display if active, otherwise configured display
    auto vd_id = virtual_display_get_id();
    const auto display = vd_id ? (CGDirectDisplayID)vd_id : macos_input->display;

    // get display bounds for current display
    const CGRect display_bounds = CGDisplayBounds(display);

    // limit mouse to current display bounds if configured
    CGPoint location;
    if (config::input.mouse_confine_to_stream_display) {
      location = clamp_point_to_bounds(raw_location.x, raw_location.y, display_bounds);
    } else {
      location = CGPoint {
        std::isfinite(raw_location.x) ? raw_location.x : static_cast<double>(display_bounds.origin.x),
        std::isfinite(raw_location.y) ? raw_location.y : static_cast<double>(display_bounds.origin.y)
      };

      if (raw_location.x < display_bounds.origin.x ||
          raw_location.x >= display_bounds.origin.x + display_bounds.size.width ||
          raw_location.y < display_bounds.origin.y ||
          raw_location.y >= display_bounds.origin.y + display_bounds.size.height) {
        BOOST_LOG(info) << "mouse_cross_display: raw=("sv << raw_location.x << ","sv << raw_location.y
                        << ") outside stream display bounds ["sv << display_bounds.origin.x << ","sv
                        << display_bounds.origin.y << " "sv << display_bounds.size.width << "x"sv
                        << display_bounds.size.height << "]"sv;
      }
    }

    if (vd_id) {
      std::lock_guard lock {macos_input->virtual_mouse_mutex};
      macos_input->virtual_mouse_display = display;
      macos_input->virtual_mouse_location = location;
      macos_input->virtual_mouse_location_valid = true;
    }

    CGEventSetType(event, type);
    CGEventSetLocation(event, location);
    CGEventSetIntegerValueField(event, kCGMouseEventButtonNumber, button);
    CGEventSetIntegerValueField(event, kCGMouseEventClickState, click_count);

    // Include deltas so some 3D applications can consume changes (game cameras, etc)
    const double deltaX = raw_location.x - previous_location.x;
    const double deltaY = raw_location.y - previous_location.y;
    CGEventSetDoubleValueField(event, kCGMouseEventDeltaX, deltaX);
    CGEventSetDoubleValueField(event, kCGMouseEventDeltaY, deltaY);

    CGEventPost(kCGHIDEventTap, event);
    // For why this is here, see:
    // https://stackoverflow.com/questions/15194409/simulated-mouseevent-not-working-properly-osx
    CGWarpMouseCursorPosition(location);
  }

  inline CGEventType event_type_mouse(input_t &input) {
    const auto macos_input = static_cast<macos_input_t *>(input.get());

    if (macos_input->mouse_down[0]) {
      return kCGEventLeftMouseDragged;
    }
    if (macos_input->mouse_down[1]) {
      return kCGEventOtherMouseDragged;
    }
    if (macos_input->mouse_down[2]) {
      return kCGEventRightMouseDragged;
    }
    return kCGEventMouseMoved;
  }

  void move_mouse(
    input_t &input,
    const int deltaX,
    const int deltaY
  ) {
    wake_display_if_asleep();
    const auto current = get_mouse_loc(input);

    const auto location = util::point_t {current.x + deltaX, current.y + deltaY};
    post_mouse(input, kCGMouseButtonLeft, event_type_mouse(input), location, current, 0);
  }

  void abs_mouse(
    input_t &input,
    const touch_port_t &touch_port,
    const float x,
    const float y
  ) {
    wake_display_if_asleep();
    const auto macos_input = static_cast<macos_input_t *>(input.get());
    // Use virtual display if one is active, otherwise use configured display
    auto vd_id = virtual_display_get_id();
    bool is_locked = is_screen_locked();
    const auto display = (vd_id && !is_locked) ? (CGDirectDisplayID)vd_id : macos_input->display;

    CGRect display_bounds = CGDisplayBounds(display);
    if (!std::isfinite(x) || !std::isfinite(y) ||
        display_bounds.size.width < 1.0 || display_bounds.size.height < 1.0) {
      return;
    }
    util::point_t location;
    if (vd_id && !is_locked) {
      // Sunshine's absolute coordinates are in the stream target space. A
      // HiDPI virtual display's WindowServer coordinates are logical points,
      // so map by normalized position exactly once.
      const double stream_width = touch_port.width > 0 ? touch_port.width : display_bounds.size.width;
      const double stream_height = touch_port.height > 0 ? touch_port.height : display_bounds.size.height;
      location = util::point_t {
        static_cast<double>(display_bounds.origin.x) + (x / stream_width) * display_bounds.size.width,
        static_cast<double>(display_bounds.origin.y) + (y / stream_height) * display_bounds.size.height,
      };
    } else {
      location = util::point_t {x * macos_input->displayScaling, y * macos_input->displayScaling};
      // In order to get the correct mouse location for the captured display,
      // add the display bounds to the location.
      location.x += display_bounds.origin.x;
      location.y += display_bounds.origin.y;
    }

    // Absolute mouse coordinates must always be confined to the streaming display bounds
    const CGPoint clamped = clamp_point_to_bounds(location.x, location.y, display_bounds);
    location.x = clamped.x;
    location.y = clamped.y;

    post_mouse(input, kCGMouseButtonLeft, event_type_mouse(input), location, get_mouse_loc(input), 0);
  }

  void button_mouse(input_t &input, const int button, const bool release) {
    wake_display_if_asleep();
    CGMouseButton mac_button;
    CGEventType event;

    const auto macos_input = static_cast<macos_input_t *>(input.get());

    switch (button) {
      case 1:
        mac_button = kCGMouseButtonLeft;
        event = release ? kCGEventLeftMouseUp : kCGEventLeftMouseDown;
        break;
      case 2:
        mac_button = kCGMouseButtonCenter;
        event = release ? kCGEventOtherMouseUp : kCGEventOtherMouseDown;
        break;
      case 3:
        mac_button = kCGMouseButtonRight;
        event = release ? kCGEventRightMouseUp : kCGEventRightMouseDown;
        break;
      default:
        BOOST_LOG(warning) << "Unsupported mouse button for MacOS: "sv << button;
        return;
    }

    macos_input->mouse_down[mac_button] = !release;

    // if the last mouse down was less than MULTICLICK_DELAY_MS, we send a double click event
    const auto now = std::chrono::steady_clock::now();
    const auto mouse_position = get_mouse_loc(input);

    if (now < macos_input->last_mouse_event[mac_button][release] + MULTICLICK_DELAY_MS) {
      post_mouse(input, mac_button, event, mouse_position, mouse_position, 2);
    } else {
      post_mouse(input, mac_button, event, mouse_position, mouse_position, 1);
    }

    macos_input->last_mouse_event[mac_button][release] = now;
  }

  int get_scroll_lines_per_detent(double &scrollwheel_scaling) {
    double scale = DEFAULT_SCROLLWHEEL_SCALING;
    const auto value = CFPreferencesCopyValue(CFSTR("com.apple.scrollwheel.scaling"), kCFPreferencesAnyApplication, kCFPreferencesCurrentUser, kCFPreferencesAnyHost);
    if (value) {
      if (CFGetTypeID(value) == CFNumberGetTypeID()) {
        CFNumberGetValue(static_cast<CFNumberRef>(value), kCFNumberDoubleType, &scale);
      } else if (CFGetTypeID(value) == CFStringGetTypeID()) {
        scale = CFStringGetDoubleValue(static_cast<CFStringRef>(value));
      }
      CFRelease(value);
    }

    if (!std::isfinite(scale)) {
      scale = DEFAULT_SCROLLWHEEL_SCALING;
    }

    scrollwheel_scaling = scale;

    // The preference stores the Mouse scroll speed slider position, not a direct multiplier.
    // Apple's default is 0.3125, which maps to five lines per wheel detent.
    const auto scroll_scale = std::clamp(scale, 0.0, 1.0);
    constexpr double lines_per_scroll_scale = (DEFAULT_SCROLL_LINES_PER_DETENT - 1.0) / DEFAULT_SCROLLWHEEL_SCALING;

    return std::max(1, static_cast<int>(std::ceil(1.0 + scroll_scale * lines_per_scroll_scale)));
  }

  int scroll_pixels(const macos_input_t *macos_input, const int high_res_distance) {
    const auto source_pixels_per_line = CGEventSourceGetPixelsPerLine(macos_input->source);
    const auto pixels_per_line = source_pixels_per_line > 0 ? static_cast<int>(source_pixels_per_line + 0.5) : 10;
    const auto scaled_pixels = static_cast<int64_t>(high_res_distance) * std::max(1, pixels_per_line) * std::max(1, macos_input->scroll_lines_per_detent);

    return static_cast<int>(scaled_pixels / WHEEL_DELTA);
  }

  void post_sunshine_scroll(input_t &input, const int wheelY, const int wheelX) {
    if (wheelY == 0 && wheelX == 0) {
      return;
    }

    const auto macos_input = static_cast<macos_input_t *>(input.get());
    CGEventRef event = CGEventCreateScrollWheelEvent(macos_input->source, kCGScrollEventUnitPixel, 2, wheelY, wheelX);
    if (!event) {
      return;
    }

    CGEventSetIntegerValueField(event, kCGScrollWheelEventIsContinuous, 1);
    CGEventPost(kCGHIDEventTap, event);
    CFRelease(event);
  }

  void scroll(input_t &input, const int high_res_distance) {
    post_sunshine_scroll(input, scroll_pixels(static_cast<macos_input_t *>(input.get()), high_res_distance), 0);
  }

  void hscroll(input_t &input, const int high_res_distance) {
    post_sunshine_scroll(input, 0, scroll_pixels(static_cast<macos_input_t *>(input.get()), high_res_distance));
  }

  namespace {

    std::int64_t steady_now_ms() {
      return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch()
      )
        .count();
    }

    CGDirectDisplayID active_stream_display_id(const macos_input_t *host) {
      const auto vd_id = virtual_display_get_id();
      if (vd_id && !is_screen_locked()) {
        return static_cast<CGDirectDisplayID>(vd_id);
      }
      return host ? host->display : CGMainDisplayID();
    }

    std::optional<CGPoint> map_normalized_to_display_point(const macos_input_t *host, float norm_x, float norm_y) {
      if (!std::isfinite(norm_x) || !std::isfinite(norm_y)) {
        return std::nullopt;
      }
      const auto display = active_stream_display_id(host);
      const CGRect bounds = CGDisplayBounds(display);
      if (bounds.size.width < 1.0 || bounds.size.height < 1.0) {
        return std::nullopt;
      }
      const double cx = std::clamp(static_cast<double>(norm_x), 0.0, 1.0);
      const double cy = std::clamp(static_cast<double>(norm_y), 0.0, 1.0);
      const double px = bounds.origin.x + cx * bounds.size.width;
      const double py = bounds.origin.y + cy * bounds.size.height;
      return clamp_point_to_bounds(px, py, bounds);
    }

    bool cf_string_equals(CFTypeRef val, CFStringRef expected) {
      return val != nullptr && CFGetTypeID(val) == CFStringGetTypeID() &&
             CFStringCompare(static_cast<CFStringRef>(val), expected, 0) == kCFCompareEqualTo;
    }

    bool is_direct_drag_target_at(CGPoint point) {
      if (!AXIsProcessTrusted() || !std::isfinite(point.x) || !std::isfinite(point.y)) {
        return false;
      }

      constexpr float kAxMessagingTimeoutSec = 0.05f;
      AXUIElementRef sys = AXUIElementCreateSystemWide();
      if (!sys) {
        return false;
      }
      AXUIElementSetMessagingTimeout(sys, kAxMessagingTimeoutSec);

      AXUIElementRef elem = nullptr;
      const AXError err = AXUIElementCopyElementAtPosition(
        sys,
        static_cast<float>(point.x),
        static_cast<float>(point.y),
        &elem
      );
      CFRelease(sys);
      if (err != kAXErrorSuccess || !elem) {
        return false;
      }
      AXUIElementSetMessagingTimeout(elem, kAxMessagingTimeoutSec);

      bool is_drag = false;
      CFTypeRef role = nullptr;
      CFTypeRef subrole = nullptr;
      AXUIElementCopyAttributeValue(elem, kAXRoleAttribute, &role);
      AXUIElementCopyAttributeValue(elem, kAXSubroleAttribute, &subrole);

      if (cf_string_equals(role, CFSTR("AXSlider")) ||
          cf_string_equals(role, CFSTR("AXValueIndicator")) ||
          cf_string_equals(role, CFSTR("AXScrollBar")) ||
          cf_string_equals(role, CFSTR("AXGrowArea")) ||
          cf_string_equals(role, CFSTR("AXSplitter")) ||
          cf_string_equals(role, CFSTR("AXColorWell")) ||
          cf_string_equals(role, CFSTR("AXHandle"))) {
        is_drag = true;
      } else if (cf_string_equals(subrole, CFSTR("AXCloseButton")) ||
                 cf_string_equals(subrole, CFSTR("AXMinimizeButton")) ||
                 cf_string_equals(subrole, CFSTR("AXZoomButton")) ||
                 cf_string_equals(subrole, CFSTR("AXFullScreenButton")) ||
                 cf_string_equals(role, CFSTR("AXButton")) ||
                 cf_string_equals(role, CFSTR("AXCheckBox")) ||
                 cf_string_equals(role, CFSTR("AXRadioButton")) ||
                 cf_string_equals(role, CFSTR("AXPopUpButton")) ||
                 cf_string_equals(role, CFSTR("AXMenuButton")) ||
                 cf_string_equals(role, CFSTR("AXLink")) ||
                 cf_string_equals(role, CFSTR("AXTextField")) ||
                 cf_string_equals(role, CFSTR("AXTextArea"))) {
        is_drag = false;
      } else if (cf_string_equals(role, CFSTR("AXWindow")) ||
                 cf_string_equals(role, CFSTR("AXToolbar")) ||
                 cf_string_equals(role, CFSTR("AXTitleBar")) ||
                 cf_string_equals(role, CFSTR("AXStaticText"))) {
        AXUIElementRef win = nullptr;
        if (cf_string_equals(role, CFSTR("AXWindow"))) {
          win = elem;
          CFRetain(win);
        } else {
          CFTypeRef win_val = nullptr;
          if (AXUIElementCopyAttributeValue(elem, kAXWindowAttribute, &win_val) == kAXErrorSuccess &&
              win_val && CFGetTypeID(win_val) == AXUIElementGetTypeID()) {
            win = static_cast<AXUIElementRef>(win_val);
          } else if (win_val) {
            CFRelease(win_val);
          }
        }

        if (win) {
          AXUIElementSetMessagingTimeout(win, kAxMessagingTimeoutSec);
          CFTypeRef pos_val = nullptr;
          CFTypeRef size_val = nullptr;
          CGPoint win_pos {};
          CGSize win_size {};
          if (AXUIElementCopyAttributeValue(win, kAXPositionAttribute, &pos_val) == kAXErrorSuccess &&
              AXUIElementCopyAttributeValue(win, kAXSizeAttribute, &size_val) == kAXErrorSuccess &&
              pos_val && size_val &&
              CFGetTypeID(pos_val) == AXValueGetTypeID() &&
              CFGetTypeID(size_val) == AXValueGetTypeID() &&
              AXValueGetValue(static_cast<AXValueRef>(pos_val), static_cast<AXValueType>(kAXValueCGPointType), &win_pos) &&
              AXValueGetValue(static_cast<AXValueRef>(size_val), static_cast<AXValueType>(kAXValueCGSizeType), &win_size)) {
            constexpr double kTitlebarHeight = 32.0;
            constexpr double kResizeBorder = 6.0;
            const bool in_titlebar = (point.y >= win_pos.y && point.y <= win_pos.y + kTitlebarHeight);
            const bool on_border =
              (std::abs(point.x - win_pos.x) <= kResizeBorder) ||
              (std::abs(point.x - (win_pos.x + win_size.width)) <= kResizeBorder) ||
              (std::abs(point.y - (win_pos.y + win_size.height)) <= kResizeBorder);
            if (in_titlebar || on_border) {
              is_drag = true;
            }
          }
          if (pos_val) {
            CFRelease(pos_val);
          }
          if (size_val) {
            CFRelease(size_val);
          }
          CFRelease(win);
        }
      }

      if (role) {
        CFRelease(role);
      }
      if (subrole) {
        CFRelease(subrole);
      }
      CFRelease(elem);
      return is_drag;
    }

    struct macos_touch_client_state_t {
      macos_input_t *host {};
      CGEventSourceRef source {};
      macos::touch_engine_t engine {};
      std::mutex mutex;
      dispatch_queue_t queue {};
      dispatch_source_t timer {};
      bool timer_running {false};
      bool alive {true};

      CGPoint cursor_loc {};
      bool has_cursor_loc {false};

      bool pen_in_proximity {false};
      bool pen_down {false};
      bool pen_right_down {false};
      std::uint8_t pen_tool_type {0};
      CGPoint pen_loc {};
      bool has_pen_loc {false};
    };

    void sync_host_virtual_mouse(macos_touch_client_state_t &st, CGPoint location) {
      if (!st.host || !std::isfinite(location.x) || !std::isfinite(location.y)) {
        return;
      }
      const auto vd_id = virtual_display_get_id();
      if (vd_id && !is_screen_locked()) {
        std::lock_guard lock {st.host->virtual_mouse_mutex};
        st.host->virtual_mouse_display = static_cast<CGDirectDisplayID>(vd_id);
        st.host->virtual_mouse_location = location;
        st.host->virtual_mouse_location_valid = true;
      }
    }

    void post_touch_mouse(
      macos_touch_client_state_t &st,
      CGMouseButton button,
      CGEventType type,
      CGPoint location,
      int click_count
    ) {
      if (!st.source || !std::isfinite(location.x) || !std::isfinite(location.y)) {
        return;
      }
      const CGPoint prev = st.has_cursor_loc ? st.cursor_loc : location;
      st.cursor_loc = location;
      st.has_cursor_loc = true;
      sync_host_virtual_mouse(st, location);

      CGEventRef event = CGEventCreateMouseEvent(st.source, type, location, button);
      if (!event) {
        return;
      }
      CGEventSetIntegerValueField(event, kCGMouseEventClickState, click_count);
      CGEventSetDoubleValueField(event, kCGMouseEventDeltaX, location.x - prev.x);
      CGEventSetDoubleValueField(event, kCGMouseEventDeltaY, location.y - prev.y);
      CGEventPost(kCGHIDEventTap, event);
      CFRelease(event);
      CGWarpMouseCursorPosition(location);
    }

    void post_phased_scroll(
      macos_touch_client_state_t &st,
      std::int32_t wheelY,
      std::int32_t wheelX,
      std::uint32_t scroll_phase_val,
      std::uint32_t momentum_phase_val
    ) {
      if (!st.source) {
        return;
      }
      if (wheelY == 0 && wheelX == 0 && scroll_phase_val == 0 && momentum_phase_val == 0) {
        return;
      }

      CGEventRef event = CGEventCreateScrollWheelEvent(st.source, kCGScrollEventUnitPixel, 2, wheelY, wheelX);
      if (!event) {
        return;
      }
      if (st.has_cursor_loc) {
        CGEventSetLocation(event, st.cursor_loc);
      }
      CGEventSetIntegerValueField(event, kCGScrollWheelEventIsContinuous, 1);
      CGEventSetIntegerValueField(event, kCGScrollWheelEventScrollPhase, static_cast<int64_t>(scroll_phase_val));
      CGEventSetIntegerValueField(event, kCGScrollWheelEventMomentumPhase, static_cast<int64_t>(momentum_phase_val));
      CGEventPost(kCGHIDEventTap, event);
      CFRelease(event);
    }

    void dispatch_touch_actions(macos_touch_client_state_t &st, const std::vector<macos::touch_action_t> &actions) {
      for (const auto &action : actions) {
        switch (action.type) {
          case macos::touch_action_type_e::move_cursor: {
            const CGPoint pt {action.x, action.y};
            const CGEventType type = action.dragged ? kCGEventLeftMouseDragged : kCGEventMouseMoved;
            post_touch_mouse(st, kCGMouseButtonLeft, type, pt, 0);
            break;
          }
          case macos::touch_action_type_e::mouse_button: {
            const CGMouseButton btn = (action.button == macos::touch_mouse_button_e::right)
                                        ? kCGMouseButtonRight
                                        : kCGMouseButtonLeft;
            CGEventType type = kCGEventLeftMouseDown;
            if (btn == kCGMouseButtonRight) {
              type = action.button_down ? kCGEventRightMouseDown : kCGEventRightMouseUp;
            } else {
              type = action.button_down ? kCGEventLeftMouseDown : kCGEventLeftMouseUp;
            }
            const CGPoint loc = st.has_cursor_loc ? st.cursor_loc : CGPoint {0.0, 0.0};
            post_touch_mouse(st, btn, type, loc, action.click_count);
            break;
          }
          case macos::touch_action_type_e::scroll: {
            post_phased_scroll(st, action.scroll_dy, action.scroll_dx, action.phase, action.momentum);
            break;
          }
        }
      }
    }

    void sync_touch_timer_locked(macos_touch_client_state_t &st) {
      if (!st.timer) {
        return;
      }
      const bool want = st.alive && st.engine.needs_timer();
      if (want && !st.timer_running) {
        dispatch_source_set_timer(
          st.timer,
          dispatch_time(DISPATCH_TIME_NOW, 8 * NSEC_PER_MSEC),
          8 * NSEC_PER_MSEC,
          2 * NSEC_PER_MSEC
        );
        dispatch_resume(st.timer);
        st.timer_running = true;
      } else if (!want && st.timer_running) {
        dispatch_suspend(st.timer);
        st.timer_running = false;
      }
    }

    void post_pen_proximity(macos_touch_client_state_t &st, bool entering, std::uint8_t tool_type) {
      if (!st.source) {
        return;
      }
      CGEventRef event = CGEventCreate(st.source);
      if (!event) {
        return;
      }
      CGEventSetType(event, kCGEventTabletProximity);
      if (st.has_pen_loc) {
        CGEventSetLocation(event, st.pen_loc);
      }
      constexpr int64_t kPointerTypePen = 1;
      constexpr int64_t kPointerTypeEraser = 3;
      const int64_t ptr_type = (tool_type == LI_TOOL_TYPE_ERASER) ? kPointerTypeEraser : kPointerTypePen;
      CGEventSetIntegerValueField(event, kCGTabletProximityEventVendorID, 0x05AC);
      CGEventSetIntegerValueField(event, kCGTabletProximityEventTabletID, 1);
      CGEventSetIntegerValueField(event, kCGTabletProximityEventPointerID, 1);
      CGEventSetIntegerValueField(event, kCGTabletProximityEventDeviceID, 1);
      CGEventSetIntegerValueField(event, kCGTabletProximityEventSystemTabletID, 1);
      CGEventSetIntegerValueField(event, kCGTabletProximityEventPointerType, ptr_type);
      CGEventSetIntegerValueField(event, kCGTabletProximityEventEnterProximity, entering ? 1 : 0);
      CGEventPost(kCGHIDEventTap, event);
      CFRelease(event);
    }

    void post_pen_mouse_event(
      macos_touch_client_state_t &st,
      CGMouseButton button,
      CGEventType type,
      CGPoint location,
      int click_count,
      float pressure,
      std::uint8_t tilt,
      std::uint16_t rotation
    ) {
      if (!st.source || !std::isfinite(location.x) || !std::isfinite(location.y)) {
        return;
      }
      const CGPoint prev = st.has_pen_loc ? st.pen_loc : location;
      st.pen_loc = location;
      st.has_pen_loc = true;
      st.cursor_loc = location;
      st.has_cursor_loc = true;
      sync_host_virtual_mouse(st, location);

      CGEventRef event = CGEventCreateMouseEvent(st.source, type, location, button);
      if (!event) {
        return;
      }
      CGEventSetIntegerValueField(event, kCGMouseEventClickState, click_count);
      CGEventSetDoubleValueField(event, kCGMouseEventDeltaX, location.x - prev.x);
      CGEventSetDoubleValueField(event, kCGMouseEventDeltaY, location.y - prev.y);
      CGEventSetIntegerValueField(event, kCGMouseEventSubtype, kCGEventMouseSubtypeTabletPoint);
      CGEventSetIntegerValueField(event, kCGTabletEventDeviceID, 1);
      const double safe_pressure = std::isfinite(pressure) ? std::clamp(static_cast<double>(pressure), 0.0, 1.0) : 0.0;
      CGEventSetDoubleValueField(event, kCGTabletEventPointPressure, safe_pressure);
      const auto tilt_axes = macos::pen_tilt_to_axes(tilt, rotation);
      if (tilt_axes.valid) {
        CGEventSetDoubleValueField(event, kCGTabletEventTiltX, tilt_axes.tilt_x);
        CGEventSetDoubleValueField(event, kCGTabletEventTiltY, tilt_axes.tilt_y);
      }
      if (rotation != LI_ROT_UNKNOWN) {
        CGEventSetDoubleValueField(event, kCGTabletEventRotation, static_cast<double>(rotation % 360));
      }
      CGEventPost(kCGHIDEventTap, event);
      CFRelease(event);
      CGWarpMouseCursorPosition(location);
    }

    void reset_active_inputs_locked(macos_touch_client_state_t &st) {
      auto actions = st.engine.reset();
      if (!actions.empty()) {
        dispatch_touch_actions(st, actions);
      }
      if (st.pen_down) {
        st.pen_down = false;
        post_pen_mouse_event(st, kCGMouseButtonLeft, kCGEventLeftMouseUp, st.pen_loc, 1, 0.0f, LI_TILT_UNKNOWN, LI_ROT_UNKNOWN);
      }
      if (st.pen_right_down) {
        st.pen_right_down = false;
        post_pen_mouse_event(st, kCGMouseButtonRight, kCGEventRightMouseUp, st.pen_loc, 1, 0.0f, LI_TILT_UNKNOWN, LI_ROT_UNKNOWN);
      }
      if (st.pen_in_proximity) {
        st.pen_in_proximity = false;
        post_pen_proximity(st, false, st.pen_tool_type);
      }
    }

    class macos_client_input_t final: public client_input_t {
    public:
      explicit macos_client_input_t(macos_input_t *host):
          state {std::make_shared<macos_touch_client_state_t>()} {
        state->host = host;
        state->source = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
        state->queue = dispatch_queue_create("com.lumen.macos.touch_input", DISPATCH_QUEUE_SERIAL);
        state->timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, state->queue);

        if (state->timer) {
          std::weak_ptr<macos_touch_client_state_t> weak_state = state;
          dispatch_source_set_event_handler(state->timer, ^{
            auto locked = weak_state.lock();
            if (!locked) {
              return;
            }
            std::lock_guard guard {locked->mutex};
            if (!locked->alive) {
              return;
            }
            auto actions = locked->engine.on_tick(steady_now_ms());
            if (!actions.empty()) {
              dispatch_touch_actions(*locked, actions);
            }
            sync_touch_timer_locked(*locked);
          });
        }
      }

      void reset() override {
        if (!state) {
          return;
        }
        std::lock_guard guard {state->mutex};
        if (!state->alive) {
          return;
        }
        reset_active_inputs_locked(*state);
        sync_touch_timer_locked(*state);
      }

      ~macos_client_input_t() override {
        dispatch_source_t timer_to_release = nullptr;
        dispatch_queue_t queue_to_release = nullptr;
        CGEventSourceRef source_to_release = nullptr;
        {
          std::lock_guard guard {state->mutex};
          state->alive = false;
          reset_active_inputs_locked(*state);

          if (state->timer) {
            // macOS libdispatch requires resuming a suspended source before cancellation/release.
            if (!state->timer_running) {
              dispatch_resume(state->timer);
              state->timer_running = true;
            }
            dispatch_source_cancel(state->timer);
            timer_to_release = state->timer;
            state->timer = nullptr;
            state->timer_running = false;
          }
          queue_to_release = state->queue;
          state->queue = nullptr;
          source_to_release = state->source;
          state->source = nullptr;
          state->host = nullptr;
        }
        if (timer_to_release) {
          dispatch_release(timer_to_release);
        }
        if (queue_to_release) {
          dispatch_release(queue_to_release);
        }
        if (source_to_release) {
          CFRelease(source_to_release);
        }
      }

      std::shared_ptr<macos_touch_client_state_t> state;
    };

  }  // namespace

  /**
   * @brief Allocates a context to store per-client input data.
   * @param input The global input context.
   * @return A unique pointer to a per-client input data context.
   */
  std::unique_ptr<client_input_t> allocate_client_input_context(input_t &input) {
    return std::make_unique<macos_client_input_t>(static_cast<macos_input_t *>(input.get()));
  }

  /**
   * @brief Sends a touch event to the OS.
   * @param input The client-specific input context.
   * @param touch_port The current viewport for translating to screen coordinates.
   * @param touch The touch event.
   */
  void touch_update(client_input_t *input, const touch_port_t &touch_port, const touch_input_t &touch) {
    (void) touch_port;
    auto *client = static_cast<macos_client_input_t *>(input);
    if (!client || !client->state) {
      return;
    }

    wake_display_if_asleep();

    const bool coords_optional =
      touch.eventType == LI_TOUCH_EVENT_CANCEL ||
      touch.eventType == LI_TOUCH_EVENT_CANCEL_ALL ||
      touch.eventType == LI_TOUCH_EVENT_HOVER_LEAVE ||
      touch.eventType == LI_TOUCH_EVENT_BUTTON_ONLY;

    CGPoint pt {0.0, 0.0};
    bool should_probe_drag = false;
    {
      std::lock_guard guard {client->state->mutex};
      if (!client->state->alive) {
        return;
      }
      if (!coords_optional) {
        auto mapped = map_normalized_to_display_point(client->state->host, touch.x, touch.y);
        if (!mapped) {
          if (touch.eventType == LI_TOUCH_EVENT_UP) {
            pt = CGPoint {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::quiet_NaN()};
          } else {
            return;
          }
        } else {
          pt = *mapped;
          should_probe_drag =
            (touch.eventType == LI_TOUCH_EVENT_DOWN && client->state->engine.active_pointer_count() == 0);
        }
      }
    }

    // Perform cross-process Accessibility hit-testing outside state->mutex so the
    // touch timer and client destructor cannot stall behind an unresponsive target app.
    const bool direct_drag_hit = should_probe_drag ? is_direct_drag_target_at(pt) : false;

    std::lock_guard guard {client->state->mutex};
    if (!client->state->alive) {
      return;
    }

    auto actions = client->state->engine.on_touch(
      touch.eventType,
      touch.pointerId,
      pt.x,
      pt.y,
      steady_now_ms(),
      direct_drag_hit
    );
    if (!actions.empty()) {
      dispatch_touch_actions(*client->state, actions);
    }
    sync_touch_timer_locked(*client->state);
  }

  /**
   * @brief Sends a pen event to the OS.
   * @param input The client-specific input context.
   * @param touch_port The current viewport for translating to screen coordinates.
   * @param pen The pen event.
   */
  void pen_update(client_input_t *input, const touch_port_t &touch_port, const pen_input_t &pen) {
    (void) touch_port;
    auto *client = static_cast<macos_client_input_t *>(input);
    if (!client || !client->state) {
      return;
    }

    wake_display_if_asleep();

    std::lock_guard guard {client->state->mutex};
    auto &st = *client->state;
    if (!st.alive) {
      return;
    }

    const bool want_right = (pen.penButtons & (LI_PEN_BUTTON_PRIMARY | LI_PEN_BUTTON_SECONDARY)) != 0;
    const bool coords_optional =
      pen.eventType == LI_TOUCH_EVENT_BUTTON_ONLY ||
      pen.eventType == LI_TOUCH_EVENT_HOVER_LEAVE ||
      pen.eventType == LI_TOUCH_EVENT_CANCEL ||
      pen.eventType == LI_TOUCH_EVENT_CANCEL_ALL;

    CGPoint pt = st.has_pen_loc ? st.pen_loc : CGPoint {0.0, 0.0};
    if (pen.eventType != LI_TOUCH_EVENT_BUTTON_ONLY || !st.has_pen_loc) {
      auto mapped = map_normalized_to_display_point(st.host, pen.x, pen.y);
      if (mapped) {
        pt = *mapped;
      } else if (!coords_optional) {
        if (pen.eventType == LI_TOUCH_EVENT_UP && st.has_pen_loc) {
          pt = st.pen_loc;
        } else {
          return;
        }
      }
    }

    const auto ensure_proximity = [&]() {
      const std::uint8_t tool = (pen.toolType == LI_TOOL_TYPE_ERASER) ? LI_TOOL_TYPE_ERASER : LI_TOOL_TYPE_PEN;
      if (!st.pen_in_proximity || st.pen_tool_type != tool) {
        if (st.pen_in_proximity) {
          post_pen_proximity(st, false, st.pen_tool_type);
        }
        st.pen_tool_type = tool;
        st.pen_in_proximity = true;
        st.pen_loc = pt;
        st.has_pen_loc = true;
        post_pen_proximity(st, true, tool);
      }
    };

    switch (pen.eventType) {
      case LI_TOUCH_EVENT_HOVER: {
        ensure_proximity();
        post_pen_mouse_event(st, kCGMouseButtonLeft, kCGEventMouseMoved, pt, 0, 0.0f, pen.tilt, pen.rotation);
        break;
      }
      case LI_TOUCH_EVENT_DOWN: {
        ensure_proximity();
        if (want_right) {
          if (st.pen_down) {
            st.pen_down = false;
            post_pen_mouse_event(st, kCGMouseButtonLeft, kCGEventLeftMouseUp, pt, 1, 0.0f, pen.tilt, pen.rotation);
          }
          if (!st.pen_right_down) {
            st.pen_right_down = true;
            post_pen_mouse_event(st, kCGMouseButtonRight, kCGEventRightMouseDown, pt, 1, pen.pressureOrDistance, pen.tilt, pen.rotation);
          }
        } else {
          if (st.pen_right_down) {
            st.pen_right_down = false;
            post_pen_mouse_event(st, kCGMouseButtonRight, kCGEventRightMouseUp, pt, 1, 0.0f, pen.tilt, pen.rotation);
          }
          if (!st.pen_down) {
            st.pen_down = true;
            post_pen_mouse_event(st, kCGMouseButtonLeft, kCGEventLeftMouseDown, pt, 1, pen.pressureOrDistance, pen.tilt, pen.rotation);
          }
        }
        break;
      }
      case LI_TOUCH_EVENT_MOVE: {
        ensure_proximity();
        if (st.pen_right_down) {
          post_pen_mouse_event(st, kCGMouseButtonRight, kCGEventRightMouseDragged, pt, 0, pen.pressureOrDistance, pen.tilt, pen.rotation);
        } else if (st.pen_down) {
          post_pen_mouse_event(st, kCGMouseButtonLeft, kCGEventLeftMouseDragged, pt, 0, pen.pressureOrDistance, pen.tilt, pen.rotation);
        } else {
          post_pen_mouse_event(st, kCGMouseButtonLeft, kCGEventMouseMoved, pt, 0, 0.0f, pen.tilt, pen.rotation);
        }
        break;
      }
      case LI_TOUCH_EVENT_UP: {
        if (st.pen_down) {
          st.pen_down = false;
          post_pen_mouse_event(st, kCGMouseButtonLeft, kCGEventLeftMouseUp, pt, 1, 0.0f, pen.tilt, pen.rotation);
        }
        if (st.pen_right_down) {
          st.pen_right_down = false;
          post_pen_mouse_event(st, kCGMouseButtonRight, kCGEventRightMouseUp, pt, 1, 0.0f, pen.tilt, pen.rotation);
        }
        break;
      }
      case LI_TOUCH_EVENT_BUTTON_ONLY: {
        ensure_proximity();
        if (want_right && !st.pen_right_down) {
          st.pen_right_down = true;
          post_pen_mouse_event(st, kCGMouseButtonRight, kCGEventRightMouseDown, pt, 1, 0.0f, LI_TILT_UNKNOWN, LI_ROT_UNKNOWN);
        } else if (!want_right && st.pen_right_down) {
          st.pen_right_down = false;
          post_pen_mouse_event(st, kCGMouseButtonRight, kCGEventRightMouseUp, pt, 1, 0.0f, LI_TILT_UNKNOWN, LI_ROT_UNKNOWN);
        }
        break;
      }
      case LI_TOUCH_EVENT_HOVER_LEAVE:
      case LI_TOUCH_EVENT_CANCEL:
      case LI_TOUCH_EVENT_CANCEL_ALL: {
        if (st.pen_down) {
          st.pen_down = false;
          post_pen_mouse_event(st, kCGMouseButtonLeft, kCGEventLeftMouseUp, pt, 1, 0.0f, LI_TILT_UNKNOWN, LI_ROT_UNKNOWN);
        }
        if (st.pen_right_down) {
          st.pen_right_down = false;
          post_pen_mouse_event(st, kCGMouseButtonRight, kCGEventRightMouseUp, pt, 1, 0.0f, LI_TILT_UNKNOWN, LI_ROT_UNKNOWN);
        }
        if (st.pen_in_proximity) {
          st.pen_in_proximity = false;
          post_pen_proximity(st, false, st.pen_tool_type);
        }
        break;
      }
      default:
        break;
    }
  }

  /**
   * @brief Sends a gamepad touch event to the OS.
   * @param input The global input context.
   * @param touch The touch event.
   */
  void gamepad_touch(input_t &input, const gamepad_touch_t &touch) {
    // Unimplemented feature - platform_caps::controller_touch
  }

  /**
   * @brief Sends a gamepad motion event to the OS.
   * @param input The global input context.
   * @param motion The motion event.
   */
  void gamepad_motion(input_t &input, const gamepad_motion_t &motion) {
    // Unimplemented
  }

  /**
   * @brief Sends a gamepad battery event to the OS.
   * @param input The global input context.
   * @param battery The battery event.
   */
  void gamepad_battery(input_t &input, const gamepad_battery_t &battery) {
    // Unimplemented
  }

  input_t input() {
    input_t result {new macos_input_t()};

    const auto macos_input = static_cast<macos_input_t *>(result.get());

    @autoreleasepool {
      NSDictionary *ax_options = @{(__bridge id)kAXTrustedCheckOptionPrompt: @YES};
      const bool is_trusted = AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)ax_options);
      NSString *main_bid = [[NSBundle mainBundle] bundleIdentifier];
      NSString *curr_bid = [[NSRunningApplication currentApplication] bundleIdentifier];
      BOOST_LOG(info) << "macOS Accessibility permission trusted: "sv << (is_trusted ? "YES" : "NO")
                      << " (mainBundle: "sv << (main_bid ? [main_bid UTF8String] : "null")
                      << ", currentApp: "sv << (curr_bid ? [curr_bid UTF8String] : "null") << ")";
    }
    BOOST_LOG(info) << "macOS mouse confinement to stream display: "sv
                    << (config::input.mouse_confine_to_stream_display ? "enabled" : "disabled");

    // Default to main display
    macos_input->display = CGMainDisplayID();

    auto output_name = display_device::map_output_name(config::video.output_name);
    // If output_name is set, try to find the display with that display id
    if (!output_name.empty()) {
      const int MAX_DISPLAYS = 32;
      uint32_t max_display = MAX_DISPLAYS;
      uint32_t display_count;
      CGDirectDisplayID displays[MAX_DISPLAYS];
      if (CGGetActiveDisplayList(max_display, displays, &display_count) != kCGErrorSuccess) {
        BOOST_LOG(error) << "Unable to get active display list , error: "sv << std::endl;
      } else {
        for (int i = 0; i < display_count; i++) {
          CGDirectDisplayID display_id = displays[i];
          if (display_id == std::atoi(output_name.c_str())) {
            macos_input->display = display_id;
          }
        }
      }
    }

    // Input coordinates are based on the virtual resolution not the physical, so we need the scaling factor
    const CGDisplayModeRef mode = CGDisplayCopyDisplayMode(macos_input->display);
    if (mode) {
      const size_t pixel_width = CGDisplayModeGetPixelWidth(mode);
      macos_input->displayScaling = pixel_width > 0
                                      ? ((CGFloat) CGDisplayPixelsWide(macos_input->display)) / ((CGFloat) pixel_width)
                                      : 1.0;
      CFRelease(mode);
    } else {
      macos_input->displayScaling = 1.0;
    }

    macos_input->source = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
    macos_input->keyboard = std::make_shared<macos_keyboard_state_t>();
    macos_input->keyboard->source = CGEventSourceCreate(kCGEventSourceStatePrivate);
    macos_input->keyboard->kb_flags = 0;
    macos_input->scroll_lines_per_detent = get_scroll_lines_per_detent(macos_input->scrollwheel_scaling);

    macos_input->mouse_event = CGEventCreate(macos_input->source);
    macos_input->mouse_down[0] = false;
    macos_input->mouse_down[1] = false;
    macos_input->mouse_down[2] = false;

    // Probe HID virtual gamepad support (requires SIP disabled)
    macos_input->hid_available = [HIDGamepad isAvailable];
    if (macos_input->hid_available) {
      BOOST_LOG(info) << "IOHIDUserDevice virtual gamepad support is available"sv;
    } else {
      BOOST_LOG(info) << "IOHIDUserDevice virtual gamepad not available (SIP enabled?), using keyboard/mouse emulation fallback"sv;
    }

    // Initialize gamepad slots
    for (int i = 0; i < MAX_GAMEPADS; i++) {
      macos_input->gamepad_modes[i] = gamepad_mode_e::NONE;
      macos_input->hid_gamepads[i] = nil;
      macos_input->emulation_gamepads[i] = nil;
    }

    BOOST_LOG(debug) << "Display "sv << macos_input->display << ", pixel dimension: " << CGDisplayPixelsWide(macos_input->display) << "x"sv << CGDisplayPixelsHigh(macos_input->display);

    BOOST_LOG(debug) << "macOS scroll speed: com.apple.scrollwheel.scaling="sv << macos_input->scrollwheel_scaling
                     << ", lines per detent="sv << macos_input->scroll_lines_per_detent
                     << ", pixels per line="sv << CGEventSourceGetPixelsPerLine(macos_input->source);

    return result;
  }

  void freeInput(void *p) {
    auto *input = static_cast<macos_input_t *>(p);

    // Clean up gamepads (both HID and emulation)
    for (int i = 0; i < MAX_GAMEPADS; i++) {
      if (input->hid_gamepads[i] != nil) {
        [input->hid_gamepads[i] disconnect];
        [input->hid_gamepads[i] release];
        input->hid_gamepads[i] = nil;
      }
      if (input->emulation_gamepads[i] != nil) {
        [input->emulation_gamepads[i] disconnect];
        [input->emulation_gamepads[i] release];
        input->emulation_gamepads[i] = nil;
      }
      input->gamepad_modes[i] = gamepad_mode_e::NONE;
    }

    if (input->keyboard) {
      std::lock_guard lock {input->keyboard->mutex};
      input->keyboard->alive = false;
      input->keyboard->caps_lock.cancel();
      if (input->keyboard->source) {
        CFRelease(input->keyboard->source);
        input->keyboard->source = nullptr;
      }
    }

    CFRelease(input->source);
    CFRelease(input->mouse_event);

    delete input;
  }

  std::vector<supported_gamepad_t> &supported_gamepads(input_t *input) {
    static bool initialized = false;
    static std::vector<supported_gamepad_t> gamepads;

    if (!initialized) {
      bool hid_ok = [HIDGamepad isAvailable];
      gamepads.push_back({"auto", true, hid_ok ? "gamepads.macos_hid" : "gamepads.macos_emulation"});
      initialized = true;
    }

    return gamepads;
  }

  /**
   * @brief Returns the supported platform capabilities to advertise to the client.
   * @return Capability flags.
   */
  platform_caps::caps_t get_capabilities() {
    platform_caps::caps_t caps = platform_caps::controller_touch;
    if (config::input.native_pen_touch) {
      caps |= platform_caps::pen_touch;
    }
    return caps;
  }

  namespace {
    constexpr std::uint16_t kMaxCursorCssDimension = 64;
    constexpr std::size_t kMaxCursorPngBytes = 24 * 1024;

    std::uint64_t fnv1a_cursor_hash(
      std::uint16_t width,
      std::uint16_t height,
      std::uint16_t hot_x,
      std::uint16_t hot_y,
      const std::vector<std::uint8_t> &png
    ) noexcept {
      std::uint64_t h = 14695981039346656037ULL;
      const auto mix = [&h](std::uint8_t byte) {
        h ^= byte;
        h *= 1099511628211ULL;
      };
      const auto mix16 = [&mix](std::uint16_t v) {
        mix(static_cast<std::uint8_t>(v & 0xFFU));
        mix(static_cast<std::uint8_t>((v >> 8U) & 0xFFU));
      };
      mix16(width);
      mix16(height);
      mix16(hot_x);
      mix16(hot_y);
      for (const auto b : png) {
        mix(b);
      }
      return h;
    }

    std::optional<system_cursor_shape_t> capture_cursor_on_main_thread() {
      @autoreleasepool {
        NSCursor *cursor = [NSCursor currentSystemCursor];
        if (!cursor) {
          cursor = [NSCursor arrowCursor];
        }
        NSImage *image = cursor ? cursor.image : nil;
        if (!image) {
          return std::nullopt;
        }
        const NSSize size = image.size;
        if (!std::isfinite(size.width) || !std::isfinite(size.height) || size.width <= 0.0 || size.height <= 0.0) {
          return std::nullopt;
        }

        const double longest = std::max<double>(size.width, size.height);
        const double scale = longest > kMaxCursorCssDimension ? (static_cast<double>(kMaxCursorCssDimension) / longest) : 1.0;
        const int px_w = std::max(1, static_cast<int>(std::lround(size.width * scale)));
        const int px_h = std::max(1, static_cast<int>(std::lround(size.height * scale)));

        CGColorSpaceRef color_space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        if (!color_space) {
          return std::nullopt;
        }
        auto release_cs = util::fail_guard([color_space]() {
          CGColorSpaceRelease(color_space);
        });

        const CGBitmapInfo bitmap_info =
          static_cast<CGBitmapInfo>(kCGBitmapByteOrder32Host) | static_cast<CGBitmapInfo>(kCGImageAlphaPremultipliedFirst);
        CGContextRef ctx = CGBitmapContextCreate(
          nullptr,
          static_cast<std::size_t>(px_w),
          static_cast<std::size_t>(px_h),
          8,
          static_cast<std::size_t>(px_w) * 4,
          color_space,
          bitmap_info
        );
        if (!ctx) {
          return std::nullopt;
        }
        auto release_ctx = util::fail_guard([ctx]() {
          CGContextRelease(ctx);
        });

        CGContextClearRect(ctx, CGRectMake(0, 0, px_w, px_h));
        CGContextScaleCTM(ctx, static_cast<CGFloat>(px_w) / size.width, static_cast<CGFloat>(px_h) / size.height);

        [NSGraphicsContext saveGraphicsState];
        NSGraphicsContext *ns_ctx = [NSGraphicsContext graphicsContextWithCGContext:ctx flipped:NO];
        if (!ns_ctx) {
          [NSGraphicsContext restoreGraphicsState];
          return std::nullopt;
        }
        [NSGraphicsContext setCurrentContext:ns_ctx];
        [image drawInRect:NSMakeRect(0, 0, size.width, size.height)
                 fromRect:NSZeroRect
                operation:NSCompositingOperationCopy
                 fraction:1.0
           respectFlipped:NO
                    hints:nil];
        [NSGraphicsContext restoreGraphicsState];

        CGImageRef cg_img = CGBitmapContextCreateImage(ctx);
        if (!cg_img) {
          return std::nullopt;
        }
        auto release_img = util::fail_guard([cg_img]() {
          CGImageRelease(cg_img);
        });

        CFMutableDataRef png_data = CFDataCreateMutable(kCFAllocatorDefault, 0);
        if (!png_data) {
          return std::nullopt;
        }
        auto release_png = util::fail_guard([png_data]() {
          CFRelease(png_data);
        });

        CGImageDestinationRef dest = CGImageDestinationCreateWithData(png_data, CFSTR("public.png"), 1, nullptr);
        if (!dest) {
          return std::nullopt;
        }
        CGImageDestinationAddImage(dest, cg_img, nullptr);
        const bool finalized = CGImageDestinationFinalize(dest);
        CFRelease(dest);
        if (!finalized) {
          return std::nullopt;
        }

        const CFIndex png_len = CFDataGetLength(png_data);
        if (png_len <= 0 || static_cast<std::size_t>(png_len) > kMaxCursorPngBytes) {
          return std::nullopt;
        }

        const NSPoint hot = cursor.hotSpot;
        if (!std::isfinite(hot.x) || !std::isfinite(hot.y)) {
          return std::nullopt;
        }

        system_cursor_shape_t shape;
        shape.visible = true;
        shape.width = static_cast<std::uint16_t>(px_w);
        shape.height = static_cast<std::uint16_t>(px_h);
        const double scaled_hx = std::clamp(hot.x * static_cast<double>(px_w) / size.width, 0.0, static_cast<double>(px_w - 1));
        const double scaled_hy = std::clamp(hot.y * static_cast<double>(px_h) / size.height, 0.0, static_cast<double>(px_h - 1));
        shape.hot_x = static_cast<std::uint16_t>(std::lround(scaled_hx));
        shape.hot_y = static_cast<std::uint16_t>(std::lround(scaled_hy));
        const auto *bytes = CFDataGetBytePtr(png_data);
        shape.png.assign(bytes, bytes + png_len);
        shape.hash = fnv1a_cursor_hash(shape.width, shape.height, shape.hot_x, shape.hot_y, shape.png);
        return shape;
      }
    }
  }  // namespace

  std::optional<system_cursor_shape_t> capture_system_cursor(std::uint64_t &last_token) {
    static const auto read_seed_fn =
      reinterpret_cast<int (*)()>(dlsym(RTLD_DEFAULT, "CGSCurrentCursorSeed"));

    // Do not gate on CGCursorIsVisible(): typing on macOS triggers
    // setHiddenUntilMouseMoves and flips CGCursorIsVisible() to 0, while
    // synthetic CGEventPost/CGWarpMouseCursorPosition mouse moves do not clear
    // that flag on headless/virtual-display hosts. Sending visible=false in
    // local-cursor mode would leave both host and browser cursors hidden.
    // Gaming / pointer-lock sessions already force remote cursor mode.
    const std::uint64_t seed_token =
      read_seed_fn ? (2ULL + static_cast<std::uint64_t>(static_cast<std::uint32_t>(read_seed_fn())) * 2ULL) : 0ULL;
    if (seed_token != 0 && last_token == seed_token) {
      return std::nullopt;
    }

    std::optional<system_cursor_shape_t> captured;
    if ([NSThread isMainThread]) {
      captured = capture_cursor_on_main_thread();
    } else {
      struct main_capture_state_t {
        std::mutex mtx;
        std::optional<system_cursor_shape_t> result;
        dispatch_semaphore_t sem = nullptr;
        main_capture_state_t() {
          sem = dispatch_semaphore_create(0);
        }
        ~main_capture_state_t() {
          if (sem) {
            dispatch_release(sem);
          }
        }
      };
      auto state = std::make_shared<main_capture_state_t>();
      dispatch_async(dispatch_get_main_queue(), ^{
        auto local = capture_cursor_on_main_thread();
        {
          std::lock_guard lg {state->mtx};
          state->result = std::move(local);
        }
        if (state->sem) {
          dispatch_semaphore_signal(state->sem);
        }
      });
      if (state->sem &&
          dispatch_semaphore_wait(state->sem, dispatch_time(DISPATCH_TIME_NOW, 120 * NSEC_PER_MSEC)) == 0) {
        std::lock_guard lg {state->mtx};
        captured = std::move(state->result);
      }
    }

    if (!captured) {
      return std::nullopt;
    }

    const std::uint64_t token = seed_token ? seed_token : (captured->hash < 2 ? captured->hash + 2 : captured->hash);
    if (last_token == token) {
      return std::nullopt;
    }
    last_token = token;
    return captured;
  }
}  // namespace platf
