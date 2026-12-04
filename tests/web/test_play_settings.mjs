import assert from 'node:assert/strict';
import test from 'node:test';
import {
  HIDPI_SCALE_OPTIONS,
  HUD_POS_STORAGE_KEY,
  PLAY_SETTINGS_STORAGE_KEY,
  applyServerCapabilitiesToForm,
  applySessionStats,
  buildConnectOptions,
  clampHudRectPosition,
  clampViewportPan,
  computeKeyboardLift,
  computeLogicalResolution,
  computeViewportGesture,
  computeWindowResolution,
  createDefaultPlayForm,
  createInitialStats,
  formatScaleLabel,
  loadHudPosition,
  loadPlaySettings,
  mapHudModeToHudState,
  normalizePlaySettings,
  resetStats,
  resolveStreamDimensions,
  saveHudPosition,
  savePlaySettings,
  snapScaleOption,
} from '../../src_assets/common/assets/web/play/play_settings.js';

function createMemoryStorage() {
  const map = new Map();
  return {
    getItem: (k) => (map.has(k) ? map.get(k) : null),
    setItem: (k, v) => map.set(k, String(v)),
    removeItem: (k) => map.delete(k),
    raw: map,
  };
}

test('createDefaultPlayForm adapts touchMode and hudMode to pointer coarseness', () => {
  const desktop = createDefaultPlayForm({ isCoarsePointer: false });
  assert.equal(desktop.touchMode, 'direct');
  assert.equal(desktop.hudMode, 'expanded');
  assert.equal(desktop.bitrateMbps, 20);
  assert.equal(desktop.fps, 60);

  const mobile = createDefaultPlayForm({ isCoarsePointer: true });
  assert.equal(mobile.touchMode, 'ios');
  assert.equal(mobile.hudMode, 'collapsed');
});

test('normalizePlaySettings validates ranges, rounds sharpness, migrates cursorMode, and ignores invalid fields', () => {
  const defaults = createDefaultPlayForm({ isCoarsePointer: false });
  const normalized = normalizePlaySettings(
    {
      displayMode: 'fullscreen',
      resolution: '2560x1440',
      customWidth: 99999, // invalid -> default
      customHeight: 1440,
      fps: 120,
      bitrateMbps: 85,
      scale: 1.5,
      codec: 'hevc',
      fullRange: false,
      enableAbr: true,
      enableAdaptiveResolution: true,
      forceRelay: true,
      dynamicResize: false,
      useVdd: true,
      customScreenMode: 3,
      rendererMode: 'webgl',
      sharpness: 0.37, // rounds to nearest 0.05 -> 0.35
      scaleMode: 'native',
      packetsize: 1150,
      jitterMode: 'balanced',
      audioBitrateKbps: 128,
      audioPacketDurationMs: 10,
      volume: 74,
      hideLocalCursor: false, // migrates cursorMode to 'local' when cursorMode missing
      captureShortcuts: 'always',
      touchMode: 'trackpad',
      trackpadSensitivity: 2.2,
      hudMode: 'icon',
      appid: 42,
    },
    defaults
  );

  assert.equal(normalized.displayMode, 'fullscreen');
  assert.equal(normalized.resolution, '2560x1440');
  assert.equal(normalized.customWidth, defaults.customWidth);
  assert.equal(normalized.customHeight, 1440);
  assert.equal(normalized.fps, 120);
  assert.equal(normalized.bitrateMbps, 85);
  assert.equal(normalized.scale, 1.5);
  assert.equal(normalized.codec, 'hevc');
  assert.equal(normalized.fullRange, false);
  assert.equal(normalized.useVdd, true);
  assert.equal(normalized.customScreenMode, 3);
  assert.equal(normalized.rendererMode, 'webgl');
  assert.equal(normalized.sharpness, 0.35);
  assert.equal(normalized.scaleMode, 'native');
  assert.equal(normalized.packetsize, 1150);
  assert.equal(normalized.jitterMode, 'balanced');
  assert.equal(normalized.audioBitrateKbps, 128);
  assert.equal(normalized.audioPacketDurationMs, 10);
  assert.equal(normalized.volume, 74);
  assert.equal(normalized.cursorMode, 'local');
  assert.equal(normalized.hideLocalCursor, false);
  assert.equal(normalized.captureShortcuts, 'always');
  assert.equal(normalized.touchMode, 'trackpad');
  assert.equal(normalized.trackpadSensitivity, 2.2);
  assert.equal(normalized.hudMode, 'icon');
  assert.equal(normalized.appid, 42);

  // Rejects out-of-range / bogus values cleanly
  const rejected = normalizePlaySettings(
    {
      fps: 75,
      bitrateMbps: 500,
      scale: 4.0,
      codec: 'vp9',
      customScreenMode: 99,
      sharpness: 1.5,
      packetsize: 9999,
      audioBitrateKbps: 512,
      audioPacketDurationMs: 60,
      volume: -10,
      trackpadSensitivity: 9.0,
      appid: Number.NaN,
    },
    defaults
  );
  assert.equal(rejected.fps, defaults.fps);
  assert.equal(rejected.bitrateMbps, defaults.bitrateMbps);
  assert.equal(rejected.scale, defaults.scale);
  assert.equal(rejected.codec, defaults.codec);
  assert.equal(rejected.customScreenMode, defaults.customScreenMode);
  assert.equal(rejected.sharpness, defaults.sharpness);
  assert.equal(rejected.packetsize, defaults.packetsize);
  assert.equal(rejected.audioBitrateKbps, defaults.audioBitrateKbps);
  assert.equal(rejected.audioPacketDurationMs, defaults.audioPacketDurationMs);
  assert.equal(rejected.volume, defaults.volume);
  assert.equal(rejected.trackpadSensitivity, defaults.trackpadSensitivity);
  assert.equal(rejected.appid, defaults.appid);
});

