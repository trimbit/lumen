<template>
  <PlayDrawer
    ref="drawerRef"
    :open="open"
    :streaming="streaming"
    size="md"
    :title="$t('play.hud_customize_title')"
    @close="emit('close')"
  >
    <template #icon>
      <SlidersHorizontal :size="15" />
    </template>
    <template #header-actions>
      <button
        type="button"
        class="play-ui-icon-btn"
        @click="resetAll"
        :title="$t('play.reset_defaults')"
      >
        <RotateCcw :size="14" />
      </button>
    </template>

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
              <template v-else-if="btnId === 'vkeys'">⌘</template>
              <component v-else :is="BUTTON_ICONS[btnId]" :size="13" />
            </span>
          </template>
          <span class="hc-preview-btn"><SlidersHorizontal :size="13" /></span>
          <span class="hc-preview-btn"><ChevronUp :size="13" /></span>
        </div>
      </div>
    </div>

    <!-- Quick Presets (includes Mobile preset) -->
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
          :class="{ active: activePresetId === preset.id }"
          @click="onApplyPreset(preset.id)"
        >
          {{ $t(preset.i18nKey) }}
        </button>
      </div>
    </div>

    <!-- Display Mode, Position, Edge-Dock & Auto-Hide -->
    <div class="hc-section">
      <div class="hc-section-head">
        <span class="hc-section-title">{{ $t('play.hud_state_and_pos') }}</span>
        <button
          v-if="streaming && hasCustomPos"
          type="button"
          class="hc-link-btn"
          @click="emit('reset-position')"
        >
          {{ $t('play.hud_reset_position') }}
        </button>
      </div>
      <div v-if="streaming" class="hc-chips mb-2">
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

      <div class="hc-row">
        <span>{{ $t('play.hud_auto_hide') }}</span>
        <div class="hc-mini-group">
          <button
            v-for="sec in HUD_AUTO_HIDE_OPTIONS"
            :key="sec"
            type="button"
            class="hc-mini-chip"
            :class="{ active: (config.autoHideSec || 0) === sec }"
            @click="config.autoHideSec = sec"
          >
            {{ sec === 0 ? $t('play.off') : `${sec}s` }}
          </button>
        </div>
      </div>

      <div class="hc-chips mt-2">
        <button
          type="button"
          class="hc-chip"
          :class="{ active: config.edgeDockIcon !== false }"
          @click="config.edgeDockIcon = config.edgeDockIcon === false"
        >
          {{ $t('play.hud_edge_dock') }}
        </button>
        <button
          type="button"
          class="hc-chip"
          :class="{ active: Boolean(config.edgeAutoHide) }"
          :title="$t('play.hud_edge_auto_hide_hint')"
          @click="config.edgeAutoHide = !config.edgeAutoHide"
        >
          {{ $t('play.hud_edge_auto_hide') }}
        </button>
      </div>
      <div v-if="config.edgeAutoHide" class="hc-hint mt-1">
        {{ $t('play.hud_edge_auto_hide_hint') }}
      </div>
    </div>

    <!-- Appearance: Theme, Panel Glass, Size & Opacity -->
    <div class="hc-section">
      <div class="hc-section-head">
        <span class="hc-section-title">{{ $t('play.hud_appearance') }}</span>
      </div>

      <div class="hc-slider-block">
        <div class="hc-row">
          <span>{{ $t('play.theme_accent') }}</span>
          <span class="hc-accent-code">{{ activeAccentHex.toUpperCase() }}</span>
        </div>
        <div class="hc-swatches">
          <button
            v-for="theme in PLAY_ACCENT_THEMES"
            :key="theme.id"
            type="button"
            class="hc-swatch"
            :class="{ active: config.accentTheme === theme.id }"
            :style="{ '--swatch-color': theme.hex }"
            :title="$t(theme.i18nKey)"
            @click="selectAccentTheme(theme.id)"
          >
            <Check v-if="config.accentTheme === theme.id" :size="12" />
          </button>
          <label
            class="hc-swatch hc-swatch-custom"
            :class="{ active: config.accentTheme === 'custom' }"
            :style="{ '--swatch-color': config.customAccent }"
            :title="$t('play.theme_accent_custom')"
          >
            <input
              type="color"
              class="hc-color-input"
              :value="config.customAccent"
              @input="onCustomAccentInput"
            />
            <span class="hc-swatch-plus">+</span>
          </label>
        </div>
      </div>

      <div class="hc-slider-block">
        <div class="hc-row">
          <span>{{ $t('play.panel_opacity') }}: <strong>{{ Math.round(config.panelOpacity * 100) }}%</strong></span>
          <div class="hc-mini-group">
            <button
              v-for="presetAlpha in PANEL_OPACITY_SHORTCUTS"
              :key="presetAlpha"
              type="button"
              class="hc-mini-chip"
              :class="{ active: Math.abs(config.panelOpacity - presetAlpha) < 0.01 }"
              @click="config.panelOpacity = presetAlpha"
            >
              {{ Math.round(presetAlpha * 100) }}%
            </button>
          </div>
        </div>
        <input
          type="range"
          class="form-range"
          :min="PANEL_OPACITY_MIN"
          :max="PANEL_OPACITY_MAX"
          :step="PANEL_OPACITY_STEP"
          v-model.number="config.panelOpacity"
        />
      </div>

      <div class="hc-slider-block">
        <div class="hc-row">
          <span>{{ $t('play.panel_blur') }}: <strong>{{ config.backdropBlur ? `${config.panelBlur}px` : '0px' }}</strong></span>
          <div class="hc-mini-group">
            <button
              v-for="presetBlur in PANEL_BLUR_SHORTCUTS"
              :key="presetBlur"
              type="button"
              class="hc-mini-chip"
              :class="{ active: (config.backdropBlur ? config.panelBlur : 0) === presetBlur }"
              @click="setPanelBlur(presetBlur)"
            >
              {{ presetBlur === 0 ? $t('play.off') : `${presetBlur}` }}
            </button>
          </div>
        </div>
        <input
          type="range"
          class="form-range"
          :min="PANEL_BLUR_MIN"
          :max="PANEL_BLUR_MAX"
          :step="PANEL_BLUR_STEP"
          :value="config.backdropBlur ? config.panelBlur : 0"
          @input="setPanelBlur(Number($event.target.value))"
        />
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
          @click="toggleBackdropBlur"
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

    <!-- Visible & Pointer Drag-to-Reorder Buttons -->
    <div class="hc-section hc-section-last">
      <div class="hc-section-head">
        <span class="hc-section-title">
          {{ $t('play.hud_button_items') }}
          <span class="hc-count-badge">{{ enabledButtonCount }}/{{ config.buttonOrder.length }}</span>
        </span>
        <div class="hc-head-links">
          <button type="button" class="hc-link-btn" @click="setAllButtons(true)">
            {{ $t('play.hud_select_all') }}
          </button>
          <button type="button" class="hc-link-btn" @click="setAllButtons(false)">
            {{ $t('play.hud_hide_all') }}
          </button>
        </div>
      </div>
      <div ref="btnListRef" class="hc-btn-list">
        <div
          v-for="(btnId, index) in config.buttonOrder"
          :key="btnId"
          :data-btn-id="btnId"
          class="hc-btn-item"
          :class="{
            enabled: config.visibleButtons[btnId],
            dragging: draggingBtnId === btnId,
          }"
        >
          <span
            class="hc-drag-handle"
            :title="$t('play.hud_drag_reorder_hint')"
            @pointerdown.stop.prevent="onBtnDragStart($event, btnId)"
          >
            <GripVertical :size="13" />
          </span>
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
  </PlayDrawer>
