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
export const ORIENTATION_OPTIONS = Object.freeze(['portrait', 'landscape']);

export function getViewportOrientation(width, height) {
  const w = Number(width);
  const h = Number(height);
  if (Number.isFinite(w) && Number.isFinite(h) && w > 0 && h > 0 && w < h) {
    return 'portrait';
  }
  return 'landscape';
}

export function getOppositeOrientation(orientation) {
  return orientation === 'portrait' ? 'landscape' : 'portrait';
}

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

export function resolveButtonGeometryForOrientation(btn, orientation = 'landscape') {
  const orient = orientation === 'portrait' ? 'portrait' : 'landscape';
  const baseX = clampNumber(Number(btn?.xPct ?? 50), BUTTON_POS_BOUNDS.minX, BUTTON_POS_BOUNDS.maxX);
  const baseY = clampNumber(Number(btn?.yPct ?? 50), BUTTON_POS_BOUNDS.minY, BUTTON_POS_BOUNDS.maxY);
  const baseW = Math.round(clampNumber(Number(btn?.width ?? 54), BUTTON_SIZE_BOUNDS.minW, 180));
  const baseH = Math.round(clampNumber(Number(btn?.height ?? 42), BUTTON_SIZE_BOUNDS.minH, 120));

  const explicit = btn?.layouts?.[orient];
  if (explicit && typeof explicit === 'object') {
    const hasCoords = Number.isFinite(Number(explicit.xPct)) && Number.isFinite(Number(explicit.yPct));
    if (hasCoords) {
      return {
        xPct: roundTenth(clampNumber(Number(explicit.xPct), BUTTON_POS_BOUNDS.minX, BUTTON_POS_BOUNDS.maxX)),
        yPct: roundTenth(clampNumber(Number(explicit.yPct), BUTTON_POS_BOUNDS.minY, BUTTON_POS_BOUNDS.maxY)),
        width: Math.round(
          clampNumber(
            Number.isFinite(Number(explicit.width)) ? Number(explicit.width) : baseW,
            BUTTON_SIZE_BOUNDS.minW,
            180
          )
        ),
        height: Math.round(
          clampNumber(
            Number.isFinite(Number(explicit.height)) ? Number(explicit.height) : baseH,
            BUTTON_SIZE_BOUNDS.minH,
            120
          )
        ),
        hasExplicitLayout: true,
      };
    }
  }

  return {
    xPct: roundTenth(baseX),
    yPct: roundTenth(baseY),
    width: baseW,
    height: baseH,
    hasExplicitLayout: false,
  };
}

/**
 * Update a button's active orientation layout without corrupting the opposite orientation.
 * Preserves the previous top-level geometry into the opposite orientation when needed,
 * and keeps top-level xPct/yPct/width/height synced with the active orientation.
 */
export function applyOrientationLayoutToButton(btn, orientation, patch = {}) {
  if (!btn || typeof btn !== 'object') return null;
  const orient = orientation === 'portrait' ? 'portrait' : 'landscape';
  const other = getOppositeOrientation(orient);

  if (!btn.layouts || typeof btn.layouts !== 'object' || Array.isArray(btn.layouts)) {
    btn.layouts = {};
  }
  if (!btn.layouts[other]) {
    btn.layouts[other] = {
      xPct: roundTenth(clampNumber(Number(btn.xPct ?? 50), BUTTON_POS_BOUNDS.minX, BUTTON_POS_BOUNDS.maxX)),
      yPct: roundTenth(clampNumber(Number(btn.yPct ?? 50), BUTTON_POS_BOUNDS.minY, BUTTON_POS_BOUNDS.maxY)),
      width: Math.round(clampNumber(Number(btn.width ?? 54), BUTTON_SIZE_BOUNDS.minW, 180)),
      height: Math.round(clampNumber(Number(btn.height ?? 42), BUTTON_SIZE_BOUNDS.minH, 120)),
    };
  }

  const current = resolveButtonGeometryForOrientation(btn, orient);
  const next = {
    xPct: roundTenth(
      clampNumber(
        patch.xPct !== undefined ? Number(patch.xPct) : current.xPct,
        BUTTON_POS_BOUNDS.minX,
        BUTTON_POS_BOUNDS.maxX
      )
    ),
    yPct: roundTenth(
      clampNumber(
        patch.yPct !== undefined ? Number(patch.yPct) : current.yPct,
        BUTTON_POS_BOUNDS.minY,
        BUTTON_POS_BOUNDS.maxY
      )
    ),
    width: Math.round(
      clampNumber(
        patch.width !== undefined ? Number(patch.width) : current.width,
        BUTTON_SIZE_BOUNDS.minW,
        180
      )
    ),
    height: Math.round(
      clampNumber(
        patch.height !== undefined ? Number(patch.height) : current.height,
        BUTTON_SIZE_BOUNDS.minH,
        120
      )
    ),
  };

  btn.layouts[orient] = next;
  btn.xPct = next.xPct;
  btn.yPct = next.yPct;
  btn.width = next.width;
  btn.height = next.height;
  return next;
}

