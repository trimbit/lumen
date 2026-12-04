<template>
  <PlayDrawer
    ref="drawerRef"
    :open="open"
    :streaming="streaming"
    size="sm"
    :title="$t('play.quick_settings')"
    @close="emit('close')"
  >
    <template #icon>
      <SlidersHorizontal :size="15" />
    </template>

    <!-- Audio & Mic -->
    <div class="play-drawer-section">
      <div class="play-drawer-row">
        <span>{{ $t('play.volume') }}: <strong>{{ form.volume }}%</strong></span>
        <div class="d-flex gap-1">
          <button type="button" class="play-chip" :class="{ active: form.muteAudio }" @click="emit('toggle-audio-mute')">
            <VolumeX v-if="form.muteAudio" :size="13" />
            <Volume2 v-else :size="13" />
          </button>
          <button
            v-if="hasActiveMic"
            type="button"
            class="play-chip"
            :class="{ active: micMuted }"
            @click="emit('toggle-mic-mute')"
            :title="$t('play.mute_mic')"
          >
            <MicOff v-if="micMuted" :size="13" />
            <Mic v-else :size="13" />
          </button>
        </div>
      </div>
      <input type="range" class="form-range" min="0" max="100" step="2" v-model.number="form.volume" @input="emit('volume-change')" />
    </div>

    <!-- Video & Bitrate -->
    <div class="play-drawer-section">
      <div class="play-drawer-row">
        <span>{{ $t('play.bitrate') }}: <strong>{{ liveBitrateMbps }} Mbps</strong></span>
        <label class="play-toggle-inline">
          <input type="checkbox" :checked="form.enableAbr" @change="emit('toggle-live-abr', $event.target.checked)" />
          <span>ABR</span>
        </label>
      </div>
      <input
        type="range"
        class="form-range"
        min="1"
        max="150"
        step="1"
        :value="liveBitrateMbps"
        @input="emit('update:liveBitrateMbps', Number($event.target.value))"
        @change="emit('commit-live-bitrate')"
      />
      <div class="play-drawer-chips">
        <button
          v-if="serverConfig.capabilities.adaptiveResolution"
          type="button"
          class="play-chip"
          :class="{ active: form.enableAdaptiveResolution }"
          @click="emit('toggle-live-adaptive-resolution', !form.enableAdaptiveResolution)"
        >
          {{ $t('play.adaptive_resolution_chip') }}
        </button>
        <button type="button" class="play-chip" :class="{ active: form.dynamicResize }" @click="form.dynamicResize = !form.dynamicResize">
          {{ $t('play.dynamic_resize') }}
        </button>
        <button type="button" class="play-chip" @click="emit('fit-window-now')">
          {{ $t('play.fit_window_now') }}
        </button>
        <button type="button" class="play-chip" :class="{ active: form.scaleMode === 'native' }" @click="emit('toggle-scale-mode')">
          1:1
        </button>
        <button type="button" class="play-chip" :class="{ active: webglActive }" @click="emit('toggle-renderer')">
          WebGL2
        </button>
        <button type="button" class="play-chip" :class="{ active: showPerfOverlay }" @click="emit('toggle-perf-overlay')">
          {{ $t('play.perf_overlay') }}
        </button>
      </div>
      <div v-if="webglActive" class="play-drawer-row mt-2">
        <span>{{ $t('play.sharpness') }}: <strong>{{ Math.round(form.sharpness * 100) }}%</strong></span>
        <input type="range" class="form-range w-50" min="0" max="0.75" step="0.05" v-model.number="form.sharpness" @input="emit('sharpness-change')" />
      </div>
      <div v-if="serverConfig.capabilities.hidpiScale" class="mt-2">
        <div class="play-drawer-row mb-1">
          <span>
            {{ $t('play.scale') }}: <strong>{{ formatScaleLabel(liveScale) }}</strong>
            <span v-if="liveLogicalPreview" class="text-muted ms-1">
              ({{ liveLogicalPreview.width }}×{{ liveLogicalPreview.height }})
            </span>
          </span>
          <span v-if="scaleUpdating" class="small text-muted">…</span>
        </div>
        <div class="play-drawer-chips">
          <button
            v-for="opt in HIDPI_SCALE_OPTIONS"
            :key="opt.value"
            type="button"
            class="play-chip"
            :class="{ active: Math.abs(liveScale - opt.value) < 0.005 }"
            :disabled="scaleUpdating"
            @click="emit('select-live-scale', opt.value)"
          >
            {{ opt.label }}
          </button>
        </div>
      </div>
    </div>

    <!-- Host Display & Cursor -->
    <div class="play-drawer-section">
      <div v-if="serverConfig.displays.length > 0" class="mb-2">
        <div class="play-drawer-label">{{ $t('play.host_display') }}</div>
        <div class="play-drawer-chips">
          <button
            v-for="d in serverConfig.displays"
            :key="d.index"
            type="button"
            class="play-chip"
            :class="{ active: activeDisplayIndex === d.index }"
            @click="emit('switch-host-display', d.index)"
          >
            <Monitor :size="12" class="me-1" />#{{ d.index + 1 }}
          </button>
        </div>
      </div>
      <div class="play-drawer-chips">
        <template v-if="serverConfig.capabilities.localCursor">
          <button
            type="button"
            class="play-chip"
            :class="{ active: effectiveCursorMode === 'remote' }"
            @click="emit('select-cursor-mode', 'remote')"
          >
            <MousePointer2 :size="12" class="me-1" />{{ $t('play.cursor_remote') }}
          </button>
          <button
            type="button"
            class="play-chip"
            :class="{ active: effectiveCursorMode === 'local' }"
            :title="localCursorSupported ? '' : $t('play.cursor_local_touch_hint')"
            @click="emit('select-cursor-mode', 'local')"
          >
            <MousePointer2 :size="12" class="me-1" />{{ $t('play.cursor_local_short') }}
          </button>
        </template>
        <template v-else>
          <button type="button" class="play-chip" :class="{ active: hostCursorEnabled }" @click="emit('toggle-host-cursor')">
            {{ $t('play.host_cursor') }}
          </button>
          <button
            type="button"
            class="play-chip"
            :class="{ active: form.hideLocalCursor }"
            @click="form.hideLocalCursor = !form.hideLocalCursor"
          >
            {{ $t('play.hide_local_cursor') }}
          </button>
        </template>
      </div>
    </div>

    <!-- Input & Touch -->
    <div class="play-drawer-section">
      <div class="play-drawer-chips">
        <button
          type="button"
          class="play-chip"
          :class="{ active: form.mouseMode === 'desktop' }"
          @click="form.mouseMode = 'desktop'"
        >
          Desktop
        </button>
        <button
          type="button"
          class="play-chip"
          :class="{ active: form.mouseMode === 'gaming' }"
          @click="form.mouseMode = 'gaming'"
        >
          Gaming
        </button>
        <button
          type="button"
          class="play-chip"
          :class="{ active: form.touchMode === 'ios' }"
          @click="form.touchMode = 'ios'"
        >
          {{ $t('play.touch_ios') }}
        </button>
        <button
          type="button"
          class="play-chip"
          :class="{ active: form.touchMode === 'trackpad' }"
          @click="form.touchMode = 'trackpad'"
        >
          {{ $t('play.touch_trackpad') }}
        </button>
        <button
          type="button"
          class="play-chip"
          :class="{ active: form.touchMode === 'direct' }"
          @click="form.touchMode = 'direct'"
        >
          {{ $t('play.touch_direct') }}
        </button>
      </div>
      <div v-if="form.touchMode === 'trackpad'" class="play-drawer-row mt-2">
        <span>{{ $t('play.trackpad_sensitivity') }}: <strong>{{ form.trackpadSensitivity.toFixed(1) }}×</strong></span>
        <input type="range" class="form-range w-50" min="0.6" max="3.0" step="0.1" v-model.number="form.trackpadSensitivity" />
      </div>
      <div class="play-drawer-chips mt-2">
        <button type="button" class="play-chip" :class="{ active: form.swapCtrlMeta }" @click="form.swapCtrlMeta = !form.swapCtrlMeta">
          Ctrl ⇄ Cmd
        </button>
        <button type="button" class="play-chip" :class="{ active: form.swapMouseButtons }" @click="form.swapMouseButtons = !form.swapMouseButtons">
          {{ $t('play.swap_mouse_buttons') }}
        </button>
        <button type="button" class="play-chip" :class="{ active: form.reverseScroll }" @click="form.reverseScroll = !form.reverseScroll">
          {{ $t('play.reverse_scroll') }}
        </button>
        <button type="button" class="play-chip" :class="{ active: form.keyboardLift }" @click="form.keyboardLift = !form.keyboardLift">
          {{ $t('play.keyboard_lift') }}
        </button>
        <button v-if="viewportScale > 1.02" type="button" class="play-chip active" @click="emit('reset-viewport-zoom')">
          {{ $t('play.reset_zoom') }} ({{ viewportScale.toFixed(1) }}×)
        </button>
        <button type="button" class="play-chip" :class="{ active: form.muteOnFocusLoss }" @click="form.muteOnFocusLoss = !form.muteOnFocusLoss">
          {{ $t('play.mute_on_focus_loss') }}
        </button>
      </div>
    </div>

    <!-- Custom On-Screen Buttons -->
    <div class="play-drawer-section">
      <div class="play-drawer-row">
        <span>{{ $t('play.custom_buttons') }}</span>
        <div class="d-flex gap-1">
          <button
            type="button"
            class="play-chip"
            :class="{ active: customButtonsState.enabled }"
            @click="emit('toggle-custom-buttons')"
          >
            {{ customButtonsState.enabled ? $t('play.custom_enabled') : $t('play.custom_disabled') }}
          </button>
          <button
            type="button"
            class="play-chip"
            :class="{ active: customButtonsEditing }"
            @click="emit('open-custom-buttons-edit')"
          >
            {{ $t('play.custom_edit_layout') }}
          </button>
        </div>
      </div>
      <div class="play-drawer-chips mt-1">
        <button
          v-for="p in customButtonsState.profiles"
          :key="p.id"
          type="button"
          class="play-chip"
          :class="{ active: customButtonsState.activeProfileId === p.id }"
          @click="emit('select-custom-profile', p.id)"
        >
          {{ p.name }}
        </button>
      </div>
      <div class="play-drawer-chips mt-2">
        <button type="button" class="play-chip" @click="emit('open-custom-profile-manager')">
          {{ $t('play.custom_manage_profiles') }}
        </button>
        <button type="button" class="play-chip" @click="emit('open-custom-transfer', 'import')">
          {{ $t('play.custom_import_export_short') }}
        </button>
      </div>
      <div v-if="customButtonsState.enabled" class="play-drawer-row mt-2">
        <span>{{ $t('play.custom_global_opacity') }}: <strong>{{ Math.round(customButtonsState.globalOpacity * 100) }}%</strong></span>
        <input
          type="range"
          class="form-range w-50"
          min="0.25"
          max="1"
          step="0.05"
          v-model.number="customButtonsState.globalOpacity"
        />
      </div>
    </div>

    <!-- HUD Toolbar Customization -->
    <div class="play-drawer-section">
      <div class="play-drawer-row">
        <span>{{ $t('play.hud_toolbar') }}</span>
        <div class="d-flex gap-1">
          <button
            v-if="hasCustomHudPos"
            type="button"
            class="play-chip"
            @click="emit('reset-hud-position')"
          >
            {{ $t('play.hud_reset_position') }}
          </button>
          <button
            type="button"
            class="play-chip active"
            @click="emit('open-hud-customizer')"
          >
            {{ $t('play.hud_customize_btn') }}
          </button>
        </div>
      </div>
      <div class="play-drawer-chips mb-2">
        <button
          type="button"
          class="play-chip"
          :class="{ active: hudState === 'expanded' }"
          @click="emit('set-hud-state', 'expanded')"
        >
          {{ $t('play.hud_state_expanded') }}
        </button>
        <button
          type="button"
          class="play-chip"
          :class="{ active: hudState === 'compact' }"
          @click="emit('set-hud-state', 'compact')"
        >
          {{ $t('play.hud_state_compact') }}
        </button>
        <button
          type="button"
          class="play-chip"
          :class="{ active: hudState === 'icon' }"
          @click="emit('set-hud-state', 'icon')"
        >
          {{ $t('play.hud_icon') }}
        </button>
      </div>
      <div class="play-drawer-row">
        <span>{{ $t('play.hud_size') }}: <strong>{{ Math.round(hudConfig.scale * 100) }}%</strong></span>
        <input
          type="range"
          class="form-range w-50"
          :min="HUD_SCALE_MIN"
          :max="HUD_SCALE_MAX"
          :step="HUD_SCALE_STEP"
          v-model.number="hudConfig.scale"
        />
      </div>
      <div class="play-drawer-row">
        <span>{{ $t('play.hud_opacity') }}: <strong>{{ Math.round(hudConfig.opacity * 100) }}%</strong></span>
        <input
          type="range"
          class="form-range w-50"
          :min="HUD_OPACITY_MIN"
          :max="HUD_OPACITY_MAX"
          :step="HUD_OPACITY_STEP"
          v-model.number="hudConfig.opacity"
        />
      </div>
      <div class="play-drawer-row mb-0">
        <span>{{ $t('play.panel_opacity') }}: <strong>{{ Math.round(hudConfig.panelOpacity * 100) }}%</strong></span>
        <input
          type="range"
          class="form-range w-50"
          :min="PANEL_OPACITY_MIN"
          :max="PANEL_OPACITY_MAX"
          :step="PANEL_OPACITY_STEP"
          v-model.number="hudConfig.panelOpacity"
        />
      </div>
    </div>

    <!-- Host Platform Shortcuts -->
    <div class="play-drawer-section">
      <div class="play-drawer-chips">
        <template v-if="isMacHost">
          <button type="button" class="play-chip" @click="emit('send-host-combo', [0x5b], 0x20, 0x08)">⌘ Space</button>
          <button type="button" class="play-chip" @click="emit('send-host-combo', [0x5b], 0x09, 0x08)">⌘ Tab</button>
        </template>
        <template v-else>
          <button type="button" class="play-chip" @click="emit('send-host-combo', [0x5b], 0x44, 0x08)">Win+D</button>
          <button type="button" class="play-chip" @click="emit('send-host-combo', [0xa4], 0x09, 0x04)">Alt+Tab</button>
        </template>
        <button type="button" class="play-chip" @click="emit('tap-key', 0x1b)">Esc</button>
        <button type="button" class="play-chip" @click="emit('tap-key', 0x09)">Tab</button>
        <button type="button" class="play-chip play-chip-danger" @click="emit('disconnect')">
          <PhoneOff :size="12" class="me-1" />{{ $t('play.disconnect') }}
        </button>
      </div>
    </div>

    <div class="play-drawer-hint">
      Ctrl+Alt+Shift + Q(Quit) · S(Stats) · Z(Lock) · X(Full) · M(Mouse) · D(Menu)
    </div>
  </PlayDrawer>
