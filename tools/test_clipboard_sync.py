"""用模拟设备组和显示服务验证一次完整的剪贴板轮询。"""
import hashlib
import json
import os
from pathlib import Path
import runpy
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch


SCRIPTS = Path(__file__).resolve().parents[1] / 'scripts'
DAEMON = SCRIPTS / 'fcitx5-wetypex-syncd.sh.in'


class ClipboardSyncTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.state = Path(directory.name)
        self.runtime = self.state / 'sync-runtime.json'
        self.group = dict(ok=True, group_id=1, func_switch=1,
                          clipboard_version=2, clipboard='远端')
        self.sent = []

    def command(self, args, **kwargs):
        def reply(data, code=0):
            return subprocess.CompletedProcess(args, code, data, b'')

        if args[1] == 'group-info':
            return reply(json.dumps(self.group))
        if args[1] == 'send-clipboard':
            self.sent.append(args[3])
            return reply('{"ok":true,"version":3}')
        if args[1] == '--wayland-read':
            if self.route == 'native':
                return reply(b'text\n' + self.data)
            if self.route == 'invalid':
                return reply(b'', 2)
            return reply(b'', 3)
        if args[1] == '--wayland-clipboard-protocols':
            return reply(b'zwlr_data_control_manager_v1\n' if self.route == 'wl' else b'')
        if args[1] == '--version':
            return reply(b'wl-clipboard 2.2')
        if args[1] == '--list-types':
            return reply(b'text/plain;charset=utf-8\n')
        if args[1] == '--read-image':
            return reply(b'', 1)
        if args[1] in ('--no-newline', '--read-text'):
            self.assertEqual(self.route, 'wl' if args[1] == '--no-newline'
                             else kwargs['env'].get('QT_QPA_PLATFORM', 'qt'))
            return reply(self.data)
        self.fail(f'意外调用 {args[1]}')

    def poll(self, data=b'', route='qt'):
        self.data, self.route = data, route
        env = {'WETYPE_STATE_DIR': str(self.state), 'DISPLAY': ':1'}
        if route != 'qt':
            env['WAYLAND_DISPLAY'] = 'wayland-test'
        with patch.dict(os.environ, env, clear=True), \
             patch.object(sys, 'argv', [str(DAEMON), '--once']), \
             patch.object(sys, 'path', [str(SCRIPTS), *sys.path]), \
             patch('shutil.which', side_effect=lambda name: name), \
             patch('subprocess.run', side_effect=self.command), \
             patch('subprocess.Popen', side_effect=AssertionError('意外覆盖本机剪贴板')):
            runpy.run_path(str(DAEMON))['lock'].close()
        return json.loads(self.runtime.read_text())

    def test_unreadable_text_preserves_baseline_and_next_copy(self):
        for route in ('native', 'wl', 'xcb', 'qt'):
            with self.subTest(route=route):
                self.sent.clear()
                self.runtime.write_text(json.dumps(dict(
                    group_id=1, remote_version=1, clipboard_enabled=True,
                    local_kind='text', local_digest='old')))
                for invalid in (b'a\0b', b'\xff', b'a' * 16385):
                    state = self.poll(invalid, route)
                    self.assertEqual((state['remote_version'], state['local_digest']), (1, 'old'))
                    self.assertEqual(self.sent, [])
                state = self.poll('中文'.encode(), route)
                self.assertEqual(self.sent, ['中文'])
                self.assertEqual(state['remote_version'], 3)

    def test_native_read_failure_does_not_fall_back(self):
        state = self.poll(b'new', 'invalid')
        self.assertTrue(state['clipboard_baseline_pending'])
        self.assertEqual(state['remote_version'], 0)

    def test_invalid_first_read_cannot_authorize_remote_write(self):
        self.assertTrue(self.poll(b'\0')['clipboard_baseline_pending'])
        self.group['clipboard'] = 'a\0b'
        state = self.poll(b'new')
        self.assertEqual(state['local_digest'], hashlib.sha256(b'new').hexdigest())
        self.assertEqual(self.sent, [])

    def test_error_and_recovery_preserve_cursor(self):
        self.group.update(func_switch=0)
        self.runtime.write_text('{"group_id":1,"remote_version":9}')
        self.group['ok'] = False
        self.assertTrue(self.poll()['group_error'])
        self.group['ok'] = True
        state = self.poll()
        self.assertFalse(state.get('group_error'))
        self.assertEqual(state['remote_version'], 9)
