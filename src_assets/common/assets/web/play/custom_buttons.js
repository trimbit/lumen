/**
 * Custom on-screen button layout schema, macOS office presets, widget palette,
 * key catalog, localStorage persistence, and JSON import/export helpers.
 *
 * Inspired by VoidLink's On-Screen Controls (OSC) architecture, tailored for
 * remote macOS productivity (keyboard shortcuts, modifiers, mouse, scroll,
 * macro sequences, auto-tap, text snippets, and client actions).
 */

import { MODIFIER, MOUSE_BUTTON } from './moonlight_input.js';

export const CUSTOM_BUTTONS_STORAGE_KEY = 'lumen.play.customButtons.v1';
export const BUILTIN_PRESETS_VERSION = 5;
export const MAX_IMPORT_JSON_BYTES = 512 * 1024;
export const MAX_PROFILES_COUNT = 30;
export const MAX_BUTTONS_PER_PROFILE = 80;
export const PROFILE_DEVICE_OPTIONS = Object.freeze(['desktop', 'mobile']);
export const ORIENTATION_OPTIONS = Object.freeze(['portrait', 'landscape']);

const LEGACY_BUILTIN_BUTTON_IDS = Object.freeze({
  'macos-office': [
    'mo-cmd', 'mo-ctrl', 'mo-opt', 'mo-shift', 'mo-esc', 'mo-tab',
    'mo-kb', 'mo-undo', 'mo-spot', 'mo-copy', 'mo-paste',
    'mo-lmb', 'mo-rmb', 'mo-sw', 'mo-bs', 'mo-ret',
  ],
  'minimal-office': [
    'min-cmd', 'min-esc', 'min-sw', 'min-lmb', 'min-rmb', 'min-kb',
  ],
  'terminal-doc': [
    'td-ctrlc', 'td-esc', 'td-tab', 'td-up', 'td-left', 'td-down', 'td-right',
    'td-scrup', 'td-scrdn', 'td-save', 'td-find', 'td-kb', 'td-bs', 'td-ret',
  ],
});

export const MODIFIER_OPTIONS = Object.freeze([
  { vk: 0x5b, mask: MODIFIER.META, symbol: '⌘', name: 'Cmd / Win' },
  { vk: 0xa2, mask: MODIFIER.CTRL, symbol: '⌃', name: 'Ctrl' },
  { vk: 0xa4, mask: MODIFIER.ALT, symbol: '⌥', name: 'Option / Alt' },
  { vk: 0xa0, mask: MODIFIER.SHIFT, symbol: '⇧', name: 'Shift' },
]);

export const MOUSE_BUTTON_OPTIONS = Object.freeze([
  { value: MOUSE_BUTTON.LEFT, label: 'Left Click', shortLabel: 'L' },
  { value: MOUSE_BUTTON.RIGHT, label: 'Right Click', shortLabel: 'R' },
  { value: MOUSE_BUTTON.MIDDLE, label: 'Middle Click', shortLabel: 'M' },
  { value: MOUSE_BUTTON.X1, label: 'Back (X1)', shortLabel: 'X1' },
  { value: MOUSE_BUTTON.X2, label: 'Forward (X2)', shortLabel: 'X2' },
]);

export const SCROLL_DIRECTION_OPTIONS = Object.freeze([
  { value: 'up', label: 'Scroll Up', shortLabel: '↑滚轮' },
  { value: 'down', label: 'Scroll Down', shortLabel: '↓滚轮' },
  { value: 'left', label: 'Scroll Left', shortLabel: '←滚轮' },
  { value: 'right', label: 'Scroll Right', shortLabel: '→滚轮' },
]);

export const CLIENT_ACTION_OPTIONS = Object.freeze([
  { value: 'soft_keyboard', labelKey: 'play.custom_act_soft_keyboard', defaultLabel: '⌨' },
  { value: 'touch_mode', labelKey: 'play.custom_act_touch_mode', defaultLabel: '🖱/👆' },
  { value: 'clipboard_sync', labelKey: 'play.custom_act_clipboard', defaultLabel: '📋' },
  { value: 'reset_zoom', labelKey: 'play.custom_act_reset_zoom', defaultLabel: '1×' },
  { value: 'fullscreen', labelKey: 'play.custom_act_fullscreen', defaultLabel: '⛶' },
  { value: 'quick_settings', labelKey: 'play.custom_act_settings', defaultLabel: '⚙' },
  { value: 'pointer_lock', labelKey: 'play.custom_act_pointer_lock', defaultLabel: '◎' },
  { value: 'collapse_buttons', labelKey: 'play.custom_act_collapse', defaultLabel: '◧' },
]);

export const SHAPE_OPTIONS = Object.freeze(['rounded', 'pill', 'circle']);
export const TONE_OPTIONS = Object.freeze(['default', 'ghost', 'blue', 'green', 'amber', 'red']);
export const TRIGGER_OPTIONS = Object.freeze(['tap', 'hold', 'toggle', 'autotap', 'switcher']);

export const SYMBOL_QUICK_PICKS = Object.freeze([
  '⌘', '⌃', '⌥', '⇧', '⌫', '↵', '⇥', '⎋', '␣',
  '+', '-', '↑', '↓', '←', '→', '⌨', '🖱', '📋', '✂', '🔍', '⛶', '⚙',
]);

const DIGIT_SHIFT_SYMBOLS = Object.freeze([')', '!', '@', '#', '$', '%', '^', '&', '*', '(']);

export const KEY_GROUPS = Object.freeze([
  {
    group: 'Modifiers',
    keys: [
      { vk: 0x5b, label: '⌘ Cmd / Win (Left)', short: '⌘' },
      { vk: 0x5c, label: '⌘ Cmd / Win (Right)', short: '⌘R' },
      { vk: 0xa2, label: '⌃ Ctrl (Left)', short: '⌃' },
      { vk: 0xa3, label: '⌃ Ctrl (Right)', short: '⌃R' },
      { vk: 0xa4, label: '⌥ Option / Alt (Left)', short: '⌥' },
      { vk: 0xa5, label: '⌥ Option / Alt (Right)', short: '⌥R' },
      { vk: 0xa0, label: '⇧ Shift (Left)', short: '⇧' },
      { vk: 0xa1, label: '⇧ Shift (Right)', short: '⇧R' },
    ],
  },
  {
    group: 'Navigation & Editing',
    keys: [
      { vk: 0x1b, label: 'Esc', short: 'Esc' },
      { vk: 0x09, label: 'Tab', short: 'Tab' },
      { vk: 0x0d, label: 'Return / Enter', short: '↵' },
      { vk: 0x08, label: 'Backspace / Delete', short: '⌫' },
      { vk: 0x2e, label: 'Forward Delete (Del)', short: 'Del' },
      { vk: 0x20, label: 'Space', short: 'Space' },
      { vk: 0x26, label: 'Arrow Up', short: '↑' },
      { vk: 0x28, label: 'Arrow Down', short: '↓' },
      { vk: 0x25, label: 'Arrow Left', short: '←' },
      { vk: 0x27, label: 'Arrow Right', short: '→' },
      { vk: 0x24, label: 'Home', short: 'Home' },
      { vk: 0x23, label: 'End', short: 'End' },
      { vk: 0x21, label: 'Page Up', short: 'PgUp' },
      { vk: 0x22, label: 'Page Down', short: 'PgDn' },
      { vk: 0x14, label: 'Caps Lock', short: 'Caps' },
      { vk: 0x2d, label: 'Insert', short: 'Ins' },
      { vk: 0x2f, label: 'Help', short: 'Help' },
      { vk: 0x5d, label: 'Menu / Apps', short: 'Menu' },
      { vk: 0x2c, label: 'Print Screen (Win)', short: 'PrtSc' },
      { vk: 0x91, label: 'Scroll Lock (Win)', short: 'ScrLk' },
      { vk: 0x13, label: 'Pause / Break (Win)', short: 'Pause' },
    ],
  },
  {
    group: 'Letters (A-Z)',
    keys: Array.from({ length: 26 }, (_, i) => {
      const ch = String.fromCharCode(65 + i);
      return { vk: 0x41 + i, label: ch, short: ch };
    }),
  },
  {
    group: 'Digits (0-9)',
    keys: Array.from({ length: 10 }, (_, i) => ({
      vk: 0x30 + i,
      label: `${i} / ${DIGIT_SHIFT_SYMBOLS[i]}`,
      short: String(i),
    })),
  },
  {
    group: 'Symbols & Punctuation',
    keys: [
      { vk: 0xbd, label: '- / _ (Minus)', short: '-' },
      { vk: 0xbb, label: '= / + (Plus / Equal)', short: '=' },
      { vk: 0xdb, label: '[ / { (Bracket Left)', short: '[' },
      { vk: 0xdd, label: '] / } (Bracket Right)', short: ']' },
      { vk: 0xdc, label: '\\ / | (Backslash)', short: '\\' },
      { vk: 0xba, label: '; / : (Semicolon)', short: ';' },
      { vk: 0xde, label: '\' / " (Quote)', short: "'" },
      { vk: 0xbc, label: ', / < (Comma)', short: ',' },
      { vk: 0xbe, label: '. / > (Period)', short: '.' },
      { vk: 0xbf, label: '/ / ? (Slash)', short: '/' },
      { vk: 0xc0, label: '` / ~ (Backquote)', short: '`' },
      { vk: 0xe2, label: '§ / ± (ISO Section)', short: '§' },
    ],
  },
  {
    group: 'Numpad',
    keys: [
      ...Array.from({ length: 10 }, (_, i) => ({
        vk: 0x60 + i,
        label: `Numpad ${i}`,
        short: `Num${i}`,
      })),
      { vk: 0x6b, label: 'Numpad + (Add)', short: 'Num+' },
      { vk: 0x6d, label: 'Numpad - (Subtract)', short: 'Num-' },
      { vk: 0x6a, label: 'Numpad * (Multiply)', short: 'Num*' },
      { vk: 0x6f, label: 'Numpad / (Divide)', short: 'Num/' },
      { vk: 0x6e, label: 'Numpad . (Decimal)', short: 'Num.' },
      { vk: 0x0c, label: 'Numpad Clear', short: 'Clear' },
      { vk: 0x6c, label: 'Numpad , (Separator, Win)', short: 'Num,' },
      { vk: 0x90, label: 'Num Lock (Win)', short: 'NumLk' },
    ],
  },
  {
    group: 'Function (F1-F24)',
    keys: Array.from({ length: 24 }, (_, i) => ({
      vk: 0x70 + i,
      label: i >= 20 ? `F${i + 1} (Win)` : `F${i + 1}`,
      short: `F${i + 1}`,
    })),
  },
  {
    group: 'Media & Browser',
    keys: [
      { vk: 0xad, label: 'Volume Mute', short: '🔇' },
      { vk: 0xae, label: 'Volume Down', short: '🔉' },
      { vk: 0xaf, label: 'Volume Up', short: '🔊' },
      { vk: 0xb3, label: 'Play / Pause', short: '⏯' },
      { vk: 0xb0, label: 'Next Track', short: '⏭' },
      { vk: 0xb1, label: 'Previous Track', short: '⏮' },
      { vk: 0xb2, label: 'Media Stop (Win)', short: '⏹' },
      { vk: 0xa6, label: 'Browser Back (Win)', short: 'Br←' },
      { vk: 0xa7, label: 'Browser Forward (Win)', short: 'Br→' },
      { vk: 0xa8, label: 'Browser Refresh (Win)', short: 'Br↻' },
      { vk: 0xa9, label: 'Browser Stop (Win)', short: 'Br✕' },
      { vk: 0xaa, label: 'Browser Search (Win)', short: 'Br🔍' },
      { vk: 0xab, label: 'Browser Favorites (Win)', short: 'Br★' },
      { vk: 0xac, label: 'Browser Home (Win)', short: 'Br🏠' },
    ],
  },
  {
    group: 'IME / Language',
    keys: [
      { vk: 0x15, label: 'Kana / Lang1', short: 'Kana' },
      { vk: 0x19, label: 'Kanji / Hanja / Lang2 (Win)', short: 'Kanji' },
      { vk: 0x1c, label: 'IME Convert (Win)', short: 'Conv' },
      { vk: 0x1d, label: 'IME NonConvert (Win)', short: 'NoConv' },
    ],
  },
]);

