import assert from 'node:assert/strict';
import test from 'node:test';
import {
  PlayClipboardController,
  isEditableElement,
  isNativeClientPasteEvent,
  pngBlobSignature,
  pngSignature,
} from '../../src_assets/common/assets/web/play/play_clipboard.js';
import {
  CLIPBOARD_FILE_OFFER_MIME,
  CLIPBOARD_INLINE_THRESHOLD_BYTES,
  WebRtcStreamSession,
  buildClipboardFileDownloadUrl,
  parseClipboardFileOffer,
} from '../../src_assets/common/assets/web/play/webrtc_session.js';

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

test('PlayClipboardController retries pending PNG on user gesture and coalesces compound text+PNG token', async () => {
  const prevClipboardItem = globalThis.ClipboardItem;
  class FakeClipboardItem {
    constructor(data) {
      this.data = data;
    }
  }
  globalThis.ClipboardItem = FakeClipboardItem;

  try {
    let allowWrite = false;
    const writtenItems = [];
    const ctrl = new PlayClipboardController({
      isStreaming: () => true,
      isEnabled: () => true,
      navigatorObj: {
        clipboard: {
          write: async (items) => {
            if (!allowWrite) throw new Error('Document not focused');
            writtenItems.push(items[0].data);
          },
          writeText: async () => {},
        },
      },
      compoundCoalesceMs: 30,
    });

    const pngBlob = new Blob([new Uint8Array([0x89, 0x50, 0x4e, 0x47, 1, 2, 3, 4])], { type: 'image/png' });
    const sig = await pngBlobSignature(pngBlob);
    assert.ok(sig.startsWith('blob:8:'));

    // Single PNG write fails while unfocused -> stays pending until pointerdown flush
    await ctrl.handleIncomingPngBlob(pngBlob, 0);
    assert.equal(writtenItems.length, 0);
    assert.equal(ctrl.hasPendingRemoteClipboard(), true);

    allowWrite = true;
    await ctrl.flushPendingRemoteClipboard();
    assert.equal(writtenItems.length, 1);
    assert.equal(writtenItems[0]['image/png'], pngBlob);
    assert.equal(ctrl.hasPendingRemoteClipboard(), false);

    // Compound token (text + PNG) coalesces into a single ClipboardItem write
    await ctrl.handleIncomingText('caption', 42);
    assert.equal(writtenItems.length, 1);
    await ctrl.handleIncomingPngBlob(pngBlob, 42);
    assert.equal(writtenItems.length, 2);
    assert.ok(writtenItems[1]['text/plain']);
    assert.equal(writtenItems[1]['image/png'], pngBlob);

    ctrl.destroy();
  } finally {
    globalThis.ClipboardItem = prevClipboardItem;
  }
});

