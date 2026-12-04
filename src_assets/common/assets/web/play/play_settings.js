import { CURSOR_MODE_REMOTE, normalizeCursorMode } from './cursor_controller.js';

export const PLAY_SETTINGS_STORAGE_KEY = 'lumen.play.settings.v1';
export const HUD_POS_STORAGE_KEY = 'lumen.play.hudPos.v1';

export const HIDPI_SCALE_OPTIONS = [
  { value: 1.0, label: '1.0×', preLabel: '1.0× (Native)' },
  { value: 1.25, label: '1.25×', preLabel: '1.25×' },
  { value: 1.333333, label: '1.33×', preLabel: '1.33× (4:3 Retina)' },
  { value: 1.5, label: '1.5×', preLabel: '1.5×' },
  { value: 1.75, label: '1.75×', preLabel: '1.75×' },
  { value: 2.0, label: '2.0×', preLabel: '2.0× (2× Retina)' },
];

export const RESOLUTION_PRESETS = [
  { value: '1280x720', label: '1280×720 (720p)' },
  { value: '1920x1080', label: '1920×1080 (1080p)' },
  { value: '2560x1080', label: '2560×1080 (21:9)' },
  { value: '2560x1440', label: '2560×1440 (1440p)' },
  { value: '3440x1440', label: '3440×1440 (21:9)' },
  { value: '3840x2160', label: '3840×2160 (4K)' },
];

export const FPS_OPTIONS = [30, 60, 90, 120, 144];
export const PACKETSIZE_OPTIONS = [0, 1024, 1150, 1200, 1392];
export const AUDIO_BITRATE_OPTIONS = [32, 48, 64, 96, 128, 192];
export const AUDIO_PTIME_OPTIONS = [10, 20, 40];
export const SHARPNESS_PRESETS = [0, 0.35, 0.55, 0.75];
export const SCREEN_MODE_OPTIONS = [-1, 0, 1, 2, 3, 4];

export const STICKY_MOD_VKS = {
  cmd: 0x5b,
  ctrl: 0xa2,
  alt: 0xa4,
  shift: 0xa0,
};

export function snapScaleOption(scale) {
  const s = Number(scale) || 1.0;
  const matched = HIDPI_SCALE_OPTIONS.find((opt) => Math.abs(opt.value - s) < 0.015);
  return matched ? matched.value : s;
}

export function formatScaleLabel(scale) {
  const s = Number(scale) || 1.0;
  const matched = HIDPI_SCALE_OPTIONS.find((opt) => Math.abs(opt.value - s) < 0.015);
  return matched ? matched.label : `${s.toFixed(2).replace(/\.?0+$/, '')}×`;
}

export function createDefaultPlayForm({ isCoarsePointer = false } = {}) {
  return {
    appid: 0,
    displayMode: 'windowed',
    resolution: '1920x1080',
    customWidth: 1920,
    customHeight: 1080,
    fps: 60,
    bitrateMbps: 20,
    scale: 1.0,
    codec: 'auto',
    fullRange: true,
    enableAbr: false,
    enableAdaptiveResolution: false,
    forceRelay: false,
    dynamicResize: true,
    useVdd: false,
    customScreenMode: -1,
    rendererMode: 'native',
    sharpness: 0.35,
    scaleMode: 'fit',
    packetsize: 0,
    jitterMode: 'ultra',
    hostAudio: false,
    muteAudio: false,
    audioBitrateKbps: 64,
    audioPacketDurationMs: 20,
    audioVbr: true,
    audioSilenceSuppression: true,
    volume: 100,
    muteOnFocusLoss: false,
    keepAwake: false,
    autoReconnect: true,
    enableMic: false,
    mouseMode: 'desktop',
    cursorMode: CURSOR_MODE_REMOTE,
    hideLocalCursor: true,
    captureShortcuts: 'fullscreen',
    touchMode: isCoarsePointer ? 'ios' : 'direct',
    trackpadSensitivity: 1.5,
    keyboardLift: true,
    swapCtrlMeta: false,
    swapMouseButtons: false,
    reverseScroll: false,
    enableGamepad: true,
    swapGamepadButtons: false,
    enableClipboard: true,
    hudMode: isCoarsePointer ? 'collapsed' : 'expanded',
  };
}

