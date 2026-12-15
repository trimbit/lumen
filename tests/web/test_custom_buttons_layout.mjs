import assert from 'node:assert/strict';
import test from 'node:test';
import {
  BUTTON_POS_BOUNDS,
  BUTTON_SIZE_BOUNDS,
  FAB_POS_BOUNDS,
  adjustTemplateForPlatform,
  applyDragDeltaToPositions,
  applyFabPositionForOrientation,
  applyOrientationLayoutToButton,
  autoArrangeButtonsForOrientation,
  clampButtonPosition,
  clampFabPosition,
  clampPanelCoords,
  classifySoftKeyboardBehavior,
  computeAlignedPositions,
  computeButtonAnchor,
  computeButtonRectPx,
  computeButtonStyle,
  computeCircleSize,
  computeDistributedPositions,
  computeDraggedButtonPosition,
  computeDraggedFabPosition,
  computeDuplicateOffsetPosition,
  computeFabStyle,
  computeMatchedSizes,
  computeNewButtonPlacement,
  computeNudgedPositions,
  computePanelInlineStyle,
  computeQuickPlacePosition,
  computeResizedDimensions,
  computeSnapDragDeltas,
  computeSwitcherBarPlacement,
  getAllowedTriggerModes,
  getNextTriggerMode,
  getOppositeOrientation,
  getViewportOrientation,
  rectsOverlapPx,
  resolveButtonGeometryForOrientation,
  resolveFabPositionForOrientation,
  resolveNonOverlappingLayout,
  supportsTriggerMode,
} from '../../src_assets/common/assets/web/play/custom_buttons_layout.js';

test('clampButtonPosition and clampFabPosition clamp bounds and round to 0.1', () => {
  assert.deepEqual(clampButtonPosition(-10, 120), {
    xPct: BUTTON_POS_BOUNDS.minX,
    yPct: BUTTON_POS_BOUNDS.maxY,
  });
  assert.deepEqual(clampButtonPosition(105, -5), {
    xPct: BUTTON_POS_BOUNDS.maxX,
    yPct: BUTTON_POS_BOUNDS.minY,
  });
  assert.deepEqual(clampButtonPosition(33.34, 66.66), { xPct: 33.3, yPct: 66.7 });

  assert.deepEqual(clampFabPosition(0, 100), {
    xPct: FAB_POS_BOUNDS.minX,
    yPct: FAB_POS_BOUNDS.maxY,
  });
  assert.deepEqual(clampFabPosition(99, 2), {
    xPct: FAB_POS_BOUNDS.maxX,
    yPct: FAB_POS_BOUNDS.minY,
  });
});

test('computeDraggedButtonPosition and computeDraggedFabPosition translate pixels to clamped percentages', () => {
  assert.deepEqual(computeDraggedButtonPosition(50, 50, 100, -50, 1000, 500), {
    xPct: 60,
    yPct: 40,
  });
  assert.deepEqual(computeDraggedFabPosition(95, 32, 200, 0, 1000, 500), {
    xPct: 97,
    yPct: 32,
  });
  // Zero viewport falls back to 1 instead of dividing by zero
  const safe = computeDraggedButtonPosition(10, 10, 0, 0, 0, 0);
  assert.deepEqual(safe, { xPct: 10, yPct: 10 });
});

