<template>
  <div
    v-if="visible"
    ref="rootRef"
    class="cb-layer"
    :class="{ 'cb-layer-editing': editing }"
    @mousedown.stop
    @contextmenu.prevent
    @pointerdown="onBackdropPointerDown"
  >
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

    <!-- Custom On-Screen Buttons -->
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
          'cb-btn-toggled': !editing && toggledIds.has(btn.id),
          'cb-btn-editing': editing,
          'cb-btn-selected': editing && selectedId === btn.id,
          'cb-btn-locked': btn.locked,
          'cb-btn-dragging': editing && dragState?.btnId === btn.id,
        },
      ]"
      :style="buttonStyle(btn)"
      @pointerdown.prevent.stop="onButtonPointerDown(btn, $event)"
      @pointermove.stop="onButtonPointerMove(btn, $event)"
      @pointerup.prevent.stop="onButtonPointerUp(btn, $event)"
      @pointercancel.prevent.stop="onButtonPointerUp(btn, $event)"
      @lostpointercapture="onButtonLostCapture(btn, $event)"
    >
      <span class="cb-btn-label">{{ btn.label }}</span>

      <!-- Trigger / Lock indicators -->
      <span v-if="!editing && btn.trigger === 'toggle'" class="cb-dot-toggle" :class="{ active: toggledIds.has(btn.id) }"></span>
      <span v-if="editing && btn.locked" class="cb-badge-lock" :title="$t('play.custom_locked')">
        <Lock :size="9" />
      </span>

      <!-- Corner resize handle for selected unlocked button in Edit Mode -->
      <span
        v-if="editing && selectedId === btn.id && !btn.locked"
        class="cb-resize-handle"
        :title="$t('play.custom_resize_hint')"
        @pointerdown.prevent.stop="onResizePointerDown(btn, $event)"
        @pointermove.stop="onResizePointerMove($event)"
        @pointerup.prevent.stop="onResizePointerUp($event)"
        @pointercancel.prevent.stop="onResizePointerUp($event)"
      ></span>
    </button>

    <!-- Edit Mode Top Floating Toolbar -->
    <div v-if="editing" class="cb-edit-bar" @pointerdown.stop @click.stop>
      <div class="cb-edit-group">
        <span class="cb-edit-badge">{{ $t('play.custom_edit_mode') }}</span>
        <select
          class="cb-select cb-profile-select"
          :value="state.activeProfileId"
          @change="selectProfile($event.target.value)"
          :title="$t('play.custom_profile')"
        >
          <option v-for="p in state.profiles" :key="p.id" :value="p.id">
            {{ p.name }}
          </option>
        </select>

        <button
          type="button"
          class="cb-tbtn"
          :class="{ active: profileMenuOpen }"
          @click="profileMenuOpen = !profileMenuOpen"
          :title="$t('play.custom_manage_profiles')"
        >
          <FolderCog :size="14" />
        </button>
      </div>

      <span class="cb-bar-sep"></span>

      <div class="cb-edit-group">
        <button type="button" class="cb-tbtn cb-tbtn-accent" @click="addNewButton" :title="$t('play.custom_add_btn')">
          <Plus :size="14" />
          <span class="cb-tbtn-text">{{ $t('play.custom_add_btn') }}</span>
        </button>

        <button
          type="button"
          class="cb-tbtn"
          :class="{ active: state.snapToGrid }"
          @click="state.snapToGrid = !state.snapToGrid"
          :title="$t('play.custom_snap_grid')"
        >
          <Grid3x3 :size="14" />
        </button>

        <button
          type="button"
          class="cb-tbtn"
          :class="{ active: allButtonsLocked }"
          @click="toggleLockAll"
          :title="allButtonsLocked ? $t('play.custom_unlock_all') : $t('play.custom_lock_all')"
        >
          <Lock v-if="allButtonsLocked" :size="14" />
          <Unlock v-else :size="14" />
        </button>

        <button
          type="button"
          class="cb-tbtn"
          @click="openTransferModal('export')"
          :title="$t('play.custom_import_export')"
        >
          <ArrowDownUp :size="14" />
        </button>
      </div>

      <span class="cb-bar-sep"></span>

      <div class="cb-edit-group">
        <label class="cb-opacity-wrap" :title="$t('play.custom_global_opacity')">
          <span class="cb-opacity-label">{{ Math.round(state.globalOpacity * 100) }}%</span>
          <input
            type="range"
            class="cb-range cb-range-sm"
            min="0.25"
            max="1"
            step="0.05"
            v-model.number="state.globalOpacity"
          />
        </label>

        <button type="button" class="cb-tbtn cb-tbtn-done" @click="finishEditing">
          <Check :size="14" />
          <span>{{ $t('play.custom_done_lock') }}</span>
        </button>
      </div>

      <!-- Profile Actions Dropdown -->
      <div v-if="profileMenuOpen" class="cb-profile-popover" @pointerdown.stop>
        <div class="cb-pop-row">
          <input
            type="text"
            class="cb-input"
            v-model="renameBuffer"
            :placeholder="$t('play.custom_profile_name')"
            maxlength="40"
            @keydown.enter.prevent="commitProfileRename"
          />
          <button type="button" class="cb-tbtn" @click="commitProfileRename" :title="$t('play.custom_rename')">
            <Check :size="13" />
          </button>
        </div>
        <div class="cb-pop-actions">
          <button type="button" class="cb-pop-item" @click="createBlankProfile">
            <FilePlus2 :size="13" />
            <span>{{ $t('play.custom_new_profile') }}</span>
          </button>
          <button type="button" class="cb-pop-item" @click="duplicateCurrentProfile">
            <Copy :size="13" />
            <span>{{ $t('play.custom_duplicate_profile') }}</span>
          </button>
          <button type="button" class="cb-pop-item" @click="openTransferModal('import')">
            <Upload :size="13" />
            <span>{{ $t('play.custom_import_json') }}</span>
          </button>
          <button type="button" class="cb-pop-item" @click="openTransferModal('export')">
            <Download :size="13" />
            <span>{{ $t('play.custom_export_json') }}</span>
          </button>
          <button type="button" class="cb-pop-item" @click="resetPresets">
            <RotateCcw :size="13" />
            <span>{{ $t('play.custom_reset_presets') }}</span>
          </button>
          <button
            v-if="state.profiles.length > 1"
            type="button"
            class="cb-pop-item cb-pop-danger"
            @click="deleteCurrentProfile"
          >
            <Trash2 :size="13" />
            <span>{{ $t('play.custom_delete_profile') }}</span>
          </button>
        </div>
      </div>
    </div>

    <!-- Empty-selection Edit Hint -->
    <div v-if="editing && !selectedButton" class="cb-edit-hint" @pointerdown.stop>
      {{ $t('play.custom_edit_hint') }}
    </div>

    <!-- Selected Button Inspector Panel (moves opposite selected button horizontally) -->
    <div
      v-if="editing && selectedButton"
      class="cb-inspector"
      :class="selectedButton.xPct > 52 ? 'cb-inspector-left' : 'cb-inspector-right'"
      @pointerdown.stop
      @click.stop
    >
      <div class="cb-ins-header">
        <div class="cb-ins-title">
          <span>{{ $t('play.custom_btn_settings') }}</span>
          <span class="cb-ins-coords">{{ Math.round(selectedButton.xPct) }}%, {{ Math.round(selectedButton.yPct) }}%</span>
        </div>
        <div class="cb-ins-header-actions">
          <button
            type="button"
            class="cb-tbtn"
            :class="{ active: selectedButton.locked }"
            @click="toggleSelectedLock"
            :title="selectedButton.locked ? $t('play.custom_unlock_btn') : $t('play.custom_lock_btn')"
          >
            <Lock v-if="selectedButton.locked" :size="13" />
            <Unlock v-else :size="13" />
          </button>
          <button type="button" class="cb-tbtn" @click="duplicateSelectedButton" :title="$t('play.custom_duplicate_btn')">
            <Copy :size="13" />
          </button>
          <button
            type="button"
            class="cb-tbtn cb-tbtn-danger"
            :disabled="selectedButton.locked"
            @click="deleteSelectedButton"
            :title="$t('play.custom_delete_btn')"
          >
            <Trash2 :size="13" />
          </button>
          <button type="button" class="cb-tbtn" @click="selectedId = null">
            <X :size="13" />
          </button>
        </div>
      </div>

      <div class="cb-ins-body">
        <!-- Position Mode: Free Move vs Fixed Lock -->
        <div class="cb-ins-row">
          <span class="cb-ins-label">{{ $t('play.custom_position_mode') }}</span>
          <div class="cb-seg">
            <button
              type="button"
              class="cb-seg-btn"
              :class="{ active: !selectedButton.locked }"
              @click="selectedButton.locked = false"
            >
              <Move :size="11" />
              <span>{{ $t('play.custom_free_move') }}</span>
            </button>
            <button
              type="button"
              class="cb-seg-btn"
              :class="{ active: selectedButton.locked }"
              @click="selectedButton.locked = true"
            >
              <Lock :size="11" />
              <span>{{ $t('play.custom_fixed_lock') }}</span>
            </button>
          </div>
        </div>

        <!-- Label -->
        <div class="cb-ins-row">
          <label class="cb-ins-label">{{ $t('play.custom_label') }}</label>
          <input
            type="text"
            class="cb-input"
            v-model="selectedButton.label"
            maxlength="24"
          />
        </div>

        <!-- Action Type -->
        <div class="cb-ins-section">
          <div class="cb-ins-label mb-1">{{ $t('play.custom_action_type') }}</div>
          <div class="cb-seg cb-seg-wrap">
            <button
              v-for="t in ACTION_TYPES"
              :key="t.value"
              type="button"
              class="cb-seg-btn"
              :class="{ active: selectedButton.type === t.value }"
              @click="changeButtonType(selectedButton, t.value)"
            >
              {{ $t(t.labelKey) }}
            </button>
          </div>
        </div>

        <!-- Key / Combo Physical Key Recorder -->
        <div v-if="selectedButton.type === 'key' || selectedButton.type === 'combo'" class="cb-ins-section">
          <div class="cb-ins-label mb-1">{{ $t('play.custom_key_record') }}</div>
          <input
            type="text"
            readonly
            class="cb-input cb-recorder-input"
            :class="{ recording: isRecordingKey }"
            :value="isRecordingKey ? $t('play.custom_key_recording') : currentBindingPreview(selectedButton)"
            @focus="isRecordingKey = true"
            @blur="isRecordingKey = false"
            @keydown.prevent.stop="onRecordKeyDown($event)"
          />
        </div>

        <!-- Modifiers (for combo) -->
        <div v-if="selectedButton.type === 'combo'" class="cb-ins-section">
          <div class="cb-ins-label mb-1">{{ $t('play.custom_modifiers') }}</div>
          <div class="cb-seg">
            <button
              v-for="m in MODIFIER_OPTIONS"
              :key="m.vk"
              type="button"
              class="cb-seg-btn"
              :class="{ active: selectedButton.modifiers.includes(m.vk) }"
              @click="toggleComboModifier(selectedButton, m.vk)"
            >
              {{ m.symbol }}
            </button>
          </div>
        </div>

        <!-- Key Selector (for key & combo) -->
        <div v-if="selectedButton.type === 'key' || selectedButton.type === 'combo'" class="cb-ins-row">
          <label class="cb-ins-label">{{ $t('play.custom_key_code') }}</label>
          <select
            class="cb-select"
            :value="selectedButton.vk"
            @change="onSelectKeyVk(selectedButton, Number($event.target.value))"
          >
            <option v-if="selectedButton.type === 'combo'" :value="0">—</option>
            <optgroup v-for="g in KEY_GROUPS" :key="g.group" :label="g.group">
              <option v-for="k in g.keys" :key="k.vk" :value="k.vk">
                {{ k.label }}
              </option>
            </optgroup>
          </select>
        </div>

        <!-- Mouse Button Selector -->
        <div v-if="selectedButton.type === 'mouse'" class="cb-ins-row">
          <label class="cb-ins-label">{{ $t('play.custom_mouse_btn') }}</label>
          <select
            class="cb-select"
            :value="selectedButton.mouseButton"
            @change="onSelectMouseButton(selectedButton, Number($event.target.value))"
          >
            <option v-for="m in MOUSE_BUTTON_OPTIONS" :key="m.value" :value="m.value">
              {{ m.label }}
            </option>
          </select>
        </div>

        <!-- Scroll Options -->
        <template v-if="selectedButton.type === 'scroll'">
          <div class="cb-ins-row">
            <label class="cb-ins-label">{{ $t('play.custom_scroll_dir') }}</label>
            <select
              class="cb-select"
              :value="selectedButton.scrollDir"
              @change="onSelectScrollDir(selectedButton, $event.target.value)"
            >
              <option v-for="s in SCROLL_DIRECTION_OPTIONS" :key="s.value" :value="s.value">
                {{ s.label }}
              </option>
            </select>
          </div>
          <div class="cb-ins-row">
            <span class="cb-ins-label">{{ $t('play.custom_scroll_step') }}: <strong>{{ selectedButton.scrollStep }}</strong></span>
            <input type="range" class="cb-range" min="1" max="12" step="1" v-model.number="selectedButton.scrollStep" />
          </div>
        </template>

        <!-- Text Snippet -->
        <div v-if="selectedButton.type === 'text'" class="cb-ins-section">
          <label class="cb-ins-label mb-1">{{ $t('play.custom_text_payload') }}</label>
          <input
            type="text"
            class="cb-input"
            v-model="selectedButton.text"
            :placeholder="$t('play.custom_text_placeholder')"
            maxlength="256"
          />
        </div>

        <!-- Client Action Selector -->
        <div v-if="selectedButton.type === 'action'" class="cb-ins-row">
          <label class="cb-ins-label">{{ $t('play.custom_client_action') }}</label>
          <select
            class="cb-select"
            :value="selectedButton.action"
            @change="onSelectClientAction(selectedButton, $event.target.value)"
          >
            <option v-for="a in CLIENT_ACTION_OPTIONS" :key="a.value" :value="a.value">
              {{ $t(a.labelKey) }}
            </option>
          </select>
        </div>

        <!-- Trigger Mode (Tap / Hold / Toggle) -->
        <div v-if="supportsTriggerMode(selectedButton.type)" class="cb-ins-row">
          <span class="cb-ins-label">{{ $t('play.custom_trigger_mode') }}</span>
          <div class="cb-seg">
            <button
              type="button"
              class="cb-seg-btn"
              :class="{ active: selectedButton.trigger === 'tap' }"
              @click="selectedButton.trigger = 'tap'"
            >
              {{ $t('play.custom_trigger_tap') }}
            </button>
            <button
              type="button"
              class="cb-seg-btn"
              :class="{ active: selectedButton.trigger === 'hold' }"
              @click="selectedButton.trigger = 'hold'"
            >
              {{ $t('play.custom_trigger_hold') }}
            </button>
            <button
              v-if="selectedButton.type !== 'scroll'"
              type="button"
              class="cb-seg-btn"
              :class="{ active: selectedButton.trigger === 'toggle' }"
              @click="selectedButton.trigger = 'toggle'"
            >
              {{ $t('play.custom_trigger_toggle') }}
            </button>
          </div>
        </div>

        <!-- Appearance: Shape & Tone -->
        <div class="cb-ins-row">
          <span class="cb-ins-label">{{ $t('play.custom_shape') }}</span>
          <div class="cb-seg">
            <button
              type="button"
              class="cb-seg-btn"
              :class="{ active: selectedButton.shape === 'rounded' }"
              @click="selectedButton.shape = 'rounded'"
            >
              {{ $t('play.custom_shape_rounded') }}
            </button>
            <button
              type="button"
              class="cb-seg-btn"
              :class="{ active: selectedButton.shape === 'pill' }"
              @click="selectedButton.shape = 'pill'"
            >
              {{ $t('play.custom_shape_pill') }}
            </button>
            <button
              type="button"
              class="cb-seg-btn"
              :class="{ active: selectedButton.shape === 'circle' }"
              @click="setCircleShape(selectedButton)"
            >
              {{ $t('play.custom_shape_circle') }}
            </button>
          </div>
        </div>

        <div class="cb-ins-row">
          <span class="cb-ins-label">{{ $t('play.custom_tone') }}</span>
          <div class="cb-tone-dots">
            <button
              v-for="tone in TONE_OPTIONS"
              :key="tone"
              type="button"
              class="cb-tone-dot"
              :class="[`cb-dot-${tone}`, { active: selectedButton.tone === tone }]"
              @click="selectedButton.tone = tone"
            ></button>
          </div>
        </div>

        <!-- Dimensions -->
        <div class="cb-ins-row">
          <span class="cb-ins-label">{{ $t('play.custom_width') }}: <strong>{{ selectedButton.width }}</strong></span>
          <input type="range" class="cb-range" min="32" max="160" step="2" v-model.number="selectedButton.width" />
        </div>
        <div class="cb-ins-row">
          <span class="cb-ins-label">{{ $t('play.custom_height') }}: <strong>{{ selectedButton.height }}</strong></span>
          <input type="range" class="cb-range" min="28" max="110" step="2" v-model.number="selectedButton.height" />
        </div>
        <div class="cb-ins-row">
          <span class="cb-ins-label">{{ $t('play.custom_font_size') }}: <strong>{{ selectedButton.fontSize }}</strong></span>
          <input type="range" class="cb-range" min="10" max="22" step="1" v-model.number="selectedButton.fontSize" />
        </div>
        <div class="cb-ins-row">
          <span class="cb-ins-label">
            {{ $t('play.custom_btn_opacity') }}:
            <strong>{{ selectedButton.opacity === null ? $t('play.custom_inherit') : `${Math.round(selectedButton.opacity * 100)}%` }}</strong>
          </span>
          <div class="d-flex align-items-center gap-1">
            <input
              type="range"
              class="cb-range"
              style="width: 92px"
              min="0.2"
              max="1"
              step="0.05"
              :value="selectedButton.opacity ?? state.globalOpacity"
              @input="selectedButton.opacity = Number($event.target.value)"
            />
            <button
              v-if="selectedButton.opacity !== null"
              type="button"
              class="cb-tbtn"
              @click="selectedButton.opacity = null"
              :title="$t('play.custom_inherit')"
            >
              <RotateCcw :size="11" />
            </button>
          </div>
        </div>
      </div>
    </div>

    <!-- JSON Import / Export Modal -->
    <div v-if="transferModal.open" class="cb-modal-backdrop" @pointerdown.stop @click.stop="transferModal.open = false">
      <div class="cb-modal" @click.stop>
        <div class="cb-ins-header">
          <span class="cb-ins-title">
            {{ transferModal.mode === 'export' ? $t('play.custom_export_json') : $t('play.custom_import_json') }}
          </span>
          <button type="button" class="cb-tbtn" @click="transferModal.open = false">
            <X :size="14" />
          </button>
        </div>
        <div class="cb-modal-body">
          <div class="cb-seg mb-2">
            <button
              type="button"
              class="cb-seg-btn"
              :class="{ active: transferModal.mode === 'export' }"
              @click="openTransferModal('export')"
            >
              {{ $t('play.custom_export_json') }}
            </button>
            <button
              type="button"
              class="cb-seg-btn"
              :class="{ active: transferModal.mode === 'import' }"
              @click="openTransferModal('import')"
            >
              {{ $t('play.custom_import_json') }}
            </button>
          </div>

          <textarea
            class="cb-textarea"
            v-model="transferModal.text"
            :readonly="transferModal.mode === 'export'"
            :placeholder="$t('play.custom_import_placeholder')"
            rows="9"
          ></textarea>

          <div v-if="transferModal.error" class="cb-modal-error">{{ transferModal.error }}</div>

          <div class="cb-modal-footer">
            <template v-if="transferModal.mode === 'export'">
              <button type="button" class="cb-tbtn cb-tbtn-accent" @click="copyExportJson">
                <Copy :size="13" />
                <span>{{ $t('play.custom_copy_json') }}</span>
              </button>
              <button type="button" class="cb-tbtn" @click="downloadExportJson">
                <Download :size="13" />
                <span>{{ $t('play.custom_download_json') }}</span>
              </button>
            </template>
            <template v-else>
              <label class="cb-tbtn" style="margin: 0">
                <Upload :size="13" />
                <span>{{ $t('play.custom_load_file') }}</span>
                <input type="file" accept=".json,application/json" style="display: none" @change="onImportFileChange" />
              </label>
              <button type="button" class="cb-tbtn cb-tbtn-done" @click="commitImportJson">
                <Check :size="13" />
                <span>{{ $t('play.custom_apply_import') }}</span>
              </button>
            </template>
          </div>
        </div>
      </div>
    </div>
  </div>
