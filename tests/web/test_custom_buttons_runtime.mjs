import assert from 'node:assert/strict';
import test from 'node:test';
import { createCustomButtonsRuntime } from '../../src_assets/common/assets/web/play/custom_buttons_runtime.js';

function createHarness(buttons = []) {
  const sent = [];
  const intervals = new Map();
  let nextTimerId = 1;
  const toggledIds = new Set();
  const autoTapTimers = new Map();
  let streaming = true;
  let editing = false;
  const switcherHistory = [];

  const runtime = createCustomButtonsRuntime({
    getSession: () => ({
      sendControlBinary(pkt) {
        sent.push(pkt);
      },
    }),
    getActiveButtons: () => buttons,
    isStreaming: () => streaming,
    isEditing: () => editing,
    toggledIds,
    autoTapTimers,
    setIntervalFn: (fn, ms) => {
      const id = nextTimerId++;
      intervals.set(id, { fn, ms });
      return id;
    },
    clearIntervalFn: (id) => {
      intervals.delete(id);
    },
    delayFn: async () => {},
    onSwitcherChange: (state) => {
      switcherHistory.push(state);
    },
  });

  return {
    sent,
    intervals,
    toggledIds,
    autoTapTimers,
    switcherHistory,
    runtime,
    setStreaming: (v) => {
      streaming = v;
    },
    setEditing: (v) => {
      editing = v;
    },
  };
}

test('toggle modifier key combines with subsequent tap key and releases cleanly on releaseAllInputs', () => {
  const shiftBtn = { id: 'b-shift', type: 'key', vk: 0xa0, trigger: 'toggle' };
  const keyBtn = { id: 'b-a', type: 'key', vk: 0x41, trigger: 'tap' };
  const h = createHarness([shiftBtn, keyBtn]);

  h.runtime.triggerButtonDown(shiftBtn, 1);
  assert.equal(h.toggledIds.has('b-shift'), true);
  assert.equal(h.sent.length, 1);
  assert.notEqual(h.runtime.getActiveToggledModMask(), 0);

  h.runtime.triggerButtonDown(keyBtn, 2);
  assert.equal(h.sent.length, 3); // down + up

  h.runtime.releaseAllInputs();
  assert.equal(h.toggledIds.size, 0);
  // Shift key-up packet sent on releaseAllInputs
  assert.equal(h.sent.length, 4);
});

test('hold mouse button and hold scroll release timers and held mouse buttons on triggerButtonUp', () => {
  const mouseBtn = { id: 'b-m1', type: 'mouse', mouseButton: 1, trigger: 'hold' };
  const scrollBtn = { id: 'b-scr', type: 'scroll', scrollDir: 'down', scrollStep: 2, trigger: 'hold' };
  const h = createHarness([mouseBtn, scrollBtn]);

  h.runtime.triggerButtonDown(mouseBtn, 10);
  assert.equal(h.sent.length, 1);
  h.runtime.triggerButtonUp(10);
  assert.equal(h.sent.length, 2);

  h.runtime.triggerButtonDown(scrollBtn, 11);
  assert.equal(h.sent.length, 3);
  assert.equal(h.intervals.size, 1);
  const [entry] = h.intervals.values();
  entry.fn();
  assert.equal(h.sent.length, 4);
  h.runtime.triggerButtonUp(11);
  assert.equal(h.intervals.size, 0);
});

test('autotap starts and stops interval timer and auto-cancels when streaming stops', () => {
  const btn = { id: 'b-fire', type: 'key', vk: 0x20, trigger: 'autotap', autoTapMs: 80 };
  const h = createHarness([btn]);

  h.runtime.triggerButtonDown(btn, 1);
  assert.equal(h.autoTapTimers.has('b-fire'), true);
  assert.equal(h.sent.length, 2); // immediate pulse

  const timerId = h.autoTapTimers.get('b-fire');
  h.intervals.get(timerId).fn();
  assert.equal(h.sent.length, 4);

  // Stopping streaming cancels auto-tap on next tick
  h.setStreaming(false);
  h.intervals.get(timerId).fn();
  assert.equal(h.autoTapTimers.has('b-fire'), false);
  assert.equal(h.intervals.size, 0);
});

test('macro sequence executes steps and aborts immediately when releaseAllInputs invalidates token', async () => {
  const macroBtn = {
    id: 'b-macro',
    type: 'macro',
    trigger: 'tap',
    macroSteps: [
      { kind: 'combo', modifiers: [0x5b], vk: 0x41 },
      { kind: 'delay', delayMs: 20 },
      { kind: 'text', text: 'hi' },
    ],
  };

  let resumeDelay;
  const sent = [];
  const runtime = createCustomButtonsRuntime({
    getSession: () => ({
      sendControlBinary(pkt) {
        sent.push(pkt);
      },
    }),
    getActiveButtons: () => [macroBtn],
    delayFn: () =>
      new Promise((resolve) => {
        resumeDelay = resolve;
      }),
  });

  const promise = runtime.runMacroSequence(macroBtn);
  // Combo step sent before delay: mod down + key down + key up + mod up = 4 packets
  assert.equal(sent.length, 4);

  // Release all inputs invalidates macroRunToken while awaiting delay
  runtime.releaseAllInputs();
  resumeDelay();
  await promise;

  // Text step must NOT fire after invalidation
  assert.equal(sent.length, 4);
});

