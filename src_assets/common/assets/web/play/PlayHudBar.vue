<template>
  <!-- Collapsible & freely movable top HUD pill (expanded / compact / icon-only + edge-dock + edge auto-hide) -->
  <div
    ref="hudRef"
    class="play-hud-wrapper"
    :class="[
      {
        'play-hud-wrapper-custom': hudPos.custom,
        'play-hud-wrapper-bottom': hudFlipUp,
        'play-hud-wrapper-dragging': hudDragging,
        'play-hud-wrapper-idle': hudIdle && !hudHovering && !activePopover && !isEdgeHidden,
        'play-hud-hover-opaque': hudConfig.hoverOpaque,
        'play-hud-autohide': effectiveAutoHideEdge !== 'none',
        'play-hud-edge-hidden': isEdgeHidden,
      },
      effectiveAutoHideEdge !== 'none' ? `play-hud-autohide-${effectiveAutoHideEdge}` : '',
    ]"
    :style="hudWrapperStyle"
    @mousedown.prevent
    @pointerenter="onHudPointerEnter"
    @pointerleave="onHudPointerLeave"
    @contextmenu.prevent="emit('open-hud-customizer')"
  >
    <!-- Edge Auto-Hide Peek Handle (keeps edge hover continuous when revealed) -->
    <button
      v-if="effectiveAutoHideEdge !== 'none'"
      type="button"
      class="play-hud-edge-handle"
      :class="[
        `play-hud-edge-handle-${effectiveAutoHideEdge}`,
        {
          'play-hud-edge-handle-visible': isEdgeHidden,
          'play-hud-edge-handle-icon': hudState === 'icon',
        },
      ]"
      :aria-label="$t('play.hud_edge_reveal_hint')"
      :title="$t('play.hud_edge_reveal_hint')"
      @pointerenter="onEdgeHandlePointerEnter"
      @pointerdown.stop.prevent="onEdgeHandlePointerDown"
      @click.stop="onEdgeHandleClick"
    >
      <span class="play-hud-edge-pill">
        <span v-if="hudConfig.showStatusDot" class="play-hud-edge-dot" :class="connectionDotClass"></span>
      </span>
    </button>

    <div
      class="play-hud-stage"
      :class="{ 'play-hud-stage-docked-icon': effectiveIconDock !== 'none' }"
    >
    <!-- Icon / Edge-Dock Handle Mode -->
    <button
      v-if="hudState === 'icon'"
      key="hud-icon"
      type="button"
      class="play-hud-icon-btn"
      :class="[
        {
          'play-hud-dragging': hudDragging,
          'play-hud-edge-dock': effectiveIconDock !== 'none',
        },
        effectiveIconDock !== 'none' ? `play-hud-edge-dock-${effectiveIconDock}` : '',
      ]"
      :title="$t('play.expand_hud_icon_hint')"
      @pointerdown.stop="onHudPointerDown($event, true)"
    >
      <template v-if="effectiveIconDock === 'left'">
        <ChevronRight :size="15" />
      </template>
      <template v-else-if="effectiveIconDock === 'right'">
        <ChevronLeft :size="15" />
      </template>
      <template v-else-if="effectiveIconDock === 'top'">
        <ChevronDown :size="14" />
      </template>
      <template v-else-if="effectiveIconDock === 'bottom'">
        <ChevronUp :size="14" />
      </template>
      <template v-else>
        <MonitorPlay :size="16" />
      </template>
      <span v-if="hudConfig.showStatusDot" class="play-hud-icon-dot" :class="connectionDotClass"></span>
    </button>

    <!-- Compact Pill Mode -->
    <div
      v-else-if="hudState === 'compact'"
      key="hud-collapsed"
      ref="pillRef"
      class="play-hud-pill play-hud-pill-compact"
      :class="{
        'play-hud-dragging': hudDragging,
        'play-hud-pill-fade-left': pillScrollFade.left,
        'play-hud-pill-fade-right': pillScrollFade.right,
      }"
      @pointerdown.stop="onHudPointerDown($event, false)"
      @scroll.passive="updatePillScrollFade"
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

      <div
        v-if="hudHasVisibleStats"
        class="play-hud-stats-trigger"
        :class="{ active: activePopover === 'stream' }"
        role="button"
        tabindex="0"
        :aria-expanded="activePopover === 'stream'"
        :title="$t('play.hud_popover_stream_hint')"
        @click.stop="onStatsTriggerClick($event)"
        @keydown.enter.prevent="togglePopover('stream', $event.currentTarget)"
        @keydown.space.prevent="togglePopover('stream', $event.currentTarget)"
      >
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
      </div>

      <button
        v-if="viewportScale > 1.02"
        type="button"
        class="play-hud-btn play-hud-btn-text active"
        @click="onHudAction(() => emit('reset-viewport-zoom'))"
        :title="$t('play.reset_zoom')"
      >
        {{ viewportScale.toFixed(1) }}×↺
      </button>
      <button
        v-if="hudConfig.visibleButtons.softKeyboard"
        type="button"
        class="play-hud-btn"
        :class="{ active: softKeyboardOpen }"
        @click="onHudAction(() => emit('toggle-soft-keyboard'))"
        :title="$t('play.custom_act_soft_keyboard')"
      >
        <Keyboard :size="14" />
      </button>
      <button
        type="button"
        class="play-hud-btn"
        :class="{ active: drawerOpen || hudCustomizerOpen }"
        @click="onHudAction(() => emit('toggle-drawer'))"
        :title="$t('play.quick_settings')"
      >
        <SlidersHorizontal :size="14" />
      </button>
      <button
        type="button"
        class="play-hud-btn"
        @click="onHudAction(() => emit('set-hud-state', 'icon'))"
        :title="$t('play.minimize_hud_icon')"
      >
        <ChevronsUp :size="15" />
      </button>
      <button
        type="button"
        class="play-hud-btn"
        @click="onHudAction(() => emit('set-hud-state', 'expanded'))"
        :title="$t('play.expand_hud')"
      >
        <ChevronDown :size="15" />
      </button>
    </div>

    <!-- Expanded Pill Mode (single-row scrollable on narrow screens) -->
    <div
      v-else
      key="hud-expanded"
      ref="pillRef"
      class="play-hud-pill"
      :class="{
        'play-hud-dragging': hudDragging,
        'play-hud-pill-fade-left': pillScrollFade.left,
        'play-hud-pill-fade-right': pillScrollFade.right,
      }"
      @pointerdown.stop="onHudPointerDown($event, false)"
      @scroll.passive="updatePillScrollFade"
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

      <div
        v-if="hudHasVisibleStats"
        class="play-hud-stats play-hud-stats-trigger"
        :class="{ active: activePopover === 'stream' }"
        role="button"
        tabindex="0"
        :aria-expanded="activePopover === 'stream'"
        :title="negotiatedSummary || $t('play.hud_popover_stream_hint')"
        @click.stop="onStatsTriggerClick($event)"
        @keydown.enter.prevent="togglePopover('stream', $event.currentTarget)"
        @keydown.space.prevent="togglePopover('stream', $event.currentTarget)"
      >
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
          @click="onHudAction(() => emit('toggle-fullscreen'))"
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
          @click="onHudAction(() => emit('toggle-pointer-lock'))"
          :title="$t('play.pointer_lock')"
        >
          <MousePointer2 :size="15" />
        </button>

        <button
          v-else-if="btnId === 'clipboard' && form.enableClipboard"
          type="button"
          class="play-hud-btn"
          @click="onHudAction(() => emit('sync-clipboard'))"
          :title="$t('play.sync_clipboard')"
        >
          <ClipboardCopy :size="15" />
        </button>

        <button
          v-else-if="btnId === 'fileTransfer' && serverConfig.capabilities.fileTransfer"
          type="button"
          class="play-hud-btn play-hud-file-btn"
          :class="{ active: fileDrawerOpen || activeFileUploads > 0 }"
          @click="onHudAction(() => emit('toggle-file-drawer'))"
          :title="$t('play.file_transfer')"
        >
          <FolderUp :size="15" />
          <span v-if="activeFileUploads > 0" class="play-hud-badge">{{ activeFileUploads }}</span>
        </button>

        <button
          v-else-if="btnId === 'resolution'"
          type="button"
          class="play-hud-btn play-hud-btn-caret"
          :class="{ active: activePopover === 'resolution' }"
          :aria-expanded="activePopover === 'resolution'"
          @click.stop="togglePopover('resolution', $event.currentTarget)"
          :title="hudResolutionLabel ? `${$t('play.resolution')}: ${hudResolutionLabel}` : $t('play.resolution')"
        >
          <Monitor :size="14" />
          <ChevronDown :size="10" class="play-hud-inline-caret" />
        </button>

        <button
          v-else-if="btnId === 'scaleMode'"
          type="button"
          class="play-hud-btn play-hud-btn-text"
          :class="{ active: form.scaleMode === 'native' || isExactOneToOne }"
          @click="onHudAction(() => emit('toggle-scale-mode'))"
          :title="$t('play.toggle_scale_mode')"
        >
          1:1
        </button>

        <button
          v-else-if="btnId === 'renderer'"
          type="button"
          class="play-hud-btn"
          :class="{ active: webglActive }"
          @click="onHudAction(() => emit('toggle-renderer'))"
          :title="$t('play.toggle_renderer')"
        >
          <Sparkles :size="15" />
        </button>

        <!-- Audio Split Control: tap speaker = quick mute, caret / long-press / right-click = Audio Popover -->
        <div
          v-else-if="btnId === 'muteAudio'"
          class="play-hud-split"
          :class="{ active: form.muteAudio, 'popover-open': activePopover === 'audio' }"
          @contextmenu.prevent.stop="togglePopover('audio', $event.currentTarget)"
        >
          <button
            type="button"
            class="play-hud-split-main"
            :class="{ active: form.muteAudio }"
            :title="$t('play.mute_audio')"
            @pointerdown="startBtnLongPress($event, 'audio', $event.currentTarget.parentElement)"
            @pointerup="cancelBtnLongPress"
            @pointercancel="cancelBtnLongPress"
            @pointerleave="cancelBtnLongPress"
            @click="onSplitMainClick('audio', () => emit('toggle-audio-mute'))"
          >
            <VolumeX v-if="form.muteAudio" :size="15" />
            <Volume2 v-else :size="15" />
          </button>
          <button
            type="button"
            class="play-hud-split-caret"
            :class="{ active: activePopover === 'audio' }"
            :aria-expanded="activePopover === 'audio'"
            :title="$t('play.hud_popover_audio')"
            @click.stop="togglePopover('audio', $event.currentTarget.parentElement)"
          >
            <ChevronDown :size="11" />
          </button>
        </div>

        <!-- Touch Mode Picker Trigger (opens clear 3-option Touch Mode popover) -->
        <button
          v-else-if="btnId === 'touchMode'"
          type="button"
          class="play-hud-btn play-hud-btn-caret"
          :class="{ active: activePopover === 'touchMode' || form.touchMode === 'ios' || form.touchMode === 'trackpad' }"
          :aria-expanded="activePopover === 'touchMode'"
          @click.stop="togglePopover('touchMode', $event.currentTarget)"
          :title="$t('play.touch_mode') + ': ' + touchModeShortLabel"
        >
          <Smartphone v-if="form.touchMode === 'ios'" :size="14" />
          <Mouse v-else-if="form.touchMode === 'trackpad'" :size="14" />
          <Hand v-else :size="14" />
          <ChevronDown :size="10" class="play-hud-inline-caret" />
        </button>

        <button
          v-else-if="btnId === 'softKeyboard'"
          type="button"
          class="play-hud-btn"
          :class="{ active: softKeyboardOpen }"
          @click="onHudAction(() => emit('toggle-soft-keyboard'))"
          :title="$t('play.custom_act_soft_keyboard')"
        >
          <Keyboard :size="15" />
        </button>

        <button
          v-else-if="btnId === 'vkeys'"
          type="button"
          class="play-hud-btn play-hud-btn-text"
          :class="{ active: hudKeysOpen }"
          @click="onHudAction(() => emit('toggle-hud-keys'))"
          :title="$t('play.mobile_toolbar')"
        >
          ⌘
        </button>

        <!-- Custom Buttons Split Control: main toggles on/off, caret / long-press opens Custom Buttons Popover -->
        <div
          v-else-if="btnId === 'customButtons'"
          class="play-hud-split"
          :class="{ active: customButtonsEnabled, 'popover-open': activePopover === 'customButtons' }"
          @contextmenu.prevent.stop="togglePopover('customButtons', $event.currentTarget)"
        >
          <button
            type="button"
            class="play-hud-split-main"
            :class="{ active: customButtonsEnabled }"
            :title="$t('play.custom_buttons_toggle')"
            @pointerdown="startBtnLongPress($event, 'customButtons', $event.currentTarget.parentElement)"
            @pointerup="cancelBtnLongPress"
            @pointercancel="cancelBtnLongPress"
            @pointerleave="cancelBtnLongPress"
            @click="onSplitMainClick('customButtons', () => emit('toggle-custom-buttons'))"
          >
            <LayoutGrid :size="15" />
          </button>
          <button
            type="button"
            class="play-hud-split-caret"
            :class="{ active: activePopover === 'customButtons' }"
            :aria-expanded="activePopover === 'customButtons'"
            :title="$t('play.hud_popover_custom_buttons')"
            @click.stop="togglePopover('customButtons', $event.currentTarget.parentElement)"
          >
            <ChevronDown :size="11" />
          </button>
        </div>

        <button
          v-else-if="btnId === 'customButtonsEdit' && (customButtonsEnabled || customButtonsEditing)"
          type="button"
          class="play-hud-btn"
          :class="{ active: customButtonsEditing }"
          @click="onHudAction(() => emit('toggle-custom-buttons-edit'))"
          :title="$t('play.custom_buttons_edit')"
        >
          <Pencil :size="14" />
        </button>

        <button
          v-else-if="btnId === 'perfOverlay'"
          type="button"
          class="play-hud-btn"
          :class="{ active: showPerfOverlay }"
          @click="onHudAction(() => emit('toggle-perf-overlay'))"
          :title="$t('play.perf_overlay')"
        >
          <Activity :size="15" />
        </button>

        <button
          v-else-if="btnId === 'idr'"
          type="button"
          class="play-hud-btn"
          @click="onHudAction(() => emit('request-idr'))"
          :title="$t('play.request_idr')"
        >
          <RefreshCw :size="14" />
        </button>

        <!-- Disconnect Button with Touch Two-Tap Safety Guard -->
        <button
          v-else-if="btnId === 'disconnect'"
          type="button"
          class="play-hud-btn play-hud-btn-danger"
          :class="{
            'play-hud-btn-danger-spaced': resolvedCoarsePointer,
            'play-hud-btn-danger-armed': disconnectArmed,
          }"
          @pointerdown="onDisconnectPointerDown"
          @click="onDisconnectClick"
          :title="disconnectArmed ? $t('play.disconnect_confirm_tap') : $t('play.disconnect')"
        >
          <PhoneOff :size="15" />
        </button>
      </template>

      <button
        v-if="viewportScale > 1.02"
        type="button"
        class="play-hud-btn play-hud-btn-text active"
        @click="onHudAction(() => emit('reset-viewport-zoom'))"
        :title="$t('play.reset_zoom')"
      >
        {{ viewportScale.toFixed(1) }}×↺
      </button>

      <span class="play-hud-sep"></span>

      <button
        type="button"
        class="play-hud-btn"
        :class="{ active: drawerOpen || hudCustomizerOpen }"
        @click="onHudAction(() => emit('toggle-drawer'))"
        :title="$t('play.quick_settings')"
      >
        <SlidersHorizontal :size="15" />
      </button>

      <button
        type="button"
        class="play-hud-btn"
        @click="onHudAction(() => emit('set-hud-state', 'compact'))"
        :title="$t('play.collapse_hud')"
      >
        <ChevronUp :size="15" />
      </button>
    </div>
    </div>

    <!-- Secondary Floating Attachments (absolutely anchored so opening never shifts the pill) -->
    <div
      class="play-hud-attachments"
      :class="{ 'play-hud-attachments-up': hudFlipUp || popoverFlipUp }"
    >
      <!-- Inline Floating Mini-Popovers (rendered outside scrollable pill so never clipped) -->
      <Transition name="play-hud-pop">
        <div
          v-if="activePopover && hudState !== 'icon'"
          ref="popoverRef"
          class="play-hud-popover"
          :class="{ 'play-hud-popover-up': popoverFlipUp }"
          :style="popoverAnchorStyle"
          role="dialog"
          @mousedown.stop
          @pointerdown.stop
          @keydown.stop
          @keyup.stop
          @wheel.stop
        >
        <!-- 1. Audio Mini-Popover -->
        <template v-if="activePopover === 'audio'">
          <div class="play-pop-head">
            <span class="play-pop-title">{{ $t('play.hud_popover_audio') }}</span>
            <span class="play-pop-val">{{ form.muteAudio ? $t('play.off') : `${form.volume}%` }}</span>
          </div>
          <input
            type="range"
            class="form-range play-pop-range"
            min="0"
            max="100"
            step="2"
            :value="form.volume"
            @input="onPopoverVolumeInput"
          />
          <div class="play-pop-chips">
            <button
              type="button"
              class="play-pop-chip"
              :class="{ active: form.muteAudio }"
              @click="emit('toggle-audio-mute')"
            >
              <VolumeX v-if="form.muteAudio" :size="13" />
              <Volume2 v-else :size="13" />
              <span>{{ $t('play.mute_audio') }}</span>
            </button>
            <button
              v-if="hasActiveMic"
              type="button"
              class="play-pop-chip"
              :class="{ active: micMuted }"
              @click="emit('toggle-mic-mute')"
            >
              <MicOff v-if="micMuted" :size="13" />
              <Mic v-else :size="13" />
              <span>{{ $t('play.mute_mic') }}</span>
            </button>
          </div>
        </template>

        <!-- 2. Stream / Bitrate Mini-Popover -->
        <template v-else-if="activePopover === 'stream'">
          <div class="play-pop-head">
            <span class="play-pop-title">{{ $t('play.bitrate') }}</span>
            <span class="play-pop-val"><strong>{{ liveBitrateMbps }}</strong> Mbps</span>
          </div>
          <div class="play-pop-chips play-pop-presets">
            <button
              v-for="mbps in BITRATE_QUICK_PRESETS"
              :key="mbps"
              type="button"
              class="play-pop-chip play-pop-chip-compact"
              :class="{ active: Math.round(liveBitrateMbps) === mbps }"
              @click="selectBitratePreset(mbps)"
            >
              {{ mbps }}M
            </button>
          </div>
          <input
            type="range"
            class="form-range play-pop-range"
            min="1"
            max="150"
            step="1"
            :value="liveBitrateMbps"
            @input="emit('update:liveBitrateMbps', Number($event.target.value))"
            @change="emit('commit-live-bitrate', Number($event.target.value))"
          />
          <div class="play-pop-chips">
            <button
              type="button"
              class="play-pop-chip"
              :class="{ active: form.enableAbr }"
              @click="emit('toggle-live-abr', !form.enableAbr)"
            >
              ABR
            </button>
            <button
              v-if="serverConfig?.capabilities?.adaptiveResolution"
              type="button"
              class="play-pop-chip"
              :class="{ active: form.enableAdaptiveResolution }"
              @click="emit('toggle-live-adaptive-resolution', !form.enableAdaptiveResolution)"
            >
              {{ $t('play.adaptive_resolution_chip') }}
            </button>
            <button
              type="button"
              class="play-pop-chip"
              @click="emit('request-idr')"
            >
              <RefreshCw :size="12" />
              <span>IDR</span>
            </button>
            <button
              type="button"
              class="play-pop-chip"
              @click="activePopover = 'resolution'"
            >
              <Monitor :size="12" />
              <span>{{ hudResolutionLabel || $t('play.resolution') }}</span>
            </button>
            <button
              type="button"
              class="play-pop-chip"
              :class="{ active: showPerfOverlay }"
              @click="emit('toggle-perf-overlay')"
            >
              <Activity :size="12" />
              <span>{{ $t('play.hud_stat_perf_short') }}</span>
            </button>
          </div>
        </template>

        <!-- 3. Touch Mode Picker Popover -->
        <template v-else-if="activePopover === 'touchMode'">
          <div class="play-pop-head">
            <span class="play-pop-title">{{ $t('play.touch_mode') }}</span>
          </div>
          <div class="play-pop-options">
            <button
              type="button"
              class="play-pop-option"
              :class="{ active: form.touchMode === 'ios' }"
              @click="selectTouchMode('ios')"
            >
              <Smartphone :size="15" />
              <span class="play-pop-option-text">{{ $t('play.touch_ios') }}</span>
              <Check v-if="form.touchMode === 'ios'" :size="13" class="play-pop-check" />
            </button>
            <button
              type="button"
              class="play-pop-option"
              :class="{ active: form.touchMode === 'trackpad' }"
              @click="selectTouchMode('trackpad')"
            >
              <Mouse :size="15" />
              <span class="play-pop-option-text">{{ $t('play.touch_trackpad') }}</span>
              <Check v-if="form.touchMode === 'trackpad'" :size="13" class="play-pop-check" />
            </button>
            <button
              type="button"
              class="play-pop-option"
              :class="{ active: form.touchMode === 'direct' }"
              @click="selectTouchMode('direct')"
            >
              <Hand :size="15" />
              <span class="play-pop-option-text">{{ $t('play.touch_direct') }}</span>
              <Check v-if="form.touchMode === 'direct'" :size="13" class="play-pop-check" />
            </button>
          </div>
          <div v-if="form.touchMode === 'trackpad'" class="play-pop-sub">
            <div class="play-pop-head">
              <span class="play-pop-subtitle">{{ $t('play.trackpad_sensitivity') }}</span>
              <span class="play-pop-val">{{ Number(form.trackpadSensitivity || 1.5).toFixed(1) }}×</span>
            </div>
            <input
              type="range"
              class="form-range play-pop-range"
              min="0.6"
              max="3.0"
              step="0.1"
              v-model.number="form.trackpadSensitivity"
            />
          </div>
        </template>

        <!-- 4. Custom Buttons Popover -->
        <template v-else-if="activePopover === 'customButtons'">
          <div class="play-pop-head">
            <span class="play-pop-title">{{ $t('play.custom_buttons') }}</span>
            <button
              type="button"
              class="play-pop-chip play-pop-chip-compact"
              :class="{ active: customButtonsEnabled }"
              @click="emit('toggle-custom-buttons')"
            >
              {{ customButtonsEnabled ? $t('play.custom_enabled') : $t('play.custom_disabled') }}
            </button>
          </div>
          <div v-if="customButtonsState?.profiles?.length" class="play-pop-sub">
            <div class="play-pop-subtitle mb-1">{{ $t('play.custom_profile') }}</div>
            <div class="play-pop-chips">
              <button
                v-for="p in customButtonsState.profiles"
                :key="p.id"
                type="button"
                class="play-pop-chip"
                :class="{ active: customButtonsState.activeProfileId === p.id }"
                @click="emit('select-custom-profile', p.id)"
              >
                {{ p.name }}
              </button>
            </div>
          </div>
          <div v-if="customButtonsState" class="play-pop-sub">
            <div class="play-pop-head">
              <span class="play-pop-subtitle">{{ $t('play.custom_global_opacity') }}</span>
              <span class="play-pop-val">{{ Math.round((customButtonsState.globalOpacity ?? 0.85) * 100) }}%</span>
            </div>
            <input
              type="range"
              class="form-range play-pop-range"
              min="0.25"
              max="1"
              step="0.05"
              v-model.number="customButtonsState.globalOpacity"
            />
          </div>
          <div class="play-pop-chips play-pop-footer">
            <button
              type="button"
              class="play-pop-chip play-pop-chip-full"
              :class="{ active: customButtonsEditing }"
              @click="onEnterCustomButtonsEdit"
            >
              <Pencil :size="12" />
              <span>{{ $t('play.custom_edit_layout') }}</span>
            </button>
          </div>
        </template>

        <!-- 5. Resolution Picker & Custom WxH Mini-Popover -->
        <template v-else-if="activePopover === 'resolution'">
          <div class="play-pop-head">
            <span class="play-pop-title">{{ $t('play.resolution') }}</span>
            <span v-if="hudResolutionLabel" class="play-pop-val"><strong>{{ hudResolutionLabel }}</strong></span>
          </div>
          <div class="play-pop-chips play-pop-presets">
            <button
              v-for="preset in RESOLUTION_QUICK_PRESETS"
              :key="preset.label"
              type="button"
              class="play-pop-chip play-pop-chip-compact"
              :class="{
                active:
                  currentStreamResolution.width === preset.width &&
                  currentStreamResolution.height === preset.height,
              }"
              @click="applyPresetResolution(preset.width, preset.height)"
            >
              {{ preset.label }}
            </button>
          </div>
          <form class="play-pop-res-form" @submit.prevent="submitCustomResolution">
            <input
              type="number"
              inputmode="numeric"
              class="play-pop-res-input"
              :min="RESOLUTION_MIN_WIDTH"
              :max="RESOLUTION_MAX_WIDTH"
              step="2"
              :aria-label="$t('play.custom_width')"
              :placeholder="$t('play.custom_width')"
              v-model.number="customResWidth"
            />
            <span class="play-pop-res-sep">×</span>
            <input
              type="number"
              inputmode="numeric"
              class="play-pop-res-input"
              :min="RESOLUTION_MIN_HEIGHT"
              :max="RESOLUTION_MAX_HEIGHT"
              step="2"
              :aria-label="$t('play.custom_height')"
              :placeholder="$t('play.custom_height')"
              v-model.number="customResHeight"
            />
            <button
              type="button"
              class="play-pop-chip play-pop-chip-compact play-pop-res-swap"
              :title="$t('play.swap_resolution')"
              :aria-label="$t('play.swap_resolution')"
              @click="swapCustomResolution"
            >
              <ArrowLeftRight :size="12" />
            </button>
            <button type="submit" class="play-pop-chip play-pop-chip-compact active play-pop-res-apply">
              {{ $t('play.custom_apply_btn') }}
            </button>
          </form>
          <div class="play-pop-chips play-pop-footer">
            <button
              type="button"
              class="play-pop-chip play-pop-chip-compact"
              @click="triggerFitWindowNow"
            >
              {{ $t('play.fit_window_now') }}<template v-if="windowResolution"> ({{ windowResolution.width }}×{{ windowResolution.height }})</template>
            </button>
            <button
              type="button"
              class="play-pop-chip play-pop-chip-compact"
              :class="{ active: form.dynamicResize }"
              @click="form.dynamicResize = !form.dynamicResize"
            >
              {{ $t('play.dynamic_resize') }}
            </button>
          </div>
        </template>
      </div>
    </Transition>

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
      <div v-if="effectiveToast" class="play-hud-toast">{{ effectiveToast }}</div>
    </div>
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
import { computed, nextTick, onBeforeUnmount, onMounted, reactive, ref, watch } from 'vue';
import { useI18n } from 'vue-i18n';
import {
  Activity,
  ArrowLeftRight,
  Check,
  ChevronDown,
  ChevronLeft,
  ChevronRight,
  ChevronUp,
  ChevronsUp,
  ClipboardCopy,
  FolderUp,
  GripVertical,
  Hand,
  Keyboard,
  LayoutGrid,
  Maximize2,
  Mic,
  MicOff,
  Minimize2,
  Monitor,
  MonitorPlay,
  Mouse,
  MousePointer2,
  Pencil,
  PhoneOff,
  RefreshCw,
  SlidersHorizontal,
  Smartphone,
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
import {
  RESOLUTION_MAX_HEIGHT,
  RESOLUTION_MAX_WIDTH,
  RESOLUTION_MIN_HEIGHT,
  RESOLUTION_MIN_WIDTH,
  clampHudRectPosition,
  computeNormalizedHudPosition,
  getViewportOrientation,
  resolveHudAutoHideEdge,
  resolveHudPixelPosition,
  sanitizeStreamResolution,
  snapHudPositionToNearestEdge,
} from './play_settings.js';

const BITRATE_QUICK_PRESETS = [8, 15, 25, 40, 80];
const RESOLUTION_QUICK_PRESETS = [
  { label: '720p', width: 1280, height: 720 },
  { label: '1080p', width: 1920, height: 1080 },
  { label: '1440p', width: 2560, height: 1440 },
  { label: '4K', width: 3840, height: 2160 },
];
const EDGE_HIDE_LEAVE_DELAY_MS = 550;
const EDGE_HIDE_INITIAL_DELAY_MS = 1100;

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
  customButtonsState: { type: Object, default: null },
  hasActiveMic: { type: Boolean, default: false },
  micMuted: { type: Boolean, default: false },
  showPerfOverlay: { type: Boolean, default: false },
  drawerOpen: { type: Boolean, default: false },
  hudCustomizerOpen: { type: Boolean, default: false },
  stickyMods: { type: Object, required: true },
  windowSize: { type: Object, required: true },
  windowResolution: { type: Object, default: null },
  isCoarsePointer: { type: Boolean, default: undefined },
  safeArea: { type: Object, default: null },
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
  'toggle-mic-mute',
  'volume-change',
  'update:liveBitrateMbps',
  'commit-live-bitrate',
  'toggle-live-abr',
  'toggle-live-adaptive-resolution',
  'apply-live-resolution',
  'fit-window-now',
  'toggle-touch-mode',
  'select-touch-mode',
  'toggle-hud-keys',
  'toggle-custom-buttons',
  'toggle-custom-buttons-edit',
  'select-custom-profile',
  'toggle-perf-overlay',
  'request-idr',
  'disconnect',
  'toggle-drawer',
  'hold-mouse',
  'toggle-sticky-mod',
  'tap-key',
  'hud-edge-hidden-change',
]);

