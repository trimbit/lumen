<template>
  <div
    v-if="visible"
    ref="rootRef"
    class="cb-layer"
    @mousedown="onLayerMouseDown"
    @contextmenu.prevent
  >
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
          v-if="!editing && (btn.trigger === 'toggle' || btn.trigger === 'autotap')"
          class="cb-dot-toggle"
          :class="{
            active: toggledIds.has(btn.id) || autoTapTimers.has(btn.id),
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

    <!-- Edit Mode Top Floating Toolbar -->
    <div
      v-if="editing"
      ref="editBarRef"
      class="cb-edit-bar"
      :class="{ 'cb-panel-dragging': draggingPanelKey === 'editBar' }"
      :style="panelStyle('editBar')"
      @pointerdown.stop="onPanelPointerDown('editBar', $event)"
      @click.stop
    >
      <div class="cb-edit-group">
        <span
          class="cb-drag-handle"
          :title="$t('play.custom_drag_panel_hint')"
          @dblclick.stop="resetPanelPosition('editBar')"
        >
          <GripVertical :size="13" />
        </span>
        <span class="cb-edit-badge" @dblclick.stop="resetPanelPosition('editBar')">{{ $t('play.custom_edit_mode') }}</span>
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
          :class="{ active: profileManagerOpen }"
          @click="toggleProfileManager"
          :title="$t('play.custom_manage_profiles')"
        >
          <FolderCog :size="14" />
          <span class="cb-tbtn-text">{{ $t('play.custom_profiles_btn') }}</span>
        </button>
      </div>

      <span class="cb-bar-sep"></span>

      <div class="cb-edit-group">
        <button
          type="button"
          class="cb-tbtn cb-tbtn-accent"
          :class="{ active: paletteOpen }"
          @click="togglePalette"
          :title="$t('play.custom_add_btn')"
        >
          <Plus :size="14" />
          <span class="cb-tbtn-text">{{ $t('play.custom_add_btn') }}</span>
        </button>

        <button
          type="button"
          class="cb-tbtn"
          :disabled="undoStack.length === 0"
          @click="undo"
          :title="$t('play.custom_undo')"
        >
          <Undo2 :size="14" />
          <span class="cb-tbtn-text">{{ $t('play.custom_undo_short') }}</span>
        </button>

        <button
          type="button"
          class="cb-tbtn"
          :disabled="redoStack.length === 0"
          @click="redo"
          :title="$t('play.custom_redo')"
        >
          <Redo2 :size="14" />
        </button>

        <button
          type="button"
          class="cb-tbtn"
          :class="{ active: multiSelectMode }"
          @click="toggleMultiSelectMode"
          :title="$t('play.custom_multi_select')"
        >
          <CheckSquare :size="14" />
        </button>

        <button
          type="button"
          class="cb-tbtn"
          :class="{ active: state.snapToGrid }"
          @click="toggleSnapToGrid"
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
          :class="{ active: transferModal.open }"
          @click="openTransferModal('export')"
          :title="$t('play.custom_import_export')"
        >
          <ArrowDownUp :size="14" />
          <span class="cb-tbtn-text">{{ $t('play.custom_import_export_short') }}</span>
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
            @pointerdown="prepareControlUndo"
            @focus="prepareControlUndo"
            @input="commitControlUndoIfPending"
            @change="clearPendingControlUndo"
            @blur="clearPendingControlUndo"
          />
        </label>

        <button
          type="button"
          class="cb-tbtn cb-tbtn-cancel"
          @click="cancelEditing"
          :title="$t('play.custom_cancel_edit_hint')"
        >
          <X :size="14" />
          <span>{{ $t('play.custom_cancel_edit') }}</span>
        </button>

        <button type="button" class="cb-tbtn cb-tbtn-done" @click="finishEditing">
          <Check :size="14" />
          <span>{{ $t('play.custom_save_edit') }}</span>
        </button>
      </div>
    </div>

    <!-- Movable & Translucent Profile Manager Panel -->
    <div
      v-if="editing && profileManagerOpen"
      ref="profileManagerRef"
      class="cb-profile-manager"
      :class="{ 'cb-panel-dragging': draggingPanelKey === 'profileManager' }"
      :style="panelStyle('profileManager')"
      @pointerdown.stop
      @click.stop
    >
      <div
        class="cb-ins-header cb-drag-header"
        :title="$t('play.custom_drag_panel_hint')"
        @pointerdown="onPanelPointerDown('profileManager', $event)"
        @dblclick.stop="resetPanelPosition('profileManager')"
      >
        <span class="cb-ins-title">
          <GripVertical :size="13" class="cb-drag-icon" />
          <span>{{ $t('play.custom_manage_profiles') }}</span>
        </span>
        <button type="button" class="cb-tbtn" @click="profileManagerOpen = false">
          <X :size="13" />
        </button>
      </div>

      <div class="cb-pm-body play-ui-scroll">
        <!-- Create Custom Profile -->
        <div class="cb-pm-create">
          <input
            type="text"
            class="cb-input cb-pm-create-input"
            v-model="newProfileName"
            :placeholder="$t('play.custom_new_profile_placeholder')"
            maxlength="40"
            @keydown.enter.prevent="createBlankProfile"
          />
          <button type="button" class="cb-tbtn cb-tbtn-accent" @click="createBlankProfile">
            <FilePlus2 :size="13" />
            <span>{{ $t('play.custom_new_blank_short') }}</span>
          </button>
          <button type="button" class="cb-tbtn" @click="saveCurrentAsNewProfile" :title="$t('play.custom_save_as_profile_hint')">
            <Copy :size="13" />
            <span>{{ $t('play.custom_save_as_short') }}</span>
          </button>
        </div>

        <!-- Profiles List -->
        <div class="cb-pm-list play-ui-scroll">
          <div
            v-for="p in state.profiles"
            :key="p.id"
            class="cb-pm-item"
            :class="{ active: p.id === state.activeProfileId }"
            @click="renamingProfileId !== p.id && selectProfile(p.id)"
          >
            <template v-if="renamingProfileId === p.id">
              <input
                type="text"
                class="cb-input cb-pm-rename-input"
                v-model="renameBuffer"
                maxlength="40"
                @click.stop
                @keydown.enter.prevent="commitProfileRename(p.id)"
                @keydown.esc.prevent="cancelProfileRename"
              />
              <div class="cb-pm-item-actions" @click.stop>
                <button type="button" class="cb-tbtn cb-tbtn-done" @click="commitProfileRename(p.id)" :title="$t('play.custom_rename')">
                  <Check :size="12" />
                </button>
                <button type="button" class="cb-tbtn" @click="cancelProfileRename">
                  <X :size="12" />
                </button>
              </div>
            </template>

            <template v-else>
              <div class="cb-pm-item-main">
                <div class="cb-pm-item-name">
                  <Check v-if="p.id === state.activeProfileId" :size="12" class="cb-pm-active-icon" />
                  <span class="cb-pm-name-text">{{ p.name }}</span>
                </div>
                <div class="cb-pm-item-meta">
                  <span class="cb-pm-badge" :class="p.builtin ? 'cb-pm-badge-builtin' : 'cb-pm-badge-custom'">
                    {{ p.builtin ? $t('play.custom_profile_builtin') : $t('play.custom_profile_custom') }}
                  </span>
                  <span
                    v-if="p.device === 'desktop' || p.device === 'mobile'"
                    class="cb-pm-badge"
                    :class="p.device === 'desktop' ? 'cb-pm-badge-desktop' : 'cb-pm-badge-mobile'"
                  >
                    {{ p.device === 'desktop' ? $t('play.custom_profile_desktop') : $t('play.custom_profile_mobile') }}
                  </span>
                  <span>{{ $t('play.custom_profile_btn_count', { count: p.buttons.length }) }}</span>
                </div>
              </div>
              <div class="cb-pm-item-actions" @click.stop>
                <button type="button" class="cb-tbtn" @click="startProfileRename(p)" :title="$t('play.custom_rename')">
                  <Pencil :size="12" />
                </button>
                <button type="button" class="cb-tbtn" @click="duplicateProfileById(p.id)" :title="$t('play.custom_duplicate_profile')">
                  <Copy :size="12" />
                </button>
                <button type="button" class="cb-tbtn" @click="openTransferModal('export', p.id)" :title="$t('play.custom_export_json')">
                  <Download :size="12" />
                </button>
                <button
                  v-if="state.profiles.length > 1"
                  type="button"
                  class="cb-tbtn cb-tbtn-danger"
                  @click="deleteProfileById(p.id)"
                  :title="$t('play.custom_delete_profile')"
                >
                  <Trash2 :size="12" />
                </button>
              </div>
            </template>
          </div>
        </div>

        <!-- Manager Footer -->
        <div class="cb-pm-footer">
          <label class="cb-pop-toggle cb-pm-toggle">
            <input type="checkbox" :checked="state.showFloatingBall" @change="toggleShowFloatingBall($event.target.checked)" />
            <span>{{ $t('play.custom_show_fab') }}</span>
          </label>
          <div class="cb-pm-footer-btns">
            <button type="button" class="cb-tbtn" @click="openTransferModal('import')">
              <Upload :size="12" />
              <span>{{ $t('play.custom_import_json') }}</span>
            </button>
            <button type="button" class="cb-tbtn" @click="openTransferModal('export', '__all__')">
              <Download :size="12" />
              <span>{{ $t('play.custom_export_all') }}</span>
            </button>
            <button type="button" class="cb-tbtn" @click="resetPresets">
              <RotateCcw :size="12" />
              <span>{{ $t('play.custom_reset_presets') }}</span>
            </button>
          </div>
        </div>
      </div>
    </div>

    <!-- VoidLink-style Quick Widget Palette Drawer -->
    <div
      v-if="editing && paletteOpen"
      ref="paletteRef"
      class="cb-palette"
      :class="{ 'cb-panel-dragging': draggingPanelKey === 'palette' }"
      :style="panelStyle('palette')"
      @pointerdown.stop
      @click.stop
    >
      <div
        class="cb-ins-header cb-drag-header"
        :title="$t('play.custom_drag_panel_hint')"
        @pointerdown="onPanelPointerDown('palette', $event)"
        @dblclick.stop="resetPanelPosition('palette')"
      >
        <span class="cb-ins-title">
          <GripVertical :size="13" class="cb-drag-icon" />
          <span>{{ $t('play.custom_palette_title') }}</span>
        </span>
        <div class="cb-ins-header-actions">
          <button type="button" class="cb-tbtn cb-tbtn-accent" @click="addBlankCustomButton">
            <Plus :size="12" />
            <span>{{ $t('play.custom_blank_btn') }}</span>
          </button>
          <button type="button" class="cb-tbtn" @click="paletteOpen = false">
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
          @click="addButtonFromTemplate(tpl)"
        >
          <span>{{ tpl.label }}</span>
          <span v-if="tpl.trigger === 'toggle'" class="cb-pal-tag">锁</span>
          <span v-else-if="tpl.trigger === 'hold'" class="cb-pal-tag">按</span>
          <span v-else-if="tpl.type === 'macro'" class="cb-pal-tag">宏</span>
        </button>
      </div>
    </div>

    <!-- Empty-selection Edit Hint -->
    <div v-if="editing && selectedIds.size === 0 && !paletteOpen" class="cb-edit-hint" @pointerdown.stop>
      {{ $t('play.custom_edit_hint') }}
    </div>

    <!-- Single-Button Compact Floating Quick Action Bar (VoidLink-style non-blocking bar) -->
    <div
      v-if="editing && singleSelectedButton && !inspectorOpen"
      ref="quickBarRef"
      class="cb-quick-bar"
      :class="{ 'cb-panel-dragging': draggingPanelKey === 'quickBar' }"
      :style="panelStyle('quickBar')"
      @pointerdown.stop="onPanelPointerDown('quickBar', $event)"
      @click.stop
    >
      <span
        class="cb-drag-handle"
        :title="$t('play.custom_drag_panel_hint')"
        @dblclick.stop="resetPanelPosition('quickBar')"
      >
        <GripVertical :size="13" />
      </span>
      <span class="cb-qbar-name" @dblclick.stop="resetPanelPosition('quickBar')">{{ singleSelectedButton.label }}</span>
      <span class="cb-bar-sep"></span>

      <button
        v-if="supportsTriggerMode(singleSelectedButton.type)"
        type="button"
        class="cb-tbtn"
        :class="{ active: singleSelectedButton.trigger === 'toggle' || singleSelectedButton.trigger === 'autotap' }"
        @click="cycleTriggerMode(singleSelectedButton)"
        :title="$t('play.custom_trigger_mode')"
      >
        <span>{{ triggerModeLabel(singleSelectedButton.trigger) }}</span>
      </button>

      <button
        type="button"
        class="cb-tbtn"
        :class="{ active: singleSelectedButton.locked }"
        @click="toggleSelectedLock"
        :title="singleSelectedButton.locked ? $t('play.custom_unlock_btn') : $t('play.custom_lock_btn')"
      >
        <Lock v-if="singleSelectedButton.locked" :size="13" />
        <Unlock v-else :size="13" />
        <span class="cb-tbtn-text">{{ singleSelectedButton.locked ? $t('play.custom_fixed_lock') : $t('play.custom_free_move') }}</span>
      </button>

      <button type="button" class="cb-tbtn cb-tbtn-accent" @click="openInspector">
        <SlidersHorizontal :size="13" />
        <span>{{ $t('play.custom_btn_settings') }}</span>
      </button>

      <button type="button" class="cb-tbtn" @click="duplicateSelectedButtons" :title="$t('play.custom_duplicate_btn')">
        <Copy :size="13" />
      </button>

      <button
        type="button"
        class="cb-tbtn cb-tbtn-danger"
        @click="deleteSelectedButtons"
        :title="$t('play.custom_delete_btn')"
      >
        <Trash2 :size="13" />
      </button>
    </div>

    <!-- Multi-Select Batch Alignment & Action Bar -->
    <div
      v-if="editing && selectedIds.size >= 2"
      ref="batchBarRef"
      class="cb-quick-bar cb-batch-bar"
      :class="{ 'cb-panel-dragging': draggingPanelKey === 'batchBar' }"
      :style="panelStyle('batchBar')"
      @pointerdown.stop="onPanelPointerDown('batchBar', $event)"
      @click.stop
    >
      <span
        class="cb-drag-handle"
        :title="$t('play.custom_drag_panel_hint')"
        @dblclick.stop="resetPanelPosition('batchBar')"
      >
        <GripVertical :size="13" />
      </span>
      <span class="cb-qbar-name" @dblclick.stop="resetPanelPosition('batchBar')">{{ $t('play.custom_selected_count', { count: selectedIds.size }) }}</span>
      <span class="cb-bar-sep"></span>

      <button type="button" class="cb-tbtn" @click="alignSelected('left')" :title="$t('play.custom_align_left')">
        <AlignStartVertical :size="13" />
      </button>
      <button type="button" class="cb-tbtn" @click="alignSelected('centerX')" :title="$t('play.custom_align_cx')">
        <AlignCenterVertical :size="13" />
      </button>
      <button type="button" class="cb-tbtn" @click="alignSelected('right')" :title="$t('play.custom_align_right')">
        <AlignEndVertical :size="13" />
      </button>
      <button type="button" class="cb-tbtn" @click="alignSelected('top')" :title="$t('play.custom_align_top')">
        <AlignStartHorizontal :size="13" />
      </button>
      <button type="button" class="cb-tbtn" @click="alignSelected('centerY')" :title="$t('play.custom_align_cy')">
        <AlignCenterHorizontal :size="13" />
      </button>
      <button type="button" class="cb-tbtn" @click="alignSelected('bottom')" :title="$t('play.custom_align_bottom')">
        <AlignEndHorizontal :size="13" />
      </button>

      <template v-if="selectedIds.size >= 3">
        <span class="cb-bar-sep"></span>
        <button type="button" class="cb-tbtn" @click="distributeSelected('x')" :title="$t('play.custom_dist_h')">↔</button>
        <button type="button" class="cb-tbtn" @click="distributeSelected('y')" :title="$t('play.custom_dist_v')">↕</button>
      </template>

      <span class="cb-bar-sep"></span>
      <button type="button" class="cb-tbtn" @click="matchSizeSelected" :title="$t('play.custom_match_size')">
        <Maximize :size="13" />
      </button>
      <button type="button" class="cb-tbtn" @click="setBatchLock(true)" :title="$t('play.custom_lock_btn')">
        <Lock :size="13" />
      </button>
      <button type="button" class="cb-tbtn" @click="setBatchLock(false)" :title="$t('play.custom_unlock_btn')">
        <Unlock :size="13" />
      </button>
      <button type="button" class="cb-tbtn" @click="duplicateSelectedButtons" :title="$t('play.custom_duplicate_btn')">
        <Copy :size="13" />
      </button>
      <button type="button" class="cb-tbtn cb-tbtn-danger" @click="deleteSelectedButtons" :title="$t('play.custom_delete_btn')">
        <Trash2 :size="13" />
      </button>
      <button type="button" class="cb-tbtn" @click="clearSelection">
        <X :size="13" />
      </button>
    </div>

    <!-- Detailed 3-Tab Button Property Inspector (centered by default, freely draggable) -->
    <div
      v-if="editing && singleSelectedButton && inspectorOpen"
      ref="inspectorRef"
      class="cb-inspector"
      :class="{ 'cb-panel-dragging': draggingPanelKey === 'inspector' }"
      :style="panelStyle('inspector')"
      @pointerdown.stop
      @click.stop
    >
      <div
        class="cb-ins-header cb-drag-header"
        :title="$t('play.custom_drag_panel_hint')"
        @pointerdown="onPanelPointerDown('inspector', $event)"
        @dblclick.stop="resetPanelPosition('inspector')"
      >
        <div class="cb-ins-title">
          <GripVertical :size="13" class="cb-drag-icon" />
          <span>{{ $t('play.custom_btn_settings') }}</span>
          <span class="cb-ins-coords">{{ Math.round(singleSelectedButton.xPct) }}%, {{ Math.round(singleSelectedButton.yPct) }}%</span>
        </div>
        <div class="cb-ins-header-actions">
          <button
            type="button"
            class="cb-tbtn"
            :class="{ active: singleSelectedButton.locked }"
            @click="toggleSelectedLock"
            :title="singleSelectedButton.locked ? $t('play.custom_unlock_btn') : $t('play.custom_lock_btn')"
          >
            <Lock v-if="singleSelectedButton.locked" :size="13" />
            <Unlock v-else :size="13" />
          </button>
          <button type="button" class="cb-tbtn" @click="duplicateSelectedButtons" :title="$t('play.custom_duplicate_btn')">
            <Copy :size="13" />
          </button>
          <button
            type="button"
            class="cb-tbtn cb-tbtn-danger"
            @click="deleteSelectedButtons"
            :title="$t('play.custom_delete_btn')"
          >
            <Trash2 :size="13" />
          </button>
          <button type="button" class="cb-tbtn" @click="closeInspector">
            <X :size="13" />
          </button>
        </div>
      </div>

      <!-- Inspector Tabs -->
      <div class="cb-ins-tabs">
        <button
          type="button"
          class="cb-ins-tab"
          :class="{ active: inspectorTab === 'action' }"
          @click="inspectorTab = 'action'"
        >
          {{ $t('play.custom_tab_action') }}
        </button>
        <button
          type="button"
          class="cb-ins-tab"
          :class="{ active: inspectorTab === 'style' }"
          @click="inspectorTab = 'style'"
        >
          {{ $t('play.custom_tab_style') }}
        </button>
        <button
          type="button"
          class="cb-ins-tab"
          :class="{ active: inspectorTab === 'layout' }"
          @click="inspectorTab = 'layout'"
        >
          {{ $t('play.custom_tab_layout') }}
        </button>
      </div>

      <div
        class="cb-ins-body play-ui-scroll"
        @focusin="prepareControlUndo"
        @pointerdown="onInspectorBodyPointerDown"
        @input="commitControlUndoIfPending"
        @change="clearPendingControlUndo"
        @focusout="clearPendingControlUndo"
      >
        <!-- TAB 1: ACTION -->
        <template v-if="inspectorTab === 'action'">
          <div class="cb-ins-section">
            <div class="cb-ins-label mb-1">{{ $t('play.custom_action_type') }}</div>
            <div class="cb-seg cb-seg-wrap">
              <button
                v-for="t in ACTION_TYPES"
                :key="t.value"
                type="button"
                class="cb-seg-btn"
                :class="{ active: singleSelectedButton.type === t.value }"
                @click="changeButtonType(singleSelectedButton, t.value)"
              >
                {{ $t(t.labelKey) }}
              </button>
            </div>
          </div>

          <!-- Key / Combo Physical Key Recorder -->
          <div v-if="singleSelectedButton.type === 'key' || singleSelectedButton.type === 'combo'" class="cb-ins-section">
            <div class="cb-ins-label mb-1">{{ $t('play.custom_key_record') }}</div>
            <input
              type="text"
              readonly
              class="cb-input cb-recorder-input"
              :class="{ recording: isRecordingKey }"
              :value="isRecordingKey ? $t('play.custom_key_recording') : currentBindingPreview(singleSelectedButton)"
              @focus="isRecordingKey = true"
              @blur="isRecordingKey = false"
              @keydown.prevent.stop="onRecordKeyDown($event)"
            />
          </div>

          <!-- Modifiers (for combo) -->
          <div v-if="singleSelectedButton.type === 'combo'" class="cb-ins-section">
            <div class="cb-ins-label mb-1">{{ $t('play.custom_modifiers') }}</div>
            <div class="cb-seg">
              <button
                v-for="m in MODIFIER_OPTIONS"
                :key="m.vk"
                type="button"
                class="cb-seg-btn"
                :class="{ active: singleSelectedButton.modifiers.includes(m.vk) }"
                @click="toggleComboModifier(singleSelectedButton, m.vk)"
              >
                {{ m.symbol }}
              </button>
            </div>
          </div>

          <!-- Key Selector (for key & combo) -->
          <div v-if="singleSelectedButton.type === 'key' || singleSelectedButton.type === 'combo'" class="cb-ins-row">
            <label class="cb-ins-label">{{ $t('play.custom_key_code') }}</label>
            <select
              class="cb-select"
              :value="singleSelectedButton.vk"
              @change="onSelectKeyVk(singleSelectedButton, Number($event.target.value))"
            >
              <option v-if="singleSelectedButton.type === 'combo'" :value="0">—</option>
              <optgroup v-for="g in KEY_GROUPS" :key="g.group" :label="g.group">
                <option v-for="k in g.keys" :key="k.vk" :value="k.vk">
                  {{ k.label }}
                </option>
              </optgroup>
            </select>
          </div>

          <!-- Mouse Button Selector -->
          <div v-if="singleSelectedButton.type === 'mouse'" class="cb-ins-row">
            <label class="cb-ins-label">{{ $t('play.custom_mouse_btn') }}</label>
            <select
              class="cb-select"
              :value="singleSelectedButton.mouseButton"
              @change="onSelectMouseButton(singleSelectedButton, Number($event.target.value))"
            >
              <option v-for="m in MOUSE_BUTTON_OPTIONS" :key="m.value" :value="m.value">
                {{ m.label }}
              </option>
            </select>
          </div>

          <!-- Scroll Options -->
          <template v-if="singleSelectedButton.type === 'scroll'">
            <div class="cb-ins-row">
              <label class="cb-ins-label">{{ $t('play.custom_scroll_dir') }}</label>
              <select
                class="cb-select"
                :value="singleSelectedButton.scrollDir"
                @change="onSelectScrollDir(singleSelectedButton, $event.target.value)"
              >
                <option v-for="s in SCROLL_DIRECTION_OPTIONS" :key="s.value" :value="s.value">
                  {{ s.label }}
                </option>
              </select>
            </div>
            <div class="cb-ins-row">
              <span class="cb-ins-label">{{ $t('play.custom_scroll_step') }}: <strong>{{ singleSelectedButton.scrollStep }}</strong></span>
              <input type="range" class="cb-range" min="1" max="12" step="1" v-model.number="singleSelectedButton.scrollStep" />
            </div>
          </template>

          <!-- Text Snippet -->
          <div v-if="singleSelectedButton.type === 'text'" class="cb-ins-section">
            <label class="cb-ins-label mb-1">{{ $t('play.custom_text_payload') }}</label>
            <input
              type="text"
              class="cb-input"
              v-model="singleSelectedButton.text"
              :placeholder="$t('play.custom_text_placeholder')"
              maxlength="256"
            />
          </div>

          <!-- Macro Sequence Builder (VoidLink-style multi-step macro) -->
          <div v-if="singleSelectedButton.type === 'macro'" class="cb-ins-section">
            <div class="cb-ins-row mb-1">
              <span class="cb-ins-label">{{ $t('play.custom_macro_steps') }} ({{ singleSelectedButton.macroSteps.length }})</span>
              <div class="cb-seg">
                <button type="button" class="cb-seg-btn" @click="addMacroStep(singleSelectedButton, 'combo')">+键</button>
                <button type="button" class="cb-seg-btn" @click="addMacroStep(singleSelectedButton, 'text')">+文本</button>
                <button type="button" class="cb-seg-btn" @click="addMacroStep(singleSelectedButton, 'delay')">+延时</button>
              </div>
            </div>

            <div v-if="singleSelectedButton.macroSteps.length === 0" class="cb-macro-empty">
              {{ $t('play.custom_macro_empty') }}
            </div>

            <div v-for="(step, sIdx) in singleSelectedButton.macroSteps" :key="sIdx" class="cb-macro-step">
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
                    <option v-for="k in g.keys" :key="k.vk" :value="k.vk">{{ k.short }}</option>
                  </optgroup>
                </select>
              </template>

              <button type="button" class="cb-tbtn cb-tbtn-danger cb-macro-del" @click="removeMacroStep(singleSelectedButton, sIdx)">
                <X :size="11" />
              </button>
            </div>
          </div>

          <!-- Client Action Selector -->
          <div v-if="singleSelectedButton.type === 'action'" class="cb-ins-row">
            <label class="cb-ins-label">{{ $t('play.custom_client_action') }}</label>
            <select
              class="cb-select"
              :value="singleSelectedButton.action"
              @change="onSelectClientAction(singleSelectedButton, $event.target.value)"
            >
              <option v-for="a in CLIENT_ACTION_OPTIONS" :key="a.value" :value="a.value">
                {{ $t(a.labelKey) }}
              </option>
            </select>
          </div>

          <!-- Trigger Mode (Tap / Hold / Toggle / Auto-Tap) -->
          <div v-if="supportsTriggerMode(singleSelectedButton.type)" class="cb-ins-section">
            <div class="cb-ins-label mb-1">{{ $t('play.custom_trigger_mode') }}</div>
            <div class="cb-seg cb-seg-wrap">
              <button
                type="button"
                class="cb-seg-btn"
                :class="{ active: singleSelectedButton.trigger === 'tap' }"
                @click="setTriggerMode(singleSelectedButton, 'tap')"
              >
                {{ $t('play.custom_trigger_tap') }}
              </button>
              <button
                v-if="singleSelectedButton.type !== 'macro'"
                type="button"
                class="cb-seg-btn"
                :class="{ active: singleSelectedButton.trigger === 'hold' }"
                @click="setTriggerMode(singleSelectedButton, 'hold')"
              >
                {{ $t('play.custom_trigger_hold') }}
              </button>
              <button
                v-if="singleSelectedButton.type !== 'scroll' && singleSelectedButton.type !== 'macro'"
                type="button"
                class="cb-seg-btn"
                :class="{ active: singleSelectedButton.trigger === 'toggle' }"
                @click="setTriggerMode(singleSelectedButton, 'toggle')"
              >
                {{ $t('play.custom_trigger_toggle') }}
              </button>
              <button
                type="button"
                class="cb-seg-btn"
                :class="{ active: singleSelectedButton.trigger === 'autotap' }"
                @click="setTriggerMode(singleSelectedButton, 'autotap')"
              >
                {{ $t('play.custom_trigger_autotap') }}
              </button>
            </div>
          </div>

          <!-- Auto-Tap Interval -->
          <div v-if="singleSelectedButton.trigger === 'autotap'" class="cb-ins-row">
            <span class="cb-ins-label">{{ $t('play.custom_autotap_ms') }}: <strong>{{ singleSelectedButton.autoTapMs }} ms</strong></span>
            <input type="range" class="cb-range" min="40" max="1000" step="20" v-model.number="singleSelectedButton.autoTapMs" />
          </div>
        </template>

        <!-- TAB 2: STYLE -->
        <template v-else-if="inspectorTab === 'style'">
          <div class="cb-ins-row">
            <label class="cb-ins-label">{{ $t('play.custom_label') }}</label>
            <input type="text" class="cb-input" v-model="singleSelectedButton.label" maxlength="24" />
          </div>

          <!-- macOS Symbol Quick Picks -->
          <div class="cb-symbol-bar">
            <button
              v-for="sym in SYMBOL_QUICK_PICKS"
              :key="sym"
              type="button"
              class="cb-sym-btn"
              @click="appendSymbol(singleSelectedButton, sym)"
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
                :class="{ active: singleSelectedButton.shape === 'rounded' }"
                @click="setShapePreset(singleSelectedButton, 'rounded')"
              >
                {{ $t('play.custom_shape_rounded') }}
              </button>
              <button
                type="button"
                class="cb-seg-btn"
                :class="{ active: singleSelectedButton.shape === 'pill' }"
                @click="setShapePreset(singleSelectedButton, 'pill')"
              >
                {{ $t('play.custom_shape_pill') }}
              </button>
              <button
                type="button"
                class="cb-seg-btn"
                :class="{ active: singleSelectedButton.shape === 'circle' }"
                @click="setShapePreset(singleSelectedButton, 'circle')"
              >
                {{ $t('play.custom_shape_circle') }}
              </button>
            </div>
          </div>

          <div class="cb-ins-row">
            <span class="cb-ins-label">
              {{ $t('play.custom_corner_radius') }}:
              <strong>{{ singleSelectedButton.borderRadius === null ? $t('play.custom_auto') : `${singleSelectedButton.borderRadius}px` }}</strong>
            </span>
            <input
              type="range"
              class="cb-range"
              min="0"
              max="40"
              step="2"
              :value="singleSelectedButton.borderRadius ?? (singleSelectedButton.shape === 'rounded' ? 10 : 40)"
              @input="singleSelectedButton.borderRadius = Number($event.target.value)"
            />
          </div>

          <div class="cb-ins-row">
            <span class="cb-ins-label">{{ $t('play.custom_border_width') }}: <strong>{{ singleSelectedButton.borderWidth }}px</strong></span>
            <input type="range" class="cb-range" min="0" max="3" step="1" v-model.number="singleSelectedButton.borderWidth" />
          </div>

          <div class="cb-ins-row">
            <span class="cb-ins-label">{{ $t('play.custom_tone') }}</span>
            <div class="cb-tone-dots">
              <button
                v-for="tone in TONE_OPTIONS"
                :key="tone"
                type="button"
                class="cb-tone-dot"
                :class="[`cb-dot-${tone}`, { active: singleSelectedButton.tone === tone }]"
                @click="setButtonTone(singleSelectedButton, tone)"
              ></button>
            </div>
          </div>

          <div class="cb-ins-row">
            <span class="cb-ins-label">{{ $t('play.custom_width') }}: <strong>{{ singleSelectedButton.width }}</strong></span>
            <input type="range" class="cb-range" min="32" max="160" step="2" v-model.number="singleSelectedButton.width" />
          </div>
          <div class="cb-ins-row">
            <span class="cb-ins-label">{{ $t('play.custom_height') }}: <strong>{{ singleSelectedButton.height }}</strong></span>
            <input type="range" class="cb-range" min="28" max="110" step="2" v-model.number="singleSelectedButton.height" />
          </div>
          <div class="cb-ins-row">
            <span class="cb-ins-label">{{ $t('play.custom_font_size') }}: <strong>{{ singleSelectedButton.fontSize }}</strong></span>
            <input type="range" class="cb-range" min="10" max="22" step="1" v-model.number="singleSelectedButton.fontSize" />
          </div>
          <div class="cb-ins-row">
            <span class="cb-ins-label">
              {{ $t('play.custom_btn_opacity') }}:
              <strong>{{ singleSelectedButton.opacity === null ? $t('play.custom_inherit') : `${Math.round(singleSelectedButton.opacity * 100)}%` }}</strong>
            </span>
            <div class="d-flex align-items-center gap-1">
              <input
                type="range"
                class="cb-range"
                style="width: 90px"
                min="0.2"
                max="1"
                step="0.05"
                :value="singleSelectedButton.opacity ?? state.globalOpacity"
                @input="singleSelectedButton.opacity = Number($event.target.value)"
              />
              <button
                v-if="singleSelectedButton.opacity !== null"
                type="button"
                class="cb-tbtn"
                @click="resetButtonOpacity(singleSelectedButton)"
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
                :class="{ active: !singleSelectedButton.locked }"
                @click="setButtonLocked(singleSelectedButton, false)"
              >
                <Move :size="11" />
                <span>{{ $t('play.custom_free_move') }}</span>
              </button>
              <button
                type="button"
                class="cb-seg-btn"
                :class="{ active: singleSelectedButton.locked }"
                @click="setButtonLocked(singleSelectedButton, true)"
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
              <button type="button" class="cb-tbtn" @click="nudgeSelected(-0.5, 0)">←</button>
              <button type="button" class="cb-tbtn" @click="nudgeSelected(0, -0.5)">↑</button>
              <button type="button" class="cb-tbtn" @click="nudgeSelected(0, 0.5)">↓</button>
              <button type="button" class="cb-tbtn" @click="nudgeSelected(0.5, 0)">→</button>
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
                v-model.number="singleSelectedButton.xPct"
              />
              <input
                type="number"
                class="cb-input cb-coord-num"
                min="6"
                max="96"
                step="0.5"
                v-model.number="singleSelectedButton.yPct"
              />
            </div>
          </div>

          <div class="cb-ins-row">
            <span class="cb-ins-label">{{ $t('play.custom_quick_place') }}</span>
            <div class="cb-seg">
              <button type="button" class="cb-seg-btn" @click="quickPlace(singleSelectedButton, 'left')">左</button>
              <button type="button" class="cb-seg-btn" @click="quickPlace(singleSelectedButton, 'centerX')">中</button>
              <button type="button" class="cb-seg-btn" @click="quickPlace(singleSelectedButton, 'right')">右</button>
              <button type="button" class="cb-seg-btn" @click="quickPlace(singleSelectedButton, 'centerY')">垂中</button>
            </div>
          </div>

          <div class="cb-ins-row">
            <span class="cb-ins-label">{{ $t('play.custom_layer_order') }}</span>
            <div class="cb-seg">
              <button type="button" class="cb-seg-btn" @click="moveButtonLayer(singleSelectedButton, 'front')">{{ $t('play.custom_bring_front') }}</button>
              <button type="button" class="cb-seg-btn" @click="moveButtonLayer(singleSelectedButton, 'back')">{{ $t('play.custom_send_back') }}</button>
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
            :disabled="undoStack.length === 0"
            @click="undo"
            :title="$t('play.custom_undo')"
          >
            <Undo2 :size="12" />
            <span>{{ $t('play.custom_undo_short') }}</span>
          </button>
          <button
            type="button"
            class="cb-tbtn"
            :disabled="redoStack.length === 0"
            @click="redo"
            :title="$t('play.custom_redo')"
          >
            <Redo2 :size="12" />
          </button>
        </div>
        <div class="cb-ins-footer-group">
          <button type="button" class="cb-tbtn cb-tbtn-cancel" @click="cancelInspector">
            <X :size="12" />
            <span>{{ $t('play.custom_cancel_edit') }}</span>
          </button>
          <button type="button" class="cb-tbtn cb-tbtn-done" @click="confirmInspector">
            <Check :size="12" />
            <span>{{ openedViaQuickRightHold ? $t('play.custom_save_edit') : $t('play.custom_apply_btn') }}</span>
          </button>
        </div>
      </div>
    </div>

    <!-- JSON Import / Export Modal (Single Profile & All Profiles Bundle) -->
    <div v-if="transferModal.open" class="cb-modal-backdrop" @pointerdown.stop @click.stop="transferModal.open = false">
      <div
        ref="transferModalRef"
        class="cb-modal"
        :class="{
          'cb-modal-custom-pos': Boolean(panelPositions.transferModal),
          'cb-panel-dragging': draggingPanelKey === 'transferModal',
        }"
        :style="panelStyle('transferModal')"
        @click.stop
      >
        <div
          class="cb-ins-header cb-drag-header"
          :title="$t('play.custom_drag_panel_hint')"
          @pointerdown="onPanelPointerDown('transferModal', $event)"
          @dblclick.stop="resetPanelPosition('transferModal')"
        >
          <span class="cb-ins-title">
            <GripVertical :size="13" class="cb-drag-icon" />
            <span>{{ $t('play.custom_import_export') }}</span>
          </span>
          <button type="button" class="cb-tbtn" @click="transferModal.open = false">
            <X :size="14" />
          </button>
        </div>
        <div class="cb-modal-body">
          <div class="cb-modal-toolbar">
            <div class="cb-seg">
              <button
                type="button"
                class="cb-seg-btn"
                :class="{ active: transferModal.mode === 'export' }"
                @click="switchTransferMode('export')"
              >
                <Download :size="12" />
                <span>{{ $t('play.custom_export_json') }}</span>
              </button>
              <button
                type="button"
                class="cb-seg-btn"
                :class="{ active: transferModal.mode === 'import' }"
                @click="switchTransferMode('import')"
              >
                <Upload :size="12" />
                <span>{{ $t('play.custom_import_json') }}</span>
              </button>
            </div>

            <div v-if="transferModal.mode === 'export'" class="cb-seg">
              <button
                type="button"
                class="cb-seg-btn"
                :class="{ active: transferModal.exportScope === 'current' }"
                @click="setExportScope('current')"
              >
                {{ $t('play.custom_export_current') }}
              </button>
              <button
                type="button"
                class="cb-seg-btn"
                :class="{ active: transferModal.exportScope === 'all' }"
                @click="setExportScope('all')"
              >
                {{ $t('play.custom_export_all') }}
              </button>
            </div>
          </div>

          <div v-if="transferModal.mode === 'export'" class="cb-modal-summary">
            {{ exportSummaryText }}
          </div>

          <div
            class="cb-dropzone"
            :class="{ 'cb-dropzone-over': transferModal.dragOver }"
            @dragover.prevent="transferModal.mode === 'import' && (transferModal.dragOver = true)"
            @dragleave="transferModal.dragOver = false"
            @drop.prevent="onImportFileDrop"
          >
            <textarea
              class="cb-textarea"
              v-model="transferModal.text"
              :readonly="transferModal.mode === 'export'"
              :placeholder="$t('play.custom_import_placeholder')"
              rows="8"
            ></textarea>
          </div>

          <!-- Import live preview & options -->
          <template v-if="transferModal.mode === 'import'">
            <div v-if="importPreview.ok" class="cb-modal-preview">
              {{ importPreview.summary }}
            </div>
            <div v-else-if="transferModal.text.trim()" class="cb-modal-error">
              {{ importPreview.error }}
            </div>

            <div v-if="importPreview.ok && importPreview.profiles.length === 1" class="cb-import-options">
              <div class="cb-ins-row">
                <label class="cb-ins-label">{{ $t('play.custom_profile_name') }}</label>
                <input
                  type="text"
                  class="cb-input"
                  v-model="transferModal.importName"
                  maxlength="40"
                  :placeholder="importPreview.profiles[0].name"
                />
              </div>
              <div class="cb-ins-row">
                <span class="cb-ins-label">{{ $t('play.custom_import_strategy') }}</span>
                <div class="cb-seg">
                  <button
                    type="button"
                    class="cb-seg-btn"
                    :class="{ active: transferModal.importStrategy === 'new' }"
                    @click="transferModal.importStrategy = 'new'"
                  >
                    {{ $t('play.custom_import_as_new') }}
                  </button>
                  <button
                    type="button"
                    class="cb-seg-btn"
                    :class="{ active: transferModal.importStrategy === 'replace' }"
                    @click="transferModal.importStrategy = 'replace'"
                  >
                    {{ $t('play.custom_import_replace_current') }}
                  </button>
                </div>
              </div>
            </div>
          </template>

          <div v-if="transferModal.error" class="cb-modal-error">{{ transferModal.error }}</div>

          <div class="cb-modal-footer">
            <template v-if="transferModal.mode === 'export'">
              <button type="button" class="cb-tbtn" @click="transferModal.open = false">
                {{ $t('play.custom_close') }}
              </button>
              <button type="button" class="cb-tbtn cb-tbtn-accent" @click="copyExportJson">
                <Copy :size="13" />
                <span>{{ $t('play.custom_copy_json') }}</span>
              </button>
              <button type="button" class="cb-tbtn cb-tbtn-done" @click="downloadExportJson">
                <Download :size="13" />
                <span>{{ $t('play.custom_download_json') }}</span>
              </button>
            </template>
            <template v-else>
              <label class="cb-tbtn" style="margin: 0; margin-right: auto">
                <Upload :size="13" />
                <span>{{ $t('play.custom_load_file') }}</span>
                <input type="file" accept=".json,application/json" style="display: none" @change="onImportFileChange" />
              </label>
              <button type="button" class="cb-tbtn" @click="transferModal.open = false">
                {{ $t('play.custom_cancel_edit') }}
              </button>
              <button
                type="button"
                class="cb-tbtn cb-tbtn-done"
                :disabled="!importPreview.ok"
                @click="commitImportJson"
              >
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
import { computed, getCurrentInstance, nextTick, onBeforeUnmount, onMounted, reactive, ref, watch } from 'vue';
import {
  AlignCenterHorizontal,
  AlignCenterVertical,
  AlignEndHorizontal,
  AlignEndVertical,
  AlignStartHorizontal,
  AlignStartVertical,
  ArrowDownUp,
  Check,
  CheckSquare,
  Copy,
  Download,
  EyeOff,
  FilePlus2,
  FolderCog,
  Grid3x3,
  GripVertical,
  Layers,
  Lock,
  Maximize,
  Move,
  Pencil,
  Plus,
  Redo2,
  RotateCcw,
  SlidersHorizontal,
  Trash2,
  Undo2,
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
  BUILTIN_PRESETS_VERSION,
  CLIENT_ACTION_OPTIONS,
  KEY_GROUPS,
  MODIFIER_OPTIONS,
  MOUSE_BUTTON_OPTIONS,
  SCROLL_DIRECTION_OPTIONS,
  SYMBOL_QUICK_PICKS,
  TONE_OPTIONS,
  WIDGET_PALETTE_GROUPS,
  createBuiltinProfiles,
  createButtonId,
  createNewButton,
  createProfileId,
  exportAllProfilesJson,
  exportProfileJson,
  formatComboLabel,
  getRecommendedProfileId,
  modifiersToMask,
  parseImportedProfilesJson,
  sanitizeButton,
  sanitizeMacroStep,
  sanitizeProfile,
  vkToShortLabel,
} from './custom_buttons.js';

