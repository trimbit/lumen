/**
 * Pure geometry, snapping, alignment, distribution, clamping, and layout helpers
 * for CustomButtonsOverlay. Zero DOM/Vue dependencies so Node tests can cover them directly.
 */

export const BUTTON_POS_BOUNDS = Object.freeze({
  minX: 2,
  maxX: 98,
  minY: 6,
  maxY: 96,
});

export const FAB_POS_BOUNDS = Object.freeze({
  minX: 3,
  maxX: 97,
  minY: 8,
  maxY: 94,
});

export const BUTTON_SIZE_BOUNDS = Object.freeze({
  minW: 32,
  maxW: 160,
  minH: 28,
  maxH: 110,
  minCircle: 36,
  maxCircle: 110,
});

export const DEFAULT_SNAP_TOLERANCE = 1.4;
export const DEFAULT_PANEL_PAD = 8;

export function roundTenth(value) {
  return Math.round(value * 10) / 10;
}

export function clampNumber(value, min, max) {
  return Math.max(min, Math.min(max, value));
}

export function clampButtonPosition(xPct, yPct) {
  return {
    xPct: roundTenth(clampNumber(xPct, BUTTON_POS_BOUNDS.minX, BUTTON_POS_BOUNDS.maxX)),
    yPct: roundTenth(clampNumber(yPct, BUTTON_POS_BOUNDS.minY, BUTTON_POS_BOUNDS.maxY)),
  };
}

export function clampFabPosition(xPct, yPct) {
  return {
    xPct: roundTenth(clampNumber(xPct, FAB_POS_BOUNDS.minX, FAB_POS_BOUNDS.maxX)),
    yPct: roundTenth(clampNumber(yPct, FAB_POS_BOUNDS.minY, FAB_POS_BOUNDS.maxY)),
  };
}

export function computeDraggedButtonPosition(origX, origY, dxPx, dyPx, viewportW, viewportH) {
  const vw = viewportW || 1;
  const vh = viewportH || 1;
  return clampButtonPosition(origX + (dxPx / vw) * 100, origY + (dyPx / vh) * 100);
}

export function computeDraggedFabPosition(origX, origY, dxPx, dyPx, viewportW, viewportH) {
  const vw = viewportW || 1;
  const vh = viewportH || 1;
  return clampFabPosition(origX + (dxPx / vw) * 100, origY + (dyPx / vh) * 100);
}

export function computeButtonAnchor(btn, viewportW, viewportH) {
  const vw = viewportW || 1;
  const vh = viewportH || 1;
  const x = Math.round((btn.xPct / 100) * vw);
  const y = Math.round(Math.min(vh, (btn.yPct / 100) * vh + (btn.height || 40) / 2 + 12));
  return { x, y };
}

export function computeButtonStyle(
  btn,
  { globalOpacity = 0.85, editing = false, softKeyboardOpen = false, keyboardLiftY = 0 } = {}
) {
  const op = btn.opacity !== null && btn.opacity !== undefined ? btn.opacity : globalOpacity;
  const halfW = Math.ceil((btn.width || 54) / 2) + 6;
  const halfH = Math.ceil((btn.height || 42) / 2) + 6;
  const style = {
    left: `clamp(${halfW}px, ${btn.xPct}%, calc(100vw - ${halfW}px))`,
    top: `clamp(${halfH}px, ${btn.yPct}%, calc(100vh - ${halfH}px))`,
    width: `${btn.width}px`,
    height: `${btn.height}px`,
    fontSize: `${btn.fontSize || 13}px`,
    borderWidth: `${btn.borderWidth ?? 1}px`,
    opacity: editing ? Math.max(0.45, op) : op,
  };
  if (btn.borderRadius !== null && btn.borderRadius !== undefined) {
    style.borderRadius = `${btn.borderRadius}px`;
  }
  if (
    !editing &&
    softKeyboardOpen &&
    keyboardLiftY < 0 &&
    btn.type === 'action' &&
    btn.action === 'soft_keyboard'
  ) {
    style.transform = `translate(-50%, calc(-50% + ${keyboardLiftY}px))`;
  }
  return style;
}

