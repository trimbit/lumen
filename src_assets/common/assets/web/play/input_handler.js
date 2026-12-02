/**
 * Captures keyboard, mouse, wheel, touch, IME text, and Gamepad API input
 * on the streaming viewport and dispatches standard Moonlight binary packets.
 */

import {
  WHEEL_DELTA,
  MOUSE_BUTTON,
  CONTROLLER_TYPE,
  CONTROLLER_CAP,
  codeToWindowsVk,
  eventModifiers,
  browserButtonToMoonlight,
  encodeKeyboardPacket,
  encodeRelMouseMovePacket,
  encodeAbsMouseMovePacket,
  encodeMouseButtonPacket,
  encodeScrollPacket,
  encodeHScrollPacket,
  encodeUtf8TextPackets,
  encodeControllerArrivalPacket,
  encodeMultiControllerPacket,
  mapBrowserGamepadState,
} from './moonlight_input.js';

function getVideoContentRect(videoEl) {
  const rect = videoEl.getBoundingClientRect();
  const vw = videoEl.videoWidth;
  const vh = videoEl.videoHeight;
  if (!vw || !vh || !rect.width || !rect.height) {
    return { left: rect.left, top: rect.top, width: rect.width || 1, height: rect.height || 1 };
  }

  const videoAspect = vw / vh;
  const elemAspect = rect.width / rect.height;
  let contentW = rect.width;
  let contentH = rect.height;
  let offsetX = 0;
  let offsetY = 0;

  if (elemAspect > videoAspect) {
    contentW = rect.height * videoAspect;
    offsetX = (rect.width - contentW) / 2;
  } else if (elemAspect < videoAspect) {
    contentH = rect.width / videoAspect;
    offsetY = (rect.height - contentH) / 2;
  }

  return {
    left: rect.left + offsetX,
    top: rect.top + offsetY,
    width: contentW,
    height: contentH,
  };
}

function detectControllerType(id = '') {
  const lower = id.toLowerCase();
  if (lower.includes('dualsense') || lower.includes('dualshock') || lower.includes('playstation') || lower.includes('054c')) {
    return CONTROLLER_TYPE.PS;
  }
  if (lower.includes('nintendo') || lower.includes('joy-con') || lower.includes('pro controller') || lower.includes('057e')) {
    return CONTROLLER_TYPE.NINTENDO;
  }
  return CONTROLLER_TYPE.XBOX;
}

export class StreamInputHandler {
  constructor({
    targetEl,
    videoEl,
    session,
    isHudElement,
    onPointerLockChange,
    onRequestPointerLock,
    options = {},
  }) {
    this.targetEl = targetEl;
    this.videoEl = videoEl;
    this.session = session;
    this.isHudElement = isHudElement || (() => false);
    this.onPointerLockChange = onPointerLockChange || (() => {});
    this.onRequestPointerLock = onRequestPointerLock || null;
    this.options = {
      mouseMode: options.mouseMode || 'desktop', // 'desktop' | 'gaming'
      reverseScroll: Boolean(options.reverseScroll),
      swapCtrlMeta: Boolean(options.swapCtrlMeta),
      touchMode: options.touchMode || 'direct', // 'direct' | 'trackpad'
      enableGamepad: options.enableGamepad !== false,
      swapGamepadButtons: Boolean(options.swapGamepadButtons),
    };

    this.attached = false;
    this.pointerLocked = false;
    this.pressedVks = new Set();
    this.pressedMouseButtons = new Set();

    // Fractional accumulators for smooth trackpad / high-res wheel scrolling
    this.vScrollRemainder = 0;
    this.hScrollRemainder = 0;

    // Touch gesture state
    this.activeTouchMode = null;
    this.lastTwoFingerCenter = null;
    this.lastSingleTouch = null;
    this.singleTouchMoved = false;

    // Gamepad tracking: browser index -> { slot, lastSig }
    this.gamepadSlots = new Map();
    this.gamepadRafId = null;

    this._bindHandlers();
  }

  _mapVkAndModifiers(e) {
    let vk = codeToWindowsVk(e.code);
    if (!vk) return { vk: 0, modifiers: 0 };
    let modifiers = eventModifiers(e);
    if (this.options.swapCtrlMeta) {
      if (vk === 0xa2) vk = 0x5b; // LCtrl -> LWin/LCmd
      else if (vk === 0x5b) vk = 0xa2; // LWin/LCmd -> LCtrl
      else if (vk === 0xa3) vk = 0x5c; // RCtrl -> RWin/RCmd
      else if (vk === 0x5c) vk = 0xa3; // RWin/RCmd -> RCtrl

      const hasCtrl = (modifiers & 0x02) !== 0;
      const hasMeta = (modifiers & 0x08) !== 0;
      modifiers = (modifiers & ~0x0a) | (hasCtrl ? 0x08 : 0) | (hasMeta ? 0x02 : 0);
    }
    return { vk, modifiers };
  }

