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
              <!-- Section 1: Application & Video -->
              <div class="play-section-title">{{ $t('play.section_video') }}</div>

              <div class="row g-3 mb-3">
                <!-- Application -->
                <div class="col-md-6">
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

                <!-- Display Mode -->
                <div class="col-md-6">
                  <label for="play-display-mode" class="form-label">{{ $t('play.display_mode') }}</label>
                  <select id="play-display-mode" class="form-select" v-model="form.displayMode" :disabled="connecting">
                    <option value="windowed">{{ $t('play.display_windowed') }}</option>
                    <option value="fullscreen">{{ $t('play.display_fullscreen') }}</option>
                  </select>
                </div>
              </div>

              <div class="row g-3 mb-3">
                <!-- Resolution -->
                <div class="col-md-5">
                  <label for="play-resolution" class="form-label">{{ $t('play.resolution') }}</label>
                  <select id="play-resolution" class="form-select" v-model="form.resolution" :disabled="connecting">
                    <option value="window">
                      {{ $t('play.match_window') }} ({{ windowResolution.width }}×{{ windowResolution.height }})
                    </option>
                    <option value="1280x720">1280×720 (720p)</option>
                    <option value="1920x1080">1920×1080 (1080p)</option>
                    <option value="2560x1080">2560×1080 (21:9)</option>
                    <option value="2560x1440">2560×1440 (1440p)</option>
                    <option value="3440x1440">3440×1440 (21:9)</option>
                    <option value="3840x2160">3840×2160 (4K)</option>
                    <option value="custom">{{ $t('play.resolution_custom') }}</option>
                  </select>
                </div>

                <!-- FPS -->
                <div class="col-md-3">
                  <label for="play-fps" class="form-label">{{ $t('play.fps') }}</label>
                  <select id="play-fps" class="form-select" v-model.number="form.fps" :disabled="connecting">
                    <option :value="30">30 FPS</option>
                    <option :value="60">60 FPS</option>
                    <option :value="90">90 FPS</option>
                    <option :value="120">120 FPS</option>
                    <option :value="144">144 FPS</option>
                  </select>
                </div>

                <!-- HiDPI Scale -->
                <div class="col-md-4">
                  <label for="play-scale" class="form-label">{{ $t('play.scale') }}</label>
                  <select id="play-scale" class="form-select" v-model.number="form.scale" :disabled="connecting">
                    <option :value="1.0">1.0× (Native)</option>
                    <option :value="1.25">1.25×</option>
                    <option :value="1.333333">1.33× (4:3 Retina)</option>
                    <option :value="1.5">1.5×</option>
                    <option :value="1.75">1.75×</option>
                    <option :value="2.0">2.0× (2× Retina)</option>
                  </select>
                  <div v-if="form.scale > 1.0" class="form-text">
                    {{ $t('play.logical_preview') }}: {{ logicalPreview.width }}×{{ logicalPreview.height }}
                  </div>
                </div>
              </div>

              <!-- Custom Resolution Inputs -->
              <div v-if="form.resolution === 'custom'" class="row g-3 mb-3">
                <div class="col-6">
                  <label for="play-custom-w" class="form-label">{{ $t('play.custom_width') }}</label>
                  <input
                    id="play-custom-w"
                    type="number"
                    class="form-control"
                    min="640"
                    max="7680"
                    step="2"
                    v-model.number="form.customWidth"
                    :disabled="connecting"
                  />
                </div>
                <div class="col-6">
                  <label for="play-custom-h" class="form-label">{{ $t('play.custom_height') }}</label>
                  <input
                    id="play-custom-h"
                    type="number"
                    class="form-control"
                    min="360"
                    max="4320"
                    step="2"
                    v-model.number="form.customHeight"
                    :disabled="connecting"
                  />
                </div>
              </div>

              <div class="row g-3 mb-3 align-items-end">
                <!-- Bitrate -->
                <div class="col-md-8">
                  <div class="d-flex justify-content-between align-items-center mb-1">
                    <label for="play-bitrate" class="form-label mb-0">{{ $t('play.bitrate') }}</label>
                    <div class="input-group input-group-sm" style="width: 118px;">
                      <input
                        type="number"
                        class="form-control text-end"
                        min="1"
                        max="150"
                        step="1"
                        v-model.number="form.bitrateMbps"
                        :disabled="connecting"
                      />
                      <span class="input-group-text">Mbps</span>
                    </div>
                  </div>
                  <input
                    id="play-bitrate"
                    type="range"
                    class="form-range"
                    min="1"
                    max="150"
                    step="1"
                    v-model.number="form.bitrateMbps"
                    :disabled="connecting"
                  />
                  <div class="d-flex justify-content-between small text-muted">
                    <span>1 Mbps</span>
                    <span>50 Mbps</span>
                    <span>100 Mbps</span>
                    <span>150 Mbps</span>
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

              <div class="row g-3 mb-4">
                <!-- Color Range -->
                <div class="col-md-4">
                  <label for="play-color-range" class="form-label">{{ $t('play.color_range') }}</label>
                  <select id="play-color-range" class="form-select" v-model="form.fullRange" :disabled="connecting">
                    <option :value="false">{{ $t('play.color_limited') }}</option>
                    <option :value="true">{{ $t('play.color_full') }}</option>
                  </select>
                </div>

                <!-- Packet Size / MTU -->
                <div class="col-md-4">
                  <label for="play-packetsize" class="form-label">{{ $t('play.packetsize') }}</label>
                  <select id="play-packetsize" class="form-select" v-model.number="form.packetsize" :disabled="connecting">
                    <option :value="0">{{ $t('play.packetsize_auto') }} ({{ serverConfig.defaultPacketsize }} B)</option>
                    <option :value="1024">1024 B (Conservative VPN)</option>
                    <option :value="1150">1150 B (WireGuard / MTU 1280)</option>
                    <option :value="1200">1200 B (Standard)</option>
                    <option :value="1392">1392 B (LAN)</option>
                  </select>
                </div>

                <!-- Jitter Buffer Mode -->
                <div class="col-md-4">
                  <label for="play-jitter-mode" class="form-label">{{ $t('play.jitter_mode') }}</label>
                  <select id="play-jitter-mode" class="form-select" v-model="form.jitterMode" :disabled="connecting">
                    <option value="ultra">{{ $t('play.jitter_ultra') }}</option>
                    <option value="balanced">{{ $t('play.jitter_balanced') }}</option>
                  </select>
                </div>
              </div>

              <div class="row g-3 mb-3">
                <!-- Video Renderer -->
                <div class="col-md-4">
                  <label for="play-renderer" class="form-label">{{ $t('play.renderer_mode') }}</label>
                  <select id="play-renderer" class="form-select" v-model="form.rendererMode" :disabled="connecting">
                    <option value="webgl">{{ $t('play.renderer_webgl') }}</option>
                    <option value="native">{{ $t('play.renderer_native') }}</option>
                  </select>
                </div>

                <!-- CAS Sharpening -->
                <div class="col-md-4">
                  <label for="play-sharpness" class="form-label">{{ $t('play.sharpness') }}</label>
                  <select
                    id="play-sharpness"
                    class="form-select"
                    v-model.number="form.sharpness"
                    :disabled="connecting || form.rendererMode !== 'webgl'"
                  >
                    <option :value="0">{{ $t('play.sharpness_off') }}</option>
                    <option :value="0.35">{{ $t('play.sharpness_light') }}</option>
                    <option :value="0.55">{{ $t('play.sharpness_medium') }}</option>
                    <option :value="0.75">{{ $t('play.sharpness_strong') }}</option>
                  </select>
                </div>

                <!-- Scaling Mode -->
                <div class="col-md-4">
                  <label for="play-scale-mode" class="form-label">{{ $t('play.scale_mode') }}</label>
                  <select id="play-scale-mode" class="form-select" v-model="form.scaleMode" :disabled="connecting">
                    <option value="fit">{{ $t('play.scale_fit') }}</option>
                    <option value="native">{{ $t('play.scale_native') }}</option>
                  </select>
                </div>
              </div>

              <div class="d-flex flex-wrap gap-4 mb-4">
                <div class="form-check form-switch">
                  <input id="play-enable-abr" class="form-check-input" type="checkbox" v-model="form.enableAbr" :disabled="connecting" />
                  <label class="form-check-label" for="play-enable-abr">{{ $t('play.enable_abr') }}</label>
                </div>
              </div>

              <!-- Section 2: Audio Settings -->
              <div class="play-section-title">{{ $t('play.section_audio') }}</div>
              <div class="d-flex flex-wrap gap-4 mb-4">
                <div class="form-check form-switch">
                  <input id="play-host-audio" class="form-check-input" type="checkbox" v-model="form.hostAudio" :disabled="connecting" />
                  <label class="form-check-label" for="play-host-audio">{{ $t('play.host_audio') }}</label>
                </div>

                <div class="form-check form-switch">
                  <input id="play-mute-audio" class="form-check-input" type="checkbox" v-model="form.muteAudio" :disabled="connecting" />
                  <label class="form-check-label" for="play-mute-audio">{{ $t('play.mute_audio') }}</label>
                </div>

                <div class="form-check form-switch">
                  <input
                    id="play-mic"
                    class="form-check-input"
                    type="checkbox"
                    v-model="form.enableMic"
                    :disabled="connecting || !serverConfig.micEnabled"
                  />
                  <label class="form-check-label" for="play-mic">{{ $t('play.enable_mic') }}</label>
                </div>
              </div>

              <!-- Section 3: Input Settings -->
              <div class="play-section-title">{{ $t('play.section_input') }}</div>
              <div class="row g-3 mb-3">
                <div class="col-md-4">
                  <label for="play-mouse-mode" class="form-label">{{ $t('play.mouse_mode') }}</label>
                  <select id="play-mouse-mode" class="form-select" v-model="form.mouseMode" :disabled="connecting">
                    <option value="desktop">{{ $t('play.mouse_desktop') }}</option>
                    <option value="gaming">{{ $t('play.mouse_gaming') }}</option>
                  </select>
                </div>

                <div class="col-md-4">
                  <label for="play-shortcuts" class="form-label">{{ $t('play.capture_shortcuts') }}</label>
                  <select id="play-shortcuts" class="form-select" v-model="form.captureShortcuts" :disabled="connecting">
                    <option value="fullscreen">{{ $t('play.shortcuts_fullscreen') }}</option>
                    <option value="always">{{ $t('play.shortcuts_always') }}</option>
                    <option value="never">{{ $t('play.shortcuts_never') }}</option>
                  </select>
                </div>

                <div class="col-md-4">
                  <label for="play-touch-mode" class="form-label">{{ $t('play.touch_mode') }}</label>
                  <select id="play-touch-mode" class="form-select" v-model="form.touchMode" :disabled="connecting">
                    <option value="direct">{{ $t('play.touch_direct') }}</option>
                    <option value="trackpad">{{ $t('play.touch_trackpad') }}</option>
                  </select>
                </div>
              </div>

              <div class="d-flex flex-wrap gap-4 mb-4">
                <div class="form-check form-switch">
                  <input id="play-hide-local-cursor" class="form-check-input" type="checkbox" v-model="form.hideLocalCursor" :disabled="connecting" />
                  <label class="form-check-label" for="play-hide-local-cursor">{{ $t('play.hide_local_cursor') }}</label>
                </div>

                <div class="form-check form-switch">
                  <input id="play-swap-ctrl-meta" class="form-check-input" type="checkbox" v-model="form.swapCtrlMeta" :disabled="connecting" />
                  <label class="form-check-label" for="play-swap-ctrl-meta">{{ $t('play.swap_ctrl_meta') }}</label>
                </div>

                <div class="form-check form-switch">
                  <input id="play-reverse-scroll" class="form-check-input" type="checkbox" v-model="form.reverseScroll" :disabled="connecting" />
                  <label class="form-check-label" for="play-reverse-scroll">{{ $t('play.reverse_scroll') }}</label>
                </div>

                <div class="form-check form-switch">
                  <input id="play-enable-gamepad" class="form-check-input" type="checkbox" v-model="form.enableGamepad" :disabled="connecting" />
                  <label class="form-check-label" for="play-enable-gamepad">{{ $t('play.enable_gamepad') }}</label>
                </div>

                <div class="form-check form-switch">
                  <input
                    id="play-swap-gamepad"
                    class="form-check-input"
                    type="checkbox"
                    v-model="form.swapGamepadButtons"
                    :disabled="connecting || !form.enableGamepad"
                  />
                  <label class="form-check-label" for="play-swap-gamepad">{{ $t('play.swap_gamepad_buttons') }}</label>
                </div>
              </div>

              <!-- Section 4: Host & Overlay -->
              <div class="play-section-title">{{ $t('play.section_host') }}</div>
              <div class="row g-3 mb-4 align-items-center">
                <div class="col-md-6">
                  <label for="play-hud-mode" class="form-label">{{ $t('play.hud_mode') }}</label>
                  <select id="play-hud-mode" class="form-select" v-model="form.hudMode" :disabled="connecting">
                    <option value="expanded">{{ $t('play.hud_expanded') }}</option>
                    <option value="collapsed">{{ $t('play.hud_collapsed') }}</option>
                  </select>
                </div>
                <div class="col-md-6 pt-md-4">
                  <div class="form-check form-switch">
                    <input
                      id="play-clipboard"
                      class="form-check-input"
                      type="checkbox"
                      v-model="form.enableClipboard"
                      :disabled="connecting || !serverConfig.clipboardEnabled"
                    />
                    <label class="form-check-label" for="play-clipboard">{{ $t('play.enable_clipboard') }}</label>
                  </div>
                </div>
              </div>

              <div class="d-flex gap-2">
                <button
                  type="submit"
                  class="btn btn-primary btn-lg flex-grow-1 d-flex align-items-center justify-content-center gap-2"
                  :disabled="connecting || loadingConfig || apps.length === 0"
                >
                  <span v-if="connecting" class="spinner-border spinner-border-sm" role="status" aria-hidden="true"></span>
                  <Play v-else :size="18" />
                  <span>{{ connecting ? $t('play.connecting') : $t('play.connect') }}</span>
                </button>
                <button
                  type="button"
                  class="btn btn-outline-secondary btn-lg"
                  :disabled="connecting"
                  @click="resetDefaults"
                  :title="$t('play.reset_defaults')"
                >
                  {{ $t('play.reset_defaults') }}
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
      :class="{ 'play-hide-cursor': form.hideLocalCursor || isPointerLocked }"
      tabindex="0"
    >
      <video
        ref="videoRef"
        class="play-video"
        :style="videoStyle"
        autoplay
        playsinline
      ></video>
      <canvas
        v-show="webglActive"
        ref="canvasRef"
        class="play-canvas"
      ></canvas>

      <!-- Collapsible minimal top HUD pill -->
      <div ref="hudRef" class="play-hud-wrapper">
        <div v-if="hudCollapsed" class="play-hud-pill play-hud-pill-compact">
          <span class="play-status-dot" :class="connectionDotClass"></span>
          <span class="play-hud-stat-mini">{{ Math.round(stats.fps) }} fps</span>
          <span class="play-hud-stat-mini">{{ stats.bitrateMbps.toFixed(1) }} Mbps</span>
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
            <span v-if="negotiated?.codec" class="play-hud-codec">{{ negotiated.codec.toUpperCase() }}</span>
            <span><strong>{{ Math.round(stats.fps) }}</strong> fps</span>
            <span><strong>{{ stats.bitrateMbps.toFixed(1) }}</strong> Mbps</span>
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
            :class="{ active: webglActive }"
            @click="toggleRenderer"
            :title="$t('play.toggle_renderer')"
          >
            <Sparkles :size="15" />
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
  Sparkles,
} from 'lucide-vue-next';
import Navbar from '../Navbar.vue';
import { fetchWebRtcConfig, WebRtcStreamSession } from './webrtc_session.js';
import { StreamInputHandler } from './input_handler.js';
import { WebGlVideoRenderer } from './webgl_renderer.js';

