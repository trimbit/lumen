<template>
  <div
    v-if="open"
    ref="rootRef"
    class="ft-drawer"
    :class="{ 'ft-drawer-drop-active': drawerDragActive }"
    @mousedown="onMouseDown"
    @keydown.stop
    @keyup.stop
    @dragenter.prevent.stop="onDragEnter"
    @dragover.prevent.stop="onDragOver"
    @dragleave.prevent.stop="onDragLeave"
    @drop.prevent.stop="onDrop"
  >
    <div class="ft-header">
      <div class="ft-title-group">
        <FolderUp :size="16" />
        <span class="ft-title">{{ $t('play.file_transfer') }}</span>
      </div>
      <div class="ft-header-actions">
        <button
          type="button"
          class="ft-btn ft-btn-primary"
          @click="triggerFilePicker"
          :title="$t('play.ft_upload_hint')"
        >
          <Upload :size="13" />
          <span>{{ $t('play.ft_upload') }}</span>
        </button>
        <button
          type="button"
          class="ft-icon-btn"
          :class="{ active: dirConfigOpen }"
          @click="toggleDirConfig"
          :title="$t('play.ft_default_dir_settings')"
        >
          <Settings :size="14" />
        </button>
        <button
          type="button"
          class="ft-icon-btn"
          :class="{ active: showHidden }"
          @click="toggleHidden"
          :title="$t('play.ft_toggle_hidden')"
        >
          <Eye v-if="showHidden" :size="14" />
          <EyeOff v-else :size="14" />
        </button>
        <button
          type="button"
          class="ft-icon-btn"
          :disabled="loading"
          @click="refresh"
          :title="$t('play.ft_refresh')"
        >
          <RefreshCw :size="14" :class="{ 'ft-spin': loading }" />
        </button>
        <button
          type="button"
          class="ft-icon-btn"
          @click="emit('close')"
          :title="$t('play.close')"
        >
          <X :size="15" />
        </button>
      </div>
      <input
        ref="fileInputRef"
        type="file"
        multiple
        class="d-none"
        @change="onFileInputChange"
      />
    </div>

    <!-- Custom Default Directory Panel -->
    <div v-if="dirConfigOpen" class="ft-dir-config">
      <div class="ft-dir-config-header">
        <span>{{ $t('play.ft_default_dir_label') }}</span>
        <button
          v-if="isCustomDefaultDir"
          type="button"
          class="ft-link-btn"
          :disabled="savingDefaultDir"
          @click="resetDefaultDir"
        >
          {{ $t('play.ft_reset_default_dir') }}
        </button>
      </div>
      <div class="ft-dir-config-row">
        <input
          v-model="defaultDirDraft"
          type="text"
          class="ft-dir-input"
          placeholder="~/Downloads/lumen/webplay"
          autocomplete="off"
          spellcheck="false"
          @keydown.enter.prevent="saveDefaultDir"
        />
        <button
          type="button"
          class="ft-btn ft-btn-primary"
          :disabled="savingDefaultDir"
          @click="saveDefaultDir"
        >
          {{ $t('play.ft_save_default_dir') }}
        </button>
      </div>
      <div class="ft-dir-config-hint">{{ $t('play.ft_default_dir_hint') }}</div>
    </div>

    <!-- Upload Queue Strip -->
    <div v-if="queue.length > 0" class="ft-queue">
      <div class="ft-queue-header">
        <span>
          {{ $t('play.ft_queue') }}
          ({{ activeCount > 0 ? `${activeCount} ${$t('play.ft_in_progress')}` : `${queue.length}` }})
        </span>
        <button
          v-if="hasFinishedItems"
          type="button"
          class="ft-link-btn"
          @click="clearFinished"
        >
          {{ $t('play.ft_clear_done') }}
        </button>
      </div>
      <div class="ft-queue-list">
        <div v-for="item in queue" :key="item.id" class="ft-queue-item">
          <div class="ft-queue-row">
            <span class="ft-queue-name" :title="item.savedName || item.name">{{ item.savedName || item.name }}</span>
            <span class="ft-queue-meta">
              <template v-if="item.status === 'uploading'">{{ item.pct }}%</template>
              <template v-else-if="item.status === 'queued'">{{ $t('play.ft_queued') }}</template>
              <template v-else-if="item.status === 'done'">
                <CheckCircle2 :size="13" class="text-success" />
              </template>
              <template v-else-if="item.status === 'cancelled'">{{ $t('play.ft_cancelled') }}</template>
              <template v-else>
                <AlertCircle :size="13" class="text-danger" :title="item.error" />
              </template>
            </span>
            <button
              v-if="item.status === 'uploading' || item.status === 'queued'"
              type="button"
              class="ft-mini-btn"
              @click="cancelItem(item)"
              :title="$t('play.ft_cancel')"
            >
              <X :size="12" />
            </button>
            <button
              v-else-if="item.status === 'error' || item.status === 'cancelled'"
              type="button"
              class="ft-mini-btn"
              @click="retryItem(item)"
              :title="$t('play.ft_retry')"
            >
              <RotateCcw :size="12" />
            </button>
          </div>
          <div v-if="item.status === 'uploading'" class="ft-progress-track">
            <div class="ft-progress-fill" :style="{ width: `${item.pct}%` }"></div>
          </div>
          <div v-if="item.status === 'error' && item.error" class="ft-queue-err">{{ item.error }}</div>
        </div>
      </div>
    </div>

    <!-- Quick Shortcuts -->
    <div v-if="shortcuts.length > 0" class="ft-shortcuts">
      <button
        v-for="sc in shortcuts"
        :key="sc.key"
        type="button"
        class="ft-chip"
        :class="{ active: currentPath === sc.path }"
        :title="sc.key === 'default' ? defaultDisplayPath : sc.path"
        @click="navigateTo(sc.path)"
      >
        {{ shortcutLabel(sc.key) }}
      </button>
    </div>

    <!-- Path Bar & Filter -->
    <div class="ft-nav">
      <div class="ft-path-row">
        <button
          type="button"
          class="ft-icon-btn"
          :disabled="!parentPath || loading"
          @click="navigateTo(parentPath)"
          :title="$t('play.ft_parent_dir')"
        >
          <ArrowUp :size="14" />
        </button>
        <div class="ft-breadcrumb" :title="currentPath">
          <span class="ft-crumb-root" @click="navigateTo(rootPath)">~</span>
          <template v-for="(seg, idx) in breadcrumbs" :key="seg.path">
            <span class="ft-crumb-sep">/</span>
            <button
              type="button"
              class="ft-crumb-btn"
              :class="{ current: idx === breadcrumbs.length - 1 }"
              @click="navigateTo(seg.path)"
            >
              {{ seg.name }}
            </button>
          </template>
        </div>
        <button
          v-if="currentPath && currentPath !== defaultUploadDir"
          type="button"
          class="ft-pin-btn"
          :disabled="savingDefaultDir"
          @click="pinCurrentAsDefault"
          :title="$t('play.ft_set_as_default')"
        >
          <Pin :size="12" />
          <span>{{ $t('play.ft_set_default_short') }}</span>
        </button>
      </div>
      <div class="ft-search-row">
        <Search :size="13" class="ft-search-icon" />
        <input
          v-model="searchQuery"
          type="text"
          class="ft-search-input"
          :placeholder="$t('play.ft_search_placeholder')"
          autocomplete="off"
          spellcheck="false"
        />
        <button
          v-if="searchQuery"
          type="button"
          class="ft-mini-btn"
          @click="searchQuery = ''"
        >
          <X :size="12" />
        </button>
      </div>
    </div>

    <!-- Error Banner -->
    <div v-if="errorMsg" class="ft-error">
      <span>{{ errorMsg }}</span>
      <button type="button" class="ft-mini-btn" @click="errorMsg = ''">
        <X :size="12" />
      </button>
    </div>

    <!-- Entries List -->
    <div class="ft-list">
      <div v-if="loading && entries.length === 0" class="ft-empty">
        {{ $t('play.ft_loading') }}
      </div>
      <div v-else-if="filteredEntries.length === 0" class="ft-empty">
        {{ searchQuery ? $t('play.ft_no_matches') : $t('play.ft_empty_dir') }}
      </div>
      <template v-else>
        <div
          v-for="entry in filteredEntries"
          :key="entry.path"
          class="ft-entry"
          :class="{ 'ft-entry-dir': entry.isDir }"
          @click="onEntryClick(entry)"
        >
          <div class="ft-entry-icon">
            <Folder v-if="entry.isDir" :size="16" class="ft-icon-folder" />
            <FileImage v-else-if="isImageFile(entry.name)" :size="16" class="ft-icon-img" />
            <FileSpreadsheet v-else-if="isSheetFile(entry.name)" :size="16" class="ft-icon-sheet" />
            <FileArchive v-else-if="isArchiveFile(entry.name)" :size="16" class="ft-icon-archive" />
            <FileText v-else-if="isDocFile(entry.name)" :size="16" class="ft-icon-doc" />
            <File v-else :size="16" class="ft-icon-file" />
          </div>
          <div class="ft-entry-info">
            <div class="ft-entry-name" :title="entry.name">{{ entry.name }}</div>
            <div class="ft-entry-sub">
              <span v-if="!entry.isDir">{{ formatFileSize(entry.size) }}</span>
              <span v-else>{{ $t('play.ft_folder') }}</span>
              <span v-if="entry.mtimeMs" class="ft-dot">·</span>
              <span v-if="entry.mtimeMs">{{ formatModifiedTime(entry.mtimeMs, locale) }}</span>
            </div>
          </div>
          <a
            v-if="!entry.isDir"
            :href="buildDownloadUrl(entry.path)"
            :download="entry.name"
            class="ft-dl-btn"
            :title="$t('play.ft_download')"
            @click.stop
          >
            <Download :size="14" />
          </a>
          <ChevronRight v-else :size="14" class="ft-dir-chevron" />
        </div>
      </template>
    </div>

    <!-- Footer Hint -->
    <div class="ft-footer">
      {{ $t('play.ft_footer_hint', { maxMb: Math.round(maxFileSize / (1024 * 1024)) }) }}
    </div>

    <!-- Drawer Drop Overlay -->
    <div v-if="drawerDragActive" class="ft-drop-mask">
      <Upload :size="26" />
      <div class="ft-drop-mask-text">{{ $t('play.ft_drop_here') }}</div>
      <div class="ft-drop-mask-sub">{{ displayTargetDir }}</div>
    </div>
  </div>
