<script setup>
import { ref } from 'vue'
import Checkbox from "../../../Checkbox.vue";

const props = defineProps([
  'platform',
  'config',
])

const config = ref(props.config)
</script>

<template>
  <div id="videotoolbox-encoder" class="config-page">
    <!-- Presets -->
    <div class="mb-3">
      <label for="vt_coder" class="form-label">{{ $t('config.vt_coder') }}</label>
      <select id="vt_coder" class="form-select" v-model="config.vt_coder">
        <option value="auto">{{ $t('config.ffmpeg_auto') }}</option>
        <option value="cabac">{{ $t('config.coder_cabac') }}</option>
        <option value="cavlc">{{ $t('config.coder_cavlc') }}</option>
      </select>
    </div>
    <div class="mb-3">
      <label for="vt_software" class="form-label">{{ $t('config.vt_software') }}</label>
      <select id="vt_software" class="form-select" v-model="config.vt_software">
        <option value="auto">{{ $t('_common.auto') }}</option>
        <option value="disabled">{{ $t('_common.disabled') }}</option>
        <option value="allowed">{{ $t('config.vt_software_allowed') }}</option>
        <option value="forced">{{ $t('config.vt_software_forced') }}</option>
      </select>
    </div>
    <Checkbox class="mb-3"
              id="vt_realtime"
              desc=""
              locale-prefix="config"
              v-model="config.vt_realtime"
              default="true"
    ></Checkbox>
    <div class="mb-3">
      <label for="capture_dynamic_range_macos" class="form-label">{{ $t('config.capture_dynamic_range_macos') }}</label>
      <select id="capture_dynamic_range_macos" class="form-select" v-model="config.capture_dynamic_range_macos">
        <option value="auto">{{ $t('config.capture_dynamic_range_macos_auto') }}</option>
        <option value="sdr">{{ $t('config.capture_dynamic_range_macos_sdr') }}</option>
        <option value="hdr_local">{{ $t('config.capture_dynamic_range_macos_hdr_local') }}</option>
        <option value="hdr_canonical">{{ $t('config.capture_dynamic_range_macos_hdr_canonical') }}</option>
      </select>
      <div class="form-text">{{ $t('config.capture_dynamic_range_macos_desc') }}</div>
    </div>
    <div class="mb-3">
      <label for="hdr_max_luminance_macos" class="form-label">{{ $t('config.hdr_max_luminance_macos') }}</label>
      <input type="number" step="any" min="-1" max="10000" class="form-control" id="hdr_max_luminance_macos" placeholder="-1" v-model="config.hdr_max_luminance_macos" />
      <div class="form-text">{{ $t('config.hdr_max_luminance_macos_desc') }}</div>
    </div>
    <div class="mb-3">
      <label for="hdr_min_luminance_macos" class="form-label">{{ $t('config.hdr_min_luminance_macos') }}</label>
      <input type="number" step="any" min="-1" max="100" class="form-control" id="hdr_min_luminance_macos" placeholder="-1" v-model="config.hdr_min_luminance_macos" />
      <div class="form-text">{{ $t('config.hdr_min_luminance_macos_desc') }}</div>
    </div>
    <div class="mb-3">
      <label for="hdr_max_cll_macos" class="form-label">{{ $t('config.hdr_max_cll_macos') }}</label>
      <input type="number" step="any" min="-1" max="10000" class="form-control" id="hdr_max_cll_macos" placeholder="-1" v-model="config.hdr_max_cll_macos" />
      <div class="form-text">{{ $t('config.hdr_max_cll_macos_desc') }}</div>
    </div>
    <div class="mb-3">
      <label for="hdr_max_fall_macos" class="form-label">{{ $t('config.hdr_max_fall_macos') }}</label>
      <input type="number" step="any" min="-1" max="10000" class="form-control" id="hdr_max_fall_macos" placeholder="-1" v-model="config.hdr_max_fall_macos" />
      <div class="form-text">{{ $t('config.hdr_max_fall_macos_desc') }}</div>
    </div>
  </div>
</template>

<style scoped>

</style>
