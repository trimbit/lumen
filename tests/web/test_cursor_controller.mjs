import test from 'node:test';
import assert from 'node:assert/strict';

import {
  CURSOR_MODE_LOCAL,
  CURSOR_MODE_REMOTE,
  buildCssCursorValue,
  createCursorShapeCache,
  normalizeCursorMode,
  resolveEffectiveCursorMode,
  supportsLocalCursorMode,
} from '../../src_assets/common/assets/web/play/cursor_controller.js';

const SAMPLE_PNG_B64 = 'iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNk+A8AAQUBAScY42YAAAAASUVORK5CYII=';

test('normalizeCursorMode handles explicit values and legacy hideLocalCursor migration', () => {
  assert.equal(normalizeCursorMode('local'), CURSOR_MODE_LOCAL);
  assert.equal(normalizeCursorMode('remote'), CURSOR_MODE_REMOTE);
  assert.equal(normalizeCursorMode(undefined, false), CURSOR_MODE_LOCAL);
  assert.equal(normalizeCursorMode(undefined, true), CURSOR_MODE_REMOTE);
  assert.equal(normalizeCursorMode('bogus', undefined), CURSOR_MODE_REMOTE);
});

test('resolveEffectiveCursorMode forces remote cursor during gaming, pointer lock, or unsupported devices', () => {
  assert.equal(
    resolveEffectiveCursorMode({ mode: CURSOR_MODE_LOCAL, mouseMode: 'desktop', pointerLocked: false }),
    CURSOR_MODE_LOCAL,
  );
  assert.equal(
    resolveEffectiveCursorMode({
      mode: CURSOR_MODE_LOCAL,
      mouseMode: 'desktop',
      pointerLocked: false,
      localCursorSupported: false,
    }),
    CURSOR_MODE_REMOTE,
  );
  assert.equal(
    resolveEffectiveCursorMode({ mode: CURSOR_MODE_LOCAL, mouseMode: 'gaming', pointerLocked: false }),
    CURSOR_MODE_REMOTE,
  );
  assert.equal(
    resolveEffectiveCursorMode({ mode: CURSOR_MODE_LOCAL, mouseMode: 'desktop', pointerLocked: true }),
    CURSOR_MODE_REMOTE,
  );
  assert.equal(
    resolveEffectiveCursorMode({ mode: CURSOR_MODE_REMOTE, mouseMode: 'desktop', pointerLocked: false }),
    CURSOR_MODE_REMOTE,
  );
});

test('supportsLocalCursorMode disables local cursor on iPhone, iPadOS desktop UA, and touch-only devices', () => {
  assert.equal(
    supportsLocalCursorMode({
      userAgent: 'Mozilla/5.0 (iPhone; CPU iPhone OS 18_0 like Mac OS X) AppleWebKit/605.1.15',
      platform: 'iPhone',
      maxTouchPoints: 5,
      hasFineHoverPointer: false,
    }),
    false,
  );
  // iPadOS Safari reports MacIntel with maxTouchPoints > 1
  assert.equal(
    supportsLocalCursorMode({
      userAgent: 'Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/605.1.15',
      platform: 'MacIntel',
      maxTouchPoints: 5,
      hasFineHoverPointer: true,
    }),
    false,
  );
  assert.equal(
    supportsLocalCursorMode({
      userAgent: 'Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/537.36',
      platform: 'MacIntel',
      maxTouchPoints: 0,
      hasFineHoverPointer: true,
    }),
    true,
  );
  assert.equal(
    supportsLocalCursorMode({
      userAgent: 'Mozilla/5.0 (Linux; Android 15)',
      platform: 'Linux armv8l',
      maxTouchPoints: 5,
      hasFineHoverPointer: false,
    }),
    false,
  );
});

test('buildCssCursorValue clamps hotspot and rejects invalid payloads', () => {
  assert.equal(buildCssCursorValue({ visible: false }), 'none');
  assert.equal(
    buildCssCursorValue({
      visible: true,
      width: 24,
      height: 24,
      hotX: 4,
      hotY: 2,
      pngBase64: SAMPLE_PNG_B64,
    }),
    `url("data:image/png;base64,${SAMPLE_PNG_B64}") 4 2, auto`,
  );
  assert.equal(
    buildCssCursorValue({
      visible: true,
      width: 16,
      height: 16,
      hotX: 99,
      hotY: -5,
      pngBase64: SAMPLE_PNG_B64,
    }),
    `url("data:image/png;base64,${SAMPLE_PNG_B64}") 15 0, auto`,
  );
  // Reject non-base64 injection payloads and oversize cursors
  assert.equal(
    buildCssCursorValue({
      visible: true,
      width: 24,
      height: 24,
      hotX: 0,
      hotY: 0,
      pngBase64: 'abc"); background: red; //',
    }),
    'auto',
  );
  assert.equal(
    buildCssCursorValue({
      visible: true,
      width: 256,
      height: 256,
      hotX: 0,
      hotY: 0,
      pngBase64: SAMPLE_PNG_B64,
    }),
    'auto',
  );
});

test('createCursorShapeCache caches hashes with LRU eviction and handles hidden cursor', () => {
  const cache = createCursorShapeCache(2);

  const first = cache.applyMessage({
    visible: true,
    hash: 'h1',
    width: 16,
    height: 16,
    hotX: 1,
    hotY: 2,
    pngBase64: SAMPLE_PNG_B64,
  });
  assert.ok(first);
  assert.equal(first.visible, true);
  assert.match(first.cssValue, /^url\("data:image\/png;base64,/);
  assert.equal(cache.size(), 1);

  // Hash-only reactivation hits cache
  const reactivated = cache.applyMessage({ visible: true, hash: 'h1' });
  assert.deepEqual(reactivated, first);

  // Add two more shapes to evict oldest ('h2' survives if 'h1' wasn't touched, wait: h1 was just touched!)
  cache.applyMessage({
    visible: true,
    hash: 'h2',
    width: 16,
    height: 16,
    hotX: 0,
    hotY: 0,
    pngBase64: SAMPLE_PNG_B64,
  });
  // Touch h1 again so h2 is LRU
  assert.ok(cache.applyMessage({ visible: true, hash: 'h1' }));
  cache.applyMessage({
    visible: true,
    hash: 'h3',
    width: 16,
    height: 16,
    hotX: 3,
    hotY: 3,
    pngBase64: SAMPLE_PNG_B64,
  });
  assert.equal(cache.size(), 2);
  assert.equal(cache.applyMessage({ visible: true, hash: 'h2' }), null);
  assert.ok(cache.applyMessage({ visible: true, hash: 'h1' }));
  assert.ok(cache.applyMessage({ visible: true, hash: 'h3' }));

  // Hidden cursor message
  assert.deepEqual(cache.applyMessage({ visible: false }), {
    visible: false,
    hash: null,
    cssValue: 'none',
  });

  cache.clear();
  assert.equal(cache.size(), 0);
  assert.equal(cache.applyMessage({ visible: true, hash: 'h1' }), null);
});
