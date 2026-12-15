import assert from 'node:assert/strict';
import test from 'node:test';
import {
  MAGIC,
  TOUCH_EVENT,
  PEN_TOOL_TYPE,
  PEN_BUTTON,
  LI_ROT_UNKNOWN,
  LI_TILT_UNKNOWN,
  MODIFIER,
  KEY_FLAG,
  MOUSE_BUTTON,
  GAMEPAD_BUTTON,
  CONTROLLER_TYPE,
  CONTROLLER_CAP,
  UTF8_TEXT_EVENT_MAX_COUNT,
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
  encodeUtf8TextPacket,
  encodeUtf8TextPackets,
  encodeControllerArrivalPacket,
  encodeMultiControllerPacket,
  mapBrowserGamepadState,
} from '../../src_assets/common/assets/web/play/moonlight_input.js';
import { StreamInputHandler } from '../../src_assets/common/assets/web/play/input_handler.js';

/**
 * Mirrors src/input.cpp validate_input_packet() so every generated packet is
 * guaranteed to pass Sunshine/Lumen's C++ packet validator unchanged.
 */
function simulateValidateInputPacket(pkt) {
  assert.ok(pkt instanceof Uint8Array);
  assert.ok(pkt.byteLength >= 8, 'packet smaller than NV_INPUT_HEADER');
  const view = new DataView(pkt.buffer, pkt.byteOffset, pkt.byteLength);
  const declaredSize = view.getUint32(0, false); // Big Endian
  const magic = view.getUint32(4, true); // Little Endian

  assert.ok(declaredSize >= 4, 'declared_size < sizeof(magic)');
  assert.ok(declaredSize <= pkt.byteLength - 4, 'declared_size > packet.size() - 4');

  const expectedFixedSizes = {
    [MAGIC.MOUSE_MOVE_REL_GEN5]: 12,
    [MAGIC.MOUSE_MOVE_ABS]: 18,
    [MAGIC.MOUSE_BUTTON_DOWN_GEN5]: 9,
    [MAGIC.MOUSE_BUTTON_UP_GEN5]: 9,
    [MAGIC.SCROLL_GEN5]: 14,
    [MAGIC.SS_HSCROLL]: 10,
    [MAGIC.KEY_DOWN]: 14,
    [MAGIC.KEY_UP]: 14,
    [MAGIC.MULTI_CONTROLLER_GEN5]: 34,
    [MAGIC.SS_TOUCH]: 36,
    [MAGIC.SS_PEN]: 36,
    [MAGIC.SS_CONTROLLER_ARRIVAL]: 16,
  };

  if (magic === MAGIC.UTF8_TEXT) {
    const textLen = declaredSize - 4;
    assert.ok(textLen >= 0 && textLen <= UTF8_TEXT_EVENT_MAX_COUNT);
    assert.equal(pkt.byteLength, 4 + declaredSize);
  } else if (magic in expectedFixedSizes) {
    const structSize = expectedFixedSizes[magic];
    assert.equal(declaredSize, structSize - 4);
    assert.equal(pkt.byteLength, structSize);
  } else {
    assert.fail(`Unexpected magic 0x${magic.toString(16)}`);
  }

  return { view, declaredSize, magic };
}

test('NV_KEYBOARD_PACKET down & up layout matches src/input.cpp', () => {
  const down = encodeKeyboardPacket(0x41, true, MODIFIER.CTRL | MODIFIER.SHIFT, KEY_FLAG.NONE);
  const { view, declaredSize, magic } = simulateValidateInputPacket(down);
  assert.equal(down.byteLength, 14);
  assert.equal(declaredSize, 10);
  assert.equal(magic, MAGIC.KEY_DOWN);
  assert.equal(view.getUint8(8), 0x00); // flags
  assert.equal(view.getInt16(9, true) & 0x00ff, 0x41); // keyCode LE
  assert.equal(view.getUint8(11), MODIFIER.CTRL | MODIFIER.SHIFT); // modifiers
  assert.equal(view.getInt16(12, true), 0); // zero2

  const up = encodeKeyboardPacket(0x1b, false, 0, KEY_FLAG.NON_NORMALIZED);
  const parsedUp = simulateValidateInputPacket(up);
  assert.equal(parsedUp.magic, MAGIC.KEY_UP);
  assert.equal(parsedUp.view.getUint8(8), KEY_FLAG.NON_NORMALIZED);
  assert.equal(parsedUp.view.getInt16(9, true) & 0x00ff, 0x1b);
});