</template>

<script setup>
import { computed, onBeforeUnmount, onMounted, reactive, ref, watch } from 'vue';
import {
  ArrowDownUp,
  Check,
  Copy,
  Download,
  FilePlus2,
  FolderCog,
  Grid3x3,
  Lock,
  Move,
  Plus,
  RotateCcw,
  Trash2,
  Unlock,
  Upload,
  X,
} from 'lucide-vue-next';
import {
  WHEEL_DELTA,
  codeToWindowsVk,
  encodeKeyboardPacket,
  encodeMouseButtonPacket,
  encodeScrollPacket,
  encodeHScrollPacket,
  encodeUtf8TextPackets,
} from './moonlight_input.js';
import {
  CLIENT_ACTION_OPTIONS,
  KEY_GROUPS,
  MODIFIER_OPTIONS,
  MOUSE_BUTTON_OPTIONS,
  SCROLL_DIRECTION_OPTIONS,
  TONE_OPTIONS,
  createBuiltinProfiles,
  createButtonId,
  createNewButton,
  createProfileId,
  exportProfileJson,
  formatComboLabel,
  modifiersToMask,
  parseImportedProfileJson,
  sanitizeButton,
  vkToShortLabel,
} from './custom_buttons.js';

const ACTION_TYPES = [
  { value: 'key', labelKey: 'play.custom_type_key' },
  { value: 'combo', labelKey: 'play.custom_type_combo' },
  { value: 'mouse', labelKey: 'play.custom_type_mouse' },
  { value: 'scroll', labelKey: 'play.custom_type_scroll' },
  { value: 'text', labelKey: 'play.custom_type_text' },
  { value: 'action', labelKey: 'play.custom_type_action' },
];