</template>

<script setup>
import { computed, reactive, ref, watch } from 'vue';
import { useI18n } from 'vue-i18n';
import {
  AlertCircle,
  ArrowUp,
  CheckCircle2,
  ChevronRight,
  Download,
  Eye,
  EyeOff,
  File,
  FileArchive,
  FileImage,
  FileSpreadsheet,
  FileText,
  Folder,
  FolderUp,
  Pin,
  RefreshCw,
  RotateCcw,
  Search,
  Settings,
  Upload,
  X,
} from 'lucide-vue-next';
import {
  MAX_FILE_SIZE_BYTES,
  buildDownloadUrl,
  formatFileSize,
  formatModifiedTime,
  listFiles,
  setDefaultUploadDir,
  uploadFileChunked,
} from './file_transfer.js';

const props = defineProps({
  open: {
    type: Boolean,
    default: false,
  },
  streaming: {
    type: Boolean,
    default: false,
  },
});

const emit = defineEmits(['close', 'toast', 'queue-change', 'default-dir-change']);

const { t, locale } = useI18n();

const rootRef = ref(null);
const fileInputRef = ref(null);

const loading = ref(false);
const errorMsg = ref('');
const rootPath = ref('');
const currentPath = ref('');
const relPath = ref('');
const parentPath = ref('');
const defaultUploadDir = ref('');
const defaultUploadRelPath = ref('Downloads/lumen/webplay');
const isCustomDefaultDir = ref(false);
const dirConfigOpen = ref(false);
const defaultDirDraft = ref('');
const savingDefaultDir = ref(false);
const maxFileSize = ref(MAX_FILE_SIZE_BYTES);
const shortcuts = ref([]);
const entries = ref([]);
const showHidden = ref(false);
const searchQuery = ref('');