/**
 * VoidLink-style Widget Palette for rapid 1-tap button creation in Edit Mode.
 */
export const WIDGET_PALETTE_GROUPS = Object.freeze([
  {
    id: 'macos',
    labelKey: 'play.custom_pal_macos',
    items: [
      { label: '⌘C', type: 'combo', modifiers: [0x5b], vk: 0x43, trigger: 'tap', width: 52, height: 38 },
      { label: '⌘V', type: 'combo', modifiers: [0x5b], vk: 0x56, trigger: 'tap', width: 52, height: 38 },
      { label: '⌘X', type: 'combo', modifiers: [0x5b], vk: 0x58, trigger: 'tap', width: 52, height: 38 },
      { label: '⌘Z', type: 'combo', modifiers: [0x5b], vk: 0x5a, trigger: 'tap', width: 52, height: 38 },
      { label: '⌘⇧Z', type: 'combo', modifiers: [0x5b, 0xa0], vk: 0x5a, trigger: 'tap', width: 58, height: 38 },
      { label: '⌘A', type: 'combo', modifiers: [0x5b], vk: 0x41, trigger: 'tap', width: 52, height: 38 },
      { label: '⌘S', type: 'combo', modifiers: [0x5b], vk: 0x53, trigger: 'tap', tone: 'green', width: 52, height: 38 },
      { label: '⌘F', type: 'combo', modifiers: [0x5b], vk: 0x46, trigger: 'tap', tone: 'blue', width: 52, height: 38 },
      { label: '⌘W', type: 'combo', modifiers: [0x5b], vk: 0x57, trigger: 'tap', tone: 'amber', width: 52, height: 38 },
      { label: '⌘T', type: 'combo', modifiers: [0x5b], vk: 0x54, trigger: 'tap', width: 52, height: 38 },
      { label: '⌘N', type: 'combo', modifiers: [0x5b], vk: 0x4e, trigger: 'tap', width: 52, height: 38 },
      { label: '⌘R', type: 'combo', modifiers: [0x5b], vk: 0x52, trigger: 'tap', width: 52, height: 38 },
      { label: '⌘+', type: 'combo', modifiers: [0x5b], vk: 0xbb, trigger: 'tap', width: 52, height: 38 },
      { label: '⌘-', type: 'combo', modifiers: [0x5b], vk: 0xbd, trigger: 'tap', width: 52, height: 38 },
      { label: '⌘0', type: 'combo', modifiers: [0x5b], vk: 0x30, trigger: 'tap', width: 52, height: 38 },
      { label: '⌘H', type: 'combo', modifiers: [0x5b], vk: 0x48, trigger: 'tap', width: 52, height: 38 },
      { label: '⌘Q', type: 'combo', modifiers: [0x5b], vk: 0x51, trigger: 'tap', tone: 'red', width: 52, height: 38 },
      { label: '⌘␣', type: 'combo', modifiers: [0x5b], vk: 0x20, trigger: 'tap', tone: 'green', width: 56, height: 38 },
      { label: '⌘Tab', type: 'combo', modifiers: [0x5b], vk: 0x09, trigger: 'switcher', tone: 'blue', width: 62, height: 38 },
      { label: '⌘⇧3', type: 'combo', modifiers: [0x5b, 0xa0], vk: 0x33, trigger: 'tap', width: 58, height: 38 },
      { label: '⌘⇧4', type: 'combo', modifiers: [0x5b, 0xa0], vk: 0x34, trigger: 'tap', width: 58, height: 38 },
      { label: '⌘⌥⎋', type: 'combo', modifiers: [0x5b, 0xa4], vk: 0x1b, trigger: 'tap', tone: 'red', width: 62, height: 38 },
      { label: '⌃↑', type: 'combo', modifiers: [0xa2], vk: 0x26, trigger: 'tap', width: 52, height: 38 },
      { label: '⌃↓', type: 'combo', modifiers: [0xa2], vk: 0x28, trigger: 'tap', width: 52, height: 38 },
      { label: '⌃←', type: 'combo', modifiers: [0xa2], vk: 0x25, trigger: 'tap', width: 52, height: 38 },
      { label: '⌃→', type: 'combo', modifiers: [0xa2], vk: 0x27, trigger: 'tap', width: 52, height: 38 },
      { label: '⌃C', type: 'combo', modifiers: [0xa2], vk: 0x43, trigger: 'tap', tone: 'red', width: 52, height: 38 },
    ],
  },
  {
    id: 'windows',
    labelKey: 'play.custom_pal_windows',
    items: [
      { label: 'Win', type: 'key', vk: 0x5b, trigger: 'toggle', tone: 'blue', width: 54, height: 40, fontSize: 13 },
      { label: 'Ctrl', type: 'key', vk: 0xa2, trigger: 'toggle', width: 54, height: 40, fontSize: 13 },
      { label: 'Alt', type: 'key', vk: 0xa4, trigger: 'toggle', width: 54, height: 40, fontSize: 13 },
      { label: 'Ctrl+C', type: 'combo', modifiers: [0xa2], vk: 0x43, trigger: 'tap', width: 62, height: 38, fontSize: 12 },
      { label: 'Ctrl+V', type: 'combo', modifiers: [0xa2], vk: 0x56, trigger: 'tap', width: 62, height: 38, fontSize: 12 },
      { label: 'Ctrl+X', type: 'combo', modifiers: [0xa2], vk: 0x58, trigger: 'tap', width: 62, height: 38, fontSize: 12 },
      { label: 'Ctrl+Z', type: 'combo', modifiers: [0xa2], vk: 0x5a, trigger: 'tap', width: 62, height: 38, fontSize: 12 },
      { label: 'Ctrl+⇧Z', type: 'combo', modifiers: [0xa2, 0xa0], vk: 0x5a, trigger: 'tap', width: 68, height: 38, fontSize: 12 },
      { label: 'Ctrl+S', type: 'combo', modifiers: [0xa2], vk: 0x53, trigger: 'tap', tone: 'green', width: 62, height: 38, fontSize: 12 },
      { label: 'Ctrl+F', type: 'combo', modifiers: [0xa2], vk: 0x46, trigger: 'tap', tone: 'blue', width: 62, height: 38, fontSize: 12 },
      { label: 'Ctrl+W', type: 'combo', modifiers: [0xa2], vk: 0x57, trigger: 'tap', tone: 'amber', width: 62, height: 38, fontSize: 12 },
      { label: 'Ctrl+T', type: 'combo', modifiers: [0xa2], vk: 0x54, trigger: 'tap', width: 62, height: 38, fontSize: 12 },
      { label: 'Ctrl+', type: 'combo', modifiers: [0xa2], vk: 0xbb, trigger: 'tap', width: 62, height: 38, fontSize: 12 },
      { label: 'Ctrl-', type: 'combo', modifiers: [0xa2], vk: 0xbd, trigger: 'tap', width: 62, height: 38, fontSize: 12 },
      { label: 'Ctrl+0', type: 'combo', modifiers: [0xa2], vk: 0x30, trigger: 'tap', width: 62, height: 38, fontSize: 12 },
      { label: 'Alt+Tab', type: 'combo', modifiers: [0xa4], vk: 0x09, trigger: 'switcher', tone: 'blue', width: 68, height: 38, fontSize: 12 },
      { label: 'Alt+F4', type: 'combo', modifiers: [0xa4], vk: 0x73, trigger: 'tap', tone: 'red', width: 64, height: 38, fontSize: 12 },
      { label: 'Win+D', type: 'combo', modifiers: [0x5b], vk: 0x44, trigger: 'tap', tone: 'green', width: 62, height: 38, fontSize: 12 },
      { label: 'Win+Tab', type: 'combo', modifiers: [0x5b], vk: 0x09, trigger: 'tap', tone: 'blue', width: 68, height: 38, fontSize: 12 },
      { label: 'Win+E', type: 'combo', modifiers: [0x5b], vk: 0x45, trigger: 'tap', width: 62, height: 38, fontSize: 12 },
      { label: 'Win+V', type: 'combo', modifiers: [0x5b], vk: 0x56, trigger: 'tap', width: 62, height: 38, fontSize: 12 },
      { label: 'Win+⇧S', type: 'combo', modifiers: [0x5b, 0xa0], vk: 0x53, trigger: 'tap', width: 68, height: 38, fontSize: 12 },
      { label: 'TaskMgr', type: 'combo', modifiers: [0xa2, 0xa0], vk: 0x1b, trigger: 'tap', tone: 'red', width: 70, height: 38, fontSize: 11 },
    ],
  },
  {
    id: 'modifiers',
    labelKey: 'play.custom_pal_modifiers',
    items: [
      { label: '⌘', type: 'key', vk: 0x5b, trigger: 'toggle', tone: 'blue', width: 52, height: 42, fontSize: 15 },
      { label: '⌃', type: 'key', vk: 0xa2, trigger: 'toggle', width: 52, height: 40, fontSize: 14 },
      { label: '⌥', type: 'key', vk: 0xa4, trigger: 'toggle', width: 52, height: 40, fontSize: 14 },
      { label: '⇧', type: 'key', vk: 0xa0, trigger: 'toggle', width: 52, height: 40, fontSize: 14 },
    ],
  },
  {
    id: 'navigation',
    labelKey: 'play.custom_pal_nav',
    items: [
      { label: 'Esc', type: 'key', vk: 0x1b, trigger: 'tap', width: 50, height: 38 },
      { label: 'Tab', type: 'key', vk: 0x09, trigger: 'tap', width: 50, height: 38 },
      { label: '⌫', type: 'key', vk: 0x08, trigger: 'hold', width: 52, height: 38, fontSize: 14 },
      { label: 'Del', type: 'key', vk: 0x2e, trigger: 'hold', width: 50, height: 38 },
      { label: '↵', type: 'key', vk: 0x0d, trigger: 'tap', tone: 'amber', width: 52, height: 38, fontSize: 14 },
      { label: 'Space', type: 'key', vk: 0x20, trigger: 'tap', width: 76, height: 38 },
      { label: '↑', type: 'key', vk: 0x26, trigger: 'hold', width: 46, height: 42, fontSize: 15 },
      { label: '↓', type: 'key', vk: 0x28, trigger: 'hold', width: 46, height: 42, fontSize: 15 },
      { label: '←', type: 'key', vk: 0x25, trigger: 'hold', width: 46, height: 42, fontSize: 15 },
      { label: '→', type: 'key', vk: 0x27, trigger: 'hold', width: 46, height: 42, fontSize: 15 },
      { label: 'PgUp', type: 'key', vk: 0x21, trigger: 'tap', width: 54, height: 38 },
      { label: 'PgDn', type: 'key', vk: 0x22, trigger: 'tap', width: 54, height: 38 },
      { label: 'Home', type: 'key', vk: 0x24, trigger: 'tap', width: 54, height: 38 },
      { label: 'End', type: 'key', vk: 0x23, trigger: 'tap', width: 54, height: 38 },
    ],
  },
  {
    id: 'mouse',
    labelKey: 'play.custom_pal_mouse',
    items: [
      { label: 'L', type: 'mouse', mouseButton: MOUSE_BUTTON.LEFT, trigger: 'hold', tone: 'blue', width: 54, height: 42, fontSize: 14 },
      { label: 'L锁', type: 'mouse', mouseButton: MOUSE_BUTTON.LEFT, trigger: 'toggle', tone: 'blue', width: 54, height: 42, fontSize: 12 },
      { label: 'R', type: 'mouse', mouseButton: MOUSE_BUTTON.RIGHT, trigger: 'tap', width: 52, height: 42, fontSize: 14 },
      { label: 'M', type: 'mouse', mouseButton: MOUSE_BUTTON.MIDDLE, trigger: 'tap', width: 48, height: 40, fontSize: 13 },
      { label: 'X1', type: 'mouse', mouseButton: MOUSE_BUTTON.X1, trigger: 'tap', width: 48, height: 38 },
      { label: 'X2', type: 'mouse', mouseButton: MOUSE_BUTTON.X2, trigger: 'tap', width: 48, height: 38 },
      { label: '↑滚轮', type: 'scroll', scrollDir: 'up', scrollStep: 4, trigger: 'hold', width: 58, height: 38, fontSize: 11 },
      { label: '↓滚轮', type: 'scroll', scrollDir: 'down', scrollStep: 4, trigger: 'hold', width: 58, height: 38, fontSize: 11 },
      { label: '←滚轮', type: 'scroll', scrollDir: 'left', scrollStep: 3, trigger: 'hold', width: 58, height: 38, fontSize: 11 },
      { label: '→滚轮', type: 'scroll', scrollDir: 'right', scrollStep: 3, trigger: 'hold', width: 58, height: 38, fontSize: 11 },
    ],
  },
  {
    id: 'advanced',
    labelKey: 'play.custom_pal_advanced',
    items: [
      { label: '⌨', type: 'action', action: 'soft_keyboard', trigger: 'tap', shape: 'pill', width: 48, height: 38, fontSize: 15 },
      { label: '🖱/👆', type: 'action', action: 'touch_mode', trigger: 'tap', shape: 'pill', width: 56, height: 38, fontSize: 12 },
      { label: '📋', type: 'action', action: 'clipboard_sync', trigger: 'tap', shape: 'pill', width: 46, height: 38, fontSize: 14 },
      { label: '1×', type: 'action', action: 'reset_zoom', trigger: 'tap', shape: 'pill', width: 46, height: 38, fontSize: 12 },
      { label: '⛶', type: 'action', action: 'fullscreen', trigger: 'tap', shape: 'pill', width: 46, height: 38, fontSize: 14 },
      { label: '◧', type: 'action', action: 'collapse_buttons', trigger: 'tap', shape: 'pill', width: 46, height: 38, fontSize: 14 },
      {
        label: '全选复制',
        type: 'macro',
        trigger: 'tap',
        tone: 'green',
        width: 72,
        height: 38,
        fontSize: 11,
        macroSteps: [
          { kind: 'combo', modifiers: [0x5b], vk: 0x41 },
          { kind: 'delay', delayMs: 60 },
          { kind: 'combo', modifiers: [0x5b], vk: 0x43 },
        ],
      },
      { label: '文本', type: 'text', text: '', trigger: 'tap', width: 64, height: 38, fontSize: 12 },
    ],
  },
]);

