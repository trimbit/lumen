<template>
  <div
    v-if="open"
    ref="rootRef"
    class="hc-drawer"
    :class="{ 'hc-drawer-pre': !streaming }"
    @mousedown="onMouseDown"
    @keydown.stop
    @keyup.stop
  >
    <div class="hc-header">
      <div class="hc-title-group">
        <SlidersHorizontal :size="15" />
        <span class="hc-title">{{ $t('play.hud_customize_title') }}</span>
      </div>
      <div class="hc-header-actions">
        <button
          type="button"
          class="hc-icon-btn"
          @click="resetAll"
          :title="$t('play.reset_defaults')"
        >
          <RotateCcw :size="14" />
        </button>
        <button
          type="button"
          class="hc-icon-btn"
          @click="emit('close')"
          :title="$t('play.close')"
        >
          <X :size="15" />
        </button>
      </div>
    </div>

    <div class="hc-body">
      <!-- Live preview strip when customizing before connecting -->
      <div v-if="!streaming" class="hc-preview-stage">
        <div class="hc-preview-caption">{{ $t('play.hud_preview') }}</div>
        <div class="hc-preview-scroll">
          <div
            class="hc-preview-pill"
            :class="{
              'hc-preview-hover-opaque': config.hoverOpaque,
              'hc-preview-no-blur': !config.backdropBlur,
            }"
            :style="previewStyle"
          >
            <span v-if="config.showGrip" class="hc-preview-grip">
              <GripVertical :size="12" />
            </span>
            <span v-if="config.showStatusDot" class="hc-preview-dot"></span>
            <div v-if="hasVisibleStats" class="hc-preview-stats">
              <span v-if="config.stats.codec" class="hc-preview-codec">HEVC</span>
              <span v-if="config.stats.resolution">1920×1080</span>
              <span v-if="config.stats.fps"><strong>60</strong> fps</span>
              <span v-if="config.stats.bitrate">
                <strong>14.2</strong><span v-if="config.showBitrateTarget" class="hc-preview-target">/20</span> Mbps
              </span>
              <span v-if="config.stats.rtt"><strong>8.4</strong> ms</span>
              <span v-if="config.stats.decode">dec <strong>2.1</strong> ms</span>
              <span v-if="config.stats.loss">loss <strong>0.0</strong>%</span>
            </div>
            <span v-if="hasVisibleStats" class="hc-preview-sep"></span>
            <template v-for="btnId in previewButtons" :key="btnId">
              <span
                class="hc-preview-btn"
                :class="{
                  'hc-preview-btn-text': isTextButton(btnId),
                  'hc-preview-btn-danger': btnId === 'disconnect',
                }"
              >
                <template v-if="btnId === 'scaleMode'">1:1</template>
                <template v-else-if="btnId === 'touchMode'">👆</template>
                <template v-else-if="btnId === 'vkeys'">⌘</template>
                <component v-else :is="BUTTON_ICONS[btnId]" :size="13" />
              </span>
            </template>
            <span class="hc-preview-btn"><SlidersHorizontal :size="13" /></span>
            <span class="hc-preview-btn"><ChevronUp :size="13" /></span>
          </div>
        </div>
      </div>

      <!-- Quick Presets -->
      <div class="hc-section">
        <div class="hc-section-head">
          <span class="hc-section-title">{{ $t('play.hud_presets') }}</span>
        </div>
        <div class="hc-chips">
          <button
            v-for="preset in HUD_PRESETS"
            :key="preset.id"
            type="button"
            class="hc-chip"
            @click="onApplyPreset(preset.id)"
          >
            {{ $t(preset.i18nKey) }}
          </button>
        </div>
      </div>

      <!-- Display Mode & Position (in-stream) -->
      <div v-if="streaming" class="hc-section">
        <div class="hc-section-head">
          <span class="hc-section-title">{{ $t('play.hud_state_and_pos') }}</span>
          <button
            v-if="hasCustomPos"
            type="button"
            class="hc-link-btn"
            @click="emit('reset-position')"
          >
            {{ $t('play.hud_reset_position') }}
          </button>
        </div>
        <div class="hc-chips">
          <button
            type="button"
            class="hc-chip"
            :class="{ active: hudState === 'expanded' }"
            @click="emit('set-hud-state', 'expanded')"
          >
            {{ $t('play.hud_state_expanded') }}
          </button>
          <button
            type="button"
            class="hc-chip"
            :class="{ active: hudState === 'compact' }"
            @click="emit('set-hud-state', 'compact')"
          >
            {{ $t('play.hud_state_compact') }}
          </button>
          <button
            type="button"
            class="hc-chip"
            :class="{ active: hudState === 'icon' }"
            @click="emit('set-hud-state', 'icon')"
          >
            {{ $t('play.hud_icon') }}
          </button>
        </div>
      </div>

      <!-- Appearance: Size & Opacity -->
      <div class="hc-section">
        <div class="hc-section-head">
          <span class="hc-section-title">{{ $t('play.hud_appearance') }}</span>
        </div>

        <div class="hc-slider-block">
          <div class="hc-row">
            <span>{{ $t('play.hud_size') }}: <strong>{{ Math.round(config.scale * 100) }}%</strong></span>
            <div class="hc-mini-group">
              <button
                v-for="presetScale in SCALE_SHORTCUTS"
                :key="presetScale"
                type="button"
                class="hc-mini-chip"
                :class="{ active: Math.abs(config.scale - presetScale) < 0.01 }"
                @click="config.scale = presetScale"
              >
                {{ Math.round(presetScale * 100) }}%
              </button>
            </div>
          </div>
          <input
            type="range"
            class="form-range"
            :min="HUD_SCALE_MIN"
            :max="HUD_SCALE_MAX"
            :step="HUD_SCALE_STEP"
            v-model.number="config.scale"
          />
        </div>

        <div class="hc-slider-block">
          <div class="hc-row">
            <span>{{ $t('play.hud_opacity') }}: <strong>{{ Math.round(config.opacity * 100) }}%</strong></span>
            <div class="hc-mini-group">
              <button
                v-for="presetOpacity in OPACITY_SHORTCUTS"
                :key="presetOpacity"
                type="button"
                class="hc-mini-chip"
                :class="{ active: Math.abs(config.opacity - presetOpacity) < 0.01 }"
                @click="config.opacity = presetOpacity"
              >
                {{ Math.round(presetOpacity * 100) }}%
              </button>
            </div>
          </div>
          <input
            type="range"
            class="form-range"
            :min="HUD_OPACITY_MIN"
            :max="HUD_OPACITY_MAX"
            :step="HUD_OPACITY_STEP"
            v-model.number="config.opacity"
          />
        </div>

        <div class="hc-chips mt-2">
          <button
            type="button"
            class="hc-chip"
            :class="{ active: config.hoverOpaque }"
            @click="config.hoverOpaque = !config.hoverOpaque"
          >
            {{ $t('play.hud_hover_opaque') }}
          </button>
          <button
            type="button"
            class="hc-chip"
            :class="{ active: config.backdropBlur }"
            @click="config.backdropBlur = !config.backdropBlur"
          >
            {{ $t('play.hud_backdrop_blur') }}
          </button>
          <button
            type="button"
            class="hc-chip"
            :class="{ active: config.showGrip }"
            @click="config.showGrip = !config.showGrip"
          >
            {{ $t('play.hud_show_grip') }}
          </button>
          <button
            type="button"
            class="hc-chip"
            :class="{ active: config.showStatusDot }"
            @click="config.showStatusDot = !config.showStatusDot"
          >
            {{ $t('play.hud_show_status_dot') }}
          </button>
          <button
            type="button"
            class="hc-chip"
            :class="{ active: config.showBitrateTarget }"
            :disabled="!config.stats.bitrate"
            @click="config.showBitrateTarget = !config.showBitrateTarget"
          >
            {{ $t('play.hud_show_bitrate_target') }}
          </button>
        </div>
      </div>

      <!-- Visible Stats Info -->
      <div class="hc-section">
        <div class="hc-section-head">
          <span class="hc-section-title">{{ $t('play.hud_info_items') }}</span>
          <div class="hc-head-links">
            <button type="button" class="hc-link-btn" @click="setAllStats(true)">
              {{ $t('play.hud_select_all') }}
            </button>
            <button type="button" class="hc-link-btn" @click="setAllStats(false)">
              {{ $t('play.hud_hide_all') }}
            </button>
          </div>
        </div>
        <div class="hc-chips">
          <button
            v-for="item in HUD_STAT_ITEMS"
            :key="item.id"
            type="button"
            class="hc-chip"
            :class="{ active: config.stats[item.id] }"
            @click="config.stats[item.id] = !config.stats[item.id]"
          >
            {{ $t(item.i18nKey) }}
          </button>
        </div>
      </div>

      <!-- Visible & Ordered Buttons -->
      <div class="hc-section hc-section-last">
        <div class="hc-section-head">
          <span class="hc-section-title">{{ $t('play.hud_button_items') }}</span>
          <div class="hc-head-links">
            <button type="button" class="hc-link-btn" @click="setAllButtons(true)">
              {{ $t('play.hud_select_all') }}
            </button>
            <button type="button" class="hc-link-btn" @click="setAllButtons(false)">
              {{ $t('play.hud_hide_all') }}
            </button>
          </div>
        </div>
        <div class="hc-btn-list">
          <div
            v-for="(btnId, index) in config.buttonOrder"
            :key="btnId"
            class="hc-btn-item"
            :class="{ enabled: config.visibleButtons[btnId] }"
          >
            <button
              type="button"
              class="hc-btn-toggle"
              @click="config.visibleButtons[btnId] = !config.visibleButtons[btnId]"
            >
              <span class="hc-btn-check" :class="{ checked: config.visibleButtons[btnId] }">
                <Check v-if="config.visibleButtons[btnId]" :size="11" />
              </span>
              <span class="hc-btn-icon">
                <template v-if="btnId === 'scaleMode'">1:1</template>
                <template v-else-if="btnId === 'touchMode'">👆</template>
                <template v-else-if="btnId === 'vkeys'">⌘</template>
                <component v-else :is="BUTTON_ICONS[btnId]" :size="13" />
              </span>
              <span class="hc-btn-name">{{ $t(BUTTON_MAP[btnId]?.i18nKey || btnId) }}</span>
            </button>
            <div class="hc-btn-order">
              <button
                type="button"
                class="hc-order-btn"
                :disabled="index === 0"
                @click="moveButton(btnId, -1)"
                :title="$t('play.hud_move_up')"
              >
                <ArrowUp :size="12" />
              </button>
              <button
                type="button"
                class="hc-order-btn"
                :disabled="index === config.buttonOrder.length - 1"
                @click="moveButton(btnId, 1)"
                :title="$t('play.hud_move_down')"
              >
                <ArrowDown :size="12" />
              </button>
            </div>
          </div>
        </div>
        <div class="hc-hint">{{ $t('play.hud_fixed_buttons_hint') }}</div>
      </div>
    </div>
  </div>