const drawerDragActive = ref(false);
let drawerDragDepth = 0;

let nextQueueId = 1;
const queue = reactive([]);
let workerRunning = false;

const activeCount = computed(() =>
  queue.filter((item) => item.status === 'uploading' || item.status === 'queued').length
);

const hasFinishedItems = computed(() =>
  queue.some((item) => item.status === 'done' || item.status === 'error' || item.status === 'cancelled')
);

watch(activeCount, (count) => {
  emit('queue-change', count);
});

const breadcrumbs = computed(() => {
  if (!relPath.value || !rootPath.value) return [];
  const parts = relPath.value.split('/').filter(Boolean);
  const out = [];
  let acc = rootPath.value.replace(/\/+$/, '');
  for (const name of parts) {
    acc = `${acc}/${name}`;
    out.push({ name, path: acc });
  }
  return out;
});

const defaultDisplayPath = computed(() => {
  if (defaultUploadRelPath.value) return `~/${defaultUploadRelPath.value}`;
  if (defaultUploadDir.value && rootPath.value && defaultUploadDir.value === rootPath.value) return '~';
  return '~/Downloads/lumen/webplay';
});

const displayTargetDir = computed(() => {
  if (relPath.value) return `~/${relPath.value}`;
  if (currentPath.value) return '~';
  return defaultDisplayPath.value;
});