const VK_SHORT_MAP = (() => {
  const m = new Map();
  for (const g of KEY_GROUPS) {
    for (const k of g.keys) {
      if (!m.has(k.vk)) m.set(k.vk, k.short);
    }
  }
  return m;
})();

export function vkToShortLabel(vk) {
  return VK_SHORT_MAP.get(Number(vk)) || (vk ? `0x${Number(vk).toString(16).toUpperCase()}` : '?');
}

export function modifiersToMask(modVks = []) {
  let mask = 0;
  for (const vk of modVks) {
    if (vk === 0x5b || vk === 0x5c) mask |= MODIFIER.META;
    else if (vk === 0xa2 || vk === 0xa3) mask |= MODIFIER.CTRL;
    else if (vk === 0xa4 || vk === 0xa5) mask |= MODIFIER.ALT;
    else if (vk === 0xa0 || vk === 0xa1) mask |= MODIFIER.SHIFT;
  }
  return mask;
}

export function formatComboLabel(modVks = [], vk = 0) {
  const modPart = MODIFIER_OPTIONS.filter((m) => modVks.includes(m.vk))
    .map((m) => m.symbol)
    .join('');
  const keyPart = vk ? vkToShortLabel(vk) : '';
  return `${modPart}${keyPart}` || 'Key';
}

export function createButtonId() {
  return `btn_${Date.now().toString(36)}_${Math.random().toString(36).slice(2, 7)}`;
}

export function createProfileId() {
  return `prof_${Date.now().toString(36)}_${Math.random().toString(36).slice(2, 7)}`;
}

function clamp(v, min, max, fallback) {
  const n = Number(v);
  if (!Number.isFinite(n)) return fallback;
  return Math.max(min, Math.min(max, n));
}

function isPlainObject(val) {
  return Boolean(val) && typeof val === 'object' && !Array.isArray(val);
}

function sanitizeButtonLayoutEntry(raw, fallback) {
  if (!isPlainObject(raw)) return null;
  const hasAny =
    raw.xPct !== undefined ||
    raw.yPct !== undefined ||
    raw.width !== undefined ||
    raw.height !== undefined;
  if (!hasAny) return null;
  return {
    xPct: Math.round(clamp(raw.xPct, 2, 98, fallback.xPct) * 10) / 10,
    yPct: Math.round(clamp(raw.yPct, 6, 96, fallback.yPct) * 10) / 10,
    width: Math.round(clamp(raw.width, 32, 180, fallback.width)),
    height: Math.round(clamp(raw.height, 28, 120, fallback.height)),
  };
}

function sanitizeFabPosEntry(raw, fallback = { xPct: 95, yPct: 32 }) {
  if (!isPlainObject(raw)) return null;
  if (raw.xPct === undefined && raw.yPct === undefined) return null;
  return {
    xPct: Math.round(clamp(raw.xPct, 3, 97, fallback.xPct) * 10) / 10,
    yPct: Math.round(clamp(raw.yPct, 8, 94, fallback.yPct) * 10) / 10,
  };
}

function sanitizeFabPosByOrientation(raw, fallbackLandscape = { xPct: 95, yPct: 32 }, fallbackPortrait = null) {
  const result = {};
  if (isPlainObject(raw)) {
    const portrait = sanitizeFabPosEntry(raw.portrait, fallbackPortrait || fallbackLandscape);
    const landscape = sanitizeFabPosEntry(raw.landscape, fallbackLandscape);
    if (portrait) result.portrait = portrait;
    if (landscape) result.landscape = landscape;
  }
  if (!result.landscape && fallbackLandscape) {
    result.landscape = {
      xPct: Math.round(clamp(fallbackLandscape.xPct, 3, 97, 95) * 10) / 10,
      yPct: Math.round(clamp(fallbackLandscape.yPct, 8, 94, 32) * 10) / 10,
    };
  }
  if (!result.portrait && fallbackPortrait) {
    result.portrait = {
      xPct: Math.round(clamp(fallbackPortrait.xPct, 3, 97, 93) * 10) / 10,
      yPct: Math.round(clamp(fallbackPortrait.yPct, 8, 94, 26) * 10) / 10,
    };
  }
  return result;
}

export function sanitizeMacroStep(raw = {}) {
  const src = isPlainObject(raw) ? raw : {};
  const validKinds = ['key', 'combo', 'text', 'delay'];
  const kind = validKinds.includes(src.kind) ? src.kind : 'combo';
  const modifiers = Array.isArray(src.modifiers)
    ? Array.from(
        new Set(
          src.modifiers
            .map((m) => Math.round(Number(m)))
            .filter((m) => MODIFIER_OPTIONS.some((o) => o.vk === m))
        )
      )
    : [];
  return {
    kind,
    vk: Math.round(clamp(src.vk, 0, 0xff, kind === 'key' ? 0x0d : 0x43)),
    modifiers,
    text: typeof src.text === 'string' ? src.text.slice(0, 128) : '',
    delayMs: Math.round(clamp(src.delayMs, 10, 3000, 80)),
  };
}