function decodeKbPacket(pkt) {
  const view = new DataView(pkt.buffer, pkt.byteOffset, pkt.byteLength);
  return {
    down: view.getUint32(4, true) === 0x00000003,
    vk: view.getUint16(9, true) & 0xff,
    modifiers: view.getUint8(11),
  };
}

test('switcher combo holds modifier across repeated taps, steps backward with Shift, and commits/cancels cleanly', () => {
  const altTabBtn = {
    id: 'win-alttab',
    label: 'AltTab',
    type: 'combo',
    modifiers: [0xa4],
    vk: 0x09,
    trigger: 'switcher',
  };
  const h = createHarness([altTabBtn]);

  // 1st tap: Alt down + Tab down + Tab up (Alt remains held)
  h.runtime.triggerButtonDown(altTabBtn, 1);
  assert.equal(h.sent.length, 3);
  assert.deepEqual(h.sent.map(decodeKbPacket), [
    { down: true, vk: 0xa4, modifiers: 0x04 },
    { down: true, vk: 0x09, modifiers: 0x04 },
    { down: false, vk: 0x09, modifiers: 0x04 },
  ]);
  assert.equal(h.runtime.getActiveSwitcher()?.id, 'win-alttab');
  assert.equal(h.runtime.getActiveSwitcher()?.stepCount, 1);

  // 2nd tap: only Tab down + Tab up while Alt stays held
  h.runtime.triggerButtonDown(altTabBtn, 2);
  assert.equal(h.sent.length, 5);
  assert.deepEqual(h.sent.slice(3).map(decodeKbPacket), [
    { down: true, vk: 0x09, modifiers: 0x04 },
    { down: false, vk: 0x09, modifiers: 0x04 },
  ]);
  assert.equal(h.runtime.getActiveSwitcher()?.stepCount, 2);

  // Step backward: Shift down + Tab down/up + Shift up
  assert.equal(h.runtime.stepSwitcher(-1), true);
  assert.equal(h.sent.length, 9);
  assert.deepEqual(h.sent.slice(5).map(decodeKbPacket), [
    { down: true, vk: 0xa0, modifiers: 0x05 },
    { down: true, vk: 0x09, modifiers: 0x05 },
    { down: false, vk: 0x09, modifiers: 0x05 },
    { down: false, vk: 0xa0, modifiers: 0x04 },
  ]);

  // Commit: releases Alt and clears switcher state
  assert.equal(h.runtime.commitSwitcher(), true);
  assert.equal(h.runtime.getActiveSwitcher(), null);
  assert.deepEqual(decodeKbPacket(h.sent[9]), { down: false, vk: 0xa4, modifiers: 0x00 });

  // Cancel sends Esc tap + Alt up
  h.runtime.startOrStepSwitcher({ id: 'quick-sw', label: '⌘ Tab', modifiers: [0x5b], vk: 0x09 });
  const beforeCancel = h.sent.length;
  assert.equal(h.runtime.cancelSwitcher(), true);
  assert.equal(h.runtime.getActiveSwitcher(), null);
  assert.deepEqual(h.sent.slice(beforeCancel).map(decodeKbPacket), [
    { down: true, vk: 0x1b, modifiers: 0x08 },
    { down: false, vk: 0x1b, modifiers: 0x08 },
    { down: false, vk: 0x5b, modifiers: 0x00 },
  ]);

  // releaseAllInputs also clears active switcher and releases held modifier
  h.runtime.triggerButtonDown(altTabBtn, 3);
  assert.equal(h.runtime.getActiveSwitcher()?.id, 'win-alttab');
  const beforeRelease = h.sent.length;
  h.runtime.releaseAllInputs();
  assert.equal(h.runtime.getActiveSwitcher(), null);
  assert.deepEqual(decodeKbPacket(h.sent[beforeRelease]), { down: false, vk: 0xa4, modifiers: 0x00 });
});

test('toggle modifier includes its own modifier bitmask on keydown and is not prematurely released by switcher commit', () => {
  const altToggle = { id: 'mwin-alt', type: 'key', vk: 0xa4, trigger: 'toggle' };
  const altTabBtn = {
    id: 'mwin-alttab',
    label: 'AltTab',
    type: 'combo',
    modifiers: [0xa4],
    vk: 0x09,
    trigger: 'switcher',
  };
  const h = createHarness([altToggle, altTabBtn]);

  h.runtime.triggerButtonDown(altToggle, 1);
  assert.deepEqual(decodeKbPacket(h.sent[0]), { down: true, vk: 0xa4, modifiers: 0x04 });

  h.runtime.triggerButtonDown(altTabBtn, 2);
  const beforeCommit = h.sent.length;
  h.runtime.commitSwitcher();
  // Alt is still toggled by mwin-alt, so commitSwitcher must NOT send Alt keyup
  assert.equal(h.sent.length, beforeCommit);
  assert.equal(h.toggledIds.has('mwin-alt'), true);
});