const filteredEntries = computed(() => {
  const q = searchQuery.value.trim().toLowerCase();
  if (!q) return entries.value;
  return entries.value.filter((entry) => String(entry.name || '').toLowerCase().includes(q));
});

function shortcutLabel(key) {
  const map = {
    default: t('play.ft_dir_default'),
    downloads: t('play.ft_dir_downloads'),
    desktop: t('play.ft_dir_desktop'),
    documents: t('play.ft_dir_documents'),
    home: t('play.ft_dir_home'),
  };
  return map[key] || key;
}

function getExt(name) {
  const idx = String(name || '').lastIndexOf('.');
  return idx > 0 ? name.slice(idx + 1).toLowerCase() : '';
}

function isImageFile(name) {
  return ['png', 'jpg', 'jpeg', 'gif', 'webp', 'bmp', 'heic', 'svg'].includes(getExt(name));
}

function isSheetFile(name) {
  return ['xls', 'xlsx', 'csv', 'tsv', 'numbers', 'ods'].includes(getExt(name));
}

function isArchiveFile(name) {
  return ['zip', 'rar', '7z', 'tar', 'gz', 'tgz', 'bz2', 'xz', 'dmg'].includes(getExt(name));
}

function isDocFile(name) {
  return ['pdf', 'doc', 'docx', 'ppt', 'pptx', 'txt', 'md', 'rtf', 'pages', 'key', 'json', 'xml', 'yaml', 'yml'].includes(getExt(name));
}

async function navigateTo(targetPath = '') {
  loading.value = true;
  errorMsg.value = '';
  try {
    const data = await listFiles(targetPath, { includeHidden: showHidden.value });
    rootPath.value = data.root || '';
    currentPath.value = data.path || '';
    relPath.value = data.relPath || '';
    parentPath.value = data.parent || '';
    defaultUploadDir.value = data.defaultUploadDir || '';
    defaultUploadRelPath.value = typeof data.defaultUploadRelPath === 'string'
      ? data.defaultUploadRelPath
      : 'Downloads/lumen/webplay';
    isCustomDefaultDir.value = Boolean(data.isCustomDefaultDir);
    if (!dirConfigOpen.value) {
      defaultDirDraft.value = defaultDisplayPath.value;
    }
    emit('default-dir-change', defaultDisplayPath.value);
    if (Number(data.maxFileSize) > 0) {
      maxFileSize.value = Number(data.maxFileSize);
    }
    shortcuts.value = Array.isArray(data.shortcuts) ? data.shortcuts : [];
    entries.value = Array.isArray(data.entries) ? data.entries : [];
    searchQuery.value = '';
  } catch (err) {
    errorMsg.value = err?.message || t('play.ft_load_failed');
  } finally {
    loading.value = false;
  }
}

function refresh() {
  navigateTo(currentPath.value);
}

function toggleHidden() {
  showHidden.value = !showHidden.value;
  refresh();
}

function toggleDirConfig() {
  dirConfigOpen.value = !dirConfigOpen.value;
  if (dirConfigOpen.value) {
    defaultDirDraft.value = defaultDisplayPath.value;
  }
}

async function applyDefaultDir(rawDir) {
  savingDefaultDir.value = true;
  errorMsg.value = '';
  try {
    const res = await setDefaultUploadDir(rawDir);
    defaultUploadDir.value = res.defaultUploadDir || '';
    defaultUploadRelPath.value = typeof res.defaultUploadRelPath === 'string'
      ? res.defaultUploadRelPath
      : 'Downloads/lumen/webplay';
    isCustomDefaultDir.value = Boolean(res.isCustomDefaultDir);
    defaultDirDraft.value = defaultDisplayPath.value;
    dirConfigOpen.value = false;
    emit('default-dir-change', defaultDisplayPath.value);
    emit('toast', t('play.ft_default_dir_saved', { dir: defaultDisplayPath.value }));
    await navigateTo(res.defaultUploadDir || '');
  } catch (err) {
    errorMsg.value = err?.message || t('play.ft_default_dir_failed');
  } finally {
    savingDefaultDir.value = false;
  }
}