</template>

<script setup>
import { computed, ref } from 'vue';
import {
  Activity,
  ArrowDown,
  ArrowUp,
  Check,
  ChevronUp,
  ClipboardCopy,
  FolderUp,
  GripVertical,
  Keyboard,
  LayoutGrid,
  Maximize2,
  MousePointer2,
  Pencil,
  PhoneOff,
  RefreshCw,
  RotateCcw,
  SlidersHorizontal,
  Sparkles,
  Volume2,
  X,
} from 'lucide-vue-next';
import {
  HUD_BUTTON_ITEMS,
  HUD_OPACITY_MAX,
  HUD_OPACITY_MIN,
  HUD_OPACITY_STEP,
  HUD_PRESETS,
  HUD_SCALE_MAX,
  HUD_SCALE_MIN,
  HUD_SCALE_STEP,
  HUD_STAT_ITEMS,
  applyHudPreset,
  hasAnyVisibleStat,
  moveHudButton,
} from './hud_config.js';

const props = defineProps({
  open: {
    type: Boolean,
    default: false,
  },
  streaming: {
    type: Boolean,
    default: false,
  },
  config: {
    type: Object,
    required: true,
  },
  hudState: {
    type: String,
    default: 'expanded',
  },
  hasCustomPos: {
    type: Boolean,
    default: false,
  },
});