</template>

<script setup>
import { ref } from 'vue';
import {
  Mic,
  MicOff,
  Monitor,
  MousePointer2,
  PhoneOff,
  SlidersHorizontal,
  Volume2,
  VolumeX,
} from 'lucide-vue-next';
import PlayDrawer from './PlayDrawer.vue';
import {
  HUD_OPACITY_MAX,
  HUD_OPACITY_MIN,
  HUD_OPACITY_STEP,
  HUD_SCALE_MAX,
  HUD_SCALE_MIN,
  HUD_SCALE_STEP,
  PANEL_OPACITY_MAX,
  PANEL_OPACITY_MIN,
  PANEL_OPACITY_STEP,
} from './hud_config.js';
import { HIDPI_SCALE_OPTIONS, formatScaleLabel } from './play_settings.js';

defineProps({
  open: { type: Boolean, default: false },
  streaming: { type: Boolean, default: true },
  form: { type: Object, required: true },
  serverConfig: { type: Object, required: true },
  hudConfig: { type: Object, required: true },
  hudState: { type: String, required: true },
  hasCustomHudPos: { type: Boolean, default: false },
  customButtonsState: { type: Object, required: true },
  customButtonsEditing: { type: Boolean, default: false },
  isMacHost: { type: Boolean, default: true },
  liveBitrateMbps: { type: Number, default: 20 },
  liveScale: { type: Number, default: 1.0 },
  liveLogicalPreview: { type: Object, default: null },
  scaleUpdating: { type: Boolean, default: false },
  hasActiveMic: { type: Boolean, default: false },
  micMuted: { type: Boolean, default: false },
  activeDisplayIndex: { type: Number, default: 0 },
  effectiveCursorMode: { type: String, default: 'remote' },
  localCursorSupported: { type: Boolean, default: true },
  hostCursorEnabled: { type: Boolean, default: true },
  webglActive: { type: Boolean, default: false },
  showPerfOverlay: { type: Boolean, default: false },
  viewportScale: { type: Number, default: 1 },
});

