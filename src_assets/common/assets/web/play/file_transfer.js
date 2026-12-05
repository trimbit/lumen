/**
 * Chunked HTTPS upload + directory browsing client for Lumen Web UI file transfer.
 */

export const MAX_FILE_SIZE_BYTES = 100 * 1024 * 1024;
export const DEFAULT_CHUNK_SIZE_BYTES = 4 * 1024 * 1024;

async function parseJsonResponse(res) {
  let data = null;
  try {
    data = await res.json();
  } catch {
    data = null;
  }
  if (!res.ok || !data || typeof data !== 'object' || data.status === false) {
    const err = new Error(
      (data && typeof data === 'object' && data.error) ||
        (!res.ok ? `HTTP ${res.status}` : `Invalid JSON response (HTTP ${res.status})`)
    );
    err.status = res.status;
    throw err;
  }
  return data;
}

export async function listFiles(path = '', { includeHidden = false, signal } = {}) {
  const params = new URLSearchParams();
  if (path) params.set('path', path);
  if (includeHidden) params.set('hidden', '1');
  const qs = params.toString();
  const res = await fetch(qs ? `/api/files/list?${qs}` : '/api/files/list', {
    method: 'GET',
    credentials: 'same-origin',
    cache: 'no-store',
    signal,
  });
  return parseJsonResponse(res);
}

export function buildDownloadUrl(path) {
  return `/api/files/download?path=${encodeURIComponent(path || '')}`;
}

export async function setDefaultUploadDir(defaultDir = '') {
  const res = await fetch('/api/files/config', {
    method: 'POST',
    credentials: 'same-origin',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ defaultDir }),
  });
  return parseJsonResponse(res);
}

export async function abortUploadSession(uploadId) {
  if (!uploadId) return;
  try {
    await fetch('/api/files/upload/abort', {
      method: 'POST',
      credentials: 'same-origin',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ uploadId }),
      keepalive: true,
    });
  } catch {
    // Best-effort cleanup
  }
}

async function sleepMs(ms, signal) {
  if (signal?.aborted) {
    throw new DOMException('Upload cancelled', 'AbortError');
  }
  await new Promise((resolve, reject) => {
    const timer = setTimeout(() => {
      signal?.removeEventListener('abort', onAbort);
      resolve();
    }, ms);
    const onAbort = () => {
      clearTimeout(timer);
      reject(new DOMException('Upload cancelled', 'AbortError'));
    };
    signal?.addEventListener('abort', onAbort, { once: true });
  });
}

/**
 * Compute pacing delay (ms) needed to keep chunk upload throughput within maxBytesPerSecond.
 */
export function computePacingDelayMs(bytesSent, elapsedMs, maxBytesPerSecond) {
  const rate = Number(maxBytesPerSecond);
  if (!Number.isFinite(rate) || rate <= 0 || !Number.isFinite(bytesSent) || bytesSent <= 0) {
    return 0;
  }
  const targetMs = (bytesSent / rate) * 1000;
  const elapsed = Number.isFinite(elapsedMs) && elapsedMs > 0 ? elapsedMs : 0;
  return Math.max(0, Math.round(targetMs - elapsed));
}

/**
 * Upload a browser File object in sequential binary chunks with per-chunk retry and abort cleanup.
 */
