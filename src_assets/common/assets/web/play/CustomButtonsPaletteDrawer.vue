<template>
  <!-- VoidLink-style Quick Widget Palette Drawer -->
  <div
    v-if="open"
    :ref="(el) => onPanelEl && onPanelEl('palette', el)"
    class="cb-palette"
    :class="{ 'cb-panel-dragging': dragging }"
    :style="panelStyle"
    @pointerdown.stop
    @click.stop
  >
    <div
      class="cb-ins-header cb-drag-header"
      :title="$t('play.custom_drag_panel_hint')"
      @pointerdown="emit('panel-pointerdown', 'palette', $event)"
      @dblclick.stop="emit('reset-panel-position', 'palette')"
    >
      <span class="cb-ins-title">
        <GripVertical :size="13" class="cb-drag-icon" />
        <span>{{ $t('play.custom_palette_title') }}</span>
      </span>
      <div class="cb-ins-header-actions">
        <button type="button" class="cb-tbtn cb-tbtn-accent" @click="emit('add-blank')">
          <Plus :size="12" />
          <span>{{ $t('play.custom_blank_btn') }}</span>
        </button>
        <button type="button" class="cb-tbtn" @click="emit('close')">
          <X :size="13" />
        </button>
      </div>
    </div>

    <div class="cb-palette-tabs">
      <button
        v-for="g in WIDGET_PALETTE_GROUPS"
        :key="g.id"
        type="button"
        class="cb-seg-btn"
        :class="{ active: activePaletteGroup === g.id }"
        @click="activePaletteGroup = g.id"
      >
        {{ $t(g.labelKey) }}
      </button>
    </div>

    <div class="cb-palette-grid play-ui-scroll">
      <button
        v-for="(tpl, idx) in currentPaletteItems"
        :key="`${activePaletteGroup}_${idx}`"
        type="button"
        class="cb-pal-chip"
        @click="emit('add-template', tpl)"
      >
        <span>{{ tpl.label }}</span>
        <span v-if="tpl.trigger === 'toggle'" class="cb-pal-tag">锁</span>
        <span v-else-if="tpl.trigger === 'hold'" class="cb-pal-tag">按</span>
        <span v-else-if="tpl.trigger === 'switcher'" class="cb-pal-tag">切</span>
        <span v-else-if="tpl.type === 'macro'" class="cb-pal-tag">宏</span>
      </button>
    </div>
  </div>
</template>

<script setup>
import { computed, ref } from 'vue';
import { GripVertical, Plus, X } from 'lucide-vue-next';
import { WIDGET_PALETTE_GROUPS } from './custom_buttons.js';

defineProps({
  open: { type: Boolean, default: false },
  dragging: { type: Boolean, default: false },
  panelStyle: { type: Object, default: () => ({}) },
  onPanelEl: { type: Function, default: null },
});

const emit = defineEmits(['close', 'panel-pointerdown', 'reset-panel-position', 'add-blank', 'add-template']);

const activePaletteGroup = ref(WIDGET_PALETTE_GROUPS[0].id);

const currentPaletteItems = computed(() => {
  const g = WIDGET_PALETTE_GROUPS.find((item) => item.id === activePaletteGroup.value);
  return g ? g.items : [];
});
</script>

<style scoped>
/* Quick Widget Palette Drawer */
.cb-palette {
  position: fixed;
  top: max(92px, calc(env(safe-area-inset-top) + 88px));
  left: 50%;
  transform: translate3d(-50%, 0, 0);
  width: min(420px, calc(100vw - 20px));
  max-height: min(320px, calc(100vh - 150px));
  display: flex;
  flex-direction: column;
  border-radius: var(--play-radius-panel);
  background: var(--play-surface-panel);
  border: 1px solid var(--play-border-accent);
  backdrop-filter: var(--play-blur-panel);
  -webkit-backdrop-filter: var(--play-blur-panel);
  box-shadow: var(--play-shadow-panel);
  color: var(--play-text);
  z-index: var(--play-z-palette);
  pointer-events: auto;
  touch-action: manipulation;
  cursor: default !important;
  overflow: hidden;
  transition: opacity 140ms ease, border-color 140ms ease;
}

.cb-palette-tabs {
  display: flex;
  flex-wrap: wrap;
  gap: 4px;
  padding: 7px 10px 4px;
}

.cb-palette-grid {
  padding: 8px 10px 12px;
  display: flex;
  flex-wrap: wrap;
  gap: 6px;
  overflow-y: auto;
  touch-action: pan-y;
}

.cb-pal-chip {
  display: inline-flex;
  align-items: center;
  gap: 4px;
  padding: 6px 10px;
  border-radius: 9px;
  border: 1px solid rgba(255, 255, 255, 0.16);
  background: rgba(255, 255, 255, 0.08);
  color: #f8fafc;
  font-size: 12px;
  font-weight: 600;
  cursor: pointer !important;
  transition: background-color 120ms ease, border-color 120ms ease;
}

.cb-pal-chip:hover {
  background: var(--play-accent-soft);
  border-color: var(--play-accent-border);
}

.cb-pal-tag {
  font-size: 9px;
  padding: 1px 4px;
  border-radius: 4px;
  background: var(--play-accent-soft);
  color: var(--play-accent-text);
}
</style>
