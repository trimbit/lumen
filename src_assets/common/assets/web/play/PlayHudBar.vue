<template>
  <!-- Collapsible & freely movable top HUD pill (expanded / compact / icon-only) -->
  <div
    ref="hudRef"
    class="play-hud-wrapper"
    :class="{
      'play-hud-wrapper-custom': hudPos.custom,
      'play-hud-wrapper-bottom': hudFlipUp,
      'play-hud-wrapper-dragging': hudDragging,
      'play-hud-hover-opaque': hudConfig.hoverOpaque,
      'play-hud-no-blur': !hudConfig.backdropBlur,
    }"
    :style="hudWrapperStyle"
    @mousedown.prevent
    @contextmenu.prevent="emit('open-hud-customizer')"
  >
    <button
      v-if="hudState === 'icon'"
      key="hud-icon"
      type="button"
      class="play-hud-icon-btn"
      :class="{ 'play-hud-dragging': hudDragging }"
      :title="$t('play.expand_hud_icon_hint')"
      @pointerdown.stop="onHudPointerDown($event, true)"
    >
      <MonitorPlay :size="16" />
      <span v-if="hudConfig.showStatusDot" class="play-hud-icon-dot" :class="connectionDotClass"></span>
    </button>

    <div
      v-else-if="hudState === 'compact'"
      key="hud-collapsed"
      class="play-hud-pill play-hud-pill-compact"
      :class="{ 'play-hud-dragging': hudDragging }"
      @pointerdown.stop="onHudPointerDown($event, false)"
    >
      <span
        v-if="hudConfig.showGrip"
        class="play-hud-grip"
        :title="$t('play.drag_hud_hint')"
        @dblclick.stop="emit('reset-hud-position')"
      >
        <GripVertical :size="13" />
      </span>
      <span v-if="hudConfig.showStatusDot" class="play-status-dot" :class="connectionDotClass"></span>
      <span v-if="hudConfig.stats.codec && negotiated?.codec" class="play-hud-codec">{{ negotiated.codec.toUpperCase() }}</span>
      <span v-if="hudConfig.stats.resolution && hudResolutionLabel" class="play-hud-stat-mini">{{ hudResolutionLabel }}</span>
      <span v-if="hudConfig.stats.fps" class="play-hud-stat-mini play-hud-stat-slot">
        <span class="play-hud-stat-ghost" aria-hidden="true">{{ hudStatReserves.fps }} fps</span>
        <span>{{ formattedStats.fps }} fps</span>
      </span>
      <span v-if="hudConfig.stats.bitrate" class="play-hud-stat-mini play-hud-stat-slot">
        <span class="play-hud-stat-ghost" aria-hidden="true">{{ hudStatReserves.bitrate }}<span v-if="hudConfig.showBitrateTarget" class="play-hud-target">/{{ hudStatReserves.bitrateTarget }}</span> Mbps</span>
        <span>{{ formattedStats.bitrate }}<span v-if="hudConfig.showBitrateTarget" class="play-hud-target" :class="{ 'play-hud-target-pulse': abrPulse }">/{{ formattedStats.bitrateTarget }}</span> Mbps</span>
      </span>
      <span v-if="hudConfig.stats.rtt" class="play-hud-stat-mini play-hud-stat-slot">
        <span class="play-hud-stat-ghost" aria-hidden="true">{{ hudStatReserves.rttCompact }} ms</span>
        <span>{{ formattedStats.rttCompact }} ms</span>
      </span>
      <span v-if="hudConfig.stats.decode" class="play-hud-stat-mini play-hud-stat-prefixed">
        <span>dec</span>
        <span class="play-hud-stat-slot">
          <span class="play-hud-stat-ghost" aria-hidden="true">{{ hudStatReserves.decode }} ms</span>
          <span>{{ formattedStats.decode }} ms</span>
        </span>
      </span>
      <span v-if="hudConfig.stats.loss" class="play-hud-stat-mini play-hud-stat-prefixed">
        <span>loss</span>
        <span class="play-hud-stat-slot">
          <span class="play-hud-stat-ghost" aria-hidden="true">{{ hudStatReserves.loss }}%</span>
          <span>{{ formattedStats.loss }}%</span>
        </span>
      </span>
      <button
        v-if="viewportScale > 1.02"
        type="button"
        class="play-hud-btn play-hud-btn-text active"
        @click="emit('reset-viewport-zoom')"
        :title="$t('play.reset_zoom')"
      >
        {{ viewportScale.toFixed(1) }}×↺
      </button>
      <button
        v-if="hudConfig.visibleButtons.softKeyboard"
        type="button"
        class="play-hud-btn"
        :class="{ active: softKeyboardOpen }"
        @click="emit('toggle-soft-keyboard')"
        :title="$t('play.custom_act_soft_keyboard')"
      >
        <Keyboard :size="14" />
      </button>
      <button
        type="button"
        class="play-hud-btn"
        @click="emit('set-hud-state', 'icon')"
        :title="$t('play.minimize_hud_icon')"
      >
        <ChevronsUp :size="15" />
      </button>
      <button
        type="button"
        class="play-hud-btn"
        @click="emit('set-hud-state', 'expanded')"
        :title="$t('play.expand_hud')"
      >
        <ChevronDown :size="15" />
      </button>
    </div>

    <div
      v-else
      key="hud-expanded"
      class="play-hud-pill"
      :class="{ 'play-hud-dragging': hudDragging }"
      @pointerdown.stop="onHudPointerDown($event, false)"
    >
      <span
        v-if="hudConfig.showGrip"
        class="play-hud-grip"
        :title="$t('play.drag_hud_hint')"
        @dblclick.stop="emit('reset-hud-position')"
      >
        <GripVertical :size="13" />
      </span>
      <span v-if="hudConfig.showStatusDot" class="play-status-dot" :class="connectionDotClass" :title="connectionState"></span>

      <div v-if="hudHasVisibleStats" class="play-hud-stats" :title="negotiatedSummary">
        <span v-if="hudConfig.stats.codec && negotiated?.codec" class="play-hud-codec">{{ negotiated.codec.toUpperCase() }}</span>
        <span v-if="hudConfig.stats.resolution && hudResolutionLabel"><strong>{{ hudResolutionLabel }}</strong></span>
        <span v-if="hudConfig.stats.fps" class="play-hud-stat-slot">
          <span class="play-hud-stat-ghost" aria-hidden="true"><strong>{{ hudStatReserves.fps }}</strong> fps</span>
          <span><strong>{{ formattedStats.fps }}</strong> fps</span>
        </span>
        <span v-if="hudConfig.stats.bitrate" class="play-hud-stat-slot">
          <span class="play-hud-stat-ghost" aria-hidden="true"><strong>{{ hudStatReserves.bitrate }}</strong><span v-if="hudConfig.showBitrateTarget" class="play-hud-target">/{{ hudStatReserves.bitrateTarget }}</span> Mbps</span>
          <span><strong>{{ formattedStats.bitrate }}</strong><span v-if="hudConfig.showBitrateTarget" class="play-hud-target" :class="{ 'play-hud-target-pulse': abrPulse }">/{{ formattedStats.bitrateTarget }}</span> Mbps</span>
        </span>
        <span v-if="hudConfig.stats.rtt" class="play-hud-stat-slot">
          <span class="play-hud-stat-ghost" aria-hidden="true"><strong>{{ hudStatReserves.rttExpanded }}</strong> ms</span>
          <span><strong>{{ formattedStats.rttExpanded }}</strong> ms</span>
        </span>
        <span v-if="hudConfig.stats.decode" class="play-hud-stat-prefixed">
          <span>dec</span>
          <span class="play-hud-stat-slot">
            <span class="play-hud-stat-ghost" aria-hidden="true"><strong>{{ hudStatReserves.decode }}</strong> ms</span>
            <span><strong>{{ formattedStats.decode }}</strong> ms</span>
          </span>
        </span>
        <span v-if="hudConfig.stats.loss" class="play-hud-stat-prefixed">
          <span>loss</span>
          <span class="play-hud-stat-slot">
            <span class="play-hud-stat-ghost" aria-hidden="true"><strong>{{ hudStatReserves.loss }}</strong>%</span>
            <span><strong>{{ formattedStats.loss }}</strong>%</span>
          </span>
        </span>
      </div>

      <span v-if="hudHasVisibleStats" class="play-hud-sep"></span>

      <template v-for="btnId in visibleHudButtons" :key="btnId">
        <button
          v-if="btnId === 'fullscreen'"
          type="button"
          class="play-hud-btn"
          :class="{ active: isFullscreen }"
          @click="emit('toggle-fullscreen')"
          :title="$t('play.fullscreen')"
        >
          <Minimize2 v-if="isFullscreen" :size="15" />
          <Maximize2 v-else :size="15" />
        </button>

        <button
          v-else-if="btnId === 'pointerLock'"
          type="button"
          class="play-hud-btn"
          :class="{ active: isPointerLocked }"
          @click="emit('toggle-pointer-lock')"
          :title="$t('play.pointer_lock')"
        >
          <MousePointer2 :size="15" />
        </button>

        <button
          v-else-if="btnId === 'clipboard' && form.enableClipboard"
          type="button"
          class="play-hud-btn"
          @click="emit('sync-clipboard')"
          :title="$t('play.sync_clipboard')"
        >
          <ClipboardCopy :size="15" />
        </button>

        <button
          v-else-if="btnId === 'fileTransfer' && serverConfig.capabilities.fileTransfer"
          type="button"
          class="play-hud-btn play-hud-file-btn"
          :class="{ active: fileDrawerOpen || activeFileUploads > 0 }"
          @click="emit('toggle-file-drawer')"
          :title="$t('play.file_transfer')"
        >
          <FolderUp :size="15" />
          <span v-if="activeFileUploads > 0" class="play-hud-badge">{{ activeFileUploads }}</span>
        </button>

        <button
          v-else-if="btnId === 'scaleMode'"
          type="button"
          class="play-hud-btn play-hud-btn-text"
          :class="{ active: form.scaleMode === 'native' || isExactOneToOne }"
          @click="emit('toggle-scale-mode')"
          :title="$t('play.toggle_scale_mode')"
        >
          1:1
        </button>

        <button
          v-else-if="btnId === 'renderer'"
          type="button"
          class="play-hud-btn"
          :class="{ active: webglActive }"
          @click="emit('toggle-renderer')"
          :title="$t('play.toggle_renderer')"
        >
          <Sparkles :size="15" />
        </button>

        <button
          v-else-if="btnId === 'muteAudio'"
          type="button"
          class="play-hud-btn"
          :class="{ active: form.muteAudio }"
          @click="emit('toggle-audio-mute')"
          :title="$t('play.mute_audio')"
        >
          <VolumeX v-if="form.muteAudio" :size="15" />
          <Volume2 v-else :size="15" />
        </button>

        <button
          v-else-if="btnId === 'touchMode'"
          type="button"
          class="play-hud-btn play-hud-btn-text"
          :class="{ active: form.touchMode === 'ios' || form.touchMode === 'trackpad' }"
          @click="emit('toggle-touch-mode')"
          :title="$t('play.touch_mode') + ': ' + form.touchMode"
        >
          {{ form.touchMode === 'ios' ? '📱' : (form.touchMode === 'trackpad' ? '🖱' : '👆') }}
        </button>

        <button
          v-else-if="btnId === 'softKeyboard'"
          type="button"
          class="play-hud-btn"
          :class="{ active: softKeyboardOpen }"
          @click="emit('toggle-soft-keyboard')"
          :title="$t('play.custom_act_soft_keyboard')"
        >
          <Keyboard :size="15" />
        </button>

        <button
          v-else-if="btnId === 'vkeys'"
          type="button"
          class="play-hud-btn play-hud-btn-text"
          :class="{ active: hudKeysOpen }"
          @click="emit('toggle-hud-keys')"
          :title="$t('play.mobile_toolbar')"
        >
          ⌘
        </button>

        <button
          v-else-if="btnId === 'customButtons'"
          type="button"
          class="play-hud-btn"
          :class="{ active: customButtonsEnabled }"
          @click="emit('toggle-custom-buttons')"
          :title="$t('play.custom_buttons_toggle')"
        >
          <LayoutGrid :size="15" />
        </button>

        <button
          v-else-if="btnId === 'customButtonsEdit' && (customButtonsEnabled || customButtonsEditing)"
          type="button"
          class="play-hud-btn"
          :class="{ active: customButtonsEditing }"
          @click="emit('toggle-custom-buttons-edit')"
          :title="$t('play.custom_buttons_edit')"
        >
          <Pencil :size="14" />
        </button>

        <button
          v-else-if="btnId === 'perfOverlay'"
          type="button"
          class="play-hud-btn"
          :class="{ active: showPerfOverlay }"
          @click="emit('toggle-perf-overlay')"
          :title="$t('play.perf_overlay')"
        >
          <Activity :size="15" />
        </button>

        <button
          v-else-if="btnId === 'idr'"
          type="button"
          class="play-hud-btn"
          @click="emit('request-idr')"
          :title="$t('play.request_idr')"
        >
          <RefreshCw :size="14" />
        </button>

        <button
          v-else-if="btnId === 'disconnect'"
          type="button"
          class="play-hud-btn play-hud-btn-danger"
          @click="emit('disconnect')"
          :title="$t('play.disconnect')"
        >
          <PhoneOff :size="15" />
        </button>
      </template>

      <button
        v-if="viewportScale > 1.02"
        type="button"
        class="play-hud-btn play-hud-btn-text active"
        @click="emit('reset-viewport-zoom')"
        :title="$t('play.reset_zoom')"
      >
        {{ viewportScale.toFixed(1) }}×↺
      </button>

      <button
        type="button"
        class="play-hud-btn"
        :class="{ active: drawerOpen || hudCustomizerOpen }"
        @click="emit('toggle-drawer')"
        :title="$t('play.quick_settings')"
      >
        <SlidersHorizontal :size="15" />
      </button>

      <button
        type="button"
        class="play-hud-btn"
        @click="emit('set-hud-state', 'compact')"
        :title="$t('play.collapse_hud')"
      >
        <ChevronUp :size="15" />
      </button>
    </div>

    <div v-if="hudState === 'expanded' && hudKeysOpen" class="play-hud-vkeys-bar">
      <button
        type="button"
        class="play-mbtn"
        @pointerdown.prevent="emit('hold-mouse', 1, true)"
        @pointerup.prevent="emit('hold-mouse', 1, false)"
        @pointercancel.prevent="emit('hold-mouse', 1, false)"
      >
        L
      </button>
      <button
        type="button"
        class="play-mbtn"
        @pointerdown.prevent="emit('hold-mouse', 3, true)"
        @pointerup.prevent="emit('hold-mouse', 3, false)"
        @pointercancel.prevent="emit('hold-mouse', 3, false)"
      >
        R
      </button>
      <span class="play-mbar-sep"></span>
      <button type="button" class="play-mbtn" :class="{ active: stickyMods.cmd }" @click="emit('toggle-sticky-mod', 'cmd', 0x5b)">⌘</button>
      <button type="button" class="play-mbtn" :class="{ active: stickyMods.ctrl }" @click="emit('toggle-sticky-mod', 'ctrl', 0xa2)">⌃</button>
      <button type="button" class="play-mbtn" :class="{ active: stickyMods.alt }" @click="emit('toggle-sticky-mod', 'alt', 0xa4)">⌥</button>
      <button type="button" class="play-mbtn" :class="{ active: stickyMods.shift }" @click="emit('toggle-sticky-mod', 'shift', 0xa0)">⇧</button>
      <span class="play-mbar-sep"></span>
      <button type="button" class="play-mbtn" @click="emit('tap-key', 0x1b)">Esc</button>
      <button type="button" class="play-mbtn" @click="emit('tap-key', 0x09)">Tab</button>
      <button type="button" class="play-mbtn" @click="emit('tap-key', 0x08)">⌫</button>
      <button type="button" class="play-mbtn" @click="emit('tap-key', 0x0d)">↵</button>
    </div>

    <div v-if="connectionState === 'disconnected' && !connectionLost" class="play-hud-warn">
      {{ $t('play.reconnecting_banner') }}
    </div>
    <div v-if="hudToast" class="play-hud-toast">{{ hudToast }}</div>
  </div>

  <!-- Detailed Moonlight-style Performance Overlay (Ctrl+Alt+Shift+S) -->
  <div v-if="showPerfOverlay" class="play-perf-overlay">
    <div><strong>{{ (negotiated?.codec || '').toUpperCase() }}</strong> {{ stats.videoWidth || negotiated?.width }}×{{ stats.videoHeight || negotiated?.height }} @ {{ Math.round(stats.fps) }} fps</div>
    <div>Render: {{ stats.renderWidth }}×{{ stats.renderHeight }} ({{ windowSize.dpr }}× DPR, {{ webglActive ? 'WebGL2' : 'Native' }})</div>
    <div>Bitrate: {{ stats.bitrateMbps.toFixed(1) }} / {{ liveBitrateMbps }} Mbps {{ form.enableAbr ? '(ABR)' : '' }}</div>
    <div>Latency: RTT {{ stats.rttMs.toFixed(1) }} ms | Dec {{ stats.decodeMs.toFixed(1) }} ms | JB {{ stats.jitterBufferMs.toFixed(1) }} ms</div>
    <div>Health: Loss {{ stats.lossPct.toFixed(1) }}% | Drop {{ stats.framesDropped }} | NACK {{ stats.nackCount }} | PLI {{ stats.pliCount }} | Frz {{ stats.freezeCount }}</div>
    <div v-if="stats.iceRoute">Route: {{ stats.iceRoute.toUpperCase() }} ({{ stats.localCandidateType || '?' }} ↔ {{ stats.remoteCandidateType || '?' }}<span v-if="stats.iceProtocol">, {{ stats.iceProtocol }}</span>)</div>
  </div>
