import assert from 'node:assert/strict';
import test from 'node:test';
import {
  CUSTOM_BUTTONS_STORAGE_KEY,
  MAX_BUTTONS_PER_PROFILE,
  MAX_IMPORT_JSON_BYTES,
  MAX_PROFILES_COUNT,
  createDefaultCustomButtonsState,
  exportAllProfilesJson,
  exportProfileJson,
  loadCustomButtonsState,
  parseImportedProfileJson,
  parseImportedProfilesJson,
  sanitizeButton,
  sanitizeMacroStep,
  sanitizeProfile,
  saveCustomButtonsState,
} from '../../src_assets/common/assets/web/play/custom_buttons.js';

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
