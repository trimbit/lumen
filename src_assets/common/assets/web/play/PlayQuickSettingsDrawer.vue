<template>
  <PlayDrawer
    ref="drawerRef"
    :open="open"
    :streaming="streaming"
    size="md"
    :title="$t('play.quick_settings')"
    @close="emit('close')"
  >
    <template #icon>
      <SlidersHorizontal :size="15" />
    </template>

    <!-- 4-Tab Segmented Subheader -->
    <template #subheader>
      <div class="play-qs-tabs" role="tablist">
        <button
          v-for="tab in TABS"
          :key="tab.id"
          type="button"
          role="tab"
          class="play-qs-tab"
          :class="{ active: activeTab === tab.id }"
          :aria-selected="activeTab === tab.id"
          @click="activeTab = tab.id"
        >
          <component :is="tab.icon" :size="13" />
          <span>{{ $t(tab.i18nKey) }}</span>
        </button>
      </div>
    </template>

    <!-- TAB 1: Media (Audio, Video, Bitrate, Display, Portrait Split Layout) -->
    <template v-if="activeTab === 'media'">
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

      <!-- Bitrate & ABR -->
      <div class="play-drawer-section">
        <div class="play-drawer-row">
          <span>{{ $t('play.bitrate') }}: <strong>{{ liveBitrateMbps }} Mbps</strong></span>
          <label class="play-toggle-inline">
            <input type="checkbox" :checked="form.enableAbr" @change="emit('toggle-live-abr', $event.target.checked)" />
            <span>ABR</span>
          </label>
        </div>
        <div class="play-drawer-chips mb-2">
          <button
            v-for="mbps in BITRATE_QUICK_PRESETS"
            :key="mbps"
            type="button"
            class="play-chip play-chip-compact"
            :class="{ active: Math.round(liveBitrateMbps) === mbps }"
            @click="selectBitratePreset(mbps)"
          >
            {{ mbps }} Mbps
          </button>
        </div>
        <input
          type="range"
          class="form-range"
          :min="BITRATE_MIN_MBPS"
          :max="BITRATE_MAX_MBPS"
          step="1"
          :value="liveBitrateMbps"
          @input="emit('update:liveBitrateMbps', Number($event.target.value))"
          @change="emit('commit-live-bitrate')"
        />
      </div>

      <!-- Live Resolution -->
      <div class="play-drawer-section">
        <div class="play-drawer-row">
          <span>{{ $t('play.resolution') }}</span>
          <strong v-if="currentResolutionLabel">{{ currentResolutionLabel }}</strong>
        </div>
        <div class="play-drawer-chips mb-2">
          <button
            v-for="preset in RESOLUTION_QUICK_PRESETS"
            :key="preset.label"
            type="button"
            class="play-chip play-chip-compact"
            :class="{
              active:
                currentResolution?.width === preset.width &&
                currentResolution?.height === preset.height,
            }"
            @click="applyQuickResolution(preset.width, preset.height)"
          >
            {{ preset.label }}
          </button>
        </div>
        <form class="play-qs-res-form" @submit.prevent="submitCustomResolution">
          <input
            type="number"
            inputmode="numeric"
            class="play-qs-res-input"
            :min="RESOLUTION_MIN_WIDTH"
            :max="RESOLUTION_MAX_WIDTH"
            step="2"
            :aria-label="$t('play.custom_width')"
            :placeholder="$t('play.custom_width')"
            v-model.number="customResWidth"
          />
          <span class="play-qs-res-sep">×</span>
          <input
            type="number"
            inputmode="numeric"
            class="play-qs-res-input"
            :min="RESOLUTION_MIN_HEIGHT"
            :max="RESOLUTION_MAX_HEIGHT"
            step="2"
            :aria-label="$t('play.custom_height')"
            :placeholder="$t('play.custom_height')"
            v-model.number="customResHeight"
          />
          <button
            type="button"
            class="play-chip play-chip-compact"
            :title="$t('play.swap_resolution')"
            :aria-label="$t('play.swap_resolution')"
            @click="swapCustomResolution"
          >
            <ArrowLeftRight :size="12" />
          </button>
          <button type="submit" class="play-chip play-chip-compact active">
            {{ $t('play.custom_apply_btn') }}
          </button>
        </form>
      </div>

      <!-- Display & Render -->
      <div class="play-drawer-section">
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
          <button type="button" class="play-chip" @click="emit('request-idr')">
            <RefreshCw :size="12" class="me-1" />IDR
          </button>
        </div>
        <div v-if="form.scaleMode !== 'native'" class="mt-2">
          <div class="play-drawer-label">{{ $t('play.video_fit_mode') }}</div>
          <div class="play-drawer-chips">
            <button
              type="button"
              class="play-chip"
              :class="{ active: (form.videoFitMode || 'contain') === 'contain' }"
              @click="form.videoFitMode = 'contain'"
            >
              {{ $t('play.video_fit_contain') }}
            </button>
            <button
              type="button"
              class="play-chip"
              :class="{ active: form.videoFitMode === 'cover' }"
              @click="form.videoFitMode = 'cover'"
            >
              {{ $t('play.video_fit_cover') }}
            </button>
            <button
              type="button"
              class="play-chip"
              :class="{ active: form.videoFitMode === 'fill' }"
              @click="form.videoFitMode = 'fill'"
            >
              {{ $t('play.video_fit_fill') }}
            </button>
          </div>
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

      <!-- Host Display -->
      <div v-if="streaming || serverConfig.displays.length > 0" class="play-drawer-section">
        <div class="play-drawer-label-row">
          <div class="play-drawer-label">{{ $t('play.host_display') }}</div>
          <button
            type="button"
            class="play-drawer-inline-btn"
            :title="$t('play.refresh_displays')"
            :aria-label="$t('play.refresh_displays')"
            :disabled="displaysRefreshing"
            @click="emit('refresh-host-displays')"
          >
            <RefreshCw :size="11" :class="{ 'play-spin': displaysRefreshing }" />
          </button>
        </div>
        <div class="play-drawer-chips">
          <button
            v-for="d in serverConfig.displays"
            :key="d.index"
            type="button"
            class="play-chip"
            :class="{ active: activeDisplayIndex === d.index }"
            :title="d.label && d.name && d.label !== d.name ? `#${d.index + 1} ${d.label} (${d.name})` : (d.label || d.name || `#${d.index + 1}`)"
            @click="emit('switch-host-display', d.index)"
          >
            <Monitor :size="12" class="me-1" />#{{ d.index + 1 }}<span v-if="d.label" class="play-chip-sub"> · {{ d.label }}</span>
          </button>
          <button
            v-if="streaming && serverConfig.displays.length === 0"
            type="button"
            class="play-chip"
            @click="emit('switch-host-display', 0)"
          >
            <Monitor :size="12" class="me-1" />#1
          </button>
        </div>
      </div>

      <!-- Background FPS Limit -->
      <div class="play-drawer-section">
        <div class="play-drawer-label">{{ $t('play.background_fps_mode') }}</div>
        <div class="play-drawer-chips">
          <button
            type="button"
            class="play-chip"
            :class="{ active: form.backgroundFpsMode === 'off' }"
            @click="form.backgroundFpsMode = 'off'"
          >
            {{ $t('play.background_fps_off') }}
          </button>
          <button
            type="button"
            class="play-chip"
            :class="{ active: form.backgroundFpsMode === 'hidden' }"
            @click="form.backgroundFpsMode = 'hidden'"
          >
            {{ $t('play.background_fps_hidden_short') }}
          </button>
          <button
            type="button"
            class="play-chip"
            :class="{ active: form.backgroundFpsMode === 'blur' }"
            @click="form.backgroundFpsMode = 'blur'"
          >
            {{ $t('play.background_fps_blur_short') }}
          </button>
        </div>
        <div v-if="form.backgroundFpsMode !== 'off'" class="play-drawer-chips mt-2">
          <button
            v-for="fpsVal in BACKGROUND_FPS_OPTIONS"
            :key="fpsVal"
            type="button"
            class="play-chip"
            :class="{ active: Number(form.backgroundFps) === fpsVal }"
            @click="form.backgroundFps = fpsVal"
          >
            {{ fpsVal }} FPS
          </button>
        </div>
      </div>

      <!-- Mobile Portrait Split Layout Toggle -->
      <div class="play-drawer-section play-drawer-section-last">
        <div class="play-drawer-row">
          <span>{{ $t('play.portrait_split_layout') }}</span>
          <button
            type="button"
            class="play-chip"
            :class="{ active: Boolean(form.portraitSplitLayout) }"
            @click="form.portraitSplitLayout = !form.portraitSplitLayout"
          >
            {{ form.portraitSplitLayout ? $t('play.custom_enabled') : $t('play.custom_disabled') }}
          </button>
        </div>
      </div>
    </template>

    <!-- TAB 2: Input & Touch -->
    <template v-else-if="activeTab === 'input'">
      <!-- Cursor Mode -->
      <div class="play-drawer-section">
        <div class="play-drawer-label">{{ $t('play.cursor_mode_label') }}</div>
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

      <!-- Mouse & Touch Mode -->
      <div class="play-drawer-section">
        <div class="play-drawer-label">{{ $t('play.mouse_and_touch_label') }}</div>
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
        </div>
        <div class="play-drawer-chips mt-2">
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
      </div>

      <!-- Input Toggles -->
      <div class="play-drawer-section">
        <div class="play-drawer-chips">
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

      <!-- Host Platform Shortcuts, Quick Actions & Disconnect -->
      <div class="play-drawer-section play-drawer-section-last">
        <div class="play-drawer-label">{{ $t('play.host_quick_actions') }}</div>
        <div class="play-drawer-chips">
          <template v-if="isMacHost">
            <button type="button" class="play-chip" @click="emit('send-host-combo', [0xa2], 0x20, 0x02)">
              {{ $t('play.action_switch_ime') }}
            </button>
            <button type="button" class="play-chip" @click="emit('send-host-combo', [0x5b], 0x20, 0x08)">⌘ Space</button>
            <button
              type="button"
              class="play-chip"
              @click="emit('start-host-switcher', { label: '⌘ Tab', modifiers: [0x5b], vk: 0x09 })"
            >
              ⌘ Tab
            </button>
            <button type="button" class="play-chip" @click="emit('send-host-combo', [0x5b, 0xa4], 0x1b, 0x0c)">
              {{ $t('play.action_force_quit') }}
            </button>
            <button type="button" class="play-chip" @click="emit('send-host-combo', [0xa2, 0x5b], 0x51, 0x0a)">
              {{ $t('play.action_lock_screen') }}
            </button>
          </template>
          <template v-else>
            <button type="button" class="play-chip" @click="emit('send-host-combo', [0x5b], 0x20, 0x08)">
              {{ $t('play.action_switch_ime') }}
            </button>
            <button type="button" class="play-chip" @click="emit('send-host-combo', [0x5b], 0x44, 0x08)">
              {{ $t('play.action_show_desktop') }}
            </button>
            <button
              type="button"
              class="play-chip"
              @click="emit('start-host-switcher', { label: 'Alt+Tab', modifiers: [0xa4], vk: 0x09 })"
            >
              Alt+Tab
            </button>
            <button type="button" class="play-chip" @click="emit('send-host-combo', [0xa2, 0xa0], 0x1b, 0x03)">
              {{ $t('play.action_task_manager') }}
            </button>
            <button type="button" class="play-chip" @click="emit('send-host-action', 'lock')">
              {{ $t('play.action_lock_screen') }}
            </button>
          </template>
          <button type="button" class="play-chip" @click="emit('send-host-action', 'wake_display')">
            {{ $t('play.action_wake_display') }}
          </button>
          <button type="button" class="play-chip" @click="emit('send-host-action', 'sleep_display')">
            {{ $t('play.action_sleep_display') }}
          </button>
          <button type="button" class="play-chip" @click="onConfirmSleepHost">
            {{ $t('play.action_sleep_host') }}
          </button>
          <button type="button" class="play-chip" @click="emit('tap-key', 0x1b)">Esc</button>
          <button type="button" class="play-chip" @click="emit('tap-key', 0x09)">Tab</button>
          <button type="button" class="play-chip play-chip-danger" @click="emit('disconnect')">
            <PhoneOff :size="12" class="me-1" />{{ $t('play.disconnect') }}
          </button>
          <button
            type="button"
            class="play-chip play-chip-danger"
            :disabled="disconnectingAll"
            @click="emit('disconnect-all')"
            :title="$t('play.disconnect_all_hint')"
          >
            <Power :size="12" class="me-1" />{{ disconnectingAll ? $t('play.disconnecting_all') : $t('play.disconnect_all') }}
          </button>
        </div>
        <div class="play-drawer-hint mt-2">
          Ctrl+Alt+Shift + Q(Quit) · S(Stats) · Z(Lock) · X(Full) · M(Mouse) · D(Menu)
        </div>
      </div>
    </template>

    <!-- TAB 3: Custom Virtual Buttons -->
    <template v-else-if="activeTab === 'buttons'">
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
      </div>

      <div class="play-drawer-section">
        <div class="play-drawer-label">{{ $t('play.custom_profile') }}</div>
        <div class="play-drawer-chips">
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
      </div>

      <div class="play-drawer-section play-drawer-section-last">
        <div class="play-drawer-row">
          <span>{{ $t('play.custom_global_opacity') }}: <strong>{{ Math.round(customButtonsState.globalOpacity * 100) }}%</strong></span>
        </div>
        <input
          type="range"
          class="form-range"
          min="0.25"
          max="1"
          step="0.05"
          :disabled="!customButtonsState.enabled"
          v-model.number="customButtonsState.globalOpacity"
        />
      </div>
    </template>

    <!-- TAB 4: Embedded HUD Toolbar & Appearance Customizer -->
    <template v-else>
      <!-- Presets -->
      <div class="play-drawer-section">
        <div class="play-drawer-row mb-1">
          <span class="play-qs-section-title">{{ $t('play.hud_presets') }}</span>
          <button type="button" class="play-qs-link-btn" @click="onResetHudDefaults">
            <RotateCcw :size="11" class="me-1" />{{ $t('play.reset_defaults') }}
          </button>
        </div>
        <div class="play-drawer-chips">
          <button
            v-for="preset in HUD_PRESETS"
            :key="preset.id"
            type="button"
            class="play-chip"
            :class="{ active: activePresetId === preset.id }"
            @click="applyHudPreset(hudConfig, preset.id)"
          >
            {{ $t(preset.i18nKey) }}
          </button>
        </div>
      </div>

      <!-- HUD State, Position, Edge-Dock & Auto-Hide -->
      <div class="play-drawer-section">
        <div class="play-drawer-row mb-1">
          <span class="play-qs-section-title">{{ $t('play.hud_state_and_pos') }}</span>
          <button
            v-if="hasCustomHudPos"
            type="button"
            class="play-qs-link-btn"
            @click="emit('reset-hud-position')"
          >
            {{ $t('play.hud_reset_position') }}
          </button>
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
          <span>{{ $t('play.hud_auto_hide') }}</span>
          <div class="play-qs-mini-group">
            <button
              v-for="sec in HUD_AUTO_HIDE_OPTIONS"
              :key="sec"
              type="button"
              class="play-qs-mini-chip"
              :class="{ active: (hudConfig.autoHideSec || 0) === sec }"
              @click="hudConfig.autoHideSec = sec"
            >
              {{ sec === 0 ? $t('play.off') : `${sec}s` }}
            </button>
          </div>
        </div>
        <div class="play-drawer-row mt-2">
          <span>{{ $t('play.hud_edge_mode') }}</span>
          <div class="play-qs-mini-group" role="radiogroup" :aria-label="$t('play.hud_edge_mode')">
            <button
              v-for="mode in HUD_EDGE_MODE_OPTIONS"
              :key="mode.id"
              type="button"
              role="radio"
              :aria-checked="edgeMode === mode.id"
              class="play-qs-mini-chip"
              :class="{ active: edgeMode === mode.id }"
              @click="setHudEdgeMode(hudConfig, mode.id)"
            >
              {{ $t(mode.i18nKey) }}
            </button>
          </div>
        </div>
      </div>

      <!-- Theme Accent & Panel/HUD Appearance -->
      <div class="play-drawer-section">
        <div class="play-drawer-row mb-1">
          <span class="play-qs-section-title">{{ $t('play.hud_appearance') }}</span>
          <span class="play-qs-accent-code">{{ activeAccentHex.toUpperCase() }}</span>
        </div>
        <div class="play-qs-swatches mb-2">
          <button
            v-for="theme in PLAY_ACCENT_THEMES"
            :key="theme.id"
            type="button"
            class="play-qs-swatch"
            :class="{ active: hudConfig.accentTheme === theme.id }"
            :style="{ '--swatch-color': theme.hex }"
            :title="$t(theme.i18nKey)"
            @click="hudConfig.accentTheme = theme.id"
          >
            <Check v-if="hudConfig.accentTheme === theme.id" :size="12" />
          </button>
          <label
            class="play-qs-swatch play-qs-swatch-custom"
            :class="{ active: hudConfig.accentTheme === 'custom' }"
            :style="{ '--swatch-color': hudConfig.customAccent }"
            :title="$t('play.theme_accent_custom')"
          >
            <input
              type="color"
              class="play-qs-color-input"
              :value="hudConfig.customAccent"
              @input="onCustomAccentInput"
            />
            <span class="play-qs-swatch-plus">+</span>
          </label>
        </div>

        <div class="play-qs-slider-block">
          <div class="play-drawer-row">
            <span>{{ $t('play.panel_opacity') }}: <strong>{{ Math.round(hudConfig.panelOpacity * 100) }}%</strong></span>
            <div class="play-qs-mini-group">
              <button
                v-for="val in PANEL_OPACITY_SHORTCUTS"
                :key="val"
                type="button"
                class="play-qs-mini-chip"
                :class="{ active: Math.abs(hudConfig.panelOpacity - val) < 0.01 }"
                @click="hudConfig.panelOpacity = val"
              >
                {{ Math.round(val * 100) }}%
              </button>
            </div>
          </div>
          <input
            type="range"
            class="form-range"
            :min="PANEL_OPACITY_MIN"
            :max="PANEL_OPACITY_MAX"
            :step="PANEL_OPACITY_STEP"
            v-model.number="hudConfig.panelOpacity"
          />
        </div>

        <div class="play-qs-slider-block">
          <div class="play-drawer-row">
            <span>{{ $t('play.panel_blur') }}: <strong>{{ hudConfig.backdropBlur ? `${hudConfig.panelBlur}px` : '0px' }}</strong></span>
            <div class="play-qs-mini-group">
              <button
                v-for="val in PANEL_BLUR_SHORTCUTS"
                :key="val"
                type="button"
                class="play-qs-mini-chip"
                :class="{ active: (hudConfig.backdropBlur ? hudConfig.panelBlur : 0) === val }"
                @click="setPanelBlur(val)"
              >
                {{ val === 0 ? $t('play.off') : `${val}` }}
              </button>
            </div>
          </div>
          <input
            type="range"
            class="form-range"
            :min="PANEL_BLUR_MIN"
            :max="PANEL_BLUR_MAX"
            :step="PANEL_BLUR_STEP"
            :value="hudConfig.backdropBlur ? hudConfig.panelBlur : 0"
            @input="setPanelBlur(Number($event.target.value))"
          />
        </div>

        <div class="play-qs-slider-block">
          <div class="play-drawer-row">
            <span>{{ $t('play.hud_size') }}: <strong>{{ Math.round(hudConfig.scale * 100) }}%</strong></span>
            <div class="play-qs-mini-group">
              <button
                v-for="val in SCALE_SHORTCUTS"
                :key="val"
                type="button"
                class="play-qs-mini-chip"
                :class="{ active: Math.abs(hudConfig.scale - val) < 0.01 }"
                @click="hudConfig.scale = val"
              >
                {{ Math.round(val * 100) }}%
              </button>
            </div>
          </div>
          <input
            type="range"
            class="form-range"
            :min="HUD_SCALE_MIN"
            :max="HUD_SCALE_MAX"
            :step="HUD_SCALE_STEP"
            v-model.number="hudConfig.scale"
          />
        </div>

        <div class="play-qs-slider-block">
          <div class="play-drawer-row">
            <span>{{ $t('play.hud_opacity') }}: <strong>{{ Math.round(hudConfig.opacity * 100) }}%</strong></span>
            <div class="play-qs-mini-group">
              <button
                v-for="val in OPACITY_SHORTCUTS"
                :key="val"
                type="button"
                class="play-qs-mini-chip"
                :class="{ active: Math.abs(hudConfig.opacity - val) < 0.01 }"
                @click="hudConfig.opacity = val"
              >
                {{ Math.round(val * 100) }}%
              </button>
            </div>
          </div>
          <input
            type="range"
            class="form-range"
            :min="HUD_OPACITY_MIN"
            :max="HUD_OPACITY_MAX"
            :step="HUD_OPACITY_STEP"
            v-model.number="hudConfig.opacity"
          />
        </div>

        <div class="play-drawer-chips mt-1">
          <button type="button" class="play-chip" :class="{ active: hudConfig.hoverOpaque }" @click="hudConfig.hoverOpaque = !hudConfig.hoverOpaque">
            {{ $t('play.hud_hover_opaque') }}
          </button>
          <button type="button" class="play-chip" :class="{ active: hudConfig.backdropBlur }" @click="toggleBackdropBlur">
            {{ $t('play.hud_backdrop_blur') }}
          </button>
          <button type="button" class="play-chip" :class="{ active: hudConfig.showGrip }" @click="hudConfig.showGrip = !hudConfig.showGrip">
            {{ $t('play.hud_show_grip') }}
          </button>
          <button type="button" class="play-chip" :class="{ active: hudConfig.showStatusDot }" @click="hudConfig.showStatusDot = !hudConfig.showStatusDot">
            {{ $t('play.hud_show_status_dot') }}
          </button>
          <button
            type="button"
            class="play-chip"
            :class="{ active: hudConfig.showBitrateTarget }"
            :disabled="!hudConfig.stats.bitrate"
            @click="hudConfig.showBitrateTarget = !hudConfig.showBitrateTarget"
          >
            {{ $t('play.hud_show_bitrate_target') }}
          </button>
        </div>
      </div>

      <!-- Visible Stats -->
      <div class="play-drawer-section">
        <div class="play-drawer-row mb-1">
          <span class="play-qs-section-title">{{ $t('play.hud_info_items') }}</span>
          <div class="play-qs-head-links">
            <button type="button" class="play-qs-link-btn" @click="setAllStats(true)">{{ $t('play.hud_select_all') }}</button>
            <button type="button" class="play-qs-link-btn" @click="setAllStats(false)">{{ $t('play.hud_hide_all') }}</button>
          </div>
        </div>
        <div class="play-drawer-chips">
          <button
            v-for="item in HUD_STAT_ITEMS"
            :key="item.id"
            type="button"
            class="play-chip"
            :class="{ active: hudConfig.stats[item.id] }"
            @click="hudConfig.stats[item.id] = !hudConfig.stats[item.id]"
          >
            {{ $t(item.i18nKey) }}
          </button>
        </div>
      </div>

      <!-- Pointer Drag-to-Reorder HUD Buttons -->
      <div class="play-drawer-section play-drawer-section-last">
        <div class="play-drawer-row mb-1">
          <span class="play-qs-section-title">
            {{ $t('play.hud_button_items') }}
            <span class="play-qs-count-badge">{{ enabledButtonCount }}/{{ hudConfig.buttonOrder.length }}</span>
          </span>
          <div class="play-qs-head-links">
            <button type="button" class="play-qs-link-btn" @click="setAllButtons(true)">{{ $t('play.hud_select_all') }}</button>
            <button type="button" class="play-qs-link-btn" @click="setAllButtons(false)">{{ $t('play.hud_hide_all') }}</button>
          </div>
        </div>
        <div ref="btnListRef" class="play-qs-btn-list">
          <div
            v-for="(btnId, index) in hudConfig.buttonOrder"
            :key="btnId"
            :data-btn-id="btnId"
            class="play-qs-btn-item"
            :class="{
              enabled: hudConfig.visibleButtons[btnId],
              dragging: draggingBtnId === btnId,
            }"
          >
            <span
              class="play-qs-drag-handle"
              :title="$t('play.hud_drag_reorder_hint')"
              @pointerdown.stop.prevent="onBtnDragStart($event, btnId)"
            >
              <GripVertical :size="13" />
            </span>
            <button
              type="button"
              class="play-qs-btn-toggle"
              @click="hudConfig.visibleButtons[btnId] = !hudConfig.visibleButtons[btnId]"
            >
              <span class="play-qs-btn-check" :class="{ checked: hudConfig.visibleButtons[btnId] }">
                <Check v-if="hudConfig.visibleButtons[btnId]" :size="11" />
              </span>
              <span class="play-qs-btn-icon">
                <template v-if="btnId === 'scaleMode'">1:1</template>
                <template v-else-if="btnId === 'vkeys'">⌘</template>
                <component v-else :is="BUTTON_ICONS[btnId]" :size="13" />
              </span>
              <span class="play-qs-btn-name">{{ $t(BUTTON_MAP[btnId]?.i18nKey || btnId) }}</span>
              <span class="play-qs-btn-state">
                {{ hudConfig.visibleButtons[btnId] ? '' : $t('play.hud_hidden_tag') }}
              </span>
            </button>
            <div class="play-qs-btn-order">
              <button
                type="button"
                class="play-qs-order-btn"
                :disabled="index === 0"
                @click="moveHudButton(hudConfig, btnId, -1)"
                :title="$t('play.hud_move_up')"
              >
                <ArrowUp :size="12" />
              </button>
              <button
                type="button"
                class="play-qs-order-btn"
                :disabled="index === hudConfig.buttonOrder.length - 1"
                @click="moveHudButton(hudConfig, btnId, 1)"
                :title="$t('play.hud_move_down')"
              >
                <ArrowDown :size="12" />
              </button>
            </div>
          </div>
        </div>
      </div>
    </template>
  </PlayDrawer>