export function sanitizeButton(raw = {}) {
  const src = isPlainObject(raw) ? raw : {};
  const validTypes = ['key', 'combo', 'mouse', 'scroll', 'text', 'macro', 'action'];
  const type = validTypes.includes(src.type) ? src.type : 'key';
  let trigger = TRIGGER_OPTIONS.includes(src.trigger)
    ? src.trigger
    : 'tap';
  if (trigger === 'switcher' && type !== 'combo') {
    trigger = 'tap';
  }
  const shape = SHAPE_OPTIONS.includes(src.shape) ? src.shape : 'rounded';
  const tone = TONE_OPTIONS.includes(src.tone) ? src.tone : 'default';

  const modifiers = Array.isArray(src.modifiers)
    ? Array.from(
        new Set(
          src.modifiers
            .map((m) => Math.round(Number(m)))
            .filter((m) => MODIFIER_OPTIONS.some((o) => o.vk === m))
        )
      )
    : [];

  const vk = Math.round(clamp(src.vk, 0, 0xff, type === 'key' ? 0x1b : 0));
  const mouseButton = Math.round(clamp(src.mouseButton, 1, 5, MOUSE_BUTTON.LEFT));
  const scrollDir = ['up', 'down', 'left', 'right'].includes(src.scrollDir) ? src.scrollDir : 'down';
  const scrollStep = Math.round(clamp(src.scrollStep, 1, 12, 3));
  const text = typeof src.text === 'string' ? src.text.slice(0, 256) : '';
  const action = CLIENT_ACTION_OPTIONS.some((a) => a.value === src.action)
    ? src.action
    : 'soft_keyboard';
  const macroSteps = Array.isArray(src.macroSteps)
    ? src.macroSteps.filter(isPlainObject).slice(0, 16).map(sanitizeMacroStep)
    : [];
  const autoTapMs = Math.round(clamp(src.autoTapMs, 40, 1500, 120));

  const label =
    typeof src.label === 'string' && src.label.trim().length > 0
      ? src.label.trim().slice(0, 24)
      : type === 'combo'
        ? formatComboLabel(modifiers, vk)
        : type === 'key'
          ? vkToShortLabel(vk)
          : type === 'mouse'
            ? MOUSE_BUTTON_OPTIONS.find((m) => m.value === mouseButton)?.shortLabel || 'L'
            : type === 'scroll'
              ? SCROLL_DIRECTION_OPTIONS.find((s) => s.value === scrollDir)?.shortLabel || '↓'
              : type === 'macro'
                ? 'Macro'
                : type === 'text'
                  ? 'Txt'
                  : CLIENT_ACTION_OPTIONS.find((a) => a.value === action)?.defaultLabel || 'Act';

  const borderRadius =
    src.borderRadius === null || src.borderRadius === undefined || src.borderRadius === ''
      ? null
      : Math.round(clamp(src.borderRadius, 0, 50, 10));

  const fallbackGeom = isPlainObject(src.layouts?.landscape)
    ? src.layouts.landscape
    : isPlainObject(src.layouts?.portrait)
      ? src.layouts.portrait
      : {};
  const xPct = Math.round(clamp(src.xPct, 2, 98, clamp(fallbackGeom.xPct, 2, 98, 50)) * 10) / 10;
  const yPct = Math.round(clamp(src.yPct, 6, 96, clamp(fallbackGeom.yPct, 6, 96, 50)) * 10) / 10;
  const width = Math.round(clamp(src.width, 32, 180, clamp(fallbackGeom.width, 32, 180, 54)));
  const height = Math.round(clamp(src.height, 28, 120, clamp(fallbackGeom.height, 28, 120, 42)));
  const baseGeom = { xPct, yPct, width, height };

  let layouts = null;
  if (isPlainObject(src.layouts)) {
    const cleanLayouts = {};
    for (const orient of ORIENTATION_OPTIONS) {
      const entry = sanitizeButtonLayoutEntry(src.layouts[orient], baseGeom);
      if (entry) cleanLayouts[orient] = entry;
    }
    if (Object.keys(cleanLayouts).length > 0) {
      layouts = cleanLayouts;
    }
  }

  const sanitized = {
    id: typeof src.id === 'string' && src.id.trim() ? src.id.trim() : createButtonId(),
    label,
    type,
    trigger,
    vk,
    modifiers,
    mouseButton,
    scrollDir,
    scrollStep,
    text,
    macroSteps,
    autoTapMs,
    action,
    xPct,
    yPct,
    width,
    height,
    shape,
    borderRadius,
    borderWidth: Math.round(clamp(src.borderWidth, 0, 3, 1)),
    tone,
    opacity:
      src.opacity === null || src.opacity === undefined || src.opacity === ''
        ? null
        : Math.round(clamp(src.opacity, 0.2, 1.0, 0.85) * 100) / 100,
    fontSize: Math.round(clamp(src.fontSize, 10, 22, 13)),
    locked: Boolean(src.locked),
  };
  if (layouts) {
    sanitized.layouts = layouts;
  }
  return sanitized;
}

