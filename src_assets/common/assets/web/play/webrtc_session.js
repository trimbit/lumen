/**
 * Generic WebRTC streaming session manager for Lumen (/play).
 *
 * Wire contract:
 *   GET  /api/webrtc/config -> { apps, codecs, micEnabled, clipboardEnabled, defaultPacketsize, iceServers, hasTurnRelay }
 *   POST /api/webrtc/offer  -> { sessionId, sdp, type: "answer", negotiated }
 *   POST /api/webrtc/stop   -> { sessionId }
 */

const ICE_GATHER_TIMEOUT_MS = 800;
const ICE_GATHER_TIMEOUT_EXTERNAL_MS = 2500;
const ICE_GATHER_HOST_SETTLE_MS = 60;
const ICE_GATHER_MDNS_SETTLE_MS = 100;
const ICE_GATHER_SRFLX_SETTLE_MS = 150;
const ICE_GATHER_SRFLX_WITH_TURN_SETTLE_MS = 350;
const ICE_GATHER_RELAY_SETTLE_MS = 150;
const STATS_INTERVAL_ACTIVE_MS = 1000;
const STATS_INTERVAL_IDLE_MS = 5000;
const STATS_TELEMETRY_IDLE_MS = 5000;
const STATS_TELEMETRY_JITTER_TOLERANCE_MS = 250;
const JITTER_CLEAN_HOLD_MS = 3000;
const ULTRA_JITTER_LOSS_THRESHOLD_PCT = 0.5;
const ULTRA_JITTER_MIN_ELEVATED_MS = 4;
const DECODER_WATCHDOG_INTERVAL_MS = 700;
const DECODER_WATCHDOG_MIN_WINDOW_MS = 600;
const DECODER_WATCHDOG_MAX_WINDOW_MS = 2500;
const DECODER_WATCHDOG_MIN_PACKETS = 30;
const DECODER_WATCHDOG_IDR_COOLDOWN_MS = 2000;
const DECODER_WATCHDOG_RVFC_RECENT_MS = 600;
const DECODER_WATCHDOG_RVFC_STALL_STREAK_FOR_IDR = 2;

export function resolveStatsPollingIntervalMs({
  uiVisible = true,
  abrActive = false,
  jitterMode = 'ultra',
  jitterElevated = false,
} = {}) {
  if (uiVisible || abrActive || jitterMode === 'balanced' || jitterElevated) {
    return STATS_INTERVAL_ACTIVE_MS;
  }
  return STATS_INTERVAL_IDLE_MS;
}
const MOTION_BUFFER_HIGH_WATER = 65536;
const CONTROL_BUFFER_HIGH_WATER = 1024 * 1024;
const DEFAULT_MAX_SCTP_MESSAGE_SIZE = 256 * 1024;
export const CLIPBOARD_INLINE_THRESHOLD_BYTES = 60_000;
export const CLIPBOARD_MAX_BLOB_BYTES = 64 * 1024 * 1024;
export const CLIPBOARD_FILE_OFFER_MIME = 'application/vnd.sunshine.file-offer+json';
const CLIPBOARD_OFFER_ID_RE = /^[0-9a-f]{64}$/;
const CLIPBOARD_BLOB_ID_RE = /^[A-Za-z0-9_-]{1,128}$/;

export function resolveJitterBufferTarget({
  jitterMode = 'ultra',
  lossPct = 0,
  rttMs = 0,
  jitterMs = 0,
  baselineRttMs = null,
  now = 0,
  cleanSinceMs = null,
} = {}) {
  let nextBaselineRttMs = baselineRttMs;
  if (Number.isFinite(rttMs) && rttMs > 0) {
    if (nextBaselineRttMs === null || !Number.isFinite(nextBaselineRttMs)) {
      nextBaselineRttMs = rttMs;
    } else if (rttMs < nextBaselineRttMs) {
      nextBaselineRttMs = nextBaselineRttMs * 0.75 + rttMs * 0.25;
    } else {
      nextBaselineRttMs = nextBaselineRttMs * 0.95 + rttMs * 0.05;
    }
  }
  const rttSpikeMs =
    nextBaselineRttMs !== null && Number.isFinite(rttMs) && rttMs > nextBaselineRttMs
      ? rttMs - nextBaselineRttMs
      : 0;

  let targetMs = null;
  let nextCleanSinceMs = cleanSinceMs;

  if (jitterMode === 'balanced') {
    if (lossPct > 0) {
      nextCleanSinceMs = null;
      targetMs = Math.round(clamp(1.5 * rttMs + 15, 25, 60));
    } else if (rttSpikeMs >= 15 || jitterMs >= 6) {
      nextCleanSinceMs = null;
      targetMs = Math.round(clamp(20 + rttSpikeMs * 0.6 + jitterMs * 2, 25, 60));
    } else {
      if (nextCleanSinceMs === null) {
        nextCleanSinceMs = now;
      }
      if (now - nextCleanSinceMs >= JITTER_CLEAN_HOLD_MS) {
        targetMs = 20;
      }
    }
  } else if (lossPct >= ULTRA_JITTER_LOSS_THRESHOLD_PCT) {
    nextCleanSinceMs = null;
    targetMs = Math.round(clamp(1.5 * rttMs, ULTRA_JITTER_MIN_ELEVATED_MS, 40));
  } else {
    if (nextCleanSinceMs === null) {
      nextCleanSinceMs = now;
    }
    if (now - nextCleanSinceMs >= JITTER_CLEAN_HOLD_MS) {
      targetMs = 0;
    }
  }

  return { targetMs, nextCleanSinceMs, nextBaselineRttMs };
}

export function parseClipboardFileOffer(raw) {
  if (!raw || typeof raw !== 'object') return null;
  const id = typeof raw.id === 'string' ? raw.id : '';
  if (!CLIPBOARD_OFFER_ID_RE.test(id)) return null;

  let entries = [];
  let legacy = false;
  if (Array.isArray(raw.files)) {
    entries = raw.files
      .map((entry, idx) => {
        if (!entry || typeof entry !== 'object' || typeof entry.path !== 'string' || !entry.path) {
          return null;
        }
        return {
          index: idx,
          path: entry.path,
          name: entry.path.split('/').pop() || entry.path,
          size: Number.isFinite(Number(entry.size)) && Number(entry.size) >= 0 ? Number(entry.size) : 0,
          dir: Boolean(entry.dir),
        };
      })
      .filter(Boolean);
  } else if (typeof raw.name === 'string' && raw.name && !raw.name.includes('/')) {
    legacy = true;
    entries = [
      {
        index: 0,
        path: raw.name,
        name: raw.name,
        size: Number.isFinite(Number(raw.size)) && Number(raw.size) >= 0 ? Number(raw.size) : 0,
        dir: false,
      },
    ];
  }

  const downloadableFiles = entries.filter((e) => !e.dir);
  if (downloadableFiles.length === 0) return null;

  const computedTotal = downloadableFiles.reduce((acc, e) => acc + e.size, 0);
  const totalSize =
    Number.isFinite(Number(raw.total_size)) && Number(raw.total_size) >= 0
      ? Number(raw.total_size)
      : computedTotal;
  const expiresIn =
    Number.isFinite(Number(raw.expires_in)) && Number(raw.expires_in) > 0
      ? Math.min(3600, Math.round(Number(raw.expires_in)))
      : 3600;

  return {
    id,
    legacy,
    entries,
    downloadableFiles,
    totalSize,
    expiresIn,
  };
}

export function buildClipboardFileDownloadUrl(offerId, index, legacy = false) {
  const safeId = encodeURIComponent(String(offerId || ''));
  if (legacy) {
    return `/api/webrtc/clipboard/file-transfer/${safeId}`;
  }
  return `/api/webrtc/clipboard/file-transfer/${safeId}/${encodeURIComponent(String(index))}`;
}
const CSRF_HEADER = 'X-CSRF-Token';
export const CLIENT_ID_STORAGE_KEY = 'lumen.play.clientId.v1';
const CLIENT_ID_RE = /^[A-Za-z0-9_-]{8,64}$/;
let memoryFallbackClientId = '';
let csrfHeadersProvider = null;

export function setCsrfHeadersProvider(provider) {
  csrfHeadersProvider = typeof provider === 'function' ? provider : null;
}

function readCookieValue(cookieHeader, name) {
  if (!cookieHeader || !name) return '';
  const pairs = String(cookieHeader).split(';');
  for (const rawPair of pairs) {
    const idx = rawPair.indexOf('=');
    if (idx <= 0) continue;
    const key = rawPair.slice(0, idx).trim();
    if (key === name) {
      return decodeURIComponent(rawPair.slice(idx + 1).trim());
    }
  }
  return '';
}

function readFallbackCsrfHeaders() {
  const cookieHeader = globalThis.document?.cookie;
  if (!cookieHeader) return {};
  const locationPort = globalThis.window?.location?.port;
  const candidates = [];
  if (locationPort) {
    const p = Number(locationPort);
    if (Number.isInteger(p) && p > 1) {
      candidates.push(`__Host-sunshine_csrf_${p - 1}`);
      candidates.push(`__Host-sunshine_csrf_${p}`);
    }
  }
  candidates.push('__Host-sunshine_csrf');
  for (const name of candidates) {
    const value = readCookieValue(cookieHeader, name);
    if (value) return { [CSRF_HEADER]: value };
  }
  for (const rawPair of String(cookieHeader).split(';')) {
    const idx = rawPair.indexOf('=');
    if (idx <= 0) continue;
    const key = rawPair.slice(0, idx).trim();
    if (key === '__Host-sunshine_csrf' || key.startsWith('__Host-sunshine_csrf_')) {
      const value = decodeURIComponent(rawPair.slice(idx + 1).trim());
      if (value) return { [CSRF_HEADER]: value };
    }
  }
  return {};
}

export function getCsrfHeaders() {
  if (csrfHeadersProvider) {
    try {
      const provided = csrfHeadersProvider();
      if (provided && typeof provided === 'object') {
        return { ...provided };
      }
    } catch (_) {
      // Fall back to cookie extraction
    }
  }
  return readFallbackCsrfHeaders();
}

