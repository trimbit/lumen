#!/usr/bin/env python3
"""One-way shared code & locale sync tool (Mac lumen -> Win foundation-sunshine).

Single source of truth: Mac repo (lumen).
Target repo: Win repo (foundation-sunshine).

Usage:
  python3 scripts/sync_lumen_shared.py --diff-win [--win-repo PATH]
  python3 scripts/sync_lumen_shared.py --sync [--dry-run] [--win-repo PATH]
  python3 scripts/sync_lumen_shared.py --check [--win-repo PATH]
  python3 scripts/sync_lumen_shared.py --check-mac-only
"""

from __future__ import annotations

import argparse
import copy
import dataclasses
import difflib
import hashlib
import json
import os
import sys
from pathlib import Path
from typing import Any, Iterable, Sequence

SCHEMA_VERSION = 1
LOCK_FILENAME = ".lumen-shared.lock.json"
DEFAULT_WIN_REPO_ENV = "LUMEN_WIN_REPO"
DEFAULT_WIN_REPO_DIRNAME = "foundation-sunshine"

# Win thin-shell files that MUST NEVER be overwritten or deleted by sync.
WIN_PROTECTED_FILES: tuple[str, ...] = (
    "src_assets/common/play/src/main.js",
    "src_assets/common/play/src/PlayNavbar.vue",
    "src_assets/common/play/src/play_base.css",
    "src_assets/common/play/src/play_i18n.js",
    "src_assets/common/play/src/play_session_guard.js",
)

# Directories under which wholesale copy/rewrite is forbidden (only structured merge allowed).
WIN_PROTECTED_COPY_PREFIXES: tuple[str, ...] = (
    "src_assets/common/play/src/locale/",
)

WEB_TEST_IMPORT_REPLACEMENTS: tuple[tuple[str, str], ...] = (
    ("../../src_assets/common/assets/web/play/", "../../src_assets/common/play/src/"),
)


@dataclasses.dataclass(frozen=True)
class SyncEntry:
    group: str
    mode: str  # "exact" | "rewrite" | "locale_merge"
    mac_path: str
    win_path: str
    replacements: tuple[tuple[str, str], ...] = ()
    json_key: str | None = None


