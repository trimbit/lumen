<template>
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
            @click="emit('toggle-file-drawer')"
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
            @click="emit('load-config')"
            :title="$t('play.refresh_config')"
          >
            <RefreshCw :size="15" :class="{ 'spin-icon': loadingConfig }" />
          </button>
        </div>
      </div>

      <div class="card-body">
        <div v-if="errorMsg" class="alert alert-danger d-flex align-items-center justify-content-between" role="alert">
          <span>{{ errorMsg }}</span>
          <button type="button" class="btn-close" aria-label="Close" @click="emit('clear-error')"></button>
        </div>
        <div v-if="warningMsg" class="alert alert-warning d-flex align-items-center justify-content-between" role="alert">
          <span>{{ warningMsg }}</span>
          <button type="button" class="btn-close" aria-label="Close" @click="emit('clear-warning')"></button>
        </div>

        <form @submit.prevent="handleSubmit">
          <!-- Moonlight-style Top Host Status & Quick Launch Panel -->
          <div
            class="play-hero-panel mb-4"
            :class="{ 'play-hero-panel-active': hasActiveSessions }"
          >
            <div class="play-hero-status-row">
              <div class="play-hero-host">
                <span
                  class="play-hero-dot"
                  :class="loadingConfig ? 'dot-loading' : (hasActiveSessions ? 'dot-streaming' : 'dot-idle')"
                ></span>
                <div class="play-hero-host-meta">
                  <div class="play-hero-host-line">
                    <strong class="play-hero-host-name">{{ hostDisplayName }}</strong>
                    <span v-if="hostPlatformLabel" class="play-hero-pill">{{ hostPlatformLabel }}</span>
                    <span
                      class="play-hero-status-badge"
                      :class="hasActiveSessions ? 'badge-streaming' : 'badge-idle'"
                    >
                      {{
                        loadingConfig
                          ? $t('play.host_status_checking')
                          : hasActiveSessions
                            ? $t('play.host_status_streaming', { count: serverConfig.activeSessions })
                            : $t('play.host_status_idle')
                      }}
                    </span>
                  </div>
                  <div v-if="hasActiveSessions" class="play-hero-sessions-list">
                    <span
                      v-for="(s, idx) in activeSessionBadges"
                      :key="idx"
                      class="play-hero-session-chip"
                    >
                      {{ s }}
                    </span>
                    <span v-if="serverConfig.runningAppName" class="play-hero-session-chip play-hero-app-chip">
                      {{ serverConfig.runningAppName }}
                    </span>
                  </div>
                </div>
              </div>

              <div class="play-hero-status-actions">
                <button
                  v-if="hasActiveSessions"
                  type="button"
                  class="btn btn-sm btn-danger d-inline-flex align-items-center gap-1 text-nowrap"
                  :disabled="disconnectingAll || connecting"
                  @click="emit('disconnect-all')"
                  :title="$t('play.disconnect_all_hint')"
                >
                  <span
                    v-if="disconnectingAll"
                    class="spinner-border spinner-border-sm"
                    role="status"
                    aria-hidden="true"
                  ></span>
                  <Power v-else :size="14" />
                  <span>{{ disconnectingAll ? $t('play.disconnecting_all') : $t('play.disconnect_all') }}</span>
                </button>
              </div>
            </div>

            <div v-if="hasActiveSessions && activeResolutionLabel" class="play-hero-res-notice">
              <span>{{ $t('play.active_resolution_lock_notice', { res: activeResolutionLabel }) }}</span>
            </div>

            <div class="play-hero-launch-row">
              <div class="play-hero-field play-hero-field-app">
                <label for="play-app" class="play-hero-label">{{ $t('play.app') }}</label>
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

              <div class="play-hero-field play-hero-field-mode">
                <label for="play-display-mode" class="play-hero-label">{{ $t('play.display_mode') }}</label>
                <select id="play-display-mode" class="form-select" v-model="form.displayMode" :disabled="connecting">
                  <option value="windowed">{{ $t('play.display_windowed') }}</option>
                  <option value="fullscreen">{{ $t('play.display_fullscreen') }}</option>
                </select>
              </div>

              <div class="play-hero-launch-cta">
                <button
                  type="submit"
                  class="btn btn-primary btn-lg w-100 d-flex align-items-center justify-content-center gap-2"
                  :disabled="connecting || disconnectingAll || loadingConfig || apps.length === 0"
                >
                  <span v-if="connecting" class="spinner-border spinner-border-sm" role="status" aria-hidden="true"></span>
                  <Play v-else :size="18" />
                  <span>
                    {{
                      connecting
                        ? $t('play.connecting')
                        : (hasActiveSessions ? $t('play.join_stream') : $t('play.connect'))
                    }}
                  </span>
                </button>
              </div>
            </div>
          </div>

          <!-- Section 0: Scene Presets & Full Backup -->
          <div class="play-presets-bar mb-3">
            <div class="play-presets-chips">
              <span class="play-presets-label">{{ $t('play.scene_presets') }}</span>
              <button
                v-for="preset in BUILTIN_SCENE_PRESETS"
                :key="preset.id"
                type="button"
                class="btn btn-sm btn-outline-secondary play-preset-chip"
                :disabled="connecting"
                @click="emit('apply-scene-preset', preset)"
              >
                {{ $t(preset.i18nKey) }}
              </button>
              <span
                v-for="preset in customScenePresets"
                :key="preset.id"
                class="btn-group btn-group-sm"
              >
                <button
                  type="button"
                  class="btn btn-outline-primary play-preset-chip"
                  :disabled="connecting"
                  @click="emit('apply-scene-preset', preset)"
                >
                  {{ preset.name }}
                </button>
                <button
                  type="button"
                  class="btn btn-outline-primary play-preset-del"
                  :disabled="connecting"
                  :aria-label="preset.name"
                  @click="emit('delete-scene-preset', preset.id)"
                >
                  ×
                </button>
              </span>
            </div>
            <div class="play-presets-actions">
              <button
                type="button"
                class="btn btn-sm btn-outline-secondary"
                :disabled="connecting"
                @click="onSaveScenePreset"
              >
                + {{ $t('play.preset_save_current') }}
              </button>
              <button
                type="button"
                class="btn btn-sm btn-outline-secondary"
                :disabled="connecting"
                @click="emit('export-full-backup')"
              >
                {{ $t('play.backup_export') }}
              </button>
              <button
                type="button"
                class="btn btn-sm btn-outline-secondary"
                :disabled="connecting"
                @click="triggerBackupImport"
              >
                {{ $t('play.backup_import') }}
              </button>
              <input
                ref="backupFileInputRef"
                type="file"
                accept=".json,application/json"
                class="d-none"
                @change="onBackupFileSelected"
              />
            </div>
          </div>

          <!-- Section 1: Video -->
          <div class="play-section-title">{{ $t('play.section_video') }}</div>

          <div class="row g-3 mb-3">
            <!-- Resolution -->
            <div :class="serverConfig.capabilities.hidpiScale ? 'col-md-5' : 'col-md-8'">
              <label for="play-resolution" class="form-label d-flex align-items-center justify-content-between">
                <span>{{ $t('play.resolution') }}</span>
                <span v-if="hasActiveSessions && activeResolutionLabel" class="badge text-bg-info">
                  {{ $t('play.active_resolution_badge', { res: activeResolutionLabel }) }}
                </span>
              </label>
              <select
                id="play-resolution"
                class="form-select"
                v-model="form.resolution"
                :disabled="connecting || (hasActiveSessions && Boolean(activeResolutionLabel))"
              >
                <option value="window">
                  {{ $t('play.match_window') }} ({{ windowResolution.width }}×{{ windowResolution.height }})
                </option>
                <option v-for="preset in RESOLUTION_PRESETS" :key="preset.value" :value="preset.value">
                  {{ preset.label }}
                </option>
                <option value="custom">{{ $t('play.resolution_custom') }}</option>
              </select>
              <div v-if="hasActiveSessions && activeResolutionLabel" class="form-text text-info">
                {{ $t('play.active_resolution_field_hint', { res: activeResolutionLabel }) }}
              </div>
            </div>

            <!-- FPS -->
            <div :class="serverConfig.capabilities.hidpiScale ? 'col-md-3' : 'col-md-4'">
              <label for="play-fps" class="form-label">{{ $t('play.fps') }}</label>
              <select
                id="play-fps"
                class="form-select"
                :value="customFpsMode ? 'custom' : form.fps"
                :disabled="connecting"
                @change="onFpsPresetChange"
              >
                <option v-for="fpsVal in FPS_OPTIONS" :key="fpsVal" :value="fpsVal">{{ fpsVal }} FPS</option>
                <option value="custom">{{ $t('play.fps_custom') }}</option>
              </select>
              <div v-if="customFpsMode" class="mt-2">
                <div class="input-group input-group-sm">
                  <input
                    id="play-custom-fps"
                    ref="customFpsInputRef"
                    type="number"
                    class="form-control"
                    :min="FPS_MIN"
                    :max="FPS_MAX"
                    step="1"
                    :aria-label="$t('play.custom_fps')"
                    v-model.number="form.fps"
                    :disabled="connecting"
                    @blur="onCustomFpsBlur"
                  />
                  <span class="input-group-text">FPS</span>
                </div>
                <div class="form-text">{{ $t('play.custom_fps_range_hint', { min: FPS_MIN, max: FPS_MAX }) }}</div>
              </div>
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
                    :min="BITRATE_MIN_MBPS"
                    :max="BITRATE_MAX_MBPS"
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
                :min="BITRATE_MIN_MBPS"
                :max="BITRATE_MAX_MBPS"
                step="1"
                v-model.number="form.bitrateMbps"
                :disabled="connecting"
              />
              <div class="d-flex justify-content-between small text-muted">
                <span>1 Mbps</span>
                <span>50 Mbps</span>
                <span>150 Mbps</span>
                <span>500 Mbps</span>
              </div>
            </div>

            <!-- Codec -->
            <div class="col-md-4">
              <label for="play-codec" class="form-label">{{ $t('play.codec') }}</label>
              <select id="play-codec" class="form-select" v-model="form.codec" :disabled="connecting">
                <option value="auto">{{ $t('play.codec_auto') }}</option>
                <option value="hevc" :disabled="!availableCodecs.includes('hevc')">HEVC (H.265)</option>
                <option value="av1" :disabled="!availableCodecs.includes('av1')">AV1</option>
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
                  v-if="!SHARPNESS_PRESETS.includes(form.sharpness)"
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

            <!-- Video Fit Mode (Aspect / Cover / Stretch) -->
            <div class="col-md-4">
              <label for="play-video-fit" class="form-label">{{ $t('play.video_fit_mode') }}</label>
              <select
                id="play-video-fit"
                class="form-select"
                v-model="form.videoFitMode"
                :disabled="connecting || form.scaleMode === 'native'"
              >
                <option value="contain">{{ $t('play.video_fit_contain') }}</option>
                <option value="cover">{{ $t('play.video_fit_cover') }}</option>
                <option value="fill">{{ $t('play.video_fit_fill') }}</option>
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
                  @click="emit('toggle-hud-customizer')"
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

            <div class="col-md-6">
              <label for="play-bg-fps-mode" class="form-label">{{ $t('play.background_fps_mode') }}</label>
              <div class="d-flex gap-2">
                <select
                  id="play-bg-fps-mode"
                  class="form-select"
                  v-model="form.backgroundFpsMode"
                  :disabled="connecting"
                >
                  <option value="off">{{ $t('play.background_fps_off') }}</option>
                  <option value="hidden">{{ $t('play.background_fps_hidden') }}</option>
                  <option value="blur">{{ $t('play.background_fps_blur') }}</option>
                </select>
                <select
                  v-if="form.backgroundFpsMode !== 'off'"
                  id="play-bg-fps-target"
                  class="form-select w-auto"
                  :aria-label="$t('play.background_fps_target')"
                  v-model.number="form.backgroundFps"
                  :disabled="connecting"
                >
                  <option v-for="fpsVal in BACKGROUND_FPS_OPTIONS" :key="fpsVal" :value="fpsVal">
                    {{ fpsVal }} FPS
                  </option>
                </select>
              </div>
            </div>
          </div>

          <div class="d-flex flex-wrap gap-2 justify-content-end">
            <button
              type="button"
              class="btn btn-outline-secondary"
              :disabled="connecting || disconnectingAll"
              @click="handleResetDefaults"
              :title="$t('play.reset_defaults')"
            >
              {{ $t('play.reset_defaults') }}
            </button>
            <button
              type="submit"
              class="btn btn-primary d-inline-flex align-items-center gap-2 px-4"
              :disabled="connecting || disconnectingAll || loadingConfig || apps.length === 0"
            >
              <span v-if="connecting" class="spinner-border spinner-border-sm" role="status" aria-hidden="true"></span>
              <Play v-else :size="16" />
              <span>{{ connecting ? $t('play.connecting') : (hasActiveSessions ? $t('play.join_stream') : $t('play.connect')) }}</span>
            </button>
          </div>
        </form>
      </div>
    </div>
  </div>
