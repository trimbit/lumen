/**
 * Standard Moonlight binary input packet encoder matching
 * third-party/moonlight-common-c/src/Input.h and src/input.cpp.
 *
 * Wire header (NV_INPUT_HEADER, 8 bytes, #pragma pack(1)):
 *   offset 0..3 : uint32 BE  size   (packet byte length excluding this 4-byte field)
 *   offset 4..7 : uint32 LE  magic  (packet type identifier)
 */

export const WHEEL_DELTA = 120;
export const UTF8_TEXT_EVENT_MAX_COUNT = 32;

export const MAGIC = Object.freeze({
  KEY_DOWN: 0x00000003,
  KEY_UP: 0x00000004,
  MOUSE_MOVE_ABS: 0x00000005,
  MOUSE_MOVE_REL_GEN5: 0x00000007,
  MOUSE_BUTTON_DOWN_GEN5: 0x00000008,
  MOUSE_BUTTON_UP_GEN5: 0x00000009,
  SCROLL_GEN5: 0x0000000a,
  MULTI_CONTROLLER_GEN5: 0x0000000c,
  UTF8_TEXT: 0x00000017,
  SS_HSCROLL: 0x55000001,
  SS_TOUCH: 0x55000002,
  SS_PEN: 0x55000003,
  SS_CONTROLLER_ARRIVAL: 0x55000004,
});

export const TOUCH_EVENT = Object.freeze({
  HOVER: 0x00,
  DOWN: 0x01,
  UP: 0x02,
  MOVE: 0x03,
  CANCEL: 0x04,
  BUTTON_ONLY: 0x05,
  HOVER_LEAVE: 0x06,
  CANCEL_ALL: 0x07,
});

export const PEN_TOOL_TYPE = Object.freeze({
  UNKNOWN: 0x00,
  PEN: 0x01,
  ERASER: 0x02,
});

export const PEN_BUTTON = Object.freeze({
  PRIMARY: 0x01,
  SECONDARY: 0x02,
  TERTIARY: 0x04,
});

export const LI_ROT_UNKNOWN = 0xffff;
export const LI_TILT_UNKNOWN = 0xff;

export const MODIFIER = Object.freeze({
  SHIFT: 0x01,
  CTRL: 0x02,
  ALT: 0x04,
  META: 0x08,
});

export const KEY_FLAG = Object.freeze({
  NONE: 0x00,
  NON_NORMALIZED: 0x01, // SS_KBE_FLAG_NON_NORMALIZED
});

export const MOUSE_BUTTON = Object.freeze({
  LEFT: 0x01,
  MIDDLE: 0x02,
  RIGHT: 0x03,
  X1: 0x04,
  X2: 0x05,
});

export const GAMEPAD_BUTTON = Object.freeze({
  UP: 0x0001,
  DOWN: 0x0002,
  LEFT: 0x0004,
  RIGHT: 0x0008,
  PLAY: 0x0010,
  BACK: 0x0020,
  LS_CLK: 0x0040,
  RS_CLK: 0x0080,
  LB: 0x0100,
  RB: 0x0200,
  SPECIAL: 0x0400,
  A: 0x1000,
  B: 0x2000,
  X: 0x4000,
  Y: 0x8000,
  // Sunshine extended buttons (upper 16 bits -> buttonFlags2)
  PADDLE1: 0x010000,
  PADDLE2: 0x020000,
  PADDLE3: 0x040000,
  PADDLE4: 0x080000,
  TOUCHPAD: 0x100000,
  MISC: 0x200000,
});

export const CONTROLLER_TYPE = Object.freeze({
  UNKNOWN: 0x00,
  XBOX: 0x01,
  PS: 0x02,
  NINTENDO: 0x03,
});

export const CONTROLLER_CAP = Object.freeze({
  ANALOG_TRIGGERS: 0x01,
  RUMBLE: 0x02,
  TRIGGER_RUMBLE: 0x04,
  TOUCHPAD: 0x08,
  ACCEL: 0x10,
  GYRO: 0x20,
  BATTERY_STATE: 0x40,
  RGB_LED: 0x80,
});

const MC_HEADER_B = 0x001a;
const MC_MID_B = 0x0014;
const MC_TAIL_A = 0x009c;
const MC_TAIL_B = 0x0055;

const textEncoder = new TextEncoder();