export function resolveFabPositionForOrientation(state, orientation = 'landscape') {
  const orient = orientation === 'portrait' ? 'portrait' : 'landscape';
  const byOrient = state?.fabPosByOrientation?.[orient];
  if (byOrient && Number.isFinite(Number(byOrient.xPct)) && Number.isFinite(Number(byOrient.yPct))) {
    return clampFabPosition(Number(byOrient.xPct), Number(byOrient.yPct));
  }
  const legacy = state?.fabPos;
  if (legacy && Number.isFinite(Number(legacy.xPct)) && Number.isFinite(Number(legacy.yPct))) {
    return clampFabPosition(Number(legacy.xPct), Number(legacy.yPct));
  }
  return orient === 'portrait' ? { xPct: 93, yPct: 26 } : { xPct: 95, yPct: 32 };
}

export function applyFabPositionForOrientation(state, orientation, pos) {
  if (!state || typeof state !== 'object') return null;
  const orient = orientation === 'portrait' ? 'portrait' : 'landscape';
  const other = getOppositeOrientation(orient);
  const clamped = clampFabPosition(Number(pos?.xPct ?? 95), Number(pos?.yPct ?? 32));

  if (!state.fabPosByOrientation || typeof state.fabPosByOrientation !== 'object') {
    state.fabPosByOrientation = {};
  }
  if (!state.fabPosByOrientation[other]) {
    state.fabPosByOrientation[other] = resolveFabPositionForOrientation(state, other);
  }
  state.fabPosByOrientation[orient] = { ...clamped };
  state.fabPos = { ...clamped };
  return clamped;
}

export function computeFabStyle(pos, { halfW = 22, halfH = 20 } = {}) {
  const clamped = clampFabPosition(Number(pos?.xPct ?? 95), Number(pos?.yPct ?? 32));
  return {
    left: `clamp(calc(env(safe-area-inset-left, 0px) + ${halfW}px), ${clamped.xPct}%, calc(100vw - env(safe-area-inset-right, 0px) - ${halfW}px))`,
    top: `clamp(calc(env(safe-area-inset-top, 0px) + ${halfH}px), ${clamped.yPct}%, calc(100vh - env(safe-area-inset-bottom, 0px) - ${halfH}px))`,
  };
}

export function computeButtonRectPx(geom, viewportW, viewportH, safeArea = {}) {
  const vw = Math.max(1, Number(viewportW) || 1);
  const vh = Math.max(1, Number(viewportH) || 1);
  const safeLeft = Math.max(0, Number(safeArea?.left) || 0);
  const safeRight = Math.max(0, Number(safeArea?.right) || 0);
  const safeTop = Math.max(0, Number(safeArea?.top) || 0);
  const safeBottom = Math.max(0, Number(safeArea?.bottom) || 0);
  const w = Number(geom?.width) || 54;
  const h = Number(geom?.height) || 42;
  const halfW = Math.ceil(w / 2) + 6;
  const halfH = Math.ceil(h / 2) + 6;
  const minCx = safeLeft + halfW;
  const maxCx = Math.max(minCx, vw - safeRight - halfW);
  const minCy = safeTop + halfH;
  const maxCy = Math.max(minCy, vh - safeBottom - halfH);
  const cx = clampNumber((Number(geom?.xPct ?? 50) / 100) * vw, minCx, maxCx);
  const cy = clampNumber((Number(geom?.yPct ?? 50) / 100) * vh, minCy, maxCy);
  return {
    left: cx - w / 2,
    right: cx + w / 2,
    top: cy - h / 2,
    bottom: cy + h / 2,
    cx,
    cy,
    width: w,
    height: h,
  };
}