const STORAGE_KEY = 'lumen.play.settings.v1';

const serverConfig = reactive({
  apps: [],
  codecs: ['hevc', 'h264'],
  micEnabled: false,
  clipboardEnabled: false,
  defaultPacketsize: 1200,
});

const DEFAULT_FORM = {
  appid: 0,
  displayMode: 'windowed',
  resolution: '1920x1080',
  customWidth: 1920,
  customHeight: 1080,
  fps: 60,
  bitrateMbps: 20,
  scale: 1.0,
  codec: 'auto',
  fullRange: true,
  enableAbr: false,
  rendererMode: 'webgl',
  sharpness: 0.35,
  scaleMode: 'fit',
  packetsize: 0,
  jitterMode: 'ultra',
  hostAudio: false,
  muteAudio: false,
  enableMic: false,
  mouseMode: 'desktop',
  hideLocalCursor: true,
  captureShortcuts: 'fullscreen',
  touchMode: 'direct',
  swapCtrlMeta: false,
  reverseScroll: false,
  enableGamepad: true,
  swapGamepadButtons: false,
  enableClipboard: true,
  hudMode: 'expanded',
};

const form = reactive({ ...DEFAULT_FORM });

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
const webglActive = ref(false);
const negotiated = ref(null);

const windowSize = reactive({
  width: typeof window !== 'undefined' ? window.innerWidth : 1920,
  height: typeof window !== 'undefined' ? window.innerHeight : 1080,
  dpr: typeof window !== 'undefined' ? (window.devicePixelRatio || 1) : 1,
});

