export const DEFAULT_RECONNECT_BACKOFF_MS = Object.freeze([800, 1500, 3000, 5000, 8000]);

export class ReconnectController {
  constructor(options = {}) {
    this.backoffMs =
      Array.isArray(options.backoffMs) && options.backoffMs.length > 0
        ? options.backoffMs.map((ms) => Math.max(0, Number(ms) || 0))
        : DEFAULT_RECONNECT_BACKOFF_MS;
    this.maxAttempts = this.backoffMs.length;
    this.resumeSettleMs = Math.max(0, Number(options.resumeSettleMs ?? 250));
    this.disconnectedGraceMs = Math.max(0, Number(options.disconnectedGraceMs ?? 4000));
    this.resumeDisconnectedGraceMs = Math.max(0, Number(options.resumeDisconnectedGraceMs ?? 1200));
    this.resumeLivenessCheckDelayMs = Math.max(0, Number(options.resumeLivenessCheckDelayMs ?? 1800));
    this.resumeLivenessBackgroundThresholdMs = Math.max(
      0,
      Number(options.resumeLivenessBackgroundThresholdMs ?? 3000)
    );

    this.isEnabled = typeof options.isEnabled === 'function' ? options.isEnabled : () => true;
    this.shouldReconnect = typeof options.shouldReconnect === 'function' ? options.shouldReconnect : () => false;
    this.isHidden = typeof options.isHidden === 'function' ? options.isHidden : () => false;
    this.isOnline = typeof options.isOnline === 'function' ? options.isOnline : () => true;
    this.getHealth = typeof options.getHealth === 'function' ? options.getHealth : () => 'dead';
    this.doReconnect =
      typeof options.doReconnect === 'function'
        ? options.doReconnect
        : async () => ({ ok: false, error: 'Reconnect handler not configured' });
    this.onResumeHealthy = typeof options.onResumeHealthy === 'function' ? options.onResumeHealthy : () => {};
    this.onStateChange = typeof options.onStateChange === 'function' ? options.onStateChange : () => {};

    this.now = typeof options.now === 'function' ? options.now : () => Date.now();
    this.setTimeoutFn =
      typeof options.setTimeoutFn === 'function' ? options.setTimeoutFn : (fn, ms) => setTimeout(fn, ms);
    this.clearTimeoutFn =
      typeof options.clearTimeoutFn === 'function' ? options.clearTimeoutFn : (id) => clearTimeout(id);
    this.setIntervalFn =
      typeof options.setIntervalFn === 'function' ? options.setIntervalFn : (fn, ms) => setInterval(fn, ms);
    this.clearIntervalFn =
      typeof options.clearIntervalFn === 'function' ? options.clearIntervalFn : (id) => clearInterval(id);

    this.status = 'idle';
    this.attempt = 0;
    this.nextRetryAt = null;
    this.countdownSec = 0;
    this.lastError = '';

    this._gen = 0;
    this._hiddenAt = null;
    this._lastHealthyResumeAt = 0;
    this._destroyed = false;

    this._retryTimer = null;
    this._countdownTimer = null;
    this._disconnectedGraceTimer = null;
    this._resumeCheckTimer = null;
  }

  getSnapshot() {
    return {
      status: this.status,
      attempt: this.attempt,
      maxAttempts: this.maxAttempts,
      nextRetryAt: this.nextRetryAt,
      countdownSec: this.countdownSec,
      lastError: this.lastError,
    };
  }

  _emit() {
    this.onStateChange(this.getSnapshot());
  }

  _clearRetryTimers() {
    if (this._retryTimer !== null) {
      this.clearTimeoutFn(this._retryTimer);
      this._retryTimer = null;
    }
    if (this._countdownTimer !== null) {
      this.clearIntervalFn(this._countdownTimer);
      this._countdownTimer = null;
    }
    this.nextRetryAt = null;
    this.countdownSec = 0;
  }

  _clearGraceTimers() {
    if (this._disconnectedGraceTimer !== null) {
      this.clearTimeoutFn(this._disconnectedGraceTimer);
      this._disconnectedGraceTimer = null;
    }
    if (this._resumeCheckTimer !== null) {
      this.clearTimeoutFn(this._resumeCheckTimer);
      this._resumeCheckTimer = null;
    }
  }

  _clearAllTimers() {
    this._clearRetryTimers();
    this._clearGraceTimers();
  }