const { t } = useI18n();

const hudRef = ref(null);
const pillRef = ref(null);
const popoverRef = ref(null);
const hudDragging = ref(false);
const hudHovering = ref(false);
const hudIdle = ref(false);
const edgeRevealed = ref(false);
const activePopover = ref(null); // null | 'audio' | 'stream' | 'touchMode' | 'customButtons' | 'resolution'
const popoverOffsetX = ref(0);
const customResWidth = ref(1920);
const customResHeight = ref(1080);
const disconnectArmed = ref(false);
const localToast = ref('');
const pillScrollFade = reactive({ left: false, right: false });

let hudDragSession = null;
let lastDragMovedAt = 0;
let hudLongPressTimer = null;
let btnLongPressTimer = null;
let btnLongPressTriggered = null;
let autoHideTimer = null;
let edgeHideTimer = null;
let disconnectArmTimer = null;
let localToastTimer = null;
let lastDisconnectPointerType = 'mouse';

const detectedCoarsePointer = ref(false);
const resolvedCoarsePointer = computed(() =>
  typeof props.isCoarsePointer === 'boolean' ? props.isCoarsePointer : detectedCoarsePointer.value
);

const effectiveToast = computed(() => localToast.value || props.hudToast);

function showLocalToast(message, durationMs = 2500) {
  localToast.value = message;
  clearTimeout(localToastTimer);
  localToastTimer = setTimeout(() => {
    localToast.value = '';
  }, durationMs);
}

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

