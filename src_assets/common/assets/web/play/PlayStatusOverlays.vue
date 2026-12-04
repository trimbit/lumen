<template>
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
        <button type="button" class="btn btn-primary btn-sm d-inline-flex align-items-center gap-1" :disabled="reconnecting" @click="emit('reconnect')">
          <RotateCcw :size="14" :class="{ 'spin-icon': reconnecting }" />
          <span>{{ reconnecting ? $t('play.reconnecting_now') : $t('play.reconnect') }}</span>
        </button>
        <button type="button" class="btn btn-outline-light btn-sm" @click="emit('disconnect')">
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
</template>

<script setup>
import { ref } from 'vue';
import { FolderUp, RotateCcw } from 'lucide-vue-next';

defineProps({
  connectionLost: { type: Boolean, default: false },
  reconnecting: { type: Boolean, default: false },
  reconnectState: { type: Object, required: true },
  stageDragActive: { type: Boolean, default: false },
  fileDefaultDirLabel: { type: String, default: '' },
});

const emit = defineEmits(['reconnect', 'disconnect']);

const reconnectRef = ref(null);

function containsNode(node) {
  return Boolean(reconnectRef.value && node instanceof Node && reconnectRef.value.contains(node));
}

defineExpose({
  containsNode,
});
</script>

<style scoped>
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
