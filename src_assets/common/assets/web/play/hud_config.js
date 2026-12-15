/**
 * Customizable HUD toolbar & unified Web Play (/play) theme/appearance model,
 * presets, CSS variable builder, and localStorage persistence.
 */

export const HUD_CONFIG_STORAGE_KEY = 'lumen.play.hudConfig.v1';

export const HUD_SCALE_MIN = 0.7;
export const HUD_SCALE_MAX = 1.35;
export const HUD_SCALE_STEP = 0.05;

export const HUD_OPACITY_MIN = 0.2;
export const HUD_OPACITY_MAX = 1.0;
export const HUD_OPACITY_STEP = 0.05;

export const PANEL_OPACITY_MIN = 0.25;
export const PANEL_OPACITY_MAX = 1.0;
export const PANEL_OPACITY_STEP = 0.05;

export const PANEL_BLUR_MIN = 0;
export const PANEL_BLUR_MAX = 28;
export const PANEL_BLUR_STEP = 2;

export const HUD_AUTO_HIDE_OPTIONS = [0, 5, 10, 15];

export const HUD_EDGE_MODE_OPTIONS = [
  { id: 'off', i18nKey: 'play.off' },
  { id: 'icon', i18nKey: 'play.hud_edge_mode_icon' },
  { id: 'autohide', i18nKey: 'play.hud_edge_mode_autohide' },
];

export function getHudEdgeMode(config) {
  if (!config || typeof config !== 'object') return 'icon';
  if (config.edgeAutoHide) return 'autohide';
  return config.edgeDockIcon !== false ? 'icon' : 'off';
}

export function setHudEdgeMode(config, mode) {
  if (!config || typeof config !== 'object') return false;
  if (mode === 'off') {
    config.edgeDockIcon = false;
    config.edgeAutoHide = false;
    return true;
  }
  if (mode === 'icon') {
    config.edgeDockIcon = true;
    config.edgeAutoHide = false;
    return true;
  }
  if (mode === 'autohide') {
    config.edgeDockIcon = false;
    config.edgeAutoHide = true;
    return true;
  }
  return false;
}

export const PLAY_ACCENT_THEMES = [
  { id: 'violet', i18nKey: 'play.theme_accent_violet', hex: '#7c5cff' },
  { id: 'amber', i18nKey: 'play.theme_accent_amber', hex: '#e59a3a' },
  { id: 'teal', i18nKey: 'play.theme_accent_teal', hex: '#14b8a6' },
  { id: 'emerald', i18nKey: 'play.theme_accent_emerald', hex: '#10b981' },
  { id: 'rose', i18nKey: 'play.theme_accent_rose', hex: '#f43f5e' },
  { id: 'mono', i18nKey: 'play.theme_accent_mono', hex: '#e4e4e7' },
];

const VALID_ACCENT_IDS = new Set([...PLAY_ACCENT_THEMES.map((t) => t.id), 'custom']);
const HEX_COLOR_RE = /^#[0-9a-fA-F]{6}$/;

export const HUD_STAT_ITEMS = [
  { id: 'codec', i18nKey: 'play.hud_stat_codec', defaultVisible: true, compactEligible: false },
  { id: 'resolution', i18nKey: 'play.hud_stat_resolution', defaultVisible: false, compactEligible: true },
  { id: 'fps', i18nKey: 'play.hud_stat_fps', defaultVisible: true, compactEligible: true },
  { id: 'bitrate', i18nKey: 'play.hud_stat_bitrate', defaultVisible: true, compactEligible: true },
  { id: 'rtt', i18nKey: 'play.hud_stat_rtt', defaultVisible: true, compactEligible: true },
  { id: 'decode', i18nKey: 'play.hud_stat_decode', defaultVisible: true, compactEligible: false },
  { id: 'loss', i18nKey: 'play.hud_stat_loss', defaultVisible: true, compactEligible: false },
];