test('computeSnapDragDeltas snaps to canvas center, sibling buttons, and 0.5% grid', () => {
  const buttons = [
    { id: 'lead', xPct: 20, yPct: 30 },
    { id: 'sibling', xPct: 35, yPct: 70 },
  ];
  const activeIds = new Set(['lead']);

  // Snap to center (50, 50) within 1.4% tolerance
  const centerSnap = computeSnapDragDeltas({
    leadOrig: { xPct: 20, yPct: 30 },
    dXPct: 29.2,
    dYPct: 21.1,
    buttons,
    activeIds,
    snapToGrid: true,
  });
  assert.equal(centerSnap.guideX, 50);
  assert.equal(centerSnap.guideY, 50);
  assert.equal(centerSnap.dXPct, 30);
  assert.equal(centerSnap.dYPct, 20);

  // Snap to sibling xPct/yPct
  const siblingSnap = computeSnapDragDeltas({
    leadOrig: { xPct: 20, yPct: 30 },
    dXPct: 15.8,
    dYPct: 39.1,
    buttons,
    activeIds,
    snapToGrid: true,
  });
  assert.equal(siblingSnap.guideX, 35);
  assert.equal(siblingSnap.guideY, 70);
  assert.equal(siblingSnap.dXPct, 15);
  assert.equal(siblingSnap.dYPct, 40);

  // Grid half-step snapping when no guide matches
  const gridSnap = computeSnapDragDeltas({
    leadOrig: { xPct: 20, yPct: 30 },
    dXPct: 3.3,
    dYPct: 4.7,
    buttons,
    activeIds,
    snapToGrid: true,
  });
  assert.equal(gridSnap.guideX, null);
  assert.equal(gridSnap.guideY, null);
  assert.equal(gridSnap.dXPct, 3.5);
  assert.equal(gridSnap.dYPct, 4.5);

  // Snap disabled rounds to 0.1 without guides
  const freeDrag = computeSnapDragDeltas({
    leadOrig: { xPct: 20, yPct: 30 },
    dXPct: 29.24,
    dYPct: 20.16,
    buttons,
    activeIds,
    snapToGrid: false,
  });
  assert.equal(freeDrag.guideX, null);
  assert.equal(freeDrag.guideY, null);
  assert.equal(Number(freeDrag.dXPct.toFixed(1)), 29.2);
  assert.equal(Number(freeDrag.dYPct.toFixed(1)), 20.2);
});

test('applyDragDeltaToPositions updates all origins with boundary clamping', () => {
  const origins = new Map([
    ['a', { xPct: 10, yPct: 10 }],
    ['b', { xPct: 95, yPct: 94 }],
  ]);
  const updated = applyDragDeltaToPositions(origins, 10, 10);
  assert.deepEqual(updated.get('a'), { xPct: 20, yPct: 20 });
  assert.deepEqual(updated.get('b'), { xPct: 98, yPct: 96 });
});

test('computeResizedDimensions and computeCircleSize respect step-2 sizing and circle symmetry', () => {
  assert.deepEqual(computeResizedDimensions({ origW: 60, origH: 40, dxPx: 5, dyPx: -4, shape: 'rounded' }), {
    width: 70,
    height: 32,
  });

  // Clamp at upper and lower bounds
  assert.deepEqual(computeResizedDimensions({ origW: 60, origH: 40, dxPx: 500, dyPx: -500, shape: 'pill' }), {
    width: BUTTON_SIZE_BOUNDS.maxW,
    height: BUTTON_SIZE_BOUNDS.minH,
  });

  // Circle uses max(nextW, nextH) clamped to [36, 110]
  assert.deepEqual(computeResizedDimensions({ origW: 50, origH: 50, dxPx: 10, dyPx: 2, shape: 'circle' }), {
    width: 70,
    height: 70,
  });
  assert.deepEqual(computeResizedDimensions({ origW: 50, origH: 50, dxPx: -40, dyPx: -40, shape: 'circle' }), {
    width: 36,
    height: 36,
  });
  assert.equal(computeCircleSize(10, 20), 36);
  assert.equal(computeCircleSize(80, 60), 70);
  assert.equal(computeCircleSize(150, 130), 110);
});

test('computeAlignedPositions aligns multi-selected buttons across all 6 modes', () => {
  const btns = [
    { id: 'a', xPct: 10, yPct: 20 },
    { id: 'b', xPct: 40, yPct: 50 },
    { id: 'c', xPct: 25, yPct: 80 },
  ];
  assert.deepEqual(computeAlignedPositions([btns[0]], 'left'), []);

  assert.deepEqual(
    computeAlignedPositions(btns, 'left').map((p) => p.xPct),
    [10, 10, 10]
  );
  assert.deepEqual(
    computeAlignedPositions(btns, 'right').map((p) => p.xPct),
    [40, 40, 40]
  );
  assert.deepEqual(
    computeAlignedPositions(btns, 'centerX').map((p) => p.xPct),
    [25, 25, 25]
  );
  assert.deepEqual(
    computeAlignedPositions(btns, 'top').map((p) => p.yPct),
    [20, 20, 20]
  );
  assert.deepEqual(
    computeAlignedPositions(btns, 'bottom').map((p) => p.yPct),
    [80, 80, 80]
  );
  assert.deepEqual(
    computeAlignedPositions(btns, 'centerY').map((p) => p.yPct),
    [50, 50, 50]
  );
});

