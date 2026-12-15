<template>
  <div
    v-if="visible || Boolean(activeSwitcher)"
    ref="rootRef"
    class="cb-layer"
    @mousedown="onLayerMouseDown"
    @contextmenu.prevent
  >
    <template v-if="visible">
    <!-- Edit Mode Backdrop Grid (isolated below HUD & floating panels so .cb-layer needs no stacking context) -->
    <div
      v-if="editing"
      class="cb-edit-backdrop"
      @pointerdown.stop="onBackdropPointerDown"
    ></div>

    <!-- Alignment Guide Lines (VoidLink-style snapping feedback during drag) -->
    <div
      v-if="editing && guideX !== null"
      class="cb-guide cb-guide-v"
      :style="{ left: `${guideX}%` }"
    ></div>
    <div
      v-if="editing && guideY !== null"
      class="cb-guide cb-guide-h"
      :style="{ top: `${guideY}%` }"
    ></div>

    <!-- Custom On-Screen Buttons (hidden in runtime mode when collapsed) -->
    <template v-if="editing || !state.collapsed">
      <button
        v-for="btn in activeButtons"
        :key="btn.id"
        type="button"
        class="cb-btn"
        :class="[
          `cb-shape-${btn.shape}`,
          `cb-tone-${btn.tone}`,
          {
            'cb-btn-pressed': !editing && pressedIds.has(btn.id),
            'cb-btn-toggled': !editing && isButtonActiveVisual(btn),
            'cb-btn-autotap': !editing && autoTapTimers.has(btn.id),
            'cb-btn-runtime-movable': !editing && !btn.locked,
            'cb-btn-editing': editing,
            'cb-btn-selected': editing && selectedIds.has(btn.id),
            'cb-btn-locked': btn.locked,
            'cb-btn-dragging': (editing && dragState?.activeIds?.has(btn.id)) || (!editing && runtimeDraggingIds.has(btn.id)),
            'cb-btn-right-holding': rightHoldingBtnId === btn.id,
          },
        ]"
        :style="buttonStyle(btn)"
        @contextmenu.prevent.stop
        @mousemove.stop
        @pointerdown.stop="onButtonPointerDown(btn, $event)"
        @pointermove.stop="onButtonPointerMove(btn, $event)"
        @pointerup.stop="onButtonPointerUp(btn, $event)"
        @pointercancel.stop="onButtonPointerUp(btn, $event)"
        @lostpointercapture="onButtonLostCapture(btn, $event)"
        @click.stop="onButtonClick(btn, $event)"
        @dblclick.stop="onButtonDblClick(btn)"
      >
        <span class="cb-btn-label">{{ btn.label }}</span>

        <!-- Runtime mode trigger indicator dots -->
        <span
          v-if="!editing && (btn.trigger === 'toggle' || btn.trigger === 'autotap' || btn.trigger === 'switcher')"
          class="cb-dot-toggle"
          :class="{
            active: toggledIds.has(btn.id) || autoTapTimers.has(btn.id) || activeSwitcher?.id === btn.id,
            autotap: btn.trigger === 'autotap',
          }"
        ></span>

        <!-- Edit mode badges: fixed (pinned during stream) vs free-move (draggable during stream) -->
        <span v-if="editing && btn.locked" class="cb-badge-lock" :title="$t('play.custom_locked')">
          <Lock :size="9" />
        </span>
        <span v-else-if="editing && !btn.locked" class="cb-badge-move" :title="$t('play.custom_free_move')">
          <Move :size="9" />
        </span>

        <!-- Corner resize handle for single selected button in Edit Mode -->
        <span
          v-if="editing && singleSelectedButton?.id === btn.id"
          class="cb-resize-handle"
          :title="$t('play.custom_resize_hint')"
          @pointerdown.prevent.stop="onResizePointerDown(btn, $event)"
          @pointermove.stop="onResizePointerMove($event)"
          @pointerup.prevent.stop="onResizePointerUp($event)"
          @pointercancel.prevent.stop="onResizePointerUp($event)"
        ></span>
      </button>
    </template>

    <!-- VoidLink-style Draggable Floating Collapse/Edit Ball (Runtime Mode) -->
    <button
      v-if="!editing && (state.showFloatingBall || state.collapsed)"
      type="button"
      class="cb-fab"
      :class="{ 'cb-fab-collapsed': state.collapsed }"
      :style="fabStyle"
      :title="$t('play.custom_fab_hint')"
      @pointerdown.prevent.stop="onFabPointerDown($event)"
      @pointermove.stop="onFabPointerMove($event)"
      @pointerup.prevent.stop="onFabPointerUp($event)"
      @pointercancel.prevent.stop="onFabPointerCancel($event)"
    >
      <Layers v-if="state.collapsed" :size="14" />
      <EyeOff v-else :size="13" />
      <span v-if="state.collapsed" class="cb-fab-count">{{ activeButtons.length }}</span>
    </button>

    <!-- Edit Mode Toolbars: Top Bar, Empty Hint, Single-Button Quick Bar, Multi-Select Batch Bar -->
    <CustomButtonsToolbar
      v-if="editing"
      :profiles="state.profiles"
      :active-profile-id="state.activeProfileId"
      :profile-manager-open="profileManagerOpen"
      :palette-open="paletteOpen"
      :transfer-modal-open="transferModal.open"
      :inspector-open="inspectorOpen"
      :multi-select-mode="multiSelectMode"
      :snap-to-grid="state.snapToGrid"
      :all-buttons-locked="allButtonsLocked"
      :global-opacity="state.globalOpacity"
      :can-undo="undoStack.length > 0"
      :can-redo="redoStack.length > 0"
      :selected-count="selectedIds.size"
      :single-selected-button="singleSelectedButton"
      :dragging-panel-key="draggingPanelKey"
      :active-orientation="activeOrientation"
      :is-orientation-preview="isOrientationPreview"
      :has-buttons="activeButtons.length > 0"
      :edit-bar-style="panelStyle('editBar')"
      :quick-bar-style="panelStyle('quickBar')"
      :batch-bar-style="panelStyle('batchBar')"
      :on-panel-el="registerPanelEl"
      @panel-pointerdown="onPanelPointerDown"
      @reset-panel-position="resetPanelPosition"
      @select-profile="selectProfile"
      @toggle-profile-manager="toggleProfileManager"
      @toggle-palette="togglePalette"
      @toggle-edit-orientation="toggleEditOrientation"
      @auto-arrange-orientation="autoArrangeActiveOrientation"
      @copy-other-orientation="copyFromOtherOrientation"
      @undo="undo"
      @redo="redo"
      @toggle-multi-select="toggleMultiSelectMode"
      @toggle-snap-grid="toggleSnapToGrid"
      @toggle-lock-all="toggleLockAll"
      @open-transfer="(mode) => openTransferModal(mode)"
      @update:global-opacity="(v) => (state.globalOpacity = v)"
      @prepare-control-undo="prepareControlUndo"
      @commit-control-undo="commitControlUndoIfPending"
      @clear-control-undo="clearPendingControlUndo"
      @cancel-editing="cancelEditing"
      @finish-editing="finishEditing"
      @cycle-trigger-mode="cycleTriggerMode"
      @toggle-selected-lock="toggleSelectedLock"
      @open-inspector="openInspector"
      @duplicate-selected="duplicateSelectedButtons"
      @delete-selected="deleteSelectedButtons"
      @align-selected="alignSelected"
      @distribute-selected="distributeSelected"
      @match-size-selected="matchSizeSelected"
      @set-batch-lock="setBatchLock"
      @clear-selection="clearSelection"
    />

    <!-- Movable & Translucent Profile Manager Panel -->
    <CustomButtonsProfilePanel
      :open="editing && profileManagerOpen"
      :profiles="state.profiles"
      :active-profile-id="state.activeProfileId"
      :show-floating-ball="state.showFloatingBall"
      :dragging="draggingPanelKey === 'profileManager'"
      :panel-style="panelStyle('profileManager')"
      :on-panel-el="registerPanelEl"
      @close="profileManagerOpen = false"
      @panel-pointerdown="onPanelPointerDown"
      @reset-panel-position="resetPanelPosition"
      @select-profile="selectProfile"
      @create-blank-profile="createBlankProfile"
      @save-current-as-profile="saveCurrentAsNewProfile"
      @rename-profile="commitProfileRename"
      @duplicate-profile="duplicateProfileById"
      @export-profile="(id) => openTransferModal('export', id)"
      @delete-profile="deleteProfileById"
      @toggle-show-floating-ball="toggleShowFloatingBall"
      @open-import="openTransferModal('import')"
      @open-export-all="openTransferModal('export', '__all__')"
      @reset-presets="resetPresets"
    />

    <!-- Quick Widget Palette Drawer -->
    <CustomButtonsPaletteDrawer
      :open="editing && paletteOpen"
      :dragging="draggingPanelKey === 'palette'"
      :panel-style="panelStyle('palette')"
      :on-panel-el="registerPanelEl"
      @close="paletteOpen = false"
      @panel-pointerdown="onPanelPointerDown"
      @reset-panel-position="resetPanelPosition"
      @add-blank="addBlankCustomButton"
      @add-template="addButtonFromTemplate"
    />

    <!-- Detailed 3-Tab Button Property Inspector -->
    <CustomButtonsInspector
      :open="editing && Boolean(singleSelectedButton) && inspectorOpen"
      :button="singleSelectedButton"
      v-model:tab="inspectorTab"
      :global-opacity="state.globalOpacity"
      :can-undo="undoStack.length > 0"
      :can-redo="redoStack.length > 0"
      :opened-via-quick-right-hold="openedViaQuickRightHold"
      :dragging="draggingPanelKey === 'inspector'"
      :panel-style="panelStyle('inspector')"
      :on-panel-el="registerPanelEl"
      @panel-pointerdown="onPanelPointerDown"
      @reset-panel-position="resetPanelPosition"
      @toggle-lock="toggleSelectedLock"
      @duplicate="duplicateSelectedButtons"
      @delete="deleteSelectedButtons"
      @close="closeInspector"
      @undo="undo"
      @redo="redo"
      @cancel="cancelInspector"
      @confirm="confirmInspector"
      @push-undo="pushUndoSnapshot()"
      @prepare-control-undo="prepareControlUndo"
      @commit-control-undo="commitControlUndoIfPending"
      @clear-control-undo="clearPendingControlUndo"
      @nudge="nudgeSelected"
      @move-layer="moveButtonLayer"
    />

    <!-- JSON Import / Export Modal -->
    <CustomButtonsTransferModal
      :open="transferModal.open"
      :open-nonce="transferModal.openNonce"
      :initial-mode="transferModal.mode"
      :initial-target-id="transferModal.targetId"
      :state="state"
      :active-profile="activeProfile"
      :has-custom-pos="Boolean(panelPositions.transferModal)"
      :dragging="draggingPanelKey === 'transferModal'"
      :panel-style="panelStyle('transferModal')"
      :on-panel-el="registerPanelEl"
      @close="transferModal.open = false"
      @panel-pointerdown="onPanelPointerDown"
      @reset-panel-position="resetPanelPosition"
      @apply-import="onApplyImport"
      @toast="(msg) => emit('toast', msg)"
    />
    </template>

    <!-- Active Hold-Modifier Switcher Micro-Bar (anchored next to button, or top-center for Quick Drawer) -->
    <div
      v-if="!editing && isStreaming && activeSwitcher"
      ref="switcherBarRef"
      class="cb-switcher-bar"
      :class="[
        `cb-switcher-side-${switcherPlacement.side}`,
        { 'cb-switcher-compact': Boolean(switcherAnchorButton) },
      ]"
      :style="switcherBarStyle"
      role="toolbar"
      :aria-label="activeSwitcher.label || 'Switcher'"
      @mousemove.stop
      @pointermove.stop
      @mousedown.prevent.stop
      @mouseup.stop
      @pointerdown.stop
      @pointerup.stop
      @click.stop
    >
      <span v-if="!switcherAnchorButton" class="cb-switcher-badge">
        <span class="cb-switcher-dot"></span>
        <span>{{ activeSwitcher.label || 'Alt+Tab' }}</span>
      </span>
      <button
        type="button"
        class="cb-sw-btn"
        :title="$t('play.custom_switcher_prev')"
        @pointerdown.prevent.stop="onSwitcherStep(-1)"
      >
        <ChevronLeft :size="15" />
      </button>
      <button
        v-if="!switcherAnchorButton"
        type="button"
        class="cb-sw-btn"
        :title="$t('play.custom_switcher_next')"
        @pointerdown.prevent.stop="onSwitcherStep(1)"
      >
        <ChevronRight :size="15" />
      </button>
      <button
        type="button"
        class="cb-sw-btn cb-sw-btn-confirm"
        :class="{ 'cb-sw-btn-icon-only': Boolean(switcherAnchorButton) }"
        :title="$t('play.custom_switcher_confirm')"
        @pointerdown.prevent.stop="onSwitcherConfirm"
      >
        <Check :size="15" />
        <span v-if="!switcherAnchorButton">{{ $t('play.custom_switcher_confirm') }}</span>
      </button>
      <button
        type="button"
        class="cb-sw-btn cb-sw-btn-cancel"
        :title="$t('play.custom_switcher_cancel')"
        @pointerdown.prevent.stop="onSwitcherCancel"
      >
        <X :size="14" />
      </button>
    </div>
  </div>