test('NV_REL_MOUSE_MOVE_PACKET layout uses BE int16 deltas', () => {
  const pkt = encodeRelMouseMovePacket(-123, 456);
  const { view, declaredSize, magic } = simulateValidateInputPacket(pkt);
  assert.equal(pkt.byteLength, 12);
  assert.equal(declaredSize, 8);
  assert.equal(magic, MAGIC.MOUSE_MOVE_REL_GEN5);
  assert.equal(view.getInt16(8, false), -123);
  assert.equal(view.getInt16(10, false), 456);

  const clamped = encodeRelMouseMovePacket(-99999, 99999);
  const cView = new DataView(clamped.buffer);
  assert.equal(cView.getInt16(8, false), -32768);
  assert.equal(cView.getInt16(10, false), 32767);
});

test('NV_ABS_MOUSE_MOVE_PACKET layout uses BE int16 coordinates and reference dimensions', () => {
  const pkt = encodeAbsMouseMovePacket(640, 360, 1920, 1080);
  const { view, declaredSize, magic } = simulateValidateInputPacket(pkt);
  assert.equal(pkt.byteLength, 18);
  assert.equal(declaredSize, 14);
  assert.equal(magic, MAGIC.MOUSE_MOVE_ABS);
  assert.equal(view.getInt16(8, false), 640);
  assert.equal(view.getInt16(10, false), 360);
  assert.equal(view.getInt16(12, false), 0); // unused
  assert.equal(view.getInt16(14, false), 1920);
  assert.equal(view.getInt16(16, false), 1080);
});

test('NV_MOUSE_BUTTON_PACKET down & up layout matches GEN5 magic', () => {
  const down = encodeMouseButtonPacket(MOUSE_BUTTON.RIGHT, true);
  const pDown = simulateValidateInputPacket(down);
  assert.equal(down.byteLength, 9);
  assert.equal(pDown.declaredSize, 5);
  assert.equal(pDown.magic, MAGIC.MOUSE_BUTTON_DOWN_GEN5);
  assert.equal(pDown.view.getUint8(8), MOUSE_BUTTON.RIGHT);

  const up = encodeMouseButtonPacket(MOUSE_BUTTON.LEFT, false);
  const pUp = simulateValidateInputPacket(up);
  assert.equal(pUp.magic, MAGIC.MOUSE_BUTTON_UP_GEN5);
  assert.equal(pUp.view.getUint8(8), MOUSE_BUTTON.LEFT);
});

test('NV_SCROLL_PACKET and SS_HSCROLL_PACKET use BE int16 scroll deltas', () => {
  const vscroll = encodeScrollPacket(-240);
  const pv = simulateValidateInputPacket(vscroll);
  assert.equal(vscroll.byteLength, 14);
  assert.equal(pv.declaredSize, 10);
  assert.equal(pv.magic, MAGIC.SCROLL_GEN5);
  assert.equal(pv.view.getInt16(8, false), -240);
  assert.equal(pv.view.getInt16(10, false), -240);
  assert.equal(pv.view.getInt16(12, false), 0);

  const hscroll = encodeHScrollPacket(120);
  const ph = simulateValidateInputPacket(hscroll);
  assert.equal(hscroll.byteLength, 10);
  assert.equal(ph.declaredSize, 6);
  assert.equal(ph.magic, MAGIC.SS_HSCROLL);
  assert.equal(ph.view.getInt16(8, false), 120);
});

test('UTF8_TEXT_EVENT encodes variable-length UTF-8 and splits cleanly at <=32 bytes', () => {
  const text = '你好世界🚀HelloSunshineWebClientStreamInputTest!';
  const packets = encodeUtf8TextPackets(text);
  assert.ok(packets.length >= 2);

  const decoder = new TextDecoder('utf-8', { fatal: true });
  let reconstructed = '';
  for (const pkt of packets) {
    const { declaredSize, magic } = simulateValidateInputPacket(pkt);
    assert.equal(magic, MAGIC.UTF8_TEXT);
    const len = declaredSize - 4;
    assert.ok(len >= 1 && len <= UTF8_TEXT_EVENT_MAX_COUNT);
    reconstructed += decoder.decode(pkt.subarray(8, 8 + len));
  }
  assert.equal(reconstructed, text);

  assert.throws(() => encodeUtf8TextPacket(new Uint8Array(33)), RangeError);
  assert.throws(() => encodeUtf8TextPacket(new Uint8Array(0)), RangeError);
});