export function createBuiltinProfiles() {
  return [
    {
      id: 'desktop-shortcuts',
      name: '桌面 · 防拦截快捷键',
      device: 'desktop',
      builtin: true,
      buttons: [
        // Right-edge compact rail (below default FAB at yPct=32, clear of top HUD & bottom Dock):
        // focuses strictly on macOS system/browser-intercepted shortcuts that physical keyboards lose in web tabs.
        { id: 'ds-sw', label: '⌘Tab', type: 'combo', modifiers: [0x5b], vk: 0x09, trigger: 'switcher', xPct: 95.5, yPct: 43, width: 58, height: 34, shape: 'rounded', tone: 'blue', fontSize: 12, locked: true },
        { id: 'ds-spot', label: '⌘␣', type: 'combo', modifiers: [0x5b], vk: 0x20, trigger: 'tap', xPct: 95.5, yPct: 49.5, width: 58, height: 34, shape: 'rounded', tone: 'green', fontSize: 12, locked: true },
        { id: 'ds-mc', label: '⌃↑', type: 'combo', modifiers: [0xa2], vk: 0x26, trigger: 'tap', xPct: 95.5, yPct: 56, width: 58, height: 34, shape: 'rounded', tone: 'default', fontSize: 12, locked: true },
        { id: 'ds-sp-l', label: '⌃←', type: 'combo', modifiers: [0xa2], vk: 0x25, trigger: 'tap', xPct: 95.5, yPct: 62.5, width: 58, height: 34, shape: 'rounded', tone: 'default', fontSize: 12, locked: true },
        { id: 'ds-sp-r', label: '⌃→', type: 'combo', modifiers: [0xa2], vk: 0x27, trigger: 'tap', xPct: 95.5, yPct: 69, width: 58, height: 34, shape: 'rounded', tone: 'default', fontSize: 12, locked: true },
        { id: 'ds-close', label: '⌘W', type: 'combo', modifiers: [0x5b], vk: 0x57, trigger: 'tap', xPct: 95.5, yPct: 75.5, width: 58, height: 34, shape: 'rounded', tone: 'amber', fontSize: 12, locked: true },
        { id: 'ds-quit', label: '⌘Q', type: 'combo', modifiers: [0x5b], vk: 0x51, trigger: 'tap', xPct: 95.5, yPct: 82, width: 58, height: 34, shape: 'rounded', tone: 'red', fontSize: 12, locked: true },
        { id: 'ds-shot', label: '⌘⇧4', type: 'combo', modifiers: [0x5b, 0xa0], vk: 0x34, trigger: 'tap', xPct: 95.5, yPct: 88.5, width: 58, height: 34, shape: 'rounded', tone: 'default', fontSize: 12, locked: true },
      ].map(sanitizeButton),
    },
    {
      id: 'desktop-minimal',
      name: '桌面 · 极简角标',
      device: 'desktop',
      builtin: true,
      buttons: [
        // Ultra-low-profile ghost corner badges for desktop users who mostly rely on physical keyboard pass-through.
        { id: 'dm-sw', label: '⌘Tab', type: 'combo', modifiers: [0x5b], vk: 0x09, trigger: 'switcher', xPct: 95.5, yPct: 62, width: 58, height: 34, shape: 'pill', tone: 'blue', fontSize: 12, locked: true },
        { id: 'dm-spot', label: '⌘␣', type: 'combo', modifiers: [0x5b], vk: 0x20, trigger: 'tap', xPct: 95.5, yPct: 69, width: 58, height: 34, shape: 'pill', tone: 'green', fontSize: 12, locked: true },
        { id: 'dm-mc', label: '⌃↑', type: 'combo', modifiers: [0xa2], vk: 0x26, trigger: 'tap', xPct: 95.5, yPct: 76, width: 58, height: 34, shape: 'pill', tone: 'ghost', fontSize: 12, locked: true },
        { id: 'dm-close', label: '⌘W', type: 'combo', modifiers: [0x5b], vk: 0x57, trigger: 'tap', xPct: 95.5, yPct: 83, width: 58, height: 34, shape: 'pill', tone: 'ghost', fontSize: 12, locked: true },
        { id: 'dm-clip', label: '📋', type: 'action', action: 'clipboard_sync', trigger: 'tap', xPct: 95.5, yPct: 90, width: 58, height: 34, shape: 'pill', tone: 'ghost', fontSize: 14, locked: true },
      ].map(sanitizeButton),
    },
    {
      id: 'mobile-onehand',
      name: '移动 · 极简单手',
      device: 'mobile',
      builtin: true,
      buttons: [
        // Explicit dual-orientation phone-safe layout: ergonomic one-hand thumb deck in portrait & wide reach in landscape.
        {
          id: 'm1-cmd', label: '⌘', type: 'key', vk: 0x5b, trigger: 'toggle',
          xPct: 9, yPct: 76, width: 50, height: 42, shape: 'circle', tone: 'blue', fontSize: 16, locked: true,
          layouts: {
            landscape: { xPct: 9, yPct: 76, width: 50, height: 42 },
            portrait: { xPct: 12, yPct: 79, width: 52, height: 44 },
          },
        },
        {
          id: 'm1-esc', label: 'Esc', type: 'key', vk: 0x1b, trigger: 'tap',
          xPct: 9, yPct: 89, width: 50, height: 38, shape: 'pill', tone: 'default', fontSize: 12, locked: true,
          layouts: {
            landscape: { xPct: 9, yPct: 89, width: 50, height: 38 },
            portrait: { xPct: 12, yPct: 90, width: 52, height: 40 },
          },
        },
        {
          id: 'm1-kb', label: '⌨', type: 'action', action: 'soft_keyboard', trigger: 'tap',
          xPct: 91, yPct: 50, width: 48, height: 38, shape: 'pill', tone: 'green', fontSize: 15, locked: false,
          layouts: {
            landscape: { xPct: 91, yPct: 50, width: 48, height: 38 },
            portrait: { xPct: 88, yPct: 68, width: 50, height: 40 },
          },
        },
        {
          id: 'm1-touch', label: '🖱/👆', type: 'action', action: 'touch_mode', trigger: 'tap',
          xPct: 91, yPct: 63, width: 54, height: 36, shape: 'pill', tone: 'default', fontSize: 12, locked: true,
          layouts: {
            landscape: { xPct: 91, yPct: 63, width: 54, height: 36 },
            portrait: { xPct: 68, yPct: 68, width: 56, height: 38 },
          },
        },
        {
          id: 'm1-lmb', label: 'L', type: 'mouse', mouseButton: MOUSE_BUTTON.LEFT, trigger: 'hold',
          xPct: 75, yPct: 76, width: 50, height: 42, shape: 'circle', tone: 'blue', fontSize: 14, locked: true,
          layouts: {
            landscape: { xPct: 75, yPct: 76, width: 50, height: 42 },
            portrait: { xPct: 68, yPct: 79, width: 52, height: 44 },
          },
        },
        {
          id: 'm1-rmb', label: 'R', type: 'mouse', mouseButton: MOUSE_BUTTON.RIGHT, trigger: 'tap',
          xPct: 91, yPct: 76, width: 50, height: 42, shape: 'circle', tone: 'default', fontSize: 14, locked: true,
          layouts: {
            landscape: { xPct: 91, yPct: 76, width: 50, height: 42 },
            portrait: { xPct: 88, yPct: 79, width: 52, height: 44 },
          },
        },
        {
          id: 'm1-bs', label: '⌫', type: 'key', vk: 0x08, trigger: 'hold',
          xPct: 75, yPct: 89, width: 50, height: 38, shape: 'rounded', tone: 'default', fontSize: 14, locked: true,
          layouts: {
            landscape: { xPct: 75, yPct: 89, width: 50, height: 38 },
            portrait: { xPct: 68, yPct: 90, width: 52, height: 40 },
          },
        },
        {
          id: 'm1-ret', label: '↵', type: 'key', vk: 0x0d, trigger: 'tap',
          xPct: 91, yPct: 89, width: 50, height: 38, shape: 'rounded', tone: 'amber', fontSize: 14, locked: true,
          layouts: {
            landscape: { xPct: 91, yPct: 89, width: 50, height: 38 },
            portrait: { xPct: 88, yPct: 90, width: 52, height: 40 },
          },
        },
      ].map(sanitizeButton),
    },
    {
      id: 'mobile-office',
      name: '移动 · 办公全键',
      device: 'mobile',
      builtin: true,
      buttons: [
        // Two-thumb landscape phone / tablet layout + 4x4 bottom deck portrait layout (zero overlap on 360x640..1024x768).
        {
          id: 'mo-cmd', label: '⌘', type: 'key', vk: 0x5b, trigger: 'toggle',
          xPct: 7.5, yPct: 48, width: 50, height: 38, shape: 'rounded', tone: 'blue', fontSize: 15, locked: true,
          layouts: {
            landscape: { xPct: 7.5, yPct: 48, width: 50, height: 38 },
            portrait: { xPct: 13, yPct: 72, width: 54, height: 38 },
          },
        },
        {
          id: 'mo-ctrl', label: '⌃', type: 'key', vk: 0xa2, trigger: 'toggle',
          xPct: 7.5, yPct: 61, width: 50, height: 36, shape: 'rounded', tone: 'default', fontSize: 14, locked: true,
          layouts: {
            landscape: { xPct: 7.5, yPct: 61, width: 50, height: 36 },
            portrait: { xPct: 37.5, yPct: 72, width: 54, height: 38 },
          },
        },
        {
          id: 'mo-opt', label: '⌥', type: 'key', vk: 0xa4, trigger: 'toggle',
          xPct: 7.5, yPct: 74, width: 50, height: 36, shape: 'rounded', tone: 'default', fontSize: 14, locked: true,
          layouts: {
            landscape: { xPct: 7.5, yPct: 74, width: 50, height: 36 },
            portrait: { xPct: 62.5, yPct: 72, width: 54, height: 38 },
          },
        },
        {
          id: 'mo-shift', label: '⇧', type: 'key', vk: 0xa0, trigger: 'toggle',
          xPct: 7.5, yPct: 88, width: 50, height: 36, shape: 'rounded', tone: 'default', fontSize: 14, locked: true,
          layouts: {
            landscape: { xPct: 7.5, yPct: 88, width: 50, height: 36 },
            portrait: { xPct: 87, yPct: 72, width: 54, height: 38 },
          },
        },
        {
          id: 'mo-esc', label: 'Esc', type: 'key', vk: 0x1b, trigger: 'tap',
          xPct: 16.5, yPct: 74, width: 50, height: 36, shape: 'rounded', tone: 'default', fontSize: 12, locked: true,
          layouts: {
            landscape: { xPct: 16.5, yPct: 74, width: 50, height: 36 },
            portrait: { xPct: 13, yPct: 81, width: 54, height: 38 },
          },
        },
        {
          id: 'mo-tab', label: 'Tab', type: 'key', vk: 0x09, trigger: 'tap',
          xPct: 16.5, yPct: 88, width: 50, height: 36, shape: 'rounded', tone: 'default', fontSize: 12, locked: true,
          layouts: {
            landscape: { xPct: 16.5, yPct: 88, width: 50, height: 36 },
            portrait: { xPct: 13, yPct: 90, width: 54, height: 38 },
          },
        },
        {
          id: 'mo-spot', label: '⌘␣', type: 'combo', modifiers: [0x5b], vk: 0x20, trigger: 'tap',
          xPct: 83.5, yPct: 48, width: 50, height: 36, shape: 'rounded', tone: 'green', fontSize: 12, locked: true,
          layouts: {
            landscape: { xPct: 83.5, yPct: 48, width: 50, height: 36 },
            portrait: { xPct: 13, yPct: 63, width: 54, height: 38 },
          },
        },
        {
          id: 'mo-kb', label: '⌨', type: 'action', action: 'soft_keyboard', trigger: 'tap',
          xPct: 92.5, yPct: 48, width: 48, height: 36, shape: 'pill', tone: 'default', fontSize: 15, locked: false,
          layouts: {
            landscape: { xPct: 92.5, yPct: 48, width: 48, height: 36 },
            portrait: { xPct: 87, yPct: 63, width: 52, height: 38 },
          },
        },
        {
          id: 'mo-copy', label: '⌘C', type: 'combo', modifiers: [0x5b], vk: 0x43, trigger: 'tap',
          xPct: 83.5, yPct: 61, width: 50, height: 36, shape: 'rounded', tone: 'default', fontSize: 12, locked: true,
          layouts: {
            landscape: { xPct: 83.5, yPct: 61, width: 50, height: 36 },
            portrait: { xPct: 37.5, yPct: 63, width: 54, height: 38 },
          },
        },
        {
          id: 'mo-paste', label: '⌘V', type: 'combo', modifiers: [0x5b], vk: 0x56, trigger: 'tap',
          xPct: 92.5, yPct: 61, width: 50, height: 36, shape: 'rounded', tone: 'default', fontSize: 12, locked: true,
          layouts: {
            landscape: { xPct: 92.5, yPct: 61, width: 50, height: 36 },
            portrait: { xPct: 62.5, yPct: 63, width: 54, height: 38 },
          },
        },
        {
          id: 'mo-undo', label: '⌘Z', type: 'combo', modifiers: [0x5b], vk: 0x5a, trigger: 'tap',
          xPct: 74.5, yPct: 74, width: 50, height: 36, shape: 'rounded', tone: 'default', fontSize: 12, locked: true,
          layouts: {
            landscape: { xPct: 74.5, yPct: 74, width: 50, height: 36 },
            portrait: { xPct: 37.5, yPct: 81, width: 54, height: 38 },
          },
        },
        {
          id: 'mo-lmb', label: 'L', type: 'mouse', mouseButton: MOUSE_BUTTON.LEFT, trigger: 'hold',
          xPct: 83.5, yPct: 74, width: 50, height: 40, shape: 'rounded', tone: 'blue', fontSize: 14, locked: true,
          layouts: {
            landscape: { xPct: 83.5, yPct: 74, width: 50, height: 40 },
            portrait: { xPct: 62.5, yPct: 81, width: 54, height: 40 },
          },
        },
        {
          id: 'mo-rmb', label: 'R', type: 'mouse', mouseButton: MOUSE_BUTTON.RIGHT, trigger: 'tap',
          xPct: 92.5, yPct: 74, width: 50, height: 40, shape: 'rounded', tone: 'default', fontSize: 14, locked: true,
          layouts: {
            landscape: { xPct: 92.5, yPct: 74, width: 50, height: 40 },
            portrait: { xPct: 87, yPct: 81, width: 54, height: 40 },
          },
        },
        {
          id: 'mo-sw', label: '⌘Tab', type: 'combo', modifiers: [0x5b], vk: 0x09, trigger: 'switcher',
          xPct: 74.5, yPct: 88, width: 56, height: 38, shape: 'rounded', tone: 'default', fontSize: 12, locked: true,
          layouts: {
            landscape: { xPct: 74.5, yPct: 88, width: 56, height: 38 },
            portrait: { xPct: 37.5, yPct: 90, width: 58, height: 38 },
          },
        },
        {
          id: 'mo-bs', label: '⌫', type: 'key', vk: 0x08, trigger: 'hold',
          xPct: 83.5, yPct: 88, width: 50, height: 38, shape: 'rounded', tone: 'default', fontSize: 14, locked: true,
          layouts: {
            landscape: { xPct: 83.5, yPct: 88, width: 50, height: 38 },
            portrait: { xPct: 62.5, yPct: 90, width: 54, height: 38 },
          },
        },
        {
          id: 'mo-ret', label: '↵', type: 'key', vk: 0x0d, trigger: 'tap',
          xPct: 92.5, yPct: 88, width: 50, height: 38, shape: 'rounded', tone: 'amber', fontSize: 14, locked: true,
          layouts: {
            landscape: { xPct: 92.5, yPct: 88, width: 50, height: 38 },
            portrait: { xPct: 87, yPct: 90, width: 54, height: 38 },
          },
        },
      ].map(sanitizeButton),
    },
    {
      id: 'mobile-terminal',
      name: '移动 · 终端与代码',
      device: 'mobile',
      builtin: true,
      buttons: [
        // Landscape phone / tablet CLI, Vim, TUI + Portrait ergonomic terminal D-pad & quick commands.
        {
          id: 'mt-ctrlc', label: '⌃C', type: 'combo', modifiers: [0xa2], vk: 0x43, trigger: 'tap',
          xPct: 7.5, yPct: 54, width: 48, height: 36, shape: 'rounded', tone: 'red', fontSize: 12, locked: true,
          layouts: {
            landscape: { xPct: 7.5, yPct: 54, width: 48, height: 36 },
            portrait: { xPct: 13, yPct: 63, width: 52, height: 38 },
          },
        },
        {
          id: 'mt-esc', label: 'Esc', type: 'key', vk: 0x1b, trigger: 'tap',
          xPct: 16.5, yPct: 54, width: 48, height: 36, shape: 'rounded', tone: 'default', fontSize: 12, locked: true,
          layouts: {
            landscape: { xPct: 16.5, yPct: 54, width: 48, height: 36 },
            portrait: { xPct: 37.5, yPct: 63, width: 52, height: 38 },
          },
        },
        {
          id: 'mt-tab', label: 'Tab', type: 'key', vk: 0x09, trigger: 'tap',
          xPct: 25.5, yPct: 54, width: 48, height: 36, shape: 'rounded', tone: 'default', fontSize: 12, locked: true,
          layouts: {
            landscape: { xPct: 25.5, yPct: 54, width: 48, height: 36 },
            portrait: { xPct: 62.5, yPct: 63, width: 52, height: 38 },
          },
        },
        {
          id: 'mt-up', label: '↑', type: 'key', vk: 0x26, trigger: 'hold',
          xPct: 16.5, yPct: 73, width: 46, height: 40, shape: 'rounded', tone: 'default', fontSize: 15, locked: true,
          layouts: {
            landscape: { xPct: 16.5, yPct: 73, width: 46, height: 40 },
            portrait: { xPct: 27, yPct: 81, width: 48, height: 40 },
          },
        },
        {
          id: 'mt-left', label: '←', type: 'key', vk: 0x25, trigger: 'hold',
          xPct: 7.5, yPct: 87, width: 46, height: 40, shape: 'rounded', tone: 'default', fontSize: 15, locked: true,
          layouts: {
            landscape: { xPct: 7.5, yPct: 87, width: 46, height: 40 },
            portrait: { xPct: 11, yPct: 90, width: 48, height: 40 },
          },
        },
        {
          id: 'mt-down', label: '↓', type: 'key', vk: 0x28, trigger: 'hold',
          xPct: 16.5, yPct: 87, width: 46, height: 40, shape: 'rounded', tone: 'default', fontSize: 15, locked: true,
          layouts: {
            landscape: { xPct: 16.5, yPct: 87, width: 46, height: 40 },
            portrait: { xPct: 27, yPct: 90, width: 48, height: 40 },
          },
        },
        {
          id: 'mt-right', label: '→', type: 'key', vk: 0x27, trigger: 'hold',
          xPct: 25.5, yPct: 87, width: 46, height: 40, shape: 'rounded', tone: 'default', fontSize: 15, locked: true,
          layouts: {
            landscape: { xPct: 25.5, yPct: 87, width: 46, height: 40 },
            portrait: { xPct: 43, yPct: 90, width: 48, height: 40 },
          },
        },
        {
          id: 'mt-scrup', label: '↑滚轮', type: 'scroll', scrollDir: 'up', scrollStep: 4, trigger: 'hold',
          xPct: 92.5, yPct: 48, width: 54, height: 36, shape: 'rounded', tone: 'default', fontSize: 11, locked: true,
          layouts: {
            landscape: { xPct: 92.5, yPct: 48, width: 54, height: 36 },
            portrait: { xPct: 87, yPct: 63, width: 58, height: 38 },
          },
        },
        {
          id: 'mt-scrdn', label: '↓滚轮', type: 'scroll', scrollDir: 'down', scrollStep: 4, trigger: 'hold',
          xPct: 92.5, yPct: 61, width: 54, height: 36, shape: 'rounded', tone: 'default', fontSize: 11, locked: true,
          layouts: {
            landscape: { xPct: 92.5, yPct: 61, width: 54, height: 36 },
            portrait: { xPct: 87, yPct: 72, width: 58, height: 38 },
          },
        },
        {
          id: 'mt-save', label: '⌘S', type: 'combo', modifiers: [0x5b], vk: 0x53, trigger: 'tap',
          xPct: 83.5, yPct: 74, width: 50, height: 36, shape: 'rounded', tone: 'green', fontSize: 12, locked: true,
          layouts: {
            landscape: { xPct: 83.5, yPct: 74, width: 50, height: 36 },
            portrait: { xPct: 13, yPct: 72, width: 52, height: 38 },
          },
        },
        {
          id: 'mt-find', label: '⌘F', type: 'combo', modifiers: [0x5b], vk: 0x46, trigger: 'tap',
          xPct: 92.5, yPct: 74, width: 50, height: 36, shape: 'rounded', tone: 'blue', fontSize: 12, locked: true,
          layouts: {
            landscape: { xPct: 92.5, yPct: 74, width: 50, height: 36 },
            portrait: { xPct: 37.5, yPct: 72, width: 52, height: 38 },
          },
        },
        {
          id: 'mt-kb', label: '⌨', type: 'action', action: 'soft_keyboard', trigger: 'tap',
          xPct: 74.5, yPct: 88, width: 48, height: 38, shape: 'pill', tone: 'default', fontSize: 15, locked: false,
          layouts: {
            landscape: { xPct: 74.5, yPct: 88, width: 48, height: 38 },
            portrait: { xPct: 62.5, yPct: 72, width: 52, height: 38 },
          },
        },
        {
          id: 'mt-bs', label: '⌫', type: 'key', vk: 0x08, trigger: 'hold',
          xPct: 83.5, yPct: 88, width: 50, height: 38, shape: 'rounded', tone: 'default', fontSize: 14, locked: true,
          layouts: {
            landscape: { xPct: 83.5, yPct: 88, width: 50, height: 38 },
            portrait: { xPct: 70, yPct: 81, width: 54, height: 38 },
          },
        },
        {
          id: 'mt-ret', label: '↵', type: 'key', vk: 0x0d, trigger: 'tap',
          xPct: 92.5, yPct: 88, width: 50, height: 38, shape: 'rounded', tone: 'amber', fontSize: 14, locked: true,
          layouts: {
            landscape: { xPct: 92.5, yPct: 88, width: 50, height: 38 },
            portrait: { xPct: 88, yPct: 81, width: 54, height: 38 },
          },
        },
      ].map(sanitizeButton),
    },
    {
      id: 'desktop-windows-shortcuts',
      name: '桌面 · Windows 快捷键',
      device: 'desktop',
      builtin: true,
      buttons: [
        { id: 'win-tab', label: 'WinTab', type: 'combo', modifiers: [0x5b], vk: 0x09, trigger: 'tap', xPct: 95.5, yPct: 43, width: 58, height: 34, shape: 'rounded', tone: 'blue', fontSize: 11, locked: true },
        { id: 'win-d', label: 'Win+D', type: 'combo', modifiers: [0x5b], vk: 0x44, trigger: 'tap', xPct: 95.5, yPct: 49.5, width: 58, height: 34, shape: 'rounded', tone: 'green', fontSize: 11, locked: true },
        { id: 'win-alttab', label: 'AltTab', type: 'combo', modifiers: [0xa4], vk: 0x09, trigger: 'switcher', xPct: 95.5, yPct: 56, width: 58, height: 34, shape: 'rounded', tone: 'default', fontSize: 11, locked: true },
        { id: 'win-e', label: 'Win+E', type: 'combo', modifiers: [0x5b], vk: 0x45, trigger: 'tap', xPct: 95.5, yPct: 62.5, width: 58, height: 34, shape: 'rounded', tone: 'default', fontSize: 11, locked: true },
        { id: 'win-v', label: 'Win+V', type: 'combo', modifiers: [0x5b], vk: 0x56, trigger: 'tap', xPct: 95.5, yPct: 69, width: 58, height: 34, shape: 'rounded', tone: 'default', fontSize: 11, locked: true },
        { id: 'win-close', label: 'Ctrl+W', type: 'combo', modifiers: [0xa2], vk: 0x57, trigger: 'tap', xPct: 95.5, yPct: 75.5, width: 58, height: 34, shape: 'rounded', tone: 'amber', fontSize: 11, locked: true },
        { id: 'win-taskmgr', label: 'TaskMgr', type: 'combo', modifiers: [0xa2, 0xa0], vk: 0x1b, trigger: 'tap', xPct: 95.5, yPct: 82, width: 58, height: 34, shape: 'rounded', tone: 'red', fontSize: 10, locked: true },
        { id: 'win-altf4', label: 'Alt+F4', type: 'combo', modifiers: [0xa4], vk: 0x73, trigger: 'tap', xPct: 95.5, yPct: 88.5, width: 58, height: 34, shape: 'rounded', tone: 'red', fontSize: 11, locked: true },
      ].map(sanitizeButton),
    },
    {
      id: 'mobile-windows-office',
      name: '移动 · Windows 办公全键',
      device: 'mobile',
      builtin: true,
      buttons: [
        {
          id: 'mwin-win', label: 'Win', type: 'key', vk: 0x5b, trigger: 'toggle',
          xPct: 7.5, yPct: 48, width: 50, height: 38, shape: 'rounded', tone: 'blue', fontSize: 13, locked: true,
          layouts: {
            landscape: { xPct: 7.5, yPct: 48, width: 50, height: 38 },
            portrait: { xPct: 13, yPct: 72, width: 54, height: 38 },
          },
        },
        {
          id: 'mwin-ctrl', label: 'Ctrl', type: 'key', vk: 0xa2, trigger: 'toggle',
          xPct: 7.5, yPct: 61, width: 50, height: 36, shape: 'rounded', tone: 'default', fontSize: 12, locked: true,
          layouts: {
            landscape: { xPct: 7.5, yPct: 61, width: 50, height: 36 },
            portrait: { xPct: 37.5, yPct: 72, width: 54, height: 38 },
          },
        },
        {
          id: 'mwin-alt', label: 'Alt', type: 'key', vk: 0xa4, trigger: 'toggle',
          xPct: 7.5, yPct: 74, width: 50, height: 36, shape: 'rounded', tone: 'default', fontSize: 12, locked: true,
          layouts: {
            landscape: { xPct: 7.5, yPct: 74, width: 50, height: 36 },
            portrait: { xPct: 62.5, yPct: 72, width: 54, height: 38 },
          },
        },
        {
          id: 'mwin-shift', label: '⇧', type: 'key', vk: 0xa0, trigger: 'toggle',
          xPct: 7.5, yPct: 88, width: 50, height: 36, shape: 'rounded', tone: 'default', fontSize: 14, locked: true,
          layouts: {
            landscape: { xPct: 7.5, yPct: 88, width: 50, height: 36 },
            portrait: { xPct: 87, yPct: 72, width: 54, height: 38 },
          },
        },
        {
          id: 'mwin-esc', label: 'Esc', type: 'key', vk: 0x1b, trigger: 'tap',
          xPct: 16.5, yPct: 74, width: 50, height: 36, shape: 'rounded', tone: 'default', fontSize: 12, locked: true,
          layouts: {
            landscape: { xPct: 16.5, yPct: 74, width: 50, height: 36 },
            portrait: { xPct: 13, yPct: 81, width: 54, height: 38 },
          },
        },
        {
          id: 'mwin-tab', label: 'Tab', type: 'key', vk: 0x09, trigger: 'tap',
          xPct: 16.5, yPct: 88, width: 50, height: 36, shape: 'rounded', tone: 'default', fontSize: 12, locked: true,
          layouts: {
            landscape: { xPct: 16.5, yPct: 88, width: 50, height: 36 },
            portrait: { xPct: 13, yPct: 90, width: 54, height: 38 },
          },
        },
        {
          id: 'mwin-d', label: 'Win+D', type: 'combo', modifiers: [0x5b], vk: 0x44, trigger: 'tap',
          xPct: 83.5, yPct: 48, width: 54, height: 36, shape: 'rounded', tone: 'green', fontSize: 11, locked: true,
          layouts: {
            landscape: { xPct: 83.5, yPct: 48, width: 54, height: 36 },
            portrait: { xPct: 13, yPct: 63, width: 56, height: 38 },
          },
        },
        {
          id: 'mwin-kb', label: '⌨', type: 'action', action: 'soft_keyboard', trigger: 'tap',
          xPct: 92.5, yPct: 48, width: 48, height: 36, shape: 'pill', tone: 'default', fontSize: 15, locked: false,
          layouts: {
            landscape: { xPct: 92.5, yPct: 48, width: 48, height: 36 },
            portrait: { xPct: 87, yPct: 63, width: 52, height: 38 },
          },
        },
        {
          id: 'mwin-copy', label: 'Ctrl+C', type: 'combo', modifiers: [0xa2], vk: 0x43, trigger: 'tap',
          xPct: 83.5, yPct: 61, width: 54, height: 36, shape: 'rounded', tone: 'default', fontSize: 11, locked: true,
          layouts: {
            landscape: { xPct: 83.5, yPct: 61, width: 54, height: 36 },
            portrait: { xPct: 37.5, yPct: 63, width: 56, height: 38 },
          },
        },
        {
          id: 'mwin-paste', label: 'Ctrl+V', type: 'combo', modifiers: [0xa2], vk: 0x56, trigger: 'tap',
          xPct: 92.5, yPct: 61, width: 54, height: 36, shape: 'rounded', tone: 'default', fontSize: 11, locked: true,
          layouts: {
            landscape: { xPct: 92.5, yPct: 61, width: 54, height: 36 },
            portrait: { xPct: 62.5, yPct: 63, width: 56, height: 38 },
          },
        },
        {
          id: 'mwin-undo', label: 'Ctrl+Z', type: 'combo', modifiers: [0xa2], vk: 0x5a, trigger: 'tap',
          xPct: 74.5, yPct: 74, width: 54, height: 36, shape: 'rounded', tone: 'default', fontSize: 11, locked: true,
          layouts: {
            landscape: { xPct: 74.5, yPct: 74, width: 54, height: 36 },
            portrait: { xPct: 37.5, yPct: 81, width: 56, height: 38 },
          },
        },
        {
          id: 'mwin-lmb', label: 'L', type: 'mouse', mouseButton: MOUSE_BUTTON.LEFT, trigger: 'hold',
          xPct: 83.5, yPct: 74, width: 50, height: 40, shape: 'rounded', tone: 'blue', fontSize: 14, locked: true,
          layouts: {
            landscape: { xPct: 83.5, yPct: 74, width: 50, height: 40 },
            portrait: { xPct: 62.5, yPct: 81, width: 54, height: 40 },
          },
        },
        {
          id: 'mwin-rmb', label: 'R', type: 'mouse', mouseButton: MOUSE_BUTTON.RIGHT, trigger: 'tap',
          xPct: 92.5, yPct: 74, width: 50, height: 40, shape: 'rounded', tone: 'default', fontSize: 14, locked: true,
          layouts: {
            landscape: { xPct: 92.5, yPct: 74, width: 50, height: 40 },
            portrait: { xPct: 87, yPct: 81, width: 54, height: 40 },
          },
        },
        {
          id: 'mwin-alttab', label: 'AltTab', type: 'combo', modifiers: [0xa4], vk: 0x09, trigger: 'switcher',
          xPct: 74.5, yPct: 88, width: 56, height: 38, shape: 'rounded', tone: 'default', fontSize: 11, locked: true,
          layouts: {
            landscape: { xPct: 74.5, yPct: 88, width: 56, height: 38 },
            portrait: { xPct: 37.5, yPct: 90, width: 58, height: 38 },
          },
        },
        {
          id: 'mwin-bs', label: '⌫', type: 'key', vk: 0x08, trigger: 'hold',
          xPct: 83.5, yPct: 88, width: 50, height: 38, shape: 'rounded', tone: 'default', fontSize: 14, locked: true,
          layouts: {
            landscape: { xPct: 83.5, yPct: 88, width: 50, height: 38 },
            portrait: { xPct: 62.5, yPct: 90, width: 54, height: 38 },
          },
        },
        {
          id: 'mwin-ret', label: '↵', type: 'key', vk: 0x0d, trigger: 'tap',
          xPct: 92.5, yPct: 88, width: 50, height: 38, shape: 'rounded', tone: 'amber', fontSize: 14, locked: true,
          layouts: {
            landscape: { xPct: 92.5, yPct: 88, width: 50, height: 38 },
            portrait: { xPct: 87, yPct: 90, width: 54, height: 38 },
          },
        },
      ].map(sanitizeButton),
    },
  ];
}