export function normalizePlaySettings(saved, defaults = createDefaultPlayForm()) {
  const out = { ...defaults };
  if (!saved || typeof saved !== 'object') {
    return out;
  }

  if (['windowed', 'fullscreen'].includes(saved.displayMode)) out.displayMode = saved.displayMode;
  if (typeof saved.resolution === 'string') out.resolution = saved.resolution;
  if (typeof saved.customWidth === 'number' && saved.customWidth >= 640 && saved.customWidth <= 7680) {
    out.customWidth = saved.customWidth;
  }
  if (typeof saved.customHeight === 'number' && saved.customHeight >= 360 && saved.customHeight <= 4320) {
    out.customHeight = saved.customHeight;
  }
  if (FPS_OPTIONS.includes(saved.fps)) out.fps = saved.fps;
  if (typeof saved.bitrateMbps === 'number' && saved.bitrateMbps >= 1 && saved.bitrateMbps <= 150) {
    out.bitrateMbps = saved.bitrateMbps;
  }
  if (typeof saved.scale === 'number' && saved.scale >= 1.0 && saved.scale <= 2.0) {
    out.scale = saved.scale;
  }
  if (['auto', 'hevc', 'h264'].includes(saved.codec)) out.codec = saved.codec;
  if (typeof saved.fullRange === 'boolean') out.fullRange = saved.fullRange;
  if (typeof saved.enableAbr === 'boolean') out.enableAbr = saved.enableAbr;
  if (typeof saved.enableAdaptiveResolution === 'boolean') out.enableAdaptiveResolution = saved.enableAdaptiveResolution;
  if (typeof saved.forceRelay === 'boolean') out.forceRelay = saved.forceRelay;
  if (typeof saved.dynamicResize === 'boolean') out.dynamicResize = saved.dynamicResize;
  if (typeof saved.useVdd === 'boolean') out.useVdd = saved.useVdd;
  if (SCREEN_MODE_OPTIONS.includes(saved.customScreenMode)) out.customScreenMode = saved.customScreenMode;
  if (['webgl', 'native'].includes(saved.rendererMode)) out.rendererMode = saved.rendererMode;
  if (
    typeof saved.sharpness === 'number' &&
    Number.isFinite(saved.sharpness) &&
    saved.sharpness >= 0 &&
    saved.sharpness <= 0.75
  ) {
    out.sharpness = Math.round(saved.sharpness * 20) / 20;
  }
  if (['fit', 'native'].includes(saved.scaleMode)) out.scaleMode = saved.scaleMode;
  if (PACKETSIZE_OPTIONS.includes(saved.packetsize)) out.packetsize = saved.packetsize;
  if (['ultra', 'balanced'].includes(saved.jitterMode)) out.jitterMode = saved.jitterMode;
  if (typeof saved.hostAudio === 'boolean') out.hostAudio = saved.hostAudio;
  if (typeof saved.muteAudio === 'boolean') out.muteAudio = saved.muteAudio;
  if (AUDIO_BITRATE_OPTIONS.includes(saved.audioBitrateKbps)) out.audioBitrateKbps = saved.audioBitrateKbps;
  if (AUDIO_PTIME_OPTIONS.includes(saved.audioPacketDurationMs)) out.audioPacketDurationMs = saved.audioPacketDurationMs;
  if (typeof saved.audioVbr === 'boolean') out.audioVbr = saved.audioVbr;
  if (typeof saved.audioSilenceSuppression === 'boolean') out.audioSilenceSuppression = saved.audioSilenceSuppression;
  if (typeof saved.volume === 'number' && saved.volume >= 0 && saved.volume <= 100) out.volume = saved.volume;
  if (typeof saved.muteOnFocusLoss === 'boolean') out.muteOnFocusLoss = saved.muteOnFocusLoss;
  if (typeof saved.keepAwake === 'boolean') out.keepAwake = saved.keepAwake;
  if (typeof saved.autoReconnect === 'boolean') out.autoReconnect = saved.autoReconnect;
  if (typeof saved.enableMic === 'boolean') out.enableMic = saved.enableMic;
  if (['desktop', 'gaming'].includes(saved.mouseMode)) out.mouseMode = saved.mouseMode;
  out.cursorMode = normalizeCursorMode(saved.cursorMode, saved.hideLocalCursor);
  if (typeof saved.hideLocalCursor === 'boolean') out.hideLocalCursor = saved.hideLocalCursor;
  if (['never', 'fullscreen', 'always'].includes(saved.captureShortcuts)) out.captureShortcuts = saved.captureShortcuts;
  if (['ios', 'direct', 'trackpad'].includes(saved.touchMode)) out.touchMode = saved.touchMode;
  if (typeof saved.trackpadSensitivity === 'number' && saved.trackpadSensitivity >= 0.6 && saved.trackpadSensitivity <= 3.0) {
    out.trackpadSensitivity = saved.trackpadSensitivity;
  }
  if (typeof saved.keyboardLift === 'boolean') out.keyboardLift = saved.keyboardLift;
  if (typeof saved.swapCtrlMeta === 'boolean') out.swapCtrlMeta = saved.swapCtrlMeta;
  if (typeof saved.swapMouseButtons === 'boolean') out.swapMouseButtons = saved.swapMouseButtons;
  if (typeof saved.reverseScroll === 'boolean') out.reverseScroll = saved.reverseScroll;
  if (typeof saved.enableGamepad === 'boolean') out.enableGamepad = saved.enableGamepad;
  if (typeof saved.swapGamepadButtons === 'boolean') out.swapGamepadButtons = saved.swapGamepadButtons;
  if (typeof saved.enableClipboard === 'boolean') out.enableClipboard = saved.enableClipboard;
  if (['expanded', 'collapsed', 'icon'].includes(saved.hudMode)) out.hudMode = saved.hudMode;
  if (typeof saved.appid === 'number' && Number.isFinite(saved.appid)) out.appid = saved.appid;

  return out;
}