</template>

<script setup>
import { computed, onBeforeUnmount, reactive, ref, watch } from 'vue';
import {
  Activity,
  ChevronDown,
  ChevronUp,
  ChevronsUp,
  ClipboardCopy,
  FolderUp,
  GripVertical,
  Keyboard,
  LayoutGrid,
  Maximize2,
  Minimize2,
  MonitorPlay,
  MousePointer2,
  Pencil,
  PhoneOff,
  RefreshCw,
  SlidersHorizontal,
  Sparkles,
  Volume2,
  VolumeX,
} from 'lucide-vue-next';
import {
  buildHudStatReserves,
  createHudStatWidthState,
  formatHudStats,
  hasAnyVisibleStat,
  updateHudStatWidthState,
} from './hud_config.js';
import { clampHudRectPosition } from './play_settings.js';

const props = defineProps({
  hudState: { type: String, required: true },
  hudConfig: { type: Object, required: true },
  hudPos: { type: Object, required: true },
  hudKeysOpen: { type: Boolean, default: false },
  hudToast: { type: String, default: '' },
  connectionState: { type: String, default: 'new' },
  connectionLost: { type: Boolean, default: false },
  negotiated: { type: Object, default: null },
  negotiatedSummary: { type: String, default: '' },
  stats: { type: Object, required: true },
  adaptiveResState: { type: Object, required: true },
  liveBitrateMbps: { type: Number, default: 20 },
  abrPulse: { type: Boolean, default: false },
  viewportScale: { type: Number, default: 1 },
  softKeyboardOpen: { type: Boolean, default: false },
  isFullscreen: { type: Boolean, default: false },
  isPointerLocked: { type: Boolean, default: false },
  form: { type: Object, required: true },
  serverConfig: { type: Object, required: true },
  fileDrawerOpen: { type: Boolean, default: false },
  activeFileUploads: { type: Number, default: 0 },
  isExactOneToOne: { type: Boolean, default: false },
  webglActive: { type: Boolean, default: false },
  customButtonsEnabled: { type: Boolean, default: false },
  customButtonsEditing: { type: Boolean, default: false },
  showPerfOverlay: { type: Boolean, default: false },
  drawerOpen: { type: Boolean, default: false },
  hudCustomizerOpen: { type: Boolean, default: false },
  stickyMods: { type: Object, required: true },
  windowSize: { type: Object, required: true },
});

