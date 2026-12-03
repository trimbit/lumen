import assert from 'node:assert/strict';
import {
  HUD_BUTTON_ITEMS,
  HUD_CONFIG_STORAGE_KEY,
  HUD_OPACITY_MAX,
  HUD_OPACITY_MIN,
  HUD_PRESETS,
  HUD_SCALE_MAX,
  HUD_SCALE_MIN,
  HUD_STAT_ITEMS,
  applyHudPreset,
  createDefaultHudConfig,
  hasAnyVisibleStat,
  loadHudConfig,
  moveHudButton,
  normalizeHudConfig,
  saveHudConfig,
} from '../../src_assets/common/assets/web/play/hud_config.js';

function createMemoryStorage() {
  const map = new Map();
  return {
    getItem: (k) => (map.has(k) ? map.get(k) : null),
    setItem: (k, v) => map.set(k, String(v)),
    removeItem: (k) => map.delete(k),
  };
}

// 1. Default config includes all stats and buttons in declared order
{
  const cfg = createDefaultHudConfig();
  assert.equal(cfg.scale, 1.0);
  assert.equal(cfg.opacity, 0.95);
  assert.equal(cfg.hoverOpaque, true);
  assert.equal(cfg.backdropBlur, true);
  assert.equal(cfg.showGrip, true);
  assert.equal(cfg.showStatusDot, true);
  assert.equal(cfg.showBitrateTarget, true);
  assert.equal(cfg.buttonOrder.length, HUD_BUTTON_ITEMS.length);
  assert.equal(Object.keys(cfg.stats).length, HUD_STAT_ITEMS.length);
  assert.equal(hasAnyVisibleStat(cfg), true);
}

// 2. Normalization clamps scale/opacity, merges new buttons, deduplicates, and ignores unknown IDs
{
  const normalized = normalizeHudConfig({
    scale: 99,
    opacity: 0.01,
    hoverOpaque: false,
    backdropBlur: false,
    showGrip: false,
    stats: { fps: false, unknownStat: true },
    buttonOrder: ['disconnect', 'fullscreen', 'disconnect', 'nonexistent'],
    visibleButtons: { fullscreen: false, perfOverlay: true },
  });
  assert.equal(normalized.scale, HUD_SCALE_MAX);
  assert.equal(normalized.opacity, HUD_OPACITY_MIN);
  assert.equal(normalized.hoverOpaque, false);
  assert.equal(normalized.backdropBlur, false);
  assert.equal(normalized.showGrip, false);
  assert.equal(normalized.stats.fps, false);
  assert.equal(normalized.stats.rtt, true);
  assert.equal('unknownStat' in normalized.stats, false);
  assert.equal(normalized.buttonOrder[0], 'disconnect');
  assert.equal(normalized.buttonOrder[1], 'fullscreen');
  assert.equal(normalized.buttonOrder.length, HUD_BUTTON_ITEMS.length);
  assert.equal(normalized.buttonOrder.includes('nonexistent'), false);
  assert.equal(normalized.visibleButtons.fullscreen, false);
  assert.equal(normalized.visibleButtons.perfOverlay, true);

  const lowScaleHighOpacity = normalizeHudConfig({ scale: 0.1, opacity: 5.0 });
  assert.equal(lowScaleHighOpacity.scale, HUD_SCALE_MIN);
  assert.equal(lowScaleHighOpacity.opacity, HUD_OPACITY_MAX);
}

// 3. Presets apply cleanly without losing reactivity references
{
  const cfg = createDefaultHudConfig();
  const orderRef = cfg.buttonOrder;
  const statsRef = cfg.stats;
  const buttonsRef = cfg.visibleButtons;

  for (const preset of HUD_PRESETS) {
    assert.equal(applyHudPreset(cfg, preset.id), true);
    assert.equal(cfg.buttonOrder, orderRef);
    assert.equal(cfg.stats, statsRef);
    assert.equal(cfg.visibleButtons, buttonsRef);
    assert.equal(cfg.buttonOrder.length, HUD_BUTTON_ITEMS.length);
  }

  assert.equal(applyHudPreset(cfg, 'buttons_only'), true);
  assert.equal(hasAnyVisibleStat(cfg), false);

  assert.equal(applyHudPreset(cfg, 'unknown_preset'), false);
}

// 4. Reordering buttons respects bounds
{
  const cfg = createDefaultHudConfig();
  const first = cfg.buttonOrder[0];
  const second = cfg.buttonOrder[1];
  const last = cfg.buttonOrder[cfg.buttonOrder.length - 1];

  assert.equal(moveHudButton(cfg, first, -1), false);
  assert.equal(moveHudButton(cfg, last, 1), false);
  assert.equal(moveHudButton(cfg, first, 1), true);
  assert.equal(cfg.buttonOrder[0], second);
  assert.equal(cfg.buttonOrder[1], first);
  assert.equal(moveHudButton(cfg, first, -1), true);
  assert.equal(cfg.buttonOrder[0], first);
}

// 5. Persistence round-trip & corrupt storage recovery
{
  const storage = createMemoryStorage();
  const cfg = createDefaultHudConfig();
  cfg.scale = 1.2;
  cfg.opacity = 0.55;
  cfg.stats.resolution = true;
  cfg.visibleButtons.perfOverlay = true;
  moveHudButton(cfg, 'disconnect', -2);
  saveHudConfig(cfg, storage);

  const loaded = loadHudConfig(storage);
  assert.equal(loaded.scale, 1.2);
  assert.equal(loaded.opacity, 0.55);
  assert.equal(loaded.stats.resolution, true);
  assert.equal(loaded.visibleButtons.perfOverlay, true);
  assert.deepEqual(loaded.buttonOrder, cfg.buttonOrder);

  storage.setItem(HUD_CONFIG_STORAGE_KEY, '{corrupt json');
  const recovered = loadHudConfig(storage);
  assert.deepEqual(recovered, createDefaultHudConfig());
}

console.log('test_hud_config: all assertions passed');
