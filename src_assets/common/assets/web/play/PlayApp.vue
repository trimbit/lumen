<template>
  <div ref="playRootRef" class="play-root" :style="playThemeVars">
    <!-- Pre-connect configuration view -->
    <template v-if="!isStreaming">
      <slot name="navbar" />
      <div class="container py-4 play-setup-container">
        <div class="card play-setup-card mx-auto">
          <div class="card-header d-flex align-items-center justify-content-between py-3 px-4">
            <div class="d-flex align-items-center gap-2">
              <MonitorPlay :size="22" class="icon" />
              <h2 class="h5 mb-0">{{ $t('play.title') }}</h2>
            </div>
            <div class="d-flex align-items-center gap-2">
              <button
                v-if="serverConfig.capabilities.fileTransfer"
                type="button"
                class="btn btn-sm btn-outline-primary d-inline-flex align-items-center gap-1"
                @click="toggleFileDrawer"
                :title="$t('play.file_transfer')"
              >
                <FolderUp :size="15" />
                <span>{{ $t('play.file_transfer') }}</span>
                <span v-if="activeFileUploads > 0" class="badge text-bg-primary rounded-pill">{{ activeFileUploads }}</span>
              </button>
              <button
                type="button"
                class="btn btn-sm btn-outline-secondary"
                :disabled="loadingConfig"
                @click="loadConfig"
                :title="$t('play.refresh_config')"
              >
                <RefreshCw :size="15" :class="{ 'spin-icon': loadingConfig }" />
              </button>
            </div>
          </div>

          <div class="card-body">
            <div v-if="errorMsg" class="alert alert-danger d-flex align-items-center justify-content-between" role="alert">
              <span>{{ errorMsg }}</span>
              <button type="button" class="btn-close" aria-label="Close" @click="errorMsg = ''"></button>
            </div>
            <div v-if="warningMsg" class="alert alert-warning d-flex align-items-center justify-content-between" role="alert">
              <span>{{ warningMsg }}</span>
              <button type="button" class="btn-close" aria-label="Close" @click="warningMsg = ''"></button>
            </div>

            <form @submit.prevent="startStream">
              <!-- Section 1: Application & Video -->
              <div class="play-section-title">{{ $t('play.section_video') }}</div>

              <div class="row g-3 mb-3">
                <!-- Application -->
                <div class="col-md-6">
                  <label for="play-app" class="form-label">{{ $t('play.app') }}</label>
                  <select
                    id="play-app"
                    class="form-select"
                    v-model.number="form.appid"
                    :disabled="loadingConfig || connecting || apps.length === 0"
                    required
                  >
                    <option v-if="apps.length === 0" :value="0" disabled>
                      {{ loadingConfig ? $t('play.loading_apps') : $t('play.no_apps') }}
                    </option>
                    <option v-for="app in apps" :key="app.index" :value="app.index">
                      {{ app.name }}
                    </option>
                  </select>
                </div>

                <!-- Display Mode -->
                <div class="col-md-6">
                  <label for="play-display-mode" class="form-label">{{ $t('play.display_mode') }}</label>
                  <select id="play-display-mode" class="form-select" v-model="form.displayMode" :disabled="connecting">
                    <option value="windowed">{{ $t('play.display_windowed') }}</option>
                    <option value="fullscreen">{{ $t('play.display_fullscreen') }}</option>
                  </select>
                </div>
              </div>

              <div class="row g-3 mb-3">
                <!-- Resolution -->
                <div :class="serverConfig.capabilities.hidpiScale ? 'col-md-5' : 'col-md-8'">
                  <label for="play-resolution" class="form-label">{{ $t('play.resolution') }}</label>
                  <select id="play-resolution" class="form-select" v-model="form.resolution" :disabled="connecting">
                    <option value="window">
                      {{ $t('play.match_window') }} ({{ windowResolution.width }}×{{ windowResolution.height }})
                    </option>
                    <option value="1280x720">1280×720 (720p)</option>
                    <option value="1920x1080">1920×1080 (1080p)</option>
                    <option value="2560x1080">2560×1080 (21:9)</option>
                    <option value="2560x1440">2560×1440 (1440p)</option>
                    <option value="3440x1440">3440×1440 (21:9)</option>
                    <option value="3840x2160">3840×2160 (4K)</option>
                    <option value="custom">{{ $t('play.resolution_custom') }}</option>
                  </select>
                </div>

                <!-- FPS -->
                <div :class="serverConfig.capabilities.hidpiScale ? 'col-md-3' : 'col-md-4'">
                  <label for="play-fps" class="form-label">{{ $t('play.fps') }}</label>
                  <select id="play-fps" class="form-select" v-model.number="form.fps" :disabled="connecting">
                    <option :value="30">30 FPS</option>
                    <option :value="60">60 FPS</option>
                    <option :value="90">90 FPS</option>
                    <option :value="120">120 FPS</option>
                    <option :value="144">144 FPS</option>
                  </select>
                </div>

                <!-- HiDPI Scale -->
                <div v-if="serverConfig.capabilities.hidpiScale" class="col-md-4">
                  <label for="play-scale" class="form-label">{{ $t('play.scale') }}</label>
                  <select id="play-scale" class="form-select" v-model.number="form.scale" :disabled="connecting">
                    <option v-for="opt in HIDPI_SCALE_OPTIONS" :key="opt.value" :value="opt.value">
                      {{ opt.preLabel }}
                    </option>
                  </select>
                  <div v-if="form.scale > 1.0" class="form-text">
                    {{ $t('play.logical_preview') }}: {{ logicalPreview.width }}×{{ logicalPreview.height }}
                  </div>
                </div>
              </div>

              <!-- Custom Resolution Inputs -->
              <div v-if="form.resolution === 'custom'" class="row g-3 mb-3">
                <div class="col-6">
                  <label for="play-custom-w" class="form-label">{{ $t('play.custom_width') }}</label>
                  <input
                    id="play-custom-w"
                    type="number"
                    class="form-control"
                    min="640"
                    max="7680"
                    step="2"
                    v-model.number="form.customWidth"
                    :disabled="connecting"
                  />
                </div>
                <div class="col-6">
                  <label for="play-custom-h" class="form-label">{{ $t('play.custom_height') }}</label>
                  <input
                    id="play-custom-h"
                    type="number"
                    class="form-control"
                    min="360"
                    max="4320"
                    step="2"
                    v-model.number="form.customHeight"
                    :disabled="connecting"
                  />
                </div>
              </div>

              <div class="row g-3 mb-3 align-items-end">
                <!-- Bitrate -->
                <div class="col-md-8">
                  <div class="d-flex justify-content-between align-items-center mb-1">
                    <label for="play-bitrate" class="form-label mb-0">{{ $t('play.bitrate') }}</label>
                    <div class="input-group input-group-sm" style="width: 118px;">
                      <input
                        type="number"
                        class="form-control text-end"
                        min="1"
                        max="150"
                        step="1"
                        v-model.number="form.bitrateMbps"
                        :disabled="connecting"
                      />
                      <span class="input-group-text">Mbps</span>
                    </div>
                  </div>
                  <input
                    id="play-bitrate"
                    type="range"
                    class="form-range"
                    min="1"
                    max="150"
                    step="1"
                    v-model.number="form.bitrateMbps"
                    :disabled="connecting"
                  />
                  <div class="d-flex justify-content-between small text-muted">
                    <span>1 Mbps</span>
                    <span>50 Mbps</span>
                    <span>100 Mbps</span>
                    <span>150 Mbps</span>
                  </div>
                </div>

                <!-- Codec -->
                <div class="col-md-4">
                  <label for="play-codec" class="form-label">{{ $t('play.codec') }}</label>
                  <select id="play-codec" class="form-select" v-model="form.codec" :disabled="connecting">
                    <option value="auto">{{ $t('play.codec_auto') }}</option>
                    <option value="hevc" :disabled="!availableCodecs.includes('hevc')">HEVC (H.265)</option>
                    <option value="h264" :disabled="!availableCodecs.includes('h264')">H.264</option>
                  </select>
                </div>
              </div>

              <div class="row g-3 mb-4">
                <!-- Color Range -->
                <div class="col-md-4">
                  <label for="play-color-range" class="form-label">{{ $t('play.color_range') }}</label>
                  <select id="play-color-range" class="form-select" v-model="form.fullRange" :disabled="connecting">
                    <option :value="false">{{ $t('play.color_limited') }}</option>
                    <option :value="true">{{ $t('play.color_full') }}</option>
                  </select>
                </div>

                <!-- Packet Size / MTU -->
                <div class="col-md-4">
                  <label for="play-packetsize" class="form-label">{{ $t('play.packetsize') }}</label>
                  <select id="play-packetsize" class="form-select" v-model.number="form.packetsize" :disabled="connecting">
                    <option :value="0">{{ $t('play.packetsize_auto') }} ({{ serverConfig.defaultPacketsize }} B)</option>
                    <option :value="1024">1024 B (Conservative VPN)</option>
                    <option :value="1150">1150 B (WireGuard / MTU 1280)</option>
                    <option :value="1200">1200 B (Standard)</option>
                    <option :value="1392">1392 B (LAN)</option>
                  </select>
                </div>

                <!-- Jitter Buffer Mode -->
                <div class="col-md-4">
                  <label for="play-jitter-mode" class="form-label">{{ $t('play.jitter_mode') }}</label>
                  <select id="play-jitter-mode" class="form-select" v-model="form.jitterMode" :disabled="connecting">
                    <option value="ultra">{{ $t('play.jitter_ultra') }}</option>
                    <option value="balanced">{{ $t('play.jitter_balanced') }}</option>
                  </select>
                </div>
              </div>

              <div class="row g-3 mb-3">
                <!-- Video Renderer -->
                <div class="col-md-4">
                  <label for="play-renderer" class="form-label">{{ $t('play.renderer_mode') }}</label>
                  <select id="play-renderer" class="form-select" v-model="form.rendererMode" :disabled="connecting">
                    <option value="webgl">{{ $t('play.renderer_webgl') }}</option>
                    <option value="native">{{ $t('play.renderer_native') }}</option>
                  </select>
                </div>

                <!-- CAS Sharpening -->
                <div class="col-md-4">
                  <label for="play-sharpness" class="form-label">{{ $t('play.sharpness') }}</label>
                  <select
                    id="play-sharpness"
                    class="form-select"
                    v-model.number="form.sharpness"
                    :disabled="connecting || form.rendererMode !== 'webgl'"
                  >
                    <option :value="0">{{ $t('play.sharpness_off') }}</option>
                    <option :value="0.35">{{ $t('play.sharpness_light') }}</option>
                    <option :value="0.55">{{ $t('play.sharpness_medium') }}</option>
                    <option :value="0.75">{{ $t('play.sharpness_strong') }}</option>
                    <option
                      v-if="![0, 0.35, 0.55, 0.75].includes(form.sharpness)"
                      :value="form.sharpness"
                    >
                      {{ Math.round(form.sharpness * 100) }}%
                    </option>
                  </select>
                </div>

                <!-- Scaling Mode -->
                <div class="col-md-4">
                  <label for="play-scale-mode" class="form-label">{{ $t('play.scale_mode') }}</label>
                  <select id="play-scale-mode" class="form-select" v-model="form.scaleMode" :disabled="connecting">
                    <option value="fit">{{ $t('play.scale_fit') }}</option>
                    <option value="native">{{ $t('play.scale_native') }}</option>
                  </select>
                </div>
              </div>

              <div class="d-flex flex-wrap gap-4 mb-4">
                <div class="form-check form-switch">
                  <input id="play-dynamic-resize" class="form-check-input" type="checkbox" v-model="form.dynamicResize" :disabled="connecting" />
                  <label class="form-check-label" for="play-dynamic-resize">{{ $t('play.dynamic_resize') }}</label>
                </div>

                <div class="form-check form-switch">
                  <input id="play-enable-abr" class="form-check-input" type="checkbox" v-model="form.enableAbr" :disabled="connecting" />
                  <label class="form-check-label" for="play-enable-abr">{{ $t('play.enable_abr') }}</label>
                </div>

                <div v-if="serverConfig.capabilities.adaptiveResolution" class="form-check form-switch">
                  <input
                    id="play-enable-adaptive-res"
                    class="form-check-input"
                    type="checkbox"
                    v-model="form.enableAdaptiveResolution"
                    :disabled="connecting"
                  />
                  <label class="form-check-label" for="play-enable-adaptive-res">{{ $t('play.enable_adaptive_resolution') }}</label>
                </div>

                <div class="form-check form-switch" :title="serverConfig.hasTurnRelay ? '' : $t('play.force_relay_no_turn')">
                  <input
                    id="play-force-relay"
                    class="form-check-input"
                    type="checkbox"
                    v-model="form.forceRelay"
                    :disabled="connecting || !serverConfig.hasTurnRelay"
                  />
                  <label class="form-check-label" for="play-force-relay">{{ $t('play.force_relay') }}</label>
                </div>
              </div>

              <!-- Virtual Display & Screen Mode (capability-gated, e.g. Windows VDD) -->
              <div v-if="serverConfig.capabilities.virtualDisplay" class="row g-3 mb-4 align-items-center">
                <div class="col-md-6">
                  <label for="play-screen-mode" class="form-label">{{ $t('play.screen_mode') }}</label>
                  <select id="play-screen-mode" class="form-select" v-model.number="form.customScreenMode" :disabled="connecting">
                    <option :value="-1">{{ $t('play.screen_mode_follow_host') }}</option>
                    <option :value="0">{{ $t('play.screen_mode_no_change') }}</option>
                    <option :value="1">{{ $t('play.screen_mode_activate') }}</option>
                    <option :value="2">{{ $t('play.screen_mode_primary') }}</option>
                    <option :value="3">{{ $t('play.screen_mode_only') }}</option>
                    <option :value="4">{{ $t('play.screen_mode_secondary') }}</option>
                  </select>
                </div>

                <div class="col-md-6 pt-md-4">
                  <div class="form-check form-switch">
                    <input
                      id="play-use-vdd"
                      class="form-check-input"
                      type="checkbox"
                      v-model="form.useVdd"
                      :disabled="connecting"
                    />
                    <label class="form-check-label" for="play-use-vdd">{{ $t('play.use_vdd') }}</label>
                  </div>
                  <div class="form-text">{{ $t('play.use_vdd_hint') }}</div>
                </div>
              </div>

              <!-- Section 2: Audio Settings -->
              <div class="play-section-title">{{ $t('play.section_audio') }}</div>
              <div class="row g-3 mb-3">
                <div class="col-md-6">
                  <label for="play-audio-bitrate" class="form-label">{{ $t('play.audio_bitrate') }}</label>
                  <select
                    id="play-audio-bitrate"
                    class="form-select"
                    v-model.number="form.audioBitrateKbps"
                    :disabled="connecting"
                  >
                    <option :value="32">32 kbps ({{ $t('play.audio_bitrate_voice') }})</option>
                    <option :value="48">48 kbps ({{ $t('play.audio_bitrate_saver') }})</option>
                    <option :value="64">64 kbps ({{ $t('play.audio_bitrate_balanced') }})</option>
                    <option :value="96">96 kbps ({{ $t('play.audio_bitrate_high') }})</option>
                    <option :value="128">128 kbps ({{ $t('play.audio_bitrate_ultra') }})</option>
                    <option :value="192">192 kbps ({{ $t('play.audio_bitrate_max') }})</option>
                  </select>
                </div>

                <div class="col-md-6">
                  <label for="play-audio-ptime" class="form-label">{{ $t('play.audio_packet_duration') }}</label>
                  <select
                    id="play-audio-ptime"
                    class="form-select"
                    v-model.number="form.audioPacketDurationMs"
                    :disabled="connecting"
                  >
                    <option :value="10">10 ms ({{ $t('play.audio_ptime_low_latency') }})</option>
                    <option :value="20">20 ms ({{ $t('play.audio_ptime_balanced') }})</option>
                    <option :value="40">40 ms ({{ $t('play.audio_ptime_low_overhead') }})</option>
                  </select>
                </div>
              </div>

              <div class="d-flex flex-wrap gap-4 mb-4">
                <div class="form-check form-switch">
                  <input id="play-audio-vbr" class="form-check-input" type="checkbox" v-model="form.audioVbr" :disabled="connecting" />
                  <label class="form-check-label" for="play-audio-vbr">{{ $t('play.audio_vbr') }}</label>
                </div>

                <div class="form-check form-switch">
                  <input
                    id="play-audio-silence"
                    class="form-check-input"
                    type="checkbox"
                    v-model="form.audioSilenceSuppression"
                    :disabled="connecting"
                  />
                  <label class="form-check-label" for="play-audio-silence">{{ $t('play.audio_silence_suppression') }}</label>
                </div>

                <div class="form-check form-switch">
                  <input id="play-host-audio" class="form-check-input" type="checkbox" v-model="form.hostAudio" :disabled="connecting" />
                  <label class="form-check-label" for="play-host-audio">{{ $t('play.host_audio') }}</label>
                </div>

                <div class="form-check form-switch">
                  <input id="play-mute-audio" class="form-check-input" type="checkbox" v-model="form.muteAudio" :disabled="connecting" />
                  <label class="form-check-label" for="play-mute-audio">{{ $t('play.mute_audio') }}</label>
                </div>

                <div class="form-check form-switch">
                  <input
                    id="play-mic"
                    class="form-check-input"
                    type="checkbox"
                    v-model="form.enableMic"
                    :disabled="connecting || !serverConfig.micEnabled"
                  />
                  <label class="form-check-label" for="play-mic">{{ $t('play.enable_mic') }}</label>
                </div>
              </div>

              <!-- Section 3: Input Settings -->
              <div class="play-section-title">{{ $t('play.section_input') }}</div>
              <div class="row g-3 mb-3">
                <div :class="serverConfig.capabilities.localCursor ? 'col-md-3' : 'col-md-4'">
                  <label for="play-mouse-mode" class="form-label">{{ $t('play.mouse_mode') }}</label>
                  <select id="play-mouse-mode" class="form-select" v-model="form.mouseMode" :disabled="connecting">
                    <option value="desktop">{{ $t('play.mouse_desktop') }}</option>
                    <option value="gaming">{{ $t('play.mouse_gaming') }}</option>
                  </select>
                </div>

                <div v-if="serverConfig.capabilities.localCursor" class="col-md-3">
                  <label for="play-cursor-mode" class="form-label">{{ $t('play.cursor_mode') }}</label>
                  <select
                    id="play-cursor-mode"
                    class="form-select"
                    v-model="form.cursorMode"
                    :disabled="connecting || form.mouseMode === 'gaming'"
                    :title="localCursorSupported ? '' : $t('play.cursor_local_touch_hint')"
                  >
                    <option value="remote">{{ $t('play.cursor_remote') }}</option>
                    <option value="local">{{ localCursorSupported ? $t('play.cursor_local') : $t('play.cursor_local_touch') }}</option>
                  </select>
                </div>

                <div :class="serverConfig.capabilities.localCursor ? 'col-md-3' : 'col-md-4'">
                  <label for="play-shortcuts" class="form-label">{{ $t('play.capture_shortcuts') }}</label>
                  <select id="play-shortcuts" class="form-select" v-model="form.captureShortcuts" :disabled="connecting">
                    <option value="fullscreen">{{ $t('play.shortcuts_fullscreen') }}</option>
                    <option value="always">{{ $t('play.shortcuts_always') }}</option>
                    <option value="never">{{ $t('play.shortcuts_never') }}</option>
                  </select>
                </div>

                <div :class="serverConfig.capabilities.localCursor ? 'col-md-3' : 'col-md-4'">
                  <label for="play-touch-mode" class="form-label">{{ $t('play.touch_mode') }}</label>
                  <select id="play-touch-mode" class="form-select" v-model="form.touchMode" :disabled="connecting">
                    <option value="ios">{{ $t('play.touch_ios') }}</option>
                    <option value="direct">{{ $t('play.touch_direct') }}</option>
                    <option value="trackpad">{{ $t('play.touch_trackpad') }}</option>
                  </select>
                </div>
              </div>

              <div class="d-flex flex-wrap gap-4 mb-4">
                <div v-if="!serverConfig.capabilities.localCursor" class="form-check form-switch">
                  <input id="play-hide-local-cursor" class="form-check-input" type="checkbox" v-model="form.hideLocalCursor" :disabled="connecting" />
                  <label class="form-check-label" for="play-hide-local-cursor">{{ $t('play.hide_local_cursor') }}</label>
                </div>

                <div class="form-check form-switch">
                  <input id="play-swap-ctrl-meta" class="form-check-input" type="checkbox" v-model="form.swapCtrlMeta" :disabled="connecting" />
                  <label class="form-check-label" for="play-swap-ctrl-meta">{{ $t('play.swap_ctrl_meta') }}</label>
                </div>

                <div class="form-check form-switch">
                  <input id="play-swap-mouse-buttons" class="form-check-input" type="checkbox" v-model="form.swapMouseButtons" :disabled="connecting" />
                  <label class="form-check-label" for="play-swap-mouse-buttons">{{ $t('play.swap_mouse_buttons') }}</label>
                </div>

                <div class="form-check form-switch">
                  <input id="play-reverse-scroll" class="form-check-input" type="checkbox" v-model="form.reverseScroll" :disabled="connecting" />
                  <label class="form-check-label" for="play-reverse-scroll">{{ $t('play.reverse_scroll') }}</label>
                </div>

                <div class="form-check form-switch">
                  <input id="play-enable-gamepad" class="form-check-input" type="checkbox" v-model="form.enableGamepad" :disabled="connecting" />
                  <label class="form-check-label" for="play-enable-gamepad">{{ $t('play.enable_gamepad') }}</label>
                </div>

                <div class="form-check form-switch">
                  <input
                    id="play-swap-gamepad"
                    class="form-check-input"
                    type="checkbox"
                    v-model="form.swapGamepadButtons"
                    :disabled="connecting || !form.enableGamepad"
                  />
                  <label class="form-check-label" for="play-swap-gamepad">{{ $t('play.swap_gamepad_buttons') }}</label>
                </div>
              </div>

              <!-- Section 4: Host & Overlay -->
              <div class="play-section-title">{{ $t('play.section_host') }}</div>
              <div class="row g-3 mb-4 align-items-center">
                <div class="col-md-6">
                  <label for="play-hud-mode" class="form-label">{{ $t('play.hud_mode') }}</label>
                  <div class="d-flex gap-2">
                    <select id="play-hud-mode" class="form-select" v-model="form.hudMode" :disabled="connecting">
                      <option value="expanded">{{ $t('play.hud_expanded') }}</option>
                      <option value="collapsed">{{ $t('play.hud_collapsed') }}</option>
                      <option value="icon">{{ $t('play.hud_icon') }}</option>
                    </select>
                    <button
                      type="button"
                      class="btn btn-outline-secondary text-nowrap d-inline-flex align-items-center gap-1"
                      :disabled="connecting"
                      @click="toggleHudCustomizer"
                      :title="$t('play.hud_customize_title')"
                    >
                      <SlidersHorizontal :size="14" />
                      <span>{{ $t('play.hud_customize_short') }}</span>
                    </button>
                  </div>
                </div>
                <div class="col-md-6 pt-md-4 d-flex flex-wrap gap-3">
                  <div class="form-check form-switch">
                    <input
                      id="play-clipboard"
                      class="form-check-input"
                      type="checkbox"
                      v-model="form.enableClipboard"
                      :disabled="connecting || !serverConfig.clipboardEnabled"
                    />
                    <label class="form-check-label" for="play-clipboard">{{ $t('play.enable_clipboard') }}</label>
                  </div>

                  <div class="form-check form-switch">
                    <input id="play-mute-focus" class="form-check-input" type="checkbox" v-model="form.muteOnFocusLoss" :disabled="connecting" />
                    <label class="form-check-label" for="play-mute-focus">{{ $t('play.mute_on_focus_loss') }}</label>
                  </div>

                  <div class="form-check form-switch">
                    <input id="play-keep-awake" class="form-check-input" type="checkbox" v-model="form.keepAwake" :disabled="connecting" />
                    <label class="form-check-label" for="play-keep-awake">{{ $t('play.keep_awake') }}</label>
                  </div>

                  <div class="form-check form-switch">
                    <input id="play-auto-reconnect" class="form-check-input" type="checkbox" v-model="form.autoReconnect" :disabled="connecting" />
                    <label class="form-check-label" for="play-auto-reconnect">{{ $t('play.auto_reconnect') }}</label>
                  </div>
                </div>
              </div>

              <div class="d-flex gap-2">
                <button
                  type="submit"
                  class="btn btn-primary btn-lg flex-grow-1 d-flex align-items-center justify-content-center gap-2"
                  :disabled="connecting || loadingConfig || apps.length === 0"
                >
                  <span v-if="connecting" class="spinner-border spinner-border-sm" role="status" aria-hidden="true"></span>
                  <Play v-else :size="18" />
                  <span>{{ connecting ? $t('play.connecting') : $t('play.connect') }}</span>
                </button>
                <button
                  type="button"
                  class="btn btn-outline-secondary btn-lg"
                  :disabled="connecting"
                  @click="resetDefaults"
                  :title="$t('play.reset_defaults')"
                >
                  {{ $t('play.reset_defaults') }}
                </button>
              </div>
            </form>
          </div>
        </div>
      </div>
    </template>

    <!-- Full-viewport streaming stage -->
    <div
      v-show="isStreaming"
      ref="stageRef"
      class="play-stage"
      :class="{
        'play-hide-cursor': serverConfig.capabilities.localCursor
          ? effectiveCursorMode === 'remote'
          : form.hideLocalCursor || isPointerLocked,
        'play-local-cursor': serverConfig.capabilities.localCursor && effectiveCursorMode === 'local',
      }"
      :style="stageCursorStyle"
      tabindex="0"
      @dragenter.prevent="onStageDragEnter"
      @dragover.prevent="onStageDragOver"
      @dragleave.prevent="onStageDragLeave"
      @drop.prevent="onStageDrop"
    >
      <div
        class="play-viewport"
        :class="{ 'play-viewport-smooth': !isPinchingViewport }"
        :style="viewportStyle"
      >
        <video
          ref="videoRef"
          class="play-video"
          :style="videoStyle"
          autoplay
          playsinline
          webkit-playsinline
        ></video>
        <canvas
          v-show="webglActive"
          ref="canvasRef"
          class="play-canvas"
        ></canvas>
      </div>

      <!-- Subtle fingertip feedback ripples for iOS native touch mode -->
      <div class="play-touch-ripples" aria-hidden="true">
        <span
          v-for="r in touchRipples"
          :key="r.id"
          class="play-touch-ripple"
          :class="`play-touch-ripple-${r.kind}`"
          :style="{ left: `${r.x}px`, top: `${r.y}px` }"
        ></span>
      </div>

      <!-- Collapsible & freely movable top HUD pill (expanded / compact / icon-only) -->
      <div
        ref="hudRef"
        class="play-hud-wrapper"
        :class="{
          'play-hud-wrapper-custom': hudPos.custom,
          'play-hud-wrapper-bottom': hudFlipUp,
          'play-hud-wrapper-dragging': hudDragging,
          'play-hud-hover-opaque': hudConfig.hoverOpaque,
          'play-hud-no-blur': !hudConfig.backdropBlur,
        }"
        :style="hudWrapperStyle"
        @mousedown.prevent
        @contextmenu.prevent="openHudCustomizer"
      >
        <button
          v-if="hudState === 'icon'"
          key="hud-icon"
          type="button"
          class="play-hud-icon-btn"
          :class="{ 'play-hud-dragging': hudDragging }"
          :title="$t('play.expand_hud_icon_hint')"
          @pointerdown.stop="onHudPointerDown($event, true)"
        >
          <MonitorPlay :size="16" />
          <span v-if="hudConfig.showStatusDot" class="play-hud-icon-dot" :class="connectionDotClass"></span>
        </button>

        <div
          v-else-if="hudState === 'compact'"
          key="hud-collapsed"
          class="play-hud-pill play-hud-pill-compact"
          :class="{ 'play-hud-dragging': hudDragging }"
          @pointerdown.stop="onHudPointerDown($event, false)"
        >
          <span
            v-if="hudConfig.showGrip"
            class="play-hud-grip"
            :title="$t('play.drag_hud_hint')"
            @dblclick.stop="resetHudPosition"
          >
            <GripVertical :size="13" />
          </span>
          <span v-if="hudConfig.showStatusDot" class="play-status-dot" :class="connectionDotClass"></span>
          <span v-if="hudConfig.stats.codec && negotiated?.codec" class="play-hud-codec">{{ negotiated.codec.toUpperCase() }}</span>
          <span v-if="hudConfig.stats.resolution && hudResolutionLabel" class="play-hud-stat-mini">{{ hudResolutionLabel }}</span>
          <span v-if="hudConfig.stats.fps" class="play-hud-stat-mini">{{ Math.round(stats.fps) }} fps</span>
          <span v-if="hudConfig.stats.bitrate" class="play-hud-stat-mini">
            {{ stats.bitrateMbps.toFixed(1) }}<span v-if="hudConfig.showBitrateTarget" class="play-hud-target" :class="{ 'play-hud-target-pulse': abrPulse }">/{{ liveBitrateMbps }}</span> Mbps
          </span>
          <span v-if="hudConfig.stats.rtt" class="play-hud-stat-mini">{{ stats.rttMs.toFixed(0) }} ms</span>
          <span v-if="hudConfig.stats.decode" class="play-hud-stat-mini">dec {{ stats.decodeMs.toFixed(1) }} ms</span>
          <span v-if="hudConfig.stats.loss" class="play-hud-stat-mini">loss {{ stats.lossPct.toFixed(1) }}%</span>
          <button
            v-if="viewport.scale > 1.02"
            type="button"
            class="play-hud-btn play-hud-btn-text active"
            @click="resetViewportZoom"
            :title="$t('play.reset_zoom')"
          >
            {{ viewport.scale.toFixed(1) }}×↺
          </button>
          <button
            v-if="hudConfig.visibleButtons.softKeyboard"
            type="button"
            class="play-hud-btn"
            :class="{ active: softKeyboardOpen }"
            @click="toggleSoftKeyboard()"
            :title="$t('play.custom_act_soft_keyboard')"
          >
            <Keyboard :size="14" />
          </button>
          <button
            type="button"
            class="play-hud-btn"
            @click="setHudState('icon')"
            :title="$t('play.minimize_hud_icon')"
          >
            <ChevronsUp :size="15" />
          </button>
          <button
            type="button"
            class="play-hud-btn"
            @click="setHudState('expanded')"
            :title="$t('play.expand_hud')"
          >
            <ChevronDown :size="15" />
          </button>
        </div>

        <div
          v-else
          key="hud-expanded"
          class="play-hud-pill"
          :class="{ 'play-hud-dragging': hudDragging }"
          @pointerdown.stop="onHudPointerDown($event, false)"
        >
          <span
            v-if="hudConfig.showGrip"
            class="play-hud-grip"
            :title="$t('play.drag_hud_hint')"
            @dblclick.stop="resetHudPosition"
          >
            <GripVertical :size="13" />
          </span>
          <span v-if="hudConfig.showStatusDot" class="play-status-dot" :class="connectionDotClass" :title="connectionState"></span>

          <div v-if="hudHasVisibleStats" class="play-hud-stats" :title="negotiatedSummary">
            <span v-if="hudConfig.stats.codec && negotiated?.codec" class="play-hud-codec">{{ negotiated.codec.toUpperCase() }}</span>
            <span v-if="hudConfig.stats.resolution && hudResolutionLabel"><strong>{{ hudResolutionLabel }}</strong></span>
            <span v-if="hudConfig.stats.fps"><strong>{{ Math.round(stats.fps) }}</strong> fps</span>
            <span v-if="hudConfig.stats.bitrate">
              <strong>{{ stats.bitrateMbps.toFixed(1) }}</strong><span v-if="hudConfig.showBitrateTarget" class="play-hud-target" :class="{ 'play-hud-target-pulse': abrPulse }">/{{ liveBitrateMbps }}</span> Mbps
            </span>
            <span v-if="hudConfig.stats.rtt"><strong>{{ stats.rttMs.toFixed(1) }}</strong> ms</span>
            <span v-if="hudConfig.stats.decode">dec <strong>{{ stats.decodeMs.toFixed(1) }}</strong> ms</span>
            <span v-if="hudConfig.stats.loss">loss <strong>{{ stats.lossPct.toFixed(1) }}</strong>%</span>
          </div>

          <span v-if="hudHasVisibleStats" class="play-hud-sep"></span>

          <template v-for="btnId in visibleHudButtons" :key="btnId">
            <button
              v-if="btnId === 'fullscreen'"
              type="button"
              class="play-hud-btn"
              :class="{ active: isFullscreen }"
              @click="toggleFullscreen"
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
              @click="togglePointerLock"
              :title="$t('play.pointer_lock')"
            >
              <MousePointer2 :size="15" />
            </button>

            <button
              v-else-if="btnId === 'clipboard' && form.enableClipboard"
              type="button"
              class="play-hud-btn"
              @click="syncClipboardToHost(true)"
              :title="$t('play.sync_clipboard')"
            >
              <ClipboardCopy :size="15" />
            </button>

            <button
              v-else-if="btnId === 'fileTransfer' && serverConfig.capabilities.fileTransfer"
              type="button"
              class="play-hud-btn play-hud-file-btn"
              :class="{ active: fileDrawerOpen || activeFileUploads > 0 }"
              @click="toggleFileDrawer"
              :title="$t('play.file_transfer')"
            >
              <FolderUp :size="15" />
              <span v-if="activeFileUploads > 0" class="play-hud-badge">{{ activeFileUploads }}</span>
            </button>

            <button
              v-else-if="btnId === 'scaleMode'"
              type="button"
              class="play-hud-btn play-hud-btn-text"
              :class="{ active: form.scaleMode === 'native' || isExactOneToOne }"
              @click="toggleScaleMode"
              :title="$t('play.toggle_scale_mode')"
            >
              1:1
            </button>

            <button
              v-else-if="btnId === 'renderer'"
              type="button"
              class="play-hud-btn"
              :class="{ active: webglActive }"
              @click="toggleRenderer"
              :title="$t('play.toggle_renderer')"
            >
              <Sparkles :size="15" />
            </button>

            <button
              v-else-if="btnId === 'muteAudio'"
              type="button"
              class="play-hud-btn"
              :class="{ active: form.muteAudio }"
              @click="toggleAudioMute"
              :title="$t('play.mute_audio')"
            >
              <VolumeX v-if="form.muteAudio" :size="15" />
              <Volume2 v-else :size="15" />
            </button>

            <button
              v-else-if="btnId === 'touchMode'"
              type="button"
              class="play-hud-btn play-hud-btn-text"
              :class="{ active: form.touchMode === 'ios' || form.touchMode === 'trackpad' }"
              @click="toggleTouchMode"
              :title="$t('play.touch_mode') + ': ' + form.touchMode"
            >
              {{ form.touchMode === 'ios' ? '📱' : (form.touchMode === 'trackpad' ? '🖱' : '👆') }}
            </button>

            <button
              v-else-if="btnId === 'softKeyboard'"
              type="button"
              class="play-hud-btn"
              :class="{ active: softKeyboardOpen }"
              @click="toggleSoftKeyboard()"
              :title="$t('play.custom_act_soft_keyboard')"
            >
              <Keyboard :size="15" />
            </button>

            <button
              v-else-if="btnId === 'vkeys'"
              type="button"
              class="play-hud-btn play-hud-btn-text"
              :class="{ active: hudKeysOpen }"
              @click="hudKeysOpen = !hudKeysOpen"
              :title="$t('play.mobile_toolbar')"
            >
              ⌘
            </button>

            <button
              v-else-if="btnId === 'customButtons'"
              type="button"
              class="play-hud-btn"
              :class="{ active: customButtonsState.enabled }"
              @click="toggleCustomButtons"
              :title="$t('play.custom_buttons_toggle')"
            >
              <LayoutGrid :size="15" />
            </button>

            <button
              v-else-if="btnId === 'customButtonsEdit' && (customButtonsState.enabled || customButtonsEditing)"
              type="button"
              class="play-hud-btn"
              :class="{ active: customButtonsEditing }"
              @click="toggleCustomButtonsEdit"
              :title="$t('play.custom_buttons_edit')"
            >
              <Pencil :size="14" />
            </button>

            <button
              v-else-if="btnId === 'perfOverlay'"
              type="button"
              class="play-hud-btn"
              :class="{ active: showPerfOverlay }"
              @click="showPerfOverlay = !showPerfOverlay"
              :title="$t('play.perf_overlay')"
            >
              <Activity :size="15" />
            </button>

            <button
              v-else-if="btnId === 'idr'"
              type="button"
              class="play-hud-btn"
              @click="requestIdr"
              :title="$t('play.request_idr')"
            >
              <RefreshCw :size="14" />
            </button>

            <button
              v-else-if="btnId === 'disconnect'"
              type="button"
              class="play-hud-btn play-hud-btn-danger"
              @click="disconnectStream"
              :title="$t('play.disconnect')"
            >
              <PhoneOff :size="15" />
            </button>
          </template>

          <button
            v-if="viewport.scale > 1.02"
            type="button"
            class="play-hud-btn play-hud-btn-text active"
            @click="resetViewportZoom"
            :title="$t('play.reset_zoom')"
          >
            {{ viewport.scale.toFixed(1) }}×↺
          </button>

          <button
            type="button"
            class="play-hud-btn"
            :class="{ active: drawerOpen || hudCustomizerOpen }"
            @click="toggleDrawer"
            :title="$t('play.quick_settings')"
          >
            <SlidersHorizontal :size="15" />
          </button>

          <button
            type="button"
            class="play-hud-btn"
            @click="setHudState('compact')"
            :title="$t('play.collapse_hud')"
          >
            <ChevronUp :size="15" />
          </button>
        </div>

        <div v-if="hudState === 'expanded' && hudKeysOpen" class="play-hud-vkeys-bar">
          <button
            type="button"
            class="play-mbtn"
            @pointerdown.prevent="holdMouse(1, true)"
            @pointerup.prevent="holdMouse(1, false)"
            @pointercancel.prevent="holdMouse(1, false)"
          >
            L
          </button>
          <button
            type="button"
            class="play-mbtn"
            @pointerdown.prevent="holdMouse(3, true)"
            @pointerup.prevent="holdMouse(3, false)"
            @pointercancel.prevent="holdMouse(3, false)"
          >
            R
          </button>
          <span class="play-mbar-sep"></span>
          <button type="button" class="play-mbtn" :class="{ active: stickyMods.cmd }" @click="toggleStickyMod('cmd', 0x5b)">⌘</button>
          <button type="button" class="play-mbtn" :class="{ active: stickyMods.ctrl }" @click="toggleStickyMod('ctrl', 0xa2)">⌃</button>
          <button type="button" class="play-mbtn" :class="{ active: stickyMods.alt }" @click="toggleStickyMod('alt', 0xa4)">⌥</button>
          <button type="button" class="play-mbtn" :class="{ active: stickyMods.shift }" @click="toggleStickyMod('shift', 0xa0)">⇧</button>
          <span class="play-mbar-sep"></span>
          <button type="button" class="play-mbtn" @click="tapKey(0x1b)">Esc</button>
          <button type="button" class="play-mbtn" @click="tapKey(0x09)">Tab</button>
          <button type="button" class="play-mbtn" @click="tapKey(0x08)">⌫</button>
          <button type="button" class="play-mbtn" @click="tapKey(0x0d)">↵</button>
        </div>

        <div v-if="connectionState === 'disconnected' && !connectionLost" class="play-hud-warn">
          {{ $t('play.reconnecting_banner') }}
        </div>
        <div v-if="hudToast" class="play-hud-toast">{{ hudToast }}</div>
      </div>

      <!-- Detailed Moonlight-style Performance Overlay (Ctrl+Alt+Shift+S) -->
      <div v-if="showPerfOverlay" class="play-perf-overlay">
        <div><strong>{{ (negotiated?.codec || '').toUpperCase() }}</strong> {{ stats.videoWidth || negotiated?.width }}×{{ stats.videoHeight || negotiated?.height }} @ {{ Math.round(stats.fps) }} fps</div>
        <div>Render: {{ stats.renderWidth }}×{{ stats.renderHeight }} ({{ windowSize.dpr }}× DPR, {{ webglActive ? 'WebGL2' : 'Native' }})</div>
        <div>Bitrate: {{ stats.bitrateMbps.toFixed(1) }} / {{ liveBitrateMbps }} Mbps {{ form.enableAbr ? (negotiated?.remb ? '(ABR+REMB)' : '(ABR)') : '' }}</div>
        <div>Latency: RTT {{ stats.rttMs.toFixed(1) }} ms | Dec {{ stats.decodeMs.toFixed(1) }} ms | JB {{ stats.jitterBufferMs.toFixed(1) }} ms</div>
        <div>Health: Loss {{ stats.lossPct.toFixed(1) }}% | Drop {{ stats.framesDropped }} | NACK {{ stats.nackCount }} | PLI {{ stats.pliCount }} | Frz {{ stats.freezeCount }}</div>
        <div v-if="stats.iceRoute">Route: {{ stats.iceRoute.toUpperCase() }} ({{ stats.localCandidateType || '?' }} ↔ {{ stats.remoteCandidateType || '?' }}<span v-if="stats.iceProtocol">, {{ stats.iceProtocol }}</span>)</div>
      </div>

      <!-- Moonlight V+ Style In-Stream Quick Settings Drawer -->
      <PlayDrawer
        ref="drawerRef"
        :open="drawerOpen"
        :streaming="isStreaming"
        size="sm"
        :title="$t('play.quick_settings')"
        @close="closeDrawer"
      >
        <template #icon>
          <SlidersHorizontal :size="15" />
        </template>

        <!-- Audio & Mic -->
        <div class="play-drawer-section">
            <div class="play-drawer-row">
              <span>{{ $t('play.volume') }}: <strong>{{ form.volume }}%</strong></span>
              <div class="d-flex gap-1">
                <button type="button" class="play-chip" :class="{ active: form.muteAudio }" @click="toggleAudioMute">
                  <VolumeX v-if="form.muteAudio" :size="13" />
                  <Volume2 v-else :size="13" />
                </button>
                <button
                  v-if="hasActiveMic"
                  type="button"
                  class="play-chip"
                  :class="{ active: micMuted }"
                  @click="toggleMicMute"
                  :title="$t('play.mute_mic')"
                >
                  <MicOff v-if="micMuted" :size="13" />
                  <Mic v-else :size="13" />
                </button>
              </div>
            </div>
            <input type="range" class="form-range" min="0" max="100" step="2" v-model.number="form.volume" @input="onVolumeChange" />
          </div>

          <!-- Video & Bitrate -->
          <div class="play-drawer-section">
            <div class="play-drawer-row">
              <span>{{ $t('play.bitrate') }}: <strong>{{ liveBitrateMbps }} Mbps</strong></span>
              <label class="play-toggle-inline">
                <input type="checkbox" :checked="form.enableAbr" @change="toggleLiveAbr($event.target.checked)" />
                <span>ABR</span>
              </label>
            </div>
            <input
              type="range"
              class="form-range"
              min="1"
              max="150"
              step="1"
              v-model.number="liveBitrateMbps"
              @change="commitLiveBitrate"
            />
            <div class="play-drawer-chips">
              <button
                v-if="serverConfig.capabilities.adaptiveResolution"
                type="button"
                class="play-chip"
                :class="{ active: form.enableAdaptiveResolution }"
                @click="toggleLiveAdaptiveResolution(!form.enableAdaptiveResolution)"
              >
                {{ $t('play.adaptive_resolution_chip') }}
              </button>
              <button type="button" class="play-chip" :class="{ active: form.dynamicResize }" @click="form.dynamicResize = !form.dynamicResize">
                {{ $t('play.dynamic_resize') }}
              </button>
              <button type="button" class="play-chip" @click="fitWindowNow">
                {{ $t('play.fit_window_now') }}
              </button>
              <button type="button" class="play-chip" :class="{ active: form.scaleMode === 'native' }" @click="toggleScaleMode">
                1:1
              </button>
              <button type="button" class="play-chip" :class="{ active: webglActive }" @click="toggleRenderer">
                WebGL2
              </button>
              <button type="button" class="play-chip" :class="{ active: showPerfOverlay }" @click="showPerfOverlay = !showPerfOverlay">
                {{ $t('play.perf_overlay') }}
              </button>
            </div>
            <div v-if="webglActive" class="play-drawer-row mt-2">
              <span>{{ $t('play.sharpness') }}: <strong>{{ Math.round(form.sharpness * 100) }}%</strong></span>
              <input type="range" class="form-range w-50" min="0" max="0.75" step="0.05" v-model.number="form.sharpness" @input="onSharpnessChange" />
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
                  @click="selectLiveScale(opt.value)"
                >
                  {{ opt.label }}
                </button>
              </div>
            </div>
          </div>

          <!-- Host Display & Cursor -->
          <div class="play-drawer-section">
            <div v-if="serverConfig.displays.length > 0" class="mb-2">
              <div class="play-drawer-label">{{ $t('play.host_display') }}</div>
              <div class="play-drawer-chips">
                <button
                  v-for="d in serverConfig.displays"
                  :key="d.index"
                  type="button"
                  class="play-chip"
                  :class="{ active: activeDisplayIndex === d.index }"
                  @click="switchHostDisplay(d.index)"
                >
                  <Monitor :size="12" class="me-1" />#{{ d.index + 1 }}
                </button>
              </div>
            </div>
            <div class="play-drawer-chips">
              <template v-if="serverConfig.capabilities.localCursor">
                <button
                  type="button"
                  class="play-chip"
                  :class="{ active: effectiveCursorMode === 'remote' }"
                  @click="selectCursorMode('remote')"
                >
                  <MousePointer2 :size="12" class="me-1" />{{ $t('play.cursor_remote') }}
                </button>
                <button
                  type="button"
                  class="play-chip"
                  :class="{ active: effectiveCursorMode === 'local' }"
                  :title="localCursorSupported ? '' : $t('play.cursor_local_touch_hint')"
                  @click="selectCursorMode('local')"
                >
                  <MousePointer2 :size="12" class="me-1" />{{ $t('play.cursor_local_short') }}
                </button>
              </template>
              <template v-else>
                <button type="button" class="play-chip" :class="{ active: hostCursorEnabled }" @click="toggleHostCursor">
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

          <!-- Input & Touch -->
          <div class="play-drawer-section">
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
            <div class="play-drawer-chips mt-2">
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
              <button v-if="viewport.scale > 1.02" type="button" class="play-chip active" @click="resetViewportZoom">
                {{ $t('play.reset_zoom') }} ({{ viewport.scale.toFixed(1) }}×)
              </button>
              <button type="button" class="play-chip" :class="{ active: form.muteOnFocusLoss }" @click="form.muteOnFocusLoss = !form.muteOnFocusLoss">
                {{ $t('play.mute_on_focus_loss') }}
              </button>
            </div>
          </div>

          <!-- Custom On-Screen Buttons -->
          <div class="play-drawer-section">
            <div class="play-drawer-row">
              <span>{{ $t('play.custom_buttons') }}</span>
              <div class="d-flex gap-1">
                <button
                  type="button"
                  class="play-chip"
                  :class="{ active: customButtonsState.enabled }"
                  @click="toggleCustomButtons"
                >
                  {{ customButtonsState.enabled ? $t('play.custom_enabled') : $t('play.custom_disabled') }}
                </button>
                <button
                  type="button"
                  class="play-chip"
                  :class="{ active: customButtonsEditing }"
                  @click="openCustomButtonsEditFromDrawer"
                >
                  {{ $t('play.custom_edit_layout') }}
                </button>
              </div>
            </div>
            <div class="play-drawer-chips mt-1">
              <button
                v-for="p in customButtonsState.profiles"
                :key="p.id"
                type="button"
                class="play-chip"
                :class="{ active: customButtonsState.activeProfileId === p.id }"
                @click="selectCustomProfile(p.id)"
              >
                {{ p.name }}
              </button>
            </div>
            <div class="play-drawer-chips mt-2">
              <button type="button" class="play-chip" @click="openCustomProfileManagerFromDrawer">
                {{ $t('play.custom_manage_profiles') }}
              </button>
              <button type="button" class="play-chip" @click="openCustomTransferFromDrawer('import')">
                {{ $t('play.custom_import_export_short') }}
              </button>
            </div>
            <div v-if="customButtonsState.enabled" class="play-drawer-row mt-2">
              <span>{{ $t('play.custom_global_opacity') }}: <strong>{{ Math.round(customButtonsState.globalOpacity * 100) }}%</strong></span>
              <input
                type="range"
                class="form-range w-50"
                min="0.25"
                max="1"
                step="0.05"
                v-model.number="customButtonsState.globalOpacity"
              />
            </div>
          </div>

          <!-- HUD Toolbar Customization -->
          <div class="play-drawer-section">
            <div class="play-drawer-row">
              <span>{{ $t('play.hud_toolbar') }}</span>
              <div class="d-flex gap-1">
                <button
                  v-if="hudPos.custom"
                  type="button"
                  class="play-chip"
                  @click="resetHudPosition"
                >
                  {{ $t('play.hud_reset_position') }}
                </button>
                <button
                  type="button"
                  class="play-chip active"
                  @click="openHudCustomizer"
                >
                  {{ $t('play.hud_customize_btn') }}
                </button>
              </div>
            </div>
            <div class="play-drawer-chips mb-2">
              <button
                type="button"
                class="play-chip"
                :class="{ active: hudState === 'expanded' }"
                @click="setHudState('expanded')"
              >
                {{ $t('play.hud_state_expanded') }}
              </button>
              <button
                type="button"
                class="play-chip"
                :class="{ active: hudState === 'compact' }"
                @click="setHudState('compact')"
              >
                {{ $t('play.hud_state_compact') }}
              </button>
              <button
                type="button"
                class="play-chip"
                :class="{ active: hudState === 'icon' }"
                @click="setHudState('icon')"
              >
                {{ $t('play.hud_icon') }}
              </button>
            </div>
            <div class="play-drawer-row">
              <span>{{ $t('play.hud_size') }}: <strong>{{ Math.round(hudConfig.scale * 100) }}%</strong></span>
              <input
                type="range"
                class="form-range w-50"
                :min="HUD_SCALE_MIN"
                :max="HUD_SCALE_MAX"
                :step="HUD_SCALE_STEP"
                v-model.number="hudConfig.scale"
              />
            </div>
            <div class="play-drawer-row">
              <span>{{ $t('play.hud_opacity') }}: <strong>{{ Math.round(hudConfig.opacity * 100) }}%</strong></span>
              <input
                type="range"
                class="form-range w-50"
                :min="HUD_OPACITY_MIN"
                :max="HUD_OPACITY_MAX"
                :step="HUD_OPACITY_STEP"
                v-model.number="hudConfig.opacity"
              />
            </div>
            <div class="play-drawer-row mb-0">
              <span>{{ $t('play.panel_opacity') }}: <strong>{{ Math.round(hudConfig.panelOpacity * 100) }}%</strong></span>
              <input
                type="range"
                class="form-range w-50"
                :min="PANEL_OPACITY_MIN"
                :max="PANEL_OPACITY_MAX"
                :step="PANEL_OPACITY_STEP"
                v-model.number="hudConfig.panelOpacity"
              />
            </div>
          </div>

          <!-- Host Platform Shortcuts -->
          <div class="play-drawer-section">
            <div class="play-drawer-chips">
              <template v-if="isMacHost">
                <button type="button" class="play-chip" @click="sendMacCombo([0x5b], 0x20, 0x08)">⌘ Space</button>
                <button type="button" class="play-chip" @click="sendMacCombo([0x5b], 0x09, 0x08)">⌘ Tab</button>
              </template>
              <template v-else>
                <button type="button" class="play-chip" @click="sendMacCombo([0x5b], 0x44, 0x08)">Win+D</button>
                <button type="button" class="play-chip" @click="sendMacCombo([0xa4], 0x09, 0x04)">Alt+Tab</button>
              </template>
              <button type="button" class="play-chip" @click="tapKey(0x1b)">Esc</button>
              <button type="button" class="play-chip" @click="tapKey(0x09)">Tab</button>
              <button type="button" class="play-chip play-chip-danger" @click="disconnectStream">
                <PhoneOff :size="12" class="me-1" />{{ $t('play.disconnect') }}
              </button>
            </div>
          </div>

          <div class="play-drawer-hint">
            Ctrl+Alt+Shift + Q(Quit) · S(Stats) · Z(Lock) · X(Full) · M(Mouse) · D(Menu)
          </div>
      </PlayDrawer>

      <!-- Invisible off-screen input proxy for 3-finger native soft keyboard summon -->
      <input
        ref="softKeyboardRef"
        type="text"
        class="play-soft-kb-proxy"
        autocomplete="off"
        autocorrect="off"
        autocapitalize="off"
        spellcheck="false"
        inputmode="text"
        aria-hidden="true"
        tabindex="-1"
        @focus="onSoftKbFocus"
        @blur="onSoftKbBlur"
        @compositionstart="onSoftKbCompositionStart"
        @compositionend="onSoftKbCompositionEnd"
        @input="onSoftKbInput"
        @keydown="onSoftKbKeyDown"
      />

      <!-- Custom On-Screen Buttons Overlay & VoidLink-style Layout Editor -->
      <CustomButtonsOverlay
        ref="customOverlayRef"
        :session="activeSession"
        :state="customButtonsState"
        v-model:editing="customButtonsEditing"
        :visible="customButtonsState.enabled || customButtonsEditing"
        :is-streaming="isStreaming"
        :soft-keyboard-open="softKeyboardOpen"
        :keyboard-lift-y="keyboardLiftY"
        :host-platform="serverConfig.platform"
        @client-action="handleCustomClientAction"
        @update-kb-anchor="handleCustomKbAnchorUpdate"
        @toast="showHudToast"
      />

      <!-- Reconnect Overlay on Unexpected Disconnect -->
      <div v-if="connectionLost" ref="reconnectRef" class="play-reconnect-backdrop">
        <div class="play-reconnect-card">
          <h5 class="mb-2">{{ $t('play.connection_lost') }}</h5>
          <p class="small text-secondary mb-2">
            <template v-if="reconnecting || reconnectState.status === 'attempting'">
              {{ $t('play.auto_reconnecting', { attempt: Math.max(1, reconnectState.attempt), max: reconnectState.maxAttempts }) }}
            </template>
            <template v-else-if="reconnectState.status === 'scheduled'">
              {{
                $t('play.auto_reconnect_countdown', {
                  seconds: Math.max(1, reconnectState.countdownSec),
                  attempt: Math.min(reconnectState.attempt + 1, reconnectState.maxAttempts),
                  max: reconnectState.maxAttempts,
                })
              }}
            </template>
            <template v-else-if="reconnectState.status === 'waiting_online'">
              {{ $t('play.auto_reconnect_waiting_online') }}
            </template>
            <template v-else-if="reconnectState.status === 'waiting_foreground'">
              {{ $t('play.auto_reconnect_waiting_foreground') }}
            </template>
            <template v-else-if="reconnectState.status === 'exhausted'">
              {{ $t('play.auto_reconnect_exhausted') }}
            </template>
            <template v-else>
              {{ $t('play.connection_lost_desc') }}
            </template>
          </p>
          <p v-if="reconnectState.lastError" class="small text-warning mb-3">{{ reconnectState.lastError }}</p>
          <div class="d-flex justify-content-center gap-2 mt-2">
            <button type="button" class="btn btn-primary btn-sm d-inline-flex align-items-center gap-1" :disabled="reconnecting" @click="reconnectStream">
              <RotateCcw :size="14" :class="{ 'spin-icon': reconnecting }" />
              <span>{{ reconnecting ? $t('play.reconnecting_now') : $t('play.reconnect') }}</span>
            </button>
            <button type="button" class="btn btn-outline-light btn-sm" @click="disconnectStream">
              {{ $t('play.back_to_setup') }}
            </button>
          </div>
        </div>
      </div>

      <!-- Drag & Drop Upload Overlay on Streaming Stage -->
      <div v-if="stageDragActive" class="play-drop-overlay" aria-hidden="true">
        <div class="play-drop-card">
          <FolderUp :size="30" />
          <div class="play-drop-title">{{ $t('play.ft_stage_drop_title') }}</div>
          <div class="play-drop-sub">{{ $t('play.ft_stage_drop_sub', { dir: fileDefaultDirLabel }) }}</div>
        </div>
      </div>
    </div>

    <!-- Shared File Transfer Drawer (available before and during streaming) -->
    <FileTransferDrawer
      ref="fileDrawerRef"
      :open="fileDrawerOpen"
      :streaming="isStreaming"
      @close="closeFileDrawer"
      @toast="showHudToast"
      @queue-change="activeFileUploads = $event"
      @default-dir-change="fileDefaultDirLabel = $event"
    />

    <!-- Shared HUD Toolbar Customizer Drawer (available before and during streaming) -->
    <HudCustomizerDrawer
      ref="hudCustomizerRef"
      :open="hudCustomizerOpen"
      :streaming="isStreaming"
      :config="hudConfig"
      :hud-state="hudState"
      :has-custom-pos="hudPos.custom"
      @close="closeHudCustomizer"
      @set-hud-state="setHudState"
      @reset-position="resetHudPosition"
      @reset-defaults="resetHudConfig"
    />

    <!-- Pre-connect shared toast (in-stream toasts render anchored to the movable HUD) -->
    <div v-if="!isStreaming && hudToast" class="play-global-toast" role="status" aria-live="polite">
      {{ hudToast }}
    </div>
  </div>