function resolveStorage(explicitStorage) {
  if (explicitStorage !== undefined) return explicitStorage;
  try {
    return typeof localStorage !== 'undefined' ? localStorage : null;
  } catch (_) {
    return null;
  }
}

export function loadPlaySettings({ storage, isCoarsePointer = false } = {}) {
  const defaults = createDefaultPlayForm({ isCoarsePointer });
  const store = resolveStorage(storage);
  if (!store) return defaults;
  try {
    const raw = store.getItem(PLAY_SETTINGS_STORAGE_KEY);
    if (!raw) return defaults;
    return normalizePlaySettings(JSON.parse(raw), defaults);
  } catch (_) {
    return defaults;
  }
}

export function savePlaySettings(form, { storage } = {}) {
  const store = resolveStorage(storage);
  if (!store) return false;
  try {
    store.setItem(PLAY_SETTINGS_STORAGE_KEY, JSON.stringify({ ...form }));
    return true;
  } catch (_) {
    return false;
  }
}

export function loadHudPosition({ storage } = {}) {
  const fallback = { custom: false, x: 0, y: 10 };
  const store = resolveStorage(storage);
  if (!store) return fallback;
  try {
    const raw = store.getItem(HUD_POS_STORAGE_KEY);
    if (!raw) return fallback;
    const saved = JSON.parse(raw);
    if (
      saved &&
      typeof saved.x === 'number' &&
      typeof saved.y === 'number' &&
      Number.isFinite(saved.x) &&
      Number.isFinite(saved.y)
    ) {
      return { custom: true, x: saved.x, y: saved.y };
    }
  } catch (_) {}
  return fallback;
}

export function saveHudPosition(pos, { storage } = {}) {
  const store = resolveStorage(storage);
  if (!store) return false;
  try {
    if (!pos?.custom) {
      store.removeItem(HUD_POS_STORAGE_KEY);
      return true;
    }
    store.setItem(HUD_POS_STORAGE_KEY, JSON.stringify({ x: Math.round(pos.x), y: Math.round(pos.y) }));
    return true;
  } catch (_) {
    return false;
  }
}

export function clampHudRectPosition({ x, y, width, height, viewportWidth, viewportHeight, pad = 6 }) {
  const maxX = Math.max(pad, viewportWidth - width - pad);
  const maxY = Math.max(pad, viewportHeight - height - pad);
  return {
    x: Math.round(Math.max(pad, Math.min(maxX, x))),
    y: Math.round(Math.max(pad, Math.min(maxY, y))),
  };
}

export function applyServerCapabilitiesToForm(form, serverConfig) {
  if (!form || !serverConfig) return form;
  if (!serverConfig.micEnabled) form.enableMic = false;
  if (!serverConfig.clipboardEnabled) form.enableClipboard = false;
  if (!serverConfig.hasTurnRelay) form.forceRelay = false;
  if (form.codec !== 'auto' && Array.isArray(serverConfig.codecs) && !serverConfig.codecs.includes(form.codec)) {
    form.codec = 'auto';
  }
  if (Array.isArray(serverConfig.apps) && serverConfig.apps.length > 0) {
    const exists = serverConfig.apps.some((a) => a.index === form.appid);
    if (!exists) {
      form.appid = serverConfig.apps[0].index;
    }
  }
  return form;
}

