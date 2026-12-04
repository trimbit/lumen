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
  });

  return {
    sent,
    intervals,
    toggledIds,
    autoTapTimers,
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