const emit = defineEmits(['close', 'set-hud-state', 'reset-position', 'reset-defaults']);

const rootRef = ref(null);

const SCALE_SHORTCUTS = [0.85, 1.0, 1.15];
const OPACITY_SHORTCUTS = [0.45, 0.75, 0.95];

const BUTTON_MAP = Object.fromEntries(HUD_BUTTON_ITEMS.map((item) => [item.id, item]));

const BUTTON_ICONS = {
  fullscreen: Maximize2,
  pointerLock: MousePointer2,
  clipboard: ClipboardCopy,
  fileTransfer: FolderUp,
  renderer: Sparkles,
  muteAudio: Volume2,
  softKeyboard: Keyboard,
  customButtons: LayoutGrid,
  customButtonsEdit: Pencil,
  perfOverlay: Activity,
  idr: RefreshCw,
  disconnect: PhoneOff,
};

const hasVisibleStats = computed(() => hasAnyVisibleStat(props.config));

const previewButtons = computed(() =>
  props.config.buttonOrder.filter((id) => props.config.visibleButtons[id])
);

const previewStyle = computed(() => ({
  '--hud-scale': String(props.config.scale),
  '--hud-opacity': String(props.config.opacity),
}));

function isTextButton(id) {
  return id === 'scaleMode' || id === 'touchMode' || id === 'vkeys';
}