export const HUD_BUTTON_ITEMS = [
  { id: 'fullscreen', i18nKey: 'play.fullscreen', defaultVisible: true },
  { id: 'pointerLock', i18nKey: 'play.pointer_lock', defaultVisible: true },
  { id: 'clipboard', i18nKey: 'play.sync_clipboard', defaultVisible: true },
  { id: 'fileTransfer', i18nKey: 'play.file_transfer', defaultVisible: true },
  { id: 'resolution', i18nKey: 'play.resolution', defaultVisible: true },
  { id: 'scaleMode', i18nKey: 'play.hud_btn_scale_mode', defaultVisible: true },
  { id: 'renderer', i18nKey: 'play.hud_btn_renderer', defaultVisible: true },
  { id: 'muteAudio', i18nKey: 'play.mute_audio', defaultVisible: true },
  { id: 'touchMode', i18nKey: 'play.touch_mode', defaultVisible: true },
  { id: 'softKeyboard', i18nKey: 'play.custom_act_soft_keyboard', defaultVisible: true },
  { id: 'vkeys', i18nKey: 'play.mobile_toolbar', defaultVisible: true },
  { id: 'customButtons', i18nKey: 'play.custom_buttons', defaultVisible: true },
  { id: 'customButtonsEdit', i18nKey: 'play.custom_buttons_edit', defaultVisible: true },
  { id: 'perfOverlay', i18nKey: 'play.perf_overlay', defaultVisible: false },
  { id: 'idr', i18nKey: 'play.request_idr', defaultVisible: true },
  { id: 'disconnect', i18nKey: 'play.disconnect', defaultVisible: true },
];

const ALL_STAT_IDS = HUD_STAT_ITEMS.map((item) => item.id);
const ALL_BUTTON_IDS = HUD_BUTTON_ITEMS.map((item) => item.id);

function clamp(val, min, max) {
  return Math.min(max, Math.max(min, val));
}

function roundStep(val, step) {
  return Math.round(val / step) * step;
}

function parseHexRgb(hex) {
  const safe = HEX_COLOR_RE.test(hex || '') ? hex : '#7c5cff';
  return {
    r: parseInt(safe.slice(1, 3), 16),
    g: parseInt(safe.slice(3, 5), 16),
    b: parseInt(safe.slice(5, 7), 16),
  };
}

function mixRgb(a, b, ratio) {
  return {
    r: Math.round(a.r + (b.r - a.r) * ratio),
    g: Math.round(a.g + (b.g - a.g) * ratio),
    b: Math.round(a.b + (b.b - a.b) * ratio),
  };
}

function rgbToHex({ r, g, b }) {
  return `#${[r, g, b].map((c) => clamp(Math.round(c), 0, 255).toString(16).padStart(2, '0')).join('')}`;
}

function relativeLuminance({ r, g, b }) {
  const srgb = [r, g, b].map((v) => {
    const c = v / 255;
    return c <= 0.03928 ? c / 12.92 : Math.pow((c + 0.055) / 1.055, 2.4);
  });
  return 0.2126 * srgb[0] + 0.7152 * srgb[1] + 0.0722 * srgb[2];
}

export function resolveAccentHex(config) {
  if (!config) return PLAY_ACCENT_THEMES[0].hex;
  if (config.accentTheme === 'custom' && HEX_COLOR_RE.test(config.customAccent || '')) {
    return config.customAccent.toLowerCase();
  }
  const found = PLAY_ACCENT_THEMES.find((t) => t.id === config.accentTheme);
  return found ? found.hex : PLAY_ACCENT_THEMES[0].hex;
}

/**
 * Compute reactive CSS custom properties for all Web Play drawers, HUD bars,
 * and floating panels from the user's appearance config.
 */