  _bindHandlers() {
    this._onKeyDown = (e) => this._handleKeyDown(e);
    this._onKeyUp = (e) => this._handleKeyUp(e);
    this._onCompositionEnd = (e) => this._handleCompositionEnd(e);
    this._onMouseMove = (e) => this._handleMouseMove(e);
    this._onMouseDown = (e) => this._handleMouseDown(e);
    this._onMouseUp = (e) => this._handleMouseUp(e);
    this._onContextMenu = (e) => this._handleContextMenu(e);
    this._onWheel = (e) => this._handleWheel(e);
    this._onTouchStart = (e) => this._handleTouchStart(e);
    this._onTouchMove = (e) => this._handleTouchMove(e);
    this._onTouchEnd = (e) => this._handleTouchEnd(e);
    this._onPointerLockChange = () => this._handlePointerLockChange();
    this._onBlur = () => this.releaseAllInputs();
    this._onVisibilityChange = () => {
      if (document.hidden) this.releaseAllInputs();
    };
    this._onGamepadConnected = (e) => this._handleGamepadConnected(e);
    this._onGamepadDisconnected = (e) => this._handleGamepadDisconnected(e);
  }

  attach() {
    if (this.attached || !this.targetEl) return;
    this.attached = true;

    window.addEventListener('keydown', this._onKeyDown, { capture: true });
    window.addEventListener('keyup', this._onKeyUp, { capture: true });
    window.addEventListener('compositionend', this._onCompositionEnd);
    window.addEventListener('blur', this._onBlur);
    document.addEventListener('visibilitychange', this._onVisibilityChange);
    document.addEventListener('pointerlockchange', this._onPointerLockChange);

    this.targetEl.addEventListener('mousemove', this._onMouseMove);
    this.targetEl.addEventListener('mousedown', this._onMouseDown);
    window.addEventListener('mouseup', this._onMouseUp);
    this.targetEl.addEventListener('contextmenu', this._onContextMenu);
    this.targetEl.addEventListener('wheel', this._onWheel, { passive: false });
    this.targetEl.addEventListener('touchstart', this._onTouchStart, { passive: false });
    this.targetEl.addEventListener('touchmove', this._onTouchMove, { passive: false });
    this.targetEl.addEventListener('touchend', this._onTouchEnd, { passive: false });
    this.targetEl.addEventListener('touchcancel', this._onTouchEnd, { passive: false });

    if (this.options.enableGamepad) {
      window.addEventListener('gamepadconnected', this._onGamepadConnected);
      window.addEventListener('gamepaddisconnected', this._onGamepadDisconnected);
      this._scanExistingGamepads();
    }
  }

  detach() {
    if (!this.attached) return;
    this.attached = false;

    this.releaseAllInputs();
    this._stopGamepadLoop();
    this._disconnectAllGamepads();

    window.removeEventListener('keydown', this._onKeyDown, { capture: true });
    window.removeEventListener('keyup', this._onKeyUp, { capture: true });
    window.removeEventListener('compositionend', this._onCompositionEnd);
    window.removeEventListener('blur', this._onBlur);
    document.removeEventListener('visibilitychange', this._onVisibilityChange);
    document.removeEventListener('pointerlockchange', this._onPointerLockChange);

    if (this.targetEl) {
      this.targetEl.removeEventListener('mousemove', this._onMouseMove);
      this.targetEl.removeEventListener('mousedown', this._onMouseDown);
      this.targetEl.removeEventListener('contextmenu', this._onContextMenu);
      this.targetEl.removeEventListener('wheel', this._onWheel);
      this.targetEl.removeEventListener('touchstart', this._onTouchStart);
      this.targetEl.removeEventListener('touchmove', this._onTouchMove);
      this.targetEl.removeEventListener('touchend', this._onTouchEnd);
      this.targetEl.removeEventListener('touchcancel', this._onTouchEnd);
    }
    window.removeEventListener('mouseup', this._onMouseUp);
    window.removeEventListener('gamepadconnected', this._onGamepadConnected);
    window.removeEventListener('gamepaddisconnected', this._onGamepadDisconnected);

    if (document.pointerLockElement === this.targetEl) {
      try {
        document.exitPointerLock();
      } catch (_) {}
    }
    this.pointerLocked = false;
  }

