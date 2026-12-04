import { getHostClipboardCombo } from './custom_buttons.js';

export function blobToBase64(blob) {
  return new Promise((resolve, reject) => {
    const reader = new FileReader();
    reader.onloadend = () => {
      const result = String(reader.result || '');
      const idx = result.indexOf(',');
      resolve(idx >= 0 ? result.slice(idx + 1) : result);
    };
    reader.onerror = reject;
    reader.readAsDataURL(blob);
  });
}

export function base64ToBlob(base64, mimeType = 'image/png') {
  const binary = atob(base64);
  const bytes = new Uint8Array(binary.length);
  for (let i = 0; i < binary.length; i++) {
    bytes[i] = binary.charCodeAt(i);
  }
  return new Blob([bytes], { type: mimeType });
}

export function isEditableElement(el) {
  if (!el || !el.tagName) return false;
  const tag = el.tagName.toUpperCase();
  return tag === 'INPUT' || tag === 'TEXTAREA' || tag === 'SELECT' || Boolean(el.isContentEditable);
}

export function pngSignature(base64) {
  if (!base64) return '';
  return `${base64.length}:${base64.slice(0, 32)}:${base64.slice(-32)}`;
}

export function isNativeClientPasteEvent(e, isMacClient) {
  if (!e) return false;
  if (isMacClient) {
    return Boolean(e.metaKey && !e.ctrlKey && !e.altKey && !e.shiftKey && e.code === 'KeyV');
  }
  return Boolean(
    (e.ctrlKey && !e.metaKey && !e.altKey && !e.shiftKey && e.code === 'KeyV') ||
      (e.shiftKey && !e.ctrlKey && !e.metaKey && !e.altKey && e.code === 'Insert')
  );
}

export class PlayClipboardController {
  constructor({
    isStreaming,
    isEnabled,
    isCustomButtonsEditing,
    getSession,
    getInputHandler,
    getHostPlatform,
    onToast,
    isMacClient,
    navigatorObj,
    documentObj,
    pasteFallbackDelayMs = 90,
    syncSettleDelayTextMs = 45,
    syncSettleDelayPngMs = 60,
  } = {}) {
    this._isStreaming = isStreaming || (() => false);
    this._isEnabled = isEnabled || (() => false);
    this._isCustomButtonsEditing = isCustomButtonsEditing || (() => false);
    this._getSession = getSession || (() => null);
    this._getInputHandler = getInputHandler || (() => null);
    this._getHostPlatform = getHostPlatform || (() => 'macos');
    this._onToast = onToast || (() => {});
    this._nav = navigatorObj;
    this._doc = documentObj;
    this._pasteFallbackDelayMs = pasteFallbackDelayMs;
    this._syncSettleDelayTextMs = syncSettleDelayTextMs;
    this._syncSettleDelayPngMs = syncSettleDelayPngMs;

    const nav = this._getNavigator();
    this.isMacClient =
      typeof isMacClient === 'boolean'
        ? isMacClient
        : Boolean(nav && /Mac|iPhone|iPad|iPod/i.test(nav.platform || nav.userAgent || ''));

    this.lastClipboardText = '';
    this.lastClipboardPngSig = '';
    this.pendingRemoteClipboardText = null;
    this.clipboardReadState = 'unknown';
    this.clipboardPermissionStatus = null;
    this.pasteToken = 0;
    this.pendingPaste = null;
  }

  _getNavigator() {
    if (this._nav !== undefined) return this._nav;
    return typeof navigator !== 'undefined' ? navigator : null;
  }

  _getDocument() {
    if (this._doc !== undefined) return this._doc;
    return typeof document !== 'undefined' ? document : null;
  }

  shouldGuardStageEvent(target) {
    if (!this._isStreaming() || !this._getSession()) return false;
    if (this._isCustomButtonsEditing()) return false;
    const doc = this._getDocument();
    if (isEditableElement(target) || isEditableElement(doc?.activeElement)) return false;
    return true;
  }