const emit = defineEmits([
  'set-hud-state',
  'reset-hud-position',
  'save-hud-position',
  'open-hud-customizer',
  'reset-viewport-zoom',
  'toggle-soft-keyboard',
  'toggle-fullscreen',
  'toggle-pointer-lock',
  'sync-clipboard',
  'toggle-file-drawer',
  'toggle-scale-mode',
  'toggle-renderer',
  'toggle-audio-mute',
  'toggle-touch-mode',
  'toggle-hud-keys',
  'toggle-custom-buttons',
  'toggle-custom-buttons-edit',
  'toggle-perf-overlay',
  'request-idr',
  'disconnect',
  'toggle-drawer',
  'hold-mouse',
  'toggle-sticky-mod',
  'tap-key',
]);

const hudRef = ref(null);
const hudDragging = ref(false);
let hudDragSession = null;

const statWidthState = reactive(createHudStatWidthState());

const formattedStats = computed(() => formatHudStats(props.stats, props.liveBitrateMbps));

watch(
  [formattedStats, () => props.form?.bitrateMbps, () => props.liveBitrateMbps],
  ([formatted, configuredBitrateMbps, liveBitrateMbps]) => {
    updateHudStatWidthState(statWidthState, formatted, {
      configuredBitrateMbps,
      liveBitrateMbps,
    });
  },
  { immediate: true }
);

