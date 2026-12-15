import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import test from 'node:test';
import { fileURLToPath } from 'node:url';
import {
  CLIENT_ID_STORAGE_KEY,
  WebRtcStreamSession,
  buildOfferPayload,
  evaluateRuntimeDecoderStall,
  getOrCreateClientId,
  normalizeHostDisplays,
  normalizeServerCapabilities,
  preferVideoCodec,
  resolveJitterBufferTarget,
  resolveStatsPollingIntervalMs,
  setCsrfHeadersProvider,
  waitForIceGathering,
} from '../../src_assets/common/assets/web/play/webrtc_session.js';
import { StreamInputHandler } from '../../src_assets/common/assets/web/play/input_handler.js';
import { WebGlVideoRenderer } from '../../src_assets/common/assets/web/play/webgl_renderer.js';

test('resolveStatsPollingIntervalMs adapts between 1Hz active and 5s idle', () => {
  assert.equal(resolveStatsPollingIntervalMs({ uiVisible: true, abrActive: false, jitterMode: 'ultra' }), 1000);
  assert.equal(resolveStatsPollingIntervalMs({ uiVisible: false, abrActive: true, jitterMode: 'ultra' }), 1000);
  assert.equal(resolveStatsPollingIntervalMs({ uiVisible: false, abrActive: false, jitterMode: 'balanced' }), 1000);
  assert.equal(resolveStatsPollingIntervalMs({ uiVisible: false, abrActive: false, jitterMode: 'ultra' }), 5000);
});

test('WebRtcStreamSession enforces SCTP maxMessageSize & bufferedAmount on control JSON', () => {
  const sent = [];
  const session = new WebRtcStreamSession();
  session.pc = { sctp: { maxMessageSize: 1024 } };
  session.controlChannel = {
    readyState: 'open',
    bufferedAmount: 0,
    send(data) {
      sent.push(data);
    },
  };

  assert.equal(session.sendClipboardText('hello'), true);
  assert.equal(sent.length, 1);

  assert.equal(session.sendClipboardPng('A'.repeat(2048)), false);
  assert.equal(sent.length, 1);

  session.controlChannel.bufferedAmount = 2 * 1024 * 1024;
  assert.equal(session.sendControlJson({ type: 'idr' }), false);
  assert.equal(sent.length, 1);
});

test('resolveJitterBufferTarget elevates balanced buffer on zero-loss RTT spikes and holds for clean window', () => {
  // Baseline clean 10ms RTT settles to 20ms after hold window.
  let state = resolveJitterBufferTarget({
    jitterMode: 'balanced',
    lossPct: 0,
    rttMs: 10,
    jitterMs: 1,
    baselineRttMs: null,
    now: 1000,
    cleanSinceMs: null,
  });
  assert.equal(state.nextBaselineRttMs, 10);
  assert.equal(state.targetMs, null);

  state = resolveJitterBufferTarget({
    jitterMode: 'balanced',
    lossPct: 0,
    rttMs: 10,
    jitterMs: 1,
    baselineRttMs: state.nextBaselineRttMs,
    now: 4100,
    cleanSinceMs: state.nextCleanSinceMs,
  });
  assert.equal(state.targetMs, 20);

  // Sudden Wi-Fi scan RTT spike (10ms -> 70ms) with 0% loss raises balanced target above 20ms.
  const spike = resolveJitterBufferTarget({
    jitterMode: 'balanced',
    lossPct: 0,
    rttMs: 70,
    jitterMs: 1,
    baselineRttMs: state.nextBaselineRttMs,
    now: 4600,
    cleanSinceMs: state.nextCleanSinceMs,
  });
  assert.ok(spike.targetMs >= 50 && spike.targetMs <= 60, `expected elevated target, got ${spike.targetMs}`);
  assert.equal(spike.nextCleanSinceMs, null);

  // Returning to 10ms RTT holds elevated buffer during the 3s clean window, then relaxes back to 20ms.
  const recoverEarly = resolveJitterBufferTarget({
    jitterMode: 'balanced',
    lossPct: 0,
    rttMs: 10,
    jitterMs: 1,
    baselineRttMs: spike.nextBaselineRttMs,
    now: 5100,
    cleanSinceMs: spike.nextCleanSinceMs,
  });
  assert.equal(recoverEarly.targetMs, null);

  const recoverSettled = resolveJitterBufferTarget({
    jitterMode: 'balanced',
    lossPct: 0,
    rttMs: 10,
    jitterMs: 1,
    baselineRttMs: recoverEarly.nextBaselineRttMs,
    now: 8200,
    cleanSinceMs: recoverEarly.nextCleanSinceMs,
  });
  assert.equal(recoverSettled.targetMs, 20);

  // Ultra mode keeps 0ms when loss is 0% even on RTT spike.
  const ultraSpike = resolveJitterBufferTarget({
    jitterMode: 'ultra',
    lossPct: 0,
    rttMs: 70,
    jitterMs: 1,
    baselineRttMs: 10,
    now: 4000,
    cleanSinceMs: 500,
  });
  assert.equal(ultraSpike.targetMs, 0);
});

test('WebRtcStreamSession disconnect({ beacon: true }) uses keepalive fetch with CSRF header', async () => {
  const fetchCalls = [];
  const prevDoc = globalThis.document;
  const prevWin = globalThis.window;
  const prevFetch = globalThis.fetch;

  globalThis.document = { cookie: '__Host-sunshine_csrf=csrf-secret-123' };
  globalThis.window = { location: { port: '47990' } };
  globalThis.fetch = async (url, init) => {
    fetchCalls.push({ url, init });
    return { ok: true };
  };

  try {
    const session = new WebRtcStreamSession();
    session.sessionId = 'sess-beacon-1';
    await session.disconnect({ beacon: true, notifyServer: true });
    assert.equal(fetchCalls.length, 1);
    assert.equal(fetchCalls[0].url, '/api/webrtc/stop');
    assert.equal(fetchCalls[0].init.method, 'POST');
    assert.equal(fetchCalls[0].init.keepalive, true);
    assert.equal(fetchCalls[0].init.headers['X-CSRF-Token'], 'csrf-secret-123');
    assert.equal(JSON.parse(fetchCalls[0].init.body).sessionId, 'sess-beacon-1');

    // Custom CSRF provider overrides cookie extraction (used by Win shell).
    setCsrfHeadersProvider(() => ({ 'X-CSRF-Token': 'provider-token-456' }));
    const session2 = new WebRtcStreamSession();
    session2.sessionId = 'sess-beacon-2';
    await session2.disconnect({ beacon: true, notifyServer: true });
    assert.equal(fetchCalls.length, 2);
    assert.equal(fetchCalls[1].init.headers['X-CSRF-Token'], 'provider-token-456');

    // Without CSRF cookie or provider (e.g. Mac), no X-CSRF-Token header is injected.
    setCsrfHeadersProvider(null);
    globalThis.document = { cookie: '' };
    const session3 = new WebRtcStreamSession();
    session3.sessionId = 'sess-beacon-3';
    await session3.disconnect({ beacon: true, notifyServer: true });
    assert.equal(fetchCalls.length, 3);
    assert.equal(fetchCalls[2].init.headers['X-CSRF-Token'], undefined);
  } finally {
    setCsrfHeadersProvider(null);
    if (prevDoc === undefined) delete globalThis.document;
    else globalThis.document = prevDoc;
    if (prevWin === undefined) delete globalThis.window;
    else globalThis.window = prevWin;
    globalThis.fetch = prevFetch;
  }
});

test('StreamInputHandler iOS mode allows pinching back down when already zoomed', () => {
  const gestures = [];
  const sent = [];
  const handler = new StreamInputHandler({
    targetEl: {},
    videoEl: {
      videoWidth: 1920,
      videoHeight: 1080,
      getBoundingClientRect: () => ({ left: 0, top: 0, width: 1000, height: 500 }),
    },
    session: { sendControlBinary: (b) => sent.push(b), sendMotionBinary: () => {} },
    onViewportGesture: (g) => gestures.push(g),
    getViewportScale: () => 2.0,
    options: { touchMode: 'ios' },
  });

  const makeTouchEvent = (type, pts) => ({
    type,
    target: {},
    preventDefault() {},
    touches: pts,
    changedTouches: pts,
  });

  handler._handleTouchStart(
    makeTouchEvent('touchstart', [
      { identifier: 1, clientX: 200, clientY: 200, target: {} },
      { identifier: 2, clientX: 400, clientY: 200, target: {} },
    ])
  );
  handler._handleTouchMove(
    makeTouchEvent('touchmove', [
      { identifier: 1, clientX: 240, clientY: 200, target: {} },
      { identifier: 2, clientX: 360, clientY: 200, target: {} },
    ])
  );

  assert.equal(gestures.length, 1);
  assert.ok(gestures[0].scaleFactor < 1, `expected scaleFactor < 1 when pinching in, got ${gestures[0].scaleFactor}`);
});

