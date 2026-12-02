<template>
  <div class="play-root">
    <!-- Pre-connect configuration view -->
    <template v-if="!isStreaming">
      <Navbar />
      <div class="container py-4 play-setup-container">
        <div class="card play-setup-card mx-auto">
          <div class="card-header d-flex align-items-center justify-content-between py-3 px-4">
            <div class="d-flex align-items-center gap-2">
              <MonitorPlay :size="22" class="icon" />
              <h2 class="h5 mb-0">{{ $t('play.title') }}</h2>
            </div>
            <button
              type="button"
              class="btn btn-sm btn-outline-secondary"
              :disabled="loadingConfig"
              @click="loadConfig"
              :title="$t('play.refresh_config')"
            >
              <RefreshCw :size="15" :class="{ 'spin-icon': loadingConfig }" />
            </button>
          </div>

          <div class="card-body">
            <div v-if="errorMsg" class="alert alert-danger d-flex align-items-center justify-content-between" role="alert">
              <span>{{ errorMsg }}</span>
              <button type="button" class="btn-close" aria-label="Close" @click="errorMsg = ''"></button>
            </div>
            <div v-if="warningMsg" class="alert alert-warning d-flex align-items-center justify-content-between" role="alert">
              <span>{{ warningMsg }}</span>
              <button type="button" class="btn-close" aria-label="Close" @click="warningMsg = ''"></button>
            </div>

            <form @submit.prevent="startStream">
              <!-- Application selector -->
              <div class="mb-3">
                <label for="play-app" class="form-label">{{ $t('play.app') }}</label>
                <select
                  id="play-app"
                  class="form-select"
                  v-model.number="form.appid"
                  :disabled="loadingConfig || connecting || apps.length === 0"
                  required
                >
                  <option v-if="apps.length === 0" :value="0" disabled>
                    {{ loadingConfig ? $t('play.loading_apps') : $t('play.no_apps') }}
                  </option>
                  <option v-for="app in apps" :key="app.index" :value="app.index">
                    {{ app.name }}
                  </option>
                </select>
              </div>

              <div class="row g-3 mb-3">
                <!-- Resolution -->
                <div class="col-md-6">
                  <label for="play-resolution" class="form-label">{{ $t('play.resolution') }}</label>
                  <select id="play-resolution" class="form-select" v-model="form.resolution" :disabled="connecting">
                    <option value="window">
                      {{ $t('play.match_window') }} ({{ windowResolution.width }}×{{ windowResolution.height }})
                    </option>
                    <option value="1920x1080">1920×1080 (1080p)</option>
                    <option value="2560x1440">2560×1440 (1440p)</option>
                    <option value="3840x2160">3840×2160 (4K)</option>
                  </select>
                </div>

                <!-- FPS -->
                <div class="col-md-3">
                  <label for="play-fps" class="form-label">{{ $t('play.fps') }}</label>
                  <select id="play-fps" class="form-select" v-model.number="form.fps" :disabled="connecting">
                    <option :value="30">30 FPS</option>
                    <option :value="60">60 FPS</option>
                    <option :value="120">120 FPS</option>
                  </select>
                </div>

                <!-- HiDPI Scale -->
                <div class="col-md-3">
                  <label for="play-scale" class="form-label">{{ $t('play.scale') }}</label>
                  <select id="play-scale" class="form-select" v-model.number="form.scale" :disabled="connecting">
                    <option :value="1.0">1.0×</option>
                    <option :value="1.25">1.25×</option>
                    <option :value="1.33">1.33×</option>
                    <option :value="1.5">1.5×</option>
                    <option :value="2.0">2.0×</option>
                  </select>
                </div>
              </div>

              <div class="row g-3 mb-3 align-items-end">
                <!-- Bitrate -->
                <div class="col-md-8">
                  <div class="d-flex justify-content-between align-items-center">
                    <label for="play-bitrate" class="form-label mb-1">{{ $t('play.bitrate') }}</label>
                    <span class="badge text-bg-secondary">{{ form.bitrateMbps }} Mbps</span>
                  </div>
                  <input
                    id="play-bitrate"
                    type="range"
                    class="form-range"
                    min="5"
                    max="80"
                    step="1"
                    v-model.number="form.bitrateMbps"
                    :disabled="connecting"
                  />
                  <div class="d-flex justify-content-between small text-muted">
                    <span>5 Mbps</span>
                    <span>40 Mbps</span>
                    <span>80 Mbps</span>
                  </div>
                </div>

                <!-- Codec -->
                <div class="col-md-4">
                  <label for="play-codec" class="form-label">{{ $t('play.codec') }}</label>
                  <select id="play-codec" class="form-select" v-model="form.codec" :disabled="connecting">
                    <option value="auto">{{ $t('play.codec_auto') }}</option>
                    <option value="hevc" :disabled="!availableCodecs.includes('hevc')">HEVC (H.265)</option>
                    <option value="h264" :disabled="!availableCodecs.includes('h264')">H.264</option>
                  </select>
                </div>
              </div>

              <!-- Toggles -->
              <div class="d-flex flex-wrap gap-4 mb-4 pt-1">
                <div class="form-check form-switch">
                  <input
                    id="play-mic"
                    class="form-check-input"
                    type="checkbox"
                    v-model="form.enableMic"
                    :disabled="connecting || !serverConfig.micEnabled"
                  />
                  <label class="form-check-label" for="play-mic">
                    {{ $t('play.enable_mic') }}
                  </label>
                </div>

                <div class="form-check form-switch">
                  <input
                    id="play-clipboard"
                    class="form-check-input"
                    type="checkbox"
                    v-model="form.enableClipboard"
                    :disabled="connecting || !serverConfig.clipboardEnabled"
                  />
                  <label class="form-check-label" for="play-clipboard">
                    {{ $t('play.enable_clipboard') }}
                  </label>
                </div>
              </div>

              <div class="d-grid">
                <button
                  type="submit"
                  class="btn btn-primary btn-lg d-flex align-items-center justify-content-center gap-2"
                  :disabled="connecting || loadingConfig || apps.length === 0"
                >
                  <span v-if="connecting" class="spinner-border spinner-border-sm" role="status" aria-hidden="true"></span>
                  <Play v-else :size="18" />
                  <span>{{ connecting ? $t('play.connecting') : $t('play.connect') }}</span>
                </button>
              </div>
            </form>
          </div>
        </div>
      </div>
    </template>

    <!-- Full-viewport streaming stage -->
    <div
      v-show="isStreaming"
      ref="stageRef"
      class="play-stage"
      tabindex="0"
    >
      <video
        ref="videoRef"
        class="play-video"
        autoplay
        playsinline
      ></video>

      <!-- Collapsible minimal top HUD pill -->
      <div ref="hudRef" class="play-hud-wrapper">
        <div v-if="hudCollapsed" class="play-hud-pill play-hud-pill-compact">
          <span class="play-status-dot" :class="connectionDotClass"></span>
          <span class="play-hud-stat-mini">{{ Math.round(stats.fps) }} fps</span>
          <span class="play-hud-stat-mini">{{ stats.rttMs.toFixed(0) }} ms</span>
          <button
            type="button"
            class="play-hud-btn"
            @click="hudCollapsed = false"
            :title="$t('play.expand_hud')"
          >
            <ChevronDown :size="15" />
          </button>
        </div>

        <div v-else class="play-hud-pill">
          <span class="play-status-dot" :class="connectionDotClass" :title="connectionState"></span>

          <div class="play-hud-stats" :title="negotiatedSummary">
            <span><strong>{{ Math.round(stats.fps) }}</strong> fps</span>
            <span><strong>{{ stats.rttMs.toFixed(1) }}</strong> ms</span>
            <span>dec <strong>{{ stats.decodeMs.toFixed(1) }}</strong> ms</span>
            <span>loss <strong>{{ stats.lossPct.toFixed(1) }}</strong>%</span>
          </div>

          <span class="play-hud-sep"></span>

          <button
            type="button"
            class="play-hud-btn"
            :class="{ active: isFullscreen }"
            @click="toggleFullscreen"
            :title="$t('play.fullscreen')"
          >
            <Minimize2 v-if="isFullscreen" :size="15" />
            <Maximize2 v-else :size="15" />
          </button>

          <button
            type="button"
            class="play-hud-btn"
            :class="{ active: isPointerLocked }"
            @click="togglePointerLock"
            :title="$t('play.pointer_lock')"
          >
            <MousePointer2 :size="15" />
          </button>

          <button
            v-if="form.enableClipboard"
            type="button"
            class="play-hud-btn"
            @click="syncClipboardToHost(true)"
            :title="$t('play.sync_clipboard')"
          >
            <ClipboardCopy :size="15" />
          </button>

          <button
            type="button"
            class="play-hud-btn"
            @click="requestIdr"
            :title="$t('play.request_idr')"
          >
            <RefreshCw :size="14" />
          </button>

          <button
            type="button"
            class="play-hud-btn"
            @click="hudCollapsed = true"
            :title="$t('play.collapse_hud')"
          >
            <ChevronUp :size="15" />
          </button>

          <button
            type="button"
            class="play-hud-btn play-hud-btn-danger"
            @click="disconnectStream"
            :title="$t('play.disconnect')"
          >
            <PhoneOff :size="15" />
          </button>
        </div>

        <div v-if="hudToast" class="play-hud-toast">{{ hudToast }}</div>
      </div>
    </div>
  </div>