export function isMacHostPlatform(hostPlatform = '') {
  const norm = String(hostPlatform || '').trim().toLowerCase();
  return norm === 'macos' || norm === 'darwin';
}

export function isWindowsHostPlatform(hostPlatform = '') {
  const norm = String(hostPlatform || '').trim().toLowerCase();
  return norm === 'windows' || norm === 'win32';
}

export function getHostClipboardCombo(action, hostPlatform = '') {
  const vkMap = {
    copy: 0x43,
    paste: 0x56,
    cut: 0x58,
  };
  const keyVk = vkMap[action] || 0x56;
  if (isMacHostPlatform(hostPlatform)) {
    return { modifierVks: [0x5b], keyVk, modifiersMask: MODIFIER.META };
  }
  return { modifierVks: [0xa2], keyVk, modifiersMask: MODIFIER.CTRL };
}

export function getRecommendedProfileId(profiles = [], { isTouch = false, hostPlatform = '' } = {}) {
  const preferredId = isWindowsHostPlatform(hostPlatform)
    ? (isTouch ? 'mobile-windows-office' : 'desktop-windows-shortcuts')
    : (isTouch ? 'mobile-onehand' : 'desktop-shortcuts');
  if (profiles.some((p) => p.id === preferredId)) return preferredId;
  const preferredDevice = isTouch ? 'mobile' : 'desktop';
  const deviceMatch = profiles.find((p) => p.device === preferredDevice);
  return deviceMatch?.id || profiles[0]?.id || '';
}