def build_default_manifest() -> tuple[SyncEntry, ...]:
    """Declarative manifest of all shared files and locale merge rules."""
    cpp_exact = (
        "src/audio_silence_gate.h",
        "src/web_files/web_files.h",
        "src/web_files/web_files.cpp",
        "src/webrtc/webrtc_protocol.h",
        "src/webrtc/webrtc_protocol.cpp",
        "src/webrtc/webrtc_rtp.h",
        "src/webrtc/webrtc_rtp.cpp",
        "tests/unit/test_web_files.cpp",
        "tests/unit/test_webrtc_protocol.cpp",
    )

    web_play_exact = (
        "CustomButtonsInspector.vue",
        "CustomButtonsOverlay.vue",
        "CustomButtonsPaletteDrawer.vue",
        "CustomButtonsProfilePanel.vue",
        "CustomButtonsToolbar.vue",
        "CustomButtonsTransferModal.vue",
        "FileTransferDrawer.vue",
        "HudCustomizerDrawer.vue",
        "PlayApp.vue",
        "PlayConnectForm.vue",
        "PlayDrawer.vue",
        "PlayHudBar.vue",
        "PlayQuickSettingsDrawer.vue",
        "PlayStatusOverlays.vue",
        "cursor_controller.js",
        "custom_buttons.js",
        "custom_buttons_layout.js",
        "custom_buttons_runtime.js",
        "custom_buttons_ui.css",
        "file_transfer.js",
        "hud_config.js",
        "input_handler.js",
        "moonlight_input.js",
        "play_clipboard.js",
        "play_settings.js",
        "play_ui.css",
        "reconnect_controller.js",
        "webgl_renderer.js",
        "webrtc_session.js",
    )

    web_tests = (
        "tests/web/test_cursor_controller.mjs",
        "tests/web/test_custom_buttons.mjs",
        "tests/web/test_custom_buttons_layout.mjs",
        "tests/web/test_custom_buttons_runtime.mjs",
        "tests/web/test_file_transfer.mjs",
        "tests/web/test_hud_config.mjs",
        "tests/web/test_moonlight_input.mjs",
        "tests/web/test_play_clipboard.mjs",
        "tests/web/test_play_settings.mjs",
        "tests/web/test_reconnect_controller.mjs",
        "tests/web/test_runtime_regressions.mjs",
    )

    locale_langs = ("en", "zh")

    entries: list[SyncEntry] = []

    for rel in cpp_exact:
        entries.append(
            SyncEntry(
                group="cpp",
                mode="exact",
                mac_path=rel,
                win_path=rel,
            )
        )

    for filename in web_play_exact:
        entries.append(
            SyncEntry(
                group="web_play",
                mode="exact",
                mac_path=f"src_assets/common/assets/web/play/{filename}",
                win_path=f"src_assets/common/play/src/{filename}",
            )
        )

    for rel in web_tests:
        entries.append(
            SyncEntry(
                group="web_tests",
                mode="rewrite",
                mac_path=rel,
                win_path=rel,
                replacements=WEB_TEST_IMPORT_REPLACEMENTS,
            )
        )

    for lang in locale_langs:
        entries.append(
            SyncEntry(
                group="web_locales",
                mode="locale_merge",
                mac_path=f"src_assets/common/assets/web/public/assets/locale/{lang}.json",
                win_path=f"src_assets/common/play/src/locale/{lang}.json",
                json_key="play",
            )
        )

    return tuple(entries)


DEFAULT_MANIFEST: tuple[SyncEntry, ...] = build_default_manifest()


class SyncError(RuntimeError):
    """Raised when configuration, source files, or invariants are invalid."""


def normalize_relpath(relpath: str) -> str:
    return Path(relpath).as_posix().lstrip("./")


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256_canonical_json(obj: Any) -> str:
    canonical = json.dumps(obj, sort_keys=True, ensure_ascii=False, separators=(",", ":"))
    return sha256_bytes(canonical.encode("utf-8"))


def format_json_document(obj: Any) -> str:
    return json.dumps(obj, indent=2, ensure_ascii=False) + "\n"


def validate_manifest(manifest: Sequence[SyncEntry]) -> None:
    protected_exact = {normalize_relpath(p) for p in WIN_PROTECTED_FILES}
    seen_win_paths: set[str] = set()

    for entry in manifest:
        win_norm = normalize_relpath(entry.win_path)
        if win_norm in seen_win_paths:
            raise SyncError(f"Duplicate win_path in manifest: {entry.win_path}")
        seen_win_paths.add(win_norm)

        if entry.mode not in ("exact", "rewrite", "locale_merge"):
            raise SyncError(f"Unsupported sync mode '{entry.mode}' for {entry.mac_path}")

        if win_norm in protected_exact:
            raise SyncError(
                f"Manifest entry targets protected Win thin-shell file: {entry.win_path}"
            )

        if entry.mode in ("exact", "rewrite"):
            for prefix in WIN_PROTECTED_COPY_PREFIXES:
                if win_norm.startswith(prefix):
                    raise SyncError(
                        f"Manifest entry '{entry.win_path}' uses mode '{entry.mode}' "
                        f"inside protected prefix '{prefix}'; use 'locale_merge' instead"
                    )

        if entry.mode == "locale_merge" and not entry.json_key:
            raise SyncError(f"locale_merge entry missing json_key: {entry.mac_path}")