const stats = reactive({
  fps: 0,
  bitrateMbps: 0,
  rttMs: 0,
  decodeMs: 0,
  lossPct: 0,
  jitterMs: 0,
  videoWidth: 0,
  videoHeight: 0,
  renderWidth: 0,
  renderHeight: 0,
});

const stageRef = ref(null);
const videoRef = ref(null);
const canvasRef = ref(null);
const hudRef = ref(null);

let session = null;
let inputHandler = null;
let webglRenderer = null;
let toastTimer = null;
let lastClipboardText = '';

const apps = computed(() => serverConfig.apps || []);
const availableCodecs = computed(() => serverConfig.codecs || ['h264']);

const windowResolution = computed(() => {
  const dpr = Number(windowSize.dpr) || 1.0;
  const w = Math.max(640, Math.round(windowSize.width * dpr)) & ~1;
  const h = Math.max(360, Math.round(windowSize.height * dpr)) & ~1;
  return { width: w, height: h };
});

const videoStyle = computed(() => {
  if (form.scaleMode !== 'native') {
    return {};
  }
  const vw = stats.videoWidth || negotiated.value?.width || 0;
  const vh = stats.videoHeight || negotiated.value?.height || 0;
  if (!vw || !vh) return {};
  const dpr = Number(windowSize.dpr) || 1;
  return {
    width: `${vw / dpr}px`,
    height: `${vh / dpr}px`,
    maxWidth: '100%',
    maxHeight: '100%',
  };
});