test('SS_CONTROLLER_ARRIVAL_PACKET & NV_MULTI_CONTROLLER_PACKET match src/input.cpp', () => {
  const arrival = encodeControllerArrivalPacket(
    1,
    CONTROLLER_TYPE.PS,
    CONTROLLER_CAP.ANALOG_TRIGGERS | CONTROLLER_CAP.TOUCHPAD,
    0x10f7ff
  );
  const pa = simulateValidateInputPacket(arrival);
  assert.equal(arrival.byteLength, 16);
  assert.equal(pa.declaredSize, 12);
  assert.equal(pa.magic, MAGIC.SS_CONTROLLER_ARRIVAL);
  assert.equal(pa.view.getUint8(8), 1);
  assert.equal(pa.view.getUint8(9), CONTROLLER_TYPE.PS);
  assert.equal(pa.view.getUint16(10, true), CONTROLLER_CAP.ANALOG_TRIGGERS | CONTROLLER_CAP.TOUCHPAD);
  assert.equal(pa.view.getUint32(12, true), 0x10f7ff);

  const mc = encodeMultiControllerPacket({
    controllerNumber: 2,
    activeGamepadMask: 0b0101,
    buttonFlags: GAMEPAD_BUTTON.A | GAMEPAD_BUTTON.LB | GAMEPAD_BUTTON.TOUCHPAD,
    leftTrigger: 180,
    rightTrigger: 255,
    leftStickX: -16384,
    leftStickY: 32767,
    rightStickX: 1234,
    rightStickY: -5678,
  });
  const pm = simulateValidateInputPacket(mc);
  assert.equal(mc.byteLength, 34);
  assert.equal(pm.declaredSize, 30);
  assert.equal(pm.magic, MAGIC.MULTI_CONTROLLER_GEN5);
  assert.equal(pm.view.getInt16(8, true), 0x001a); // MC_HEADER_B
  assert.equal(pm.view.getInt16(10, true), 2);
  assert.equal(pm.view.getInt16(12, true), 0b0101);
  assert.equal(pm.view.getInt16(14, true), 0x0014); // MC_MID_B
  assert.equal(pm.view.getUint16(16, true), GAMEPAD_BUTTON.A | GAMEPAD_BUTTON.LB);
  assert.equal(pm.view.getUint8(18), 180);
  assert.equal(pm.view.getUint8(19), 255);
  assert.equal(pm.view.getInt16(20, true), -16384);
  assert.equal(pm.view.getInt16(22, true), 32767);
  assert.equal(pm.view.getInt16(24, true), 1234);
  assert.equal(pm.view.getInt16(26, true), -5678);
  assert.equal(pm.view.getInt16(28, true), 0x009c); // MC_TAIL_A
  assert.equal(pm.view.getUint16(30, true), GAMEPAD_BUTTON.TOUCHPAD >>> 16); // buttonFlags2
  assert.equal(pm.view.getInt16(32, true), 0x0055); // MC_TAIL_B
});

test('KeyboardEvent.code, modifier, mouse button, and Gamepad state helpers work accurately', () => {
  assert.equal(codeToWindowsVk('KeyA'), 0x41);
  assert.equal(codeToWindowsVk('Digit9'), 0x39);
  assert.equal(codeToWindowsVk('ShiftLeft'), 0xa0);
  assert.equal(codeToWindowsVk('ShiftRight'), 0xa1);
  assert.equal(codeToWindowsVk('ControlLeft'), 0xa2);
  assert.equal(codeToWindowsVk('AltLeft'), 0xa4);
  assert.equal(codeToWindowsVk('MetaLeft'), 0x5b);
  assert.equal(codeToWindowsVk('F12'), 0x7b);
  assert.equal(codeToWindowsVk('Semicolon'), 0xba);
  assert.equal(codeToWindowsVk('IntlBackslash'), 0xe2);
  assert.equal(codeToWindowsVk('UnknownKey'), 0);

  assert.equal(
    eventModifiers({ shiftKey: true, ctrlKey: false, altKey: true, metaKey: true }),
    MODIFIER.SHIFT | MODIFIER.ALT | MODIFIER.META
  );

  assert.equal(browserButtonToMoonlight(0), MOUSE_BUTTON.LEFT);
  assert.equal(browserButtonToMoonlight(1), MOUSE_BUTTON.MIDDLE);
  assert.equal(browserButtonToMoonlight(2), MOUSE_BUTTON.RIGHT);
  assert.equal(browserButtonToMoonlight(3), MOUSE_BUTTON.X1);
  assert.equal(browserButtonToMoonlight(4), MOUSE_BUTTON.X2);
  assert.equal(browserButtonToMoonlight(99), 0);

  const gpState = mapBrowserGamepadState(
    {
      buttons: Array.from({ length: 18 }, (_, i) => ({
        pressed: i === 0 || i === 9 || i === 12 || i === 17,
        value: i === 6 ? 0.5 : i === 7 ? 1.0 : 0,
      })),
      axes: [0.5, -1.0, -0.5, 1.0],
    },
    0,
    1
  );
  assert.equal(
    gpState.buttonFlags,
    GAMEPAD_BUTTON.A | GAMEPAD_BUTTON.PLAY | GAMEPAD_BUTTON.UP | GAMEPAD_BUTTON.TOUCHPAD
  );
  assert.equal(gpState.leftTrigger, 128);
  assert.equal(gpState.rightTrigger, 255);
  assert.equal(gpState.leftStickX, 16384);
  assert.equal(gpState.leftStickY, 32767); // inverted from -1.0
  assert.equal(gpState.rightStickX, -16384);
  assert.equal(gpState.rightStickY, -32768); // inverted from +1.0
});