def load_json_dict(path: Path, label: str) -> dict[str, Any]:
    if not path.is_file():
        raise SyncError(f"Missing {label}: {path}")
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except json.JSONDecodeError as exc:
        raise SyncError(f"Invalid JSON in {label} ({path}): {exc}") from exc
    if not isinstance(data, dict):
        raise SyncError(f"Expected JSON object at root of {label} ({path})")
    return data


def extract_json_subtree(data: dict[str, Any], key: str, label: str) -> dict[str, Any]:
    if key not in data:
        raise SyncError(f"Missing top-level key '{key}' in {label}")
    subtree = data[key]
    if not isinstance(subtree, dict):
        raise SyncError(f"Top-level key '{key}' in {label} must be a JSON object")
    return subtree


def merge_locale_dict(
    win_existing: dict[str, Any] | None,
    mac_subtree: dict[str, Any],
    json_key: str,
) -> dict[str, Any]:
    """Merge Mac's `play` subtree into Win's locale object while preserving all non-play keys."""
    subtree_copy = copy.deepcopy(mac_subtree)
    if not win_existing:
        return {json_key: subtree_copy}

    merged: dict[str, Any] = {}
    if json_key in win_existing:
        for k, v in win_existing.items():
            if k == json_key:
                merged[k] = subtree_copy
            else:
                merged[k] = copy.deepcopy(v)
    else:
        merged[json_key] = subtree_copy
        for k, v in win_existing.items():
            merged[k] = copy.deepcopy(v)
    return merged


def apply_replacements(text: str, replacements: Iterable[tuple[str, str]]) -> str:
    result = text
    for old, new in replacements:
        result = result.replace(old, new)
    return result


def compute_expected_target_bytes(
    entry: SyncEntry,
    mac_repo: Path,
    win_repo: Path,
) -> tuple[bytes, dict[str, Any]]:
    """Compute the expected Win target bytes and lockfile entry from Mac source."""
    mac_file = mac_repo / entry.mac_path
    win_file = win_repo / entry.win_path

    if not mac_file.is_file():
        raise SyncError(f"Missing Mac source file: {entry.mac_path} ({mac_file})")

    if entry.mode == "exact":
        raw = mac_file.read_bytes()
        digest = sha256_bytes(raw)
        lock_entry = {
            "group": entry.group,
            "mode": entry.mode,
            "mac_path": entry.mac_path,
            "win_path": entry.win_path,
            "sha256": digest,
        }
        return raw, lock_entry

    if entry.mode == "rewrite":
        mac_raw = mac_file.read_bytes()
        mac_text = mac_raw.decode("utf-8")
        win_text = apply_replacements(mac_text, entry.replacements)
        win_raw = win_text.encode("utf-8")
        lock_entry = {
            "group": entry.group,
            "mode": entry.mode,
            "mac_path": entry.mac_path,
            "win_path": entry.win_path,
            "mac_sha256": sha256_bytes(mac_raw),
            "win_sha256": sha256_bytes(win_raw),
            "replacements": [[old, new] for old, new in entry.replacements],
        }
        return win_raw, lock_entry

    if entry.mode == "locale_merge":
        assert entry.json_key is not None
        mac_data = load_json_dict(mac_file, f"Mac locale {entry.mac_path}")
        mac_subtree = extract_json_subtree(mac_data, entry.json_key, f"Mac locale {entry.mac_path}")

        win_existing: dict[str, Any] | None = None
        if win_file.is_file():
            win_existing = load_json_dict(win_file, f"Win locale {entry.win_path}")

        merged = merge_locale_dict(win_existing, mac_subtree, entry.json_key)
        win_raw = format_json_document(merged).encode("utf-8")
        lock_entry = {
            "group": entry.group,
            "mode": entry.mode,
            "mac_path": entry.mac_path,
            "win_path": entry.win_path,
            "json_key": entry.json_key,
            "play_sha256": sha256_canonical_json(mac_subtree),
            "key_count": len(mac_subtree),
        }
        return win_raw, lock_entry

    raise SyncError(f"Unsupported mode: {entry.mode}")