</template>

<script setup>
import { computed, nextTick, ref, watch } from 'vue';
import { useI18n } from 'vue-i18n';
import { FolderUp, MonitorPlay, Play, Power, RefreshCw, SlidersHorizontal } from 'lucide-vue-next';
import {
  BACKGROUND_FPS_OPTIONS,
  BITRATE_MAX_MBPS,
  BITRATE_MIN_MBPS,
  BUILTIN_SCENE_PRESETS,
  FPS_MAX,
  FPS_MIN,
  FPS_OPTIONS,
  HIDPI_SCALE_OPTIONS,
  RESOLUTION_PRESETS,
  SHARPNESS_PRESETS,
  clampStreamFps,
} from './play_settings.js';

const { t } = useI18n();

const props = defineProps({
  form: { type: Object, required: true },
  serverConfig: { type: Object, required: true },
  apps: { type: Array, required: true },
  availableCodecs: { type: Array, required: true },
  customScenePresets: { type: Array, default: () => [] },
  windowResolution: { type: Object, required: true },
  logicalPreview: { type: Object, required: true },
  localCursorSupported: { type: Boolean, default: true },
  loadingConfig: { type: Boolean, default: false },
  connecting: { type: Boolean, default: false },
  disconnectingAll: { type: Boolean, default: false },
  activeFileUploads: { type: Number, default: 0 },
  errorMsg: { type: String, default: '' },
  warningMsg: { type: String, default: '' },
});

