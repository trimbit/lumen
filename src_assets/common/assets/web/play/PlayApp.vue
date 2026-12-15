<template>
  <div ref="playRootRef" class="play-root" :style="playThemeVars">
    <!-- Pre-connect configuration view -->
    <template v-if="!isStreaming">
      <slot name="navbar" />
      <PlayConnectForm
        :form="form"
        :server-config="serverConfig"
        :apps="apps"
        :available-codecs="availableCodecs"
        :custom-scene-presets="customScenePresets"
        :window-resolution="windowResolution"
        :logical-preview="logicalPreview"
        :local-cursor-supported="localCursorSupported"
        :loading-config="loadingConfig"
        :connecting="connecting"
        :disconnecting-all="disconnectingAll"
        :active-file-uploads="activeFileUploads"
        :error-msg="errorMsg"
        :warning-msg="warningMsg"
        @submit="startStream"
        @disconnect-all="disconnectAllSessions"
        @reset-defaults="resetDefaults"
        @load-config="loadConfig"
        @toggle-file-drawer="toggleFileDrawer"
        @toggle-hud-customizer="toggleHudCustomizer"
        @apply-scene-preset="applyScenePreset"
        @save-scene-preset="saveScenePreset"
        @delete-scene-preset="removeScenePreset"
        @export-full-backup="exportFullBackup"
        @import-full-backup="importFullBackup"
        @clear-error="errorMsg = ''"
        @clear-warning="warningMsg = ''"
      />
    </template>

    <!-- Full-viewport streaming stage -->
    <div
      v-show="isStreaming"
      ref="stageRef"
      class="play-stage"
      :class="{
        'play-stage-portrait-split': isPortraitSplitActive,
        'play-hide-cursor':
          !customButtonsEditing &&
          (serverConfig.capabilities.localCursor
            ? effectiveCursorMode === 'remote'
            : form.hideLocalCursor || isPointerLocked),
        'play-local-cursor':
          !customButtonsEditing &&
          serverConfig.capabilities.localCursor &&
          effectiveCursorMode === 'local',
      }"
      :style="stageCursorStyle"
      tabindex="0"
      @dragenter.prevent="onStageDragEnter"
      @dragover.prevent="onStageDragOver"
      @dragleave.prevent="onStageDragLeave"
      @drop.prevent="onStageDrop"
    >
      <div
        ref="viewportRef"
        class="play-viewport"
        :class="{
          'play-viewport-safari': isSafariBrowser,
          'play-viewport-smooth': !isPinchingViewport && (isViewportTransformActive || isViewportResetting),
          'play-viewport-active': isViewportTransformActive,
        }"
        :style="viewportStyle"
        @transitionend="onViewportTransitionEnd"
      >
        <video
          ref="videoRef"
          class="play-video"
          :style="videoStyle"
          autoplay
          playsinline
          webkit-playsinline
          disablepictureinpicture
          disableremoteplayback
        ></video>
        <canvas
          v-if="form.rendererMode === 'webgl'"
          ref="canvasRef"
          class="play-canvas"
        ></canvas>
      </div>

      <!-- Invisible off-screen input proxy for 3-finger native soft keyboard summon -->
      <input
        ref="softKeyboardRef"
        type="text"
        class="play-soft-kb-proxy"
        autocomplete="off"
        autocorrect="off"
        autocapitalize="off"
        spellcheck="false"
        inputmode="text"
        aria-hidden="true"
        tabindex="-1"
        @focus="onSoftKbFocus"
        @blur="onSoftKbBlur"
        @compositionstart="onSoftKbCompositionStart"
        @compositionend="onSoftKbCompositionEnd"
        @input="onSoftKbInput"
        @keydown="onSoftKbKeyDown"
      />
    </div>

    <!-- Single top-level overlay stacking root above hardware <video> (.play-viewport z-index: 0) -->
    <div class="play-overlay-root" :class="{ 'play-overlay-root-safari': isSafariBrowser }">
      <!-- Subtle fingertip feedback ripples for iOS native touch mode -->
      <div v-if="isStreaming && touchRipples.length > 0" class="play-touch-ripples" aria-hidden="true">
        <span
          v-for="r in touchRipples"
          :key="r.id"
          class="play-touch-ripple"
          :class="`play-touch-ripple-${r.kind}`"
          :style="{ left: `${r.x}px`, top: `${r.y}px` }"
        ></span>
      </div>

      <!-- Collapsible & freely movable top HUD pill + Performance Overlay -->
      <PlayHudBar
        v-if="isStreaming"
        ref="hudBarRef"
        :hud-state="hudState"
        :hud-config="hudConfig"
        :hud-pos="hudPos"
        :hud-keys-open="hudKeysOpen"
        :hud-toast="hudToast"
        :connection-state="connectionState"
        :connection-lost="connectionLost"
        :negotiated="negotiated"
        :negotiated-summary="negotiatedSummary"
        :stats="stats"
        :adaptive-res-state="adaptiveResState"
        v-model:live-bitrate-mbps="liveBitrateMbps"
        :abr-pulse="abrPulse"
        :viewport-scale="viewport.scale"
        :soft-keyboard-open="softKeyboardOpen"
        :is-fullscreen="isFullscreen"
        :is-pointer-locked="isPointerLocked"
        :form="form"
        :server-config="serverConfig"
        :file-drawer-open="fileDrawerOpen"
        :active-file-uploads="activeFileUploads"
        :is-exact-one-to-one="isExactOneToOne"
        :webgl-active="webglActive"
        :custom-buttons-enabled="customButtonsState.enabled"
        :custom-buttons-editing="customButtonsEditing"
        :custom-buttons-state="customButtonsState"
        :has-active-mic="hasActiveMic"
        :mic-muted="micMuted"
        :show-perf-overlay="showPerfOverlay"
        :drawer-open="drawerOpen"
        :hud-customizer-open="hudCustomizerOpen"
        :sticky-mods="stickyMods"
        :window-size="windowSize"
        :window-resolution="windowResolution"
        :is-coarse-pointer="isCoarsePointer"
        @set-hud-state="setHudState"
        @reset-hud-position="resetHudPosition"
        @save-hud-position="onSaveHudPosition"
        @open-hud-customizer="openHudCustomizer"
        @reset-viewport-zoom="resetViewportZoom"
        @toggle-soft-keyboard="toggleSoftKeyboard()"
        @toggle-fullscreen="toggleFullscreen"
        @toggle-pointer-lock="togglePointerLock"
        @sync-clipboard="syncClipboardToHost(true)"
        @toggle-file-drawer="toggleFileDrawer"
        @toggle-scale-mode="toggleScaleMode"
        @toggle-renderer="toggleRenderer"
        @toggle-audio-mute="toggleAudioMute"
        @toggle-mic-mute="toggleMicMute"
        @volume-change="onVolumeChange"
        @commit-live-bitrate="commitLiveBitrate"
        @toggle-live-abr="toggleLiveAbr"
        @toggle-live-adaptive-resolution="toggleLiveAdaptiveResolution"
        @apply-live-resolution="applyLiveResolution"
        @fit-window-now="fitWindowNow"
        @toggle-touch-mode="toggleTouchMode"
        @select-touch-mode="selectTouchMode"
        @toggle-hud-keys="hudKeysOpen = !hudKeysOpen"
        @toggle-custom-buttons="toggleCustomButtons"
        @toggle-custom-buttons-edit="toggleCustomButtonsEdit"
        @select-custom-profile="selectCustomProfile"
        @toggle-perf-overlay="showPerfOverlay = !showPerfOverlay"
        @request-idr="requestIdr"
        @disconnect="disconnectStream"
        @toggle-drawer="toggleDrawer"
        @hold-mouse="holdMouse"
        @toggle-sticky-mod="toggleStickyMod"
        @tap-key="tapKey"
        @hud-edge-hidden-change="hudEdgeHidden = $event"
      />

      <!-- Moonlight V+ Style In-Stream Quick Settings Drawer -->
      <PlayQuickSettingsDrawer
        ref="quickDrawerRef"
        :open="drawerOpen"
        :streaming="isStreaming"
        :form="form"
        :server-config="serverConfig"
        :hud-config="hudConfig"
        :hud-state="hudState"
        :has-custom-hud-pos="hudPos.custom"
        :custom-buttons-state="customButtonsState"
        :custom-buttons-editing="customButtonsEditing"
        :is-mac-host="isMacHost"
        v-model:live-bitrate-mbps="liveBitrateMbps"
        :live-scale="liveScale"
        :live-logical-preview="liveLogicalPreview"
        :current-resolution="currentStreamResolution"
        :window-resolution="windowResolution"
        :scale-updating="scaleUpdating"
        :has-active-mic="hasActiveMic"
        :mic-muted="micMuted"
        :active-display-index="activeDisplayIndex"
        :displays-refreshing="displaysRefreshing"
        :effective-cursor-mode="effectiveCursorMode"
        :local-cursor-supported="localCursorSupported"
        :host-cursor-enabled="hostCursorEnabled"
        :webgl-active="webglActive"
        :show-perf-overlay="showPerfOverlay"
        :viewport-scale="viewport.scale"
        :disconnecting-all="disconnectingAll"
        @close="closeDrawer"
        @toggle-audio-mute="toggleAudioMute"
        @toggle-mic-mute="toggleMicMute"
        @volume-change="onVolumeChange"
        @commit-live-bitrate="commitLiveBitrate"
        @toggle-live-abr="toggleLiveAbr"
        @toggle-live-adaptive-resolution="toggleLiveAdaptiveResolution"
        @apply-live-resolution="applyLiveResolution"
        @fit-window-now="fitWindowNow"
        @toggle-scale-mode="toggleScaleMode"
        @toggle-renderer="toggleRenderer"
        @toggle-perf-overlay="showPerfOverlay = !showPerfOverlay"
        @request-idr="requestIdr"
        @sharpness-change="onSharpnessChange"
        @select-live-scale="selectLiveScale"
        @switch-host-display="switchHostDisplay"
        @refresh-host-displays="refreshHostDisplays"
        @select-cursor-mode="selectCursorMode"
        @toggle-host-cursor="toggleHostCursor"
        @reset-viewport-zoom="resetViewportZoom"
        @toggle-custom-buttons="toggleCustomButtons"
        @open-custom-buttons-edit="openCustomButtonsEditFromDrawer"
        @select-custom-profile="selectCustomProfile"
        @open-custom-profile-manager="openCustomProfileManagerFromDrawer"
        @open-custom-transfer="openCustomTransferFromDrawer"
        @reset-hud-position="resetHudPosition"
        @reset-hud-defaults="resetHudConfig"
        @set-hud-state="setHudState"
        @send-host-combo="sendMacCombo"
        @start-host-switcher="startHostSwitcher"
        @send-host-action="sendHostAction"
        @tap-key="tapKey"
        @disconnect="disconnectStream"
        @disconnect-all="disconnectAllSessions"
      />

      <!-- Custom On-Screen Buttons Overlay & VoidLink-style Layout Editor -->
      <CustomButtonsOverlay
        v-if="isStreaming"
        ref="customOverlayRef"
        :session="activeSession"
        :state="customButtonsState"
        v-model:editing="customButtonsEditing"
        :visible="customButtonsState.enabled || customButtonsEditing"
        :is-streaming="isStreaming"
        :soft-keyboard-open="softKeyboardOpen"
        :keyboard-lift-y="keyboardLiftY"
        :host-platform="serverConfig.platform"
        :viewport-size="windowSize"
        @client-action="handleCustomClientAction"
        @update-kb-anchor="handleCustomKbAnchorUpdate"
        @toast="showHudToast"
      />

      <!-- Reconnect & Drag-and-Drop Overlays -->
      <PlayStatusOverlays
        v-if="isStreaming"
        ref="statusOverlaysRef"
        :connection-lost="connectionLost"
        :reconnecting="reconnecting"
        :reconnect-state="reconnectState"
        :stage-drag-active="stageDragActive"
        :file-default-dir-label="fileDefaultDirLabel"
        :clipboard-file-offer="clipboardFileOffer"
        :clipboard-file-offer-countdown="clipboardFileOfferCountdown"
        @reconnect="reconnectStream"
        @disconnect="disconnectStream"
        @download-file-offer="downloadClipboardFileOffer"
        @dismiss-file-offer="dismissClipboardFileOffer"
        @mute-file-offers="muteClipboardFileOffers"
      />

      <!-- Shared File Transfer Drawer (available before and during streaming) -->
      <FileTransferDrawer
        ref="fileDrawerRef"
        :open="fileDrawerOpen"
        :streaming="isStreaming"
        @close="closeFileDrawer"
        @toast="showHudToast"
        @queue-change="activeFileUploads = $event"
        @default-dir-change="fileDefaultDirLabel = $event"
      />

      <!-- Shared HUD Toolbar Customizer Drawer (available before and during streaming) -->
      <HudCustomizerDrawer
        ref="hudCustomizerRef"
        :open="hudCustomizerOpen"
        :streaming="isStreaming"
        :config="hudConfig"
        :hud-state="hudState"
        :has-custom-pos="hudPos.custom"
        @close="closeHudCustomizer"
        @set-hud-state="setHudState"
        @reset-position="resetHudPosition"
        @reset-defaults="resetHudConfig"
      />

      <!-- Pre-connect shared toast (in-stream toasts render anchored to the movable HUD) -->
      <div v-if="!isStreaming && hudToast" class="play-global-toast" role="status" aria-live="polite">
        {{ hudToast }}
      </div>
    </div>
  </div>