def build_lock_document(lock_entries: list[dict[str, Any]]) -> dict[str, Any]:
    return {
        "schema_version": SCHEMA_VERSION,
        "sync_tool": "scripts/sync_lumen_shared.py",
        "entries": lock_entries,
        "win_protected_paths": list(WIN_PROTECTED_FILES),
    }


def write_if_changed(path: Path, data: bytes, dry_run: bool) -> str:
    """Write bytes to path only when missing or different. Returns status string."""
    if path.is_file():
        existing = path.read_bytes()
        if existing == data:
            return "UNCHANGED"
        action = "UPDATE"
    else:
        action = "CREATE"

    if not dry_run:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
    return action


def run_sync(
    mac_repo: Path,
    win_repo: Path,
    manifest: Sequence[SyncEntry] = DEFAULT_MANIFEST,
    dry_run: bool = False,
) -> int:
    validate_manifest(manifest)
    _ensure_repos_exist(mac_repo, win_repo)

    lock_entries: list[dict[str, Any]] = []
    counts = {"CREATE": 0, "UPDATE": 0, "UNCHANGED": 0}
    prefix = "DRY-RUN " if dry_run else ""

    for entry in manifest:
        expected_bytes, lock_entry = compute_expected_target_bytes(entry, mac_repo, win_repo)
        lock_entries.append(lock_entry)
        win_file = win_repo / entry.win_path
        status = write_if_changed(win_file, expected_bytes, dry_run=dry_run)
        counts[status] += 1
        print(f"[{prefix}{status}] ({entry.mode}) {entry.mac_path} -> {entry.win_path}")

    lock_doc = build_lock_document(lock_entries)
    lock_bytes = format_json_document(lock_doc).encode("utf-8")

    mac_lock = mac_repo / LOCK_FILENAME
    win_lock = win_repo / LOCK_FILENAME
    mac_lock_status = write_if_changed(mac_lock, lock_bytes, dry_run=dry_run)
    win_lock_status = write_if_changed(win_lock, lock_bytes, dry_run=dry_run)
    print(f"[{prefix}{mac_lock_status}] (lock) {LOCK_FILENAME} (mac)")
    print(f"[{prefix}{win_lock_status}] (lock) {LOCK_FILENAME} (win)")

    print(
        f"\n{prefix}Sync summary: {counts['CREATE']} created, "
        f"{counts['UPDATE']} updated, {counts['UNCHANGED']} unchanged "
        f"({len(manifest)} manifest entries)."
    )
    return 0


def _describe_dict_diff(mac_dict: dict[str, Any], win_dict: dict[str, Any]) -> str:
    mac_keys = set(mac_dict.keys())
    win_keys = set(win_dict.keys())
    only_mac = sorted(mac_keys - win_keys)
    only_win = sorted(win_keys - mac_keys)
    changed = sorted(k for k in (mac_keys & win_keys) if mac_dict[k] != win_dict[k])

    parts: list[str] = []
    if only_mac:
        sample = ", ".join(only_mac[:5]) + ("..." if len(only_mac) > 5 else "")
        parts.append(f"missing in win ({len(only_mac)}): {sample}")
    if only_win:
        sample = ", ".join(only_win[:5]) + ("..." if len(only_win) > 5 else "")
        parts.append(f"extra in win ({len(only_win)}): {sample}")
    if changed:
        sample = ", ".join(changed[:5]) + ("..." if len(changed) > 5 else "")
        parts.append(f"value diff ({len(changed)}): {sample}")
    return "; ".join(parts) if parts else "content differs"