function generateClientUuid() {
  if (typeof globalThis.crypto?.randomUUID === 'function') {
    return globalThis.crypto.randomUUID();
  }
  const bytes = new Uint8Array(16);
  if (typeof globalThis.crypto?.getRandomValues === 'function') {
    globalThis.crypto.getRandomValues(bytes);
  } else {
    for (let i = 0; i < bytes.length; i += 1) {
      bytes[i] = Math.floor(Math.random() * 256);
    }
  }
  bytes[6] = (bytes[6] & 0x0f) | 0x40;
  bytes[8] = (bytes[8] & 0x3f) | 0x80;
  const hex = Array.from(bytes, (b) => b.toString(16).padStart(2, '0')).join('');
  return `${hex.slice(0, 8)}-${hex.slice(8, 12)}-${hex.slice(12, 16)}-${hex.slice(16, 20)}-${hex.slice(20)}`;
}

export function getOrCreateClientId(storage) {
  let targetStorage = storage;
  if (targetStorage === undefined && typeof globalThis.localStorage !== 'undefined') {
    targetStorage = globalThis.localStorage;
  }
  if (targetStorage && typeof targetStorage.getItem === 'function') {
    try {
      const existing = String(targetStorage.getItem(CLIENT_ID_STORAGE_KEY) || '').trim();
      if (CLIENT_ID_RE.test(existing)) {
        return existing;
      }
      const created = generateClientUuid();
      if (typeof targetStorage.setItem === 'function') {
        targetStorage.setItem(CLIENT_ID_STORAGE_KEY, created);
      }
      return created;
    } catch (_) {
      // Fall through to in-memory session clientId when storage is blocked
    }
  }
  if (!CLIENT_ID_RE.test(memoryFallbackClientId)) {
    memoryFallbackClientId = generateClientUuid();
  }
  return memoryFallbackClientId;
}

export function normalizeCustomScreenMode(value) {
  const num = Number(value);
  if (Number.isInteger(num) && num >= 0 && num <= 4) {
    return num;
  }
  return -1;
}

export function normalizeServerCapabilities(cfg = {}) {
  const platform = typeof cfg?.platform === 'string' ? cfg.platform.trim().toLowerCase() : '';
  const isWin = platform === 'windows' || platform === 'win32';
  const isMac = platform === 'macos' || platform === 'darwin' || platform === '';
  const caps = cfg && typeof cfg.capabilities === 'object' && cfg.capabilities !== null ? cfg.capabilities : null;
  const pick = (key, fallback) => (caps && typeof caps[key] === 'boolean' ? caps[key] : fallback);
  return {
    hidpiScale: pick('hidpiScale', isMac || isWin),
    localCursor: pick('localCursor', isMac && !isWin),
    adaptiveResolution: pick('adaptiveResolution', isMac && !isWin),
    virtualDisplay: pick('virtualDisplay', isWin),
    mic: pick('mic', Boolean(cfg?.micEnabled)),
    clipboard: pick('clipboard', Boolean(cfg?.clipboardEnabled)),
    fileTransfer: pick('fileTransfer', true),
  };
}

export function buildOfferPayload(options = {}, sdp = '', { micActive = false, effectiveForceRelay = false, clientId } = {}) {
  const resolvedClientId = CLIENT_ID_RE.test(String(clientId || '').trim())
    ? String(clientId).trim()
    : getOrCreateClientId();
  return {
    sdp,
    type: 'offer',
    clientId: resolvedClientId,
    width: options.width,
    height: options.height,
    fps: options.fps,
    bitrateKbps: options.bitrateKbps,
    scale: options.scale,
    codec: options.codec,
    appid: options.appid,
    useVdd: Boolean(options.useVdd),
    customScreenMode: normalizeCustomScreenMode(options.customScreenMode),
    enableMic: Boolean(micActive),
    enableClipboard: Boolean(options.enableClipboard),
    hostAudio: Boolean(options.hostAudio),
    audioBitrateKbps: Number(options.audioBitrateKbps) || 64,
    audioPacketDurationMs: Number(options.audioPacketDurationMs) || 20,
    audioVbr: options.audioVbr !== false,
    audioSilenceSuppression: options.audioSilenceSuppression !== false,
    fullRange: Boolean(options.fullRange),
    enableAbr: Boolean(options.enableAbr),
    enableAdaptiveResolution: Boolean(options.enableAdaptiveResolution),
    forceRelay: Boolean(effectiveForceRelay),
    packetsize: Number(options.packetsize) || 0,
  };
}

const utf8Encoder = typeof TextEncoder !== 'undefined' ? new TextEncoder() : null;

function utf8ByteLength(str) {
  if (utf8Encoder) return utf8Encoder.encode(str).byteLength;
  return str.length * 2;
}

function clamp(v, min, max) {
  return Math.max(min, Math.min(max, v));
}

function round1(v) {
  return Math.round((Number(v) || 0) * 10) / 10;
}

export function preferVideoCodec(transceiver, requestedCodec) {
  if (
    !transceiver ||
    typeof RTCRtpReceiver === 'undefined' ||
    typeof RTCRtpReceiver.getCapabilities !== 'function' ||
    typeof transceiver.setCodecPreferences !== 'function'
  ) {
    return;
  }

  const caps = RTCRtpReceiver.getCapabilities('video');
  if (!caps || !Array.isArray(caps.codecs) || caps.codecs.length === 0) return;

  const rawCodec = typeof requestedCodec === 'string' ? requestedCodec.trim().toLowerCase() : '';
  const codecKey = rawCodec || 'auto';

  const av1Codecs = [];
  const hevcCodecs = [];
  const h264Codecs = [];
  const rtx = [];
  const rest = [];

  for (const codec of caps.codecs) {
    const mime = (codec?.mimeType || '').toLowerCase();
    if (mime === 'video/av1') {
      av1Codecs.push(codec);
    } else if (mime === 'video/h265' || mime === 'video/hevc') {
      hevcCodecs.push(codec);
    } else if (mime === 'video/h264') {
      h264Codecs.push(codec);
    } else if (mime === 'video/rtx') {
      rtx.push(codec);
    } else {
      rest.push(codec);
    }
  }

  const codecOrderMap = {
    av1: [av1Codecs, hevcCodecs, h264Codecs],
    hevc: [hevcCodecs, h264Codecs, av1Codecs],
    h264: [h264Codecs, hevcCodecs, av1Codecs],
    auto: [hevcCodecs, av1Codecs, h264Codecs],
  };
  const preferred = (codecOrderMap[codecKey] || codecOrderMap.auto).flat();

  if (preferred.length === 0) return;

  try {
    transceiver.setCodecPreferences([...preferred, ...rtx, ...rest]);
  } catch (err) {
    console.warn('[play] Failed to set video codec preferences:', err);
  }
}

function isFiniteNumber(value) {
  return typeof value === 'number' && Number.isFinite(value);
}

function createInitialDecoderWatchdogState(lastWatchdogIdrMs = null) {
  return {
    windowStartMs: null,
    prevPacketsReceived: null,
    prevFramesDecoded: null,
    rvfcStallStreak: 0,
    lastWatchdogIdrMs,
  };
}

function findVideoInboundStat(report) {
  let videoInbound = null;
  if (!report || typeof report.forEach !== 'function') {
    return null;
  }
  report.forEach((stat) => {
    if (
      stat &&
      stat.type === 'inbound-rtp' &&
      (stat.kind === 'video' || (!stat.kind && stat.mediaType === 'video'))
    ) {
      videoInbound = stat;
    }
  });
  return videoInbound;
}

/**
 * Pure state-machine evaluator for the runtime "packets arriving / decoder silent hang"
 * watchdog. Checks strict preconditions, enforces a 600..2500ms measurement window,
 * avoids false triggers on static desktops (<30 packets), and rate-limits IDR requests.
 */
export function evaluateRuntimeDecoderStall(state = {}, sample = {}) {
  const prev = state && typeof state === 'object' ? state : {};
  const lastWatchdogIdrMs = isFiniteNumber(prev.lastWatchdogIdrMs) ? prev.lastWatchdogIdrMs : null;

  const now = sample?.now;
  const firstFrameReady = Boolean(sample?.firstFrameReady);
  const visible = sample?.visible === undefined ? true : Boolean(sample.visible);
  const paused = Boolean(sample?.paused);
  const healthy = Boolean(sample?.healthy);

  if (!isFiniteNumber(now) || !firstFrameReady || !visible || paused || !healthy) {
    return {
      triggerIdr: false,
      reason: 'precondition_failed',
      nextState: createInitialDecoderWatchdogState(lastWatchdogIdrMs),
    };
  }

  const rawPackets = sample?.packetsReceived;
  const rawFrames = sample?.framesDecoded;
  const packetsReceived = rawPackets == null ? NaN : Number(rawPackets);
  const framesDecoded = rawFrames == null ? NaN : Number(rawFrames);
  if (
    !Number.isFinite(packetsReceived) ||
    !Number.isFinite(framesDecoded) ||
    packetsReceived < 0 ||
    framesDecoded < 0
  ) {
    return {
      triggerIdr: false,
      reason: 'missing_stats',
      nextState: createInitialDecoderWatchdogState(lastWatchdogIdrMs),
    };
  }

  const hasBaseline =
    isFiniteNumber(prev.windowStartMs) &&
    isFiniteNumber(prev.prevPacketsReceived) &&
    isFiniteNumber(prev.prevFramesDecoded);

  if (!hasBaseline) {
    return {
      triggerIdr: false,
      reason: 'baseline_anchored',
      nextState: {
        windowStartMs: now,
        prevPacketsReceived: packetsReceived,
        prevFramesDecoded: framesDecoded,
        rvfcStallStreak: 0,
        lastWatchdogIdrMs,
      },
    };
  }

  const elapsedMs = now - prev.windowStartMs;
  const dPackets = packetsReceived - prev.prevPacketsReceived;
  const dFrames = framesDecoded - prev.prevFramesDecoded;

  if (elapsedMs < 0 || elapsedMs > DECODER_WATCHDOG_MAX_WINDOW_MS || dPackets < 0 || dFrames < 0) {
    return {
      triggerIdr: false,
      reason: 'baseline_reanchored',
      nextState: {
        windowStartMs: now,
        prevPacketsReceived: packetsReceived,
        prevFramesDecoded: framesDecoded,
        rvfcStallStreak: 0,
        lastWatchdogIdrMs,
      },
    };
  }

  if (elapsedMs < DECODER_WATCHDOG_MIN_WINDOW_MS) {
    return {
      triggerIdr: false,
      reason: 'window_too_short',
      nextState: {
        windowStartMs: prev.windowStartMs,
        prevPacketsReceived: prev.prevPacketsReceived,
        prevFramesDecoded: prev.prevFramesDecoded,
        rvfcStallStreak: Number.isInteger(prev.rvfcStallStreak) ? prev.rvfcStallStreak : 0,
        lastWatchdogIdrMs,
      },
    };
  }

  const hasRvfc = Boolean(sample?.hasRvfc);
  const lastRvfcMs = isFiniteNumber(sample?.lastRvfcMs) ? sample.lastRvfcMs : null;
  const rvfcStalled = hasRvfc && (lastRvfcMs === null || lastRvfcMs <= prev.windowStartMs);
  const advancedBaseline = {
    windowStartMs: now,
    prevPacketsReceived: packetsReceived,
    prevFramesDecoded: framesDecoded,
    rvfcStallStreak: 0,
    lastWatchdogIdrMs,
  };

  if (dPackets < DECODER_WATCHDOG_MIN_PACKETS) {
    return {
      triggerIdr: false,
      reason: 'low_packet_rate',
      dPackets,
      dFrames,
      elapsedMs,
      rvfcStalled,
      nextState: advancedBaseline,
    };
  }

  if (dFrames !== 0 && !rvfcStalled) {
    return {
      triggerIdr: false,
      reason: 'healthy',
      dPackets,
      dFrames,
      elapsedMs,
      rvfcStalled,
      nextState: advancedBaseline,
    };
  }

  if (dFrames !== 0 && rvfcStalled) {
    const prevStreak = Number.isInteger(prev.rvfcStallStreak) && prev.rvfcStallStreak > 0 ? prev.rvfcStallStreak : 0;
    const nextStreak = prevStreak + 1;
    if (nextStreak < DECODER_WATCHDOG_RVFC_STALL_STREAK_FOR_IDR) {
      return {
        triggerIdr: false,
        reason: 'rvfc_stall_pending',
        dPackets,
        dFrames,
        elapsedMs,
        rvfcStalled,
        nextState: {
          ...advancedBaseline,
          rvfcStallStreak: nextStreak,
        },
      };
    }
  }

  if (lastWatchdogIdrMs !== null && now - lastWatchdogIdrMs < DECODER_WATCHDOG_IDR_COOLDOWN_MS) {
    return {
      triggerIdr: false,
      reason: 'cooldown',
      dPackets,
      dFrames,
      elapsedMs,
      rvfcStalled,
      nextState: advancedBaseline,
    };
  }

  return {
    triggerIdr: true,
    reason: dFrames === 0 ? 'frames_stalled' : 'rvfc_stalled',
    dPackets,
    dFrames,
    elapsedMs,
    rvfcStalled,
    nextState: {
      ...advancedBaseline,
      lastWatchdogIdrMs: now,
    },
  };
}