</template>

<script setup>
import { computed, onBeforeUnmount, ref, watch } from 'vue';
import { useI18n } from 'vue-i18n';
import {
  Activity,
  ArrowDown,
  ArrowLeftRight,
  ArrowUp,
  Check,
  ClipboardCopy,
  FolderUp,
  Gamepad2,
  GripVertical,
  Keyboard,
  LayoutGrid,
  Maximize2,
  Mic,
  MicOff,
  Monitor,
  MousePointer2,
  Palette,
  Pencil,
  PhoneOff,
  Power,
  RefreshCw,
  RotateCcw,
  SlidersHorizontal,
  Smartphone,
  Sparkles,
  Tv,
  Volume2,
  VolumeX,
} from 'lucide-vue-next';
import PlayDrawer from './PlayDrawer.vue';
import {
  HUD_AUTO_HIDE_OPTIONS,
  HUD_BUTTON_ITEMS,
  HUD_EDGE_MODE_OPTIONS,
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
  getHudEdgeMode,
  moveHudButton,
  moveHudButtonToIndex,
  resolveAccentHex,
  setHudEdgeMode,
} from './hud_config.js';
import {
  BACKGROUND_FPS_OPTIONS,
  BITRATE_MAX_MBPS,
  BITRATE_MIN_MBPS,
  HIDPI_SCALE_OPTIONS,
  RESOLUTION_MAX_HEIGHT,
  RESOLUTION_MAX_WIDTH,
  RESOLUTION_MIN_HEIGHT,
  RESOLUTION_MIN_WIDTH,
  formatScaleLabel,
  sanitizeStreamResolution,
} from './play_settings.js';