def _load_and_validate_mac_lock(
    mac_repo: Path,
    manifest: Sequence[SyncEntry],
    issues: list[str],
) -> tuple[dict[tuple[str, str], dict[str, Any]], bytes | None]:
    mac_lock_path = mac_repo / LOCK_FILENAME
    lock_by_key: dict[tuple[str, str], dict[str, Any]] = {}
    mac_lock_raw: bytes | None = None

    if not mac_lock_path.is_file():
        issues.append(f"[LOCK MISSING] Mac lockfile missing: {LOCK_FILENAME}")
        return lock_by_key, mac_lock_raw

    mac_lock_raw = mac_lock_path.read_bytes()
    try:
        lock_doc = json.loads(mac_lock_raw.decode("utf-8"))
    except (UnicodeDecodeError, json.JSONDecodeError) as exc:
        issues.append(f"[LOCK INVALID] Mac lockfile is not valid JSON: {exc}")
        return lock_by_key, mac_lock_raw

    if isinstance(lock_doc, dict):
        if lock_doc.get("schema_version") != SCHEMA_VERSION:
            issues.append(
                f"[LOCK SCHEMA] Expected schema_version={SCHEMA_VERSION}, "
                f"got {lock_doc.get('schema_version')!r}"
            )
        raw_entries = lock_doc.get("entries")
        if not isinstance(raw_entries, list):
            issues.append("[LOCK INVALID] 'entries' must be a list")
        else:
            for item in raw_entries:
                if isinstance(item, dict) and "mac_path" in item and "win_path" in item:
                    lock_by_key[(str(item["mac_path"]), str(item["win_path"]))] = item
            manifest_keys = {(e.mac_path, e.win_path) for e in manifest}
            extra_lock_keys = sorted(set(lock_by_key.keys()) - manifest_keys)
            for m_path, w_path in extra_lock_keys:
                issues.append(
                    f"[LOCK STALE] Entry in lockfile is not in manifest: {m_path} -> {w_path}"
                )
    else:
        issues.append("[LOCK INVALID] Root of lockfile must be a JSON object")

    return lock_by_key, mac_lock_raw


def run_check_mac_only(
    mac_repo: Path,
    manifest: Sequence[SyncEntry] = DEFAULT_MANIFEST,
) -> int:
    validate_manifest(manifest)
    if not mac_repo.is_dir():
        raise SyncError(f"Mac repository directory does not exist: {mac_repo}")

    issues: list[str] = []
    lock_by_key, _ = _load_and_validate_mac_lock(mac_repo, manifest, issues)

    for entry in manifest:
        mac_file = mac_repo / entry.mac_path
        lock_item = lock_by_key.get((entry.mac_path, entry.win_path))

        if lock_item is None:
            issues.append(f"[LOCK MISSING ENTRY] {entry.mac_path} -> {entry.win_path}")
        elif lock_item.get("mode") != entry.mode:
            issues.append(
                f"[LOCK MODE MISMATCH] {entry.mac_path}: manifest={entry.mode}, "
                f"lock={lock_item.get('mode')!r}"
            )

        if not mac_file.is_file():
            issues.append(f"[MAC MISSING] {entry.mac_path}")
            continue

        if entry.mode == "exact":
            mac_sha = sha256_bytes(mac_file.read_bytes())
            if lock_item is not None:
                lock_sha = lock_item.get("sha256")
                if mac_sha != lock_sha:
                    issues.append(
                        f"[MAC LOCK DRIFT] {entry.mac_path} changed since last sync "
                        f"(mac={mac_sha[:12]}, lock={str(lock_sha)[:12]})"
                    )

        elif entry.mode == "rewrite":
            mac_raw = mac_file.read_bytes()
            mac_sha = sha256_bytes(mac_raw)
            if lock_item is not None:
                if mac_sha != lock_item.get("mac_sha256"):
                    issues.append(
                        f"[MAC LOCK DRIFT] {entry.mac_path} changed since last sync "
                        f"(mac={mac_sha[:12]}, lock={str(lock_item.get('mac_sha256'))[:12]})"
                    )

        elif entry.mode == "locale_merge":
            assert entry.json_key is not None
            try:
                mac_data = load_json_dict(mac_file, f"Mac locale {entry.mac_path}")
                mac_sub = extract_json_subtree(mac_data, entry.json_key, f"Mac locale {entry.mac_path}")
            except SyncError as exc:
                issues.append(f"[MAC LOCALE INVALID] {exc}")
                continue

            mac_play_sha = sha256_canonical_json(mac_sub)
            if lock_item is not None:
                lock_play_sha = lock_item.get("play_sha256")
                if mac_play_sha != lock_play_sha:
                    issues.append(
                        f"[MAC LOCALE LOCK DRIFT] {entry.mac_path} ({entry.json_key}.*) changed "
                        f"(mac={mac_play_sha[:12]}, lock={str(lock_play_sha)[:12]})"
                    )

    if issues:
        print(f"CHECK FAILED: {len(issues)} issue(s) found:")
        for issue in issues:
            print(f"  - {issue}")
        return 1

    print(
        f"CHECK OK: {len(manifest)} shared Mac entries match {LOCK_FILENAME} "
        "(mac-only mode)."
    )
    return 0