export function buildPlayThemeVars(config) {
  const accentHex = resolveAccentHex(config);
  const rgb = parseHexRgb(accentHex);
  const lum = relativeLuminance(rgb);
  const white = { r: 255, g: 255, b: 255 };
  const black = { r: 10, g: 10, b: 14 };

  const fgColor = lum > 0.44 ? '#111216' : '#ffffff';
  const textTint = rgbToHex(mixRgb(rgb, white, lum > 0.65 ? 0.15 : 0.46));
  const hoverColor = rgbToHex(mixRgb(rgb, lum > 0.44 ? black : white, 0.12));

  const rawPanelOpacity = Number(config?.panelOpacity);
  const baseAlpha = clamp(
    Number.isFinite(rawPanelOpacity) ? rawPanelOpacity : 0.82,
    PANEL_OPACITY_MIN,
    PANEL_OPACITY_MAX
  );
  const noBlurBoost = config?.backdropBlur === false ? 0.12 : 0;
  const drawerAlpha = Number(clamp(baseAlpha + noBlurBoost, 0.25, 0.98).toFixed(2));
  const panelAlpha = Number(clamp(baseAlpha * 0.92 + noBlurBoost, 0.2, 0.98).toFixed(2));
  const barAlpha = Number(clamp(baseAlpha * 0.86 + noBlurBoost, 0.18, 0.96).toFixed(2));
  const modalAlpha = Number(clamp(Math.max(baseAlpha, baseAlpha + 0.06) + noBlurBoost * 0.5, 0.3, 0.98).toFixed(2));

  const rawPanelBlur = Number(config?.panelBlur);
  const blurPx = config?.backdropBlur === false
    ? 0
    : clamp(
        Math.round(Number.isFinite(rawPanelBlur) ? rawPanelBlur : 16),
        PANEL_BLUR_MIN,
        PANEL_BLUR_MAX
      );
  const barBlurPx = Math.round(blurPx * 0.75);
  const panelBlurPx = Math.round(blurPx * 0.9);
  const subtleBlurPx = Math.round(blurPx * 0.45);

  const fmtBlur = (px) => (px > 0 ? `blur(${px}px) saturate(155%)` : 'none');

  return {
    '--play-surface-drawer': `rgba(18, 18, 22, ${drawerAlpha})`,
    '--play-surface-panel': `rgba(20, 20, 25, ${panelAlpha})`,
    '--play-surface-bar': `rgba(18, 18, 22, ${barAlpha})`,
    '--play-surface-bar-solid': `rgba(18, 18, 22, ${Number(clamp(baseAlpha + 0.12, 0.45, 0.98).toFixed(2))})`,
    '--play-surface-modal': `rgba(20, 20, 25, ${modalAlpha})`,
    '--play-blur-drawer': fmtBlur(blurPx),
    '--play-blur-panel': fmtBlur(panelBlurPx),
    '--play-blur-bar': fmtBlur(barBlurPx),
    '--play-blur-subtle': subtleBlurPx > 0 ? `blur(${subtleBlurPx}px)` : 'none',

    '--play-accent': accentHex,
    '--play-accent-hover': hoverColor,
    '--play-accent-fg': fgColor,
    '--play-accent-bg': `rgba(${rgb.r}, ${rgb.g}, ${rgb.b}, 0.88)`,
    '--play-accent-soft': `rgba(${rgb.r}, ${rgb.g}, ${rgb.b}, 0.2)`,
    '--play-accent-subtle': `rgba(${rgb.r}, ${rgb.g}, ${rgb.b}, 0.11)`,
    '--play-accent-border': `rgba(${rgb.r}, ${rgb.g}, ${rgb.b}, 0.58)`,
    '--play-accent-glow': `rgba(${rgb.r}, ${rgb.g}, ${rgb.b}, 0.45)`,
    '--play-accent-text': textTint,
    '--play-border-accent': `rgba(${rgb.r}, ${rgb.g}, ${rgb.b}, 0.42)`,
    '--play-border-accent-strong': `rgba(${rgb.r}, ${rgb.g}, ${rgb.b}, 0.82)`,
  };
}

const MOBILE_DEFAULT_VISIBLE_STATS = new Set(['fps', 'bitrate', 'rtt']);
const MOBILE_DEFAULT_VISIBLE_BUTTONS = new Set([
  'fullscreen',
  'fileTransfer',
  'resolution',
  'muteAudio',
  'touchMode',
  'softKeyboard',
  'vkeys',
  'customButtons',
  'disconnect',
]);

export function createDefaultHudConfig({ isTouch = false } = {}) {
  const stats = {};
  for (const item of HUD_STAT_ITEMS) {
    stats[item.id] = isTouch ? MOBILE_DEFAULT_VISIBLE_STATS.has(item.id) : item.defaultVisible;
  }

  const visibleButtons = {};
  for (const item of HUD_BUTTON_ITEMS) {
    visibleButtons[item.id] = isTouch ? MOBILE_DEFAULT_VISIBLE_BUTTONS.has(item.id) : item.defaultVisible;
  }

  return {
    scale: 1.0,
    opacity: isTouch ? 0.92 : 0.95,
    panelOpacity: 0.82,
    panelBlur: 16,
    accentTheme: 'violet',
    customAccent: '#7c5cff',
    hoverOpaque: true,
    backdropBlur: false,
    showGrip: true,
    showStatusDot: true,
    showBitrateTarget: !isTouch,
    autoHideSec: 0,
    edgeDockIcon: true,
    edgeAutoHide: false,
    stats,
    buttonOrder: [...ALL_BUTTON_IDS],
    visibleButtons,
  };
}