function classifyIceCandidate(candidate) {
  if (!candidate) return '';
  const line = typeof candidate.candidate === 'string' ? candidate.candidate : '';
  const typeMatch = /\btyp\s+(host|srflx|prflx|relay)\b/i.exec(line);
  const rawType = (typeMatch ? typeMatch[1] : candidate.type || '').toLowerCase();
  if (rawType === 'relay') return 'relay';
  if (rawType === 'srflx') return 'srflx';
  if (rawType === 'host') {
    if (/\S+\.local\b/i.test(line)) {
      return 'host-mdns';
    }
    return 'host-ip';
  }
  return rawType;
}

export function waitForIceGathering(pc, timeoutMs = ICE_GATHER_TIMEOUT_MS, options = {}) {
  if (pc.iceGatheringState === 'complete') {
    return Promise.resolve();
  }
  const { hasExternalIce = false, hasTurn = false, forceRelay = false } = options;
  return new Promise((resolve) => {
    let settled = false;
    let settleTimer = null;
    let settleDeadlineMs = Infinity;

    const finish = () => {
      if (settled) return;
      settled = true;
      clearTimeout(timer);
      if (settleTimer !== null) {
        clearTimeout(settleTimer);
        settleTimer = null;
      }
      pc.removeEventListener('icegatheringstatechange', onStateChange);
      pc.removeEventListener('icecandidate', onIceCandidate);
      resolve();
    };

    const scheduleEarlySettle = (delayMs) => {
      const targetDeadline = Date.now() + delayMs;
      if (targetDeadline >= settleDeadlineMs) {
        return;
      }
      settleDeadlineMs = targetDeadline;
      if (settleTimer !== null) {
        clearTimeout(settleTimer);
      }
      settleTimer = setTimeout(finish, delayMs);
    };

    const onStateChange = () => {
      if (pc.iceGatheringState === 'complete') {
        finish();
      }
    };

    const onIceCandidate = (event) => {
      if (!event?.candidate || !event.candidate.candidate) {
        finish();
        return;
      }
      const kind = classifyIceCandidate(event.candidate);
      if (forceRelay) {
        if (kind === 'relay') {
          scheduleEarlySettle(ICE_GATHER_RELAY_SETTLE_MS);
        }
        return;
      }
      if (!hasExternalIce) {
        if (kind === 'host-ip') {
          scheduleEarlySettle(ICE_GATHER_HOST_SETTLE_MS);
        } else if (kind === 'host-mdns') {
          scheduleEarlySettle(ICE_GATHER_MDNS_SETTLE_MS);
        }
        return;
      }
      if (kind === 'relay') {
        scheduleEarlySettle(ICE_GATHER_RELAY_SETTLE_MS);
      } else if (kind === 'srflx') {
        scheduleEarlySettle(hasTurn ? ICE_GATHER_SRFLX_WITH_TURN_SETTLE_MS : ICE_GATHER_SRFLX_SETTLE_MS);
      }
    };

    const timer = setTimeout(finish, timeoutMs);
    pc.addEventListener('icegatheringstatechange', onStateChange);
    pc.addEventListener('icecandidate', onIceCandidate);
  });
}

export function normalizeHostDisplays(rawDisplays, activeIndexRaw = -1) {
  const displays = [];
  if (Array.isArray(rawDisplays)) {
    for (let i = 0; i < rawDisplays.length; i += 1) {
      const item = rawDisplays[i];
      if (!item || typeof item !== 'object') continue;
      const idx = Number.isInteger(item.index) && item.index >= 0 ? item.index : i;
      const name = typeof item.name === 'string' ? item.name.trim() : '';
      const rawLabel = typeof item.label === 'string' ? item.label.trim() : '';
      const label = rawLabel && rawLabel !== name ? rawLabel : '';
      displays.push({
        index: idx,
        name,
        label,
        primary: Boolean(item.primary),
      });
    }
  }
  const parsedActive =
    typeof activeIndexRaw === 'number' && Number.isInteger(activeIndexRaw) && activeIndexRaw >= 0
      ? activeIndexRaw
      : -1;
  const activeIndex =
    parsedActive >= 0 && (displays.length === 0 || displays.some((d) => d.index === parsedActive))
      ? parsedActive
      : -1;
  return { displays, activeIndex };
}

export async function fetchWebRtcConfig() {
  const res = await fetch('/api/webrtc/config', {
    method: 'GET',
    credentials: 'same-origin',
    headers: { Accept: 'application/json' },
  });
  if (!res.ok) {
    throw new Error(`Config request failed (${res.status})`);
  }
  return res.json();
}

export async function disconnectAllHostSessions() {
  const headers = {
    'Content-Type': 'application/json',
    Accept: 'application/json',
    ...getCsrfHeaders(),
  };
  let res = await fetch('/api/webrtc/disconnect-all', {
    method: 'POST',
    credentials: 'same-origin',
    headers,
    body: '{}',
  });
  if (res.status === 404) {
    res = await fetch('/api/apps/close', {
      method: 'POST',
      credentials: 'same-origin',
      headers,
      body: '{}',
    });
  }
  if (!res.ok) {
    throw new Error(`Disconnect all failed (${res.status})`);
  }
  return res.json().catch(() => ({ status: true }));
}

export class WebRtcStreamSession {
  constructor(callbacks = {}) {
    this.callbacks = callbacks;
    this.pc = null;
    this.controlChannel = null;
    this.motionChannel = null;
    this.remoteStream = null;
    this.remoteAudioTrack = null;
    this.audioMuted = false;
    this.micStream = null;
    this.videoEl = null;
    this.sessionId = null;
    this.negotiated = null;
    this.clipboardBlobSupported = false;
    this.statsTimer = null;
    this.statsInFlight = false;
    this.statsIntervalMs = STATS_INTERVAL_ACTIVE_MS;
    this.statsUiVisible = true;
    this.statsAbrActive = false;
    this.jitterMode = 'ultra';
    this._sentInitialStats = false;
    this._lastTelemetrySentMs = 0;
    this._videoResizeObserver = null;
    this._cachedVideoRect = { width: 0, height: 0 };
    this.prevVideoStats = null;
    this.cleanSinceMs = null;
    this.lastAppliedJitterTargetMs = null;
    this.lastAppliedAudioJitterTargetMs = null;
    this.closed = false;
    this._videoPlaybackHandler = null;
    this._firstFrameReady = false;
    this._cancelFirstFrame = null;
    this._lastRvfcMs = null;
    this._rvfcFiredSincePoll = false;
    this._lastWatchdogTotalVideoFrames = null;
    this._rvfcId = null;
    this._rvfcVideoEl = null;
    this._rvfcCallback = null;
    this._watchdogTimer = null;
    this._watchdogInFlight = false;
    this._watchdogToken = 0;
    this._watchdogState = createInitialDecoderWatchdogState();
    this._visibilityChangeHandler = null;
    this._videoPauseHandler = null;
    this._watchdogVideoEl = null;
  }

  _detachVideoPlaybackListeners() {
    if (this._videoResizeObserver) {
      try {
        this._videoResizeObserver.disconnect();
      } catch (_) {}
      this._videoResizeObserver = null;
    }
    this._cachedVideoRect = { width: 0, height: 0 };
    if (this.videoEl && this._videoPlaybackHandler && typeof this.videoEl.removeEventListener === 'function') {
      try {
        this.videoEl.removeEventListener('loadedmetadata', this._videoPlaybackHandler);
        this.videoEl.removeEventListener('canplay', this._videoPlaybackHandler);
      } catch (_) {}
    }
    this._videoPlaybackHandler = null;
  }

  _attachVideoResizeObserver(videoEl) {
    if (!videoEl) return;
    const syncRect = () => {
      if (this.closed || this.videoEl !== videoEl) return;
      if (typeof videoEl.getBoundingClientRect === 'function') {
        const r = videoEl.getBoundingClientRect();
        this._cachedVideoRect = { width: r.width || 0, height: r.height || 0 };
      }
    };
    syncRect();
    if (typeof ResizeObserver === 'function') {
      try {
        this._videoResizeObserver = new ResizeObserver(() => {
          syncRect();
        });
        this._videoResizeObserver.observe(videoEl);
      } catch (_) {
        this._videoResizeObserver = null;
      }
    }
  }