const currentStreamResolution = computed(() => {
  const w = props.stats?.videoWidth || props.negotiated?.width || props.form?.customWidth || 1920;
  const h = props.stats?.videoHeight || props.negotiated?.height || props.form?.customHeight || 1080;
  return { width: w, height: h };
});

function syncCustomResDraft() {
  const cur = currentStreamResolution.value;
  customResWidth.value = cur.width;
  customResHeight.value = cur.height;
}

watch(activePopover, (kind) => {
  if (kind === 'resolution') {
    syncCustomResDraft();
  }
});

function applyPresetResolution(width, height) {
  wakeHudActivity();
  customResWidth.value = width;
  customResHeight.value = height;
  emit('apply-live-resolution', { width, height });
  closePopover();
}

function swapCustomResolution() {
  wakeHudActivity();
  const prevW = customResWidth.value;
  customResWidth.value = customResHeight.value;
  customResHeight.value = prevW;
}

function submitCustomResolution() {
  wakeHudActivity();
  const safe = sanitizeStreamResolution(customResWidth.value, customResHeight.value);
  if (!safe) return;
  customResWidth.value = safe.width;
  customResHeight.value = safe.height;
  emit('apply-live-resolution', safe);
  closePopover();
}

function triggerFitWindowNow() {
  wakeHudActivity();
  emit('fit-window-now');
  closePopover();
}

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

