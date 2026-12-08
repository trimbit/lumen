import assert from 'node:assert/strict';
import test from 'node:test';
import {
  BUILTIN_PRESETS_VERSION,
  CUSTOM_BUTTONS_STORAGE_KEY,
  KEY_GROUPS,
  MAX_BUTTONS_PER_PROFILE,
  MAX_IMPORT_JSON_BYTES,
  MAX_PROFILES_COUNT,
  WIDGET_PALETTE_GROUPS,
  createBuiltinProfiles,
  createDefaultCustomButtonsState,
  createNewButton,
  exportAllProfilesJson,
  exportProfileJson,
  getHostClipboardCombo,
  getRecommendedProfileId,
  isMacHostPlatform,
  isWindowsHostPlatform,
  loadCustomButtonsState,
  parseImportedProfileJson,
  parseImportedProfilesJson,
  sanitizeButton,
  sanitizeMacroStep,
  sanitizeProfile,
  saveCustomButtonsState,
  vkToShortLabel,
} from '../../src_assets/common/assets/web/play/custom_buttons.js';
import { KEY_CODE_MAP } from '../../src_assets/common/assets/web/play/moonlight_input.js';
import {
  computeButtonRectPx,
  getViewportOrientation,
  rectsOverlapPx,
  resolveButtonGeometryForOrientation,
  resolveFabPositionForOrientation,
} from '../../src_assets/common/assets/web/play/custom_buttons_layout.js';

function withMockLocalStorage(fn) {
  const map = new Map();
  const prev = globalThis.localStorage;
  globalThis.localStorage = {
    getItem: (k) => (map.has(k) ? map.get(k) : null),
    setItem: (k, v) => map.set(k, String(v)),
    removeItem: (k) => map.delete(k),
  };
  try {
    return fn(map);
  } finally {
    if (prev === undefined) delete globalThis.localStorage;
    else globalThis.localStorage = prev;
  }
}

test('sanitizeMacroStep, sanitizeButton, and sanitizeProfile tolerate null and round integer fields', () => {
  const stepFromNull = sanitizeMacroStep(null);
  assert.equal(stepFromNull.kind, 'combo');
  assert.equal(stepFromNull.vk, 0x43);

  const stepFloat = sanitizeMacroStep({ kind: 'key', vk: 65.6, delayMs: 5 });
  assert.equal(stepFloat.vk, 66);
  assert.equal(stepFloat.delayMs, 10);

  const btnFromNull = sanitizeButton(null);
  assert.equal(btnFromNull.type, 'key');
  assert.equal(btnFromNull.vk, 0x1b);

  const btnFloat = sanitizeButton({
    type: 'scroll',
    vk: 65.7,
    mouseButton: 2.6,
    scrollStep: 4.4,
    macroSteps: [null, { kind: 'delay', delayMs: 100 }],
  });
  assert.equal(btnFloat.vk, 66);
  assert.equal(btnFloat.mouseButton, 3);
  assert.equal(btnFloat.scrollStep, 4);
  assert.equal(btnFloat.macroSteps.length, 1);

  const profFromNull = sanitizeProfile(null);
  assert.equal(profFromNull.name, 'Custom Layout');
  assert.deepEqual(profFromNull.buttons, []);
});

test('sanitizeProfile deduplicates button IDs and drops non-object entries', () => {
  const prof = sanitizeProfile({
    id: 'p1',
    name: 'Test',
    buttons: [
      null,
      'invalid',
      123,
      { id: 'dup', label: 'A', type: 'key', vk: 0x41 },
      { id: 'dup', label: 'B', type: 'key', vk: 0x42 },
    ],
  });
  assert.equal(prof.buttons.length, 2);
  assert.equal(prof.buttons[0].id, 'dup');
  assert.notEqual(prof.buttons[1].id, 'dup');
});