  async ensureVideoPlayback() {
    const videoEl = this.videoEl;
    if (!videoEl || this.closed || !videoEl.srcObject || typeof videoEl.play !== 'function') {
      return false;
    }
    try {
      const maybePromise = videoEl.play();
      if (maybePromise && typeof maybePromise.then === 'function') {
        await maybePromise;
      }
      return true;
    } catch (err) {
      if (this.closed || this.videoEl !== videoEl) return false;
      const errName = err?.name || '';
      if (!videoEl.muted && (errName === 'NotAllowedError' || errName === 'AbortError' || errName === '')) {
        try {
          this.setAudioMuted(true);
          const retry = videoEl.play();
          if (retry && typeof retry.then === 'function') {
            await retry;
          }
          this.callbacks.onAutoplayMuted?.();
          return true;
        } catch (mutedErr) {
          console.warn('[play] Muted video autoplay fallback failed:', mutedErr);
        }
      } else {
        console.warn('[play] Video autoplay play() notice:', err);
      }
      return false;
    }
  }

  async _notifyServerStop(sessionId, { beacon = false } = {}) {
    if (!sessionId) return;
    const body = JSON.stringify({ sessionId });
    const headers = { 'Content-Type': 'application/json', ...getCsrfHeaders() };
    if (beacon) {
      try {
        // navigator.sendBeacon cannot attach CSRF headers (e.g. Foundation Sunshine X-CSRF-Token);
        // fetch(..., { keepalive: true }) preserves page-unload delivery with CSRF headers intact.
        fetch('/api/webrtc/stop', {
          method: 'POST',
          credentials: 'same-origin',
          headers,
          body,
          keepalive: true,
        }).catch(() => {});
      } catch (_) {}
      return;
    }
    try {
      await fetch('/api/webrtc/stop', {
        method: 'POST',
        credentials: 'same-origin',
        headers,
        body,
      });
    } catch (_) {
      // Best-effort teardown notification
    }
  }

  async connect(options, videoEl) {
    this._stopDecoderWatchdog();
    this._cancelFirstFrame?.();
    this._cancelFirstFrame = null;
    this._firstFrameReady = false;
    this.closed = false;
    this.clipboardBlobSupported = Boolean(options?.clipboardBlob);
    this.videoEl = videoEl;
    this.remoteAudioTrack = null;
    this.audioMuted = Boolean(options?.muteAudio);
    this.prevVideoStats = null;
    this.cleanSinceMs = null;
    this.baselineRttMs = null;
    this.lastAppliedJitterTargetMs = null;
    this.lastAppliedAudioJitterTargetMs = null;
    this._sentInitialStats = false;
    this._lastTelemetrySentMs = 0;
    this.jitterMode = options.jitterMode === 'balanced' ? 'balanced' : 'ultra';
    this.statsAbrActive = Boolean(options?.enableAbr || options?.enableAdaptiveResolution);

    const iceServers = Array.isArray(options.iceServers) ? options.iceServers : [];
    const hasTurnServer = iceServers.some((srv) => {
      const urls = Array.isArray(srv?.urls) ? srv.urls : [srv?.urls];
      return urls.some((u) => typeof u === 'string' && /^turns?:/i.test(u));
    });
    const effectiveForceRelay = Boolean(options.forceRelay) && hasTurnServer;
    const rtcConfig = { iceServers };
    if (effectiveForceRelay) {
      rtcConfig.iceTransportPolicy = 'relay';
    }

    const pc = new RTCPeerConnection(rtcConfig);
    this.pc = pc;
    this.remoteStream = new MediaStream();

    if (videoEl) {
      this._detachVideoPlaybackListeners();
      videoEl.srcObject = this.remoteStream;
      videoEl.autoplay = true;
      videoEl.playsInline = true;
      if (typeof videoEl.setAttribute === 'function') {
        videoEl.setAttribute('playsinline', '');
        videoEl.setAttribute('webkit-playsinline', '');
      }
      try {
        if ('disablePictureInPicture' in videoEl) videoEl.disablePictureInPicture = true;
        if ('disableRemotePlayback' in videoEl) videoEl.disableRemotePlayback = true;
      } catch (_) {}
      videoEl.muted = Boolean(options.muteAudio);
      if (typeof videoEl.addEventListener === 'function') {
        this._videoPlaybackHandler = () => {
          if (this.closed || this.videoEl !== videoEl) return;
          if (videoEl.paused) {
            this.ensureVideoPlayback();
          }
        };
        videoEl.addEventListener('loadedmetadata', this._videoPlaybackHandler);
        videoEl.addEventListener('canplay', this._videoPlaybackHandler);
      }
      this._attachVideoResizeObserver(videoEl);
    }

    pc.ontrack = (event) => {
      if (!this.remoteStream) return;
      const track = event.track;
      const initTarget = this.jitterMode === 'balanced' ? 20 : 0;
      if (track?.kind === 'video' && event.receiver) {
        this._applyVideoJitterBufferTarget(event.receiver, initTarget);
      }
      if (track?.kind === 'audio') {
        this.remoteAudioTrack = track;
        if (event.receiver) {
          this._applyAudioJitterBufferTarget(event.receiver, initTarget);
        }
        if (typeof track.enabled === 'boolean') {
          try {
            track.enabled = !this.audioMuted;
          } catch (_) {}
        }
      }
      const shouldAttachTrack = Boolean(track) && (track.kind !== 'audio' || !this.audioMuted);
      if (shouldAttachTrack && !this.remoteStream.getTracks().some((t) => t.id === track.id)) {
        this.remoteStream.addTrack(track);
        if (track.kind === 'video') this._watchFirstFrame();
      }
      if (this.videoEl && (track?.kind === 'video' || this.videoEl.paused)) {
        this.ensureVideoPlayback();
      }
    };

    pc.onconnectionstatechange = () => {
      const state = pc.connectionState;
      this.callbacks.onStateChange?.(state);
      if (state === 'failed' || state === 'closed') {
        this.callbacks.onError?.(`WebRTC connection ${state}`);
      }
    };

    pc.oniceconnectionstatechange = () => {
      const iceState = pc.iceConnectionState;
      if (iceState === 'failed' || iceState === 'closed') {
        this.callbacks.onError?.(`WebRTC ICE connection ${iceState}`);
      }
    };

    // 1. Add video transceiver (recvonly)
    const videoTransceiver = pc.addTransceiver('video', { direction: 'recvonly' });
    preferVideoCodec(videoTransceiver, options.codec);

    // 2. Add audio transceiver (sendrecv with mic if requested & available, else recvonly)
    let micActive = false;
    if (options.enableMic && navigator.mediaDevices?.getUserMedia) {
      try {
        const stream = await navigator.mediaDevices.getUserMedia({
          audio: {
            echoCancellation: true,
            noiseSuppression: true,
            autoGainControl: true,
          },
          video: false,
        });
        if (this.closed || this.pc !== pc) {
          for (const track of stream.getTracks()) {
            try {
              track.stop();
            } catch (_) {}
          }
          return null;
        }
        this.micStream = stream;
        const micTrack = this.micStream.getAudioTracks()[0];
        if (micTrack) {
          pc.addTransceiver(micTrack, { direction: 'sendrecv', streams: [this.micStream] });
          micActive = true;
        }
      } catch (err) {
        if (this.closed || this.pc !== pc) {
          return null;
        }
        console.warn('[play] Microphone unavailable, falling back to recvonly audio:', err);
        this.callbacks.onWarning?.('Microphone permission denied or unavailable; continuing without mic.');
      }
    }
    if (this.closed || this.pc !== pc) {
      return null;
    }
    if (!micActive) {
      pc.addTransceiver('audio', { direction: 'recvonly' });
    }

    // 3. Create DataChannels BEFORE createOffer()
    const controlChannel = pc.createDataChannel('control', { ordered: true });
    this.controlChannel = controlChannel;
    controlChannel.binaryType = 'arraybuffer';
    controlChannel.onopen = () => {
      if (this.closed || this.controlChannel !== controlChannel) return;
      this._confirmFirstFrame();
      this.callbacks.onChannelReady?.('control');
    };
    controlChannel.onmessage = (event) => {
      if (this.closed || this.controlChannel !== controlChannel) return;
      this._handleControlMessage(event.data);
    };
    controlChannel.onerror = (event) => {
      if (this.closed || this.controlChannel !== controlChannel) return;
      console.warn('[play] Control DataChannel error:', event);
    };
    controlChannel.onclose = () => {
      if (this.closed || this.controlChannel !== controlChannel) return;
      console.warn('[play] Control DataChannel closed unexpectedly');
      this.callbacks.onChannelClose?.('control');
    };

    const motionChannel = pc.createDataChannel('motion', {
      ordered: false,
      maxRetransmits: 0,
    });
    this.motionChannel = motionChannel;
    motionChannel.binaryType = 'arraybuffer';
    motionChannel.onopen = () => {
      if (this.closed || this.motionChannel !== motionChannel) return;
      this.callbacks.onChannelReady?.('motion');
    };
    motionChannel.onerror = (event) => {
      if (this.closed || this.motionChannel !== motionChannel) return;
      console.warn('[play] Motion DataChannel error:', event);
    };
    motionChannel.onclose = () => {
      if (this.closed || this.motionChannel !== motionChannel) return;
      console.warn('[play] Motion DataChannel closed unexpectedly');
      this.callbacks.onChannelClose?.('motion');
    };

    // 4. Create offer and wait briefly for local ICE candidate gathering
    const offer = await pc.createOffer();
    if (this.closed || this.pc !== pc) {
      return null;
    }
    await pc.setLocalDescription(offer);
    if (this.closed || this.pc !== pc) {
      return null;
    }
    await waitForIceGathering(
      pc,
      iceServers.length > 0 ? ICE_GATHER_TIMEOUT_EXTERNAL_MS : ICE_GATHER_TIMEOUT_MS,
      {
        hasExternalIce: iceServers.length > 0,
        hasTurn: hasTurnServer,
        forceRelay: effectiveForceRelay,
      }
    );

    if (this.closed || this.pc !== pc) {
      return null;
    }

    // 5. Exchange SDP with Lumen signaling endpoint
    const payload = buildOfferPayload(options, pc.localDescription.sdp, {
      micActive,
      effectiveForceRelay,
      clientId: options.clientId,
    });

    const res = await fetch('/api/webrtc/offer', {
      method: 'POST',
      credentials: 'same-origin',
      headers: {
        'Content-Type': 'application/json',
        Accept: 'application/json',
        ...getCsrfHeaders(),
      },
      body: JSON.stringify(payload),
    });

    if (this.closed || this.pc !== pc) {
      if (res.ok) {
        try {
          const orphan = await res.json();
          if (orphan?.sessionId) {
            await this._notifyServerStop(orphan.sessionId);
          }
        } catch (_) {}
      }
      return null;
    }

    if (!res.ok) {
      let detail = `Signaling failed (${res.status})`;
      try {
        const body = await res.json();
        if (body?.error) detail = body.error;
      } catch (_) {
        // ignore parse failure
      }
      await this.disconnect({ notifyServer: false });
      throw new Error(detail);
    }

    const answer = await res.json();
    if (this.closed || this.pc !== pc) {
      if (answer?.sessionId) {
        await this._notifyServerStop(answer.sessionId);
      }
      return null;
    }
    if (!answer?.sdp || !answer?.sessionId) {
      await this.disconnect({ notifyServer: false });
      throw new Error('Invalid signaling answer from host');
    }

    this.sessionId = answer.sessionId;
    this.negotiated = answer.negotiated || null;

    try {
      await pc.setRemoteDescription({
        type: answer.type || 'answer',
        sdp: answer.sdp,
      });
    } catch (err) {
      await this.disconnect({ notifyServer: true });
      throw err;
    }

    if (this.closed || this.pc !== pc) {
      return null;
    }

    this._startStatsLoop();
    return {
      sessionId: this.sessionId,
      negotiated: this.negotiated,
    };
  }