const touchModeShortLabel = computed(() => {
  if (props.form.touchMode === 'ios') return t('play.touch_ios');
  if (props.form.touchMode === 'trackpad') return t('play.touch_trackpad');
  return t('play.touch_direct');
});

const currentOrientation = computed(() =>
  getViewportOrientation(
    props.windowSize?.width || (typeof window !== 'undefined' ? window.innerWidth : 1280),
    props.windowSize?.height || (typeof window !== 'undefined' ? window.innerHeight : 720)
  )
);

const effectiveIconDock = computed(() => {
  if (props.hudState !== 'icon') return 'none';
  if (props.hudConfig.edgeAutoHide) return 'none';
  if (props.hudConfig.edgeDockIcon === false) return 'none';
  if (!props.hudPos.custom) return 'none';
  const oriDock = props.hudPos.orientations?.[currentOrientation.value]?.dock;
  const dock = oriDock || props.hudPos.dock || 'none';
  return ['left', 'right', 'top', 'bottom'].includes(dock) ? dock : 'none';
});

const effectiveAutoHideEdge = computed(() =>
  resolveHudAutoHideEdge(props.hudPos, {
    enabled: Boolean(props.hudConfig?.edgeAutoHide),
    orientation: currentOrientation.value,
  })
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
  if (effectiveAutoHideEdge.value === 'bottom') return true;
  const h = props.windowSize?.height || (typeof window !== 'undefined' ? window.innerHeight : 720);
  return props.hudPos.custom && props.hudPos.y > h * 0.64;
});

const popoverFlipUp = computed(() => {
  if (hudFlipUp.value) return true;
  const h = props.windowSize?.height || (typeof window !== 'undefined' ? window.innerHeight : 720);
  if (props.hudPos.custom && props.hudPos.y > h * 0.56) return true;
  if (activePopover.value && hudRef.value && typeof window !== 'undefined') {
    const rect = hudRef.value.getBoundingClientRect();
    return rect.bottom > window.innerHeight * 0.6;
  }
  return false;
});

const popoverAnchorStyle = computed(() => {
  if (!popoverOffsetX.value) return null;
  return {
    '--pop-offset-x': `${Math.round(popoverOffsetX.value)}px`,
  };
});

const connectionDotClass = computed(() => {
  if (props.connectionState === 'connected') return 'dot-ok';
  if (props.connectionState === 'failed' || props.connectionState === 'disconnected') return 'dot-err';
  return 'dot-warn';
});

function getSafeAreaInsets() {
  if (props.safeArea && typeof props.safeArea === 'object') {
    return props.safeArea;
  }
  return { top: 0, right: 0, bottom: 0, left: 0 };
}

/* ---------- Auto-Hide / Edge Auto-Hide / Idle Fade ---------- */

function shouldPauseAutoHide() {
  return (
    hudDragging.value ||
    hudHovering.value ||
    Boolean(activePopover.value) ||
    props.drawerOpen ||
    props.hudCustomizerOpen ||
    props.fileDrawerOpen ||
    props.hudKeysOpen ||
    disconnectArmed.value ||
    props.connectionState !== 'connected'
  );
}

function shouldPauseEdgeHide({ ignoreHover = false } = {}) {
  return (
    hudDragging.value ||
    (!ignoreHover && hudHovering.value) ||
    Boolean(activePopover.value) ||
    props.drawerOpen ||
    props.hudCustomizerOpen ||
    props.fileDrawerOpen ||
    props.hudKeysOpen ||
    disconnectArmed.value ||
    Boolean(effectiveToast.value) ||
    props.connectionState !== 'connected'
  );
}

const isEdgeHidden = computed(
  () => effectiveAutoHideEdge.value !== 'none' && !edgeRevealed.value && !shouldPauseEdgeHide()
);

function clearEdgeHideTimer() {
  if (edgeHideTimer) {
    clearTimeout(edgeHideTimer);
    edgeHideTimer = null;
  }
}

function scheduleEdgeHide(delayMs = EDGE_HIDE_LEAVE_DELAY_MS) {
  clearEdgeHideTimer();
  if (effectiveAutoHideEdge.value === 'none') return;
  if (shouldPauseEdgeHide()) return;
  edgeHideTimer = setTimeout(() => {
    edgeHideTimer = null;
    if (effectiveAutoHideEdge.value === 'none' || shouldPauseEdgeHide()) return;
    edgeRevealed.value = false;
  }, delayMs);
}

function revealFromEdge() {
  clearEdgeHideTimer();
  hudIdle.value = false;
  edgeRevealed.value = true;
}

function onEdgeHandlePointerEnter(e) {
  if (e?.pointerType === 'touch') return;
  hudHovering.value = true;
  revealFromEdge();
}

function onEdgeHandlePointerDown() {
  // Handled on click for touch to avoid sliding a toolbar button under an active tap
}

function onEdgeHandleClick() {
  revealFromEdge();
}

function clearAutoHideTimer() {
  if (autoHideTimer) {
    clearTimeout(autoHideTimer);
    autoHideTimer = null;
  }
}

function scheduleAutoHide() {
  clearAutoHideTimer();
  const sec = Number(props.hudConfig?.autoHideSec) || 0;
  if (sec <= 0 || shouldPauseAutoHide()) {
    hudIdle.value = false;
    return;
  }
  autoHideTimer = setTimeout(() => {
    autoHideTimer = null;
    if (shouldPauseAutoHide()) return;
    hudIdle.value = true;
    if (props.hudState === 'expanded') {
      emit('set-hud-state', 'compact');
    }
    if (effectiveAutoHideEdge.value !== 'none') {
      edgeRevealed.value = false;
    }
  }, sec * 1000);
}

function wakeHudActivity() {
  hudIdle.value = false;
  if (effectiveAutoHideEdge.value !== 'none') {
    clearEdgeHideTimer();
    edgeRevealed.value = true;
  }
  scheduleAutoHide();
}

function onHudPointerEnter(e) {
  if (e?.pointerType === 'touch') return;
  hudHovering.value = true;
  hudIdle.value = false;
  clearAutoHideTimer();
  clearEdgeHideTimer();
  if (effectiveAutoHideEdge.value !== 'none') {
    edgeRevealed.value = true;
  }
}

function onHudPointerLeave(e) {
  if (e?.pointerType === 'touch') return;
  hudHovering.value = false;
  scheduleAutoHide();
  scheduleEdgeHide(EDGE_HIDE_LEAVE_DELAY_MS);
}

watch(
  () => props.hudConfig?.edgeAutoHide,
  (enabled) => {
    if (enabled) {
      edgeRevealed.value = true;
      if (props.hudPos.custom && effectiveAutoHideEdge.value === 'none' && hudRef.value) {
        const rect = hudRef.value.getBoundingClientRect();
        const vw = window.innerWidth;
        const vh = window.innerHeight;
        const ori = getViewportOrientation(vw, vh);
        const snapped = snapHudPositionToNearestEdge({
          x: props.hudPos.x,
          y: props.hudPos.y,
          width: rect.width,
          height: rect.height,
          viewportWidth: vw,
          viewportHeight: vh,
          safeArea: getSafeAreaInsets(),
          pad: 6,
          dockEdges: ['top', 'left', 'right', 'bottom'],
        });
        if (!props.hudPos.orientations || typeof props.hudPos.orientations !== 'object') {
          props.hudPos.orientations = {};
        }
        props.hudPos.custom = true;
        props.hudPos.x = snapped.x;
        props.hudPos.y = snapped.y;
        props.hudPos.rx = snapped.rx;
        props.hudPos.ry = snapped.ry;
        props.hudPos.dock = snapped.dock;
        props.hudPos.orientations[ori] = {
          custom: true,
          rx: snapped.rx,
          ry: snapped.ry,
          dock: snapped.dock,
        };
        emit('save-hud-position', {
          orientation: ori,
          ...snapped,
        });
      }
      nextTick(() => applyResolvedPosition({ applyDock: true }));
      scheduleEdgeHide(EDGE_HIDE_INITIAL_DELAY_MS);
    } else {
      clearEdgeHideTimer();
      edgeRevealed.value = false;
      nextTick(() => clampPosition());
    }
  }
);