const hudStatReserves = computed(() =>
  buildHudStatReserves(statWidthState, {
    configuredBitrateMbps: props.form?.bitrateMbps,
    liveBitrateMbps: props.liveBitrateMbps,
  })
);

const hudResolutionLabel = computed(() => {
  const w = props.stats.videoWidth || props.negotiated?.width || 0;
  const h = props.stats.videoHeight || props.negotiated?.height || 0;
  if (!w || !h) return '';
  if (props.adaptiveResState.scaled && props.adaptiveResState.baseWidth > 0 && props.adaptiveResState.baseHeight > 0) {
    return `${w}×${h} (↓${props.adaptiveResState.baseWidth}×${props.adaptiveResState.baseHeight})`;
  }
  return `${w}×${h}`;
});

const hudHasVisibleStats = computed(() => {
  if (!hasAnyVisibleStat(props.hudConfig)) return false;
  return Boolean(
    (props.hudConfig.stats.codec && props.negotiated?.codec) ||
      (props.hudConfig.stats.resolution && hudResolutionLabel.value) ||
      props.hudConfig.stats.fps ||
      props.hudConfig.stats.bitrate ||
      props.hudConfig.stats.rtt ||
      props.hudConfig.stats.decode ||
      props.hudConfig.stats.loss
  );
});