function onApplyPreset(presetId) {
  applyHudPreset(props.config, presetId);
}

function setAllStats(val) {
  for (const item of HUD_STAT_ITEMS) {
    props.config.stats[item.id] = val;
  }
}

function setAllButtons(val) {
  for (const item of HUD_BUTTON_ITEMS) {
    props.config.visibleButtons[item.id] = val;
  }
}

function moveButton(id, delta) {
  moveHudButton(props.config, id, delta);
}

function resetAll() {
  emit('reset-defaults');
}

function onMouseDown(e) {
  e.stopPropagation();
}

function containsNode(node) {
  return Boolean(rootRef.value && node instanceof Node && rootRef.value.contains(node));
}

defineExpose({
  containsNode,
});
</script>

<style scoped>
.hc-drawer {
  position: fixed;
  top: 56px;
  right: 12px;
  bottom: 12px;
  width: min(370px, calc(100vw - 24px));
  z-index: 1068;
  display: flex;
  flex-direction: column;
  border-radius: 14px;
  background: rgba(15, 23, 42, 0.94);
  backdrop-filter: blur(14px);
  -webkit-backdrop-filter: blur(14px);
  border: 1px solid rgba(255, 255, 255, 0.16);
  color: #f8fafc;
  box-shadow: 0 14px 40px rgba(0, 0, 0, 0.58);
  cursor: default !important;
  overflow: hidden;
}

.hc-drawer-pre {
  top: 72px;
}

.hc-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
  padding: 10px 12px;
  border-bottom: 1px solid rgba(255, 255, 255, 0.12);
  flex-shrink: 0;
}

.hc-title-group {
  display: inline-flex;
  align-items: center;
  gap: 8px;
  font-size: 13px;
  font-weight: 600;
}

.hc-header-actions {
  display: inline-flex;
  align-items: center;
  gap: 6px;
}

.hc-icon-btn {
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
  transition: background-color 140ms ease;
}

.hc-icon-btn:hover {
  background: rgba(255, 255, 255, 0.2);
}

.hc-body {
  padding: 10px 12px 14px;
  overflow-y: auto;
  display: flex;
  flex-direction: column;
  gap: 12px;
  font-size: 12px;
}

.hc-preview-stage {
  border-radius: 10px;
  padding: 8px 10px 12px;
  background: radial-gradient(circle at 20% 20%, rgba(56, 189, 248, 0.26), transparent 55%),
    radial-gradient(circle at 80% 80%, rgba(99, 102, 241, 0.24), transparent 55%),
    #0b1120;
  border: 1px solid rgba(255, 255, 255, 0.12);
}

