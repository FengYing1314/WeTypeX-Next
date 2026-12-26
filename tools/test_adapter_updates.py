#!/usr/bin/env python3
"""使用合成发布列表检查适配层更新，测试期间不访问网络。"""
import importlib.util
import json
import tempfile
import unittest
from importlib.machinery import SourceFileLoader
from pathlib import Path
from unittest.mock import patch


SOURCE = Path(__file__).resolve().parents[1] / 'scripts/fcitx5-wetypex-update.sh.in'
SPEC = importlib.util.spec_from_loader('updater', SourceFileLoader('updater', str(SOURCE)))
updater = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(updater)


class AdapterUpdateTests(unittest.TestCase):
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


if __name__ == '__main__':
    unittest.main()
