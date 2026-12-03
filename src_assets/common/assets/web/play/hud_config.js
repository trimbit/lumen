/**
 * Customizable HUD toolbar model, presets, and persistence for Lumen Web Play (/play).
 */

export const HUD_CONFIG_STORAGE_KEY = 'lumen.play.hudConfig.v1';

export const HUD_SCALE_MIN = 0.7;
export const HUD_SCALE_MAX = 1.35;
export const HUD_SCALE_STEP = 0.05;

export const HUD_OPACITY_MIN = 0.2;
export const HUD_OPACITY_MAX = 1.0;
export const HUD_OPACITY_STEP = 0.05;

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

export function createDefaultHudConfig() {
  const stats = {};
  for (const item of HUD_STAT_ITEMS) {
    stats[item.id] = item.defaultVisible;
  }

  const visibleButtons = {};
  for (const item of HUD_BUTTON_ITEMS) {
    visibleButtons[item.id] = item.defaultVisible;
  }

  return {
    scale: 1.0,
    opacity: 0.95,
    hoverOpaque: true,
    backdropBlur: true,
    showGrip: true,
    showStatusDot: true,
    showBitrateTarget: true,
    stats,
    buttonOrder: [...ALL_BUTTON_IDS],
    visibleButtons,
  };
}

export const HUD_PRESETS = [
  {
    id: 'full',
    i18nKey: 'play.hud_preset_full',
    build: () => createDefaultHudConfig(),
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

export function normalizeHudConfig(raw) {
  const defaults = createDefaultHudConfig();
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
    hoverOpaque: typeof raw.hoverOpaque === 'boolean' ? raw.hoverOpaque : defaults.hoverOpaque,
    backdropBlur: typeof raw.backdropBlur === 'boolean' ? raw.backdropBlur : defaults.backdropBlur,
    showGrip: typeof raw.showGrip === 'boolean' ? raw.showGrip : defaults.showGrip,
    showStatusDot: typeof raw.showStatusDot === 'boolean' ? raw.showStatusDot : defaults.showStatusDot,
    showBitrateTarget: typeof raw.showBitrateTarget === 'boolean' ? raw.showBitrateTarget : defaults.showBitrateTarget,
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

export function loadHudConfig(storage = typeof localStorage !== 'undefined' ? localStorage : null) {
  if (!storage) return createDefaultHudConfig();
  try {
    const raw = storage.getItem(HUD_CONFIG_STORAGE_KEY);
    if (!raw) return createDefaultHudConfig();
    return normalizeHudConfig(JSON.parse(raw));
  } catch (_) {
    return createDefaultHudConfig();
  }
}

export function saveHudConfig(config, storage = typeof localStorage !== 'undefined' ? localStorage : null) {
  if (!storage) return;
  try {
    const normalized = normalizeHudConfig(config);
    storage.setItem(HUD_CONFIG_STORAGE_KEY, JSON.stringify(normalized));
  } catch (_) {}
}

export function applyHudPreset(target, presetId) {
  const preset = HUD_PRESETS.find((p) => p.id === presetId);
  if (!preset) return false;
  const next = preset.build();
  target.scale = next.scale;
  target.opacity = next.opacity;
  target.hoverOpaque = next.hoverOpaque;
  target.backdropBlur = next.backdropBlur;
  target.showGrip = next.showGrip;
  target.showStatusDot = next.showStatusDot;
  target.showBitrateTarget = next.showBitrateTarget;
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

export function hasAnyVisibleStat(config) {
  if (!config || !config.stats) return false;
  return ALL_STAT_IDS.some((id) => Boolean(config.stats[id]));
}