export function rectsOverlapPx(a, b, gap = 0) {
  return a.left < b.right + gap && a.right + gap > b.left && a.top < b.bottom + gap && a.bottom + gap > b.top;
}

function hasAnyCollision(entries, viewportW, viewportH, safeArea, gap = 0, ignoreAllExplicitPairs = false) {
  const rects = entries.map((entry) => ({
    explicit: Boolean(entry.hasExplicitLayout),
    rect: computeButtonRectPx(entry, viewportW, viewportH, safeArea),
  }));
  for (let i = 0; i < rects.length; i++) {
    for (let j = i + 1; j < rects.length; j++) {
      if (ignoreAllExplicitPairs && rects[i].explicit && rects[j].explicit) continue;
      if (rectsOverlapPx(rects[i].rect, rects[j].rect, gap)) {
        return true;
      }
    }
  }
  return false;
}

function scaleDimensionForCompact(value, scale, minVal) {
  if (scale >= 0.999) return value;
  return Math.max(minVal, Math.round((value * scale) / 2) * 2);
}

function tryPackPortraitRows(movable, fixedRects, viewportW, viewportH, safeArea, scale, gap) {
  const safeLeft = Math.max(0, Number(safeArea?.left) || 0);
  const safeRight = Math.max(0, Number(safeArea?.right) || 0);
  const safeTop = Math.max(0, Number(safeArea?.top) || 0);
  const safeBottom = Math.max(0, Number(safeArea?.bottom) || 0);

  const minLeft = Math.max(safeLeft + 6, viewportW * (BUTTON_POS_BOUNDS.minX / 100));
  const maxRight = Math.min(viewportW - safeRight - 6, viewportW * (BUTTON_POS_BOUNDS.maxX / 100));
  const minTop = Math.max(safeTop + 44, viewportH * (BUTTON_POS_BOUNDS.minY / 100));
  const maxBottom = Math.min(viewportH - safeBottom - 8, viewportH * (BUTTON_POS_BOUNDS.maxY / 100));
  const usableW = Math.max(40, maxRight - minLeft);

  const items = [...movable]
    .sort((a, b) => {
      const bandA = Math.round(a.yPct / 10);
      const bandB = Math.round(b.yPct / 10);
      if (bandA !== bandB) return bandA - bandB;
      return a.xPct - b.xPct;
    })
    .map((item) => {
      const w = scaleDimensionForCompact(item.width, scale, 36);
      const h = scaleDimensionForCompact(item.height, scale, 32);
      const isSquare = item.width === item.height;
      const side = isSquare ? Math.max(w, h) : 0;
      return {
        ...item,
        width: isSquare ? side : w,
        height: isSquare ? side : h,
      };
    });

  // Group into balanced horizontal rows that fit within usableW
  const rows = [];
  let curRow = [];
  let curRowW = 0;
  for (const item of items) {
    const needed = curRow.length === 0 ? item.width : curRowW + gap + item.width;
    if (curRow.length > 0 && needed > usableW) {
      rows.push(curRow);
      curRow = [item];
      curRowW = item.width;
    } else {
      curRow.push(item);
      curRowW = needed;
    }
  }
  if (curRow.length > 0) rows.push(curRow);

  const rowHeights = rows.map((r) => Math.max(...r.map((it) => it.height)));
  const totalH = rowHeights.reduce((sum, h) => sum + h, 0) + Math.max(0, rows.length - 1) * gap;
  if (totalH > maxBottom - minTop) {
    return null;
  }

  const placedRects = [...fixedRects];
  const placements = new Map();
  let rowBottomY = maxBottom;

  // Place rows from bottom up so the upper screen remains clear for video,
  // while assigning lower-sorted rows to the bottom (reversing row order for bottom-up Y)
  for (let rIdx = rows.length - 1; rIdx >= 0; rIdx--) {
    const row = rows[rIdx];
    const rowH = rowHeights[rIdx];
    const rowW = row.reduce((sum, it) => sum + it.width, 0) + Math.max(0, row.length - 1) * gap;
    const rowStartX = minLeft + Math.max(0, (usableW - rowW) / 2);
    let cy = rowBottomY - rowH / 2;

    // Ensure row stays clear of fixed rects; if blocked, try nudging row upward
    let rowPlaced = null;
    for (let attempt = 0; attempt < 24; attempt++) {
      if (cy - rowH / 2 < minTop) break;
      const trialEntries = [];
      const trialRects = [];
      let curX = rowStartX;
      let ok = true;

      for (const item of row) {
        let cx = curX + item.width / 2;
        let placed = false;
        while (cx + item.width / 2 <= maxRight + 0.5) {
          const clampedPos = clampButtonPosition((cx / viewportW) * 100, (cy / viewportH) * 100);
          const geom = { xPct: clampedPos.xPct, yPct: clampedPos.yPct, width: item.width, height: item.height };
          const rect = computeButtonRectPx(geom, viewportW, viewportH, safeArea);
          const collides =
            placedRects.some((p) => rectsOverlapPx(rect, p, 2)) ||
            trialRects.some((p) => rectsOverlapPx(rect, p, 2));
          if (!collides) {
            trialEntries.push({ id: item.id, geom, rect });
            trialRects.push(rect);
            curX = rect.right + gap;
            placed = true;
            break;
          }
          cx += Math.max(8, gap + 4);
        }
        if (!placed) {
          ok = false;
          break;
        }
      }

      if (ok) {
        rowPlaced = trialEntries;
        break;
      }
      cy -= Math.max(12, rowH * 0.5);
    }

    if (!rowPlaced) return null;
    for (const entry of rowPlaced) {
      placedRects.push(entry.rect);
      placements.set(entry.id, {
        ...entry.geom,
        hasExplicitLayout: false,
        autoAdjusted: true,
      });
    }
    const minPlacedTop = Math.min(...rowPlaced.map((e) => e.rect.top));
    rowBottomY = minPlacedTop - gap;
  }

  return placements;
}