test('StreamInputHandler handles touchcancel without synthetic clicks and preserves mouseup after touch', () => {
  const sent = [];
  const shortcuts = [];
  const handler = new StreamInputHandler({
    targetEl: {},
    videoEl: {
      videoWidth: 1920,
      videoHeight: 1080,
      getBoundingClientRect: () => ({ left: 0, top: 0, width: 1000, height: 500 }),
    },
    session: { sendControlBinary: (b) => sent.push(b), sendMotionBinary: () => {} },
    onShortcut: (a) => shortcuts.push(a),
    options: { touchMode: 'trackpad' },
  });

  // Two-finger touchcancel must NOT emit right click
  handler._handleTouchStart({
    type: 'touchstart',
    target: {},
    preventDefault() {},
    touches: [
      { identifier: 1, clientX: 100, clientY: 100, target: {} },
      { identifier: 2, clientX: 150, clientY: 100, target: {} },
    ],
    changedTouches: [],
  });
  handler._handleTouchEnd({
    type: 'touchcancel',
    target: {},
    preventDefault() {},
    touches: [],
    changedTouches: [],
  });
  assert.equal(sent.length, 0);
  assert.equal(shortcuts.length, 0);

  // mouseup must release held mouse button even within 500ms of lastTouchTime
  handler.pressedMouseButtons.add(1);
  handler.lastTouchTime = performance.now();
  handler._handleMouseUp({ button: 0, preventDefault() {} });
  assert.equal(handler.pressedMouseButtons.size, 0);
  assert.equal(sent.length, 1);

  // Pen pressure=0 maps to 0.01 (not 0.5) and rotation stays strictly in 0..359
  sent.length = 0;
  handler._sendPenFromPointerEvent(
    { clientX: 500, clientY: 250, buttons: 1, pressure: 0, tiltX: 45, tiltY: -0.01 },
    0x01
  );
  assert.equal(sent.length, 1);
  const view = new DataView(sent[0].buffer, sent[0].byteOffset, sent[0].byteLength);
  assert.ok(Math.abs(view.getFloat32(20, true) - 0.01) < 1e-6);
  const rot = view.getUint16(24, true);
  assert.ok(rot >= 0 && rot < 360, `rotation out of 0..359: ${rot}`);
});

test('WebGlVideoRenderer avoids per-frame layout reflow and falls back after repeated render errors', () => {
  let layoutReads = 0;
  const listeners = new Map();
  let texCalls = 0;
  let shouldThrow = false;
  const fallbacks = [];

  const mockGl = {
    VERTEX_SHADER: 1,
    FRAGMENT_SHADER: 2,
    COMPILE_STATUS: 3,
    LINK_STATUS: 4,
    TEXTURE_2D: 5,
    TEXTURE_WRAP_S: 6,
    TEXTURE_WRAP_T: 7,
    TEXTURE_MIN_FILTER: 8,
    TEXTURE_MAG_FILTER: 9,
    CLAMP_TO_EDGE: 10,
    LINEAR: 11,
    TEXTURE0: 12,
    RGBA: 13,
    UNSIGNED_BYTE: 14,
    TRIANGLES: 15,
    createShader: () => ({}),
    shaderSource() {},
    compileShader() {},
    getShaderParameter: () => true,
    deleteShader() {},
    createProgram: () => ({}),
    attachShader() {},
    linkProgram() {},
    getProgramParameter: () => true,
    deleteProgram() {},
    createTexture: () => ({}),
    bindTexture() {},
    texParameteri() {},
    deleteTexture() {},
    getUniformLocation: (_, name) => name,
    viewport() {},
    useProgram() {},
    activeTexture() {},
    texImage2D() {
      texCalls += 1;
      if (shouldThrow) throw new Error('tex failure');
    },
    uniform1i() {},
    uniform2f() {},
    uniform1f() {},
    drawArrays() {},
  };

  const videoEl = {
    videoWidth: 1920,
    videoHeight: 1080,
    readyState: 4,
    getBoundingClientRect() {
      layoutReads += 1;
      return { left: 0, top: 0, width: 960, height: 540 };
    },
    addEventListener(name, fn) {
      listeners.set(`v:${name}`, fn);
    },
    removeEventListener(name) {
      listeners.delete(`v:${name}`);
    },
    requestVideoFrameCallback() {
      return 1;
    },
    cancelVideoFrameCallback() {},
  };

  const canvasEl = {
    width: 0,
    height: 0,
    style: { left: '', top: '', width: '', height: '' },
    offsetParent: {
      getBoundingClientRect: () => ({ left: 0, top: 0 }),
    },
    getContext: () => mockGl,
    addEventListener(name, fn) {
      listeners.set(`c:${name}`, fn);
    },
    removeEventListener(name) {
      listeners.delete(`c:${name}`);
    },
  };

  const renderer = new WebGlVideoRenderer({
    videoEl,
    canvasEl,
    onFallback: (reason) => fallbacks.push(reason),
  });

  assert.equal(renderer.start(), true);
  const readsAfterStart = layoutReads;
  renderer.renderOnce();
  renderer.renderOnce();
  renderer.renderOnce();
  assert.equal(layoutReads, readsAfterStart, 'steady-state renderOnce must not trigger layout reflow');
  assert.equal(texCalls, 3);

  shouldThrow = true;
  renderer.renderOnce();
  renderer.renderOnce();
  assert.equal(fallbacks.length, 0);
  renderer.renderOnce();
  assert.equal(fallbacks.length, 1);
  assert.equal(renderer.running, false);
});

test('WebRtcStreamSession.ensureVideoPlayback falls back to muted play on autoplay NotAllowedError', async () => {
  let mutedCallbackCount = 0;
  let playAttempts = 0;
  const session = new WebRtcStreamSession({
    onAutoplayMuted: () => {
      mutedCallbackCount += 1;
    },
  });

  const videoEl = {
    srcObject: { id: 'stream-1' },
    muted: false,
    play() {
      playAttempts += 1;
      if (!this.muted) {
        const err = new Error('The request is not allowed by the user agent');
        err.name = 'NotAllowedError';
        return Promise.reject(err);
      }
      return Promise.resolve();
    },
  };

  session.videoEl = videoEl;
  const ok = await session.ensureVideoPlayback();
  assert.equal(ok, true);
  assert.equal(playAttempts, 2);
  assert.equal(videoEl.muted, true);
  assert.equal(mutedCallbackCount, 1);
});

test('waitForIceGathering settles early on usable candidates without waiting full timeout', async () => {
  const createMockPc = () => {
    const listeners = new Map();
    return {
      iceGatheringState: 'gathering',
      addEventListener(type, fn) {
        if (!listeners.has(type)) listeners.set(type, new Set());
        listeners.get(type).add(fn);
      },
      removeEventListener(type, fn) {
        listeners.get(type)?.delete(fn);
      },
      emit(type, event) {
        for (const fn of listeners.get(type) || []) fn(event);
      },
      listenerCount(type) {
        return listeners.get(type)?.size || 0;
      },
    };
  };

  // 1. Direct/LAN mode settles shortly after an IP host candidate arrives
  const lanPc = createMockPc();
  const lanStart = Date.now();
  const lanPromise = waitForIceGathering(lanPc, 1200, { hasExternalIce: false, hasTurn: false, forceRelay: false });
  lanPc.emit('icecandidate', {
    candidate: { candidate: 'candidate:1 1 UDP 2122252543 192.168.1.10 54321 typ host' },
  });
  await lanPromise;
  const lanElapsed = Date.now() - lanStart;
  assert.ok(lanElapsed < 600, `expected early host settle (<600ms), got ${lanElapsed}ms`);
  assert.equal(lanPc.listenerCount('icecandidate'), 0);

  // 2. External STUN mode ignores host-only and settles early after srflx
  const stunPc = createMockPc();
  const stunStart = Date.now();
  const stunPromise = waitForIceGathering(stunPc, 2000, { hasExternalIce: true, hasTurn: false, forceRelay: false });
  stunPc.emit('icecandidate', {
    candidate: { candidate: 'candidate:1 1 UDP 2122252543 192.168.1.10 54321 typ host' },
  });
  await new Promise((r) => setTimeout(r, 40));
  stunPc.emit('icecandidate', {
    candidate: { candidate: 'candidate:2 1 UDP 1686052607 203.0.113.5 60000 typ srflx raddr 192.168.1.10 rport 54321' },
  });
  await stunPromise;
  const stunElapsed = Date.now() - stunStart;
  assert.ok(stunElapsed < 700, `expected early srflx settle (<700ms), got ${stunElapsed}ms`);
  assert.equal(stunPc.listenerCount('icecandidate'), 0);

  // 3. forceRelay ignores host/srflx and settles early only after relay arrives
  const relayPc = createMockPc();
  const relayStart = Date.now();
  const relayPromise = waitForIceGathering(relayPc, 2000, { hasExternalIce: true, hasTurn: true, forceRelay: true });
  relayPc.emit('icecandidate', {
    candidate: { candidate: 'candidate:1 1 UDP 2122252543 192.168.1.10 54321 typ host' },
  });
  relayPc.emit('icecandidate', {
    candidate: { candidate: 'candidate:2 1 UDP 1686052607 203.0.113.5 60000 typ srflx raddr 192.168.1.10 rport 54321' },
  });
  await new Promise((r) => setTimeout(r, 40));
  relayPc.emit('icecandidate', {
    candidate: { candidate: 'candidate:3 1 UDP 41885439 198.51.100.2 49152 typ relay raddr 203.0.113.5 rport 60000' },
  });
  await relayPromise;
  const relayElapsed = Date.now() - relayStart;
  assert.ok(relayElapsed < 700, `expected early relay settle (<700ms), got ${relayElapsed}ms`);
  assert.equal(relayPc.listenerCount('icecandidate'), 0);
});

test('getOrCreateClientId persists stable UUID and buildOfferPayload forwards useVdd, customScreenMode, and enableAdaptiveResolution', () => {
  const backing = new Map();
  const storage = {
    getItem: (k) => (backing.has(k) ? backing.get(k) : null),
    setItem: (k, v) => backing.set(k, String(v)),
  };

  const first = getOrCreateClientId(storage);
  assert.match(first, /^[A-Za-z0-9_-]{8,64}$/);
  assert.equal(backing.get(CLIENT_ID_STORAGE_KEY), first);

  const second = getOrCreateClientId(storage);
  assert.equal(second, first);

  // Corrupt stored value is replaced with a fresh valid clientId.
  backing.set(CLIENT_ID_STORAGE_KEY, '../bad id!');
  const repaired = getOrCreateClientId(storage);
  assert.match(repaired, /^[A-Za-z0-9_-]{8,64}$/);
  assert.notEqual(repaired, '../bad id!');

  // Throwing storage falls back cleanly to stable in-memory clientId.
  const throwingStorage = {
    getItem() {
      throw new Error('SecurityError');
    },
    setItem() {},
  };
  const mem1 = getOrCreateClientId(throwingStorage);
  const mem2 = getOrCreateClientId(throwingStorage);
  assert.match(mem1, /^[A-Za-z0-9_-]{8,64}$/);
  assert.equal(mem2, mem1);

  const payload = buildOfferPayload(
    {
      width: 2560,
      height: 1440,
      fps: 120,
      bitrateKbps: 40000,
      scale: 1,
      codec: 'hevc',
      appid: 0,
      useVdd: true,
      customScreenMode: 3,
      enableClipboard: true,
      enableAdaptiveResolution: true,
    },
    'v=0...',
    { micActive: false, effectiveForceRelay: false, clientId: first }
  );
  assert.equal(payload.clientId, first);
  assert.equal(payload.useVdd, true);
  assert.equal(payload.customScreenMode, 3);
  assert.equal(payload.enableAdaptiveResolution, true);

  const fallbackPayload = buildOfferPayload({ customScreenMode: 99 }, 'v=0...', { clientId: 'bad!' });
  assert.equal(fallbackPayload.useVdd, false);
  assert.equal(fallbackPayload.customScreenMode, -1);
  assert.equal(fallbackPayload.enableAdaptiveResolution, false);
  assert.match(fallbackPayload.clientId, /^[A-Za-z0-9_-]{8,64}$/);
});