  _handleControlMessage(data) {
    if (typeof data !== 'string') return;
    let msg;
    try {
      msg = JSON.parse(data);
    } catch (_) {
      return;
    }
    if (!msg || typeof msg.type !== 'string') return;

    if (msg.type === 'clipboard_text' && typeof msg.text === 'string') {
      this.callbacks.onClipboardText?.(msg.text, Number(msg.token) || 0);
    } else if (msg.type === 'clipboard_png' && typeof msg.base64 === 'string') {
      this.callbacks.onClipboardPng?.(msg.base64, Number(msg.token) || 0);
    } else if (msg.type === 'clipboard_file_offer') {
      const offer = parseClipboardFileOffer(msg.offer);
      if (offer) {
        this.callbacks.onClipboardFileOffer?.(offer);
      }
    } else if (msg.type === 'clipboard_ref') {
      void this._handleClipboardRef(msg);
    } else if (msg.type === 'resized') {
      if (msg.ok && this.negotiated) {
        const next = { ...this.negotiated };
        if (msg.width > 0 && msg.height > 0) {
          next.width = msg.width;
          next.height = msg.height;
        }
        if (typeof msg.scale === 'number' && msg.scale >= 1.0 && msg.scale <= 2.0) {
          next.scale = msg.scale;
        }
        this.negotiated = next;
      }
      this.callbacks.onResized?.(msg);
    } else if (msg.type === 'bitrate') {
      if (msg.bitrateKbps > 0 && this.negotiated) {
        this.negotiated = { ...this.negotiated, bitrateKbps: msg.bitrateKbps };
      }
      this.callbacks.onBitrateChanged?.(msg);
    } else if (msg.type === 'abr') {
      this.callbacks.onAbrChanged?.(msg);
    } else if (msg.type === 'adaptive_resolution') {
      this.callbacks.onAdaptiveResolutionChanged?.(msg);
    } else if (msg.type === 'display_switched') {
      this.callbacks.onDisplaySwitched?.(msg);
    } else if (msg.type === 'displays') {
      this.callbacks.onDisplaysChanged?.(msg);
    } else if (msg.type === 'host_cursor') {
      this.callbacks.onHostCursorChanged?.(msg);
    } else if (msg.type === 'cursor_mode') {
      this.callbacks.onCursorModeChanged?.(msg);
    } else if (msg.type === 'cursor_shape') {
      this.callbacks.onCursorShape?.(msg);
    }
  }

  _maxControlMessageBytes() {
    const raw = this.pc?.sctp?.maxMessageSize;
    if (typeof raw === 'number' && Number.isFinite(raw) && raw > 0) {
      return raw;
    }
    return DEFAULT_MAX_SCTP_MESSAGE_SIZE;
  }

  sendControlBinary(bytes) {
    if (!this.controlChannel || this.controlChannel.readyState !== 'open') return false;
    try {
      this.controlChannel.send(bytes);
      return true;
    } catch (err) {
      console.warn('[play] Failed to send control binary packet:', err);
      return false;
    }
  }

  sendMotionBinary(bytes) {
    if (!this.motionChannel || this.motionChannel.readyState !== 'open') return false;
    if (this.motionChannel.bufferedAmount > MOTION_BUFFER_HIGH_WATER) return false;
    try {
      this.motionChannel.send(bytes);
      return true;
    } catch (_) {
      return false;
    }
  }

  sendControlJson(obj) {
    if (!this.controlChannel || this.controlChannel.readyState !== 'open') return false;
    let payload;
    try {
      payload = JSON.stringify(obj);
    } catch (err) {
      console.warn('[play] Failed to serialize control JSON:', err);
      return false;
    }
    const byteLen = utf8ByteLength(payload);
    const maxBytes = this._maxControlMessageBytes();
    if (byteLen > maxBytes) {
      console.warn(
        `[play] Control JSON (${obj?.type || 'unknown'}) exceeds SCTP maxMessageSize (${byteLen} > ${maxBytes} bytes); message dropped.`
      );
      return false;
    }
    const buffered = this.controlChannel.bufferedAmount || 0;
    if (buffered > CONTROL_BUFFER_HIGH_WATER || buffered + byteLen > CONTROL_BUFFER_HIGH_WATER * 2) {
      console.warn(
        `[play] Control DataChannel backpressure high (${buffered} bytes buffered); dropping ${obj?.type || 'unknown'} message.`
      );
      return false;
    }
    try {
      this.controlChannel.send(payload);
      return true;
    } catch (err) {
      console.warn(`[play] Failed to send control JSON (${obj?.type || 'unknown'}):`, err);
      return false;
    }
  }

  requestIdr() {
    return this.sendControlJson({ type: 'idr' });
  }

  requestResize(width, height, scale) {
    const payload = { type: 'resize', width, height };
    if (typeof scale === 'number' && Number.isFinite(scale) && scale >= 1.0 && scale <= 2.0) {
      payload.scale = scale;
    }
    return this.sendControlJson(payload);
  }

  setScale(scale) {
    const parsed = Number(scale);
    if (!Number.isFinite(parsed) || parsed < 1.0 || parsed > 2.0) return false;
    return this.sendControlJson({ type: 'set_scale', scale: parsed });
  }

  setBitrate(bitrateKbps) {
    return this.sendControlJson({ type: 'set_bitrate', bitrateKbps: Math.round(bitrateKbps) });
  }

  setFpsCap(fps) {
    const parsed = Math.round(Number(fps) || 0);
    return this.sendControlJson({ type: 'set_fps_cap', fps: Math.max(0, parsed) });
  }

  setAbr(enabled) {
    return this.sendControlJson({ type: 'set_abr', enabled: Boolean(enabled) });
  }

  setAdaptiveResolution(enabled) {
    return this.sendControlJson({ type: 'set_adaptive_resolution', enabled: Boolean(enabled) });
  }

  switchDisplay(index) {
    return this.sendControlJson({ type: 'switch_display', index: Number(index) });
  }

  requestDisplays() {
    return this.sendControlJson({ type: 'list_displays' });
  }

  sendHostAction(action) {
    const normalized = typeof action === 'string' ? action.trim() : '';
    if (!normalized) return false;
    return this.sendControlJson({ type: 'host_action', action: normalized });
  }

  setHostCursor(enabled) {
    return this.sendControlJson({ type: 'set_host_cursor', enabled: Boolean(enabled) });
  }

  setCursorMode(mode, syncShape = mode === 'local') {
    const normalized = mode === 'local' ? 'local' : 'remote';
    return this.sendControlJson({
      type: 'set_cursor_mode',
      mode: normalized,
      syncShape: Boolean(syncShape),
    });
  }

  setAudioMuted(muted) {
    this.audioMuted = Boolean(muted);
    if (this.videoEl) {
      this.videoEl.muted = this.audioMuted;
    }
    const stream = this.remoteStream;
    const track = this.remoteAudioTrack;
    if (!stream || !track) return;
    const tracks = typeof stream.getTracks === 'function' ? stream.getTracks() : [];
    const attached = tracks.some((t) => t === track || t.id === track.id);
    if (typeof track.enabled === 'boolean') {
      try {
        track.enabled = !this.audioMuted;
      } catch (_) {}
    }
    if (this.audioMuted) {
      if (attached && typeof stream.removeTrack === 'function') {
        try {
          stream.removeTrack(track);
        } catch (_) {}
      }
    } else if (!attached && track.readyState !== 'ended' && typeof stream.addTrack === 'function') {
      try {
        stream.addTrack(track);
      } catch (_) {}
    }
  }

  hasMic() {
    return Boolean(this.micStream?.getAudioTracks().length);
  }

  setMicMuted(muted) {
    const tracks = this.micStream?.getAudioTracks() || [];
    for (const track of tracks) {
      track.enabled = !muted;
    }
    return tracks.length > 0;
  }