</template>

<script setup>
import { computed, getCurrentInstance, nextTick, onBeforeUnmount, reactive, ref, watch } from 'vue';
import { Check, ChevronLeft, ChevronRight, EyeOff, Layers, Lock, Move, X } from 'lucide-vue-next';
import './custom_buttons_ui.css';
import CustomButtonsToolbar from './CustomButtonsToolbar.vue';
import CustomButtonsProfilePanel from './CustomButtonsProfilePanel.vue';
import CustomButtonsPaletteDrawer from './CustomButtonsPaletteDrawer.vue';
import CustomButtonsInspector from './CustomButtonsInspector.vue';
import CustomButtonsTransferModal from './CustomButtonsTransferModal.vue';
import {
  BUILTIN_PRESETS_VERSION,
  createBuiltinProfiles,
  createButtonId,
  createNewButton,
  createProfileId,
  getRecommendedProfileId,
  sanitizeButton,
  sanitizeProfile,
} from './custom_buttons.js';
import {
  adjustTemplateForPlatform,
  applyDragDeltaToPositions,
  applyFabPositionForOrientation,
  applyOrientationLayoutToButton,
  autoArrangeButtonsForOrientation,
  clampPanelCoords,
  computeAlignedPositions,
  computeButtonAnchor as computeButtonAnchorGeometry,
  computeButtonStyle,
  computeDistributedPositions,
  computeDraggedButtonPosition,
  computeDraggedFabPosition,
  computeDuplicateOffsetPosition,
  computeFabStyle,
  computeMatchedSizes,
  computeNewButtonPlacement,
  computeNudgedPositions,
  computePanelInlineStyle,
  computeResizedDimensions,
  computeSnapDragDeltas,
  computeSwitcherBarPlacement,
  getNextTriggerMode,
  getOppositeOrientation,
  getViewportOrientation,
  resolveButtonGeometryForOrientation,
  resolveFabPositionForOrientation,
  resolveNonOverlappingLayout,
} from './custom_buttons_layout.js';
import { createCustomButtonsRuntime } from './custom_buttons_runtime.js';

const MAX_UNDO_HISTORY = 40;
const RIGHT_HOLD_EDIT_MS = 380;

const props = defineProps({
  session: { type: Object, default: null },
  state: { type: Object, required: true },
  editing: { type: Boolean, default: false },
  visible: { type: Boolean, default: false },
  isStreaming: { type: Boolean, default: false },
  softKeyboardOpen: { type: Boolean, default: false },
  keyboardLiftY: { type: Number, default: 0 },
  hostPlatform: { type: String, default: '' },
  viewportSize: { type: Object, default: null },
});

const emit = defineEmits(['update:editing', 'client-action', 'update-kb-anchor', 'toast']);
const instance = getCurrentInstance();

function t(key, params, fallback = '') {
  const fn = instance?.proxy?.$t;
  const translated = typeof fn === 'function' ? fn(key, params) : key;
  if (translated && translated !== key) return translated;
  if (!fallback) return translated || key;
  if (!params) return fallback;
  return fallback.replace(/\{(\w+)\}/g, (_, k) => (params[k] !== undefined ? String(params[k]) : `{${k}}`));
}

const measuredViewport = reactive({
  width: typeof window !== 'undefined' ? window.innerWidth || 1280 : 1280,
  height: typeof window !== 'undefined' ? window.innerHeight || 720 : 720,
  visualHeight:
    typeof window !== 'undefined' ? window.visualViewport?.height || window.innerHeight || 720 : 720,
});

function updateMeasuredViewport() {
  if (typeof window === 'undefined') return;
  measuredViewport.width = window.innerWidth || 1280;
  measuredViewport.height = window.innerHeight || 720;
  measuredViewport.visualHeight = window.visualViewport?.height || window.innerHeight || 720;
  clampAllPanelPositions();
}

const effectiveViewport = computed(() => {
  const pw = Number(props.viewportSize?.width);
  const ph = Number(props.viewportSize?.height);
  if (Number.isFinite(pw) && Number.isFinite(ph) && pw > 0 && ph > 0) {
    return { width: pw, height: ph };
  }
  return { width: measuredViewport.width, height: measuredViewport.height };
});

const detectedOrientation = computed(() =>
  getViewportOrientation(effectiveViewport.value.width, effectiveViewport.value.height)
);
const editOrientationOverride = ref(null);

watch(detectedOrientation, () => {
  editOrientationOverride.value = null;
});

const activeOrientation = computed(() =>
  props.editing && editOrientationOverride.value ? editOrientationOverride.value : detectedOrientation.value
);

const isOrientationPreview = computed(() =>
  Boolean(props.editing && editOrientationOverride.value && editOrientationOverride.value !== detectedOrientation.value)
);

const layoutViewport = computed(() => {
  const vw = effectiveViewport.value.width;
  const vh = effectiveViewport.value.height;
  if (!isOrientationPreview.value) {
    return { width: vw, height: vh };
  }
  if (activeOrientation.value === 'portrait') {
    return { width: Math.min(vw, vh), height: Math.max(vw, vh) };
  }
  return { width: Math.max(vw, vh), height: Math.min(vw, vh) };
});

function orientationDisplayName(orient) {
  return orient === 'portrait'
    ? t('play.custom_orient_portrait', null, '竖屏')
    : t('play.custom_orient_landscape', null, '横屏');
}

const rootRef = ref(null);
const panelElements = new Map();

function registerPanelEl(key, el) {
  if (el) panelElements.set(key, el);
  else panelElements.delete(key);
}

const selectedIds = reactive(new Set());
const multiSelectMode = ref(false);
const inspectorOpen = ref(false);
const inspectorTab = ref('action');
const paletteOpen = ref(false);
const profileManagerOpen = ref(false);
const guideX = ref(null);
const guideY = ref(null);
const rightHoldingBtnId = ref(null);
const openedViaQuickRightHold = ref(false);

const panelPositions = reactive({
  editBar: null,
  profileManager: null,
  palette: null,
  quickBar: null,
  batchBar: null,
  inspector: null,
  transferModal: null,
});
const draggingPanelKey = ref(null);
let panelDragSession = null;

let rightHoldState = null;
let pendingInspectBtnId = null;
let pendingOpenAction = null; // { kind: 'profiles' } | { kind: 'transfer', mode }

const undoStack = ref([]);
const redoStack = ref([]);
let editSessionBaseline = null;
let inspectorSession = null; // { baseline, undoLen }
let pendingControlUndoSnapshot = null;

const transferModal = reactive({
  open: false,
  openNonce: 0,
  mode: 'export',
  targetId: null,
});

// Runtime active state
const pressedIds = reactive(new Set());
const toggledIds = reactive(new Set());
const autoTapTimers = reactive(new Map()); // btnId -> intervalId
const runtimeDrags = new Map(); // pointerId -> { btn, startX, startY, origX, origY, moved, holdTimer, holdLatched, isAction, el }
const runtimeDraggingIds = reactive(new Set());
let suppressClickBtnId = null;
let suppressClickTimer = null;

// Edit drag & resize state
const dragState = ref(null);
let resizeState = null;

// Floating ball drag / long-press state
let fabDrag = null;
let fabLongPressTimer = null;

const activeProfile = computed(() => {
  return (
    props.state.profiles.find((p) => p.id === props.state.activeProfileId) ||
    props.state.profiles[0] ||
    null
  );
});

const activeButtons = computed(() => activeProfile.value?.buttons || []);

const resolvedLayoutList = computed(() =>
  resolveNonOverlappingLayout(activeButtons.value, {
    viewportW: layoutViewport.value.width,
    viewportH: layoutViewport.value.height,
    orientation: activeOrientation.value,
  })
);

const resolvedGeomMap = computed(() => {
  const map = new Map();
  for (const item of resolvedLayoutList.value) {
    map.set(item.id, item);
  }
  return map;
});

function getButtonGeom(btn) {
  return resolvedGeomMap.value.get(btn.id) || resolveButtonGeometryForOrientation(btn, activeOrientation.value);
}

const singleSelectedButton = computed(() => {
  if (selectedIds.size !== 1) return null;
  const onlyId = selectedIds.values().next().value;
  return activeButtons.value.find((b) => b.id === onlyId) || null;
});

const allButtonsLocked = computed(() => {
  return activeButtons.value.length > 0 && activeButtons.value.every((b) => b.locked);
});

const fabStyle = computed(() => {
  const pos = resolveFabPositionForOrientation(props.state, activeOrientation.value);
  return computeFabStyle(pos);
});

let isSyncingInspectorGeom = false;
let inspectorFallbackOther = null;