export const HUD_PRESETS = [
  {
    id: 'full',
    i18nKey: 'play.hud_preset_full',
    build: () => createDefaultHudConfig({ isTouch: false }),
  },
  {
    id: 'mobile',
    i18nKey: 'play.hud_preset_mobile',
    build: () => createDefaultHudConfig({ isTouch: true }),
  },
  {
    id: 'office',
    i18nKey: 'play.hud_preset_office',
    build: () => {
      const base = createDefaultHudConfig();
      return {
        ...base,
        scale: 0.95,
        opacity: 0.9,
        showBitrateTarget: false,
        stats: {
          codec: true,
          resolution: true,
          fps: true,
          bitrate: false,
          rtt: true,
          decode: false,
          loss: false,
        },
        visibleButtons: {
          ...Object.fromEntries(ALL_BUTTON_IDS.map((id) => [id, false])),
          fullscreen: true,
          clipboard: true,
          fileTransfer: true,
          resolution: true,
          scaleMode: true,
          muteAudio: true,
          disconnect: true,
        },
      };
    },
  },
  {
    id: 'gaming',
    i18nKey: 'play.hud_preset_gaming',
    build: () => {
      const base = createDefaultHudConfig();
      return {
        ...base,
        scale: 0.85,
        opacity: 0.65,
        hoverOpaque: true,
        showGrip: false,
        showBitrateTarget: false,
        stats: {
          codec: false,
          resolution: false,
          fps: true,
          bitrate: true,
          rtt: true,
          decode: false,
          loss: true,
        },
        visibleButtons: {
          ...Object.fromEntries(ALL_BUTTON_IDS.map((id) => [id, false])),
          fullscreen: true,
          pointerLock: true,
          muteAudio: true,
          perfOverlay: true,
          idr: true,
          disconnect: true,
        },
      };
    },
  },
  {
    id: 'minimal',
    i18nKey: 'play.hud_preset_minimal',
    build: () => {
      const base = createDefaultHudConfig();
      return {
        ...base,
        scale: 0.85,
        opacity: 0.7,
        hoverOpaque: true,
        showGrip: false,
        showBitrateTarget: false,
        stats: {
          codec: false,
          resolution: false,
          fps: true,
          bitrate: false,
          rtt: true,
          decode: false,
          loss: false,
        },
        visibleButtons: {
          ...Object.fromEntries(ALL_BUTTON_IDS.map((id) => [id, false])),
          fullscreen: true,
          muteAudio: true,
          disconnect: true,
        },
      };
    },
  },
  {
    id: 'buttons_only',
    i18nKey: 'play.hud_preset_buttons_only',
    build: () => {
      const base = createDefaultHudConfig();
      return {
        ...base,
        scale: 0.95,
        opacity: 0.85,
        stats: Object.fromEntries(ALL_STAT_IDS.map((id) => [id, false])),
        visibleButtons: {
          ...Object.fromEntries(ALL_BUTTON_IDS.map((id) => [id, false])),
          fullscreen: true,
          clipboard: true,
          fileTransfer: true,
          muteAudio: true,
          softKeyboard: true,
          customButtons: true,
          disconnect: true,
        },
      };
    },
  },
];