def run_check(
    mac_repo: Path,
    win_repo: Path,
    manifest: Sequence[SyncEntry] = DEFAULT_MANIFEST,
) -> int:
    validate_manifest(manifest)
    _ensure_repos_exist(mac_repo, win_repo)

    issues: list[str] = []
    win_lock_path = win_repo / LOCK_FILENAME
    lock_by_key, mac_lock_raw = _load_and_validate_mac_lock(mac_repo, manifest, issues)

    if not win_lock_path.is_file():
        issues.append(f"[LOCK MISSING] Win lockfile missing: {LOCK_FILENAME}")
    elif mac_lock_raw is not None and win_lock_path.read_bytes() != mac_lock_raw:
        issues.append(f"[LOCK DRIFT] Win {LOCK_FILENAME} differs from Mac {LOCK_FILENAME}")

    for entry in manifest:
        mac_file = mac_repo / entry.mac_path
        win_file = win_repo / entry.win_path
        lock_item = lock_by_key.get((entry.mac_path, entry.win_path))

        if lock_item is None:
            issues.append(f"[LOCK MISSING ENTRY] {entry.mac_path} -> {entry.win_path}")
        elif lock_item.get("mode") != entry.mode:
            issues.append(
                f"[LOCK MODE MISMATCH] {entry.mac_path}: manifest={entry.mode}, "
                f"lock={lock_item.get('mode')!r}"
            )

        if not mac_file.is_file():
            issues.append(f"[MAC MISSING] {entry.mac_path}")
            continue

        if not win_file.is_file():
            issues.append(f"[WIN MISSING] {entry.win_path} (expected from {entry.mac_path})")
            continue

        if entry.mode == "exact":
            mac_sha = sha256_bytes(mac_file.read_bytes())
            win_sha = sha256_bytes(win_file.read_bytes())
            if mac_sha != win_sha:
                issues.append(
                    f"[DRIFT] {entry.mac_path} != {entry.win_path} "
                    f"(mac={mac_sha[:12]}, win={win_sha[:12]})"
                )
            if lock_item is not None:
                lock_sha = lock_item.get("sha256")
                if mac_sha != lock_sha:
                    issues.append(
                        f"[MAC LOCK DRIFT] {entry.mac_path} changed since last sync "
                        f"(mac={mac_sha[:12]}, lock={str(lock_sha)[:12]})"
                    )
                if win_sha != lock_sha:
                    issues.append(
                        f"[WIN LOCK DRIFT] {entry.win_path} differs from lock "
                        f"(win={win_sha[:12]}, lock={str(lock_sha)[:12]})"
                    )

        elif entry.mode == "rewrite":
            mac_raw = mac_file.read_bytes()
            mac_sha = sha256_bytes(mac_raw)
            expected_win_raw = apply_replacements(
                mac_raw.decode("utf-8"), entry.replacements
            ).encode("utf-8")
            expected_win_sha = sha256_bytes(expected_win_raw)
            actual_win_sha = sha256_bytes(win_file.read_bytes())

            if actual_win_sha != expected_win_sha:
                issues.append(
                    f"[DRIFT] {entry.win_path} differs from transformed {entry.mac_path} "
                    f"(expected={expected_win_sha[:12]}, win={actual_win_sha[:12]})"
                )
            if lock_item is not None:
                if mac_sha != lock_item.get("mac_sha256"):
                    issues.append(
                        f"[MAC LOCK DRIFT] {entry.mac_path} changed since last sync "
                        f"(mac={mac_sha[:12]}, lock={str(lock_item.get('mac_sha256'))[:12]})"
                    )
                if actual_win_sha != lock_item.get("win_sha256"):
                    issues.append(
                        f"[WIN LOCK DRIFT] {entry.win_path} differs from lock "
                        f"(win={actual_win_sha[:12]}, lock={str(lock_item.get('win_sha256'))[:12]})"
                    )

        elif entry.mode == "locale_merge":
            assert entry.json_key is not None
            try:
                mac_data = load_json_dict(mac_file, f"Mac locale {entry.mac_path}")
                mac_sub = extract_json_subtree(mac_data, entry.json_key, f"Mac locale {entry.mac_path}")
            except SyncError as exc:
                issues.append(f"[MAC LOCALE INVALID] {exc}")
                continue

            try:
                win_data = load_json_dict(win_file, f"Win locale {entry.win_path}")
                win_sub = extract_json_subtree(win_data, entry.json_key, f"Win locale {entry.win_path}")
            except SyncError as exc:
                issues.append(f"[WIN LOCALE INVALID] {exc}")
                continue

            mac_play_sha = sha256_canonical_json(mac_sub)
            win_play_sha = sha256_canonical_json(win_sub)

            if mac_sub != win_sub:
                detail = _describe_dict_diff(mac_sub, win_sub)
                issues.append(
                    f"[LOCALE DRIFT] {entry.win_path} ({entry.json_key}.*): {detail}"
                )
            if lock_item is not None:
                lock_play_sha = lock_item.get("play_sha256")
                if mac_play_sha != lock_play_sha:
                    issues.append(
                        f"[MAC LOCALE LOCK DRIFT] {entry.mac_path} ({entry.json_key}.*) changed "
                        f"(mac={mac_play_sha[:12]}, lock={str(lock_play_sha)[:12]})"
                    )
                if win_play_sha != lock_play_sha:
                    issues.append(
                        f"[WIN LOCALE LOCK DRIFT] {entry.win_path} ({entry.json_key}.*) differs from lock "
                        f"(win={win_play_sha[:12]}, lock={str(lock_play_sha)[:12]})"
                    )

    if issues:
        print(f"CHECK FAILED: {len(issues)} issue(s) found:")
        for issue in issues:
            print(f"  - {issue}")
        return 1

    print(
        f"CHECK OK: {len(manifest)} shared entries and {LOCK_FILENAME} "
        "are in sync across Mac and Win."
    )
    return 0


