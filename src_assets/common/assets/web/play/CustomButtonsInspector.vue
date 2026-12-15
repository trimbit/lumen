<template>
  <!-- Detailed 3-Tab Button Property Inspector (centered by default, freely draggable) -->
  <div
    v-if="open && button"
    :ref="(el) => onPanelEl && onPanelEl('inspector', el)"
    class="cb-inspector"
    :class="{ 'cb-panel-dragging': dragging }"
    :style="panelStyle"
    @pointerdown.stop
    @click.stop
  >
    <div
      class="cb-ins-header cb-drag-header"
      :title="$t('play.custom_drag_panel_hint')"
      @pointerdown="emit('panel-pointerdown', 'inspector', $event)"
      @dblclick.stop="emit('reset-panel-position', 'inspector')"
    >
      <div class="cb-ins-title">
        <GripVertical :size="13" class="cb-drag-icon" />
        <span>{{ $t('play.custom_btn_settings') }}</span>
        <span class="cb-ins-coords">{{ Math.round(button.xPct) }}%, {{ Math.round(button.yPct) }}%</span>
      </div>
      <div class="cb-ins-header-actions">
        <button
          type="button"
          class="cb-tbtn"
          :class="{ active: button.locked }"
          @click="emit('toggle-lock')"
          :title="button.locked ? $t('play.custom_unlock_btn') : $t('play.custom_lock_btn')"
        >
          <Lock v-if="button.locked" :size="13" />
          <Unlock v-else :size="13" />
        </button>
        <button type="button" class="cb-tbtn" @click="emit('duplicate')" :title="$t('play.custom_duplicate_btn')">
          <Copy :size="13" />
        </button>
        <button
          type="button"
          class="cb-tbtn cb-tbtn-danger"
          @click="emit('delete')"
          :title="$t('play.custom_delete_btn')"
        >
          <Trash2 :size="13" />
        </button>
        <button type="button" class="cb-tbtn" @click="emit('close')">
          <X :size="13" />
        </button>
      </div>
    </div>

    <!-- Inspector Tabs -->
    <div class="cb-ins-tabs">
      <button
        type="button"
        class="cb-ins-tab"
        :class="{ active: tab === 'action' }"
        @click="emit('update:tab', 'action')"
      >
        {{ $t('play.custom_tab_action') }}
      </button>
      <button
        type="button"
        class="cb-ins-tab"
        :class="{ active: tab === 'style' }"
        @click="emit('update:tab', 'style')"
      >
        {{ $t('play.custom_tab_style') }}
      </button>
      <button
        type="button"
        class="cb-ins-tab"
        :class="{ active: tab === 'layout' }"
        @click="emit('update:tab', 'layout')"
      >
        {{ $t('play.custom_tab_layout') }}
      </button>
    </div>

    <div
      class="cb-ins-body play-ui-scroll"
      @focusin="emit('prepare-control-undo', $event)"
      @pointerdown="onInspectorBodyPointerDown"
      @input="emit('commit-control-undo', $event)"
      @change="emit('clear-control-undo')"
      @focusout="emit('clear-control-undo')"
    >
      <!-- TAB 1: ACTION -->
      <template v-if="tab === 'action'">
        <div class="cb-ins-section">
          <div class="cb-ins-label mb-1">{{ $t('play.custom_action_type') }}</div>
          <div class="cb-seg cb-seg-wrap">
            <button
              v-for="t in ACTION_TYPES"
              :key="t.value"
              type="button"
              class="cb-seg-btn"
              :class="{ active: button.type === t.value }"
              @click="changeButtonType(button, t.value)"
            >
              {{ $t(t.labelKey) }}
            </button>
          </div>
        </div>

        <!-- Key / Combo Physical Key Recorder -->
        <div v-if="button.type === 'key' || button.type === 'combo'" class="cb-ins-section">
          <div class="cb-ins-label mb-1">{{ $t('play.custom_key_record') }}</div>
          <input
            type="text"
            readonly
            class="cb-input cb-recorder-input"
            :class="{ recording: isRecordingKey }"
            :value="isRecordingKey ? $t('play.custom_key_recording') : currentBindingPreview(button)"
            @focus="isRecordingKey = true"
            @blur="isRecordingKey = false"
            @keydown.prevent.stop="onRecordKeyDown($event)"
          />
        </div>

        <!-- Modifiers (for combo) -->
        <div v-if="button.type === 'combo'" class="cb-ins-section">
          <div class="cb-ins-label mb-1">{{ $t('play.custom_modifiers') }}</div>
          <div class="cb-seg">
            <button
              v-for="m in MODIFIER_OPTIONS"
              :key="m.vk"
              type="button"
              class="cb-seg-btn"
              :class="{ active: button.modifiers.includes(m.vk) }"
              @click="toggleComboModifier(button, m.vk)"
            >
              {{ m.symbol }}
            </button>
          </div>
        </div>

        <!-- Key Selector (for key & combo) -->
        <div v-if="button.type === 'key' || button.type === 'combo'" class="cb-ins-row">
          <label class="cb-ins-label">{{ $t('play.custom_key_code') }}</label>
          <select
            class="cb-select"
            :value="button.vk"
            @change="onSelectKeyVk(button, Number($event.target.value))"
          >
            <option v-if="button.type === 'combo'" :value="0">—</option>
            <optgroup v-for="g in KEY_GROUPS" :key="g.group" :label="g.group">
              <option v-for="k in g.keys" :key="k.vk" :value="k.vk">
                {{ k.label }}
              </option>
            </optgroup>
          </select>
        </div>

        <!-- Mouse Button Selector -->
        <div v-if="button.type === 'mouse'" class="cb-ins-row">
          <label class="cb-ins-label">{{ $t('play.custom_mouse_btn') }}</label>
          <select
            class="cb-select"
            :value="button.mouseButton"
            @change="onSelectMouseButton(button, Number($event.target.value))"
          >
            <option v-for="m in MOUSE_BUTTON_OPTIONS" :key="m.value" :value="m.value">
              {{ m.label }}
            </option>
          </select>
        </div>

        <!-- Scroll Options -->
        <template v-if="button.type === 'scroll'">
          <div class="cb-ins-row">
            <label class="cb-ins-label">{{ $t('play.custom_scroll_dir') }}</label>
            <select
              class="cb-select"
              :value="button.scrollDir"
              @change="onSelectScrollDir(button, $event.target.value)"
            >
              <option v-for="s in SCROLL_DIRECTION_OPTIONS" :key="s.value" :value="s.value">
                {{ s.label }}
              </option>
            </select>
          </div>
          <div class="cb-ins-row">
            <span class="cb-ins-label">{{ $t('play.custom_scroll_step') }}: <strong>{{ button.scrollStep }}</strong></span>
            <input type="range" class="cb-range" min="1" max="12" step="1" v-model.number="button.scrollStep" />
          </div>
        </template>

        <!-- Text Snippet -->
        <div v-if="button.type === 'text'" class="cb-ins-section">
          <label class="cb-ins-label mb-1">{{ $t('play.custom_text_payload') }}</label>
          <input
            type="text"
            class="cb-input"
            v-model="button.text"
            :placeholder="$t('play.custom_text_placeholder')"
            maxlength="256"
          />
        </div>

        <!-- Macro Sequence Builder (VoidLink-style multi-step macro) -->
        <div v-if="button.type === 'macro'" class="cb-ins-section">
          <div class="cb-ins-row mb-1">
            <span class="cb-ins-label">{{ $t('play.custom_macro_steps') }} ({{ button.macroSteps.length }})</span>
            <div class="cb-seg">
              <button type="button" class="cb-seg-btn" @click="addMacroStep(button, 'combo')">+键</button>
              <button type="button" class="cb-seg-btn" @click="addMacroStep(button, 'text')">+文本</button>
              <button type="button" class="cb-seg-btn" @click="addMacroStep(button, 'delay')">+延时</button>
            </div>
          </div>

          <div v-if="button.macroSteps.length === 0" class="cb-macro-empty">
            {{ $t('play.custom_macro_empty') }}
          </div>

          <div v-for="(step, sIdx) in button.macroSteps" :key="sIdx" class="cb-macro-step">
            <span class="cb-macro-idx">{{ sIdx + 1 }}</span>

            <template v-if="step.kind === 'delay'">
              <span class="cb-ins-label">ms</span>
              <input type="number" class="cb-input cb-macro-num" min="10" max="3000" step="10" v-model.number="step.delayMs" />
            </template>

            <template v-else-if="step.kind === 'text'">
              <input type="text" class="cb-input cb-macro-grow" v-model="step.text" placeholder="Text..." maxlength="128" />
            </template>

            <template v-else>
              <div class="cb-macro-mods">
                <button
                  v-for="m in MODIFIER_OPTIONS"
                  :key="m.vk"
                  type="button"
                  class="cb-mini-mod"
                  :class="{ active: step.modifiers.includes(m.vk) }"
                  @click="toggleStepMod(step, m.vk)"
                >
                  {{ m.symbol }}
                </button>
              </div>
              <select class="cb-select cb-macro-key" :value="step.vk" @change="onSelectMacroStepVk(step, Number($event.target.value))">
                <optgroup v-for="g in KEY_GROUPS" :key="g.group" :label="g.group">
                  <option v-for="k in g.keys" :key="k.vk" :value="k.vk">{{ k.label }}</option>
                </optgroup>
              </select>
            </template>

            <button type="button" class="cb-tbtn cb-tbtn-danger cb-macro-del" @click="removeMacroStep(button, sIdx)">
              <X :size="11" />
            </button>
          </div>
        </div>

        <!-- Client Action Selector -->
        <div v-if="button.type === 'action'" class="cb-ins-row">
          <label class="cb-ins-label">{{ $t('play.custom_client_action') }}</label>
          <select
            class="cb-select"
            :value="button.action"
            @change="onSelectClientAction(button, $event.target.value)"
          >
            <option v-for="a in CLIENT_ACTION_OPTIONS" :key="a.value" :value="a.value">
              {{ $t(a.labelKey) }}
            </option>
          </select>
        </div>

        <!-- Trigger Mode (Tap / Hold / Toggle / Auto-Tap) -->
        <div v-if="supportsTriggerMode(button.type)" class="cb-ins-section">
          <div class="cb-ins-label mb-1">{{ $t('play.custom_trigger_mode') }}</div>
          <div class="cb-seg cb-seg-wrap">
            <button
              type="button"
              class="cb-seg-btn"
              :class="{ active: button.trigger === 'tap' }"
              @click="setTriggerMode(button, 'tap')"
            >
              {{ $t('play.custom_trigger_tap') }}
            </button>
            <button
              v-if="button.type !== 'macro'"
              type="button"
              class="cb-seg-btn"
              :class="{ active: button.trigger === 'hold' }"
              @click="setTriggerMode(button, 'hold')"
            >
              {{ $t('play.custom_trigger_hold') }}
            </button>
            <button
              v-if="button.type !== 'scroll' && button.type !== 'macro'"
              type="button"
              class="cb-seg-btn"
              :class="{ active: button.trigger === 'toggle' }"
              @click="setTriggerMode(button, 'toggle')"
            >
              {{ $t('play.custom_trigger_toggle') }}
            </button>
            <button
              v-if="button.type === 'combo'"
              type="button"
              class="cb-seg-btn"
              :class="{ active: button.trigger === 'switcher' }"
              @click="setTriggerMode(button, 'switcher')"
            >
              {{ $t('play.custom_trigger_switcher') }}
            </button>
            <button
              type="button"
              class="cb-seg-btn"
              :class="{ active: button.trigger === 'autotap' }"
              @click="setTriggerMode(button, 'autotap')"
            >
              {{ $t('play.custom_trigger_autotap') }}
            </button>
          </div>
          <div v-if="button.trigger === 'switcher'" class="cb-ins-hint mt-1">
            {{ $t('play.custom_switcher_hint') }}
          </div>
        </div>

        <!-- Auto-Tap Interval -->
        <div v-if="button.trigger === 'autotap'" class="cb-ins-row">
          <span class="cb-ins-label">{{ $t('play.custom_autotap_ms') }}: <strong>{{ button.autoTapMs }} ms</strong></span>
          <input type="range" class="cb-range" min="40" max="1000" step="20" v-model.number="button.autoTapMs" />
        </div>
      </template>

      <!-- TAB 2: STYLE -->
      <template v-else-if="tab === 'style'">
        <div class="cb-ins-row">
          <label class="cb-ins-label">{{ $t('play.custom_label') }}</label>
          <input type="text" class="cb-input" v-model="button.label" maxlength="24" />
        </div>

        <!-- macOS Symbol Quick Picks -->
        <div class="cb-symbol-bar">
          <button
            v-for="sym in SYMBOL_QUICK_PICKS"
            :key="sym"
            type="button"
            class="cb-sym-btn"
            @click="appendSymbol(button, sym)"
          >
            {{ sym }}
          </button>
        </div>

        <div class="cb-ins-row">
          <span class="cb-ins-label">{{ $t('play.custom_shape') }}</span>
          <div class="cb-seg">
            <button
              type="button"
              class="cb-seg-btn"
              :class="{ active: button.shape === 'rounded' }"
              @click="setShapePreset(button, 'rounded')"
            >
              {{ $t('play.custom_shape_rounded') }}
            </button>
            <button
              type="button"
              class="cb-seg-btn"
              :class="{ active: button.shape === 'pill' }"
              @click="setShapePreset(button, 'pill')"
            >
              {{ $t('play.custom_shape_pill') }}
            </button>
            <button
              type="button"
              class="cb-seg-btn"
              :class="{ active: button.shape === 'circle' }"
              @click="setShapePreset(button, 'circle')"
            >
              {{ $t('play.custom_shape_circle') }}
            </button>
          </div>
        </div>

        <div class="cb-ins-row">
          <span class="cb-ins-label">
            {{ $t('play.custom_corner_radius') }}:
            <strong>{{ button.borderRadius === null ? $t('play.custom_auto') : `${button.borderRadius}px` }}</strong>
          </span>
          <input
            type="range"
            class="cb-range"
            min="0"
            max="40"
            step="2"
            :value="button.borderRadius ?? (button.shape === 'rounded' ? 10 : 40)"
            @input="button.borderRadius = Number($event.target.value)"
          />
        </div>

        <div class="cb-ins-row">
          <span class="cb-ins-label">{{ $t('play.custom_border_width') }}: <strong>{{ button.borderWidth }}px</strong></span>
          <input type="range" class="cb-range" min="0" max="3" step="1" v-model.number="button.borderWidth" />
        </div>

        <div class="cb-ins-row">
          <span class="cb-ins-label">{{ $t('play.custom_tone') }}</span>
          <div class="cb-tone-dots">
            <button
              v-for="tone in TONE_OPTIONS"
              :key="tone"
              type="button"
              class="cb-tone-dot"
              :class="[`cb-dot-${tone}`, { active: button.tone === tone }]"
              @click="setButtonTone(button, tone)"
            ></button>
          </div>
        </div>

        <div class="cb-ins-row">
          <span class="cb-ins-label">{{ $t('play.custom_width') }}: <strong>{{ button.width }}</strong></span>
          <input type="range" class="cb-range" min="32" max="160" step="2" v-model.number="button.width" />
        </div>
        <div class="cb-ins-row">
          <span class="cb-ins-label">{{ $t('play.custom_height') }}: <strong>{{ button.height }}</strong></span>
          <input type="range" class="cb-range" min="28" max="110" step="2" v-model.number="button.height" />
        </div>
        <div class="cb-ins-row">
          <span class="cb-ins-label">{{ $t('play.custom_font_size') }}: <strong>{{ button.fontSize }}</strong></span>
          <input type="range" class="cb-range" min="10" max="22" step="1" v-model.number="button.fontSize" />
        </div>
        <div class="cb-ins-row">
          <span class="cb-ins-label">
            {{ $t('play.custom_btn_opacity') }}:
            <strong>{{ button.opacity === null ? $t('play.custom_inherit') : `${Math.round(button.opacity * 100)}%` }}</strong>
          </span>
          <div class="d-flex align-items-center gap-1">
            <input
              type="range"
              class="cb-range"
              style="width: 90px"
              min="0.2"
              max="1"
              step="0.05"
              :value="button.opacity ?? globalOpacity"
              @input="button.opacity = Number($event.target.value)"
            />
            <button
              v-if="button.opacity !== null"
              type="button"
              class="cb-tbtn"
              @click="resetButtonOpacity(button)"
              :title="$t('play.custom_inherit')"
            >
              <RotateCcw :size="11" />
            </button>
          </div>
        </div>
      </template>

      <!-- TAB 3: LAYOUT (Free Move / Fixed Lock / Precision Nudge / Layer Order) -->
      <template v-else>
        <div class="cb-ins-row">
          <span class="cb-ins-label">{{ $t('play.custom_position_mode') }}</span>
          <div class="cb-seg">
            <button
              type="button"
              class="cb-seg-btn"
              :class="{ active: !button.locked }"
              @click="setButtonLocked(button, false)"
            >
              <Move :size="11" />
              <span>{{ $t('play.custom_free_move') }}</span>
            </button>
            <button
              type="button"
              class="cb-seg-btn"
              :class="{ active: button.locked }"
              @click="setButtonLocked(button, true)"
            >
              <Lock :size="11" />
              <span>{{ $t('play.custom_fixed_lock') }}</span>
            </button>
          </div>
        </div>

        <!-- Precision Nudge Pad (VoidLink-style micro positioning for touchscreens) -->
        <div class="cb-ins-row">
          <span class="cb-ins-label">{{ $t('play.custom_nudge') }}</span>
          <div class="cb-nudge-pad">
            <button type="button" class="cb-tbtn" @click="emit('nudge', -0.5, 0)">←</button>
            <button type="button" class="cb-tbtn" @click="emit('nudge', 0, -0.5)">↑</button>
            <button type="button" class="cb-tbtn" @click="emit('nudge', 0, 0.5)">↓</button>
            <button type="button" class="cb-tbtn" @click="emit('nudge', 0.5, 0)">→</button>
          </div>
        </div>

        <div class="cb-ins-row">
          <span class="cb-ins-label">X / Y (%)</span>
          <div class="cb-seg">
            <input
              type="number"
              class="cb-input cb-coord-num"
              min="2"
              max="98"
              step="0.5"
              v-model.number="button.xPct"
            />
            <input
              type="number"
              class="cb-input cb-coord-num"
              min="6"
              max="96"
              step="0.5"
              v-model.number="button.yPct"
            />
          </div>
        </div>

        <div class="cb-ins-row">
          <span class="cb-ins-label">{{ $t('play.custom_quick_place') }}</span>
          <div class="cb-seg">
            <button type="button" class="cb-seg-btn" @click="quickPlace(button, 'left')">左</button>
            <button type="button" class="cb-seg-btn" @click="quickPlace(button, 'centerX')">中</button>
            <button type="button" class="cb-seg-btn" @click="quickPlace(button, 'right')">右</button>
            <button type="button" class="cb-seg-btn" @click="quickPlace(button, 'centerY')">垂中</button>
          </div>
        </div>

        <div class="cb-ins-row">
          <span class="cb-ins-label">{{ $t('play.custom_layer_order') }}</span>
          <div class="cb-seg">
            <button type="button" class="cb-seg-btn" @click="emit('move-layer', button, 'front')">{{ $t('play.custom_bring_front') }}</button>
            <button type="button" class="cb-seg-btn" @click="emit('move-layer', button, 'back')">{{ $t('play.custom_send_back') }}</button>
          </div>
        </div>
      </template>
    </div>

    <!-- Inspector Footer: Undo / Redo / Cancel / Apply -->
    <div class="cb-ins-footer">
      <div class="cb-ins-footer-group">
        <button
          type="button"
          class="cb-tbtn"
          :disabled="!canUndo"
          @click="emit('undo')"
          :title="$t('play.custom_undo')"
        >
          <Undo2 :size="12" />
          <span>{{ $t('play.custom_undo_short') }}</span>
        </button>
        <button
          type="button"
          class="cb-tbtn"
          :disabled="!canRedo"
          @click="emit('redo')"
          :title="$t('play.custom_redo')"
        >
          <Redo2 :size="12" />
        </button>
      </div>
      <div class="cb-ins-footer-group">
        <button type="button" class="cb-tbtn cb-tbtn-cancel" @click="emit('cancel')">
          <X :size="12" />
          <span>{{ $t('play.custom_cancel_edit') }}</span>
        </button>
        <button type="button" class="cb-tbtn cb-tbtn-done" @click="emit('confirm')">
          <Check :size="12" />
          <span>{{ openedViaQuickRightHold ? $t('play.custom_save_edit') : $t('play.custom_apply_btn') }}</span>
        </button>
      </div>
    </div>
  </div>