export function normalizeHudConfig(raw, { isTouch = false } = {}) {
  const defaults = createDefaultHudConfig({ isTouch });
  if (!raw || typeof raw !== 'object') {
    return defaults;
  }

  const out = {
    scale:
      typeof raw.scale === 'number' && Number.isFinite(raw.scale)
        ? Number(clamp(roundStep(raw.scale, HUD_SCALE_STEP), HUD_SCALE_MIN, HUD_SCALE_MAX).toFixed(2))
        : defaults.scale,
    opacity:
      typeof raw.opacity === 'number' && Number.isFinite(raw.opacity)
        ? Number(clamp(roundStep(raw.opacity, HUD_OPACITY_STEP), HUD_OPACITY_MIN, HUD_OPACITY_MAX).toFixed(2))
        : defaults.opacity,
    panelOpacity:
      typeof raw.panelOpacity === 'number' && Number.isFinite(raw.panelOpacity)
        ? Number(clamp(roundStep(raw.panelOpacity, PANEL_OPACITY_STEP), PANEL_OPACITY_MIN, PANEL_OPACITY_MAX).toFixed(2))
        : defaults.panelOpacity,
    panelBlur:
      typeof raw.panelBlur === 'number' && Number.isFinite(raw.panelBlur)
        ? Math.round(clamp(roundStep(raw.panelBlur, PANEL_BLUR_STEP), PANEL_BLUR_MIN, PANEL_BLUR_MAX))
        : defaults.panelBlur,
    accentTheme:
      typeof raw.accentTheme === 'string' && VALID_ACCENT_IDS.has(raw.accentTheme)
        ? raw.accentTheme
        : defaults.accentTheme,
    customAccent:
      typeof raw.customAccent === 'string' && HEX_COLOR_RE.test(raw.customAccent)
        ? raw.customAccent.toLowerCase()
        : defaults.customAccent,
    hoverOpaque: typeof raw.hoverOpaque === 'boolean' ? raw.hoverOpaque : defaults.hoverOpaque,
    backdropBlur: typeof raw.backdropBlur === 'boolean' ? raw.backdropBlur : defaults.backdropBlur,
    showGrip: typeof raw.showGrip === 'boolean' ? raw.showGrip : defaults.showGrip,
    showStatusDot: typeof raw.showStatusDot === 'boolean' ? raw.showStatusDot : defaults.showStatusDot,
    showBitrateTarget: typeof raw.showBitrateTarget === 'boolean' ? raw.showBitrateTarget : defaults.showBitrateTarget,
    autoHideSec:
      typeof raw.autoHideSec === 'number' && HUD_AUTO_HIDE_OPTIONS.includes(raw.autoHideSec)
        ? raw.autoHideSec
        : defaults.autoHideSec,
    edgeDockIcon:
      (typeof raw.edgeAutoHide === 'boolean' ? raw.edgeAutoHide : defaults.edgeAutoHide)
        ? false
        : typeof raw.edgeDockIcon === 'boolean'
          ? raw.edgeDockIcon
          : defaults.edgeDockIcon,
    edgeAutoHide: typeof raw.edgeAutoHide === 'boolean' ? raw.edgeAutoHide : defaults.edgeAutoHide,
    stats: { ...defaults.stats },
    buttonOrder: [],
    visibleButtons: { ...defaults.visibleButtons },
  };

  if (raw.stats && typeof raw.stats === 'object') {
    for (const id of ALL_STAT_IDS) {
      if (typeof raw.stats[id] === 'boolean') {
        out.stats[id] = raw.stats[id];
      }
    }
  }

  const seen = new Set();
  if (Array.isArray(raw.buttonOrder)) {
    for (const id of raw.buttonOrder) {
      if (ALL_BUTTON_IDS.includes(id) && !seen.has(id)) {
        seen.add(id);
        out.buttonOrder.push(id);
      }
    }
  }
  for (const id of ALL_BUTTON_IDS) {
    if (!seen.has(id)) {
      out.buttonOrder.push(id);
    }
  }

  if (raw.visibleButtons && typeof raw.visibleButtons === 'object') {
    for (const id of ALL_BUTTON_IDS) {
      if (typeof raw.visibleButtons[id] === 'boolean') {
        out.visibleButtons[id] = raw.visibleButtons[id];
      }
    }
  }

  return out;
}

export function loadHudConfig(
  storage = typeof localStorage !== 'undefined' ? localStorage : null,
  { isTouch = false } = {}
) {
  if (!storage) return createDefaultHudConfig({ isTouch });
  try {
    const raw = storage.getItem(HUD_CONFIG_STORAGE_KEY);
    if (!raw) return createDefaultHudConfig({ isTouch });
    return normalizeHudConfig(JSON.parse(raw), { isTouch });
  } catch (_) {
    return createDefaultHudConfig({ isTouch });
  }
}