const props = defineProps({
  session: { type: Object, default: null },
  state: { type: Object, required: true },
  editing: { type: Boolean, default: false },
  visible: { type: Boolean, default: false },
  isStreaming: { type: Boolean, default: false },
});

const emit = defineEmits(['update:editing', 'client-action', 'toast']);

const rootRef = ref(null);
const selectedId = ref(null);
const profileMenuOpen = ref(false);
const renameBuffer = ref('');
const isRecordingKey = ref(false);
const guideX = ref(null);
const guideY = ref(null);

const transferModal = reactive({
  open: false,
  mode: 'export',
  text: '',
  error: '',
});

// Runtime active state
const pressedIds = reactive(new Set());
const toggledIds = reactive(new Set());
const activePointers = new Map(); // pointerId -> { btn, repeatTimer }
const heldVks = new Set();
const heldMouseButtons = new Set();

// Edit drag & resize state
const dragState = ref(null);
let resizeState = null;

const activeProfile = computed(() => {
  return (
    props.state.profiles.find((p) => p.id === props.state.activeProfileId) ||
    props.state.profiles[0] ||
    null
  );
});

const activeButtons = computed(() => activeProfile.value?.buttons || []);

const selectedButton = computed(() => {
  if (!selectedId.value) return null;
  return activeButtons.value.find((b) => b.id === selectedId.value) || null;
});