</template>

<script setup>
import { ref, watch } from 'vue';
import {
  Check,
  Copy,
  GripVertical,
  Lock,
  Move,
  Redo2,
  RotateCcw,
  Trash2,
  Undo2,
  Unlock,
  X,
} from 'lucide-vue-next';
import { codeToWindowsVk } from './moonlight_input.js';
import {
  CLIENT_ACTION_OPTIONS,
  KEY_GROUPS,
  MODIFIER_OPTIONS,
  MOUSE_BUTTON_OPTIONS,
  SCROLL_DIRECTION_OPTIONS,
  SYMBOL_QUICK_PICKS,
  TONE_OPTIONS,
  formatComboLabel,
  sanitizeMacroStep,
  vkToShortLabel,
} from './custom_buttons.js';
import {
  computeCircleSize,
  computeQuickPlacePosition,
  supportsTriggerMode,
} from './custom_buttons_layout.js';

const ACTION_TYPES = [
  { value: 'key', labelKey: 'play.custom_type_key' },
  { value: 'combo', labelKey: 'play.custom_type_combo' },
  { value: 'macro', labelKey: 'play.custom_type_macro' },
  { value: 'mouse', labelKey: 'play.custom_type_mouse' },
  { value: 'scroll', labelKey: 'play.custom_type_scroll' },
  { value: 'text', labelKey: 'play.custom_type_text' },
  { value: 'action', labelKey: 'play.custom_type_action' },
];