function clampInt(value, min, max) {
  const n = Math.round(Number(value) || 0);
  if (n < min) return min;
  if (n > max) return max;
  return n;
}

function createPacket(totalBytes, magic) {
  const buf = new ArrayBuffer(totalBytes);
  const view = new DataView(buf);
  // NV_INPUT_HEADER.size is Big-Endian uint32 excluding the 4-byte size field itself
  view.setUint32(0, totalBytes - 4, false);
  // NV_INPUT_HEADER.magic is Little-Endian uint32
  view.setUint32(4, magic >>> 0, true);
  return { buf, view, bytes: new Uint8Array(buf) };
}

/**
 * Complete W3C KeyboardEvent.code -> Win32 Virtual Key (VK) code mapping
 * aligned with src/input.cpp and src/platform/macos/input.mm.
 */
export const KEY_CODE_MAP = Object.freeze({
  // Control & editing keys
  Backspace: 0x08,
  Tab: 0x09,
  Enter: 0x0d,
  NumpadEnter: 0x0d,
  Pause: 0x13,
  CapsLock: 0x14,
  KanaMode: 0x15,
  Lang1: 0x15,
  Lang2: 0x19,
  Escape: 0x1b,
  Convert: 0x1c,
  NonConvert: 0x1d,
  Space: 0x20,
  PageUp: 0x21,
  PageDown: 0x22,
  End: 0x23,
  Home: 0x24,
  ArrowLeft: 0x25,
  ArrowUp: 0x26,
  ArrowRight: 0x27,
  ArrowDown: 0x28,
  PrintScreen: 0x2c,
  Insert: 0x2d,
  Delete: 0x2e,
  Help: 0x2f,

  // Digits 0-9
  Digit0: 0x30,
  Digit1: 0x31,
  Digit2: 0x32,
  Digit3: 0x33,
  Digit4: 0x34,
  Digit5: 0x35,
  Digit6: 0x36,
  Digit7: 0x37,
  Digit8: 0x38,
  Digit9: 0x39,

  // Letters A-Z
  KeyA: 0x41,
  KeyB: 0x42,
  KeyC: 0x43,
  KeyD: 0x44,
  KeyE: 0x45,
  KeyF: 0x46,
  KeyG: 0x47,
  KeyH: 0x48,
  KeyI: 0x49,
  KeyJ: 0x4a,
  KeyK: 0x4b,
  KeyL: 0x4c,
  KeyM: 0x4d,
  KeyN: 0x4e,
  KeyO: 0x4f,
  KeyP: 0x50,
  KeyQ: 0x51,
  KeyR: 0x52,
  KeyS: 0x53,
  KeyT: 0x54,
  KeyU: 0x55,
  KeyV: 0x56,
  KeyW: 0x57,
  KeyX: 0x58,
  KeyY: 0x59,
  KeyZ: 0x5a,

  // Meta / Super / Command & ContextMenu
  MetaLeft: 0x5b,
  OSLeft: 0x5b,
  MetaRight: 0x5c,
  OSRight: 0x5c,
  ContextMenu: 0x5d,

  // Numpad
  Numpad0: 0x60,
  Numpad1: 0x61,
  Numpad2: 0x62,
  Numpad3: 0x63,
  Numpad4: 0x64,
  Numpad5: 0x65,
  Numpad6: 0x66,
  Numpad7: 0x67,
  Numpad8: 0x68,
  Numpad9: 0x69,
  NumpadMultiply: 0x6a,
  NumpadAdd: 0x6b,
  NumpadComma: 0x6c,
  NumpadSubtract: 0x6d,
  NumpadDecimal: 0x6e,
  NumpadDivide: 0x6f,
  NumpadEqual: 0xbb,

  // Function keys F1-F24
  F1: 0x70,
  F2: 0x71,
  F3: 0x72,
  F4: 0x73,
  F5: 0x74,
  F6: 0x75,
  F7: 0x76,
  F8: 0x77,
  F9: 0x78,
  F10: 0x79,
  F11: 0x7a,
  F12: 0x7b,
  F13: 0x7c,
  F14: 0x7d,
  F15: 0x7e,
  F16: 0x7f,
  F17: 0x80,
  F18: 0x81,
  F19: 0x82,
  F20: 0x83,
  F21: 0x84,
  F22: 0x85,
  F23: 0x86,
  F24: 0x87,

  // Lock keys
  NumLock: 0x90,
  ScrollLock: 0x91,

  // Left/Right modifier keys
  ShiftLeft: 0xa0,
  ShiftRight: 0xa1,
  ControlLeft: 0xa2,
  ControlRight: 0xa3,
  AltLeft: 0xa4,
  AltRight: 0xa5,

  // Browser & Media keys
  BrowserBack: 0xa6,
  BrowserForward: 0xa7,
  BrowserRefresh: 0xa8,
  BrowserStop: 0xa9,
  BrowserSearch: 0xaa,
  BrowserFavorites: 0xab,
  BrowserHome: 0xac,
  AudioVolumeMute: 0xad,
  AudioVolumeDown: 0xae,
  AudioVolumeUp: 0xaf,
  MediaTrackNext: 0xb0,
  MediaTrackPrevious: 0xb1,
  MediaStop: 0xb2,
  MediaPlayPause: 0xb3,

  // OEM US ANSI punctuation & ISO extra key
  Semicolon: 0xba,
  Equal: 0xbb,
  Comma: 0xbc,
  Minus: 0xbd,
  Period: 0xbe,
  Slash: 0xbf,
  Backquote: 0xc0,
  BracketLeft: 0xdb,
  Backslash: 0xdc,
  BracketRight: 0xdd,
  Quote: 0xde,
  IntlBackslash: 0xe2,
  IntlRo: 0xe2,
});

