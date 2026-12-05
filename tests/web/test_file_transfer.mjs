import assert from 'node:assert/strict';
import test from 'node:test';
import {
  abortUploadSession,
  buildDownloadUrl,
  computePacingDelayMs,
  formatFileSize,
  listFiles,
  setDefaultUploadDir,
  uploadFileChunked,
} from '../../src_assets/common/assets/web/play/file_transfer.js';

function makeJsonRes(body, status = 200) {
  return {
    ok: status >= 200 && status < 300,
    status,
    async json() {
      return body;
    },
  };
}

function makeFakeFile(name, byteLength) {
  const bytes = new Uint8Array(byteLength);
  for (let i = 0; i < byteLength; i++) bytes[i] = i & 0xff;
  return {
    name,
    size: byteLength,
    slice(start, end) {
      return bytes.subarray(start, end);
    },
  };
}

async function withMockFetch(handler, fn) {
  const prev = globalThis.fetch;
  globalThis.fetch = handler;
  try {
    return await fn();
  } finally {
    globalThis.fetch = prev;
  }
}

test('buildDownloadUrl and formatFileSize handle encoding and negative values', () => {
  assert.equal(buildDownloadUrl('a/b c#1.txt'), '/api/files/download?path=a%2Fb%20c%231.txt');
  assert.equal(formatFileSize(-123), '0 B');
  assert.equal(formatFileSize(Number.NaN), '0 B');
  assert.equal(formatFileSize(0), '0 B');
  assert.equal(formatFileSize(1536), '1.5 KB');
  assert.equal(formatFileSize(2 * 1024 * 1024), '2.0 MB');
});

test('listFiles and setDefaultUploadDir reject 200 non-JSON responses', async () => {
  await withMockFetch(
    async () => ({
      ok: true,
      status: 200,
      async json() {
        throw new SyntaxError('Unexpected token <');
      },
    }),
    async () => {
      await assert.rejects(() => listFiles('Downloads'), /Invalid JSON response/);
      await assert.rejects(() => setDefaultUploadDir('Downloads'), /Invalid JSON response/);
    }
  );
});

test('uploadFileChunked uploads chunks, retries 5xx once, and finishes', async () => {
  const calls = [];
  let chunk1Attempts = 0;
  await withMockFetch(
    async (url, opts) => {
      calls.push({ url, method: opts.method, keepalive: opts.keepalive });
      if (url === '/api/files/upload/init') {
        return makeJsonRes({ status: true, uploadId: 'u-1', chunkSize: 256 * 1024 });
      }
      if (url.startsWith('/api/files/upload/chunk?uploadId=u-1&offset=0')) {
        chunk1Attempts += 1;
        if (chunk1Attempts === 1) {
          return makeJsonRes({ status: false, error: 'transient' }, 500);
        }
        return makeJsonRes({ status: true, receivedBytes: 256 * 1024 });
      }
      if (url.startsWith('/api/files/upload/chunk?uploadId=u-1&offset=262144')) {
        return makeJsonRes({ status: true, receivedBytes: 300 * 1024 });
      }
      if (url === '/api/files/upload/finish') {
        return makeJsonRes({ status: true, filename: 'demo.bin', size: 300 * 1024 });
      }
      throw new Error(`Unexpected URL ${url}`);
    },
    async () => {
      const progress = [];
      const res = await uploadFileChunked(makeFakeFile('demo.bin', 300 * 1024), {
        dir: 'Downloads',
        onProgress: (p) => progress.push(p.pct),
      });
      assert.equal(res.filename, 'demo.bin');
      assert.equal(chunk1Attempts, 2);
      assert.deepEqual(progress, [0, 85, 100]);
    }
  );
});

test('uploadFileChunked aborts server session with keepalive when cancelled right after init', async () => {
  const controller = new AbortController();
  const abortedPayloads = [];

  await withMockFetch(
    async (url, opts) => {
      if (url === '/api/files/upload/init') {
        // Simulate cancellation arriving while init response is being read
        controller.abort();
        return makeJsonRes({ status: true, uploadId: 'orphan-42', chunkSize: 256 * 1024 });
      }
      if (url === '/api/files/upload/abort') {
        abortedPayloads.push({ body: JSON.parse(opts.body), keepalive: opts.keepalive });
        return makeJsonRes({ status: true, aborted: true });
      }
      throw new Error(`Unexpected URL ${url}`);
    },
    async () => {
      await assert.rejects(
        () => uploadFileChunked(makeFakeFile('big.bin', 1024), { signal: controller.signal }),
        (err) => err?.name === 'AbortError'
      );
      assert.equal(abortedPayloads.length, 1);
      assert.equal(abortedPayloads[0].body.uploadId, 'orphan-42');
      assert.equal(abortedPayloads[0].keepalive, true);
    }
  );
});

test('abortUploadSession sends keepalive POST', async () => {
  let seen = null;
  await withMockFetch(
    async (url, opts) => {
      seen = { url, opts };
      return makeJsonRes({ status: true });
    },
    async () => {
      await abortUploadSession('sid-99');
      assert.equal(seen.url, '/api/files/upload/abort');
      assert.equal(seen.opts.keepalive, true);
      assert.deepEqual(JSON.parse(seen.opts.body), { uploadId: 'sid-99' });
    }
  );
});

test('computePacingDelayMs and uploadFileChunked throttle inter-chunk uploads when maxBytesPerSecond is set', async () => {
  assert.equal(computePacingDelayMs(1_000_000, 10, 0), 0);
  assert.equal(computePacingDelayMs(1_000_000, 10, -5), 0);
  assert.equal(computePacingDelayMs(1_000_000, 20, 10_000_000), 80);
  assert.equal(computePacingDelayMs(1_000_000, 150, 10_000_000), 0);

  let fakeNow = 1000;
  const startedAt = Date.now();
  await withMockFetch(
    async (url) => {
      if (url === '/api/files/upload/init') {
        return makeJsonRes({ status: true, uploadId: 'u-pace', chunkSize: 256 * 1024 });
      }
      if (url.startsWith('/api/files/upload/chunk')) {
        fakeNow += 5;
        return makeJsonRes({ status: true });
      }
      if (url === '/api/files/upload/finish') {
        return makeJsonRes({ status: true, filename: 'paced.bin' });
      }
      throw new Error(`Unexpected URL ${url}`);
    },
    async () => {
      const res = await uploadFileChunked(makeFakeFile('paced.bin', 300 * 1024), {
        // 256 KiB at 8 MiB/s ~= 32ms target - 5ms elapsed => ~27ms inter-chunk sleep
        maxBytesPerSecond: 8 * 1024 * 1024,
        now: () => fakeNow,
      });
      assert.equal(res.filename, 'paced.bin');
      assert.ok(Date.now() - startedAt >= 15);
    }
  );
});