const ACTION_TYPES = [
  { value: 'key', labelKey: 'play.custom_type_key' },
  { value: 'combo', labelKey: 'play.custom_type_combo' },
  { value: 'macro', labelKey: 'play.custom_type_macro' },
  { value: 'mouse', labelKey: 'play.custom_type_mouse' },
  { value: 'scroll', labelKey: 'play.custom_type_scroll' },
  { value: 'text', labelKey: 'play.custom_type_text' },
  { value: 'action', labelKey: 'play.custom_type_action' },
];

const MAX_UNDO_HISTORY = 40;
const RIGHT_HOLD_EDIT_MS = 380;
const MAX_IMPORT_FILE_BYTES = 1024 * 1024;

const props = defineProps({
  session: { type: Object, default: null },
  state: { type: Object, required: true },
  editing: { type: Boolean, default: false },
  visible: { type: Boolean, default: false },
  isStreaming: { type: Boolean, default: false },
  softKeyboardOpen: { type: Boolean, default: false },
  keyboardLiftY: { type: Number, default: 0 },
  hostPlatform: { type: String, default: '' },
});

const emit = defineEmits(['update:editing', 'client-action', 'update-kb-anchor', 'toast']);
const instance = getCurrentInstance();

function t(key, params) {
  const fn = instance?.proxy?.$t;
  return typeof fn === 'function' ? fn(key, params) : key;
}