</template>

<script setup>
import { computed, nextTick, onBeforeUnmount, onMounted, reactive, ref, shallowRef, watch } from 'vue';
import { useI18n } from 'vue-i18n';
import {
  Activity,
  ChevronDown,
  ChevronUp,
  ChevronsUp,
  ClipboardCopy,
  FolderUp,
  GripVertical,
  Keyboard,
  LayoutGrid,
  Maximize2,
  Mic,
  MicOff,
  Minimize2,
  Monitor,
  MonitorPlay,
  MousePointer2,
  Pencil,
  PhoneOff,
  Play,
  RefreshCw,
  RotateCcw,
  SlidersHorizontal,
  Sparkles,
  Volume2,
  VolumeX,
} from 'lucide-vue-next';
import './play_ui.css';
import CustomButtonsOverlay from './CustomButtonsOverlay.vue';
import FileTransferDrawer from './FileTransferDrawer.vue';
import HudCustomizerDrawer from './HudCustomizerDrawer.vue';
import PlayDrawer from './PlayDrawer.vue';
import {
  CUSTOM_BUTTONS_STORAGE_KEY,
  getHostClipboardCombo,
  getRecommendedProfileId,
  isMacHostPlatform,
  loadCustomButtonsState,
  saveCustomButtonsState,
} from './custom_buttons.js';
import {
  CURSOR_MODE_LOCAL,
  CURSOR_MODE_REMOTE,
  createCursorShapeCache,
  normalizeCursorMode,
  resolveEffectiveCursorMode,
  supportsLocalCursorMode,
} from './cursor_controller.js';
import {
  HUD_OPACITY_MAX,
  HUD_OPACITY_MIN,
  HUD_OPACITY_STEP,
  HUD_SCALE_MAX,
  HUD_SCALE_MIN,
  HUD_SCALE_STEP,
  PANEL_OPACITY_MAX,
  PANEL_OPACITY_MIN,
  PANEL_OPACITY_STEP,
  applyHudPreset,
  buildPlayThemeVars,
  hasAnyVisibleStat,
  loadHudConfig,
  saveHudConfig,
} from './hud_config.js';
import { fetchWebRtcConfig, normalizeServerCapabilities, WebRtcStreamSession } from './webrtc_session.js';
import { ReconnectController } from './reconnect_controller.js';
import { StreamInputHandler } from './input_handler.js';
import { WebGlVideoRenderer } from './webgl_renderer.js';