function isUnmodifiedLegacyBuiltin(profile) {
  if (!profile || !profile.builtin) return false;
  const expectedIds = LEGACY_BUILTIN_BUTTON_IDS[profile.id];
  if (!expectedIds) return false;
  if (!Array.isArray(profile.buttons) || profile.buttons.length !== expectedIds.length) {
    return false;
  }
  return expectedIds.every((id, idx) => profile.buttons[idx]?.id === id);
}

function isUnmodifiedBuiltinMatch(storedProfile, freshProfile) {
  if (!storedProfile?.builtin || !freshProfile) return false;
  if (!Array.isArray(storedProfile.buttons) || storedProfile.buttons.length !== freshProfile.buttons.length) {
    return false;
  }
  return freshProfile.buttons.every((freshBtn, idx) => {
    const b = storedProfile.buttons[idx];
    if (!b || b.id !== freshBtn.id) return false;
    if (b.type !== freshBtn.type || b.label !== freshBtn.label) return false;
    if (b.vk !== freshBtn.vk || b.action !== freshBtn.action) return false;
    if (b.xPct !== freshBtn.xPct || b.yPct !== freshBtn.yPct) return false;
    if (b.width !== freshBtn.width || b.height !== freshBtn.height) return false;
    if (b.layouts && (b.layouts.portrait || b.layouts.landscape)) return false;
    return true;
  });
}

export function createDefaultCustomButtonsState({ isTouch = false, hostPlatform = '' } = {}) {
  const profiles = createBuiltinProfiles();
  return {
    version: 1,
    builtinPresetsVersion: BUILTIN_PRESETS_VERSION,
    enabled: false,
    collapsed: false,
    showFloatingBall: true,
    fabPos: { xPct: 95, yPct: 32 },
    fabPosByOrientation: {
      portrait: { xPct: 93, yPct: 26 },
      landscape: { xPct: 95, yPct: 32 },
    },
    globalOpacity: 0.85,
    snapToGrid: true,
    activeProfileId: getRecommendedProfileId(profiles, { isTouch, hostPlatform }),
    profiles,
  };
}

export function sanitizeProfile(raw = {}) {
  const src = isPlainObject(raw) ? raw : {};
  const seenIds = new Set();
  const buttons = Array.isArray(src.buttons)
    ? src.buttons
        .filter(isPlainObject)
        .slice(0, MAX_BUTTONS_PER_PROFILE)
        .map((b) => {
          const clean = sanitizeButton(b);
          while (seenIds.has(clean.id)) {
            clean.id = createButtonId();
          }
          seenIds.add(clean.id);
          return clean;
        })
    : [];
  const device = PROFILE_DEVICE_OPTIONS.includes(src.device) ? src.device : null;
  return {
    id: typeof src.id === 'string' && src.id.trim() ? src.id.trim() : createProfileId(),
    name: typeof src.name === 'string' && src.name.trim() ? src.name.trim().slice(0, 40) : 'Custom Layout',
    device,
    builtin: Boolean(src.builtin),
    buttons,
  };
}