const emit = defineEmits([
  'close',
  'toggle-audio-mute',
  'toggle-mic-mute',
  'volume-change',
  'update:liveBitrateMbps',
  'commit-live-bitrate',
  'toggle-live-abr',
  'toggle-live-adaptive-resolution',
  'fit-window-now',
  'toggle-scale-mode',
  'toggle-renderer',
  'toggle-perf-overlay',
  'sharpness-change',
  'select-live-scale',
  'switch-host-display',
  'select-cursor-mode',
  'toggle-host-cursor',
  'reset-viewport-zoom',
  'toggle-custom-buttons',
  'open-custom-buttons-edit',
  'select-custom-profile',
  'open-custom-profile-manager',
  'open-custom-transfer',
  'reset-hud-position',
  'open-hud-customizer',
  'set-hud-state',
  'send-host-combo',
  'tap-key',
  'disconnect',
]);

const drawerRef = ref(null);

function containsNode(node) {
  return Boolean(drawerRef.value?.containsNode?.(node));
}

defineExpose({
  containsNode,
});
</script>

<style scoped>
.play-drawer-section {
  padding-bottom: 10px;
  border-bottom: 1px solid var(--play-border-subtle);
}

.play-drawer-row {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
  margin-bottom: 4px;
}

.play-drawer-label {
  font-size: 11px;
  color: var(--play-text-muted);
  margin-bottom: 6px;
}

