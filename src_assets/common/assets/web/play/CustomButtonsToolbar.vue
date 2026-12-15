<template>
  <!-- Edit Mode Top Floating Toolbar -->
  <div
    :ref="setEditBarEl"
    class="cb-edit-bar"
    :class="{ 'cb-panel-dragging': draggingPanelKey === 'editBar' }"
    :style="editBarStyle"
    @pointerdown.stop="emit('panel-pointerdown', 'editBar', $event)"
    @click.stop
  >
    <div class="cb-edit-group cb-desktop-only">
      <span
        class="cb-drag-handle"
        :title="$t('play.custom_drag_panel_hint')"
        @dblclick.stop="emit('reset-panel-position', 'editBar')"
      >
        <GripVertical :size="13" />
      </span>
      <span class="cb-edit-badge" @dblclick.stop="emit('reset-panel-position', 'editBar')">{{ $t('play.custom_edit_mode') }}</span>
      <select
        class="cb-select cb-profile-select"
        :value="activeProfileId"
        @change="emit('select-profile', $event.target.value)"
        :title="$t('play.custom_profile')"
      >
        <option v-for="p in profiles" :key="p.id" :value="p.id">
          {{ p.name }}
        </option>
      </select>

      <button
        type="button"
        class="cb-tbtn"
        :class="{ active: profileManagerOpen }"
        @click="emit('toggle-profile-manager')"
        :title="$t('play.custom_manage_profiles')"
      >
        <FolderCog :size="14" />
        <span class="cb-tbtn-text">{{ $t('play.custom_profiles_btn') }}</span>
      </button>
    </div>

    <span class="cb-bar-sep cb-desktop-only"></span>

    <!-- Active Layout Orientation Pill + Quick Orientation Layout Actions -->
    <div class="cb-edit-group">
      <button
        type="button"
        class="cb-tbtn cb-orient-pill"
        :class="{ active: isOrientationPreview }"
        @click="emit('toggle-edit-orientation')"
        :title="t('play.custom_orient_switch_hint', { orient: activeOrientationLabel }, '切换编辑方向（当前：{orient}）')"
      >
        <Smartphone v-if="activeOrientation === 'portrait'" :size="14" />
        <Monitor v-else :size="14" />
        <span>{{ activeOrientationLabel }}</span>
        <span v-if="isOrientationPreview" class="cb-orient-preview-dot" :title="t('play.custom_orient_preview', null, '预览')"></span>
      </button>

      <button
        type="button"
        class="cb-tbtn cb-desktop-only"
        :disabled="!hasButtons"
        @click="emit('auto-arrange-orientation')"
        :title="t('play.custom_orient_auto_arrange_hint', { orient: activeOrientationLabel }, '为{orient}自动防重叠排布按键')"
      >
        <LayoutGrid :size="14" />
        <span class="cb-tbtn-text">{{ t('play.custom_orient_auto_arrange', null, '自动整理') }}</span>
      </button>

      <button
        type="button"
        class="cb-tbtn cb-desktop-only"
        :disabled="!hasButtons"
        @click="emit('copy-other-orientation')"
        :title="t('play.custom_orient_copy_from', { orient: otherOrientationLabel }, '复制{orient}布局')"
      >
        <ArrowLeftRight :size="14" />
        <span class="cb-tbtn-text">{{ t('play.custom_orient_copy_from', { orient: otherOrientationLabel }, '复制{orient}布局') }}</span>
      </button>
    </div>

    <span class="cb-bar-sep cb-desktop-only"></span>

    <div class="cb-edit-group">
      <button
        type="button"
        class="cb-tbtn cb-tbtn-accent"
        :class="{ active: paletteOpen }"
        @click="onPrimaryToggle('toggle-palette')"
        :title="$t('play.custom_add_btn')"
      >
        <Plus :size="14" />
        <span class="cb-tbtn-text">{{ $t('play.custom_add_btn') }}</span>
      </button>

      <button
        type="button"
        class="cb-tbtn"
        :disabled="!canUndo"
        @click="emit('undo')"
        :title="$t('play.custom_undo')"
      >
        <Undo2 :size="14" />
        <span class="cb-tbtn-text">{{ $t('play.custom_undo_short') }}</span>
      </button>

      <button
        type="button"
        class="cb-tbtn cb-desktop-only"
        :disabled="!canRedo"
        @click="emit('redo')"
        :title="$t('play.custom_redo')"
      >
        <Redo2 :size="14" />
      </button>

      <button
        type="button"
        class="cb-tbtn cb-desktop-only"
        :class="{ active: multiSelectMode }"
        @click="emit('toggle-multi-select')"
        :title="$t('play.custom_multi_select')"
      >
        <CheckSquare :size="14" />
      </button>

      <button
        type="button"
        class="cb-tbtn cb-desktop-only"
        :class="{ active: snapToGrid }"
        @click="emit('toggle-snap-grid')"
        :title="$t('play.custom_snap_grid')"
      >
        <Grid3x3 :size="14" />
      </button>

      <button
        type="button"
        class="cb-tbtn cb-desktop-only"
        :class="{ active: allButtonsLocked }"
        @click="emit('toggle-lock-all')"
        :title="allButtonsLocked ? $t('play.custom_unlock_all') : $t('play.custom_lock_all')"
      >
        <Lock v-if="allButtonsLocked" :size="14" />
        <Unlock v-else :size="14" />
      </button>

      <button
        type="button"
        class="cb-tbtn cb-desktop-only"
        :class="{ active: transferModalOpen }"
        @click="emit('open-transfer', 'export')"
        :title="$t('play.custom_import_export')"
      >
        <ArrowDownUp :size="14" />
        <span class="cb-tbtn-text">{{ $t('play.custom_import_export_short') }}</span>
      </button>

      <!-- Mobile More Popover Trigger -->
      <button
        type="button"
        class="cb-tbtn cb-mobile-only"
        :class="{ active: moreMenuOpen }"
        @click="moreMenuOpen = !moreMenuOpen"
        :title="t('play.custom_more_tools', null, '更多')"
      >
        <MoreHorizontal :size="15" />
      </button>
    </div>

    <span class="cb-bar-sep cb-desktop-only"></span>

    <div class="cb-edit-group">
      <label class="cb-opacity-wrap cb-desktop-only" :title="$t('play.custom_global_opacity')">
        <span class="cb-opacity-label">{{ Math.round(globalOpacity * 100) }}%</span>
        <input
          type="range"
          class="cb-range cb-range-sm"
          min="0.25"
          max="1"
          step="0.05"
          :value="globalOpacity"
          @pointerdown="emit('prepare-control-undo', $event)"
          @focus="emit('prepare-control-undo', $event)"
          @input="onOpacityInput"
          @change="emit('clear-control-undo')"
          @blur="emit('clear-control-undo')"
        />
      </label>

      <button
        type="button"
        class="cb-tbtn cb-tbtn-cancel"
        @click="onCloseAndEmit('cancel-editing')"
        :title="$t('play.custom_cancel_edit_hint')"
      >
        <X :size="14" />
        <span class="cb-action-label">{{ $t('play.custom_cancel_edit') }}</span>
      </button>

      <button type="button" class="cb-tbtn cb-tbtn-done" @click="onCloseAndEmit('finish-editing')">
        <Check :size="14" />
        <span class="cb-action-label">{{ $t('play.custom_save_edit') }}</span>
      </button>
    </div>

    <!-- Mobile Secondary Controls Popover (Profile, Orientation Tools, Lock, Snap, Transfer, Opacity) -->
    <div
      v-if="moreMenuOpen"
      class="cb-more-popover cb-mobile-only"
      @pointerdown.stop
      @click.stop
    >
      <div class="cb-more-row">
        <select
          class="cb-select cb-more-select"
          :value="activeProfileId"
          @change="emit('select-profile', $event.target.value)"
          :title="$t('play.custom_profile')"
        >
          <option v-for="p in profiles" :key="p.id" :value="p.id">
            {{ p.name }}
          </option>
        </select>
        <button
          type="button"
          class="cb-tbtn"
          :class="{ active: profileManagerOpen }"
          @click="onMoreAction('toggle-profile-manager')"
          :title="$t('play.custom_manage_profiles')"
        >
          <FolderCog :size="14" />
          <span>{{ $t('play.custom_profiles_btn') }}</span>
        </button>
      </div>

      <div class="cb-more-row">
        <button
          type="button"
          class="cb-tbtn cb-more-grow"
          :disabled="!hasButtons"
          @click="onMoreAction('auto-arrange-orientation')"
          :title="t('play.custom_orient_auto_arrange_hint', { orient: activeOrientationLabel }, '为{orient}自动防重叠排布按键')"
        >
          <LayoutGrid :size="14" />
          <span>{{ t('play.custom_orient_auto_arrange', null, '自动整理') }}</span>
        </button>
        <button
          type="button"
          class="cb-tbtn cb-more-grow"
          :disabled="!hasButtons"
          @click="onMoreAction('copy-other-orientation')"
          :title="t('play.custom_orient_copy_from', { orient: otherOrientationLabel }, '复制{orient}布局')"
        >
          <ArrowLeftRight :size="14" />
          <span>{{ t('play.custom_orient_copy_from', { orient: otherOrientationLabel }, '复制{orient}布局') }}</span>
        </button>
      </div>

      <div class="cb-more-grid">
        <button
          type="button"
          class="cb-tbtn"
          :disabled="!canRedo"
          @click="emit('redo')"
          :title="$t('play.custom_redo')"
        >
          <Redo2 :size="14" />
        </button>
        <button
          type="button"
          class="cb-tbtn"
          :class="{ active: multiSelectMode }"
          @click="emit('toggle-multi-select')"
          :title="$t('play.custom_multi_select')"
        >
          <CheckSquare :size="14" />
        </button>
        <button
          type="button"
          class="cb-tbtn"
          :class="{ active: snapToGrid }"
          @click="emit('toggle-snap-grid')"
          :title="$t('play.custom_snap_grid')"
        >
          <Grid3x3 :size="14" />
        </button>
        <button
          type="button"
          class="cb-tbtn"
          :class="{ active: allButtonsLocked }"
          @click="emit('toggle-lock-all')"
          :title="allButtonsLocked ? $t('play.custom_unlock_all') : $t('play.custom_lock_all')"
        >
          <Lock v-if="allButtonsLocked" :size="14" />
          <Unlock v-else :size="14" />
        </button>
        <button
          type="button"
          class="cb-tbtn"
          :class="{ active: transferModalOpen }"
          @click="onMoreTransfer"
          :title="$t('play.custom_import_export')"
        >
          <ArrowDownUp :size="14" />
        </button>
      </div>

      <label class="cb-more-opacity" :title="$t('play.custom_global_opacity')">
        <span class="cb-ins-label">{{ $t('play.custom_global_opacity') }}</span>
        <input
          type="range"
          class="cb-range cb-more-range"
          min="0.25"
          max="1"
          step="0.05"
          :value="globalOpacity"
          @pointerdown="emit('prepare-control-undo', $event)"
          @focus="emit('prepare-control-undo', $event)"
          @input="onOpacityInput"
          @change="emit('clear-control-undo')"
          @blur="emit('clear-control-undo')"
        />
        <span class="cb-opacity-label">{{ Math.round(globalOpacity * 100) }}%</span>
      </label>
    </div>
  </div>

  <!-- Empty-selection Edit Hint -->
  <div v-if="selectedCount === 0 && !paletteOpen" class="cb-edit-hint" @pointerdown.stop>
    {{ $t('play.custom_edit_hint') }}
  </div>

  <!-- Single-Button Compact Floating Quick Action Bar (VoidLink-style non-blocking bar) -->
  <div
    v-if="singleSelectedButton && !inspectorOpen"
    :ref="(el) => onPanelEl && onPanelEl('quickBar', el)"
    class="cb-quick-bar"
    :class="{ 'cb-panel-dragging': draggingPanelKey === 'quickBar' }"
    :style="quickBarStyle"
    @pointerdown.stop="emit('panel-pointerdown', 'quickBar', $event)"
    @click.stop
  >
    <span
      class="cb-drag-handle"
      :title="$t('play.custom_drag_panel_hint')"
      @dblclick.stop="emit('reset-panel-position', 'quickBar')"
    >
      <GripVertical :size="13" />
    </span>
    <span class="cb-qbar-name" @dblclick.stop="emit('reset-panel-position', 'quickBar')">{{ singleSelectedButton.label }}</span>
    <span class="cb-bar-sep"></span>

    <button
      v-if="supportsTriggerMode(singleSelectedButton.type)"
      type="button"
      class="cb-tbtn"
      :class="{ active: singleSelectedButton.trigger === 'toggle' || singleSelectedButton.trigger === 'autotap' || singleSelectedButton.trigger === 'switcher' }"
      @click="emit('cycle-trigger-mode', singleSelectedButton)"
      :title="$t('play.custom_trigger_mode')"
    >
      <span>{{ triggerModeLabel(singleSelectedButton.trigger) }}</span>
    </button>

    <button
      type="button"
      class="cb-tbtn"
      :class="{ active: singleSelectedButton.locked }"
      @click="emit('toggle-selected-lock')"
      :title="singleSelectedButton.locked ? $t('play.custom_unlock_btn') : $t('play.custom_lock_btn')"
    >
      <Lock v-if="singleSelectedButton.locked" :size="13" />
      <Unlock v-else :size="13" />
      <span class="cb-tbtn-text">{{ singleSelectedButton.locked ? $t('play.custom_fixed_lock') : $t('play.custom_free_move') }}</span>
    </button>

    <button type="button" class="cb-tbtn cb-tbtn-accent" @click="emit('open-inspector')">
      <SlidersHorizontal :size="13" />
      <span>{{ $t('play.custom_btn_settings') }}</span>
    </button>

    <button type="button" class="cb-tbtn" @click="emit('duplicate-selected')" :title="$t('play.custom_duplicate_btn')">
      <Copy :size="13" />
    </button>

    <button
      type="button"
      class="cb-tbtn cb-tbtn-danger"
      @click="emit('delete-selected')"
      :title="$t('play.custom_delete_btn')"
    >
      <Trash2 :size="13" />
    </button>
  </div>

  <!-- Multi-Select Batch Alignment & Action Bar -->
  <div
    v-if="selectedCount >= 2"
    :ref="(el) => onPanelEl && onPanelEl('batchBar', el)"
    class="cb-quick-bar cb-batch-bar"
    :class="{ 'cb-panel-dragging': draggingPanelKey === 'batchBar' }"
    :style="batchBarStyle"
    @pointerdown.stop="emit('panel-pointerdown', 'batchBar', $event)"
    @click.stop
  >
    <span
      class="cb-drag-handle"
      :title="$t('play.custom_drag_panel_hint')"
      @dblclick.stop="emit('reset-panel-position', 'batchBar')"
    >
      <GripVertical :size="13" />
    </span>
    <span class="cb-qbar-name" @dblclick.stop="emit('reset-panel-position', 'batchBar')">{{ $t('play.custom_selected_count', { count: selectedCount }) }}</span>
    <span class="cb-bar-sep"></span>

    <button type="button" class="cb-tbtn" @click="emit('align-selected', 'left')" :title="$t('play.custom_align_left')">
      <AlignStartVertical :size="13" />
    </button>
    <button type="button" class="cb-tbtn" @click="emit('align-selected', 'centerX')" :title="$t('play.custom_align_cx')">
      <AlignCenterVertical :size="13" />
    </button>
    <button type="button" class="cb-tbtn" @click="emit('align-selected', 'right')" :title="$t('play.custom_align_right')">
      <AlignEndVertical :size="13" />
    </button>
    <button type="button" class="cb-tbtn" @click="emit('align-selected', 'top')" :title="$t('play.custom_align_top')">
      <AlignStartHorizontal :size="13" />
    </button>
    <button type="button" class="cb-tbtn" @click="emit('align-selected', 'centerY')" :title="$t('play.custom_align_cy')">
      <AlignCenterHorizontal :size="13" />
    </button>
    <button type="button" class="cb-tbtn" @click="emit('align-selected', 'bottom')" :title="$t('play.custom_align_bottom')">
      <AlignEndHorizontal :size="13" />
    </button>

    <template v-if="selectedCount >= 3">
      <span class="cb-bar-sep"></span>
      <button type="button" class="cb-tbtn" @click="emit('distribute-selected', 'x')" :title="$t('play.custom_dist_h')">↔</button>
      <button type="button" class="cb-tbtn" @click="emit('distribute-selected', 'y')" :title="$t('play.custom_dist_v')">↕</button>
    </template>

    <span class="cb-bar-sep"></span>
    <button type="button" class="cb-tbtn" @click="emit('match-size-selected')" :title="$t('play.custom_match_size')">
      <Maximize :size="13" />
    </button>
    <button type="button" class="cb-tbtn" @click="emit('set-batch-lock', true)" :title="$t('play.custom_lock_btn')">
      <Lock :size="13" />
    </button>
    <button type="button" class="cb-tbtn" @click="emit('set-batch-lock', false)" :title="$t('play.custom_unlock_btn')">
      <Unlock :size="13" />
    </button>
    <button type="button" class="cb-tbtn" @click="emit('duplicate-selected')" :title="$t('play.custom_duplicate_btn')">
      <Copy :size="13" />
    </button>
    <button type="button" class="cb-tbtn cb-tbtn-danger" @click="emit('delete-selected')" :title="$t('play.custom_delete_btn')">
      <Trash2 :size="13" />
    </button>
    <button type="button" class="cb-tbtn" @click="emit('clear-selection')">
      <X :size="13" />
    </button>
  </div>