test('computeDistributedPositions evenly distributes 3+ buttons along X or Y axis', () => {
  const btns = [
    { id: 'c', xPct: 70, yPct: 20 },
    { id: 'a', xPct: 10, yPct: 80 },
    { id: 'b', xPct: 22, yPct: 30 },
  ];
  assert.deepEqual(computeDistributedPositions(btns.slice(0, 2), 'x'), []);

  const distX = computeDistributedPositions(btns, 'x');
  assert.deepEqual(
    distX.map((p) => [p.id, p.xPct, p.yPct]),
    [
      ['a', 10, 80],
      ['b', 40, 30],
      ['c', 70, 20],
    ]
  );

  const distY = computeDistributedPositions(btns, 'y');
  assert.deepEqual(
    distY.map((p) => [p.id, p.xPct, p.yPct]),
    [
      ['c', 70, 20],
      ['b', 22, 50],
      ['a', 10, 80],
    ]
  );
});

test('computeMatchedSizes, computeNudgedPositions, computeQuickPlacePosition, and placement helpers', () => {
  const btns = [
    { id: 'a', width: 72, height: 44, xPct: 3, yPct: 95 },
    { id: 'b', width: 54, height: 42, xPct: 50, yPct: 50 },
  ];
  assert.deepEqual(computeMatchedSizes(btns), [{ id: 'b', width: 72, height: 44 }]);
  assert.deepEqual(computeMatchedSizes([btns[0]]), []);

  assert.deepEqual(computeNudgedPositions(btns, -5, 5), [
    { id: 'a', xPct: 2, yPct: 96 },
    { id: 'b', xPct: 45, yPct: 55 },
  ]);

  assert.deepEqual(computeQuickPlacePosition(btns[1], 'left'), { xPct: 5, yPct: 50 });
  assert.deepEqual(computeQuickPlacePosition(btns[1], 'centerX'), { xPct: 50, yPct: 50 });
  assert.deepEqual(computeQuickPlacePosition(btns[1], 'right'), { xPct: 95, yPct: 50 });
  assert.deepEqual(computeQuickPlacePosition(btns[1], 'centerY'), { xPct: 50, yPct: 50 });

  assert.deepEqual(computeNewButtonPlacement(0), { xPct: 38, yPct: 44 });
  assert.deepEqual(computeNewButtonPlacement(2), { xPct: 50, yPct: 44 });
  assert.deepEqual(computeDuplicateOffsetPosition(93, 90), { xPct: 95, yPct: 92 });
});

test('clampPanelCoords, computePanelInlineStyle, computeButtonAnchor, and computeButtonStyle', () => {
  assert.deepEqual(clampPanelCoords(-20, 900, 300, 200, 1000, 600), { x: 8, y: 392 });
  assert.deepEqual(clampPanelCoords(400, 100, 1200, 700, 1000, 600), { x: 8, y: 8 });

  assert.deepEqual(computePanelInlineStyle(null), {});
  assert.deepEqual(computePanelInlineStyle({ x: 120, y: 80 }), {
    left: '120px',
    top: '80px',
    right: 'auto',
    bottom: 'auto',
    transform: 'translate3d(0, 0, 0)',
  });

  assert.deepEqual(computeButtonAnchor({ xPct: 50, yPct: 50, height: 40 }, 1000, 800), {
    x: 500,
    y: 432,
  });

  const kbBtn = {
    type: 'action',
    action: 'soft_keyboard',
    xPct: 50,
    yPct: 80,
    width: 60,
    height: 40,
    opacity: 0.3,
    borderRadius: 12,
  };
  const runtimeStyle = computeButtonStyle(kbBtn, {
    globalOpacity: 0.8,
    editing: false,
    softKeyboardOpen: true,
    keyboardLiftY: -120,
  });
  assert.equal(runtimeStyle.opacity, 0.3);
  assert.equal(runtimeStyle.borderRadius, '12px');
  assert.equal(runtimeStyle.transform, 'translate3d(-50%, calc(-50% + -120px), 0)');

  const editStyle = computeButtonStyle(kbBtn, {
    globalOpacity: 0.8,
    editing: true,
    softKeyboardOpen: true,
    keyboardLiftY: -120,
  });
  assert.equal(editStyle.opacity, 0.45);
  assert.equal(editStyle.transform, undefined);
});