test('parseImportedProfilesJson enforces size, profile count, and button count caps', () => {
  const oversized = ' '.repeat(10) + `"${'a'.repeat(MAX_IMPORT_JSON_BYTES + 100)}"`;
  assert.throws(() => parseImportedProfilesJson(oversized), /exceeds maximum size/i);

  const manyProfiles = {
    schema: 'lumen.customButtons.bundle.v1',
    globalOpacity: 0.72,
    profiles: Array.from({ length: MAX_PROFILES_COUNT + 10 }, (_, i) => ({
      name: `P${i}`,
      buttons: [
        null,
        'junk',
        ...Array.from({ length: MAX_BUTTONS_PER_PROFILE + 15 }, (__, j) => ({
          label: `B${j}`,
          type: 'key',
          vk: 0x41,
        })),
      ],
    })),
  };

  const imported = parseImportedProfilesJson(JSON.stringify(manyProfiles));
  assert.equal(imported.isBundle, true);
  assert.equal(imported.globalOpacity, 0.72);
  assert.equal(imported.profiles.length, MAX_PROFILES_COUNT);
  assert.equal(imported.profiles[0].buttons.length, MAX_BUTTONS_PER_PROFILE);
  assert.equal(imported.profiles[0].builtin, false);
});

test('export and import single profile / bundle round-trip cleanly', () => {
  const def = createDefaultCustomButtonsState();
  const singleJson = exportProfileJson(def.profiles[0]);
  const parsedSingle = parseImportedProfileJson(singleJson);
  assert.equal(parsedSingle.name, def.profiles[0].name);
  assert.equal(parsedSingle.buttons.length, def.profiles[0].buttons.length);

  const bundleJson = exportAllProfilesJson({ ...def, globalOpacity: 0.65 });
  const parsedBundle = parseImportedProfilesJson(bundleJson);
  assert.equal(parsedBundle.isBundle, true);
  assert.equal(parsedBundle.globalOpacity, 0.65);
  assert.equal(parsedBundle.profiles.length, def.profiles.length);
});

test('loadCustomButtonsState survives null elements and saveCustomButtonsState clamps globalOpacity', () => {
  withMockLocalStorage((map) => {
    const state = createDefaultCustomButtonsState();
    state.globalOpacity = 99;
    saveCustomButtonsState(state);
    const saved = JSON.parse(map.get(CUSTOM_BUTTONS_STORAGE_KEY));
    assert.equal(saved.globalOpacity, 1.0);

    map.set(
      CUSTOM_BUTTONS_STORAGE_KEY,
      JSON.stringify({
        version: 1,
        activeProfileId: 'valid-p',
        profiles: [
          null,
          {
            id: 'valid-p',
            name: 'Kept',
            buttons: [null, { id: 'b1', type: 'key', vk: 0x41, label: 'A' }],
          },
        ],
      })
    );
    const loaded = loadCustomButtonsState();
    assert.equal(loaded.profiles.length, 1);
    assert.equal(loaded.profiles[0].name, 'Kept');
    assert.equal(loaded.profiles[0].buttons.length, 1);
    assert.equal(loaded.activeProfileId, 'valid-p');
  });
});

function computeClampedRect(btn, vw, vh) {
  const halfW = Math.ceil(btn.width / 2) + 6;
  const halfH = Math.ceil(btn.height / 2) + 6;
  const cx = Math.max(halfW, Math.min(vw - halfW, (btn.xPct / 100) * vw));
  const cy = Math.max(halfH, Math.min(vh - halfH, (btn.yPct / 100) * vh));
  return {
    left: cx - btn.width / 2,
    right: cx + btn.width / 2,
    top: cy - btn.height / 2,
    bottom: cy + btn.height / 2,
  };
}

function rectsOverlap(a, b) {
  return a.left < b.right && a.right > b.left && a.top < b.bottom && a.bottom > b.top;
}