</template>

<script setup>
import { computed, nextTick, onBeforeUnmount, onMounted, reactive, ref, watch } from 'vue';
import {
  ChevronDown,
  ChevronUp,
  ClipboardCopy,
  Maximize2,
  Minimize2,
  MonitorPlay,
  MousePointer2,
  PhoneOff,
  Play,
  RefreshCw,
} from 'lucide-vue-next';
import Navbar from '../Navbar.vue';
import { fetchWebRtcConfig, WebRtcStreamSession } from './webrtc_session.js';
import { StreamInputHandler } from './input_handler.js';

const STORAGE_KEY = 'lumen.play.settings.v1';

const serverConfig = reactive({
  apps: [],
  codecs: ['hevc', 'h264'],
  micEnabled: false,
  clipboardEnabled: false,
  defaultPacketsize: 1200,
});

const form = reactive({
  appid: 0,
  resolution: 'window',
  fps: 60,
  bitrateMbps: 20,
  scale: 1.0,
  codec: 'auto',
  enableMic: false,
  enableClipboard: true,
});

const loadingConfig = ref(true);
const connecting = ref(false);
const isStreaming = ref(false);
const connectionState = ref('new');
const errorMsg = ref('');
const warningMsg = ref('');
const hudCollapsed = ref(false);
const hudToast = ref('');
const isFullscreen = ref(false);
const isPointerLocked = ref(false);
const negotiated = ref(null);