test('SS_TOUCH_PACKET layout matches Input.h and src/input.cpp', () => {
  const pkt = encodeTouchPacket({
    eventType: TOUCH_EVENT.DOWN,
    pointerId: 42,
    x: 0.25,
    y: 0.75,
    pressure: 0.6,
    contactAreaMajor: 0.1,
    contactAreaMinor: 0.05,
    rotation: 135,
  });
  const { view, declaredSize, magic } = simulateValidateInputPacket(pkt);
  assert.equal(pkt.byteLength, 36);
  assert.equal(declaredSize, 32);
  assert.equal(magic, MAGIC.SS_TOUCH);
  assert.equal(view.getUint8(8), TOUCH_EVENT.DOWN);
  assert.equal(view.getUint8(9), 0);
  assert.equal(view.getUint16(10, true), 135);
  assert.equal(view.getUint32(12, true), 42);
  assert.ok(Math.abs(view.getFloat32(16, true) - 0.25) < 1e-6);
  assert.ok(Math.abs(view.getFloat32(20, true) - 0.75) < 1e-6);
  assert.ok(Math.abs(view.getFloat32(24, true) - 0.6) < 1e-6);
  assert.ok(Math.abs(view.getFloat32(28, true) - 0.1) < 1e-6);
  assert.ok(Math.abs(view.getFloat32(32, true) - 0.05) < 1e-6);

  const clamped = encodeTouchPacket({
    eventType: TOUCH_EVENT.CANCEL_ALL,
    x: -1,
    y: 2,
    pressure: Number.NaN,
  });
  const pc = simulateValidateInputPacket(clamped);
  assert.equal(pc.view.getUint16(10, true), LI_ROT_UNKNOWN);
  assert.equal(pc.view.getFloat32(16, true), 0);
  assert.equal(pc.view.getFloat32(20, true), 1);
  assert.equal(pc.view.getFloat32(24, true), 0);
});

test('SS_PEN_PACKET layout matches Input.h and src/input.cpp', () => {
  const pkt = encodePenPacket({
    eventType: TOUCH_EVENT.MOVE,
    toolType: PEN_TOOL_TYPE.ERASER,
    penButtons: PEN_BUTTON.PRIMARY | PEN_BUTTON.SECONDARY,
    x: 0.5,
    y: 0.4,
    pressure: 0.85,
    rotation: 270,
    tilt: 35,
    contactAreaMajor: 0.02,
    contactAreaMinor: 0.01,
  });
  const { view, declaredSize, magic } = simulateValidateInputPacket(pkt);
  assert.equal(pkt.byteLength, 36);
  assert.equal(declaredSize, 32);
  assert.equal(magic, MAGIC.SS_PEN);
  assert.equal(view.getUint8(8), TOUCH_EVENT.MOVE);
  assert.equal(view.getUint8(9), PEN_TOOL_TYPE.ERASER);
  assert.equal(view.getUint8(10), PEN_BUTTON.PRIMARY | PEN_BUTTON.SECONDARY);
  assert.equal(view.getUint8(11), 0);
  assert.ok(Math.abs(view.getFloat32(12, true) - 0.5) < 1e-6);
  assert.ok(Math.abs(view.getFloat32(16, true) - 0.4) < 1e-6);
  assert.ok(Math.abs(view.getFloat32(20, true) - 0.85) < 1e-6);
  assert.equal(view.getUint16(24, true), 270);
  assert.equal(view.getUint8(26), 35);
  assert.equal(view.getUint8(27), 0);
  assert.ok(Math.abs(view.getFloat32(28, true) - 0.02) < 1e-6);
  assert.ok(Math.abs(view.getFloat32(32, true) - 0.01) < 1e-6);

  const defaults = encodePenPacket({ eventType: TOUCH_EVENT.HOVER_LEAVE });
  const pd = simulateValidateInputPacket(defaults);
  assert.equal(pd.view.getUint16(24, true), LI_ROT_UNKNOWN);
  assert.equal(pd.view.getUint8(26), LI_TILT_UNKNOWN);
});