test('built-in desktop and mobile presets are device-aware and have zero button overlap on target viewports', () => {
  const desktopDefault = createDefaultCustomButtonsState({ isTouch: false });
  assert.equal(desktopDefault.activeProfileId, 'desktop-shortcuts');
  assert.equal(desktopDefault.builtinPresetsVersion, BUILTIN_PRESETS_VERSION);

  const mobileDefault = createDefaultCustomButtonsState({ isTouch: true });
  assert.equal(mobileDefault.activeProfileId, 'mobile-onehand');

  const profiles = createBuiltinProfiles();
  const byId = new Map(profiles.map((p) => [p.id, p]));
  assert.ok(byId.has('desktop-shortcuts'));
  assert.ok(byId.has('desktop-minimal'));
  assert.ok(byId.has('mobile-onehand'));
  assert.ok(byId.has('mobile-office'));
  assert.ok(byId.has('mobile-terminal'));
  assert.ok(byId.has('desktop-windows-shortcuts'));
  assert.ok(byId.has('mobile-windows-office'));

  const viewportMatrix = [
    ['desktop-shortcuts', [[1024, 720], [1280, 720], [1440, 900], [1920, 1080]]],
    ['desktop-minimal', [[1024, 720], [1440, 900]]],
    ['desktop-windows-shortcuts', [[1024, 720], [1280, 720], [1440, 900], [1920, 1080]]],
    ['mobile-onehand', [[390, 844], [844, 390], [667, 375], [1024, 768]]],
    ['mobile-office', [[667, 375], [844, 390], [1024, 768]]],
    ['mobile-terminal', [[667, 375], [844, 390], [1024, 768]]],
    ['mobile-windows-office', [[667, 375], [844, 390], [1024, 768]]],
  ];

  for (const [profileId, viewports] of viewportMatrix) {
    const profile = byId.get(profileId);
    for (const [vw, vh] of viewports) {
      const rects = profile.buttons.map((b) => ({ id: b.id, rect: computeClampedRect(b, vw, vh) }));
      for (let i = 0; i < rects.length; i++) {
        for (let j = i + 1; j < rects.length; j++) {
          assert.equal(
            rectsOverlap(rects[i].rect, rects[j].rect),
            false,
            `${profileId} buttons ${rects[i].id} and ${rects[j].id} overlap at ${vw}x${vh}`
          );
        }
      }
      // Ensure buttons stay clear of default FAB at (95%, 32%)
      if (profile.device === 'desktop') {
        const fabRect = {
          left: 0.95 * vw - 18,
          right: 0.95 * vw + 18,
          top: 0.32 * vh - 18,
          bottom: 0.32 * vh + 18,
        };
        for (const item of rects) {
          assert.equal(
            rectsOverlap(item.rect, fabRect),
            false,
            `${profileId} button ${item.id} overlaps default FAB at ${vw}x${vh}`
          );
        }
      }
    }
  }
});