export function saveHudConfig(config, storage = typeof localStorage !== 'undefined' ? localStorage : null) {
  if (!storage) return;
  try {
    const normalized = normalizeHudConfig(config);
    storage.setItem(HUD_CONFIG_STORAGE_KEY, JSON.stringify(normalized));
  } catch (_) {}
}

export function applyHudPreset(target, presetId, { includeTheme = false } = {}) {
  const preset = HUD_PRESETS.find((p) => p.id === presetId);
  if (!preset) return false;
  const next = preset.build();
  target.scale = next.scale;
  target.opacity = next.opacity;
  target.hoverOpaque = next.hoverOpaque;
  target.showGrip = next.showGrip;
  target.showStatusDot = next.showStatusDot;
  target.showBitrateTarget = next.showBitrateTarget;
  if (includeTheme) {
    target.autoHideSec = next.autoHideSec;
    target.edgeDockIcon = next.edgeDockIcon;
    target.edgeAutoHide = next.edgeAutoHide;
    target.backdropBlur = next.backdropBlur;
    target.panelOpacity = next.panelOpacity;
    target.panelBlur = next.panelBlur;
    target.accentTheme = next.accentTheme;
    target.customAccent = next.customAccent;
  }
  for (const id of ALL_STAT_IDS) {
    target.stats[id] = next.stats[id];
  }
  target.buttonOrder.splice(0, target.buttonOrder.length, ...next.buttonOrder);
  for (const id of ALL_BUTTON_IDS) {
    target.visibleButtons[id] = next.visibleButtons[id];
  }
  return true;
}

export function moveHudButton(config, buttonId, delta) {
  if (!config || !Array.isArray(config.buttonOrder)) return false;
  const idx = config.buttonOrder.indexOf(buttonId);
  if (idx < 0) return false;
  const nextIdx = idx + delta;
  if (nextIdx < 0 || nextIdx >= config.buttonOrder.length) return false;
  const [item] = config.buttonOrder.splice(idx, 1);
  config.buttonOrder.splice(nextIdx, 0, item);
  return true;
}

export function moveHudButtonToIndex(config, buttonId, targetIndex) {
  if (!config || !Array.isArray(config.buttonOrder)) return false;
  const idx = config.buttonOrder.indexOf(buttonId);
  if (idx < 0) return false;
  const clamped = Math.max(0, Math.min(config.buttonOrder.length - 1, Math.trunc(targetIndex)));
  if (idx === clamped) return false;
  const [item] = config.buttonOrder.splice(idx, 1);
  config.buttonOrder.splice(clamped, 0, item);
  return true;
}

export function hasAnyVisibleStat(config) {
  if (!config || !config.stats) return false;
  return ALL_STAT_IDS.some((id) => Boolean(config.stats[id]));
}

export const HUD_STAT_DIGIT_BOUNDS = {
  fps: { min: 3, max: 4 },
  bitrate: { min: 2, max: 4 },
  bitrateTarget: { min: 2, max: 3 },
  rtt: { min: 2, max: 4 },
  decode: { min: 2, max: 3 },
  loss: { min: 2, max: 3 },
};

function finiteOrZero(val) {
  const n = Number(val);
  return Number.isFinite(n) ? n : 0;
}

function integerCharLength(formatted) {
  if (typeof formatted !== 'string' || !formatted.length) return 1;
  const dotIdx = formatted.indexOf('.');
  return dotIdx >= 0 ? dotIdx : formatted.length;
}

function clampDigits(val, bounds) {
  return clamp(Math.trunc(val), bounds.min, bounds.max);
}

export function formatHudStats(stats = {}, liveBitrateMbps = 0) {
  const fps = Math.round(finiteOrZero(stats.fps));
  const bitrateMbps = finiteOrZero(stats.bitrateMbps);
  const liveBitrate = Math.round(finiteOrZero(liveBitrateMbps));
  const rttMs = finiteOrZero(stats.rttMs);
  const decodeMs = finiteOrZero(stats.decodeMs);
  const lossPct = finiteOrZero(stats.lossPct);
  return {
    fps: String(fps),
    bitrate: bitrateMbps.toFixed(1),
    bitrateTarget: String(liveBitrate),
    rttCompact: rttMs.toFixed(0),
    rttExpanded: rttMs.toFixed(1),
    decode: decodeMs.toFixed(1),
    loss: lossPct.toFixed(1),
  };
}