test('loadPlaySettings / savePlaySettings and loadHudPosition / saveHudPosition round-trip and survive corruption', () => {
  const storage = createMemoryStorage();
  const form = createDefaultPlayForm();
  form.bitrateMbps = 45;
  form.fps = 144;
  assert.equal(savePlaySettings(form, { storage }), true);
  const loaded = loadPlaySettings({ storage });
  assert.equal(loaded.bitrateMbps, 45);
  assert.equal(loaded.fps, 144);

  storage.setItem(PLAY_SETTINGS_STORAGE_KEY, '{corrupt json');
  const recovered = loadPlaySettings({ storage });
  assert.equal(recovered.bitrateMbps, 20);

  assert.deepEqual(loadHudPosition({ storage }), { custom: false, x: 0, y: 10 });
  assert.equal(saveHudPosition({ custom: true, x: 120.6, y: 34.2 }, { storage }), true);
  assert.deepEqual(loadHudPosition({ storage }), { custom: true, x: 121, y: 34 });

  assert.equal(saveHudPosition({ custom: false, x: 0, y: 10 }, { storage }), true);
  assert.equal(storage.getItem(HUD_POS_STORAGE_KEY), null);
  assert.deepEqual(loadHudPosition({ storage }), { custom: false, x: 0, y: 10 });

  storage.setItem(HUD_POS_STORAGE_KEY, JSON.stringify({ x: 'bad', y: 10 }));
  assert.deepEqual(loadHudPosition({ storage }), { custom: false, x: 0, y: 10 });
});

test('snapScaleOption and formatScaleLabel handle preset tolerance and custom scales', () => {
  assert.equal(snapScaleOption(1.33), HIDPI_SCALE_OPTIONS[2].value);
  assert.equal(formatScaleLabel(1.333333), '1.33×');
  assert.equal(formatScaleLabel(1.6), '1.6×');
  assert.equal(formatScaleLabel(0), '1.0×');
});

test('applyServerCapabilitiesToForm disables unsupported options and reconciles codec & appid', () => {
  const form = createDefaultPlayForm();
  form.enableMic = true;
  form.enableClipboard = true;
  form.forceRelay = true;
  form.codec = 'hevc';
  form.appid = 999;

  applyServerCapabilitiesToForm(form, {
    micEnabled: false,
    clipboardEnabled: false,
    hasTurnRelay: false,
    codecs: ['h264'],
    apps: [{ index: 1, name: 'Desktop' }, { index: 2, name: 'Steam' }],
  });

  assert.equal(form.enableMic, false);
  assert.equal(form.enableClipboard, false);
  assert.equal(form.forceRelay, false);
  assert.equal(form.codec, 'auto');
  assert.equal(form.appid, 1);
});