function restoreInspectorFallbackIfUnused() {
  if (!inspectorFallbackOther) return;
  const { id, geom, activeOrient } = inspectorFallbackOther;
  inspectorFallbackOther = null;
  const target = activeButtons.value.find((b) => b.id === id);
  if (!target || target.layouts?.[activeOrient]) return;
  isSyncingInspectorGeom = true;
  target.xPct = geom.xPct;
  target.yPct = geom.yPct;
  target.width = geom.width;
  target.height = geom.height;
  isSyncingInspectorGeom = false;
}

function syncSelectedButtonForInspector() {
  restoreInspectorFallbackIfUnused();
  const btn = singleSelectedButton.value;
  if (!props.editing || !inspectorOpen.value || !btn) return;
  const orient = activeOrientation.value;
  const other = getOppositeOrientation(orient);
  const g = getButtonGeom(btn);
  const needsSync =
    btn.xPct !== g.xPct || btn.yPct !== g.yPct || btn.width !== g.width || btn.height !== g.height;
  if (!btn.layouts?.[other]) {
    inspectorFallbackOther = {
      id: btn.id,
      orient: other,
      activeOrient: orient,
      geom: { xPct: btn.xPct, yPct: btn.yPct, width: btn.width, height: btn.height },
    };
  }
  if (needsSync) {
    isSyncingInspectorGeom = true;
    btn.xPct = g.xPct;
    btn.yPct = g.yPct;
    btn.width = g.width;
    btn.height = g.height;
    isSyncingInspectorGeom = false;
  }
}

watch(
  () => [props.editing, inspectorOpen.value, singleSelectedButton.value?.id, activeOrientation.value],
  () => {
    syncSelectedButtonForInspector();
  }
);

watch(
  () => {
    const btn = singleSelectedButton.value;
    return btn ? [btn.id, btn.xPct, btn.yPct, btn.width, btn.height] : null;
  },
  (nextVal, prevVal) => {
    if (!props.editing || !inspectorOpen.value || isSyncingInspectorGeom) return;
    if (!nextVal || !prevVal || nextVal[0] !== prevVal[0]) return;
    const btn = singleSelectedButton.value;
    if (!btn) return;
    const orient = activeOrientation.value;
    const other = getOppositeOrientation(orient);
    if (inspectorFallbackOther && inspectorFallbackOther.id === btn.id) {
      if (!btn.layouts || typeof btn.layouts !== 'object') {
        btn.layouts = {};
      }
      if (!btn.layouts[other]) {
        btn.layouts[other] = { ...inspectorFallbackOther.geom };
      }
      inspectorFallbackOther = null;
    }
    isSyncingInspectorGeom = true;
    applyOrientationLayoutToButton(btn, orient, {
      xPct: btn.xPct,
      yPct: btn.yPct,
      width: btn.width,
      height: btn.height,
    });
    isSyncingInspectorGeom = false;
  },
  { flush: 'sync' }
);

function panelStyle(key) {
  return computePanelInlineStyle(panelPositions[key]);
}

function clampPanelPosition(key) {
  const pos = panelPositions[key];
  const el = panelElements.get(key);
  if (!pos || !el) return;
  const rect = el.getBoundingClientRect();
  if (!rect.width && !rect.height) return;
  const clamped = clampPanelCoords(pos.x, pos.y, rect.width, rect.height, window.innerWidth, window.innerHeight);
  pos.x = clamped.x;
  pos.y = clamped.y;
}

function clampAllPanelPositions() {
  for (const key of Object.keys(panelPositions)) {
    clampPanelPosition(key);
  }
}

watch(
  () => [props.editing, profileManagerOpen.value, inspectorOpen.value, paletteOpen.value, transferModal.open, selectedIds.size],
  () => {
    nextTick(() => {
      clampAllPanelPositions();
    });
  }
);

function resetPanelPosition(key) {
  panelPositions[key] = null;
}

function onPanelPointerDown(key, e) {
  if (e.pointerType === 'mouse' && e.button !== 0) return;
  if (e.target instanceof Element && e.target.closest('button, input, select, textarea, a, label')) {
    return;
  }
  const el = panelElements.get(key);
  if (!el) return;

  e.preventDefault();
  const rect = el.getBoundingClientRect();
  panelDragSession = {
    key,
    pointerId: e.pointerId,
    startX: e.clientX,
    startY: e.clientY,
    origX: rect.left,
    origY: rect.top,
    width: rect.width,
    height: rect.height,
    moved: false,
  };
}

function handlePanelDragMove(e) {
  if (!panelDragSession || panelDragSession.pointerId !== e.pointerId) return;
  const dx = e.clientX - panelDragSession.startX;
  const dy = e.clientY - panelDragSession.startY;
  if (!panelDragSession.moved) {
    if (Math.hypot(dx, dy) < 3) return;
    panelDragSession.moved = true;
    draggingPanelKey.value = panelDragSession.key;
  }
  panelPositions[panelDragSession.key] = clampPanelCoords(
    panelDragSession.origX + dx,
    panelDragSession.origY + dy,
    panelDragSession.width,
    panelDragSession.height,
    window.innerWidth,
    window.innerHeight
  );
}

function finishPanelDrag(e) {
  if (!panelDragSession || (e && panelDragSession.pointerId !== e.pointerId)) return;
  panelDragSession = null;
  draggingPanelKey.value = null;
}

function clearRightHold() {
  if (rightHoldState?.timer) {
    clearTimeout(rightHoldState.timer);
  }
  rightHoldState = null;
  rightHoldingBtnId.value = null;
}

function beginInspectorSession() {
  inspectorSession = {
    baseline: snapshotEditState(),
    undoLen: undoStack.value.length,
  };
}

function clearInspectorSession() {
  inspectorSession = null;
}

function closeInspector() {
  restoreInspectorFallbackIfUnused();
  clearInspectorSession();
  inspectorOpen.value = false;
}

function openButtonEditorDirectly(btn) {
  if (!btn) return;
  vibrateTap();
  if (props.editing) {
    openedViaQuickRightHold.value = false;
    selectedIds.clear();
    selectedIds.add(btn.id);
    profileManagerOpen.value = false;
    paletteOpen.value = false;
    beginInspectorSession();
    inspectorOpen.value = true;
  } else {
    pendingInspectBtnId = btn.id;
    emit('update:editing', true);
  }
}

watch(
  () => props.state.activeProfileId,
  () => {
    clearSelection();
  }
);

function initEditModeSession() {
  releaseAllVirtualInputs();
  props.state.collapsed = false;
  profileManagerOpen.value = false;
  paletteOpen.value = false;
  multiSelectMode.value = false;
  undoStack.value = [];
  redoStack.value = [];
  pendingControlUndoSnapshot = null;
  editSessionBaseline = snapshotEditState();
  clearInspectorSession();
  openedViaQuickRightHold.value = false;

  if (pendingInspectBtnId) {
    const targetId = pendingInspectBtnId;
    pendingInspectBtnId = null;
    if (activeButtons.value.some((b) => b.id === targetId)) {
      selectedIds.clear();
      selectedIds.add(targetId);
      beginInspectorSession();
      openedViaQuickRightHold.value = true;
      inspectorOpen.value = true;
    } else {
      inspectorOpen.value = false;
    }
  } else {
    inspectorOpen.value = false;
  }

  if (pendingOpenAction) {
    const act = pendingOpenAction;
    pendingOpenAction = null;
    if (act.kind === 'profiles') {
      profileManagerOpen.value = true;
    } else if (act.kind === 'transfer') {
      openTransferModal(act.mode || 'export');
    }
  }
}

watch(
  () => props.isStreaming,
  (streaming) => {
    if (!streaming) {
      releaseAllVirtualInputs();
    }
  }
);

watch(
  () => props.state.collapsed,
  (collapsed) => {
    if (collapsed) {
      releaseAllVirtualInputs();
    }
  }
);

function snapshotEditState() {
  return {
    activeProfileId: props.state.activeProfileId,
    globalOpacity: props.state.globalOpacity,
    snapToGrid: Boolean(props.state.snapToGrid),
    showFloatingBall: props.state.showFloatingBall !== false,
    profiles: props.state.profiles.map((p) => sanitizeProfile(JSON.parse(JSON.stringify(p)))),
  };
}

function restoreEditState(snap) {
  if (!snap) return;
  const clonedProfiles = snap.profiles.map((p) => sanitizeProfile(JSON.parse(JSON.stringify(p))));
  props.state.profiles.splice(0, props.state.profiles.length, ...clonedProfiles);
  props.state.activeProfileId = clonedProfiles.some((p) => p.id === snap.activeProfileId)
    ? snap.activeProfileId
    : clonedProfiles[0]?.id || '';
  props.state.globalOpacity = snap.globalOpacity;
  props.state.snapToGrid = Boolean(snap.snapToGrid);
  props.state.showFloatingBall = snap.showFloatingBall !== false;
  pruneSelection();
}

function pushUndoSnapshot(explicitSnap = null) {
  const snap = explicitSnap || snapshotEditState();
  undoStack.value.push(snap);
  if (undoStack.value.length > MAX_UNDO_HISTORY) {
    undoStack.value.shift();
  }
  redoStack.value = [];
}

function prepareControlUndo(e) {
  if (!props.editing) return;
  if (e?.target instanceof Element && e.target.closest('select')) return;
  if (!pendingControlUndoSnapshot) {
    pendingControlUndoSnapshot = snapshotEditState();
  }
}

function commitControlUndoIfPending(e) {
  if (!props.editing || !pendingControlUndoSnapshot) return;
  if (e?.target instanceof Element && e.target.closest('select')) return;
  pushUndoSnapshot(pendingControlUndoSnapshot);
  pendingControlUndoSnapshot = null;
}

function clearPendingControlUndo() {
  pendingControlUndoSnapshot = null;
}

function undo() {
  if (undoStack.value.length === 0) return;
  pendingControlUndoSnapshot = null;
  redoStack.value.push(snapshotEditState());
  const prev = undoStack.value.pop();
  restoreEditState(prev);
}

function redo() {
  if (redoStack.value.length === 0) return;
  pendingControlUndoSnapshot = null;
  undoStack.value.push(snapshotEditState());
  const next = redoStack.value.pop();
  restoreEditState(next);
}

function pruneSelection() {
  const valid = new Set(activeButtons.value.map((b) => b.id));
  for (const id of Array.from(selectedIds)) {
    if (!valid.has(id)) selectedIds.delete(id);
  }
  if (selectedIds.size !== 1) {
    closeInspector();
  }
}

function clearSelection() {
  selectedIds.clear();
  closeInspector();
}

function isButtonActiveVisual(btn) {
  if (toggledIds.has(btn.id)) return true;
  if (autoTapTimers.has(btn.id)) return true;
  if (activeSwitcher.value?.id === btn.id) return true;
  if (btn.type === 'action' && btn.action === 'soft_keyboard' && props.softKeyboardOpen) return true;
  return false;
}