const STORAGE_KEY = 'lumen.play.settings.v1';
const HUD_POS_STORAGE_KEY = 'lumen.play.hudPos.v1';

const isCoarsePointer = typeof window !== 'undefined' && Boolean(window.matchMedia?.('(pointer: coarse)').matches);

const serverConfig = reactive({
  platform: '',
  apps: [],
  codecs: ['hevc', 'h264'],
  displays: [],
  hostCursor: true,
  activeSessions: 0,
  micEnabled: false,
  clipboardEnabled: false,
  defaultPacketsize: 1200,
  iceServers: [],
  hasTurnRelay: false,
  capabilities: normalizeServerCapabilities(),
});

const isMacHost = computed(() => !serverConfig.platform || isMacHostPlatform(serverConfig.platform));

const HIDPI_SCALE_OPTIONS = [
  { value: 1.0, label: '1.0×', preLabel: '1.0× (Native)' },
  { value: 1.25, label: '1.25×', preLabel: '1.25×' },
  { value: 1.333333, label: '1.33×', preLabel: '1.33× (4:3 Retina)' },
  { value: 1.5, label: '1.5×', preLabel: '1.5×' },
  { value: 1.75, label: '1.75×', preLabel: '1.75×' },
  { value: 2.0, label: '2.0×', preLabel: '2.0× (2× Retina)' },
];