function createInputTestHarness(options = {}) {
  const controlPackets = [];
  const motionPackets = [];
  const handler = new StreamInputHandler({
    targetEl: {
      focus() {},
      setPointerCapture() {},
      hasPointerCapture: () => false,
      releasePointerCapture() {},
    },
    videoEl: {
      videoWidth: 1920,
      videoHeight: 1080,
      style: { objectFit: 'contain' },
      getBoundingClientRect: () => ({ left: 0, top: 0, width: 1920, height: 1080 }),
    },
    session: {
      sendControlBinary(pkt) {
        controlPackets.push(pkt);
        return true;
      },
      sendMotionBinary(pkt) {
        motionPackets.push(pkt);
        return true;
      },
    },
    options,
  });
  return { handler, controlPackets, motionPackets };
}

function withMockGamepadEnvironment(getPads, fn) {
  const prevNavDesc = Object.getOwnPropertyDescriptor(globalThis, 'navigator');
  const prevRafDesc = Object.getOwnPropertyDescriptor(globalThis, 'requestAnimationFrame');
  const prevCafDesc = Object.getOwnPropertyDescriptor(globalThis, 'cancelAnimationFrame');

  let nextRafId = 1;
  const rafQueue = new Map();
  const cancelledRafIds = [];

  Object.defineProperty(globalThis, 'navigator', {
    configurable: true,
    writable: true,
    value: { getGamepads: getPads },
  });
  Object.defineProperty(globalThis, 'requestAnimationFrame', {
    configurable: true,
    writable: true,
    value: (cb) => {
      const id = nextRafId++;
      rafQueue.set(id, cb);
      return id;
    },
  });
  Object.defineProperty(globalThis, 'cancelAnimationFrame', {
    configurable: true,
    writable: true,
    value: (id) => {
      cancelledRafIds.push(id);
      rafQueue.delete(id);
    },
  });

  const stepFrame = () => {
    const first = rafQueue.entries().next();
    assert.ok(!first.done, 'expected a scheduled requestAnimationFrame callback');
    const [id, cb] = first.value;
    rafQueue.delete(id);
    cb();
  };

  try {
    return fn({ stepFrame, rafQueue, cancelledRafIds });
  } finally {
    if (prevNavDesc) Object.defineProperty(globalThis, 'navigator', prevNavDesc);
    else delete globalThis.navigator;
    if (prevRafDesc) Object.defineProperty(globalThis, 'requestAnimationFrame', prevRafDesc);
    else delete globalThis.requestAnimationFrame;
    if (prevCafDesc) Object.defineProperty(globalThis, 'cancelAnimationFrame', prevCafDesc);
    else delete globalThis.cancelAnimationFrame;
  }
}

function makeFakeGamepad({ index = 0, id = 'Xbox Wireless Controller', connected = true } = {}) {
  return {
    index,
    id,
    connected,
    buttons: Array.from({ length: 18 }, () => ({ pressed: false, value: 0 })),
    axes: [0, 0, 0, 0],
  };
}