  _scheduleRetry(delayMs) {
    this._clearRetryTimers();
    const safeDelay = Math.max(0, Number(delayMs) || 0);
    const gen = this._gen;
    this.status = 'scheduled';
    this.nextRetryAt = this.now() + safeDelay;
    this.countdownSec = safeDelay > 0 ? Math.max(1, Math.ceil(safeDelay / 1000)) : 0;
    this._emit();

    if (safeDelay >= 1000) {
      this._countdownTimer = this.setIntervalFn(() => {
        if (this._destroyed || gen !== this._gen || this.status !== 'scheduled' || this.nextRetryAt === null) {
          this._clearRetryTimers();
          return;
        }
        const remaining = Math.max(0, this.nextRetryAt - this.now());
        const nextSec = remaining > 0 ? Math.max(1, Math.ceil(remaining / 1000)) : 0;
        if (nextSec !== this.countdownSec) {
          this.countdownSec = nextSec;
          this._emit();
        }
      }, 250);
    }

    this._retryTimer = this.setTimeoutFn(() => {
      this._clearRetryTimers();
      if (this._destroyed || gen !== this._gen) return;
      this._runAttempt();
    }, safeDelay);
  }

  async _runAttempt() {
    if (this._destroyed || this.status === 'attempting') return;
    if (!this.shouldReconnect()) {
      this.cancel();
      return;
    }
    if (this.isHidden()) {
      this._clearRetryTimers();
      this.status = 'waiting_foreground';
      this._emit();
      return;
    }
    if (!this.isOnline()) {
      this._clearRetryTimers();
      this.status = 'waiting_online';
      this._emit();
      return;
    }

    this._clearAllTimers();
    const gen = this._gen;
    this.attempt += 1;
    this.status = 'attempting';
    this._emit();

    let result;
    try {
      result = await this.doReconnect({
        attempt: this.attempt,
        maxAttempts: this.maxAttempts,
      });
    } catch (err) {
      result = { ok: false, error: err?.message || 'Reconnect failed' };
    }

    if (this._destroyed || gen !== this._gen) return;
    if (!this.shouldReconnect()) {
      this.cancel();
      return;
    }

    if (result?.ok) {
      // Keep attempt count until onConnected() confirms ICE reached 'connected',
      // so persistent ICE failures still respect maxAttempts instead of looping forever.
      this.status = 'idle';
      this.lastError = '';
      this._emit();
      return;
    }

    this.lastError = typeof result?.error === 'string' ? result.error : '';

    if (this.isHidden()) {
      this.attempt = 0;
      this.status = 'waiting_foreground';
      this._emit();
      return;
    }
    if (!this.isOnline()) {
      this.status = 'waiting_online';
      this._emit();
      return;
    }
    if (!this.isEnabled()) {
      this.status = 'idle';
      this._emit();
      return;
    }
    if (this.attempt < this.maxAttempts) {
      const idx = Math.min(this.attempt, this.backoffMs.length - 1);
      this._scheduleRetry(this.backoffMs[idx]);
    } else {
      this.status = 'exhausted';
      this._emit();
    }
  }

  onConnected() {
    if (this._destroyed) return;
    this._gen += 1;
    this._clearAllTimers();
    this._hiddenAt = null;
    this.status = 'idle';
    this.attempt = 0;
    this.lastError = '';
    this._emit();
  }

  onDisconnected() {
    if (this._destroyed || !this.shouldReconnect() || !this.isEnabled()) return;
    if (this.status === 'attempting' || this.status === 'scheduled') return;
    if (this.isHidden()) return;
    if (this._disconnectedGraceTimer !== null) return;

    const gen = this._gen;
    this._disconnectedGraceTimer = this.setTimeoutFn(() => {
      this._disconnectedGraceTimer = null;
      if (this._destroyed || gen !== this._gen) return;
      if (!this.shouldReconnect() || !this.isEnabled() || this.isHidden()) return;
      const health = this.getHealth();
      if (health !== 'healthy') {
        this.onConnectionLost('Connection interrupted');
      }
    }, this.disconnectedGraceMs);
  }

  onConnectionLost(reason = '') {
    if (this._destroyed || !this.shouldReconnect()) return;
    if (this.status === 'attempting') return;

    this._clearGraceTimers();
    if (reason && !this.lastError) {
      this.lastError = reason;
    }

    if (!this.isEnabled()) {
      this._clearRetryTimers();
      this.status = 'idle';
      this._emit();
      return;
    }

    if (this.isHidden()) {
      this._clearRetryTimers();
      this.attempt = 0;
      this.status = 'waiting_foreground';
      this._emit();
      return;
    }

    if (!this.isOnline()) {
      this._clearRetryTimers();
      this.status = 'waiting_online';
      this._emit();
      return;
    }

    if (this.status === 'scheduled') return;

    if (this.attempt >= this.maxAttempts) {
      this.status = 'exhausted';
      this._emit();
      return;
    }

    const idx = Math.min(this.attempt, this.backoffMs.length - 1);
    this._scheduleRetry(this.backoffMs[idx]);
  }