  releaseAllInputs() {
    for (const vk of this.pressedVks) {
      this.session.sendControlBinary(encodeKeyboardPacket(vk, false, 0, 0));
    }
    this.pressedVks.clear();

    for (const btn of this.pressedMouseButtons) {
      this.session.sendControlBinary(encodeMouseButtonPacket(btn, false));
    }
    this.pressedMouseButtons.clear();
  }

  _handlePointerLockChange() {
    this.pointerLocked = Boolean(this.targetEl && document.pointerLockElement === this.targetEl);
    this.onPointerLockChange(this.pointerLocked);
  }

  _handleKeyDown(e) {
    if (this.isHudElement(e.target)) return;
    if (e.isComposing || e.keyCode === 229) return;

    const { vk, modifiers } = this._mapVkAndModifiers(e);
    if (!vk) return;

    e.preventDefault();
    e.stopPropagation();

    // Let host-side key repeat handle held repeats (src/input.cpp)
    if (e.repeat && this.pressedVks.has(vk)) return;

    this.pressedVks.add(vk);
    this.session.sendControlBinary(encodeKeyboardPacket(vk, true, modifiers, 0));
  }

  _handleKeyUp(e) {
    if (this.isHudElement(e.target) && !this.pressedVks.size) return;

    const { vk, modifiers } = this._mapVkAndModifiers(e);
    if (!vk) return;

    e.preventDefault();
    e.stopPropagation();

    this.pressedVks.delete(vk);
    this.session.sendControlBinary(encodeKeyboardPacket(vk, false, modifiers, 0));
  }

  _handleCompositionEnd(e) {
    if (this.isHudElement(e.target)) return;
    if (!e.data) return;
    const packets = encodeUtf8TextPackets(e.data);
    for (const pkt of packets) {
      this.session.sendControlBinary(pkt);
    }
  }

  _sendAbsolutePointer(clientX, clientY) {
    if (!this.videoEl) return;
    const content = getVideoContentRect(this.videoEl);
    const refW = this.videoEl.videoWidth || this.session.negotiated?.width || Math.round(content.width);
    const refH = this.videoEl.videoHeight || this.session.negotiated?.height || Math.round(content.height);
    if (refW <= 0 || refH <= 0 || content.width <= 0 || content.height <= 0) return;

    const normX = Math.max(0, Math.min(1, (clientX - content.left) / content.width));
    const normY = Math.max(0, Math.min(1, (clientY - content.top) / content.height));
    const x = Math.round(normX * refW);
    const y = Math.round(normY * refH);
    this.session.sendMotionBinary(encodeAbsMouseMovePacket(x, y, refW, refH));
  }

  _handleMouseMove(e) {
    if (this.pointerLocked) {
      const dx = Math.round(e.movementX || 0);
      const dy = Math.round(e.movementY || 0);
      if (dx !== 0 || dy !== 0) {
        this.session.sendMotionBinary(encodeRelMouseMovePacket(dx, dy));
      }
    } else {
      if (this.isHudElement(e.target)) return;
      this._sendAbsolutePointer(e.clientX, e.clientY);
    }
  }

  _handleMouseDown(e) {
    if (this.isHudElement(e.target)) return;
    if (this.options.mouseMode === 'gaming' && !this.pointerLocked && this.onRequestPointerLock) {
      this.onRequestPointerLock();
    }
    const btn = browserButtonToMoonlight(e.button);
    if (!btn) return;

    e.preventDefault();
    if (!this.pointerLocked) {
      this._sendAbsolutePointer(e.clientX, e.clientY);
    }
    this.pressedMouseButtons.add(btn);
    this.session.sendControlBinary(encodeMouseButtonPacket(btn, true));
  }

  _handleMouseUp(e) {
    const btn = browserButtonToMoonlight(e.button);
    if (!btn || !this.pressedMouseButtons.has(btn)) return;

    e.preventDefault();
    this.pressedMouseButtons.delete(btn);
    this.session.sendControlBinary(encodeMouseButtonPacket(btn, false));
  }

  _handleContextMenu(e) {
    if (this.isHudElement(e.target)) return;
    e.preventDefault();
  }