.play-drawer-chips {
  display: flex;
  flex-wrap: wrap;
  gap: 6px;
}

.play-chip {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  padding: 4px 9px;
  border-radius: var(--play-radius-control);
  border: 1px solid var(--play-border-strong);
  background: var(--play-surface-control);
  color: var(--play-text);
  font-size: 11px;
  cursor: pointer !important;
  transition: background-color 140ms ease, border-color 140ms ease;
}

@media (hover: hover) {
  .play-chip:hover:not(.active):not(:disabled) {
    background: var(--play-surface-control-hover);
  }
}

.play-chip.active {
  background: var(--play-accent-bg);
  border-color: var(--play-accent-border);
  color: var(--play-accent-fg);
}

.play-chip-danger {
  background: var(--play-danger-bg);
  border-color: var(--play-danger-border);
  color: #ffffff;
}

@media (hover: hover) {
  .play-chip-danger:hover:not(:disabled) {
    background: var(--play-danger-hover);
  }
}

.play-chip:disabled {
  opacity: 0.5;
  cursor: wait !important;
}

.play-toggle-inline {
  display: inline-flex;
  align-items: center;
  gap: 4px;
  cursor: pointer !important;
  font-size: 11px;
}

.play-drawer-hint {
  font-size: 10px;
  color: #94a3b8;
  line-height: 1.4;
}
</style>