const windowSize = reactive({
  width: typeof window !== 'undefined' ? window.innerWidth : 1920,
  height: typeof window !== 'undefined' ? window.innerHeight : 1080,
});

const stats = reactive({
  fps: 0,
  rttMs: 0,
  decodeMs: 0,
  lossPct: 0,
  jitterMs: 0,
});

const stageRef = ref(null);
const videoRef = ref(null);
const hudRef = ref(null);

let session = null;
let inputHandler = null;
let toastTimer = null;
let lastClipboardText = '';

const apps = computed(() => serverConfig.apps || []);
const availableCodecs = computed(() => serverConfig.codecs || ['h264']);

const windowResolution = computed(() => {
  const scale = Number(form.scale) || 1.0;
  const w = Math.max(640, Math.round(windowSize.width * scale)) & ~1;
  const h = Math.max(360, Math.round(windowSize.height * scale)) & ~1;
  return { width: w, height: h };
});

const negotiatedSummary = computed(() => {
  if (!negotiated.value) return '';
  const n = negotiated.value;
  return `${(n.codec || '').toUpperCase()} ${n.width}×${n.height} @ ${n.fps}fps (${n.scale}×)`;
});

const connectionDotClass = computed(() => {
  if (connectionState.value === 'connected') return 'dot-ok';
  if (connectionState.value === 'failed' || connectionState.value === 'disconnected') return 'dot-err';
  return 'dot-warn';
});