const BITRATE_QUICK_PRESETS = [5, 10, 20, 40, 80, 150, 300];
const RESOLUTION_QUICK_PRESETS = [
  { label: '720p', width: 1280, height: 720 },
  { label: '1080p', width: 1920, height: 1080 },
  { label: '1440p', width: 2560, height: 1440 },
  { label: '4K', width: 3840, height: 2160 },
];
const { t } = useI18n();
const SCALE_SHORTCUTS = [0.85, 1.0, 1.15];
const OPACITY_SHORTCUTS = [0.45, 0.75, 0.95];
const PANEL_OPACITY_SHORTCUTS = [0.4, 0.65, 0.82, 0.95];
const PANEL_BLUR_SHORTCUTS = [0, 8, 16, 24];

const TABS = [
  { id: 'media', i18nKey: 'play.qs_tab_media', icon: Tv },
  { id: 'input', i18nKey: 'play.qs_tab_input', icon: Gamepad2 },
  { id: 'buttons', i18nKey: 'play.qs_tab_buttons', icon: LayoutGrid },
  { id: 'toolbar', i18nKey: 'play.qs_tab_toolbar', icon: Palette },
];

const BUTTON_MAP = Object.fromEntries(HUD_BUTTON_ITEMS.map((item) => [item.id, item]));