</template>

<script setup>
import { computed, nextTick, onBeforeUnmount, onMounted, reactive, ref, shallowRef, watch } from 'vue';
import { useI18n } from 'vue-i18n';
import './play_ui.css';
import CustomButtonsOverlay from './CustomButtonsOverlay.vue';
import FileTransferDrawer from './FileTransferDrawer.vue';
import HudCustomizerDrawer from './HudCustomizerDrawer.vue';
import PlayConnectForm from './PlayConnectForm.vue';
import PlayHudBar from './PlayHudBar.vue';
import PlayQuickSettingsDrawer from './PlayQuickSettingsDrawer.vue';
import PlayStatusOverlays from './PlayStatusOverlays.vue';
import {
  CUSTOM_BUTTONS_STORAGE_KEY,
  getRecommendedProfileId,
  isMacHostPlatform,
  loadCustomButtonsState,
  saveCustomButtonsState,
} from './custom_buttons.js';
import {
  CURSOR_MODE_LOCAL,
  CURSOR_MODE_REMOTE,
  createCursorShapeCache,
  normalizeCursorMode,
  resolveEffectiveCursorMode,
  supportsLocalCursorMode,
} from './cursor_controller.js';
import {
  applyHudPreset,
  buildPlayThemeVars,
  hasAnyVisibleStat,
  loadHudConfig,
  saveHudConfig,
} from './hud_config.js';
import { PlayClipboardController, isEditableElement } from './play_clipboard.js';
import {
  BITRATE_MAX_MBPS,
  BITRATE_MIN_MBPS,
  PORTRAIT_SPLIT_TOP_OFFSET_PX,
  RESOLUTION_PRESETS,
  STICKY_MOD_VKS,
  applyScenePresetToForm,
  applyServerCapabilitiesToForm,
  applySessionStats,
  buildConnectOptions,
  computeEffectiveBackgroundFpsCap,
  computeKeyboardLift,
  computeLogicalResolution,
  computeViewportGesture,
  computeWindowResolution,
  createDefaultPlayForm,
  createInitialStats,
  createScenePresetFromForm,
  deleteCustomScenePreset,
  exportFullPlayBackup,
  formatScaleLabel,
  getViewportOrientation,
  loadCustomScenePresets,
  loadHudPosition,
  loadPlaySettings,
  mapHudModeToHudState,
  parseFullPlayBackup,
  resetStats,
  resolveStreamDimensions,
  sanitizeStreamResolution,
  saveCustomScenePresets,
  saveHudPosition,
  savePlaySettings,
  snapScaleOption,
} from './play_settings.js';
import {
  buildClipboardFileDownloadUrl,
  disconnectAllHostSessions,
  fetchWebRtcConfig,
  normalizeHostDisplays,
  normalizeServerCapabilities,
  WebRtcStreamSession,
} from './webrtc_session.js';
import { ReconnectController } from './reconnect_controller.js';
import { StreamInputHandler } from './input_handler.js';
import { WebGlVideoRenderer } from './webgl_renderer.js';

const isCoarsePointer = typeof window !== 'undefined' && Boolean(window.matchMedia?.('(pointer: coarse)').matches);
const isSafariBrowser =
  typeof navigator !== 'undefined' &&
  /Safari/i.test(navigator.userAgent || '') &&
  !/Chrome|Chromium|CriOS|Edg|OPR|Firefox|FxiOS/i.test(navigator.userAgent || '');

const serverConfig = reactive({
  hostName: '',
  platform: '',
  apps: [],
  codecs: ['hevc', 'h264'],
  displays: [],
  hostCursor: true,
  activeSessions: 0,
  runningAppId: 0,
  runningAppName: '',
  sessions: [],
  activeResolution: null,
  micEnabled: false,
  clipboardEnabled: false,
  clipboardBlobSupported: false,
  defaultPacketsize: 1200,
  iceServers: [],
  hasTurnRelay: false,
  capabilities: normalizeServerCapabilities(),
});

const isMacHost = computed(() => !serverConfig.platform || isMacHostPlatform(serverConfig.platform));

const form = reactive(createDefaultPlayForm({ isCoarsePointer }));

const loadingConfig = ref(true);
const connecting = ref(false);
const disconnectingAll = ref(false);
const multiSessionResizeLocked = ref(false);
const isStreaming = ref(false);
const connectionState = ref('new');
const connectionLost = ref(false);
const reconnecting = ref(false);
const reconnectState = reactive({
  status: 'idle',
  attempt: 0,
  maxAttempts: 5,
  countdownSec: 0,
  lastError: '',
});
const errorMsg = ref('');
const warningMsg = ref('');
const hudState = ref('expanded'); // 'expanded' | 'compact' | 'icon'
const hudEdgeHidden = ref(false);
const hudConfig = reactive(loadHudConfig(undefined, { isTouch: isCoarsePointer }));
const hudPos = reactive({
  custom: false,
  x: 0,
  y: 10,
  rx: undefined,
  ry: undefined,
  dock: 'none',
  orientations: null,
});

const adaptiveResState = reactive({
  scaled: false,
  width: 0,
  height: 0,
  baseWidth: 0,
  baseHeight: 0,
});

const playThemeVars = computed(() => buildPlayThemeVars(hudConfig));

watch(
  hudConfig,
  () => {
    saveHudConfig(hudConfig);
    nextTick(() => {
      clampHudPosition();
    });
  },
  { deep: true }
);

function resetHudConfig() {
  applyHudPreset(hudConfig, isCoarsePointer ? 'mobile' : 'full', { includeTheme: true });
}

function clampHudPosition() {
  hudBarRef.value?.clampPosition?.();
}

function setHudState(nextState) {
  hudState.value = nextState;
  if (nextState !== 'expanded') {
    hudKeysOpen.value = false;
    releaseStickyModsOnly();
  }
  nextTick(() => {
    clampHudPosition();
  });
}

function onSaveHudPosition(payload) {
  const orientation = payload?.orientation || getViewportOrientation(windowSize.width, windowSize.height);
  saveHudPosition(hudPos, { orientation });
}

function resetHudPosition() {
  const orientation = getViewportOrientation(windowSize.width, windowSize.height);
  hudPos.custom = false;
  hudPos.x = 0;
  hudPos.y = 10;
  hudPos.rx = undefined;
  hudPos.ry = undefined;
  hudPos.dock = 'none';
  if (hudPos.orientations && typeof hudPos.orientations === 'object') {
    delete hudPos.orientations[orientation];
  }
  saveHudPosition(hudPos, { orientation });
}

const touchRipples = ref([]);
let nextTouchRippleId = 1;

function pushTouchRipple(fb) {
  if (!fb || !Number.isFinite(fb.x) || !Number.isFinite(fb.y)) return;
  const id = nextTouchRippleId++;
  const kind = fb.kind === 'longpress' ? 'longpress' : 'down';
  touchRipples.value.push({ id, x: fb.x, y: fb.y, kind });
  if (touchRipples.value.length > 6) {
    touchRipples.value.shift();
  }
  setTimeout(() => {
    touchRipples.value = touchRipples.value.filter((r) => r.id !== id);
  }, kind === 'longpress' ? 520 : 340);
}

const hudToast = ref('');
const activeDrawer = ref(null); // null | 'settings' | 'files' | 'hud'
const drawerOpen = computed(() => activeDrawer.value === 'settings');
const fileDrawerOpen = computed(() => activeDrawer.value === 'files');
const hudCustomizerOpen = computed(() => activeDrawer.value === 'hud');
const activeFileUploads = ref(0);
const fileDefaultDirLabel = ref('~/Downloads/lumen/webplay');
const stageDragActive = ref(false);
let stageDragDepth = 0;
const showPerfOverlay = ref(false);
const hudKeysOpen = ref(false);
const softKeyboardOpen = ref(false);
const keyboardLiftY = ref(0);
const isPinchingViewport = ref(false);
const isViewportResetting = ref(false);
let viewportResetTimer = null;
const viewport = reactive({ scale: 1, panX: 0, panY: 0 });
const liveBitrateMbps = ref(20);
const liveScale = ref(1.0);
const scaleUpdating = ref(false);
const abrPulse = ref(false);
const micMuted = ref(false);
const hasActiveMic = ref(false);
const hostCursorEnabled = ref(true);
const { t } = useI18n();
const localCursorCss = ref('auto');
const cursorShapeCache = createCursorShapeCache(64);
const localCursorSupported = supportsLocalCursorMode();
const effectiveCursorMode = computed(() => {
  if (!serverConfig.capabilities.localCursor) {
    return CURSOR_MODE_REMOTE;
  }
  return resolveEffectiveCursorMode({
    mode: form.cursorMode,
    mouseMode: form.mouseMode,
    pointerLocked: isPointerLocked.value,
  });
});
const stageCursorStyle = computed(() =>
  !customButtonsEditing.value &&
  serverConfig.capabilities.localCursor &&
  effectiveCursorMode.value === CURSOR_MODE_LOCAL
    ? { '--play-synced-cursor': localCursorCss.value }
    : {},
);
const activeDisplayIndex = ref(-1);
const displaysRefreshing = ref(false);
let displayRefreshTimer = null;
let displayRefreshFallbackTimer = null;
let displayRefreshPending = false;
let displayRefreshSeq = 0;
const stickyMods = reactive({ cmd: false, ctrl: false, alt: false, shift: false });
const isFullscreen = ref(false);
const isPointerLocked = ref(false);
const webglActive = ref(false);
const negotiated = ref(null);

const windowSize = reactive({
  width: typeof window !== 'undefined' ? window.innerWidth : 1920,
  height: typeof window !== 'undefined' ? window.innerHeight : 1080,
  dpr: typeof window !== 'undefined' ? (window.devicePixelRatio || 1) : 1,
});

const stats = reactive(createInitialStats());

const playRootRef = ref(null);
const stageRef = ref(null);
const viewportRef = ref(null);
const videoRef = ref(null);
const portraitSplitTopInsetPx = ref(PORTRAIT_SPLIT_TOP_OFFSET_PX);
const canvasRef = ref(null);
const hudBarRef = ref(null);
const quickDrawerRef = ref(null);
const fileDrawerRef = ref(null);
const hudCustomizerRef = ref(null);
const customOverlayRef = ref(null);
const statusOverlaysRef = ref(null);
const hadSavedCustomButtons = (() => {
  try {
    return Boolean(typeof localStorage !== 'undefined' && localStorage.getItem(CUSTOM_BUTTONS_STORAGE_KEY));
  } catch {
    return false;
  }
})();
const customButtonsState = reactive(loadCustomButtonsState({ isTouch: isCoarsePointer }));
const customButtonsEditing = ref(false);
const activeSession = shallowRef(null);
const softKeyboardRef = ref(null);

let softKbComposing = false;
let lastTouchAnchorY = typeof window !== 'undefined' ? Math.round(window.innerHeight * 0.5) : 400;
let keyboardAnchorY = lastTouchAnchorY;
let baselineViewportHeight = typeof window !== 'undefined' ? window.innerHeight : 1080;
let pinchResetTimer = null;
let kbFallbackTimer = null;
let abrPulseTimer = null;
let backgroundFpsTimer = null;
let activeBackgroundFpsCap = 0;
const BACKGROUND_FPS_DEBOUNCE_MS = 800;
const isWindowFocused = ref(typeof document === 'undefined' ? true : document.hasFocus());

let session = null;
let inputHandler = null;
let webglRenderer = null;
let wakeLockSentinel = null;
let toastTimer = null;
let resizeTimer = null;
let orientationTimer = null;
let scaleUpdateTimer = null;
let defaultThemeColor = '#0f172a';
let defaultViewportContent = '';
let userInitiatedDisconnect = false;
let isUnmounted = false;

const clipboardController = new PlayClipboardController({
  isStreaming: () => isStreaming.value,
  isEnabled: () => Boolean(form.enableClipboard),
  isCustomButtonsEditing: () => customButtonsEditing.value,
  getSession: () => session,
  getInputHandler: () => inputHandler,
  getHostPlatform: () => serverConfig.platform || 'macos',
  onToast: showHudToast,
});

const apps = computed(() => serverConfig.apps || []);
const availableCodecs = computed(() => serverConfig.codecs || ['h264']);

const isPortraitSplitViewport = computed(
  () => Boolean(form.portraitSplitLayout) && windowSize.width < windowSize.height
);

const isPortraitSplitActive = computed(() => isStreaming.value && isPortraitSplitViewport.value);

const windowResolution = computed(() =>
  computeWindowResolution(windowSize.width, windowSize.height, windowSize.dpr, {
    portraitSplit: isPortraitSplitViewport.value,
    topInsetPx: portraitSplitTopInsetPx.value,
  })
);

const currentStreamResolution = computed(() => {
  const w = stats.videoWidth || negotiated.value?.width || 0;
  const h = stats.videoHeight || negotiated.value?.height || 0;
  return w > 0 && h > 0 ? { width: w, height: h } : null;
});

