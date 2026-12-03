import assert from 'node:assert/strict';
import test from 'node:test';
import { WebRtcStreamSession, waitForIceGathering } from '../../src_assets/common/assets/web/play/webrtc_session.js';
import { StreamInputHandler } from '../../src_assets/common/assets/web/play/input_handler.js';
import { WebGlVideoRenderer } from '../../src_assets/common/assets/web/play/webgl_renderer.js';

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

test('WebRtcStreamSession disconnect({ beacon: true }) prefers navigator.sendBeacon', async () => {
  const beaconCalls = [];
  const prevNav = globalThis.navigator;
  const prevFetch = globalThis.fetch;
  let fetchCalled = false;

  Object.defineProperty(globalThis, 'navigator', {
    configurable: true,
    value: {
      sendBeacon(url, data) {
        beaconCalls.push({ url, data });
        return true;
      },
    },
  });
  globalThis.fetch = async () => {
    fetchCalled = true;
    return { ok: true };
  };

  try {
    const session = new WebRtcStreamSession();
    session.sessionId = 'sess-beacon-1';
    await session.disconnect({ beacon: true, notifyServer: true });
    assert.equal(beaconCalls.length, 1);
    assert.equal(beaconCalls[0].url, '/api/webrtc/stop');
    assert.equal(fetchCalled, false);
  } finally {
    if (prevNav === undefined) delete globalThis.navigator;
    else Object.defineProperty(globalThis, 'navigator', { configurable: true, value: prevNav });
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
