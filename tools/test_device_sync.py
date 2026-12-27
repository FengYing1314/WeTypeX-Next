"""两个配置入口的设备组写操作都经过同一个命令，只使用临时配置和模拟服务。"""
import fcntl
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

SCRIPTS = Path(__file__).resolve().parents[1] / "scripts"
with patch.object(sys, "path", [str(SCRIPTS), *sys.path]):
    from group_sync import change_functions


class DeviceSyncTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.group = dict(ok=True, group_id=8, func_switch=(1 << 44) | 7)
        self.calls = []

    def account(self, op, *args):
        self.calls.append((op, *args))
        return self.group if op == "group-info" else {"ok": True}

    def test_merge_current_mask_without_touching_other_switches(self):
        # 本机显示的是一份过时的设备组快照。
        (self.root / "sync-state.json").write_text('{"group_id":8,"func_switch":0}')
        result = change_functions(self.account, self.root, 8, 2, 0)
        self.assertEqual(result["enabled"], 5)
        self.assertEqual(self.calls, [("group-info", "0"),
                                      ("set-functions", "8", str((1 << 44) | 5))])
        self.calls.clear()
        change_functions(self.account, self.root, 8, 4, 4)
        self.assertEqual(self.calls, [("group-info", "0")])

    def test_stale_group_unavailable_state_and_concurrent_save(self):
        for group in [dict(ok=False), dict(ok=True, group_id=9, func_switch=1),
                      dict(ok=True, group_id=8), dict(ok=True, group_id=8, func_switch=-1)]:
            self.group = group
            with self.assertRaises(ValueError):
                change_functions(self.account, self.root, 8, 1, 0)
        with (self.root / "functions.lock").open("a") as other:
            fcntl.flock(other, fcntl.LOCK_EX)
            with self.assertRaisesRegex(ValueError, "正在修改"):
                change_functions(self.account, self.root, 8, 1, 0)
        self.assertEqual(self.calls, [("group-info", "0")] * 4)

    def test_standalone_toggled_while_fetching_and_service_error(self):
        config = self.root / "fcitx5/wetypex.json"
        config.parent.mkdir()
        fake = self.root / "account"
        fake.write_text("""#!/bin/sh
if [ "$1" = group-info ]; then
  if [ "$MODE" = pause ]; then echo '{"standalone":true}' >"$HOME/fcitx5/wetypex.json"; fi
  echo '{"ok":true,"group_id":8,"func_switch":3}'
else
  echo "$1 $2 $3" > "$HOME/write"
  echo '{"ok":false}'
fi
""")
        fake.chmod(0o700)
        env = dict(PATH=os.environ["PATH"], HOME=str(self.root),
                   XDG_CONFIG_HOME=str(self.root), WETYPE_STATE_DIR=str(self.root),
                   WETYPE_ACCOUNT_TOOL=str(fake), PYTHONPATH=str(SCRIPTS))
        result = subprocess.run(
            [sys.executable, str(SCRIPTS / "fcitx5-wetypex-sync.py.in")],
            capture_output=True, env=dict(env, MODE='pause'))
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('单机', json.loads(result.stdout)['error'])
        for mode in ("pause", "failure"):
            config.write_text("{}")
            result = subprocess.run(
                [sys.executable, str(SCRIPTS / "fcitx5-wetypex-sync.py.in"),
                 "--set-functions", "8", "1", "0"], capture_output=True,
                env=dict(env, MODE=mode))
            self.assertNotEqual(result.returncode, 0)
            self.assertFalse(json.loads(result.stdout)["ok"])
            if mode == "pause":
                self.assertFalse((self.root / "write").exists())
            else:
                self.assertEqual((self.root / "write").read_text().strip(), "set-functions 8 2")