export function loadCustomButtonsState({ isTouch = false, hostPlatform = '' } = {}) {
  const fallback = createDefaultCustomButtonsState({ isTouch, hostPlatform });
  try {
    const raw = localStorage.getItem(CUSTOM_BUTTONS_STORAGE_KEY);
    if (!raw) return fallback;
    const parsed = JSON.parse(raw);
    if (!isPlainObject(parsed)) return fallback;

    const validProfiles = Array.isArray(parsed.profiles)
      ? parsed.profiles.filter(isPlainObject).slice(0, MAX_PROFILES_COUNT)
      : [];
    const seenProfileIds = new Set();
    let profiles =
      validProfiles.length > 0
        ? validProfiles.map((p) => {
            const clean = sanitizeProfile(p);
            while (seenProfileIds.has(clean.id)) {
              clean.id = createProfileId();
            }
            seenProfileIds.add(clean.id);
            return clean;
          })
        : fallback.profiles;

    const storedPresetVer = Number(parsed.builtinPresetsVersion) || 1;
    let activeProfileId = parsed.activeProfileId;

    // Smoothly upgrade legacy v1/v2 built-in profiles while preserving any user edits or custom profiles.
    if (storedPresetVer < BUILTIN_PRESETS_VERSION) {
      const freshBuiltins = createBuiltinProfiles();
      const hasLegacyBuiltin = profiles.some(
        (p) => p.builtin && Object.prototype.hasOwnProperty.call(LEGACY_BUILTIN_BUTTON_IDS, p.id)
      );
      if (hasLegacyBuiltin) {
        const preserved = [];
        let replacedActiveId = false;
        for (const p of profiles) {
          if (p.builtin && Object.prototype.hasOwnProperty.call(LEGACY_BUILTIN_BUTTON_IDS, p.id)) {
            if (isUnmodifiedLegacyBuiltin(p)) {
              if (p.id === activeProfileId) replacedActiveId = true;
              continue;
            }
            // User modified a legacy built-in layout directly: preserve it as a custom layout.
            preserved.push({
              ...p,
              id: createProfileId(),
              builtin: false,
              device: null,
              name: `${p.name} (自定义)`.slice(0, 40),
            });
            if (p.id === activeProfileId) {
              activeProfileId = preserved[preserved.length - 1].id;
            }
          } else {
            preserved.push(p);
          }
        }
        profiles = [...freshBuiltins, ...preserved].slice(0, MAX_PROFILES_COUNT);
        if (replacedActiveId || !profiles.some((p) => p.id === activeProfileId)) {
          activeProfileId = getRecommendedProfileId(profiles, { isTouch, hostPlatform });
        }
      } else if (profiles.some((p) => p.builtin)) {
        // v2/v3 -> v4 upgrade: refresh unmodified built-in profiles (e.g. dual-orientation mobile layouts)
        // and append any newly introduced built-in presets while preserving user-modified profiles intact.
        const freshById = new Map(freshBuiltins.map((p) => [p.id, p]));
        profiles = profiles.map((p) => {
          const fresh = freshById.get(p.id);
          if (fresh && isUnmodifiedBuiltinMatch(p, fresh)) {
            return fresh;
          }
          return p;
        });
        const existingIds = new Set(profiles.map((p) => p.id));
        const additions = freshBuiltins.filter((p) => !existingIds.has(p.id));
        if (additions.length > 0) {
          profiles = [...profiles, ...additions].slice(0, MAX_PROFILES_COUNT);
        }
      }

      if (storedPresetVer < 5) {
        // v4 -> v5 upgrade: upgrade built-in Alt+Tab / Cmd+Tab buttons to hold-modifier switcher mode
        // while preserving any user layout, size, or position customizations.
        const switcherIds = new Set(['ds-sw', 'dm-sw', 'mo-sw', 'win-alttab', 'mwin-alttab']);
        profiles = profiles.map((p) => {
          if (!p.builtin || !Array.isArray(p.buttons)) return p;
          let changed = false;
          const nextButtons = p.buttons.map((b) => {
            if (switcherIds.has(b.id) && b.type === 'combo' && b.vk === 0x09 && b.trigger === 'tap') {
              changed = true;
              return { ...b, trigger: 'switcher' };
            }
            return b;
          });
          return changed ? { ...p, buttons: nextButtons } : p;
        });
      }
    }

    if (!profiles.some((p) => p.id === activeProfileId)) {
      activeProfileId = getRecommendedProfileId(profiles, { isTouch, hostPlatform });
    }

    const fabPos = isPlainObject(parsed.fabPos)
      ? {
          xPct: Math.round(clamp(parsed.fabPos.xPct, 3, 97, 95) * 10) / 10,
          yPct: Math.round(clamp(parsed.fabPos.yPct, 8, 94, 32) * 10) / 10,
        }
      : { ...fallback.fabPos };

    const fabPosByOrientation = sanitizeFabPosByOrientation(
      parsed.fabPosByOrientation,
      fabPos,
      isPlainObject(parsed.fabPos) ? fabPos : fallback.fabPosByOrientation.portrait
    );

    return {
      version: 1,
      builtinPresetsVersion: BUILTIN_PRESETS_VERSION,
      enabled: Boolean(parsed.enabled),
      collapsed: Boolean(parsed.collapsed),
      showFloatingBall: parsed.showFloatingBall !== false,
      fabPos,
      fabPosByOrientation,
      globalOpacity: Math.round(clamp(parsed.globalOpacity, 0.25, 1.0, 0.85) * 100) / 100,
      snapToGrid: parsed.snapToGrid !== false,
      activeProfileId,
      profiles,
    };
  } catch (_) {
    return fallback;
  }
}

export function saveCustomButtonsState(state) {
  try {
    const src = isPlainObject(state) ? state : createDefaultCustomButtonsState();
    const fabPos = isPlainObject(src.fabPos)
      ? {
          xPct: Math.round(clamp(src.fabPos.xPct, 3, 97, 95) * 10) / 10,
          yPct: Math.round(clamp(src.fabPos.yPct, 8, 94, 32) * 10) / 10,
        }
      : { xPct: 95, yPct: 32 };
    const fabPosByOrientation = sanitizeFabPosByOrientation(
      src.fabPosByOrientation,
      fabPos,
      isPlainObject(src.fabPosByOrientation?.portrait) ? src.fabPosByOrientation.portrait : null
    );
    const payload = {
      version: 1,
      builtinPresetsVersion:
        Number.isFinite(Number(src.builtinPresetsVersion))
          ? Number(src.builtinPresetsVersion)
          : BUILTIN_PRESETS_VERSION,
      enabled: Boolean(src.enabled),
      collapsed: Boolean(src.collapsed),
      showFloatingBall: src.showFloatingBall !== false,
      fabPos,
      fabPosByOrientation,
      globalOpacity: Math.round(clamp(src.globalOpacity, 0.25, 1.0, 0.85) * 100) / 100,
      snapToGrid: Boolean(src.snapToGrid),
      activeProfileId: src.activeProfileId,
      profiles: Array.isArray(src.profiles)
        ? src.profiles.filter(isPlainObject).slice(0, MAX_PROFILES_COUNT).map(sanitizeProfile)
        : createBuiltinProfiles(),
    };
    localStorage.setItem(CUSTOM_BUTTONS_STORAGE_KEY, JSON.stringify(payload));
  } catch (_) {}
}

export function exportProfileJson(profile) {
  const clean = sanitizeProfile(profile);
  return JSON.stringify(
    {
      schema: 'lumen.customButtons.profile.v1',
      exportedAt: new Date().toISOString(),
      profile: {
        name: clean.name,
        buttons: clean.buttons,
      },
    },
    null,
    2
  );
}

export function exportAllProfilesJson(state) {
  const profiles = Array.isArray(state?.profiles)
    ? state.profiles.map((p) => {
        const clean = sanitizeProfile(p);
        return {
          name: clean.name,
          builtin: clean.builtin,
          buttons: clean.buttons,
        };
      })
    : [];
  return JSON.stringify(
    {
      schema: 'lumen.customButtons.bundle.v1',
      exportedAt: new Date().toISOString(),
      globalOpacity:
        typeof state?.globalOpacity === 'number'
          ? Math.round(clamp(state.globalOpacity, 0.25, 1.0, 0.85) * 100) / 100
          : 0.85,
      profiles,
    },
    null,
    2
  );
}

export function parseImportedProfilesJson(jsonText) {
  const rawText = String(jsonText || '').trim();
  if (!rawText) {
    throw new Error('JSON content is empty');
  }
  const byteLength =
    typeof TextEncoder !== 'undefined' ? new TextEncoder().encode(rawText).byteLength : rawText.length * 2;
  if (byteLength > MAX_IMPORT_JSON_BYTES) {
    throw new Error(`JSON content exceeds maximum size (${Math.round(MAX_IMPORT_JSON_BYTES / 1024)} KB)`);
  }
  const parsed = JSON.parse(rawText);
  if (!parsed || typeof parsed !== 'object') {
    throw new Error('Invalid JSON format');
  }

  let candidates = [];
  let isBundle = false;
  let globalOpacity = null;

  if (Array.isArray(parsed)) {
    // Raw button array
    candidates = [{ name: 'Imported Layout', buttons: parsed }];
  } else if (Array.isArray(parsed.profiles) && parsed.profiles.length > 0) {
    candidates = parsed.profiles.filter((p) => isPlainObject(p) && Array.isArray(p.buttons));
    isBundle = candidates.length > 1 || parsed.schema === 'lumen.customButtons.bundle.v1';
    if (typeof parsed.globalOpacity === 'number' && Number.isFinite(parsed.globalOpacity)) {
      globalOpacity = Math.round(clamp(parsed.globalOpacity, 0.25, 1.0, 0.85) * 100) / 100;
    }
  } else if (isPlainObject(parsed.profile) && Array.isArray(parsed.profile.buttons)) {
    candidates = [parsed.profile];
  } else if (Array.isArray(parsed.buttons)) {
    candidates = [parsed];
  }

  if (candidates.length === 0) {
    throw new Error('No button layout found in JSON');
  }

  const boundedCandidates = candidates.slice(0, MAX_PROFILES_COUNT);
  const profiles = boundedCandidates.map((candidate, idx) =>
    sanitizeProfile({
      id: createProfileId(),
      name:
        typeof candidate.name === 'string' && candidate.name.trim()
          ? candidate.name.trim()
          : `Imported Layout${boundedCandidates.length > 1 ? ` ${idx + 1}` : ''}`,
      builtin: false,
      buttons: candidate.buttons
        .filter(isPlainObject)
        .slice(0, MAX_BUTTONS_PER_PROFILE)
        .map((b) => ({
          ...b,
          id: createButtonId(),
        })),
    })
  );

  return {
    profiles,
    isBundle,
    globalOpacity,
  };
}

export function parseImportedProfileJson(jsonText) {
  return parseImportedProfilesJson(jsonText).profiles[0];
}

export function createNewButton(overrides = {}, { hostPlatform = '' } = {}) {
  const isWindows = isWindowsHostPlatform(hostPlatform);
  return sanitizeButton({
    id: createButtonId(),
    label: isWindows ? 'Ctrl+C' : '⌘C',
    type: 'combo',
    modifiers: [isWindows ? 0xa2 : 0x5b],
    vk: 0x43,
    trigger: 'tap',
    xPct: 50,
    yPct: 50,
    width: 56,
    height: 42,
    shape: 'rounded',
    borderRadius: null,
    borderWidth: 1,
    tone: 'default',
    opacity: null,
    fontSize: 13,
    locked: false,
    ...overrides,
  });
}