function saveDefaultDir() {
  applyDefaultDir(defaultDirDraft.value.trim());
}

function resetDefaultDir() {
  applyDefaultDir('');
}

function pinCurrentAsDefault() {
  if (!currentPath.value) return;
  applyDefaultDir(currentPath.value);
}

function triggerFilePicker() {
  fileInputRef.value?.click();
}

function onFileInputChange(e) {
  const files = e.target?.files;
  if (files && files.length > 0) {
    enqueueFiles(files, currentPath.value);
  }
  if (e.target) {
    e.target.value = '';
  }
}

function onEntryClick(entry) {
  if (entry.isDir) {
    navigateTo(entry.path);
    return;
  }
  const a = document.createElement('a');
  a.href = buildDownloadUrl(entry.path);
  a.download = entry.name;
  a.style.display = 'none';
  document.body.appendChild(a);
  a.click();
  document.body.removeChild(a);
}

function onMouseDown(e) {
  if (e.target instanceof Element && e.target.closest('button')) {
    e.preventDefault();
  }
}

function hasDraggedFiles(e) {
  const types = e.dataTransfer?.types;
  if (!types) return false;
  return Array.from(types).includes('Files');
}

function onDragEnter(e) {
  if (!hasDraggedFiles(e)) return;
  drawerDragDepth += 1;
  drawerDragActive.value = true;
}

function onDragOver(e) {
  if (!hasDraggedFiles(e)) return;
  if (e.dataTransfer) {
    e.dataTransfer.dropEffect = 'copy';
  }
  drawerDragActive.value = true;
}

function onDragLeave(e) {
  if (!hasDraggedFiles(e)) return;
  drawerDragDepth = Math.max(0, drawerDragDepth - 1);
  if (drawerDragDepth === 0) {
    drawerDragActive.value = false;
  }
}

function onDrop(e) {
  drawerDragDepth = 0;
  drawerDragActive.value = false;
  const files = e.dataTransfer?.files;
  if (files && files.length > 0) {
    enqueueFiles(files, currentPath.value);
  }
}

function enqueueFiles(fileList, targetDir = '') {
  const arr = Array.from(fileList || []).filter((f) => f && typeof f.name === 'string');
  if (arr.length === 0) return 0;

  const resolvedDir = targetDir || (props.open ? currentPath.value : '') || '';
  let added = 0;

  for (const file of arr) {
    const item = reactive({
      id: nextQueueId++,
      file,
      dir: resolvedDir,
      name: file.name,
      savedName: '',
      size: file.size,
      loaded: 0,
      pct: 0,
      status: 'queued',
      error: '',
      controller: null,
    });

    if (file.size > maxFileSize.value) {
      item.status = 'error';
      item.error = t('play.ft_too_large', {
        maxMb: Math.round(maxFileSize.value / (1024 * 1024)),
      });
    } else {
      added += 1;
    }
    queue.unshift(item);
  }

  if (queue.length > 30) {
    queue.splice(30);
  }

  if (added > 0) {
    if (!props.open) {
      emit(
        'toast',
        added === 1
          ? t('play.ft_toast_uploading_one', { name: arr[0].name })
          : t('play.ft_toast_uploading_many', { count: added })
      );
    }
    processQueue();
  } else if (!props.open) {
    emit(
      'toast',
      t('play.ft_too_large', { maxMb: Math.round(maxFileSize.value / (1024 * 1024)) })
    );
  }

  return added;
}

