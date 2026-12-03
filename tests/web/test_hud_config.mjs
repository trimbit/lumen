import assert from 'node:assert/strict';
import test from 'node:test';
import {
  HUD_BUTTON_ITEMS,
  HUD_CONFIG_STORAGE_KEY,
  HUD_OPACITY_MAX,
  HUD_OPACITY_MIN,
  HUD_PRESETS,
  HUD_SCALE_MAX,
  HUD_SCALE_MIN,
  HUD_STAT_ITEMS,
  PANEL_BLUR_MAX,
  PANEL_BLUR_MIN,
  PANEL_OPACITY_MAX,
  PANEL_OPACITY_MIN,
  PLAY_ACCENT_THEMES,
  applyHudPreset,
  buildPlayThemeVars,
  createDefaultHudConfig,
  hasAnyVisibleStat,
  loadHudConfig,
  moveHudButton,
  normalizeHudConfig,
  resolveAccentHex,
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

test('default config includes all stats, buttons, and theme defaults', () => {
  const cfg = createDefaultHudConfig();
  assert.equal(cfg.scale, 1.0);
  assert.equal(cfg.opacity, 0.95);
  assert.equal(cfg.panelOpacity, 0.82);
  assert.equal(cfg.panelBlur, 16);
  assert.equal(cfg.accentTheme, 'violet');
  assert.equal(cfg.customAccent, '#7c5cff');
  assert.equal(cfg.hoverOpaque, true);
  assert.equal(cfg.backdropBlur, true);
  assert.equal(cfg.showGrip, true);
  assert.equal(cfg.showStatusDot, true);
  assert.equal(cfg.showBitrateTarget, true);
  assert.equal(cfg.buttonOrder.length, HUD_BUTTON_ITEMS.length);
  assert.equal(Object.keys(cfg.stats).length, HUD_STAT_ITEMS.length);
  assert.equal(hasAnyVisibleStat(cfg), true);
});

test('normalizeHudConfig clamps numeric fields, validates accent hex, deduplicates and merges buttons', () => {
  const normalized = normalizeHudConfig({
    scale: 99,
    opacity: 0.01,
    panelOpacity: 5.0,
    panelBlur: 999,
    accentTheme: 'custom',
    customAccent: '#14B8A6',
    hoverOpaque: false,
    backdropBlur: false,
    showGrip: false,
    stats: { fps: false, unknownStat: true },
    buttonOrder: ['disconnect', 'fullscreen', 'disconnect', 'nonexistent'],
    visibleButtons: { fullscreen: false, perfOverlay: true },
  });
  assert.equal(normalized.scale, HUD_SCALE_MAX);
  assert.equal(normalized.opacity, HUD_OPACITY_MIN);
  assert.equal(normalized.panelOpacity, PANEL_OPACITY_MAX);
  assert.equal(normalized.panelBlur, PANEL_BLUR_MAX);
  assert.equal(normalized.accentTheme, 'custom');
  assert.equal(normalized.customAccent, '#14b8a6');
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

  const clampedLow = normalizeHudConfig({
    scale: 0.1,
    opacity: 5.0,
    panelOpacity: -1,
    panelBlur: -5,
    accentTheme: 'invalid_theme',
    customAccent: 'javascript:alert(1)',
  });
  assert.equal(clampedLow.scale, HUD_SCALE_MIN);
  assert.equal(clampedLow.opacity, HUD_OPACITY_MAX);
  assert.equal(clampedLow.panelOpacity, PANEL_OPACITY_MIN);
  assert.equal(clampedLow.panelBlur, PANEL_BLUR_MIN);
  assert.equal(clampedLow.accentTheme, 'violet');
  assert.equal(clampedLow.customAccent, '#7c5cff');
});

test('resolveAccentHex and buildPlayThemeVars guard against NaN and invalid CSS input', () => {
  assert.equal(resolveAccentHex({ accentTheme: 'teal' }), '#14b8a6');
  assert.equal(resolveAccentHex({ accentTheme: 'custom', customAccent: '#ABCDEF' }), '#abcdef');
  assert.equal(
    resolveAccentHex({ accentTheme: 'custom', customAccent: 'red; background:url(x)' }),
    PLAY_ACCENT_THEMES[0].hex
  );

  const dirtyVars = buildPlayThemeVars({
    panelOpacity: Number.NaN,
    panelBlur: 'not-a-number',
    accentTheme: 'custom',
    customAccent: 'evil()',
    backdropBlur: true,
  });
  for (const [k, v] of Object.entries(dirtyVars)) {
    assert.equal(v.includes('NaN'), false, `CSS var ${k} must not contain NaN: ${v}`);
    assert.equal(v.includes('evil'), false, `CSS var ${k} must not allow CSS injection: ${v}`);
  }
  assert.equal(dirtyVars['--play-surface-drawer'], 'rgba(18, 18, 22, 0.82)');
  assert.equal(dirtyVars['--play-blur-drawer'], 'blur(16px) saturate(155%)');

  const noBlurVars = buildPlayThemeVars({ backdropBlur: false, panelBlur: 20 });
  assert.equal(noBlurVars['--play-blur-drawer'], 'none');
  assert.equal(noBlurVars['--play-blur-subtle'], 'none');

  const lightAccentVars = buildPlayThemeVars({ accentTheme: 'mono' });
  assert.equal(lightAccentVars['--play-accent-fg'], '#111216');
});

test('applyHudPreset preserves reactivity references and respects includeTheme for backdropBlur', () => {
  const cfg = createDefaultHudConfig();
  cfg.backdropBlur = false;
  cfg.panelOpacity = 0.5;
  cfg.panelBlur = 8;
  cfg.accentTheme = 'rose';
  const orderRef = cfg.buttonOrder;
  const statsRef = cfg.stats;
  const buttonsRef = cfg.visibleButtons;

  for (const preset of HUD_PRESETS) {
    assert.equal(applyHudPreset(cfg, preset.id), true);
    assert.equal(cfg.buttonOrder, orderRef);
    assert.equal(cfg.stats, statsRef);
    assert.equal(cfg.visibleButtons, buttonsRef);
    assert.equal(cfg.buttonOrder.length, HUD_BUTTON_ITEMS.length);
    // includeTheme=false must preserve user's visual theme settings including backdropBlur
    assert.equal(cfg.backdropBlur, false);
    assert.equal(cfg.panelOpacity, 0.5);
    assert.equal(cfg.panelBlur, 8);
    assert.equal(cfg.accentTheme, 'rose');
  }

  assert.equal(applyHudPreset(cfg, 'buttons_only'), true);
  assert.equal(hasAnyVisibleStat(cfg), false);

  assert.equal(applyHudPreset(cfg, 'full', { includeTheme: true }), true);
  assert.equal(cfg.backdropBlur, true);
  assert.equal(cfg.panelOpacity, 0.82);
  assert.equal(cfg.panelBlur, 16);
  assert.equal(cfg.accentTheme, 'violet');

  assert.equal(applyHudPreset(cfg, 'unknown_preset'), false);
});

test('moveHudButton reorders buttons within bounds', () => {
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
});

test('persistence round-trip and corrupt localStorage recovery', () => {
  const storage = createMemoryStorage();
  const cfg = createDefaultHudConfig();
  cfg.scale = 1.2;
  cfg.opacity = 0.55;
  cfg.panelOpacity = 0.65;
  cfg.panelBlur = 12;
  cfg.accentTheme = 'emerald';
  cfg.stats.resolution = true;
  cfg.visibleButtons.perfOverlay = true;
  moveHudButton(cfg, 'disconnect', -2);
  saveHudConfig(cfg, storage);

  const loaded = loadHudConfig(storage);
  assert.equal(loaded.scale, 1.2);
  assert.equal(loaded.opacity, 0.55);
  assert.equal(loaded.panelOpacity, 0.65);
  assert.equal(loaded.panelBlur, 12);
  assert.equal(loaded.accentTheme, 'emerald');
  assert.equal(loaded.stats.resolution, true);
  assert.equal(loaded.visibleButtons.perfOverlay, true);
  assert.deepEqual(loaded.buttonOrder, cfg.buttonOrder);

  storage.setItem(HUD_CONFIG_STORAGE_KEY, '{corrupt json');
  const recovered = loadHudConfig(storage);
  assert.deepEqual(recovered, createDefaultHudConfig());
});