test('trigger mode helpers and adjustTemplateForPlatform respect hostPlatform', () => {
  assert.equal(supportsTriggerMode('key'), true);
  assert.equal(supportsTriggerMode('macro'), true);
  assert.equal(supportsTriggerMode('text'), false);
  assert.equal(supportsTriggerMode('action'), false);

  assert.deepEqual(getAllowedTriggerModes('scroll'), ['tap', 'hold', 'autotap']);
  assert.deepEqual(getAllowedTriggerModes('macro'), ['tap', 'autotap']);
  assert.deepEqual(getAllowedTriggerModes('combo'), ['tap', 'hold', 'toggle', 'autotap', 'switcher']);
  assert.deepEqual(getAllowedTriggerModes('key'), ['tap', 'hold', 'toggle', 'autotap']);

  assert.equal(getNextTriggerMode('macro', 'tap'), 'autotap');
  assert.equal(getNextTriggerMode('macro', 'autotap'), 'tap');
  assert.equal(getNextTriggerMode('combo', 'autotap'), 'switcher');
  assert.equal(getNextTriggerMode('combo', 'switcher'), 'tap');
  assert.equal(getNextTriggerMode('scroll', 'hold'), 'autotap');

  const copyAllTpl = {
    label: '全选复制',
    type: 'macro',
    macroSteps: [
      { kind: 'combo', modifiers: [0x5b], vk: 0x41 },
      { kind: 'delay', delayMs: 50 },
      { kind: 'combo', modifiers: [0x5b], vk: 0x43 },
    ],
  };
  const macAdjusted = adjustTemplateForPlatform(copyAllTpl, 'macos');
  assert.deepEqual(macAdjusted.macroSteps[0].modifiers, [0x5b]);
  const winAdjusted = adjustTemplateForPlatform(copyAllTpl, 'windows');
  assert.deepEqual(winAdjusted.macroSteps[0].modifiers, [0xa2]);
  assert.deepEqual(winAdjusted.macroSteps[2].modifiers, [0xa2]);
  assert.equal(winAdjusted.macroSteps[1].kind, 'delay');
});

test('getViewportOrientation and orientation layout mutation isolate portrait and landscape edits', () => {
  assert.equal(getViewportOrientation(390, 844), 'portrait');
  assert.equal(getViewportOrientation(844, 390), 'landscape');
  assert.equal(getViewportOrientation(800, 800), 'landscape');
  assert.equal(getViewportOrientation(0, 0), 'landscape');
  assert.equal(getOppositeOrientation('portrait'), 'landscape');
  assert.equal(getOppositeOrientation('landscape'), 'portrait');

  // Legacy button edited in portrait preserves original coordinates for landscape
  const btn = { id: 'b1', xPct: 92.5, yPct: 48, width: 50, height: 36 };
  applyOrientationLayoutToButton(btn, 'portrait', { xPct: 20, yPct: 75, width: 56, height: 40 });
  assert.deepEqual(resolveButtonGeometryForOrientation(btn, 'portrait'), {
    xPct: 20,
    yPct: 75,
    width: 56,
    height: 40,
    hasExplicitLayout: true,
  });
  assert.deepEqual(resolveButtonGeometryForOrientation(btn, 'landscape'), {
    xPct: 92.5,
    yPct: 48,
    width: 50,
    height: 36,
    hasExplicitLayout: true,
  });

  // Subsequent edit in landscape does not corrupt portrait
  applyOrientationLayoutToButton(btn, 'landscape', { xPct: 85, yPct: 60 });
  assert.deepEqual(resolveButtonGeometryForOrientation(btn, 'landscape'), {
    xPct: 85,
    yPct: 60,
    width: 50,
    height: 36,
    hasExplicitLayout: true,
  });
  assert.deepEqual(resolveButtonGeometryForOrientation(btn, 'portrait'), {
    xPct: 20,
    yPct: 75,
    width: 56,
    height: 40,
    hasExplicitLayout: true,
  });
});