test('normalizeServerCapabilities respects explicit capabilities and falls back safely on legacy configs', () => {
  // Explicit capabilities from new backend (Windows)
  assert.deepEqual(
    normalizeServerCapabilities({
      platform: 'windows',
      micEnabled: true,
      clipboardEnabled: true,
      capabilities: {
        hidpiScale: true,
        localCursor: false,
        adaptiveResolution: false,
        virtualDisplay: true,
        mic: true,
        clipboard: false,
        fileTransfer: true,
      },
    }),
    {
      hidpiScale: true,
      localCursor: false,
      adaptiveResolution: false,
      virtualDisplay: true,
      mic: true,
      clipboard: false,
      fileTransfer: true,
    }
  );

  // Legacy Mac backend without platform or capabilities
  assert.deepEqual(
    normalizeServerCapabilities({
      micEnabled: false,
      clipboardEnabled: true,
    }),
    {
      hidpiScale: true,
      localCursor: true,
      adaptiveResolution: true,
      virtualDisplay: false,
      mic: false,
      clipboard: true,
      fileTransfer: true,
    }
  );

  // Legacy Windows backend with platform only
  assert.deepEqual(
    normalizeServerCapabilities({
      platform: 'windows',
      micEnabled: true,
      clipboardEnabled: false,
    }),
    {
      hidpiScale: true,
      localCursor: false,
      adaptiveResolution: false,
      virtualDisplay: true,
      mic: true,
      clipboard: false,
      fileTransfer: true,
    }
  );

  // Linux fallback without explicit capabilities
  assert.deepEqual(
    normalizeServerCapabilities({
      platform: 'linux',
    }),
    {
      hidpiScale: false,
      localCursor: false,
      adaptiveResolution: false,
      virtualDisplay: false,
      mic: false,
      clipboard: false,
      fileTransfer: true,
    }
  );
});

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const REPO_ROOT = path.resolve(__dirname, '..', '..');
const PLAY_DIR = fs.existsSync(path.join(REPO_ROOT, 'src_assets/common/play/src'))
  ? path.join(REPO_ROOT, 'src_assets/common/play/src')
  : path.join(REPO_ROOT, 'src_assets/common/assets/web/play');
const LOCALE_DIR = fs.existsSync(path.join(REPO_ROOT, 'src_assets/common/play/src/locale'))
  ? path.join(REPO_ROOT, 'src_assets/common/play/src/locale')
  : path.join(REPO_ROOT, 'src_assets/common/assets/web/public/assets/locale');