const logicalPreview = computed(() => {
  const dim = resolveDimensions();
  const scale = Number(form.scale) || 1.0;
  const lw = Math.max(320, Math.round(dim.width / scale)) & ~1;
  const lh = Math.max(240, Math.round((lw * dim.height) / Math.max(1, dim.width))) & ~1;
  return { width: lw, height: lh };
});

const negotiatedSummary = computed(() => {
  if (!negotiated.value) return '';
  const n = negotiated.value;
  const ren = stats.renderWidth > 0 ? ` | render ${stats.renderWidth}×${stats.renderHeight} (${windowSize.dpr}× DPR)` : '';
  const mode = webglActive.value ? 'WebGL2' : 'Native';
  return `${(n.codec || '').toUpperCase()} ${stats.videoWidth || n.width}×${stats.videoHeight || n.height} @ ${n.fps}fps (${mode}${ren})`;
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
    if (['windowed', 'fullscreen'].includes(saved.displayMode)) form.displayMode = saved.displayMode;
    if (typeof saved.resolution === 'string') form.resolution = saved.resolution;
    if (typeof saved.customWidth === 'number' && saved.customWidth >= 640 && saved.customWidth <= 7680) {
      form.customWidth = saved.customWidth;
    }
    if (typeof saved.customHeight === 'number' && saved.customHeight >= 360 && saved.customHeight <= 4320) {
      form.customHeight = saved.customHeight;
    }
    if ([30, 60, 90, 120, 144].includes(saved.fps)) form.fps = saved.fps;
    if (typeof saved.bitrateMbps === 'number' && saved.bitrateMbps >= 1 && saved.bitrateMbps <= 150) {
      form.bitrateMbps = saved.bitrateMbps;
    }
    if (typeof saved.scale === 'number' && saved.scale >= 1.0 && saved.scale <= 2.0) {
      form.scale = saved.scale;
    }
    if (['auto', 'hevc', 'h264'].includes(saved.codec)) form.codec = saved.codec;
    if (typeof saved.fullRange === 'boolean') form.fullRange = saved.fullRange;
    if (typeof saved.enableAbr === 'boolean') form.enableAbr = saved.enableAbr;
    if (['webgl', 'native'].includes(saved.rendererMode)) form.rendererMode = saved.rendererMode;
    if ([0, 0.35, 0.55, 0.75].includes(saved.sharpness)) form.sharpness = saved.sharpness;
    if (['fit', 'native'].includes(saved.scaleMode)) form.scaleMode = saved.scaleMode;
    if ([0, 1024, 1150, 1200, 1392].includes(saved.packetsize)) form.packetsize = saved.packetsize;
    if (['ultra', 'balanced'].includes(saved.jitterMode)) form.jitterMode = saved.jitterMode;
    if (typeof saved.hostAudio === 'boolean') form.hostAudio = saved.hostAudio;
    if (typeof saved.muteAudio === 'boolean') form.muteAudio = saved.muteAudio;
    if (typeof saved.enableMic === 'boolean') form.enableMic = saved.enableMic;
    if (['desktop', 'gaming'].includes(saved.mouseMode)) form.mouseMode = saved.mouseMode;
    if (typeof saved.hideLocalCursor === 'boolean') form.hideLocalCursor = saved.hideLocalCursor;
    if (['never', 'fullscreen', 'always'].includes(saved.captureShortcuts)) form.captureShortcuts = saved.captureShortcuts;
    if (['direct', 'trackpad'].includes(saved.touchMode)) form.touchMode = saved.touchMode;
    if (typeof saved.swapCtrlMeta === 'boolean') form.swapCtrlMeta = saved.swapCtrlMeta;
    if (typeof saved.reverseScroll === 'boolean') form.reverseScroll = saved.reverseScroll;
    if (typeof saved.enableGamepad === 'boolean') form.enableGamepad = saved.enableGamepad;
    if (typeof saved.swapGamepadButtons === 'boolean') form.swapGamepadButtons = saved.swapGamepadButtons;
    if (typeof saved.enableClipboard === 'boolean') form.enableClipboard = saved.enableClipboard;
    if (['expanded', 'collapsed'].includes(saved.hudMode)) form.hudMode = saved.hudMode;
    if (typeof saved.appid === 'number') form.appid = saved.appid;
  } catch (_) {
    // Ignore corrupt localStorage entries
  }
}