const visibleHudButtons = computed(() =>
  props.hudConfig.buttonOrder.filter((id) => Boolean(props.hudConfig.visibleButtons[id]))
);

const hudWrapperStyle = computed(() => {
  const base = {
    '--hud-scale': String(props.hudConfig.scale),
    '--hud-opacity': String(props.hudConfig.opacity),
  };
  if (!props.hudPos.custom) return base;
  return {
    ...base,
    left: `${props.hudPos.x}px`,
    top: `${props.hudPos.y}px`,
    transform: 'none',
  };
});

const hudFlipUp = computed(() => {
  return props.hudPos.custom && props.hudPos.y > props.windowSize.height * 0.72;
});

const connectionDotClass = computed(() => {
  if (props.connectionState === 'connected') return 'dot-ok';
  if (props.connectionState === 'failed' || props.connectionState === 'disconnected') return 'dot-err';
  return 'dot-warn';
});

function clampPosition() {
  if (!props.hudPos.custom || !hudRef.value) return;
  const rect = hudRef.value.getBoundingClientRect();
  if (!rect.width && !rect.height) return;
  const clamped = clampHudRectPosition({
    x: props.hudPos.x,
    y: props.hudPos.y,
    width: rect.width,
    height: rect.height,
    viewportWidth: window.innerWidth,
    viewportHeight: window.innerHeight,
    pad: 6,
  });
  props.hudPos.x = clamped.x;
  props.hudPos.y = clamped.y;
}