.hc-preview-caption {
  font-size: 10px;
  color: #94a3b8;
  margin-bottom: 8px;
}

.hc-preview-scroll {
  overflow-x: auto;
  padding: 4px 2px;
  text-align: center;
}

.hc-preview-pill {
  display: inline-flex;
  align-items: center;
  gap: calc(5px * var(--hud-scale, 1));
  padding: calc(4px * var(--hud-scale, 1)) calc(8px * var(--hud-scale, 1));
  border-radius: 999px;
  background: rgba(15, 23, 42, 0.78);
  backdrop-filter: blur(10px);
  -webkit-backdrop-filter: blur(10px);
  border: 1px solid rgba(255, 255, 255, 0.16);
  color: #f8fafc;
  font-size: calc(11px * var(--hud-scale, 1));
  opacity: var(--hud-opacity, 0.95);
  white-space: nowrap;
  transition: opacity 150ms ease;
}

.hc-preview-pill.hc-preview-hover-opaque:hover {
  opacity: 1;
}

.hc-preview-pill.hc-preview-no-blur {
  backdrop-filter: none;
  -webkit-backdrop-filter: none;
  background: rgba(15, 23, 42, 0.92);
}

.hc-preview-grip {
  display: inline-flex;
  color: rgba(203, 213, 225, 0.6);
}

.hc-preview-dot {
  width: calc(7px * var(--hud-scale, 1));
  height: calc(7px * var(--hud-scale, 1));
  border-radius: 50%;
  background: #22c55e;
  flex-shrink: 0;
}

.hc-preview-stats {
  display: inline-flex;
  align-items: center;
  gap: calc(7px * var(--hud-scale, 1));
  font-variant-numeric: tabular-nums;
}

.hc-preview-codec {
  padding: 1px 5px;
  border-radius: 999px;
  background: rgba(59, 130, 246, 0.28);
  border: 1px solid rgba(96, 165, 250, 0.45);
  color: #dbeafe;
  font-size: calc(9px * var(--hud-scale, 1));
  font-weight: 700;
}

.hc-preview-target {
  color: rgba(248, 250, 252, 0.5);
}

.hc-preview-sep {
  width: 1px;
  height: calc(14px * var(--hud-scale, 1));
  background: rgba(255, 255, 255, 0.18);
  margin: 0 1px;
}

.hc-preview-btn {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  width: calc(24px * var(--hud-scale, 1));
  height: calc(24px * var(--hud-scale, 1));
  border-radius: 999px;
  background: rgba(255, 255, 255, 0.08);
  color: #f8fafc;
  flex-shrink: 0;
}

.hc-preview-btn :deep(svg) {
  width: calc(13px * var(--hud-scale, 1));
  height: calc(13px * var(--hud-scale, 1));
}

.hc-preview-btn-text {
  width: auto;
  padding: 0 calc(6px * var(--hud-scale, 1));
  font-size: calc(10px * var(--hud-scale, 1));
  font-weight: 700;
}

.hc-preview-btn-danger {
  background: rgba(220, 38, 38, 0.85);
}

.hc-section {
  padding-bottom: 10px;
  border-bottom: 1px solid rgba(255, 255, 255, 0.08);
}

.hc-section-last {
  border-bottom: none;
  padding-bottom: 0;
}

.hc-section-head {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
  margin-bottom: 8px;
}

.hc-section-title {
  font-size: 11px;
  font-weight: 600;
  color: #94a3b8;
  text-transform: uppercase;
  letter-spacing: 0.03em;
}

.hc-head-links {
  display: inline-flex;
  align-items: center;
  gap: 10px;
}

.hc-link-btn {
  border: none;
  background: transparent;
  padding: 0;
  color: #60a5fa;
  font-size: 11px;
  cursor: pointer !important;
}

.hc-link-btn:hover {
  color: #93c5fd;
  text-decoration: underline;
}

.hc-slider-block {
  margin-bottom: 8px;
}

.hc-row {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
  margin-bottom: 4px;
}