const props = defineProps({
  open: { type: Boolean, default: false },
  button: { type: Object, default: null },
  tab: { type: String, default: 'action' },
  globalOpacity: { type: Number, default: 0.85 },
  canUndo: { type: Boolean, default: false },
  canRedo: { type: Boolean, default: false },
  openedViaQuickRightHold: { type: Boolean, default: false },
  dragging: { type: Boolean, default: false },
  panelStyle: { type: Object, default: () => ({}) },
  onPanelEl: { type: Function, default: null },
});

const emit = defineEmits([
  'update:tab',
  'panel-pointerdown',
  'reset-panel-position',
  'toggle-lock',
  'duplicate',
  'delete',
  'close',
  'undo',
  'redo',
  'cancel',
  'confirm',
  'push-undo',
  'prepare-control-undo',
  'commit-control-undo',
  'clear-control-undo',
  'nudge',
  'move-layer',
]);

const isRecordingKey = ref(false);

watch(
  () => [props.open, props.button?.id],
  () => {
    isRecordingKey.value = false;
  }
);

function onInspectorBodyPointerDown(e) {
  if (e.target instanceof Element && e.target.closest('input, textarea')) {
    emit('prepare-control-undo', e);
  }
}

function setTriggerMode(btn, mode) {
  emit('push-undo');
  btn.trigger = mode;
}