function detachHudDragListeners() {
  window.removeEventListener('pointermove', onHudWindowPointerMove);
  window.removeEventListener('pointerup', onHudWindowPointerUp);
  window.removeEventListener('pointercancel', onHudWindowPointerUp);
}

function onHudPointerDown(e, isIconMode) {
  if (hudDragSession) return;
  if (e.pointerType === 'mouse' && e.button !== 0) return;
  if (!isIconMode && e.target instanceof Element && e.target.closest('button, input, select, textarea, a')) {
    return;
  }
  const wrapperEl = hudRef.value;
  if (!wrapperEl) return;

  e.preventDefault();
  const rect = wrapperEl.getBoundingClientRect();
  hudDragSession = {
    pointerId: e.pointerId,
    isIconMode,
    startX: e.clientX,
    startY: e.clientY,
    origX: rect.left,
    origY: rect.top,
    width: rect.width,
    height: rect.height,
    moved: false,
  };
  window.addEventListener('pointermove', onHudWindowPointerMove);
  window.addEventListener('pointerup', onHudWindowPointerUp);
  window.addEventListener('pointercancel', onHudWindowPointerUp);
}

function onHudWindowPointerMove(e) {
  if (!hudDragSession || hudDragSession.pointerId !== e.pointerId) return;
  const dx = e.clientX - hudDragSession.startX;
  const dy = e.clientY - hudDragSession.startY;
  if (!hudDragSession.moved) {
    if (Math.hypot(dx, dy) < 6) return;
    hudDragSession.moved = true;
    hudDragging.value = true;
    props.hudPos.custom = true;
  }
  const clamped = clampHudRectPosition({
    x: hudDragSession.origX + dx,
    y: hudDragSession.origY + dy,
    width: hudDragSession.width,
    height: hudDragSession.height,
    viewportWidth: window.innerWidth,
    viewportHeight: window.innerHeight,
    pad: 6,
  });
  props.hudPos.x = clamped.x;
  props.hudPos.y = clamped.y;
}

function onHudWindowPointerUp(e) {
  if (!hudDragSession || hudDragSession.pointerId !== e.pointerId) return;
  const drag = hudDragSession;
  hudDragSession = null;
  hudDragging.value = false;
  detachHudDragListeners();

  if (drag.moved) {
    emit('save-hud-position');
  } else if (drag.isIconMode && e.type !== 'pointercancel') {
    emit('set-hud-state', 'expanded');
  }
}

function containsNode(node) {
  return Boolean(hudRef.value && node instanceof Node && hudRef.value.contains(node));
}

onBeforeUnmount(() => {
  detachHudDragListeners();
  hudDragSession = null;
  hudDragging.value = false;
});

defineExpose({
  containsNode,
  clampPosition,
});
</script>

<style scoped>
.play-hud-wrapper {
  position: fixed;
  top: 10px;
  left: 50%;
  transform: translateX(-50%);
  z-index: var(--play-z-hud);
  display: flex;
  flex-direction: column;
  align-items: center;
  gap: 6px;
  pointer-events: none;
}

.play-hud-wrapper-bottom {
  flex-direction: column-reverse;
}

.play-hud-icon-btn {
  pointer-events: auto;
  touch-action: none;
  user-select: none;
  -webkit-user-select: none;
  position: relative;
  display: inline-flex;
  align-items: center;
  justify-content: center;
  width: calc(34px * var(--hud-scale, 1));
  height: calc(34px * var(--hud-scale, 1));
  padding: 0;
  border-radius: var(--play-radius-pill);
  border: 1px solid var(--play-border-strong);
  background: var(--play-surface-bar);
  backdrop-filter: var(--play-blur-bar);
  -webkit-backdrop-filter: var(--play-blur-bar);
  color: var(--play-text);
  box-shadow: var(--play-shadow-bar);
  opacity: var(--hud-opacity, 0.95);
  cursor: pointer !important;
  transition: opacity 150ms ease, background-color 150ms ease, border-color 150ms ease, transform 120ms ease;
}

.play-hud-icon-btn :deep(svg) {
  width: calc(16px * var(--hud-scale, 1));
  height: calc(16px * var(--hud-scale, 1));
}

@media (hover: hover) {
  .play-hud-icon-btn:hover {
    background: var(--play-surface-bar-solid);
    border-color: var(--play-border-accent);
  }
}

.play-hud-wrapper.play-hud-hover-opaque .play-hud-icon-btn:hover,
.play-hud-wrapper.play-hud-hover-opaque .play-hud-pill:hover {
  opacity: 1;
}

.play-hud-wrapper.play-hud-no-blur .play-hud-pill,
.play-hud-wrapper.play-hud-no-blur .play-hud-icon-btn,
.play-hud-wrapper.play-hud-no-blur .play-hud-vkeys-bar {
  backdrop-filter: none;
  -webkit-backdrop-filter: none;
  background: var(--play-surface-bar-solid);
}