</template>

<script setup>
import { computed, getCurrentInstance, onBeforeUnmount, onMounted, ref, watch } from 'vue';
import {
  AlignCenterHorizontal,
  AlignCenterVertical,
  AlignEndHorizontal,
  AlignEndVertical,
  AlignStartHorizontal,
  AlignStartVertical,
  ArrowDownUp,
  ArrowLeftRight,
  Check,
  CheckSquare,
  Copy,
  FolderCog,
  Grid3x3,
  GripVertical,
  LayoutGrid,
  Lock,
  Maximize,
  Monitor,
  MoreHorizontal,
  Plus,
  Redo2,
  SlidersHorizontal,
  Smartphone,
  Trash2,
  Undo2,
  Unlock,
  X,
} from 'lucide-vue-next';
import { supportsTriggerMode } from './custom_buttons_layout.js';

const props = defineProps({
  profiles: { type: Array, required: true },
  activeProfileId: { type: String, default: '' },
  profileManagerOpen: { type: Boolean, default: false },
  paletteOpen: { type: Boolean, default: false },
  transferModalOpen: { type: Boolean, default: false },
  inspectorOpen: { type: Boolean, default: false },
  multiSelectMode: { type: Boolean, default: false },
  snapToGrid: { type: Boolean, default: true },
  allButtonsLocked: { type: Boolean, default: false },
  globalOpacity: { type: Number, default: 0.85 },
  canUndo: { type: Boolean, default: false },
  canRedo: { type: Boolean, default: false },
  selectedCount: { type: Number, default: 0 },
  singleSelectedButton: { type: Object, default: null },
  draggingPanelKey: { type: String, default: null },
  activeOrientation: { type: String, default: 'landscape' },
  isOrientationPreview: { type: Boolean, default: false },
  hasButtons: { type: Boolean, default: true },
  editBarStyle: { type: Object, default: () => ({}) },
  quickBarStyle: { type: Object, default: () => ({}) },
  batchBarStyle: { type: Object, default: () => ({}) },
  onPanelEl: { type: Function, default: null },
});