test('resolution, HiDPI logical preview, and buildConnectOptions respect capabilities gating', () => {
  assert.deepEqual(computeWindowResolution(1281, 721, 2), { width: 2562, height: 1442 });
  assert.deepEqual(resolveStreamDimensions({ resolution: 'window' }, { width: 1920, height: 1080 }), {
    width: 1920,
    height: 1080,
  });
  assert.deepEqual(
    resolveStreamDimensions({ resolution: 'custom', customWidth: 1921, customHeight: 1081 }, { width: 800, height: 600 }),
    { width: 1920, height: 1080 }
  );
  assert.deepEqual(resolveStreamDimensions({ resolution: '2560x1440' }, { width: 800, height: 600 }), {
    width: 2560,
    height: 1440,
  });
  assert.deepEqual(computeLogicalResolution(3840, 2160, 2.0), { width: 1920, height: 1080 });
  assert.equal(mapHudModeToHudState('icon'), 'icon');
  assert.equal(mapHudModeToHudState('collapsed'), 'compact');
  assert.equal(mapHudModeToHudState('expanded'), 'expanded');

  const form = createDefaultPlayForm();
  form.bitrateMbps = 200; // clamped to 150
  form.scale = 1.5;
  form.useVdd = true;
  form.customScreenMode = 3;
  form.enableAdaptiveResolution = true;
  form.enableMic = true;
  form.enableClipboard = true;
  form.forceRelay = true;

  const winBuilt = buildConnectOptions(
    form,
    {
      micEnabled: true,
      clipboardEnabled: false,
      capabilities: {
        hidpiScale: false,
        virtualDisplay: true,
        adaptiveResolution: false,
      },
    },
    { width: 2560, height: 1440, iceServers: [{ urls: 'turn:example.com' }], hasTurnRelay: true }
  );
  assert.equal(winBuilt.bitrateMbps, 150);
  assert.equal(winBuilt.options.bitrateKbps, 150000);
  assert.equal(winBuilt.options.scale, 1.0);
  assert.equal(winBuilt.options.useVdd, true);
  assert.equal(winBuilt.options.customScreenMode, 3);
  assert.equal(winBuilt.options.enableAdaptiveResolution, false);
  assert.equal(winBuilt.options.enableMic, true);
  assert.equal(winBuilt.options.enableClipboard, false);
  assert.equal(winBuilt.options.forceRelay, true);
});

test('stats helpers, HUD clamping, viewport gesture, and keyboard lift math behave accurately', () => {
  const stats = createInitialStats();
  applySessionStats(stats, {
    fps: 59.9,
    bitrateMbps: 18.5,
    rttMs: 4.2,
    decodeMs: 1.5,
    lossPct: 0.1,
    jitterMs: 0.4,
    jitterBufferMs: 2.1,
    framesDropped: 3,
    nackCount: 2,
    pliCount: 1,
    freezeCount: 0,
    videoWidth: 1920,
    videoHeight: 1080,
    renderWidth: 1920,
    renderHeight: 1080,
    iceRoute: 'direct',
    localCandidateType: 'host',
    remoteCandidateType: 'host',
    iceProtocol: 'udp',
  });
  assert.equal(stats.fps, 59.9);
  assert.equal(stats.iceRoute, 'direct');

  resetStats(stats);
  assert.equal(stats.fps, 0);
  assert.equal(stats.videoWidth, 0);
  assert.equal(stats.iceRoute, 'direct');

  assert.deepEqual(
    clampHudRectPosition({ x: -50, y: 900, width: 200, height: 40, viewportWidth: 1000, viewportHeight: 800, pad: 6 }),
    { x: 6, y: 754 }
  );

  assert.deepEqual(
    clampViewportPan({ scale: 2, panX: 999, panY: -999, viewportWidth: 1000, viewportHeight: 600 }),
    { panX: 500, panY: -300 }
  );

  const zoomed = computeViewportGesture({
    viewport: { scale: 1, panX: 0, panY: 0 },
    gesture: { scaleFactor: 2, panDx: 10, panDy: -10, cx: 500, cy: 300 },
    viewportWidth: 1000,
    viewportHeight: 600,
  });
  assert.equal(zoomed.scale, 2);
  assert.equal(zoomed.panX, 10);
  assert.equal(zoomed.panY, -10);

  const unzoomed = computeViewportGesture({
    viewport: zoomed,
    gesture: { scaleFactor: 0.4, cx: 500, cy: 300 },
    viewportWidth: 1000,
    viewportHeight: 600,
  });
  assert.deepEqual(unzoomed, { scale: 1, panX: 0, panY: 0 });

  assert.deepEqual(
    computeKeyboardLift({
      softKeyboardOpen: true,
      isStreaming: true,
      keyboardLiftEnabled: true,
      layoutHeight: 844,
      visualViewportHeight: 844,
      baselineHeight: 844,
      anchorY: 700,
      allowFallback: false,
    }),
    { liftY: null, needsFallbackTimer: true }
  );

  const lifted = computeKeyboardLift({
    softKeyboardOpen: true,
    isStreaming: true,
    keyboardLiftEnabled: true,
    layoutHeight: 844,
    visualViewportHeight: 500,
    visualViewportTop: 0,
    baselineHeight: 844,
    anchorY: 620,
    allowFallback: false,
  });
  assert.equal(lifted.needsFallbackTimer, false);
  assert.equal(lifted.liftY, -130);
});