.play-hud-icon-btn.play-hud-dragging {
  opacity: 0.95;
  cursor: grabbing !important;
  border-color: var(--play-border-accent-strong);
}

.play-hud-icon-dot {
  position: absolute;
  top: calc(4px * var(--hud-scale, 1));
  right: calc(4px * var(--hud-scale, 1));
  width: calc(6px * var(--hud-scale, 1));
  height: calc(6px * var(--hud-scale, 1));
  border-radius: 50%;
  border: 1px solid rgba(15, 23, 42, 0.9);
  pointer-events: none;
}

.play-hud-grip {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  color: rgba(203, 213, 225, 0.58);
  padding: 2px 1px;
  margin-left: -2px;
  cursor: grab !important;
  flex-shrink: 0;
  transition: color 140ms ease;
}

.play-hud-grip :deep(svg) {
  width: calc(13px * var(--hud-scale, 1));
  height: calc(13px * var(--hud-scale, 1));
}

.play-hud-grip:hover {
  color: #f8fafc;
}

.play-hud-pill {
  pointer-events: auto;
  touch-action: none;
  user-select: none;
  -webkit-user-select: none;
  cursor: grab !important;
  display: inline-flex;
  align-items: center;
  gap: calc(6px * var(--hud-scale, 1));
  padding: calc(5px * var(--hud-scale, 1)) calc(10px * var(--hud-scale, 1));
  border-radius: var(--play-radius-pill);
  background: var(--play-surface-bar);
  backdrop-filter: var(--play-blur-bar);
  -webkit-backdrop-filter: var(--play-blur-bar);
  border: 1px solid var(--play-border);
  color: var(--play-text);
  font-size: calc(12px * var(--hud-scale, 1));
  box-shadow: var(--play-shadow-bar);
  opacity: var(--hud-opacity, 0.95);
  transition: opacity 150ms ease, border-color 140ms ease;
}

.play-hud-pill.play-hud-dragging,
.play-hud-pill.play-hud-dragging .play-hud-grip {
  cursor: grabbing !important;
  border-color: var(--play-border-accent-strong);
  opacity: 0.96;
}

.play-hud-codec {
  padding: calc(1px * var(--hud-scale, 1)) calc(6px * var(--hud-scale, 1));
  border-radius: var(--play-radius-pill);
  background: var(--play-accent-soft);
  border: 1px solid var(--play-accent-border);
  color: var(--play-accent-text);
  font-size: calc(10px * var(--hud-scale, 1));
  font-weight: 700;
  letter-spacing: 0.04em;
}

.play-hud-pill-compact {
  flex-wrap: nowrap !important;
  white-space: nowrap;
}

.play-hud-stats {
  display: inline-flex;
  align-items: center;
  gap: calc(10px * var(--hud-scale, 1));
  font-variant-numeric: tabular-nums;
  white-space: nowrap;
}

.play-hud-stat-mini {
  font-variant-numeric: tabular-nums;
  white-space: nowrap;
}

.play-hud-stat-slot {
  display: inline-grid;
  align-items: baseline;
  justify-items: end;
  font-variant-numeric: tabular-nums;
  white-space: nowrap;
}

.play-hud-stat-slot > * {
  grid-area: 1 / 1;
}

.play-hud-stat-ghost {
  visibility: hidden;
  pointer-events: none;
  user-select: none;
  -webkit-user-select: none;
}

.play-hud-stat-prefixed {
  display: inline-flex;
  align-items: baseline;
  gap: 0.3em;
  font-variant-numeric: tabular-nums;
  white-space: nowrap;
}

.play-hud-target {
  color: rgba(248, 250, 252, 0.48);
  font-weight: 400;
  transition: color 300ms ease;
}

.play-hud-target-pulse {
  color: #fbbf24;
}

.play-hud-sep {
  width: 1px;
  height: calc(16px * var(--hud-scale, 1));
  background: rgba(255, 255, 255, 0.18);
  margin: 0 2px;
}

.play-status-dot {
  width: calc(8px * var(--hud-scale, 1));
  height: calc(8px * var(--hud-scale, 1));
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
  width: calc(28px * var(--hud-scale, 1));
  height: calc(28px * var(--hud-scale, 1));
  border-radius: 999px;
  border: none;
  background: rgba(255, 255, 255, 0.08);
  color: #f8fafc;
  cursor: pointer !important;
  flex-shrink: 0;
  transition: background-color 140ms ease, color 140ms ease;
}

.play-hud-btn :deep(svg) {
  width: calc(15px * var(--hud-scale, 1));
  height: calc(15px * var(--hud-scale, 1));
}

@media (hover: hover) {
  .play-hud-btn:hover:not(.active) {
    background: rgba(255, 255, 255, 0.2);
  }
}

.play-hud-btn.active {
  background: var(--play-accent-bg);
  color: var(--play-accent-fg);
}