/**
 * Convert a browser KeyboardEvent.code string to Win32 Virtual Key code.
 * Returns 0 if unmapped.
 */
export function codeToWindowsVk(code) {
  return KEY_CODE_MAP[code] || 0;
}

/**
 * Extract Moonlight MODIFIER bitmask from a DOM KeyboardEvent-like object.
 */
export function eventModifiers(event) {
  let mods = 0;
  if (event.shiftKey) mods |= MODIFIER.SHIFT;
  if (event.ctrlKey) mods |= MODIFIER.CTRL;
  if (event.altKey) mods |= MODIFIER.ALT;
  if (event.metaKey) mods |= MODIFIER.META;
  return mods;
}

/**
 * Map DOM MouseEvent.button (0..4) to Moonlight BUTTON_* constant (1..5).
 * Returns 0 for unknown buttons.
 */
export function browserButtonToMoonlight(button) {
  switch (button) {
    case 0:
      return MOUSE_BUTTON.LEFT;
    case 1:
      return MOUSE_BUTTON.MIDDLE;
    case 2:
      return MOUSE_BUTTON.RIGHT;
    case 3:
      return MOUSE_BUTTON.X1;
    case 4:
      return MOUSE_BUTTON.X2;
    default:
      return 0;
  }
}

/**
 * Encode NV_KEYBOARD_PACKET (14 bytes, header.size = 10 BE).
 */
export function encodeKeyboardPacket(vk, isDown, modifiers = 0, flags = 0) {
  const { view, bytes } = createPacket(14, isDown ? MAGIC.KEY_DOWN : MAGIC.KEY_UP);
  view.setUint8(8, flags & 0xff);
  view.setInt16(9, vk & 0x00ff, true); // LE16; Sunshine masks packet->keyCode & 0x00FF
  view.setUint8(11, modifiers & 0xff);
  view.setInt16(12, 0, true); // zero2
  return bytes;
}

/**
 * Encode NV_REL_MOUSE_MOVE_PACKET (12 bytes, header.size = 8 BE).
 * deltaX / deltaY are Big-Endian int16 (src/input.cpp:514).
 */
export function encodeRelMouseMovePacket(deltaX, deltaY) {
  const { view, bytes } = createPacket(12, MAGIC.MOUSE_MOVE_REL_GEN5);
  view.setInt16(8, clampInt(deltaX, -32768, 32767), false);
  view.setInt16(10, clampInt(deltaY, -32768, 32767), false);
  return bytes;
}

/**
 * Encode NV_ABS_MOUSE_MOVE_PACKET (18 bytes, header.size = 14 BE).
 * x, y, unused, width, height are Big-Endian int16 (src/input.cpp:614-626).
 */