  async _handleClipboardRef(msg) {
    if (this.closed) return;
    const id = typeof msg?.id === 'string' ? msg.id : '';
    const mime = typeof msg?.mime === 'string' ? msg.mime : '';
    const size = Number(msg?.size) || 0;
    const token = Number(msg?.token) || 0;
    if (!CLIPBOARD_BLOB_ID_RE.test(id) || !mime || size <= 0 || size > CLIPBOARD_MAX_BLOB_BYTES) {
      return;
    }
    const essence = mime.split(';')[0].trim().toLowerCase();
    const isText = essence.startsWith('text/');
    const isPng = essence === 'image/png';
    const isOffer = essence === CLIPBOARD_FILE_OFFER_MIME;
    if (!isText && !isPng && !isOffer) return;

    try {
      const res = await fetch(`/api/webrtc/clipboard/blob/${encodeURIComponent(id)}`, {
        method: 'GET',
        credentials: 'same-origin',
        cache: 'no-store',
      });
      if (!res.ok || this.closed) return;
      if (isText) {
        const text = await res.text();
        if (!this.closed) {
          this.callbacks.onClipboardText?.(text, token);
        }
      } else if (isPng) {
        const blob = await res.blob();
        if (this.closed) return;
        if (this.callbacks.onClipboardPngBlob) {
          this.callbacks.onClipboardPngBlob(blob, token);
        } else if (this.callbacks.onClipboardPng && typeof FileReader !== 'undefined') {
          const base64 = await new Promise((resolve, reject) => {
            const reader = new FileReader();
            reader.onloadend = () => {
              const s = String(reader.result || '');
              const idx = s.indexOf(',');
              resolve(idx >= 0 ? s.slice(idx + 1) : s);
            };
            reader.onerror = reject;
            reader.readAsDataURL(blob);
          });
          if (!this.closed && base64) {
            this.callbacks.onClipboardPng(base64, token);
          }
        }
      } else if (isOffer) {
        const rawOffer = await res.json();
        const offer = parseClipboardFileOffer(rawOffer);
        if (!this.closed && offer) {
          this.callbacks.onClipboardFileOffer?.(offer);
        }
      }
    } catch (err) {
      console.warn('[play] Failed to fetch clipboard blob ref:', err);
    }
  }

  async _uploadClipboardBlob(body, mime) {
    const res = await fetch('/api/webrtc/clipboard/blob', {
      method: 'POST',
      credentials: 'same-origin',
      headers: {
        'Content-Type': 'application/octet-stream',
        'X-Clipboard-Mime': mime,
        ...getCsrfHeaders(),
      },
      body,
    });
    if (!res.ok) {
      throw new Error(`Clipboard blob upload failed (HTTP ${res.status})`);
    }
    const data = await res.json();
    const id = typeof data?.id === 'string' ? data.id : '';
    const size = Number(data?.size) || 0;
    if (!CLIPBOARD_BLOB_ID_RE.test(id) || size <= 0) {
      throw new Error('Invalid clipboard blob upload response');
    }
    return { id, size };
  }

  sendClipboardText(text) {
    if (typeof text !== 'string') return false;
    const byteLen = utf8ByteLength(text);
    if (byteLen <= CLIPBOARD_INLINE_THRESHOLD_BYTES || !this.clipboardBlobSupported) {
      return this.sendControlJson({ type: 'clipboard_text', text });
    }
    if (byteLen > CLIPBOARD_MAX_BLOB_BYTES) return false;
    const body = utf8Encoder ? utf8Encoder.encode(text) : text;
    return this._uploadClipboardBlob(body, 'text/plain;charset=utf-8')
      .then(({ id, size }) => {
        if (this.closed) return false;
        return this.sendControlJson({
          type: 'clipboard_ref',
          id,
          mime: 'text/plain;charset=utf-8',
          size,
        });
      })
      .catch((err) => {
        console.warn('[play] Clipboard text blob offload failed:', err);
        return false;
      });
  }

  sendClipboardPngBlob(blob) {
    if (!blob || typeof blob.size !== 'number' || blob.size <= 0 || blob.size > CLIPBOARD_MAX_BLOB_BYTES) {
      return false;
    }
    if (blob.size > CLIPBOARD_INLINE_THRESHOLD_BYTES && this.clipboardBlobSupported) {
      return this._uploadClipboardBlob(blob, 'image/png')
        .then(({ id, size }) => {
          if (this.closed) return false;
          return this.sendControlJson({
            type: 'clipboard_ref',
            id,
            mime: 'image/png',
            size,
          });
        })
        .catch((err) => {
          console.warn('[play] Clipboard PNG blob offload failed:', err);
          return false;
        });
    }
    if (typeof FileReader === 'undefined') return false;
    return new Promise((resolve) => {
      const reader = new FileReader();
      reader.onloadend = () => {
        const s = String(reader.result || '');
        const idx = s.indexOf(',');
        const base64 = idx >= 0 ? s.slice(idx + 1) : s;
        resolve(base64 ? this.sendControlJson({ type: 'clipboard_png', base64 }) : false);
      };
      reader.onerror = () => resolve(false);
      reader.readAsDataURL(blob);
    });
  }

  sendClipboardPng(base64) {
    if (typeof base64 !== 'string' || base64.length === 0) return false;
    const approxBytes = Math.floor((base64.length * 3) / 4);
    if (approxBytes <= CLIPBOARD_INLINE_THRESHOLD_BYTES || !this.clipboardBlobSupported) {
      return this.sendControlJson({ type: 'clipboard_png', base64 });
    }
    if (approxBytes > CLIPBOARD_MAX_BLOB_BYTES || typeof atob !== 'function') return false;
    try {
      const binary = atob(base64);
      const bytes = new Uint8Array(binary.length);
      for (let i = 0; i < binary.length; i++) {
        bytes[i] = binary.charCodeAt(i);
      }
      return this._uploadClipboardBlob(bytes, 'image/png')
        .then(({ id, size }) => {
          if (this.closed) return false;
          return this.sendControlJson({
            type: 'clipboard_ref',
            id,
            mime: 'image/png',
            size,
          });
        })
        .catch((err) => {
          console.warn('[play] Clipboard PNG base64 blob offload failed:', err);
          return false;
        });
    } catch (_) {
      return false;
    }
  }

  getConnectionHealth() {
    if (this.closed || !this.pc) return 'closed';
    const connState = this.pc.connectionState;
    const iceState = this.pc.iceConnectionState;
    const ctrlState = this.controlChannel?.readyState;
    if (
      connState === 'failed' ||
      connState === 'closed' ||
      iceState === 'failed' ||
      iceState === 'closed' ||
      ctrlState === 'closed' ||
      ctrlState === 'closing'
    ) {
      return 'dead';
    }
    if (connState === 'disconnected' || iceState === 'disconnected') {
      return 'disconnected';
    }
    if (connState === 'connecting' || connState === 'new') {
      return 'connecting';
    }
    return 'healthy';
  }

  setJitterMode(mode) {
    const normalized = mode === 'balanced' ? 'balanced' : 'ultra';
    this.setStatsPollingMode({ jitterMode: normalized });
  }

  _isUltraJitterElevated() {
    return this.jitterMode === 'ultra' && (this.lastAppliedJitterTargetMs ?? 0) > 0;
  }

  _syncStatsPollingInterval() {
    const nextMs = resolveStatsPollingIntervalMs({
      uiVisible: this.statsUiVisible,
      abrActive: this.statsAbrActive,
      jitterMode: this.jitterMode,
      jitterElevated: this._isUltraJitterElevated(),
    });
    if (nextMs !== this.statsIntervalMs) {
      const becameFaster = nextMs < this.statsIntervalMs;
      this.statsIntervalMs = nextMs;
      if (this.statsTimer && !this.closed) {
        this._startStatsLoop();
        if (becameFaster) {
          void this._pollStats();
        }
      }
    }
  }

  setStatsPollingMode({ uiVisible, abrActive, jitterMode } = {}) {
    if (typeof uiVisible === 'boolean') {
      this.statsUiVisible = uiVisible;
    }
    if (typeof abrActive === 'boolean') {
      this.statsAbrActive = abrActive;
    }
    if (jitterMode === 'ultra' || jitterMode === 'balanced') {
      if (this.jitterMode !== jitterMode) {
        this.jitterMode = jitterMode;
        this.cleanSinceMs = null;
        const nextTarget = jitterMode === 'balanced' ? 20 : 0;
        const receivers = this.pc?.getReceivers?.() || [];
        const videoReceiver = receivers.find((r) => r.track?.kind === 'video');
        if (videoReceiver) {
          this._applyVideoJitterBufferTarget(videoReceiver, nextTarget);
        }
        const audioReceiver = receivers.find((r) => r.track?.kind === 'audio');
        if (audioReceiver) {
          this._applyAudioJitterBufferTarget(audioReceiver, nextTarget);
        }
      }
    }
    this._syncStatsPollingInterval();
  }

  // Cancel startup IDR retries without waiting for the 1s/5s stats poll. Either
  // the first rendered frame or the control channel may become ready first.
  _watchFirstFrame() {
    const video = this.videoEl;
    const stream = this.remoteStream;
    if (!video || this._cancelFirstFrame || this._firstFrameReady) return;
    const hasRvfc = typeof video.requestVideoFrameCallback === 'function';
    const ready = () => {
      if (this.closed || stream !== this.remoteStream) return;
      this._cancelFirstFrame = null;
      this._firstFrameReady = true;
      this._lastRvfcMs = hasRvfc ? performance.now() : null;
      this._confirmFirstFrame();
      this._startDecoderWatchdog();
    };
    if (hasRvfc) {
      const id = video.requestVideoFrameCallback(ready);
      this._cancelFirstFrame = () => video.cancelVideoFrameCallback?.(id);
    } else {
      video.addEventListener?.('loadeddata', ready, { once: true });
      this._cancelFirstFrame = () => video.removeEventListener?.('loadeddata', ready);
    }
  }

  _confirmFirstFrame() {
    if (this._firstFrameReady && !this.closed && this.controlChannel?.readyState === 'open') {
      this.sendControlJson({ type: 'first_frame' });
    }
  }

  _resetDecoderWatchdogBaseline() {
    const lastWatchdogIdrMs = this._watchdogState?.lastWatchdogIdrMs ?? null;
    this._watchdogState = createInitialDecoderWatchdogState(lastWatchdogIdrMs);
  }

  _cancelRvfc() {
    if (this._rvfcId !== null) {
      const id = this._rvfcId;
      const video = this._rvfcVideoEl || this.videoEl;
      this._rvfcId = null;
      this._rvfcVideoEl = null;
      try {
        video?.cancelVideoFrameCallback?.(id);
      } catch (_) {}
    }
  }

  _scheduleRvfc() {
    const video = this.videoEl;
    if (
      this.closed ||
      !this._firstFrameReady ||
      !video ||
      typeof video.requestVideoFrameCallback !== 'function'
    ) {
      return;
    }
    if (typeof document !== 'undefined' && document.visibilityState !== 'visible') {
      return;
    }
    if (this._rvfcId !== null || !this._rvfcCallback) {
      return;
    }
    this._rvfcVideoEl = video;
    this._rvfcId = video.requestVideoFrameCallback(this._rvfcCallback);
  }