  onVisibilityHidden() {
    if (this._destroyed) return;
    if (this._hiddenAt === null) {
      this._hiddenAt = this.now();
    }
    this._clearGraceTimers();
    if (this.status === 'scheduled') {
      this._clearRetryTimers();
      this.attempt = 0;
      this.status = 'waiting_foreground';
      this._emit();
    }
  }

  markPendingForegroundReconnect() {
    if (this._destroyed) return;
    this._gen += 1;
    this._clearAllTimers();
    if (this._hiddenAt === null) {
      this._hiddenAt = this.now();
    }
    this.attempt = 0;
    this.lastError = '';
    this.status = this.isEnabled() ? 'waiting_foreground' : 'idle';
    this._emit();
  }

  onForegroundResume() {
    if (this._destroyed || !this.shouldReconnect()) return;

    const hiddenDurationMs = this._hiddenAt !== null ? Math.max(0, this.now() - this._hiddenAt) : 0;
    this._hiddenAt = null;
    this._clearGraceTimers();

    if (this.status === 'attempting' || this.status === 'scheduled') {
      return;
    }

    const health = this.getHealth();

    if (health === 'healthy' && this.status === 'idle') {
      const t = this.now();
      if (t - this._lastHealthyResumeAt >= 500) {
        this._lastHealthyResumeAt = t;
        this.onResumeHealthy();
      }
      if (this.isEnabled() && hiddenDurationMs >= this.resumeLivenessBackgroundThresholdMs) {
        const gen = this._gen;
        this._resumeCheckTimer = this.setTimeoutFn(() => {
          this._resumeCheckTimer = null;
          if (this._destroyed || gen !== this._gen) return;
          if (!this.shouldReconnect() || !this.isEnabled() || this.isHidden()) return;
          const postHealth = this.getHealth();
          if (postHealth !== 'healthy') {
            this.attempt = 0;
            this.lastError = '';
            this._scheduleRetry(0);
          }
        }, this.resumeLivenessCheckDelayMs);
      }
      return;
    }

    if (!this.isEnabled()) {
      return;
    }

    if (!this.isOnline()) {
      this.status = 'waiting_online';
      this._emit();
      return;
    }

    if (health === 'disconnected') {
      this.attempt = 0;
      this.lastError = '';
      const gen = this._gen;
      this._disconnectedGraceTimer = this.setTimeoutFn(() => {
        this._disconnectedGraceTimer = null;
        if (this._destroyed || gen !== this._gen) return;
        if (!this.shouldReconnect() || !this.isEnabled() || this.isHidden()) return;
        if (this.getHealth() !== 'healthy') {
          this._scheduleRetry(0);
        }
      }, this.resumeDisconnectedGraceMs);
      return;
    }

    if (
      health === 'dead' ||
      health === 'closed' ||
      this.status === 'waiting_foreground' ||
      this.status === 'exhausted'
    ) {
      this.attempt = 0;
      this.lastError = '';
      this._scheduleRetry(this.resumeSettleMs);
    }
  }

  onOffline() {
    if (this._destroyed || !this.shouldReconnect()) return;
    if (this.status === 'scheduled') {
      this._clearRetryTimers();
      this.status = 'waiting_online';
      this._emit();
    } else if (this.status === 'idle' && this.isEnabled()) {
      const health = this.getHealth();
      if (health === 'dead' || health === 'closed') {
        this.status = 'waiting_online';
        this._emit();
      }
    }
  }

  onOnline() {
    if (this._destroyed || !this.shouldReconnect() || !this.isEnabled() || this.isHidden()) return;
    if (this.status === 'attempting') return;

    const health = this.getHealth();
    if (
      this.status === 'waiting_online' ||
      this.status === 'scheduled' ||
      this.status === 'exhausted' ||
      health === 'dead' ||
      health === 'closed'
    ) {
      this.attempt = 0;
      this.lastError = '';
      this._scheduleRetry(this.resumeSettleMs);
    }
  }

  triggerManualReconnect() {
    if (this._destroyed || !this.shouldReconnect()) return;
    if (this.status === 'attempting') return;
    this._gen += 1;
    this._clearAllTimers();
    this.attempt = 0;
    this.lastError = '';
    this._runAttempt();
  }

  cancel() {
    this._gen += 1;
    this._clearAllTimers();
    this._hiddenAt = null;
    this.status = 'idle';
    this.attempt = 0;
    this.lastError = '';
    this._emit();
  }

  destroy() {
    this._destroyed = true;
    this._gen += 1;
    this._clearAllTimers();
  }
}