let prevEdgeHidePaused = false;
watch(
  [
    effectiveAutoHideEdge,
    () => props.drawerOpen,
    () => props.hudCustomizerOpen,
    () => props.fileDrawerOpen,
    () => props.hudKeysOpen,
    () => props.connectionState,
    activePopover,
    hudDragging,
    disconnectArmed,
    effectiveToast,
  ],
  () => {
    const edge = effectiveAutoHideEdge.value;
    if (edge === 'none') {
      prevEdgeHidePaused = false;
      clearEdgeHideTimer();
      return;
    }
    const paused = shouldPauseEdgeHide();
    if (paused) {
      prevEdgeHidePaused = true;
      clearEdgeHideTimer();
      edgeRevealed.value = true;
      return;
    }
    const justUnpaused = prevEdgeHidePaused;
    prevEdgeHidePaused = false;
    if (edgeRevealed.value && (justUnpaused || !resolvedCoarsePointer.value)) {
      scheduleEdgeHide(justUnpaused ? EDGE_HIDE_INITIAL_DELAY_MS : EDGE_HIDE_LEAVE_DELAY_MS);
    }
  },
  { immediate: true }
);

watch(
  [
    () => props.hudConfig?.autoHideSec,
    () => props.hudState,
    () => props.drawerOpen,
    () => props.hudCustomizerOpen,
    () => props.fileDrawerOpen,
    () => props.hudKeysOpen,
    () => props.connectionState,
    activePopover,
    hudDragging,
    disconnectArmed,
  ],
  () => {
    if (shouldPauseAutoHide()) {
      hudIdle.value = false;
      clearAutoHideTimer();
    } else {
      scheduleAutoHide();
    }
  },
  { immediate: true }
);

/* ---------- Inline Mini-Popovers ---------- */

function closePopover() {
  if (!activePopover.value) return;
  activePopover.value = null;
  popoverOffsetX.value = 0;
}

function computePopoverOffset(anchorEl) {
  if (!anchorEl || !hudRef.value || typeof window === 'undefined') {
    popoverOffsetX.value = 0;
    return;
  }
  const wrapperRect = hudRef.value.getBoundingClientRect();
  const anchorRect = anchorEl.getBoundingClientRect();
  const wrapperCenterX = wrapperRect.left + wrapperRect.width / 2;
  const anchorCenterX = anchorRect.left + anchorRect.width / 2;
  let desiredOffset = anchorCenterX - wrapperCenterX;
  const popWidth = popoverRef.value?.offsetWidth || 248;
  const halfPop = popWidth / 2;
  const minCenter = 8 + halfPop;
  const maxCenter = window.innerWidth - 8 - halfPop;
  const clampedCenter = Math.max(minCenter, Math.min(maxCenter, wrapperCenterX + desiredOffset));
  popoverOffsetX.value = clampedCenter - wrapperCenterX;
}

function togglePopover(kind, anchorEl) {
  wakeHudActivity();
  cancelDisconnectArm();
  if (activePopover.value === kind) {
    closePopover();
    return;
  }
  activePopover.value = kind;
  nextTick(() => computePopoverOffset(anchorEl));
}

function onStatsTriggerClick(e) {
  if (performance.now() - lastDragMovedAt < 220) return;
  togglePopover('stream', e.currentTarget);
}

function onPopoverVolumeInput(e) {
  const val = Number(e.target.value);
  if (Number.isFinite(val)) {
    props.form.volume = val;
    emit('volume-change');
  }
}

function selectBitratePreset(mbps) {
  emit('update:liveBitrateMbps', mbps);
  emit('commit-live-bitrate', mbps);
}

function selectTouchMode(mode) {
  props.form.touchMode = mode;
  emit('select-touch-mode', mode);
  if (mode !== 'trackpad') {
    closePopover();
  }
}

function onEnterCustomButtonsEdit() {
  closePopover();
  emit('toggle-custom-buttons-edit');
}

function startBtnLongPress(e, popoverKind, anchorEl) {
  cancelBtnLongPress();
  btnLongPressTriggered = null;
  if (e.pointerType === 'mouse' && e.button !== 0) return;
  btnLongPressTimer = setTimeout(() => {
    btnLongPressTimer = null;
    btnLongPressTriggered = popoverKind;
    togglePopover(popoverKind, anchorEl);
  }, 460);
}

function cancelBtnLongPress() {
  if (btnLongPressTimer) {
    clearTimeout(btnLongPressTimer);
    btnLongPressTimer = null;
  }
}

function onSplitMainClick(popoverKind, action) {
  if (btnLongPressTriggered === popoverKind) {
    btnLongPressTriggered = null;
    return;
  }
  onHudAction(action);
}

function onHudAction(action) {
  wakeHudActivity();
  cancelDisconnectArm();
  closePopover();
  action();
}

/* ---------- Disconnect Safety Guard ---------- */

function cancelDisconnectArm() {
  if (disconnectArmTimer) {
    clearTimeout(disconnectArmTimer);
    disconnectArmTimer = null;
  }
  disconnectArmed.value = false;
}

function onDisconnectPointerDown(e) {
  lastDisconnectPointerType = e.pointerType || 'mouse';
}

function onDisconnectClick() {
  wakeHudActivity();
  closePopover();
  const requireDoubleTap = resolvedCoarsePointer.value || lastDisconnectPointerType === 'touch';
  if (!requireDoubleTap) {
    emit('disconnect');
    return;
  }
  if (disconnectArmed.value) {
    cancelDisconnectArm();
    localToast.value = '';
    emit('disconnect');
    return;
  }
  disconnectArmed.value = true;
  showLocalToast(t('play.disconnect_confirm_tap'), 2500);
  clearTimeout(disconnectArmTimer);
  disconnectArmTimer = setTimeout(() => {
    disconnectArmTimer = null;
    disconnectArmed.value = false;
  }, 2500);
}

/* ---------- Global Close Listeners for Popover ---------- */

function onWindowPopoverPointerDown(e) {
  const inHud = Boolean(hudRef.value && e.target instanceof Node && hudRef.value.contains(e.target));
  if (inHud) {
    return;
  }
  if (activePopover.value) {
    closePopover();
  }
  if (disconnectArmed.value) {
    cancelDisconnectArm();
  }
  if (effectiveAutoHideEdge.value !== 'none' && edgeRevealed.value && !shouldPauseEdgeHide({ ignoreHover: true })) {
    clearEdgeHideTimer();
    hudHovering.value = false;
    edgeRevealed.value = false;
  }
}

function onWindowPopoverKeyDown(e) {
  if (!activePopover.value || e.key !== 'Escape' || e.isComposing) return;
  e.preventDefault();
  e.stopImmediatePropagation();
  closePopover();
}

watch(
  [() => props.hudState, () => props.drawerOpen, () => props.hudCustomizerOpen],
  ([state, drawer, customizer]) => {
    if (state === 'icon' || drawer || customizer) {
      closePopover();
    }
  }
);

/* ---------- Scroll Edge Fade for Narrow Single-Row Pill ---------- */

function updatePillScrollFade() {
  const el = pillRef.value;
  if (!el) {
    pillScrollFade.left = false;
    pillScrollFade.right = false;
    return;
  }
  const maxScroll = el.scrollWidth - el.clientWidth;
  if (maxScroll <= 4) {
    pillScrollFade.left = false;
    pillScrollFade.right = false;
    return;
  }
  pillScrollFade.left = el.scrollLeft > 4;
  pillScrollFade.right = el.scrollLeft < maxScroll - 4;
}

watch(
  [visibleHudButtons, () => props.hudState, () => props.windowSize?.width, () => props.hudConfig?.scale],
  () => {
    nextTick(updatePillScrollFade);
  }
);

/* ---------- Orientation-Aware Normalized Positioning & Drag ---------- */

function applyResolvedPosition({ applyDock } = {}) {
  if (!hudRef.value) return;
  const rect = hudRef.value.getBoundingClientRect();
  if (!rect.width && !rect.height) return;
  const vw = window.innerWidth;
  const vh = window.innerHeight;
  const safeArea = getSafeAreaInsets();
  const ori = getViewportOrientation(vw, vh);

  const hasOriMap = Boolean(props.hudPos.orientations && typeof props.hudPos.orientations === 'object');
  const oriEntry = hasOriMap ? props.hudPos.orientations[ori] : null;

  if (hasOriMap && (!oriEntry || !oriEntry.custom)) {
    props.hudPos.custom = false;
    props.hudPos.dock = 'none';
    return;
  }

  if (!props.hudPos.custom && !oriEntry?.custom) return;

  const resolved = resolveHudPixelPosition(props.hudPos, {
    viewportWidth: vw,
    viewportHeight: vh,
    width: rect.width,
    height: rect.height,
    safeArea,
    pad: 6,
    orientation: ori,
    applyEdgeDock:
      typeof applyDock === 'boolean'
        ? applyDock
        : (props.hudState === 'icon' && props.hudConfig.edgeDockIcon !== false) ||
          Boolean(props.hudConfig?.edgeAutoHide),
  });

  props.hudPos.custom = resolved.custom;
  props.hudPos.x = resolved.x;
  props.hudPos.y = resolved.y;
  props.hudPos.rx = resolved.rx;
  props.hudPos.ry = resolved.ry;
  props.hudPos.dock = resolved.dock;
}

function clampPosition() {
  if (!hudRef.value) return;
  const rect = hudRef.value.getBoundingClientRect();
  if (!rect.width && !rect.height) return;

  if (
    props.hudPos.orientations ||
    (props.hudPos.custom && typeof props.hudPos.rx === 'number' && typeof props.hudPos.ry === 'number')
  ) {
    applyResolvedPosition();
    return;
  }

  if (!props.hudPos.custom) return;
  const clamped = clampHudRectPosition({
    x: props.hudPos.x,
    y: props.hudPos.y,
    width: rect.width,
    height: rect.height,
    viewportWidth: window.innerWidth,
    viewportHeight: window.innerHeight,
    pad: 6,
    safeArea: getSafeAreaInsets(),
  });
  props.hudPos.x = clamped.x;
  props.hudPos.y = clamped.y;
}

watch(
  [currentOrientation, () => props.hudState, () => props.hudConfig?.edgeDockIcon, () => props.hudConfig?.edgeAutoHide],
  () => {
    nextTick(() => {
      clampPosition();
      updatePillScrollFade();
    });
  }
);