async function processQueue() {
  if (workerRunning) return;
  workerRunning = true;
  try {
    while (true) {
      // Process oldest queued item first (FIFO)
      const nextItem = [...queue].reverse().find((it) => it.status === 'queued');
      if (!nextItem) break;

      const controller = new AbortController();
      nextItem.controller = controller;
      nextItem.status = 'uploading';
      nextItem.error = '';
      nextItem.pct = 0;

      try {
        const res = await uploadFileChunked(nextItem.file, {
          dir: nextItem.dir,
          maxFileSize: maxFileSize.value,
          signal: controller.signal,
          onProgress: ({ loaded, pct }) => {
            nextItem.loaded = loaded;
            nextItem.pct = pct;
          },
        });
        nextItem.status = 'done';
        nextItem.pct = 100;
        nextItem.savedName = res.filename || nextItem.name;
        const savedRel = res.relPath ? `~/${res.relPath}` : nextItem.savedName;
        emit('toast', t('play.ft_toast_uploaded', { path: savedRel }));
        if (props.open && (!nextItem.dir || nextItem.dir === currentPath.value)) {
          navigateTo(currentPath.value);
        }
      } catch (err) {
        if (controller.signal.aborted || err?.name === 'AbortError') {
          nextItem.status = 'cancelled';
          nextItem.error = '';
        } else {
          nextItem.status = 'error';
          nextItem.error = err?.message || t('play.ft_upload_failed');
          emit('toast', `${nextItem.name}: ${nextItem.error}`);
        }
      } finally {
        nextItem.controller = null;
      }
    }
  } finally {
    workerRunning = false;
  }
}

function cancelItem(item) {
  if (item.status === 'queued') {
    item.status = 'cancelled';
  } else if (item.status === 'uploading') {
    item.controller?.abort();
  }
}

function retryItem(item) {
  if (!item.file) return;
  item.status = 'queued';
  item.error = '';
  item.pct = 0;
  processQueue();
}

function clearFinished() {
  for (let i = queue.length - 1; i >= 0; i -= 1) {
    if (queue[i].status !== 'uploading' && queue[i].status !== 'queued') {
      queue.splice(i, 1);
    }
  }
}

function containsNode(node) {
  if (!(node instanceof Node)) return false;
  return Boolean(rootRef.value && rootRef.value.contains(node));
}

watch(
  () => props.open,
  (isOpen) => {
    if (isOpen) {
      navigateTo(currentPath.value);
    } else {
      drawerDragDepth = 0;
      drawerDragActive.value = false;
    }
  }
);

defineExpose({
  enqueueFiles,
  containsNode,
  refresh,
});
</script>

<style scoped>
.ft-drawer {
  position: fixed;
  top: 56px;
  right: 12px;
  bottom: 12px;
  width: min(410px, calc(100vw - 24px));
  z-index: 1065;
  display: flex;
  flex-direction: column;
  background: rgba(20, 22, 27, 0.94);
  color: #f3f4f6;
  border: 1px solid rgba(255, 255, 255, 0.14);
  border-radius: 14px;
  backdrop-filter: blur(18px);
  -webkit-backdrop-filter: blur(18px);
  box-shadow: 0 18px 46px rgba(0, 0, 0, 0.52);
  overflow: hidden;
  user-select: none;
  font-size: 13px;
}

.ft-drawer-drop-active {
  border-color: rgba(96, 165, 250, 0.85);
}

.ft-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
  padding: 11px 12px;
  border-bottom: 1px solid rgba(255, 255, 255, 0.1);
}

.ft-title-group {
  display: flex;
  align-items: center;
  gap: 7px;
  font-weight: 600;
  font-size: 14px;
}

.ft-header-actions {
  display: flex;
  align-items: center;
  gap: 5px;
}

.ft-btn {
  display: inline-flex;
  align-items: center;
  gap: 5px;
  border: 1px solid rgba(255, 255, 255, 0.18);
  border-radius: 8px;
  padding: 4px 10px;
  font-size: 12px;
  font-weight: 500;
  cursor: pointer;
  transition: background 0.15s ease, border-color 0.15s ease;
}

.ft-btn-primary {
  background: #2563eb;
  border-color: #3b82f6;
  color: #fff;
}

.ft-btn-primary:hover {
  background: #1d4ed8;
}

.ft-icon-btn {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  width: 28px;
  height: 28px;
  border: 1px solid rgba(255, 255, 255, 0.12);
  border-radius: 7px;
  background: rgba(255, 255, 255, 0.06);
  color: #e5e7eb;
  cursor: pointer;
}

.ft-icon-btn:hover:not(:disabled) {
  background: rgba(255, 255, 255, 0.14);
}

.ft-icon-btn.active {
  background: rgba(59, 130, 246, 0.25);
  border-color: rgba(96, 165, 250, 0.55);
  color: #93c5fd;
}

.ft-icon-btn:disabled {
  opacity: 0.4;
  cursor: not-allowed;
}

.ft-mini-btn {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  width: 20px;
  height: 20px;
  border: none;
  border-radius: 5px;
  background: transparent;
  color: #9ca3af;
  cursor: pointer;
}