test('StreamInputHandler routes gamepad stick/trigger updates to motion and button/lifecycle updates to control', () => {
  const gp = makeFakeGamepad({ index: 0 });
  const { handler, controlPackets, motionPackets } = createInputTestHarness();
  handler.attached = true;

  withMockGamepadEnvironment(() => [gp], ({ stepFrame, cancelledRafIds }) => {
    handler._registerGamepad(gp);
    assert.equal(controlPackets.length, 2);
    assert.equal(motionPackets.length, 0);
    assert.equal(simulateValidateInputPacket(controlPackets[0]).magic, MAGIC.SS_CONTROLLER_ARRIVAL);
    assert.equal(simulateValidateInputPacket(controlPackets[1]).magic, MAGIC.MULTI_CONTROLLER_GEN5);
    assert.equal(handler.gamepadSlots.get(0).lastButtonFlags, null);

    // First poll: lastButtonFlags === null ensures initial report uses control channel
    stepFrame();
    assert.equal(controlPackets.length, 3);
    assert.equal(motionPackets.length, 0);
    assert.equal(simulateValidateInputPacket(controlPackets[2]).magic, MAGIC.MULTI_CONTROLLER_GEN5);
    assert.equal(handler.gamepadSlots.get(0).lastButtonFlags, 0);

    // Stick-only movement routes to motion channel
    gp.axes[0] = 0.5;
    stepFrame();
    assert.equal(controlPackets.length, 3);
    assert.equal(motionPackets.length, 1);
    const stickPkt = simulateValidateInputPacket(motionPackets[0]);
    assert.equal(stickPkt.magic, MAGIC.MULTI_CONTROLLER_GEN5);
    assert.equal(stickPkt.view.getInt16(20, true), 16384);

    // Analog trigger-only movement routes to motion channel
    gp.buttons[6] = { pressed: false, value: 0.5 };
    stepFrame();
    assert.equal(controlPackets.length, 3);
    assert.equal(motionPackets.length, 2);
    const trigPkt = simulateValidateInputPacket(motionPackets[1]);
    assert.equal(trigPkt.magic, MAGIC.MULTI_CONTROLLER_GEN5);
    assert.equal(trigPkt.view.getUint8(18), 128);

    // Button press (even alongside stick motion) routes to control channel
    gp.buttons[0] = { pressed: true, value: 1 };
    gp.axes[2] = -0.5;
    stepFrame();
    assert.equal(controlPackets.length, 4);
    assert.equal(motionPackets.length, 2);
    const btnDownPkt = simulateValidateInputPacket(controlPackets[3]);
    assert.equal(btnDownPkt.magic, MAGIC.MULTI_CONTROLLER_GEN5);
    assert.equal(btnDownPkt.view.getUint16(16, true), GAMEPAD_BUTTON.A);
    assert.equal(btnDownPkt.view.getInt16(24, true), -16384);

    // Stick movement while button stays held routes to motion channel
    gp.axes[3] = 0.25;
    stepFrame();
    assert.equal(controlPackets.length, 4);
    assert.equal(motionPackets.length, 3);
    const heldStickPkt = simulateValidateInputPacket(motionPackets[2]);
    assert.equal(heldStickPkt.magic, MAGIC.MULTI_CONTROLLER_GEN5);
    assert.equal(heldStickPkt.view.getUint16(16, true), GAMEPAD_BUTTON.A);

    // Button release routes to control channel
    gp.buttons[0] = { pressed: false, value: 0 };
    stepFrame();
    assert.equal(controlPackets.length, 5);
    assert.equal(motionPackets.length, 3);
    const btnUpPkt = simulateValidateInputPacket(controlPackets[4]);
    assert.equal(btnUpPkt.view.getUint16(16, true), 0);

    // _releaseAllGamepadInputs routes to control and resets lastButtonFlags=0 so pure stick move next goes to motion
    gp.buttons[0] = { pressed: true, value: 1 };
    stepFrame();
    assert.equal(controlPackets.length, 6);
    handler._releaseAllGamepadInputs();
    assert.equal(controlPackets.length, 7);
    const relPkt = simulateValidateInputPacket(controlPackets[6]);
    assert.equal(relPkt.magic, MAGIC.MULTI_CONTROLLER_GEN5);
    assert.equal(relPkt.view.getUint16(16, true), 0);
    assert.equal(handler.gamepadSlots.get(0).lastSig, '');
    assert.equal(handler.gamepadSlots.get(0).lastButtonFlags, 0);

    gp.buttons[0] = { pressed: false, value: 0 };
    gp.axes[0] = -0.5;
    stepFrame();
    assert.equal(controlPackets.length, 7);
    assert.equal(motionPackets.length, 4);
    assert.equal(simulateValidateInputPacket(motionPackets[3]).view.getInt16(20, true), -16384);

    // Subsequent button press after release routes to control channel
    gp.buttons[1] = { pressed: true, value: 1 };
    stepFrame();
    assert.equal(controlPackets.length, 8);
    assert.equal(simulateValidateInputPacket(controlPackets[7]).view.getUint16(16, true), GAMEPAD_BUTTON.B);

    // Disconnect routes to control channel and stops loop
    handler._handleGamepadDisconnected({ gamepad: gp });
    assert.equal(controlPackets.length, 9);
    assert.equal(simulateValidateInputPacket(controlPackets[8]).magic, MAGIC.MULTI_CONTROLLER_GEN5);
    assert.equal(handler.gamepadRafId, null);
    assert.ok(cancelledRafIds.length >= 1);
  });
});