const rootRef = ref(null);
const editBarRef = ref(null);
const profileManagerRef = ref(null);
const paletteRef = ref(null);
const quickBarRef = ref(null);
const batchBarRef = ref(null);
const inspectorRef = ref(null);
const transferModalRef = ref(null);

const selectedIds = reactive(new Set());
const multiSelectMode = ref(false);
const inspectorOpen = ref(false);
const inspectorTab = ref('action');
const paletteOpen = ref(false);
const activePaletteGroup = ref(WIDGET_PALETTE_GROUPS[0].id);
const profileManagerOpen = ref(false);
const newProfileName = ref('');
const renamingProfileId = ref(null);
const renameBuffer = ref('');
const isRecordingKey = ref(false);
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
  mode: 'export', // 'export' | 'import'
  exportScope: 'current', // 'current' | 'all'
  exportProfileId: null,
  text: '',
  error: '',
  dragOver: false,
  importName: '',
  importStrategy: 'new', // 'new' | 'replace'
});

// Runtime active state
const pressedIds = reactive(new Set());
const toggledIds = reactive(new Set());
const autoTapTimers = reactive(new Map()); // btnId -> intervalId
const activePointers = new Map(); // pointerId -> { btn, repeatTimer }
const runtimeDrags = new Map(); // pointerId -> { btn, startX, startY, origX, origY, moved, holdTimer, holdLatched, isAction }
const runtimeDraggingIds = reactive(new Set());
let suppressClickBtnId = null;
let suppressClickTimer = null;
const heldVks = new Set();
const heldMouseButtons = new Set();
let macroRunToken = 0;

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

