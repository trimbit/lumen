import assert from 'node:assert/strict';
import test from 'node:test';
import {
  BUTTON_POS_BOUNDS,
  BUTTON_SIZE_BOUNDS,
  FAB_POS_BOUNDS,
  adjustTemplateForPlatform,
  applyDragDeltaToPositions,
  clampButtonPosition,
  clampFabPosition,
  clampPanelCoords,
  computeAlignedPositions,
  computeButtonAnchor,
  computeButtonStyle,
  computeCircleSize,
  computeDistributedPositions,
  computeDraggedButtonPosition,
  computeDraggedFabPosition,
  computeDuplicateOffsetPosition,
  computeMatchedSizes,
  computeNewButtonPlacement,
  computeNudgedPositions,
  computePanelInlineStyle,
  computeQuickPlacePosition,
  computeResizedDimensions,
  computeSnapDragDeltas,
  getAllowedTriggerModes,
  getNextTriggerMode,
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
    transform: 'none',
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
  assert.equal(runtimeStyle.transform, 'translate(-50%, calc(-50% + -120px))');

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
  assert.deepEqual(getAllowedTriggerModes('key'), ['tap', 'hold', 'toggle', 'autotap']);

  assert.equal(getNextTriggerMode('macro', 'tap'), 'autotap');
  assert.equal(getNextTriggerMode('macro', 'autotap'), 'tap');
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