function showHudToast(text) {
  hudToast.value = text;
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => {
    hudToast.value = '';
  }, 2200);
}

function loadSavedSettings() {
  try {
    const raw = localStorage.getItem(STORAGE_KEY);
    if (!raw) return;
    const saved = JSON.parse(raw);
    if (typeof saved.resolution === 'string') form.resolution = saved.resolution;
    if ([30, 60, 120].includes(saved.fps)) form.fps = saved.fps;
    if (typeof saved.bitrateMbps === 'number' && saved.bitrateMbps >= 5 && saved.bitrateMbps <= 80) {
      form.bitrateMbps = saved.bitrateMbps;
    }
    if ([1, 1.25, 1.33, 1.5, 2].includes(saved.scale)) form.scale = saved.scale;
    if (['auto', 'hevc', 'h264'].includes(saved.codec)) form.codec = saved.codec;
    if (typeof saved.enableMic === 'boolean') form.enableMic = saved.enableMic;
    if (typeof saved.enableClipboard === 'boolean') form.enableClipboard = saved.enableClipboard;
    if (typeof saved.appid === 'number') form.appid = saved.appid;
  } catch (_) {
    // Ignore corrupt localStorage entries
  }
}

function saveSettings() {
  try {
    localStorage.setItem(
      STORAGE_KEY,
      JSON.stringify({
        appid: form.appid,
        resolution: form.resolution,
        fps: form.fps,
        bitrateMbps: form.bitrateMbps,
        scale: form.scale,
        codec: form.codec,
        enableMic: form.enableMic,
        enableClipboard: form.enableClipboard,
      })
    );
  } catch (_) {}
}

watch(form, saveSettings, { deep: true });

function resolveDimensions() {
  if (form.resolution === 'window') {
    return windowResolution.value;
  }
  const [w, h] = form.resolution.split('x').map((n) => parseInt(n, 10));
  return { width: w || 1920, height: h || 1080 };
}

async function loadConfig() {
  loadingConfig.value = true;
  errorMsg.value = '';
  try {
    const cfg = await fetchWebRtcConfig();
    serverConfig.apps = Array.isArray(cfg.apps) ? cfg.apps : [];
    serverConfig.codecs = Array.isArray(cfg.codecs) && cfg.codecs.length > 0 ? cfg.codecs : ['h264'];
    serverConfig.micEnabled = Boolean(cfg.micEnabled);
    serverConfig.clipboardEnabled = Boolean(cfg.clipboardEnabled);
    serverConfig.defaultPacketsize = Number(cfg.defaultPacketsize) || 1200;

    if (!serverConfig.micEnabled) form.enableMic = false;
    if (!serverConfig.clipboardEnabled) form.enableClipboard = false;
    if (form.codec !== 'auto' && !serverConfig.codecs.includes(form.codec)) {
      form.codec = 'auto';
    }

    if (serverConfig.apps.length > 0) {
      const exists = serverConfig.apps.some((a) => a.index === form.appid);
      if (!exists) {
        form.appid = serverConfig.apps[0].index;
      }
    }
  } catch (err) {
    errorMsg.value = err?.message || 'Failed to load WebRTC configuration';
  } finally {
    loadingConfig.value = false;
  }
}

function isHudElement(el) {
  return Boolean(hudRef.value && el instanceof Node && hudRef.value.contains(el));
}