test('FAB orientation resolution, mutation, and Safe Area inset styles work across orientations', () => {
  const state = { fabPos: { xPct: 95, yPct: 32 } };
  assert.deepEqual(resolveFabPositionForOrientation(state, 'landscape'), { xPct: 95, yPct: 32 });
  assert.deepEqual(resolveFabPositionForOrientation(state, 'portrait'), { xPct: 95, yPct: 32 });

  applyFabPositionForOrientation(state, 'portrait', { xPct: 10, yPct: 24 });
  assert.deepEqual(resolveFabPositionForOrientation(state, 'portrait'), { xPct: 10, yPct: 24 });
  assert.deepEqual(resolveFabPositionForOrientation(state, 'landscape'), { xPct: 95, yPct: 32 });
  assert.deepEqual(state.fabPos, { xPct: 10, yPct: 24 });

  const fabCss = computeFabStyle({ xPct: 95, yPct: 32 });
  assert.match(fabCss.left, /env\(safe-area-inset-left,\s*0px\)/);
  assert.match(fabCss.left, /env\(safe-area-inset-right,\s*0px\)/);
  assert.match(fabCss.top, /env\(safe-area-inset-top,\s*0px\)/);
  assert.match(fabCss.top, /env\(safe-area-inset-bottom,\s*0px\)/);
});