export function computeWindowResolution(width, height, dpr = 1.0) {
  const ratio = Number(dpr) || 1.0;
  const w = Math.max(640, Math.round((Number(width) || 1920) * ratio)) & ~1;
  const h = Math.max(360, Math.round((Number(height) || 1080) * ratio)) & ~1;
  return { width: w, height: h };
}

export function resolveStreamDimensions(form, windowResolution) {
  if (form.resolution === 'window') {
    return {
      width: windowResolution?.width || 1920,
      height: windowResolution?.height || 1080,
    };
  }
  if (form.resolution === 'custom') {
    const cw = Math.max(640, Math.min(7680, Math.round(Number(form.customWidth) || 1920))) & ~1;
    const ch = Math.max(360, Math.min(4320, Math.round(Number(form.customHeight) || 1080))) & ~1;
    return { width: cw, height: ch };
  }
  const [w, h] = String(form.resolution || '').split('x').map((n) => parseInt(n, 10));
  return { width: w || 1920, height: h || 1080 };
}

export function computeLogicalResolution(width, height, scale) {
  const s = Number(scale) || 1.0;
  const w = Number(width) || 0;
  const h = Number(height) || 0;
  if (w <= 0 || h <= 0) return { width: 0, height: 0 };
  const lw = Math.max(320, Math.round(w / s)) & ~1;
  const lh = Math.max(240, Math.round((lw * h) / Math.max(1, w))) & ~1;
  return { width: lw, height: lh };
}

export function mapHudModeToHudState(hudMode) {
  if (hudMode === 'icon') return 'icon';
  if (hudMode === 'collapsed') return 'compact';
  return 'expanded';
}

export function buildConnectOptions(form, serverConfig, { width, height, iceServers, hasTurnRelay }) {
  const bitrateMbps = Math.max(1, Math.min(150, Math.round(Number(form.bitrateMbps) || 20)));
  const caps = serverConfig?.capabilities || {};
  return {
    bitrateMbps,
    options: {
      width,
      height,
      fps: form.fps,
      bitrateKbps: bitrateMbps * 1000,
      scale: caps.hidpiScale ? form.scale : 1.0,
      codec: form.codec,
      appid: form.appid,
      useVdd: caps.virtualDisplay ? Boolean(form.useVdd) : false,
      customScreenMode: caps.virtualDisplay ? form.customScreenMode : -1,
      enableMic: Boolean(form.enableMic && serverConfig?.micEnabled),
      enableClipboard: Boolean(form.enableClipboard && serverConfig?.clipboardEnabled),
      hostAudio: Boolean(form.hostAudio),
      muteAudio: Boolean(form.muteAudio),
      audioBitrateKbps: form.audioBitrateKbps,
      audioPacketDurationMs: form.audioPacketDurationMs,
      audioVbr: Boolean(form.audioVbr),
      audioSilenceSuppression: Boolean(form.audioSilenceSuppression),
      fullRange: Boolean(form.fullRange),
      enableAbr: Boolean(form.enableAbr),
      enableAdaptiveResolution: Boolean(caps.adaptiveResolution && form.enableAdaptiveResolution),
      forceRelay: Boolean(form.forceRelay && hasTurnRelay),
      iceServers: Array.isArray(iceServers) ? iceServers : [],
      packetsize: form.packetsize,
      jitterMode: form.jitterMode,
    },
  };
}

export function createInitialStats() {
  return {
    fps: 0,
    bitrateMbps: 0,
    rttMs: 0,
    decodeMs: 0,
    lossPct: 0,
    jitterMs: 0,
    jitterBufferMs: 0,
    framesDropped: 0,
    nackCount: 0,
    pliCount: 0,
    freezeCount: 0,
    videoWidth: 0,
    videoHeight: 0,
    renderWidth: 0,
    renderHeight: 0,
    iceRoute: '',
    localCandidateType: '',
    remoteCandidateType: '',
    iceProtocol: '',
  };
}

export function resetStats(stats, { keepIceRoute = true } = {}) {
  stats.fps = 0;
  stats.bitrateMbps = 0;
  stats.rttMs = 0;
  stats.decodeMs = 0;
  stats.lossPct = 0;
  stats.jitterMs = 0;
  stats.jitterBufferMs = 0;
  stats.framesDropped = 0;
  stats.nackCount = 0;
  stats.pliCount = 0;
  stats.freezeCount = 0;
  stats.videoWidth = 0;
  stats.videoHeight = 0;
  stats.renderWidth = 0;
  stats.renderHeight = 0;
  if (!keepIceRoute) {
    stats.iceRoute = '';
    stats.localCandidateType = '';
    stats.remoteCandidateType = '';
    stats.iceProtocol = '';
  }
}