function saveSettings() {
  try {
    localStorage.setItem(STORAGE_KEY, JSON.stringify({ ...form }));
  } catch (_) {}
}

function resetDefaults() {
  const currentAppId = form.appid;
  Object.assign(form, DEFAULT_FORM);
  form.appid = currentAppId;
  if (!serverConfig.micEnabled) form.enableMic = false;
  if (!serverConfig.clipboardEnabled) form.enableClipboard = false;
}

watch(form, saveSettings, { deep: true });

function resolveDimensions() {
  if (form.resolution === 'window') {
    return windowResolution.value;
  }
  if (form.resolution === 'custom') {
    const cw = Math.max(640, Math.min(7680, Math.round(Number(form.customWidth) || 1920))) & ~1;
    const ch = Math.max(360, Math.min(4320, Math.round(Number(form.customHeight) || 1080))) & ~1;
    return { width: cw, height: ch };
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
    videoRef.value.muted = Boolean(form.muteAudio);
  }

  const newSession = new WebRtcStreamSession({
    onStateChange: (state) => {
      connectionState.value = state;
    },
    onStats: (s) => {
      stats.fps = s.fps;
      stats.bitrateMbps = s.bitrateMbps || 0;
      stats.rttMs = s.rttMs;
      stats.decodeMs = s.decodeMs;
      stats.lossPct = s.lossPct;
      stats.jitterMs = s.jitterMs;
      stats.videoWidth = s.videoWidth || 0;
      stats.videoHeight = s.videoHeight || 0;
      stats.renderWidth = s.renderWidth || 0;
      stats.renderHeight = s.renderHeight || 0;
    },
    getRenderDimensions: () => (webglActive.value && webglRenderer ? webglRenderer.getRenderDimensions() : null),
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
    const bitrateMbps = Math.max(1, Math.min(150, Math.round(Number(form.bitrateMbps) || 20)));
    const result = await newSession.connect(
      {
        width,
        height,
        fps: form.fps,
        bitrateKbps: bitrateMbps * 1000,
        scale: form.scale,
        codec: form.codec,
        appid: form.appid,
        enableMic: form.enableMic && serverConfig.micEnabled,
        enableClipboard: form.enableClipboard && serverConfig.clipboardEnabled,
        hostAudio: form.hostAudio,
        muteAudio: form.muteAudio,
        fullRange: form.fullRange,
        enableAbr: form.enableAbr,
        packetsize: form.packetsize,
        jitterMode: form.jitterMode,
      },
      videoRef.value
    );

    if (!result) return;
    negotiated.value = result.negotiated;
    isStreaming.value = true;
    hudCollapsed.value = form.hudMode === 'collapsed';

    await nextTick();
    stageRef.value?.focus();
    startRendererIfNeeded();

    inputHandler = new StreamInputHandler({
      targetEl: stageRef.value,
      videoEl: videoRef.value,
      session: newSession,
      isHudElement,
      onPointerLockChange: (locked) => {
        isPointerLocked.value = locked;
      },
      onRequestPointerLock: () => {
        togglePointerLock();
      },
      options: {
        mouseMode: form.mouseMode,
        reverseScroll: form.reverseScroll,
        swapCtrlMeta: form.swapCtrlMeta,
        touchMode: form.touchMode,
        enableGamepad: form.enableGamepad,
        swapGamepadButtons: form.swapGamepadButtons,
      },
    });
    inputHandler.attach();

    if (form.displayMode === 'fullscreen' && !document.fullscreenElement) {
      toggleFullscreen();
    } else if (form.captureShortcuts === 'always' && navigator.keyboard?.lock) {
      navigator.keyboard.lock().catch(() => {});
    }
  } catch (err) {
    errorMsg.value = err?.message || 'Failed to establish WebRTC session';
    await cleanupLocalSession({ notifyServer: false });
  } finally {
    connecting.value = false;
  }
}

function stopRenderer() {
  if (webglRenderer) {
    webglRenderer.stop();
    webglRenderer = null;
  }
  webglActive.value = false;
}

function startRendererIfNeeded() {
  stopRenderer();
  if (form.rendererMode !== 'webgl' || !videoRef.value || !canvasRef.value) {
    return;
  }
  const renderer = new WebGlVideoRenderer({
    videoEl: videoRef.value,
    canvasEl: canvasRef.value,
    sharpness: form.sharpness,
    onFallback: (reason) => {
      webglActive.value = false;
      webglRenderer = null;
      showHudToast(`Fallback to Native <video>: ${reason}`);
    },
  });
  if (renderer.start()) {
    webglRenderer = renderer;
    webglActive.value = true;
  }
}

function toggleRenderer() {
  form.rendererMode = form.rendererMode === 'webgl' ? 'native' : 'webgl';
  if (form.rendererMode === 'webgl') {
    startRendererIfNeeded();
    showHudToast(webglActive.value ? 'Renderer: WebGL2 Crisp' : 'WebGL2 unavailable');
  } else {
    stopRenderer();
    showHudToast('Renderer: Native <video>');
  }
}

async function cleanupLocalSession({ beacon = false, notifyServer = true } = {}) {
  stopRenderer();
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
  stats.fps = 0;
  stats.bitrateMbps = 0;
  stats.rttMs = 0;
  stats.decodeMs = 0;
  stats.lossPct = 0;
  stats.jitterMs = 0;
  stats.videoWidth = 0;
  stats.videoHeight = 0;
  stats.renderWidth = 0;
  stats.renderHeight = 0;
}

async function disconnectStream() {
  await cleanupLocalSession({ beacon: false, notifyServer: true });
}

async function toggleFullscreen() {
  if (!stageRef.value) return;
  try {
    if (!document.fullscreenElement) {
      await stageRef.value.requestFullscreen();
      if (form.captureShortcuts !== 'never' && navigator.keyboard?.lock) {
        navigator.keyboard.lock().catch(() => {});
      }
    } else {
      await document.exitFullscreen();
      if (form.captureShortcuts !== 'always' && navigator.keyboard?.unlock) {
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
  windowSize.dpr = window.devicePixelRatio || 1;
  if (webglRenderer) {
    webglRenderer.syncSize();
    webglRenderer.renderOnce();
  }
}

function onPageUnload() {
  stopRenderer();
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
  max-width: 860px;
}

.play-section-title {
  font-size: 0.78rem;
  font-weight: 700;
  text-transform: uppercase;
  letter-spacing: 0.06em;
  color: var(--bs-secondary-color);
  border-bottom: 1px solid var(--bs-border-color);
  padding-bottom: 0.35rem;
  margin-bottom: 0.85rem;
}

.play-setup-card {
  width: 100%;
}

.play-stage {
  position: fixed;
  inset: 0;
  background: #000;
  z-index: 1050;
  display: flex;
  align-items: center;
  justify-content: center;
  outline: none;
  overflow: hidden;
  user-select: none;
  -webkit-user-select: none;
  touch-action: none;
}

.play-stage.play-hide-cursor,
.play-stage.play-hide-cursor .play-video,
.play-stage.play-hide-cursor .play-canvas {
  cursor: none !important;
}

.play-video {
  position: relative;
  z-index: 1;
  width: 100%;
  height: 100%;
  object-fit: contain;
  display: block;
  background: #000;
}

.play-canvas {
  position: absolute;
  z-index: 2;
  display: block;
  pointer-events: none;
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
  cursor: default !important;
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

.play-hud-codec {
  padding: 1px 6px;
  border-radius: 999px;
  background: rgba(59, 130, 246, 0.28);
  border: 1px solid rgba(96, 165, 250, 0.45);
  color: #dbeafe;
  font-size: 10px;
  font-weight: 700;
  letter-spacing: 0.04em;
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
  cursor: pointer !important;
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