function computeButtonAnchor(btn) {
  return computeButtonAnchorGeometry(
    btn,
    effectiveViewport.value.width,
    effectiveViewport.value.height,
    getButtonGeom(btn)
  );
}

function buttonStyle(btn) {
  return computeButtonStyle(btn, {
    globalOpacity: props.state.globalOpacity,
    editing: props.editing,
    softKeyboardOpen: props.softKeyboardOpen,
    keyboardLiftY: props.keyboardLiftY,
    resolvedGeom: getButtonGeom(btn),
    viewportH: effectiveViewport.value.height,
    visualViewportHeight: measuredViewport.visualHeight,
  });
}

function onLayerMouseDown(e) {
  // In runtime mode, prevent default mousedown so tapping custom buttons NEVER steals
  // focus from the hidden soft-keyboard input (fixing soft keyboard dismissing on tap).
  if (!props.editing) {
    e.preventDefault();
  }
  e.stopPropagation();
}

function vibrateTap() {
  if (typeof navigator !== 'undefined' && typeof navigator.vibrate === 'function') {
    try {
      navigator.vibrate(8);
    } catch (_) {}
  }
}

const switcherBarRef = ref(null);
const activeSwitcher = ref(null);
let switcherOutsidePointer = null;
let switcherAutoCommitTimer = null;
let switcherWheelAccum = 0;
let switcherWheelLastEventAt = 0;
let switcherWheelLastStepAt = 0;

const switcherAnchorButton = computed(() => {
  if (!activeSwitcher.value || !props.visible || props.state.collapsed) return null;
  return activeButtons.value.find((b) => b.id === activeSwitcher.value.id) || null;
});

const switcherPlacement = computed(() => {
  const vw = effectiveViewport.value.width || 1280;
  const vh = effectiveViewport.value.height || 720;
  const isCompact = Boolean(switcherAnchorButton.value);
  const isTouchLike = vw <= 768;
  const barW = isCompact ? (isTouchLike ? 132 : 114) : (isTouchLike ? 268 : 238);
  const barH = isTouchLike ? 46 : 40;
  const anchor = switcherAnchorButton.value ? getButtonGeom(switcherAnchorButton.value) : null;
  return computeSwitcherBarPlacement({
    anchor,
    viewportW: vw,
    viewportH: vh,
    barW,
    barH,
    gap: 8,
    pad: 10,
  });
});

const switcherBarStyle = computed(() => computePanelInlineStyle(switcherPlacement.value));

function clearSwitcherAutoCommit() {
  if (switcherAutoCommitTimer) {
    clearTimeout(switcherAutoCommitTimer);
    switcherAutoCommitTimer = null;
  }
  switcherOutsidePointer = null;
  switcherWheelAccum = 0;
}

const runtimeDispatcher = createCustomButtonsRuntime({
  getSession: () => props.session,
  getActiveButtons: () => activeButtons.value,
  isStreaming: () => props.isStreaming,
  isEditing: () => props.editing,
  vibrate: vibrateTap,
  toggledIds,
  autoTapTimers,
  onSwitcherChange: (next) => {
    activeSwitcher.value = next;
    if (!next) {
      clearSwitcherAutoCommit();
    }
  },
});

function onSwitcherStep(direction) {
  clearSwitcherAutoCommit();
  vibrateTap();
  runtimeDispatcher.stepSwitcher(direction);
}

function onSwitcherConfirm() {
  clearSwitcherAutoCommit();
  vibrateTap();
  runtimeDispatcher.commitSwitcher();
}

function onSwitcherCancel() {
  clearSwitcherAutoCommit();
  vibrateTap();
  runtimeDispatcher.cancelSwitcher();
}

function startQuickSwitcher(spec) {
  if (!props.isStreaming || props.editing) return false;
  clearSwitcherAutoCommit();
  vibrateTap();
  return runtimeDispatcher.startOrStepSwitcher({
    id: spec?.id || 'quick-switcher',
    label: spec?.label || 'Alt+Tab',
    modifiers: spec?.modifiers || [0xa4],
    vk: spec?.vk || 0x09,
  });
}

function fireSinglePulse(btn) {
  runtimeDispatcher.fireSinglePulse(btn);
}

function triggerButtonDown(btn, pointerId) {
  runtimeDispatcher.triggerButtonDown(btn, pointerId);
}

function triggerButtonUp(pointerId) {
  runtimeDispatcher.triggerButtonUp(pointerId);
}

function clearRuntimeDrag(pointerId) {
  const rd = runtimeDrags.get(pointerId);
  if (!rd) return null;
  if (rd.holdTimer) clearTimeout(rd.holdTimer);
  runtimeDrags.delete(pointerId);
  runtimeDraggingIds.delete(rd.btn.id);
  return rd;
}

function releaseAllVirtualInputs() {
  clearRightHold();
  clearSwitcherAutoCommit();
  for (const [, rd] of runtimeDrags.entries()) {
    if (rd.holdTimer) clearTimeout(rd.holdTimer);
  }
  runtimeDrags.clear();
  runtimeDraggingIds.clear();
  pressedIds.clear();
  runtimeDispatcher.releaseAllInputs();
}

// Button pointer & click handlers
function onButtonPointerDown(btn, e) {
  // Right-click long-press on any virtual button opens its editor directly
  // without firing the button's remote key/mouse/client action.
  if (e.button === 2) {
    e.preventDefault();
    clearRightHold();
    rightHoldingBtnId.value = btn.id;
    try {
      e.currentTarget?.setPointerCapture?.(e.pointerId);
    } catch (_) {}
    rightHoldState = {
      btn,
      pointerId: e.pointerId,
      startX: e.clientX,
      startY: e.clientY,
      timer: setTimeout(() => {
        const current = rightHoldState;
        clearRightHold();
        if (current) {
          openButtonEditorDirectly(current.btn);
        }
      }, RIGHT_HOLD_EDIT_MS),
    };
    return;
  }

  if (props.editing) {
    e.preventDefault();
    profileManagerOpen.value = false;
    openedViaQuickRightHold.value = false;

    const addMode = multiSelectMode.value || e.shiftKey;
    if (addMode) {
      if (selectedIds.has(btn.id)) {
        selectedIds.delete(btn.id);
      } else {
        selectedIds.add(btn.id);
      }
      if (selectedIds.size !== 1) inspectorOpen.value = false;
    } else if (!selectedIds.has(btn.id)) {
      selectedIds.clear();
      selectedIds.add(btn.id);
    }

    // In Edit Mode, ALL selected buttons (both Fixed and Free-Move) can be repositioned freely
    const movable = activeButtons.value.filter((b) => selectedIds.has(b.id));
    if (movable.length === 0) return;

    try {
      e.currentTarget?.setPointerCapture?.(e.pointerId);
    } catch (_) {}

    const origins = new Map();
    for (const m of movable) {
      const g = getButtonGeom(m);
      origins.set(m.id, { xPct: g.xPct, yPct: g.yPct });
    }

    dragState.value = {
      leadId: btn.id,
      pointerId: e.pointerId,
      startClientX: e.clientX,
      startClientY: e.clientY,
      origins,
      activeIds: new Set(movable.map((m) => m.id)),
      moved: false,
      snapshotPushed: false,
    };
    return;
  }

  // Runtime mode:
  // 1) Action buttons MUST execute in @click so iOS/mobile Safari preserves user activation
  if (btn.type === 'action') {
    pressedIds.add(btn.id);
    if (!btn.locked) {
      const g = getButtonGeom(btn);
      runtimeDrags.set(e.pointerId, {
        btn,
        startX: e.clientX,
        startY: e.clientY,
        origX: g.xPct,
        origY: g.yPct,
        moved: false,
        holdTimer: null,
        holdLatched: false,
        isAction: true,
        el: e.currentTarget,
      });
    }
    return;
  }

  e.preventDefault();
  try {
    e.currentTarget?.setPointerCapture?.(e.pointerId);
  } catch (_) {}
  pressedIds.add(btn.id);

  // 2) Fixed button (btn.locked === true): 0ms instant response
  if (btn.locked) {
    triggerButtonDown(btn, e.pointerId);
    return;
  }

  // 3) Free-Move button (btn.locked === false): directly draggable in runtime mode
  const g = getButtonGeom(btn);
  const rd = {
    btn,
    startX: e.clientX,
    startY: e.clientY,
    origX: g.xPct,
    origY: g.yPct,
    moved: false,
    holdTimer: null,
    holdLatched: false,
    isAction: false,
    el: e.currentTarget,
  };
  if (btn.trigger === 'hold') {
    rd.holdTimer = setTimeout(() => {
      rd.holdTimer = null;
      if (runtimeDrags.get(e.pointerId) === rd && !rd.moved) {
        rd.holdLatched = true;
        triggerButtonDown(btn, e.pointerId);
      }
    }, 170);
  }
  runtimeDrags.set(e.pointerId, rd);
}

function handleRuntimeDragMove(e) {
  const rd = runtimeDrags.get(e.pointerId);
  if (!rd || rd.holdLatched) return;
  const dx = e.clientX - rd.startX;
  const dy = e.clientY - rd.startY;
  if (!rd.moved) {
    if (Math.hypot(dx, dy) < 8) return;
    rd.moved = true;
    if (rd.holdTimer) {
      clearTimeout(rd.holdTimer);
      rd.holdTimer = null;
    }
    runtimeDraggingIds.add(rd.btn.id);
    if (rd.isAction) {
      try {
        rd.el?.setPointerCapture?.(e.pointerId);
      } catch (_) {}
    }
  }

  const next = computeDraggedButtonPosition(
    rd.origX,
    rd.origY,
    dx,
    dy,
    effectiveViewport.value.width,
    effectiveViewport.value.height
  );
  applyOrientationLayoutToButton(rd.btn, activeOrientation.value, {
    xPct: next.xPct,
    yPct: next.yPct,
  });
}

function finishRuntimeDrag(btn, pointerId, cancelled = false) {
  const rd = clearRuntimeDrag(pointerId);
  if (!rd) {
    if (btn.type !== 'action') {
      triggerButtonUp(pointerId);
    }
    return;
  }

  if (rd.moved) {
    if (rd.isAction) {
      suppressClickBtnId = btn.id;
      clearTimeout(suppressClickTimer);
      suppressClickTimer = setTimeout(() => {
        suppressClickBtnId = null;
      }, 350);
      if (btn.action === 'soft_keyboard' && props.softKeyboardOpen) {
        emit('update-kb-anchor', computeButtonAnchor(btn));
      }
    }
    return;
  }

  if (rd.holdLatched) {
    triggerButtonUp(pointerId);
    return;
  }

  if (cancelled || rd.isAction) return;

  if (btn.trigger === 'hold') {
    vibrateTap();
    fireSinglePulse(btn);
  } else {
    triggerButtonDown(btn, pointerId);
  }
}