export function createHudStatWidthState() {
  return {
    fps: HUD_STAT_DIGIT_BOUNDS.fps.min,
    bitrate: HUD_STAT_DIGIT_BOUNDS.bitrate.min,
    bitrateTarget: HUD_STAT_DIGIT_BOUNDS.bitrateTarget.min,
    rtt: HUD_STAT_DIGIT_BOUNDS.rtt.min,
    decode: HUD_STAT_DIGIT_BOUNDS.decode.min,
    loss: HUD_STAT_DIGIT_BOUNDS.loss.min,
  };
}

export function updateHudStatWidthState(
  state,
  formatted,
  { configuredBitrateMbps = 0, liveBitrateMbps = 0 } = {}
) {
  if (!state || !formatted) return state;
  const peakTarget = Math.max(finiteOrZero(configuredBitrateMbps), finiteOrZero(liveBitrateMbps));
  const bitrateFloor = peakTarget >= 80 ? 3 : HUD_STAT_DIGIT_BOUNDS.bitrate.min;
  const targetFloor = peakTarget >= 100 ? 3 : HUD_STAT_DIGIT_BOUNDS.bitrateTarget.min;

  state.fps = clampDigits(
    Math.max(state.fps, integerCharLength(formatted.fps)),
    HUD_STAT_DIGIT_BOUNDS.fps
  );
  state.bitrate = clampDigits(
    Math.max(state.bitrate, bitrateFloor, integerCharLength(formatted.bitrate)),
    HUD_STAT_DIGIT_BOUNDS.bitrate
  );
  state.bitrateTarget = clampDigits(
    Math.max(state.bitrateTarget, targetFloor, integerCharLength(formatted.bitrateTarget)),
    HUD_STAT_DIGIT_BOUNDS.bitrateTarget
  );
  state.rtt = clampDigits(
    Math.max(
      state.rtt,
      integerCharLength(formatted.rttCompact),
      integerCharLength(formatted.rttExpanded)
    ),
    HUD_STAT_DIGIT_BOUNDS.rtt
  );
  state.decode = clampDigits(
    Math.max(state.decode, integerCharLength(formatted.decode)),
    HUD_STAT_DIGIT_BOUNDS.decode
  );
  state.loss = clampDigits(
    Math.max(state.loss, integerCharLength(formatted.loss)),
    HUD_STAT_DIGIT_BOUNDS.loss
  );
  return state;
}

export function buildHudStatReserves(
  state,
  { configuredBitrateMbps = 0, liveBitrateMbps = 0 } = {}
) {
  const s = state || createHudStatWidthState();
  const peakTarget = Math.max(finiteOrZero(configuredBitrateMbps), finiteOrZero(liveBitrateMbps));
  const fpsDigits = clampDigits(s.fps, HUD_STAT_DIGIT_BOUNDS.fps);
  const bitrateDigits = clampDigits(
    Math.max(s.bitrate, peakTarget >= 80 ? 3 : HUD_STAT_DIGIT_BOUNDS.bitrate.min),
    HUD_STAT_DIGIT_BOUNDS.bitrate
  );
  const targetDigits = clampDigits(
    Math.max(s.bitrateTarget, peakTarget >= 100 ? 3 : HUD_STAT_DIGIT_BOUNDS.bitrateTarget.min),
    HUD_STAT_DIGIT_BOUNDS.bitrateTarget
  );
  const rttDigits = clampDigits(s.rtt, HUD_STAT_DIGIT_BOUNDS.rtt);
  const decodeDigits = clampDigits(s.decode, HUD_STAT_DIGIT_BOUNDS.decode);
  const lossDigits = clampDigits(s.loss, HUD_STAT_DIGIT_BOUNDS.loss);

  return {
    fps: '8'.repeat(fpsDigits),
    bitrate: `${'8'.repeat(bitrateDigits)}.8`,
    bitrateTarget: '8'.repeat(targetDigits),
    rttCompact: '8'.repeat(rttDigits),
    rttExpanded: `${'8'.repeat(rttDigits)}.8`,
    decode: `${'8'.repeat(decodeDigits)}.8`,
    loss: `${'8'.repeat(lossDigits)}.8`,
  };
}