function snapScaleOption(scale) {
  const s = Number(scale) || 1.0;
  const matched = HIDPI_SCALE_OPTIONS.find((opt) => Math.abs(opt.value - s) < 0.015);
  return matched ? matched.value : s;
}

function formatScaleLabel(scale) {
  const s = Number(scale) || 1.0;
  const matched = HIDPI_SCALE_OPTIONS.find((opt) => Math.abs(opt.value - s) < 0.015);
  return matched ? matched.label : `${s.toFixed(2).replace(/\.?0+$/, '')}×`;
}

const DEFAULT_FORM = {
  appid: 0,
  displayMode: 'windowed',
  resolution: '1920x1080',
  customWidth: 1920,
  customHeight: 1080,
  fps: 60,
  bitrateMbps: 20,
  scale: 1.0,
  codec: 'auto',
  fullRange: true,
  enableAbr: false,
  enableAdaptiveResolution: false,
  forceRelay: false,
  dynamicResize: true,
  useVdd: false,
  customScreenMode: -1,
  rendererMode: 'native',
  sharpness: 0.35,
  scaleMode: 'fit',
  packetsize: 0,
  jitterMode: 'ultra',
  hostAudio: false,
  muteAudio: false,
  audioBitrateKbps: 64,
  audioPacketDurationMs: 20,
  audioVbr: true,
  audioSilenceSuppression: true,
  volume: 100,
  muteOnFocusLoss: false,
  keepAwake: false,
  autoReconnect: true,
  enableMic: false,
  mouseMode: 'desktop',
  cursorMode: CURSOR_MODE_REMOTE,
  hideLocalCursor: true,
  captureShortcuts: 'fullscreen',
  touchMode: isCoarsePointer ? 'ios' : 'direct',
  trackpadSensitivity: 1.5,
  keyboardLift: true,
  swapCtrlMeta: false,
  swapMouseButtons: false,
  reverseScroll: false,
  enableGamepad: true,
  swapGamepadButtons: false,
  enableClipboard: true,
  hudMode: isCoarsePointer ? 'collapsed' : 'expanded',
};

const form = reactive({ ...DEFAULT_FORM });

const loadingConfig = ref(true);
const connecting = ref(false);
const isStreaming = ref(false);
const connectionState = ref('new');
const connectionLost = ref(false);
const reconnecting = ref(false);
const reconnectState = reactive({
  status: 'idle',
  attempt: 0,
  maxAttempts: 5,
  countdownSec: 0,
  lastError: '',
});
const errorMsg = ref('');
const warningMsg = ref('');
const hudState = ref('expanded'); // 'expanded' | 'compact' | 'icon'
const hudConfig = reactive(loadHudConfig());
const hudPos = reactive({ custom: false, x: 0, y: 10 });
const hudDragging = ref(false);
let hudDragSession = null;

const adaptiveResState = reactive({
  scaled: false,
  width: 0,
  height: 0,
  baseWidth: 0,
  baseHeight: 0,
});

const hudResolutionLabel = computed(() => {
  const w = stats.videoWidth || negotiated.value?.width || 0;
  const h = stats.videoHeight || negotiated.value?.height || 0;
  if (!w || !h) return '';
  if (adaptiveResState.scaled && adaptiveResState.baseWidth > 0 && adaptiveResState.baseHeight > 0) {
    return `${w}×${h} (↓${adaptiveResState.baseWidth}×${adaptiveResState.baseHeight})`;
  }
  return `${w}×${h}`;
});

const hudHasVisibleStats = computed(() => {
  if (!hasAnyVisibleStat(hudConfig)) return false;
  return Boolean(
    (hudConfig.stats.codec && negotiated.value?.codec) ||
      (hudConfig.stats.resolution && hudResolutionLabel.value) ||
      hudConfig.stats.fps ||
      hudConfig.stats.bitrate ||
      hudConfig.stats.rtt ||
      hudConfig.stats.decode ||
      hudConfig.stats.loss
  );
});

const visibleHudButtons = computed(() =>
  hudConfig.buttonOrder.filter((id) => Boolean(hudConfig.visibleButtons[id]))
);

const playThemeVars = computed(() => buildPlayThemeVars(hudConfig));

const hudWrapperStyle = computed(() => {
  const base = {
    '--hud-scale': String(hudConfig.scale),
    '--hud-opacity': String(hudConfig.opacity),
  };
  if (!hudPos.custom) return base;
  return {
    ...base,
    left: `${hudPos.x}px`,
    top: `${hudPos.y}px`,
    transform: 'none',
  };
});

watch(
  hudConfig,
  () => {
    saveHudConfig(hudConfig);
    nextTick(() => {
      clampHudPosition();
    });
  },
  { deep: true }
);

function resetHudConfig() {
  applyHudPreset(hudConfig, 'full', { includeTheme: true });
}

const hudFlipUp = computed(() => {
  return hudPos.custom && hudPos.y > windowSize.height * 0.72;
});

function loadHudPosition() {
  try {
    const raw = localStorage.getItem(HUD_POS_STORAGE_KEY);
    if (!raw) return;
    const saved = JSON.parse(raw);
    if (saved && typeof saved.x === 'number' && typeof saved.y === 'number' && Number.isFinite(saved.x) && Number.isFinite(saved.y)) {
      hudPos.custom = true;
      hudPos.x = saved.x;
      hudPos.y = saved.y;
    }
  } catch (_) {}
}

function saveHudPosition() {
  try {
    if (!hudPos.custom) {
      localStorage.removeItem(HUD_POS_STORAGE_KEY);
      return;
    }
    localStorage.setItem(HUD_POS_STORAGE_KEY, JSON.stringify({ x: Math.round(hudPos.x), y: Math.round(hudPos.y) }));
  } catch (_) {}
}

function clampHudPosition() {
  if (!hudPos.custom || !hudRef.value) return;
  const rect = hudRef.value.getBoundingClientRect();
  if (!rect.width && !rect.height) return;
  const pad = 6;
  const maxX = Math.max(pad, window.innerWidth - rect.width - pad);
  const maxY = Math.max(pad, window.innerHeight - rect.height - pad);
  hudPos.x = Math.round(Math.max(pad, Math.min(maxX, hudPos.x)));
  hudPos.y = Math.round(Math.max(pad, Math.min(maxY, hudPos.y)));
}

function setHudState(nextState) {
  hudState.value = nextState;
  if (nextState !== 'expanded') {
    hudKeysOpen.value = false;
    releaseStickyModsOnly();
  }
  nextTick(() => {
    clampHudPosition();
  });
}

function resetHudPosition() {
  hudPos.custom = false;
  hudPos.x = 0;
  hudPos.y = 10;
  saveHudPosition();
}

function detachHudDragListeners() {
  window.removeEventListener('pointermove', onHudWindowPointerMove);
  window.removeEventListener('pointerup', onHudWindowPointerUp);
  window.removeEventListener('pointercancel', onHudWindowPointerUp);
}

function onHudPointerDown(e, isIconMode) {
  if (hudDragSession) return;
  if (e.pointerType === 'mouse' && e.button !== 0) return;
  if (!isIconMode && e.target instanceof Element && e.target.closest('button, input, select, textarea, a')) {
    return;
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
  };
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
    hudDragSession.moved = true;
    hudDragging.value = true;
    hudPos.custom = true;
  }
  const pad = 6;
  const maxX = Math.max(pad, window.innerWidth - hudDragSession.width - pad);
  const maxY = Math.max(pad, window.innerHeight - hudDragSession.height - pad);
  hudPos.x = Math.round(Math.max(pad, Math.min(maxX, hudDragSession.origX + dx)));
  hudPos.y = Math.round(Math.max(pad, Math.min(maxY, hudDragSession.origY + dy)));
}

function onHudWindowPointerUp(e) {
  if (!hudDragSession || hudDragSession.pointerId !== e.pointerId) return;
  const drag = hudDragSession;
  hudDragSession = null;
  hudDragging.value = false;
  detachHudDragListeners();

  if (drag.moved) {
    saveHudPosition();
  } else if (drag.isIconMode && e.type !== 'pointercancel') {
    setHudState('expanded');
  }
}
const touchRipples = ref([]);
let nextTouchRippleId = 1;

function pushTouchRipple(fb) {
  if (!fb || !Number.isFinite(fb.x) || !Number.isFinite(fb.y)) return;
  const id = nextTouchRippleId++;
  const kind = fb.kind === 'longpress' ? 'longpress' : 'down';
  touchRipples.value.push({ id, x: fb.x, y: fb.y, kind });
  if (touchRipples.value.length > 6) {
    touchRipples.value.shift();
  }
  setTimeout(() => {
    touchRipples.value = touchRipples.value.filter((r) => r.id !== id);
  }, kind === 'longpress' ? 520 : 340);
}
const hudToast = ref('');
const activeDrawer = ref(null); // null | 'settings' | 'files' | 'hud'
const drawerOpen = computed(() => activeDrawer.value === 'settings');
const fileDrawerOpen = computed(() => activeDrawer.value === 'files');
const hudCustomizerOpen = computed(() => activeDrawer.value === 'hud');
const activeFileUploads = ref(0);
const fileDefaultDirLabel = ref('~/Downloads/lumen/webplay');
const stageDragActive = ref(false);
let stageDragDepth = 0;
const showPerfOverlay = ref(false);
const hudKeysOpen = ref(false);
const softKeyboardOpen = ref(false);
const keyboardLiftY = ref(0);
const isPinchingViewport = ref(false);
const viewport = reactive({ scale: 1, panX: 0, panY: 0 });
const liveBitrateMbps = ref(20);
const liveScale = ref(1.0);
const scaleUpdating = ref(false);
const abrPulse = ref(false);
const micMuted = ref(false);
const hasActiveMic = ref(false);
const hostCursorEnabled = ref(true);
const { t } = useI18n();
const localCursorCss = ref('auto');
const cursorShapeCache = createCursorShapeCache(64);
const localCursorSupported = supportsLocalCursorMode();
const effectiveCursorMode = computed(() => {
  if (!serverConfig.capabilities.localCursor) {
    return CURSOR_MODE_REMOTE;
  }
  return resolveEffectiveCursorMode({
    mode: form.cursorMode,
    mouseMode: form.mouseMode,
    pointerLocked: isPointerLocked.value,
  });
});
const stageCursorStyle = computed(() =>
  serverConfig.capabilities.localCursor && effectiveCursorMode.value === CURSOR_MODE_LOCAL
    ? { '--play-synced-cursor': localCursorCss.value }
    : {},
);
const activeDisplayIndex = ref(0);
const stickyMods = reactive({ cmd: false, ctrl: false, alt: false, shift: false });
const isFullscreen = ref(false);
const isPointerLocked = ref(false);
const webglActive = ref(false);
const negotiated = ref(null);

const windowSize = reactive({
  width: typeof window !== 'undefined' ? window.innerWidth : 1920,
  height: typeof window !== 'undefined' ? window.innerHeight : 1080,
  dpr: typeof window !== 'undefined' ? (window.devicePixelRatio || 1) : 1,
});

const stats = reactive({
  fps: 0,
  bitrateMbps: 0,
  rttMs: 0,
  decodeMs: 0,
  lossPct: 0,
  jitterMs: 0,
  jitterBufferMs: 0,
  framesDropped: 0,
  nackCount: 0,
  pliCount: 0,
  freezeCount: 0,
  videoWidth: 0,
  videoHeight: 0,
  renderWidth: 0,
  renderHeight: 0,
  iceRoute: '',
  localCandidateType: '',
  remoteCandidateType: '',
  iceProtocol: '',
});

const playRootRef = ref(null);
const stageRef = ref(null);
const videoRef = ref(null);
const canvasRef = ref(null);
const hudRef = ref(null);
const drawerRef = ref(null);
const fileDrawerRef = ref(null);
const hudCustomizerRef = ref(null);
const customOverlayRef = ref(null);
const reconnectRef = ref(null);
const hadSavedCustomButtons = (() => {
  try {
    return Boolean(typeof localStorage !== 'undefined' && localStorage.getItem(CUSTOM_BUTTONS_STORAGE_KEY));
  } catch {
    return false;
  }
})();
const customButtonsState = reactive(loadCustomButtonsState({ isTouch: isCoarsePointer }));
const customButtonsEditing = ref(false);
const activeSession = shallowRef(null);
const softKeyboardRef = ref(null);

let softKbComposing = false;
let lastTouchAnchorY = typeof window !== 'undefined' ? Math.round(window.innerHeight * 0.5) : 400;
let keyboardAnchorY = lastTouchAnchorY;
let baselineViewportHeight = typeof window !== 'undefined' ? window.innerHeight : 1080;
let pinchResetTimer = null;
let kbFallbackTimer = null;
let abrPulseTimer = null;

let session = null;
let inputHandler = null;
let webglRenderer = null;
let wakeLockSentinel = null;
let toastTimer = null;
let resizeTimer = null;
let orientationTimer = null;
let scaleUpdateTimer = null;
let defaultThemeColor = '#0f172a';
const isMacClient =
  typeof navigator !== 'undefined' &&
  /Mac|iPhone|iPad|iPod/i.test(navigator.platform || navigator.userAgent || '');
let lastClipboardText = '';
let lastClipboardPngSig = '';
let pendingRemoteClipboardText = null;
let clipboardReadState = 'unknown';
let clipboardPermissionStatus = null;
let pasteToken = 0;
let pendingPaste = null;
let userInitiatedDisconnect = false;
let isUnmounted = false;

const apps = computed(() => serverConfig.apps || []);
const availableCodecs = computed(() => serverConfig.codecs || ['h264']);

const windowResolution = computed(() => {
  const dpr = Number(windowSize.dpr) || 1.0;
  const w = Math.max(640, Math.round(windowSize.width * dpr)) & ~1;
  const h = Math.max(360, Math.round(windowSize.height * dpr)) & ~1;
  return { width: w, height: h };
});

function syncWindowMetrics() {
  if (typeof window === 'undefined') return;
  windowSize.width = window.innerWidth || 1920;
  windowSize.height = window.innerHeight || 1080;
  windowSize.dpr = window.devicePixelRatio || 1;
}

function applyStreamingDocumentChrome(streaming) {
  if (typeof document === 'undefined') return;
  document.documentElement.classList.toggle('play-streaming-active', Boolean(streaming));
  document.body?.classList.toggle('play-streaming-active', Boolean(streaming));
  const themeMeta = document.querySelector('meta[name="theme-color"]');
  if (themeMeta) {
    if (streaming) {
      const current = themeMeta.getAttribute('content');
      if (current && current !== '#000000') {
        defaultThemeColor = current;
      }
      themeMeta.setAttribute('content', '#000000');
    } else {
      themeMeta.setAttribute('content', defaultThemeColor || '#0f172a');
    }
  }
}

watch(isStreaming, (streaming) => {
  applyStreamingDocumentChrome(streaming);
});

const videoStyle = computed(() => {
  if (form.scaleMode !== 'native') {
    return {};
  }
  const vw = stats.videoWidth || negotiated.value?.width || 0;
  const vh = stats.videoHeight || negotiated.value?.height || 0;
  if (!vw || !vh) return {};
  const dpr = Number(windowSize.dpr) || 1;
  return {
    width: `${vw / dpr}px`,
    height: `${vh / dpr}px`,
    maxWidth: '100%',
    maxHeight: '100%',
  };
});

const viewportStyle = computed(() => {
  const tx = Math.round(viewport.panX * 10) / 10;
  const ty = Math.round((viewport.panY + keyboardLiftY.value) * 10) / 10;
  const sc = Math.round(viewport.scale * 1000) / 1000;
  if (tx === 0 && ty === 0 && Math.abs(sc - 1) < 0.005) {
    return {};
  }
  return {
    transform: `translate3d(${tx}px, ${ty}px, 0) scale(${sc})`,
    transformOrigin: '50% 50%',
  };
});

const logicalPreview = computed(() => {
  const dim = resolveDimensions();
  const scale = Number(form.scale) || 1.0;
  const lw = Math.max(320, Math.round(dim.width / scale)) & ~1;
  const lh = Math.max(240, Math.round((lw * dim.height) / Math.max(1, dim.width))) & ~1;
  return { width: lw, height: lh };
});

const liveLogicalPreview = computed(() => {
  const w = negotiated.value?.width || stats.videoWidth || 0;
  const h = negotiated.value?.height || stats.videoHeight || 0;
  const scale = Number(liveScale.value) || 1.0;
  if (w <= 0 || h <= 0 || scale <= 1.001) return null;
  const lw = Math.max(320, Math.round(w / scale)) & ~1;
  const lh = Math.max(240, Math.round((lw * h) / Math.max(1, w))) & ~1;
  return { width: lw, height: lh };
});

const isExactOneToOne = computed(() => {
  if (!stats.videoWidth || !stats.renderWidth) return false;
  return Math.abs(stats.videoWidth - stats.renderWidth) <= 1 && Math.abs(stats.videoHeight - stats.renderHeight) <= 1;
});

const negotiatedSummary = computed(() => {
  if (!negotiated.value) return '';
  const n = negotiated.value;
  const ren = stats.renderWidth > 0 ? ` | render ${stats.renderWidth}×${stats.renderHeight} (${windowSize.dpr}× DPR)` : '';
  const hidpi = liveScale.value > 1.005 ? ` · ${formatScaleLabel(liveScale.value)} HiDPI` : '';
  const mode = webglActive.value ? 'WebGL2' : 'Native';
  return `${(n.codec || '').toUpperCase()} ${stats.videoWidth || n.width}×${stats.videoHeight || n.height} @ ${n.fps}fps${hidpi} (${mode}${ren})`;
});

const connectionDotClass = computed(() => {
  if (connectionState.value === 'connected') return 'dot-ok';
  if (connectionState.value === 'failed' || connectionState.value === 'disconnected') return 'dot-err';
  return 'dot-warn';
});

function showHudToast(text) {
  hudToast.value = text;
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => {
    hudToast.value = '';
  }, 2200);
}