export function computeNewButtonPlacement(existingCount) {
  const count = Math.max(0, Number(existingCount) || 0);
  const offsetX = ((count % 5) - 2) * 6;
  const offsetY = (Math.floor(count / 5) % 3) * 6 - 4;
  return {
    xPct: clampNumber(50 + offsetX, 10, 90),
    yPct: clampNumber(48 + offsetY, 18, 82),
  };
}

export function computeDuplicateOffsetPosition(xPct, yPct) {
  return {
    xPct: Math.min(95, xPct + 4),
    yPct: Math.min(92, yPct + 4),
  };
}

/**
 * Compute snapped drag delta (in % of viewport) and alignment guide lines for Edit Mode dragging.
 */
export function computeSnapDragDeltas({
  leadOrig,
  dXPct,
  dYPct,
  buttons = [],
  activeIds = new Set(),
  snapToGrid = true,
  snapTol = DEFAULT_SNAP_TOLERANCE,
}) {
  let snappedGuideX = null;
  let snappedGuideY = null;
  let nextDX = dXPct;
  let nextDY = dYPct;

  if (leadOrig) {
    let leadNextX = clampNumber(leadOrig.xPct + dXPct, BUTTON_POS_BOUNDS.minX, BUTTON_POS_BOUNDS.maxX);
    let leadNextY = clampNumber(leadOrig.yPct + dYPct, BUTTON_POS_BOUNDS.minY, BUTTON_POS_BOUNDS.maxY);

    if (snapToGrid) {
      if (Math.abs(leadNextX - 50) <= snapTol) {
        leadNextX = 50;
        snappedGuideX = 50;
      }
      if (Math.abs(leadNextY - 50) <= snapTol) {
        leadNextY = 50;
        snappedGuideY = 50;
      }

      for (const other of buttons) {
        if (activeIds.has(other.id)) continue;
        if (snappedGuideX === null && Math.abs(leadNextX - other.xPct) <= snapTol) {
          leadNextX = other.xPct;
          snappedGuideX = other.xPct;
        }
        if (snappedGuideY === null && Math.abs(leadNextY - other.yPct) <= snapTol) {
          leadNextY = other.yPct;
          snappedGuideY = other.yPct;
        }
      }

      if (snappedGuideX === null) leadNextX = Math.round(leadNextX * 2) / 2;
      if (snappedGuideY === null) leadNextY = Math.round(leadNextY * 2) / 2;
    } else {
      leadNextX = roundTenth(leadNextX);
      leadNextY = roundTenth(leadNextY);
    }

    nextDX = leadNextX - leadOrig.xPct;
    nextDY = leadNextY - leadOrig.yPct;
  }

  return {
    dXPct: nextDX,
    dYPct: nextDY,
    guideX: snappedGuideX,
    guideY: snappedGuideY,
  };
}

export function applyDragDeltaToPositions(origins, dXPct, dYPct) {
  const result = new Map();
  if (!origins) return result;
  for (const [id, orig] of origins.entries()) {
    result.set(id, clampButtonPosition(orig.xPct + dXPct, orig.yPct + dYPct));
  }
  return result;
}

export function computeResizedDimensions({ origW, origH, dxPx, dyPx, shape }) {
  const dw = dxPx * 2;
  const dh = dyPx * 2;
  const nextW = Math.round(clampNumber(origW + dw, BUTTON_SIZE_BOUNDS.minW, BUTTON_SIZE_BOUNDS.maxW) / 2) * 2;
  const nextH = Math.round(clampNumber(origH + dh, BUTTON_SIZE_BOUNDS.minH, BUTTON_SIZE_BOUNDS.maxH) / 2) * 2;
  if (shape === 'circle') {
    const size = clampNumber(Math.max(nextW, nextH), BUTTON_SIZE_BOUNDS.minCircle, BUTTON_SIZE_BOUNDS.maxCircle);
    return { width: size, height: size };
  }
  return { width: nextW, height: nextH };
}

export function computeCircleSize(width, height) {
  return clampNumber(Math.round((width + height) / 2), BUTTON_SIZE_BOUNDS.minCircle, BUTTON_SIZE_BOUNDS.maxCircle);
}