function onButtonPointerMove(btn, e) {
  if (rightHoldState && rightHoldState.pointerId === e.pointerId) {
    const dx = e.clientX - rightHoldState.startX;
    const dy = e.clientY - rightHoldState.startY;
    if (Math.hypot(dx, dy) >= 10) {
      clearRightHold();
    }
    return;
  }
  if (!props.editing) {
    handleRuntimeDragMove(e);
    return;
  }
  if (!dragState.value || dragState.value.pointerId !== e.pointerId) return;

  const dxPx = e.clientX - dragState.value.startClientX;
  const dyPx = e.clientY - dragState.value.startClientY;
  if (!dragState.value.moved && Math.hypot(dxPx, dyPx) < 3) return;

  if (!dragState.value.snapshotPushed) {
    pushUndoSnapshot();
    dragState.value.snapshotPushed = true;
  }
  dragState.value.moved = true;

  const vw = effectiveViewport.value.width || 1;
  const vh = effectiveViewport.value.height || 1;
  const leadOrig = dragState.value.origins.get(dragState.value.leadId) || dragState.value.origins.values().next().value;
  const resolvedSiblings = activeButtons.value.map((b) => ({ id: b.id, ...getButtonGeom(b) }));
  const snapped = computeSnapDragDeltas({
    leadOrig,
    dXPct: (dxPx / vw) * 100,
    dYPct: (dyPx / vh) * 100,
    buttons: resolvedSiblings,
    activeIds: dragState.value.activeIds,
    snapToGrid: props.state.snapToGrid,
  });

  const nextPositions = applyDragDeltaToPositions(dragState.value.origins, snapped.dXPct, snapped.dYPct);
  for (const item of activeButtons.value) {
    const nextPos = nextPositions.get(item.id);
    if (!nextPos) continue;
    applyOrientationLayoutToButton(item, activeOrientation.value, {
      xPct: nextPos.xPct,
      yPct: nextPos.yPct,
    });
  }

  guideX.value = snapped.guideX;
  guideY.value = snapped.guideY;
}

function onButtonPointerUp(btn, e) {
  if (rightHoldState && rightHoldState.pointerId === e.pointerId) {
    clearRightHold();
    e.preventDefault();
    return;
  }
  if (e.button === 2) {
    e.preventDefault();
    return;
  }
  if (props.editing) {
    if (dragState.value && dragState.value.pointerId === e.pointerId) {
      dragState.value = null;
      guideX.value = null;
      guideY.value = null;
    }
    return;
  }

  pressedIds.delete(btn.id);
  if (btn.type !== 'action') {
    e.preventDefault();
  }
  finishRuntimeDrag(btn, e.pointerId, e.type === 'pointercancel');
}

function onButtonLostCapture(btn, e) {
  if (rightHoldState && rightHoldState.pointerId === e.pointerId) {
    clearRightHold();
    return;
  }
  if (props.editing) {
    if (dragState.value && dragState.value.pointerId === e.pointerId) {
      dragState.value = null;
      guideX.value = null;
      guideY.value = null;
    }
    return;
  }

  pressedIds.delete(btn.id);
  finishRuntimeDrag(btn, e.pointerId, true);
}

function onButtonClick(btn) {
  if (props.editing) return;
  if (btn.type !== 'action') return;
  if (suppressClickBtnId === btn.id) {
    suppressClickBtnId = null;
    return;
  }
  vibrateTap();
  if (btn.action === 'collapse_buttons') {
    props.state.collapsed = !props.state.collapsed;
    return;
  }
  if (btn.action === 'soft_keyboard') {
    emit('client-action', { action: 'soft_keyboard', anchor: computeButtonAnchor(btn) });
    return;
  }
  emit('client-action', { action: btn.action });
}

function onButtonDblClick(btn) {
  if (!props.editing) return;
  openedViaQuickRightHold.value = false;
  selectedIds.clear();
  selectedIds.add(btn.id);
  paletteOpen.value = false;
  profileManagerOpen.value = false;
  beginInspectorSession();
  inspectorOpen.value = true;
}

function onBackdropPointerDown() {
  if (!props.editing) return;
  clearSelection();
  profileManagerOpen.value = false;
  paletteOpen.value = false;
}

// Floating ball interactions (tap = collapse/expand, drag = reposition, long-press = edit mode)
function clearFabLongPress() {
  if (fabLongPressTimer) {
    clearTimeout(fabLongPressTimer);
    fabLongPressTimer = null;
  }
}

function onFabPointerDown(e) {
  try {
    e.currentTarget?.setPointerCapture?.(e.pointerId);
  } catch (_) {}
  const pos = resolveFabPositionForOrientation(props.state, activeOrientation.value);
  fabDrag = {
    pointerId: e.pointerId,
    startX: e.clientX,
    startY: e.clientY,
    origX: pos.xPct,
    origY: pos.yPct,
    moved: false,
    longPressed: false,
  };
  clearFabLongPress();
  fabLongPressTimer = setTimeout(() => {
    fabLongPressTimer = null;
    if (fabDrag && !fabDrag.moved) {
      fabDrag.longPressed = true;
      vibrateTap();
      emit('update:editing', true);
    }
  }, 480);
}

function onFabPointerMove(e) {
  if (!fabDrag || fabDrag.pointerId !== e.pointerId) return;
  const dx = e.clientX - fabDrag.startX;
  const dy = e.clientY - fabDrag.startY;
  if (!fabDrag.moved && Math.hypot(dx, dy) >= 6) {
    fabDrag.moved = true;
    clearFabLongPress();
  }
  if (!fabDrag.moved) return;
  const next = computeDraggedFabPosition(
    fabDrag.origX,
    fabDrag.origY,
    dx,
    dy,
    effectiveViewport.value.width,
    effectiveViewport.value.height
  );
  applyFabPositionForOrientation(props.state, activeOrientation.value, next);
}

function onFabPointerUp(e) {
  if (!fabDrag || fabDrag.pointerId !== e.pointerId) return;
  clearFabLongPress();
  const wasTap = !fabDrag.moved && !fabDrag.longPressed;
  fabDrag = null;
  if (wasTap) {
    vibrateTap();
    props.state.collapsed = !props.state.collapsed;
  }
}

function onFabPointerCancel(e) {
  if (fabDrag && fabDrag.pointerId === e.pointerId) {
    clearFabLongPress();
    fabDrag = null;
  }
}

// Corner drag resize (works for all buttons in Edit Mode)
function onResizePointerDown(btn, e) {
  pushUndoSnapshot();
  try {
    e.currentTarget?.setPointerCapture?.(e.pointerId);
  } catch (_) {}
  const g = getButtonGeom(btn);
  resizeState = {
    btn,
    pointerId: e.pointerId,
    startX: e.clientX,
    startY: e.clientY,
    origW: g.width,
    origH: g.height,
  };
}

function onResizePointerMove(e) {
  if (!resizeState || resizeState.pointerId !== e.pointerId) return;
  const next = computeResizedDimensions({
    origW: resizeState.origW,
    origH: resizeState.origH,
    dxPx: e.clientX - resizeState.startX,
    dyPx: e.clientY - resizeState.startY,
    shape: resizeState.btn.shape,
  });
  applyOrientationLayoutToButton(resizeState.btn, activeOrientation.value, {
    width: next.width,
    height: next.height,
  });
}

function onResizePointerUp(e) {
  if (resizeState && resizeState.pointerId === e.pointerId) {
    resizeState = null;
  }
}

// Edit toolbar & session actions
function finishEditing() {
  const hadEdits = undoStack.value.length > 0;
  editSessionBaseline = null;
  clearInspectorSession();
  emit('update:editing', false);
  if (hadEdits) {
    emit('toast', t('play.custom_edit_saved'));
  }
}

function cancelEditing() {
  if (editSessionBaseline) {
    restoreEditState(editSessionBaseline);
    editSessionBaseline = null;
  }
  clearInspectorSession();
  undoStack.value = [];
  redoStack.value = [];
  emit('update:editing', false);
  emit('toast', t('play.custom_edit_cancelled'));
}

function cancelInspector() {
  if (openedViaQuickRightHold.value) {
    cancelEditing();
    return;
  }
  if (inspectorSession) {
    const { baseline, undoLen } = inspectorSession;
    clearInspectorSession();
    pendingControlUndoSnapshot = null;
    restoreEditState(baseline);
    if (undoStack.value.length > undoLen) {
      undoStack.value.length = undoLen;
    }
    redoStack.value = [];
  }
  inspectorOpen.value = false;
}

function confirmInspector() {
  if (openedViaQuickRightHold.value) {
    finishEditing();
    return;
  }
  closeInspector();
}

function toggleSnapToGrid() {
  pushUndoSnapshot();
  props.state.snapToGrid = !props.state.snapToGrid;
}

function toggleEditOrientation() {
  const next = getOppositeOrientation(activeOrientation.value);
  editOrientationOverride.value = next === detectedOrientation.value ? null : next;
}

function autoArrangeActiveOrientation() {
  if (activeButtons.value.length === 0) return;
  pushUndoSnapshot();
  const orient = activeOrientation.value;
  const arranged = autoArrangeButtonsForOrientation(activeButtons.value, {
    viewportW: layoutViewport.value.width,
    viewportH: layoutViewport.value.height,
    orientation: orient,
  });
  const byId = new Map(activeButtons.value.map((b) => [b.id, b]));
  for (const item of arranged) {
    const target = byId.get(item.id);
    if (!target) continue;
    applyOrientationLayoutToButton(target, orient, {
      xPct: item.xPct,
      yPct: item.yPct,
      width: item.width,
      height: item.height,
    });
  }
  emit(
    'toast',
    t('play.custom_orient_arranged', { orient: orientationDisplayName(orient) }, '已为{orient}自动整理布局')
  );
}

function copyFromOtherOrientation() {
  if (activeButtons.value.length === 0) return;
  pushUndoSnapshot();
  const orient = activeOrientation.value;
  const other = getOppositeOrientation(orient);
  for (const btn of activeButtons.value) {
    const srcGeom = resolveButtonGeometryForOrientation(btn, other);
    applyOrientationLayoutToButton(btn, orient, {
      xPct: srcGeom.xPct,
      yPct: srcGeom.yPct,
      width: srcGeom.width,
      height: srcGeom.height,
    });
  }
  emit(
    'toast',
    t('play.custom_orient_copy_done', { orient: orientationDisplayName(other) }, '已从{orient}复制布局')
  );
}

function toggleShowFloatingBall(checked) {
  pushUndoSnapshot();
  props.state.showFloatingBall = Boolean(checked);
}

function toggleProfileManager() {
  openedViaQuickRightHold.value = false;
  profileManagerOpen.value = !profileManagerOpen.value;
  if (profileManagerOpen.value) {
    paletteOpen.value = false;
    closeInspector();
  }
}

function togglePalette() {
  openedViaQuickRightHold.value = false;
  paletteOpen.value = !paletteOpen.value;
  if (paletteOpen.value) {
    profileManagerOpen.value = false;
    closeInspector();
  }
}