  initPermissionMonitor() {
    const nav = this._getNavigator();
    if (!nav?.permissions?.query) return;
    nav.permissions
      .query({ name: 'clipboard-read' })
      .then((status) => {
        this.clipboardPermissionStatus = status;
        this.clipboardReadState = status.state || 'unknown';
        status.onchange = () => {
          this.clipboardReadState = status.state || 'unknown';
        };
      })
      .catch(() => {
        this.clipboardReadState = 'unknown';
      });
  }

  cancelPendingPaste() {
    this.pasteToken++;
    if (this.pendingPaste?.fallbackTimer) {
      clearTimeout(this.pendingPaste.fallbackTimer);
    }
    this.pendingPaste = null;
  }

  resetSessionState() {
    this.cancelPendingPaste();
    this.pendingRemoteClipboardText = null;
  }

  destroy() {
    this.cancelPendingPaste();
    if (this.clipboardPermissionStatus) {
      this.clipboardPermissionStatus.onchange = null;
      this.clipboardPermissionStatus = null;
    }
  }

  async flushPendingRemoteClipboard() {
    const nav = this._getNavigator();
    if (!this.pendingRemoteClipboardText || !this._isEnabled() || !nav?.clipboard?.writeText) {
      return;
    }
    const text = this.pendingRemoteClipboardText;
    try {
      await nav.clipboard.writeText(text);
      if (this.pendingRemoteClipboardText === text) {
        this.pendingRemoteClipboardText = null;
      }
    } catch (_) {
      // Keep pendingRemoteClipboardText for next user gesture or copy event
    }
  }

  async handleIncomingText(text) {
    if (!this._isEnabled()) return;
    this.lastClipboardText = text;
    this.lastClipboardPngSig = '';
    this.pendingRemoteClipboardText = text;
    const nav = this._getNavigator();
    if (nav?.clipboard?.writeText) {
      try {
        await nav.clipboard.writeText(text);
        if (this.pendingRemoteClipboardText === text) {
          this.pendingRemoteClipboardText = null;
        }
      } catch (_) {
        // Browser may block async clipboard write when document lacks focus or gesture
      }
    }
  }

  async handleIncomingPng(base64) {
    if (!this._isEnabled()) return;
    this.lastClipboardPngSig = pngSignature(base64);
    this.lastClipboardText = '';
    this.pendingRemoteClipboardText = null;
    const nav = this._getNavigator();
    if (typeof ClipboardItem !== 'undefined' && nav?.clipboard?.write) {
      try {
        const blob = base64ToBlob(base64, 'image/png');
        await nav.clipboard.write([new ClipboardItem({ 'image/png': blob })]);
      } catch (_) {
        // Ignore permission errors
      }
    }
  }

  async readLocalPayload(includeImages = true) {
    const nav = this._getNavigator();
    if (includeImages && nav?.clipboard?.read) {
      try {
        const items = await nav.clipboard.read();
        for (const item of items) {
          if (item.types.includes('image/png')) {
            const blob = await item.getType('image/png');
            const base64 = await blobToBase64(blob);
            if (base64) return { kind: 'png', base64 };
          }
          if (item.types.includes('text/plain')) {
            const blob = await item.getType('text/plain');
            const text = await blob.text();
            if (text) return { kind: 'text', text };
          }
        }
      } catch (_) {
        // Fall through to readText
      }
    }

    if (nav?.clipboard?.readText) {
      try {
        const text = await nav.clipboard.readText();
        if (text) return { kind: 'text', text };
      } catch (_) {
        // Clipboard read denied or unavailable
      }
    }

    return null;
  }

  sendRemotePasteCombo(combo) {
    const doc = this._getDocument();
    const session = this._getSession();
    const inputHandler = this._getInputHandler();
    if (
      !this._isStreaming() ||
      !session ||
      !inputHandler ||
      (doc && !doc.hasFocus()) ||
      isEditableElement(doc?.activeElement)
    ) {
      return;
    }
    inputHandler.releaseKeyboardInputs();
    inputHandler.sendKeyCombo(combo.modifierVks, combo.keyVk, combo.modifiersMask);
  }