test('loadCustomButtonsState smoothly upgrades legacy v1 built-ins while preserving custom edits', () => {
  withMockLocalStorage((map) => {
    const legacyUnmodified = {
      version: 1,
      enabled: true,
      activeProfileId: 'macos-office',
      profiles: [
        {
          id: 'macos-office',
          name: 'macOS 效率办公',
          builtin: true,
          buttons: [
            'mo-cmd', 'mo-ctrl', 'mo-opt', 'mo-shift', 'mo-esc', 'mo-tab',
            'mo-kb', 'mo-undo', 'mo-spot', 'mo-copy', 'mo-paste',
            'mo-lmb', 'mo-rmb', 'mo-sw', 'mo-bs', 'mo-ret',
          ].map((id) => ({ id, label: 'K', type: 'key', vk: 0x41 })),
        },
        {
          id: 'minimal-office',
          name: '极简高频键',
          builtin: true,
          buttons: [
            { id: 'min-cmd', label: '⌘', type: 'key', vk: 0x5b },
            { id: 'custom-added', label: 'X', type: 'key', vk: 0x58 },
          ],
        },
        {
          id: 'my-custom',
          name: '我的方案',
          builtin: false,
          buttons: [{ id: 'c1', label: 'A', type: 'key', vk: 0x41 }],
        },
      ],
    };

    map.set(CUSTOM_BUTTONS_STORAGE_KEY, JSON.stringify(legacyUnmodified));
    const upgradedDesktop = loadCustomButtonsState({ isTouch: false });
    assert.equal(upgradedDesktop.builtinPresetsVersion, BUILTIN_PRESETS_VERSION);
    assert.equal(upgradedDesktop.activeProfileId, 'desktop-shortcuts');
    // 7 fresh built-ins (5 base + 2 Windows) + 1 modified legacy built-in preserved as custom + 1 user custom profile
    assert.equal(upgradedDesktop.profiles.length, 9);
    assert.equal(upgradedDesktop.profiles.filter((p) => p.builtin).length, 7);
    assert.ok(upgradedDesktop.profiles.some((p) => p.id === 'my-custom' && !p.builtin));
    assert.ok(upgradedDesktop.profiles.some((p) => p.name.includes('极简高频键') && !p.builtin));

    // On a touch device, an unmodified legacy active profile upgrades to mobile-onehand
    const upgradedMobile = loadCustomButtonsState({ isTouch: true });
    assert.equal(upgradedMobile.activeProfileId, 'mobile-onehand');
  });
});

test('host platform helpers switch recommended presets, default buttons, and clipboard combos', () => {
  const profiles = createBuiltinProfiles();
  assert.equal(isWindowsHostPlatform('windows'), true);
  assert.equal(isMacHostPlatform('macos'), true);
  assert.equal(isMacHostPlatform('windows'), false);

  assert.equal(
    getRecommendedProfileId(profiles, { isTouch: false, hostPlatform: 'windows' }),
    'desktop-windows-shortcuts'
  );
  assert.equal(
    getRecommendedProfileId(profiles, { isTouch: true, hostPlatform: 'windows' }),
    'mobile-windows-office'
  );
  assert.equal(
    getRecommendedProfileId(profiles, { isTouch: false, hostPlatform: 'macos' }),
    'desktop-shortcuts'
  );
  assert.equal(
    getRecommendedProfileId(profiles, { isTouch: true, hostPlatform: 'macos' }),
    'mobile-onehand'
  );

  // Windows/Linux hosts must use Ctrl (0xa2 / 0x02), never Win/Meta (0x5b / 0x08)
  assert.deepEqual(getHostClipboardCombo('paste', 'windows'), {
    modifierVks: [0xa2],
    keyVk: 0x56,
    modifiersMask: 0x02,
  });
  assert.deepEqual(getHostClipboardCombo('copy', 'windows'), {
    modifierVks: [0xa2],
    keyVk: 0x43,
    modifiersMask: 0x02,
  });
  assert.deepEqual(getHostClipboardCombo('cut', 'linux'), {
    modifierVks: [0xa2],
    keyVk: 0x58,
    modifiersMask: 0x02,
  });
  assert.deepEqual(getHostClipboardCombo('paste', 'macos'), {
    modifierVks: [0x5b],
    keyVk: 0x56,
    modifiersMask: 0x08,
  });

  const winBtn = createNewButton({}, { hostPlatform: 'windows' });
  assert.equal(winBtn.label, 'Ctrl+C');
  assert.deepEqual(winBtn.modifiers, [0xa2]);
  const macBtn = createNewButton({}, { hostPlatform: 'macos' });
  assert.equal(macBtn.label, '⌘C');
  assert.deepEqual(macBtn.modifiers, [0x5b]);
});