function measurePortraitSplitTopInset() {
  if (typeof window === 'undefined' || !viewportRef.value || !isPortraitSplitActive.value) {
    portraitSplitTopInsetPx.value = PORTRAIT_SPLIT_TOP_OFFSET_PX;
    return;
  }
  const padTop = Number.parseFloat(window.getComputedStyle(viewportRef.value).paddingTop);
  portraitSplitTopInsetPx.value =
    Number.isFinite(padTop) && padTop > 0 ? Math.round(padTop) : PORTRAIT_SPLIT_TOP_OFFSET_PX;
}

function syncWindowMetrics() {
  if (typeof window === 'undefined') return;
  windowSize.width = window.innerWidth || 1920;
  windowSize.height = window.innerHeight || 1080;
  windowSize.dpr = window.devicePixelRatio || 1;
  measurePortraitSplitTopInset();
}

function buildStreamingViewportContent(baseContent) {
  const tokens = String(baseContent || 'width=device-width, initial-scale=1.0, viewport-fit=cover')
    .split(',')
    .map((part) => part.trim())
    .filter(Boolean)
    .filter((part) => !/^maximum-scale\s*=/i.test(part) && !/^user-scalable\s*=/i.test(part));
  tokens.push('maximum-scale=1.0', 'user-scalable=no');
  return tokens.join(', ');
}

function applyStreamingDocumentChrome(streaming) {
  if (typeof document === 'undefined') return;
  document.documentElement.classList.toggle('play-streaming-active', Boolean(streaming));
  document.body?.classList.toggle('play-streaming-active', Boolean(streaming));
  const themeMeta = document.querySelector('meta[name="theme-color"]');
  if (themeMeta) {
    if (streaming) {
      const current = themeMeta.getAttribute('content');
      if (current && current !== '#000000') {
        defaultThemeColor = current;
      }
      themeMeta.setAttribute('content', '#000000');
    } else {
      themeMeta.setAttribute('content', defaultThemeColor || '#0f172a');
    }
  }
  const viewportMeta = document.querySelector('meta[name="viewport"]');
  if (viewportMeta) {
    if (streaming) {
      const current = viewportMeta.getAttribute('content') || '';
      if (!defaultViewportContent && current) {
        defaultViewportContent = current;
      }
      viewportMeta.setAttribute('content', buildStreamingViewportContent(defaultViewportContent || current));
    } else if (defaultViewportContent) {
      viewportMeta.setAttribute('content', defaultViewportContent);
    }
  }
}

watch(isStreaming, (streaming) => {
  applyStreamingDocumentChrome(streaming);
});

function maybeResizeForCurrentWindow({ force = false } = {}) {
  if (!isStreaming.value || !session || softKeyboardOpen.value || multiSessionResizeLocked.value) {
    return;
  }
  syncWindowMetrics();
  const target = windowResolution.value;
  const curW = negotiated.value?.width || stats.videoWidth || 0;
  const curH = negotiated.value?.height || stats.videoHeight || 0;
  if (Math.abs(target.width - curW) < 4 && Math.abs(target.height - curH) < 4) {
    return;
  }
  if (!force && !form.dynamicResize) {
    return;
  }
  session.requestResize(target.width, target.height);
}

watch(
  [isPortraitSplitActive, isStreaming],
  ([active, streaming], [wasActive, wasStreaming]) => {
    updateKeyboardLift(false);
    nextTick(() => {
      measurePortraitSplitTopInset();
      if (webglRenderer) {
        webglRenderer.syncSize(true);
        webglRenderer.renderOnce();
      }
      if (!streaming || !session || multiSessionResizeLocked.value || softKeyboardOpen.value) {
        return;
      }
      if (!wasStreaming) {
        if (active) {
          const target = windowResolution.value;
          const curW = negotiated.value?.width || stats.videoWidth || 0;
          const curH = negotiated.value?.height || stats.videoHeight || 0;
          const isFullPortraitStream =
            curW > 0 && curH > curW && curH / curW > (target.height / Math.max(1, target.width)) * 1.15;
          if (form.resolution === 'window' || isFullPortraitStream) {
            maybeResizeForCurrentWindow({ force: true });
          }
        }
        return;
      }
      if (active === wasActive) return;
      const shouldForceAdapt = active || form.resolution === 'window';
      clearTimeout(resizeTimer);
      resizeTimer = setTimeout(() => {
        maybeResizeForCurrentWindow({ force: shouldForceAdapt });
      }, 180);
    });
  }
);

const videoStyle = computed(() => {
  if (form.scaleMode !== 'native') {
    return {
      objectFit: form.videoFitMode || 'contain',
    };
  }
  const vw = stats.videoWidth || negotiated.value?.width || 0;
  const vh = stats.videoHeight || negotiated.value?.height || 0;
  if (!vw || !vh) return {};
  const dpr = Number(windowSize.dpr) || 1;
  const cssW = vw / dpr;
  const cssH = vh / dpr;
  if (isPortraitSplitActive.value) {
    return {
      width: `${cssW}px`,
      height: cssW > windowSize.width ? 'auto' : `${cssH}px`,
      maxWidth: '100%',
      maxHeight: '58%',
    };
  }
  return {
    width: `${cssW}px`,
    height: `${cssH}px`,
    maxWidth: '100%',
    maxHeight: '100%',
  };
});

const VIEWPORT_RESET_FALLBACK_MS = 280;

const viewportTransform = computed(() => {
  const tx = Math.round(viewport.panX * 10) / 10;
  const ty = Math.round((viewport.panY + keyboardLiftY.value) * 10) / 10;
  const sc = Math.round(viewport.scale * 1000) / 1000;
  const hasOffset = tx !== 0 || ty !== 0 || Math.abs(sc - 1) >= 0.005;
  return { tx, ty, sc, hasOffset };
});

const isViewportTransformActive = computed(
  () => isPinchingViewport.value || viewportTransform.value.hasOffset
);

function finishViewportReset() {
  clearTimeout(viewportResetTimer);
  viewportResetTimer = null;
  isViewportResetting.value = false;
}

function onViewportTransitionEnd(e) {
  if (e.target === e.currentTarget && e.propertyName === 'transform' && isViewportResetting.value) {
    finishViewportReset();
  }
}

watch(
  () => viewportTransform.value.hasOffset,
  (active, wasActive) => {
    if (wasActive && !active && !isPinchingViewport.value && isStreaming.value && !connectionLost.value) {
      isViewportResetting.value = true;
      clearTimeout(viewportResetTimer);
      viewportResetTimer = setTimeout(finishViewportReset, VIEWPORT_RESET_FALLBACK_MS);
    } else if (active && isViewportResetting.value) {
      finishViewportReset();
    }
  }
);

const isStatsUiVisible = computed(
  () =>
    isStreaming.value &&
    (showPerfOverlay.value ||
      (!hudEdgeHidden.value && hudState.value !== 'icon' && hasAnyVisibleStat(hudConfig)))
);

const isStatsAbrActive = computed(() => Boolean(form.enableAbr || form.enableAdaptiveResolution));

watch(
  [isStatsUiVisible, isStatsAbrActive, () => form.jitterMode],
  ([uiVisible, abrActive, jitterMode]) => {
    if (session && !session.closed) {
      session.setStatsPollingMode({ uiVisible, abrActive, jitterMode });
    }
  },
  { immediate: true }
);

const viewportStyle = computed(() => {
  const { tx, ty, sc, hasOffset } = viewportTransform.value;
  if (!hasOffset) {
    return {};
  }
  return {
    transform: `translate3d(${tx}px, ${ty}px, 0) scale(${sc})`,
    transformOrigin: '50% 50%',
  };
});

const logicalPreview = computed(() => {
  const dim = resolveDimensions();
  return computeLogicalResolution(dim.width, dim.height, form.scale);
});

const liveLogicalPreview = computed(() => {
  const w = negotiated.value?.width || stats.videoWidth || 0;
  const h = negotiated.value?.height || stats.videoHeight || 0;
  const scale = Number(liveScale.value) || 1.0;
  if (w <= 0 || h <= 0 || scale <= 1.001) return null;
  return computeLogicalResolution(w, h, scale);
});

const isExactOneToOne = computed(() => {
  if (!stats.videoWidth || !stats.renderWidth) return false;
  return Math.abs(stats.videoWidth - stats.renderWidth) <= 1 && Math.abs(stats.videoHeight - stats.renderHeight) <= 1;
});

const negotiatedSummary = computed(() => {
  if (!negotiated.value) return '';
  const n = negotiated.value;
  const ren = stats.renderWidth > 0 ? ` | render ${stats.renderWidth}×${stats.renderHeight} (${windowSize.dpr}× DPR)` : '';
  const hidpi = liveScale.value > 1.005 ? ` · ${formatScaleLabel(liveScale.value)} HiDPI` : '';
  const mode = webglActive.value ? 'WebGL2' : 'Native';
  return `${(n.codec || '').toUpperCase()} ${stats.videoWidth || n.width}×${stats.videoHeight || n.height} @ ${n.fps}fps${hidpi} (${mode}${ren})`;
});

function showHudToast(text) {
  hudToast.value = text;
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => {
    hudToast.value = '';
  }, 2200);
}

function resetDefaults() {
  const currentAppId = form.appid;
  Object.assign(form, createDefaultPlayForm({ isCoarsePointer }));
  form.appid = currentAppId;
  if (!serverConfig.micEnabled) form.enableMic = false;
  if (!serverConfig.clipboardEnabled) form.enableClipboard = false;
}

watch(
  form,
  () => {
    savePlaySettings(form);
  },
  { deep: true }
);

watch(
  () => form.videoFitMode,
  (mode) => {
    if (webglRenderer) {
      webglRenderer.setFitMode(mode || 'contain');
    }
  }
);

const customScenePresets = ref(loadCustomScenePresets());

function applyScenePreset(preset) {
  applyScenePresetToForm(form, preset, availableCodecs.value);
  const label = preset?.builtin && preset?.i18nKey ? t(preset.i18nKey) : (preset?.name || '');
  showHudToast(t('play.preset_applied_toast', { name: label }));
}

function saveScenePreset(name) {
  const created = createScenePresetFromForm(name, form);
  if (!created) return;
  customScenePresets.value = [...customScenePresets.value, created];
  saveCustomScenePresets(customScenePresets.value);
  showHudToast(t('play.preset_saved_toast', { name: created.name }));
}

function removeScenePreset(id) {
  const target = customScenePresets.value.find((p) => p.id === id);
  customScenePresets.value = deleteCustomScenePreset(customScenePresets.value, id);
  saveCustomScenePresets(customScenePresets.value);
  if (target) {
    showHudToast(t('play.preset_deleted_toast', { name: target.name }));
  }
}

function exportFullBackup() {
  const payload = exportFullPlayBackup({
    form,
    customPresets: customScenePresets.value,
    hudConfig,
    customButtons: customButtonsState,
  });
  try {
    const json = JSON.stringify(payload, null, 2);
    const blob = new Blob([json], { type: 'application/json' });
    const url = URL.createObjectURL(blob);
    const a = document.createElement('a');
    a.href = url;
    a.download = `lumen-play-backup-${new Date().toISOString().slice(0, 10)}.json`;
    document.body.appendChild(a);
    a.click();
    a.remove();
    URL.revokeObjectURL(url);
    showHudToast(t('play.backup_exported_toast'));
  } catch (_) {
    warningMsg.value = t('play.backup_import_failed');
  }
}

function importFullBackup(rawText) {
  const parsed = parseFullPlayBackup(rawText);
  if (!parsed.ok || !parsed.data) {
    warningMsg.value = t('play.backup_import_failed');
    return;
  }
  const currentAppId = form.appid;
  if (parsed.data.settings) {
    Object.assign(form, parsed.data.settings);
    form.appid = currentAppId;
    applyServerCapabilitiesToForm(form, serverConfig);
  }
  if (parsed.data.scenePresets) {
    customScenePresets.value = parsed.data.scenePresets;
    saveCustomScenePresets(customScenePresets.value);
  }
  if (parsed.data.hudConfig) {
    Object.assign(hudConfig, parsed.data.hudConfig);
    saveHudConfig(hudConfig);
  }
  if (parsed.data.customButtons) {
    Object.assign(customButtonsState, parsed.data.customButtons);
    saveCustomButtonsState(customButtonsState);
  }
  showHudToast(t('play.backup_imported_toast'));
}

watch(
  () => [
    form.mouseMode,
    form.reverseScroll,
    form.swapCtrlMeta,
    form.swapMouseButtons,
    form.touchMode,
    form.trackpadSensitivity,
    form.swapGamepadButtons,
  ],
  () => {
    if (inputHandler) {
      inputHandler.updateOptions({
        mouseMode: form.mouseMode,
        reverseScroll: form.reverseScroll,
        swapCtrlMeta: form.swapCtrlMeta,
        swapMouseButtons: form.swapMouseButtons,
        touchMode: form.touchMode,
        trackpadSensitivity: form.trackpadSensitivity,
        swapGamepadButtons: form.swapGamepadButtons,
      });
    }
  }
);