  async syncAndTriggerRemotePaste(payload, combo, token) {
    const doc = this._getDocument();
    const session = this._getSession();
    if (token !== this.pasteToken || !this._isStreaming() || !session || (doc && !doc.hasFocus())) {
      return;
    }

    let didSync = false;
    if (payload?.kind === 'png' && payload.base64) {
      const sig = pngSignature(payload.base64);
      if (sig !== this.lastClipboardPngSig) {
        this.lastClipboardPngSig = sig;
        this.lastClipboardText = '';
        this.pendingRemoteClipboardText = null;
        didSync = Boolean(session.sendClipboardPng(payload.base64));
      }
    } else if (payload?.kind === 'text' && payload.text) {
      if (payload.text !== this.lastClipboardText) {
        this.lastClipboardText = payload.text;
        this.lastClipboardPngSig = '';
        this.pendingRemoteClipboardText = null;
        didSync = Boolean(session.sendClipboardText(payload.text));
      }
    }

    if (didSync) {
      // Give the host clipboard worker (NSPasteboard / Win32 clipboard) a brief window to apply the inbound item
      const settleMs = payload?.kind === 'png' ? this._syncSettleDelayPngMs : this._syncSettleDelayTextMs;
      if (settleMs > 0) {
        await new Promise((resolve) => setTimeout(resolve, settleMs));
      }
    }

    if (token !== this.pasteToken || !this._isStreaming() || !this._getSession() || (doc && !doc.hasFocus())) {
      return;
    }
    this.sendRemotePasteCombo(combo);
  }

  handlePasteShortcut(e, combo) {
    const session = this._getSession();
    if (!this._isStreaming() || !session || !this._isEnabled()) {
      return false;
    }
    if (e.repeat) {
      e.preventDefault();
      e.stopPropagation();
      return true;
    }

    const nav = this._getNavigator();
    const doc = this._getDocument();
    const inputHandler = this._getInputHandler();

    // Case 1: Clipboard read already granted — sync without browser popup and send paste combo
    if (
      this.clipboardReadState === 'granted' &&
      (nav?.clipboard?.read || nav?.clipboard?.readText)
    ) {
      this.cancelPendingPaste();
      const token = ++this.pasteToken;
      inputHandler?.markReleasedForPaste();
      e.preventDefault();
      e.stopPropagation();
      this.readLocalPayload(true)
        .then((payload) => this.syncAndTriggerRemotePaste(payload, combo, token))
        .catch(() => {
          if (token === this.pasteToken) {
            this.sendRemotePasteCombo(combo);
          }
        });
      return true;
    }

    // Case 2: Windowed mode without pre-granted Clipboard API permission —
    // allow the trusted native browser 'paste' event to deliver clipboardData without prompts.
    if (!doc?.fullscreenElement && isNativeClientPasteEvent(e, this.isMacClient)) {
      this.cancelPendingPaste();
      const token = ++this.pasteToken;
      inputHandler?.markReleasedForPaste();
      const fallbackTimer = setTimeout(() => {
        if (this.pendingPaste && this.pendingPaste.token === token) {
          this.pendingPaste = null;
          this.sendRemotePasteCombo(combo);
        }
      }, this._pasteFallbackDelayMs);
      this.pendingPaste = { token, combo, fallbackTimer };
      return true;
    }

    // Case 3: Fullscreen keyboard lock (no native paste event) or non-native paste chord —
    // forward keydown normally so existing shortcut behavior is preserved.
    return false;
  }