const allButtonsLocked = computed(() => {
  return activeButtons.value.length > 0 && activeButtons.value.every((b) => b.locked);
});

watch(
  () => activeProfile.value?.name,
  (name) => {
    renameBuffer.value = name || '';
  },
  { immediate: true }
);

watch(
  () => props.editing,
  (isEdit) => {
    if (isEdit) {
      releaseAllVirtualInputs();
      profileMenuOpen.value = false;
      renameBuffer.value = activeProfile.value?.name || '';
    } else {
      selectedId.value = null;
      profileMenuOpen.value = false;
      transferModal.open = false;
      dragState.value = null;
      resizeState = null;
      guideX.value = null;
      guideY.value = null;
      isRecordingKey.value = false;
    }
  }
);

watch(
  () => props.isStreaming,
  (streaming) => {
    if (!streaming) {
      releaseAllVirtualInputs();
    }
  }
);

function buttonStyle(btn) {
  const op = btn.opacity !== null && btn.opacity !== undefined ? btn.opacity : props.state.globalOpacity;
  return {
    left: `${btn.xPct}%`,
    top: `${btn.yPct}%`,
    width: `${btn.width}px`,
    height: `${btn.height}px`,
    fontSize: `${btn.fontSize || 13}px`,
    opacity: props.editing ? Math.max(0.5, op) : op,
  };
}

function sendBinary(pkt) {
  if (!props.session || !pkt) return;
  try {
    props.session.sendControlBinary(pkt);
  } catch (_) {}
}

function vibrateTap() {
  if (typeof navigator !== 'undefined' && typeof navigator.vibrate === 'function') {
    try {
      navigator.vibrate(8);
    } catch (_) {}
  }
}

function getActiveToggledModMask() {
  const modVks = [];
  for (const id of toggledIds) {
    const b = activeButtons.value.find((item) => item.id === id);
    if (!b) continue;
    if (b.type === 'key' && MODIFIER_OPTIONS.some((m) => m.vk === b.vk)) {
      modVks.push(b.vk);
    } else if (b.type === 'combo') {
      modVks.push(...b.modifiers);
    }
  }
  return modifiersToMask(modVks);
}

function dispatchScroll(btn) {
  const step = Math.max(1, Number(btn.scrollStep) || 3);
  if (btn.scrollDir === 'up') {
    sendBinary(encodeScrollPacket(step * WHEEL_DELTA));
  } else if (btn.scrollDir === 'down') {
    sendBinary(encodeScrollPacket(-step * WHEEL_DELTA));
  } else if (btn.scrollDir === 'right') {
    sendBinary(encodeHScrollPacket(step * WHEEL_DELTA));
  } else if (btn.scrollDir === 'left') {
    sendBinary(encodeHScrollPacket(-step * WHEEL_DELTA));
  }
}

function setKeyDown(vk, down, modMask = 0) {
  if (!vk) return;
  if (down) {
    heldVks.add(vk);
  } else {
    heldVks.delete(vk);
  }
  sendBinary(encodeKeyboardPacket(vk, Boolean(down), modMask, 0));
}

function setMouseDown(mouseButton, down) {
  if (!mouseButton) return;
  if (down) {
    heldMouseButtons.add(mouseButton);
  } else {
    heldMouseButtons.delete(mouseButton);
  }
  sendBinary(encodeMouseButtonPacket(mouseButton, Boolean(down)));
}

function triggerButtonDown(btn, pointerId) {
  vibrateTap();

  if (btn.type === 'action') {
    emit('client-action', btn.action);
    return;
  }

  if (btn.type === 'text') {
    if (btn.text) {
      const packets = encodeUtf8TextPackets(btn.text);
      for (const pkt of packets) sendBinary(pkt);
    }
    return;
  }

  if (btn.type === 'scroll') {
    dispatchScroll(btn);
    if (btn.trigger === 'hold') {
      const timer = setInterval(() => dispatchScroll(btn), 115);
      activePointers.set(pointerId, { btn, repeatTimer: timer });
    }
    return;
  }

  if (btn.type === 'key') {
    const activeModMask = getActiveToggledModMask();
    if (btn.trigger === 'toggle') {
      const next = !toggledIds.has(btn.id);
      if (next) {
        toggledIds.add(btn.id);
        setKeyDown(btn.vk, true, activeModMask);
      } else {
        toggledIds.delete(btn.id);
        setKeyDown(btn.vk, false, 0);
      }
    } else if (btn.trigger === 'hold') {
      activePointers.set(pointerId, { btn, repeatTimer: null });
      setKeyDown(btn.vk, true, activeModMask);
    } else {
      sendBinary(encodeKeyboardPacket(btn.vk, true, activeModMask, 0));
      sendBinary(encodeKeyboardPacket(btn.vk, false, 0, 0));
    }
    return;
  }

  if (btn.type === 'combo') {
    const mask = modifiersToMask(btn.modifiers) | getActiveToggledModMask();
    if (btn.trigger === 'toggle') {
      const next = !toggledIds.has(btn.id);
      if (next) {
        toggledIds.add(btn.id);
        for (const mvk of btn.modifiers) setKeyDown(mvk, true, mask);
        if (btn.vk) setKeyDown(btn.vk, true, mask);
      } else {
        toggledIds.delete(btn.id);
        if (btn.vk) setKeyDown(btn.vk, false, 0);
        for (let i = btn.modifiers.length - 1; i >= 0; i--) {
          setKeyDown(btn.modifiers[i], false, 0);
        }
      }
    } else if (btn.trigger === 'hold') {
      activePointers.set(pointerId, { btn, repeatTimer: null });
      for (const mvk of btn.modifiers) setKeyDown(mvk, true, mask);
      if (btn.vk) setKeyDown(btn.vk, true, mask);
    } else {
      for (const mvk of btn.modifiers) {
        sendBinary(encodeKeyboardPacket(mvk, true, mask, 0));
      }
      if (btn.vk) {
        sendBinary(encodeKeyboardPacket(btn.vk, true, mask, 0));
        sendBinary(encodeKeyboardPacket(btn.vk, false, mask, 0));
      }
      for (let i = btn.modifiers.length - 1; i >= 0; i--) {
        sendBinary(encodeKeyboardPacket(btn.modifiers[i], false, 0, 0));
      }
    }
    return;
  }

  if (btn.type === 'mouse') {
    if (btn.trigger === 'toggle') {
      const next = !toggledIds.has(btn.id);
      if (next) {
        toggledIds.add(btn.id);
        setMouseDown(btn.mouseButton, true);
      } else {
        toggledIds.delete(btn.id);
        setMouseDown(btn.mouseButton, false);
      }
    } else if (btn.trigger === 'hold') {
      activePointers.set(pointerId, { btn, repeatTimer: null });
      setMouseDown(btn.mouseButton, true);
    } else {
      sendBinary(encodeMouseButtonPacket(btn.mouseButton, true));
      sendBinary(encodeMouseButtonPacket(btn.mouseButton, false));
    }
  }
}