test('StreamInputHandler routes native iOS touch MOVE to motion and DOWN/UP/CANCEL/CANCEL_ALL to control', () => {
  const { handler, controlPackets, motionPackets } = createInputTestHarness({ touchMode: 'ios' });
  const makeTouchEvent = (type, changedTouches, touches = changedTouches) => ({
    type,
    target: {},
    preventDefault() {},
    touches,
    changedTouches,
  });

  // DOWN -> control
  handler._handleTouchStart(
    makeTouchEvent('touchstart', [{ identifier: 7, clientX: 480, clientY: 270, force: 0.7, target: {} }])
  );
  assert.equal(controlPackets.length, 1);
  assert.equal(motionPackets.length, 0);
  const downPkt = simulateValidateInputPacket(controlPackets[0]);
  assert.equal(downPkt.magic, MAGIC.SS_TOUCH);
  assert.equal(downPkt.view.getUint8(8), TOUCH_EVENT.DOWN);

  // MOVE -> motion
  handler._handleTouchMove(
    makeTouchEvent('touchmove', [{ identifier: 7, clientX: 960, clientY: 540, force: 0.8, target: {} }])
  );
  assert.equal(controlPackets.length, 1);
  assert.equal(motionPackets.length, 1);
  const movePkt = simulateValidateInputPacket(motionPackets[0]);
  assert.equal(movePkt.magic, MAGIC.SS_TOUCH);
  assert.equal(movePkt.view.getUint8(8), TOUCH_EVENT.MOVE);

  // UP -> control
  handler._handleTouchEnd(
    makeTouchEvent('touchend', [{ identifier: 7, clientX: 960, clientY: 540, force: 0.5, target: {} }], [])
  );
  assert.equal(controlPackets.length, 2);
  assert.equal(motionPackets.length, 1);
  const upPkt = simulateValidateInputPacket(controlPackets[1]);
  assert.equal(upPkt.magic, MAGIC.SS_TOUCH);
  assert.equal(upPkt.view.getUint8(8), TOUCH_EVENT.UP);

  // CANCEL -> control
  handler._handleTouchStart(
    makeTouchEvent('touchstart', [{ identifier: 8, clientX: 100, clientY: 100, force: 0.5, target: {} }])
  );
  handler._handleTouchEnd(
    makeTouchEvent('touchcancel', [{ identifier: 8, clientX: 100, clientY: 100, force: 0.5, target: {} }], [])
  );
  assert.equal(controlPackets.length, 4);
  assert.equal(motionPackets.length, 1);
  assert.equal(simulateValidateInputPacket(controlPackets[2]).view.getUint8(8), TOUCH_EVENT.DOWN);
  assert.equal(simulateValidateInputPacket(controlPackets[3]).view.getUint8(8), TOUCH_EVENT.CANCEL);

  // CANCEL_ALL -> control
  handler._handleTouchStart(
    makeTouchEvent('touchstart', [{ identifier: 9, clientX: 200, clientY: 200, force: 0.5, target: {} }])
  );
  handler._cancelAllHostTouches();
  assert.equal(controlPackets.length, 6);
  assert.equal(motionPackets.length, 1);
  assert.equal(simulateValidateInputPacket(controlPackets[5]).view.getUint8(8), TOUCH_EVENT.CANCEL_ALL);
  handler.releaseAllInputs();
});