function loadSavedSettings() {
  try {
    const raw = localStorage.getItem(STORAGE_KEY);
    if (!raw) return;
    const saved = JSON.parse(raw);
    if (['windowed', 'fullscreen'].includes(saved.displayMode)) form.displayMode = saved.displayMode;
    if (typeof saved.resolution === 'string') form.resolution = saved.resolution;
    if (typeof saved.customWidth === 'number' && saved.customWidth >= 640 && saved.customWidth <= 7680) {
      form.customWidth = saved.customWidth;
    }
    if (typeof saved.customHeight === 'number' && saved.customHeight >= 360 && saved.customHeight <= 4320) {
      form.customHeight = saved.customHeight;
    }
    if ([30, 60, 90, 120, 144].includes(saved.fps)) form.fps = saved.fps;
    if (typeof saved.bitrateMbps === 'number' && saved.bitrateMbps >= 1 && saved.bitrateMbps <= 150) {
      form.bitrateMbps = saved.bitrateMbps;
    }
    if (typeof saved.scale === 'number' && saved.scale >= 1.0 && saved.scale <= 2.0) {
      form.scale = saved.scale;
    }
    if (['auto', 'hevc', 'h264'].includes(saved.codec)) form.codec = saved.codec;
    if (typeof saved.fullRange === 'boolean') form.fullRange = saved.fullRange;
    if (typeof saved.enableAbr === 'boolean') form.enableAbr = saved.enableAbr;
    if (typeof saved.enableAdaptiveResolution === 'boolean') form.enableAdaptiveResolution = saved.enableAdaptiveResolution;
    if (typeof saved.forceRelay === 'boolean') form.forceRelay = saved.forceRelay;
    if (typeof saved.dynamicResize === 'boolean') form.dynamicResize = saved.dynamicResize;
    if (typeof saved.useVdd === 'boolean') form.useVdd = saved.useVdd;
    if ([-1, 0, 1, 2, 3, 4].includes(saved.customScreenMode)) form.customScreenMode = saved.customScreenMode;
    if (['webgl', 'native'].includes(saved.rendererMode)) form.rendererMode = saved.rendererMode;
    if (
      typeof saved.sharpness === 'number' &&
      Number.isFinite(saved.sharpness) &&
      saved.sharpness >= 0 &&
      saved.sharpness <= 0.75
    ) {
      form.sharpness = Math.round(saved.sharpness * 20) / 20;
    }
    if (['fit', 'native'].includes(saved.scaleMode)) form.scaleMode = saved.scaleMode;
    if ([0, 1024, 1150, 1200, 1392].includes(saved.packetsize)) form.packetsize = saved.packetsize;
    if (['ultra', 'balanced'].includes(saved.jitterMode)) form.jitterMode = saved.jitterMode;
    if (typeof saved.hostAudio === 'boolean') form.hostAudio = saved.hostAudio;
    if (typeof saved.muteAudio === 'boolean') form.muteAudio = saved.muteAudio;
    if ([32, 48, 64, 96, 128, 192].includes(saved.audioBitrateKbps)) form.audioBitrateKbps = saved.audioBitrateKbps;
    if ([10, 20, 40].includes(saved.audioPacketDurationMs)) form.audioPacketDurationMs = saved.audioPacketDurationMs;
    if (typeof saved.audioVbr === 'boolean') form.audioVbr = saved.audioVbr;
    if (typeof saved.audioSilenceSuppression === 'boolean') form.audioSilenceSuppression = saved.audioSilenceSuppression;
    if (typeof saved.volume === 'number' && saved.volume >= 0 && saved.volume <= 100) form.volume = saved.volume;
    if (typeof saved.muteOnFocusLoss === 'boolean') form.muteOnFocusLoss = saved.muteOnFocusLoss;
    if (typeof saved.keepAwake === 'boolean') form.keepAwake = saved.keepAwake;
    if (typeof saved.autoReconnect === 'boolean') form.autoReconnect = saved.autoReconnect;
    if (typeof saved.enableMic === 'boolean') form.enableMic = saved.enableMic;
    if (['desktop', 'gaming'].includes(saved.mouseMode)) form.mouseMode = saved.mouseMode;
    form.cursorMode = normalizeCursorMode(saved.cursorMode, saved.hideLocalCursor);
    if (typeof saved.hideLocalCursor === 'boolean') form.hideLocalCursor = saved.hideLocalCursor;
    if (['never', 'fullscreen', 'always'].includes(saved.captureShortcuts)) form.captureShortcuts = saved.captureShortcuts;
    if (['ios', 'direct', 'trackpad'].includes(saved.touchMode)) form.touchMode = saved.touchMode;
    if (typeof saved.trackpadSensitivity === 'number' && saved.trackpadSensitivity >= 0.6 && saved.trackpadSensitivity <= 3.0) {
      form.trackpadSensitivity = saved.trackpadSensitivity;
    }
    if (typeof saved.keyboardLift === 'boolean') form.keyboardLift = saved.keyboardLift;
    if (typeof saved.swapCtrlMeta === 'boolean') form.swapCtrlMeta = saved.swapCtrlMeta;
    if (typeof saved.swapMouseButtons === 'boolean') form.swapMouseButtons = saved.swapMouseButtons;
    if (typeof saved.reverseScroll === 'boolean') form.reverseScroll = saved.reverseScroll;
    if (typeof saved.enableGamepad === 'boolean') form.enableGamepad = saved.enableGamepad;
    if (typeof saved.swapGamepadButtons === 'boolean') form.swapGamepadButtons = saved.swapGamepadButtons;
    if (typeof saved.enableClipboard === 'boolean') form.enableClipboard = saved.enableClipboard;
    if (['expanded', 'collapsed', 'icon'].includes(saved.hudMode)) form.hudMode = saved.hudMode;
    if (typeof saved.appid === 'number') form.appid = saved.appid;
  } catch (_) {
    // Ignore corrupt localStorage entries
  }
}

function saveSettings() {
  try {
    localStorage.setItem(STORAGE_KEY, JSON.stringify({ ...form }));
  } catch (_) {}
}

function resetDefaults() {
  const currentAppId = form.appid;
  Object.assign(form, DEFAULT_FORM);
  form.appid = currentAppId;
  if (!serverConfig.micEnabled) form.enableMic = false;
  if (!serverConfig.clipboardEnabled) form.enableClipboard = false;
}

watch(form, saveSettings, { deep: true });

watch(
  () => [
    form.mouseMode,
    form.reverseScroll,
    form.swapCtrlMeta,
    form.swapMouseButtons,
    form.touchMode,
    form.trackpadSensitivity,
    form.swapGamepadButtons,
  ],
  () => {
    if (inputHandler) {
      inputHandler.updateOptions({
        mouseMode: form.mouseMode,
        reverseScroll: form.reverseScroll,
        swapCtrlMeta: form.swapCtrlMeta,
        swapMouseButtons: form.swapMouseButtons,
        touchMode: form.touchMode,
        trackpadSensitivity: form.trackpadSensitivity,
        swapGamepadButtons: form.swapGamepadButtons,
      });
    }
  }
);

function resolveDimensions() {
  if (form.resolution === 'window') {
    return windowResolution.value;
  }
  if (form.resolution === 'custom') {
    const cw = Math.max(640, Math.min(7680, Math.round(Number(form.customWidth) || 1920))) & ~1;
    const ch = Math.max(360, Math.min(4320, Math.round(Number(form.customHeight) || 1080))) & ~1;
    return { width: cw, height: ch };
  }
  const [w, h] = form.resolution.split('x').map((n) => parseInt(n, 10));
  return { width: w || 1920, height: h || 1080 };
}

async function loadConfig() {
  loadingConfig.value = true;
  errorMsg.value = '';
  try {
    const cfg = await fetchWebRtcConfig();
    serverConfig.platform = typeof cfg.platform === 'string' ? cfg.platform.trim().toLowerCase() : '';
    serverConfig.capabilities = normalizeServerCapabilities(cfg);
    if (!hadSavedCustomButtons && serverConfig.platform) {
      customButtonsState.activeProfileId = getRecommendedProfileId(customButtonsState.profiles, {
        isTouch: isCoarsePointer,
        hostPlatform: serverConfig.platform,
      });
    }
    serverConfig.apps = Array.isArray(cfg.apps) ? cfg.apps : [];
    serverConfig.codecs = Array.isArray(cfg.codecs) && cfg.codecs.length > 0 ? cfg.codecs : ['h264'];
    serverConfig.displays = Array.isArray(cfg.displays) ? cfg.displays : [];
    serverConfig.hostCursor = cfg.hostCursor !== false;
    hostCursorEnabled.value = serverConfig.hostCursor;
    serverConfig.activeSessions = Number(cfg.activeSessions) || 0;
    serverConfig.micEnabled = serverConfig.capabilities.mic;
    serverConfig.clipboardEnabled = serverConfig.capabilities.clipboard;
    serverConfig.defaultPacketsize = Number(cfg.defaultPacketsize) || 1200;
    serverConfig.iceServers = Array.isArray(cfg.iceServers) ? cfg.iceServers : [];
    serverConfig.hasTurnRelay = Boolean(cfg.hasTurnRelay);

    if (!serverConfig.micEnabled) form.enableMic = false;
    if (!serverConfig.clipboardEnabled) form.enableClipboard = false;
    if (!serverConfig.hasTurnRelay) form.forceRelay = false;
    if (form.codec !== 'auto' && !serverConfig.codecs.includes(form.codec)) {
      form.codec = 'auto';
    }

    if (serverConfig.apps.length > 0) {
      const exists = serverConfig.apps.some((a) => a.index === form.appid);
      if (!exists) {
        form.appid = serverConfig.apps[0].index;
      }
    }
  } catch (err) {
    errorMsg.value = err?.message || 'Failed to load WebRTC configuration';
  } finally {
    loadingConfig.value = false;
  }
}

function isHudElement(el) {
  if (!(el instanceof Node)) return false;
  return Boolean(
    (hudRef.value && hudRef.value.contains(el)) ||
      (drawerRef.value && drawerRef.value.containsNode?.(el)) ||
      (fileDrawerRef.value && fileDrawerRef.value.containsNode?.(el)) ||
      (hudCustomizerRef.value && hudCustomizerRef.value.containsNode?.(el)) ||
      (customOverlayRef.value && customOverlayRef.value.containsNode?.(el)) ||
      (reconnectRef.value && reconnectRef.value.contains(el))
  );
}

function blobToBase64(blob) {
  return new Promise((resolve, reject) => {
    const reader = new FileReader();
    reader.onloadend = () => {
      const result = String(reader.result || '');
      const idx = result.indexOf(',');
      resolve(idx >= 0 ? result.slice(idx + 1) : result);
    };
    reader.onerror = reject;
    reader.readAsDataURL(blob);
  });
}

function base64ToBlob(base64, mimeType = 'image/png') {
  const binary = atob(base64);
  const bytes = new Uint8Array(binary.length);
  for (let i = 0; i < binary.length; i++) {
    bytes[i] = binary.charCodeAt(i);
  }
  return new Blob([bytes], { type: mimeType });
}

function isEditableElement(el) {
  if (!el || !el.tagName) return false;
  const tag = el.tagName.toUpperCase();
  return tag === 'INPUT' || tag === 'TEXTAREA' || tag === 'SELECT' || Boolean(el.isContentEditable);
}

function shouldGuardStageClipboardEvent(target) {
  if (!isStreaming.value || !session) return false;
  if (customButtonsEditing.value) return false;
  if (isEditableElement(target) || isEditableElement(document.activeElement)) return false;
  return true;
}

function pngSignature(base64) {
  if (!base64) return '';
  return `${base64.length}:${base64.slice(0, 32)}:${base64.slice(-32)}`;
}

function initClipboardPermissionMonitor() {
  if (!navigator.permissions?.query) return;
  navigator.permissions
    .query({ name: 'clipboard-read' })
    .then((status) => {
      clipboardPermissionStatus = status;
      clipboardReadState = status.state || 'unknown';
      status.onchange = () => {
        clipboardReadState = status.state || 'unknown';
      };
    })
    .catch(() => {
      clipboardReadState = 'unknown';
    });
}

function cancelPendingPaste() {
  pasteToken++;
  if (pendingPaste?.fallbackTimer) {
    clearTimeout(pendingPaste.fallbackTimer);
  }
  pendingPaste = null;
}

function isNativeClientPasteEvent(e) {
  if (isMacClient) {
    return e.metaKey && !e.ctrlKey && !e.altKey && !e.shiftKey && e.code === 'KeyV';
  }
  return (
    (e.ctrlKey && !e.metaKey && !e.altKey && !e.shiftKey && e.code === 'KeyV') ||
    (e.shiftKey && !e.ctrlKey && !e.metaKey && !e.altKey && e.code === 'Insert')
  );
}

async function flushPendingRemoteClipboard() {
  if (!pendingRemoteClipboardText || !form.enableClipboard || !navigator.clipboard?.writeText) {
    return;
  }
  const text = pendingRemoteClipboardText;
  try {
    await navigator.clipboard.writeText(text);
    if (pendingRemoteClipboardText === text) {
      pendingRemoteClipboardText = null;
    }
  } catch (_) {
    // Keep pendingRemoteClipboardText for next user gesture or copy event
  }
}

async function handleIncomingClipboardText(text) {
  if (!form.enableClipboard) return;
  lastClipboardText = text;
  lastClipboardPngSig = '';
  pendingRemoteClipboardText = text;
  if (navigator.clipboard?.writeText) {
    try {
      await navigator.clipboard.writeText(text);
      if (pendingRemoteClipboardText === text) {
        pendingRemoteClipboardText = null;
      }
    } catch (_) {
      // Browser may block async clipboard write when document lacks focus or gesture
    }
  }
}

async function handleIncomingClipboardPng(base64) {
  if (!form.enableClipboard) return;
  lastClipboardPngSig = pngSignature(base64);
  lastClipboardText = '';
  pendingRemoteClipboardText = null;
  if (typeof ClipboardItem !== 'undefined' && navigator.clipboard?.write) {
    try {
      const blob = base64ToBlob(base64, 'image/png');
      await navigator.clipboard.write([new ClipboardItem({ 'image/png': blob })]);
    } catch (_) {
      // Ignore permission errors
    }
  }
}

async function readLocalClipboardPayload(includeImages = true) {
  if (includeImages && navigator.clipboard?.read) {
    try {
      const items = await navigator.clipboard.read();
      for (const item of items) {
        if (item.types.includes('image/png')) {
          const blob = await item.getType('image/png');
          const base64 = await blobToBase64(blob);
          if (base64) return { kind: 'png', base64 };
        }
        if (item.types.includes('text/plain')) {
          const blob = await item.getType('text/plain');
          const text = await blob.text();
          if (text) return { kind: 'text', text };
        }
      }
    } catch (_) {
      // Fall through to readText
    }
  }

  if (navigator.clipboard?.readText) {
    try {
      const text = await navigator.clipboard.readText();
      if (text) return { kind: 'text', text };
    } catch (_) {
      // Clipboard read denied or unavailable
    }
  }

  return null;
}

function sendRemotePasteCombo(combo) {
  if (
    !isStreaming.value ||
    !session ||
    !inputHandler ||
    !document.hasFocus() ||
    isEditableElement(document.activeElement)
  ) {
    return;
  }
  inputHandler.releaseKeyboardInputs();
  inputHandler.sendKeyCombo(combo.modifierVks, combo.keyVk, combo.modifiersMask);
}

async function syncAndTriggerRemotePaste(payload, combo, token) {
  if (token !== pasteToken || !isStreaming.value || !session || !document.hasFocus()) {
    return;
  }

  let didSync = false;
  if (payload?.kind === 'png' && payload.base64) {
    const sig = pngSignature(payload.base64);
    if (sig !== lastClipboardPngSig) {
      lastClipboardPngSig = sig;
      lastClipboardText = '';
      pendingRemoteClipboardText = null;
      didSync = Boolean(session.sendClipboardPng(payload.base64));
    }
  } else if (payload?.kind === 'text' && payload.text) {
    if (payload.text !== lastClipboardText) {
      lastClipboardText = payload.text;
      lastClipboardPngSig = '';
      pendingRemoteClipboardText = null;
      didSync = Boolean(session.sendClipboardText(payload.text));
    }
  }

  if (didSync) {
    // Give the host clipboard worker (NSPasteboard) a brief window to apply the inbound item
    await new Promise((resolve) => setTimeout(resolve, payload?.kind === 'png' ? 60 : 45));
  }

  if (token !== pasteToken || !isStreaming.value || !session || !document.hasFocus()) {
    return;
  }
  sendRemotePasteCombo(combo);
}

function handlePasteShortcut(e, combo) {
  if (!isStreaming.value || !session || !form.enableClipboard) {
    return false;
  }
  if (e.repeat) {
    e.preventDefault();
    e.stopPropagation();
    return true;
  }

  // Case 1: Clipboard read already granted — sync without browser popup and send paste combo
  if (
    clipboardReadState === 'granted' &&
    (navigator.clipboard?.read || navigator.clipboard?.readText)
  ) {
    cancelPendingPaste();
    const token = ++pasteToken;
    inputHandler?.markReleasedForPaste();
    e.preventDefault();
    e.stopPropagation();
    readLocalClipboardPayload(true)
      .then((payload) => syncAndTriggerRemotePaste(payload, combo, token))
      .catch(() => {
        if (token === pasteToken) {
          sendRemotePasteCombo(combo);
        }
      });
    return true;
  }

  // Case 2: Windowed mode without pre-granted Clipboard API permission —
  // allow the trusted native browser 'paste' event to deliver clipboardData without prompts.
  if (!document.fullscreenElement && isNativeClientPasteEvent(e)) {
    cancelPendingPaste();
    const token = ++pasteToken;
    inputHandler?.markReleasedForPaste();
    const fallbackTimer = setTimeout(() => {
      if (pendingPaste && pendingPaste.token === token) {
        pendingPaste = null;
        sendRemotePasteCombo(combo);
      }
    }, 90);
    pendingPaste = { token, combo, fallbackTimer };
    return true;
  }

  // Case 3: Fullscreen keyboard lock (no native paste event) or non-native paste chord —
  // forward keydown normally so existing shortcut behavior is preserved.
  return false;
}

async function syncClipboardToHost(explicit = false) {
  if (!session || !form.enableClipboard) return;

  if (navigator.clipboard?.read && explicit) {
    try {
      const items = await navigator.clipboard.read();
      for (const item of items) {
        if (item.types.includes('image/png')) {
          const blob = await item.getType('image/png');
          const base64 = await blobToBase64(blob);
          lastClipboardPngSig = pngSignature(base64);
          lastClipboardText = '';
          session.sendClipboardPng(base64);
          showHudToast('Clipboard image synced');
          return;
        }
        if (item.types.includes('text/plain')) {
          const blob = await item.getType('text/plain');
          const text = await blob.text();
          if (text) {
            lastClipboardText = text;
            lastClipboardPngSig = '';
            session.sendClipboardText(text);
            showHudToast('Clipboard text synced');
            return;
          }
        }
      }
    } catch (_) {
      // Fall through to readText
    }
  }

  if (navigator.clipboard?.readText) {
    try {
      const text = await navigator.clipboard.readText();
      if (text && (explicit || text !== lastClipboardText)) {
        lastClipboardText = text;
        lastClipboardPngSig = '';
        session.sendClipboardText(text);
        if (explicit) showHudToast('Clipboard text synced');
      }
    } catch (_) {
      if (explicit) showHudToast('Clipboard read denied by browser');
    }
  }
}

function onWindowPaste(e) {
  if (!shouldGuardStageClipboardEvent(e.target)) return;
  e.preventDefault();

  const activePending = pendingPaste;
  pendingPaste = null;
  if (activePending?.fallbackTimer) {
    clearTimeout(activePending.fallbackTimer);
  }

  const combo = activePending?.combo || getHostClipboardCombo('paste', serverConfig.platform || 'macos');
  const token = activePending ? activePending.token : ++pasteToken;

  if (!form.enableClipboard) {
    sendRemotePasteCombo(combo);
    return;
  }

  // Extract clipboardData synchronously before the paste event finishes
  const dt = e.clipboardData;
  let pngBlob = null;
  if (dt?.items) {
    for (const item of dt.items) {
      if (item.type === 'image/png') {
        pngBlob = item.getAsFile();
        if (pngBlob) break;
      }
    }
  }
  const text = dt ? dt.getData('text/plain') : '';

  if (pngBlob) {
    blobToBase64(pngBlob)
      .then((base64) => syncAndTriggerRemotePaste(base64 ? { kind: 'png', base64 } : null, combo, token))
      .catch(() => {
        if (token === pasteToken) {
          sendRemotePasteCombo(combo);
        }
      });
    return;
  }

  void syncAndTriggerRemotePaste(text ? { kind: 'text', text } : null, combo, token);
}

function onWindowCopy(e) {
  if (!shouldGuardStageClipboardEvent(e.target)) return;
  e.preventDefault();

  if (pendingRemoteClipboardText && e.clipboardData?.setData) {
    try {
      e.clipboardData.setData('text/plain', pendingRemoteClipboardText);
      pendingRemoteClipboardText = null;
    } catch (_) {}
  }

  // If the browser intercepted Cmd/Ctrl+C or Edit -> Copy before keydown reached the stage,
  // synthesize the host platform copy shortcut (Ctrl+C on Windows/Linux, Cmd+C on macOS).
  if (inputHandler && !inputHandler.wasRecentCopyCut(160)) {
    const copyCombo = getHostClipboardCombo('copy', serverConfig.platform || 'macos');
    inputHandler.sendKeyCombo(copyCombo.modifierVks, copyCombo.keyVk, copyCombo.modifiersMask);
  }
}