function triggerButtonUp(pointerId) {
  const entry = activePointers.get(pointerId);
  if (!entry) return;
  activePointers.delete(pointerId);

  if (entry.repeatTimer) {
    clearInterval(entry.repeatTimer);
  }

  const { btn } = entry;
  if (btn.type === 'key' && btn.trigger === 'hold') {
    setKeyDown(btn.vk, false, 0);
  } else if (btn.type === 'combo' && btn.trigger === 'hold') {
    if (btn.vk) setKeyDown(btn.vk, false, 0);
    for (let i = btn.modifiers.length - 1; i >= 0; i--) {
      setKeyDown(btn.modifiers[i], false, 0);
    }
  } else if (btn.type === 'mouse' && btn.trigger === 'hold') {
    setMouseDown(btn.mouseButton, false);
  }
}

function releaseAllVirtualInputs() {
  for (const [, entry] of activePointers.entries()) {
    if (entry.repeatTimer) clearInterval(entry.repeatTimer);
  }
  activePointers.clear();
  pressedIds.clear();
  toggledIds.clear();

  for (const vk of heldVks) {
    sendBinary(encodeKeyboardPacket(vk, false, 0, 0));
  }
  heldVks.clear();

  for (const mb of heldMouseButtons) {
    sendBinary(encodeMouseButtonPacket(mb, false));
  }
  heldMouseButtons.clear();
}

// Button pointer handlers (split cleanly between Runtime vs Edit Mode)
function onButtonPointerDown(btn, e) {
  if (props.editing) {
    profileMenuOpen.value = false;
    selectedId.value = btn.id;
    if (btn.locked) {
      emit('toast', '🔒 Locked — unlock to move');
      return;
    }
    try {
      e.currentTarget?.setPointerCapture?.(e.pointerId);
    } catch (_) {}
    dragState.value = {
      btnId: btn.id,
      pointerId: e.pointerId,
      startClientX: e.clientX,
      startClientY: e.clientY,
      origXPct: btn.xPct,
      origYPct: btn.yPct,
    };
    return;
  }

  // Runtime mode
  try {
    e.currentTarget?.setPointerCapture?.(e.pointerId);
  } catch (_) {}
  pressedIds.add(btn.id);
  triggerButtonDown(btn, e.pointerId);
}

function onButtonPointerMove(btn, e) {
  if (!props.editing || !dragState.value) return;
  if (dragState.value.btnId !== btn.id || dragState.value.pointerId !== e.pointerId) return;

  const vw = window.innerWidth || 1;
  const vh = window.innerHeight || 1;
  let nextX = dragState.value.origXPct + ((e.clientX - dragState.value.startClientX) / vw) * 100;
  let nextY = dragState.value.origYPct + ((e.clientY - dragState.value.startClientY) / vh) * 100;

  nextX = Math.max(2, Math.min(98, nextX));
  nextY = Math.max(6, Math.min(96, nextY));

  let snappedGuideX = null;
  let snappedGuideY = null;

  if (props.state.snapToGrid) {
    // Snap to viewport center or sibling button centers first (VoidLink-style alignment guides)
    const snapTol = 1.4;
    if (Math.abs(nextX - 50) <= snapTol) {
      nextX = 50;
      snappedGuideX = 50;
    }
    if (Math.abs(nextY - 50) <= snapTol) {
      nextY = 50;
      snappedGuideY = 50;
    }

    for (const other of activeButtons.value) {
      if (other.id === btn.id) continue;
      if (snappedGuideX === null && Math.abs(nextX - other.xPct) <= snapTol) {
        nextX = other.xPct;
        snappedGuideX = other.xPct;
      }
      if (snappedGuideY === null && Math.abs(nextY - other.yPct) <= snapTol) {
        nextY = other.yPct;
        snappedGuideY = other.yPct;
      }
    }

    // Fallback to clean 1% grid step
    if (snappedGuideX === null) nextX = Math.round(nextX);
    if (snappedGuideY === null) nextY = Math.round(nextY);
  } else {
    nextX = Math.round(nextX * 10) / 10;
    nextY = Math.round(nextY * 10) / 10;
  }

  guideX.value = snappedGuideX;
  guideY.value = snappedGuideY;
  btn.xPct = nextX;
  btn.yPct = nextY;
}

function onButtonPointerUp(btn, e) {
  if (props.editing) {
    if (dragState.value && dragState.value.pointerId === e.pointerId) {
      dragState.value = null;
      guideX.value = null;
      guideY.value = null;
    }
    return;
  }

  pressedIds.delete(btn.id);
  triggerButtonUp(e.pointerId);
}

function onButtonLostCapture(btn, e) {
  if (props.editing) {
    if (dragState.value && dragState.value.pointerId === e.pointerId) {
      dragState.value = null;
      guideX.value = null;
      guideY.value = null;
    }
    return;
  }

  pressedIds.delete(btn.id);
  triggerButtonUp(e.pointerId);
}

function onBackdropPointerDown() {
  if (!props.editing) return;
  selectedId.value = null;
  profileMenuOpen.value = false;
}

// Corner drag resize
function onResizePointerDown(btn, e) {
  if (btn.locked) return;
  try {
    e.currentTarget?.setPointerCapture?.(e.pointerId);
  } catch (_) {}
  resizeState = {
    btn,
    pointerId: e.pointerId,
    startX: e.clientX,
    startY: e.clientY,
    origW: btn.width,
    origH: btn.height,
  };
}

function onResizePointerMove(e) {
  if (!resizeState || resizeState.pointerId !== e.pointerId) return;
  const dw = (e.clientX - resizeState.startX) * 2;
  const dh = (e.clientY - resizeState.startY) * 2;
  const nextW = Math.round(Math.max(32, Math.min(160, resizeState.origW + dw)) / 2) * 2;
  const nextH = Math.round(Math.max(28, Math.min(110, resizeState.origH + dh)) / 2) * 2;
  if (resizeState.btn.shape === 'circle') {
    const size = Math.max(36, Math.min(110, Math.max(nextW, nextH)));
    resizeState.btn.width = size;
    resizeState.btn.height = size;
  } else {
    resizeState.btn.width = nextW;
    resizeState.btn.height = nextH;
  }
}

function onResizePointerUp(e) {
  if (resizeState && resizeState.pointerId === e.pointerId) {
    resizeState = null;
  }
}

// Edit Mode toolbar & inspector actions
function finishEditing() {
  emit('update:editing', false);
}