const emit = defineEmits([
  'panel-pointerdown',
  'reset-panel-position',
  'select-profile',
  'toggle-profile-manager',
  'toggle-palette',
  'toggle-edit-orientation',
  'auto-arrange-orientation',
  'copy-other-orientation',
  'undo',
  'redo',
  'toggle-multi-select',
  'toggle-snap-grid',
  'toggle-lock-all',
  'open-transfer',
  'update:globalOpacity',
  'prepare-control-undo',
  'commit-control-undo',
  'clear-control-undo',
  'cancel-editing',
  'finish-editing',
  'cycle-trigger-mode',
  'toggle-selected-lock',
  'open-inspector',
  'duplicate-selected',
  'delete-selected',
  'align-selected',
  'distribute-selected',
  'match-size-selected',
  'set-batch-lock',
  'clear-selection',
]);

const instance = getCurrentInstance();
const moreMenuOpen = ref(false);
const editBarEl = ref(null);

function setEditBarEl(el) {
  editBarEl.value = el;
  if (props.onPanelEl) props.onPanelEl('editBar', el);
}

function t(key, params, fallback = '') {
  const fn = instance?.proxy?.$t;
  const translated = typeof fn === 'function' ? fn(key, params) : key;
  if (translated && translated !== key) return translated;
  if (!fallback) return translated || key;
  if (!params) return fallback;
  return fallback.replace(/\{(\w+)\}/g, (_, k) => (params[k] !== undefined ? String(params[k]) : `{${k}}`));
}

