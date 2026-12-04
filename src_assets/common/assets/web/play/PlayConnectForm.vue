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

        <form @submit.prevent="emit('submit')">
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
                <option v-for="preset in RESOLUTION_PRESETS" :key="preset.value" :value="preset.value">
                  {{ preset.label }}
                </option>
                <option value="custom">{{ $t('play.resolution_custom') }}</option>
              </select>
            </div>

            <!-- FPS -->
            <div :class="serverConfig.capabilities.hidpiScale ? 'col-md-3' : 'col-md-4'">
              <label for="play-fps" class="form-label">{{ $t('play.fps') }}</label>
              <select id="play-fps" class="form-select" v-model.number="form.fps" :disabled="connecting">
                <option v-for="fpsVal in FPS_OPTIONS" :key="fpsVal" :value="fpsVal">{{ fpsVal }} FPS</option>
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
              @click="emit('reset-defaults')"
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

<script setup>
import { FolderUp, MonitorPlay, Play, RefreshCw, SlidersHorizontal } from 'lucide-vue-next';
import {
  FPS_OPTIONS,
  HIDPI_SCALE_OPTIONS,
  RESOLUTION_PRESETS,
  SHARPNESS_PRESETS,
} from './play_settings.js';

defineProps({
  form: { type: Object, required: true },
  serverConfig: { type: Object, required: true },
  apps: { type: Array, required: true },
  availableCodecs: { type: Array, required: true },
  windowResolution: { type: Object, required: true },
  logicalPreview: { type: Object, required: true },
  localCursorSupported: { type: Boolean, default: true },
  loadingConfig: { type: Boolean, default: false },
  connecting: { type: Boolean, default: false },
  activeFileUploads: { type: Number, default: 0 },
  errorMsg: { type: String, default: '' },
  warningMsg: { type: String, default: '' },
});

const emit = defineEmits([
  'submit',
  'reset-defaults',
  'load-config',
  'toggle-file-drawer',
  'toggle-hud-customizer',
  'clear-error',
  'clear-warning',
]);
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