const singleSelectedButton = computed(() => {
  if (selectedIds.size !== 1) return null;
  const onlyId = selectedIds.values().next().value;
  return activeButtons.value.find((b) => b.id === onlyId) || null;
});

const currentPaletteItems = computed(() => {
  const g = WIDGET_PALETTE_GROUPS.find((item) => item.id === activePaletteGroup.value);
  return g ? g.items : [];
});

const allButtonsLocked = computed(() => {
  return activeButtons.value.length > 0 && activeButtons.value.every((b) => b.locked);
});

const fabStyle = computed(() => {
  const pos = props.state.fabPos || { xPct: 95, yPct: 32 };
  return {
    left: `${pos.xPct}%`,
    top: `${pos.yPct}%`,
  };
});

function getPanelElement(key) {
  switch (key) {
    case 'editBar':
      return editBarRef.value;
    case 'profileManager':
      return profileManagerRef.value;
    case 'palette':
      return paletteRef.value;
    case 'quickBar':
      return quickBarRef.value;
    case 'batchBar':
      return batchBarRef.value;
    case 'inspector':
      return inspectorRef.value;
    case 'transferModal':
      return transferModalRef.value;
    default:
      return null;
  }
}

function panelStyle(key) {
  const pos = panelPositions[key];
  if (!pos) return {};
  return {
    left: `${pos.x}px`,
    top: `${pos.y}px`,
    right: 'auto',
    bottom: 'auto',
    transform: 'none',
  };
}