def run_diff_win(
    mac_repo: Path,
    win_repo: Path,
    manifest: Sequence[SyncEntry] = DEFAULT_MANIFEST,
) -> int:
    validate_manifest(manifest)
    _ensure_repos_exist(mac_repo, win_repo)

    diff_count = 0
    identical_count = 0

    for entry in manifest:
        expected_bytes, _ = compute_expected_target_bytes(entry, mac_repo, win_repo)
        win_file = win_repo / entry.win_path

        if win_file.is_file():
            actual_bytes = win_file.read_bytes()
            from_label = f"win/{entry.win_path}"
        else:
            actual_bytes = b""
            from_label = "/dev/null"

        if actual_bytes == expected_bytes:
            identical_count += 1
            continue

        diff_count += 1
        actual_lines = actual_bytes.decode("utf-8", errors="replace").splitlines(keepends=True)
        expected_lines = expected_bytes.decode("utf-8", errors="replace").splitlines(keepends=True)
        diff_iter = difflib.unified_diff(
            actual_lines,
            expected_lines,
            fromfile=from_label,
            tofile=f"expected-from-mac/{entry.win_path}",
        )
        sys.stdout.writelines(diff_iter)
        if expected_lines and not expected_lines[-1].endswith("\n"):
            sys.stdout.write("\n\\ No newline at end of file\n")

    if diff_count == 0:
        print(f"No differences across {identical_count} shared manifest entries.")
    else:
        print(
            f"\n# Diff summary: {diff_count} file(s) differ, {identical_count} identical.",
            file=sys.stderr,
        )
    return 0