test('WebRtcStreamSession offloads large clipboard payloads to HTTPS blob and parses file offers', async () => {
  const offerId = 'a'.repeat(64);
  const parsedV2 = parseClipboardFileOffer({
    version: 2,
    id: offerId,
    type: 'files',
    total_size: 120,
    expires_in: 1800,
    files: [
      { path: 'docs', size: 0, dir: true },
      { path: 'docs/report.pdf', size: 120, dir: false },
    ],
  });
  assert.ok(parsedV2);
  assert.equal(parsedV2.downloadableFiles.length, 1);
  assert.equal(parsedV2.downloadableFiles[0].index, 1);
  assert.equal(parsedV2.downloadableFiles[0].name, 'report.pdf');
  assert.equal(buildClipboardFileDownloadUrl(offerId, 1, false), `/api/webrtc/clipboard/file-transfer/${offerId}/1`);
  assert.equal(buildClipboardFileDownloadUrl(offerId, 0, true), `/api/webrtc/clipboard/file-transfer/${offerId}`);
  assert.equal(parseClipboardFileOffer({ id: 'bad-id', files: [] }), null);

  const prevFetch = globalThis.fetch;
  const sentControl = [];
  const fetchCalls = [];
  const receivedOffers = [];
  const receivedTexts = [];
  const receivedPngBlobs = [];

  globalThis.fetch = async (url, opts) => {
    fetchCalls.push({ url, method: opts?.method || 'GET', headers: opts?.headers });
    if (url === '/api/webrtc/clipboard/blob' && opts?.method === 'POST') {
      const size = opts.body?.byteLength ?? opts.body?.size ?? 0;
      return {
        ok: true,
        status: 200,
        async json() {
          return { id: 'blob-123', size, expires_in: 60 };
        },
      };
    }
    if (url === '/api/webrtc/clipboard/blob/ref-offer') {
      return {
        ok: true,
        status: 200,
        async json() {
          return {
            version: 2,
            id: offerId,
            type: 'files',
            files: [{ path: 'big.zip', size: 4096, dir: false }],
          };
        },
      };
    }
    if (url === '/api/webrtc/clipboard/blob/ref-text') {
      return {
        ok: true,
        status: 200,
        async text() {
          return 'large-remote-text';
        },
      };
    }
    if (url === '/api/webrtc/clipboard/blob/ref-png') {
      return {
        ok: true,
        status: 200,
        async blob() {
          return new Blob([new Uint8Array([0x89, 0x50, 0x4e, 0x47])], { type: 'image/png' });
        },
      };
    }
    throw new Error(`Unexpected fetch ${url}`);
  };

  try {
    const session = new WebRtcStreamSession({
      onClipboardText: (text, token) => receivedTexts.push({ text, token }),
      onClipboardPngBlob: (blob, token) => receivedPngBlobs.push({ size: blob.size, token }),
      onClipboardFileOffer: (offer) => receivedOffers.push(offer),
    });
    session.closed = false;
    session.clipboardBlobSupported = true;
    session.controlChannel = {
      readyState: 'open',
      bufferedAmount: 0,
      send(raw) {
        sentControl.push(JSON.parse(raw));
      },
    };

    const bigText = 'x'.repeat(CLIPBOARD_INLINE_THRESHOLD_BYTES + 128);
    const okText = await session.sendClipboardText(bigText);
    assert.equal(okText, true);
    assert.equal(sentControl.length, 1);
    assert.equal(sentControl[0].type, 'clipboard_ref');
    assert.equal(sentControl[0].id, 'blob-123');
    assert.equal(sentControl[0].mime, 'text/plain;charset=utf-8');

    const bigPng = new Blob([new Uint8Array(CLIPBOARD_INLINE_THRESHOLD_BYTES + 64)], { type: 'image/png' });
    const okPng = await session.sendClipboardPngBlob(bigPng);
    assert.equal(okPng, true);
    assert.equal(sentControl.length, 2);
    assert.equal(sentControl[1].type, 'clipboard_ref');
    assert.equal(sentControl[1].mime, 'image/png');

    session._handleControlMessage(
      JSON.stringify({ type: 'clipboard_ref', id: 'ref-text', mime: 'text/plain;charset=utf-8', size: 17, token: 9 })
    );
    session._handleControlMessage(
      JSON.stringify({ type: 'clipboard_ref', id: 'ref-png', mime: 'image/png', size: 4, token: 9 })
    );
    session._handleControlMessage(
      JSON.stringify({ type: 'clipboard_ref', id: 'ref-offer', mime: CLIPBOARD_FILE_OFFER_MIME, size: 120 })
    );
    await new Promise((r) => setTimeout(r, 20));

    assert.deepEqual(receivedTexts, [{ text: 'large-remote-text', token: 9 }]);
    assert.deepEqual(receivedPngBlobs, [{ size: 4, token: 9 }]);
    assert.equal(receivedOffers.length, 1);
    assert.equal(receivedOffers[0].id, offerId);
    assert.equal(fetchCalls.length, 5);
  } finally {
    globalThis.fetch = prevFetch;
  }
});