function onWindowCut(e) {
  if (!shouldGuardStageClipboardEvent(e.target)) return;
  e.preventDefault();

  if (inputHandler && !inputHandler.wasRecentCopyCut(160)) {
    const cutCombo = getHostClipboardCombo('cut', serverConfig.platform || 'macos');
    inputHandler.sendKeyCombo(cutCombo.modifierVks, cutCombo.keyVk, cutCombo.modifiersMask);
  }
}

function onStageSelectOrDragStart(e) {
  if (!shouldGuardStageClipboardEvent(e.target)) return;
  if (stageRef.value && stageRef.value.contains(e.target) && !isHudElement(e.target)) {
    e.preventDefault();
  }
}

function onWindowPointerDown() {
  if (isStreaming.value && pendingRemoteClipboardText) {
    flushPendingRemoteClipboard();
  }
}

function onWindowFocus() {
  if (isStreaming.value && form.enableClipboard) {
    if (pendingRemoteClipboardText) {
      flushPendingRemoteClipboard();
    } else if (clipboardReadState === 'granted') {
      syncClipboardToHost(false);
    }
  }
  if (isStreaming.value && form.muteOnFocusLoss && videoRef.value) {
    videoRef.value.muted = Boolean(form.muteAudio);
  }
  if (isStreaming.value && form.keepAwake && !wakeLockSentinel) {
    acquireWakeLock();
  }
}

function onWindowBlur() {
  cancelPendingPaste();
  if (isStreaming.value && form.muteOnFocusLoss && videoRef.value) {
    videoRef.value.muted = true;
  }
}

async function acquireWakeLock() {
  if (!form.keepAwake || !isStreaming.value || isUnmounted || !navigator.wakeLock?.request) return;
  try {
    const sentinel = await navigator.wakeLock.request('screen');
    if (!isStreaming.value || !form.keepAwake || isUnmounted) {
      try {
        await sentinel.release();
      } catch (_) {}
      return;
    }
    wakeLockSentinel = sentinel;
    sentinel.addEventListener('release', () => {
      if (wakeLockSentinel === sentinel) {
        wakeLockSentinel = null;
      }
    });
  } catch (_) {}
}

async function releaseWakeLock() {
  if (wakeLockSentinel) {
    try {
      await wakeLockSentinel.release();
    } catch (_) {}
    wakeLockSentinel = null;
  }
}

async function startStream(opts = {}) {
  const isReconnect = Boolean(opts?.isReconnect);
  if (connecting.value || (!isReconnect && isStreaming.value)) {
    return { ok: false, error: 'Stream is already connecting' };
  }
  if (!isReconnect) {
    reconnectController.cancel();
    errorMsg.value = '';
    warningMsg.value = '';
    connectionLost.value = false;
    userInitiatedDisconnect = false;
  } else {
    warningMsg.value = '';
  }
  connecting.value = true;
  connectionState.value = 'connecting';

  syncWindowMetrics();
  const { width, height } = resolveDimensions();

  // Unlock video audio directly on user gesture
  if (videoRef.value) {
    videoRef.value.playsInline = true;
    videoRef.value.muted = Boolean(form.muteAudio);
    videoRef.value.volume = Math.max(0, Math.min(1, Number(form.volume) / 100));
  }

  const newSession = new WebRtcStreamSession({
    onStateChange: (state) => {
      if (session !== newSession) return;
      connectionState.value = state;
      if (state === 'connected') {
        connectionLost.value = false;
        reconnectController.onConnected();
      } else if (state === 'disconnected' && isStreaming.value && !userInitiatedDisconnect) {
        reconnectController.onDisconnected();
      } else if ((state === 'failed' || state === 'closed') && isStreaming.value && !userInitiatedDisconnect) {
        handleUnexpectedDisconnect(`WebRTC connection ${state}`);
      }
    },
    onChannelClose: (channelName) => {
      if (session !== newSession) return;
      if (channelName === 'control' && isStreaming.value && !userInitiatedDisconnect) {
        handleUnexpectedDisconnect('Control channel closed');
      }
    },
    onStats: (s) => {
      stats.fps = s.fps;
      stats.bitrateMbps = s.bitrateMbps || 0;
      stats.rttMs = s.rttMs;
      stats.decodeMs = s.decodeMs;
      stats.lossPct = s.lossPct;
      stats.jitterMs = s.jitterMs;
      stats.jitterBufferMs = s.jitterBufferMs || 0;
      stats.framesDropped = s.framesDropped || 0;
      stats.nackCount = s.nackCount || 0;
      stats.pliCount = s.pliCount || 0;
      stats.freezeCount = s.freezeCount || 0;
      stats.videoWidth = s.videoWidth || 0;
      stats.videoHeight = s.videoHeight || 0;
      stats.renderWidth = s.renderWidth || 0;
      stats.renderHeight = s.renderHeight || 0;
      stats.iceRoute = s.iceRoute || '';
      stats.localCandidateType = s.localCandidateType || '';
      stats.remoteCandidateType = s.remoteCandidateType || '';
      stats.iceProtocol = s.iceProtocol || '';
    },
    getRenderDimensions: () => (webglActive.value && webglRenderer ? webglRenderer.getRenderDimensions() : null),
    onClipboardText: handleIncomingClipboardText,
    onClipboardPng: handleIncomingClipboardPng,
    onResized: (msg) => {
      clearTimeout(scaleUpdateTimer);
      scaleUpdateTimer = null;
      const wasScaleUpdating = scaleUpdating.value;
      scaleUpdating.value = false;
      const prevScale = liveScale.value;
      const hasScale = typeof msg?.scale === 'number' && msg.scale >= 1.0 && msg.scale <= 2.0;
      if (msg?.ok) {
        adaptiveResState.scaled = false;
        if (negotiated.value) {
          const next = { ...negotiated.value };
          if (msg.width > 0 && msg.height > 0) {
            next.width = msg.width;
            next.height = msg.height;
          }
          if (hasScale) {
            next.scale = msg.scale;
          }
          negotiated.value = next;
        }
        if (hasScale) {
          const snapped = snapScaleOption(msg.scale);
          liveScale.value = snapped;
          form.scale = snapped;
        }
        const scaleChanged = hasScale && Math.abs(msg.scale - prevScale) >= 0.005;
        if (scaleChanged || wasScaleUpdating) {
          const w = msg.width || negotiated.value?.width || 0;
          const h = msg.height || negotiated.value?.height || 0;
          showHudToast(`HiDPI: ${formatScaleLabel(liveScale.value)}${w > 0 && h > 0 ? ` (${w}×${h})` : ''}`);
        } else if (msg.width > 0 && msg.height > 0) {
          showHudToast(`Resized: ${msg.width}×${msg.height}`);
        }
      } else {
        if (hasScale) {
          const snapped = snapScaleOption(msg.scale);
          liveScale.value = snapped;
          form.scale = snapped;
        }
        if (wasScaleUpdating) {
          showHudToast('HiDPI switch failed (virtual display off or multi-session)');
        }
      }
    },
    onBitrateChanged: (msg) => {
      if (msg?.bitrateKbps > 0) {
        liveBitrateMbps.value = Math.max(1, Math.round(msg.bitrateKbps / 1000));
        if (msg.reason) {
          abrPulse.value = true;
          clearTimeout(abrPulseTimer);
          abrPulseTimer = setTimeout(() => {
            abrPulse.value = false;
          }, 1200);
        }
      }
    },
    onAbrChanged: (msg) => {
      if (typeof msg?.enabled === 'boolean') {
        form.enableAbr = msg.enabled;
      }
    },
    onAdaptiveResolutionChanged: (msg) => {
      if (typeof msg?.enabled === 'boolean') {
        form.enableAdaptiveResolution = msg.enabled;
      }
      if (typeof msg?.scaled === 'boolean') {
        const wasScaled = adaptiveResState.scaled;
        adaptiveResState.scaled = msg.scaled;
        adaptiveResState.width = msg.width || 0;
        adaptiveResState.height = msg.height || 0;
        adaptiveResState.baseWidth = msg.baseWidth || 0;
        adaptiveResState.baseHeight = msg.baseHeight || 0;
        if (msg.scaled && msg.width > 0 && msg.height > 0 && msg.baseWidth > 0 && msg.baseHeight > 0) {
          showHudToast(
            t('play.adaptive_resolution_scaled', {
              w: msg.width,
              h: msg.height,
              bw: msg.baseWidth,
              bh: msg.baseHeight,
            }),
          );
        } else if (wasScaled && !msg.scaled && msg.width > 0 && msg.height > 0) {
          showHudToast(t('play.adaptive_resolution_restored', { w: msg.width, h: msg.height }));
        }
      }
    },
    onDisplaySwitched: (msg) => {
      if (typeof msg?.index === 'number') {
        activeDisplayIndex.value = msg.index;
        showHudToast(`Display #${msg.index + 1}`);
      }
    },
    onChannelReady: (label) => {
      if (session !== newSession) return;
      if (label === 'control') {
        cursorShapeCache.clear();
        localCursorCss.value = 'auto';
        if (serverConfig.capabilities.localCursor) {
          newSession.setCursorMode(
            effectiveCursorMode.value,
            effectiveCursorMode.value === CURSOR_MODE_LOCAL && localCursorSupported,
          );
        }
      }
    },
    onHostCursorChanged: (msg) => {
      if (typeof msg?.enabled === 'boolean') {
        hostCursorEnabled.value = msg.enabled;
      }
    },
    onCursorModeChanged: (msg) => {
      if (typeof msg?.hostCursor === 'boolean') {
        hostCursorEnabled.value = msg.hostCursor;
      }
      if (msg?.mode === CURSOR_MODE_REMOTE) {
        cursorShapeCache.clear();
        localCursorCss.value = 'auto';
      }
    },
    onCursorShape: (msg) => {
      if (session !== newSession || effectiveCursorMode.value !== CURSOR_MODE_LOCAL) return;
      const applied = cursorShapeCache.applyMessage(msg);
      if (applied) {
        localCursorCss.value = applied.cssValue;
      }
    },
    onAutoplayMuted: () => {
      form.muteAudio = true;
      showHudToast('Muted for autoplay — tap volume to unmute');
    },
    onWarning: (msg) => {
      warningMsg.value = msg;
    },
    onError: (msg) => {
      if (session !== newSession) return;
      if (isStreaming.value) {
        if (!userInitiatedDisconnect) {
          handleUnexpectedDisconnect(msg);
        }
        showHudToast(msg);
      } else {
        errorMsg.value = msg;
      }
    },
  });
  session = newSession;
  activeSession.value = newSession;

  try {
    // Refresh ephemeral TURN credentials when TURN is configured so long-open tabs never use expired tokens.
    let activeIceServers = serverConfig.iceServers;
    let activeHasTurn = serverConfig.hasTurnRelay;
    if (activeHasTurn) {
      try {
        const freshCfg = await fetchWebRtcConfig();
        if (Array.isArray(freshCfg?.iceServers)) {
          activeIceServers = freshCfg.iceServers;
          serverConfig.iceServers = activeIceServers;
          activeHasTurn = Boolean(freshCfg.hasTurnRelay);
          serverConfig.hasTurnRelay = activeHasTurn;
        }
      } catch (_) {
        // Fall back to cached ICE config if refresh fails transiently.
      }
    }

    if (isUnmounted || session !== newSession) return { ok: false, error: 'Session cancelled' };

    const bitrateMbps = Math.max(1, Math.min(150, Math.round(Number(form.bitrateMbps) || 20)));
    liveBitrateMbps.value = bitrateMbps;
    const result = await newSession.connect(
      {
        width,
        height,
        fps: form.fps,
        bitrateKbps: bitrateMbps * 1000,
        scale: serverConfig.capabilities.hidpiScale ? form.scale : 1.0,
        codec: form.codec,
        appid: form.appid,
        useVdd: serverConfig.capabilities.virtualDisplay ? Boolean(form.useVdd) : false,
        customScreenMode: serverConfig.capabilities.virtualDisplay ? form.customScreenMode : -1,
        enableMic: form.enableMic && serverConfig.micEnabled,
        enableClipboard: form.enableClipboard && serverConfig.clipboardEnabled,
        hostAudio: form.hostAudio,
        muteAudio: form.muteAudio,
        audioBitrateKbps: form.audioBitrateKbps,
        audioPacketDurationMs: form.audioPacketDurationMs,
        audioVbr: form.audioVbr,
        audioSilenceSuppression: form.audioSilenceSuppression,
        fullRange: form.fullRange,
        enableAbr: form.enableAbr,
        enableAdaptiveResolution: serverConfig.capabilities.adaptiveResolution && form.enableAdaptiveResolution,
        forceRelay: form.forceRelay && activeHasTurn,
        iceServers: activeIceServers,
        packetsize: form.packetsize,
        jitterMode: form.jitterMode,
      },
      videoRef.value
    );

    if (!result || isUnmounted || session !== newSession) {
      if (result && (isUnmounted || session !== newSession)) {
        await newSession.disconnect({ beacon: false, notifyServer: true }).catch(() => {});
      }
      return { ok: false, error: 'Session cancelled' };
    }
    negotiated.value = result.negotiated;
    liveScale.value = snapScaleOption(result.negotiated?.scale ?? form.scale);
    scaleUpdating.value = false;
    isStreaming.value = true;
    connectionLost.value = false;
    if (!isReconnect) {
      closeActiveDrawer('hud', { restoreFocus: false });
      hudState.value =
        form.hudMode === 'icon'
          ? 'icon'
          : form.hudMode === 'collapsed'
            ? 'compact'
            : 'expanded';
    }
    hasActiveMic.value = newSession.hasMic();
    micMuted.value = false;
    hudKeysOpen.value = false;
    if (form.keepAwake) {
      acquireWakeLock();
    }

    await nextTick();
    if (isUnmounted || session !== newSession || !isStreaming.value) {
      return { ok: false, error: 'Session cancelled' };
    }
    if (typeof window !== 'undefined') {
      window.scrollTo(0, 0);
    }
    viewport.scale = 1;
    viewport.panX = 0;
    viewport.panY = 0;
    keyboardLiftY.value = 0;
    syncWindowMetrics();
    baselineViewportHeight = Math.max(window.innerHeight, Math.round(window.visualViewport?.height || 0));
    clampHudPosition();
    stageRef.value?.focus();
    await newSession.ensureVideoPlayback();
    if (isUnmounted || session !== newSession || !isStreaming.value) {
      return { ok: false, error: 'Session cancelled' };
    }
    startRendererIfNeeded();

    inputHandler = new StreamInputHandler({
      targetEl: stageRef.value,
      videoEl: videoRef.value,
      session: newSession,
      isHudElement,
      onPointerLockChange: (locked) => {
        isPointerLocked.value = locked;
      },
      onRequestPointerLock: () => {
        togglePointerLock();
      },
      onShortcut: handleShortcut,
      onPasteShortcut: handlePasteShortcut,
      onCancelPaste: cancelPendingPaste,
      onTouchAnchor: (pt) => {
        if (pt && Number.isFinite(pt.y)) {
          lastTouchAnchorY = pt.y;
        }
      },
      onTouchFeedback: pushTouchRipple,
      onViewportGesture: handleViewportGesture,
      getViewportScale: () => viewport.scale,
      options: {
        mouseMode: form.mouseMode,
        reverseScroll: form.reverseScroll,
        swapCtrlMeta: form.swapCtrlMeta,
        swapMouseButtons: form.swapMouseButtons,
        touchMode: form.touchMode,
        trackpadSensitivity: form.trackpadSensitivity,
        enableGamepad: form.enableGamepad,
        swapGamepadButtons: form.swapGamepadButtons,
      },
    });
    inputHandler.attach();

    if (!isReconnect && form.displayMode === 'fullscreen' && !document.fullscreenElement) {
      toggleFullscreen();
    } else if (form.captureShortcuts === 'always' && navigator.keyboard?.lock) {
      navigator.keyboard.lock().catch(() => {});
    }
    return { ok: true };
  } catch (err) {
    const msg = err?.message || 'Failed to establish WebRTC session';
    if (session === newSession && !isUnmounted) {
      if (isReconnect) {
        await cleanupLocalSession({ beacon: false, notifyServer: false, keepStage: true });
      } else {
        errorMsg.value = msg;
        await cleanupLocalSession({ notifyServer: false });
      }
    }
    return { ok: false, error: msg };
  } finally {
    connecting.value = false;
  }
}

function stopRenderer() {
  if (webglRenderer) {
    webglRenderer.stop();
    webglRenderer = null;
  }
  webglActive.value = false;
}

function startRendererIfNeeded() {
  stopRenderer();
  if (form.rendererMode !== 'webgl' || !videoRef.value || !canvasRef.value) {
    return;
  }
  const renderer = new WebGlVideoRenderer({
    videoEl: videoRef.value,
    canvasEl: canvasRef.value,
    sharpness: form.sharpness,
    onFallback: (reason) => {
      webglActive.value = false;
      webglRenderer = null;
      showHudToast(`Fallback to Native <video>: ${reason}`);
    },
  });
  if (renderer.start()) {
    webglRenderer = renderer;
    webglActive.value = true;
  }
}

function toggleScaleMode() {
  form.scaleMode = form.scaleMode === 'native' ? 'fit' : 'native';
  showHudToast(form.scaleMode === 'native' ? '1:1 Native Pixels' : 'Fit Window');
  nextTick(() => {
    if (webglRenderer) {
      webglRenderer.syncSize();
      webglRenderer.renderOnce();
    }
  });
}

function toggleRenderer() {
  form.rendererMode = form.rendererMode === 'webgl' ? 'native' : 'webgl';
  if (form.rendererMode === 'webgl') {
    startRendererIfNeeded();
    showHudToast(webglActive.value ? 'Renderer: WebGL2 Crisp' : 'WebGL2 unavailable');
  } else {
    stopRenderer();
    showHudToast('Renderer: Native <video>');
  }
}

function toggleAudioMute() {
  form.muteAudio = !form.muteAudio;
  if (videoRef.value) {
    videoRef.value.muted = form.muteAudio;
  }
  showHudToast(form.muteAudio ? 'Audio Muted' : 'Audio Unmuted');
}

function onVolumeChange() {
  if (videoRef.value) {
    videoRef.value.volume = Math.max(0, Math.min(1, Number(form.volume) / 100));
    if (form.volume > 0 && form.muteAudio) {
      form.muteAudio = false;
      videoRef.value.muted = false;
    }
  }
}

function toggleMicMute() {
  if (!session) return;
  micMuted.value = !micMuted.value;
  session.setMicMuted(micMuted.value);
  showHudToast(micMuted.value ? 'Mic Muted' : 'Mic Live');
}

function restoreStageFocusAfterDrawerClose() {
  if (!isStreaming.value) return;
  if (document.activeElement instanceof HTMLElement && isEditableElement(document.activeElement)) {
    document.activeElement.blur();
  }
  stageRef.value?.focus({ preventScroll: true });
}

function setActiveDrawer(next, { restoreFocus = true } = {}) {
  const prev = activeDrawer.value;
  if (prev === next) return;
  activeDrawer.value = next;
  releaseAllSessionInputs();
  if (next === null && restoreFocus) {
    restoreStageFocusAfterDrawerClose();
  }
}

function toggleActiveDrawer(name) {
  setActiveDrawer(activeDrawer.value === name ? null : name);
}

function closeActiveDrawer(onlyName = null, opts = {}) {
  if (activeDrawer.value === null) return;
  if (onlyName && activeDrawer.value !== onlyName) return;
  setActiveDrawer(null, opts);
}

function toggleDrawer() {
  toggleActiveDrawer('settings');
}

function closeDrawer() {
  closeActiveDrawer('settings');
}

function toggleFileDrawer() {
  toggleActiveDrawer('files');
}

function openHudCustomizer() {
  setActiveDrawer('hud');
}

function toggleHudCustomizer() {
  toggleActiveDrawer('hud');
}

function closeHudCustomizer() {
  closeActiveDrawer('hud');
}

