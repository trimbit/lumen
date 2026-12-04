/**
 * Cursor mode and dynamic host cursor shape cache for the /play WebRTC client.
 *
 * Modes:
 * - 'remote': show Mac host cursor inside the video stream, hide browser cursor.
 * - 'local':  hide Mac host cursor from video, show browser cursor synced with Mac OS cursor shape.
 */

export const CURSOR_MODE_REMOTE = 'remote';
export const CURSOR_MODE_LOCAL = 'local';

const BASE64_PATTERN = /^[A-Za-z0-9+/]+={0,2}$/;
const MAX_CSS_CURSOR_DIM = 128;

export function normalizeCursorMode(mode, legacyHideLocalCursor) {
  if (mode === CURSOR_MODE_LOCAL || mode === CURSOR_MODE_REMOTE) {
    return mode;
  }
  if (typeof legacyHideLocalCursor === 'boolean') {
    return legacyHideLocalCursor ? CURSOR_MODE_REMOTE : CURSOR_MODE_LOCAL;
  }
  return CURSOR_MODE_REMOTE;
}

export function supportsLocalCursorMode(env = {}) {
  const ua =
    typeof env.userAgent === 'string'
      ? env.userAgent
      : typeof navigator !== 'undefined'
        ? navigator.userAgent || ''
        : '';
  const platform =
    typeof env.platform === 'string'
      ? env.platform
      : typeof navigator !== 'undefined'
        ? navigator.platform || ''
        : '';
  const maxTouchPoints =
    typeof env.maxTouchPoints === 'number'
      ? env.maxTouchPoints
      : typeof navigator !== 'undefined'
        ? navigator.maxTouchPoints || 0
        : 0;

  // iPhone / iPad / iPod (including iPadOS desktop-mode Safari: MacIntel + maxTouchPoints > 1)
  // do not render custom CSS cursor images and rely on the remote host cursor.
  if (/iPhone|iPad|iPod/i.test(ua) || (platform === 'MacIntel' && maxTouchPoints > 1)) {
    return false;
  }

  if (typeof env.hasFineHoverPointer === 'boolean') {
    return env.hasFineHoverPointer;
  }
  if (typeof window !== 'undefined' && typeof window.matchMedia === 'function') {
    if (window.matchMedia('(hover: hover) and (pointer: fine)').matches) {
      return true;
    }
    if (window.matchMedia('(pointer: coarse)').matches) {
      return false;
    }
  }
  return true;
}

/**
 * Resolve effective cursor mode. Gaming / pointer-lock / unsupported devices (iOS & touchscreens)
 * force remote host cursor so the user is never left with both cursors invisible.
 */
export function resolveEffectiveCursorMode({ mode, mouseMode, pointerLocked, localCursorSupported = true }) {
  if (!localCursorSupported || pointerLocked || mouseMode === 'gaming') {
    return CURSOR_MODE_REMOTE;
  }
  return normalizeCursorMode(mode);
}

export function buildCssCursorValue(shape) {
  if (!shape || typeof shape !== 'object') {
    return 'auto';
  }
  if (shape.visible === false) {
    return 'none';
  }
  const pngBase64 = typeof shape.pngBase64 === 'string' ? shape.pngBase64.trim() : '';
  const width = Number(shape.width);
  const height = Number(shape.height);
  if (
    !pngBase64 ||
    !BASE64_PATTERN.test(pngBase64) ||
    !Number.isFinite(width) ||
    !Number.isFinite(height) ||
    width <= 0 ||
    height <= 0 ||
    width > MAX_CSS_CURSOR_DIM ||
    height > MAX_CSS_CURSOR_DIM
  ) {
    return 'auto';
  }
  const rawHotX = Number(shape.hotX);
  const rawHotY = Number(shape.hotY);
  const hotX = Number.isFinite(rawHotX) ? Math.max(0, Math.min(Math.round(rawHotX), Math.floor(width) - 1)) : 0;
  const hotY = Number.isFinite(rawHotY) ? Math.max(0, Math.min(Math.round(rawHotY), Math.floor(height) - 1)) : 0;
  return `url("data:image/png;base64,${pngBase64}") ${hotX} ${hotY}, auto`;
}

export function createCursorShapeCache(maxEntries = 64) {
  const limit = Math.max(1, Number(maxEntries) || 64);
  const entries = new Map();

  function remember(hash, cssValue) {
    if (!hash) return;
    if (entries.has(hash)) {
      entries.delete(hash);
    }
    entries.set(hash, cssValue);
    while (entries.size > limit) {
      const oldestKey = entries.keys().next().value;
      entries.delete(oldestKey);
    }
  }

  return {
    applyMessage(msg) {
      if (!msg || typeof msg !== 'object') {
        return null;
      }
      if (msg.visible === false) {
        return { visible: false, hash: null, cssValue: 'none' };
      }
      const hash = typeof msg.hash === 'string' && msg.hash.length > 0 ? msg.hash : null;
      if (typeof msg.pngBase64 === 'string' && msg.pngBase64.length > 0) {
        const cssValue = buildCssCursorValue(msg);
        if (cssValue === 'auto') {
          return null;
        }
        if (hash) {
          remember(hash, cssValue);
        }
        return { visible: true, hash, cssValue };
      }
      if (hash && entries.has(hash)) {
        const cssValue = entries.get(hash);
        remember(hash, cssValue);
        return { visible: true, hash, cssValue };
      }
      return null;
    },
    size() {
      return entries.size;
    },
    clear() {
      entries.clear();
    },
  };
}
