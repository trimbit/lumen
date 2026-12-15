/**
 * Captures keyboard, mouse, wheel, touch, IME text, and Gamepad API input
 * on the streaming viewport and dispatches standard Moonlight binary packets.
 */

import {
  WHEEL_DELTA,
  MOUSE_BUTTON,
  CONTROLLER_TYPE,
  CONTROLLER_CAP,
  TOUCH_EVENT,
  PEN_TOOL_TYPE,
  PEN_BUTTON,
  LI_ROT_UNKNOWN,
  LI_TILT_UNKNOWN,
  codeToWindowsVk,
  eventModifiers,
  browserButtonToMoonlight,
  encodeKeyboardPacket,
  encodeRelMouseMovePacket,
  encodeAbsMouseMovePacket,
  encodeMouseButtonPacket,
  encodeScrollPacket,
  encodeHScrollPacket,
  encodeTouchPacket,
  encodePenPacket,
  encodeUtf8TextPackets,
  encodeControllerArrivalPacket,
  encodeMultiControllerPacket,
  mapBrowserGamepadState,
} from './moonlight_input.js';

export function getVideoContentRect(videoEl, explicitFitMode = null) {
  const rect = videoEl.getBoundingClientRect();
  const vw = videoEl.videoWidth;
  const vh = videoEl.videoHeight;
  if (!vw || !vh || !rect.width || !rect.height) {
    return { left: rect.left, top: rect.top, width: rect.width || 1, height: rect.height || 1 };
  }

  let fitMode = explicitFitMode;
  if (!fitMode) {
    fitMode = videoEl.style?.objectFit || '';
    if (!fitMode && typeof window !== 'undefined' && typeof window.getComputedStyle === 'function') {
      try {
        fitMode = window.getComputedStyle(videoEl)?.objectFit || '';
      } catch (_) {
        fitMode = '';
      }
    }
  }
  const normalizedFit = fitMode === 'cover' || fitMode === 'fill' ? fitMode : 'contain';

  if (normalizedFit === 'fill') {
    return {
      left: rect.left,
      top: rect.top,
      width: rect.width,
      height: rect.height,
    };
  }

  const videoAspect = vw / vh;
  const elemAspect = rect.width / rect.height;
  let contentW = rect.width;
  let contentH = rect.height;
  let offsetX = 0;
  let offsetY = 0;

  if (normalizedFit === 'cover') {
    if (elemAspect > videoAspect) {
      contentH = rect.width / videoAspect;
      offsetY = (rect.height - contentH) / 2;
    } else if (elemAspect < videoAspect) {
      contentW = rect.height * videoAspect;
      offsetX = (rect.width - contentW) / 2;
    }
  } else if (elemAspect > videoAspect) {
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
    onShortcut,
    onPasteShortcut,
    onCancelPaste,
    onTouchAnchor,
    onTouchFeedback,
    onViewportGesture,
    getViewportScale,
    options = {},
  }) {
    this.targetEl = targetEl;
    this.videoEl = videoEl;
    this.session = session;
    this.isHudElement = isHudElement || (() => false);
    this.onPointerLockChange = onPointerLockChange || (() => {});
    this.onRequestPointerLock = onRequestPointerLock || null;
    this.onShortcut = onShortcut || null;
    this.onPasteShortcut = onPasteShortcut || null;
    this.onCancelPaste = onCancelPaste || null;
    this.onTouchAnchor = onTouchAnchor || null;
    this.onTouchFeedback = onTouchFeedback || null;
    this.onViewportGesture = onViewportGesture || null;
    this.getViewportScale = getViewportScale || (() => 1);
    this.options = {
      mouseMode: options.mouseMode || 'desktop', // 'desktop' | 'gaming'
      reverseScroll: Boolean(options.reverseScroll),
      swapCtrlMeta: Boolean(options.swapCtrlMeta),
      swapMouseButtons: Boolean(options.swapMouseButtons),
      touchMode: options.touchMode || 'direct', // 'ios' | 'direct' | 'trackpad'
      trackpadSensitivity: Number(options.trackpadSensitivity) || 1.5,
      enableGamepad: options.enableGamepad !== false,
      swapGamepadButtons: Boolean(options.swapGamepadButtons),
    };

    this.attached = false;
    this.pointerLocked = false;
    this.pressedVks = new Set();
    this.metaComboVks = new Set();
    this.releasedForPaste = false;
    this.lastCopyCutKeyTime = 0;
    this.pressedMouseButtons = new Set();

    // Fractional accumulators for smooth trackpad / high-res wheel scrolling
    this.vScrollRemainder = 0;
    this.hScrollRemainder = 0;
    this.trackpadMoveRemX = 0;
    this.trackpadMoveRemY = 0;

    // Touch gesture state
    this.activeTouchMode = null;
    this.lastTwoFingerCenter = null;
    this.twoFingerStartCenter = null;
    this.twoFingerStartDist = 0;
    this.lastTwoFingerDist = 0;
    this.twoFingerStartTime = 0;
    this.twoFingerMoved = false;
    this.twoFingerPinching = false;
    this.threeFingerStartCenter = null;
    this.lastThreeFingerCenter = null;
    this.threeFingerStartTime = 0;
    this.threeFingerMoved = false;
    this.threeFingerDragging = false;
    this.stageLeftHeld = false;
    this.lastSingleTouch = null;
    this.singleTouchStart = null;
    this.singleTouchStartTime = 0;
    this.singleTouchMoved = false;
    this.longPressTimer = null;
    this.longPressFired = false;
    this.pendingTapTimer = null;
    this.pendingTapPos = null;
    this.trackpadDragging = false;
    this.trackpadDragMoved = false;
    this.lastTouchTime = 0;

    // Native iOS touch passthrough & Apple Pencil state
    this.nativeTouchIds = new Set();
    this.iosLocalPinchActive = false;
    this.iosVisualLongPressTimer = null;
    this.iosThreeFingerActive = false;
    this.activePenPointerId = null;
    this.penInProximity = false;

    // Gamepad tracking: browser index -> { slot, lastSig, lastButtonFlags }
    this.gamepadSlots = new Map();
    this.gamepadRafId = null;

    this._bindHandlers();
  }

  updateOptions(patch = {}) {
    if (!patch || typeof patch !== 'object') return;
    if (patch.mouseMode === 'desktop' || patch.mouseMode === 'gaming') {
      this.options.mouseMode = patch.mouseMode;
    }
    if (typeof patch.reverseScroll === 'boolean') this.options.reverseScroll = patch.reverseScroll;
    if (typeof patch.swapCtrlMeta === 'boolean' && patch.swapCtrlMeta !== this.options.swapCtrlMeta) {
      this.releaseKeyboardInputs();
      this.options.swapCtrlMeta = patch.swapCtrlMeta;
    }
    if (typeof patch.swapMouseButtons === 'boolean' && patch.swapMouseButtons !== this.options.swapMouseButtons) {
      for (const btn of this.pressedMouseButtons) {
        this.session.sendControlBinary(encodeMouseButtonPacket(btn, false));
      }
      this.pressedMouseButtons.clear();
      this.stageLeftHeld = false;
      this.options.swapMouseButtons = patch.swapMouseButtons;
    }
    if (patch.touchMode === 'ios' || patch.touchMode === 'direct' || patch.touchMode === 'trackpad') {
      if (this.options.touchMode !== patch.touchMode) {
        this._cancelAllHostTouches();
      }
      this.options.touchMode = patch.touchMode;
    }
    if (typeof patch.trackpadSensitivity === 'number' && Number.isFinite(patch.trackpadSensitivity)) {
      this.options.trackpadSensitivity = Math.max(0.4, Math.min(4.0, patch.trackpadSensitivity));
    }
    if (typeof patch.swapGamepadButtons === 'boolean') {
      this.options.swapGamepadButtons = patch.swapGamepadButtons;
    }
  }

  sendText(text) {
    if (!text) return;
    const packets = encodeUtf8TextPackets(text);
    for (const pkt of packets) {
      this.session.sendControlBinary(pkt);
    }
  }

  sendKeyTap(vk, modifiers = 0) {
    if (!vk) return;
    this.session.sendControlBinary(encodeKeyboardPacket(vk, true, modifiers, 0));
    this.session.sendControlBinary(encodeKeyboardPacket(vk, false, modifiers, 0));
  }

  sendKeyCombo(modifierVks = [], keyVk = 0, modifiersMask = 0) {
    for (const mvk of modifierVks) {
      this.session.sendControlBinary(encodeKeyboardPacket(mvk, true, modifiersMask, 0));
    }
    if (keyVk) {
      this.session.sendControlBinary(encodeKeyboardPacket(keyVk, true, modifiersMask, 0));
      this.session.sendControlBinary(encodeKeyboardPacket(keyVk, false, modifiersMask, 0));
    }
    for (let i = modifierVks.length - 1; i >= 0; i--) {
      this.session.sendControlBinary(encodeKeyboardPacket(modifierVks[i], false, 0, 0));
    }
  }

  setVirtualModifier(vk, down, modifiersMask = 0) {
    if (!vk) return;
    if (down) {
      this.pressedVks.add(vk);
    } else {
      this.pressedVks.delete(vk);
    }
    this.session.sendControlBinary(encodeKeyboardPacket(vk, Boolean(down), modifiersMask, 0));
  }

  sendMouseClick(button) {
    if (!button) return;
    this.session.sendControlBinary(encodeMouseButtonPacket(button, true));
    this.session.sendControlBinary(encodeMouseButtonPacket(button, false));
  }

  setMouseButton(button, down) {
    if (!button) return;
    if (down) {
      this.pressedMouseButtons.add(button);
    } else {
      this.pressedMouseButtons.delete(button);
    }
    this.session.sendControlBinary(encodeMouseButtonPacket(button, Boolean(down)));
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
    this._onPointerDown = (e) => this._handlePenPointerDown(e);
    this._onPointerMove = (e) => this._handlePenPointerMove(e);
    this._onPointerUp = (e) => this._handlePenPointerUp(e);
    this._onPointerLeave = (e) => this._handlePenPointerLeave(e);
    this._onPointerLockChange = () => this._handlePointerLockChange();
    this._onBlur = () => this.releaseAllInputs();
    this._onFocus = () => {
      if (this.attached && !document.hidden && this.gamepadSlots.size > 0) {
        this._startGamepadLoop();
      }
    };
    this._onVisibilityChange = () => {
      if (document.hidden) {
        this.releaseAllInputs();
      } else if (this.attached && this.gamepadSlots.size > 0 && document.hasFocus?.() !== false) {
        this._startGamepadLoop();
      }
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
    window.addEventListener('focus', this._onFocus);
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
    this.targetEl.addEventListener('pointerdown', this._onPointerDown, { passive: false });
    this.targetEl.addEventListener('pointermove', this._onPointerMove, { passive: false });
    this.targetEl.addEventListener('pointerleave', this._onPointerLeave);
    window.addEventListener('pointerup', this._onPointerUp);
    window.addEventListener('pointercancel', this._onPointerUp);

    if (this.options.enableGamepad) {
      window.addEventListener('gamepadconnected', this._onGamepadConnected);
      window.addEventListener('gamepaddisconnected', this._onGamepadDisconnected);
      this._scanExistingGamepads();
    }
  }

  detach() {
    if (!this.attached) return;
    this.attached = false;

    this._clearLongPress();
    this._cancelPendingTap();
    this.releaseAllInputs();
    this._stopGamepadLoop();
    this._disconnectAllGamepads();

    window.removeEventListener('keydown', this._onKeyDown, { capture: true });
    window.removeEventListener('keyup', this._onKeyUp, { capture: true });
    window.removeEventListener('compositionend', this._onCompositionEnd);
    window.removeEventListener('blur', this._onBlur);
    window.removeEventListener('focus', this._onFocus);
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
      this.targetEl.removeEventListener('pointerdown', this._onPointerDown);
      this.targetEl.removeEventListener('pointermove', this._onPointerMove);
      this.targetEl.removeEventListener('pointerleave', this._onPointerLeave);
    }
    window.removeEventListener('pointerup', this._onPointerUp);
    window.removeEventListener('pointercancel', this._onPointerUp);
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

  releaseKeyboardInputs() {
    for (const vk of this.pressedVks) {
      this.session.sendControlBinary(encodeKeyboardPacket(vk, false, 0, 0));
    }
    this.pressedVks.clear();
    this.metaComboVks.clear();
  }

  markReleasedForPaste() {
    this.releaseKeyboardInputs();
    this.releasedForPaste = true;
  }

  wasRecentCopyCut(windowMs = 160) {
    return performance.now() - this.lastCopyCutKeyTime <= windowMs;
  }

  _mapModifierVk(vk) {
    if (!this.options.swapCtrlMeta) return vk;
    if (vk === 0xa2) return 0x5b;
    if (vk === 0x5b) return 0xa2;
    if (vk === 0xa3) return 0x5c;
    if (vk === 0x5c) return 0xa3;
    return vk;
  }

  _resolvePasteCombo(e) {
    if (e.code === 'Insert' && e.shiftKey) {
      return { modifierVks: [0xa0], keyVk: 0x2d, modifiersMask: 0x01 };
    }
    let modVk = e.metaKey ? 0x5b : 0xa2;
    let modMask = e.metaKey ? 0x08 : 0x02;
    if (this.options.swapCtrlMeta) {
      modVk = modVk === 0x5b ? 0xa2 : 0x5b;
      modMask = modMask === 0x08 ? 0x02 : 0x08;
    }
    return { modifierVks: [modVk], keyVk: 0x56, modifiersMask: modMask };
  }

  _restoreModifiersAfterPaste(e, excludeVk) {
    const heldModifiers = [
      [0xa2, e.ctrlKey, 0x02],
      [0x5b, e.metaKey, 0x08],
      [0xa0, e.shiftKey, 0x01],
      [0xa4, e.altKey, 0x04],
    ];
    for (const [rawVk, isHeld] of heldModifiers) {
      if (!isHeld) continue;
      const mappedVk = this._mapModifierVk(rawVk);
      if (mappedVk === excludeVk || this.pressedVks.has(mappedVk)) continue;
      this.pressedVks.add(mappedVk);
      this.session.sendControlBinary(encodeKeyboardPacket(mappedVk, true, 0, 0));
    }
    this.releasedForPaste = false;
  }

  releaseAllInputs() {
    this.onCancelPaste?.();
    this.releasedForPaste = false;
    this.releaseKeyboardInputs();

    for (const btn of this.pressedMouseButtons) {
      this.session.sendControlBinary(encodeMouseButtonPacket(btn, false));
    }
    this.pressedMouseButtons.clear();
    this._clearLongPress();
    this._cancelPendingTap();
    this._clearIosVisualLongPress();
    this._cancelAllHostTouches();
    this._cancelActivePen();
    this._releaseAllGamepadInputs();
    this._stopGamepadLoop();
    this.activeTouchMode = null;
    this.longPressFired = false;
    this.singleTouchStart = null;
    this.lastSingleTouch = null;
    this.singleTouchMoved = false;
    this.lastTwoFingerCenter = null;
    this.twoFingerStartCenter = null;
    this.twoFingerMoved = false;
    this.twoFingerPinching = false;
    this.threeFingerStartCenter = null;
    this.lastThreeFingerCenter = null;
    this.threeFingerMoved = false;
    this.trackpadDragging = false;
    this.trackpadDragMoved = false;
    this.threeFingerDragging = false;
    this.stageLeftHeld = false;
  }

  _handlePointerLockChange() {
    const locked = Boolean(this.targetEl && document.pointerLockElement === this.targetEl);
    const wasLocked = this.pointerLocked;
    this.pointerLocked = locked;
    if (wasLocked && !locked) {
      this.releaseAllInputs();
    }
    this.onPointerLockChange(this.pointerLocked);
  }

  _isEditableTarget(el) {
    if (!el || !el.tagName) return false;
    const tag = el.tagName.toUpperCase();
    return tag === 'INPUT' || tag === 'TEXTAREA' || tag === 'SELECT' || Boolean(el.isContentEditable);
  }

  _handleKeyDown(e) {
    if (this._isEditableTarget(e.target)) return;
    if (e.isComposing || e.keyCode === 229) return;

    // Moonlight standard client-reserved shortcuts: Ctrl + Alt + Shift + <Key>
    if (e.ctrlKey && e.altKey && e.shiftKey && !e.metaKey && !e.repeat) {
      const shortcutMap = {
        KeyQ: 'quit',
        KeyS: 'stats',
        KeyZ: 'pointer_lock',
        KeyX: 'fullscreen',
        KeyM: 'mouse_mode',
        KeyD: 'drawer',
      };
      const action = shortcutMap[e.code];
      if (action && this.onShortcut) {
        e.preventDefault();
        e.stopPropagation();
        this.releaseAllInputs();
        this.onShortcut(action);
        return;
      }
    }

    const isCtrlOrMetaPaste =
      e.code === 'KeyV' &&
      (e.ctrlKey || e.metaKey) &&
      !(e.ctrlKey && e.metaKey) &&
      !e.altKey &&
      !e.shiftKey;
    const isShiftInsertPaste =
      e.code === 'Insert' && e.shiftKey && !e.ctrlKey && !e.metaKey && !e.altKey;
    if ((isCtrlOrMetaPaste || isShiftInsertPaste) && this.onPasteShortcut) {
      const handled = this.onPasteShortcut(e, this._resolvePasteCombo(e));
      if (handled) {
        return;
      }
    }

    this.onCancelPaste?.();

    const { vk, modifiers } = this._mapVkAndModifiers(e);
    if (!vk) return;

    if (this.releasedForPaste) {
      this._restoreModifiersAfterPaste(e, vk);
    }

    e.preventDefault();
    e.stopPropagation();

    // Let host-side key repeat handle held repeats (src/input.cpp)
    if (e.repeat && this.pressedVks.has(vk)) return;

    if ((e.code === 'KeyC' || e.code === 'KeyX') && (e.ctrlKey || e.metaKey) && !e.altKey) {
      this.lastCopyCutKeyTime = performance.now();
    }

    this.pressedVks.add(vk);
    if (e.metaKey && vk !== 0x5b && vk !== 0x5c && vk !== 0xa2 && vk !== 0xa3) {
      this.metaComboVks.add(vk);
    }
    this.session.sendControlBinary(encodeKeyboardPacket(vk, true, modifiers, 0));
  }

  _handleKeyUp(e) {
    if (this._isEditableTarget(e.target) && !this.pressedVks.size) return;

    if (this.releasedForPaste && !e.ctrlKey && !e.metaKey && !e.shiftKey && !e.altKey) {
      this.releasedForPaste = false;
    }

    const { vk, modifiers } = this._mapVkAndModifiers(e);
    if (!vk) return;

    e.preventDefault();
    e.stopPropagation();

    this.pressedVks.delete(vk);
    this.metaComboVks.delete(vk);
    this.session.sendControlBinary(encodeKeyboardPacket(vk, false, modifiers, 0));

    // macOS browsers swallow keyup for keys pressed while Meta is held; release them when Meta releases
    if (e.code === 'MetaLeft' || e.code === 'MetaRight') {
      for (const stuckVk of this.metaComboVks) {
        if (this.pressedVks.has(stuckVk)) {
          this.pressedVks.delete(stuckVk);
          this.session.sendControlBinary(encodeKeyboardPacket(stuckVk, false, 0, 0));
        }
      }
      this.metaComboVks.clear();
    }
  }

  _handleCompositionEnd(e) {
    if (this._isEditableTarget(e.target)) return;
    if (!e.data) return;
    const packets = encodeUtf8TextPackets(e.data);
    for (const pkt of packets) {
      this.session.sendControlBinary(pkt);
    }
  }

  _clientToNormalized(clientX, clientY) {
    if (!this.videoEl) return null;
    const content = getVideoContentRect(this.videoEl);
    if (content.width <= 0 || content.height <= 0) return null;
    const normX = Math.max(0, Math.min(1, (clientX - content.left) / content.width));
    const normY = Math.max(0, Math.min(1, (clientY - content.top) / content.height));
    return { normX, normY };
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

  _extractPenTiltAndRotation(e) {
    const tx = Number(e.tiltX);
    const ty = Number(e.tiltY);
    if (!Number.isFinite(tx) || !Number.isFinite(ty)) {
      return { tilt: LI_TILT_UNKNOWN, rotation: LI_ROT_UNKNOWN };
    }
    if (tx === 0 && ty === 0) {
      return { tilt: 0, rotation: 0 };
    }
    const degToRad = Math.PI / 180;
    const vx = Math.tan(Math.max(-89, Math.min(89, tx)) * degToRad);
    const vy = Math.tan(Math.max(-89, Math.min(89, ty)) * degToRad);
    const tilt = Math.max(0, Math.min(90, Math.round((Math.atan(Math.hypot(vx, vy)) * 180) / Math.PI)));
    const rotation = Math.round(((Math.atan2(vy, vx) * 180) / Math.PI + 360) % 360) % 360;
    return { tilt, rotation };
  }

  _sendPenFromPointerEvent(e, eventType) {
    const norm = this._clientToNormalized(e.clientX, e.clientY);
    if (!norm) return;
    const isEraser = (e.buttons & 32) !== 0;
    const toolType = isEraser ? PEN_TOOL_TYPE.ERASER : PEN_TOOL_TYPE.PEN;
    let penButtons = 0;
    if ((e.buttons & 2) !== 0) penButtons |= PEN_BUTTON.PRIMARY;
    if ((e.buttons & 4) !== 0) penButtons |= PEN_BUTTON.SECONDARY;
    const { tilt, rotation } = this._extractPenTiltAndRotation(e);
    let pressure = 0;
    if (eventType === TOUCH_EVENT.DOWN || eventType === TOUCH_EVENT.MOVE) {
      const rawPressure =
        typeof e.pressure === 'number' && Number.isFinite(e.pressure) ? e.pressure : null;
      if (rawPressure === null) {
        pressure = 0.5;
      } else if (rawPressure === 0) {
        pressure = 0.01;
      } else {
        pressure = Math.max(0.01, Math.min(1, rawPressure));
      }
    }
    const pkt = encodePenPacket({
      eventType,
      toolType,
      penButtons,
      x: norm.normX,
      y: norm.normY,
      pressure,
      rotation,
      tilt,
    });
    if (eventType === TOUCH_EVENT.MOVE || eventType === TOUCH_EVENT.HOVER) {
      this.session.sendMotionBinary(pkt);
    } else {
      this.session.sendControlBinary(pkt);
    }
  }

  _handlePenPointerDown(e) {
    if (e.pointerType !== 'pen') return;
    if (this.isHudElement(e.target)) return;
    e.preventDefault();
    this.lastTouchTime = performance.now();
    this._clearLongPress();
    this._cancelPendingTap();
    this._releaseStageLeftIfHeld();
    this.activeTouchMode = null;
    this._cancelAllHostTouches();
    this.activePenPointerId = e.pointerId;
    this.penInProximity = true;
    try {
      this.targetEl?.setPointerCapture?.(e.pointerId);
    } catch (_) {}
    this.onTouchAnchor?.({ x: e.clientX, y: e.clientY });
    this._sendPenFromPointerEvent(e, TOUCH_EVENT.DOWN);
  }

  _handlePenPointerMove(e) {
    if (e.pointerType !== 'pen') return;
    const isActive = this.activePenPointerId === e.pointerId;
    if (!isActive && this.isHudElement(e.target)) return;
    if (isActive) {
      e.preventDefault();
      this.lastTouchTime = performance.now();
      this._sendPenFromPointerEvent(e, TOUCH_EVENT.MOVE);
    } else {
      this.penInProximity = true;
      this._sendPenFromPointerEvent(e, TOUCH_EVENT.HOVER);
    }
  }

  _handlePenPointerUp(e) {
    if (e.pointerType !== 'pen') return;
    if (this.activePenPointerId !== e.pointerId) return;
    this.activePenPointerId = null;
    this.lastTouchTime = performance.now();
    try {
      if (this.targetEl?.hasPointerCapture?.(e.pointerId)) {
        this.targetEl.releasePointerCapture(e.pointerId);
      }
    } catch (_) {}
    this._sendPenFromPointerEvent(
      e,
      e.type === 'pointercancel' ? TOUCH_EVENT.CANCEL : TOUCH_EVENT.UP
    );
  }

  _handlePenPointerLeave(e) {
    if (e.pointerType !== 'pen') return;
    if (this.activePenPointerId !== null || !this.penInProximity) return;
    this.penInProximity = false;
    this._sendPenFromPointerEvent(e, TOUCH_EVENT.HOVER_LEAVE);
  }

  _cancelActivePen() {
    if (this.activePenPointerId !== null || this.penInProximity) {
      this.activePenPointerId = null;
      this.penInProximity = false;
      this.session.sendControlBinary(
        encodePenPacket({
          eventType: TOUCH_EVENT.CANCEL_ALL,
        })
      );
    }
  }

  _mapMouseButton(browserButton) {
    let btn = browserButtonToMoonlight(browserButton);
    if (!btn) return 0;
    if (this.options.swapMouseButtons) {
      if (btn === MOUSE_BUTTON.LEFT) btn = MOUSE_BUTTON.RIGHT;
      else if (btn === MOUSE_BUTTON.RIGHT) btn = MOUSE_BUTTON.LEFT;
    }
    return btn;
  }

  _handleMouseMove(e) {
    if (performance.now() - this.lastTouchTime < 500) return;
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
    if (performance.now() - this.lastTouchTime < 500) return;
    if (this.isHudElement(e.target)) return;
    this.onCancelPaste?.();
    if (this.targetEl && document.activeElement !== this.targetEl) {
      this.targetEl.focus({ preventScroll: true });
    }
    if (this.options.mouseMode === 'gaming' && !this.pointerLocked && this.onRequestPointerLock) {
      this.onRequestPointerLock();
    }
    const btn = this._mapMouseButton(e.button);
    if (!btn) return;

    e.preventDefault();
    if (!this.pointerLocked) {
      this._sendAbsolutePointer(e.clientX, e.clientY);
    }
    this.pressedMouseButtons.add(btn);
    this.session.sendControlBinary(encodeMouseButtonPacket(btn, true));
  }

  _handleMouseUp(e) {
    const btn = this._mapMouseButton(e.button);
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

  _clearLongPress() {
    if (this.longPressTimer) {
      clearTimeout(this.longPressTimer);
      this.longPressTimer = null;
    }
  }

  _cancelPendingTap() {
    if (this.pendingTapTimer) {
      clearTimeout(this.pendingTapTimer);
      this.pendingTapTimer = null;
    }
    this.pendingTapPos = null;
  }

  _flushPendingTap() {
    if (!this.pendingTapTimer) return;
    clearTimeout(this.pendingTapTimer);
    this.pendingTapTimer = null;
    this.pendingTapPos = null;
    this.session.sendControlBinary(encodeMouseButtonPacket(MOUSE_BUTTON.LEFT, true));
    this.session.sendControlBinary(encodeMouseButtonPacket(MOUSE_BUTTON.LEFT, false));
  }

  _clearIosVisualLongPress() {
    if (this.iosVisualLongPressTimer) {
      clearTimeout(this.iosVisualLongPressTimer);
      this.iosVisualLongPressTimer = null;
    }
  }

  _cancelAllHostTouches() {
    this._clearIosVisualLongPress();
    this.iosLocalPinchActive = false;
    this.iosThreeFingerActive = false;
    if (this.nativeTouchIds.size > 0) {
      this.nativeTouchIds.clear();
      this.session.sendControlBinary(
        encodeTouchPacket({
          eventType: TOUCH_EVENT.CANCEL_ALL,
        })
      );
    }
  }

  _sendHostTouch(eventType, touch) {
    const norm = this._clientToNormalized(touch.clientX, touch.clientY);
    if (!norm) return;
    const pkt = encodeTouchPacket({
      eventType,
      pointerId: touch.identifier >>> 0,
      x: norm.normX,
      y: norm.normY,
      pressure: Number.isFinite(touch.force) && touch.force > 0 ? touch.force : 0.5,
    });
    if (eventType === TOUCH_EVENT.MOVE) {
      this.session.sendMotionBinary(pkt);
    } else {
      this.session.sendControlBinary(pkt);
    }
  }

  _getStageTouches(e) {
    const out = [];
    for (let i = 0; i < e.touches.length; i++) {
      const t = e.touches[i];
      if (t.touchType === 'stylus') continue;
      if (!this.isHudElement(t.target)) {
        out.push(t);
      }
    }
    return out;
  }

  _handleIosTouchStart(e, touches, now) {
    if (touches.length === 1) {
      const t = touches[0];
      this.iosLocalPinchActive = false;
      this.iosThreeFingerActive = false;
      this.singleTouchStart = { x: t.clientX, y: t.clientY };
      this.onTouchAnchor?.({ x: t.clientX, y: t.clientY });
      this.onTouchFeedback?.({ x: t.clientX, y: t.clientY, kind: 'down' });
      this._clearIosVisualLongPress();
      const startX = t.clientX;
      const startY = t.clientY;
      this.iosVisualLongPressTimer = setTimeout(() => {
        this.iosVisualLongPressTimer = null;
        if (this.nativeTouchIds.size === 1 && !this.iosLocalPinchActive) {
          this.onTouchFeedback?.({ x: startX, y: startY, kind: 'longpress' });
        }
      }, 460);
    } else if (touches.length === 2) {
      this._clearIosVisualLongPress();
      this.iosThreeFingerActive = false;
      const center = {
        x: (touches[0].clientX + touches[1].clientX) / 2,
        y: (touches[0].clientY + touches[1].clientY) / 2,
      };
      const dist = Math.hypot(
        touches[0].clientX - touches[1].clientX,
        touches[0].clientY - touches[1].clientY
      );
      this.lastTwoFingerCenter = center;
      this.twoFingerStartCenter = { ...center };
      this.twoFingerStartDist = dist;
      this.lastTwoFingerDist = dist;
      this.twoFingerStartTime = now;
      this.twoFingerPinching = false;

      if (this.getViewportScale() > 1.02) {
        this._cancelAllHostTouches();
        this.iosLocalPinchActive = true;
        return;
      }
    } else if (touches.length === 3) {
      this._clearIosVisualLongPress();
      this.iosThreeFingerActive = true;
      this.threeFingerMoved = false;
      this.threeFingerStartTime = now;
      this.threeFingerStartCenter = {
        x: (touches[0].clientX + touches[1].clientX + touches[2].clientX) / 3,
        y: (touches[0].clientY + touches[1].clientY + touches[2].clientY) / 3,
      };
    }

    if (this.iosLocalPinchActive) return;

    for (let i = 0; i < e.changedTouches.length; i++) {
      const t = e.changedTouches[i];
      if (t.touchType === 'stylus' || this.isHudElement(t.target)) continue;
      this.nativeTouchIds.add(t.identifier);
      this._sendHostTouch(TOUCH_EVENT.DOWN, t);
    }
  }

  _handleIosTouchMove(e, touches) {
    if (this.iosLocalPinchActive) {
      if (touches.length === 2 && this.lastTwoFingerCenter && this.onViewportGesture) {
        const cx = (touches[0].clientX + touches[1].clientX) / 2;
        const cy = (touches[0].clientY + touches[1].clientY) / 2;
        const dist = Math.hypot(
          touches[0].clientX - touches[1].clientX,
          touches[0].clientY - touches[1].clientY
        );
        if (!this.twoFingerPinching && Math.abs(dist - this.twoFingerStartDist) >= 14) {
          this.twoFingerPinching = true;
        }
        const dx = cx - this.lastTwoFingerCenter.x;
        const dy = cy - this.lastTwoFingerCenter.y;
        const scaleFactor = this.lastTwoFingerDist > 10 ? dist / this.lastTwoFingerDist : 1;
        this.lastTwoFingerCenter = { x: cx, y: cy };
        this.lastTwoFingerDist = dist;
        this.onViewportGesture({
          scaleFactor: this.twoFingerPinching ? scaleFactor : 1,
          panDx: dx,
          panDy: dy,
          cx,
          cy,
        });
      }
      return;
    }

    if (touches.length === 1 && this.singleTouchStart) {
      const t = touches[0];
      if (Math.hypot(t.clientX - this.singleTouchStart.x, t.clientY - this.singleTouchStart.y) >= 7) {
        this._clearIosVisualLongPress();
      }
    } else if (touches.length === 2 && this.lastTwoFingerCenter && this.onViewportGesture) {
      const cx = (touches[0].clientX + touches[1].clientX) / 2;
      const cy = (touches[0].clientY + touches[1].clientY) / 2;
      const dist = Math.hypot(
        touches[0].clientX - touches[1].clientX,
        touches[0].clientY - touches[1].clientY
      );
      if (Math.abs(dist - this.twoFingerStartDist) >= 14) {
        this._cancelAllHostTouches();
        this.iosLocalPinchActive = true;
        this.twoFingerPinching = true;
        const dx = cx - this.lastTwoFingerCenter.x;
        const dy = cy - this.lastTwoFingerCenter.y;
        const scaleFactor = this.lastTwoFingerDist > 10 ? dist / this.lastTwoFingerDist : 1;
        this.lastTwoFingerCenter = { x: cx, y: cy };
        this.lastTwoFingerDist = dist;
        this.onViewportGesture({
          scaleFactor,
          panDx: dx,
          panDy: dy,
          cx,
          cy,
        });
        return;
      }
      this.lastTwoFingerCenter = { x: cx, y: cy };
      this.lastTwoFingerDist = dist;
    } else if (touches.length === 3 && this.threeFingerStartCenter) {
      const cx = (touches[0].clientX + touches[1].clientX + touches[2].clientX) / 3;
      const cy = (touches[0].clientY + touches[1].clientY + touches[2].clientY) / 3;
      if (Math.hypot(cx - this.threeFingerStartCenter.x, cy - this.threeFingerStartCenter.y) >= 18) {
        this.threeFingerMoved = true;
      }
    }

    for (let i = 0; i < e.changedTouches.length; i++) {
      const t = e.changedTouches[i];
      if (!this.nativeTouchIds.has(t.identifier)) continue;
      this._sendHostTouch(TOUCH_EVENT.MOVE, t);
    }
  }

  _handleIosTouchEnd(e, touches, now) {
    this._clearIosVisualLongPress();
    const isCancel = e.type === 'touchcancel';
    if (this.iosLocalPinchActive) {
      if (touches.length === 0 || isCancel) {
        this.iosLocalPinchActive = false;
        this.twoFingerPinching = false;
        this.lastTwoFingerCenter = null;
        this.twoFingerStartCenter = null;
      }
      return;
    }

    if (
      !isCancel &&
      this.iosThreeFingerActive &&
      !this.threeFingerMoved &&
      now - this.threeFingerStartTime <= 380 &&
      touches.length < 3
    ) {
      const anchor = this.threeFingerStartCenter ? { ...this.threeFingerStartCenter } : null;
      this._cancelAllHostTouches();
      this.onShortcut?.('soft_keyboard', anchor);
      return;
    }

    const evtType = isCancel ? TOUCH_EVENT.CANCEL : TOUCH_EVENT.UP;
    for (let i = 0; i < e.changedTouches.length; i++) {
      const t = e.changedTouches[i];
      if (!this.nativeTouchIds.has(t.identifier)) continue;
      this.nativeTouchIds.delete(t.identifier);
      this._sendHostTouch(evtType, t);
    }

    if (touches.length === 0) {
      if (this.nativeTouchIds.size > 0) {
        this._cancelAllHostTouches();
      }
      this.iosThreeFingerActive = false;
      this.singleTouchStart = null;
      this.lastTwoFingerCenter = null;
      this.twoFingerStartCenter = null;
      this.threeFingerStartCenter = null;
    }
  }

  _releaseStageLeftIfHeld() {
    if (this.stageLeftHeld) {
      this.stageLeftHeld = false;
      this.pressedMouseButtons.delete(MOUSE_BUTTON.LEFT);
      this.session.sendControlBinary(encodeMouseButtonPacket(MOUSE_BUTTON.LEFT, false));
    }
  }

  _handleTouchStart(e) {
    if (this.isHudElement(e.target)) return;
    if (this.activePenPointerId !== null) return;
    e.preventDefault();
    const now = performance.now();
    this.lastTouchTime = now;
    this._clearLongPress();
    this.longPressFired = false;

    const touches = this._getStageTouches(e);
    if (this.options.touchMode === 'ios') {
      this._handleIosTouchStart(e, touches, now);
      return;
    }
    if (touches.length === 1) {
      const t = touches[0];
      this.onTouchAnchor?.({ x: t.clientX, y: t.clientY });
      if (this.options.touchMode === 'trackpad') {
        this.activeTouchMode = 'trackpad';
        this.lastSingleTouch = { x: t.clientX, y: t.clientY };
        this.singleTouchStart = { x: t.clientX, y: t.clientY };
        this.singleTouchStartTime = now;
        this.singleTouchMoved = false;
        this.trackpadMoveRemX = 0;
        this.trackpadMoveRemY = 0;

        // Double-tap-and-hold: cancel deferred Tap 1 click so macOS receives a pure clicks=1
        // LeftMouseDown + LeftMouseDragged (required for macOS window border resizing).
        if (
          this.pendingTapTimer &&
          this.pendingTapPos &&
          Math.hypot(t.clientX - this.pendingTapPos.x, t.clientY - this.pendingTapPos.y) <= 44
        ) {
          this._cancelPendingTap();
          this.trackpadDragging = true;
          this.trackpadDragMoved = false;
          this.stageLeftHeld = true;
          this.pressedMouseButtons.add(MOUSE_BUTTON.LEFT);
          this.session.sendControlBinary(encodeMouseButtonPacket(MOUSE_BUTTON.LEFT, true));
        } else {
          if (this.pendingTapTimer) {
            this._flushPendingTap();
          }
          this.trackpadDragging = false;
          this.trackpadDragMoved = false;
          // Long-press right-click (VoidLink style, 480ms without moving)
          this.longPressTimer = setTimeout(() => {
            this.longPressTimer = null;
            if (this.activeTouchMode === 'trackpad' && !this.singleTouchMoved && !this.trackpadDragging) {
              this.longPressFired = true;
              if (typeof navigator !== 'undefined' && navigator.vibrate) {
                try {
                  navigator.vibrate(15);
                } catch (_) {}
              }
              this.session.sendControlBinary(encodeMouseButtonPacket(MOUSE_BUTTON.RIGHT, true));
              this.session.sendControlBinary(encodeMouseButtonPacket(MOUSE_BUTTON.RIGHT, false));
            }
          }, 480);
        }
      } else {
        this.activeTouchMode = 'pointer';
        this.singleTouchStart = { x: t.clientX, y: t.clientY };
        this.singleTouchMoved = false;
        this._sendAbsolutePointer(t.clientX, t.clientY);
        this.stageLeftHeld = true;
        this.pressedMouseButtons.add(MOUSE_BUTTON.LEFT);
        this.session.sendControlBinary(encodeMouseButtonPacket(MOUSE_BUTTON.LEFT, true));
        this.longPressTimer = setTimeout(() => {
          this.longPressTimer = null;
          if (this.activeTouchMode === 'pointer' && !this.singleTouchMoved) {
            this.longPressFired = true;
            this._releaseStageLeftIfHeld();
            if (typeof navigator !== 'undefined' && navigator.vibrate) {
              try {
                navigator.vibrate(15);
              } catch (_) {}
            }
            this.session.sendControlBinary(encodeMouseButtonPacket(MOUSE_BUTTON.RIGHT, true));
            this.session.sendControlBinary(encodeMouseButtonPacket(MOUSE_BUTTON.RIGHT, false));
          }
        }, 480);
      }
    } else if (touches.length === 2) {
      this._cancelPendingTap();
      this._releaseStageLeftIfHeld();
      this.trackpadDragging = false;
      this.activeTouchMode = 'two_finger';
      this.lastSingleTouch = null;
      const center = {
        x: (touches[0].clientX + touches[1].clientX) / 2,
        y: (touches[0].clientY + touches[1].clientY) / 2,
      };
      const dist = Math.hypot(
        touches[0].clientX - touches[1].clientX,
        touches[0].clientY - touches[1].clientY
      );
      this.lastTwoFingerCenter = center;
      this.twoFingerStartCenter = { ...center };
      this.twoFingerStartDist = dist;
      this.lastTwoFingerDist = dist;
      this.twoFingerStartTime = now;
      this.twoFingerMoved = false;
      this.twoFingerPinching = false;
    } else if (touches.length === 3 && this.options.touchMode === 'trackpad') {
      this._cancelPendingTap();
      this._releaseStageLeftIfHeld();
      this.trackpadDragging = false;
      this.threeFingerDragging = false;
      this.activeTouchMode = 'three_finger';
      const center = {
        x: (touches[0].clientX + touches[1].clientX + touches[2].clientX) / 3,
        y: (touches[0].clientY + touches[1].clientY + touches[2].clientY) / 3,
      };
      this.threeFingerStartCenter = center;
      this.lastThreeFingerCenter = { ...center };
      this.threeFingerStartTime = now;
      this.threeFingerMoved = false;
      this.trackpadMoveRemX = 0;
      this.trackpadMoveRemY = 0;
    }
  }

  _handleTouchMove(e) {
    if (this.isHudElement(e.target)) return;
    if (this.activePenPointerId !== null) return;
    e.preventDefault();
    this.lastTouchTime = performance.now();
    const touches = this._getStageTouches(e);
    if (this.options.touchMode === 'ios') {
      this._handleIosTouchMove(e, touches);
      return;
    }

    if (this.activeTouchMode === 'trackpad' && touches.length === 1 && this.lastSingleTouch) {
      const t = touches[0];
      const sens = this.options.trackpadSensitivity || 1.5;
      this.trackpadMoveRemX += (t.clientX - this.lastSingleTouch.x) * sens;
      this.trackpadMoveRemY += (t.clientY - this.lastSingleTouch.y) * sens;
      this.lastSingleTouch = { x: t.clientX, y: t.clientY };

      if (
        this.singleTouchStart &&
        Math.hypot(t.clientX - this.singleTouchStart.x, t.clientY - this.singleTouchStart.y) >= 8
      ) {
        this.singleTouchMoved = true;
        this._clearLongPress();
      }

      if (this.longPressFired) return;

      const dx = Math.trunc(this.trackpadMoveRemX);
      const dy = Math.trunc(this.trackpadMoveRemY);
      if (dx !== 0 || dy !== 0) {
        if (this.trackpadDragging) {
          this.trackpadDragMoved = true;
        }
        this.trackpadMoveRemX -= dx;
        this.trackpadMoveRemY -= dy;
        this.session.sendMotionBinary(encodeRelMouseMovePacket(dx, dy));
      }
    } else if (this.activeTouchMode === 'pointer' && touches.length === 1) {
      const t = touches[0];
      if (
        this.singleTouchStart &&
        Math.hypot(t.clientX - this.singleTouchStart.x, t.clientY - this.singleTouchStart.y) >= 8
      ) {
        this.singleTouchMoved = true;
        this._clearLongPress();
      }
      if (!this.longPressFired) {
        this._sendAbsolutePointer(t.clientX, t.clientY);
      }
    } else if (this.activeTouchMode === 'two_finger' && touches.length === 2 && this.lastTwoFingerCenter) {
      const cx = (touches[0].clientX + touches[1].clientX) / 2;
      const cy = (touches[0].clientY + touches[1].clientY) / 2;
      const dist = Math.hypot(
        touches[0].clientX - touches[1].clientX,
        touches[0].clientY - touches[1].clientY
      );
      if (
        this.twoFingerStartCenter &&
        Math.hypot(cx - this.twoFingerStartCenter.x, cy - this.twoFingerStartCenter.y) >= 10
      ) {
        this.twoFingerMoved = true;
      }
      if (!this.twoFingerPinching && Math.abs(dist - this.twoFingerStartDist) >= 14) {
        this.twoFingerPinching = true;
        this.twoFingerMoved = true;
      }

      const dy = cy - this.lastTwoFingerCenter.y;
      const dx = cx - this.lastTwoFingerCenter.x;
      const scaleFactor = this.lastTwoFingerDist > 10 ? dist / this.lastTwoFingerDist : 1;
      this.lastTwoFingerCenter = { x: cx, y: cy };
      this.lastTwoFingerDist = dist;

      const isZoomed = this.getViewportScale() > 1.02;
      if ((this.twoFingerPinching || isZoomed) && this.onViewportGesture) {
        this.onViewportGesture({
          scaleFactor: this.twoFingerPinching ? scaleFactor : 1,
          panDx: dx,
          panDy: dy,
          cx,
          cy,
        });
      } else if (this.twoFingerMoved) {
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
    } else if (this.activeTouchMode === 'three_finger' && touches.length === 3 && this.threeFingerStartCenter && this.lastThreeFingerCenter) {
      const cx = (touches[0].clientX + touches[1].clientX + touches[2].clientX) / 3;
      const cy = (touches[0].clientY + touches[1].clientY + touches[2].clientY) / 3;
      if (!this.threeFingerMoved && Math.hypot(cx - this.threeFingerStartCenter.x, cy - this.threeFingerStartCenter.y) >= 18) {
        this.threeFingerMoved = true;
        this.threeFingerDragging = true;
        this.stageLeftHeld = true;
        this.pressedMouseButtons.add(MOUSE_BUTTON.LEFT);
        this.session.sendControlBinary(encodeMouseButtonPacket(MOUSE_BUTTON.LEFT, true));
      }
      const sens = this.options.trackpadSensitivity || 1.5;
      const moveX = (cx - this.lastThreeFingerCenter.x) * sens;
      const moveY = (cy - this.lastThreeFingerCenter.y) * sens;
      this.lastThreeFingerCenter = { x: cx, y: cy };
      if (this.threeFingerDragging) {
        this.trackpadMoveRemX += moveX;
        this.trackpadMoveRemY += moveY;
        const dx = Math.trunc(this.trackpadMoveRemX);
        const dy = Math.trunc(this.trackpadMoveRemY);
        if (dx !== 0 || dy !== 0) {
          this.trackpadMoveRemX -= dx;
          this.trackpadMoveRemY -= dy;
          this.session.sendMotionBinary(encodeRelMouseMovePacket(dx, dy));
        }
      }
    }
  }

  _handleTouchEnd(e) {
    if (this.isHudElement(e.target)) return;
    if (this.activePenPointerId !== null) return;
    e.preventDefault();
    const now = performance.now();
    this.lastTouchTime = now;
    this._clearLongPress();

    const touches = this._getStageTouches(e);
    if (this.options.touchMode === 'ios') {
      this._handleIosTouchEnd(e, touches, now);
      return;
    }
    const isCancel = e.type === 'touchcancel';
    if (touches.length === 0 || isCancel) {
      let emitSecondDoubleClick = false;
      if (isCancel) {
        this._cancelPendingTap();
        this.trackpadDragging = false;
        this.trackpadDragMoved = false;
      } else if (this.activeTouchMode === 'trackpad') {
        if (this.trackpadDragging) {
          if (!this.trackpadDragMoved && now - this.singleTouchStartTime <= 280) {
            emitSecondDoubleClick = true;
          }
          this.trackpadDragging = false;
          this.trackpadDragMoved = false;
        } else if (!this.longPressFired && !this.singleTouchMoved && now - this.singleTouchStartTime <= 280) {
          // Defer Tap 1 click briefly so double-tap-and-hold converts cleanly into a clicks=1 drag
          this._cancelPendingTap();
          this.pendingTapPos = this.singleTouchStart ? { ...this.singleTouchStart } : null;
          this.pendingTapTimer = setTimeout(() => {
            this.pendingTapTimer = null;
            this.pendingTapPos = null;
            this.session.sendControlBinary(encodeMouseButtonPacket(MOUSE_BUTTON.LEFT, true));
            this.session.sendControlBinary(encodeMouseButtonPacket(MOUSE_BUTTON.LEFT, false));
          }, 220);
        }
      } else if (
        this.activeTouchMode === 'two_finger' &&
        !this.twoFingerMoved &&
        !this.twoFingerPinching &&
        now - this.twoFingerStartTime <= 280
      ) {
        // Two-finger tap -> Right click
        this.session.sendControlBinary(encodeMouseButtonPacket(MOUSE_BUTTON.RIGHT, true));
        this.session.sendControlBinary(encodeMouseButtonPacket(MOUSE_BUTTON.RIGHT, false));
      } else if (
        this.activeTouchMode === 'three_finger' &&
        !this.threeFingerMoved &&
        !this.threeFingerDragging &&
        now - this.threeFingerStartTime <= 400
      ) {
        // Three-finger tap in trackpad mode -> summon/dismiss native soft keyboard anchored at touch point
        this.onShortcut?.('soft_keyboard', this.threeFingerStartCenter ? { ...this.threeFingerStartCenter } : null);
      }

      this._releaseStageLeftIfHeld();
      if (emitSecondDoubleClick) {
        // User double-tapped without dragging: complete the real clicks=2 double-click
        this.session.sendControlBinary(encodeMouseButtonPacket(MOUSE_BUTTON.LEFT, true));
        this.session.sendControlBinary(encodeMouseButtonPacket(MOUSE_BUTTON.LEFT, false));
      }
      this.activeTouchMode = null;
      this.lastTwoFingerCenter = null;
      this.twoFingerStartCenter = null;
      this.twoFingerStartDist = 0;
      this.lastTwoFingerDist = 0;
      this.twoFingerPinching = false;
      this.threeFingerStartCenter = null;
      this.lastThreeFingerCenter = null;
      this.threeFingerDragging = false;
      this.lastSingleTouch = null;
      this.singleTouchStart = null;
      this.singleTouchMoved = false;
      this.twoFingerMoved = false;
      this.threeFingerMoved = false;
      this.longPressFired = false;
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

    this.gamepadSlots.set(gp.index, { slot, lastSig: '', lastButtonFlags: null });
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

  _releaseAllGamepadInputs() {
    if (this.gamepadSlots.size === 0) return;
    const mask = this._activeGamepadMask();
    for (const info of this.gamepadSlots.values()) {
      info.lastSig = '';
      info.lastButtonFlags = 0;
      this.session.sendControlBinary(
        encodeMultiControllerPacket({
          controllerNumber: info.slot,
          activeGamepadMask: mask,
          buttonFlags: 0,
          leftTrigger: 0,
          rightTrigger: 0,
          leftStickX: 0,
          leftStickY: 0,
          rightStickX: 0,
          rightStickY: 0,
        })
      );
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
          const buttonsChanged = info.lastButtonFlags === null || state.buttonFlags !== info.lastButtonFlags;
          info.lastSig = sig;
          info.lastButtonFlags = state.buttonFlags;
          const pkt = encodeMultiControllerPacket(state);
          if (buttonsChanged) {
            this.session.sendControlBinary(pkt);
          } else {
            this.session.sendMotionBinary(pkt);
          }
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