function closeFileDrawer() {
  closeActiveDrawer('files');
}

function hasDraggedFilesEvent(e) {
  const types = e.dataTransfer?.types;
  if (!types) return false;
  return Array.from(types).includes('Files');
}

function onStageDragEnter(e) {
  if (!hasDraggedFilesEvent(e)) return;
  stageDragDepth += 1;
  stageDragActive.value = true;
}

function onStageDragOver(e) {
  if (!hasDraggedFilesEvent(e)) return;
  if (e.dataTransfer) {
    e.dataTransfer.dropEffect = 'copy';
  }
  stageDragActive.value = true;
}

function onStageDragLeave(e) {
  if (!hasDraggedFilesEvent(e)) return;
  stageDragDepth = Math.max(0, stageDragDepth - 1);
  if (stageDragDepth === 0) {
    stageDragActive.value = false;
  }
}

function onStageDrop(e) {
  stageDragDepth = 0;
  stageDragActive.value = false;
  const files = e.dataTransfer?.files;
  if (files && files.length > 0) {
    fileDrawerRef.value?.enqueueFiles(files);
  }
}

function commitLiveBitrate() {
  const mbps = Math.max(1, Math.min(150, Math.round(Number(liveBitrateMbps.value) || 20)));
  liveBitrateMbps.value = mbps;
  form.bitrateMbps = mbps;
  if (session?.setBitrate(mbps * 1000)) {
    showHudToast(`Bitrate: ${mbps} Mbps`);
  }
}

function toggleLiveAbr(enabled) {
  form.enableAbr = Boolean(enabled);
  if (session?.setAbr(form.enableAbr)) {
    showHudToast(`ABR: ${form.enableAbr ? 'ON' : 'OFF'}`);
  }
}

function toggleLiveAdaptiveResolution(enabled) {
  form.enableAdaptiveResolution = Boolean(enabled);
  if (session?.setAdaptiveResolution(form.enableAdaptiveResolution)) {
    showHudToast(`${t('play.adaptive_resolution_chip')}: ${form.enableAdaptiveResolution ? 'ON' : 'OFF'}`);
  }
}

function fitWindowNow() {
  if (!session) return;
  const target = windowResolution.value;
  if (session.requestResize(target.width, target.height)) {
    showHudToast(`Resizing to ${target.width}×${target.height}...`);
  }
}

function selectLiveScale(nextScale) {
  if (!session || scaleUpdating.value) return;
  const target = Number(nextScale);
  if (!Number.isFinite(target) || target < 1.0 || target > 2.0) return;
  if (Math.abs(target - liveScale.value) < 0.005) return;
  scaleUpdating.value = true;
  clearTimeout(scaleUpdateTimer);
  scaleUpdateTimer = setTimeout(() => {
    scaleUpdating.value = false;
  }, 8000);
  if (session.setScale(target)) {
    showHudToast(`HiDPI: ${formatScaleLabel(target)}...`);
  } else {
    clearTimeout(scaleUpdateTimer);
    scaleUpdateTimer = null;
    scaleUpdating.value = false;
  }
}

function onSharpnessChange() {
  if (webglRenderer) {
    webglRenderer.setSharpness(form.sharpness);
  }
}

function switchHostDisplay(idx) {
  if (session?.switchDisplay(idx)) {
    activeDisplayIndex.value = idx;
    showHudToast(`Switching to Display #${idx + 1}...`);
  }
}

function toggleHostCursor() {
  const next = !hostCursorEnabled.value;
  hostCursorEnabled.value = next;
  session?.setHostCursor(next);
}

function selectCursorMode(mode) {
  if (!serverConfig.capabilities.localCursor) return;
  const next = normalizeCursorMode(mode);
  form.cursorMode = next;
  if (next === CURSOR_MODE_LOCAL && (form.mouseMode === 'gaming' || isPointerLocked.value)) {
    showHudToast(t('play.cursor_gaming_locked_hint'));
    return;
  }
  if (next === CURSOR_MODE_LOCAL && !localCursorSupported) {
    showHudToast(t('play.cursor_local_touch_hint'));
    return;
  }
  showHudToast(next === CURSOR_MODE_LOCAL ? t('play.cursor_local') : t('play.cursor_remote'));
}

watch(effectiveCursorMode, (next) => {
  if (next !== CURSOR_MODE_LOCAL) {
    cursorShapeCache.clear();
    localCursorCss.value = 'auto';
  }
  if (isStreaming.value && session && serverConfig.capabilities.localCursor) {
    session.setCursorMode(next, next === CURSOR_MODE_LOCAL && localCursorSupported);
  }
});

function toggleTouchMode() {
  if (form.touchMode === 'ios') {
    form.touchMode = 'trackpad';
    showHudToast('Mouse / Trackpad Mode');
  } else if (form.touchMode === 'trackpad') {
    form.touchMode = 'direct';
    showHudToast('Direct Click / Drag Mode');
  } else {
    form.touchMode = 'ios';
    showHudToast('iOS Native Touch Mode');
  }
}

function holdMouse(btn, down) {
  inputHandler?.setMouseButton(btn, down);
}

const STICKY_MOD_VKS = {
  cmd: 0x5b,
  ctrl: 0xa2,
  alt: 0xa4,
  shift: 0xa0,
};

function resetStickyMods() {
  stickyMods.cmd = false;
  stickyMods.ctrl = false;
  stickyMods.alt = false;
  stickyMods.shift = false;
}

function releaseStickyModsOnly() {
  for (const [name, vk] of Object.entries(STICKY_MOD_VKS)) {
    if (stickyMods[name]) {
      stickyMods[name] = false;
      inputHandler?.setVirtualModifier(vk, false);
    }
  }
}

function releaseAllSessionInputs() {
  inputHandler?.releaseAllInputs();
  resetStickyMods();
}

function toggleStickyMod(name, vk) {
  stickyMods[name] = !stickyMods[name];
  inputHandler?.setVirtualModifier(vk, stickyMods[name]);
}

function tapKey(vk) {
  inputHandler?.sendKeyTap(vk, 0);
}

function sendMacCombo(modVks, keyVk, mask) {
  inputHandler?.sendKeyCombo(modVks, keyVk, mask);
}

watch(
  customButtonsState,
  () => {
    saveCustomButtonsState(customButtonsState);
  },
  { deep: true }
);

function toggleCustomButtons() {
  customButtonsState.enabled = !customButtonsState.enabled;
  if (!customButtonsState.enabled) {
    customButtonsEditing.value = false;
    customOverlayRef.value?.releaseAllVirtualInputs();
  }
}

function toggleCustomButtonsEdit() {
  if (!customButtonsEditing.value) {
    customButtonsState.enabled = true;
    closeActiveDrawer(null, { restoreFocus: false });
    customButtonsEditing.value = true;
  } else {
    customButtonsEditing.value = false;
  }
}

function openCustomButtonsEditFromDrawer() {
  customButtonsState.enabled = true;
  closeActiveDrawer(null, { restoreFocus: false });
  customButtonsEditing.value = true;
}

async function openCustomProfileManagerFromDrawer() {
  customButtonsState.enabled = true;
  closeActiveDrawer(null, { restoreFocus: false });
  await nextTick();
  customOverlayRef.value?.openProfileManager?.();
}

async function openCustomTransferFromDrawer(mode = 'export') {
  customButtonsState.enabled = true;
  closeActiveDrawer(null, { restoreFocus: false });
  await nextTick();
  customOverlayRef.value?.openTransferDialog?.(mode);
}

function selectCustomProfile(profileId) {
  customButtonsState.activeProfileId = profileId;
  if (!customButtonsState.enabled) {
    customButtonsState.enabled = true;
  }
}

function handleCustomKbAnchorUpdate(anchor) {
  if (!softKeyboardOpen.value || !anchor || !Number.isFinite(anchor.y)) return;
  keyboardAnchorY = anchor.y;
  updateKeyboardLift(false);
}

function handleCustomClientAction(payload) {
  const action = typeof payload === 'string' ? payload : payload?.action;
  const anchor = typeof payload === 'object' ? payload?.anchor : null;
  switch (action) {
    case 'soft_keyboard':
      toggleSoftKeyboard(anchor);
      break;
    case 'touch_mode':
      toggleTouchMode();
      break;
    case 'clipboard_sync':
      syncClipboardToHost(true);
      break;
    case 'reset_zoom':
      resetViewportZoom();
      break;
    case 'fullscreen':
      toggleFullscreen();
      break;
    case 'quick_settings':
      toggleDrawer();
      break;
    case 'pointer_lock':
      togglePointerLock();
      break;
    default:
      break;
  }
}

function clampViewportPan(scale, panX, panY) {
  const w = window.innerWidth || 1;
  const h = baselineViewportHeight || window.innerHeight || 1;
  const maxX = Math.max(0, (w * (scale - 1)) / 2);
  const maxY = Math.max(0, (h * (scale - 1)) / 2);
  return {
    panX: Math.max(-maxX, Math.min(maxX, panX)),
    panY: Math.max(-maxY, Math.min(maxY, panY)),
  };
}

function handleViewportGesture({ scaleFactor = 1, panDx = 0, panDy = 0, cx = 0, cy = 0 }) {
  isPinchingViewport.value = true;
  clearTimeout(pinchResetTimer);
  pinchResetTimer = setTimeout(() => {
    isPinchingViewport.value = false;
  }, 160);

  const prevScale = viewport.scale;
  const nextScale = Math.max(1.0, Math.min(4.0, prevScale * scaleFactor));
  if (nextScale <= 1.02) {
    viewport.scale = 1;
    viewport.panX = 0;
    viewport.panY = 0;
    return;
  }

  const centerX = (window.innerWidth || 1) / 2;
  const centerY = (baselineViewportHeight || window.innerHeight || 1) / 2;
  const ratio = nextScale / prevScale;
  const relX = cx - centerX;
  const relY = cy - centerY;
  const rawPanX = relX - (relX - viewport.panX) * ratio + panDx;
  const rawPanY = relY - (relY - viewport.panY) * ratio + panDy;
  const clamped = clampViewportPan(nextScale, rawPanX, rawPanY);
  viewport.scale = nextScale;
  viewport.panX = clamped.panX;
  viewport.panY = clamped.panY;
}

function resetViewportZoom() {
  viewport.scale = 1;
  viewport.panX = 0;
  viewport.panY = 0;
  showHudToast('Zoom: 1.0×');
}

function updateKeyboardLift(allowFallback = false) {
  clearTimeout(kbFallbackTimer);
  if (!softKeyboardOpen.value || !isStreaming.value) {
    keyboardLiftY.value = 0;
    return;
  }

  const vv = typeof window !== 'undefined' ? window.visualViewport : null;
  const layoutH = window.innerHeight;
  const vvH = vv ? vv.height : layoutH;
  const vvTop = vv ? vv.offsetTop : 0;
  const fullH = Math.max(baselineViewportHeight, layoutH, vvH + vvTop);
  const measuredKb = Math.max(0, fullH - (vvH + vvTop));

  if (!form.keyboardLift) {
    keyboardLiftY.value = 0;
    return;
  }

  let effectiveKbH = measuredKb;
  if (effectiveKbH < 80) {
    if (!allowFallback) {
      kbFallbackTimer = setTimeout(() => updateKeyboardLift(true), 260);
      return;
    }
    effectiveKbH = Math.round(fullH * 0.36);
  }

  const visibleBottom = vv && measuredKb >= 80 ? Math.round(vvTop + vvH) : Math.max(80, fullH - effectiveKbH);
  const safeBottom = Math.max(80, visibleBottom - 10);
  const anchorY = Number.isFinite(keyboardAnchorY) ? keyboardAnchorY : Math.round(fullH * 0.5);

  if (anchorY > safeBottom) {
    const needed = anchorY - safeBottom;
    const maxLift = Math.max(0, effectiveKbH);
    keyboardLiftY.value = -Math.min(needed, maxLift);
  } else {
    keyboardLiftY.value = 0;
  }
}

function onVisualViewportChange() {
  const vv = typeof window !== 'undefined' ? window.visualViewport : null;
  const widthChanged = Math.abs(window.innerWidth - windowSize.width) > 40;
  if (widthChanged) {
    windowSize.width = window.innerWidth;
    windowSize.height = window.innerHeight;
    windowSize.dpr = window.devicePixelRatio || 1;
    baselineViewportHeight = Math.max(window.innerHeight, Math.round(vv?.height || 0));
    clampHudPosition();
  } else if (!softKeyboardOpen.value && vv && vv.height > 0) {
    baselineViewportHeight = Math.max(window.innerHeight, Math.round(vv.height));
  }
  updateKeyboardLift(false);
}

function resetSoftKbSentinel() {
  const el = softKeyboardRef.value;
  if (!el) return;
  el.value = ' ';
  try {
    el.setSelectionRange(1, 1);
  } catch (_) {}
}

function toggleSoftKeyboard(anchor = null) {
  const el = softKeyboardRef.value;
  if (!el) return;
  if (document.activeElement === el) {
    el.blur();
    stageRef.value?.focus();
    return;
  }
  const vvH = window.visualViewport?.height || window.innerHeight;
  if (!softKeyboardOpen.value) {
    baselineViewportHeight = Math.max(window.innerHeight, Math.round(vvH));
  }
  const hasValidAnchor = anchor && !(anchor instanceof Event) && Number.isFinite(anchor.y);
  keyboardAnchorY = hasValidAnchor ? anchor.y : lastTouchAnchorY;
  resetSoftKbSentinel();
  el.focus({ preventScroll: true });
}

function onSoftKbFocus() {
  softKeyboardOpen.value = true;
  softKbComposing = false;
  resetSoftKbSentinel();
  updateKeyboardLift(false);
}

function onSoftKbBlur() {
  softKeyboardOpen.value = false;
  softKbComposing = false;
  clearTimeout(kbFallbackTimer);
  keyboardLiftY.value = 0;
}

function onSoftKbCompositionStart() {
  softKbComposing = true;
}

function onSoftKbCompositionEnd(e) {
  softKbComposing = false;
  if (e.data && inputHandler) {
    inputHandler.sendText(e.data);
  }
  resetSoftKbSentinel();
}

function onSoftKbInput(e) {
  if (softKbComposing || e.isComposing || !inputHandler) return;
  const el = softKeyboardRef.value;
  const val = el ? el.value : '';
  if (e.inputType === 'deleteContentBackward' || val.length === 0) {
    inputHandler.sendKeyTap(0x08, 0);
    resetSoftKbSentinel();
    return;
  }
  if (e.inputType === 'insertLineBreak' || e.inputType === 'insertParagraph') {
    inputHandler.sendKeyTap(0x0d, 0);
    resetSoftKbSentinel();
    return;
  }
  const inserted = val.startsWith(' ') ? val.slice(1) : (e.data || val);
  if (inserted) {
    inputHandler.sendText(inserted);
  }
  resetSoftKbSentinel();
}

function onSoftKbKeyDown(e) {
  if (softKbComposing || e.isComposing || !inputHandler) return;
  if (e.key === 'Enter') {
    e.preventDefault();
    inputHandler.sendKeyTap(0x0d, 0);
  } else if (e.key === 'Tab') {
    e.preventDefault();
    inputHandler.sendKeyTap(0x09, 0);
  } else if (e.key === 'Escape') {
    e.preventDefault();
    inputHandler.sendKeyTap(0x1b, 0);
    softKeyboardRef.value?.blur();
  }
}

function handleShortcut(action, payload = null) {
  if (action === 'quit') {
    disconnectStream();
  } else if (action === 'stats') {
    showPerfOverlay.value = !showPerfOverlay.value;
    showHudToast(showPerfOverlay.value ? 'Perf Overlay: ON' : 'Perf Overlay: OFF');
  } else if (action === 'pointer_lock') {
    togglePointerLock();
  } else if (action === 'fullscreen') {
    toggleFullscreen();
  } else if (action === 'mouse_mode') {
    form.mouseMode = form.mouseMode === 'gaming' ? 'desktop' : 'gaming';
    showHudToast(`Mouse: ${form.mouseMode === 'gaming' ? 'Gaming' : 'Desktop'}`);
  } else if (action === 'drawer') {
    toggleDrawer();
  } else if (action === 'soft_keyboard') {
    toggleSoftKeyboard(payload);
  }
}

function handleUnexpectedDisconnect(reason = '') {
  connectionLost.value = true;
  releaseAllSessionInputs();
  reconnectController.onConnectionLost(reason);
}

function handleForegroundHealthyResume() {
  if (!isStreaming.value || !session) return;
  session.ensureVideoPlayback();
  session.requestIdr();
  startRendererIfNeeded();
  if (form.keepAwake && !wakeLockSentinel) {
    acquireWakeLock();
  }
  if (form.enableClipboard) {
    if (pendingRemoteClipboardText) {
      flushPendingRemoteClipboard();
    } else if (clipboardReadState === 'granted') {
      syncClipboardToHost(false);
    }
  }
}

async function performReconnectAttempt() {
  connectionLost.value = true;
  await cleanupLocalSession({ beacon: true, notifyServer: true, keepStage: true });
  if (isUnmounted || userInitiatedDisconnect || !isStreaming.value) {
    return { ok: false, error: 'Reconnect cancelled' };
  }
  return startStream({ isReconnect: true });
}

const reconnectController = new ReconnectController({
  isEnabled: () => Boolean(form.autoReconnect),
  shouldReconnect: () => isStreaming.value && !userInitiatedDisconnect && !isUnmounted,
  isHidden: () => typeof document !== 'undefined' && document.visibilityState === 'hidden',
  isOnline: () => (typeof navigator !== 'undefined' && typeof navigator.onLine === 'boolean' ? navigator.onLine : true),
  getHealth: () => (session ? session.getConnectionHealth() : 'closed'),
  doReconnect: () => performReconnectAttempt(),
  onResumeHealthy: () => handleForegroundHealthyResume(),
  onStateChange: (snap) => {
    reconnectState.status = snap.status;
    reconnectState.attempt = snap.attempt;
    reconnectState.maxAttempts = snap.maxAttempts;
    reconnectState.countdownSec = snap.countdownSec;
    reconnectState.lastError = snap.lastError;
    reconnecting.value = snap.status === 'attempting';
  },
});

async function reconnectStream() {
  if (reconnecting.value) return;
  if (isStreaming.value && !userInitiatedDisconnect) {
    reconnectController.triggerManualReconnect();
    return;
  }
  await startStream();
}

async function cleanupLocalSession({ beacon = false, notifyServer = true, keepStage = false } = {}) {
  clearTimeout(resizeTimer);
  resizeTimer = null;
  clearTimeout(orientationTimer);
  orientationTimer = null;
  clearTimeout(scaleUpdateTimer);
  scaleUpdateTimer = null;
  scaleUpdating.value = false;
  cancelPendingPaste();
  pendingRemoteClipboardText = null;
  releaseWakeLock();
  stopRenderer();
  if (inputHandler) {
    inputHandler.detach();
    inputHandler = null;
  }
  customButtonsEditing.value = false;
  customOverlayRef.value?.releaseAllVirtualInputs();
  cursorShapeCache.clear();
  localCursorCss.value = 'auto';
  adaptiveResState.scaled = false;
  adaptiveResState.width = 0;
  adaptiveResState.height = 0;
  adaptiveResState.baseWidth = 0;
  adaptiveResState.baseHeight = 0;
  if (session) {
    const active = session;
    session = null;
    activeSession.value = null;
    await active.disconnect({ beacon, notifyServer });
  }
  if (!keepStage && document.fullscreenElement) {
    try {
      await document.exitFullscreen();
    } catch (_) {}
  }
  if (!keepStage && navigator.keyboard?.unlock) {
    try {
      navigator.keyboard.unlock();
    } catch (_) {}
  }
  if (!keepStage) {
    isStreaming.value = false;
    connectionLost.value = false;
    if (activeDrawer.value !== 'files') {
      activeDrawer.value = null;
    }
    isFullscreen.value = false;
  } else {
    connectionLost.value = true;
  }
  hudKeysOpen.value = false;
  softKeyboardOpen.value = false;
  softKeyboardRef.value?.blur();
  clearTimeout(kbFallbackTimer);
  clearTimeout(pinchResetTimer);
  keyboardLiftY.value = 0;
  viewport.scale = 1;
  viewport.panX = 0;
  viewport.panY = 0;
  stickyMods.cmd = false;
  stickyMods.ctrl = false;
  stickyMods.alt = false;
  stickyMods.shift = false;
  hasActiveMic.value = false;
  micMuted.value = false;
  isPointerLocked.value = false;
  negotiated.value = null;
  connectionState.value = keepStage ? 'connecting' : 'new';
  stats.fps = 0;
  stats.bitrateMbps = 0;
  stats.rttMs = 0;
  stats.decodeMs = 0;
  stats.lossPct = 0;
  stats.jitterMs = 0;
  stats.jitterBufferMs = 0;
  stats.framesDropped = 0;
  stats.nackCount = 0;
  stats.pliCount = 0;
  stats.freezeCount = 0;
  stats.videoWidth = 0;
  stats.videoHeight = 0;
  stats.renderWidth = 0;
  stats.renderHeight = 0;
}