function toggleMultiSelectMode() {
  openedViaQuickRightHold.value = false;
  multiSelectMode.value = !multiSelectMode.value;
  if (!multiSelectMode.value && selectedIds.size > 1) {
    const first = selectedIds.values().next().value;
    selectedIds.clear();
    if (first) selectedIds.add(first);
  }
}

function openInspector() {
  openedViaQuickRightHold.value = false;
  paletteOpen.value = false;
  profileManagerOpen.value = false;
  beginInspectorSession();
  inspectorOpen.value = true;
}

function selectProfile(id) {
  if (props.state.activeProfileId === id) return;
  if (props.state.profiles.some((p) => p.id === id)) {
    openedViaQuickRightHold.value = false;
    pushUndoSnapshot();
    props.state.activeProfileId = id;
    clearSelection();
  }
}

function addButtonFromTemplate(tpl) {
  if (!activeProfile.value) return;
  pushUndoSnapshot();
  const placement = computeNewButtonPlacement(activeProfile.value.buttons.length);
  const adjustedTpl = adjustTemplateForPlatform(tpl, props.hostPlatform);
  const btn = createNewButton(
    {
      ...adjustedTpl,
      xPct: placement.xPct,
      yPct: placement.yPct,
    },
    { hostPlatform: props.hostPlatform }
  );
  activeProfile.value.buttons.push(btn);
  selectedIds.clear();
  selectedIds.add(btn.id);
}

function addBlankCustomButton() {
  if (!activeProfile.value) return;
  beginInspectorSession();
  addButtonFromTemplate({
    label: 'Key',
    type: 'key',
    vk: 0x1b,
    trigger: 'tap',
    width: 54,
    height: 42,
  });
  paletteOpen.value = false;
  inspectorOpen.value = true;
  inspectorTab.value = 'action';
}

function toggleLockAll() {
  if (activeButtons.value.length === 0) return;
  pushUndoSnapshot();
  const next = !allButtonsLocked.value;
  for (const b of activeButtons.value) {
    b.locked = next;
  }
}

function toggleSelectedLock() {
  if (!singleSelectedButton.value) return;
  pushUndoSnapshot();
  singleSelectedButton.value.locked = !singleSelectedButton.value.locked;
}

function setBatchLock(locked) {
  if (selectedIds.size === 0) return;
  pushUndoSnapshot();
  for (const b of activeButtons.value) {
    if (selectedIds.has(b.id)) b.locked = locked;
  }
}

function duplicateSelectedButtons() {
  if (!activeProfile.value || selectedIds.size === 0) return;
  pushUndoSnapshot();
  const srcList = activeButtons.value.filter((b) => selectedIds.has(b.id));
  const newIds = [];
  for (const src of srcList) {
    const g = getButtonGeom(src);
    const pos = computeDuplicateOffsetPosition(g.xPct, g.yPct);
    const copy = sanitizeButton({
      ...JSON.parse(JSON.stringify(src)),
      id: createButtonId(),
      locked: false,
      xPct: pos.xPct,
      yPct: pos.yPct,
    });
    if (copy.layouts?.[activeOrientation.value]) {
      copy.layouts[activeOrientation.value] = {
        ...copy.layouts[activeOrientation.value],
        xPct: pos.xPct,
        yPct: pos.yPct,
      };
    }
    activeProfile.value.buttons.push(copy);
    newIds.push(copy.id);
  }
  selectedIds.clear();
  for (const id of newIds) selectedIds.add(id);
}

function deleteSelectedButtons() {
  if (!activeProfile.value || selectedIds.size === 0) return;
  pushUndoSnapshot();
  for (let i = activeProfile.value.buttons.length - 1; i >= 0; i--) {
    if (selectedIds.has(activeProfile.value.buttons[i].id)) {
      activeProfile.value.buttons.splice(i, 1);
    }
  }
  pruneSelection();
}

// Multi-select Alignment, Distribution, Match Size, Nudge & Layer Order
function getSelectedMovable() {
  return activeButtons.value
    .filter((b) => selectedIds.has(b.id))
    .map((b) => ({ ...b, ...getButtonGeom(b) }));
}

function applyButtonPatches(patches) {
  const byId = new Map(activeButtons.value.map((b) => [b.id, b]));
  for (const patch of patches) {
    const target = byId.get(patch.id);
    if (!target) continue;
    applyOrientationLayoutToButton(target, activeOrientation.value, patch);
  }
}

function alignSelected(mode) {
  const list = getSelectedMovable();
  const patches = computeAlignedPositions(list, mode);
  if (patches.length === 0) return;
  pushUndoSnapshot();
  applyButtonPatches(patches);
}

function distributeSelected(axis) {
  const list = getSelectedMovable();
  const patches = computeDistributedPositions(list, axis);
  if (patches.length === 0) return;
  pushUndoSnapshot();
  applyButtonPatches(patches);
}

function matchSizeSelected() {
  const list = getSelectedMovable();
  const patches = computeMatchedSizes(list);
  if (patches.length === 0) return;
  pushUndoSnapshot();
  applyButtonPatches(patches);
}

function nudgeSelected(dx, dy) {
  const list = getSelectedMovable();
  const patches = computeNudgedPositions(list, dx, dy);
  if (patches.length === 0) return;
  pushUndoSnapshot();
  applyButtonPatches(patches);
}

function moveButtonLayer(btn, dir) {
  if (!activeProfile.value) return;
  const arr = activeProfile.value.buttons;
  const idx = arr.findIndex((b) => b.id === btn.id);
  if (idx < 0) return;
  pushUndoSnapshot();
  const [item] = arr.splice(idx, 1);
  if (dir === 'front') arr.push(item);
  else arr.unshift(item);
}

function cycleTriggerMode(btn) {
  pushUndoSnapshot();
  btn.trigger = getNextTriggerMode(btn.type, btn.trigger);
}

// Profile management
function commitProfileRename({ profileId, name }) {
  const target = props.state.profiles.find((p) => p.id === profileId);
  if (!target) return;
  const trimmed = String(name || '').trim().slice(0, 40);
  if (trimmed && trimmed !== target.name) {
    pushUndoSnapshot();
    target.name = trimmed;
  }
}

function createBlankProfile(rawName = '') {
  openedViaQuickRightHold.value = false;
  pushUndoSnapshot();
  const customName = String(rawName || '').trim().slice(0, 40);
  const p = {
    id: createProfileId(),
    name: customName || t('play.custom_default_profile_name', { n: props.state.profiles.length + 1 }),
    builtin: false,
    buttons: [],
  };
  props.state.profiles.push(p);
  props.state.activeProfileId = p.id;
  clearSelection();
  profileManagerOpen.value = false;
  paletteOpen.value = true;
  emit('toast', t('play.custom_profile_created', { name: p.name }));
}

function saveCurrentAsNewProfile(rawName = '') {
  if (!activeProfile.value) return;
  openedViaQuickRightHold.value = false;
  pushUndoSnapshot();
  const customName = String(rawName || '').trim().slice(0, 40);
  const copy = {
    id: createProfileId(),
    name: customName || `${activeProfile.value.name} (${t('play.custom_copy_suffix')})`.slice(0, 40),
    builtin: false,
    buttons: activeProfile.value.buttons.map((b) =>
      sanitizeButton({ ...JSON.parse(JSON.stringify(b)), id: createButtonId() })
    ),
  };
  props.state.profiles.push(copy);
  props.state.activeProfileId = copy.id;
  clearSelection();
  emit('toast', t('play.custom_profile_created', { name: copy.name }));
}

function duplicateProfileById(profileId) {
  const src = props.state.profiles.find((p) => p.id === profileId);
  if (!src) return;
  openedViaQuickRightHold.value = false;
  pushUndoSnapshot();
  const copy = {
    id: createProfileId(),
    name: `${src.name} (${t('play.custom_copy_suffix')})`.slice(0, 40),
    builtin: false,
    buttons: src.buttons.map((b) =>
      sanitizeButton({ ...JSON.parse(JSON.stringify(b)), id: createButtonId() })
    ),
  };
  props.state.profiles.push(copy);
  props.state.activeProfileId = copy.id;
  clearSelection();
  emit('toast', t('play.custom_profile_created', { name: copy.name }));
}

function deleteProfileById(profileId) {
  if (props.state.profiles.length <= 1) return;
  const idx = props.state.profiles.findIndex((p) => p.id === profileId);
  if (idx < 0) return;
  openedViaQuickRightHold.value = false;
  pushUndoSnapshot();
  props.state.profiles.splice(idx, 1);
  if (!props.state.profiles.some((p) => p.id === props.state.activeProfileId)) {
    props.state.activeProfileId = props.state.profiles[0].id;
  }
  clearSelection();
}

function resetPresets() {
  openedViaQuickRightHold.value = false;
  pushUndoSnapshot();
  const builtins = createBuiltinProfiles();
  const customOnly = props.state.profiles.filter((p) => !p.builtin);
  props.state.profiles.splice(0, props.state.profiles.length, ...builtins, ...customOnly);
  props.state.builtinPresetsVersion = BUILTIN_PRESETS_VERSION;
  if (!props.state.profiles.some((p) => p.id === props.state.activeProfileId)) {
    const isTouch =
      typeof window !== 'undefined' && Boolean(window.matchMedia?.('(pointer: coarse)').matches);
    props.state.activeProfileId = getRecommendedProfileId(props.state.profiles, {
      isTouch,
      hostPlatform: props.hostPlatform,
    });
  }
  clearSelection();
  emit('toast', t('play.custom_presets_restored'));
}

// JSON Import / Export modal coordination
function openTransferModal(mode = 'export', targetId = null) {
  openedViaQuickRightHold.value = false;
  profileManagerOpen.value = false;
  paletteOpen.value = false;
  transferModal.mode = mode;
  transferModal.targetId = targetId;
  transferModal.open = true;
  transferModal.openNonce += 1;
}

function onApplyImport({ parsed, importName, importStrategy }) {
  pushUndoSnapshot();
  if (typeof parsed.globalOpacity === 'number' && Number.isFinite(parsed.globalOpacity)) {
    props.state.globalOpacity = Math.round(Math.max(0.25, Math.min(1.0, parsed.globalOpacity)) * 100) / 100;
  }
  if (parsed.profiles.length === 1) {
    const single = parsed.profiles[0];
    const finalName = String(importName || '').trim().slice(0, 40) || single.name;
    if (importStrategy === 'replace' && activeProfile.value) {
      activeProfile.value.name = finalName;
      activeProfile.value.builtin = false;
      activeProfile.value.buttons.splice(
        0,
        activeProfile.value.buttons.length,
        ...single.buttons.map((b) => sanitizeButton({ ...b, id: createButtonId() }))
      );
    } else {
      const added = sanitizeProfile({ ...single, name: finalName, id: createProfileId(), builtin: false });
      props.state.profiles.push(added);
      props.state.activeProfileId = added.id;
    }
    clearSelection();
    transferModal.open = false;
    emit('toast', t('play.custom_imported_single', { name: finalName }));
  } else {
    const addedList = parsed.profiles.map((p) =>
      sanitizeProfile({ ...p, id: createProfileId(), builtin: false })
    );
    props.state.profiles.push(...addedList);
    if (addedList[0]) {
      props.state.activeProfileId = addedList[0].id;
    }
    clearSelection();
    transferModal.open = false;
    emit('toast', t('play.custom_imported_multi', { count: addedList.length }));
  }
}