watch(
  () => props.hudPos.custom,
  (isCustom) => {
    if (!isCustom) {
      props.hudPos.dock = 'none';
      if (props.hudPos.orientations) {
        delete props.hudPos.orientations[currentOrientation.value];
      }
    }
  }
);

function clearHudLongPress() {
  if (hudLongPressTimer) {
    clearTimeout(hudLongPressTimer);
    hudLongPressTimer = null;
  }
}

function detachHudDragListeners() {
  window.removeEventListener('pointermove', onHudWindowPointerMove);
  window.removeEventListener('pointerup', onHudWindowPointerUp);
  window.removeEventListener('pointercancel', onHudWindowPointerUp);
}

function onHudPointerDown(e, isIconMode) {
  wakeHudActivity();
  if (hudDragSession) return;
  if (e.pointerType === 'mouse' && e.button !== 0) return;

  const targetEl = e.target instanceof Element ? e.target : null;
  if (!isIconMode && targetEl && targetEl.closest('button, input, select, textarea, a')) {
    return;
  }

  // On narrow horizontally-scrollable pill, let swiping over buttons/empty track scroll horizontally;
  // dragging from grip / status dot / stats area moves the whole HUD.
  if (!isIconMode && pillRef.value && pillRef.value.scrollWidth > pillRef.value.clientWidth + 2) {
    const onDragZone = Boolean(targetEl?.closest('.play-hud-grip, .play-status-dot, .play-hud-stats-trigger'));
    if (!onDragZone) {
      return;
    }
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
    longPressed: false,
  };

  // Touch-friendly long-press (~520ms without dragging) opens HUD customizer
  clearHudLongPress();
  hudLongPressTimer = setTimeout(() => {
    hudLongPressTimer = null;
    if (hudDragSession && !hudDragSession.moved) {
      hudDragSession.longPressed = true;
      hudDragSession = null;
      hudDragging.value = false;
      detachHudDragListeners();
      closePopover();
      emit('open-hud-customizer');
    }
  }, 520);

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
    clearHudLongPress();
    closePopover();
    hudDragSession.moved = true;
    hudDragging.value = true;
    props.hudPos.custom = true;
    props.hudPos.dock = 'none';
  }
  const clamped = clampHudRectPosition({
    x: hudDragSession.origX + dx,
    y: hudDragSession.origY + dy,
    width: hudDragSession.width,
    height: hudDragSession.height,
    viewportWidth: window.innerWidth,
    viewportHeight: window.innerHeight,
    pad: 6,
    safeArea: getSafeAreaInsets(),
  });
  props.hudPos.x = clamped.x;
  props.hudPos.y = clamped.y;
}

function onHudWindowPointerUp(e) {
  if (!hudDragSession || hudDragSession.pointerId !== e.pointerId) return;
  clearHudLongPress();
  const drag = hudDragSession;
  hudDragSession = null;
  hudDragging.value = false;
  detachHudDragListeners();

  if (drag.longPressed) return;

  if (drag.moved) {
    lastDragMovedAt = performance.now();
    const vw = window.innerWidth;
    const vh = window.innerHeight;
    const ori = getViewportOrientation(vw, vh);
    const edgeAutoHideEnabled = Boolean(props.hudConfig?.edgeAutoHide);
    const allowEdgeDock = edgeAutoHideEnabled || (drag.isIconMode && props.hudConfig.edgeDockIcon !== false);
    const normalized = computeNormalizedHudPosition({
      x: props.hudPos.x,
      y: props.hudPos.y,
      width: drag.width,
      height: drag.height,
      viewportWidth: vw,
      viewportHeight: vh,
      safeArea: getSafeAreaInsets(),
      pad: 6,
      allowEdgeDock,
      edgeSnapThreshold: edgeAutoHideEnabled ? 32 : 24,
      dockEdges: edgeAutoHideEnabled ? ['left', 'right', 'top', 'bottom'] : ['left', 'right', 'top'],
    });
    if (!props.hudPos.orientations || typeof props.hudPos.orientations !== 'object') {
      props.hudPos.orientations = {};
    }
    props.hudPos.custom = true;
    props.hudPos.x = normalized.x;
    props.hudPos.y = normalized.y;
    props.hudPos.rx = normalized.rx;
    props.hudPos.ry = normalized.ry;
    props.hudPos.dock = normalized.dock;
    props.hudPos.orientations[ori] = {
      custom: true,
      rx: normalized.rx,
      ry: normalized.ry,
      dock: normalized.dock,
    };
    emit('save-hud-position', {
      orientation: ori,
      ...normalized,
    });
    // Re-align after edge-dock morphs icon width/height or docks bar flush to edge
    if (normalized.dock !== 'none') {
      nextTick(() => applyResolvedPosition({ applyDock: true }));
      if (edgeAutoHideEnabled) {
        edgeRevealed.value = true;
        scheduleEdgeHide(EDGE_HIDE_INITIAL_DELAY_MS);
      }
    }
  } else if (drag.isIconMode && e.type !== 'pointercancel') {
    emit('set-hud-state', 'expanded');
  }
}

function containsNode(node) {
  return Boolean(hudRef.value && node instanceof Node && hudRef.value.contains(node));
}

onMounted(() => {
  if (typeof window !== 'undefined' && window.matchMedia) {
    detectedCoarsePointer.value = window.matchMedia('(pointer: coarse)').matches;
  }
  window.addEventListener('pointerdown', onWindowPopoverPointerDown, { capture: true });
  window.addEventListener('keydown', onWindowPopoverKeyDown, { capture: true });
  nextTick(() => {
    clampPosition();
    updatePillScrollFade();
    if (effectiveAutoHideEdge.value !== 'none') {
      edgeRevealed.value = true;
      scheduleEdgeHide(EDGE_HIDE_INITIAL_DELAY_MS);
    }
  });
});

onBeforeUnmount(() => {
  clearAutoHideTimer();
  clearEdgeHideTimer();
  clearHudLongPress();
  cancelBtnLongPress();
  cancelDisconnectArm();
  clearTimeout(localToastTimer);
  detachHudDragListeners();
  window.removeEventListener('pointerdown', onWindowPopoverPointerDown, { capture: true });
  window.removeEventListener('keydown', onWindowPopoverKeyDown, { capture: true });
  hudDragSession = null;
  hudDragging.value = false;
});

defineExpose({
  containsNode,
  clampPosition,
  closePopover,
});

watch(
  isEdgeHidden,
  (hidden) => {
    emit('hud-edge-hidden-change', Boolean(hidden));
  },
  { immediate: true }
);
</script>

<style scoped>
.play-hud-wrapper {
  position: fixed;
  top: max(8px, env(safe-area-inset-top));
  left: 50%;
  transform: translateX(-50%);
  z-index: var(--play-z-hud);
  display: flex;
  flex-direction: column;
  align-items: center;
  gap: 6px;
  pointer-events: none;
  contain: layout style;
}

.play-hud-wrapper.play-hud-autohide-top:not(.play-hud-wrapper-custom) {
  top: env(safe-area-inset-top, 0px);
}

/* ---------- Edge Auto-Hide Stage & Peek Handle ---------- */

.play-hud-stage {
  position: relative;
  z-index: 1;
  display: inline-flex;
  align-items: center;
  justify-content: center;
  transition: transform 220ms cubic-bezier(0.22, 1, 0.36, 1), opacity 190ms ease;
}

.play-hud-wrapper-dragging .play-hud-stage {
  transform: none !important;
  transition: none !important;
}

.play-hud-autohide-top:not(.play-hud-edge-hidden) .play-hud-stage:not(.play-hud-stage-docked-icon) {
  transform: translateY(6px);
}

.play-hud-autohide-bottom:not(.play-hud-edge-hidden) .play-hud-stage:not(.play-hud-stage-docked-icon) {
  transform: translateY(-6px);
}

.play-hud-autohide-left:not(.play-hud-edge-hidden) .play-hud-stage:not(.play-hud-stage-docked-icon) {
  transform: translateX(6px);
}

.play-hud-autohide-right:not(.play-hud-edge-hidden) .play-hud-stage:not(.play-hud-stage-docked-icon) {
  transform: translateX(-6px);
}

.play-hud-edge-hidden .play-hud-stage {
  opacity: 0;
  visibility: hidden;
  pointer-events: none;
}

.play-hud-edge-hidden .play-hud-stage .play-hud-pill,
.play-hud-edge-hidden .play-hud-stage .play-hud-icon-btn {
  pointer-events: none;
}

.play-hud-edge-hidden.play-hud-autohide-top .play-hud-stage {
  transform: translateY(calc(-100% - 14px));
}

.play-hud-edge-hidden.play-hud-autohide-bottom .play-hud-stage {
  transform: translateY(calc(100% + 14px));
}

.play-hud-edge-hidden.play-hud-autohide-left .play-hud-stage {
  transform: translateX(calc(-100% - 14px));
}

.play-hud-edge-hidden.play-hud-autohide-right .play-hud-stage {
  transform: translateX(calc(100% + 14px));
}

.play-hud-edge-handle {
  position: absolute;
  z-index: 0;
  display: inline-flex;
  align-items: center;
  justify-content: center;
  padding: 0;
  margin: 0;
  border: none;
  background: transparent;
  cursor: pointer !important;
  pointer-events: auto;
  touch-action: manipulation;
  opacity: 0;
  transition: opacity 200ms ease;
}

.play-hud-edge-handle-visible {
  z-index: 2;
  opacity: 1;
}

.play-hud-edge-handle-top {
  top: 0;
  left: 50%;
  transform: translateX(-50%);
  width: min(100%, 116px);
  height: 16px;
  align-items: flex-start;
  padding-top: 3px;
}

.play-hud-edge-handle-top.play-hud-edge-handle-visible {
  width: 116px;
  height: 18px;
}

.play-hud-edge-handle-top.play-hud-edge-handle-icon.play-hud-edge-handle-visible {
  width: 72px;
}

.play-hud-edge-handle-bottom {
  bottom: 0;
  left: 50%;
  transform: translateX(-50%);
  width: min(100%, 116px);
  height: 16px;
  align-items: flex-end;
  padding-bottom: 3px;
}

.play-hud-edge-handle-bottom.play-hud-edge-handle-visible {
  width: 116px;
  height: 18px;
}

.play-hud-edge-handle-bottom.play-hud-edge-handle-icon.play-hud-edge-handle-visible {
  width: 72px;
}