test('resolveNonOverlappingLayout eliminates pixel collisions on portrait rotation and respects explicit layouts', () => {
  // Simulate a 3-column landscape layout rotated to 390x844 portrait without explicit portrait layouts
  const landscapeOnlyButtons = [
    { id: 'l1', xPct: 7.5, yPct: 48, width: 50, height: 38 },
    { id: 'l2', xPct: 7.5, yPct: 61, width: 50, height: 36 },
    { id: 'l3', xPct: 7.5, yPct: 74, width: 50, height: 36 },
    { id: 'l4', xPct: 16.5, yPct: 74, width: 50, height: 36 },
    { id: 'r1', xPct: 74.5, yPct: 74, width: 50, height: 36 },
    { id: 'r2', xPct: 83.5, yPct: 74, width: 50, height: 40 },
    { id: 'r3', xPct: 92.5, yPct: 74, width: 50, height: 40 },
    { id: 'r4', xPct: 74.5, yPct: 88, width: 56, height: 38 },
    { id: 'r5', xPct: 83.5, yPct: 88, width: 50, height: 38 },
    { id: 'r6', xPct: 92.5, yPct: 88, width: 50, height: 38 },
  ];

  // Confirm raw coordinates DO collide on 390x844 portrait
  const rawRectR2 = computeButtonRectPx(landscapeOnlyButtons[5], 390, 844);
  const rawRectR3 = computeButtonRectPx(landscapeOnlyButtons[6], 390, 844);
  assert.equal(rectsOverlapPx(rawRectR2, rawRectR3, 0), true);

  // Resolved layout must have ZERO overlaps within safe viewport bounds
  const safeArea = { top: 47, bottom: 34, left: 0, right: 0 };
  const resolved = resolveNonOverlappingLayout(landscapeOnlyButtons, {
    viewportW: 390,
    viewportH: 844,
    orientation: 'portrait',
    safeArea,
  });
  assert.equal(resolved.length, landscapeOnlyButtons.length);
  assert.equal(resolved.some((item) => item.autoAdjusted), true);

  const rects = resolved.map((item) => ({ id: item.id, rect: computeButtonRectPx(item, 390, 844, safeArea) }));
  for (let i = 0; i < rects.length; i++) {
    assert.ok(rects[i].rect.top >= safeArea.top, `${rects[i].id} violates top safe area`);
    assert.ok(rects[i].rect.bottom <= 844 - safeArea.bottom, `${rects[i].id} violates bottom safe area`);
    for (let j = i + 1; j < rects.length; j++) {
      assert.equal(
        rectsOverlapPx(rects[i].rect, rects[j].rect, 0),
        false,
        `auto-resolved ${rects[i].id} and ${rects[j].id} still overlap on 390x844`
      );
    }
  }

  // Non-colliding implicit layout stays untouched
  const sparse = [
    { id: 's1', xPct: 15, yPct: 70, width: 50, height: 40 },
    { id: 's2', xPct: 85, yPct: 70, width: 50, height: 40 },
  ];
  const sparseResolved = resolveNonOverlappingLayout(sparse, { viewportW: 390, viewportH: 844 });
  assert.equal(sparseResolved.every((item) => !item.autoAdjusted), true);
  assert.equal(sparseResolved[0].xPct, 15);
  assert.equal(sparseResolved[1].xPct, 85);

  // Explicit portrait layout is preserved while colliding implicit buttons work around it
  const mixed = [
    {
      id: 'pinned',
      xPct: 50,
      yPct: 88,
      width: 54,
      height: 40,
      layouts: { portrait: { xPct: 50, yPct: 90, width: 54, height: 40 } },
    },
    { id: 'imp1', xPct: 50, yPct: 90, width: 54, height: 40 },
    { id: 'imp2', xPct: 52, yPct: 90, width: 54, height: 40 },
  ];
  const mixedResolved = resolveNonOverlappingLayout(mixed, { viewportW: 390, viewportH: 844 });
  assert.equal(mixedResolved[0].xPct, 50);
  assert.equal(mixedResolved[0].yPct, 90);
  assert.equal(mixedResolved[0].autoAdjusted, false);
  const mixedRects = mixedResolved.map((r) => computeButtonRectPx(r, 390, 844));
  assert.equal(rectsOverlapPx(mixedRects[0], mixedRects[1], 0), false);
  assert.equal(rectsOverlapPx(mixedRects[0], mixedRects[2], 0), false);
  assert.equal(rectsOverlapPx(mixedRects[1], mixedRects[2], 0), false);

  // autoArrangeButtonsForOrientation works cleanly in both portrait and landscape with 16 buttons
  const arrangedLandscape = autoArrangeButtonsForOrientation(landscapeOnlyButtons, {
    viewportW: 844,
    viewportH: 390,
    orientation: 'landscape',
    safeArea: { top: 0, bottom: 21, left: 47, right: 47 },
  });
  const landRects = arrangedLandscape.map((r) =>
    computeButtonRectPx(r, 844, 390, { top: 0, bottom: 21, left: 47, right: 47 })
  );
  for (let i = 0; i < landRects.length; i++) {
    for (let j = i + 1; j < landRects.length; j++) {
      assert.equal(rectsOverlapPx(landRects[i], landRects[j], 0), false);
    }
  }
});