const BUTTON_ICONS = {
  fullscreen: Maximize2,
  pointerLock: MousePointer2,
  clipboard: ClipboardCopy,
  fileTransfer: FolderUp,
  resolution: Monitor,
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

const props = defineProps({
  open: { type: Boolean, default: false },
  streaming: { type: Boolean, default: true },
  initialTab: { type: String, default: 'media' },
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
  currentResolution: { type: Object, default: null },
  windowResolution: { type: Object, default: null },
  scaleUpdating: { type: Boolean, default: false },
  hasActiveMic: { type: Boolean, default: false },
  micMuted: { type: Boolean, default: false },
  activeDisplayIndex: { type: Number, default: -1 },
  displaysRefreshing: { type: Boolean, default: false },
  effectiveCursorMode: { type: String, default: 'remote' },
  localCursorSupported: { type: Boolean, default: true },
  hostCursorEnabled: { type: Boolean, default: true },
  webglActive: { type: Boolean, default: false },
  showPerfOverlay: { type: Boolean, default: false },
  viewportScale: { type: Number, default: 1 },
  disconnectingAll: { type: Boolean, default: false },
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
  'apply-live-resolution',
  'fit-window-now',
  'toggle-scale-mode',
  'toggle-renderer',
  'toggle-perf-overlay',
  'request-idr',
  'sharpness-change',
  'select-live-scale',
  'switch-host-display',
  'refresh-host-displays',
  'select-cursor-mode',
  'toggle-host-cursor',
  'reset-viewport-zoom',
  'toggle-custom-buttons',
  'open-custom-buttons-edit',
  'select-custom-profile',
  'open-custom-profile-manager',
  'open-custom-transfer',
  'reset-hud-position',
  'reset-hud-defaults',
  'set-hud-state',
  'send-host-combo',
  'start-host-switcher',
  'send-host-action',
  'tap-key',
  'disconnect',
  'disconnect-all',
]);

const drawerRef = ref(null);
const btnListRef = ref(null);
const activeTab = ref(TABS.some((t) => t.id === props.initialTab) ? props.initialTab : 'media');
const draggingBtnId = ref(null);
let btnDragPointerId = null;
const customResWidth = ref(1920);
const customResHeight = ref(1080);

const currentResolutionLabel = computed(() => {
  const w = props.currentResolution?.width || 0;
  const h = props.currentResolution?.height || 0;
  return w > 0 && h > 0 ? `${w}×${h}` : '';
});

function syncCustomResDraft() {
  const w = props.currentResolution?.width || props.form?.customWidth || 1920;
  const h = props.currentResolution?.height || props.form?.customHeight || 1080;
  customResWidth.value = w;
  customResHeight.value = h;
}

watch(
  () => props.open,
  (isOpen) => {
    if (isOpen) {
      syncCustomResDraft();
    }
  },
  { immediate: true }
);

watch(
  () => [props.currentResolution?.width, props.currentResolution?.height],
  ([w, h]) => {
    if (w > 0 && h > 0 && !props.open) {
      customResWidth.value = w;
      customResHeight.value = h;
    }
  }
);

function applyQuickResolution(width, height) {
  customResWidth.value = width;
  customResHeight.value = height;
  emit('apply-live-resolution', { width, height });
}

function swapCustomResolution() {
  const prevW = customResWidth.value;
  customResWidth.value = customResHeight.value;
  customResHeight.value = prevW;
}

function submitCustomResolution() {
  const safe = sanitizeStreamResolution(customResWidth.value, customResHeight.value);
  if (!safe) return;
  customResWidth.value = safe.width;
  customResHeight.value = safe.height;
  emit('apply-live-resolution', safe);
}

watch(
  () => props.initialTab,
  (next) => {
    if (TABS.some((t) => t.id === next)) {
      activeTab.value = next;
    }
  }
);

function setActiveTab(tabId) {
  if (TABS.some((t) => t.id === tabId)) {
    activeTab.value = tabId;
  }
}

function selectBitratePreset(mbps) {
  emit('update:liveBitrateMbps', mbps);
  emit('commit-live-bitrate', mbps);
}

function onConfirmSleepHost() {
  if (typeof window !== 'undefined' && typeof window.confirm === 'function') {
    if (!window.confirm(t('play.action_sleep_confirm'))) {
      return;
    }
  }
  emit('send-host-action', 'sleep');
}

/* ---------- Embedded HUD Customization Helpers ---------- */

const activeAccentHex = computed(() => resolveAccentHex(props.hudConfig));

const edgeMode = computed(() => getHudEdgeMode(props.hudConfig));

const enabledButtonCount = computed(() =>
  props.hudConfig.buttonOrder.filter((id) => Boolean(props.hudConfig.visibleButtons[id])).length
);

const PRESET_SNAPSHOTS = HUD_PRESETS.map((preset) => ({
  id: preset.id,
  config: preset.build(),
}));

const activePresetId = computed(() => {
  const cur = props.hudConfig;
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

function onCustomAccentInput(e) {
  const val = String(e.target?.value || '').trim();
  if (/^#[0-9a-fA-F]{6}$/.test(val)) {
    props.hudConfig.customAccent = val.toLowerCase();
    props.hudConfig.accentTheme = 'custom';
  }
}

function setPanelBlur(px) {
  const next = Math.max(PANEL_BLUR_MIN, Math.min(PANEL_BLUR_MAX, Math.round(px)));
  props.hudConfig.panelBlur = next;
  props.hudConfig.backdropBlur = next > 0;
}

function toggleBackdropBlur() {
  const next = !props.hudConfig.backdropBlur;
  props.hudConfig.backdropBlur = next;
  if (next && (!Number.isFinite(props.hudConfig.panelBlur) || props.hudConfig.panelBlur <= 0)) {
    props.hudConfig.panelBlur = 16;
  }
}

function setAllStats(val) {
  for (const item of HUD_STAT_ITEMS) {
    props.hudConfig.stats[item.id] = val;
  }
}

function setAllButtons(val) {
  for (const item of HUD_BUTTON_ITEMS) {
    props.hudConfig.visibleButtons[item.id] = val;
  }
}

function onResetHudDefaults() {
  applyHudPreset(props.hudConfig, 'full', { includeTheme: true });
  emit('reset-hud-defaults');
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
  moveHudButtonToIndex(props.hudConfig, draggingBtnId.value, targetIdx);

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

function containsNode(node) {
  return Boolean(drawerRef.value?.containsNode?.(node));
}

onBeforeUnmount(() => {
  detachBtnDragListeners();
  draggingBtnId.value = null;
  btnDragPointerId = null;
});

defineExpose({
  containsNode,
  setActiveTab,
});
</script>

<style scoped>
/* ---------- Segmented 4-Tab Bar ---------- */
.play-qs-tabs {
  display: grid;
  grid-template-columns: repeat(4, minmax(0, 1fr));
  gap: 4px;
  padding: 6px 10px;
  background: rgba(255, 255, 255, 0.02);
}

.play-qs-tab {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  gap: 4px;
  min-width: 0;
  padding: 6px 4px;
  border-radius: var(--play-radius-control);
  border: 1px solid transparent;
  background: transparent;
  color: var(--play-text-muted);
  font-size: 11px;
  font-weight: 600;
  white-space: nowrap;
  cursor: pointer !important;
  transition: background-color 140ms ease, color 140ms ease, border-color 140ms ease;
}

.play-qs-tab span {
  overflow: hidden;
  text-overflow: ellipsis;
}

@media (hover: hover) {
  .play-qs-tab:hover:not(.active) {
    background: var(--play-surface-control);
    color: var(--play-text);
  }
}

.play-qs-tab.active {
  background: var(--play-accent-soft);
  border-color: var(--play-accent-border);
  color: var(--play-text);
}

/* ---------- Sections & Shared Controls ---------- */
.play-drawer-section {
  padding-bottom: 10px;
  border-bottom: 1px solid var(--play-border-subtle);
}

.play-drawer-section-last {
  border-bottom: none;
  padding-bottom: 0;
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

.play-drawer-label-row {
  display: flex;
  align-items: center;
  justify-content: space-between;
  margin-bottom: 6px;
}

.play-drawer-label-row .play-drawer-label {
  margin-bottom: 0;
}

.play-drawer-inline-btn {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  width: 22px;
  height: 22px;
  padding: 0;
  border: 1px solid var(--play-border);
  border-radius: 6px;
  background: transparent;
  color: var(--play-text-muted);
  cursor: pointer;
  transition: color 0.15s ease, border-color 0.15s ease, background 0.15s ease;
}

.play-drawer-inline-btn:hover:not(:disabled) {
  color: var(--play-text);
  border-color: var(--play-border-hover, var(--play-border));
  background: var(--play-surface-hover, rgba(255, 255, 255, 0.06));
}

.play-drawer-inline-btn:disabled {
  opacity: 0.55;
  cursor: default;
}

.play-chip-sub {
  max-width: 110px;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
  opacity: 0.85;
}

@keyframes play-spin {
  from {
    transform: rotate(0deg);
  }
  to {
    transform: rotate(360deg);
  }
}

.play-spin {
  animation: play-spin 0.8s linear infinite;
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
  transition: background-color 140ms ease, border-color 140ms ease, opacity 140ms ease;
}

.play-chip-compact {
  padding: 3px 7px;
  font-size: 10px;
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
  opacity: 0.45;
  cursor: not-allowed !important;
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

/* ---------- Embedded HUD Toolbar Tab ---------- */
.play-qs-section-title {
  display: inline-flex;
  align-items: center;
  gap: 6px;
  font-size: 11px;
  font-weight: 600;
  color: var(--play-text-muted);
  text-transform: uppercase;
  letter-spacing: 0.03em;
}

.play-qs-count-badge {
  padding: 1px 6px;
  border-radius: 999px;
  background: var(--play-surface-control);
  color: var(--play-text-secondary);
  font-size: 10px;
  font-variant-numeric: tabular-nums;
}

.play-qs-head-links {
  display: inline-flex;
  align-items: center;
  gap: 10px;
}

.play-qs-link-btn {
  display: inline-flex;
  align-items: center;
  border: none;
  background: transparent;
  padding: 0;
  color: var(--play-accent-text);
  font-size: 11px;
  cursor: pointer !important;
}

@media (hover: hover) {
  .play-qs-link-btn:hover {
    color: var(--play-text);
    text-decoration: underline;
  }
}

.play-qs-accent-code {
  font-size: 10px;
  font-family: ui-monospace, SFMono-Regular, Menlo, Consolas, monospace;
  color: var(--play-text-muted);
}

.play-qs-swatches {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 8px;
}

.play-qs-swatch {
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

.play-qs-swatch.active {
  border-color: #ffffff;
  box-shadow: 0 0 0 2px var(--play-accent-glow);
  transform: scale(1.06);
}

.play-qs-swatch-custom {
  overflow: hidden;
  background: conic-gradient(from 0deg, #f43f5e, #f59e0b, #10b981, #06b6d4, #7c5cff, #f43f5e);
  color: #ffffff;
}

.play-qs-swatch-custom.active {
  background: var(--swatch-color);
  color: var(--play-accent-fg);
}

.play-qs-swatch-plus {
  font-size: 13px;
  font-weight: 700;
  line-height: 1;
  text-shadow: 0 1px 3px rgba(0, 0, 0, 0.65);
  pointer-events: none;
}

.play-qs-color-input {
  position: absolute;
  inset: 0;
  width: 100%;
  height: 100%;
  opacity: 0;
  cursor: pointer !important;
}

.play-qs-slider-block {
  margin-bottom: 8px;
}

.play-qs-mini-group {
  display: inline-flex;
  align-items: center;
  gap: 4px;
}

.play-qs-mini-chip {
  padding: 2px 6px;
  border-radius: var(--play-radius-sm);
  border: 1px solid var(--play-border);
  background: var(--play-surface-control);
  color: var(--play-text-secondary);
  font-size: 10px;
  cursor: pointer !important;
  transition: background-color 140ms ease, border-color 140ms ease;
}

.play-qs-mini-chip.active {
  background: var(--play-accent-bg);
  border-color: var(--play-accent-border);
  color: var(--play-accent-fg);
}

.play-qs-btn-list {
  display: flex;
  flex-direction: column;
  gap: 5px;
}

.play-qs-btn-item {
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

.play-qs-btn-item.enabled {
  background: var(--play-accent-subtle);
  border-color: var(--play-border-accent);
}

.play-qs-btn-item.dragging {
  background: var(--play-accent-soft);
  border-color: var(--play-border-accent-strong);
  box-shadow: 0 6px 18px rgba(0, 0, 0, 0.35);
  z-index: 2;
}

.play-qs-drag-handle {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  width: 20px;
  height: 24px;
  color: var(--play-text-muted);
  cursor: grab !important;
  touch-action: none;
  flex-shrink: 0;
}

.play-qs-drag-handle:active {
  cursor: grabbing !important;
  color: var(--play-text);
}

.play-qs-btn-toggle {
  flex: 1;
  min-width: 0;
  display: inline-flex;
  align-items: center;
  gap: 7px;
  border: none;
  background: transparent;
  color: inherit;
  padding: 0;
  text-align: left;
  cursor: pointer !important;
}

.play-qs-btn-check {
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

.play-qs-btn-check.checked {
  background: var(--play-accent);
  border-color: var(--play-accent-border);
}

.play-qs-btn-icon {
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

.play-qs-btn-name {
  flex: 1;
  min-width: 0;
  font-size: 12px;
  color: #e2e8f0;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.play-qs-btn-state {
  font-size: 10px;
  color: var(--play-text-muted);
  flex-shrink: 0;
}

.play-qs-btn-item:not(.enabled) .play-qs-btn-name,
.play-qs-btn-item:not(.enabled) .play-qs-btn-icon {
  opacity: 0.52;
}

.play-qs-btn-order {
  display: inline-flex;
  align-items: center;
  gap: 2px;
  flex-shrink: 0;
}

.play-qs-order-btn {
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

.play-qs-order-btn:disabled {
  opacity: 0.28;
  cursor: default !important;
}

.play-qs-res-form {
  display: flex;
  align-items: center;
  gap: 5px;
}

.play-qs-res-input {
  flex: 1 1 0;
  min-width: 0;
  width: 0;
  height: 30px;
  padding: 0 7px;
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

.play-qs-res-input:focus {
  border-color: var(--play-accent-border);
}

.play-qs-res-sep {
  font-size: 12px;
  color: var(--play-text-muted);
  flex-shrink: 0;
}

/* ---------- Mobile Landscape & Coarse Pointer ---------- */
@media (max-height: 500px) {
  .play-qs-tabs {
    padding: 4px 8px;
  }

  .play-qs-tab {
    padding: 4px 4px;
    font-size: 10px;
  }

  .play-drawer-section {
    padding-bottom: 7px;
  }
}

@media (pointer: coarse) {
  .play-qs-tab {
    min-height: 34px;
    font-size: 12px;
  }

  .play-chip {
    min-height: 32px;
    padding: 5px 10px;
    font-size: 12px;
  }

  .play-qs-mini-chip {
    min-height: 26px;
    padding: 3px 8px;
    font-size: 11px;
  }

  .play-qs-swatch {
    width: 28px;
    height: 28px;
  }

  .play-qs-drag-handle {
    width: 28px;
    height: 30px;
  }

  .play-qs-order-btn {
    width: 28px;
    height: 28px;
  }
}
</style>