  async syncToHost(explicit = false) {
    const session = this._getSession();
    if (!session || !this._isEnabled()) return;
    const nav = this._getNavigator();

    if (nav?.clipboard?.read && explicit) {
      try {
        const items = await nav.clipboard.read();
        for (const item of items) {
          if (item.types.includes('image/png')) {
            const blob = await item.getType('image/png');
            const base64 = await blobToBase64(blob);
            this.lastClipboardPngSig = pngSignature(base64);
            this.lastClipboardText = '';
            session.sendClipboardPng(base64);
            this._onToast('Clipboard image synced');
            return;
          }
          if (item.types.includes('text/plain')) {
            const blob = await item.getType('text/plain');
            const text = await blob.text();
            if (text) {
              this.lastClipboardText = text;
              this.lastClipboardPngSig = '';
              session.sendClipboardText(text);
              this._onToast('Clipboard text synced');
              return;
            }
          }
        }
      } catch (_) {
        // Fall through to readText
      }
    }

    if (nav?.clipboard?.readText) {
      try {
        const text = await nav.clipboard.readText();
        if (text && (explicit || text !== this.lastClipboardText)) {
          this.lastClipboardText = text;
          this.lastClipboardPngSig = '';
          session.sendClipboardText(text);
          if (explicit) this._onToast('Clipboard text synced');
        }
      } catch (_) {
        if (explicit) this._onToast('Clipboard read denied by browser');
      }
    }
  }

  onWindowPaste(e) {
    if (!this.shouldGuardStageEvent(e.target)) return;
    e.preventDefault();

    const activePending = this.pendingPaste;
    this.pendingPaste = null;
    if (activePending?.fallbackTimer) {
      clearTimeout(activePending.fallbackTimer);
    }

    const combo = activePending?.combo || getHostClipboardCombo('paste', this._getHostPlatform() || 'macos');
    const token = activePending ? activePending.token : ++this.pasteToken;

    if (!this._isEnabled()) {
      this.sendRemotePasteCombo(combo);
      return;
    }

    // Extract clipboardData synchronously before the paste event finishes
    const dt = e.clipboardData;
    let pngBlob = null;
    if (dt?.items) {
      for (const item of dt.items) {
        if (item.type === 'image/png') {
          pngBlob = item.getAsFile();
          if (pngBlob) break;
        }
      }
    }
    const text = dt ? dt.getData('text/plain') : '';

    if (pngBlob) {
      blobToBase64(pngBlob)
        .then((base64) => this.syncAndTriggerRemotePaste(base64 ? { kind: 'png', base64 } : null, combo, token))
        .catch(() => {
          if (token === this.pasteToken) {
            this.sendRemotePasteCombo(combo);
          }
        });
      return;
    }

    void this.syncAndTriggerRemotePaste(text ? { kind: 'text', text } : null, combo, token);
  }

  onWindowCopy(e) {
    if (!this.shouldGuardStageEvent(e.target)) return;
    e.preventDefault();

    if (this.pendingRemoteClipboardText && e.clipboardData?.setData) {
      try {
        e.clipboardData.setData('text/plain', this.pendingRemoteClipboardText);
        this.pendingRemoteClipboardText = null;
      } catch (_) {}
    }

    const inputHandler = this._getInputHandler();
    // If the browser intercepted Cmd/Ctrl+C or Edit -> Copy before keydown reached the stage,
    // synthesize the host platform copy shortcut (Ctrl+C on Windows/Linux, Cmd+C on macOS).
    if (inputHandler && !inputHandler.wasRecentCopyCut(160)) {
      const copyCombo = getHostClipboardCombo('copy', this._getHostPlatform() || 'macos');
      inputHandler.sendKeyCombo(copyCombo.modifierVks, copyCombo.keyVk, copyCombo.modifiersMask);
    }
  }

  onWindowCut(e) {
    if (!this.shouldGuardStageEvent(e.target)) return;
    e.preventDefault();

    const inputHandler = this._getInputHandler();
    if (inputHandler && !inputHandler.wasRecentCopyCut(160)) {
      const cutCombo = getHostClipboardCombo('cut', this._getHostPlatform() || 'macos');
      inputHandler.sendKeyCombo(cutCombo.modifierVks, cutCombo.keyVk, cutCombo.modifiersMask);
    }
  }

  onWindowPointerDown() {
    if (this._isStreaming() && this.pendingRemoteClipboardText) {
      this.flushPendingRemoteClipboard();
    }
  }

  onFocusSync() {
    if (!this._isStreaming() || !this._isEnabled()) return;
    if (this.pendingRemoteClipboardText) {
      this.flushPendingRemoteClipboard();
    } else if (this.clipboardReadState === 'granted') {
      this.syncToHost(false);
    }
  }
}
