"""真实启动器和模拟沙盒之间的联网决策，不接触桌面或外部服务。"""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

SCRIPTS = Path(__file__).resolve().parents[1] / "scripts"
with patch.object(sys, "path", [str(SCRIPTS), *sys.path]):
    import preferences
    import local_voice
    import optional_voice
    import voice_stream


class PreferenceTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.config = self.root / "config"
        self.path = self.config / "fcitx5/wetypex.json"
        self.share = self.root / "share/fcitx5-wetypex"
        self.share.mkdir(parents=True)
        self.defaults = self.share / "default-settings.json"
        self.env = dict(PATH=os.environ["PATH"], HOME=str(self.root),
                        XDG_CONFIG_HOME=str(self.config), XDG_DATA_HOME=str(self.root / "data"),
                        PYTHONUTF8="0", PYTHONCOERCECLOCALE="0", LC_ALL="C")
        for p in (patch.dict(os.environ, self.env, clear=True),
                  patch.object(preferences, "DEFAULTS", self.defaults),
                  patch.object(voice_stream, "CONFIG", self.path)):
            p.start()
            self.addCleanup(p.stop)

    def test_package_defaults_are_never_substituted_for_existing_user_data(self):
        self.defaults.write_bytes(b'{"standalone":true,"local_voice_model":"xasr"}')
        job = voice_stream.Job(voice_stream.Service(), dict(op="start", session=1, token="test"))
        self.assertEqual(job.local_model, "xasr")
        with patch.object(optional_voice, "status", side_effect=lambda model: model):
            self.assertEqual(local_voice.command(["status"]), job.local_model)
            self.assertEqual(local_voice.command(["status"], model="qwen3"), "qwen3")
        self.assertFalse(self.path.exists())
        preferences.initialize()
        self.assertEqual(self.path.read_bytes(), self.defaults.read_bytes())
        self.assertEqual(self.path.stat().st_mode & 0o777, 0o600)
        self.path.write_bytes(b'{"standalone":0}')
        preferences.initialize()
        self.assertFalse(preferences.offline())
        self.assertEqual(local_voice.selected_model(), "wetype")
        self.path.unlink()
        self.path.symlink_to("missing")
        preferences.initialize()
        self.assertTrue(self.path.is_symlink())
        self.assertTrue(preferences.offline())
        with self.assertRaises(OSError):
            local_voice.selected_model()

    def test_empty_directory_overrides_use_home(self):
        with patch.dict(os.environ, XDG_DATA_HOME='', WETYPE_STATE_DIR='', WETYPE_ACCOUNT_STATE_DIR=''):
            base = self.root / '.local/share/fcitx5-wetypex'
            self.assertEqual(preferences.state_directory(), base / 'state')
            self.assertEqual(preferences.account_directory(), base / 'account')
        with patch.dict(os.environ, WETYPE_STATE_DIR=str(self.root / 'custom')):
            self.assertEqual(preferences.state_directory(), self.root / 'custom')
            self.assertEqual(preferences.account_directory(), self.root / 'data/fcitx5-wetypex/account')

    def test_non_regular_config_is_offline_without_blocking(self):
        self.path.parent.mkdir(parents=True)
        os.mkfifo(self.path)
        result = subprocess.run([sys.executable, str(SCRIPTS / "preferences.py"), "--online"],
                                env=self.env, capture_output=True, timeout=5)
        self.assertEqual(result.returncode, 1)
        self.assertEqual(result.stderr, b"")
        self.assertTrue(self.path.is_fifo())

    def test_status_does_not_initialize_preferences(self):
        self.config.mkdir(mode=0o555)
        self.addCleanup(self.config.chmod, 0o700)
        result = subprocess.run([sys.executable, str(SCRIPTS / "setup_runtime.py"), "--status"],
                                env=dict(self.env, PYTHONUTF8="1"), capture_output=True, check=True)
        self.assertIsInstance(json.loads(result.stdout), dict)
        self.assertFalse(any(self.config.iterdir()))

    def test_backend_respects_utf8_and_unreadable_config(self):
        data = Path(self.env["XDG_DATA_HOME"]) / "fcitx5-wetypex"
        (data / "runtime").mkdir(parents=True)
        (data / "runtime/manifest.txt").touch()
        (data / "account").mkdir()
        (data / "account/identity.json").write_bytes(b'{"uin":1,"device_code":"fixture"}')
        for name in ("preferences.py", "engine_sandbox.py", "runtime-lease.sh"):
            source = "runtime_lease.sh.in" if name.endswith(".sh") else name
            shutil.copy(SCRIPTS / source, self.share / name)
        sandbox = self.root / "sandbox"
        sandbox.write_text('#!/bin/sh\ncase " $* " in *" --unshare-net "*) echo offline;;'
                           ' *" WETYPE_NETWORK_LIVE 1 "*) echo online;; *) exit 2;; esac\n')
        sandbox.chmod(0o700)
        backend = (SCRIPTS / "fcitx5-wetypex-backend.sh.in").read_text().replace(
            "@CMAKE_INSTALL_FULL_DATADIR@", str(self.share.parent))

        def branch(utf8="0"):
            return subprocess.check_output(["sh", "-c", backend],
                                           env=dict(self.env, WETYPE_SANDBOX=str(sandbox),
                                                    PYTHONUTF8=utf8)).strip()

        self.assertEqual(branch(), b"online")
        self.path.parent.mkdir(parents=True)
        for value in [b'{"standalone":1,"mic":"\xe4\xb8\xad"}', b'{"standalone":true}',
                      b'{"standalone":null}', b'invalid', b'{}' + b' ' * 16383]:
            self.path.write_bytes(value)
            self.assertEqual(branch(), b"offline")
            self.assertEqual(branch("1"), b"offline")
        self.path.write_bytes(b'{"standalone":0}')
        self.assertEqual(branch(), b"online")
