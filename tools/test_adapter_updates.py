#!/usr/bin/env python3
"""使用合成发布列表检查适配层更新，测试期间不访问网络。"""
import json
import os
import sys
import tempfile
import unittest
from types import ModuleType
from pathlib import Path
from unittest.mock import patch


SOURCE = Path(__file__).resolve().parents[1] / 'scripts/fcitx5-wetypex-update.py.in'


def updater_module(enabled):
    template = SOURCE.read_text(encoding='utf-8')
    source = template.replace('@WETYPE_PACKAGE_UPDATES_VALUE@', str(enabled))
    module = ModuleType('updater')
    exec(compile(source, str(SOURCE), 'exec'), vars(module))
    return module


updater = updater_module(True)


class AdapterUpdateTests(unittest.TestCase):
    def test_empty_update_directory_does_not_change_working_directory_permissions(self):
        with tempfile.TemporaryDirectory() as directory:
            home = Path(directory)
            cwd = home / "work"
            cwd.mkdir()
            cwd.chmod(0o750)
            previous = os.getcwd()
            try:
                os.chdir(cwd)
                with patch.dict(os.environ, dict(HOME=directory, XDG_CACHE_HOME="", WETYPE_UPDATE_DIR=""),
                                clear=True), patch.object(sys, "argv", [str(SOURCE)]), \
                        patch.object(sys, "path", [str(SOURCE.parent), *sys.path]), \
                        patch.object(updater, "check_runtime_update"), \
                        patch.object(updater, "check_update", return_value=0) as update:
                    self.assertEqual(updater.main(), 0)
                    update.assert_called_once_with(home / ".cache/fcitx5-wetypex/updates", False)
                self.assertEqual(cwd.stat().st_mode & 0o777, 0o750)
                self.assertFalse(any(cwd.iterdir()))
            finally:
                os.chdir(previous)

    def test_package_manager_owns_adapter_updates(self):
        managed = updater_module(False)
        with patch.object(managed, 'request_bytes') as request:
            self.assertEqual(managed.check_only()['status'], 'managed')
            request.assert_not_called()

    def test_empty_repository_is_not_an_update_failure(self):
        with tempfile.TemporaryDirectory() as directory, \
                patch.object(updater, 'linux_family', return_value='arch'), \
                patch.object(updater, 'request_bytes', return_value=b'[]'):
            root = Path(directory)
            state = root / 'state.json'
            state.write_text('{"error":"old error","latest_version":"v1.0.0.0-1"}')
            self.assertEqual(updater.check_only()['status'], 'unpublished')
            self.assertEqual(updater.check_update(root, True), 0)
            result = json.loads(state.read_text())
            self.assertNotIn('error', result)
            self.assertNotIn('latest_version', result)
            self.assertEqual(result['next_check'] - result['checked_at'], updater.CHECK_INTERVAL)

    def test_incomplete_release_still_fails_validation(self):
        with self.assertRaises(ValueError):
            updater.select_release([{'tag_name': 'v1.0.0.0-1', 'assets': []}], 'arch')

    def test_complete_release_remains_selectable(self):
        release = {'tag_name': 'v1.0.0.0-1', 'assets': [
            {'name': 'fcitx5-wetypex-1.0.0.0-1-x86_64.pkg.tar.zst'}, {'name': 'SHA256SUMS'}]}
        with patch.object(updater.platform, 'machine', return_value='x86_64'):
            self.assertEqual(updater.select_release([release], 'arch'), release)

    def test_background_preparation_respects_other_pending_requests(self):
        with tempfile.TemporaryDirectory() as directory, \
                patch.dict(os.environ, {'XDG_DATA_HOME': directory}), \
                patch.object(updater.subprocess, 'run') as run:
            status = dict(update_available=True, default='2.0.0.0',
                          pending={'generation': 'another'})
            run.return_value.stdout = json.dumps(status)
            updater.check_runtime_update(Path(directory), True)
            self.assertEqual(run.call_count, 1)
            status['pending'] = {}
            run.return_value.stdout = json.dumps(status)
            run.return_value.returncode = 0
            updater.check_runtime_update(Path(directory), True)
            self.assertEqual(run.call_count, 3)
            self.assertIn('--automatic', run.call_args.args[0])
            self.assertNotIn('timeout', run.call_args.kwargs)


if __name__ == '__main__':
    unittest.main()