.ft-mini-btn:hover {
  background: rgba(255, 255, 255, 0.12);
  color: #fff;
}

.ft-link-btn {
  border: none;
  background: transparent;
  color: #93c5fd;
  font-size: 11px;
  cursor: pointer;
  padding: 0;
}

.ft-link-btn:hover {
  text-decoration: underline;
}

.ft-dir-config {
  padding: 9px 12px;
  border-bottom: 1px solid rgba(255, 255, 255, 0.1);
  background: rgba(59, 130, 246, 0.08);
  display: flex;
  flex-direction: column;
  gap: 6px;
}

.ft-dir-config-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
  font-size: 11px;
  font-weight: 500;
  color: #cbd5e1;
}

.ft-dir-config-row {
  display: flex;
  align-items: center;
  gap: 6px;
}

.ft-dir-input {
  flex: 1;
  min-width: 0;
  padding: 5px 8px;
  border-radius: 7px;
  border: 1px solid rgba(255, 255, 255, 0.16);
  background: rgba(0, 0, 0, 0.3);
  color: #f9fafb;
  font-size: 12px;
  outline: none;
  user-select: text;
}

.ft-dir-input:focus {
  border-color: rgba(96, 165, 250, 0.8);
}

.ft-dir-config-hint {
  font-size: 11px;
  color: #9ca3af;
}

.ft-pin-btn {
  flex-shrink: 0;
  display: inline-flex;
  align-items: center;
  gap: 4px;
  padding: 3px 7px;
  border-radius: 7px;
  border: 1px solid rgba(96, 165, 250, 0.4);
  background: rgba(59, 130, 246, 0.16);
  color: #bfdbfe;
  font-size: 11px;
  cursor: pointer;
}

.ft-pin-btn:hover:not(:disabled) {
  background: rgba(59, 130, 246, 0.32);
  color: #fff;
}

.ft-pin-btn:disabled {
  opacity: 0.45;
  cursor: not-allowed;
}

.ft-queue {
  border-bottom: 1px solid rgba(255, 255, 255, 0.1);
  background: rgba(255, 255, 255, 0.03);
  padding: 8px 12px;
  max-height: 145px;
  overflow-y: auto;
}

.ft-queue-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
  font-size: 11px;
  color: #9ca3af;
  margin-bottom: 6px;
}

.ft-queue-list {
  display: flex;
  flex-direction: column;
  gap: 6px;
}

.ft-queue-item {
  display: flex;
  flex-direction: column;
  gap: 3px;
}

.ft-queue-row {
  display: flex;
  align-items: center;
  gap: 6px;
}

.ft-queue-name {
  flex: 1;
  min-width: 0;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
  font-size: 12px;
}

.ft-queue-meta {
  font-size: 11px;
  color: #9ca3af;
  display: inline-flex;
  align-items: center;
}

.ft-progress-track {
  height: 4px;
  border-radius: 999px;
  background: rgba(255, 255, 255, 0.12);
  overflow: hidden;
}