export async function uploadFileChunked(
  file,
  { dir = '', maxFileSize = MAX_FILE_SIZE_BYTES, maxBytesPerSecond = 0, now = () => Date.now(), onProgress, signal } = {}
) {
  if (!file) {
    throw new Error('No file provided');
  }
  if (file.size > maxFileSize) {
    const err = new Error(`File exceeds limit (${formatFileSize(maxFileSize)})`);
    err.code = 'FILE_TOO_LARGE';
    throw err;
  }

  if (signal?.aborted) {
    throw new DOMException('Upload cancelled', 'AbortError');
  }

  let uploadId = '';
  try {
    const initRes = await fetch('/api/files/upload/init', {
      method: 'POST',
      credentials: 'same-origin',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({
        dir,
        filename: file.name,
        size: file.size,
      }),
      signal,
    });
    const initData = await parseJsonResponse(initRes);
    if (typeof initData.uploadId !== 'string' || !initData.uploadId) {
      throw new Error('Invalid upload session response: missing uploadId');
    }
    uploadId = initData.uploadId;
    if (signal?.aborted) {
      throw new DOMException('Upload cancelled', 'AbortError');
    }
    const chunkSize = Math.max(
      256 * 1024,
      Math.min(Number(initData.chunkSize) || DEFAULT_CHUNK_SIZE_BYTES, 8 * 1024 * 1024)
    );

    let offset = 0;
    onProgress?.({ loaded: 0, total: file.size, pct: file.size === 0 ? 100 : 0 });

    while (offset < file.size) {
      if (signal?.aborted) {
        throw new DOMException('Upload cancelled', 'AbortError');
      }
      const end = Math.min(file.size, offset + chunkSize);
      const slice = file.slice(offset, end);
      const chunkBytes = end - offset;
      const chunkStartedAt = now();

      let attempt = 0;
      const maxAttempts = 3;
      while (true) {
        attempt += 1;
        try {
          const chunkUrl = `/api/files/upload/chunk?uploadId=${encodeURIComponent(uploadId)}&offset=${offset}`;
          const chunkRes = await fetch(chunkUrl, {
            method: 'POST',
            credentials: 'same-origin',
            headers: { 'Content-Type': 'application/octet-stream' },
            body: slice,
            signal,
          });
          await parseJsonResponse(chunkRes);
          break;
        } catch (err) {
          if (signal?.aborted || err?.name === 'AbortError') {
            throw err;
          }
          const retryable = !err?.status || err.status >= 500;
          if (!retryable || attempt >= maxAttempts) {
            throw err;
          }
          await sleepMs(600 * attempt, signal);
        }
      }

      offset = end;
      const pct = file.size > 0 ? Math.min(100, Math.round((offset / file.size) * 100)) : 100;
      onProgress?.({ loaded: offset, total: file.size, pct });

      if (offset < file.size && maxBytesPerSecond > 0) {
        const delayMs = computePacingDelayMs(chunkBytes, now() - chunkStartedAt, maxBytesPerSecond);
        if (delayMs > 0) {
          await sleepMs(delayMs, signal);
        }
      }
    }

    const finishRes = await fetch('/api/files/upload/finish', {
      method: 'POST',
      credentials: 'same-origin',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ uploadId }),
      signal,
    });
    const finishData = await parseJsonResponse(finishRes);
    uploadId = '';
    return finishData;
  } catch (err) {
    if (uploadId) {
      await abortUploadSession(uploadId);
    }
    throw err;
  }
}

export function formatFileSize(bytes) {
  const raw = Number(bytes);
  const n = Number.isFinite(raw) && raw > 0 ? raw : 0;
  if (n < 1024) return `${n} B`;
  if (n < 1024 * 1024) return `${(n / 1024).toFixed(n < 10 * 1024 ? 1 : 0)} KB`;
  if (n < 1024 * 1024 * 1024) return `${(n / (1024 * 1024)).toFixed(1)} MB`;
  return `${(n / (1024 * 1024 * 1024)).toFixed(2)} GB`;
}

export function formatModifiedTime(mtimeMs, locale = '') {
  const ts = Number(mtimeMs);
  if (!Number.isFinite(ts) || ts <= 0) return '';
  const diffSec = Math.max(0, Math.floor((Date.now() - ts) / 1000));
  const isZh = String(locale || '').toLowerCase().startsWith('zh');
  if (diffSec < 60) return isZh ? '刚刚' : 'just now';
  if (diffSec < 3600) {
    const mins = Math.floor(diffSec / 60);
    return isZh ? `${mins} 分钟前` : `${mins}m ago`;
  }
  if (diffSec < 86400) {
    const hrs = Math.floor(diffSec / 3600);
    return isZh ? `${hrs} 小时前` : `${hrs}h ago`;
  }
  const d = new Date(ts);
  const pad = (v) => String(v).padStart(2, '0');
  const now = new Date();
  if (d.getFullYear() === now.getFullYear()) {
    return `${pad(d.getMonth() + 1)}-${pad(d.getDate())} ${pad(d.getHours())}:${pad(d.getMinutes())}`;
  }
  return `${d.getFullYear()}-${pad(d.getMonth() + 1)}-${pad(d.getDate())}`;
}