function resolveDimensions() {
  const activeRes =
    serverConfig.activeSessions > 0 &&
    serverConfig.activeResolution &&
    Number(serverConfig.activeResolution.width) > 0 &&
    Number(serverConfig.activeResolution.height) > 0
      ? serverConfig.activeResolution
      : null;
  return resolveStreamDimensions(form, windowResolution.value, activeRes);
}

async function loadConfig() {
  loadingConfig.value = true;
  errorMsg.value = '';
  try {
    const cfg = await fetchWebRtcConfig();
    serverConfig.hostName = typeof cfg.hostName === 'string' ? cfg.hostName.trim() : '';
    serverConfig.platform = typeof cfg.platform === 'string' ? cfg.platform.trim().toLowerCase() : '';
    serverConfig.capabilities = normalizeServerCapabilities(cfg);
    if (!hadSavedCustomButtons && serverConfig.platform) {
      customButtonsState.activeProfileId = getRecommendedProfileId(customButtonsState.profiles, {
        isTouch: isCoarsePointer,
        hostPlatform: serverConfig.platform,
      });
    }
    serverConfig.apps = Array.isArray(cfg.apps) ? cfg.apps : [];
    serverConfig.codecs = Array.isArray(cfg.codecs) && cfg.codecs.length > 0 ? cfg.codecs : ['h264'];
    const displaySnap = normalizeHostDisplays(cfg.displays, cfg.activeDisplayIndex);
    serverConfig.displays = displaySnap.displays;
    if (displaySnap.activeIndex >= 0) {
      activeDisplayIndex.value = displaySnap.activeIndex;
    } else if (!isStreaming.value) {
      activeDisplayIndex.value = -1;
    }
    serverConfig.hostCursor = cfg.hostCursor !== false;
    hostCursorEnabled.value = serverConfig.hostCursor;
    serverConfig.activeSessions = Number(cfg.activeSessions) || 0;
    serverConfig.runningAppId = Number(cfg.runningAppId) || 0;
    serverConfig.runningAppName = typeof cfg.runningAppName === 'string' ? cfg.runningAppName : '';
    serverConfig.sessions = Array.isArray(cfg.sessions) ? cfg.sessions : [];
    serverConfig.activeResolution =
      cfg.activeResolution &&
      typeof cfg.activeResolution === 'object' &&
      Number(cfg.activeResolution.width) > 0 &&
      Number(cfg.activeResolution.height) > 0
        ? {
            width: Number(cfg.activeResolution.width),
            height: Number(cfg.activeResolution.height),
            fps: Number(cfg.activeResolution.fps) || 0,
            scale: Number(cfg.activeResolution.scale) || 1.0,
          }
        : null;
    serverConfig.micEnabled = serverConfig.capabilities.mic;
    serverConfig.clipboardEnabled = serverConfig.capabilities.clipboard;
    serverConfig.clipboardBlobSupported = Boolean(cfg?.capabilities?.clipboardBlob);
    serverConfig.defaultPacketsize = Number(cfg.defaultPacketsize) || 1200;
    serverConfig.iceServers = Array.isArray(cfg.iceServers) ? cfg.iceServers : [];
    serverConfig.hasTurnRelay = Boolean(cfg.hasTurnRelay);

    applyServerCapabilitiesToForm(form, serverConfig);
  } catch (err) {
    errorMsg.value = err?.message || 'Failed to load WebRTC configuration';
  } finally {
    loadingConfig.value = false;
  }
}

function isHudElement(el) {
  if (!(el instanceof Node)) return false;
  return Boolean(
    hudBarRef.value?.containsNode?.(el) ||
      quickDrawerRef.value?.containsNode?.(el) ||
      fileDrawerRef.value?.containsNode?.(el) ||
      hudCustomizerRef.value?.containsNode?.(el) ||
      customOverlayRef.value?.containsNode?.(el) ||
      statusOverlaysRef.value?.containsNode?.(el)
  );
}

const clipboardFileOffer = ref(null);
const clipboardFileOfferCountdown = ref(10);
const clipboardFileOffersMuted = ref(false);
let clipboardFileOfferTimer = null;

function dismissClipboardFileOffer() {
  if (clipboardFileOfferTimer) {
    clearInterval(clipboardFileOfferTimer);
    clipboardFileOfferTimer = null;
  }
  clipboardFileOffer.value = null;
}

function muteClipboardFileOffers() {
  clipboardFileOffersMuted.value = true;
  dismissClipboardFileOffer();
  showHudToast(t('play.cb_file_offer_muted_toast'));
}

function handleIncomingClipboardFileOffer(offer) {
  if (!isStreaming.value || !form.enableClipboard || clipboardFileOffersMuted.value || !offer) {
    return;
  }
  dismissClipboardFileOffer();
  clipboardFileOffer.value = offer;
  clipboardFileOfferCountdown.value = 10;
  clipboardFileOfferTimer = setInterval(() => {
    clipboardFileOfferCountdown.value -= 1;
    if (clipboardFileOfferCountdown.value <= 0) {
      dismissClipboardFileOffer();
    }
  }, 1000);
}

function downloadClipboardFileOffer() {
  const offer = clipboardFileOffer.value;
  dismissClipboardFileOffer();
  if (!offer || !Array.isArray(offer.downloadableFiles) || offer.downloadableFiles.length === 0) {
    return;
  }
  const files = offer.downloadableFiles;
  showHudToast(t('play.cb_file_offer_downloading', { count: files.length }));
  files.forEach((file, idx) => {
    const trigger = () => {
      const a = document.createElement('a');
      a.href = buildClipboardFileDownloadUrl(offer.id, file.index, offer.legacy);
      a.download = file.name || `file-${file.index}`;
      a.rel = 'noopener';
      a.style.display = 'none';
      document.body.appendChild(a);
      a.click();
      document.body.removeChild(a);
    };
    if (idx === 0) {
      trigger();
    } else {
      setTimeout(trigger, idx * 180);
    }
  });
}

function syncClipboardToHost(explicit = false) {
  return clipboardController.syncToHost(explicit);
}

function onWindowPaste(e) {
  clipboardController.onWindowPaste(e);
}

function onWindowCopy(e) {
  clipboardController.onWindowCopy(e);
}

function onWindowCut(e) {
  clipboardController.onWindowCut(e);
}

function onStageSelectOrDragStart(e) {
  if (!clipboardController.shouldGuardStageEvent(e.target)) return;
  if (stageRef.value && stageRef.value.contains(e.target) && !isHudElement(e.target)) {
    e.preventDefault();
  }
}

function onStreamingGesture(e) {
  if (!isStreaming.value) return;
  e.preventDefault();
}

function onStreamingMultiTouchMove(e) {
  if (!isStreaming.value) return;
  if (e.touches && e.touches.length > 1) {
    e.preventDefault();
  }
}

function onStreamingPinchWheel(e) {
  if (!isStreaming.value || !e.ctrlKey) return;
  e.preventDefault();
}

function onStreamingFocusOut(e) {
  if (!isStreaming.value || typeof window === 'undefined') return;
  const target = e.target;
  if (!(target instanceof HTMLElement) || target === softKeyboardRef.value) return;
  const tag = target.tagName;
  if (tag !== 'INPUT' && tag !== 'SELECT' && tag !== 'TEXTAREA') return;
  requestAnimationFrame(() => {
    if (!isStreaming.value) return;
    if (window.scrollX !== 0 || window.scrollY !== 0) {
      window.scrollTo(0, 0);
    }
  });
}

function onWindowPointerDown() {
  clipboardController.onWindowPointerDown();
}

function clearBackgroundFpsTimer() {
  clearTimeout(backgroundFpsTimer);
  backgroundFpsTimer = null;
}

function applyBackgroundFpsCap(targetCap) {
  if (!isStreaming.value || !session) return;
  const normalized = Math.max(0, Math.round(Number(targetCap) || 0));
  if (normalized === activeBackgroundFpsCap) return;
  if (session.setFpsCap(normalized)) {
    activeBackgroundFpsCap = normalized;
  }
}

function syncBackgroundFpsCap({ immediate = false } = {}) {
  clearBackgroundFpsTimer();
  if (!isStreaming.value || !session) {
    activeBackgroundFpsCap = 0;
    return;
  }
  const isHidden = typeof document !== 'undefined' && document.visibilityState === 'hidden';
  const desiredCap = computeEffectiveBackgroundFpsCap({
    mode: form.backgroundFpsMode,
    backgroundFps: form.backgroundFps,
    streamFps: negotiated.value?.fps || form.fps,
    isHidden,
    hasFocus: isWindowFocused.value,
  });

  if (desiredCap === 0) {
    applyBackgroundFpsCap(0);
    return;
  }
  if (immediate || activeBackgroundFpsCap > 0) {
    applyBackgroundFpsCap(desiredCap);
    return;
  }
  backgroundFpsTimer = setTimeout(() => {
    backgroundFpsTimer = null;
    if (!isStreaming.value || !session || isUnmounted) return;
    const stillHidden = typeof document !== 'undefined' && document.visibilityState === 'hidden';
    const confirmedCap = computeEffectiveBackgroundFpsCap({
      mode: form.backgroundFpsMode,
      backgroundFps: form.backgroundFps,
      streamFps: negotiated.value?.fps || form.fps,
      isHidden: stillHidden,
      hasFocus: isWindowFocused.value,
    });
    applyBackgroundFpsCap(confirmedCap);
  }, BACKGROUND_FPS_DEBOUNCE_MS);
}

watch(
  () => [form.backgroundFpsMode, form.backgroundFps],
  () => {
    syncBackgroundFpsCap({ immediate: true });
  }
);

function applyAudioMute(muted) {
  const nextMuted = Boolean(muted);
  if (session) {
    session.setAudioMuted(nextMuted);
  } else if (videoRef.value) {
    videoRef.value.muted = nextMuted;
  }
}

function onWindowFocus() {
  isWindowFocused.value = true;
  clipboardController.onFocusSync();
  if (isStreaming.value && form.muteOnFocusLoss) {
    applyAudioMute(form.muteAudio);
  }
  if (isStreaming.value && form.keepAwake && !wakeLockSentinel) {
    acquireWakeLock();
  }
  syncBackgroundFpsCap({ immediate: true });
}

function onWindowBlur() {
  isWindowFocused.value = false;
  clipboardController.cancelPendingPaste();
  if (isStreaming.value && form.muteOnFocusLoss) {
    applyAudioMute(true);
  }
  syncBackgroundFpsCap();
}

async function acquireWakeLock() {
  if (!form.keepAwake || !isStreaming.value || isUnmounted || !navigator.wakeLock?.request) return;
  try {
    const sentinel = await navigator.wakeLock.request('screen');
    if (!isStreaming.value || !form.keepAwake || isUnmounted) {
      try {
        await sentinel.release();
      } catch (_) {}
      return;
    }
    wakeLockSentinel = sentinel;
    sentinel.addEventListener('release', () => {
      if (wakeLockSentinel === sentinel) {
        wakeLockSentinel = null;
      }
    });
  } catch (_) {}
}

async function releaseWakeLock() {
  if (wakeLockSentinel) {
    try {
      await wakeLockSentinel.release();
    } catch (_) {}
    wakeLockSentinel = null;
  }
}