test('sanitizeButton and JSON export/import preserve optional dual-orientation layouts cleanly', () => {
  const legacyBtn = sanitizeButton({ id: 'legacy', label: 'A', type: 'key', vk: 0x41, xPct: 20, yPct: 30 });
  assert.equal(legacyBtn.layouts, undefined);

  const dualBtn = sanitizeButton({
    id: 'dual',
    label: 'B',
    type: 'key',
    vk: 0x42,
    xPct: 80,
    yPct: 75,
    width: 52,
    height: 40,
    layouts: {
      landscape: { xPct: 80, yPct: 75, width: 52, height: 40 },
      portrait: { xPct: 105, yPct: 1, width: 10, height: 200 },
    },
  });
  assert.deepEqual(dualBtn.layouts.landscape, { xPct: 80, yPct: 75, width: 52, height: 40 });
  assert.deepEqual(dualBtn.layouts.portrait, { xPct: 98, yPct: 6, width: 32, height: 120 });

  // Export & import single profile preserves layouts
  const exported = exportProfileJson({ name: 'Dual', buttons: [legacyBtn, dualBtn] });
  const imported = parseImportedProfileJson(exported);
  assert.equal(imported.buttons.length, 2);
  assert.equal(imported.buttons[0].layouts, undefined);
  assert.deepEqual(imported.buttons[1].layouts.portrait, { xPct: 98, yPct: 6, width: 32, height: 120 });
  assert.deepEqual(imported.buttons[1].layouts.landscape, { xPct: 80, yPct: 75, width: 52, height: 40 });

  // Malformed layouts are ignored cleanly
  const badLayoutsBtn = sanitizeButton({
    id: 'bad',
    label: 'C',
    type: 'key',
    vk: 0x43,
    layouts: { portrait: null, landscape: {} },
  });
  assert.equal(badLayoutsBtn.layouts, undefined);
});

test('all 4 built-in mobile presets define zero-overlap explicit portrait and landscape layouts', () => {
  const profiles = createBuiltinProfiles();
  const byId = new Map(profiles.map((p) => [p.id, p]));
  const mobileIds = ['mobile-onehand', 'mobile-office', 'mobile-terminal', 'mobile-windows-office'];
  const portraitViewports = [
    [360, 640],
    [375, 667],
    [390, 844],
    [430, 932],
    [768, 1024],
  ];
  const landscapeViewports = [
    [667, 375],
    [844, 390],
    [932, 430],
    [1024, 768],
  ];
  const defaultState = createDefaultCustomButtonsState({ isTouch: true });

  for (const profileId of mobileIds) {
    const profile = byId.get(profileId);
    assert.ok(profile, `missing built-in preset ${profileId}`);
    for (const btn of profile.buttons) {
      assert.ok(btn.layouts?.portrait, `${profileId}.${btn.id} missing explicit portrait layout`);
      assert.ok(btn.layouts?.landscape, `${profileId}.${btn.id} missing explicit landscape layout`);
    }

    for (const [vw, vh] of [...portraitViewports, ...landscapeViewports]) {
      const orient = getViewportOrientation(vw, vh);
      const rects = profile.buttons.map((b) => {
        const geom = resolveButtonGeometryForOrientation(b, orient);
        assert.equal(geom.hasExplicitLayout, true);
        return { id: b.id, rect: computeButtonRectPx(geom, vw, vh) };
      });
      for (let i = 0; i < rects.length; i++) {
        for (let j = i + 1; j < rects.length; j++) {
          assert.equal(
            rectsOverlapPx(rects[i].rect, rects[j].rect, 0),
            false,
            `${profileId} ${orient} buttons ${rects[i].id} and ${rects[j].id} overlap at ${vw}x${vh}`
          );
        }
      }
      // Portrait buttons should stay clear of default portrait FAB
      if (orient === 'portrait') {
        const fabPos = resolveFabPositionForOrientation(defaultState, 'portrait');
        const fabRect = computeButtonRectPx({ xPct: fabPos.xPct, yPct: fabPos.yPct, width: 36, height: 36 }, vw, vh);
        for (const item of rects) {
          assert.equal(
            rectsOverlapPx(item.rect, fabRect, 0),
            false,
            `${profileId} portrait button ${item.id} overlaps default portrait FAB at ${vw}x${vh}`
          );
        }
      }
    }
  }
});

