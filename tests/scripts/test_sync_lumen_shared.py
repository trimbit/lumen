#!/usr/bin/env python3
"""Unit tests for scripts/sync_lumen_shared.py using isolated temporary repos."""

from __future__ import annotations

import contextlib
import io
import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
SCRIPTS_DIR = REPO_ROOT / "scripts"
if str(SCRIPTS_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPTS_DIR))

import sync_lumen_shared as sync_mod  # noqa: E402


def _write_text(path: Path, content: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(content, encoding="utf-8", newline="\n")


def _write_json(path: Path, obj: dict) -> None:
    _write_text(path, json.dumps(obj, indent=2, ensure_ascii=False) + "\n")


class SyncLumenSharedTests(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory(prefix="lumen-sync-test-")
        root = Path(self._tmp.name)
        self.mac_repo = root / "lumen"
        self.win_repo = root / "foundation-sunshine"
        self.mac_repo.mkdir()
        self.win_repo.mkdir()
        self._populate_fake_repos()

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def _populate_fake_repos(self) -> None:
        # Populate every Mac file referenced in DEFAULT_MANIFEST.
        for entry in sync_mod.DEFAULT_MANIFEST:
            mac_file = self.mac_repo / entry.mac_path
            if entry.mode == "exact":
                _write_text(mac_file, f"// shared from mac: {entry.mac_path}\nvalue = 1;\n")
            elif entry.mode == "rewrite":
                _write_text(
                    mac_file,
                    "import { foo } from '../../src_assets/common/assets/web/play/custom_buttons.js';\n"
                    f"// test: {entry.mac_path}\n",
                )
            elif entry.mode == "locale_merge":
                lang = Path(entry.mac_path).stem
                _write_json(
                    mac_file,
                    {
                        "config": {"mac_only_option": f"mac-config-{lang}"},
                        "navbar": {"home": f"Mac Home {lang}"},
                        "play": {
                            "connect": "Connect" if lang == "en" else "连接",
                            "use_vdd": "Virtual Display" if lang == "en" else "虚拟显示器",
                        },
                    },
                )

        # Populate Win thin-shell protected files and a Win-only test file.
        for protected in sync_mod.WIN_PROTECTED_FILES:
            _write_text(self.win_repo / protected, f"// WIN SHELL DO NOT TOUCH: {protected}\n")
        _write_text(
            self.win_repo / "tests/web/test_play_shell.mjs",
            "// win-only shell test\n",
        )

        # Populate existing Win locale files with non-play keys (navbar, login) + stale play keys.
        for lang in ("en", "zh"):
            _write_json(
                self.win_repo / f"src_assets/common/play/src/locale/{lang}.json",
                {
                    "play": {
                        "connect": "Old Win Connect",
                        "obsolete_key": "should be replaced",
                    },
                    "navbar": {
                        "home": "Win Home" if lang == "en" else "Win 首页",
                        "play": "Web Play",
                    },
                    "win_login": {
                        "title": "Sign In" if lang == "en" else "登录",
                    },
                },
            )

        # Populate one drifted Win shared file to verify overwrite & diff.
        _write_text(
            self.win_repo / "src/audio_silence_gate.h",
            "// old win version\nvalue = 0;\n",
        )

    def _run_cli(self, *args: str, env_override: dict[str, str] | None = None) -> tuple[int, str, str]:
        stdout = io.StringIO()
        stderr = io.StringIO()
        old_env = os.environ.copy()
        try:
            if env_override:
                os.environ.update(env_override)
            with contextlib.redirect_stdout(stdout), contextlib.redirect_stderr(stderr):
                code = sync_mod.main(list(args))
        finally:
            os.environ.clear()
            os.environ.update(old_env)
        return code, stdout.getvalue(), stderr.getvalue()

    def test_dry_run_makes_no_changes(self) -> None:
        win_audio_before = (self.win_repo / "src/audio_silence_gate.h").read_text("utf-8")
        win_en_before = (self.win_repo / "src_assets/common/play/src/locale/en.json").read_text("utf-8")

        code, out, err = self._run_cli(
            "--sync",
            "--dry-run",
            "--mac-repo",
            str(self.mac_repo),
            "--win-repo",
            str(self.win_repo),
        )
        self.assertEqual(code, 0, msg=err)
        self.assertIn("DRY-RUN", out)
        self.assertEqual(
            (self.win_repo / "src/audio_silence_gate.h").read_text("utf-8"),
            win_audio_before,
        )
        self.assertEqual(
            (self.win_repo / "src_assets/common/play/src/locale/en.json").read_text("utf-8"),
            win_en_before,
        )
        self.assertFalse((self.mac_repo / sync_mod.LOCK_FILENAME).exists())
        self.assertFalse((self.win_repo / sync_mod.LOCK_FILENAME).exists())
        self.assertFalse((self.win_repo / "src_assets/common/play/src/PlayApp.vue").exists())

    def test_sync_copies_rewrites_merges_and_preserves_win_shell(self) -> None:
        code, out, err = self._run_cli(
            "--sync",
            "--mac-repo",
            str(self.mac_repo),
            "--win-repo",
            str(self.win_repo),
        )
        self.assertEqual(code, 0, msg=err)
        self.assertIn("Sync summary:", out)

        # 1. Exact C++ and /play files match byte-for-byte.
        self.assertEqual(
            (self.win_repo / "src/audio_silence_gate.h").read_bytes(),
            (self.mac_repo / "src/audio_silence_gate.h").read_bytes(),
        )
        self.assertEqual(
            (self.win_repo / "src_assets/common/play/src/PlayApp.vue").read_bytes(),
            (self.mac_repo / "src_assets/common/assets/web/play/PlayApp.vue").read_bytes(),
        )

        # 2. Frontend tests have import path deterministically rewritten for Win.
        win_test = (self.win_repo / "tests/web/test_cursor_controller.mjs").read_text("utf-8")
        self.assertIn("../../src_assets/common/play/src/custom_buttons.js", win_test)
        self.assertNotIn("../../src_assets/common/assets/web/play/", win_test)

        # 3. Locale merge replaces `play`, excludes Mac non-play keys, preserves Win non-play keys.
        win_en = json.loads(
            (self.win_repo / "src_assets/common/play/src/locale/en.json").read_text("utf-8")
        )
        self.assertEqual(win_en["play"], {"connect": "Connect", "use_vdd": "Virtual Display"})
        self.assertEqual(win_en["navbar"], {"home": "Win Home", "play": "Web Play"})
        self.assertEqual(win_en["win_login"], {"title": "Sign In"})
        self.assertNotIn("config", win_en)

        win_zh = json.loads(
            (self.win_repo / "src_assets/common/play/src/locale/zh.json").read_text("utf-8")
        )
        self.assertEqual(win_zh["play"], {"connect": "连接", "use_vdd": "虚拟显示器"})
        self.assertEqual(win_zh["navbar"]["home"], "Win 首页")

        # 4. Protected Win thin-shell files and Win-only tests remain completely untouched.
        for protected in sync_mod.WIN_PROTECTED_FILES:
            self.assertEqual(
                (self.win_repo / protected).read_text("utf-8"),
                f"// WIN SHELL DO NOT TOUCH: {protected}\n",
            )
        self.assertTrue((self.win_repo / "tests/web/test_play_shell.mjs").is_file())

        # 5. Lockfiles written identically to both repos and idempotent on second sync.
        mac_lock = (self.mac_repo / sync_mod.LOCK_FILENAME).read_bytes()
        win_lock = (self.win_repo / sync_mod.LOCK_FILENAME).read_bytes()
        self.assertEqual(mac_lock, win_lock)
        lock_doc = json.loads(mac_lock.decode("utf-8"))
        self.assertEqual(lock_doc["schema_version"], sync_mod.SCHEMA_VERSION)
        self.assertEqual(len(lock_doc["entries"]), len(sync_mod.DEFAULT_MANIFEST))

        code2, out2, _ = self._run_cli(
            "--sync",
            "--mac-repo",
            str(self.mac_repo),
            "--win-repo",
            str(self.win_repo),
        )
        self.assertEqual(code2, 0)
        self.assertIn("0 created, 0 updated", out2)

    def test_check_passes_when_synced_and_detects_all_drifts(self) -> None:
        # Before sync, --check must fail.
        code_pre, out_pre, _ = self._run_cli(
            "--check",
            "--mac-repo",
            str(self.mac_repo),
            "--win-repo",
            str(self.win_repo),
        )
        self.assertNotEqual(code_pre, 0)
        self.assertIn("CHECK FAILED", out_pre)

        # Sync, then --check passes.
        self.assertEqual(
            self._run_cli(
                "--sync",
                "--mac-repo",
                str(self.mac_repo),
                "--win-repo",
                str(self.win_repo),
            )[0],
            0,
        )
        code_ok, out_ok, _ = self._run_cli(
            "--check",
            "--mac-repo",
            str(self.mac_repo),
            "--win-repo",
            str(self.win_repo),
        )
        self.assertEqual(code_ok, 0, msg=out_ok)
        self.assertIn("CHECK OK", out_ok)

        # Editing non-play keys in either Mac or Win locale must NOT trigger false drift.
        win_en_path = self.win_repo / "src_assets/common/play/src/locale/en.json"
        win_en = json.loads(win_en_path.read_text("utf-8"))
        win_en["navbar"]["home"] = "Win Home Updated"
        _write_json(win_en_path, win_en)

        mac_en_path = self.mac_repo / "src_assets/common/assets/web/public/assets/locale/en.json"
        mac_en = json.loads(mac_en_path.read_text("utf-8"))
        mac_en["config"]["mac_only_option"] = "changed-on-mac-only"
        _write_json(mac_en_path, mac_en)

        code_nonplay, out_nonplay, _ = self._run_cli(
            "--check",
            "--mac-repo",
            str(self.mac_repo),
            "--win-repo",
            str(self.win_repo),
        )
        self.assertEqual(code_nonplay, 0, msg=out_nonplay)

        # Drift 1: modify shared exact file on Win.
        audio_win = self.win_repo / "src/audio_silence_gate.h"
        orig_audio = audio_win.read_bytes()
        _write_text(audio_win, "// tampered on win\n")
        code_d1, out_d1, _ = self._run_cli(
            "--check",
            "--mac-repo",
            str(self.mac_repo),
            "--win-repo",
            str(self.win_repo),
        )
        self.assertNotEqual(code_d1, 0)
        self.assertIn("src/audio_silence_gate.h", out_d1)
        audio_win.write_bytes(orig_audio)

        # Drift 2: modify play.* key in Win locale.
        win_en["play"]["connect"] = "Tampered Connect"
        _write_json(win_en_path, win_en)
        code_d2, out_d2, _ = self._run_cli(
            "--check",
            "--mac-repo",
            str(self.mac_repo),
            "--win-repo",
            str(self.win_repo),
        )
        self.assertNotEqual(code_d2, 0)
        self.assertIn("LOCALE DRIFT", out_d2)
        self.assertIn("connect", out_d2)
        win_en["play"]["connect"] = "Connect"
        _write_json(win_en_path, win_en)

        # Drift 3: modify Mac source without re-running --sync.
        play_mac = self.mac_repo / "src_assets/common/assets/web/play/PlayApp.vue"
        play_win = self.win_repo / "src_assets/common/play/src/PlayApp.vue"
        _write_text(play_mac, "// updated on mac AND manually copied without lock update\n")
        _write_text(play_win, "// updated on mac AND manually copied without lock update\n")
        code_d3, out_d3, _ = self._run_cli(
            "--check",
            "--mac-repo",
            str(self.mac_repo),
            "--win-repo",
            str(self.win_repo),
        )
        self.assertNotEqual(code_d3, 0)
        self.assertIn("LOCK DRIFT", out_d3)

    def test_diff_win_outputs_unified_diff_and_is_read_only(self) -> None:
        before_audio = (self.win_repo / "src/audio_silence_gate.h").read_text("utf-8")
        code, out, err = self._run_cli(
            "--diff-win",
            "--mac-repo",
            str(self.mac_repo),
            "--win-repo",
            str(self.win_repo),
        )
        self.assertEqual(code, 0)
        self.assertIn("--- win/src/audio_silence_gate.h", out)
        self.assertIn("+++ expected-from-mac/src/audio_silence_gate.h", out)
        self.assertIn("-// old win version", out)
        self.assertIn("+// shared from mac: src/audio_silence_gate.h", out)
        # Missing Win files appear cleanly against /dev/null.
        self.assertIn("--- /dev/null", out)
        self.assertIn("+++ expected-from-mac/src_assets/common/play/src/PlayApp.vue", out)
        # Locale diff preserves Win's navbar while showing play.* diff.
        self.assertIn("--- win/src_assets/common/play/src/locale/en.json", out)
        self.assertIn('"obsolete_key"', out)
        self.assertNotIn('-  "navbar"', out)
        self.assertIn("Diff summary:", err)

        # Confirm read-only.
        self.assertEqual((self.win_repo / "src/audio_silence_gate.h").read_text("utf-8"), before_audio)
        self.assertFalse((self.mac_repo / sync_mod.LOCK_FILENAME).exists())

        # After sync, --diff-win reports no differences.
        self._run_cli("--sync", "--mac-repo", str(self.mac_repo), "--win-repo", str(self.win_repo))
        code_clean, out_clean, _ = self._run_cli(
            "--diff-win",
            "--mac-repo",
            str(self.mac_repo),
            "--win-repo",
            str(self.win_repo),
        )
        self.assertEqual(code_clean, 0)
        self.assertIn("No differences", out_clean)

    def test_env_var_win_repo_and_protected_manifest_guard(self) -> None:
        code, _, err = self._run_cli(
            "--sync",
            "--mac-repo",
            str(self.mac_repo),
            env_override={sync_mod.DEFAULT_WIN_REPO_ENV: str(self.win_repo)},
        )
        self.assertEqual(code, 0, msg=err)
        self.assertTrue((self.win_repo / sync_mod.LOCK_FILENAME).is_file())

        bad_shell_entry = (
            sync_mod.SyncEntry(
                group="bad",
                mode="exact",
                mac_path="src_assets/common/assets/web/play/PlayApp.vue",
                win_path="src_assets/common/play/src/PlayNavbar.vue",
            ),
        )
        with self.assertRaises(sync_mod.SyncError):
            sync_mod.validate_manifest(bad_shell_entry)

        bad_locale_copy = (
            sync_mod.SyncEntry(
                group="bad",
                mode="exact",
                mac_path="src_assets/common/assets/web/public/assets/locale/en.json",
                win_path="src_assets/common/play/src/locale/en.json",
            ),
        )
        with self.assertRaises(sync_mod.SyncError):
            sync_mod.validate_manifest(bad_locale_copy)

    def test_subprocess_cli_rejects_dry_run_without_sync(self) -> None:
        proc = subprocess.run(
            [
                sys.executable,
                str(SCRIPTS_DIR / "sync_lumen_shared.py"),
                "--check",
                "--dry-run",
                "--mac-repo",
                str(self.mac_repo),
                "--win-repo",
                str(self.win_repo),
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn("--dry-run", proc.stderr)

    def test_check_mac_only_works_without_win_repo_and_detects_mac_drifts(self) -> None:
        # First sync so Mac lockfile is generated, then delete Win repo completely.
        self.assertEqual(
            self._run_cli(
                "--sync",
                "--mac-repo",
                str(self.mac_repo),
                "--win-repo",
                str(self.win_repo),
            )[0],
            0,
        )
        import shutil

        shutil.rmtree(self.win_repo)
        self.assertFalse(self.win_repo.exists())

        # Passes cleanly without a Win repo present.
        code_ok, out_ok, err_ok = self._run_cli(
            "--check-mac-only",
            "--mac-repo",
            str(self.mac_repo),
        )
        self.assertEqual(code_ok, 0, msg=out_ok + err_ok)
        self.assertIn("CHECK OK", out_ok)
        self.assertIn("mac-only", out_ok)

        # Editing non-play keys in Mac locale does not trigger false drift.
        mac_en_path = self.mac_repo / "src_assets/common/assets/web/public/assets/locale/en.json"
        mac_en = json.loads(mac_en_path.read_text("utf-8"))
        mac_en["config"]["mac_only_option"] = "changed-on-mac-only"
        _write_json(mac_en_path, mac_en)
        code_nonplay, out_nonplay, _ = self._run_cli(
            "--check-mac-only",
            "--mac-repo",
            str(self.mac_repo),
        )
        self.assertEqual(code_nonplay, 0, msg=out_nonplay)

        # Drift 1: exact file changed on Mac.
        audio_mac = self.mac_repo / "src/audio_silence_gate.h"
        orig_audio = audio_mac.read_bytes()
        _write_text(audio_mac, "// modified on mac\n")
        code_d1, out_d1, _ = self._run_cli(
            "--check-mac-only",
            "--mac-repo",
            str(self.mac_repo),
        )
        self.assertNotEqual(code_d1, 0)
        self.assertIn("MAC LOCK DRIFT", out_d1)
        self.assertIn("src/audio_silence_gate.h", out_d1)
        audio_mac.write_bytes(orig_audio)

        # Drift 2: rewrite file changed on Mac.
        web_test_mac = self.mac_repo / "tests/web/test_cursor_controller.mjs"
        orig_test = web_test_mac.read_bytes()
        _write_text(web_test_mac, "// modified test\n")
        code_d2, out_d2, _ = self._run_cli(
            "--check-mac-only",
            "--mac-repo",
            str(self.mac_repo),
        )
        self.assertNotEqual(code_d2, 0)
        self.assertIn("MAC LOCK DRIFT", out_d2)
        self.assertIn("tests/web/test_cursor_controller.mjs", out_d2)
        web_test_mac.write_bytes(orig_test)

        # Drift 3: play.* locale key changed on Mac.
        mac_en["play"]["connect"] = "Changed Connect"
        _write_json(mac_en_path, mac_en)
        code_d3, out_d3, _ = self._run_cli(
            "--check-mac-only",
            "--mac-repo",
            str(self.mac_repo),
        )
        self.assertNotEqual(code_d3, 0)
        self.assertIn("MAC LOCALE LOCK DRIFT", out_d3)
        mac_en["play"]["connect"] = "Connect"
        _write_json(mac_en_path, mac_en)

        # Missing Mac lockfile fails cleanly.
        (self.mac_repo / sync_mod.LOCK_FILENAME).unlink()
        code_missing, out_missing, _ = self._run_cli(
            "--check-mac-only",
            "--mac-repo",
            str(self.mac_repo),
        )
        self.assertNotEqual(code_missing, 0)
        self.assertIn("LOCK MISSING", out_missing)


if __name__ == "__main__":
    unittest.main()