const emit = defineEmits([
  'submit',
  'disconnect-all',
  'reset-defaults',
  'load-config',
  'toggle-file-drawer',
  'toggle-hud-customizer',
  'apply-scene-preset',
  'save-scene-preset',
  'delete-scene-preset',
  'export-full-backup',
  'import-full-backup',
  'clear-error',
  'clear-warning',
]);

const backupFileInputRef = ref(null);

function onSaveScenePreset() {
  const name = typeof window !== 'undefined' ? window.prompt(t('play.preset_save_prompt'), '') : '';
  if (name && name.trim()) {
    emit('save-scene-preset', name.trim());
  }
}

function triggerBackupImport() {
  if (backupFileInputRef.value) {
    backupFileInputRef.value.value = '';
    backupFileInputRef.value.click();
  }
}

async function onBackupFileSelected(event) {
  const file = event.target?.files?.[0];
  if (!file) return;
  try {
    const text = await file.text();
    emit('import-full-backup', text);
  } catch (_) {
    emit('import-full-backup', '');
  }
}

const hasActiveSessions = computed(() => Number(props.serverConfig?.activeSessions || 0) > 0);
const customFpsMode = ref(!FPS_OPTIONS.includes(Number(props.form.fps)));
const customFpsInputRef = ref(null);