async function disconnectStream() {
  userInitiatedDisconnect = true;
  reconnectController.cancel();
  await cleanupLocalSession({ beacon: false, notifyServer: true });
}

async function toggleFullscreen() {
  const targetEl = playRootRef.value || stageRef.value;
  if (!targetEl) return;
  try {
    if (!document.fullscreenElement) {
      await targetEl.requestFullscreen();
      if (form.captureShortcuts !== 'never' && navigator.keyboard?.lock) {
        navigator.keyboard.lock().catch(() => {});
      }
    } else {
      await document.exitFullscreen();
      if (form.captureShortcuts !== 'always' && navigator.keyboard?.unlock) {
        navigator.keyboard.unlock();
      }
    }
  } catch (err) {
    showHudToast('Fullscreen unavailable');
  }
}

async function togglePointerLock() {
  if (!stageRef.value) return;
  if (document.pointerLockElement === stageRef.value) {
    document.exitPointerLock();
    return;
  }
  try {
    const maybePromise = stageRef.value.requestPointerLock({ unadjustedMovement: true });
    if (maybePromise && typeof maybePromise.catch === 'function') {
      await maybePromise.catch(() => stageRef.value.requestPointerLock());
    }
  } catch (_) {
    try {
      stageRef.value.requestPointerLock();
    } catch (__) {
      showHudToast('Pointer lock unavailable');
    }
  }
}

function requestIdr() {
  if (session?.requestIdr()) {
    showHudToast('Keyframe requested');
  }
}

function onFullscreenChange() {
  isFullscreen.value = Boolean(document.fullscreenElement);
  if (isFullscreen.value) {
    if (isStreaming.value && form.captureShortcuts !== 'never' && navigator.keyboard?.lock) {
      navigator.keyboard.lock().catch(() => {});
    }
  } else {
    releaseAllSessionInputs();
    if (navigator.keyboard?.unlock) {
      try {
        navigator.keyboard.unlock();
      } catch (_) {}
    }
  }
}

function onResize() {
  if (softKeyboardOpen.value) {
    const widthChanged = Math.abs(window.innerWidth - windowSize.width) > 40;
    if (widthChanged) {
      syncWindowMetrics();
      baselineViewportHeight = Math.max(window.innerHeight, Math.round(window.visualViewport?.height || 0));
      clampHudPosition();
      if (webglRenderer) {
        webglRenderer.syncSize();
        webglRenderer.renderOnce();
      }
    }
    updateKeyboardLift(false);
    return;
  }
  syncWindowMetrics();
  baselineViewportHeight = Math.max(window.innerHeight, Math.round(window.visualViewport?.height || 0));
  clampHudPosition();
  if (webglRenderer) {
    webglRenderer.syncSize();
    webglRenderer.renderOnce();
  }
  if (isStreaming.value && form.dynamicResize && session) {
    clearTimeout(resizeTimer);
    resizeTimer = setTimeout(() => {
      if (!isStreaming.value || !session || !form.dynamicResize || softKeyboardOpen.value) return;
      syncWindowMetrics();
      const target = windowResolution.value;
      const curW = negotiated.value?.width || stats.videoWidth || 0;
      const curH = negotiated.value?.height || stats.videoHeight || 0;
      if (Math.abs(target.width - curW) >= 4 || Math.abs(target.height - curH) >= 4) {
        session.requestResize(target.width, target.height);
      }
    }, 650);
  }
}

function onOrientationChange() {
  onResize();
  clearTimeout(orientationTimer);
  orientationTimer = setTimeout(() => {
    if (isUnmounted) return;
    if (isStreaming.value && typeof window !== 'undefined') {
      window.scrollTo(0, 0);
    }
    onResize();
    if (isStreaming.value && session) {
      session.ensureVideoPlayback();
    }
  }, 220);
}

function onPageUnload() {
  releaseWakeLock();
  stopRenderer();
  if (session) {
    customOverlayRef.value?.releaseAllVirtualInputs();
    inputHandler?.detach();
    inputHandler = null;
    session.disconnect({ beacon: true, notifyServer: true });
    session = null;
    activeSession.value = null;
  }
}

function onPageHide() {
  const shouldResumeOnReturn = isStreaming.value && !userInitiatedDisconnect && !isUnmounted;
  onPageUnload();
  if (shouldResumeOnReturn) {
    connectionLost.value = true;
    connectionState.value = 'closed';
    reconnectController.markPendingForegroundReconnect();
  }
}

function onPageShow() {
  if (typeof document === 'undefined' || document.visibilityState !== 'hidden') {
    reconnectController.onForegroundResume();
  }
}

function onVisibilityChange() {
  if (typeof document === 'undefined') return;
  if (document.visibilityState === 'hidden') {
    if (isStreaming.value) {
      releaseAllSessionInputs();
    }
    reconnectController.onVisibilityHidden();
  } else {
    reconnectController.onForegroundResume();
  }
}

function onNetworkOnline() {
  reconnectController.onOnline();
}

function onNetworkOffline() {
  reconnectController.onOffline();
}

watch(hudKeysOpen, () => {
  nextTick(() => {
    clampHudPosition();
  });
});

onMounted(() => {
  loadSavedSettings();
  loadHudPosition();
  loadConfig();
  initClipboardPermissionMonitor();
  window.addEventListener('resize', onResize);
  window.addEventListener('orientationchange', onOrientationChange);
  window.visualViewport?.addEventListener('resize', onVisualViewportChange);
  window.visualViewport?.addEventListener('scroll', onVisualViewportChange);
  window.addEventListener('beforeunload', onPageUnload);
  window.addEventListener('pagehide', onPageHide);
  window.addEventListener('pageshow', onPageShow);
  window.addEventListener('online', onNetworkOnline);
  window.addEventListener('offline', onNetworkOffline);
  document.addEventListener('visibilitychange', onVisibilityChange);
  window.addEventListener('focus', onWindowFocus);
  window.addEventListener('blur', onWindowBlur);
  window.addEventListener('pointerdown', onWindowPointerDown, { capture: true });
  document.addEventListener('copy', onWindowCopy);
  document.addEventListener('cut', onWindowCut);
  document.addEventListener('paste', onWindowPaste);
  document.addEventListener('selectstart', onStageSelectOrDragStart);
  document.addEventListener('dragstart', onStageSelectOrDragStart);
  document.addEventListener('fullscreenchange', onFullscreenChange);
});

onBeforeUnmount(() => {
  isUnmounted = true;
  reconnectController.destroy();
  cancelPendingPaste();
  if (clipboardPermissionStatus) {
    clipboardPermissionStatus.onchange = null;
    clipboardPermissionStatus = null;
  }
  clearTimeout(toastTimer);
  clearTimeout(resizeTimer);
  clearTimeout(orientationTimer);
  clearTimeout(scaleUpdateTimer);
  clearTimeout(kbFallbackTimer);
  clearTimeout(pinchResetTimer);
  clearTimeout(abrPulseTimer);
  detachHudDragListeners();
  hudDragSession = null;
  hudDragging.value = false;
  applyStreamingDocumentChrome(false);
  window.removeEventListener('resize', onResize);
  window.removeEventListener('orientationchange', onOrientationChange);
  window.visualViewport?.removeEventListener('resize', onVisualViewportChange);
  window.visualViewport?.removeEventListener('scroll', onVisualViewportChange);
  window.removeEventListener('beforeunload', onPageUnload);
  window.removeEventListener('pagehide', onPageHide);
  window.removeEventListener('pageshow', onPageShow);
  window.removeEventListener('online', onNetworkOnline);
  window.removeEventListener('offline', onNetworkOffline);
  document.removeEventListener('visibilitychange', onVisibilityChange);
  window.removeEventListener('focus', onWindowFocus);
  window.removeEventListener('blur', onWindowBlur);
  window.removeEventListener('pointerdown', onWindowPointerDown, { capture: true });
  document.removeEventListener('copy', onWindowCopy);
  document.removeEventListener('cut', onWindowCut);
  document.removeEventListener('paste', onWindowPaste);
  document.removeEventListener('selectstart', onStageSelectOrDragStart);
  document.removeEventListener('dragstart', onStageSelectOrDragStart);
  document.removeEventListener('fullscreenchange', onFullscreenChange);
  onPageUnload();
});
</script>

<style scoped>
.play-setup-container {
  max-width: 860px;
}

.play-section-title {
  font-size: 0.78rem;
  font-weight: 700;
  text-transform: uppercase;
  letter-spacing: 0.06em;
  color: var(--bs-secondary-color);
  border-bottom: 1px solid var(--bs-border-color);
  padding-bottom: 0.35rem;
  margin-bottom: 0.85rem;
}

.play-setup-card {
  width: 100%;
}

.play-root:fullscreen {
  background: #000;
}

.play-stage {
  position: fixed;
  inset: 0;
  background: #000;
  display: flex;
  align-items: center;
  justify-content: center;
  outline: none;
  overflow: hidden;
  user-select: none;
  -webkit-user-select: none;
  touch-action: none;
}

.play-stage.play-hide-cursor,
.play-stage.play-hide-cursor .play-video,
.play-stage.play-hide-cursor .play-canvas {
  cursor: none !important;
}

.play-stage.play-local-cursor,
.play-stage.play-local-cursor .play-video,
.play-stage.play-local-cursor .play-canvas {
  cursor: var(--play-synced-cursor, auto);
}

.play-viewport {
  position: relative;
  width: 100%;
  height: 100%;
  display: flex;
  align-items: center;
  justify-content: center;
  will-change: transform;
}

.play-viewport-smooth {
  transition: transform 220ms cubic-bezier(0.2, 0.8, 0.2, 1);
}

.play-video {
  position: relative;
  z-index: 1;
  width: 100%;
  height: 100%;
  object-fit: contain;
  display: block;
  background: #000;
}

.play-canvas {
  position: absolute;
  z-index: 2;
  display: block;
  pointer-events: none;
  background: #000;
}

.play-hud-wrapper {
  position: fixed;
  top: 10px;
  left: 50%;
  transform: translateX(-50%);
  z-index: var(--play-z-hud);
  display: flex;
  flex-direction: column;
  align-items: center;
  gap: 6px;
  pointer-events: none;
}

.play-hud-wrapper-bottom {
  flex-direction: column-reverse;
}

.play-hud-icon-btn {
  pointer-events: auto;
  touch-action: none;
  user-select: none;
  -webkit-user-select: none;
  position: relative;
  display: inline-flex;
  align-items: center;
  justify-content: center;
  width: calc(34px * var(--hud-scale, 1));
  height: calc(34px * var(--hud-scale, 1));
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
  transition: opacity 150ms ease, background-color 150ms ease, border-color 150ms ease, transform 120ms ease;
}

.play-hud-icon-btn :deep(svg) {
  width: calc(16px * var(--hud-scale, 1));
  height: calc(16px * var(--hud-scale, 1));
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

.play-hud-wrapper.play-hud-no-blur .play-hud-pill,
.play-hud-wrapper.play-hud-no-blur .play-hud-icon-btn,
.play-hud-wrapper.play-hud-no-blur .play-hud-vkeys-bar {
  backdrop-filter: none;
  -webkit-backdrop-filter: none;
  background: var(--play-surface-bar-solid);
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

.play-hud-grip {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  color: rgba(203, 213, 225, 0.58);
  padding: 2px 1px;
  margin-left: -2px;
  cursor: grab !important;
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
  gap: calc(6px * var(--hud-scale, 1));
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
  transition: opacity 150ms ease, border-color 140ms ease;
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

.play-hud-stats {
  display: inline-flex;
  align-items: center;
  gap: calc(10px * var(--hud-scale, 1));
  font-variant-numeric: tabular-nums;
  white-space: nowrap;
}

.play-hud-stat-mini {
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
}

.play-status-dot {
  width: calc(8px * var(--hud-scale, 1));
  height: calc(8px * var(--hud-scale, 1));
  border-radius: 50%;
  flex-shrink: 0;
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
  transition: background-color 140ms ease, color 140ms ease;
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

.play-hud-btn-danger {
  background: rgba(220, 38, 38, 0.85);
  color: #ffffff;
}

@media (hover: hover) {
  .play-hud-btn-danger:hover {
    background: rgba(239, 68, 68, 0.95);
  }
}

.play-hud-toast {
  pointer-events: none;
  padding: 4px 12px;
  border-radius: 999px;
  background: rgba(15, 23, 42, 0.88);
  color: #f8fafc;
  font-size: 12px;
  border: 1px solid rgba(255, 255, 255, 0.14);
}

.play-global-toast {
  position: fixed;
  top: max(14px, calc(env(safe-area-inset-top) + 10px));
  left: 50%;
  transform: translateX(-50%);
  z-index: var(--play-z-modal);
  pointer-events: none;
  padding: 6px 14px;
  border-radius: var(--play-radius-pill);
  background: var(--play-surface-bar-solid);
  color: var(--play-text);
  font-size: 12px;
  border: 1px solid var(--play-border-strong);
  box-shadow: var(--play-shadow-bar);
  max-width: calc(100vw - 24px);
  text-align: center;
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
}

.play-drawer-section {
  padding-bottom: 10px;
  border-bottom: 1px solid var(--play-border-subtle);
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
  transition: background-color 140ms ease, border-color 140ms ease;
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
  opacity: 0.5;
  cursor: wait !important;
}

.play-toggle-inline {
  display: inline-flex;
  align-items: center;
  gap: 4px;
  cursor: pointer !important;
  font-size: 11px;
}

.play-soft-kb-proxy {
  position: fixed;
  left: -9999px;
  top: 0;
  width: 1px;
  height: 1px;
  opacity: 0;
  font-size: 16px;
  pointer-events: none;
}

.play-drawer-hint {
  font-size: 10px;
  color: #94a3b8;
  line-height: 1.4;
}

.play-hud-vkeys-bar {
  pointer-events: auto;
  cursor: default !important;
  display: inline-flex;
  align-items: center;
  gap: 3px;
  padding: 3px 6px;
  border-radius: 10px;
  background: var(--play-surface-bar);
  backdrop-filter: var(--play-blur-bar);
  -webkit-backdrop-filter: var(--play-blur-bar);
  border: 1px solid var(--play-border);
  box-shadow: var(--play-shadow-bar);
  overflow-x: auto;
  scrollbar-width: none;
  max-width: calc(100vw - 12px);
}

.play-hud-vkeys-bar::-webkit-scrollbar {
  display: none;
}

.play-mbar-sep {
  width: 1px;
  height: 14px;
  background: var(--play-border-strong);
  flex-shrink: 0;
  margin: 0 1px;
}

.play-mbtn {
  flex-shrink: 0;
  display: inline-flex;
  align-items: center;
  justify-content: center;
  min-width: 26px;
  height: 24px;
  padding: 0 6px;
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

.play-reconnect-backdrop {
  position: fixed;
  inset: 0;
  z-index: var(--play-z-reconnect);
  background: var(--play-surface-backdrop);
  backdrop-filter: var(--play-blur-subtle);
  -webkit-backdrop-filter: var(--play-blur-subtle);
  display: flex;
  align-items: center;
  justify-content: center;
  cursor: default !important;
}

.play-reconnect-card {
  width: min(360px, calc(100vw - 32px));
  padding: 20px;
  border-radius: var(--play-radius-panel);
  background: var(--play-surface-modal);
  border: 1px solid var(--play-border-strong);
  color: var(--play-text);
  text-align: center;
  box-shadow: var(--play-shadow-drawer);
}

@media (max-width: 768px) {
  .play-hud-wrapper {
    top: max(4px, env(safe-area-inset-top));
    width: max-content;
    max-width: calc(100vw - 10px);
  }
  .play-hud-pill {
    flex-wrap: wrap;
    justify-content: center;
    gap: calc(4px * var(--hud-scale, 1));
    padding: calc(3px * var(--hud-scale, 1)) calc(7px * var(--hud-scale, 1));
    max-width: calc(100vw - 10px);
    border-radius: 14px;
    font-size: calc(11px * var(--hud-scale, 1));
  }
  .play-hud-pill-compact {
    flex-wrap: nowrap;
    gap: calc(5px * var(--hud-scale, 1));
    padding: calc(2px * var(--hud-scale, 1)) calc(7px * var(--hud-scale, 1));
  }
  .play-hud-btn {
    width: calc(24px * var(--hud-scale, 1));
    height: calc(24px * var(--hud-scale, 1));
    flex-shrink: 0;
  }
  .play-hud-btn :deep(svg) {
    width: calc(13px * var(--hud-scale, 1));
    height: calc(13px * var(--hud-scale, 1));
  }
  .play-hud-btn-text {
    width: auto;
    min-width: calc(24px * var(--hud-scale, 1));
    padding: 0 calc(6px * var(--hud-scale, 1));
  }
  .play-hud-stats {
    gap: calc(6px * var(--hud-scale, 1));
  }
}

.spin-icon {
  animation: play-spin 0.9s linear infinite;
}

@keyframes play-spin {
  from {
    transform: rotate(0deg);
  }
  to {
    transform: rotate(360deg);
  }
}

.play-touch-ripples {
  position: fixed;
  inset: 0;
  pointer-events: none;
  z-index: 25;
  overflow: hidden;
}

.play-touch-ripple {
  position: fixed;
  width: 34px;
  height: 34px;
  margin-left: -17px;
  margin-top: -17px;
  border-radius: 50%;
  pointer-events: none;
  will-change: transform, opacity;
}

.play-touch-ripple-down {
  border: 1.5px solid rgba(255, 255, 255, 0.55);
  background: rgba(255, 255, 255, 0.14);
  animation: play-ripple-down 0.32s cubic-bezier(0.22, 1, 0.36, 1) forwards;
}

.play-touch-ripple-longpress {
  width: 54px;
  height: 54px;
  margin-left: -27px;
  margin-top: -27px;
  border: 2px solid rgba(10, 132, 255, 0.9);
  background: rgba(10, 132, 255, 0.18);
  animation: play-ripple-longpress 0.48s cubic-bezier(0.22, 1, 0.36, 1) forwards;
}

@keyframes play-ripple-down {
  from {
    transform: scale(0.55);
    opacity: 0.78;
  }
  to {
    transform: scale(1.25);
    opacity: 0;
  }
}

@keyframes play-ripple-longpress {
  0% {
    transform: scale(0.65);
    opacity: 0.95;
  }
  55% {
    transform: scale(1.12);
    opacity: 0.85;
  }
  100% {
    transform: scale(1.45);
    opacity: 0;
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

.play-drop-overlay {
  position: fixed;
  inset: 0;
  z-index: var(--play-z-drop);
  display: flex;
  align-items: center;
  justify-content: center;
  background: var(--play-surface-backdrop);
  backdrop-filter: var(--play-blur-subtle);
  -webkit-backdrop-filter: var(--play-blur-subtle);
  pointer-events: none;
}

.play-drop-card {
  display: flex;
  flex-direction: column;
  align-items: center;
  gap: 8px;
  padding: 28px 40px;
  border-radius: var(--play-radius-panel);
  border: 2px dashed var(--play-border-accent-strong);
  background: var(--play-surface-drawer);
  color: var(--play-text);
  box-shadow: var(--play-shadow-drawer);
}

.play-drop-title {
  font-size: 16px;
  font-weight: 600;
}

.play-drop-sub {
  font-size: 12px;
  color: var(--play-accent-text);
}
</style>