function selectProfile(id) {
  if (props.state.profiles.some((p) => p.id === id)) {
    props.state.activeProfileId = id;
    selectedId.value = null;
  }
}

function addNewButton() {
  if (!activeProfile.value) return;
  const count = activeProfile.value.buttons.length;
  const offsetX = ((count % 5) - 2) * 6;
  const offsetY = (Math.floor(count / 5) % 3) * 6 - 4;
  const btn = createNewButton({
    xPct: Math.max(10, Math.min(90, 50 + offsetX)),
    yPct: Math.max(16, Math.min(86, 46 + offsetY)),
  });
  activeProfile.value.buttons.push(btn);
  selectedId.value = btn.id;
}

function toggleLockAll() {
  const next = !allButtonsLocked.value;
  for (const b of activeButtons.value) {
    b.locked = next;
  }
}

function toggleSelectedLock() {
  if (!selectedButton.value) return;
  selectedButton.value.locked = !selectedButton.value.locked;
}

function duplicateSelectedButton() {
  if (!activeProfile.value || !selectedButton.value) return;
  const src = selectedButton.value;
  const copy = sanitizeButton({
    ...src,
    id: createButtonId(),
    locked: false,
    xPct: Math.min(95, src.xPct + 5),
    yPct: Math.min(92, src.yPct + 5),
  });
  activeProfile.value.buttons.push(copy);
  selectedId.value = copy.id;
}

function deleteSelectedButton() {
  if (!activeProfile.value || !selectedButton.value || selectedButton.value.locked) return;
  const idx = activeProfile.value.buttons.findIndex((b) => b.id === selectedButton.value.id);
  if (idx >= 0) {
    activeProfile.value.buttons.splice(idx, 1);
    selectedId.value = null;
  }
}

function supportsTriggerMode(type) {
  return type === 'key' || type === 'combo' || type === 'mouse' || type === 'scroll';
}

function changeButtonType(btn, nextType) {
  btn.type = nextType;
  if (nextType === 'key') {
    if (!btn.vk) btn.vk = 0x1b;
    btn.label = vkToShortLabel(btn.vk);
  } else if (nextType === 'combo') {
    if (!btn.modifiers.length) btn.modifiers = [0x5b];
    if (!btn.vk) btn.vk = 0x43;
    btn.trigger = 'tap';
    btn.label = formatComboLabel(btn.modifiers, btn.vk);
  } else if (nextType === 'mouse') {
    btn.trigger = btn.mouseButton === 1 ? 'hold' : 'tap';
    btn.label = MOUSE_BUTTON_OPTIONS.find((m) => m.value === btn.mouseButton)?.shortLabel || 'L';
  } else if (nextType === 'scroll') {
    btn.trigger = 'tap';
    btn.label = SCROLL_DIRECTION_OPTIONS.find((s) => s.value === btn.scrollDir)?.shortLabel || '↓滚轮';
  } else if (nextType === 'text') {
    btn.trigger = 'tap';
    if (!btn.label || btn.label.length <= 2) btn.label = 'Txt';
  } else if (nextType === 'action') {
    btn.trigger = 'tap';
    btn.label = CLIENT_ACTION_OPTIONS.find((a) => a.value === btn.action)?.defaultLabel || '⌨';
  }
}

function toggleComboModifier(btn, modVk) {
  const idx = btn.modifiers.indexOf(modVk);
  if (idx >= 0) {
    btn.modifiers.splice(idx, 1);
  } else {
    btn.modifiers.push(modVk);
  }
  btn.label = formatComboLabel(btn.modifiers, btn.vk);
}

function onSelectKeyVk(btn, vk) {
  btn.vk = vk;
  btn.label = btn.type === 'combo' ? formatComboLabel(btn.modifiers, btn.vk) : vkToShortLabel(btn.vk);
}

function onSelectMouseButton(btn, mb) {
  btn.mouseButton = mb;
  btn.label = MOUSE_BUTTON_OPTIONS.find((m) => m.value === mb)?.shortLabel || 'L';
}

function onSelectScrollDir(btn, dir) {
  btn.scrollDir = dir;
  btn.label = SCROLL_DIRECTION_OPTIONS.find((s) => s.value === dir)?.shortLabel || '↓滚轮';
}

function onSelectClientAction(btn, action) {
  btn.action = action;
  btn.label = CLIENT_ACTION_OPTIONS.find((a) => a.value === action)?.defaultLabel || 'Act';
}

function setCircleShape(btn) {
  btn.shape = 'circle';
  const size = Math.max(36, Math.min(110, Math.round((btn.width + btn.height) / 2)));
  btn.width = size;
  btn.height = size;
}

function currentBindingPreview(btn) {
  if (btn.type === 'combo') {
    return formatComboLabel(btn.modifiers, btn.vk);
  }
  return vkToShortLabel(btn.vk);
}

function onRecordKeyDown(e) {
  const btn = selectedButton.value;
  if (!btn) return;
  const vk = codeToWindowsVk(e.code);
  if (!vk) return;

  const isModKey = [0x5b, 0x5c, 0xa0, 0xa1, 0xa2, 0xa3, 0xa4, 0xa5].includes(vk);

  if (btn.type === 'key') {
    btn.vk = vk;
    btn.label = vkToShortLabel(vk);
    isRecordingKey.value = false;
    e.target?.blur?.();
    return;
  }

  // Combo recording: wait for a non-modifier main key (or record modifiers if user presses them)
  const mods = [];
  if (e.metaKey) mods.push(0x5b);
  if (e.ctrlKey) mods.push(0xa2);
  if (e.altKey) mods.push(0xa4);
  if (e.shiftKey) mods.push(0xa0);

  if (!isModKey) {
    btn.modifiers = mods;
    btn.vk = vk;
    btn.label = formatComboLabel(btn.modifiers, btn.vk);
    isRecordingKey.value = false;
    e.target?.blur?.();
  } else if (mods.length > 0) {
    btn.modifiers = mods;
    btn.label = formatComboLabel(btn.modifiers, btn.vk);
  }
}

// Profile management
function commitProfileRename() {
  if (!activeProfile.value) return;
  const trimmed = renameBuffer.value.trim();
  if (trimmed) {
    activeProfile.value.name = trimmed.slice(0, 40);
    profileMenuOpen.value = false;
  }
}

function createBlankProfile() {
  const p = {
    id: createProfileId(),
    name: `Custom ${props.state.profiles.length + 1}`,
    builtin: false,
    buttons: [],
  };
  props.state.profiles.push(p);
  props.state.activeProfileId = p.id;
  selectedId.value = null;
  profileMenuOpen.value = false;
}

function duplicateCurrentProfile() {
  if (!activeProfile.value) return;
  const copy = {
    id: createProfileId(),
    name: `${activeProfile.value.name} (Copy)`.slice(0, 40),
    builtin: false,
    buttons: activeProfile.value.buttons.map((b) =>
      sanitizeButton({ ...b, id: createButtonId() })
    ),
  };
  props.state.profiles.push(copy);
  props.state.activeProfileId = copy.id;
  selectedId.value = null;
  profileMenuOpen.value = false;
}

function deleteCurrentProfile() {
  if (props.state.profiles.length <= 1 || !activeProfile.value) return;
  const idx = props.state.profiles.findIndex((p) => p.id === activeProfile.value.id);
  if (idx >= 0) {
    props.state.profiles.splice(idx, 1);
    props.state.activeProfileId = props.state.profiles[0].id;
    selectedId.value = null;
    profileMenuOpen.value = false;
  }
}