function tryPackLandscapeWings(movable, fixedRects, viewportW, viewportH, safeArea, scale, gap) {
  const safeLeft = Math.max(0, Number(safeArea?.left) || 0);
  const safeRight = Math.max(0, Number(safeArea?.right) || 0);
  const safeTop = Math.max(0, Number(safeArea?.top) || 0);
  const safeBottom = Math.max(0, Number(safeArea?.bottom) || 0);

  const minLeft = Math.max(safeLeft + 6, viewportW * (BUTTON_POS_BOUNDS.minX / 100));
  const maxRight = Math.min(viewportW - safeRight - 6, viewportW * (BUTTON_POS_BOUNDS.maxX / 100));
  const minTop = Math.max(safeTop + 44, viewportH * (BUTTON_POS_BOUNDS.minY / 100));
  const maxBottom = Math.min(viewportH - safeBottom - 8, viewportH * (BUTTON_POS_BOUNDS.maxY / 100));

  const scaled = movable.map((item) => {
    const w = scaleDimensionForCompact(item.width, scale, 36);
    const h = scaleDimensionForCompact(item.height, scale, 32);
    const isSquare = item.width === item.height;
    const side = isSquare ? Math.max(w, h) : 0;
    return {
      ...item,
      width: isSquare ? side : w,
      height: isSquare ? side : h,
    };
  });

  const leftItems = scaled
    .filter((it) => it.xPct < 50)
    .sort((a, b) => b.yPct - a.yPct || a.xPct - b.xPct);
  const rightItems = scaled
    .filter((it) => it.xPct >= 50)
    .sort((a, b) => b.yPct - a.yPct || b.xPct - a.xPct);

  const placedRects = [...fixedRects];
  const placements = new Map();

  function placeWing(list, side) {
    if (list.length === 0) return true;
    const colW = Math.max(...list.map((it) => it.width));
    let colEdge = side === 'left' ? minLeft : maxRight;
    let curBottom = maxBottom;

    for (const item of list) {
      let placed = false;
      let guard = 0;
      while (!placed && guard < 40) {
        guard += 1;
        if (curBottom - item.height < minTop) {
          colEdge = side === 'left' ? colEdge + colW + gap : colEdge - colW - gap;
          curBottom = maxBottom;
        }
        const cx = side === 'left' ? colEdge + colW / 2 : colEdge - colW / 2;
        if (cx - item.width / 2 < minLeft - 1 || cx + item.width / 2 > maxRight + 1) {
          return false;
        }
        const cy = curBottom - item.height / 2;
        const clampedPos = clampButtonPosition((cx / viewportW) * 100, (cy / viewportH) * 100);
        const geom = { xPct: clampedPos.xPct, yPct: clampedPos.yPct, width: item.width, height: item.height };
        const rect = computeButtonRectPx(geom, viewportW, viewportH, safeArea);
        if (!placedRects.some((p) => rectsOverlapPx(rect, p, 2))) {
          placedRects.push(rect);
          placements.set(item.id, {
            ...geom,
            hasExplicitLayout: false,
            autoAdjusted: true,
          });
          curBottom = rect.top - gap;
          placed = true;
        } else {
          curBottom -= Math.max(10, item.height * 0.5);
        }
      }
      if (!placed) return false;
    }
    return true;
  }

  if (!placeWing(leftItems, 'left') || !placeWing(rightItems, 'right')) {
    return null;
  }
  return placements;
}