// Edit-mode global keyboard guard & shortcuts (registered before StreamInputHandler attaches)
function isEditableEl(el) {
  if (!el || !el.tagName) return false;
  const tag = el.tagName.toUpperCase();
  return tag === 'INPUT' || tag === 'TEXTAREA' || tag === 'SELECT' || Boolean(el.isContentEditable);
}

function onEditKeyDown(e) {
  if (!props.editing) {
    if (activeSwitcher.value && !isEditableEl(e.target)) {
      if (e.code === 'Escape') {
        e.preventDefault();
        e.stopImmediatePropagation();
        onSwitcherCancel();
        return;
      }
      if (e.code === 'Enter' || e.code === 'NumpadEnter') {
        e.preventDefault();
        e.stopImmediatePropagation();
        onSwitcherConfirm();
        return;
      }
    }
    return;
  }
  if (isEditableEl(e.target)) return;

  e.preventDefault();
  e.stopImmediatePropagation();

  const mod = e.metaKey || e.ctrlKey;
  if (mod && e.code === 'KeyZ') {
    if (e.shiftKey) redo();
    else undo();
    return;
  }
  if (mod && e.code === 'KeyY') {
    redo();
    return;
  }
  if (e.code === 'Escape') {
    if (transferModal.open) transferModal.open = false;
    else if (profileManagerOpen.value) profileManagerOpen.value = false;
    else if (paletteOpen.value) paletteOpen.value = false;
    else if (inspectorOpen.value) cancelInspector();
    else if (selectedIds.size > 0) clearSelection();
    else cancelEditing();
    return;
  }
  if (selectedIds.size > 0) {
    const step = e.shiftKey ? 2 : 0.5;
    if (e.code === 'ArrowLeft') nudgeSelected(-step, 0);
    else if (e.code === 'ArrowRight') nudgeSelected(step, 0);
    else if (e.code === 'ArrowUp') nudgeSelected(0, -step);
    else if (e.code === 'ArrowDown') nudgeSelected(0, step);
    else if (e.code === 'Delete' || e.code === 'Backspace') deleteSelectedButtons();
  }
}

function onEditKeyUp(e) {
  if (!props.editing) return;
  if (isEditableEl(e.target)) return;
  e.preventDefault();
  e.stopImmediatePropagation();
}

function handleWindowBlur() {
  releaseAllVirtualInputs();
}

function handleVisibilityChange() {
  if (document.hidden) {
    releaseAllVirtualInputs();
  }
}

function onWindowPointerMove(e) {
  if (panelDragSession && panelDragSession.pointerId === e.pointerId) {
    handlePanelDragMove(e);
    return;
  }
  if (rightHoldState && rightHoldState.pointerId === e.pointerId) {
    const dx = e.clientX - rightHoldState.startX;
    const dy = e.clientY - rightHoldState.startY;
    if (Math.hypot(dx, dy) >= 10) {
      clearRightHold();
    }
    return;
  }
  if (!props.editing && runtimeDrags.has(e.pointerId)) {
    handleRuntimeDragMove(e);
  }
}

function onWindowPointerDownCapture(e) {
  if (props.editing || !activeSwitcher.value) return;
  const target = e.target;
  if (
    target instanceof Element &&
    (switcherBarRef.value?.contains(target) ||
      target.closest('.cb-btn, .play-hud, .play-hud-vkeys-bar, .play-drawer, .play-drawer-backdrop'))
  ) {
    switcherOutsidePointer = null;
    return;
  }
  switcherOutsidePointer = {
    id: e.pointerId,
    x: e.clientX,
    y: e.clientY,
  };
}

function onWindowWheelCapture(e) {
  if (props.editing || !props.isStreaming || !activeSwitcher.value) return;
  if (isEditableEl(e.target)) return;
  e.preventDefault();
  e.stopImmediatePropagation();

  const delta = Math.abs(e.deltaY) >= Math.abs(e.deltaX) ? e.deltaY : e.deltaX;
  if (!delta) return;

  const now = Date.now();
  if (now - switcherWheelLastEventAt > 240 || (switcherWheelAccum !== 0 && Math.sign(delta) !== Math.sign(switcherWheelAccum))) {
    switcherWheelAccum = 0;
  }
  switcherWheelLastEventAt = now;
  switcherWheelAccum += delta;

  if (Math.abs(switcherWheelAccum) >= 32 && now - switcherWheelLastStepAt >= 80) {
    const dir = switcherWheelAccum > 0 ? 1 : -1;
    switcherWheelAccum = 0;
    switcherWheelLastStepAt = now;
    onSwitcherStep(dir);
  }
}

function onWindowPointerUp(e) {
  if (
    !props.editing &&
    activeSwitcher.value &&
    switcherOutsidePointer &&
    switcherOutsidePointer.id === e.pointerId
  ) {
    const dx = e.clientX - switcherOutsidePointer.x;
    const dy = e.clientY - switcherOutsidePointer.y;
    switcherOutsidePointer = null;
    if (e.type === 'pointerup' && Math.hypot(dx, dy) < 12) {
      clearSwitcherAutoCommit();
      switcherAutoCommitTimer = setTimeout(() => {
        switcherAutoCommitTimer = null;
        runtimeDispatcher.commitSwitcher();
      }, 45);
    }
  }
  if (panelDragSession && panelDragSession.pointerId === e.pointerId) {
    finishPanelDrag(e);
    return;
  }
  if (rightHoldState && rightHoldState.pointerId === e.pointerId) {
    clearRightHold();
    return;
  }
  if (!props.editing && runtimeDrags.has(e.pointerId)) {
    const rd = runtimeDrags.get(e.pointerId);
    if (rd) {
      pressedIds.delete(rd.btn.id);
      finishRuntimeDrag(rd.btn, e.pointerId, e.type === 'pointercancel');
    }
  }
}

const isOverlayActive = computed(() => Boolean(props.visible || props.editing || activeSwitcher.value));
let globalListenersAttached = false;

function attachGlobalListeners() {
  if (globalListenersAttached || typeof window === 'undefined') return;
  globalListenersAttached = true;
  updateMeasuredViewport();
  window.addEventListener('keydown', onEditKeyDown, { capture: true });
  window.addEventListener('keyup', onEditKeyUp, { capture: true });
  window.addEventListener('pointerdown', onWindowPointerDownCapture, { capture: true });
  window.addEventListener('wheel', onWindowWheelCapture, { capture: true, passive: false });
  window.addEventListener('pointermove', onWindowPointerMove);
  window.addEventListener('pointerup', onWindowPointerUp);
  window.addEventListener('pointercancel', onWindowPointerUp);
  window.addEventListener('resize', updateMeasuredViewport);
  window.addEventListener('orientationchange', updateMeasuredViewport);
  window.visualViewport?.addEventListener('resize', updateMeasuredViewport);
  window.addEventListener('blur', handleWindowBlur);
  document.addEventListener('visibilitychange', handleVisibilityChange);
}

function detachGlobalListeners() {
  if (!globalListenersAttached || typeof window === 'undefined') return;
  globalListenersAttached = false;
  window.removeEventListener('keydown', onEditKeyDown, { capture: true });
  window.removeEventListener('keyup', onEditKeyUp, { capture: true });
  window.removeEventListener('pointerdown', onWindowPointerDownCapture, { capture: true });
  window.removeEventListener('wheel', onWindowWheelCapture, { capture: true });
  window.removeEventListener('pointermove', onWindowPointerMove);
  window.removeEventListener('pointerup', onWindowPointerUp);
  window.removeEventListener('pointercancel', onWindowPointerUp);
  window.removeEventListener('resize', updateMeasuredViewport);
  window.removeEventListener('orientationchange', updateMeasuredViewport);
  window.visualViewport?.removeEventListener('resize', updateMeasuredViewport);
  window.removeEventListener('blur', handleWindowBlur);
  document.removeEventListener('visibilitychange', handleVisibilityChange);
}

watch(
  isOverlayActive,
  (active) => {
    if (active) {
      attachGlobalListeners();
    } else {
      detachGlobalListeners();
    }
  },
  { immediate: true }
);

watch(
  () => props.editing,
  (isEdit, wasEdit) => {
    if (isEdit) {
      initEditModeSession();
    } else if (wasEdit) {
      editOrientationOverride.value = null;
      restoreInspectorFallbackIfUnused();
      pendingInspectBtnId = null;
      pendingOpenAction = null;
      editSessionBaseline = null;
      clearInspectorSession();
      pendingControlUndoSnapshot = null;
      openedViaQuickRightHold.value = false;
      clearRightHold();
      finishPanelDrag();
      clearSelection();
      profileManagerOpen.value = false;
      paletteOpen.value = false;
      inspectorOpen.value = false;
      multiSelectMode.value = false;
      transferModal.open = false;
      dragState.value = null;
      resizeState = null;
      guideX.value = null;
      guideY.value = null;
    }
  },
  { immediate: true }
);

onBeforeUnmount(() => {
  clearFabLongPress();
  clearRightHold();
  clearSwitcherAutoCommit();
  finishPanelDrag();
  clearTimeout(suppressClickTimer);
  detachGlobalListeners();
  releaseAllVirtualInputs();
});

function containsNode(node) {
  return Boolean(rootRef.value && node instanceof Node && rootRef.value.contains(node));
}

function openProfileManager() {
  if (props.editing) {
    profileManagerOpen.value = true;
    paletteOpen.value = false;
    closeInspector();
    transferModal.open = false;
  } else {
    pendingOpenAction = { kind: 'profiles' };
    emit('update:editing', true);
  }
}

function openTransferDialog(mode = 'export') {
  if (props.editing) {
    openTransferModal(mode);
  } else {
    pendingOpenAction = { kind: 'transfer', mode };
    emit('update:editing', true);
  }
}

defineExpose({
  containsNode,
  releaseAllVirtualInputs,
  openProfileManager,
  openTransferDialog,
  startQuickSwitcher,
});
</script>

<style scoped>
.cb-layer {
  position: fixed;
  inset: 0;
  pointer-events: none;
  user-select: none;
  -webkit-user-select: none;
}

.cb-edit-backdrop {
  position: fixed;
  inset: 0;
  z-index: var(--play-z-perf);
  pointer-events: auto;
  touch-action: none;
  background-color: rgba(2, 6, 23, 0.22);
  background-image:
    linear-gradient(to right, rgba(148, 163, 184, 0.08) 1px, transparent 1px),
    linear-gradient(to bottom, rgba(148, 163, 184, 0.08) 1px, transparent 1px);
  background-size: 5vw 5vh;
  cursor: default !important;
}

/* Alignment Guides */
.cb-guide {
  position: fixed;
  pointer-events: none;
  z-index: var(--play-z-guide);
  background: rgba(56, 189, 248, 0.85);
  box-shadow: 0 0 8px rgba(56, 189, 248, 0.65);
}