function clampPanelPosition(key) {
  const pos = panelPositions[key];
  const el = getPanelElement(key);
  if (!pos || !el) return;
  const rect = el.getBoundingClientRect();
  if (!rect.width && !rect.height) return;
  const pad = 8;
  const maxX = Math.max(pad, window.innerWidth - rect.width - pad);
  const maxY = Math.max(pad, window.innerHeight - rect.height - pad);
  pos.x = Math.round(Math.max(pad, Math.min(maxX, pos.x)));
  pos.y = Math.round(Math.max(pad, Math.min(maxY, pos.y)));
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
  const el = getPanelElement(key);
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
  const pad = 8;
  const maxX = Math.max(pad, window.innerWidth - panelDragSession.width - pad);
  const maxY = Math.max(pad, window.innerHeight - panelDragSession.height - pad);
  const nextX = Math.round(Math.max(pad, Math.min(maxX, panelDragSession.origX + dx)));
  const nextY = Math.round(Math.max(pad, Math.min(maxY, panelDragSession.origY + dy)));
  panelPositions[panelDragSession.key] = { x: nextX, y: nextY };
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

watch(
  () => props.editing,
  (isEdit) => {
    if (isEdit) {
      releaseAllVirtualInputs();
      props.state.collapsed = false;
      profileManagerOpen.value = false;
      renamingProfileId.value = null;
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
    } else {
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
      renamingProfileId.value = null;
      paletteOpen.value = false;
      inspectorOpen.value = false;
      multiSelectMode.value = false;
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

function onInspectorBodyPointerDown(e) {
  if (e.target instanceof Element && e.target.closest('input, textarea')) {
    prepareControlUndo(e);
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
  if (btn.type === 'action' && btn.action === 'soft_keyboard' && props.softKeyboardOpen) return true;
  return false;
}

function computeButtonAnchor(btn) {
  const vw = window.innerWidth || 1;
  const vh = window.innerHeight || 1;
  const x = Math.round((btn.xPct / 100) * vw);
  const y = Math.round(Math.min(vh, (btn.yPct / 100) * vh + (btn.height || 40) / 2 + 12));
  return { x, y };
}

function buttonStyle(btn) {
  const op = btn.opacity !== null && btn.opacity !== undefined ? btn.opacity : props.state.globalOpacity;
  const halfW = Math.ceil((btn.width || 54) / 2) + 6;
  const halfH = Math.ceil((btn.height || 42) / 2) + 6;
  const style = {
    left: `clamp(${halfW}px, ${btn.xPct}%, calc(100vw - ${halfW}px))`,
    top: `clamp(${halfH}px, ${btn.yPct}%, calc(100vh - ${halfH}px))`,
    width: `${btn.width}px`,
    height: `${btn.height}px`,
    fontSize: `${btn.fontSize || 13}px`,
    borderWidth: `${btn.borderWidth ?? 1}px`,
    opacity: props.editing ? Math.max(0.45, op) : op,
  };
  if (btn.borderRadius !== null && btn.borderRadius !== undefined) {
    style.borderRadius = `${btn.borderRadius}px`;
  }
  // Keep the soft keyboard button lifted alongside the raised stream screen so it stays reachable above the OS keyboard
  if (
    !props.editing &&
    props.softKeyboardOpen &&
    props.keyboardLiftY < 0 &&
    btn.type === 'action' &&
    btn.action === 'soft_keyboard'
  ) {
    style.transform = `translate(-50%, calc(-50% + ${props.keyboardLiftY}px))`;
  }
  return style;
}

function onLayerMouseDown(e) {
  // In runtime mode, prevent default mousedown so tapping custom buttons NEVER steals
  // focus from the hidden soft-keyboard input (fixing soft keyboard dismissing on tap).
  if (!props.editing) {
    e.preventDefault();
  }
  e.stopPropagation();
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

function sendComboPulse(modVks = [], vk = 0, extraMask = 0) {
  const mask = modifiersToMask(modVks) | extraMask;
  for (const mvk of modVks) {
    sendBinary(encodeKeyboardPacket(mvk, true, mask, 0));
  }
  if (vk) {
    sendBinary(encodeKeyboardPacket(vk, true, mask, 0));
    sendBinary(encodeKeyboardPacket(vk, false, mask, 0));
  }
  for (let i = modVks.length - 1; i >= 0; i--) {
    sendBinary(encodeKeyboardPacket(modVks[i], false, 0, 0));
  }
}

async function runMacroSequence(btn) {
  const token = macroRunToken;
  const steps = Array.isArray(btn.macroSteps) ? btn.macroSteps : [];
  for (const step of steps) {
    if (token !== macroRunToken || !props.isStreaming || props.editing) return;
    if (step.kind === 'delay') {
      await new Promise((r) => setTimeout(r, Math.max(10, Number(step.delayMs) || 60)));
    } else if (step.kind === 'text') {
      if (step.text) {
        const packets = encodeUtf8TextPackets(step.text);
        for (const pkt of packets) sendBinary(pkt);
      }
    } else if (step.kind === 'key') {
      const mask = getActiveToggledModMask();
      sendBinary(encodeKeyboardPacket(step.vk, true, mask, 0));
      sendBinary(encodeKeyboardPacket(step.vk, false, 0, 0));
    } else {
      sendComboPulse(step.modifiers || [], step.vk || 0, getActiveToggledModMask());
    }
  }
}

function fireSinglePulse(btn) {
  if (btn.type === 'key') {
    const mask = getActiveToggledModMask();
    sendBinary(encodeKeyboardPacket(btn.vk, true, mask, 0));
    sendBinary(encodeKeyboardPacket(btn.vk, false, 0, 0));
  } else if (btn.type === 'combo') {
    sendComboPulse(btn.modifiers, btn.vk, getActiveToggledModMask());
  } else if (btn.type === 'mouse') {
    sendBinary(encodeMouseButtonPacket(btn.mouseButton, true));
    sendBinary(encodeMouseButtonPacket(btn.mouseButton, false));
  } else if (btn.type === 'scroll') {
    dispatchScroll(btn);
  } else if (btn.type === 'macro') {
    runMacroSequence(btn);
  }
}

function toggleAutoTap(btn) {
  const existing = autoTapTimers.get(btn.id);
  if (existing) {
    clearInterval(existing);
    autoTapTimers.delete(btn.id);
    return;
  }
  fireSinglePulse(btn);
  const intervalMs = Math.max(40, Number(btn.autoTapMs) || 120);
  const id = setInterval(() => {
    if (!props.isStreaming || props.editing) {
      clearInterval(id);
      autoTapTimers.delete(btn.id);
      return;
    }
    fireSinglePulse(btn);
  }, intervalMs);
  autoTapTimers.set(btn.id, id);
}

function triggerButtonDown(btn, pointerId) {
  vibrateTap();

  if (btn.type === 'text') {
    if (btn.text) {
      const packets = encodeUtf8TextPackets(btn.text);
      for (const pkt of packets) sendBinary(pkt);
    }
    return;
  }

  if (btn.trigger === 'autotap' && supportsTriggerMode(btn.type)) {
    toggleAutoTap(btn);
    return;
  }

  if (btn.type === 'macro') {
    runMacroSequence(btn);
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
      sendComboPulse(btn.modifiers, btn.vk, getActiveToggledModMask());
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

function clearRuntimeDrag(pointerId) {
  const rd = runtimeDrags.get(pointerId);
  if (!rd) return null;
  if (rd.holdTimer) clearTimeout(rd.holdTimer);
  runtimeDrags.delete(pointerId);
  runtimeDraggingIds.delete(rd.btn.id);
  return rd;
}

function releaseAllVirtualInputs() {
  macroRunToken += 1;
  clearRightHold();

  for (const [, rd] of runtimeDrags.entries()) {
    if (rd.holdTimer) clearTimeout(rd.holdTimer);
  }
  runtimeDrags.clear();
  runtimeDraggingIds.clear();

  for (const [, entry] of activePointers.entries()) {
    if (entry.repeatTimer) clearInterval(entry.repeatTimer);
  }
  activePointers.clear();

  for (const [, timerId] of autoTapTimers.entries()) {
    clearInterval(timerId);
  }
  autoTapTimers.clear();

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
      origins.set(m.id, { xPct: m.xPct, yPct: m.yPct });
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
  // 1) Action buttons (soft_keyboard, fullscreen, clipboard, etc.) MUST execute in @click
  //    so iOS/mobile Safari preserves user activation and keeps the native keyboard open.
  //    If the button is Free-Move (!btn.locked), also track movement so dragging works
  //    directly during streaming without entering Edit Mode!
  if (btn.type === 'action') {
    pressedIds.add(btn.id);
    if (!btn.locked) {
      runtimeDrags.set(e.pointerId, {
        btn,
        startX: e.clientX,
        startY: e.clientY,
        origX: btn.xPct,
        origY: btn.yPct,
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

  // 2) Fixed button (btn.locked === true): 0ms instant response, never drags in runtime mode
  if (btn.locked) {
    triggerButtonDown(btn, e.pointerId);
    return;
  }

  // 3) Free-Move button (btn.locked === false): directly draggable in runtime mode!
  //    - Tap (< 8px move): triggers normally on release
  //    - Drag (>= 8px move): glides smoothly to new spot with zero accidental keystroke
  //    - Hold trigger: steady press for 170ms latches remote hold until release
  const rd = {
    btn,
    startX: e.clientX,
    startY: e.clientY,
    origX: btn.xPct,
    origY: btn.yPct,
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

  const vw = window.innerWidth || 1;
  const vh = window.innerHeight || 1;
  rd.btn.xPct = Math.round(Math.max(2, Math.min(98, rd.origX + (dx / vw) * 100)) * 10) / 10;
  rd.btn.yPct = Math.round(Math.max(6, Math.min(96, rd.origY + (dy / vh) * 100)) * 10) / 10;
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
    // Quick tap on a movable hold button -> send a crisp single pulse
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

  const vw = window.innerWidth || 1;
  const vh = window.innerHeight || 1;
  let dXPct = (dxPx / vw) * 100;
  let dYPct = (dyPx / vh) * 100;

  let snappedGuideX = null;
  let snappedGuideY = null;

  const leadOrig = dragState.value.origins.get(dragState.value.leadId) || dragState.value.origins.values().next().value;
  if (leadOrig) {
    let leadNextX = Math.max(2, Math.min(98, leadOrig.xPct + dXPct));
    let leadNextY = Math.max(6, Math.min(96, leadOrig.yPct + dYPct));

    if (props.state.snapToGrid) {
      const snapTol = 1.4;
      if (Math.abs(leadNextX - 50) <= snapTol) {
        leadNextX = 50;
        snappedGuideX = 50;
      }
      if (Math.abs(leadNextY - 50) <= snapTol) {
        leadNextY = 50;
        snappedGuideY = 50;
      }

      for (const other of activeButtons.value) {
        if (dragState.value.activeIds.has(other.id)) continue;
        if (snappedGuideX === null && Math.abs(leadNextX - other.xPct) <= snapTol) {
          leadNextX = other.xPct;
          snappedGuideX = other.xPct;
        }
        if (snappedGuideY === null && Math.abs(leadNextY - other.yPct) <= snapTol) {
          leadNextY = other.yPct;
          snappedGuideY = other.yPct;
        }
      }

      if (snappedGuideX === null) leadNextX = Math.round(leadNextX * 2) / 2;
      if (snappedGuideY === null) leadNextY = Math.round(leadNextY * 2) / 2;
    } else {
      leadNextX = Math.round(leadNextX * 10) / 10;
      leadNextY = Math.round(leadNextY * 10) / 10;
    }

    dXPct = leadNextX - leadOrig.xPct;
    dYPct = leadNextY - leadOrig.yPct;
  }

  for (const item of activeButtons.value) {
    const orig = dragState.value.origins.get(item.id);
    if (!orig) continue;
    item.xPct = Math.round(Math.max(2, Math.min(98, orig.xPct + dXPct)) * 10) / 10;
    item.yPct = Math.round(Math.max(6, Math.min(96, orig.yPct + dYPct)) * 10) / 10;
  }

  guideX.value = snappedGuideX;
  guideY.value = snappedGuideY;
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
  const pos = props.state.fabPos || { xPct: 95, yPct: 32 };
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
  const vw = window.innerWidth || 1;
  const vh = window.innerHeight || 1;
  if (!props.state.fabPos) props.state.fabPos = { xPct: 95, yPct: 32 };
  props.state.fabPos.xPct = Math.round(Math.max(3, Math.min(97, fabDrag.origX + (dx / vw) * 100)) * 10) / 10;
  props.state.fabPos.yPct = Math.round(Math.max(8, Math.min(94, fabDrag.origY + (dy / vh) * 100)) * 10) / 10;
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

// Edit toolbar actions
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

function toggleShowFloatingBall(checked) {
  pushUndoSnapshot();
  props.state.showFloatingBall = Boolean(checked);
}

function toggleProfileManager() {
  openedViaQuickRightHold.value = false;
  profileManagerOpen.value = !profileManagerOpen.value;
  renamingProfileId.value = null;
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
  const count = activeProfile.value.buttons.length;
  const offsetX = ((count % 5) - 2) * 6;
  const offsetY = (Math.floor(count / 5) % 3) * 6 - 4;
  const adjustedTpl =
    tpl?.type === 'macro' &&
    tpl?.label === '全选复制' &&
    Array.isArray(tpl.macroSteps) &&
    String(props.hostPlatform || '').trim().toLowerCase() !== 'macos' &&
    String(props.hostPlatform || '').trim().toLowerCase() !== 'darwin'
      ? {
          ...tpl,
          macroSteps: tpl.macroSteps.map((step) =>
            step?.kind === 'combo' ? { ...step, modifiers: [0xa2] } : step
          ),
        }
      : tpl;
  const btn = createNewButton(
    {
      ...adjustedTpl,
      xPct: Math.max(10, Math.min(90, 50 + offsetX)),
      yPct: Math.max(18, Math.min(82, 48 + offsetY)),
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
    const copy = sanitizeButton({
      ...JSON.parse(JSON.stringify(src)),
      id: createButtonId(),
      locked: false,
      xPct: Math.min(95, src.xPct + 4),
      yPct: Math.min(92, src.yPct + 4),
    });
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

// Multi-select Alignment & Distribution (VoidLink-grade layout precision)
function getSelectedMovable() {
  return activeButtons.value.filter((b) => selectedIds.has(b.id));
}

function alignSelected(mode) {
  const list = getSelectedMovable();
  if (list.length < 2) return;
  pushUndoSnapshot();
  const xs = list.map((b) => b.xPct);
  const ys = list.map((b) => b.yPct);
  const minX = Math.min(...xs);
  const maxX = Math.max(...xs);
  const midX = Math.round(((minX + maxX) / 2) * 10) / 10;
  const minY = Math.min(...ys);
  const maxY = Math.max(...ys);
  const midY = Math.round(((minY + maxY) / 2) * 10) / 10;

  for (const b of list) {
    if (mode === 'left') b.xPct = minX;
    else if (mode === 'right') b.xPct = maxX;
    else if (mode === 'centerX') b.xPct = midX;
    else if (mode === 'top') b.yPct = minY;
    else if (mode === 'bottom') b.yPct = maxY;
    else if (mode === 'centerY') b.yPct = midY;
  }
}

function distributeSelected(axis) {
  const list = getSelectedMovable();
  if (list.length < 3) return;
  pushUndoSnapshot();
  const sorted = [...list].sort((a, b) => (axis === 'x' ? a.xPct - b.xPct : a.yPct - b.yPct));
  const first = axis === 'x' ? sorted[0].xPct : sorted[0].yPct;
  const last = axis === 'x' ? sorted[sorted.length - 1].xPct : sorted[sorted.length - 1].yPct;
  const step = (last - first) / (sorted.length - 1);
  sorted.forEach((b, i) => {
    const val = Math.round((first + step * i) * 10) / 10;
    if (axis === 'x') b.xPct = val;
    else b.yPct = val;
  });
}

function matchSizeSelected() {
  const list = getSelectedMovable();
  if (list.length < 2) return;
  pushUndoSnapshot();
  const refBtn = list[0];
  for (let i = 1; i < list.length; i++) {
    list[i].width = refBtn.width;
    list[i].height = refBtn.height;
  }
}

// Precision Nudge & Quick Place & Layer Order
function nudgeSelected(dx, dy) {
  const list = getSelectedMovable();
  if (list.length === 0) return;
  pushUndoSnapshot();
  for (const b of list) {
    b.xPct = Math.round(Math.max(2, Math.min(98, b.xPct + dx)) * 10) / 10;
    b.yPct = Math.round(Math.max(6, Math.min(96, b.yPct + dy)) * 10) / 10;
  }
}

function quickPlace(btn, where) {
  pushUndoSnapshot();
  if (where === 'left') btn.xPct = 5;
  else if (where === 'centerX') btn.xPct = 50;
  else if (where === 'right') btn.xPct = 95;
  else if (where === 'centerY') btn.yPct = 50;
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

// Trigger & Action editing helpers
function supportsTriggerMode(type) {
  return type === 'key' || type === 'combo' || type === 'mouse' || type === 'scroll' || type === 'macro';
}

function triggerModeLabel(trigger) {
  if (trigger === 'hold') return t('play.custom_trigger_hold');
  if (trigger === 'toggle') return t('play.custom_trigger_toggle');
  if (trigger === 'autotap') return t('play.custom_trigger_autotap');
  return t('play.custom_trigger_tap');
}

function cycleTriggerMode(btn) {
  pushUndoSnapshot();
  const allowed =
    btn.type === 'scroll'
      ? ['tap', 'hold', 'autotap']
      : btn.type === 'macro'
        ? ['tap', 'autotap']
        : ['tap', 'hold', 'toggle', 'autotap'];
  const idx = allowed.indexOf(btn.trigger);
  btn.trigger = allowed[(idx + 1) % allowed.length];
}

function setTriggerMode(btn, mode) {
  pushUndoSnapshot();
  btn.trigger = mode;
}

function changeButtonType(btn, nextType) {
  pushUndoSnapshot();
  btn.type = nextType;
  if (nextType === 'key') {
    if (!btn.vk) btn.vk = 0x1b;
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
  pushUndoSnapshot();
  const idx = btn.modifiers.indexOf(modVk);
  if (idx >= 0) btn.modifiers.splice(idx, 1);
  else btn.modifiers.push(modVk);
  btn.label = formatComboLabel(btn.modifiers, btn.vk);
}

function onSelectKeyVk(btn, vk) {
  pushUndoSnapshot();
  btn.vk = vk;
  btn.label = btn.type === 'combo' ? formatComboLabel(btn.modifiers, btn.vk) : vkToShortLabel(btn.vk);
}

function onSelectMouseButton(btn, mb) {
  pushUndoSnapshot();
  btn.mouseButton = mb;
  btn.label = MOUSE_BUTTON_OPTIONS.find((m) => m.value === mb)?.shortLabel || 'L';
}

function onSelectScrollDir(btn, dir) {
  pushUndoSnapshot();
  btn.scrollDir = dir;
  btn.label = SCROLL_DIRECTION_OPTIONS.find((s) => s.value === dir)?.shortLabel || '↓滚轮';
}

function onSelectClientAction(btn, action) {
  pushUndoSnapshot();
  btn.action = action;
  btn.label = CLIENT_ACTION_OPTIONS.find((a) => a.value === action)?.defaultLabel || 'Act';
}

function addMacroStep(btn, kind) {
  if (!Array.isArray(btn.macroSteps)) btn.macroSteps = [];
  if (btn.macroSteps.length >= 16) return;
  pushUndoSnapshot();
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
  pushUndoSnapshot();
  btn.macroSteps.splice(idx, 1);
}

function toggleStepMod(step, modVk) {
  pushUndoSnapshot();
  const idx = step.modifiers.indexOf(modVk);
  if (idx >= 0) step.modifiers.splice(idx, 1);
  else step.modifiers.push(modVk);
}

function appendSymbol(btn, sym) {
  const cur = String(btn.label || '');
  const next = (cur.length >= 10 ? sym : cur + sym).slice(0, 24);
  if (next === cur) return;
  pushUndoSnapshot();
  btn.label = next;
}

function setShapePreset(btn, shape) {
  pushUndoSnapshot();
  btn.shape = shape;
  btn.borderRadius = null;
  if (shape === 'circle') {
    const size = Math.max(36, Math.min(110, Math.round((btn.width + btn.height) / 2)));
    btn.width = size;
    btn.height = size;
  }
}

function currentBindingPreview(btn) {
  if (btn.type === 'combo') return formatComboLabel(btn.modifiers, btn.vk);
  return vkToShortLabel(btn.vk);
}

function onRecordKeyDown(e) {
  const btn = singleSelectedButton.value;
  if (!btn) return;
  const vk = codeToWindowsVk(e.code);
  if (!vk) return;

  const isModKey = [0x5b, 0x5c, 0xa0, 0xa1, 0xa2, 0xa3, 0xa4, 0xa5].includes(vk);
  if (btn.type === 'key') {
    pushUndoSnapshot();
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
    pushUndoSnapshot();
    btn.modifiers = mods;
    btn.vk = vk;
    btn.label = formatComboLabel(btn.modifiers, btn.vk);
    isRecordingKey.value = false;
    e.target?.blur?.();
  } else if (mods.length > 0) {
    if (JSON.stringify(btn.modifiers) !== JSON.stringify(mods)) {
      pushUndoSnapshot();
      btn.modifiers = mods;
      btn.label = formatComboLabel(btn.modifiers, btn.vk);
    }
  }
}

function onSelectMacroStepVk(step, vk) {
  pushUndoSnapshot();
  step.vk = vk;
}

function setButtonTone(btn, tone) {
  if (btn.tone === tone) return;
  pushUndoSnapshot();
  btn.tone = tone;
}

function resetButtonOpacity(btn) {
  if (btn.opacity === null) return;
  pushUndoSnapshot();
  btn.opacity = null;
}

function setButtonLocked(btn, locked) {
  if (Boolean(btn.locked) === Boolean(locked)) return;
  pushUndoSnapshot();
  btn.locked = Boolean(locked);
}

// Profile management
function startProfileRename(profile) {
  renamingProfileId.value = profile.id;
  renameBuffer.value = profile.name || '';
}

function cancelProfileRename() {
  renamingProfileId.value = null;
  renameBuffer.value = '';
}

function commitProfileRename(profileId) {
  const target = props.state.profiles.find((p) => p.id === profileId);
  if (!target) {
    cancelProfileRename();
    return;
  }
  const trimmed = renameBuffer.value.trim().slice(0, 40);
  if (trimmed && trimmed !== target.name) {
    pushUndoSnapshot();
    target.name = trimmed;
  }
  cancelProfileRename();
}

function createBlankProfile() {
  openedViaQuickRightHold.value = false;
  pushUndoSnapshot();
  const customName = newProfileName.value.trim().slice(0, 40);
  const p = {
    id: createProfileId(),
    name: customName || t('play.custom_default_profile_name', { n: props.state.profiles.length + 1 }),
    builtin: false,
    buttons: [],
  };
  props.state.profiles.push(p);
  props.state.activeProfileId = p.id;
  newProfileName.value = '';
  clearSelection();
  profileManagerOpen.value = false;
  paletteOpen.value = true;
  emit('toast', t('play.custom_profile_created', { name: p.name }));
}

function saveCurrentAsNewProfile() {
  if (!activeProfile.value) return;
  openedViaQuickRightHold.value = false;
  pushUndoSnapshot();
  const customName = newProfileName.value.trim().slice(0, 40);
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
  newProfileName.value = '';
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
  if (renamingProfileId.value === profileId) {
    cancelProfileRename();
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

// JSON Import / Export (Single Profile + All Profiles Bundle)
function refreshExportText() {
  if (transferModal.exportScope === 'all') {
    transferModal.text = exportAllProfilesJson(props.state);
    return;
  }
  const target =
    props.state.profiles.find((p) => p.id === transferModal.exportProfileId) || activeProfile.value;
  transferModal.text = target ? exportProfileJson(target) : '';
}

const exportSummaryText = computed(() => {
  if (transferModal.exportScope === 'all') {
    const totalBtns = props.state.profiles.reduce((sum, p) => sum + (p.buttons?.length || 0), 0);
    return t('play.custom_export_all_summary', {
      profiles: props.state.profiles.length,
      buttons: totalBtns,
    });
  }
  const target =
    props.state.profiles.find((p) => p.id === transferModal.exportProfileId) || activeProfile.value;
  if (!target) return '';
  return t('play.custom_export_single_summary', {
    name: target.name,
    buttons: target.buttons?.length || 0,
  });
});

const importPreview = computed(() => {
  if (transferModal.mode !== 'import') {
    return { ok: false, profiles: [], summary: '', error: '' };
  }
  const raw = transferModal.text.trim();
  if (!raw) {
    return { ok: false, profiles: [], summary: '', error: '' };
  }
  try {
    const parsed = parseImportedProfilesJson(raw);
    const totalBtns = parsed.profiles.reduce((sum, p) => sum + p.buttons.length, 0);
    const summary =
      parsed.profiles.length === 1
        ? t('play.custom_import_preview_single', {
            name: parsed.profiles[0].name,
            buttons: totalBtns,
          })
        : t('play.custom_import_preview_multi', {
            profiles: parsed.profiles.length,
            buttons: totalBtns,
          });
    return { ok: true, profiles: parsed.profiles, globalOpacity: parsed.globalOpacity, summary, error: '' };
  } catch (err) {
    return { ok: false, profiles: [], summary: '', error: err?.message || 'Invalid JSON' };
  }
});

watch(
  () => importPreview.value,
  (preview) => {
    if (transferModal.mode === 'import' && preview.ok && preview.profiles.length === 1) {
      if (!transferModal.importName) {
        transferModal.importName = preview.profiles[0].name;
      }
    }
  }
);

function openTransferModal(mode = 'export', targetId = null) {
  openedViaQuickRightHold.value = false;
  profileManagerOpen.value = false;
  paletteOpen.value = false;
  transferModal.open = true;
  transferModal.mode = mode;
  transferModal.error = '';
  transferModal.dragOver = false;
  transferModal.importName = '';
  transferModal.importStrategy = 'new';

  if (mode === 'export') {
    if (targetId === '__all__') {
      transferModal.exportScope = 'all';
      transferModal.exportProfileId = null;
    } else {
      transferModal.exportScope = 'current';
      transferModal.exportProfileId = targetId || activeProfile.value?.id || null;
    }
    refreshExportText();
  } else {
    transferModal.text = '';
  }
}

function switchTransferMode(mode) {
  transferModal.mode = mode;
  transferModal.error = '';
  transferModal.dragOver = false;
  if (mode === 'export') {
    if (!transferModal.exportProfileId) {
      transferModal.exportProfileId = activeProfile.value?.id || null;
    }
    refreshExportText();
  } else {
    transferModal.text = '';
    transferModal.importName = '';
    transferModal.importStrategy = 'new';
  }
}

function setExportScope(scope) {
  transferModal.exportScope = scope;
  if (scope === 'current' && !transferModal.exportProfileId) {
    transferModal.exportProfileId = activeProfile.value?.id || null;
  }
  refreshExportText();
}

async function copyExportJson() {
  try {
    await navigator.clipboard.writeText(transferModal.text);
    emit('toast', t('play.custom_json_copied'));
  } catch (_) {
    transferModal.error = 'Clipboard write unavailable';
  }
}

function downloadExportJson() {
  let baseName = 'lumen-layouts-all';
  if (transferModal.exportScope === 'current') {
    const target =
      props.state.profiles.find((p) => p.id === transferModal.exportProfileId) || activeProfile.value;
    baseName = target?.name || 'lumen-layout';
  }
  const safeName = baseName.replace(/[^\w\u4e00-\u9fa5-]+/g, '_');
  const blob = new Blob([transferModal.text], { type: 'application/json' });
  const url = URL.createObjectURL(blob);
  const a = document.createElement('a');
  a.href = url;
  a.download = `${safeName}.json`;
  a.click();
  URL.revokeObjectURL(url);
}

function loadImportFile(file) {
  if (!file) return;
  if (file.size > MAX_IMPORT_FILE_BYTES) {
    transferModal.error = 'Import file too large (max 1 MB)';
    return;
  }
  const reader = new FileReader();
  reader.onload = () => {
    transferModal.importName = '';
    transferModal.text = String(reader.result || '');
    transferModal.error = '';
  };
  reader.onerror = () => {
    transferModal.error = 'Failed to read import file';
  };
  reader.readAsText(file);
}

function onImportFileChange(e) {
  const file = e.target.files?.[0];
  loadImportFile(file);
  e.target.value = '';
}

function onImportFileDrop(e) {
  transferModal.dragOver = false;
  if (transferModal.mode !== 'import') return;
  const file = e.dataTransfer?.files?.[0];
  if (file) {
    loadImportFile(file);
  }
}

function commitImportJson() {
  try {
    const parsed = parseImportedProfilesJson(transferModal.text);
    pushUndoSnapshot();
    if (typeof parsed.globalOpacity === 'number' && Number.isFinite(parsed.globalOpacity)) {
      props.state.globalOpacity = Math.round(Math.max(0.25, Math.min(1.0, parsed.globalOpacity)) * 100) / 100;
    }
    if (parsed.profiles.length === 1) {
      const single = parsed.profiles[0];
      const finalName = transferModal.importName.trim().slice(0, 40) || single.name;
      if (transferModal.importStrategy === 'replace' && activeProfile.value) {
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
  } catch (err) {
    transferModal.error = err?.message || 'Invalid JSON';
  }
}

// Edit-mode global keyboard guard & shortcuts (registered before StreamInputHandler attaches)
function isEditableEl(el) {
  if (!el || !el.tagName) return false;
  const tag = el.tagName.toUpperCase();
  return tag === 'INPUT' || tag === 'TEXTAREA' || tag === 'SELECT' || Boolean(el.isContentEditable);
}

function onEditKeyDown(e) {
  if (!props.editing) return;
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

function onWindowPointerUp(e) {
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

onMounted(() => {
  window.addEventListener('keydown', onEditKeyDown, { capture: true });
  window.addEventListener('keyup', onEditKeyUp, { capture: true });
  window.addEventListener('pointermove', onWindowPointerMove);
  window.addEventListener('pointerup', onWindowPointerUp);
  window.addEventListener('pointercancel', onWindowPointerUp);
  window.addEventListener('resize', clampAllPanelPositions);
  window.addEventListener('blur', handleWindowBlur);
  document.addEventListener('visibilitychange', handleVisibilityChange);
});

onBeforeUnmount(() => {
  clearFabLongPress();
  clearRightHold();
  finishPanelDrag();
  clearTimeout(suppressClickTimer);
  window.removeEventListener('keydown', onEditKeyDown, { capture: true });
  window.removeEventListener('keyup', onEditKeyUp, { capture: true });
  window.removeEventListener('pointermove', onWindowPointerMove);
  window.removeEventListener('pointerup', onWindowPointerUp);
  window.removeEventListener('pointercancel', onWindowPointerUp);
  window.removeEventListener('resize', clampAllPanelPositions);
  window.removeEventListener('blur', handleWindowBlur);
  document.removeEventListener('visibilitychange', handleVisibilityChange);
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
.cb-tone-ghost {
  background: rgba(15, 23, 42, 0.16);
  border-color: rgba(255, 255, 255, 0.34);
  backdrop-filter: blur(4px);
  -webkit-backdrop-filter: blur(4px);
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
  color: #ffffff;
  opacity: 0.86;
}

.cb-fab-count {
  font-variant-numeric: tabular-nums;
}

/* Edit Mode Top Floating Toolbar */
.cb-edit-bar {
  position: fixed;
  top: max(46px, calc(env(safe-area-inset-top) + 42px));
  left: 50%;
  transform: translateX(-50%);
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

.cb-drag-handle {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  color: rgba(203, 213, 225, 0.62);
  padding: 2px 1px;
  cursor: grab !important;
  flex-shrink: 0;
  transition: color 120ms ease;
}

.cb-drag-handle:hover {
  color: #f8fafc;
}

.cb-drag-header {
  cursor: grab !important;
  touch-action: none;
  user-select: none;
  -webkit-user-select: none;
}

.cb-drag-icon {
  color: rgba(203, 213, 225, 0.6);
  flex-shrink: 0;
}

.cb-panel-dragging {
  opacity: 0.82 !important;
  border-color: var(--play-border-accent-strong) !important;
  cursor: grabbing !important;
}

.cb-panel-dragging .cb-drag-handle,
.cb-panel-dragging .cb-drag-header {
  cursor: grabbing !important;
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

.cb-bar-sep {
  width: 1px;
  height: 16px;
  background: var(--play-border);
}

.cb-tbtn {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  gap: 4px;
  height: 27px;
  min-width: 27px;
  padding: 0 7px;
  border-radius: var(--play-radius-control);
  border: 1px solid var(--play-border);
  background: var(--play-surface-control);
  color: var(--play-text);
  font-size: 11px;
  font-weight: 600;
  cursor: pointer !important;
  transition: background-color 120ms ease, border-color 120ms ease;
}

.cb-tbtn:hover:not(:disabled) {
  background: var(--play-surface-control-hover);
}

.cb-tbtn.active {
  background: var(--play-accent-soft);
  border-color: var(--play-accent-border);
  color: var(--play-accent-text);
}

.cb-tbtn:disabled {
  opacity: 0.36;
  cursor: not-allowed !important;
}

.cb-tbtn-accent {
  background: var(--play-accent-bg);
  border-color: var(--play-accent-border);
  color: var(--play-accent-fg);
}

.cb-tbtn-done {
  background: rgba(22, 163, 74, 0.85);
  border-color: rgba(134, 239, 172, 0.55);
  color: #ffffff;
}

.cb-tbtn-cancel {
  background: rgba(148, 163, 184, 0.16);
  border-color: rgba(203, 213, 225, 0.28);
  color: #e2e8f0;
}

.cb-tbtn-cancel:hover:not(:disabled) {
  background: rgba(239, 68, 68, 0.28);
  border-color: rgba(252, 165, 165, 0.55);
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
  gap: 4px;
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
  border: 1px solid var(--play-border-strong);
  background: var(--play-surface-input);
  color: var(--play-text);
  font-size: 11px;
  outline: none;
}

.cb-select:focus,
.cb-input:focus {
  border-color: var(--play-accent);
}

.cb-profile-select {
  max-width: 124px;
}

.cb-range {
  width: 110px;
  accent-color: var(--play-accent);
  cursor: pointer !important;
}

.cb-range-sm {
  width: 62px;
}

/* Movable & Translucent Profile Manager Panel */
.cb-profile-manager {
  position: fixed;
  top: 50%;
  left: 50%;
  transform: translate(-50%, -50%);
  width: min(440px, calc(100vw - 20px));
  max-height: min(520px, calc(100vh - 120px));
  display: flex;
  flex-direction: column;
  border-radius: var(--play-radius-panel);
  background: var(--play-surface-panel);
  backdrop-filter: var(--play-blur-panel);
  -webkit-backdrop-filter: var(--play-blur-panel);
  border: 1px solid var(--play-border-accent);
  box-shadow: var(--play-shadow-panel);
  color: var(--play-text);
  z-index: var(--play-z-floating-high);
  pointer-events: auto;
  overflow: hidden;
  transition: opacity 140ms ease, border-color 140ms ease;
}

.cb-pm-body {
  padding: 10px;
  display: flex;
  flex-direction: column;
  gap: 10px;
  overflow-y: auto;
}

.cb-pm-create {
  display: flex;
  align-items: center;
  gap: 5px;
  flex-wrap: wrap;
}

.cb-pm-create-input {
  flex: 1;
  min-width: 130px;
}

.cb-pm-list {
  display: flex;
  flex-direction: column;
  gap: 6px;
  max-height: 250px;
  overflow-y: auto;
}

.cb-pm-item {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
  padding: 7px 9px;
  border-radius: 10px;
  border: 1px solid rgba(255, 255, 255, 0.12);
  background: rgba(255, 255, 255, 0.05);
  cursor: pointer !important;
  transition: background-color 120ms ease, border-color 120ms ease;
}

.cb-pm-item:hover {
  background: rgba(255, 255, 255, 0.1);
}

.cb-pm-item.active {
  background: var(--play-accent-soft);
  border-color: var(--play-accent-border);
}

.cb-pm-item-main {
  display: flex;
  flex-direction: column;
  gap: 2px;
  min-width: 0;
  flex: 1;
}

.cb-pm-item-name {
  display: flex;
  align-items: center;
  gap: 5px;
  font-size: 12px;
  font-weight: 600;
  color: #f8fafc;
}

.cb-pm-active-icon {
  color: #38bdf8;
  flex-shrink: 0;
}

.cb-pm-name-text {
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.cb-pm-item-meta {
  display: flex;
  align-items: center;
  gap: 6px;
  font-size: 10px;
  color: #94a3b8;
}

.cb-pm-badge {
  padding: 1px 5px;
  border-radius: 4px;
  font-size: 9px;
  font-weight: 600;
}

.cb-pm-badge-custom {
  background: rgba(59, 130, 246, 0.25);
  color: #93c5fd;
}

.cb-pm-badge-builtin {
  background: rgba(148, 163, 184, 0.2);
  color: #cbd5e1;
}

.cb-pm-badge-desktop {
  background: rgba(124, 92, 255, 0.24);
  color: #c4b5fd;
}

.cb-pm-badge-mobile {
  background: rgba(20, 184, 166, 0.24);
  color: #5eead4;
}

.cb-pm-rename-input {
  flex: 1;
  min-width: 0;
}

.cb-pm-item-actions {
  display: inline-flex;
  align-items: center;
  gap: 3px;
  flex-shrink: 0;
}

.cb-pm-footer {
  display: flex;
  flex-direction: column;
  gap: 8px;
  padding-top: 8px;
  border-top: 1px solid rgba(255, 255, 255, 0.1);
}

.cb-pm-toggle {
  border-bottom: none;
  margin-bottom: 0;
  padding: 2px 2px;
}

.cb-pm-footer-btns {
  display: flex;
  flex-wrap: wrap;
  gap: 6px;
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

.cb-pop-toggle {
  display: flex;
  align-items: center;
  gap: 8px;
  padding: 5px 8px;
  font-size: 12px;
  color: #e2e8f0;
  cursor: pointer !important;
  border-bottom: 1px solid rgba(255, 255, 255, 0.08);
  margin-bottom: 3px;
}

/* Quick Widget Palette Drawer */
.cb-palette {
  position: fixed;
  top: max(92px, calc(env(safe-area-inset-top) + 88px));
  left: 50%;
  transform: translateX(-50%);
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

/* Bottom Edit Hint & Floating Quick Action / Batch Bars */
.cb-edit-hint {
  position: fixed;
  bottom: max(14px, env(safe-area-inset-bottom));
  left: 50%;
  transform: translateX(-50%);
  z-index: var(--play-z-drawer);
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
  transform: translateX(-50%);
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

/* Inspector Panel (centered by default, translucent & movable) */
.cb-inspector {
  position: fixed;
  top: 50%;
  left: 50%;
  transform: translate(-50%, -50%);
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
  overflow: hidden;
  transition: opacity 140ms ease, border-color 140ms ease;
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
  width: 150px;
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

.cb-seg-btn:disabled {
  opacity: 0.4;
  cursor: not-allowed !important;
}

.cb-seg-btn.active {
  background: var(--play-accent-bg);
  border-color: var(--play-accent-border);
  color: var(--play-accent-fg);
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

/* Transfer Modal */
.cb-modal-backdrop {
  position: fixed;
  inset: 0;
  z-index: var(--play-z-modal);
  pointer-events: auto;
  background: var(--play-surface-backdrop);
  backdrop-filter: var(--play-blur-subtle);
  -webkit-backdrop-filter: var(--play-blur-subtle);
  display: flex;
  align-items: center;
  justify-content: center;
}

.cb-modal {
  width: min(440px, calc(100vw - 24px));
  border-radius: var(--play-radius-panel);
  background: var(--play-surface-modal);
  backdrop-filter: var(--play-blur-panel);
  -webkit-backdrop-filter: var(--play-blur-panel);
  border: 1px solid var(--play-border-strong);
  color: var(--play-text);
  box-shadow: var(--play-shadow-drawer);
  overflow: hidden;
  transition: opacity 140ms ease, border-color 140ms ease;
}

.cb-modal-custom-pos {
  position: fixed;
}

.cb-modal-body {
  padding: 12px;
}

.cb-modal-toolbar {
  display: flex;
  align-items: center;
  justify-content: space-between;
  flex-wrap: wrap;
  gap: 6px;
  margin-bottom: 8px;
}

.cb-modal-summary {
  font-size: 11px;
  color: var(--play-accent-text);
  padding: 5px 8px;
  margin-bottom: 8px;
  border-radius: 7px;
  background: var(--play-accent-subtle);
  border: 1px solid var(--play-border-accent);
}

.cb-dropzone {
  border-radius: 9px;
  transition: box-shadow 120ms ease;
}

.cb-dropzone-over {
  box-shadow: 0 0 0 2px #38bdf8;
}

.cb-modal-preview {
  margin-top: 8px;
  padding: 6px 8px;
  border-radius: 7px;
  background: rgba(22, 163, 74, 0.18);
  border: 1px solid rgba(134, 239, 172, 0.38);
  color: #bbf7d0;
  font-size: 11px;
}

.cb-import-options {
  margin-top: 8px;
  padding: 8px;
  border-radius: 8px;
  background: rgba(255, 255, 255, 0.05);
  border: 1px solid rgba(255, 255, 255, 0.1);
  display: flex;
  flex-direction: column;
  gap: 7px;
}

.cb-textarea {
  width: 100%;
  padding: 8px;
  border-radius: 8px;
  border: 1px solid rgba(255, 255, 255, 0.16);
  background: rgba(2, 6, 23, 0.54);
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
    width: min(336px, calc(100vw - 20px));
    max-height: min(62vh, calc(100vh - 110px));
  }
}
</style>