  _readTotalVideoFrames(videoEl) {
    if (!videoEl || typeof videoEl.getVideoPlaybackQuality !== 'function') {
      return null;
    }
    try {
      const q = videoEl.getVideoPlaybackQuality();
      const total = q?.totalVideoFrames;
      return typeof total === 'number' && Number.isFinite(total) && total >= 0 ? total : null;
    } catch (_) {
      return null;
    }
  }

  _startDecoderWatchdog() {
    if (this.closed || !this._firstFrameReady) return;
    const preservedRvfcMs = this._lastRvfcMs;
    this._stopDecoderWatchdog();
    this._lastRvfcMs = preservedRvfcMs;

    const token = this._watchdogToken;
    const video = this.videoEl;
    const stream = this.remoteStream;
    this._lastWatchdogTotalVideoFrames = this._readTotalVideoFrames(video);
    this._rvfcFiredSincePoll = false;

    // One-shot rVFC callback: never re-arms per frame (avoids 60-120Hz main-thread +
    // compositor metadata IPC overhead). Re-armed at most once per 700ms poll when needed.
    this._rvfcCallback = () => {
      this._rvfcId = null;
      this._rvfcVideoEl = null;
      if (
        this.closed ||
        this._watchdogToken !== token ||
        this.videoEl !== video ||
        this.remoteStream !== stream
      ) {
        return;
      }
      if (typeof document !== 'undefined' && document.visibilityState !== 'visible') {
        this._lastRvfcMs = null;
        this._rvfcFiredSincePoll = false;
        this._resetDecoderWatchdogBaseline();
        return;
      }
      this._lastRvfcMs = performance.now();
      this._rvfcFiredSincePoll = true;
    };

    if (typeof document !== 'undefined' && typeof document.addEventListener === 'function') {
      this._visibilityChangeHandler = () => {
        if (this.closed || this._watchdogToken !== token) return;
        if (document.visibilityState !== 'visible') {
          this._cancelRvfc();
          this._lastRvfcMs = null;
          this._rvfcFiredSincePoll = false;
          this._lastWatchdogTotalVideoFrames = null;
          this._resetDecoderWatchdogBaseline();
        } else if (this._firstFrameReady) {
          this._lastWatchdogTotalVideoFrames = this._readTotalVideoFrames(this.videoEl);
          this._rvfcFiredSincePoll = false;
          if (this._lastWatchdogTotalVideoFrames === null) {
            this._scheduleRvfc();
          }
        }
      };
      document.addEventListener('visibilitychange', this._visibilityChangeHandler);
    }

    if (video && typeof video.addEventListener === 'function') {
      this._watchdogVideoEl = video;
      this._videoPauseHandler = () => {
        if (this.closed || this._watchdogToken !== token) return;
        this._rvfcFiredSincePoll = false;
        this._resetDecoderWatchdogBaseline();
      };
      video.addEventListener('pause', this._videoPauseHandler);
    }

    // Prefer zero-hook getVideoPlaybackQuality().totalVideoFrames when available;
    // only register a single-shot rVFC probe when playback quality API is absent.
    if (this._lastWatchdogTotalVideoFrames === null) {
      this._scheduleRvfc();
    }
    this._watchdogTimer = setInterval(() => {
      void this._pollDecoderWatchdog();
    }, DECODER_WATCHDOG_INTERVAL_MS);
  }

  _stopDecoderWatchdog() {
    this._watchdogToken += 1;
    this._watchdogInFlight = false;
    if (this._watchdogTimer) {
      clearInterval(this._watchdogTimer);
      this._watchdogTimer = null;
    }
    this._cancelRvfc();
    this._rvfcCallback = null;
    this._lastRvfcMs = null;
    this._rvfcFiredSincePoll = false;
    this._lastWatchdogTotalVideoFrames = null;
    if (
      this._visibilityChangeHandler &&
      typeof document !== 'undefined' &&
      typeof document.removeEventListener === 'function'
    ) {
      try {
        document.removeEventListener('visibilitychange', this._visibilityChangeHandler);
      } catch (_) {}
    }
    this._visibilityChangeHandler = null;
    if (
      this._watchdogVideoEl &&
      this._videoPauseHandler &&
      typeof this._watchdogVideoEl.removeEventListener === 'function'
    ) {
      try {
        this._watchdogVideoEl.removeEventListener('pause', this._videoPauseHandler);
      } catch (_) {}
    }
    this._watchdogVideoEl = null;
    this._videoPauseHandler = null;
    this._watchdogState = createInitialDecoderWatchdogState();
  }

  _checkDecoderWatchdogPreconditions() {
    const firstFrameReady = Boolean(this._firstFrameReady);
    const visible = typeof document === 'undefined' || document.visibilityState === 'visible';
    const videoEl = this.videoEl;
    const paused = !videoEl || Boolean(videoEl.paused);
    const healthy = this.getConnectionHealth() === 'healthy';
    return {
      ok: firstFrameReady && visible && !paused && healthy,
      firstFrameReady,
      visible,
      paused,
      healthy,
    };
  }

  _handleWatchdogPreconditionFailure(pre) {
    if (!pre.visible || pre.paused || !pre.healthy) {
      this._lastRvfcMs = null;
      this._rvfcFiredSincePoll = false;
      this._lastWatchdogTotalVideoFrames = null;
    }
    this._resetDecoderWatchdogBaseline();
  }

  async _pollDecoderWatchdog() {
    if (this.closed || this._watchdogInFlight) return;
    const pre = this._checkDecoderWatchdogPreconditions();
    if (!pre.ok) {
      this._handleWatchdogPreconditionFailure(pre);
      return;
    }

    const videoEl = this.videoEl;
    const hasRvfc = typeof videoEl?.requestVideoFrameCallback === 'function';
    const now = performance.now();

    // Fast path 1 (zero compositor hooks, zero getStats): synchronous totalVideoFrames check.
    const totalVideoFrames = this._readTotalVideoFrames(videoEl);
    if (totalVideoFrames !== null) {
      const prevTotal = this._lastWatchdogTotalVideoFrames;
      this._lastWatchdogTotalVideoFrames = totalVideoFrames;
      if (prevTotal !== null && totalVideoFrames > prevTotal) {
        this._lastRvfcMs = now;
        this._rvfcFiredSincePoll = false;
        this._cancelRvfc();
        this._resetDecoderWatchdogBaseline();
        return;
      }
      // No playback quality progress yet: arm one-shot rVFC probe if available so any
      // presented frame updates _lastRvfcMs, then fall through to getStats() stall check.
      if (hasRvfc) {
        this._scheduleRvfc();
      }
    } else if (hasRvfc) {
      // Fast path 2 (at most 1.4Hz one-shot rVFC probe when playback quality API is absent).
      if (
        this._rvfcFiredSincePoll ||
        (isFiniteNumber(this._lastRvfcMs) && now - this._lastRvfcMs < DECODER_WATCHDOG_RVFC_RECENT_MS)
      ) {
        this._rvfcFiredSincePoll = false;
        this._resetDecoderWatchdogBaseline();
        this._scheduleRvfc();
        return;
      }
      this._scheduleRvfc();
    }

    const pc = this.pc;
    if (!pc || typeof pc.getStats !== 'function') {
      this._resetDecoderWatchdogBaseline();
      return;
    }

    const token = this._watchdogToken;
    this._watchdogInFlight = true;
    let report;
    try {
      report = await pc.getStats();
    } catch (_) {
      return;
    } finally {
      if (this._watchdogToken === token) {
        this._watchdogInFlight = false;
      }
    }

    if (this.closed || this._watchdogToken !== token || this.pc !== pc || this.videoEl !== videoEl) {
      return;
    }
    const postPre = this._checkDecoderWatchdogPreconditions();
    if (!postPre.ok) {
      this._handleWatchdogPreconditionFailure(postPre);
      return;
    }

    const videoInbound = findVideoInboundStat(report);
    const prevLastIdrMs = this._watchdogState?.lastWatchdogIdrMs ?? null;
    const result = evaluateRuntimeDecoderStall(this._watchdogState, {
      now: performance.now(),
      firstFrameReady: postPre.firstFrameReady,
      visible: postPre.visible,
      paused: postPre.paused,
      healthy: postPre.healthy,
      hasRvfc,
      lastRvfcMs: this._lastRvfcMs,
      packetsReceived: videoInbound?.packetsReceived ?? null,
      framesDecoded: videoInbound?.framesDecoded ?? null,
    });
    this._watchdogState = result.nextState;

    if (result.triggerIdr) {
      const sent = this.requestIdr();
      if (sent === false) {
        this._watchdogState = {
          ...result.nextState,
          lastWatchdogIdrMs: prevLastIdrMs,
        };
      }
    }
  }

  _startStatsLoop() {
    this._stopStatsLoop();
    this.statsIntervalMs = resolveStatsPollingIntervalMs({
      uiVisible: this.statsUiVisible,
      abrActive: this.statsAbrActive,
      jitterMode: this.jitterMode,
      jitterElevated: this._isUltraJitterElevated(),
    });
    this.statsTimer = setInterval(() => {
      this._pollStats();
    }, this.statsIntervalMs);
  }

  _stopStatsLoop() {
    if (this.statsTimer) {
      clearInterval(this.statsTimer);
      this.statsTimer = null;
    }
  }