test('StreamInputHandler routes Apple Pencil MOVE/HOVER to motion and DOWN/UP/CANCEL/HOVER_LEAVE/CANCEL_ALL plus wheel scroll to control', () => {
  const { handler, controlPackets, motionPackets } = createInputTestHarness({ touchMode: 'trackpad' });
  const makePenEvent = (type, extra = {}) => ({
    type,
    pointerType: 'pen',
    pointerId: 11,
    clientX: 480,
    clientY: 270,
    buttons: 0,
    pressure: 0,
    tiltX: 15,
    tiltY: 10,
    target: {},
    preventDefault() {},
    ...extra,
  });

  // HOVER -> motion
  handler._handlePenPointerMove(makePenEvent('pointermove'));
  assert.equal(controlPackets.length, 0);
  assert.equal(motionPackets.length, 1);
  const hoverPkt = simulateValidateInputPacket(motionPackets[0]);
  assert.equal(hoverPkt.magic, MAGIC.SS_PEN);
  assert.equal(hoverPkt.view.getUint8(8), TOUCH_EVENT.HOVER);

  // HOVER_LEAVE -> control
  handler._handlePenPointerLeave(makePenEvent('pointerleave'));
  assert.equal(controlPackets.length, 1);
  assert.equal(motionPackets.length, 1);
  const hoverLeavePkt = simulateValidateInputPacket(controlPackets[0]);
  assert.equal(hoverLeavePkt.magic, MAGIC.SS_PEN);
  assert.equal(hoverLeavePkt.view.getUint8(8), TOUCH_EVENT.HOVER_LEAVE);

  // DOWN -> control
  handler._handlePenPointerDown(makePenEvent('pointerdown', { buttons: 1, pressure: 0.4 }));
  assert.equal(controlPackets.length, 2);
  assert.equal(motionPackets.length, 1);
  assert.equal(simulateValidateInputPacket(controlPackets[1]).view.getUint8(8), TOUCH_EVENT.DOWN);

  // MOVE -> motion
  handler._handlePenPointerMove(makePenEvent('pointermove', { buttons: 1, pressure: 0.75, clientX: 600, clientY: 320 }));
  assert.equal(controlPackets.length, 2);
  assert.equal(motionPackets.length, 2);
  assert.equal(simulateValidateInputPacket(motionPackets[1]).view.getUint8(8), TOUCH_EVENT.MOVE);

  // UP -> control
  handler._handlePenPointerUp(makePenEvent('pointerup'));
  assert.equal(controlPackets.length, 3);
  assert.equal(motionPackets.length, 2);
  assert.equal(simulateValidateInputPacket(controlPackets[2]).view.getUint8(8), TOUCH_EVENT.UP);

  // CANCEL -> control
  handler._handlePenPointerDown(makePenEvent('pointerdown', { buttons: 1, pressure: 0.5 }));
  handler._handlePenPointerUp(makePenEvent('pointercancel'));
  assert.equal(controlPackets.length, 5);
  assert.equal(motionPackets.length, 2);
  assert.equal(simulateValidateInputPacket(controlPackets[3]).view.getUint8(8), TOUCH_EVENT.DOWN);
  assert.equal(simulateValidateInputPacket(controlPackets[4]).view.getUint8(8), TOUCH_EVENT.CANCEL);

  // _cancelActivePen (CANCEL_ALL) -> control
  handler._handlePenPointerDown(makePenEvent('pointerdown', { buttons: 1, pressure: 0.5 }));
  handler._cancelActivePen();
  assert.equal(controlPackets.length, 7);
  assert.equal(motionPackets.length, 2);
  assert.equal(simulateValidateInputPacket(controlPackets[6]).view.getUint8(8), TOUCH_EVENT.CANCEL_ALL);

  // Wheel vertical & horizontal scroll -> control
  handler._handleWheel({
    target: {},
    deltaMode: 0,
    deltaY: 100,
    deltaX: 100,
    preventDefault() {},
  });
  assert.equal(controlPackets.length, 9);
  assert.equal(motionPackets.length, 2);
  assert.equal(simulateValidateInputPacket(controlPackets[7]).magic, MAGIC.SCROLL_GEN5);
  assert.equal(simulateValidateInputPacket(controlPackets[8]).magic, MAGIC.SS_HSCROLL);

  // Two-finger scroll -> control
  handler._handleTouchStart({
    type: 'touchstart',
    target: {},
    preventDefault() {},
    touches: [
      { identifier: 1, clientX: 200, clientY: 200, target: {} },
      { identifier: 2, clientX: 260, clientY: 200, target: {} },
    ],
    changedTouches: [],
  });
  handler._handleTouchMove({
    type: 'touchmove',
    target: {},
    preventDefault() {},
    touches: [
      { identifier: 1, clientX: 220, clientY: 240, target: {} },
      { identifier: 2, clientX: 280, clientY: 240, target: {} },
    ],
    changedTouches: [],
  });
  assert.equal(controlPackets.length, 11);
  assert.equal(motionPackets.length, 2);
  assert.equal(simulateValidateInputPacket(controlPackets[9]).magic, MAGIC.SCROLL_GEN5);
  assert.equal(simulateValidateInputPacket(controlPackets[10]).magic, MAGIC.SS_HSCROLL);
  handler.releaseAllInputs();
});
