<script setup>
import { ref } from 'vue'
import { $tp } from '../../../platform-i18n'
import PlatformLayout from '../../../PlatformLayout.vue'
import Checkbox from '../../../Checkbox.vue'

const props = defineProps([
  'platform',
  'config',
])
const config = ref(props.config)
</script>

<template>
  <PlatformLayout :platform="platform">
    <template #macos>
      <!-- virtual_display -->
      <Checkbox
        class="mb-3"
        id="virtual_display"
        locale-prefix="config"
        v-model="config.virtual_display"
        default="true"
      ></Checkbox>

      <!-- virtual_display_scale -->
      <div class="mb-3" v-if="config.virtual_display === 'enabled'">
        <label for="virtual_display_scale" class="form-label">{{ $t("config.virtual_display_scale") }}</label>
        <input
          type="number"
          min="1"
          max="2"
          step="0.01"
          class="form-control"
          id="virtual_display_scale"
          placeholder="1.0"
          v-model="config.virtual_display_scale"
        />
        <div class="form-text">{{ $t("config.virtual_display_scale_desc") }}</div>
      </div>

      <!-- virtual_display_scale_clients -->
      <div class="mb-3" v-if="config.virtual_display === 'enabled'">
        <label for="virtual_display_scale_clients" class="form-label">{{ $t("config.virtual_display_scale_clients") }}</label>
        <textarea
          class="form-control"
          id="virtual_display_scale_clients"
          rows="3"
          placeholder="client-uniqueid=1.5, another-client=1.25"
          v-model="config.virtual_display_scale_clients"
        ></textarea>
        <div class="form-text">{{ $t("config.virtual_display_scale_clients_desc") }}</div>
      </div>
    </template>
  </PlatformLayout>

  <!--max_bitrate-->
  <div class="mb-3">
    <label for="max_bitrate" class="form-label">{{ $t("config.max_bitrate") }}</label>
    <input type="number" class="form-control" id="max_bitrate" placeholder="0" v-model="config.max_bitrate" />
    <div class="form-text">{{ $t("config.max_bitrate_desc") }}</div>
  </div>

  <!--max_stream_resolution-->
  <div class="mb-3">
    <label for="max_stream_resolution" class="form-label">{{ $t("config.max_stream_resolution") }}</label>
    <input type="text" class="form-control" id="max_stream_resolution" placeholder="2560x1440" v-model="config.max_stream_resolution" />
    <div class="form-text">{{ $t("config.max_stream_resolution_desc") }}</div>
  </div>

  <!--minimum_fps_target-->
  <div class="mb-3">
    <label for="minimum_fps_target" class="form-label">{{ $t("config.minimum_fps_target") }}</label>
    <input type="number" min="0" max="1000" class="form-control" id="minimum_fps_target" placeholder="0" v-model="config.minimum_fps_target" />
    <div class="form-text">{{ $t("config.minimum_fps_target_desc") }}</div>
  </div>
</template>

<style scoped>
.ms-item {
  background-color: var(--bs-dark-bg-subtle);
  font-size: 12px;
  font-weight: bold;
}
</style>