.play-hud-edge-handle-left {
  left: 0;
  top: 50%;
  transform: translateY(-50%);
  width: 16px;
  height: min(100%, 96px);
  justify-content: flex-start;
  padding-left: 3px;
}

.play-hud-edge-handle-left.play-hud-edge-handle-visible {
  width: 18px;
  height: 96px;
}

.play-hud-edge-handle-left.play-hud-edge-handle-icon.play-hud-edge-handle-visible {
  height: 68px;
}

.play-hud-edge-handle-right {
  right: 0;
  top: 50%;
  transform: translateY(-50%);
  width: 16px;
  height: min(100%, 96px);
  justify-content: flex-end;
  padding-right: 3px;
}

.play-hud-edge-handle-right.play-hud-edge-handle-visible {
  width: 18px;
  height: 96px;
}

.play-hud-edge-handle-right.play-hud-edge-handle-icon.play-hud-edge-handle-visible {
  height: 68px;
}

.play-hud-edge-pill {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  border-radius: 999px;
  background: rgba(226, 232, 240, 0.44);
  border: 1px solid rgba(15, 23, 42, 0.34);
  box-shadow: 0 2px 10px rgba(0, 0, 0, 0.36);
  backdrop-filter: var(--play-blur-subtle);
  -webkit-backdrop-filter: var(--play-blur-subtle);
  transition: background-color 160ms ease, box-shadow 160ms ease, transform 160ms ease;
}

.play-hud-edge-handle-top .play-hud-edge-pill,
.play-hud-edge-handle-bottom .play-hud-edge-pill {
  width: 64px;
  height: 5px;
}

.play-hud-edge-handle-top.play-hud-edge-handle-icon .play-hud-edge-pill,
.play-hud-edge-handle-bottom.play-hud-edge-handle-icon .play-hud-edge-pill {
  width: 44px;
  height: 5px;
}

.play-hud-edge-handle-left .play-hud-edge-pill,
.play-hud-edge-handle-right .play-hud-edge-pill {
  width: 5px;
  height: 64px;
}

.play-hud-edge-handle-left.play-hud-edge-handle-icon .play-hud-edge-pill,
.play-hud-edge-handle-right.play-hud-edge-handle-icon .play-hud-edge-pill {
  width: 5px;
  height: 44px;
}

@media (hover: hover) {
  .play-hud-edge-handle:hover .play-hud-edge-pill {
    background: var(--play-accent-bg);
    box-shadow: 0 0 10px var(--play-accent-glow);
  }
}

.play-hud-edge-dot {
  width: 4px;
  height: 4px;
  border-radius: 50%;
  flex-shrink: 0;
}

.play-hud-attachments {
  position: absolute;
  top: calc(100% + 6px);
  left: 50%;
  transform: translateX(-50%);
  z-index: var(--play-z-popover);
  display: flex;
  flex-direction: column;
  align-items: center;
  gap: 6px;
  pointer-events: none;
}

.play-hud-attachments.play-hud-attachments-up {
  top: auto;
  bottom: calc(100% + 6px);
  flex-direction: column-reverse;
}

.play-hud-wrapper-idle .play-hud-pill,
.play-hud-wrapper-idle .play-hud-icon-btn {
  opacity: min(var(--hud-opacity, 0.95), 0.42);
  transition: opacity 320ms ease, background-color 150ms ease, border-color 150ms ease, transform 140ms ease;
}

/* ---------- Icon & Edge-Dock Handle ---------- */

.play-hud-icon-btn {
  pointer-events: auto;
  touch-action: none;
  user-select: none;
  -webkit-user-select: none;
  position: relative;
  display: inline-flex;
  align-items: center;
  justify-content: center;
  width: calc(36px * var(--hud-scale, 1));
  height: calc(36px * var(--hud-scale, 1));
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
  transition: opacity 180ms ease, background-color 150ms ease, border-color 150ms ease, transform 140ms ease,
    width 160ms ease, height 160ms ease, border-radius 160ms ease;
}

.play-hud-icon-btn :deep(svg) {
  width: calc(16px * var(--hud-scale, 1));
  height: calc(16px * var(--hud-scale, 1));
}

.play-hud-icon-btn.play-hud-edge-dock-left {
  width: 24px;
  height: 50px;
  border-radius: 0 12px 12px 0;
  border-left: none;
  opacity: min(var(--hud-opacity, 0.95), 0.78);
}

.play-hud-icon-btn.play-hud-edge-dock-right {
  width: 24px;
  height: 50px;
  border-radius: 12px 0 0 12px;
  border-right: none;
  opacity: min(var(--hud-opacity, 0.95), 0.78);
}

.play-hud-icon-btn.play-hud-edge-dock-top {
  width: 54px;
  height: 24px;
  border-radius: 0 0 12px 12px;
  border-top: none;
  opacity: min(var(--hud-opacity, 0.95), 0.78);
}

.play-hud-icon-btn.play-hud-edge-dock-bottom {
  width: 54px;
  height: 24px;
  border-radius: 12px 12px 0 0;
  border-bottom: none;
  opacity: min(var(--hud-opacity, 0.95), 0.78);
}

.play-hud-icon-btn.play-hud-edge-dock-left .play-hud-icon-dot {
  top: 6px;
  right: 5px;
}

.play-hud-icon-btn.play-hud-edge-dock-right .play-hud-icon-dot {
  top: 6px;
  right: auto;
  left: 5px;
}

.play-hud-icon-btn.play-hud-edge-dock-top .play-hud-icon-dot {
  top: 5px;
  right: 7px;
}