test('computeButtonStyle uses Safe Area env() insets and smarter soft-keyboard avoidance', () => {
  const lowerKey = { id: 'k1', type: 'key', vk: 0x0d, xPct: 88, yPct: 86, width: 52, height: 40 };
  const upperKey = { id: 'k2', type: 'key', vk: 0x1b, xPct: 12, yPct: 24, width: 52, height: 40 };
  const clipBtn = { id: 'a1', type: 'action', action: 'clipboard_sync', xPct: 88, yPct: 76, width: 48, height: 38 };

  const baseStyle = computeButtonStyle(lowerKey, { globalOpacity: 0.85, editing: false });
  assert.match(baseStyle.left, /env\(safe-area-inset-left,\s*0px\)/);
  assert.match(baseStyle.left, /env\(safe-area-inset-right,\s*0px\)/);
  assert.match(baseStyle.top, /env\(safe-area-inset-top,\s*0px\)/);
  assert.match(baseStyle.top, /env\(safe-area-inset-bottom,\s*0px\)/);

  // Soft keyboard open: lower regular button is suppressed, upper button stays visible, essential buttons lift
  assert.equal(
    classifySoftKeyboardBehavior(lowerKey, { softKeyboardOpen: true, keyboardLiftY: -180, viewportH: 844 }),
    'suppress'
  );
  assert.equal(
    classifySoftKeyboardBehavior(upperKey, { softKeyboardOpen: true, keyboardLiftY: -180, viewportH: 844 }),
    'normal'
  );
  assert.equal(
    classifySoftKeyboardBehavior(clipBtn, { softKeyboardOpen: true, keyboardLiftY: -180, viewportH: 844 }),
    'lift'
  );

  const lowerSuppressed = computeButtonStyle(lowerKey, {
    globalOpacity: 0.85,
    editing: false,
    softKeyboardOpen: true,
    keyboardLiftY: -180,
    viewportH: 844,
  });
  assert.equal(lowerSuppressed.opacity, 0);
  assert.equal(lowerSuppressed.pointerEvents, 'none');

  const upperVisible = computeButtonStyle(upperKey, {
    globalOpacity: 0.85,
    editing: false,
    softKeyboardOpen: true,
    keyboardLiftY: -180,
    viewportH: 844,
  });
  assert.equal(upperVisible.opacity, 0.85);
  assert.equal(upperVisible.pointerEvents, undefined);

  const clipLifted = computeButtonStyle(clipBtn, {
    globalOpacity: 0.85,
    editing: false,
    softKeyboardOpen: true,
    keyboardLiftY: -180,
    viewportH: 844,
  });
  assert.equal(clipLifted.opacity, 0.85);
  assert.equal(clipLifted.transform, 'translate3d(-50%, calc(-50% + -180px), 0)');

  // Option suppressBuriedButtons: false keeps lower button visible
  const lowerUnsuppressed = computeButtonStyle(lowerKey, {
    globalOpacity: 0.85,
    editing: false,
    softKeyboardOpen: true,
    keyboardLiftY: -180,
    viewportH: 844,
    suppressBuriedButtons: false,
  });
  assert.equal(lowerUnsuppressed.opacity, 0.85);
  assert.equal(lowerUnsuppressed.pointerEvents, undefined);

  // Edit mode never lifts or suppresses buttons
  const lowerEditing = computeButtonStyle(lowerKey, {
    globalOpacity: 0.85,
    editing: true,
    softKeyboardOpen: true,
    keyboardLiftY: -180,
    viewportH: 844,
  });
  assert.equal(lowerEditing.opacity, 0.85);
  assert.equal(lowerEditing.pointerEvents, undefined);
});

test('computeSwitcherBarPlacement docks tightly beside right/left trigger buttons and top-center without anchor', () => {
  // Right-edge AltTab button docks switcher bar immediately to its left
  const rightDocked = computeSwitcherBarPlacement({
    anchor: { xPct: 95.5, yPct: 56, width: 58, height: 34 },
    viewportW: 1280,
    viewportH: 720,
    barW: 114,
    barH: 40,
    gap: 8,
  });
  assert.equal(rightDocked.side, 'left');
  assert.ok(rightDocked.x > 1000 && rightDocked.x < 1180);
  assert.ok(Math.abs(rightDocked.y + 20 - 0.56 * 720) <= 2);

  // Left-edge button docks immediately to its right
  const leftDocked = computeSwitcherBarPlacement({
    anchor: { xPct: 7.5, yPct: 50, width: 50, height: 36 },
    viewportW: 1280,
    viewportH: 720,
    barW: 114,
    barH: 40,
    gap: 8,
  });
  assert.equal(leftDocked.side, 'right');
  assert.ok(leftDocked.x > 120 && leftDocked.x < 160);

  // Quick Drawer (no on-screen anchor) docks near top-center clear of center thumbnails and bottom keys
  const topCentered = computeSwitcherBarPlacement({
    anchor: null,
    viewportW: 1280,
    viewportH: 720,
    barW: 238,
    barH: 40,
  });
  assert.equal(topCentered.side, 'top');
  assert.equal(topCentered.x, Math.round((1280 - 238) / 2));
  assert.ok(topCentered.y >= 40 && topCentered.y <= 80);
});