  _handleWheel(e) {
    if (this.isHudElement(e.target)) return;
    e.preventDefault();

    let scale = WHEEL_DELTA / 100; // DOM_DELTA_PIXEL
    if (e.deltaMode === 1) {
      scale = WHEEL_DELTA / 3; // DOM_DELTA_LINE
    } else if (e.deltaMode === 2) {
      scale = WHEEL_DELTA * 3; // DOM_DELTA_PAGE
    }

    const scrollSign = this.options.reverseScroll ? -1 : 1;
    if (e.deltaY) {
      // Browser deltaY > 0 scrolls down; Moonlight positive scrolls up
      this.vScrollRemainder += -e.deltaY * scale * scrollSign;
      const vSend = Math.trunc(this.vScrollRemainder);
      if (vSend !== 0) {
        this.vScrollRemainder -= vSend;
        this.session.sendControlBinary(encodeScrollPacket(vSend));
      }
    }

    if (e.deltaX) {
      // Positive horizontal scroll = right
      this.hScrollRemainder += e.deltaX * scale * scrollSign;
      const hSend = Math.trunc(this.hScrollRemainder);
      if (hSend !== 0) {
        this.hScrollRemainder -= hSend;
        this.session.sendControlBinary(encodeHScrollPacket(hSend));
      }
    }
  }

  _handleTouchStart(e) {
    if (this.isHudElement(e.target)) return;
    e.preventDefault();

    if (e.touches.length === 1) {
      const t = e.touches[0];
      if (this.options.touchMode === 'trackpad') {
        this.activeTouchMode = 'trackpad';
        this.lastSingleTouch = { x: t.clientX, y: t.clientY };
        this.singleTouchMoved = false;
      } else {
        this.activeTouchMode = 'pointer';
        this._sendAbsolutePointer(t.clientX, t.clientY);
        this.pressedMouseButtons.add(MOUSE_BUTTON.LEFT);
        this.session.sendControlBinary(encodeMouseButtonPacket(MOUSE_BUTTON.LEFT, true));
      }
    } else if (e.touches.length === 2) {
      if (this.pressedMouseButtons.has(MOUSE_BUTTON.LEFT)) {
        this.pressedMouseButtons.delete(MOUSE_BUTTON.LEFT);
        this.session.sendControlBinary(encodeMouseButtonPacket(MOUSE_BUTTON.LEFT, false));
      }
      this.activeTouchMode = 'scroll';
      this.lastSingleTouch = null;
      this.lastTwoFingerCenter = {
        x: (e.touches[0].clientX + e.touches[1].clientX) / 2,
        y: (e.touches[0].clientY + e.touches[1].clientY) / 2,
      };
    }
  }

  _handleTouchMove(e) {
    if (this.isHudElement(e.target)) return;
    e.preventDefault();

    if (this.activeTouchMode === 'trackpad' && e.touches.length === 1 && this.lastSingleTouch) {
      const t = e.touches[0];
      const dx = Math.round((t.clientX - this.lastSingleTouch.x) * 1.5);
      const dy = Math.round((t.clientY - this.lastSingleTouch.y) * 1.5);
      if (dx !== 0 || dy !== 0) {
        this.singleTouchMoved = true;
        this.lastSingleTouch = { x: t.clientX, y: t.clientY };
        this.session.sendMotionBinary(encodeRelMouseMovePacket(dx, dy));
      }
    } else if (this.activeTouchMode === 'pointer' && e.touches.length === 1) {
      const t = e.touches[0];
      this._sendAbsolutePointer(t.clientX, t.clientY);
    } else if (this.activeTouchMode === 'scroll' && e.touches.length === 2 && this.lastTwoFingerCenter) {
      const cx = (e.touches[0].clientX + e.touches[1].clientX) / 2;
      const cy = (e.touches[0].clientY + e.touches[1].clientY) / 2;
      const dy = cy - this.lastTwoFingerCenter.y;
      const dx = cx - this.lastTwoFingerCenter.x;
      this.lastTwoFingerCenter = { x: cx, y: cy };

      const scrollSign = this.options.reverseScroll ? -1 : 1;
      const vAmt = Math.round(dy * (WHEEL_DELTA / 40) * scrollSign);
      const hAmt = Math.round(-dx * (WHEEL_DELTA / 40) * scrollSign);
      if (vAmt !== 0) {
        this.session.sendControlBinary(encodeScrollPacket(vAmt));
      }
      if (hAmt !== 0) {
        this.session.sendControlBinary(encodeHScrollPacket(hAmt));
      }
    }
  }

  _handleTouchEnd(e) {
    if (this.isHudElement(e.target)) return;
    e.preventDefault();

    if (e.touches.length === 0) {
      if (this.activeTouchMode === 'trackpad' && !this.singleTouchMoved) {
        this.session.sendControlBinary(encodeMouseButtonPacket(MOUSE_BUTTON.LEFT, true));
        this.session.sendControlBinary(encodeMouseButtonPacket(MOUSE_BUTTON.LEFT, false));
      }
      if (this.pressedMouseButtons.has(MOUSE_BUTTON.LEFT)) {
        this.pressedMouseButtons.delete(MOUSE_BUTTON.LEFT);
        this.session.sendControlBinary(encodeMouseButtonPacket(MOUSE_BUTTON.LEFT, false));
      }
      this.activeTouchMode = null;
      this.lastTwoFingerCenter = null;
      this.lastSingleTouch = null;
      this.singleTouchMoved = false;
    }
  }