.play-hud-icon-btn.play-hud-edge-dock-bottom .play-hud-icon-dot {
  top: auto;
  bottom: 5px;
  right: 7px;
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

/* ---------- HUD Pill ---------- */

.play-hud-grip {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  color: rgba(203, 213, 225, 0.58);
  padding: 2px 1px;
  margin-left: -2px;
  cursor: grab !important;
  touch-action: none;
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
  flex-wrap: nowrap;
  gap: calc(5px * var(--hud-scale, 1));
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
  max-width: calc(100vw - 16px - env(safe-area-inset-left) - env(safe-area-inset-right));
  contain: layout style;
  transition: opacity 180ms ease, border-color 140ms ease;
}

.play-hud-pill::-webkit-scrollbar {
  display: none;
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

.play-hud-stats-trigger {
  display: inline-flex;
  align-items: center;
  gap: calc(8px * var(--hud-scale, 1));
  padding: 2px calc(6px * var(--hud-scale, 1));
  margin: -2px 0;
  border-radius: var(--play-radius-pill);
  cursor: pointer !important;
  touch-action: none;
  flex-shrink: 0;
  font-variant-numeric: tabular-nums;
  white-space: nowrap;
  transition: background-color 140ms ease, color 140ms ease;
}

@media (hover: hover) {
  .play-hud-stats-trigger:hover {
    background: rgba(255, 255, 255, 0.1);
  }
}

.play-hud-stats-trigger.active {
  background: var(--play-accent-soft);
  box-shadow: inset 0 0 0 1px var(--play-accent-border);
}

.play-hud-stats {
  gap: calc(9px * var(--hud-scale, 1));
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
  flex-shrink: 0;
}

.play-status-dot {
  width: calc(8px * var(--hud-scale, 1));
  height: calc(8px * var(--hud-scale, 1));
  border-radius: 50%;
  flex-shrink: 0;
  touch-action: none;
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

/* ---------- Buttons & Split Controls ---------- */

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
  transition: background-color 140ms ease, color 140ms ease, box-shadow 140ms ease;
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

.play-hud-btn-caret {
  width: auto;
  gap: 2px;
  padding: 0 calc(6px * var(--hud-scale, 1)) 0 calc(7px * var(--hud-scale, 1));
}

.play-hud-inline-caret {
  opacity: 0.72;
  width: calc(10px * var(--hud-scale, 1)) !important;
  height: calc(10px * var(--hud-scale, 1)) !important;
}

.play-hud-split {
  display: inline-flex;
  align-items: center;
  height: calc(28px * var(--hud-scale, 1));
  border-radius: 999px;
  background: rgba(255, 255, 255, 0.08);
  overflow: hidden;
  flex-shrink: 0;
  transition: background-color 140ms ease, box-shadow 140ms ease;
}

.play-hud-split.popover-open {
  box-shadow: 0 0 0 1px var(--play-accent-border);
}

.play-hud-split-main,
.play-hud-split-caret {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  height: 100%;
  border: none;
  background: transparent;
  color: #f8fafc;
  cursor: pointer !important;
  padding: 0;
  transition: background-color 140ms ease, color 140ms ease;
}

.play-hud-split-main {
  width: calc(26px * var(--hud-scale, 1));
  padding-left: 2px;
}

.play-hud-split-main :deep(svg) {
  width: calc(14px * var(--hud-scale, 1));
  height: calc(14px * var(--hud-scale, 1));
}

.play-hud-split-caret {
  width: calc(16px * var(--hud-scale, 1));
  padding-right: 2px;
  border-left: 1px solid rgba(255, 255, 255, 0.12);
  color: rgba(248, 250, 252, 0.78);
}

.play-hud-split-caret :deep(svg) {
  width: calc(11px * var(--hud-scale, 1));
  height: calc(11px * var(--hud-scale, 1));
}

@media (hover: hover) {
  .play-hud-split-main:hover:not(.active),
  .play-hud-split-caret:hover:not(.active) {
    background: rgba(255, 255, 255, 0.16);
  }
}

.play-hud-split-main.active,
.play-hud-split-caret.active {
  background: var(--play-accent-bg);
  color: var(--play-accent-fg);
}

.play-hud-btn-danger {
  background: rgba(220, 38, 38, 0.85);
  color: #ffffff;
}

.play-hud-btn-danger-spaced {
  margin-left: 6px;
}

.play-hud-btn-danger-armed {
  background: #ef4444;
  box-shadow: 0 0 0 2px rgba(254, 202, 202, 0.9), 0 0 12px rgba(239, 68, 68, 0.75);
  animation: play-danger-pulse 0.85s ease-in-out infinite alternate;
}

@keyframes play-danger-pulse {
  from {
    transform: scale(1);
  }
  to {
    transform: scale(1.07);
  }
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

/* ---------- Inline Mini-Popovers ---------- */

.play-hud-popover {
  pointer-events: auto;
  z-index: var(--play-z-popover);
  width: min(264px, calc(100vw - 16px));
  max-height: calc(100dvh - 80px);
  overflow-y: auto;
  padding: 10px 12px;
  border-radius: var(--play-radius-panel);
  background: var(--play-surface-drawer);
  backdrop-filter: var(--play-blur-panel);
  -webkit-backdrop-filter: var(--play-blur-panel);
  border: 1px solid var(--play-border-strong);
  box-shadow: var(--play-shadow-panel);
  color: var(--play-text);
  font-size: 12px;
  display: flex;
  flex-direction: column;
  gap: 8px;
  transform: translateX(var(--pop-offset-x, 0px));
  cursor: default !important;
  user-select: none;
}

.play-hud-pop-enter-active,
.play-hud-pop-leave-active {
  transition: opacity 140ms ease, transform 150ms cubic-bezier(0.22, 1, 0.36, 1);
}

.play-hud-pop-enter-from,
.play-hud-pop-leave-to {
  opacity: 0;
  transform: translateX(var(--pop-offset-x, 0px)) translateY(-6px) scale(0.97);
}

.play-hud-popover-up.play-hud-pop-enter-from,
.play-hud-popover-up.play-hud-pop-leave-to {
  transform: translateX(var(--pop-offset-x, 0px)) translateY(6px) scale(0.97);
}

.play-pop-head {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
}

.play-pop-title {
  font-size: 12px;
  font-weight: 600;
  color: var(--play-text);
}

.play-pop-subtitle {
  font-size: 11px;
  color: var(--play-text-muted);
}

.play-pop-val {
  font-size: 11px;
  color: var(--play-text-secondary);
  font-variant-numeric: tabular-nums;
}

.play-pop-range {
  width: 100%;
  margin: 0;
}

.play-pop-chips {
  display: flex;
  flex-wrap: wrap;
  gap: 5px;
}

.play-pop-presets {
  justify-content: space-between;
}

.play-pop-chip {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  gap: 5px;
  padding: 5px 9px;
  min-height: 28px;
  border-radius: var(--play-radius-control);
  border: 1px solid var(--play-border-strong);
  background: var(--play-surface-control);
  color: var(--play-text);
  font-size: 11px;
  font-weight: 500;
  cursor: pointer !important;
  transition: background-color 140ms ease, border-color 140ms ease;
}

.play-pop-chip-compact {
  padding: 3px 7px;
  min-height: 24px;
  font-size: 11px;
}

.play-pop-chip-full {
  width: 100%;
}

@media (hover: hover) {
  .play-pop-chip:hover:not(.active) {
    background: var(--play-surface-control-hover);
  }
}

.play-pop-chip.active {
  background: var(--play-accent-bg);
  border-color: var(--play-accent-border);
  color: var(--play-accent-fg);
}

.play-pop-options {
  display: flex;
  flex-direction: column;
  gap: 4px;
}

.play-pop-option {
  display: flex;
  align-items: center;
  gap: 8px;
  width: 100%;
  padding: 7px 9px;
  min-height: 34px;
  border-radius: var(--play-radius-control);
  border: 1px solid var(--play-border-subtle);
  background: var(--play-surface-subtle);
  color: var(--play-text);
  font-size: 12px;
  text-align: left;
  cursor: pointer !important;
  transition: background-color 140ms ease, border-color 140ms ease;
}

@media (hover: hover) {
  .play-pop-option:hover:not(.active) {
    background: var(--play-surface-control-hover);
  }
}

.play-pop-option.active {
  background: var(--play-accent-soft);
  border-color: var(--play-accent-border);
  color: var(--play-text);
}

.play-pop-option-text {
  flex: 1;
  min-width: 0;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.play-pop-check {
  color: var(--play-accent-text);
  flex-shrink: 0;
}

.play-pop-sub {
  padding-top: 6px;
  border-top: 1px solid var(--play-border-subtle);
  display: flex;
  flex-direction: column;
  gap: 5px;
}

.play-pop-footer {
  padding-top: 4px;
  border-top: 1px solid var(--play-border-subtle);
}

.play-pop-res-form {
  display: flex;
  align-items: center;
  gap: 4px;
}

.play-pop-res-input {
  flex: 1 1 0;
  min-width: 0;
  width: 0;
  height: 28px;
  padding: 0 6px;
  border-radius: var(--play-radius-control);
  border: 1px solid var(--play-border-strong);
  background: var(--play-surface-control);
  color: var(--play-text);
  font-size: 12px;
  font-variant-numeric: tabular-nums;
  text-align: center;
  outline: none;
  user-select: text;
  -webkit-user-select: text;
}

.play-pop-res-input:focus {
  border-color: var(--play-accent-border);
}

.play-pop-res-sep {
  font-size: 11px;
  color: var(--play-text-muted);
  flex-shrink: 0;
}

.play-pop-res-swap {
  padding: 3px 6px;
  flex-shrink: 0;
}

.play-pop-res-apply {
  flex-shrink: 0;
}

/* ---------- Toast, Warn, Perf Overlay, VKeys ---------- */

.play-hud-toast {
  pointer-events: none;
  padding: 4px 12px;
  border-radius: 999px;
  background: rgba(15, 23, 42, 0.9);
  color: #f8fafc;
  font-size: 12px;
  border: 1px solid rgba(255, 255, 255, 0.16);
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
  contain: layout style;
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
  gap: 4px;
  padding: 4px 7px;
  border-radius: 12px;
  background: var(--play-surface-bar);
  backdrop-filter: var(--play-blur-bar);
  -webkit-backdrop-filter: var(--play-blur-bar);
  border: 1px solid var(--play-border);
  box-shadow: var(--play-shadow-bar);
  overflow-x: auto;
  scrollbar-width: none;
  max-width: calc(100vw - 12px - env(safe-area-inset-left) - env(safe-area-inset-right));
}

.play-hud-vkeys-bar::-webkit-scrollbar {
  display: none;
}

.play-mbar-sep {
  width: 1px;
  height: 16px;
  background: var(--play-border-strong);
  flex-shrink: 0;
  margin: 0 1px;
}

.play-mbtn {
  flex-shrink: 0;
  display: inline-flex;
  align-items: center;
  justify-content: center;
  min-width: 28px;
  height: 26px;
  padding: 0 7px;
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

/* ---------- Mobile & Coarse-Pointer Ergonomics ---------- */

@media (max-width: 768px) {
  .play-hud-wrapper {
    top: max(6px, env(safe-area-inset-top));
    max-width: calc(100vw - 10px - env(safe-area-inset-left) - env(safe-area-inset-right));
  }

  .play-hud-wrapper.play-hud-autohide-top:not(.play-hud-wrapper-custom) {
    top: env(safe-area-inset-top, 0px);
  }

  .play-hud-pill {
    flex-wrap: nowrap;
    justify-content: flex-start;
    overflow-x: auto;
    overflow-y: hidden;
    scrollbar-width: none;
    -webkit-overflow-scrolling: touch;
    overscroll-behavior-x: contain;
    touch-action: pan-x;
    gap: calc(5px * var(--hud-scale, 1));
    padding: calc(4px * var(--hud-scale, 1)) calc(8px * var(--hud-scale, 1));
    max-width: calc(100vw - 12px - env(safe-area-inset-left) - env(safe-area-inset-right));
    border-radius: var(--play-radius-pill);
    font-size: calc(11px * var(--hud-scale, 1));
  }

  .play-hud-pill-fade-left {
    -webkit-mask-image: linear-gradient(to right, transparent 0, #000 16px, #000 100%);
    mask-image: linear-gradient(to right, transparent 0, #000 16px, #000 100%);
  }

  .play-hud-pill-fade-right {
    -webkit-mask-image: linear-gradient(to right, #000 0, #000 calc(100% - 16px), transparent 100%);
    mask-image: linear-gradient(to right, #000 0, #000 calc(100% - 16px), transparent 100%);
  }

  .play-hud-pill-fade-left.play-hud-pill-fade-right {
    -webkit-mask-image: linear-gradient(to right, transparent 0, #000 16px, #000 calc(100% - 16px), transparent 100%);
    mask-image: linear-gradient(to right, transparent 0, #000 16px, #000 calc(100% - 16px), transparent 100%);
  }

  .play-hud-pill-compact {
    gap: calc(5px * var(--hud-scale, 1));
    padding: calc(4px * var(--hud-scale, 1)) calc(8px * var(--hud-scale, 1));
  }

  .play-hud-stats {
    gap: calc(6px * var(--hud-scale, 1));
  }
}

@media (max-width: 768px), (pointer: coarse) {
  .play-hud-edge-handle-top.play-hud-edge-handle-visible,
  .play-hud-edge-handle-bottom.play-hud-edge-handle-visible {
    height: 24px;
  }

  .play-hud-edge-handle-left.play-hud-edge-handle-visible,
  .play-hud-edge-handle-right.play-hud-edge-handle-visible {
    width: 24px;
  }

  .play-hud-icon-btn:not(.play-hud-edge-dock) {
    min-width: 40px;
    min-height: 40px;
  }

  .play-hud-btn {
    min-width: 34px;
    min-height: 34px;
    width: calc(35px * var(--hud-scale, 1));
    height: calc(35px * var(--hud-scale, 1));
  }

  .play-hud-btn :deep(svg) {
    width: calc(16px * var(--hud-scale, 1));
    height: calc(16px * var(--hud-scale, 1));
  }

  .play-hud-btn-text {
    width: auto;
    min-width: 36px;
    padding: 0 calc(9px * var(--hud-scale, 1));
  }

  .play-hud-btn-caret {
    width: auto;
    min-width: 42px;
    padding: 0 7px 0 9px;
  }

  .play-hud-split {
    min-height: 34px;
    height: calc(35px * var(--hud-scale, 1));
  }

  .play-hud-split-main {
    min-width: 32px;
    width: calc(32px * var(--hud-scale, 1));
  }

  .play-hud-split-caret {
    min-width: 22px;
    width: calc(22px * var(--hud-scale, 1));
  }

  .play-mbtn {
    min-width: 34px;
    height: 34px;
    padding: 0 9px;
    font-size: 12px;
  }

  .play-pop-chip {
    min-height: 32px;
    padding: 5px 10px;
  }
}
</style>