export function applySessionStats(stats, sample) {
  if (!sample) return;
  stats.fps = sample.fps;
  stats.bitrateMbps = sample.bitrateMbps || 0;
  stats.rttMs = sample.rttMs;
  stats.decodeMs = sample.decodeMs;
  stats.lossPct = sample.lossPct;
  stats.jitterMs = sample.jitterMs;
  stats.jitterBufferMs = sample.jitterBufferMs || 0;
  stats.framesDropped = sample.framesDropped || 0;
  stats.nackCount = sample.nackCount || 0;
  stats.pliCount = sample.pliCount || 0;
  stats.freezeCount = sample.freezeCount || 0;
  stats.videoWidth = sample.videoWidth || 0;
  stats.videoHeight = sample.videoHeight || 0;
  stats.renderWidth = sample.renderWidth || 0;
  stats.renderHeight = sample.renderHeight || 0;
  stats.iceRoute = sample.iceRoute || '';
  stats.localCandidateType = sample.localCandidateType || '';
  stats.remoteCandidateType = sample.remoteCandidateType || '';
  stats.iceProtocol = sample.iceProtocol || '';
}

export function clampViewportPan({ scale, panX, panY, viewportWidth, viewportHeight }) {
  const w = viewportWidth || 1;
  const h = viewportHeight || 1;
  const maxX = Math.max(0, (w * (scale - 1)) / 2);
  const maxY = Math.max(0, (h * (scale - 1)) / 2);
  return {
    panX: Math.max(-maxX, Math.min(maxX, panX)),
    panY: Math.max(-maxY, Math.min(maxY, panY)),
  };
}

export function computeViewportGesture({ viewport, gesture = {}, viewportWidth, viewportHeight }) {
  const { scaleFactor = 1, panDx = 0, panDy = 0, cx = 0, cy = 0 } = gesture;
  const prevScale = viewport.scale;
  const nextScale = Math.max(1.0, Math.min(4.0, prevScale * scaleFactor));
  if (nextScale <= 1.02) {
    return { scale: 1, panX: 0, panY: 0 };
  }
  const centerX = (viewportWidth || 1) / 2;
  const centerY = (viewportHeight || 1) / 2;
  const ratio = nextScale / prevScale;
  const relX = cx - centerX;
  const relY = cy - centerY;
  const rawPanX = relX - (relX - viewport.panX) * ratio + panDx;
  const rawPanY = relY - (relY - viewport.panY) * ratio + panDy;
  const clamped = clampViewportPan({
    scale: nextScale,
    panX: rawPanX,
    panY: rawPanY,
    viewportWidth,
    viewportHeight,
  });
  return {
    scale: nextScale,
    panX: clamped.panX,
    panY: clamped.panY,
  };
}

export function computeKeyboardLift({
  softKeyboardOpen,
  isStreaming,
  keyboardLiftEnabled,
  layoutHeight,
  visualViewportHeight,
  visualViewportTop = 0,
  baselineHeight,
  anchorY,
  allowFallback = false,
}) {
  if (!softKeyboardOpen || !isStreaming) {
    return { liftY: 0, needsFallbackTimer: false };
  }
  const hasVv = Number.isFinite(visualViewportHeight) && visualViewportHeight > 0;
  const vvH = hasVv ? visualViewportHeight : layoutHeight;
  const vvTop = hasVv ? Number(visualViewportTop) || 0 : 0;
  const fullH = Math.max(baselineHeight || 0, layoutHeight || 0, vvH + vvTop);
  const measuredKb = Math.max(0, fullH - (vvH + vvTop));

  if (!keyboardLiftEnabled) {
    return { liftY: 0, needsFallbackTimer: false };
  }

  let effectiveKbH = measuredKb;
  if (effectiveKbH < 80) {
    if (!allowFallback) {
      return { liftY: null, needsFallbackTimer: true };
    }
    effectiveKbH = Math.round(fullH * 0.36);
  }

  const visibleBottom = hasVv && measuredKb >= 80 ? Math.round(vvTop + vvH) : Math.max(80, fullH - effectiveKbH);
  const safeBottom = Math.max(80, visibleBottom - 10);
  const resolvedAnchorY = Number.isFinite(anchorY) ? anchorY : Math.round(fullH * 0.5);

  if (resolvedAnchorY > safeBottom) {
    const needed = resolvedAnchorY - safeBottom;
    const maxLift = Math.max(0, effectiveKbH);
    return { liftY: -Math.min(needed, maxLift), needsFallbackTimer: false };
  }
  return { liftY: 0, needsFallbackTimer: false };
}