watch(
  () => props.form.fps,
  (val) => {
    const n = Number(val);
    if (Number.isFinite(n) && n > 0 && !FPS_OPTIONS.includes(n)) {
      customFpsMode.value = true;
    }
  }
);

function onFpsPresetChange(event) {
  const value = event.target.value;
  if (value === 'custom') {
    customFpsMode.value = true;
    props.form.fps = clampStreamFps(props.form.fps);
    nextTick(() => {
      customFpsInputRef.value?.focus();
      customFpsInputRef.value?.select();
    });
    return;
  }
  customFpsMode.value = false;
  props.form.fps = clampStreamFps(Number(value));
}

function onCustomFpsBlur() {
  props.form.fps = clampStreamFps(props.form.fps);
}

function handleSubmit() {
  if (customFpsMode.value) {
    onCustomFpsBlur();
  }
  emit('submit');
}

function handleResetDefaults() {
  customFpsMode.value = false;
  emit('reset-defaults');
}

const hostDisplayName = computed(() => {
  const name = String(props.serverConfig?.hostName || '').trim();
  return name || 'Lumen Host';
});

const hostPlatformLabel = computed(() => {
  const p = String(props.serverConfig?.platform || '').trim().toLowerCase();
  if (p === 'macos' || p === 'darwin') return 'macOS';
  if (p === 'windows' || p === 'win32') return 'Windows';
  if (p === 'linux') return 'Linux';
  return p ? p.toUpperCase() : '';
});