function resetPresets() {
  const builtins = createBuiltinProfiles();
  const customOnly = props.state.profiles.filter((p) => !p.builtin);
  props.state.profiles.splice(0, props.state.profiles.length, ...builtins, ...customOnly);
  if (!props.state.profiles.some((p) => p.id === props.state.activeProfileId)) {
    props.state.activeProfileId = builtins[0].id;
  }
  selectedId.value = null;
  profileMenuOpen.value = false;
  emit('toast', 'Presets restored');
}

// JSON Import / Export
function openTransferModal(mode) {
  profileMenuOpen.value = false;
  transferModal.open = true;
  transferModal.mode = mode;
  transferModal.error = '';
  if (mode === 'export' && activeProfile.value) {
    transferModal.text = exportProfileJson(activeProfile.value);
  } else {
    transferModal.text = '';
  }
}

async function copyExportJson() {
  try {
    await navigator.clipboard.writeText(transferModal.text);
    emit('toast', 'Layout JSON copied');
  } catch (_) {
    transferModal.error = 'Clipboard write unavailable';
  }
}

function downloadExportJson() {
  const safeName = (activeProfile.value?.name || 'lumen-layout').replace(/[^\w\u4e00-\u9fa5-]+/g, '_');
  const blob = new Blob([transferModal.text], { type: 'application/json' });
  const url = URL.createObjectURL(blob);
  const a = document.createElement('a');
  a.href = url;
  a.download = `${safeName}.json`;
  a.click();
  URL.revokeObjectURL(url);
}

function onImportFileChange(e) {
  const file = e.target.files?.[0];
  if (!file) return;
  const reader = new FileReader();
  reader.onload = () => {
    transferModal.text = String(reader.result || '');
    transferModal.error = '';
  };
  reader.readAsText(file);
  e.target.value = '';
}

function commitImportJson() {
  try {
    const imported = parseImportedProfileJson(transferModal.text);
    props.state.profiles.push(imported);
    props.state.activeProfileId = imported.id;
    selectedId.value = null;
    transferModal.open = false;
    emit('toast', `Imported: ${imported.name}`);
  } catch (err) {
    transferModal.error = err?.message || 'Invalid JSON';
  }
}

function handleWindowBlur() {
  releaseAllVirtualInputs();
}

function handleVisibilityChange() {
  if (document.hidden) {
    releaseAllVirtualInputs();
  }
}

onMounted(() => {
  window.addEventListener('blur', handleWindowBlur);
  document.addEventListener('visibilitychange', handleVisibilityChange);
});

onBeforeUnmount(() => {
  window.removeEventListener('blur', handleWindowBlur);
  document.removeEventListener('visibilitychange', handleVisibilityChange);
  releaseAllVirtualInputs();
});

function containsNode(node) {
  return Boolean(rootRef.value && node instanceof Node && rootRef.value.contains(node));
}

defineExpose({
  containsNode,
  releaseAllVirtualInputs,
});
</script>

<style scoped>
.cb-layer {
  position: fixed;
  inset: 0;
  z-index: 1058;
  pointer-events: none;
  user-select: none;
  -webkit-user-select: none;
}