test('all play.* i18n keys referenced in web/play exist in both en.json and zh.json', () => {
  const playFiles = fs.readdirSync(PLAY_DIR).filter((f) => /\.(vue|js)$/.test(f));
  const referencedKeys = new Set();
  const keyRe = /['"](play\.[a-zA-Z0-9_]+)['"]/g;
  for (const file of playFiles) {
    const content = fs.readFileSync(path.join(PLAY_DIR, file), 'utf8');
    for (const match of content.matchAll(keyRe)) {
      referencedKeys.add(match[1]);
    }
  }
  assert.ok(referencedKeys.size > 300, `expected >300 play.* keys, found ${referencedKeys.size}`);

  const en = JSON.parse(fs.readFileSync(path.join(LOCALE_DIR, 'en.json'), 'utf8'));
  const zh = JSON.parse(fs.readFileSync(path.join(LOCALE_DIR, 'zh.json'), 'utf8'));
  const enPlay = en.play || {};
  const zhPlay = zh.play || {};

  const missingEn = [...referencedKeys].filter((k) => !(k.slice(5) in enPlay)).sort();
  const missingZh = [...referencedKeys].filter((k) => !(k.slice(5) in zhPlay)).sort();
  assert.deepEqual(missingEn, [], `missing keys in en.json: ${missingEn.join(', ')}`);
  assert.deepEqual(missingZh, [], `missing keys in zh.json: ${missingZh.join(', ')}`);

  const onlyEn = Object.keys(enPlay).filter((k) => !(k in zhPlay)).sort();
  const onlyZh = Object.keys(zhPlay).filter((k) => !(k in enPlay)).sort();
  assert.deepEqual(onlyEn, [], `keys only in en.json play: ${onlyEn.join(', ')}`);
  assert.deepEqual(onlyZh, [], `keys only in zh.json play: ${onlyZh.join(', ')}`);
});

test('PlayApp.vue wires upgraded HUD, QuickSettings toolbar tab, CustomButtons viewport, and portrait split layout', () => {
  const playAppSrc = fs.readFileSync(path.join(PLAY_DIR, 'PlayApp.vue'), 'utf8');

  // HUD config & orientation-aware position wiring
  assert.match(playAppSrc, /loadHudConfig\(undefined,\s*\{\s*isTouch:\s*isCoarsePointer\s*\}\)/);
  assert.match(playAppSrc, /loadHudPosition\(\{\s*orientation:\s*initialOri\s*\}\)/);
  assert.match(playAppSrc, /saveHudPosition\(hudPos,\s*\{\s*orientation\s*\}\)/);

  // PlayHudBar new props & emits
  for (const token of [
    ':has-active-mic="hasActiveMic"',
    ':mic-muted="micMuted"',
    ':custom-buttons-state="customButtonsState"',
    ':is-coarse-pointer="isCoarsePointer"',
    'v-model:live-bitrate-mbps="liveBitrateMbps"',
    '@volume-change="onVolumeChange"',
    '@toggle-mic-mute="toggleMicMute"',
    '@commit-live-bitrate="commitLiveBitrate"',
    '@toggle-live-abr="toggleLiveAbr"',
    '@toggle-live-adaptive-resolution="toggleLiveAdaptiveResolution"',
    '@select-touch-mode="selectTouchMode"',
    '@select-custom-profile="selectCustomProfile"',
  ]) {
    assert.ok(playAppSrc.includes(token), `PlayApp.vue missing PlayHudBar binding: ${token}`);
  }

  // PlayQuickSettingsDrawer emits & streaming toolbar tab routing
  assert.ok(playAppSrc.includes('ref="quickDrawerRef"'));
  assert.ok(playAppSrc.includes('@request-idr="requestIdr"'));
  assert.ok(playAppSrc.includes('@reset-hud-defaults="resetHudConfig"'));
  assert.match(playAppSrc, /quickDrawerRef\.value\?\.setActiveTab\?\.\('toolbar'\)/);

  // CustomButtonsOverlay viewport-size prop
  assert.ok(playAppSrc.includes(':viewport-size="windowSize"'));

  // Portrait split control-zone wiring
  assert.ok(playAppSrc.includes("'play-stage-portrait-split': isPortraitSplitActive"));
  assert.match(playAppSrc, /form\.portraitSplitLayout/);
  assert.ok(playAppSrc.includes('.play-stage-portrait-split .play-viewport'));
});

test('StreamInputHandler preserves accurate direct mapping on top-aligned portrait split video and accepts lower-zone trackpad gestures', () => {
  const motionSent = [];
  const controlSent = [];
  // Simulate 390x844 portrait screen with top-aligned 16:9 video at y=52..271
  const handler = new StreamInputHandler({
    targetEl: {},
    videoEl: {
      videoWidth: 1920,
      videoHeight: 1080,
      getBoundingClientRect: () => ({ left: 0, top: 52, width: 390, height: 219.375 }),
    },
    session: {
      sendMotionBinary: (b) => motionSent.push(b),
      sendControlBinary: (b) => controlSent.push(b),
    },
    options: { touchMode: 'trackpad' },
  });

  // Direct/absolute coordinate mapping at center of top-aligned video (y = 52 + 219.375/2 = 161.6875)
  const center = handler._clientToNormalized(195, 52 + 219.375 / 2);
  assert.ok(Math.abs(center.normX - 0.5) < 1e-4, `expected normX=0.5, got ${center.normX}`);
  assert.ok(Math.abs(center.normY - 0.5) < 1e-4, `expected normY=0.5, got ${center.normY}`);

  // Top edge of video maps to normY=0
  const topEdge = handler._clientToNormalized(0, 52);
  assert.equal(topEdge.normX, 0);
  assert.equal(topEdge.normY, 0);

  // Lower dark control zone (y=600, well below video bottom y=271) still drives trackpad relative motion
  const makeTouch = (type, pts) => ({
    type,
    target: {},
    preventDefault() {},
    touches: pts,
    changedTouches: pts,
  });
  handler._handleTouchStart(makeTouch('touchstart', [{ identifier: 1, clientX: 150, clientY: 600, target: {} }]));
  handler._handleTouchMove(makeTouch('touchmove', [{ identifier: 1, clientX: 210, clientY: 640, target: {} }]));
  handler._handleTouchEnd(makeTouch('touchend', []));
  assert.ok(motionSent.length > 0, 'expected trackpad motion packets from lower portrait control zone');
});

test('PlayHudBar floats attachments out-of-flow for bottom flip-up and CustomButtonsToolbar clears mobile HUD pill', () => {
  const hudSrc = fs.readFileSync(path.join(PLAY_DIR, 'PlayHudBar.vue'), 'utf8');
  assert.ok(hudSrc.includes('class="play-hud-attachments"'), 'HUD secondary attachments should be wrapped out-of-flow');
  assert.match(
    hudSrc,
    /\.play-hud-attachments\s*\{[\s\S]*?position:\s*absolute;[\s\S]*?top:\s*calc\(100%\s*\+\s*6px\);/,
    'HUD attachments must be absolutely positioned below the pill by default'
  );
  assert.match(
    hudSrc,
    /\.play-hud-attachments\.play-hud-attachments-up\s*\{[\s\S]*?top:\s*auto;[\s\S]*?bottom:\s*calc\(100%\s*\+\s*6px\);/,
    'Bottom-anchored HUD attachments must flip upward via bottom: calc(100% + 6px)'
  );
  assert.doesNotMatch(
    hudSrc,
    /\.play-hud-wrapper-bottom\s*\{\s*flex-direction:\s*column-reverse;/,
    'play-hud-wrapper-bottom must not flex-reverse the wrapper and push the pill off-screen'
  );

  const toolbarSrc = fs.readFileSync(path.join(PLAY_DIR, 'CustomButtonsToolbar.vue'), 'utf8');
  assert.match(
    toolbarSrc,
    /@media\s*\(max-width:\s*768px\)\s*\{[\s\S]*?\.cb-edit-bar\s*\{[\s\S]*?top:\s*max\(58px,\s*calc\(env\(safe-area-inset-top,\s*0px\)\s*\+\s*56px\)\);/,
    'Mobile .cb-edit-bar must clear the 45px mobile HUD pill cleanly'
  );
});

test('Custom buttons editor and streaming stage block accidental browser page zoom', () => {
  const overlaySrc = fs.readFileSync(path.join(PLAY_DIR, 'CustomButtonsOverlay.vue'), 'utf8');
  assert.match(
    overlaySrc,
    /\.cb-edit-backdrop\s*\{[\s\S]*?touch-action:\s*none;/,
    '.cb-edit-backdrop must disable browser pinch/double-tap zoom via touch-action: none'
  );

  const sharedCss = fs.readFileSync(path.join(PLAY_DIR, 'custom_buttons_ui.css'), 'utf8');
  assert.match(
    sharedCss,
    /@media\s*\(max-width:\s*768px\),\s*\(pointer:\s*coarse\)\s*\{[\s\S]*?\.cb-select,\s*\.cb-input\s*\{[\s\S]*?font-size:\s*16px;/,
    'Touch-device .cb-input and .cb-select must use font-size >= 16px to prevent iOS focus auto-zoom'
  );

  const modalSrc = fs.readFileSync(path.join(PLAY_DIR, 'CustomButtonsTransferModal.vue'), 'utf8');
  assert.match(
    modalSrc,
    /\.cb-modal-backdrop\s*\{[\s\S]*?touch-action:\s*none;/,
    '.cb-modal-backdrop must set touch-action: none'
  );
  assert.match(
    modalSrc,
    /@media\s*\(max-width:\s*768px\),\s*\(pointer:\s*coarse\)\s*\{[\s\S]*?\.cb-textarea\s*\{[\s\S]*?font-size:\s*16px;/,
    'Touch-device .cb-textarea must use font-size >= 16px to prevent iOS focus auto-zoom'
  );

  const playAppSrc = fs.readFileSync(path.join(PLAY_DIR, 'PlayApp.vue'), 'utf8');
  assert.ok(
    playAppSrc.includes("addEventListener('gesturestart', onStreamingGesture, { passive: false })"),
    'PlayApp must block Safari gesturestart zoom during streaming'
  );
  assert.ok(
    playAppSrc.includes("addEventListener('touchmove', onStreamingMultiTouchMove, { passive: false })"),
    'PlayApp must block multi-touch browser pinch zoom during streaming'
  );
  assert.ok(
    playAppSrc.includes("addEventListener('wheel', onStreamingPinchWheel, { passive: false })"),
    'PlayApp must block ctrl+wheel trackpad pinch zoom during streaming'
  );
  assert.ok(
    playAppSrc.includes("tokens.push('maximum-scale=1.0', 'user-scalable=no')"),
    'PlayApp must lock viewport meta while streaming and restore on disconnect'
  );
});

test('Switcher micro-bar forces visible cursor across non-button gaps and isolates mousemove/wheel', () => {
  const overlaySrc = fs.readFileSync(path.join(PLAY_DIR, 'CustomButtonsOverlay.vue'), 'utf8');
  assert.match(
    overlaySrc,
    /\.cb-switcher-bar\s*\{[\s\S]*?cursor:\s*default\s*!important;/,
    '.cb-switcher-bar must override .play-stage.play-hide-cursor with cursor: default !important'
  );
  assert.match(
    overlaySrc,
    /\.cb-sw-btn\s*\{[\s\S]*?cursor:\s*pointer\s*!important;/,
    '.cb-sw-btn must set cursor: pointer !important'
  );
  assert.ok(
    overlaySrc.includes('@mousemove.stop'),
    'Switcher bar and buttons must stop mousemove propagation so hovering them does not drift remote Alt+Tab selection'
  );
  assert.ok(
    overlaySrc.includes("addEventListener('wheel', onWindowWheelCapture, { capture: true, passive: false })"),
    'Active switcher must capture wheel events for scrolling through windows'
  );
});

test('WebRtcStreamSession deduplicates jitterBufferTarget writes and isolates muted audio tracks', () => {
  const session = new WebRtcStreamSession();
  const writes = [];
  const receiver = {
    get jitterBufferTarget() {
      return this._jb;
    },
    set jitterBufferTarget(v) {
      this._jb = v;
      writes.push(['jb', v]);
    },
    get playoutDelayHint() {
      return this._pd;
    },
    set playoutDelayHint(v) {
      this._pd = v;
      writes.push(['pd', v]);
    },
  };

  assert.equal(session._applyVideoJitterBufferTarget(receiver, 0), true);
  // Repeating the same target must be a no-op (prevents 1Hz receiver churn during clean playback)
  assert.equal(session._applyVideoJitterBufferTarget(receiver, 0), false);
  assert.deepEqual(writes, [['jb', 0]]);

  // Changing target applies once via jitterBufferTarget without duplicating playoutDelayHint
  assert.equal(session._applyVideoJitterBufferTarget(receiver, 20), true);
  assert.deepEqual(writes, [
    ['jb', 0],
    ['jb', 20],
  ]);

  // Legacy receiver without jitterBufferTarget falls back to playoutDelayHint
  const legacyWrites = [];
  const legacyReceiver = {
    set playoutDelayHint(v) {
      legacyWrites.push(v);
    },
  };
  session.lastAppliedJitterTargetMs = null;
  assert.equal(session._applyVideoJitterBufferTarget(legacyReceiver, 20), true);
  assert.equal(session._applyVideoJitterBufferTarget(legacyReceiver, 20), false);
  assert.deepEqual(legacyWrites, [0.02]);

  // Muted audio track isolation: detach when muted, re-attach on unmute
  const attachedTracks = [];
  const audioTrack = { id: 'audio-1', kind: 'audio', readyState: 'live' };
  session.videoEl = { muted: true };
  session.remoteStream = {
    getTracks: () => attachedTracks,
    addTrack: (t) => attachedTracks.push(t),
    removeTrack: (t) => {
      const idx = attachedTracks.indexOf(t);
      if (idx >= 0) attachedTracks.splice(idx, 1);
    },
  };
  session.remoteAudioTrack = audioTrack;

  session.setAudioMuted(true);
  assert.equal(session.videoEl.muted, true);
  assert.equal(attachedTracks.length, 0);

  session.setAudioMuted(false);
  assert.equal(session.videoEl.muted, false);
  assert.deepEqual(attachedTracks, [audioTrack]);

  session.setAudioMuted(true);
  assert.equal(session.videoEl.muted, true);
  assert.equal(attachedTracks.length, 0);
});

test('First displayed frame confirms startup even if control opens later; disconnect cancels it', async () => {
  for (const frameFirst of [true, false]) {
    const session = new WebRtcStreamSession();
    let render;
    const sent = [];
    session.closed = false;
    session.remoteStream = {};
    session.videoEl = { requestVideoFrameCallback(cb) { render = cb; return 3; } };
    session.controlChannel = { readyState: 'connecting', close() {} };
    session.sendControlJson = (msg) => sent.push(msg.type);
    session._watchFirstFrame();
    if (frameFirst) render();
    assert.deepEqual(sent, []);
    session.controlChannel.readyState = 'open';
    session._confirmFirstFrame();
    if (!frameFirst) render();
    assert.deepEqual(sent, ['first_frame']);
    await session.disconnect({ notifyServer: false });
    render();
    assert.deepEqual(sent, ['first_frame']);
  }
});

test('WebRtcStreamSession syncs runtime jitterMode and avoids idle telemetry interval doubling', async () => {
  const session = new WebRtcStreamSession();
  const jitterWrites = [];
  const videoReceiver = {
    track: { kind: 'video' },
    set jitterBufferTarget(v) {
      this._jb = v;
      jitterWrites.push(v);
    },
    get jitterBufferTarget() {
      return this._jb;
    },
  };
  const sentControl = [];
  session.pc = {
    getReceivers: () => [videoReceiver],
    getStats: async () => new Map(),
  };
  session.sendControlJson = (msg) => {
    sentControl.push(msg);
    return true;
  };

  // Switching to idle ultra mode sets 5s polling interval.
  session.setStatsPollingMode({ uiVisible: false, abrActive: false, jitterMode: 'ultra' });
  assert.equal(session.jitterMode, 'ultra');
  assert.equal(session.statsIntervalMs, 5000);

  // Runtime switch to balanced updates session.jitterMode, applies 20ms target immediately, and switches to 1s polling.
  session.setJitterMode('balanced');
  assert.equal(session.jitterMode, 'balanced');
  assert.equal(session.statsIntervalMs, 1000);
  assert.deepEqual(jitterWrites, [20]);

  // Switching back to ultra via setStatsPollingMode applies 0ms target and returns to 5s idle polling.
  session.setStatsPollingMode({ uiVisible: false, abrActive: false, jitterMode: 'ultra' });
  assert.equal(session.jitterMode, 'ultra');
  assert.equal(session.statsIntervalMs, 5000);
  assert.deepEqual(jitterWrites, [20, 0]);

  // Idle 5s polling must send telemetry on every tick even with negative timer jitter (e.g. 4990ms elapsed).
  const origPerfNow = performance.now.bind(performance);
  let fakeNow = 10_000;
  performance.now = () => fakeNow;
  try {
    await session._pollStats();
    assert.equal(sentControl.length, 1);

    fakeNow += 4990;
    await session._pollStats();
    assert.equal(sentControl.length, 2, 'idle 5s poll with slight negative jitter must not skip to 10s');

    // Active 1s polling without ABR throttles telemetry to ~5s with jitter tolerance.
    session.setStatsPollingMode({ uiVisible: true, abrActive: false, jitterMode: 'ultra' });
    assert.equal(session.statsIntervalMs, 1000);
    fakeNow += 2000;
    await session._pollStats();
    assert.equal(sentControl.length, 2, 'active non-ABR telemetry should stay throttled before ~5s');

    fakeNow += 2800; // total 4800ms since last telemetry (within 250ms jitter tolerance)
    await session._pollStats();
    assert.equal(sentControl.length, 3, 'active non-ABR telemetry should fire within 250ms jitter tolerance of 5s');
  } finally {
    performance.now = origPerfNow;
  }
});

test('WebRtcStreamSession ResizeObserver updates _cachedVideoRect from getBoundingClientRect coordinate space', () => {
  const prevResizeObserver = globalThis.ResizeObserver;
  let observerCb = null;
  let rect = { width: 1280, height: 720 };

  globalThis.ResizeObserver = class MockResizeObserver {
    constructor(cb) {
      observerCb = cb;
    }
    observe() {}
    disconnect() {}
  };

  try {
    const session = new WebRtcStreamSession();
    const videoEl = {
      getBoundingClientRect: () => rect,
    };
    session.videoEl = videoEl;
    session._attachVideoResizeObserver(videoEl);
    assert.deepEqual(session._cachedVideoRect, { width: 1280, height: 720 });

    // Even if ResizeObserver reports an untransformed contentRect, _cachedVideoRect must track getBoundingClientRect().
    rect = { width: 1920, height: 1080 };
    observerCb([{ contentRect: { width: 640, height: 360 } }]);
    assert.deepEqual(session._cachedVideoRect, { width: 1920, height: 1080 });
    session._detachVideoPlaybackListeners();
  } finally {
    if (prevResizeObserver === undefined) delete globalThis.ResizeObserver;
    else globalThis.ResizeObserver = prevResizeObserver;
  }
});

test('Play overlay architecture uses a single stacking root, pointer-events pass-through, and gated custom button listeners', () => {
  const playAppSrc = fs.readFileSync(path.join(PLAY_DIR, 'PlayApp.vue'), 'utf8');
  const viewportBaseMatch = playAppSrc.match(/\.play-viewport\s*\{([^}]*)\}/);
  assert.ok(viewportBaseMatch, '.play-viewport rule must exist');
  assert.match(viewportBaseMatch[1], /z-index:\s*0;/);
  assert.equal(
    /isolation:\s*isolate/.test(viewportBaseMatch[1]),
    false,
    '.play-viewport base rule must not apply isolation: isolate on desktop Chromium'
  );
  assert.match(playAppSrc, /\.play-viewport\.play-viewport-safari\s*\{[^}]*isolation:\s*isolate;/);
  assert.match(
    playAppSrc,
    /@supports\s*\(-webkit-touch-callout:\s*none\)\s*\{\s*\.play-viewport\s*\{[^}]*isolation:\s*isolate;/
  );
  const overlayBaseMatch = playAppSrc.match(/\.play-overlay-root\s*\{([^}]*)\}/);
  assert.ok(overlayBaseMatch, '.play-overlay-root rule must exist');
  assert.match(overlayBaseMatch[1], /position:\s*fixed;/);
  assert.match(overlayBaseMatch[1], /inset:\s*0;/);
  assert.match(overlayBaseMatch[1], /z-index:\s*1;/);
  assert.match(overlayBaseMatch[1], /pointer-events:\s*none;/);
  assert.equal(
    /translateZ\(0\)/.test(overlayBaseMatch[1]),
    false,
    '.play-overlay-root base rule must not unconditionally promote a full-screen 3D layer on desktop Chromium'
  );
  assert.match(
    playAppSrc,
    /\.play-overlay-root\.play-overlay-root-safari\s*\{[^}]*transform:\s*translateZ\(0\);/
  );
  assert.match(
    playAppSrc,
    /@supports\s*\(-webkit-touch-callout:\s*none\)\s*\{\s*\.play-overlay-root\s*\{[^}]*transform:\s*translateZ\(0\);/
  );
  assert.ok(playAppSrc.includes('class="play-overlay-root"'));
  assert.ok(playAppSrc.includes('play-overlay-root-safari'));
  assert.ok(playAppSrc.includes('disablepictureinpicture'));
  assert.ok(playAppSrc.includes('disableremoteplayback'));
  assert.ok(playAppSrc.includes('hudEdgeHidden.value = false;'));

  const drawerSrc = fs.readFileSync(path.join(PLAY_DIR, 'PlayDrawer.vue'), 'utf8');
  assert.match(drawerSrc, /\.play-shell-drawer\s*\{[\s\S]*?pointer-events:\s*auto;/);

  const statusSrc = fs.readFileSync(path.join(PLAY_DIR, 'PlayStatusOverlays.vue'), 'utf8');
  assert.match(statusSrc, /\.play-reconnect-backdrop\s*\{[\s\S]*?pointer-events:\s*auto;/);

  const cbSrc = fs.readFileSync(path.join(PLAY_DIR, 'CustomButtonsOverlay.vue'), 'utf8');
  assert.ok(cbSrc.includes('attachGlobalListeners'), 'CustomButtonsOverlay must dynamically attach global listeners');
  assert.ok(cbSrc.includes('detachGlobalListeners'), 'CustomButtonsOverlay must dynamically detach global listeners');
  assert.ok(!cbSrc.includes('onMounted('), 'CustomButtonsOverlay should gate listeners & edit init via immediate watchers');

  // Verify scattered translate3d/translateZ(0) band-aids have been removed from overlay subcomponents.
  for (const file of [
    'PlayHudBar.vue',
    'CustomButtonsOverlay.vue',
    'CustomButtonsToolbar.vue',
    'CustomButtonsInspector.vue',
    'CustomButtonsPaletteDrawer.vue',
    'CustomButtonsProfilePanel.vue',
    'custom_buttons_layout.js',
  ]) {
    const src = fs.readFileSync(path.join(PLAY_DIR, file), 'utf8');
    assert.equal(/translate3d\(|translateZ\(0\)/.test(src), false, `${file} should not contain scattered 3D layer band-aids`);
  }
});

test('preferVideoCodec orders AV1/HEVC/H264 ahead of video/rtx and rest across all codec modes', () => {
  const prevReceiver = globalThis.RTCRtpReceiver;
  const sampleCodecs = [
    { mimeType: 'video/VP8', clockRate: 90000 },
    { mimeType: 'video/rtx', clockRate: 90000, sdpFmtpLine: 'apt=96' },
    { mimeType: 'video/H264', clockRate: 90000, sdpFmtpLine: 'profile-level-id=42e01f' },
    { mimeType: 'video/rtx', clockRate: 90000, sdpFmtpLine: 'apt=102' },
    { mimeType: 'video/AV1', clockRate: 90000 },
    { mimeType: 'video/H265', clockRate: 90000 },
    { mimeType: 'video/hevc', clockRate: 90000 },
    { mimeType: 'video/VP9', clockRate: 90000 },
  ];

  globalThis.RTCRtpReceiver = {
    getCapabilities(kind) {
      assert.equal(kind, 'video');
      return { codecs: sampleCodecs };
    },
  };

  try {
    const captureOrder = (requestedCodec) => {
      let applied = null;
      const transceiver = {
        setCodecPreferences(list) {
          applied = list.map((c) => c.mimeType.toLowerCase());
        },
      };
      preferVideoCodec(transceiver, requestedCodec);
      return applied;
    };

    const av1Order = captureOrder('av1');
    assert.deepEqual(av1Order, [
      'video/av1',
      'video/h265',
      'video/hevc',
      'video/h264',
      'video/rtx',
      'video/rtx',
      'video/vp8',
      'video/vp9',
    ]);
    assert.ok(av1Order.indexOf('video/av1') < av1Order.indexOf('video/rtx'));

    const hevcOrder = captureOrder('hevc');
    assert.deepEqual(hevcOrder, [
      'video/h265',
      'video/hevc',
      'video/h264',
      'video/av1',
      'video/rtx',
      'video/rtx',
      'video/vp8',
      'video/vp9',
    ]);
    assert.ok(hevcOrder.indexOf('video/av1') < hevcOrder.indexOf('video/rtx'));

    const h264Order = captureOrder('h264');
    assert.deepEqual(h264Order, [
      'video/h264',
      'video/h265',
      'video/hevc',
      'video/av1',
      'video/rtx',
      'video/rtx',
      'video/vp8',
      'video/vp9',
    ]);
    assert.ok(h264Order.indexOf('video/av1') < h264Order.indexOf('video/rtx'));

    for (const autoCodec of ['auto', undefined, '', 'unknown']) {
      const autoOrder = captureOrder(autoCodec);
      assert.deepEqual(autoOrder, [
        'video/h265',
        'video/hevc',
        'video/av1',
        'video/h264',
        'video/rtx',
        'video/rtx',
        'video/vp8',
        'video/vp9',
      ]);
      assert.ok(autoOrder.indexOf('video/av1') < autoOrder.indexOf('video/rtx'));
    }
  } finally {
    if (prevReceiver === undefined) delete globalThis.RTCRtpReceiver;
    else globalThis.RTCRtpReceiver = prevReceiver;
  }
});

test('evaluateRuntimeDecoderStall enforces preconditions, static desktop safety, stall detection, and 2000ms cooldown', () => {
  const baseSample = {
    firstFrameReady: true,
    visible: true,
    paused: false,
    healthy: true,
    hasRvfc: true,
    lastRvfcMs: 950,
    packetsReceived: 100,
    framesDecoded: 20,
  };

  // 1. Anchor baseline at t=1000
  let evalRes = evaluateRuntimeDecoderStall(undefined, { ...baseSample, now: 1000 });
  assert.equal(evalRes.triggerIdr, false);
  assert.equal(evalRes.nextState.windowStartMs, 1000);

  // 2. Strict preconditions reset baseline so resume after idle/hidden/paused/unhealthy never triggers
  for (const override of [
    { firstFrameReady: false },
    { visible: false },
    { paused: true },
    { healthy: false },
  ]) {
    const anchored = evaluateRuntimeDecoderStall(undefined, { ...baseSample, now: 1000 });
    const blocked = evaluateRuntimeDecoderStall(anchored.nextState, {
      ...baseSample,
      ...override,
      now: 1700,
      packetsReceived: 180,
      framesDecoded: 20,
    });
    assert.equal(blocked.triggerIdr, false);
    assert.equal(blocked.nextState.windowStartMs, null);
    assert.equal(blocked.nextState.prevPacketsReceived, null);

    // Resuming immediately after must re-anchor baseline instead of triggering on stale delta
    const resumed = evaluateRuntimeDecoderStall(blocked.nextState, {
      ...baseSample,
      now: 1800,
      packetsReceived: 220,
      framesDecoded: 20,
    });
    assert.equal(resumed.triggerIdr, false);
    assert.equal(resumed.nextState.windowStartMs, 1800);
  }

  // 3. Static desktop safety: trickle packets (< 30 per 700ms window) advance baseline and never accumulate
  let state = evaluateRuntimeDecoderStall(undefined, {
    ...baseSample,
    now: 1000,
    packetsReceived: 100,
    framesDecoded: 20,
  }).nextState;
  for (let i = 1; i <= 4; i += 1) {
    evalRes = evaluateRuntimeDecoderStall(state, {
      ...baseSample,
      now: 1000 + i * 700,
      packetsReceived: 100 + i * 15, // +15 packets per window, 60 total across 2.8s
      framesDecoded: 20,
    });
    assert.equal(evalRes.triggerIdr, false);
    assert.equal(evalRes.nextState.windowStartMs, 1000 + i * 700);
    assert.equal(evalRes.nextState.prevPacketsReceived, 100 + i * 15);
    state = evalRes.nextState;
  }

  // 4. Healthy stream (dFrames > 0 and rVFC ticked inside window) does not trigger
  state = evaluateRuntimeDecoderStall(undefined, {
    ...baseSample,
    now: 1000,
    packetsReceived: 200,
    framesDecoded: 30,
  }).nextState;
  evalRes = evaluateRuntimeDecoderStall(state, {
    ...baseSample,
    now: 1700,
    lastRvfcMs: 1650,
    packetsReceived: 260,
    framesDecoded: 72,
  });
  assert.equal(evalRes.triggerIdr, false);
  assert.equal(evalRes.nextState.windowStartMs, 1700);

  // 5. Window < 600ms waits without dropping baseline; > 2500ms or decreasing counters re-anchor
  evalRes = evaluateRuntimeDecoderStall(evalRes.nextState, {
    ...baseSample,
    now: 2100, // 400ms < 600ms
    packetsReceived: 310,
    framesDecoded: 72,
  });
  assert.equal(evalRes.triggerIdr, false);
  assert.equal(evalRes.nextState.windowStartMs, 1700);

  const staleGap = evaluateRuntimeDecoderStall(evalRes.nextState, {
    ...baseSample,
    now: 4500, // 2800ms > 2500ms
    packetsReceived: 400,
    framesDecoded: 72,
  });
  assert.equal(staleGap.triggerIdr, false);
  assert.equal(staleGap.nextState.windowStartMs, 4500);

  const counterReset = evaluateRuntimeDecoderStall(staleGap.nextState, {
    ...baseSample,
    now: 5200,
    packetsReceived: 10,
    framesDecoded: 1,
  });
  assert.equal(counterReset.triggerIdr, false);
  assert.equal(counterReset.nextState.windowStartMs, 5200);

  // 6. Stalled decoder (dPackets >= 30 with dFrames === 0) triggers IDR and enforces 2000ms cooldown
  state = evaluateRuntimeDecoderStall(undefined, {
    ...baseSample,
    hasRvfc: false,
    lastRvfcMs: null,
    now: 10_000,
    packetsReceived: 500,
    framesDecoded: 100,
  }).nextState;

  const firstTrigger = evaluateRuntimeDecoderStall(state, {
    ...baseSample,
    hasRvfc: false,
    lastRvfcMs: null,
    now: 10_700,
    packetsReceived: 530, // exactly 30 packets
    framesDecoded: 100,
  });
  assert.equal(firstTrigger.triggerIdr, true);
  assert.equal(firstTrigger.nextState.lastWatchdogIdrMs, 10_700);

  // 700ms and 1400ms later: blocked by 2000ms cooldown
  const cool1 = evaluateRuntimeDecoderStall(firstTrigger.nextState, {
    ...baseSample,
    hasRvfc: false,
    lastRvfcMs: null,
    now: 11_400,
    packetsReceived: 580,
    framesDecoded: 100,
  });
  assert.equal(cool1.triggerIdr, false);
  assert.equal(cool1.reason, 'cooldown');

  const cool2 = evaluateRuntimeDecoderStall(cool1.nextState, {
    ...baseSample,
    hasRvfc: false,
    lastRvfcMs: null,
    now: 12_100,
    packetsReceived: 630,
    framesDecoded: 100,
  });
  assert.equal(cool2.triggerIdr, false);
  assert.equal(cool2.reason, 'cooldown');

  // At t=12_800 (2100ms after 10_700), single-window rvfcStalled while dFrames > 0 is held pending
  // to avoid false IDR storms on transient presentation jitter; a 2nd consecutive stalled window triggers IDR.
  const firstRvfcPending = evaluateRuntimeDecoderStall(cool2.nextState, {
    ...baseSample,
    hasRvfc: true,
    lastRvfcMs: 12_100, // <= windowStartMs (12_100) => rvfcStalled
    now: 12_800,
    packetsReceived: 675,
    framesDecoded: 110,
  });
  assert.equal(firstRvfcPending.triggerIdr, false);
  assert.equal(firstRvfcPending.reason, 'rvfc_stall_pending');
  assert.equal(firstRvfcPending.rvfcStalled, true);
  assert.equal(firstRvfcPending.nextState.rvfcStallStreak, 1);

  const secondTrigger = evaluateRuntimeDecoderStall(firstRvfcPending.nextState, {
    ...baseSample,
    hasRvfc: true,
    lastRvfcMs: 12_100, // still <= windowStartMs (12_800) => 2nd consecutive rvfcStalled window
    now: 13_500,
    packetsReceived: 720,
    framesDecoded: 120,
  });
  assert.equal(secondTrigger.triggerIdr, true);
  assert.equal(secondTrigger.reason, 'rvfc_stalled');
  assert.equal(secondTrigger.rvfcStalled, true);
  assert.equal(secondTrigger.nextState.rvfcStallStreak, 0);
  assert.equal(secondTrigger.nextState.lastWatchdogIdrMs, 13_500);
});

test('WebRtcStreamSession decoder watchdog skips getStats on healthy rVFC, respects preconditions, triggers IDR with cooldown, and cleans up on disconnect', async () => {
  const prevDoc = globalThis.document;
  const origPerfNow = performance.now.bind(performance);
  let fakeNow = 1000;
  performance.now = () => fakeNow;

  const docListeners = new Map();
  const mockDoc = {
    visibilityState: 'visible',
    addEventListener(type, fn) {
      if (!docListeners.has(type)) docListeners.set(type, new Set());
      docListeners.get(type).add(fn);
    },
    removeEventListener(type, fn) {
      docListeners.get(type)?.delete(fn);
    },
    emit(type) {
      for (const fn of docListeners.get(type) || []) fn();
    },
  };
  globalThis.document = mockDoc;

  const session = new WebRtcStreamSession();
  let nextRvfcId = 1;
  const pendingRvfc = new Map();
  const cancelledRvfcIds = [];
  const videoListeners = new Map();
  const sentControl = [];
  let getStatsCalls = 0;
  let currentPackets = 100;
  let currentFrames = 1;

  try {
    session.closed = false;
    session.remoteStream = {};
    session.videoEl = {
      paused: false,
      requestVideoFrameCallback(cb) {
        const id = nextRvfcId++;
        pendingRvfc.set(id, cb);
        return id;
      },
      cancelVideoFrameCallback(id) {
        cancelledRvfcIds.push(id);
        pendingRvfc.delete(id);
      },
      addEventListener(type, fn) {
        if (!videoListeners.has(type)) videoListeners.set(type, new Set());
        videoListeners.get(type).add(fn);
      },
      removeEventListener(type, fn) {
        videoListeners.get(type)?.delete(fn);
      },
    };
    session.pc = {
      connectionState: 'connected',
      iceConnectionState: 'connected',
      async getStats() {
        getStatsCalls += 1;
        return new Map([
          [
            'inbound-video',
            {
              type: 'inbound-rtp',
              kind: 'video',
              packetsReceived: currentPackets,
              framesDecoded: currentFrames,
            },
          ],
        ]);
      },
    };
    session.controlChannel = {
      readyState: 'open',
      close() {},
      send(raw) {
        sentControl.push(JSON.parse(raw));
      },
    };

    // Before first frame ready, watchdog poll must do nothing
    await session._pollDecoderWatchdog();
    assert.equal(getStatsCalls, 0);

    // First frame completes startup and starts watchdog + continuous rVFC loop
    session._watchFirstFrame();
    assert.equal(pendingRvfc.size, 1);
    const firstCb = [...pendingRvfc.values()][0];
    pendingRvfc.clear();
    firstCb();
    assert.equal(session._firstFrameReady, true);
    assert.notEqual(session._watchdogTimer, null);
    assert.equal(docListeners.get('visibilitychange')?.size, 1);
    assert.equal(videoListeners.get('pause')?.size, 1);
    assert.equal(pendingRvfc.size, 1);
    assert.deepEqual(sentControl.map((m) => m.type), ['first_frame']);

    // Healthy rVFC playback is one-shot (does NOT re-arm per frame!) and skips getStats() on poll
    fakeNow += 400;
    const frameCb = [...pendingRvfc.values()][0];
    pendingRvfc.clear();
    frameCb();
    assert.equal(pendingRvfc.size, 0, 'one-shot rVFC must not re-arm on every rendered frame');
    fakeNow += 300;
    await session._pollDecoderWatchdog();
    assert.equal(getStatsCalls, 0);
    assert.equal(pendingRvfc.size, 1, 'watchdog poll re-arms a single one-shot rVFC probe for next window');

    // Preconditions: hidden page cancels rVFC & resets baseline; paused/unhealthy skips getStats
    mockDoc.visibilityState = 'hidden';
    mockDoc.emit('visibilitychange');
    assert.equal(pendingRvfc.size, 0);
    assert.ok(cancelledRvfcIds.length >= 1);
    await session._pollDecoderWatchdog();
    assert.equal(getStatsCalls, 0);

    mockDoc.visibilityState = 'visible';
    mockDoc.emit('visibilitychange');
    assert.equal(pendingRvfc.size, 1);

    session.videoEl.paused = true;
    await session._pollDecoderWatchdog();
    assert.equal(getStatsCalls, 0);
    session.videoEl.paused = false;

    session.pc.iceConnectionState = 'disconnected';
    await session._pollDecoderWatchdog();
    assert.equal(getStatsCalls, 0);
    session.pc.iceConnectionState = 'connected';

    // Static desktop: rVFC goes quiet, but packetsReceived < 30 across 700ms windows -> no IDR
    fakeNow += 700;
    await session._pollDecoderWatchdog(); // anchors baseline at packets=100, frames=1
    assert.equal(getStatsCalls, 1);

    fakeNow += 700;
    currentPackets = 112;
    await session._pollDecoderWatchdog();
    assert.equal(getStatsCalls, 2);
    assert.equal(sentControl.filter((m) => m.type === 'idr').length, 0);

    // Decoder silent hang: +45 packets over 700ms with dFrames === 0 -> triggers IDR
    fakeNow += 700;
    currentPackets = 157;
    await session._pollDecoderWatchdog();
    assert.equal(sentControl.filter((m) => m.type === 'idr').length, 1);

    // Within 2000ms cooldown: does NOT spam IDR
    fakeNow += 700;
    currentPackets = 210;
    await session._pollDecoderWatchdog();
    fakeNow += 700;
    currentPackets = 260;
    await session._pollDecoderWatchdog();
    assert.equal(sentControl.filter((m) => m.type === 'idr').length, 1);

    // After 2000ms cooldown: triggers second IDR
    fakeNow += 700; // +2100ms since first IDR
    currentPackets = 310;
    await session._pollDecoderWatchdog();
    assert.equal(sentControl.filter((m) => m.type === 'idr').length, 2);

    // disconnect() tears down timer, rVFC, and listeners cleanly
    await session.disconnect({ notifyServer: false });
    assert.equal(session._watchdogTimer, null);
    assert.equal(pendingRvfc.size, 0);
    assert.equal(docListeners.get('visibilitychange')?.size || 0, 0);
    assert.equal(videoListeners.get('pause')?.size || 0, 0);
  } finally {
    await session.disconnect({ notifyServer: false });
    performance.now = origPerfNow;
    if (prevDoc === undefined) delete globalThis.document;
    else globalThis.document = prevDoc;
  }
});

test('WebRtcStreamSession watchdog handles loadeddata fallback, rvfcStalled with advancing dFrames, and in-flight disconnect guards', async () => {
  const origPerfNow = performance.now.bind(performance);
  let fakeNow = 5000;
  performance.now = () => fakeNow;

  const session = new WebRtcStreamSession();
  const sentControl = [];
  const videoListeners = new Map();
  let resolveStats = null;
  let getStatsCalls = 0;
  let packets = 200;
  let frames = 20;
  let deferNextStats = false;

  try {
    session.closed = false;
    session.remoteStream = {};
    // No requestVideoFrameCallback -> uses loadeddata fallback
    session.videoEl = {
      paused: false,
      addEventListener(type, fn) {
        if (!videoListeners.has(type)) videoListeners.set(type, new Set());
        videoListeners.get(type).add(fn);
      },
      removeEventListener(type, fn) {
        videoListeners.get(type)?.delete(fn);
      },
    };
    session.pc = {
      connectionState: 'connected',
      iceConnectionState: 'connected',
      getStats() {
        getStatsCalls += 1;
        if (deferNextStats) {
          return new Promise((resolve) => {
            resolveStats = () =>
              resolve(
                new Map([
                  [
                    'v',
                    {
                      type: 'inbound-rtp',
                      kind: 'video',
                      packetsReceived: packets,
                      framesDecoded: frames,
                    },
                  ],
                ])
              );
          });
        }
        return Promise.resolve(
          new Map([
            [
              'v',
              {
                type: 'inbound-rtp',
                kind: 'video',
                packetsReceived: packets,
                framesDecoded: frames,
              },
            ],
          ])
        );
      },
    };
    session.controlChannel = {
      readyState: 'open',
      close() {},
      send(raw) {
        sentControl.push(JSON.parse(raw));
      },
    };

    session._watchFirstFrame();
    assert.equal(videoListeners.get('loadeddata')?.size, 1);
    for (const fn of videoListeners.get('loadeddata') || []) fn();
    assert.equal(session._firstFrameReady, true);
    assert.notEqual(session._watchdogTimer, null);

    // Anchor baseline, then healthy decode (dFrames > 0, no rVFC) -> no IDR
    await session._pollDecoderWatchdog();
    fakeNow += 700;
    packets += 40;
    frames += 20;
    await session._pollDecoderWatchdog();
    assert.equal(sentControl.filter((m) => m.type === 'idr').length, 0);

    // Stalled decode (dFrames === 0, no rVFC) -> triggers IDR
    fakeNow += 700;
    packets += 40;
    await session._pollDecoderWatchdog();
    assert.equal(sentControl.filter((m) => m.type === 'idr').length, 1);

    // When rVFC exists and stopped before windowStartMs while framesDecoded still advances,
    // require 2 consecutive stalled windows before triggering IDR (prevents false IDR on transient hiccups).
    session.videoEl.requestVideoFrameCallback = () => 1;
    session._lastRvfcMs = fakeNow - 1000;
    fakeNow += 2000;
    await session._pollDecoderWatchdog(); // >2500ms gap re-anchors baseline at fakeNow
    fakeNow += 700;
    packets += 40;
    frames += 15; // 1st stalled presentation window -> pending, no IDR yet
    await session._pollDecoderWatchdog();
    assert.equal(sentControl.filter((m) => m.type === 'idr').length, 1);

    fakeNow += 700;
    packets += 40;
    frames += 15; // 2nd consecutive stalled presentation window -> triggers IDR
    await session._pollDecoderWatchdog();
    assert.equal(sentControl.filter((m) => m.type === 'idr').length, 2);

    // Concurrent getStats guard and disconnect while getStats() is in-flight
    fakeNow += 2100;
    await session._pollDecoderWatchdog(); // re-anchor
    deferNextStats = true;
    const callsBefore = getStatsCalls;
    fakeNow += 700;
    packets += 50;
    const p1 = session._pollDecoderWatchdog();
    const p2 = session._pollDecoderWatchdog();
    assert.equal(getStatsCalls, callsBefore + 1);
    await session.disconnect({ notifyServer: false });
    resolveStats();
    await Promise.all([p1, p2]);
    assert.equal(sentControl.filter((m) => m.type === 'idr').length, 2);
  } finally {
    await session.disconnect({ notifyServer: false });
    performance.now = origPerfNow;
  }
});

test('WebRtcStreamSession watchdog uses zero-hook getVideoPlaybackQuality fast path before falling back to getStats', async () => {
  const origPerfNow = performance.now.bind(performance);
  let fakeNow = 2000;
  performance.now = () => fakeNow;

  const session = new WebRtcStreamSession();
  const sentControl = [];
  let totalVideoFrames = 10;
  let rvfcRegisters = 0;
  let getStatsCalls = 0;
  let packets = 100;
  let frames = 10;

  try {
    session.closed = false;
    session.remoteStream = {};
    session.videoEl = {
      paused: false,
      getVideoPlaybackQuality() {
        return { totalVideoFrames, droppedVideoFrames: 0 };
      },
      requestVideoFrameCallback(cb) {
        rvfcRegisters += 1;
        // Fire only the initial first-frame callback synchronously on manual invocation below
        session._testFirstCb = cb;
        return rvfcRegisters;
      },
      cancelVideoFrameCallback() {},
    };
    session.pc = {
      connectionState: 'connected',
      iceConnectionState: 'connected',
      async getStats() {
        getStatsCalls += 1;
        return new Map([
          ['v', { type: 'inbound-rtp', kind: 'video', packetsReceived: packets, framesDecoded: frames }],
        ]);
      },
    };
    session.controlChannel = {
      readyState: 'open',
      close() {},
      send(raw) {
        sentControl.push(JSON.parse(raw));
      },
    };

    session._watchFirstFrame();
    assert.equal(rvfcRegisters, 1);
    session._testFirstCb(); // triggers _startDecoderWatchdog()
    // Watchdog sees getVideoPlaybackQuality() -> does NOT register any rVFC during steady playback
    assert.equal(rvfcRegisters, 1);

    for (let i = 0; i < 4; i += 1) {
      fakeNow += 700;
      totalVideoFrames += 42;
      await session._pollDecoderWatchdog();
    }
    assert.equal(rvfcRegisters, 1, 'steady playback must register 0 additional rVFC callbacks');
    assert.equal(getStatsCalls, 0, 'steady playback must skip getStats() completely');

    // Playback freezes (totalVideoFrames stops advancing) while packets continue -> anchors then triggers IDR
    fakeNow += 700;
    packets += 60;
    await session._pollDecoderWatchdog(); // anchors baseline
    assert.equal(getStatsCalls, 1);
    assert.equal(sentControl.filter((m) => m.type === 'idr').length, 0);

    fakeNow += 700;
    packets += 60;
    await session._pollDecoderWatchdog(); // dPackets=60, dFrames=0 -> triggers IDR
    assert.equal(getStatsCalls, 2);
    assert.equal(sentControl.filter((m) => m.type === 'idr').length, 1);
  } finally {
    await session.disconnect({ notifyServer: false });
    performance.now = origPerfNow;
  }
});

test('Ultra jitter mode tolerates transient <0.5% loss, uses 4ms LAN floor, syncs audio receiver, and drains promptly from 5s idle polling', () => {
  assert.equal(
    resolveStatsPollingIntervalMs({ uiVisible: false, abrActive: false, jitterMode: 'ultra', jitterElevated: true }),
    1000
  );
  assert.equal(
    resolveStatsPollingIntervalMs({ uiVisible: false, abrActive: false, jitterMode: 'ultra', jitterElevated: false }),
    5000
  );

  // Tiny transient loss (<0.5%) in ultra mode keeps 0ms target (no unnecessary 12ms LAN floor)
  const tinyLoss = resolveJitterBufferTarget({
    jitterMode: 'ultra',
    lossPct: 0.2,
    rttMs: 3,
    jitterMs: 1,
    baselineRttMs: 3,
    now: 5000,
    cleanSinceMs: 1000,
  });
  assert.equal(tinyLoss.targetMs, 0);

  // Meaningful loss (>=0.5%) on a 3ms LAN elevates to 5ms (1.5*3 rounded, floor 4ms) instead of 12ms
  const realLoss = resolveJitterBufferTarget({
    jitterMode: 'ultra',
    lossPct: 1.0,
    rttMs: 3,
    jitterMs: 1,
    baselineRttMs: 3,
    now: 6000,
    cleanSinceMs: 1000,
  });
  assert.equal(realLoss.targetMs, 5);
  assert.equal(realLoss.nextCleanSinceMs, null);

  // Verify session syncs both video & audio receivers and switches idle 5s polling to 1s while elevated
  const session = new WebRtcStreamSession();
  const videoWrites = [];
  const audioWrites = [];
  const videoReceiver = {
    track: { kind: 'video' },
    set jitterBufferTarget(v) {
      videoWrites.push(v);
    },
    get jitterBufferTarget() {
      return videoWrites[videoWrites.length - 1];
    },
  };
  const audioReceiver = {
    track: { kind: 'audio' },
    set jitterBufferTarget(v) {
      audioWrites.push(v);
    },
    get jitterBufferTarget() {
      return audioWrites[audioWrites.length - 1];
    },
  };
  session.pc = { getReceivers: () => [videoReceiver, audioReceiver] };
  session.setStatsPollingMode({ uiVisible: false, abrActive: false, jitterMode: 'ultra' });
  assert.equal(session.statsIntervalMs, 5000);

  session._updateJitterBufferTarget(1.0, 3, 1, 1000);
  assert.deepEqual(videoWrites, [5]);
  assert.deepEqual(audioWrites, [5]);
  assert.equal(session.statsIntervalMs, 1000, 'elevated ultra jitter target must switch idle polling to 1s for timely drain');

  // After clean hold window, both receivers return to 0ms and idle polling returns to 5s
  session._updateJitterBufferTarget(0, 3, 1, 2000);
  session._updateJitterBufferTarget(0, 3, 1, 5100);
  assert.deepEqual(videoWrites, [5, 0]);
  assert.deepEqual(audioWrites, [5, 0]);
  assert.equal(session.statsIntervalMs, 5000);
});

test('normalizeHostDisplays and WebRtcStreamSession live display list control channel', () => {
  const normalized = normalizeHostDisplays(
    [
      { index: 0, name: '\\\\.\\DISPLAY1', label: 'ROG PG27AQDM', primary: true },
      { index: 1, name: '\\\\.\\DISPLAY2', label: 'ZakoHDR', primary: false },
      { index: 2, name: '69734406', label: '69734406' },
    ],
    1
  );
  assert.equal(normalized.activeIndex, 1);
  assert.equal(normalized.displays.length, 3);
  assert.deepEqual(normalized.displays[0], {
    index: 0,
    name: '\\\\.\\DISPLAY1',
    label: 'ROG PG27AQDM',
    primary: true,
  });
  assert.deepEqual(normalized.displays[1], {
    index: 1,
    name: '\\\\.\\DISPLAY2',
    label: 'ZakoHDR',
    primary: false,
  });
  // Identical label and name collapses label to empty to avoid duplicate text in chips
  assert.equal(normalized.displays[2].label, '');

  // Missing or out-of-range activeIndex normalizes to -1 so UI does not falsely highlight #1
  assert.equal(normalizeHostDisplays([{ index: 0, name: 'D1' }], undefined).activeIndex, -1);
  assert.equal(normalizeHostDisplays([{ index: 0, name: 'D1' }], 4).activeIndex, -1);

  const sent = [];
  let receivedDisplays = null;
  const session = new WebRtcStreamSession({
    onDisplaysChanged: (msg) => {
      receivedDisplays = msg;
    },
  });
  session.controlChannel = {
    readyState: 'open',
    bufferedAmount: 0,
    send(raw) {
      sent.push(JSON.parse(raw));
    },
  };
  assert.equal(session.requestDisplays(), true);
  assert.deepEqual(sent, [{ type: 'list_displays' }]);

  session._handleControlMessage(
    JSON.stringify({
      type: 'displays',
      displays: [
        { index: 0, name: '\\\\.\\DISPLAY1', label: 'Primary', primary: true },
        { index: 1, name: '\\\\.\\DISPLAY2', label: 'ZakoHDR', primary: false },
      ],
      activeIndex: 1,
    })
  );
  assert.equal(receivedDisplays?.activeIndex, 1);
  assert.equal(receivedDisplays?.displays?.length, 2);

  // Source wiring check: PlayApp refreshes displays on drawer open / control ready and never defaults activeDisplayIndex to 0
  const here = path.dirname(fileURLToPath(import.meta.url));
  const playAppSrc = fs.readFileSync(
    path.resolve(here, '../../src_assets/common/assets/web/play/PlayApp.vue'),
    'utf8'
  );
  const drawerSrc = fs.readFileSync(
    path.resolve(here, '../../src_assets/common/assets/web/play/PlayQuickSettingsDrawer.vue'),
    'utf8'
  );
  assert.match(playAppSrc, /const activeDisplayIndex = ref\(-1\)/);
  assert.match(playAppSrc, /refreshHostDisplays\(\)/);
  assert.match(playAppSrc, /onDisplaysChanged:/);
  assert.match(drawerSrc, /emit\('refresh-host-displays'\)/);
});

test('HUD live custom resolution and portrait split adaptation/no-lift wiring', () => {
  const playAppSrc = fs.readFileSync(path.join(PLAY_DIR, 'PlayApp.vue'), 'utf8');
  const hudBarSrc = fs.readFileSync(path.join(PLAY_DIR, 'PlayHudBar.vue'), 'utf8');
  const drawerSrc = fs.readFileSync(path.join(PLAY_DIR, 'PlayQuickSettingsDrawer.vue'), 'utf8');
  const customizerSrc = fs.readFileSync(path.join(PLAY_DIR, 'HudCustomizerDrawer.vue'), 'utf8');

  // 1. HUD free resolution setting button, popover, and live resize wiring
  assert.ok(hudBarSrc.includes("btnId === 'resolution'"));
  assert.ok(hudBarSrc.includes("activePopover === 'resolution'"));
  assert.ok(hudBarSrc.includes('submitCustomResolution'));
  assert.ok(hudBarSrc.includes('swapCustomResolution'));
  assert.ok(hudBarSrc.includes("emit('apply-live-resolution'"));
  assert.ok(drawerSrc.includes("emit('apply-live-resolution'"));
  assert.match(drawerSrc, /resolution:\s*Monitor/);
  assert.match(customizerSrc, /resolution:\s*Monitor/);
  assert.ok(playAppSrc.includes('@apply-live-resolution="applyLiveResolution"'));
  assert.ok(playAppSrc.includes('@fit-window-now="fitWindowNow"'));
  assert.ok(playAppSrc.includes(':window-resolution="windowResolution"'));
  assert.match(playAppSrc, /function applyLiveResolution\(/);

  // 2. Portrait split suppresses keyboard lift
  assert.match(playAppSrc, /portraitSplitActive:\s*isPortraitSplitActive\.value/);

  // 3. Portrait split adapts windowResolution to top pane instead of reusing full portrait resolution
  assert.match(playAppSrc, /portraitSplit:\s*isPortraitSplitViewport\.value/);
  assert.match(playAppSrc, /measurePortraitSplitTopInset\(/);
  assert.match(playAppSrc, /maybeResizeForCurrentWindow\(/);
});