function blobToBase64(blob) {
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

function base64ToBlob(base64, mimeType = 'image/png') {
  const binary = atob(base64);
  const bytes = new Uint8Array(binary.length);
  for (let i = 0; i < binary.length; i++) {
    bytes[i] = binary.charCodeAt(i);
  }
  return new Blob([bytes], { type: mimeType });
}

async function handleIncomingClipboardText(text) {
  if (!form.enableClipboard) return;
  lastClipboardText = text;
  if (navigator.clipboard?.writeText) {
    try {
      await navigator.clipboard.writeText(text);
    } catch (_) {
      // Browser may block async clipboard write when document lacks focus
    }
  }
}

async function handleIncomingClipboardPng(base64) {
  if (!form.enableClipboard) return;
  if (typeof ClipboardItem !== 'undefined' && navigator.clipboard?.write) {
    try {
      const blob = base64ToBlob(base64, 'image/png');
      await navigator.clipboard.write([new ClipboardItem({ 'image/png': blob })]);
    } catch (_) {
      // Ignore permission errors
    }
  }
}

async function syncClipboardToHost(explicit = false) {
  if (!session || !form.enableClipboard) return;

  if (navigator.clipboard?.read && explicit) {
    try {
      const items = await navigator.clipboard.read();
      for (const item of items) {
        if (item.types.includes('image/png')) {
          const blob = await item.getType('image/png');
          const base64 = await blobToBase64(blob);
          session.sendClipboardPng(base64);
          showHudToast('Clipboard image synced');
          return;
        }
        if (item.types.includes('text/plain')) {
          const blob = await item.getType('text/plain');
          const text = await blob.text();
          if (text) {
            lastClipboardText = text;
            session.sendClipboardText(text);
            showHudToast('Clipboard text synced');
            return;
          }
        }
      }
    } catch (_) {
      // Fall through to readText
    }
  }

  if (navigator.clipboard?.readText) {
    try {
      const text = await navigator.clipboard.readText();
      if (text && (explicit || text !== lastClipboardText)) {
        lastClipboardText = text;
        session.sendClipboardText(text);
        if (explicit) showHudToast('Clipboard text synced');
      }
    } catch (_) {
      if (explicit) showHudToast('Clipboard read denied by browser');
    }
  }
}

async function onWindowPaste(e) {
  if (!isStreaming.value || !session || !form.enableClipboard) return;
  const dt = e.clipboardData;
  if (!dt) return;

  if (dt.items) {
    for (const item of dt.items) {
      if (item.type === 'image/png') {
        const blob = item.getAsFile();
        if (blob) {
          const base64 = await blobToBase64(blob);
          session.sendClipboardPng(base64);
          return;
        }
      }
    }
  }

  const text = dt.getData('text/plain');
  if (text) {
    lastClipboardText = text;
    session.sendClipboardText(text);
  }
}

function onWindowFocus() {
  if (isStreaming.value && form.enableClipboard) {
    syncClipboardToHost(false);
  }
}

async function startStream() {
  if (connecting.value || isStreaming.value) return;
  errorMsg.value = '';
  warningMsg.value = '';
  connecting.value = true;
  connectionState.value = 'connecting';

  const { width, height } = resolveDimensions();

  // Unlock video audio directly on user gesture
  if (videoRef.value) {
    videoRef.value.muted = false;
  }

  const newSession = new WebRtcStreamSession({
    onStateChange: (state) => {
      connectionState.value = state;
    },
    onStats: (s) => {
      stats.fps = s.fps;
      stats.rttMs = s.rttMs;
      stats.decodeMs = s.decodeMs;
      stats.lossPct = s.lossPct;
      stats.jitterMs = s.jitterMs;
    },
    onClipboardText: handleIncomingClipboardText,
    onClipboardPng: handleIncomingClipboardPng,
    onWarning: (msg) => {
      warningMsg.value = msg;
    },
    onError: (msg) => {
      if (isStreaming.value) {
        showHudToast(msg);
      } else {
        errorMsg.value = msg;
      }
    },
  });
  session = newSession;

  try {
    const result = await newSession.connect(
      {
        width,
        height,
        fps: form.fps,
        bitrateKbps: form.bitrateMbps * 1000,
        scale: form.scale,
        codec: form.codec,
        appid: form.appid,
        enableMic: form.enableMic && serverConfig.micEnabled,
        enableClipboard: form.enableClipboard && serverConfig.clipboardEnabled,
      },
      videoRef.value
    );

    if (!result) return;
    negotiated.value = result.negotiated;
    isStreaming.value = true;
    hudCollapsed.value = false;

    await nextTick();
    stageRef.value?.focus();

    inputHandler = new StreamInputHandler({
      targetEl: stageRef.value,
      videoEl: videoRef.value,
      session: newSession,
      isHudElement,
      onPointerLockChange: (locked) => {
        isPointerLocked.value = locked;
      },
    });
    inputHandler.attach();
  } catch (err) {
    errorMsg.value = err?.message || 'Failed to establish WebRTC session';
    await cleanupLocalSession({ notifyServer: false });
  } finally {
    connecting.value = false;
  }
}

async function cleanupLocalSession({ beacon = false, notifyServer = true } = {}) {
  if (inputHandler) {
    inputHandler.detach();
    inputHandler = null;
  }
  if (session) {
    const active = session;
    session = null;
    await active.disconnect({ beacon, notifyServer });
  }
  if (document.fullscreenElement) {
    try {
      await document.exitFullscreen();
    } catch (_) {}
  }
  if (navigator.keyboard?.unlock) {
    try {
      navigator.keyboard.unlock();
    } catch (_) {}
  }
  isStreaming.value = false;
  isPointerLocked.value = false;
  isFullscreen.value = false;
  negotiated.value = null;
  connectionState.value = 'new';
}

async function disconnectStream() {
  await cleanupLocalSession({ beacon: false, notifyServer: true });
}

async function toggleFullscreen() {
  if (!stageRef.value) return;
  try {
    if (!document.fullscreenElement) {
      await stageRef.value.requestFullscreen();
      if (navigator.keyboard?.lock) {
        navigator.keyboard.lock().catch(() => {});
      }
    } else {
      await document.exitFullscreen();
      if (navigator.keyboard?.unlock) {
        navigator.keyboard.unlock();
      }
    }
  } catch (err) {
    showHudToast('Fullscreen unavailable');
  }
}

async function togglePointerLock() {
  if (!stageRef.value) return;
  if (document.pointerLockElement === stageRef.value) {
    document.exitPointerLock();
    return;
  }
  try {
    const maybePromise = stageRef.value.requestPointerLock({ unadjustedMovement: true });
    if (maybePromise && typeof maybePromise.catch === 'function') {
      await maybePromise.catch(() => stageRef.value.requestPointerLock());
    }
  } catch (_) {
    try {
      stageRef.value.requestPointerLock();
    } catch (__) {
      showHudToast('Pointer lock unavailable');
    }
  }
}

function requestIdr() {
  if (session?.requestIdr()) {
    showHudToast('Keyframe requested');
  }
}

function onFullscreenChange() {
  isFullscreen.value = Boolean(document.fullscreenElement);
  if (!isFullscreen.value && navigator.keyboard?.unlock) {
    try {
      navigator.keyboard.unlock();
    } catch (_) {}
  }
}

function onResize() {
  windowSize.width = window.innerWidth;
  windowSize.height = window.innerHeight;
}

function onPageUnload() {
  if (session) {
    inputHandler?.detach();
    inputHandler = null;
    session.disconnect({ beacon: true, notifyServer: true });
    session = null;
  }
}

onMounted(() => {
  loadSavedSettings();
  loadConfig();
  window.addEventListener('resize', onResize);
  window.addEventListener('beforeunload', onPageUnload);
  window.addEventListener('pagehide', onPageUnload);
  window.addEventListener('focus', onWindowFocus);
  window.addEventListener('paste', onWindowPaste);
  document.addEventListener('fullscreenchange', onFullscreenChange);
});

onBeforeUnmount(() => {
  clearTimeout(toastTimer);
  window.removeEventListener('resize', onResize);
  window.removeEventListener('beforeunload', onPageUnload);
  window.removeEventListener('pagehide', onPageUnload);
  window.removeEventListener('focus', onWindowFocus);
  window.removeEventListener('paste', onWindowPaste);
  document.removeEventListener('fullscreenchange', onFullscreenChange);
  onPageUnload();
});
</script>

<style scoped>
.play-setup-container {
  max-width: 760px;
}

.play-setup-card {
  width: 100%;
}

.play-stage {
  position: fixed;
  inset: 0;
  background: #000;
  z-index: 1050;
  outline: none;
  overflow: hidden;
  user-select: none;
  -webkit-user-select: none;
  touch-action: none;
}

.play-video {
  width: 100%;
  height: 100%;
  object-fit: contain;
  display: block;
  background: #000;
}

.play-hud-wrapper {
  position: fixed;
  top: 10px;
  left: 50%;
  transform: translateX(-50%);
  z-index: 1060;
  display: flex;
  flex-direction: column;
  align-items: center;
  gap: 6px;
  pointer-events: none;
}

.play-hud-pill {
  pointer-events: auto;
  display: inline-flex;
  align-items: center;
  gap: 6px;
  padding: 5px 10px;
  border-radius: 999px;
  background: rgba(15, 23, 42, 0.78);
  backdrop-filter: blur(10px);
  -webkit-backdrop-filter: blur(10px);
  border: 1px solid rgba(255, 255, 255, 0.14);
  color: #f8fafc;
  font-size: 12px;
  box-shadow: 0 6px 20px rgba(0, 0, 0, 0.45);
}

.play-hud-pill-compact {
  opacity: 0.65;
  transition: opacity 150ms ease;
}

.play-hud-pill-compact:hover {
  opacity: 1;
}

.play-hud-stats {
  display: inline-flex;
  align-items: center;
  gap: 10px;
  font-variant-numeric: tabular-nums;
  white-space: nowrap;
}

.play-hud-stat-mini {
  font-variant-numeric: tabular-nums;
  white-space: nowrap;
}

.play-hud-sep {
  width: 1px;
  height: 16px;
  background: rgba(255, 255, 255, 0.18);
  margin: 0 2px;
}

.play-status-dot {
  width: 8px;
  height: 8px;
  border-radius: 50%;
  flex-shrink: 0;
}

.dot-ok {
  background: #22c55e;
}

.dot-warn {
  background: #f59e0b;
}

.dot-err {
  background: #ef4444;
}

.play-hud-btn {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  width: 28px;
  height: 28px;
  border-radius: 999px;
  border: none;
  background: rgba(255, 255, 255, 0.08);
  color: #f8fafc;
  cursor: pointer;
  transition: background-color 140ms ease, color 140ms ease;
}

.play-hud-btn:hover {
  background: rgba(255, 255, 255, 0.2);
}

.play-hud-btn.active {
  background: rgba(59, 130, 246, 0.85);
  color: #ffffff;
}

.play-hud-btn-danger {
  background: rgba(220, 38, 38, 0.85);
  color: #ffffff;
}

.play-hud-btn-danger:hover {
  background: rgba(239, 68, 68, 0.95);
}

.play-hud-toast {
  pointer-events: none;
  padding: 4px 12px;
  border-radius: 999px;
  background: rgba(15, 23, 42, 0.88);
  color: #f8fafc;
  font-size: 12px;
  border: 1px solid rgba(255, 255, 255, 0.14);
}

.spin-icon {
  animation: play-spin 0.9s linear infinite;
}

@keyframes play-spin {
  from {
    transform: rotate(0deg);
  }
  to {
    transform: rotate(360deg);
  }
}
</style>