/**
 * Resolve every button's geometry for the current orientation & viewport size.
 * If buttons lacking an explicit layout for the current orientation would collide in real pixels,
 * automatically computes non-overlapping positions (and slight compact scaling if needed) within safe bounds.
 */
export function resolveNonOverlappingLayout(
  buttons = [],
  { viewportW = 0, viewportH = 0, orientation = null, safeArea = {}, minGap = 6, forceArrange = false } = {}
) {
  if (!Array.isArray(buttons) || buttons.length === 0) return [];
  const orient =
    orientation === 'portrait' || orientation === 'landscape'
      ? orientation
      : getViewportOrientation(viewportW, viewportH);

  const resolved = buttons.map((btn) => ({
    id: btn.id,
    ...resolveButtonGeometryForOrientation(btn, orient),
    autoAdjusted: false,
  }));

  if (buttons.length <= 1 || !(viewportW > 0) || !(viewportH > 0)) {
    return resolved;
  }

  if (!forceArrange && !hasAnyCollision(resolved, viewportW, viewportH, safeArea, 1, true)) {
    return resolved;
  }

  const fixed = forceArrange ? [] : resolved.filter((r) => r.hasExplicitLayout);
  const movable = forceArrange ? resolved : resolved.filter((r) => !r.hasExplicitLayout);
  if (movable.length === 0) {
    return resolved;
  }

  const fixedRects = fixed.map((entry) => computeButtonRectPx(entry, viewportW, viewportH, safeArea));
  const attempts = [
    { scale: 1, gap: minGap },
    { scale: 0.92, gap: Math.max(4, minGap - 1) },
    { scale: 0.84, gap: Math.max(3, minGap - 2) },
    { scale: 0.76, gap: 3 },
  ];

  let chosenPlacements = null;
  for (const { scale, gap } of attempts) {
    chosenPlacements =
      orient === 'portrait'
        ? tryPackPortraitRows(movable, fixedRects, viewportW, viewportH, safeArea, scale, gap)
        : tryPackLandscapeWings(movable, fixedRects, viewportW, viewportH, safeArea, scale, gap) ||
          tryPackPortraitRows(movable, fixedRects, viewportW, viewportH, safeArea, scale, gap);
    if (chosenPlacements) break;
  }

  if (!chosenPlacements) {
    return resolved;
  }

  return resolved.map((entry) => {
    const adjusted = chosenPlacements.get(entry.id);
    if (!adjusted) return entry;
    return {
      id: entry.id,
      ...adjusted,
      hasExplicitLayout: forceArrange ? true : entry.hasExplicitLayout,
    };
  });
}

