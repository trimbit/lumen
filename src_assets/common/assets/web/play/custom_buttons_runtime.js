/**
 * Runtime virtual input dispatcher for CustomButtonsOverlay.
 * Handles key, combo, mouse, scroll, UTF-8 text, multi-step macro, hold/toggle/auto-tap,
 * and safe release of all held virtual inputs. Zero Vue/DOM dependency.
 */

import {
  MODIFIER,
  WHEEL_DELTA,
  encodeHScrollPacket,
  encodeKeyboardPacket,
  encodeMouseButtonPacket,
  encodeScrollPacket,
  encodeUtf8TextPackets,
} from './moonlight_input.js';
import { MODIFIER_OPTIONS, modifiersToMask } from './custom_buttons.js';
import { supportsTriggerMode } from './custom_buttons_layout.js';

export function createCustomButtonsRuntime({
  getSession,
  getActiveButtons,
  isStreaming = () => true,
  isEditing = () => false,
  vibrate = () => {},
  toggledIds = new Set(),
  autoTapTimers = new Map(),
  setIntervalFn = setInterval,
  clearIntervalFn = clearInterval,
  delayFn = (ms) => new Promise((resolve) => setTimeout(resolve, ms)),
  onSwitcherChange = () => {},
} = {}) {
  const activePointers = new Map(); // pointerId -> { btn, repeatTimer }
  const heldVks = new Set();
  const heldMouseButtons = new Set();
  let macroRunToken = 0;
  let activeSwitcher = null; // { id, label, modifiers, vk, stepCount }

  function emitSwitcherChange() {
    onSwitcherChange(activeSwitcher ? { ...activeSwitcher, modifiers: [...activeSwitcher.modifiers] } : null);
  }

  function isModifierHeldByToggledButton(vk) {
    const buttons = typeof getActiveButtons === 'function' ? getActiveButtons() : [];
    for (const id of toggledIds) {
      const b = buttons.find((item) => item.id === id);
      if (!b) continue;
      if (b.type === 'key' && b.vk === vk) return true;
      if (b.type === 'combo' && Array.isArray(b.modifiers) && b.modifiers.includes(vk)) return true;
    }
    return false;
  }

  function sendBinary(pkt) {
    const session = typeof getSession === 'function' ? getSession() : null;
    if (!session || !pkt) return;
    try {
      session.sendControlBinary(pkt);
    } catch (_) {}
  }

  function getActiveToggledModMask() {
    const buttons = typeof getActiveButtons === 'function' ? getActiveButtons() : [];
    const modVks = [];
    for (const id of toggledIds) {
      const b = buttons.find((item) => item.id === id);
      if (!b) continue;
      if (b.type === 'key' && MODIFIER_OPTIONS.some((m) => m.vk === b.vk)) {
        modVks.push(b.vk);
      } else if (b.type === 'combo') {
        modVks.push(...b.modifiers);
      }
    }
    return modifiersToMask(modVks);
  }

  function dispatchScroll(btn) {
    const step = Math.max(1, Number(btn.scrollStep) || 3);
    if (btn.scrollDir === 'up') {
      sendBinary(encodeScrollPacket(step * WHEEL_DELTA));
    } else if (btn.scrollDir === 'down') {
      sendBinary(encodeScrollPacket(-step * WHEEL_DELTA));
    } else if (btn.scrollDir === 'right') {
      sendBinary(encodeHScrollPacket(step * WHEEL_DELTA));
    } else if (btn.scrollDir === 'left') {
      sendBinary(encodeHScrollPacket(-step * WHEEL_DELTA));
    }
  }

  function setKeyDown(vk, down, modMask = 0) {
    if (!vk) return;
    if (down) {
      heldVks.add(vk);
    } else {
      heldVks.delete(vk);
    }
    sendBinary(encodeKeyboardPacket(vk, Boolean(down), modMask, 0));
  }

  function setMouseDown(mouseButton, down) {
    if (!mouseButton) return;
    if (down) {
      heldMouseButtons.add(mouseButton);
    } else {
      heldMouseButtons.delete(mouseButton);
    }
    sendBinary(encodeMouseButtonPacket(mouseButton, Boolean(down)));
  }

  function sendComboPulse(modVks = [], vk = 0, extraMask = 0) {
    const mask = modifiersToMask(modVks) | extraMask;
    for (const mvk of modVks) {
      sendBinary(encodeKeyboardPacket(mvk, true, mask, 0));
    }
    if (vk) {
      sendBinary(encodeKeyboardPacket(vk, true, mask, 0));
      sendBinary(encodeKeyboardPacket(vk, false, mask, 0));
    }
    for (let i = modVks.length - 1; i >= 0; i--) {
      sendBinary(encodeKeyboardPacket(modVks[i], false, extraMask, 0));
    }
  }

  function getActiveSwitcher() {
    return activeSwitcher ? { ...activeSwitcher, modifiers: [...activeSwitcher.modifiers] } : null;
  }

  function commitSwitcher() {
    if (!activeSwitcher) return false;
    const prev = activeSwitcher;
    activeSwitcher = null;
    const remainingMask = getActiveToggledModMask();
    for (let i = prev.modifiers.length - 1; i >= 0; i--) {
      const mvk = prev.modifiers[i];
      if (!isModifierHeldByToggledButton(mvk)) {
        setKeyDown(mvk, false, remainingMask);
      }
    }
    emitSwitcherChange();
    return true;
  }

  function cancelSwitcher() {
    if (!activeSwitcher) return false;
    const mask = modifiersToMask(activeSwitcher.modifiers) | getActiveToggledModMask();
    sendBinary(encodeKeyboardPacket(0x1b, true, mask, 0));
    sendBinary(encodeKeyboardPacket(0x1b, false, mask, 0));
    return commitSwitcher();
  }

  function stepSwitcher(direction = 1) {
    if (!activeSwitcher) return false;
    const baseMask = modifiersToMask(activeSwitcher.modifiers) | getActiveToggledModMask();
    const vk = activeSwitcher.vk;
    if (direction < 0) {
      const shiftAlreadyHeld =
        activeSwitcher.modifiers.includes(0xa0) ||
        activeSwitcher.modifiers.includes(0xa1) ||
        (baseMask & MODIFIER.SHIFT) !== 0;
      const shiftMask = baseMask | MODIFIER.SHIFT;
      if (!shiftAlreadyHeld) {
        sendBinary(encodeKeyboardPacket(0xa0, true, shiftMask, 0));
      }
      sendBinary(encodeKeyboardPacket(vk, true, shiftMask, 0));
      sendBinary(encodeKeyboardPacket(vk, false, shiftMask, 0));
      if (!shiftAlreadyHeld) {
        sendBinary(encodeKeyboardPacket(0xa0, false, baseMask, 0));
      }
    } else {
      sendBinary(encodeKeyboardPacket(vk, true, baseMask, 0));
      sendBinary(encodeKeyboardPacket(vk, false, baseMask, 0));
    }
    activeSwitcher.stepCount += 1;
    emitSwitcherChange();
    return true;
  }

  function startOrStepSwitcher(spec = {}) {
    const id = String(spec.id || 'switcher');
    const modifiers = Array.isArray(spec.modifiers) ? spec.modifiers.filter(Boolean) : [];
    const vk = Number(spec.vk) || 0;
    const label = String(spec.label || '');
    if (!modifiers.length || !vk) {
      sendComboPulse(modifiers, vk, getActiveToggledModMask());
      return false;
    }
    if (activeSwitcher && activeSwitcher.id === id) {
      return stepSwitcher(1);
    }
    if (activeSwitcher) {
      commitSwitcher();
    }
    const mask = modifiersToMask(modifiers) | getActiveToggledModMask();
    for (const mvk of modifiers) {
      setKeyDown(mvk, true, mask);
    }
    sendBinary(encodeKeyboardPacket(vk, true, mask, 0));
    sendBinary(encodeKeyboardPacket(vk, false, mask, 0));
    activeSwitcher = {
      id,
      label,
      modifiers: [...modifiers],
      vk,
      stepCount: 1,
    };
    emitSwitcherChange();
    return true;
  }

  async function runMacroSequence(btn) {
    const token = macroRunToken;
    const steps = Array.isArray(btn.macroSteps) ? btn.macroSteps : [];
    for (const step of steps) {
      if (token !== macroRunToken || !isStreaming() || isEditing()) return;
      if (step.kind === 'delay') {
        await delayFn(Math.max(10, Number(step.delayMs) || 60));
      } else if (step.kind === 'text') {
        if (step.text) {
          const packets = encodeUtf8TextPackets(step.text);
          for (const pkt of packets) sendBinary(pkt);
        }
      } else if (step.kind === 'key') {
        const mask = getActiveToggledModMask();
        sendBinary(encodeKeyboardPacket(step.vk, true, mask, 0));
        sendBinary(encodeKeyboardPacket(step.vk, false, mask, 0));
      } else {
        sendComboPulse(step.modifiers || [], step.vk || 0, getActiveToggledModMask());
      }
    }
  }

  function fireSinglePulse(btn) {
    if (btn.type === 'key') {
      const mask = getActiveToggledModMask();
      sendBinary(encodeKeyboardPacket(btn.vk, true, mask, 0));
      sendBinary(encodeKeyboardPacket(btn.vk, false, mask, 0));
    } else if (btn.type === 'combo') {
      sendComboPulse(btn.modifiers, btn.vk, getActiveToggledModMask());
    } else if (btn.type === 'mouse') {
      sendBinary(encodeMouseButtonPacket(btn.mouseButton, true));
      sendBinary(encodeMouseButtonPacket(btn.mouseButton, false));
    } else if (btn.type === 'scroll') {
      dispatchScroll(btn);
    } else if (btn.type === 'macro') {
      runMacroSequence(btn);
    }
  }

  function toggleAutoTap(btn) {
    const existing = autoTapTimers.get(btn.id);
    if (existing) {
      clearIntervalFn(existing);
      autoTapTimers.delete(btn.id);
      return;
    }
    fireSinglePulse(btn);
    const intervalMs = Math.max(40, Number(btn.autoTapMs) || 120);
    const id = setIntervalFn(() => {
      if (!isStreaming() || isEditing()) {
        clearIntervalFn(id);
        autoTapTimers.delete(btn.id);
        return;
      }
      fireSinglePulse(btn);
    }, intervalMs);
    autoTapTimers.set(btn.id, id);
  }

  function triggerButtonDown(btn, pointerId) {
    vibrate();

    if (btn.type === 'text') {
      if (btn.text) {
        const packets = encodeUtf8TextPackets(btn.text);
        for (const pkt of packets) sendBinary(pkt);
      }
      return;
    }

    if (btn.trigger === 'autotap' && supportsTriggerMode(btn.type)) {
      toggleAutoTap(btn);
      return;
    }

    if (btn.type === 'macro') {
      runMacroSequence(btn);
      return;
    }

    if (btn.type === 'scroll') {
      dispatchScroll(btn);
      if (btn.trigger === 'hold') {
        const timer = setIntervalFn(() => dispatchScroll(btn), 115);
        activePointers.set(pointerId, { btn, repeatTimer: timer });
      }
      return;
    }

    if (btn.type === 'key') {
      if (btn.trigger === 'toggle') {
        const next = !toggledIds.has(btn.id);
        if (next) {
          toggledIds.add(btn.id);
          setKeyDown(btn.vk, true, getActiveToggledModMask());
        } else {
          toggledIds.delete(btn.id);
          setKeyDown(btn.vk, false, getActiveToggledModMask());
        }
      } else if (btn.trigger === 'hold') {
        const activeModMask = getActiveToggledModMask();
        activePointers.set(pointerId, { btn, repeatTimer: null });
        setKeyDown(btn.vk, true, activeModMask);
      } else {
        const activeModMask = getActiveToggledModMask();
        sendBinary(encodeKeyboardPacket(btn.vk, true, activeModMask, 0));
        sendBinary(encodeKeyboardPacket(btn.vk, false, activeModMask, 0));
      }
      return;
    }

    if (btn.type === 'combo') {
      if (btn.trigger === 'switcher') {
        startOrStepSwitcher(btn);
        return;
      }
      const mask = modifiersToMask(btn.modifiers) | getActiveToggledModMask();
      if (btn.trigger === 'toggle') {
        const next = !toggledIds.has(btn.id);
        if (next) {
          toggledIds.add(btn.id);
          for (const mvk of btn.modifiers) setKeyDown(mvk, true, mask);
          if (btn.vk) setKeyDown(btn.vk, true, mask);
        } else {
          toggledIds.delete(btn.id);
          if (btn.vk) setKeyDown(btn.vk, false, 0);
          for (let i = btn.modifiers.length - 1; i >= 0; i--) {
            setKeyDown(btn.modifiers[i], false, 0);
          }
        }
      } else if (btn.trigger === 'hold') {
        activePointers.set(pointerId, { btn, repeatTimer: null });
        for (const mvk of btn.modifiers) setKeyDown(mvk, true, mask);
        if (btn.vk) setKeyDown(btn.vk, true, mask);
      } else {
        sendComboPulse(btn.modifiers, btn.vk, getActiveToggledModMask());
      }
      return;
    }

    if (btn.type === 'mouse') {
      if (btn.trigger === 'toggle') {
        const next = !toggledIds.has(btn.id);
        if (next) {
          toggledIds.add(btn.id);
          setMouseDown(btn.mouseButton, true);
        } else {
          toggledIds.delete(btn.id);
          setMouseDown(btn.mouseButton, false);
        }
      } else if (btn.trigger === 'hold') {
        activePointers.set(pointerId, { btn, repeatTimer: null });
        setMouseDown(btn.mouseButton, true);
      } else {
        sendBinary(encodeMouseButtonPacket(btn.mouseButton, true));
        sendBinary(encodeMouseButtonPacket(btn.mouseButton, false));
      }
    }
  }

  function triggerButtonUp(pointerId) {
    const entry = activePointers.get(pointerId);
    if (!entry) return;
    activePointers.delete(pointerId);

    if (entry.repeatTimer) {
      clearIntervalFn(entry.repeatTimer);
    }

    const { btn } = entry;
    if (btn.type === 'key' && btn.trigger === 'hold') {
      setKeyDown(btn.vk, false, 0);
    } else if (btn.type === 'combo' && btn.trigger === 'hold') {
      if (btn.vk) setKeyDown(btn.vk, false, 0);
      for (let i = btn.modifiers.length - 1; i >= 0; i--) {
        setKeyDown(btn.modifiers[i], false, 0);
      }
    } else if (btn.type === 'mouse' && btn.trigger === 'hold') {
      setMouseDown(btn.mouseButton, false);
    }
  }

  function releaseAllInputs() {
    macroRunToken += 1;

    for (const [, entry] of activePointers.entries()) {
      if (entry.repeatTimer) clearIntervalFn(entry.repeatTimer);
    }
    activePointers.clear();

    for (const [, timerId] of autoTapTimers.entries()) {
      clearIntervalFn(timerId);
    }
    autoTapTimers.clear();
    toggledIds.clear();
    const hadSwitcher = activeSwitcher !== null;
    activeSwitcher = null;

    for (const vk of heldVks) {
      sendBinary(encodeKeyboardPacket(vk, false, 0, 0));
    }
    heldVks.clear();

    for (const mb of heldMouseButtons) {
      sendBinary(encodeMouseButtonPacket(mb, false));
    }
    heldMouseButtons.clear();

    if (hadSwitcher) {
      emitSwitcherChange();
    }
  }

  return {
    fireSinglePulse,
    triggerButtonDown,
    triggerButtonUp,
    releaseAllInputs,
    runMacroSequence,
    getActiveToggledModMask,
    startOrStepSwitcher,
    stepSwitcher,
    commitSwitcher,
    cancelSwitcher,
    getActiveSwitcher,
  };
}