test('loadCustomButtonsState migrates unmodified v3 mobile presets to v4 while preserving user edits and fabPosByOrientation', () => {
  withMockLocalStorage((map) => {
    const fresh = createBuiltinProfiles();
    const v3MobileOffice = {
      ...JSON.parse(JSON.stringify(fresh.find((p) => p.id === 'mobile-office'))),
      buttons: fresh
        .find((p) => p.id === 'mobile-office')
        .buttons.map(({ layouts, ...rest }) => rest),
    };
    const v3ModifiedTerminal = {
      ...JSON.parse(JSON.stringify(fresh.find((p) => p.id === 'mobile-terminal'))),
      buttons: fresh
        .find((p) => p.id === 'mobile-terminal')
        .buttons.map(({ layouts, ...rest }, idx) => (idx === 0 ? { ...rest, xPct: 42, yPct: 42 } : rest)),
    };

    map.set(
      CUSTOM_BUTTONS_STORAGE_KEY,
      JSON.stringify({
        version: 1,
        builtinPresetsVersion: 3,
        enabled: true,
        activeProfileId: 'mobile-office',
        fabPos: { xPct: 12, yPct: 44 },
        profiles: [v3MobileOffice, v3ModifiedTerminal],
      })
    );

    const migrated = loadCustomButtonsState({ isTouch: true });
    assert.equal(migrated.builtinPresetsVersion, BUILTIN_PRESETS_VERSION);

    // Unmodified mobile-office receives v4 dual-orientation layouts
    const office = migrated.profiles.find((p) => p.id === 'mobile-office');
    assert.ok(office.buttons.every((b) => b.layouts?.portrait && b.layouts?.landscape));

    // User-modified mobile-terminal keeps user's custom position untouched
    const terminal = migrated.profiles.find((p) => p.id === 'mobile-terminal');
    assert.equal(terminal.buttons[0].xPct, 42);
    assert.equal(terminal.buttons[0].yPct, 42);

    // Legacy fabPos is preserved and mirrored cleanly into fabPosByOrientation
    assert.deepEqual(migrated.fabPos, { xPct: 12, yPct: 44 });
    assert.deepEqual(migrated.fabPosByOrientation.landscape, { xPct: 12, yPct: 44 });
    assert.deepEqual(migrated.fabPosByOrientation.portrait, { xPct: 12, yPct: 44 });

    // Distinct fabPosByOrientation persists through save + load
    migrated.fabPosByOrientation.portrait = { xPct: 88, yPct: 22 };
    migrated.fabPosByOrientation.landscape = { xPct: 94, yPct: 35 };
    saveCustomButtonsState(migrated);
    const reloaded = loadCustomButtonsState({ isTouch: true });
    assert.deepEqual(reloaded.fabPosByOrientation.portrait, { xPct: 88, yPct: 22 });
    assert.deepEqual(reloaded.fabPosByOrientation.landscape, { xPct: 94, yPct: 35 });
  });
});