def _ensure_repos_exist(mac_repo: Path, win_repo: Path) -> None:
    if not mac_repo.is_dir():
        raise SyncError(f"Mac repository directory does not exist: {mac_repo}")
    if not win_repo.is_dir():
        raise SyncError(
            f"Win repository directory does not exist: {win_repo} "
            f"(override with --win-repo or {DEFAULT_WIN_REPO_ENV})"
        )


def resolve_repo_paths(
    mac_repo_arg: str | None,
    win_repo_arg: str | None,
) -> tuple[Path, Path]:
    if mac_repo_arg:
        mac_repo = Path(mac_repo_arg).expanduser().resolve()
    else:
        mac_repo = Path(__file__).resolve().parent.parent

    if win_repo_arg:
        win_repo = Path(win_repo_arg).expanduser().resolve()
    elif os.environ.get(DEFAULT_WIN_REPO_ENV):
        win_repo = Path(os.environ[DEFAULT_WIN_REPO_ENV]).expanduser().resolve()
    else:
        win_repo = (mac_repo.parent / DEFAULT_WIN_REPO_DIRNAME).resolve()

    return mac_repo, win_repo


def build_arg_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description=(
            "One-way sync, verification, and diff tool for shared Lumen code "
            "(Mac source -> Win target)."
        )
    )
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument(
        "--sync",
        action="store_true",
        help="Sync shared files and play.* locales from Mac to Win and update lockfile.",
    )
    action.add_argument(
        "--check",
        action="store_true",
        help="Read-only check of Mac source, Win target, and lockfile consistency.",
    )
    action.add_argument(
        "--check-mac-only",
        action="store_true",
        help="Read-only check of Mac source files against Mac lockfile (no Win repo required).",
    )
    action.add_argument(
        "--diff-win",
        action="store_true",
        help="Read-only unified diff between current Win files and expected Mac sync output.",
    )
    parser.add_argument(
        "--win-repo",
        default=None,
        help=(
            f"Path to Win repository (default: ${DEFAULT_WIN_REPO_ENV} or "
            f"../{DEFAULT_WIN_REPO_DIRNAME} relative to Mac repo)."
        ),
    )
    parser.add_argument(
        "--mac-repo",
        default=None,
        help="Path to Mac repository (default: parent of scripts/).",
    )
    parser.add_argument(
        "--dry-run",
        action="store_true",
        help="Preview changes with --sync without writing any files.",
    )
    return parser


def main(argv: Sequence[str] | None = None) -> int:
    parser = build_arg_parser()
    args = parser.parse_args(argv)

    if args.dry_run and not args.sync:
        parser.error("--dry-run can only be used together with --sync")

    mac_repo, win_repo = resolve_repo_paths(args.mac_repo, args.win_repo)

    try:
        if args.sync:
            return run_sync(mac_repo, win_repo, dry_run=args.dry_run)
        if args.check:
            return run_check(mac_repo, win_repo)
        if args.check_mac_only:
            return run_check_mac_only(mac_repo)
        if args.diff_win:
            return run_diff_win(mac_repo, win_repo)
    except SyncError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 2

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