const activeResolutionLabel = computed(() => {
  const res = props.serverConfig?.activeResolution;
  const w = Number(res?.width) || 0;
  const h = Number(res?.height) || 0;
  if (w > 0 && h > 0) {
    return `${w}×${h}`;
  }
  const sessions = Array.isArray(props.serverConfig?.sessions) ? props.serverConfig.sessions : [];
  for (const s of sessions) {
    if (Number(s?.width) > 0 && Number(s?.height) > 0) {
      return `${s.width}×${s.height}`;
    }
  }
  return '';
});

const activeSessionBadges = computed(() => {
  const sessions = Array.isArray(props.serverConfig?.sessions) ? props.serverConfig.sessions : [];
  return sessions.map((s) => {
    const kind = s.transport === 'webrtc' ? 'WebRTC' : 'Moonlight';
    const dim = s.width > 0 && s.height > 0 ? `${s.width}×${s.height}` : '';
    const fps = s.fps > 0 ? `@${s.fps}fps` : '';
    const name = s.clientName ? `${s.clientName} · ` : '';
    return `${name}${kind}${dim ? ` · ${dim}${fps}` : ''}`;
  });
});
</script>

<style scoped>
.play-setup-container {
  max-width: 860px;
}

.play-presets-bar {
  display: flex;
  flex-wrap: wrap;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
  padding: 10px 12px;
  border-radius: 10px;
  border: 1px solid var(--bs-border-color);
  background: var(--bs-tertiary-bg);
}

.play-presets-chips,
.play-presets-actions {
  display: flex;
  flex-wrap: wrap;
  align-items: center;
  gap: 6px;
}

.play-presets-label {
  font-size: 0.78rem;
  font-weight: 600;
  color: var(--bs-secondary-color);
  margin-right: 2px;
}

.play-preset-chip {
  font-size: 0.78rem;
  padding: 2px 8px;
}

.play-preset-del {
  font-size: 0.78rem;
  padding: 2px 5px;
}