.ft-progress-fill {
  height: 100%;
  background: linear-gradient(90deg, #3b82f6, #60a5fa);
  transition: width 0.12s linear;
}

.ft-queue-err {
  font-size: 11px;
  color: #fca5a5;
}

.ft-shortcuts {
  display: flex;
  flex-wrap: wrap;
  gap: 6px;
  padding: 8px 12px 6px;
}

.ft-chip {
  border: 1px solid rgba(255, 255, 255, 0.14);
  background: rgba(255, 255, 255, 0.06);
  color: #e5e7eb;
  border-radius: 999px;
  padding: 3px 10px;
  font-size: 12px;
  cursor: pointer;
}

.ft-chip:hover {
  background: rgba(255, 255, 255, 0.14);
}

.ft-chip.active {
  background: rgba(59, 130, 246, 0.28);
  border-color: rgba(96, 165, 250, 0.65);
  color: #dbeafe;
}

.ft-nav {
  padding: 6px 12px 8px;
  display: flex;
  flex-direction: column;
  gap: 6px;
  border-bottom: 1px solid rgba(255, 255, 255, 0.08);
}

.ft-path-row {
  display: flex;
  align-items: center;
  gap: 6px;
}

.ft-breadcrumb {
  flex: 1;
  min-width: 0;
  display: flex;
  align-items: center;
  gap: 2px;
  overflow-x: auto;
  white-space: nowrap;
  scrollbar-width: none;
  font-size: 12px;
  color: #9ca3af;
}

.ft-breadcrumb::-webkit-scrollbar {
  display: none;
}

.ft-crumb-root,
.ft-crumb-btn {
  border: none;
  background: transparent;
  color: #cbd5e1;
  padding: 1px 3px;
  border-radius: 4px;
  cursor: pointer;
  font-size: 12px;
}

.ft-crumb-root:hover,
.ft-crumb-btn:hover {
  background: rgba(255, 255, 255, 0.1);
  color: #fff;
}

.ft-crumb-btn.current {
  color: #fff;
  font-weight: 500;
}

.ft-crumb-sep {
  opacity: 0.45;
}

.ft-search-row {
  display: flex;
  align-items: center;
  gap: 6px;
  padding: 4px 8px;
  border-radius: 8px;
  border: 1px solid rgba(255, 255, 255, 0.12);
  background: rgba(0, 0, 0, 0.25);
}

.ft-search-icon {
  color: #9ca3af;
  flex-shrink: 0;
}

.ft-search-input {
  flex: 1;
  min-width: 0;
  border: none;
  outline: none;
  background: transparent;
  color: #f9fafb;
  font-size: 12px;
  user-select: text;
}

.ft-search-input::placeholder {
  color: #6b7280;
}

.ft-error {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
  padding: 7px 12px;
  background: rgba(220, 38, 38, 0.22);
  border-bottom: 1px solid rgba(248, 113, 113, 0.35);
  color: #fecaca;
  font-size: 12px;
}

.ft-list {
  flex: 1;
  min-height: 0;
  overflow-y: auto;
  padding: 6px;
}

.ft-empty {
  padding: 36px 16px;
  text-align: center;
  color: #9ca3af;
  font-size: 12px;
}

.ft-entry {
  display: flex;
  align-items: center;
  gap: 9px;
  padding: 7px 9px;
  border-radius: 8px;
  cursor: pointer;
  transition: background 0.12s ease;
}

.ft-entry:hover {
  background: rgba(255, 255, 255, 0.08);
}

.ft-entry-icon {
  flex-shrink: 0;
  display: flex;
  align-items: center;
  justify-content: center;
}

.ft-icon-folder {
  color: #60a5fa;
}

.ft-icon-doc {
  color: #93c5fd;
}

.ft-icon-sheet {
  color: #4ade80;
}

.ft-icon-img {
  color: #f472b6;
}

.ft-icon-archive {
  color: #fbbf24;
}

.ft-icon-file {
  color: #cbd5e1;
}

.ft-entry-info {
  flex: 1;
  min-width: 0;
}

.ft-entry-name {
  font-size: 13px;
  color: #f3f4f6;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.ft-entry-sub {
  font-size: 11px;
  color: #9ca3af;
  display: flex;
  align-items: center;
  gap: 5px;
}

.ft-dot {
  opacity: 0.5;
}

.ft-dl-btn {
  flex-shrink: 0;
  display: inline-flex;
  align-items: center;
  justify-content: center;
  width: 28px;
  height: 28px;
  border-radius: 7px;
  color: #93c5fd;
  background: rgba(59, 130, 246, 0.14);
  text-decoration: none;
}

.ft-dl-btn:hover {
  background: rgba(59, 130, 246, 0.32);
  color: #fff;
}

.ft-dir-chevron {
  flex-shrink: 0;
  color: #6b7280;
}

.ft-footer {
  padding: 7px 12px;
  border-top: 1px solid rgba(255, 255, 255, 0.08);
  font-size: 11px;
  color: #9ca3af;
  text-align: center;
}

.ft-drop-mask {
  position: absolute;
  inset: 0;
  z-index: 10;
  background: rgba(15, 23, 42, 0.88);
  border: 2px dashed rgba(96, 165, 250, 0.85);
  border-radius: 14px;
  display: flex;
  flex-direction: column;
  align-items: center;
  justify-content: center;
  gap: 8px;
  color: #dbeafe;
  pointer-events: none;
}

.ft-drop-mask-text {
  font-size: 14px;
  font-weight: 600;
}

.ft-drop-mask-sub {
  font-size: 12px;
  color: #93c5fd;
}

.ft-spin {
  animation: ft-spin 0.85s linear infinite;
}

@keyframes ft-spin {
  to {
    transform: rotate(360deg);
  }
}
</style>