export function encodeAbsMouseMovePacket(x, y, width, height) {
  const refW = clampInt(width, 1, 32767);
  const refH = clampInt(height, 1, 32767);
  const clampedX = clampInt(x, 0, refW);
  const clampedY = clampInt(y, 0, refH);
  const { view, bytes } = createPacket(18, MAGIC.MOUSE_MOVE_ABS);
  view.setInt16(8, clampedX, false);
  view.setInt16(10, clampedY, false);
  view.setInt16(12, 0, false); // unused
  view.setInt16(14, refW, false);
  view.setInt16(16, refH, false);
  return bytes;
}

/**
 * Encode NV_MOUSE_BUTTON_PACKET (9 bytes, header.size = 5 BE).
 */
export function encodeMouseButtonPacket(button, isDown) {
  const { view, bytes } = createPacket(
    9,
    isDown ? MAGIC.MOUSE_BUTTON_DOWN_GEN5 : MAGIC.MOUSE_BUTTON_UP_GEN5
  );
  view.setUint8(8, button & 0xff);
  return bytes;
}

/**
 * Encode NV_SCROLL_PACKET (14 bytes, header.size = 10 BE).
 * scrollAmount is Big-Endian int16 (positive = scroll up, 120 = 1 wheel click).
 */
export function encodeScrollPacket(scrollAmount) {
  const amt = clampInt(scrollAmount, -32768, 32767);
  const { view, bytes } = createPacket(14, MAGIC.SCROLL_GEN5);
  view.setInt16(8, amt, false); // scrollAmt1
  view.setInt16(10, amt, false); // scrollAmt2
  view.setInt16(12, 0, false); // zero3
  return bytes;
}

/**
 * Encode SS_HSCROLL_PACKET (10 bytes, header.size = 6 BE).
 * scrollAmount is Big-Endian int16 (positive = scroll right, 120 = 1 wheel click).
 */
export function encodeHScrollPacket(scrollAmount) {
  const amt = clampInt(scrollAmount, -32768, 32767);
  const { view, bytes } = createPacket(10, MAGIC.SS_HSCROLL);
  view.setInt16(8, amt, false);
  return bytes;
}

function clampUnitFloat(value) {
  const n = Number(value);
  if (!Number.isFinite(n)) return 0;
  if (n < 0) return 0;
  if (n > 1) return 1;
  return n;
}

/**
 * Encode SS_TOUCH_PACKET (36 bytes, header.size = 32 BE).
 * Matches third-party/moonlight-common-c/src/Input.h (#pragma pack(1)):
 *   offset  8    : uint8   eventType
 *   offset  9    : uint8   zero
 *   offset 10..11: uint16  rotation (LE, 0..359 or 0xFFFF)
 *   offset 12..15: uint32  pointerId (LE)
 *   offset 16..19: float32 x (LE, 0..1)
 *   offset 20..23: float32 y (LE, 0..1)
 *   offset 24..27: float32 pressureOrDistance (LE, 0..1)
 *   offset 28..31: float32 contactAreaMajor (LE, 0..1)
 *   offset 32..35: float32 contactAreaMinor (LE, 0..1)
 */
export function encodeTouchPacket({
  eventType,
  pointerId = 0,
  x = 0,
  y = 0,
  pressure = 0,
  contactAreaMajor = 0,
  contactAreaMinor = 0,
  rotation = LI_ROT_UNKNOWN,
}) {
  const { view, bytes } = createPacket(36, MAGIC.SS_TOUCH);
  view.setUint8(8, eventType & 0xff);
  view.setUint8(9, 0);
  view.setUint16(10, rotation & 0xffff, true);
  view.setUint32(12, pointerId >>> 0, true);
  view.setFloat32(16, clampUnitFloat(x), true);
  view.setFloat32(20, clampUnitFloat(y), true);
  view.setFloat32(24, clampUnitFloat(pressure), true);
  view.setFloat32(28, clampUnitFloat(contactAreaMajor), true);
  view.setFloat32(32, clampUnitFloat(contactAreaMinor), true);
  return bytes;
}