.cb-layer-editing {
  pointer-events: auto;
  background-color: rgba(2, 6, 23, 0.34);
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
  z-index: 1059;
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
  border: 1px solid rgba(255, 255, 255, 0.22);
  background: rgba(15, 23, 42, 0.68);
  color: #f8fafc;
  font-weight: 600;
  line-height: 1;
  backdrop-filter: blur(10px);
  -webkit-backdrop-filter: blur(10px);
  box-shadow: 0 4px 14px rgba(0, 0, 0, 0.36);
  cursor: pointer !important;
  transition: transform 70ms ease, background-color 90ms ease, border-color 90ms ease, box-shadow 90ms ease;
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

/* Pressed / Toggled runtime feedback */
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

/* Edit Mode button states */
.cb-btn-editing {
  cursor: grab !important;
  border-style: dashed;
}

.cb-btn-editing.cb-btn-locked {
  cursor: not-allowed !important;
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

.cb-badge-lock {
  position: absolute;
  top: -5px;
  right: -5px;
  width: 16px;
  height: 16px;
  border-radius: 50%;
  background: rgba(15, 23, 42, 0.92);
  border: 1px solid rgba(251, 191, 36, 0.75);
  color: #fbbf24;
  display: inline-flex;
  align-items: center;
  justify-content: center;
  pointer-events: none;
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

/* Edit Mode Top Floating Toolbar */
.cb-edit-bar {
  position: fixed;
  top: max(46px, calc(env(safe-area-inset-top) + 42px));
  left: 50%;
  transform: translateX(-50%);
  z-index: 1066;
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  justify-content: center;
  gap: 6px;
  padding: 5px 10px;
  max-width: calc(100vw - 16px);
  border-radius: 14px;
  background: rgba(15, 23, 42, 0.92);
  border: 1px solid rgba(56, 189, 248, 0.38);
  backdrop-filter: blur(12px);
  -webkit-backdrop-filter: blur(12px);
  box-shadow: 0 10px 30px rgba(0, 0, 0, 0.55);
  color: #f8fafc;
  font-size: 12px;
}

.cb-edit-group {
  display: inline-flex;
  align-items: center;
  gap: 5px;
}

.cb-edit-badge {
  font-size: 10px;
  font-weight: 700;
  letter-spacing: 0.03em;
  padding: 2px 6px;
  border-radius: 6px;
  background: rgba(56, 189, 248, 0.22);
  color: #7dd3fc;
  white-space: nowrap;
}

.cb-bar-sep {
  width: 1px;
  height: 16px;
  background: rgba(255, 255, 255, 0.14);
}

.cb-tbtn {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  gap: 4px;
  height: 27px;
  min-width: 27px;
  padding: 0 7px;
  border-radius: 8px;
  border: 1px solid rgba(255, 255, 255, 0.14);
  background: rgba(255, 255, 255, 0.08);
  color: #f1f5f9;
  font-size: 11px;
  font-weight: 600;
  cursor: pointer !important;
  transition: background-color 120ms ease, border-color 120ms ease;
}

.cb-tbtn:hover {
  background: rgba(255, 255, 255, 0.18);
}

.cb-tbtn.active {
  background: rgba(56, 189, 248, 0.28);
  border-color: rgba(125, 211, 252, 0.7);
  color: #e0f2fe;
}

.cb-tbtn:disabled {
  opacity: 0.4;
  cursor: not-allowed !important;
}

.cb-tbtn-accent {
  background: rgba(37, 99, 235, 0.75);
  border-color: rgba(147, 197, 253, 0.5);
  color: #ffffff;
}

.cb-tbtn-done {
  background: rgba(22, 163, 74, 0.85);
  border-color: rgba(134, 239, 172, 0.55);
  color: #ffffff;
}

.cb-tbtn-danger {
  color: #fca5a5;
}

.cb-tbtn-danger:hover:not(:disabled) {
  background: rgba(220, 38, 38, 0.7);
  color: #ffffff;
}

.cb-opacity-wrap {
  display: inline-flex;
  align-items: center;
  gap: 5px;
  margin: 0;
}

.cb-opacity-label {
  font-size: 10px;
  color: #cbd5e1;
  min-width: 28px;
  text-align: right;
}

.cb-select,
.cb-input {
  height: 27px;
  padding: 0 8px;
  border-radius: 7px;
  border: 1px solid rgba(255, 255, 255, 0.16);
  background: rgba(30, 41, 59, 0.92);
  color: #f8fafc;
  font-size: 11px;
  outline: none;
}

.cb-select:focus,
.cb-input:focus {
  border-color: #38bdf8;
}

.cb-profile-select {
  max-width: 130px;
}

.cb-range {
  width: 110px;
  accent-color: #38bdf8;
  cursor: pointer !important;
}

.cb-range-sm {
  width: 68px;
}

/* Profile Popover */
.cb-profile-popover {
  position: absolute;
  top: calc(100% + 8px);
  left: 8px;
  width: 230px;
  padding: 10px;
  border-radius: 12px;
  background: rgba(15, 23, 42, 0.96);
  border: 1px solid rgba(255, 255, 255, 0.16);
  box-shadow: 0 12px 32px rgba(0, 0, 0, 0.6);
  z-index: 1068;
}

.cb-pop-row {
  display: flex;
  gap: 5px;
  margin-bottom: 8px;
}

.cb-pop-row .cb-input {
  flex: 1;
  min-width: 0;
}

.cb-pop-actions {
  display: flex;
  flex-direction: column;
  gap: 3px;
}

.cb-pop-item {
  display: flex;
  align-items: center;
  gap: 8px;
  width: 100%;
  padding: 6px 8px;
  border: none;
  border-radius: 7px;
  background: transparent;
  color: #e2e8f0;
  font-size: 12px;
  text-align: left;
  cursor: pointer !important;
}

.cb-pop-item:hover {
  background: rgba(255, 255, 255, 0.1);
}

.cb-pop-danger {
  color: #fca5a5;
}

.cb-pop-danger:hover {
  background: rgba(220, 38, 38, 0.35);
}

/* Bottom Edit Hint */
.cb-edit-hint {
  position: fixed;
  bottom: max(14px, env(safe-area-inset-bottom));
  left: 50%;
  transform: translateX(-50%);
  z-index: 1065;
  padding: 5px 12px;
  border-radius: 999px;
  background: rgba(15, 23, 42, 0.85);
  border: 1px solid rgba(255, 255, 255, 0.14);
  color: #cbd5e1;
  font-size: 11px;
  white-space: nowrap;
  max-width: calc(100vw - 24px);
  overflow: hidden;
  text-overflow: ellipsis;
}

/* Inspector Panel */
.cb-inspector {
  position: fixed;
  bottom: max(12px, env(safe-area-inset-bottom));
  width: min(296px, calc(100vw - 20px));
  max-height: calc(100vh - 125px);
  display: flex;
  flex-direction: column;
  border-radius: 14px;
  background: rgba(15, 23, 42, 0.94);
  border: 1px solid rgba(255, 255, 255, 0.16);
  backdrop-filter: blur(14px);
  -webkit-backdrop-filter: blur(14px);
  box-shadow: 0 14px 36px rgba(0, 0, 0, 0.6);
  color: #f8fafc;
  z-index: 1066;
  overflow: hidden;
}

.cb-inspector-right {
  right: max(10px, env(safe-area-inset-right));
}

.cb-inspector-left {
  left: max(10px, env(safe-area-inset-left));
}

.cb-ins-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
  padding: 8px 10px;
  border-bottom: 1px solid rgba(255, 255, 255, 0.1);
}

.cb-ins-title {
  display: flex;
  align-items: center;
  gap: 6px;
  font-size: 12px;
  font-weight: 700;
}

.cb-ins-coords {
  font-size: 10px;
  font-weight: 500;
  color: #94a3b8;
  font-variant-numeric: tabular-nums;
}

.cb-ins-header-actions {
  display: inline-flex;
  align-items: center;
  gap: 4px;
}

.cb-ins-body {
  padding: 10px;
  overflow-y: auto;
  display: flex;
  flex-direction: column;
  gap: 8px;
  font-size: 11px;
}

.cb-ins-row {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
}

.cb-ins-row .cb-input,
.cb-ins-row .cb-select {
  width: 145px;
}

.cb-ins-section {
  display: flex;
  flex-direction: column;
}

.cb-ins-section .cb-input {
  width: 100%;
}

.cb-ins-label {
  color: #cbd5e1;
  font-size: 11px;
  white-space: nowrap;
}

.cb-seg {
  display: inline-flex;
  align-items: center;
  gap: 3px;
}

.cb-seg-wrap {
  flex-wrap: wrap;
}

.cb-seg-btn {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  gap: 3px;
  padding: 4px 7px;
  border-radius: 7px;
  border: 1px solid rgba(255, 255, 255, 0.14);
  background: rgba(255, 255, 255, 0.06);
  color: #e2e8f0;
  font-size: 11px;
  cursor: pointer !important;
}

.cb-seg-btn.active {
  background: rgba(59, 130, 246, 0.85);
  border-color: rgba(147, 197, 253, 0.75);
  color: #ffffff;
}

.cb-recorder-input {
  text-align: center;
  font-weight: 600;
  cursor: pointer !important;
}

.cb-recorder-input.recording {
  border-color: #38bdf8;
  background: rgba(14, 165, 233, 0.2);
  color: #7dd3fc;
}

.cb-tone-dots {
  display: inline-flex;
  align-items: center;
  gap: 6px;
}

.cb-tone-dot {
  width: 20px;
  height: 20px;
  border-radius: 50%;
  border: 2px solid rgba(255, 255, 255, 0.25);
  cursor: pointer !important;
}

.cb-tone-dot.active {
  border-color: #ffffff;
  box-shadow: 0 0 0 2px rgba(56, 189, 248, 0.65);
}

.cb-dot-default { background: #334155; }
.cb-dot-blue { background: #2563eb; }
.cb-dot-green { background: #16a34a; }
.cb-dot-amber { background: #d97706; }
.cb-dot-red { background: #dc2626; }

/* Transfer Modal */
.cb-modal-backdrop {
  position: fixed;
  inset: 0;
  z-index: 1072;
  background: rgba(2, 6, 23, 0.72);
  backdrop-filter: blur(6px);
  display: flex;
  align-items: center;
  justify-content: center;
}

.cb-modal {
  width: min(440px, calc(100vw - 24px));
  border-radius: 14px;
  background: rgba(15, 23, 42, 0.96);
  border: 1px solid rgba(255, 255, 255, 0.16);
  color: #f8fafc;
  box-shadow: 0 18px 44px rgba(0, 0, 0, 0.65);
  overflow: hidden;
}

.cb-modal-body {
  padding: 12px;
}

.cb-textarea {
  width: 100%;
  padding: 8px;
  border-radius: 8px;
  border: 1px solid rgba(255, 255, 255, 0.16);
  background: rgba(2, 6, 23, 0.75);
  color: #e2e8f0;
  font-family: ui-monospace, SFMono-Regular, Menlo, Monaco, Consolas, monospace;
  font-size: 11px;
  resize: vertical;
  outline: none;
}

.cb-modal-error {
  margin-top: 6px;
  color: #fca5a5;
  font-size: 11px;
}

.cb-modal-footer {
  display: flex;
  justify-content: flex-end;
  gap: 8px;
  margin-top: 10px;
}

@media (max-width: 768px) {
  .cb-tbtn-text {
    display: none;
  }
  .cb-edit-bar {
    top: max(42px, calc(env(safe-area-inset-top) + 38px));
    padding: 4px 7px;
    gap: 4px;
  }
  .cb-inspector {
    left: 10px !important;
    right: 10px !important;
    width: auto;
    max-height: 46vh;
  }
}
</style>