const activeOrientationLabel = computed(() =>
  props.activeOrientation === 'portrait'
    ? t('play.custom_orient_portrait', null, '竖屏')
    : t('play.custom_orient_landscape', null, '横屏')
);

const otherOrientationLabel = computed(() =>
  props.activeOrientation === 'portrait'
    ? t('play.custom_orient_landscape', null, '横屏')
    : t('play.custom_orient_portrait', null, '竖屏')
);

function onPrimaryToggle(eventName) {
  moreMenuOpen.value = false;
  emit(eventName);
}

function onMoreAction(eventName) {
  moreMenuOpen.value = false;
  emit(eventName);
}

function onMoreTransfer() {
  moreMenuOpen.value = false;
  emit('open-transfer', 'export');
}

function onCloseAndEmit(eventName) {
  moreMenuOpen.value = false;
  emit(eventName);
}

watch(
  () => [props.profileManagerOpen, props.paletteOpen, props.transferModalOpen, props.inspectorOpen],
  ([pm, pal, tm, ins]) => {
    if (pm || pal || tm || ins) {
      moreMenuOpen.value = false;
    }
  }
);

function onWindowPointerDown(e) {
  if (!moreMenuOpen.value) return;
  if (editBarEl.value && e.target instanceof Node && editBarEl.value.contains(e.target)) {
    return;
  }
  moreMenuOpen.value = false;
}