/**
 * Encode SS_PEN_PACKET (36 bytes, header.size = 32 BE).
 * Matches third-party/moonlight-common-c/src/Input.h (#pragma pack(1)):
 *   offset  8    : uint8   eventType
 *   offset  9    : uint8   toolType
 *   offset 10    : uint8   penButtons
 *   offset 11    : uint8   zero
 *   offset 12..15: float32 x (LE, 0..1)
 *   offset 16..19: float32 y (LE, 0..1)
 *   offset 20..23: float32 pressureOrDistance (LE, 0..1)
 *   offset 24..25: uint16  rotation (LE, 0..359 or 0xFFFF)
 *   offset 26    : uint8   tilt (0..90 or 0xFF)
 *   offset 27    : uint8   zero2
 *   offset 28..31: float32 contactAreaMajor (LE, 0..1)
 *   offset 32..35: float32 contactAreaMinor (LE, 0..1)
 */
export function encodePenPacket({
  eventType,
  toolType = PEN_TOOL_TYPE.PEN,
  penButtons = 0,
  x = 0,
  y = 0,
  pressure = 0,
  rotation = LI_ROT_UNKNOWN,
  tilt = LI_TILT_UNKNOWN,
  contactAreaMajor = 0,
  contactAreaMinor = 0,
}) {
  const { view, bytes } = createPacket(36, MAGIC.SS_PEN);
  view.setUint8(8, eventType & 0xff);
  view.setUint8(9, toolType & 0xff);
  view.setUint8(10, penButtons & 0xff);
  view.setUint8(11, 0);
  view.setFloat32(12, clampUnitFloat(x), true);
  view.setFloat32(16, clampUnitFloat(y), true);
  view.setFloat32(20, clampUnitFloat(pressure), true);
  view.setUint16(24, rotation & 0xffff, true);
  view.setUint8(26, tilt & 0xff);
  view.setUint8(27, 0);
  view.setFloat32(28, clampUnitFloat(contactAreaMajor), true);
  view.setFloat32(32, clampUnitFloat(contactAreaMinor), true);
  return bytes;
}

/**
 * Encode a single UTF8_TEXT_EVENT packet (8 + utf8Bytes.length bytes).
 * Caller must ensure utf8Bytes.length <= UTF8_TEXT_EVENT_MAX_COUNT (32).
 */
export function encodeUtf8TextPacket(utf8Bytes) {
  const src = utf8Bytes instanceof Uint8Array ? utf8Bytes : new Uint8Array(utf8Bytes);
  if (src.length === 0 || src.length > UTF8_TEXT_EVENT_MAX_COUNT) {
    throw new RangeError(
      `UTF8 text chunk length must be 1..${UTF8_TEXT_EVENT_MAX_COUNT}, got ${src.length}`
    );
  }
  const { bytes } = createPacket(8 + src.length, MAGIC.UTF8_TEXT);
  bytes.set(src, 8);
  return bytes;
}

/**
 * Split arbitrary Unicode text on codepoint boundaries into one or more valid
 * UTF8_TEXT_EVENT packets (each <= 32 UTF-8 bytes).
 */
export function encodeUtf8TextPackets(text) {
  if (!text) return [];
  const packets = [];
  let chunk = [];

  for (const ch of text) {
    const encoded = textEncoder.encode(ch);
    if (chunk.length + encoded.length > UTF8_TEXT_EVENT_MAX_COUNT) {
      packets.push(encodeUtf8TextPacket(Uint8Array.from(chunk)));
      chunk = [];
    }
    for (let i = 0; i < encoded.length; i++) {
      chunk.push(encoded[i]);
    }
  }
  if (chunk.length > 0) {
    packets.push(encodeUtf8TextPacket(Uint8Array.from(chunk)));
  }
  return packets;
}

/**
 * Encode SS_CONTROLLER_ARRIVAL_PACKET (16 bytes, header.size = 12 BE).
 */
export function encodeControllerArrivalPacket(
  controllerNumber,
  type = CONTROLLER_TYPE.XBOX,
  capabilities = CONTROLLER_CAP.ANALOG_TRIGGERS,
  supportedButtonFlags = 0xf7ff
) {
  const { view, bytes } = createPacket(16, MAGIC.SS_CONTROLLER_ARRIVAL);
  view.setUint8(8, controllerNumber & 0xff);
  view.setUint8(9, type & 0xff);
  view.setUint16(10, capabilities & 0xffff, true);
  view.setUint32(12, supportedButtonFlags >>> 0, true);
  return bytes;
}

/**
 * Encode NV_MULTI_CONTROLLER_PACKET (34 bytes, header.size = 30 BE).
 * All payload multi-byte fields are Little-Endian (InputStream.c:1115-1128).
 */