.play-hud-btn-text {
  width: auto;
  padding: 0 calc(8px * var(--hud-scale, 1));
  font-size: calc(11px * var(--hud-scale, 1));
  font-weight: 700;
  letter-spacing: 0.02em;
}

.play-hud-btn-danger {
  background: rgba(220, 38, 38, 0.85);
  color: #ffffff;
}

@media (hover: hover) {
  .play-hud-btn-danger:hover {
    background: rgba(239, 68, 68, 0.95);
  }
}

.play-hud-file-btn {
  position: relative;
}

.play-hud-badge {
  position: absolute;
  top: -4px;
  right: -4px;
  min-width: 15px;
  height: 15px;
  padding: 0 3px;
  border-radius: var(--play-radius-pill);
  background: var(--play-accent);
  color: var(--play-accent-fg);
  font-size: 10px;
  font-weight: 700;
  line-height: 15px;
  text-align: center;
  box-shadow: 0 1px 4px rgba(0, 0, 0, 0.45);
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

.play-hud-warn {
  pointer-events: none;
  padding: 4px 12px;
  border-radius: 999px;
  background: rgba(180, 83, 9, 0.92);
  color: #fffbeb;
  font-size: 12px;
  border: 1px solid rgba(251, 191, 36, 0.45);
}

.play-perf-overlay {
  position: fixed;
  top: max(56px, calc(env(safe-area-inset-top) + 48px));
  left: max(12px, env(safe-area-inset-left));
  z-index: var(--play-z-perf);
  pointer-events: none;
  padding: 8px 12px;
  border-radius: 10px;
  background: var(--play-surface-bar);
  backdrop-filter: var(--play-blur-bar);
  -webkit-backdrop-filter: var(--play-blur-bar);
  border: 1px solid var(--play-border);
  color: var(--play-text-secondary);
  font-family: ui-monospace, SFMono-Regular, Menlo, Consolas, monospace;
  font-size: 11px;
  line-height: 1.5;
  font-variant-numeric: tabular-nums;
  min-width: min(54ch, calc(100vw - 24px));
}

.play-hud-vkeys-bar {
  pointer-events: auto;
  cursor: default !important;
  display: inline-flex;
  align-items: center;
  gap: 3px;
  padding: 3px 6px;
  border-radius: 10px;
  background: var(--play-surface-bar);
  backdrop-filter: var(--play-blur-bar);
  -webkit-backdrop-filter: var(--play-blur-bar);
  border: 1px solid var(--play-border);
  box-shadow: var(--play-shadow-bar);
  overflow-x: auto;
  scrollbar-width: none;
  max-width: calc(100vw - 12px);
}

.play-hud-vkeys-bar::-webkit-scrollbar {
  display: none;
}

.play-mbar-sep {
  width: 1px;
  height: 14px;
  background: var(--play-border-strong);
  flex-shrink: 0;
  margin: 0 1px;
}

.play-mbtn {
  flex-shrink: 0;
  display: inline-flex;
  align-items: center;
  justify-content: center;
  min-width: 26px;
  height: 24px;
  padding: 0 6px;
  border-radius: var(--play-radius-sm);
  border: 1px solid var(--play-border);
  background: var(--play-surface-control);
  color: var(--play-text);
  font-size: 11px;
  font-weight: 600;
  line-height: 1;
  cursor: pointer !important;
}

.play-mbtn.active {
  background: var(--play-accent-bg);
  border-color: var(--play-accent-border);
  color: var(--play-accent-fg);
}

@media (max-width: 768px) {
  .play-hud-wrapper {
    top: max(4px, env(safe-area-inset-top));
    width: max-content;
    max-width: calc(100vw - 10px);
  }
  .play-hud-pill {
    flex-wrap: wrap;
    justify-content: center;
    gap: calc(4px * var(--hud-scale, 1));
    padding: calc(3px * var(--hud-scale, 1)) calc(7px * var(--hud-scale, 1));
    max-width: calc(100vw - 10px);
    border-radius: 14px;
    font-size: calc(11px * var(--hud-scale, 1));
  }
  .play-hud-pill-compact {
    flex-wrap: nowrap;
    gap: calc(5px * var(--hud-scale, 1));
    padding: calc(2px * var(--hud-scale, 1)) calc(7px * var(--hud-scale, 1));
  }
  .play-hud-btn {
    width: calc(24px * var(--hud-scale, 1));
    height: calc(24px * var(--hud-scale, 1));
    flex-shrink: 0;
  }
  .play-hud-btn :deep(svg) {
    width: calc(13px * var(--hud-scale, 1));
    height: calc(13px * var(--hud-scale, 1));
  }
  .play-hud-btn-text {
    width: auto;
    min-width: calc(24px * var(--hud-scale, 1));
    padding: 0 calc(6px * var(--hud-scale, 1));
  }
  .play-hud-stats {
    gap: calc(6px * var(--hud-scale, 1));
  }
}
</style>