function onWindowKeyDown(e) {
  if (moreMenuOpen.value && e.code === 'Escape') {
    moreMenuOpen.value = false;
  }
}

onMounted(() => {
  window.addEventListener('pointerdown', onWindowPointerDown, { capture: true });
  window.addEventListener('keydown', onWindowKeyDown, { capture: true });
});

onBeforeUnmount(() => {
  window.removeEventListener('pointerdown', onWindowPointerDown, { capture: true });
  window.removeEventListener('keydown', onWindowKeyDown, { capture: true });
});

function triggerModeLabel(trigger) {
  if (trigger === 'hold') return t('play.custom_trigger_hold');
  if (trigger === 'toggle') return t('play.custom_trigger_toggle');
  if (trigger === 'autotap') return t('play.custom_trigger_autotap');
  if (trigger === 'switcher') return t('play.custom_trigger_switcher');
  return t('play.custom_trigger_tap');
}

function onOpacityInput(e) {
  emit('commit-control-undo', e);
  emit('update:globalOpacity', Number(e.target.value));
}
</script>

<style scoped>
/* Edit Mode Top Floating Toolbar */
.cb-edit-bar {
  position: fixed;
  top: max(52px, calc(env(safe-area-inset-top, 0px) + 48px));
  left: 50%;
  transform: translate3d(-50%, 0, 0);
  z-index: var(--play-z-floating);
  pointer-events: auto;
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  justify-content: center;
  gap: 5px;
  padding: 5px 9px;
  max-width: calc(100vw - 16px);
  border-radius: var(--play-radius-panel);
  background: var(--play-surface-bar);
  border: 1px solid var(--play-border-accent);
  backdrop-filter: var(--play-blur-panel);
  -webkit-backdrop-filter: var(--play-blur-panel);
  box-shadow: var(--play-shadow-panel);
  color: var(--play-text);
  font-size: 12px;
  touch-action: none;
  cursor: grab !important;
  transition: opacity 140ms ease, border-color 140ms ease;
}