async function startStream(opts = {}) {
  const isReconnect = Boolean(opts?.isReconnect);
  if (connecting.value || (!isReconnect && isStreaming.value)) {
    return { ok: false, error: 'Stream is already connecting' };
  }
  if (!isReconnect) {
    reconnectController.cancel();
    errorMsg.value = '';
    warningMsg.value = '';
    connectionLost.value = false;
    userInitiatedDisconnect = false;
  } else {
    warningMsg.value = '';
  }
  connecting.value = true;
  connectionState.value = 'connecting';

  syncWindowMetrics();
  const resolvedDim = resolveDimensions();
  const { width, height } = resolvedDim;

  // Unlock video audio directly on user gesture
  if (videoRef.value) {
    videoRef.value.playsInline = true;
    videoRef.value.muted = Boolean(form.muteAudio);
    videoRef.value.volume = Math.max(0, Math.min(1, Number(form.volume) / 100));
  }

  const newSession = new WebRtcStreamSession({
    onStateChange: (state) => {
      if (session !== newSession) return;
      connectionState.value = state;
      if (state === 'connected') {
        connectionLost.value = false;
        reconnectController.onConnected();
      } else if (state === 'disconnected' && isStreaming.value && !userInitiatedDisconnect) {
        reconnectController.onDisconnected();
      } else if ((state === 'failed' || state === 'closed') && isStreaming.value && !userInitiatedDisconnect) {
        handleUnexpectedDisconnect(`WebRTC connection ${state}`);
      }
    },
    onChannelClose: (channelName) => {
      if (session !== newSession) return;
      if (channelName === 'control' && isStreaming.value && !userInitiatedDisconnect) {
        handleUnexpectedDisconnect('Control channel closed');
      }
    },
    onStats: (s) => {
      applySessionStats(stats, s);
    },
    getRenderDimensions: () => (webglActive.value && webglRenderer ? webglRenderer.getRenderDimensions() : null),
    onClipboardText: (text, token) => clipboardController.handleIncomingText(text, token),
    onClipboardPng: (base64, token) => clipboardController.handleIncomingPng(base64, token),
    onClipboardPngBlob: (blob, token) => clipboardController.handleIncomingPngBlob(blob, token),
    onClipboardFileOffer: (offer) => handleIncomingClipboardFileOffer(offer),
    onResized: (msg) => {
      clearTimeout(scaleUpdateTimer);
      scaleUpdateTimer = null;
      const wasScaleUpdating = scaleUpdating.value;
      scaleUpdating.value = false;
      const prevScale = liveScale.value;
      const hasScale = typeof msg?.scale === 'number' && msg.scale >= 1.0 && msg.scale <= 2.0;
      if (msg?.ok) {
        multiSessionResizeLocked.value = false;
        adaptiveResState.scaled = false;
        if (negotiated.value) {
          const next = { ...negotiated.value };
          if (msg.width > 0 && msg.height > 0) {
            next.width = msg.width;
            next.height = msg.height;
          }
          if (hasScale) {
            next.scale = msg.scale;
          }
          negotiated.value = next;
        }
        if (hasScale) {
          const snapped = snapScaleOption(msg.scale);
          liveScale.value = snapped;
          form.scale = snapped;
        }
        const scaleChanged = hasScale && Math.abs(msg.scale - prevScale) >= 0.005;
        if (scaleChanged || wasScaleUpdating) {
          const w = msg.width || negotiated.value?.width || 0;
          const h = msg.height || negotiated.value?.height || 0;
          showHudToast(`HiDPI: ${formatScaleLabel(liveScale.value)}${w > 0 && h > 0 ? ` (${w}×${h})` : ''}`);
        } else if (msg.width > 0 && msg.height > 0) {
          showHudToast(`Resized: ${msg.width}×${msg.height}`);
        }
      } else {
        if (hasScale) {
          const snapped = snapScaleOption(msg.scale);
          liveScale.value = snapped;
          form.scale = snapped;
        }
        if (msg?.reason === 'multi_session') {
          multiSessionResizeLocked.value = true;
          if (manualResizePending || wasScaleUpdating) {
            showHudToast(t('play.multi_session_resize_skipped'));
          }
        } else if (wasScaleUpdating) {
          showHudToast('HiDPI switch failed (virtual display off or multi-session)');
        } else if (manualResizePending) {
          showHudToast(t('play.resize_failed_toast'));
        }
        manualResizePending = false;
      }
    },
    onBitrateChanged: (msg) => {
      if (msg?.bitrateKbps > 0) {
        liveBitrateMbps.value = Math.max(1, Math.round(msg.bitrateKbps / 1000));
        if (msg.reason) {
          abrPulse.value = true;
          clearTimeout(abrPulseTimer);
          abrPulseTimer = setTimeout(() => {
            abrPulse.value = false;
          }, 1200);
        }
      }
    },
    onAbrChanged: (msg) => {
      if (typeof msg?.enabled === 'boolean') {
        form.enableAbr = msg.enabled;
      }
    },
    onAdaptiveResolutionChanged: (msg) => {
      if (typeof msg?.enabled === 'boolean') {
        form.enableAdaptiveResolution = msg.enabled;
      }
      if (typeof msg?.scaled === 'boolean') {
        const wasScaled = adaptiveResState.scaled;
        adaptiveResState.scaled = msg.scaled;
        adaptiveResState.width = msg.width || 0;
        adaptiveResState.height = msg.height || 0;
        adaptiveResState.baseWidth = msg.baseWidth || 0;
        adaptiveResState.baseHeight = msg.baseHeight || 0;
        if (msg.scaled && msg.width > 0 && msg.height > 0 && msg.baseWidth > 0 && msg.baseHeight > 0) {
          showHudToast(
            t('play.adaptive_resolution_scaled', {
              w: msg.width,
              h: msg.height,
              bw: msg.baseWidth,
              bh: msg.baseHeight,
            }),
          );
        } else if (wasScaled && !msg.scaled && msg.width > 0 && msg.height > 0) {
          showHudToast(t('play.adaptive_resolution_restored', { w: msg.width, h: msg.height }));
        }
      }
    },
    onDisplaySwitched: (msg) => {
      if (typeof msg?.index === 'number') {
        activeDisplayIndex.value = msg.index;
        const matched = serverConfig.displays.find((d) => d.index === msg.index);
        const suffix = matched?.label ? ` (${matched.label})` : '';
        showHudToast(`Display #${msg.index + 1}${suffix}`);
        scheduleDisplayRefresh(700);
      }
    },
    onDisplaysChanged: (msg) => {
      if (session !== newSession) return;
      clearTimeout(displayRefreshFallbackTimer);
      displayRefreshFallbackTimer = null;
      displayRefreshPending = false;
      displaysRefreshing.value = false;
      applyHostDisplaysSnapshot(msg?.displays, msg?.activeIndex);
    },
    onChannelReady: (label) => {
      if (session !== newSession) return;
      if (label === 'control') {
        cursorShapeCache.clear();
        localCursorCss.value = 'auto';
        activeBackgroundFpsCap = 0;
        if (serverConfig.capabilities.localCursor) {
          newSession.setCursorMode(
            effectiveCursorMode.value,
            effectiveCursorMode.value === CURSOR_MODE_LOCAL && localCursorSupported,
          );
        }
        syncBackgroundFpsCap({ immediate: true });
        newSession.setStatsPollingMode({
          uiVisible: isStatsUiVisible.value,
          abrActive: isStatsAbrActive.value,
          jitterMode: form.jitterMode,
        });
        refreshHostDisplays();
        scheduleDisplayRefresh(1500);
      }
    },
    onHostCursorChanged: (msg) => {
      if (typeof msg?.enabled === 'boolean') {
        hostCursorEnabled.value = msg.enabled;
      }
    },
    onCursorModeChanged: (msg) => {
      if (typeof msg?.hostCursor === 'boolean') {
        hostCursorEnabled.value = msg.hostCursor;
      }
      if (msg?.mode === CURSOR_MODE_REMOTE) {
        cursorShapeCache.clear();
        localCursorCss.value = 'auto';
      }
    },
    onCursorShape: (msg) => {
      if (session !== newSession || effectiveCursorMode.value !== CURSOR_MODE_LOCAL) return;
      const applied = cursorShapeCache.applyMessage(msg);
      if (applied) {
        localCursorCss.value = applied.cssValue;
      }
    },
    onAutoplayMuted: () => {
      form.muteAudio = true;
      showHudToast('Muted for autoplay — tap volume to unmute');
    },
    onWarning: (msg) => {
      warningMsg.value = msg;
    },
    onError: (msg) => {
      if (session !== newSession) return;
      if (isStreaming.value) {
        if (!userInitiatedDisconnect) {
          handleUnexpectedDisconnect(msg);
        }
        showHudToast(msg);
      } else {
        errorMsg.value = msg;
      }
    },
  });
  session = newSession;
  activeSession.value = newSession;

  try {
    // Refresh ephemeral TURN credentials when TURN is configured so long-open tabs never use expired tokens.
    let activeIceServers = serverConfig.iceServers;
    let activeHasTurn = serverConfig.hasTurnRelay;
    if (activeHasTurn) {
      try {
        const freshCfg = await fetchWebRtcConfig();
        if (Array.isArray(freshCfg?.iceServers)) {
          activeIceServers = freshCfg.iceServers;
          serverConfig.iceServers = activeIceServers;
          activeHasTurn = Boolean(freshCfg.hasTurnRelay);
          serverConfig.hasTurnRelay = activeHasTurn;
        }
      } catch (_) {
        // Fall back to cached ICE config if refresh fails transiently.
      }
    }

    if (isUnmounted || session !== newSession) return { ok: false, error: 'Session cancelled' };

    const { bitrateMbps, options: connectOptions } = buildConnectOptions(form, serverConfig, {
      width,
      height,
      iceServers: activeIceServers,
      hasTurnRelay: activeHasTurn,
    });
    connectOptions.clipboardBlob = serverConfig.clipboardBlobSupported;
    liveBitrateMbps.value = bitrateMbps;
    const result = await newSession.connect(connectOptions, videoRef.value);

    if (!result || isUnmounted || session !== newSession) {
      if (result && (isUnmounted || session !== newSession)) {
        await newSession.disconnect({ beacon: false, notifyServer: true }).catch(() => {});
      }
      return { ok: false, error: 'Session cancelled' };
    }
    negotiated.value = result.negotiated;
    liveScale.value = snapScaleOption(result.negotiated?.scale ?? form.scale);
    scaleUpdating.value = false;
    isStreaming.value = true;
    activeBackgroundFpsCap = 0;
    syncBackgroundFpsCap({ immediate: true });
    connectionLost.value = false;
    const adoptedActiveResolution =
      Boolean(resolvedDim.lockedToActive) ||
      (result.negotiated?.width > 0 &&
        result.negotiated?.height > 0 &&
        (result.negotiated.width !== width || result.negotiated.height !== height));
    if (adoptedActiveResolution) {
      multiSessionResizeLocked.value = true;
      const nw = result.negotiated?.width || width;
      const nh = result.negotiated?.height || height;
      showHudToast(t('play.active_resolution_adopted_toast', { res: `${nw}×${nh}` }));
    }
    if (!isReconnect) {
      closeActiveDrawer('hud', { restoreFocus: false });
      hudState.value = mapHudModeToHudState(form.hudMode);
    }
    hasActiveMic.value = newSession.hasMic();
    micMuted.value = false;
    hudKeysOpen.value = false;
    if (form.keepAwake) {
      acquireWakeLock();
    }

    await nextTick();
    if (isUnmounted || session !== newSession || !isStreaming.value) {
      return { ok: false, error: 'Session cancelled' };
    }
    if (typeof window !== 'undefined') {
      window.scrollTo(0, 0);
    }
    viewport.scale = 1;
    viewport.panX = 0;
    viewport.panY = 0;
    keyboardLiftY.value = 0;
    syncWindowMetrics();
    baselineViewportHeight = Math.max(window.innerHeight, Math.round(window.visualViewport?.height || 0));
    clampHudPosition();
    stageRef.value?.focus();
    await newSession.ensureVideoPlayback();
    if (isUnmounted || session !== newSession || !isStreaming.value) {
      return { ok: false, error: 'Session cancelled' };
    }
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
      onShortcut: handleShortcut,
      onPasteShortcut: (e, combo) => clipboardController.handlePasteShortcut(e, combo),
      onCancelPaste: () => clipboardController.cancelPendingPaste(),
      onTouchAnchor: (pt) => {
        if (pt && Number.isFinite(pt.y)) {
          lastTouchAnchorY = pt.y;
        }
      },
      onTouchFeedback: pushTouchRipple,
      onViewportGesture: handleViewportGesture,
      getViewportScale: () => viewport.scale,
      options: {
        mouseMode: form.mouseMode,
        reverseScroll: form.reverseScroll,
        swapCtrlMeta: form.swapCtrlMeta,
        swapMouseButtons: form.swapMouseButtons,
        touchMode: form.touchMode,
        trackpadSensitivity: form.trackpadSensitivity,
        enableGamepad: form.enableGamepad,
        swapGamepadButtons: form.swapGamepadButtons,
      },
    });
    inputHandler.attach();

    if (!isReconnect && form.displayMode === 'fullscreen' && !document.fullscreenElement) {
      toggleFullscreen();
    } else if (form.captureShortcuts === 'always' && navigator.keyboard?.lock) {
      navigator.keyboard.lock().catch(() => {});
    }
    return { ok: true };
  } catch (err) {
    const msg = err?.message || 'Failed to establish WebRTC session';
    if (session === newSession && !isUnmounted) {
      if (isReconnect) {
        await cleanupLocalSession({ beacon: false, notifyServer: false, keepStage: true });
      } else {
        errorMsg.value = msg;
        await cleanupLocalSession({ notifyServer: false });
      }
    }
    return { ok: false, error: msg };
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
    fitMode: form.videoFitMode || 'contain',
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

function toggleScaleMode() {
  form.scaleMode = form.scaleMode === 'native' ? 'fit' : 'native';
  showHudToast(form.scaleMode === 'native' ? '1:1 Native Pixels' : 'Fit Window');
  nextTick(() => {
    if (webglRenderer) {
      webglRenderer.syncSize();
      webglRenderer.renderOnce();
    }
  });
}

function toggleRenderer() {
  form.rendererMode = form.rendererMode === 'webgl' ? 'native' : 'webgl';
  if (form.rendererMode === 'webgl') {
    nextTick(() => {
      startRendererIfNeeded();
      showHudToast(webglActive.value ? 'Renderer: WebGL2 Crisp' : 'WebGL2 unavailable');
    });
  } else {
    stopRenderer();
    showHudToast('Renderer: Native <video>');
  }
}

function toggleAudioMute() {
  form.muteAudio = !form.muteAudio;
  applyAudioMute(form.muteAudio);
  showHudToast(form.muteAudio ? 'Audio Muted' : 'Audio Unmuted');
}

function onVolumeChange() {
  if (videoRef.value) {
    videoRef.value.volume = Math.max(0, Math.min(1, Number(form.volume) / 100));
    if (form.volume > 0 && form.muteAudio) {
      form.muteAudio = false;
      applyAudioMute(false);
    }
  }
}

function toggleMicMute() {
  if (!session) return;
  micMuted.value = !micMuted.value;
  session.setMicMuted(micMuted.value);
  showHudToast(micMuted.value ? 'Mic Muted' : 'Mic Live');
}

function restoreStageFocusAfterDrawerClose() {
  if (!isStreaming.value) return;
  if (document.activeElement instanceof HTMLElement && isEditableElement(document.activeElement)) {
    document.activeElement.blur();
  }
  stageRef.value?.focus({ preventScroll: true });
}

function setActiveDrawer(next, { restoreFocus = true } = {}) {
  const prev = activeDrawer.value;
  if (prev === next) return;
  activeDrawer.value = next;
  releaseAllSessionInputs();
  if (next === 'settings' && isStreaming.value) {
    refreshHostDisplays();
  }
  if (next === null && restoreFocus) {
    restoreStageFocusAfterDrawerClose();
  }
}

function toggleActiveDrawer(name) {
  setActiveDrawer(activeDrawer.value === name ? null : name);
}

function closeActiveDrawer(onlyName = null, opts = {}) {
  if (activeDrawer.value === null) return;
  if (onlyName && activeDrawer.value !== onlyName) return;
  setActiveDrawer(null, opts);
}

function toggleDrawer() {
  toggleActiveDrawer('settings');
}

function closeDrawer() {
  closeActiveDrawer('settings');
}

function toggleFileDrawer() {
  toggleActiveDrawer('files');
}

function openHudCustomizer() {
  if (isStreaming.value) {
    quickDrawerRef.value?.setActiveTab?.('toolbar');
    setActiveDrawer('settings');
    return;
  }
  setActiveDrawer('hud');
}

function toggleHudCustomizer() {
  toggleActiveDrawer('hud');
}

function closeHudCustomizer() {
  closeActiveDrawer('hud');
}

function closeFileDrawer() {
  closeActiveDrawer('files');
}

function hasDraggedFilesEvent(e) {
  const types = e.dataTransfer?.types;
  if (!types) return false;
  return Array.from(types).includes('Files');
}

function onStageDragEnter(e) {
  if (!hasDraggedFilesEvent(e)) return;
  stageDragDepth += 1;
  stageDragActive.value = true;
}

function onStageDragOver(e) {
  if (!hasDraggedFilesEvent(e)) return;
  if (e.dataTransfer) {
    e.dataTransfer.dropEffect = 'copy';
  }
  stageDragActive.value = true;
}

function onStageDragLeave(e) {
  if (!hasDraggedFilesEvent(e)) return;
  stageDragDepth = Math.max(0, stageDragDepth - 1);
  if (stageDragDepth === 0) {
    stageDragActive.value = false;
  }
}

function onStageDrop(e) {
  stageDragDepth = 0;
  stageDragActive.value = false;
  const files = e.dataTransfer?.files;
  if (files && files.length > 0) {
    fileDrawerRef.value?.enqueueFiles(files);
  }
}

function commitLiveBitrate(nextMbps) {
  const candidate =
    typeof nextMbps === 'number' && Number.isFinite(nextMbps)
      ? nextMbps
      : Number(liveBitrateMbps.value);
  const mbps = Math.max(BITRATE_MIN_MBPS, Math.min(BITRATE_MAX_MBPS, Math.round(candidate || 20)));
  liveBitrateMbps.value = mbps;
  form.bitrateMbps = mbps;
  if (session?.setBitrate(mbps * 1000)) {
    showHudToast(`Bitrate: ${mbps} Mbps`);
  }
}

function toggleLiveAbr(enabled) {
  form.enableAbr = Boolean(enabled);
  if (session?.setAbr(form.enableAbr)) {
    showHudToast(`ABR: ${form.enableAbr ? 'ON' : 'OFF'}`);
  }
}

function toggleLiveAdaptiveResolution(enabled) {
  form.enableAdaptiveResolution = Boolean(enabled);
  if (session?.setAdaptiveResolution(form.enableAdaptiveResolution)) {
    showHudToast(`${t('play.adaptive_resolution_chip')}: ${form.enableAdaptiveResolution ? 'ON' : 'OFF'}`);
  }
}

let manualResizePending = false;

function fitWindowNow() {
  if (!session) return;
  syncWindowMetrics();
  const target = windowResolution.value;
  clearTimeout(resizeTimer);
  resizeTimer = null;
  manualResizePending = true;
  if (session.requestResize(target.width, target.height)) {
    showHudToast(t('play.resizing_to_toast', { res: `${target.width}×${target.height}` }));
  } else {
    manualResizePending = false;
  }
}

function applyLiveResolution(payload) {
  if (!session || !payload) return false;
  const safe = sanitizeStreamResolution(payload.width, payload.height);
  if (!safe) return false;
  form.customWidth = safe.width;
  form.customHeight = safe.height;
  const presetKey = `${safe.width}x${safe.height}`;
  form.resolution = RESOLUTION_PRESETS.some((p) => p.value === presetKey) ? presetKey : 'custom';
  if (form.dynamicResize) {
    form.dynamicResize = false;
  }
  clearTimeout(resizeTimer);
  resizeTimer = null;
  manualResizePending = true;
  if (session.requestResize(safe.width, safe.height)) {
    showHudToast(t('play.resizing_to_toast', { res: `${safe.width}×${safe.height}` }));
    return true;
  }
  manualResizePending = false;
  return false;
}

function selectLiveScale(nextScale) {
  if (!session || scaleUpdating.value) return;
  const target = Number(nextScale);
  if (!Number.isFinite(target) || target < 1.0 || target > 2.0) return;
  if (Math.abs(target - liveScale.value) < 0.005) return;
  scaleUpdating.value = true;
  clearTimeout(scaleUpdateTimer);
  scaleUpdateTimer = setTimeout(() => {
    scaleUpdating.value = false;
  }, 8000);
  if (session.setScale(target)) {
    showHudToast(`HiDPI: ${formatScaleLabel(target)}...`);
  } else {
    clearTimeout(scaleUpdateTimer);
    scaleUpdateTimer = null;
    scaleUpdating.value = false;
  }
}

function onSharpnessChange() {
  if (webglRenderer) {
    webglRenderer.setSharpness(form.sharpness);
  }
}

function clearDisplayRefreshTimers() {
  clearTimeout(displayRefreshTimer);
  displayRefreshTimer = null;
  clearTimeout(displayRefreshFallbackTimer);
  displayRefreshFallbackTimer = null;
  displayRefreshPending = false;
}

function applyHostDisplaysSnapshot(rawDisplays, activeIndexRaw = -1) {
  const snap = normalizeHostDisplays(rawDisplays, activeIndexRaw);
  serverConfig.displays = snap.displays;
  if (snap.activeIndex >= 0) {
    activeDisplayIndex.value = snap.activeIndex;
  } else if (
    activeDisplayIndex.value >= 0 &&
    snap.displays.length > 0 &&
    !snap.displays.some((d) => d.index === activeDisplayIndex.value)
  ) {
    activeDisplayIndex.value = -1;
  }
}

async function refreshHostDisplaysViaHttp(reqSeq) {
  try {
    const cfg = await fetchWebRtcConfig();
    if (isUnmounted || reqSeq !== displayRefreshSeq) return;
    applyHostDisplaysSnapshot(cfg?.displays, cfg?.activeDisplayIndex);
  } catch {
    // Keep existing display list when background refresh fails.
  } finally {
    if (reqSeq === displayRefreshSeq) {
      displayRefreshPending = false;
      displaysRefreshing.value = false;
    }
  }
}

function scheduleDisplayRefresh(delayMs = 1000) {
  clearTimeout(displayRefreshTimer);
  displayRefreshTimer = setTimeout(() => {
    displayRefreshTimer = null;
    if (!isUnmounted && isStreaming.value) {
      refreshHostDisplays();
    }
  }, delayMs);
}

function refreshHostDisplays({ preferControl = true } = {}) {
  if (isUnmounted) return;
  const reqSeq = ++displayRefreshSeq;
  clearTimeout(displayRefreshFallbackTimer);
  displayRefreshFallbackTimer = null;
  displaysRefreshing.value = true;
  displayRefreshPending = true;

  if (preferControl && isStreaming.value && session?.requestDisplays?.()) {
    displayRefreshFallbackTimer = setTimeout(() => {
      displayRefreshFallbackTimer = null;
      if (!displayRefreshPending || reqSeq !== displayRefreshSeq || isUnmounted) return;
      refreshHostDisplaysViaHttp(reqSeq);
    }, 450);
    return;
  }

  refreshHostDisplaysViaHttp(reqSeq);
}

function switchHostDisplay(idx) {
  if (session?.switchDisplay(idx)) {
    activeDisplayIndex.value = idx;
    const matched = serverConfig.displays.find((d) => d.index === idx);
    const suffix = matched?.label ? ` (${matched.label})` : '';
    showHudToast(`Switching to Display #${idx + 1}${suffix}...`);
    scheduleDisplayRefresh(700);
  }
}

function toggleHostCursor() {
  const next = !hostCursorEnabled.value;
  hostCursorEnabled.value = next;
  session?.setHostCursor(next);
}

function selectCursorMode(mode) {
  if (!serverConfig.capabilities.localCursor) return;
  const next = normalizeCursorMode(mode);
  form.cursorMode = next;
  if (next === CURSOR_MODE_LOCAL && (form.mouseMode === 'gaming' || isPointerLocked.value)) {
    showHudToast(t('play.cursor_gaming_locked_hint'));
    return;
  }
  if (next === CURSOR_MODE_LOCAL && !localCursorSupported) {
    showHudToast(t('play.cursor_local_touch_hint'));
    return;
  }
  showHudToast(next === CURSOR_MODE_LOCAL ? t('play.cursor_local') : t('play.cursor_remote'));
}

watch(effectiveCursorMode, (next) => {
  if (next !== CURSOR_MODE_LOCAL) {
    cursorShapeCache.clear();
    localCursorCss.value = 'auto';
  }
  if (isStreaming.value && session && serverConfig.capabilities.localCursor) {
    session.setCursorMode(next, next === CURSOR_MODE_LOCAL && localCursorSupported);
  }
});

function selectTouchMode(mode) {
  if (mode !== 'ios' && mode !== 'trackpad' && mode !== 'direct') return;
  form.touchMode = mode;
  if (mode === 'trackpad') {
    showHudToast('Mouse / Trackpad Mode');
  } else if (mode === 'direct') {
    showHudToast('Direct Click / Drag Mode');
  } else {
    showHudToast('iOS Native Touch Mode');
  }
}

function toggleTouchMode() {
  if (form.touchMode === 'ios') {
    selectTouchMode('trackpad');
  } else if (form.touchMode === 'trackpad') {
    selectTouchMode('direct');
  } else {
    selectTouchMode('ios');
  }
}

function holdMouse(btn, down) {
  inputHandler?.setMouseButton(btn, down);
}

function resetStickyMods() {
  stickyMods.cmd = false;
  stickyMods.ctrl = false;
  stickyMods.alt = false;
  stickyMods.shift = false;
}

function getStickyModMask() {
  let mask = 0;
  if (stickyMods.shift) mask |= 0x01;
  if (stickyMods.ctrl) mask |= 0x02;
  if (stickyMods.alt) mask |= 0x04;
  if (stickyMods.cmd) mask |= 0x08;
  return mask;
}

function releaseStickyModsOnly() {
  for (const [name, vk] of Object.entries(STICKY_MOD_VKS)) {
    if (stickyMods[name]) {
      stickyMods[name] = false;
      inputHandler?.setVirtualModifier(vk, false, getStickyModMask());
    }
  }
}

function releaseAllSessionInputs() {
  inputHandler?.releaseAllInputs();
  resetStickyMods();
}

function toggleStickyMod(name, vk) {
  stickyMods[name] = !stickyMods[name];
  inputHandler?.setVirtualModifier(vk, stickyMods[name], getStickyModMask());
}

function tapKey(vk) {
  inputHandler?.sendKeyTap(vk, getStickyModMask());
}

function sendMacCombo(modVks, keyVk, mask) {
  inputHandler?.sendKeyCombo(modVks, keyVk, mask);
}

function startHostSwitcher(spec) {
  closeActiveDrawer(null, { restoreFocus: true });
  nextTick(() => {
    customOverlayRef.value?.startQuickSwitcher?.(spec);
  });
}

function sendHostAction(action) {
  if (session?.sendHostAction(action)) {
    showHudToast(t('play.host_action_sent', { action }));
  }
}

watch(
  customButtonsState,
  () => {
    saveCustomButtonsState(customButtonsState);
  },
  { deep: true }
);

function toggleCustomButtons() {
  customButtonsState.enabled = !customButtonsState.enabled;
  if (!customButtonsState.enabled) {
    customButtonsEditing.value = false;
    customOverlayRef.value?.releaseAllVirtualInputs();
  }
}

function toggleCustomButtonsEdit() {
  if (!customButtonsEditing.value) {
    customButtonsState.enabled = true;
    closeActiveDrawer(null, { restoreFocus: false });
    customButtonsEditing.value = true;
  } else {
    customButtonsEditing.value = false;
  }
}

function openCustomButtonsEditFromDrawer() {
  customButtonsState.enabled = true;
  closeActiveDrawer(null, { restoreFocus: false });
  customButtonsEditing.value = true;
}

async function openCustomProfileManagerFromDrawer() {
  customButtonsState.enabled = true;
  closeActiveDrawer(null, { restoreFocus: false });
  await nextTick();
  customOverlayRef.value?.openProfileManager?.();
}

async function openCustomTransferFromDrawer(mode = 'export') {
  customButtonsState.enabled = true;
  closeActiveDrawer(null, { restoreFocus: false });
  await nextTick();
  customOverlayRef.value?.openTransferDialog?.(mode);
}

function selectCustomProfile(profileId) {
  customButtonsState.activeProfileId = profileId;
  if (!customButtonsState.enabled) {
    customButtonsState.enabled = true;
  }
}

function handleCustomKbAnchorUpdate(anchor) {
  if (!softKeyboardOpen.value || !anchor || !Number.isFinite(anchor.y)) return;
  keyboardAnchorY = anchor.y;
  updateKeyboardLift(false);
}

function handleCustomClientAction(payload) {
  const action = typeof payload === 'string' ? payload : payload?.action;
  const anchor = typeof payload === 'object' ? payload?.anchor : null;
  switch (action) {
    case 'soft_keyboard':
      toggleSoftKeyboard(anchor);
      break;
    case 'touch_mode':
      toggleTouchMode();
      break;
    case 'clipboard_sync':
      syncClipboardToHost(true);
      break;
    case 'reset_zoom':
      resetViewportZoom();
      break;
    case 'fullscreen':
      toggleFullscreen();
      break;
    case 'quick_settings':
      toggleDrawer();
      break;
    case 'pointer_lock':
      togglePointerLock();
      break;
    default:
      break;
  }
}

function handleViewportGesture(gesture) {
  isPinchingViewport.value = true;
  clearTimeout(pinchResetTimer);
  pinchResetTimer = setTimeout(() => {
    isPinchingViewport.value = false;
  }, 160);

  const next = computeViewportGesture({
    viewport,
    gesture,
    viewportWidth: window.innerWidth || 1,
    viewportHeight: baselineViewportHeight || window.innerHeight || 1,
  });
  viewport.scale = next.scale;
  viewport.panX = next.panX;
  viewport.panY = next.panY;
}

function resetViewportZoom() {
  viewport.scale = 1;
  viewport.panX = 0;
  viewport.panY = 0;
  showHudToast('Zoom: 1.0×');
}

function updateKeyboardLift(allowFallback = false) {
  clearTimeout(kbFallbackTimer);
  const vv = typeof window !== 'undefined' ? window.visualViewport : null;
  const result = computeKeyboardLift({
    softKeyboardOpen: softKeyboardOpen.value,
    isStreaming: isStreaming.value,
    keyboardLiftEnabled: form.keyboardLift,
    portraitSplitActive: isPortraitSplitActive.value,
    layoutHeight: window.innerHeight,
    visualViewportHeight: vv?.height,
    visualViewportTop: vv?.offsetTop || 0,
    baselineHeight: baselineViewportHeight,
    anchorY: keyboardAnchorY,
    allowFallback,
  });
  if (result.needsFallbackTimer) {
    kbFallbackTimer = setTimeout(() => updateKeyboardLift(true), 260);
    return;
  }
  keyboardLiftY.value = result.liftY;
}

function onVisualViewportChange() {
  const vv = typeof window !== 'undefined' ? window.visualViewport : null;
  const widthChanged = Math.abs(window.innerWidth - windowSize.width) > 40;
  if (widthChanged) {
    windowSize.width = window.innerWidth;
    windowSize.height = window.innerHeight;
    windowSize.dpr = window.devicePixelRatio || 1;
    baselineViewportHeight = Math.max(window.innerHeight, Math.round(vv?.height || 0));
    clampHudPosition();
  } else if (!softKeyboardOpen.value && vv && vv.height > 0) {
    baselineViewportHeight = Math.max(window.innerHeight, Math.round(vv.height));
  }
  updateKeyboardLift(false);
}

function resetSoftKbSentinel() {
  const el = softKeyboardRef.value;
  if (!el) return;
  el.value = ' ';
  try {
    el.setSelectionRange(1, 1);
  } catch (_) {}
}

function toggleSoftKeyboard(anchor = null) {
  const el = softKeyboardRef.value;
  if (!el) return;
  if (document.activeElement === el) {
    el.blur();
    stageRef.value?.focus();
    return;
  }
  const vvH = window.visualViewport?.height || window.innerHeight;
  if (!softKeyboardOpen.value) {
    baselineViewportHeight = Math.max(window.innerHeight, Math.round(vvH));
  }
  const hasValidAnchor = anchor && !(anchor instanceof Event) && Number.isFinite(anchor.y);
  keyboardAnchorY = hasValidAnchor ? anchor.y : lastTouchAnchorY;
  resetSoftKbSentinel();
  el.focus({ preventScroll: true });
}

function onSoftKbFocus() {
  softKeyboardOpen.value = true;
  softKbComposing = false;
  resetSoftKbSentinel();
  updateKeyboardLift(false);
}

function onSoftKbBlur() {
  softKeyboardOpen.value = false;
  softKbComposing = false;
  clearTimeout(kbFallbackTimer);
  keyboardLiftY.value = 0;
}

function onSoftKbCompositionStart() {
  softKbComposing = true;
}

function onSoftKbCompositionEnd(e) {
  softKbComposing = false;
  if (e.data && inputHandler) {
    inputHandler.sendText(e.data);
  }
  resetSoftKbSentinel();
}

function onSoftKbInput(e) {
  if (softKbComposing || e.isComposing || !inputHandler) return;
  const el = softKeyboardRef.value;
  const val = el ? el.value : '';
  if (e.inputType === 'deleteContentBackward' || val.length === 0) {
    inputHandler.sendKeyTap(0x08, 0);
    resetSoftKbSentinel();
    return;
  }
  if (e.inputType === 'insertLineBreak' || e.inputType === 'insertParagraph') {
    inputHandler.sendKeyTap(0x0d, 0);
    resetSoftKbSentinel();
    return;
  }
  const inserted = val.startsWith(' ') ? val.slice(1) : (e.data || val);
  if (inserted) {
    inputHandler.sendText(inserted);
  }
  resetSoftKbSentinel();
}

function onSoftKbKeyDown(e) {
  if (softKbComposing || e.isComposing || !inputHandler) return;
  if (e.key === 'Enter') {
    e.preventDefault();
    inputHandler.sendKeyTap(0x0d, 0);
  } else if (e.key === 'Tab') {
    e.preventDefault();
    inputHandler.sendKeyTap(0x09, 0);
  } else if (e.key === 'Escape') {
    e.preventDefault();
    inputHandler.sendKeyTap(0x1b, 0);
    softKeyboardRef.value?.blur();
  }
}

function handleShortcut(action, payload = null) {
  if (action === 'quit') {
    disconnectStream();
  } else if (action === 'stats') {
    showPerfOverlay.value = !showPerfOverlay.value;
    showHudToast(showPerfOverlay.value ? 'Perf Overlay: ON' : 'Perf Overlay: OFF');
  } else if (action === 'pointer_lock') {
    togglePointerLock();
  } else if (action === 'fullscreen') {
    toggleFullscreen();
  } else if (action === 'mouse_mode') {
    form.mouseMode = form.mouseMode === 'gaming' ? 'desktop' : 'gaming';
    showHudToast(`Mouse: ${form.mouseMode === 'gaming' ? 'Gaming' : 'Desktop'}`);
  } else if (action === 'drawer') {
    toggleDrawer();
  } else if (action === 'soft_keyboard') {
    toggleSoftKeyboard(payload);
  }
}

function handleUnexpectedDisconnect(reason = '') {
  connectionLost.value = true;
  releaseAllSessionInputs();
  reconnectController.onConnectionLost(reason);
}

function handleForegroundHealthyResume() {
  if (!isStreaming.value || !session) return;
  session.ensureVideoPlayback();
  session.requestIdr();
  startRendererIfNeeded();
  if (form.keepAwake && !wakeLockSentinel) {
    acquireWakeLock();
  }
  clipboardController.onFocusSync();
}

async function performReconnectAttempt() {
  connectionLost.value = true;
  await cleanupLocalSession({ beacon: true, notifyServer: true, keepStage: true });
  if (isUnmounted || userInitiatedDisconnect || !isStreaming.value) {
    return { ok: false, error: 'Reconnect cancelled' };
  }
  return startStream({ isReconnect: true });
}

const reconnectController = new ReconnectController({
  isEnabled: () => Boolean(form.autoReconnect),
  shouldReconnect: () => isStreaming.value && !userInitiatedDisconnect && !isUnmounted,
  isHidden: () => typeof document !== 'undefined' && document.visibilityState === 'hidden',
  isOnline: () => (typeof navigator !== 'undefined' && typeof navigator.onLine === 'boolean' ? navigator.onLine : true),
  getHealth: () => (session ? session.getConnectionHealth() : 'closed'),
  doReconnect: () => performReconnectAttempt(),
  onResumeHealthy: () => handleForegroundHealthyResume(),
  onStateChange: (snap) => {
    reconnectState.status = snap.status;
    reconnectState.attempt = snap.attempt;
    reconnectState.maxAttempts = snap.maxAttempts;
    reconnectState.countdownSec = snap.countdownSec;
    reconnectState.lastError = snap.lastError;
    reconnecting.value = snap.status === 'attempting';
  },
});

async function reconnectStream() {
  if (reconnecting.value) return;
  if (isStreaming.value && !userInitiatedDisconnect) {
    reconnectController.triggerManualReconnect();
    return;
  }
  await startStream();
}

async function cleanupLocalSession({ beacon = false, notifyServer = true, keepStage = false } = {}) {
  clearTimeout(resizeTimer);
  resizeTimer = null;
  clearTimeout(orientationTimer);
  orientationTimer = null;
  clearTimeout(scaleUpdateTimer);
  scaleUpdateTimer = null;
  scaleUpdating.value = false;
  clearDisplayRefreshTimers();
  displaysRefreshing.value = false;
  activeDisplayIndex.value = -1;
  clipboardController.resetSessionState();
  dismissClipboardFileOffer();
  clipboardFileOffersMuted.value = false;
  releaseWakeLock();
  stopRenderer();
  if (inputHandler) {
    inputHandler.detach();
    inputHandler = null;
  }
  customButtonsEditing.value = false;
  customOverlayRef.value?.releaseAllVirtualInputs();
  cursorShapeCache.clear();
  localCursorCss.value = 'auto';
  adaptiveResState.scaled = false;
  adaptiveResState.width = 0;
  adaptiveResState.height = 0;
  adaptiveResState.baseWidth = 0;
  adaptiveResState.baseHeight = 0;
  clearBackgroundFpsTimer();
  activeBackgroundFpsCap = 0;
  if (session) {
    const active = session;
    session = null;
    activeSession.value = null;
    await active.disconnect({ beacon, notifyServer });
  }
  if (!keepStage && document.fullscreenElement) {
    try {
      await document.exitFullscreen();
    } catch (_) {}
  }
  if (!keepStage && navigator.keyboard?.unlock) {
    try {
      navigator.keyboard.unlock();
    } catch (_) {}
  }
  if (!keepStage) {
    isStreaming.value = false;
    connectionLost.value = false;
    if (activeDrawer.value !== 'files') {
      activeDrawer.value = null;
    }
    isFullscreen.value = false;
  } else {
    connectionLost.value = true;
  }
  hudKeysOpen.value = false;
  hudEdgeHidden.value = false;
  softKeyboardOpen.value = false;
  softKeyboardRef.value?.blur();
  clearTimeout(kbFallbackTimer);
  clearTimeout(pinchResetTimer);
  finishViewportReset();
  keyboardLiftY.value = 0;
  viewport.scale = 1;
  viewport.panX = 0;
  viewport.panY = 0;
  resetStickyMods();
  hasActiveMic.value = false;
  micMuted.value = false;
  isPointerLocked.value = false;
  multiSessionResizeLocked.value = false;
  manualResizePending = false;
  negotiated.value = null;
  connectionState.value = keepStage ? 'connecting' : 'new';
  resetStats(stats);
}

async function disconnectStream() {
  userInitiatedDisconnect = true;
  reconnectController.cancel();
  await cleanupLocalSession({ beacon: false, notifyServer: true });
  loadConfig();
}

async function disconnectAllSessions() {
  if (disconnectingAll.value) return;
  disconnectingAll.value = true;
  errorMsg.value = '';
  try {
    if (isStreaming.value || session) {
      userInitiatedDisconnect = true;
      reconnectController.cancel();
      await cleanupLocalSession({ beacon: false, notifyServer: false });
    }
    await disconnectAllHostSessions();
    await loadConfig();
    showGlobalToast(t('play.disconnect_all_done'));
  } catch (err) {
    errorMsg.value = err?.message || t('play.disconnect_all_failed');
  } finally {
    disconnectingAll.value = false;
  }
}

async function toggleFullscreen() {
  const targetEl = playRootRef.value || stageRef.value;
  if (!targetEl) return;
  try {
    if (!document.fullscreenElement) {
      await targetEl.requestFullscreen();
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
  if (isFullscreen.value) {
    if (isStreaming.value && form.captureShortcuts !== 'never' && navigator.keyboard?.lock) {
      navigator.keyboard.lock().catch(() => {});
    }
  } else {
    releaseAllSessionInputs();
    if (navigator.keyboard?.unlock) {
      try {
        navigator.keyboard.unlock();
      } catch (_) {}
    }
  }
}

function onResize() {
  if (softKeyboardOpen.value) {
    const widthChanged = Math.abs(window.innerWidth - windowSize.width) > 40;
    if (widthChanged) {
      syncWindowMetrics();
      baselineViewportHeight = Math.max(window.innerHeight, Math.round(window.visualViewport?.height || 0));
      clampHudPosition();
      if (webglRenderer) {
        webglRenderer.syncSize();
        webglRenderer.renderOnce();
      }
    }
    updateKeyboardLift(false);
    return;
  }
  syncWindowMetrics();
  baselineViewportHeight = Math.max(window.innerHeight, Math.round(window.visualViewport?.height || 0));
  clampHudPosition();
  if (webglRenderer) {
    webglRenderer.syncSize();
    webglRenderer.renderOnce();
  }
  if (isStreaming.value && form.dynamicResize && session && !multiSessionResizeLocked.value) {
    clearTimeout(resizeTimer);
    resizeTimer = setTimeout(() => {
      if (
        !isStreaming.value ||
        !session ||
        !form.dynamicResize ||
        softKeyboardOpen.value ||
        multiSessionResizeLocked.value
      ) {
        return;
      }
      syncWindowMetrics();
      const target = windowResolution.value;
      const curW = negotiated.value?.width || stats.videoWidth || 0;
      const curH = negotiated.value?.height || stats.videoHeight || 0;
      if (Math.abs(target.width - curW) >= 4 || Math.abs(target.height - curH) >= 4) {
        session.requestResize(target.width, target.height);
      }
    }, 650);
  }
}

function onOrientationChange() {
  onResize();
  clearTimeout(orientationTimer);
  orientationTimer = setTimeout(() => {
    if (isUnmounted) return;
    if (isStreaming.value && typeof window !== 'undefined') {
      window.scrollTo(0, 0);
    }
    onResize();
    if (isStreaming.value && session) {
      session.ensureVideoPlayback();
    }
  }, 220);
}

function onPageUnload() {
  releaseWakeLock();
  stopRenderer();
  if (session) {
    customOverlayRef.value?.releaseAllVirtualInputs();
    inputHandler?.detach();
    inputHandler = null;
    session.disconnect({ beacon: true, notifyServer: true });
    session = null;
    activeSession.value = null;
  }
}

function onPageHide() {
  const shouldResumeOnReturn = isStreaming.value && !userInitiatedDisconnect && !isUnmounted;
  onPageUnload();
  if (shouldResumeOnReturn) {
    connectionLost.value = true;
    connectionState.value = 'closed';
    reconnectController.markPendingForegroundReconnect();
  }
}

function onPageShow() {
  if (typeof document === 'undefined' || document.visibilityState !== 'hidden') {
    reconnectController.onForegroundResume();
  }
}

function onVisibilityChange() {
  if (typeof document === 'undefined') return;
  if (document.visibilityState === 'hidden') {
    if (isStreaming.value) {
      releaseAllSessionInputs();
    }
    reconnectController.onVisibilityHidden();
    syncBackgroundFpsCap();
  } else {
    isWindowFocused.value = document.hasFocus();
    reconnectController.onForegroundResume();
    syncBackgroundFpsCap({ immediate: true });
  }
}

function onNetworkOnline() {
  reconnectController.onOnline();
}

function onNetworkOffline() {
  reconnectController.onOffline();
}

watch(hudKeysOpen, () => {
  nextTick(() => {
    clampHudPosition();
  });
});

onMounted(() => {
  Object.assign(form, loadPlaySettings({ isCoarsePointer }));
  const initialOri = getViewportOrientation(windowSize.width, windowSize.height);
  const loadedHudPos = loadHudPosition({ orientation: initialOri });
  hudPos.custom = Boolean(loadedHudPos.custom);
  hudPos.x = Number.isFinite(loadedHudPos.x) ? loadedHudPos.x : 0;
  hudPos.y = Number.isFinite(loadedHudPos.y) ? loadedHudPos.y : 10;
  hudPos.rx = Number.isFinite(loadedHudPos.rx) ? loadedHudPos.rx : undefined;
  hudPos.ry = Number.isFinite(loadedHudPos.ry) ? loadedHudPos.ry : undefined;
  hudPos.dock = typeof loadedHudPos.dock === 'string' ? loadedHudPos.dock : 'none';
  hudPos.orientations =
    loadedHudPos.orientations && typeof loadedHudPos.orientations === 'object'
      ? { ...loadedHudPos.orientations }
      : null;
  loadConfig();
  clipboardController.initPermissionMonitor();
  window.addEventListener('resize', onResize);
  window.addEventListener('orientationchange', onOrientationChange);
  window.visualViewport?.addEventListener('resize', onVisualViewportChange);
  window.visualViewport?.addEventListener('scroll', onVisualViewportChange);
  window.addEventListener('beforeunload', onPageUnload);
  window.addEventListener('pagehide', onPageHide);
  window.addEventListener('pageshow', onPageShow);
  window.addEventListener('online', onNetworkOnline);
  window.addEventListener('offline', onNetworkOffline);
  document.addEventListener('visibilitychange', onVisibilityChange);
  window.addEventListener('focus', onWindowFocus);
  window.addEventListener('blur', onWindowBlur);
  window.addEventListener('pointerdown', onWindowPointerDown, { capture: true });
  document.addEventListener('copy', onWindowCopy);
  document.addEventListener('cut', onWindowCut);
  document.addEventListener('paste', onWindowPaste);
  document.addEventListener('selectstart', onStageSelectOrDragStart);
  document.addEventListener('dragstart', onStageSelectOrDragStart);
  document.addEventListener('gesturestart', onStreamingGesture, { passive: false });
  document.addEventListener('gesturechange', onStreamingGesture, { passive: false });
  document.addEventListener('gestureend', onStreamingGesture, { passive: false });
  document.addEventListener('touchmove', onStreamingMultiTouchMove, { passive: false });
  window.addEventListener('wheel', onStreamingPinchWheel, { passive: false });
  document.addEventListener('focusout', onStreamingFocusOut);
  document.addEventListener('fullscreenchange', onFullscreenChange);
});

onBeforeUnmount(() => {
  isUnmounted = true;
  reconnectController.destroy();
  clipboardController.destroy();
  dismissClipboardFileOffer();
  clearTimeout(toastTimer);
  clearTimeout(resizeTimer);
  clearTimeout(orientationTimer);
  clearTimeout(scaleUpdateTimer);
  clearTimeout(kbFallbackTimer);
  clearTimeout(pinchResetTimer);
  clearTimeout(viewportResetTimer);
  viewportResetTimer = null;
  clearTimeout(abrPulseTimer);
  clearBackgroundFpsTimer();
  activeBackgroundFpsCap = 0;
  applyStreamingDocumentChrome(false);
  window.removeEventListener('resize', onResize);
  window.removeEventListener('orientationchange', onOrientationChange);
  window.visualViewport?.removeEventListener('resize', onVisualViewportChange);
  window.visualViewport?.removeEventListener('scroll', onVisualViewportChange);
  window.removeEventListener('beforeunload', onPageUnload);
  window.removeEventListener('pagehide', onPageHide);
  window.removeEventListener('pageshow', onPageShow);
  window.removeEventListener('online', onNetworkOnline);
  window.removeEventListener('offline', onNetworkOffline);
  document.removeEventListener('visibilitychange', onVisibilityChange);
  window.removeEventListener('focus', onWindowFocus);
  window.removeEventListener('blur', onWindowBlur);
  window.removeEventListener('pointerdown', onWindowPointerDown, { capture: true });
  document.removeEventListener('copy', onWindowCopy);
  document.removeEventListener('cut', onWindowCut);
  document.removeEventListener('paste', onWindowPaste);
  document.removeEventListener('selectstart', onStageSelectOrDragStart);
  document.removeEventListener('dragstart', onStageSelectOrDragStart);
  document.removeEventListener('gesturestart', onStreamingGesture);
  document.removeEventListener('gesturechange', onStreamingGesture);
  document.removeEventListener('gestureend', onStreamingGesture);
  document.removeEventListener('touchmove', onStreamingMultiTouchMove);
  window.removeEventListener('wheel', onStreamingPinchWheel);
  document.removeEventListener('focusout', onStreamingFocusOut);
  document.removeEventListener('fullscreenchange', onFullscreenChange);
  onPageUnload();
});
</script>

<style scoped>
.play-root:fullscreen {
  background: #000;
}

.play-stage {
  position: fixed;
  inset: 0;
  z-index: 0;
  background: #000;
  display: flex;
  align-items: center;
  justify-content: center;
  outline: none;
  overflow: hidden;
  user-select: none;
  -webkit-user-select: none;
  touch-action: none;
}

.play-overlay-root {
  position: fixed;
  inset: 0;
  z-index: 1;
  pointer-events: none;
}

/* Safari/WebKit requires a 3D-promoted overlay root so UI stays above hardware <video>;
   avoid promoting a full-viewport 4K compositor layer on Chromium/Desktop where it can
   demote DirectComposition/MPO or CoreAnimation video overlays. */
.play-overlay-root.play-overlay-root-safari {
  transform: translateZ(0);
}

@supports (-webkit-touch-callout: none) {
  .play-overlay-root {
    transform: translateZ(0);
  }
}

.play-stage.play-hide-cursor,
.play-stage.play-hide-cursor .play-video,
.play-stage.play-hide-cursor .play-canvas {
  cursor: none !important;
}

.play-stage.play-local-cursor,
.play-stage.play-local-cursor .play-video,
.play-stage.play-local-cursor .play-canvas {
  cursor: var(--play-synced-cursor, auto);
}

.play-viewport {
  position: relative;
  z-index: 0;
  width: 100%;
  height: 100%;
  display: flex;
  align-items: center;
  justify-content: center;
}

.play-viewport.play-viewport-safari {
  isolation: isolate;
}

@supports (-webkit-touch-callout: none) {
  .play-viewport {
    isolation: isolate;
  }
}

.play-viewport-active {
  will-change: transform;
}

.play-viewport-smooth {
  transition: transform 220ms cubic-bezier(0.2, 0.8, 0.2, 1);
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

.play-stage-portrait-split .play-viewport {
  align-items: flex-start;
  justify-content: center;
  padding-top: calc(env(safe-area-inset-top, 0px) + 52px);
  box-sizing: border-box;
}

.play-stage-portrait-split .play-video {
  width: 100%;
  height: auto;
  max-height: 58%;
  box-shadow: 0 1px 0 rgba(255, 255, 255, 0.08);
}

.play-global-toast {
  position: fixed;
  top: max(14px, calc(env(safe-area-inset-top) + 10px));
  left: 50%;
  transform: translateX(-50%);
  z-index: var(--play-z-modal);
  pointer-events: none;
  padding: 6px 14px;
  border-radius: var(--play-radius-pill);
  background: var(--play-surface-bar-solid);
  color: var(--play-text);
  font-size: 12px;
  border: 1px solid var(--play-border-strong);
  box-shadow: var(--play-shadow-bar);
  max-width: calc(100vw - 24px);
  text-align: center;
}

.play-soft-kb-proxy {
  position: fixed;
  left: -9999px;
  top: 0;
  width: 1px;
  height: 1px;
  opacity: 0;
  font-size: 16px;
  pointer-events: none;
}

.play-touch-ripples {
  position: fixed;
  inset: 0;
  pointer-events: none;
  z-index: 25;
  overflow: hidden;
}

.play-touch-ripple {
  position: fixed;
  width: 34px;
  height: 34px;
  margin-left: -17px;
  margin-top: -17px;
  border-radius: 50%;
  pointer-events: none;
  will-change: transform, opacity;
}

.play-touch-ripple-down {
  border: 1.5px solid rgba(255, 255, 255, 0.55);
  background: rgba(255, 255, 255, 0.14);
  animation: play-ripple-down 0.32s cubic-bezier(0.22, 1, 0.36, 1) forwards;
}

.play-touch-ripple-longpress {
  width: 54px;
  height: 54px;
  margin-left: -27px;
  margin-top: -27px;
  border: 2px solid rgba(10, 132, 255, 0.9);
  background: rgba(10, 132, 255, 0.18);
  animation: play-ripple-longpress 0.48s cubic-bezier(0.22, 1, 0.36, 1) forwards;
}

@keyframes play-ripple-down {
  from {
    transform: scale(0.55);
    opacity: 0.78;
  }
  to {
    transform: scale(1.25);
    opacity: 0;
  }
}

@keyframes play-ripple-longpress {
  0% {
    transform: scale(0.65);
    opacity: 0.95;
  }
  55% {
    transform: scale(1.12);
    opacity: 0.85;
  }
  100% {
    transform: scale(1.45);
    opacity: 0;
  }
}
</style>