.cb-guide-v {
  top: 0;
  bottom: 0;
  width: 1px;
}

.cb-guide-h {
  left: 0;
  right: 0;
  height: 1px;
}

/* Individual Virtual Buttons */
.cb-btn {
  position: fixed;
  transform: translate(-50%, -50%);
  pointer-events: auto;
  touch-action: none;
  display: inline-flex;
  align-items: center;
  justify-content: center;
  padding: 0 6px;
  border-style: solid;
  border-color: rgba(255, 255, 255, 0.22);
  background: rgba(15, 23, 42, 0.68);
  color: #f8fafc;
  font-weight: 600;
  line-height: 1;
  backdrop-filter: var(--play-blur-bar);
  -webkit-backdrop-filter: var(--play-blur-bar);
  box-shadow: 0 4px 14px rgba(0, 0, 0, 0.36);
  cursor: pointer !important;
  transition: transform 110ms ease, opacity 140ms ease, background-color 90ms ease, border-color 90ms ease, box-shadow 90ms ease;
  z-index: 1060;
}

.cb-btn-label {
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
  pointer-events: none;
}

.cb-shape-rounded {
  border-radius: 10px;
}

.cb-shape-pill {
  border-radius: 999px;
}

.cb-shape-circle {
  border-radius: 50%;
}

/* Color tones */
.cb-tone-ghost {
  background: rgba(15, 23, 42, 0.16);
  border-color: rgba(255, 255, 255, 0.34);
  backdrop-filter: var(--play-blur-subtle);
  -webkit-backdrop-filter: var(--play-blur-subtle);
  box-shadow: 0 2px 8px rgba(0, 0, 0, 0.2);
}

.cb-tone-blue {
  background: rgba(30, 58, 138, 0.72);
  border-color: rgba(96, 165, 250, 0.45);
}

.cb-tone-green {
  background: rgba(20, 83, 45, 0.72);
  border-color: rgba(74, 222, 128, 0.42);
}

.cb-tone-amber {
  background: rgba(120, 53, 15, 0.74);
  border-color: rgba(251, 191, 36, 0.45);
}

.cb-tone-red {
  background: rgba(127, 29, 29, 0.74);
  border-color: rgba(248, 113, 113, 0.45);
}

/* Pressed / Toggled / Auto-Tap runtime feedback */
.cb-btn-pressed {
  transform: translate(-50%, -50%) scale(0.93);
  background: rgba(59, 130, 246, 0.85) !important;
  border-color: rgba(191, 219, 254, 0.9) !important;
  color: #ffffff;
}

.cb-btn-toggled {
  background: rgba(37, 99, 235, 0.88) !important;
  border-color: rgba(147, 197, 253, 0.95) !important;
  box-shadow: 0 0 0 2px rgba(96, 165, 250, 0.45), 0 4px 16px rgba(37, 99, 235, 0.5);
  color: #ffffff;
}

.cb-btn-autotap {
  background: rgba(13, 148, 136, 0.9) !important;
  border-color: rgba(94, 234, 212, 0.95) !important;
  animation: cb-pulse 0.85s ease-in-out infinite;
}

@keyframes cb-pulse {
  0%, 100% { box-shadow: 0 0 0 1px rgba(45, 212, 191, 0.4); }
  50% { box-shadow: 0 0 0 4px rgba(45, 212, 191, 0.7); }
}

.cb-btn-right-holding {
  border-color: rgba(56, 189, 248, 0.95) !important;
  animation: cb-right-hold 380ms cubic-bezier(0.22, 1, 0.36, 1) forwards;
}

@keyframes cb-right-hold {
  0% {
    box-shadow: 0 0 0 0 rgba(56, 189, 248, 0.75);
  }
  100% {
    box-shadow: 0 0 0 6px rgba(56, 189, 248, 0.45), 0 0 18px rgba(56, 189, 248, 0.55);
  }
}

/* Edit Mode & Runtime Movable button states */
.cb-btn-runtime-movable {
  cursor: grab !important;
}

.cb-btn-editing {
  cursor: grab !important;
  border-style: dashed;
}

.cb-btn-editing.cb-btn-locked {
  cursor: grab !important;
  border-style: solid;
}

.cb-btn-dragging {
  cursor: grabbing !important;
  z-index: 1063;
  transition: none;
  box-shadow: 0 8px 24px rgba(14, 165, 233, 0.45);
}

.cb-btn-selected {
  z-index: 1062;
  border-style: solid;
  border-color: #38bdf8 !important;
  box-shadow: 0 0 0 2px rgba(56, 189, 248, 0.55), 0 6px 18px rgba(0, 0, 0, 0.45);
}

.cb-dot-toggle {
  position: absolute;
  top: 4px;
  right: 4px;
  width: 5px;
  height: 5px;
  border-radius: 50%;
  background: rgba(255, 255, 255, 0.35);
  pointer-events: none;
}

.cb-dot-toggle.active {
  background: #93c5fd;
  box-shadow: 0 0 6px #93c5fd;
}

.cb-dot-toggle.autotap.active {
  background: #5eead4;
  box-shadow: 0 0 6px #5eead4;
}

.cb-badge-lock,
.cb-badge-move {
  position: absolute;
  top: -5px;
  right: -5px;
  width: 16px;
  height: 16px;
  border-radius: 50%;
  background: rgba(15, 23, 42, 0.92);
  display: inline-flex;
  align-items: center;
  justify-content: center;
  pointer-events: none;
}

.cb-badge-lock {
  border: 1px solid rgba(251, 191, 36, 0.75);
  color: #fbbf24;
}

.cb-badge-move {
  border: 1px solid rgba(56, 189, 248, 0.75);
  color: #38bdf8;
}

.cb-resize-handle {
  position: absolute;
  right: -6px;
  bottom: -6px;
  width: 14px;
  height: 14px;
  border-radius: 50%;
  background: #38bdf8;
  border: 2px solid #0f172a;
  cursor: nwse-resize !important;
  touch-action: none;
  box-shadow: 0 2px 6px rgba(0, 0, 0, 0.5);
}

/* VoidLink-style Floating Collapse/Edit Ball */
.cb-fab {
  position: fixed;
  transform: translate(-50%, -50%);
  pointer-events: auto;
  touch-action: none;
  z-index: var(--play-z-fab);
  display: inline-flex;
  align-items: center;
  justify-content: center;
  gap: 4px;
  min-width: 30px;
  height: 30px;
  padding: 0 8px;
  border-radius: var(--play-radius-pill);
  border: 1px solid var(--play-border-strong);
  background: var(--play-surface-bar);
  color: var(--play-text);
  font-size: 11px;
  font-weight: 700;
  backdrop-filter: var(--play-blur-bar);
  -webkit-backdrop-filter: var(--play-blur-bar);
  box-shadow: var(--play-shadow-bar);
  opacity: 0.68;
  cursor: grab !important;
  transition: opacity 150ms ease, background-color 150ms ease, border-color 140ms ease;
}

.cb-fab:hover,
.cb-fab:active {
  opacity: 0.98;
}

.cb-fab-collapsed {
  background: var(--play-accent-bg);
  border-color: var(--play-accent-border);
  color: var(--play-accent-fg);
  opacity: 0.86;
}

.cb-fab-count {
  font-variant-numeric: tabular-nums;
}

/* Active Hold-Modifier Switcher Micro-Bar (Alt+Tab / ⌘Tab) */
.cb-switcher-bar {
  position: fixed;
  pointer-events: auto;
  touch-action: none;
  z-index: var(--play-z-floating);
  display: inline-flex;
  align-items: center;
  gap: 5px;
  padding: 5px 6px;
  border-radius: var(--play-radius-pill);
  border: 1px solid var(--play-accent-border);
  background: var(--play-surface-bar);
  color: var(--play-text);
  backdrop-filter: var(--play-blur-bar);
  -webkit-backdrop-filter: var(--play-blur-bar);
  box-shadow: var(--play-shadow-bar);
  cursor: default !important;
}

/* Invisible hover bridge between trigger button and docked micro-bar so moving across the 8px gap
   neither hides the local cursor nor forwards mousemove to the remote window switcher. */
.cb-switcher-side-left::before,
.cb-switcher-side-right::before,
.cb-switcher-side-above::before,
.cb-switcher-side-below::before {
  content: '';
  position: absolute;
  pointer-events: auto;
  cursor: default !important;
}

.cb-switcher-side-left::before {
  top: -4px;
  bottom: -4px;
  right: -12px;
  width: 12px;
}

.cb-switcher-side-right::before {
  top: -4px;
  bottom: -4px;
  left: -12px;
  width: 12px;
}

.cb-switcher-side-above::before {
  left: -4px;
  right: -4px;
  bottom: -12px;
  height: 12px;
}

.cb-switcher-side-below::before {
  left: -4px;
  right: -4px;
  top: -12px;
  height: 12px;
}

.cb-switcher-badge {
  display: inline-flex;
  align-items: center;
  gap: 6px;
  padding: 0 4px;
  font-size: 12px;
  font-weight: 700;
  color: var(--play-text);
  white-space: nowrap;
  cursor: default !important;
}

.cb-switcher-dot {
  width: 7px;
  height: 7px;
  border-radius: 50%;
  background: var(--play-accent-fg);
  box-shadow: 0 0 8px var(--play-accent-fg);
}

.cb-sw-btn {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  gap: 4px;
  min-width: 30px;
  height: 30px;
  padding: 0 8px;
  border-radius: var(--play-radius-pill);
  border: 1px solid var(--play-border-strong);
  background: rgba(255, 255, 255, 0.08);
  color: var(--play-text);
  font-size: 12px;
  font-weight: 600;
  cursor: pointer !important;
  white-space: nowrap;
  transition: background-color 120ms ease, border-color 120ms ease, transform 80ms ease;
}

.cb-sw-btn:hover {
  background: rgba(255, 255, 255, 0.16);
}

.cb-sw-btn:active {
  transform: scale(0.95);
}

.cb-sw-btn-confirm {
  background: var(--play-accent-bg);
  border-color: var(--play-accent-border);
  color: var(--play-accent-fg);
  padding: 0 11px;
}

.cb-sw-btn-confirm.cb-sw-btn-icon-only {
  padding: 0 8px;
}

.cb-sw-btn-cancel {
  border-color: rgba(239, 68, 68, 0.35);
  color: #fca5a5;
}

@media (max-width: 768px), (pointer: coarse) {
  .cb-resize-handle {
    width: 22px;
    height: 22px;
    right: -10px;
    bottom: -10px;
  }

  .cb-fab {
    min-width: 36px;
    height: 36px;
    padding: 0 10px;
    font-size: 12px;
  }

  .cb-sw-btn {
    min-width: 36px;
    height: 36px;
    padding: 0 10px;
    font-size: 13px;
  }

  .cb-sw-btn-confirm {
    padding: 0 13px;
  }
}
</style>
