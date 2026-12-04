import assert from 'node:assert/strict';
import test from 'node:test';
import {
  PlayClipboardController,
  isEditableElement,
  isNativeClientPasteEvent,
  pngSignature,
} from '../../src_assets/common/assets/web/play/play_clipboard.js';

test('pure clipboard helpers detect editable elements, native paste chords, and PNG signatures', () => {
  assert.equal(isEditableElement({ tagName: 'INPUT' }), true);
  assert.equal(isEditableElement({ tagName: 'textarea' }), true);
  assert.equal(isEditableElement({ tagName: 'DIV', isContentEditable: true }), true);
  assert.equal(isEditableElement({ tagName: 'DIV', isContentEditable: false }), false);
  assert.equal(isEditableElement(null), false);

  assert.equal(isNativeClientPasteEvent({ metaKey: true, code: 'KeyV' }, true), true);
  assert.equal(isNativeClientPasteEvent({ ctrlKey: true, code: 'KeyV' }, true), false);
  assert.equal(isNativeClientPasteEvent({ ctrlKey: true, code: 'KeyV' }, false), true);
  assert.equal(isNativeClientPasteEvent({ shiftKey: true, code: 'Insert' }, false), true);

  const b64 = 'A'.repeat(40) + 'B'.repeat(40);
  assert.equal(pngSignature(''), '');
  assert.equal(pngSignature(b64), `80:${'A'.repeat(32)}:${'B'.repeat(32)}`);
});

test('PlayClipboardController syncs local clipboard on granted paste shortcut and avoids duplicate sends', async () => {
  const sentTexts = [];
  const sentCombos = [];
  let releasedForPaste = 0;
  let releasedKeyboard = 0;

  const ctrl = new PlayClipboardController({
    isStreaming: () => true,
    isEnabled: () => true,
    isCustomButtonsEditing: () => false,
    getSession: () => ({
      sendClipboardText(text) {
        sentTexts.push(text);
        return true;
      },
      sendClipboardPng() {
        return true;
      },
    }),
    getInputHandler: () => ({
      markReleasedForPaste() {
        releasedForPaste += 1;
      },
      releaseKeyboardInputs() {
        releasedKeyboard += 1;
      },
      sendKeyCombo(modVks, keyVk, mask) {
        sentCombos.push({ modVks, keyVk, mask });
      },
    }),
    isMacClient: true,
    navigatorObj: {
      clipboard: {
        readText: async () => 'hello world',
      },
    },
    documentObj: {
      fullscreenElement: null,
      activeElement: { tagName: 'DIV' },
      hasFocus: () => true,
    },
    syncSettleDelayTextMs: 0,
  });

  ctrl.clipboardReadState = 'granted';
  let prevented = 0;
  let stopped = 0;
  const combo = { modifierVks: [0x5b], keyVk: 0x56, modifiersMask: 0x08 };

  const handled = ctrl.handlePasteShortcut(
    {
      repeat: false,
      metaKey: true,
      code: 'KeyV',
      preventDefault: () => {
        prevented += 1;
      },
      stopPropagation: () => {
        stopped += 1;
      },
    },
    combo
  );
  assert.equal(handled, true);
  assert.equal(prevented, 1);
  assert.equal(stopped, 1);
  assert.equal(releasedForPaste, 1);

  await new Promise((r) => setTimeout(r, 10));
  assert.deepEqual(sentTexts, ['hello world']);
  assert.equal(releasedKeyboard, 1);
  assert.equal(sentCombos.length, 1);

  // Second paste with identical clipboard text skips redundant sendClipboardText but still triggers paste combo
  ctrl.handlePasteShortcut(
    { repeat: false, metaKey: true, code: 'KeyV', preventDefault() {}, stopPropagation() {} },
    combo
  );
  await new Promise((r) => setTimeout(r, 10));
  assert.deepEqual(sentTexts, ['hello world']);
  assert.equal(sentCombos.length, 2);

  ctrl.destroy();
});

test('PlayClipboardController handles windowed native paste, copy/cut fallback synthesis, and incoming text flush', async () => {
  const sentTexts = [];
  const sentCombos = [];
  const writtenLocal = [];
  let recentCopyCut = false;

  const ctrl = new PlayClipboardController({
    isStreaming: () => true,
    isEnabled: () => true,
    isCustomButtonsEditing: () => false,
    getHostPlatform: () => 'windows',
    getSession: () => ({
      sendClipboardText(text) {
        sentTexts.push(text);
        return true;
      },
    }),
    getInputHandler: () => ({
      markReleasedForPaste() {},
      releaseKeyboardInputs() {},
      wasRecentCopyCut: () => recentCopyCut,
      sendKeyCombo(modVks, keyVk, mask) {
        sentCombos.push({ modVks, keyVk, mask });
      },
    }),
    isMacClient: false,
    navigatorObj: {
      clipboard: {
        writeText: async (text) => {
          writtenLocal.push(text);
        },
      },
    },
    documentObj: {
      fullscreenElement: null,
      activeElement: { tagName: 'DIV' },
      hasFocus: () => true,
    },
    pasteFallbackDelayMs: 30,
    syncSettleDelayTextMs: 0,
  });

  const combo = { modifierVks: [0xa2], keyVk: 0x56, modifiersMask: 0x02 };
  const armed = ctrl.handlePasteShortcut({ repeat: false, ctrlKey: true, code: 'KeyV' }, combo);
  assert.equal(armed, true);
  assert.ok(ctrl.pendingPaste);

  // Native paste event delivers text immediately and clears pending fallback
  let pastePrevented = false;
  ctrl.onWindowPaste({
    target: { tagName: 'DIV' },
    preventDefault: () => {
      pastePrevented = true;
    },
    clipboardData: {
      items: [],
      getData: (type) => (type === 'text/plain' ? 'from-native-paste' : ''),
    },
  });
  assert.equal(pastePrevented, true);
  assert.equal(ctrl.pendingPaste, null);

  await new Promise((r) => setTimeout(r, 10));
  assert.deepEqual(sentTexts, ['from-native-paste']);
  assert.equal(sentCombos.length, 1);

  // Incoming remote text writes to local clipboard
  await ctrl.handleIncomingText('remote-copied');
  assert.deepEqual(writtenLocal, ['remote-copied']);
  assert.equal(ctrl.pendingRemoteClipboardText, null);

  // Browser-intercepted copy synthesizes Windows Ctrl+C when not recently sent
  ctrl.pendingRemoteClipboardText = 'deferred-copy';
  const copiedData = {};
  ctrl.onWindowCopy({
    target: { tagName: 'DIV' },
    preventDefault() {},
    clipboardData: {
      setData: (k, v) => {
        copiedData[k] = v;
      },
    },
  });
  assert.equal(copiedData['text/plain'], 'deferred-copy');
  assert.equal(ctrl.pendingRemoteClipboardText, null);
  assert.equal(sentCombos.length, 2);
  assert.equal(sentCombos[1].keyVk, 0x43); // 'C'

  // Recent copy/cut skips duplicate synthesis
  recentCopyCut = true;
  ctrl.onWindowCut({
    target: { tagName: 'DIV' },
    preventDefault() {},
  });
  assert.equal(sentCombos.length, 2);

  ctrl.destroy();
});