.play-hero-panel {
  border-radius: 14px;
  padding: 14px 16px;
  border: 1px solid var(--bs-border-color);
  background: var(--bs-tertiary-bg);
  display: flex;
  flex-direction: column;
  gap: 12px;
}

.play-hero-panel-active {
  border-color: rgba(13, 110, 253, 0.45);
  box-shadow: 0 0 0 1px rgba(13, 110, 253, 0.14);
}

.play-hero-status-row {
  display: flex;
  align-items: flex-start;
  justify-content: space-between;
  gap: 10px;
  flex-wrap: wrap;
}

.play-hero-host {
  display: flex;
  align-items: flex-start;
  gap: 10px;
  min-width: 0;
  flex: 1;
}

.play-hero-dot {
  width: 10px;
  height: 10px;
  border-radius: 50%;
  margin-top: 6px;
  flex-shrink: 0;
}

.play-hero-dot.dot-idle {
  background: #22c55e;
  box-shadow: 0 0 0 3px rgba(34, 197, 94, 0.2);
}

.play-hero-dot.dot-streaming {
  background: #3b82f6;
  box-shadow: 0 0 0 3px rgba(59, 130, 246, 0.28);
}

.play-hero-dot.dot-loading {
  background: #f59e0b;
}

.play-hero-host-meta {
  display: flex;
  flex-direction: column;
  gap: 6px;
  min-width: 0;
}

.play-hero-host-line {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 6px;
}

.play-hero-host-name {
  font-size: 0.98rem;
  line-height: 1.3;
}

.play-hero-pill {
  font-size: 0.72rem;
  font-weight: 600;
  padding: 2px 7px;
  border-radius: 999px;
  border: 1px solid var(--bs-border-color);
  color: var(--bs-secondary-color);
  background: var(--bs-body-bg);
}

.play-hero-status-badge {
  font-size: 0.74rem;
  font-weight: 600;
  padding: 2px 8px;
  border-radius: 999px;
}

.play-hero-status-badge.badge-idle {
  background: rgba(34, 197, 94, 0.14);
  color: #16a34a;
}

.play-hero-status-badge.badge-streaming {
  background: rgba(59, 130, 246, 0.16);
  color: #2563eb;
}

.play-hero-sessions-list {
  display: flex;
  flex-wrap: wrap;
  gap: 6px;
}

.play-hero-session-chip {
  font-size: 0.74rem;
  padding: 2px 8px;
  border-radius: 8px;
  background: var(--bs-body-bg);
  border: 1px solid var(--bs-border-color);
  color: var(--bs-body-color);
  font-variant-numeric: tabular-nums;
}

.play-hero-app-chip {
  font-weight: 600;
}

.play-hero-status-actions {
  display: flex;
  align-items: center;
  gap: 8px;
  flex-shrink: 0;
}

.play-hero-res-notice {
  font-size: 0.8rem;
  padding: 7px 10px;
  border-radius: 8px;
  background: rgba(59, 130, 246, 0.1);
  border: 1px solid rgba(59, 130, 246, 0.25);
  color: var(--bs-body-color);
}

.play-hero-launch-row {
  display: grid;
  grid-template-columns: minmax(0, 1.3fr) minmax(0, 0.85fr) minmax(170px, 0.95fr);
  gap: 10px;
  align-items: end;
}

.play-hero-label {
  display: block;
  font-size: 0.75rem;
  font-weight: 600;
  color: var(--bs-secondary-color);
  margin-bottom: 4px;
}

.play-hero-launch-cta .btn {
  min-height: 40px;
  padding-top: 0.45rem;
  padding-bottom: 0.45rem;
  font-size: 0.98rem;
  font-weight: 600;
}

@media (max-width: 767.98px) {
  .play-hero-panel {
    padding: 12px;
  }
  .play-hero-launch-row {
    grid-template-columns: 1fr;
  }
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
</style>