test('built-in Alt+Tab / Cmd+Tab presets default to switcher trigger and migrate smoothly from v4', () => {
  // sanitizeButton permits switcher only for combo buttons
  assert.equal(
    sanitizeButton({ type: 'combo', modifiers: [0xa4], vk: 0x09, trigger: 'switcher' }).trigger,
    'switcher'
  );
  assert.equal(sanitizeButton({ type: 'key', vk: 0x09, trigger: 'switcher' }).trigger, 'tap');

  const builtins = createBuiltinProfiles();
  for (const [profileId, btnId] of [
    ['desktop-shortcuts', 'ds-sw'],
    ['desktop-minimal', 'dm-sw'],
    ['mobile-office', 'mo-sw'],
    ['desktop-windows-shortcuts', 'win-alttab'],
    ['mobile-windows-office', 'mwin-alttab'],
  ]) {
    const profile = builtins.find((p) => p.id === profileId);
    const btn = profile?.buttons.find((b) => b.id === btnId);
    assert.equal(btn?.trigger, 'switcher', `${profileId}/${btnId} should default to switcher`);
  }

  withMockLocalStorage((map) => {
    const v4WinDesktop = JSON.parse(
      JSON.stringify(builtins.find((p) => p.id === 'desktop-windows-shortcuts'))
    );
    const altTab = v4WinDesktop.buttons.find((b) => b.id === 'win-alttab');
    altTab.trigger = 'tap';
    altTab.xPct = 88.5; // user repositioned it

    map.set(
      CUSTOM_BUTTONS_STORAGE_KEY,
      JSON.stringify({
        version: 1,
        builtinPresetsVersion: 4,
        enabled: true,
        activeProfileId: 'desktop-windows-shortcuts',
        profiles: [v4WinDesktop],
      })
    );

    const upgraded = loadCustomButtonsState({ isTouch: false, hostPlatform: 'windows' });
    assert.equal(upgraded.builtinPresetsVersion, BUILTIN_PRESETS_VERSION);
    const upgradedBtn = upgraded.profiles
      .find((p) => p.id === 'desktop-windows-shortcuts')
      ?.buttons.find((b) => b.id === 'win-alttab');
    assert.equal(upgradedBtn?.trigger, 'switcher');
    assert.equal(upgradedBtn?.xPct, 88.5);
  });
});

test('KEY_GROUPS covers full server/protocol keyboard without duplicates and palette includes zoom shortcuts', () => {
  const seen = new Set();
  const byVk = new Map();
  for (const group of KEY_GROUPS) {
    assert.ok(group.group && group.keys.length > 0);
    for (const entry of group.keys) {
      assert.ok(!seen.has(entry.vk), `Duplicate VK 0x${entry.vk.toString(16)} in KEY_GROUPS`);
      assert.ok(entry.label && entry.short, `Missing label/short for VK 0x${entry.vk.toString(16)}`);
      seen.add(entry.vk);
      byVk.set(entry.vk, entry);
    }
  }

  for (const [code, vk] of Object.entries(KEY_CODE_MAP)) {
    assert.ok(
      seen.has(vk),
      `KEY_CODE_MAP.${code} (0x${vk.toString(16)}) must be selectable in KEY_GROUPS`
    );
  }

  // Plus/Minus keys (main + numpad), Numpad Clear, F13-F24, and macOS media track keys
  assert.match(byVk.get(0xbb).label, /\+/);
  assert.match(byVk.get(0xbd).label, /-/);
  assert.equal(vkToShortLabel(0x6b), 'Num+');
  assert.equal(vkToShortLabel(0x6d), 'Num-');
  assert.equal(vkToShortLabel(0x0c), 'Clear');
  assert.equal(vkToShortLabel(0x83), 'F20');
  assert.equal(vkToShortLabel(0x87), 'F24');
  assert.equal(vkToShortLabel(0xb0), '⏭');
  assert.equal(vkToShortLabel(0xb1), '⏮');
  assert.equal(vkToShortLabel(0xe2), '§');

  const macItems = WIDGET_PALETTE_GROUPS.find((g) => g.id === 'macos')?.items || [];
  const winItems = WIDGET_PALETTE_GROUPS.find((g) => g.id === 'windows')?.items || [];
  assert.ok(macItems.some((item) => item.label === '⌘+' && item.vk === 0xbb));
  assert.ok(macItems.some((item) => item.label === '⌘-' && item.vk === 0xbd));
  assert.ok(macItems.some((item) => item.label === '⌘0' && item.vk === 0x30));
  assert.ok(winItems.some((item) => item.label === 'Ctrl+' && item.vk === 0xbb));
  assert.ok(winItems.some((item) => item.label === 'Ctrl-' && item.vk === 0xbd));
  assert.ok(winItems.some((item) => item.label === 'Ctrl+0' && item.vk === 0x30));
});