  _activeGamepadMask() {
    let mask = 0;
    for (const info of this.gamepadSlots.values()) {
      mask |= 1 << info.slot;
    }
    return mask;
  }

  _allocateGamepadSlot() {
    const used = new Set(Array.from(this.gamepadSlots.values()).map((v) => v.slot));
    for (let slot = 0; slot < 16; slot++) {
      if (!used.has(slot)) return slot;
    }
    return -1;
  }

  _registerGamepad(gp) {
    if (!gp || this.gamepadSlots.has(gp.index)) return;
    const slot = this._allocateGamepadSlot();
    if (slot < 0) return;

    this.gamepadSlots.set(gp.index, { slot, lastSig: '' });
    const type = detectControllerType(gp.id);
    const caps = CONTROLLER_CAP.ANALOG_TRIGGERS | (type === CONTROLLER_TYPE.PS ? CONTROLLER_CAP.TOUCHPAD : 0);
    const supportedButtons = type === CONTROLLER_TYPE.PS ? 0x10f7ff : 0x00f7ff;

    this.session.sendControlBinary(encodeControllerArrivalPacket(slot, type, caps, supportedButtons));
    this.session.sendControlBinary(
      encodeMultiControllerPacket({
        controllerNumber: slot,
        activeGamepadMask: this._activeGamepadMask(),
      })
    );
    this._startGamepadLoop();
  }

  _scanExistingGamepads() {
    if (typeof navigator === 'undefined' || typeof navigator.getGamepads !== 'function') return;
    const pads = navigator.getGamepads();
    for (const gp of pads) {
      if (gp && gp.connected) {
        this._registerGamepad(gp);
      }
    }
  }

  _handleGamepadConnected(e) {
    this._registerGamepad(e.gamepad);
  }

  _handleGamepadDisconnected(e) {
    const info = this.gamepadSlots.get(e.gamepad.index);
    if (!info) return;
    this.gamepadSlots.delete(e.gamepad.index);
    this.session.sendControlBinary(
      encodeMultiControllerPacket({
        controllerNumber: info.slot,
        activeGamepadMask: this._activeGamepadMask(),
      })
    );
    if (this.gamepadSlots.size === 0) {
      this._stopGamepadLoop();
    }
  }

  _disconnectAllGamepads() {
    for (const info of this.gamepadSlots.values()) {
      this.session.sendControlBinary(
        encodeMultiControllerPacket({
          controllerNumber: info.slot,
          activeGamepadMask: 0,
        })
      );
    }
    this.gamepadSlots.clear();
  }

  _startGamepadLoop() {
    if (this.gamepadRafId !== null) return;
    const poll = () => {
      if (!this.attached || this.gamepadSlots.size === 0) {
        this.gamepadRafId = null;
        return;
      }
      const pads = navigator.getGamepads ? navigator.getGamepads() : [];
      const mask = this._activeGamepadMask();
      for (const [index, info] of this.gamepadSlots.entries()) {
        const gp = pads[index];
        if (!gp || !gp.connected) continue;
        const state = mapBrowserGamepadState(gp, info.slot, mask);
        if (this.options.swapGamepadButtons) {
          const orig = state.buttonFlags;
          const a = (orig & 0x1000) !== 0;
          const b = (orig & 0x2000) !== 0;
          const x = (orig & 0x4000) !== 0;
          const y = (orig & 0x8000) !== 0;
          state.buttonFlags =
            (orig & ~0xf000) | (a ? 0x2000 : 0) | (b ? 0x1000 : 0) | (x ? 0x8000 : 0) | (y ? 0x4000 : 0);
        }
        const sig = `${state.buttonFlags}|${state.leftTrigger}|${state.rightTrigger}|${state.leftStickX}|${state.leftStickY}|${state.rightStickX}|${state.rightStickY}`;
        if (sig !== info.lastSig) {
          info.lastSig = sig;
          this.session.sendControlBinary(encodeMultiControllerPacket(state));
        }
      }
      this.gamepadRafId = requestAnimationFrame(poll);
    };
    this.gamepadRafId = requestAnimationFrame(poll);
  }

  _stopGamepadLoop() {
    if (this.gamepadRafId !== null) {
      cancelAnimationFrame(this.gamepadRafId);
      this.gamepadRafId = null;
    }
  }
}