.hc-mini-group {
  display: inline-flex;
  align-items: center;
  gap: 4px;
}

.hc-mini-chip {
  padding: 2px 6px;
  border-radius: 6px;
  border: 1px solid rgba(255, 255, 255, 0.14);
  background: rgba(255, 255, 255, 0.06);
  color: #cbd5e1;
  font-size: 10px;
  cursor: pointer !important;
  transition: background-color 140ms ease, border-color 140ms ease;
}

.hc-mini-chip:hover {
  background: rgba(255, 255, 255, 0.15);
}

.hc-mini-chip.active {
  background: rgba(59, 130, 246, 0.85);
  border-color: rgba(147, 197, 253, 0.7);
  color: #fff;
}

.hc-chips {
  display: flex;
  flex-wrap: wrap;
  gap: 6px;
}

.hc-chip {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  padding: 4px 9px;
  border-radius: 8px;
  border: 1px solid rgba(255, 255, 255, 0.16);
  background: rgba(255, 255, 255, 0.08);
  color: #f1f5f9;
  font-size: 11px;
  cursor: pointer !important;
  transition: background-color 140ms ease, border-color 140ms ease, opacity 140ms ease;
}

.hc-chip:hover:not(:disabled) {
  background: rgba(255, 255, 255, 0.18);
}

.hc-chip.active {
  background: rgba(59, 130, 246, 0.85);
  border-color: rgba(147, 197, 253, 0.7);
  color: #ffffff;
}

.hc-chip:disabled {
  opacity: 0.4;
  cursor: not-allowed !important;
}

.hc-btn-list {
  display: flex;
  flex-direction: column;
  gap: 5px;
}

.hc-btn-item {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 6px;
  padding: 5px 7px;
  border-radius: 8px;
  background: rgba(255, 255, 255, 0.04);
  border: 1px solid rgba(255, 255, 255, 0.08);
  transition: background-color 140ms ease, border-color 140ms ease;
}

.hc-btn-item.enabled {
  background: rgba(30, 58, 138, 0.22);
  border-color: rgba(96, 165, 250, 0.3);
}

.hc-btn-toggle {
  flex: 1;
  min-width: 0;
  display: inline-flex;
  align-items: center;
  gap: 8px;
  border: none;
  background: transparent;
  color: inherit;
  padding: 0;
  text-align: left;
  cursor: pointer !important;
}

.hc-btn-check {
  width: 16px;
  height: 16px;
  border-radius: 4px;
  border: 1px solid rgba(255, 255, 255, 0.28);
  background: rgba(15, 23, 42, 0.5);
  display: inline-flex;
  align-items: center;
  justify-content: center;
  flex-shrink: 0;
  color: #fff;
}

.hc-btn-check.checked {
  background: #3b82f6;
  border-color: #60a5fa;
}

.hc-btn-icon {
  width: 22px;
  height: 22px;
  border-radius: 999px;
  background: rgba(255, 255, 255, 0.08);
  display: inline-flex;
  align-items: center;
  justify-content: center;
  font-size: 10px;
  font-weight: 700;
  flex-shrink: 0;
  color: #e2e8f0;
}

.hc-btn-name {
  font-size: 12px;
  color: #e2e8f0;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.hc-btn-item:not(.enabled) .hc-btn-name,
.hc-btn-item:not(.enabled) .hc-btn-icon {
  opacity: 0.55;
}

.hc-btn-order {
  display: inline-flex;
  align-items: center;
  gap: 2px;
  flex-shrink: 0;
}

.hc-order-btn {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  width: 22px;
  height: 22px;
  border-radius: 6px;
  border: 1px solid rgba(255, 255, 255, 0.12);
  background: rgba(255, 255, 255, 0.06);
  color: #cbd5e1;
  cursor: pointer !important;
}

.hc-order-btn:hover:not(:disabled) {
  background: rgba(255, 255, 255, 0.18);
  color: #fff;
}

.hc-order-btn:disabled {
  opacity: 0.28;
  cursor: default !important;
}

.hc-hint {
  margin-top: 8px;
  font-size: 10px;
  color: #94a3b8;
  line-height: 1.45;
}
</style>