export function encodeMultiControllerPacket({
  controllerNumber = 0,
  activeGamepadMask = 1,
  buttonFlags = 0,
  leftTrigger = 0,
  rightTrigger = 0,
  leftStickX = 0,
  leftStickY = 0,
  rightStickX = 0,
  rightStickY = 0,
} = {}) {
  const { view, bytes } = createPacket(34, MAGIC.MULTI_CONTROLLER_GEN5);
  view.setInt16(8, MC_HEADER_B, true);
  view.setInt16(10, clampInt(controllerNumber, 0, 15), true);
  view.setInt16(12, activeGamepadMask & 0xffff, true);
  view.setInt16(14, MC_MID_B, true);
  view.setUint16(16, buttonFlags & 0xffff, true);
  view.setUint8(18, clampInt(leftTrigger, 0, 255));
  view.setUint8(19, clampInt(rightTrigger, 0, 255));
  view.setInt16(20, clampInt(leftStickX, -32768, 32767), true);
  view.setInt16(22, clampInt(leftStickY, -32768, 32767), true);
  view.setInt16(24, clampInt(rightStickX, -32768, 32767), true);
  view.setInt16(26, clampInt(rightStickY, -32768, 32767), true);
  view.setInt16(28, MC_TAIL_A, true);
  view.setUint16(30, (buttonFlags >>> 16) & 0xffff, true); // buttonFlags2
  view.setInt16(32, MC_TAIL_B, true);
  return bytes;
}

function axisToInt16(value, invert = false) {
  const v = Number(value) || 0;
  const clamped = Math.max(-1, Math.min(1, invert ? -v : v));
  return clamped < 0 ? Math.round(clamped * 32768) : Math.round(clamped * 32767);
}

/**
 * Convert a W3C standard Gamepad snapshot into Moonlight multi-controller fields.
 */
export function mapBrowserGamepadState(gamepad, controllerNumber, activeGamepadMask) {
  const buttons = gamepad.buttons || [];
  const axes = gamepad.axes || [];
  const pressed = (idx) => Boolean(buttons[idx] && (buttons[idx].pressed || buttons[idx].value > 0.5));
  const valueOf = (idx) => (buttons[idx] ? Number(buttons[idx].value) || 0 : 0);

  let buttonFlags = 0;
  if (pressed(0)) buttonFlags |= GAMEPAD_BUTTON.A;
  if (pressed(1)) buttonFlags |= GAMEPAD_BUTTON.B;
  if (pressed(2)) buttonFlags |= GAMEPAD_BUTTON.X;
  if (pressed(3)) buttonFlags |= GAMEPAD_BUTTON.Y;
  if (pressed(4)) buttonFlags |= GAMEPAD_BUTTON.LB;
  if (pressed(5)) buttonFlags |= GAMEPAD_BUTTON.RB;
  if (pressed(8)) buttonFlags |= GAMEPAD_BUTTON.BACK;
  if (pressed(9)) buttonFlags |= GAMEPAD_BUTTON.PLAY;
  if (pressed(10)) buttonFlags |= GAMEPAD_BUTTON.LS_CLK;
  if (pressed(11)) buttonFlags |= GAMEPAD_BUTTON.RS_CLK;
  if (pressed(12)) buttonFlags |= GAMEPAD_BUTTON.UP;
  if (pressed(13)) buttonFlags |= GAMEPAD_BUTTON.DOWN;
  if (pressed(14)) buttonFlags |= GAMEPAD_BUTTON.LEFT;
  if (pressed(15)) buttonFlags |= GAMEPAD_BUTTON.RIGHT;
  if (pressed(16)) buttonFlags |= GAMEPAD_BUTTON.SPECIAL;
  if (pressed(17)) buttonFlags |= GAMEPAD_BUTTON.TOUCHPAD;

  return {
    controllerNumber,
    activeGamepadMask,
    buttonFlags,
    leftTrigger: clampInt(valueOf(6) * 255, 0, 255),
    rightTrigger: clampInt(valueOf(7) * 255, 0, 255),
    leftStickX: axisToInt16(axes[0], false),
    leftStickY: axisToInt16(axes[1], true), // Web Y-down -> Moonlight Y-up
    rightStickX: axisToInt16(axes[2], false),
    rightStickY: axisToInt16(axes[3], true),
  };
}