  async _pollStats() {
    const pc = this.pc;
    if (!pc || this.closed || this.statsInFlight) return;

    this.statsInFlight = true;
    let report;
    try {
      report = await pc.getStats();
    } catch (_) {
      this.statsInFlight = false;
      return;
    }

    try {
      if (this.closed || this.pc !== pc) return;

      let videoInbound = null;
      let selectedPair = null;
      let transportSelectedPairId = null;

      report.forEach((stat) => {
        if (stat.type === 'inbound-rtp' && stat.kind === 'video') {
          videoInbound = stat;
        } else if (stat.type === 'transport' && stat.selectedCandidatePairId) {
          transportSelectedPairId = stat.selectedCandidatePairId;
        } else if (stat.type === 'candidate-pair' && (stat.nominated || stat.state === 'succeeded')) {
          if (!selectedPair || stat.selected) {
            selectedPair = stat;
          }
        }
      });

      if (transportSelectedPairId) {
        const transportPair = report.get(transportSelectedPairId);
        if (transportPair) {
          selectedPair = transportPair;
        }
      }

    const now = performance.now();
    const rttMs = selectedPair?.currentRoundTripTime != null
      ? selectedPair.currentRoundTripTime * 1000
      : 0;
    const localCand = selectedPair?.localCandidateId ? report.get(selectedPair.localCandidateId) : null;
    const remoteCand = selectedPair?.remoteCandidateId ? report.get(selectedPair.remoteCandidateId) : null;
    const localCandidateType = localCand?.candidateType || '';
    const remoteCandidateType = remoteCand?.candidateType || '';
    const iceProtocol = (localCand?.relayProtocol || localCand?.protocol || remoteCand?.protocol || '').toLowerCase();
    let iceRoute = '';
    if (localCandidateType === 'relay' || remoteCandidateType === 'relay') {
      iceRoute = 'relay';
    } else if (
      localCandidateType === 'srflx' ||
      localCandidateType === 'prflx' ||
      remoteCandidateType === 'srflx' ||
      remoteCandidateType === 'prflx'
    ) {
      iceRoute = 'p2p';
    } else if (localCandidateType === 'host' || remoteCandidateType === 'host') {
      iceRoute = 'lan';
    }

    let fps = 0;
    let bitrateMbps = 0;
    let lossPct = 0;
    let jitterMs = 0;
    let decodeMs = 0;
    let jitterBufferMs = 0;
    let framesDropped = 0;
    let nackCount = 0;
    let pliCount = 0;
    let freezeCount = 0;

    if (videoInbound) {
      jitterMs = (videoInbound.jitter || 0) * 1000;
      framesDropped = videoInbound.framesDropped || 0;
      nackCount = videoInbound.nackCount || 0;
      pliCount = videoInbound.pliCount || 0;
      freezeCount = videoInbound.freezeCount || 0;
      const prev = this.prevVideoStats;
      const framesDecoded = videoInbound.framesDecoded || 0;
      const totalDecodeTime = videoInbound.totalDecodeTime || 0;
      const jbDelay = videoInbound.jitterBufferDelay || 0;
      const jbEmitted = videoInbound.jitterBufferEmittedCount || 0;
      const packetsReceived = videoInbound.packetsReceived || 0;
      const packetsLost = videoInbound.packetsLost || 0;
      const bytesReceived = videoInbound.bytesReceived || 0;

      if (prev) {
        const dtSec = Math.max((videoInbound.timestamp - prev.timestamp) / 1000, 0.001);
        const dFrames = Math.max(0, framesDecoded - prev.framesDecoded);
        const dDecode = Math.max(0, totalDecodeTime - prev.totalDecodeTime);
        const dJbDelay = Math.max(0, jbDelay - (prev.jbDelay || 0));
        const dJbEmitted = Math.max(0, jbEmitted - (prev.jbEmitted || 0));
        const dRecv = Math.max(0, packetsReceived - prev.packetsReceived);
        const dLost = Math.max(0, packetsLost - prev.packetsLost);
        const dBytes = Math.max(0, bytesReceived - (prev.bytesReceived || 0));

        fps = videoInbound.framesPerSecond != null ? videoInbound.framesPerSecond : dFrames / dtSec;
        bitrateMbps = (dBytes * 8) / (dtSec * 1_000_000);
        decodeMs = dFrames > 0 ? (dDecode / dFrames) * 1000 : 0;
        jitterBufferMs = dJbEmitted > 0 ? (dJbDelay / dJbEmitted) * 1000 : 0;
        const totalPkts = dRecv + dLost;
        lossPct = totalPkts > 0 ? (dLost / totalPkts) * 100 : 0;
      } else if (videoInbound.framesPerSecond != null) {
        fps = videoInbound.framesPerSecond;
      }

      this.prevVideoStats = {
        timestamp: videoInbound.timestamp,
        framesDecoded,
        totalDecodeTime,
        jbDelay,
        jbEmitted,
        packetsReceived,
        packetsLost,
        bytesReceived,
      };
    }

    this._updateJitterBufferTarget(lossPct, rttMs, jitterMs, now);

    const dpr = typeof window !== 'undefined' ? (window.devicePixelRatio || 1) : 1;
    const videoWidth = this.videoEl?.videoWidth || videoInbound?.frameWidth || 0;
    const videoHeight = this.videoEl?.videoHeight || videoInbound?.frameHeight || 0;
    let renderWidth = 0;
    let renderHeight = 0;
    const customRender = this.callbacks.getRenderDimensions?.();
    if (customRender && customRender.width > 0 && customRender.height > 0) {
      renderWidth = Math.round(customRender.width);
      renderHeight = Math.round(customRender.height);
    } else if (this.videoEl) {
      let cw = this._cachedVideoRect.width;
      let ch = this._cachedVideoRect.height;
      if ((cw <= 0 || ch <= 0) && typeof this.videoEl.getBoundingClientRect === 'function') {
        const rect = this.videoEl.getBoundingClientRect();
        cw = rect.width || 0;
        ch = rect.height || 0;
        this._cachedVideoRect = { width: cw, height: ch };
      }
      if (videoWidth > 0 && videoHeight > 0 && cw > 0 && ch > 0) {
        const va = videoWidth / videoHeight;
        const ea = cw / ch;
        if (ea > va) cw = ch * va;
        else if (ea < va) ch = cw / va;
      }
      renderWidth = Math.round(cw * dpr);
      renderHeight = Math.round(ch * dpr);
    }

    const summary = {
      rttMs: round1(rttMs),
      lossPct: round1(lossPct),
      jitterMs: round1(jitterMs),
      decodeMs: round1(decodeMs),
      jitterBufferMs: round1(jitterBufferMs),
      framesDropped,
      nackCount,
      pliCount,
      freezeCount,
      fps: round1(fps),
      bitrateMbps: round1(bitrateMbps),
      videoWidth,
      videoHeight,
      renderWidth,
      renderHeight,
      dpr: Math.round(dpr * 100) / 100,
      iceRoute,
      localCandidateType,
      remoteCandidateType,
      iceProtocol,
    };

      if (this.statsUiVisible || !this._sentInitialStats) {
        this._sentInitialStats = true;
        this.callbacks.onStats?.(summary);
      }
      if (
        this.statsAbrActive ||
        this._lastTelemetrySentMs === 0 ||
        this.statsIntervalMs >= STATS_TELEMETRY_IDLE_MS ||
        now - this._lastTelemetrySentMs >= STATS_TELEMETRY_IDLE_MS - STATS_TELEMETRY_JITTER_TOLERANCE_MS
      ) {
        this._lastTelemetrySentMs = now;
        this.sendControlJson({ type: 'stats', ...summary });
      }
    } finally {
      this.statsInFlight = false;
    }
  }

  _applyReceiverJitterBufferTarget(receiver, targetMs, lastTargetKey) {
    if (!receiver || targetMs === null || targetMs === this[lastTargetKey]) {
      return false;
    }
    const hasJbTarget = 'jitterBufferTarget' in receiver;
    const hasPlayoutHint = 'playoutDelayHint' in receiver;
    if (!hasJbTarget && !hasPlayoutHint) return false;

    let applied = false;
    if (hasJbTarget) {
      try {
        receiver.jitterBufferTarget = targetMs;
        applied = true;
      } catch (_) {
        // Fall back to legacy playoutDelayHint if jitterBufferTarget fails
      }
    }
    if (!applied && hasPlayoutHint) {
      try {
        receiver.playoutDelayHint = targetMs / 1000;
        applied = true;
      } catch (_) {
        // Ignore browser-specific playoutDelayHint validation errors
      }
    }
    if (applied) {
      this[lastTargetKey] = targetMs;
    }
    return applied;
  }

  _applyVideoJitterBufferTarget(receiver, targetMs) {
    return this._applyReceiverJitterBufferTarget(receiver, targetMs, 'lastAppliedJitterTargetMs');
  }

  _applyAudioJitterBufferTarget(receiver, targetMs) {
    return this._applyReceiverJitterBufferTarget(receiver, targetMs, 'lastAppliedAudioJitterTargetMs');
  }

  _updateJitterBufferTarget(lossPct, rttMs, jitterMs, now) {
    const pc = this.pc;
    if (!pc) return;
    const receivers = pc.getReceivers();
    const videoReceiver = receivers.find((r) => r.track?.kind === 'video');
    if (!videoReceiver) return;

    const { targetMs, nextCleanSinceMs, nextBaselineRttMs } = resolveJitterBufferTarget({
      jitterMode: this.jitterMode,
      lossPct,
      rttMs,
      jitterMs,
      baselineRttMs: this.baselineRttMs,
      now,
      cleanSinceMs: this.cleanSinceMs,
    });
    this.cleanSinceMs = nextCleanSinceMs;
    this.baselineRttMs = nextBaselineRttMs;

    if (targetMs !== null) {
      const changed = this._applyVideoJitterBufferTarget(videoReceiver, targetMs);
      const audioReceiver = receivers.find((r) => r.track?.kind === 'audio');
      if (audioReceiver) {
        this._applyAudioJitterBufferTarget(audioReceiver, targetMs);
      }
      if (changed) {
        this._syncStatsPollingInterval();
      }
    }
  }

  async disconnect({ beacon = false, notifyServer = true } = {}) {
    this.closed = true;
    this._cancelFirstFrame?.();
    this._cancelFirstFrame = null;
    this._firstFrameReady = false;
    this._stopStatsLoop();
    this._stopDecoderWatchdog();

    const sid = this.sessionId;
    this.sessionId = null;

    if (this.controlChannel) {
      try {
        this.controlChannel.onopen = null;
        this.controlChannel.onmessage = null;
        this.controlChannel.onerror = null;
        this.controlChannel.onclose = null;
        this.controlChannel.close();
      } catch (_) {}
      this.controlChannel = null;
    }
    if (this.motionChannel) {
      try {
        this.motionChannel.onopen = null;
        this.motionChannel.onerror = null;
        this.motionChannel.onclose = null;
        this.motionChannel.close();
      } catch (_) {}
      this.motionChannel = null;
    }
    if (this.pc) {
      try {
        this.pc.ontrack = null;
        this.pc.onconnectionstatechange = null;
        this.pc.oniceconnectionstatechange = null;
        this.pc.close();
      } catch (_) {}
      this.pc = null;
    }
    if (this.micStream) {
      for (const track of this.micStream.getTracks()) {
        track.stop();
      }
      this.micStream = null;
    }
    this._detachVideoPlaybackListeners();
    if (this.videoEl) {
      this.videoEl.srcObject = null;
    }
    this.remoteStream = null;
    this.remoteAudioTrack = null;
    this.lastAppliedJitterTargetMs = null;
    this.lastAppliedAudioJitterTargetMs = null;
    this.statsInFlight = false;

    if (notifyServer && sid) {
      await this._notifyServerStop(sid, { beacon });
    }
  }
}