.cb-edit-group {
  display: inline-flex;
  align-items: center;
  gap: 4px;
}

.cb-edit-badge {
  font-size: 10px;
  font-weight: 700;
  letter-spacing: 0.03em;
  padding: 2px 6px;
  border-radius: 6px;
  background: var(--play-accent-soft);
  color: var(--play-accent-text);
  white-space: nowrap;
}

.cb-opacity-wrap {
  display: inline-flex;
  align-items: center;
  gap: 4px;
  margin: 0;
}

.cb-opacity-label {
  font-size: 10px;
  color: #cbd5e1;
  min-width: 28px;
  text-align: right;
}

.cb-profile-select {
  max-width: 124px;
}

.cb-orient-pill {
  white-space: nowrap;
}

.cb-orient-preview-dot {
  width: 6px;
  height: 6px;
  border-radius: 50%;
  background: #38bdf8;
  box-shadow: 0 0 6px rgba(56, 189, 248, 0.8);
}

.cb-mobile-only {
  display: none;
}

.cb-more-popover {
  position: absolute;
  top: calc(100% + 6px);
  left: 50%;
  transform: translate3d(-50%, 0, 0);
  width: min(320px, calc(100vw - 20px));
  padding: 10px;
  border-radius: var(--play-radius-panel);
  background: var(--play-surface-bar);
  border: 1px solid var(--play-border-accent);
  backdrop-filter: var(--play-blur-panel);
  -webkit-backdrop-filter: var(--play-blur-panel);
  box-shadow: var(--play-shadow-panel);
  display: flex;
  flex-direction: column;
  gap: 8px;
  cursor: default !important;
  z-index: calc(var(--play-z-floating) + 2);
}