export function autoArrangeButtonsForOrientation(buttons = [], options = {}) {
  return resolveNonOverlappingLayout(buttons, { ...options, forceArrange: true });
}

export function isEssentialKeyboardButton(btn) {
  if (!btn || typeof btn !== 'object') return false;
  if (btn.keepAboveKeyboard) return true;
  return btn.type === 'action' && (btn.action === 'soft_keyboard' || btn.action === 'clipboard_sync');
}

export function classifySoftKeyboardBehavior(
  btn,
  {
    yPct = btn?.yPct ?? 50,
    height = btn?.height ?? 42,
    viewportH = 0,
    visualViewportHeight = 0,
    softKeyboardOpen = false,
    keyboardLiftY = 0,
    editing = false,
    suppressBuriedButtons = true,
  } = {}
) {
  if (editing || !softKeyboardOpen || !(keyboardLiftY < 0)) {
    return 'normal';
  }
  if (isEssentialKeyboardButton(btn)) {
    return 'lift';
  }
  if (!suppressBuriedButtons) {
    return 'normal';
  }
  const vh = Number(viewportH);
  if (Number.isFinite(vh) && vh > 0) {
    const btnBottom = (Number(yPct) / 100) * vh + (Number(height) || 42) / 2;
    const vvH = Number(visualViewportHeight);
    const cutoff =
      Number.isFinite(vvH) && vvH > 0 && vvH < vh
        ? vvH
        : Math.min(vh + keyboardLiftY, vh * 0.62);
    return btnBottom > cutoff ? 'suppress' : 'normal';
  }
  return Number(yPct) >= 58 ? 'suppress' : 'normal';
}

export function computeButtonAnchor(btn, viewportW, viewportH, resolvedGeom = null) {
  const vw = viewportW || 1;
  const vh = viewportH || 1;
  const xPct = resolvedGeom?.xPct ?? btn.xPct;
  const yPct = resolvedGeom?.yPct ?? btn.yPct;
  const height = resolvedGeom?.height ?? btn.height ?? 40;
  const x = Math.round((xPct / 100) * vw);
  const y = Math.round(Math.min(vh, (yPct / 100) * vh + height / 2 + 12));
  return { x, y };
}

export function computeButtonStyle(
  btn,
  {
    globalOpacity = 0.85,
    editing = false,
    softKeyboardOpen = false,
    keyboardLiftY = 0,
    resolvedGeom = null,
    orientation = null,
    viewportH = 0,
    visualViewportHeight = 0,
    suppressBuriedButtons = true,
  } = {}
) {
  const geom =
    resolvedGeom ||
    (orientation ? resolveButtonGeometryForOrientation(btn, orientation) : null) || {
      xPct: btn.xPct,
      yPct: btn.yPct,
      width: btn.width,
      height: btn.height,
    };
  const width = geom.width || btn.width || 54;
  const height = geom.height || btn.height || 42;
  const xPct = geom.xPct ?? btn.xPct;
  const yPct = geom.yPct ?? btn.yPct;

  const op = btn.opacity !== null && btn.opacity !== undefined ? btn.opacity : globalOpacity;
  const halfW = Math.ceil(width / 2) + 6;
  const halfH = Math.ceil(height / 2) + 6;
  const style = {
    left: `clamp(calc(env(safe-area-inset-left, 0px) + ${halfW}px), ${xPct}%, calc(100vw - env(safe-area-inset-right, 0px) - ${halfW}px))`,
    top: `clamp(calc(env(safe-area-inset-top, 0px) + ${halfH}px), ${yPct}%, calc(100vh - env(safe-area-inset-bottom, 0px) - ${halfH}px))`,
    width: `${width}px`,
    height: `${height}px`,
    fontSize: `${btn.fontSize || 13}px`,
    borderWidth: `${btn.borderWidth ?? 1}px`,
    opacity: editing ? Math.max(0.45, op) : op,
  };
  if (btn.borderRadius !== null && btn.borderRadius !== undefined) {
    style.borderRadius = `${btn.borderRadius}px`;
  }
  const kbMode = classifySoftKeyboardBehavior(btn, {
    yPct,
    height,
    viewportH,
    visualViewportHeight,
    softKeyboardOpen,
    keyboardLiftY,
    editing,
    suppressBuriedButtons,
  });
  if (kbMode === 'lift') {
    style.transform = `translate3d(-50%, calc(-50% + ${keyboardLiftY}px), 0)`;
  } else if (kbMode === 'suppress') {
    style.opacity = 0;
    style.pointerEvents = 'none';
    style.transform = 'translate3d(-50%, -50%, 0) scale(0.92)';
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
    transform: 'translate3d(0, 0, 0)',
  };
}

