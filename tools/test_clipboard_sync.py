"""用模拟设备组和显示服务验证一次完整的剪贴板轮询。"""
import base64
import hashlib
import json
import os
from pathlib import Path
import importlib.util
from importlib.machinery import SourceFileLoader
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch


SCRIPTS = Path(__file__).resolve().parents[1] / 'scripts'
DAEMON = SCRIPTS / 'fcitx5-wetypex-syncd.py.in'


def load_daemon():
    spec = importlib.util.spec_from_loader('syncd', SourceFileLoader('syncd', str(DAEMON)))
    script = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(script)
    return script


class ClipboardSyncTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.state = Path(directory.name)
        self.runtime = self.state / 'sync-runtime.json'
        self.group = dict(ok=True, group_id=1, func_switch=1,
                          clipboard_version=2, clipboard='远端')
        self.sent = []
        self.pasted = []
        self.normalize = 0
        self.config = self.state / 'fcitx5/wetypex.json'
        self.config.parent.mkdir()
        self.addCleanup(os.umask, os.umask(0o077))

    def command(self, args, **kwargs):
        def reply(data, code=0):
            return subprocess.CompletedProcess(args, code, data, b'')

        if args[1] == 'group-info':
            return reply(json.dumps(self.group))
        if args[1] == '--stdin':
            command, _, text = json.loads(kwargs['input'])
            self.assertEqual(command, 'send-clipboard')
            self.assertEqual(len(args), 2)
            self.sent.append(text)
            return reply('{"ok":true,"version":3}')
        if args[1] == '--normalize-image':
            if self.normalize is None:
                raise subprocess.TimeoutExpired('test', 4)
            return reply(b'normalized' if self.normalize == 0 else b'', self.normalize)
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

    def poll(self, data=b'', route='qt', *, expect_no_owner=False):
        self.data, self.route = data, route
        env = {'WETYPE_STATE_DIR': str(self.state), 'XDG_CONFIG_HOME': str(self.state),
               'HOME': str(self.state), 'DISPLAY': ':1'}
        if route != 'qt':
            env['WAYLAND_DISPLAY'] = 'wayland-test'
        with patch.dict(os.environ, env, clear=True), \
             patch.object(sys, 'argv', [str(DAEMON), '--once']), \
             patch.object(sys, 'path', [str(SCRIPTS), *sys.path]), \
             patch('shutil.which', side_effect=lambda name: name), \
             patch('subprocess.run', side_effect=self.command), \
             patch('subprocess.Popen', side_effect=AssertionError('意外覆盖本机剪贴板')):
            script = load_daemon()
            def paste(kind, data, environment, local, generation):
                self.assertEqual(kind, 'image')
                self.pasted.append(data)
                return True
            if expect_no_owner:
                script.main()  # 任何尝试启动剪贴板持有者的操作都会触发上面的断言。
            else:
                with patch.object(script, 'set_remote_clipboard', paste):
                    script.main()
        return json.loads(self.runtime.read_text())

    def test_unreadable_text_preserves_baseline_and_next_copy(self):
        for route in ('native', 'wl', 'xcb', 'qt'):
            with self.subTest(route=route):
                self.sent.clear()
                self.runtime.write_text(json.dumps(dict(
                    group_id=1, remote_version=1, clipboard_enabled=True,
                    local_kind='text', local_digest='old', once_config_stamp=0)))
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

    def test_offline_copy_is_never_sent_after_resume(self):
        self.group.update(clipboard_version=0)
        self.poll(b'old')
        self.config.write_text('{"standalone":true}')
        self.config.write_text('{"standalone":false}')
        self.assertTrue(self.poll(b'', 'invalid')['clipboard_baseline_pending'])
        self.assertFalse(self.poll(b'offline')['clipboard_baseline_pending'])
        self.assertFalse(self.sent)
        self.poll(b'new copy')
        self.poll(b'new copy')
        self.assertEqual(self.sent, ['new copy'])

    def test_resume_followed_by_failed_group_query(self):
        self.group.update(clipboard_version=0)
        self.poll(b'old')
        self.config.write_text('{"standalone":true}')
        self.config.write_text('{"standalone":false}')
        self.group['ok'] = False
        self.assertTrue(self.poll(b'paused')['group_error'])
        self.group['ok'] = True
        self.poll(b'paused')
        self.poll(b'new')
        self.assertEqual(self.sent, ['new'])

    def test_local_pause_and_resume_between_polls(self):
        with patch.object(sys, 'path', [str(SCRIPTS), *sys.path]):
            from group_sync import change_functions

        def account(op, *args):
            if op == 'set-functions':
                self.group['func_switch'] = int(args[1])
            return self.group

        self.group.update(clipboard_version=0)
        self.poll(b'old')
        # 确认仅改常用语开关不会吞掉用户刚刚复制的内容。
        change_functions(account, self.state, 1, 2, 2)
        self.poll(b'first')
        change_functions(account, self.state, 1, 1, 0)
        change_functions(account, self.state, 1, 1, 1)
        self.poll(b'paused')
        self.poll(b'next')
        self.assertEqual(self.sent, ['first', 'next'])

    def test_daemon_restart_retains_only_remote_cursor(self):
        with patch.object(sys, 'path', [str(SCRIPTS), *sys.path]):
            from clipboard_sync import ClipboardCursor
        previous = dict(group_id=1, remote_version=19, clipboard_enabled=True,
                        clipboard_baseline_pending=False, local_digest='old')
        cursor = ClipboardCursor.restore(previous)
        cursor.select_group(self.group)
        self.assertIsNone(cursor.observe(None))
        self.assertFalse(cursor.observe(('text', b'paused', 'paused')))
        self.assertEqual(cursor.remote_version, 19)
        self.assertTrue(cursor.observe(('text', b'new', 'new')))
        cursor.select_group(dict(self.group, group_id=2))
        self.assertEqual(cursor.remote_version, 0)
        self.assertFalse(cursor.observe(('text', b'new', 'new')))

    def test_group_switch_during_image_normalization(self):
        # 读取本机剪贴板后才发生的暂停，也不能让迟到的图片接管剪贴板。
        original = self.command
        def pause(args, **kwargs):
            if args[1] == '--normalize-image':
                (self.state / 'functions.lock').write_text('2')
            return original(args, **kwargs)
        self.command = pause
        self.group.update(clipboard_version=42, clipboard_type=5,
                          clipboard_binary=base64.b64encode(b'fixture').decode())
        self.assertEqual(self.poll(b'local', 'native', expect_no_owner=True)['remote_version'], 0)

    def test_pause_during_upload_token_or_transport(self):
        with patch.dict(os.environ, {'HOME': str(self.state), 'WETYPE_STATE_DIR': str(self.state)}, clear=True), \
             patch.object(sys, 'path', [str(SCRIPTS), *sys.path]):
            script = load_daemon()
            marker = self.state / 'functions.lock'
            item = ('image', b'pixels', 'new')
            for phase in ('token', 'transport', 'fallback', 'normal', 'legacy'):
                with self.subTest(phase=phase):
                    cursor = script.ClipboardCursor(group_id=1, local_digest='old', generation='1')
                    marker.write_text('1')

                    def token(op, *args):
                        if op != 'apply-cos-token':
                            self.assertEqual(op, 'send-image' if phase == 'legacy' else 'send-image-cos')
                            self.assertEqual(args[0], '1')
                            self.assertTrue(Path(args[1]).is_file())
                            return dict(ok=True, version=5)
                        if phase in ('token', 'fallback'):
                            marker.write_text('2')
                        return dict(ok=phase not in ('fallback', 'legacy'), upload_url='put', download_url='get')

                    def uploaded(*args):
                        if phase == 'transport':
                            marker.write_text('2')

                    with patch.object(script, 'call', side_effect=token) as account, \
                         patch.object(script, '_is_allowed_cos_url', return_value=True), \
                         patch.object(script, '_clipboard_md5', return_value='md5'), \
                         patch.object(script, 'aes_128_ctr', return_value=b'fixture'), \
                         patch.object(script, 'local_clipboard', return_value=item), \
                         patch.object(script, '_cos_request') as upload:
                        upload.return_value.__exit__.side_effect = uploaded
                        script.send_local(cursor, item, {})
                        sent = phase in ('normal', 'legacy')
                        self.assertEqual(upload.call_count, int(phase in ('transport', 'normal')))
                        self.assertEqual(account.call_count, 2 if sent else 1)
                        self.assertEqual(cursor.local_digest, 'new' if sent else 'old')
                        self.assertEqual(cursor.remote_version, 5 if sent else 0)

    def test_transient_normalization_failure_retries_same_image(self):
        self.group.update(clipboard_version=42, clipboard_type=5,
                          clipboard_binary=base64.b64encode(b'fixture').decode())
        for self.normalize in (-6, 2, 74, None):
            self.assertEqual(self.poll(b'local', 'native')['remote_version'], 0)
            self.assertFalse(self.pasted)
        self.normalize = 0
        self.assertEqual(self.poll(b'local', 'native')['remote_version'], 42)
        self.assertEqual(self.pasted, [b'normalized'])
        self.assertNotIn('clipboard_binary', json.loads((self.state / 'sync-state.json').read_bytes()))

    def test_invalid_image_skips_only_that_version(self):
        self.group.update(clipboard_version=42, clipboard_type=5,
                          clipboard_binary=base64.b64encode(b'malformed').decode())
        self.normalize = 65
        self.assertEqual(self.poll(b'local', 'native')['remote_version'], 42)
        self.assertFalse(self.pasted)