.cb-more-row {
  display: flex;
  align-items: center;
  gap: 6px;
}

.cb-more-select {
  flex: 1;
  min-width: 0;
}

.cb-more-grow {
  flex: 1;
  min-width: 0;
}

.cb-more-grid {
  display: grid;
  grid-template-columns: repeat(5, minmax(0, 1fr));
  gap: 6px;
}

.cb-more-opacity {
  display: flex;
  align-items: center;
  gap: 8px;
  margin: 0;
}

.cb-more-range {
  flex: 1;
  width: auto;
}

/* Bottom Edit Hint & Floating Quick Action / Batch Bars */
.cb-edit-hint {
  position: fixed;
  bottom: max(14px, env(safe-area-inset-bottom));
  left: 50%;
  transform: translate3d(-50%, 0, 0);
  z-index: var(--play-z-drawer);
  cursor: default !important;
  padding: 5px 12px;
  border-radius: var(--play-radius-pill);
  background: var(--play-surface-bar);
  backdrop-filter: var(--play-blur-bar);
  -webkit-backdrop-filter: var(--play-blur-bar);
  border: 1px solid var(--play-border);
  color: var(--play-text-secondary);
  font-size: 11px;
  white-space: nowrap;
  max-width: calc(100vw - 24px);
  overflow: hidden;
  text-overflow: ellipsis;
}

.cb-quick-bar {
  position: fixed;
  bottom: max(14px, env(safe-area-inset-bottom));
  left: 50%;
  transform: translate3d(-50%, 0, 0);
  z-index: var(--play-z-floating);
  pointer-events: auto;
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  justify-content: center;
  gap: 5px;
  padding: 6px 10px;
  max-width: calc(100vw - 16px);
  border-radius: var(--play-radius-panel);
  background: var(--play-surface-bar);
  border: 1px solid var(--play-border-accent);
  backdrop-filter: var(--play-blur-panel);
  -webkit-backdrop-filter: var(--play-blur-panel);
  box-shadow: var(--play-shadow-panel);
  color: var(--play-text);
  touch-action: none;
  cursor: grab !important;
  transition: opacity 140ms ease, border-color 140ms ease;
}

.cb-qbar-name {
  font-size: 12px;
  font-weight: 700;
  color: var(--play-accent-text);
  padding: 0 4px;
  max-width: 110px;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

@media (max-width: 768px) {
  .cb-edit-bar {
    top: max(58px, calc(env(safe-area-inset-top, 0px) + 56px));
    padding: 5px 8px;
    gap: 5px;
    flex-wrap: nowrap;
  }

  .cb-desktop-only {
    display: none !important;
  }

  .cb-mobile-only {
    display: inline-flex;
  }

  .cb-more-popover.cb-mobile-only {
    display: flex;
  }

  .cb-action-label {
    display: none;
  }

  .cb-quick-bar {
    bottom: max(12px, calc(env(safe-area-inset-bottom, 0px) + 8px));
    padding: 6px 8px;
    gap: 6px;
  }
}

@media (max-width: 768px) and (min-width: 440px) {
  .cb-action-label {
    display: inline;
  }
}
</style>