function changeButtonType(btn, nextType) {
  emit('push-undo');
  btn.type = nextType;
  if (nextType === 'key') {
    if (!btn.vk) btn.vk = 0x1b;
    if (btn.trigger === 'switcher') btn.trigger = 'tap';
    btn.label = vkToShortLabel(btn.vk);
  } else if (nextType === 'combo') {
    if (!btn.modifiers.length) btn.modifiers = [0x5b];
    if (!btn.vk) btn.vk = 0x43;
    btn.trigger = 'tap';
    btn.label = formatComboLabel(btn.modifiers, btn.vk);
  } else if (nextType === 'macro') {
    btn.trigger = 'tap';
    if (!Array.isArray(btn.macroSteps) || btn.macroSteps.length === 0) {
      btn.macroSteps = [
        sanitizeMacroStep({ kind: 'combo', modifiers: [0x5b], vk: 0x41 }),
        sanitizeMacroStep({ kind: 'delay', delayMs: 60 }),
        sanitizeMacroStep({ kind: 'combo', modifiers: [0x5b], vk: 0x43 }),
      ];
    }
    if (!btn.label || btn.label.length <= 2) btn.label = 'Macro';
  } else if (nextType === 'mouse') {
    btn.trigger = btn.mouseButton === 1 ? 'hold' : 'tap';
    btn.label = MOUSE_BUTTON_OPTIONS.find((m) => m.value === btn.mouseButton)?.shortLabel || 'L';
  } else if (nextType === 'scroll') {
    btn.trigger = 'hold';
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
  emit('push-undo');
  const idx = btn.modifiers.indexOf(modVk);
  if (idx >= 0) btn.modifiers.splice(idx, 1);
  else btn.modifiers.push(modVk);
  btn.label = formatComboLabel(btn.modifiers, btn.vk);
}

function onSelectKeyVk(btn, vk) {
  emit('push-undo');
  btn.vk = vk;
  btn.label = btn.type === 'combo' ? formatComboLabel(btn.modifiers, btn.vk) : vkToShortLabel(btn.vk);
}

function onSelectMouseButton(btn, mb) {
  emit('push-undo');
  btn.mouseButton = mb;
  btn.label = MOUSE_BUTTON_OPTIONS.find((m) => m.value === mb)?.shortLabel || 'L';
}

function onSelectScrollDir(btn, dir) {
  emit('push-undo');
  btn.scrollDir = dir;
  btn.label = SCROLL_DIRECTION_OPTIONS.find((s) => s.value === dir)?.shortLabel || '↓滚轮';
}

function onSelectClientAction(btn, action) {
  emit('push-undo');
  btn.action = action;
  btn.label = CLIENT_ACTION_OPTIONS.find((a) => a.value === action)?.defaultLabel || 'Act';
}

function addMacroStep(btn, kind) {
  if (!Array.isArray(btn.macroSteps)) btn.macroSteps = [];
  if (btn.macroSteps.length >= 16) return;
  emit('push-undo');
  btn.macroSteps.push(
    sanitizeMacroStep(
      kind === 'delay'
        ? { kind: 'delay', delayMs: 80 }
        : kind === 'text'
          ? { kind: 'text', text: '' }
          : { kind: 'combo', modifiers: [0x5b], vk: 0x43 }
    )
  );
}

function removeMacroStep(btn, idx) {
  if (!Array.isArray(btn.macroSteps)) return;
  emit('push-undo');
  btn.macroSteps.splice(idx, 1);
}

function toggleStepMod(step, modVk) {
  emit('push-undo');
  const idx = step.modifiers.indexOf(modVk);
  if (idx >= 0) step.modifiers.splice(idx, 1);
  else step.modifiers.push(modVk);
}

function onSelectMacroStepVk(step, vk) {
  emit('push-undo');
  step.vk = vk;
}

function appendSymbol(btn, sym) {
  const cur = String(btn.label || '');
  const next = (cur.length >= 10 ? sym : cur + sym).slice(0, 24);
  if (next === cur) return;
  emit('push-undo');
  btn.label = next;
}

function setShapePreset(btn, shape) {
  emit('push-undo');
  btn.shape = shape;
  btn.borderRadius = null;
  if (shape === 'circle') {
    const size = computeCircleSize(btn.width, btn.height);
    btn.width = size;
    btn.height = size;
  }
}

function currentBindingPreview(btn) {
  if (btn.type === 'combo') return formatComboLabel(btn.modifiers, btn.vk);
  return vkToShortLabel(btn.vk);
}

function onRecordKeyDown(e) {
  const btn = props.button;
  if (!btn) return;
  const vk = codeToWindowsVk(e.code);
  if (!vk) return;

  const isModKey = [0x5b, 0x5c, 0xa0, 0xa1, 0xa2, 0xa3, 0xa4, 0xa5].includes(vk);
  if (btn.type === 'key') {
    emit('push-undo');
    btn.vk = vk;
    btn.label = vkToShortLabel(vk);
    isRecordingKey.value = false;
    e.target?.blur?.();
    return;
  }

  const mods = [];
  if (e.metaKey) mods.push(0x5b);
  if (e.ctrlKey) mods.push(0xa2);
  if (e.altKey) mods.push(0xa4);
  if (e.shiftKey) mods.push(0xa0);

  if (!isModKey) {
    emit('push-undo');
    btn.modifiers = mods;
    btn.vk = vk;
    btn.label = formatComboLabel(btn.modifiers, btn.vk);
    isRecordingKey.value = false;
    e.target?.blur?.();
  } else if (mods.length > 0) {
    if (JSON.stringify(btn.modifiers) !== JSON.stringify(mods)) {
      emit('push-undo');
      btn.modifiers = mods;
      btn.label = formatComboLabel(btn.modifiers, btn.vk);
    }
  }
}

function setButtonTone(btn, tone) {
  if (btn.tone === tone) return;
  emit('push-undo');
  btn.tone = tone;
}

function resetButtonOpacity(btn) {
  if (btn.opacity === null) return;
  emit('push-undo');
  btn.opacity = null;
}

function setButtonLocked(btn, locked) {
  if (Boolean(btn.locked) === Boolean(locked)) return;
  emit('push-undo');
  btn.locked = Boolean(locked);
}

function quickPlace(btn, where) {
  emit('push-undo');
  const next = computeQuickPlacePosition(btn, where);
  btn.xPct = next.xPct;
  btn.yPct = next.yPct;
}
</script>

<style scoped>
/* Inspector Panel (centered by default, translucent & movable) */
.cb-inspector {
  position: fixed;
  top: 50%;
  left: 50%;
  transform: translate3d(-50%, -50%, 0);
  width: min(336px, calc(100vw - 20px));
  max-height: min(560px, calc(100vh - 120px));
  display: flex;
  flex-direction: column;
  border-radius: var(--play-radius-panel);
  background: var(--play-surface-panel);
  border: 1px solid var(--play-border-strong);
  backdrop-filter: var(--play-blur-panel);
  -webkit-backdrop-filter: var(--play-blur-panel);
  box-shadow: var(--play-shadow-panel);
  color: var(--play-text);
  z-index: var(--play-z-floating);
  pointer-events: auto;
  touch-action: manipulation;
  cursor: default !important;
  overflow: hidden;
  transition: opacity 140ms ease, border-color 140ms ease;
}

.cb-ins-coords {
  font-size: 10px;
  font-weight: 500;
  color: #94a3b8;
  font-variant-numeric: tabular-nums;
}

.cb-ins-tabs {
  display: grid;
  grid-template-columns: repeat(3, 1fr);
  border-bottom: 1px solid rgba(255, 255, 255, 0.1);
  background: rgba(2, 6, 23, 0.22);
}

.cb-ins-tab {
  border: none;
  background: transparent;
  color: #94a3b8;
  font-size: 11px;
  font-weight: 600;
  padding: 7px 4px;
  cursor: pointer !important;
  border-bottom: 2px solid transparent;
}

.cb-ins-tab.active {
  color: var(--play-accent-text);
  border-bottom-color: var(--play-accent);
  background: var(--play-accent-subtle);
}

.cb-ins-body {
  padding: 10px;
  overflow-y: auto;
  touch-action: pan-y;
  display: flex;
  flex-direction: column;
  gap: 8px;
  font-size: 11px;
}

.cb-ins-footer {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 6px;
  padding: 8px 10px;
  border-top: 1px solid rgba(255, 255, 255, 0.1);
  background: rgba(2, 6, 23, 0.22);
}

.cb-ins-footer-group {
  display: inline-flex;
  align-items: center;
  gap: 4px;
}

.cb-recorder-input {
  text-align: center;
  font-weight: 600;
  cursor: pointer !important;
}

.cb-recorder-input.recording {
  border-color: var(--play-accent);
  background: var(--play-accent-soft);
  color: var(--play-accent-text);
}

/* Symbol Quick Picks */
.cb-symbol-bar {
  display: flex;
  flex-wrap: wrap;
  gap: 3px;
}

.cb-sym-btn {
  width: 24px;
  height: 22px;
  padding: 0;
  border-radius: 5px;
  border: 1px solid var(--play-border);
  background: var(--play-surface-control);
  color: var(--play-text);
  font-size: 11px;
  cursor: pointer !important;
}

.cb-sym-btn:hover {
  background: var(--play-accent-soft);
}

/* Macro Builder */
.cb-macro-empty {
  font-size: 11px;
  color: #94a3b8;
  padding: 6px;
  text-align: center;
  border: 1px dashed rgba(255, 255, 255, 0.14);
  border-radius: 7px;
}

.cb-macro-step {
  display: flex;
  align-items: center;
  gap: 4px;
  padding: 4px 5px;
  margin-top: 4px;
  border-radius: 7px;
  background: rgba(255, 255, 255, 0.05);
  border: 1px solid rgba(255, 255, 255, 0.08);
}

.cb-macro-idx {
  width: 16px;
  font-size: 10px;
  color: #94a3b8;
  text-align: center;
  flex-shrink: 0;
}

.cb-macro-mods {
  display: inline-flex;
  gap: 2px;
}

.cb-mini-mod {
  width: 20px;
  height: 22px;
  padding: 0;
  border-radius: 4px;
  border: 1px solid rgba(255, 255, 255, 0.14);
  background: rgba(255, 255, 255, 0.05);
  color: #cbd5e1;
  font-size: 10px;
  cursor: pointer !important;
}

.cb-mini-mod.active {
  background: var(--play-accent-bg);
  color: var(--play-accent-fg);
}

.cb-macro-key {
  flex: 1;
  min-width: 0;
  height: 23px !important;
  padding: 0 4px !important;
}

.cb-macro-num {
  width: 72px !important;
  height: 23px !important;
}

.cb-macro-grow {
  flex: 1;
  min-width: 0;
  height: 23px !important;
}

.cb-macro-del {
  width: 22px !important;
  min-width: 22px !important;
  height: 22px !important;
  padding: 0 !important;
}

/* Nudge & Coords */
.cb-nudge-pad {
  display: inline-flex;
  gap: 4px;
}

.cb-coord-num {
  width: 68px !important;
  text-align: right;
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
.cb-dot-ghost { background: transparent; border-style: dashed; }
.cb-dot-blue { background: #2563eb; }
.cb-dot-green { background: #16a34a; }
.cb-dot-amber { background: #d97706; }
.cb-dot-red { background: #dc2626; }

@media (max-width: 768px) {
  .cb-inspector {
    width: min(336px, calc(100vw - 20px));
    max-height: min(62vh, calc(100vh - 110px));
  }
}

@media (max-width: 768px), (pointer: coarse) {
  .cb-macro-num,
  .cb-macro-grow {
    height: 36px !important;
  }
}
</style>