</template>

<script setup>
import { computed, onBeforeUnmount, ref } from 'vue';
import PlayDrawer from './PlayDrawer.vue';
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
  Smartphone,
  Sparkles,
  Volume2,
} from 'lucide-vue-next';
import {
  HUD_AUTO_HIDE_OPTIONS,
  HUD_BUTTON_ITEMS,
  HUD_OPACITY_MAX,
  HUD_OPACITY_MIN,
  HUD_OPACITY_STEP,
  HUD_PRESETS,
  HUD_SCALE_MAX,
  HUD_SCALE_MIN,
  HUD_SCALE_STEP,
  HUD_STAT_ITEMS,
  PANEL_BLUR_MAX,
  PANEL_BLUR_MIN,
  PANEL_BLUR_STEP,
  PANEL_OPACITY_MAX,
  PANEL_OPACITY_MIN,
  PANEL_OPACITY_STEP,
  PLAY_ACCENT_THEMES,
  applyHudPreset,
  hasAnyVisibleStat,
  moveHudButton,
  moveHudButtonToIndex,
  resolveAccentHex,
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

const drawerRef = ref(null);
const btnListRef = ref(null);
const draggingBtnId = ref(null);
let btnDragPointerId = null;

const SCALE_SHORTCUTS = [0.85, 1.0, 1.15];
const OPACITY_SHORTCUTS = [0.45, 0.75, 0.95];
const PANEL_OPACITY_SHORTCUTS = [0.4, 0.65, 0.82, 0.95];
const PANEL_BLUR_SHORTCUTS = [0, 8, 16, 24];

const activeAccentHex = computed(() => resolveAccentHex(props.config));

function selectAccentTheme(id) {
  props.config.accentTheme = id;
}

function onCustomAccentInput(e) {
  const val = String(e.target?.value || '').trim();
  if (/^#[0-9a-fA-F]{6}$/.test(val)) {
    props.config.customAccent = val.toLowerCase();
    props.config.accentTheme = 'custom';
  }
}

function setPanelBlur(px) {
  const next = Math.max(PANEL_BLUR_MIN, Math.min(PANEL_BLUR_MAX, Math.round(px)));
  props.config.panelBlur = next;
  props.config.backdropBlur = next > 0;
}

function toggleBackdropBlur() {
  const next = !props.config.backdropBlur;
  props.config.backdropBlur = next;
  if (next && (!Number.isFinite(props.config.panelBlur) || props.config.panelBlur <= 0)) {
    props.config.panelBlur = 16;
  }
}

const BUTTON_MAP = Object.fromEntries(HUD_BUTTON_ITEMS.map((item) => [item.id, item]));

const BUTTON_ICONS = {
  fullscreen: Maximize2,
  pointerLock: MousePointer2,
  clipboard: ClipboardCopy,
  fileTransfer: FolderUp,
  renderer: Sparkles,
  muteAudio: Volume2,
  touchMode: Smartphone,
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

const enabledButtonCount = computed(() =>
  props.config.buttonOrder.filter((id) => Boolean(props.config.visibleButtons[id])).length
);

const previewStyle = computed(() => ({
  '--hud-scale': String(props.config.scale),
  '--hud-opacity': String(props.config.opacity),
}));

const PRESET_SNAPSHOTS = HUD_PRESETS.map((preset) => ({
  id: preset.id,
  config: preset.build(),
}));

const activePresetId = computed(() => {
  const cur = props.config;
  if (!cur) return '';
  for (const snap of PRESET_SNAPSHOTS) {
    const p = snap.config;
    if (
      Math.abs(Number(cur.scale) - Number(p.scale)) >= 0.005 ||
      Math.abs(Number(cur.opacity) - Number(p.opacity)) >= 0.005 ||
      Boolean(cur.hoverOpaque) !== Boolean(p.hoverOpaque) ||
      Boolean(cur.showGrip) !== Boolean(p.showGrip) ||
      Boolean(cur.showStatusDot) !== Boolean(p.showStatusDot) ||
      Boolean(cur.showBitrateTarget) !== Boolean(p.showBitrateTarget)
    ) {
      continue;
    }
    const statsMatch = HUD_STAT_ITEMS.every(
      (item) => Boolean(cur.stats?.[item.id]) === Boolean(p.stats?.[item.id])
    );
    if (!statsMatch) continue;
    const buttonsMatch = HUD_BUTTON_ITEMS.every(
      (item) => Boolean(cur.visibleButtons?.[item.id]) === Boolean(p.visibleButtons?.[item.id])
    );
    if (buttonsMatch) {
      return snap.id;
    }
  }
  return '';
});

function isTextButton(id) {
  return id === 'scaleMode' || id === 'vkeys';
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

/* ---------- Pointer Drag-to-Reorder ---------- */

function detachBtnDragListeners() {
  window.removeEventListener('pointermove', onBtnDragMove);
  window.removeEventListener('pointerup', onBtnDragEnd);
  window.removeEventListener('pointercancel', onBtnDragEnd);
}

function onBtnDragStart(e, btnId) {
  if (e.pointerType === 'mouse' && e.button !== 0) return;
  draggingBtnId.value = btnId;
  btnDragPointerId = e.pointerId;
  window.addEventListener('pointermove', onBtnDragMove);
  window.addEventListener('pointerup', onBtnDragEnd);
  window.addEventListener('pointercancel', onBtnDragEnd);
}

function onBtnDragMove(e) {
  if (!draggingBtnId.value || e.pointerId !== btnDragPointerId || !btnListRef.value) return;
  const rows = Array.from(btnListRef.value.querySelectorAll('[data-btn-id]'));
  if (rows.length <= 1) return;

  let targetIdx = rows.length - 1;
  for (let i = 0; i < rows.length; i += 1) {
    const rect = rows[i].getBoundingClientRect();
    if (e.clientY < rect.top + rect.height / 2) {
      targetIdx = i;
      break;
    }
  }
  moveHudButtonToIndex(props.config, draggingBtnId.value, targetIdx);

  // Gently auto-scroll drawer body when dragging near top/bottom edge
  const scrollContainer = btnListRef.value.closest('.play-shell-drawer-body');
  if (scrollContainer) {
    const scRect = scrollContainer.getBoundingClientRect();
    if (e.clientY < scRect.top + 36) {
      scrollContainer.scrollTop -= 8;
    } else if (e.clientY > scRect.bottom - 36) {
      scrollContainer.scrollTop += 8;
    }
  }
}

function onBtnDragEnd(e) {
  if (btnDragPointerId !== null && e.pointerId !== btnDragPointerId) return;
  draggingBtnId.value = null;
  btnDragPointerId = null;
  detachBtnDragListeners();
}

function resetAll() {
  emit('reset-defaults');
}

function containsNode(node) {
  return Boolean(drawerRef.value?.containsNode(node));
}

onBeforeUnmount(() => {
  detachBtnDragListeners();
  draggingBtnId.value = null;
  btnDragPointerId = null;
});

defineExpose({
  containsNode,
});
</script>

<style scoped>
.hc-preview-stage {
  border-radius: 10px;
  padding: 8px 10px 12px;
  background: radial-gradient(circle at 20% 20%, var(--play-accent-soft), transparent 55%),
    radial-gradient(circle at 80% 80%, rgba(255, 255, 255, 0.08), transparent 55%),
    #0c0c10;
  border: 1px solid var(--play-border);
}

.hc-preview-caption {
  font-size: 10px;
  color: var(--play-text-muted);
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
  border-radius: var(--play-radius-pill);
  background: var(--play-surface-bar);
  backdrop-filter: var(--play-blur-bar);
  -webkit-backdrop-filter: var(--play-blur-bar);
  border: 1px solid var(--play-border-strong);
  color: var(--play-text);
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
  background: var(--play-surface-bar-solid);
}

.hc-preview-grip {
  display: inline-flex;
  color: var(--play-text-muted);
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
  border-radius: var(--play-radius-pill);
  background: var(--play-accent-soft);
  border: 1px solid var(--play-accent-border);
  color: var(--play-accent-text);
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
  border-bottom: 1px solid var(--play-border-subtle);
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
  display: inline-flex;
  align-items: center;
  gap: 6px;
  font-size: 11px;
  font-weight: 600;
  color: var(--play-text-muted);
  text-transform: uppercase;
  letter-spacing: 0.03em;
}

.hc-count-badge {
  padding: 1px 6px;
  border-radius: 999px;
  background: var(--play-surface-control);
  color: var(--play-text-secondary);
  font-size: 10px;
  font-variant-numeric: tabular-nums;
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
  color: var(--play-accent-text);
  font-size: 11px;
  cursor: pointer !important;
}

@media (hover: hover) {
  .hc-link-btn:hover {
    color: var(--play-text);
    text-decoration: underline;
  }
}

.hc-accent-code {
  font-size: 10px;
  font-family: ui-monospace, SFMono-Regular, Menlo, Consolas, monospace;
  color: var(--play-text-muted);
}

.hc-swatches {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 8px;
  margin-top: 6px;
}

.hc-swatch {
  position: relative;
  display: inline-flex;
  align-items: center;
  justify-content: center;
  width: 24px;
  height: 24px;
  padding: 0;
  border-radius: var(--play-radius-pill);
  border: 2px solid rgba(255, 255, 255, 0.22);
  background: var(--swatch-color);
  color: var(--play-accent-fg);
  cursor: pointer !important;
  transition: transform 140ms ease, box-shadow 140ms ease, border-color 140ms ease;
}

@media (hover: hover) {
  .hc-swatch:hover {
    transform: scale(1.1);
  }
}

.hc-swatch.active {
  border-color: #ffffff;
  box-shadow: 0 0 0 2px var(--play-accent-glow);
  transform: scale(1.06);
}

.hc-swatch-custom {
  overflow: hidden;
  background: conic-gradient(from 0deg, #f43f5e, #f59e0b, #10b981, #06b6d4, #7c5cff, #f43f5e);
  color: #ffffff;
}

.hc-swatch-custom.active {
  background: var(--swatch-color);
  color: var(--play-accent-fg);
}

.hc-swatch-plus {
  font-size: 13px;
  font-weight: 700;
  line-height: 1;
  text-shadow: 0 1px 3px rgba(0, 0, 0, 0.65);
  pointer-events: none;
}

.hc-color-input {
  position: absolute;
  inset: 0;
  width: 100%;
  height: 100%;
  opacity: 0;
  cursor: pointer !important;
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
  border-radius: var(--play-radius-sm);
  border: 1px solid var(--play-border);
  background: var(--play-surface-control);
  color: var(--play-text-secondary);
  font-size: 10px;
  cursor: pointer !important;
  transition: background-color 140ms ease, border-color 140ms ease;
}

@media (hover: hover) {
  .hc-mini-chip:hover:not(.active) {
    background: var(--play-surface-control-hover);
  }
}

.hc-mini-chip.active {
  background: var(--play-accent-bg);
  border-color: var(--play-accent-border);
  color: var(--play-accent-fg);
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
  border-radius: var(--play-radius-control);
  border: 1px solid var(--play-border-strong);
  background: var(--play-surface-control);
  color: var(--play-text);
  font-size: 11px;
  cursor: pointer !important;
  transition: background-color 140ms ease, border-color 140ms ease, opacity 140ms ease;
}

@media (hover: hover) {
  .hc-chip:hover:not(.active):not(:disabled) {
    background: var(--play-surface-control-hover);
  }
}

.hc-chip.active {
  background: var(--play-accent-bg);
  border-color: var(--play-accent-border);
  color: var(--play-accent-fg);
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
  border-radius: var(--play-radius-control);
  background: var(--play-surface-subtle);
  border: 1px solid var(--play-border-subtle);
  transition: background-color 140ms ease, border-color 140ms ease, box-shadow 140ms ease;
}

.hc-btn-item.enabled {
  background: var(--play-accent-subtle);
  border-color: var(--play-border-accent);
}

.hc-btn-item.dragging {
  background: var(--play-accent-soft);
  border-color: var(--play-border-accent-strong);
  box-shadow: 0 6px 18px rgba(0, 0, 0, 0.35);
  z-index: 2;
}

.hc-drag-handle {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  width: 20px;
  height: 24px;
  color: var(--play-text-muted);
  cursor: grab !important;
  touch-action: none;
  flex-shrink: 0;
  border-radius: 4px;
}

.hc-drag-handle:active {
  cursor: grabbing !important;
  color: var(--play-text);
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
  background: rgba(0, 0, 0, 0.35);
  display: inline-flex;
  align-items: center;
  justify-content: center;
  flex-shrink: 0;
  color: var(--play-accent-fg);
}

.hc-btn-check.checked {
  background: var(--play-accent);
  border-color: var(--play-accent-border);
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

@media (hover: hover) {
  .hc-order-btn:hover:not(:disabled) {
    background: rgba(255, 255, 255, 0.18);
    color: #fff;
  }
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

@media (pointer: coarse) {
  .hc-chip {
    min-height: 32px;
    padding: 5px 10px;
    font-size: 12px;
  }

  .hc-mini-chip {
    min-height: 26px;
    padding: 3px 8px;
    font-size: 11px;
  }

  .hc-swatch {
    width: 28px;
    height: 28px;
  }

  .hc-drag-handle {
    width: 28px;
    height: 30px;
  }

  .hc-order-btn {
    width: 28px;
    height: 28px;
  }
}
</style>