/**
 * Compute viewport-clamped placement for the active hold-modifier switcher micro-bar.
 * - When anchored to a visible virtual button, docks tightly on the inward side of that button
 *   so the cursor/thumb never has to cross the center window-switcher overlay.
 * - When launched without an on-screen button (e.g. from Quick Settings Drawer), docks near
 *   top-center below the HUD, clear of center thumbnails and bottom Dock/Taskbar/mobile keys.
 */
export function computeSwitcherBarPlacement({
  anchor = null,
  viewportW = 1280,
  viewportH = 720,
  barW = 124,
  barH = 40,
  gap = 8,
  pad = 10,
} = {}) {
  const vw = Math.max(240, Number(viewportW) || 1280);
  const vh = Math.max(240, Number(viewportH) || 720);
  const w = Math.max(80, Number(barW) || 124);
  const h = Math.max(32, Number(barH) || 40);

  if (!anchor || typeof anchor.xPct !== 'number' || typeof anchor.yPct !== 'number') {
    const rawX = Math.round((vw - w) / 2);
    const rawY = Math.min(64, Math.max(pad, Math.round(vh * 0.12)));
    const pos = clampPanelCoords(rawX, rawY, w, h, vw, vh, pad);
    return { side: 'top', ...pos };
  }

  const btnW = Math.max(28, Number(anchor.width) || 54);
  const btnH = Math.max(28, Number(anchor.height) || 36);
  const halfW = Math.ceil(btnW / 2) + 6;
  const halfH = Math.ceil(btnH / 2) + 6;
  const cx = clampNumber((anchor.xPct / 100) * vw, halfW, Math.max(halfW, vw - halfW));
  const cy = clampNumber((anchor.yPct / 100) * vh, halfH, Math.max(halfH, vh - halfH));
  const btnLeft = cx - btnW / 2;
  const btnRight = cx + btnW / 2;
  const btnTop = cy - btnH / 2;
  const btnBottom = cy + btnH / 2;

  const canFitLeft = btnLeft - gap - w >= pad;
  const canFitRight = btnRight + gap + w <= vw - pad;
  const preferLeft = cx >= vw * 0.5;

  let side = 'top';
  let rawX = cx - w / 2;
  let rawY = btnTop - gap - h;

  if (preferLeft && canFitLeft) {
    side = 'left';
    rawX = btnLeft - gap - w;
    rawY = cy - h / 2;
  } else if (!preferLeft && canFitRight) {
    side = 'right';
    rawX = btnRight + gap;
    rawY = cy - h / 2;
  } else if (canFitLeft) {
    side = 'left';
    rawX = btnLeft - gap - w;
    rawY = cy - h / 2;
  } else if (canFitRight) {
    side = 'right';
    rawX = btnRight + gap;
    rawY = cy - h / 2;
  } else if (btnTop - gap - h >= pad) {
    side = 'above';
    rawX = cx - w / 2;
    rawY = btnTop - gap - h;
  } else {
    side = 'below';
    rawX = cx - w / 2;
    rawY = btnBottom + gap;
  }

  const pos = clampPanelCoords(rawX, rawY, w, h, vw, vh, pad);
  return { side, ...pos };
}

export function supportsTriggerMode(type) {
  return type === 'key' || type === 'combo' || type === 'mouse' || type === 'scroll' || type === 'macro';
}

export function getAllowedTriggerModes(type) {
  if (type === 'scroll') return ['tap', 'hold', 'autotap'];
  if (type === 'macro') return ['tap', 'autotap'];
  if (type === 'combo') return ['tap', 'hold', 'toggle', 'autotap', 'switcher'];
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