export function computeAlignedPositions(buttons, mode) {
  if (!Array.isArray(buttons) || buttons.length < 2) return [];
  const xs = buttons.map((b) => b.xPct);
  const ys = buttons.map((b) => b.yPct);
  const minX = Math.min(...xs);
  const maxX = Math.max(...xs);
  const midX = roundTenth((minX + maxX) / 2);
  const minY = Math.min(...ys);
  const maxY = Math.max(...ys);
  const midY = roundTenth((minY + maxY) / 2);

  return buttons.map((b) => {
    let xPct = b.xPct;
    let yPct = b.yPct;
    if (mode === 'left') xPct = minX;
    else if (mode === 'right') xPct = maxX;
    else if (mode === 'centerX') xPct = midX;
    else if (mode === 'top') yPct = minY;
    else if (mode === 'bottom') yPct = maxY;
    else if (mode === 'centerY') yPct = midY;
    return { id: b.id, xPct, yPct };
  });
}

export function computeDistributedPositions(buttons, axis) {
  if (!Array.isArray(buttons) || buttons.length < 3) return [];
  const sorted = [...buttons].sort((a, b) => (axis === 'x' ? a.xPct - b.xPct : a.yPct - b.yPct));
  const first = axis === 'x' ? sorted[0].xPct : sorted[0].yPct;
  const last = axis === 'x' ? sorted[sorted.length - 1].xPct : sorted[sorted.length - 1].yPct;
  const step = (last - first) / (sorted.length - 1);

  return sorted.map((b, i) => {
    const val = roundTenth(first + step * i);
    return {
      id: b.id,
      xPct: axis === 'x' ? val : b.xPct,
      yPct: axis === 'x' ? b.yPct : val,
    };
  });
}

export function computeMatchedSizes(buttons) {
  if (!Array.isArray(buttons) || buttons.length < 2) return [];
  const refBtn = buttons[0];
  return buttons.slice(1).map((b) => ({
    id: b.id,
    width: refBtn.width,
    height: refBtn.height,
  }));
}

export function computeNudgedPositions(buttons, dx, dy) {
  if (!Array.isArray(buttons) || buttons.length === 0) return [];
  return buttons.map((b) => ({
    id: b.id,
    ...clampButtonPosition(b.xPct + dx, b.yPct + dy),
  }));
}

export function computeQuickPlacePosition(btn, where) {
  let xPct = btn.xPct;
  let yPct = btn.yPct;
  if (where === 'left') xPct = 5;
  else if (where === 'centerX') xPct = 50;
  else if (where === 'right') xPct = 95;
  else if (where === 'centerY') yPct = 50;
  return { xPct, yPct };
}

export function clampPanelCoords(x, y, rectW, rectH, viewportW, viewportH, pad = DEFAULT_PANEL_PAD) {
  const maxX = Math.max(pad, viewportW - rectW - pad);
  const maxY = Math.max(pad, viewportH - rectH - pad);
  return {
    x: Math.round(clampNumber(x, pad, maxX)),
    y: Math.round(clampNumber(y, pad, maxY)),
  };
}

export function computePanelInlineStyle(pos) {
  if (!pos) return {};
  return {
    left: `${pos.x}px`,
    top: `${pos.y}px`,
    right: 'auto',
    bottom: 'auto',
    transform: 'none',
  };
}

export function supportsTriggerMode(type) {
  return type === 'key' || type === 'combo' || type === 'mouse' || type === 'scroll' || type === 'macro';
}

export function getAllowedTriggerModes(type) {
  if (type === 'scroll') return ['tap', 'hold', 'autotap'];
  if (type === 'macro') return ['tap', 'autotap'];
  return ['tap', 'hold', 'toggle', 'autotap'];
}

export function getNextTriggerMode(type, currentTrigger) {
  const allowed = getAllowedTriggerModes(type);
  const idx = allowed.indexOf(currentTrigger);
  return allowed[(idx + 1) % allowed.length];
}

export function adjustTemplateForPlatform(tpl, hostPlatform = '') {
  const normalized = String(hostPlatform || '').trim().toLowerCase();
  const isMac = normalized === 'macos' || normalized === 'darwin';
  if (
    tpl?.type === 'macro' &&
    tpl?.label === '全选复制' &&
    Array.isArray(tpl.macroSteps) &&
    !isMac
  ) {
    return {
      ...tpl,
      macroSteps: tpl.macroSteps.map((step) =>
        step?.kind === 'combo' ? { ...step, modifiers: [0xa2] } : step
      ),
    };
  }
  return tpl;
}
