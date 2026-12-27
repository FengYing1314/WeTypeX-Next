"""用两个合成版本代执行真实文件切换、崩溃恢复和用户数据交换。"""
import copy
import errno
import hashlib
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

SCRIPTS = Path(__file__).resolve().parents[1] / 'scripts'
with patch.object(sys, 'path', [str(SCRIPTS), *sys.path]):
    import runtime_manager as runtime


class Interrupted(BaseException):
    """模拟进程终止，跳过 activate() 内对普通异常的即时恢复。"""


class RecoveryTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        data = Path(temp.name) / 'data'
        env = patch.dict(os.environ, {'HOME': temp.name, 'XDG_DATA_HOME': str(data)}, clear=True)
        env.start()
        self.addCleanup(env.stop)
        m = self.manager = runtime.RuntimeManager(data, data / 'fcitx5-wetypex/runtime',
                                                  lambda *args: (True, ''), None, None)
        m.dictionaries_ready = lambda *args: True
        m.auxiliary_ready = lambda *args: True
        m.store.mkdir(parents=True)
        self.template = copy.deepcopy(m.profile())
        self.old, self.new = [self.generation(v) for v in ('3.0.4.702', '3.0.5.709')]
        self.policy = m.root / 'runtime-policy.json'
        self.user = m.roots['user'] / 'words'
        self.user.parent.mkdir(parents=True)
        self.user.write_text('old')
        self.identity = m.account / 'identity.json'
        self.identity.parent.mkdir()
        self.identity.write_text('before')
        runtime.point(m.target, m.store / self.old)
        self.prepare(self.new)
        self.assertTrue(m.activate()['changed'])
        self.user.write_text('new')
        self.identity.write_text('current')

    def generation(self, version):
        m = self.manager
        profile = copy.deepcopy(self.template)
        profile['version'] = version
        component = copy.deepcopy(m.catalog['components'][profile['components']['engine']])
        component['slices'][m.arch] = hashlib.sha256(version.encode()).hexdigest()
        key = version + '-test-engine'
        m.catalog['components'][key] = component
        profile['components']['engine'] = key
        m.catalog['profiles'][version] = profile
        name = m.generation_id(profile)
        path = m.store / name
        path.mkdir()
        (path / 'image.macho').write_text(version)
        (path / 'manifest.txt').touch()
        runtime.atomic_json(path / 'runtime.json', dict(version=version, generation=name,
                            architecture=m.arch, owner=m.owner, protocol=1))
        return name

    def prepare(self, generation):
        m = self.manager
        runtime.atomic_json(m.pending, dict(generation=generation,
                            version=runtime.read_json(m.store / generation / 'runtime.json')['version']))

    def interrupt(self, at_journal, repeat_cli=False):
        m = self.manager
        m.request_rollback()
        unlink = Path.unlink

        def fail(path, *args, **kwargs):
            if path == (m.journal if at_journal else m.pending):
                raise Interrupted()
            return unlink(path, *args, **kwargs)

        with patch.object(Path, 'unlink', fail), self.assertRaises(Interrupted):
            m.activate()
        self.assertEqual(m.target.resolve(), m.store / self.old)
        committed = runtime.read_json(m.history)
        self.assertEqual(committed['current'], self.old)
        self.assertEqual(runtime.read_json(m.pending)['generation'], self.old)
        self.assertEqual(m.journal.exists(), at_journal)
        if repeat_cli:
            m.request_rollback()
        for _ in range(2):
            self.assertFalse(m.activate()['changed'])
            self.assertEqual(m.target.resolve(), m.store / self.old)
            self.assertEqual(runtime.read_json(m.history), committed)
            self.assertFalse(m.pending.exists() or m.journal.exists())
        self.assertEqual(self.user.read_text(), 'new')
        self.assertEqual(self.identity.read_text(), 'current')
        self.assertTrue((m.store / committed['snapshot'] / 'snapshot.json').exists())
        m.request_rollback()
        self.assertTrue(m.activate()['changed'])
        self.assertEqual(m.target.resolve(), m.store / self.new)

    def test_interruption_after_history(self):
        self.interrupt(True)

    def test_interruption_after_journal(self):
        self.interrupt(False)

    def test_repeated_rollback_command_keeps_target(self):
        self.interrupt(True, repeat_cli=True)

    def test_explicit_deferred_retry_clears_previous_error(self):
        m = self.manager
        m.request_rollback()
        with patch.object(m, 'validator', return_value=(False, 'temporarily unavailable')), \
                self.assertRaises(ValueError):
            m.activate()
        self.assertIn('error', runtime.read_json(m.pending))
        with runtime.lock(m.state / 'backend.lock'):
            self.assertTrue(m.activate()['deferred'])
        self.assertIn('blocked_on', runtime.read_json(m.pending))
        # 设置页用 --rollback --defer，插件只激活没有 error 的待办。
        pending = m.request_rollback()['pending']
        self.assertNotIn('error', pending)
        self.assertNotIn('blocked_on', pending)
        self.assertEqual(pending['generation'], self.old)
        self.assertTrue(m.activate()['changed'])
        self.assertEqual(m.target.resolve(), m.store / self.old)

    def test_retry_old_pending_after_committed_rollback(self):
        m = self.manager
        m.activate(rollback=True)
        runtime.atomic_json(m.pending, {'action': 'rollback', 'version': '3.0.4.702',
                                        'error': 'cleanup interrupted'})
        pending = m.request_rollback()['pending']
        self.assertEqual(pending['generation'], self.old)
        self.assertNotIn('error', pending)
        self.assertFalse(m.activate()['changed'])
        self.assertEqual(m.target.resolve(), m.store / self.old)

    def test_first_activation_keeps_custom_themes_and_recovers_asset_paths(self):
        m = self.manager
        m.target.unlink()
        m.history.unlink()
        self.prepare(self.new)
        directory = m.store / self.new / 'assets'
        theme = 'fcitx5/themes/wetypex-light'
        linked_theme = 'fcitx5/themes/wetypex-dark'
        ui, vad = 'fcitx5-wetypex/ui', 'fcitx5-wetypex/voice/vad'
        for name in (theme, linked_theme, ui, vad):
            (directory / name).mkdir(parents=True)
            (directory / name / 'next.svg').write_text('new')
        (directory / theme / 'theme.conf').write_text('package')
        (m.data / theme).mkdir(parents=True)
        (m.data / theme / 'theme.conf').write_bytes(b'custom')
        (m.data / linked_theme).symlink_to('../../../elsewhere')
        (m.data / ui).mkdir(parents=True)
        (m.data / ui / 'next.svg').write_bytes(b'old')
        point = runtime.point

        def before_core(path, *args, **kwargs):
            if path == m.target:
                raise Interrupted()
            point(path, *args, **kwargs)

        with patch.object(runtime, 'point', before_core), self.assertRaises(Interrupted):
            m.activate()
        self.assertTrue(m.journal.exists())
        m.recover()
        self.assertFalse(m.target.is_symlink())
        self.assertFalse((m.data / ui).is_symlink())
        self.assertEqual((m.data / ui / 'next.svg').read_bytes(), b'old')
        self.assertFalse((m.data / vad).is_symlink())
        self.assertTrue(m.activate()['changed'])
        self.assertEqual((m.data / theme / 'theme.conf').read_bytes(), b'custom')
        self.assertEqual((m.data / theme / 'next.svg').read_bytes(), b'new')
        self.assertEqual(os.readlink(m.data / linked_theme), '../../../elsewhere')
        self.assertEqual((m.data / ui / 'next.svg').read_bytes(), b'new')

    def test_asset_recovery_restores_prior_link_without_replacing_later_edits(self):
        m = self.manager
        ui, vad = 'fcitx5-wetypex/ui', 'fcitx5-wetypex/voice/vad'
        for name in (ui, vad):
            (m.store / self.old / 'assets' / name).mkdir(parents=True)
            (m.data / name).parent.mkdir(parents=True, exist_ok=True)
            (m.data / name).symlink_to('../legacy')
        m.request_rollback()
        write = runtime.atomic_json

        def before_history(path, value):
            if path == m.history:
                raise Interrupted()
            write(path, value)

        with patch.object(runtime, 'atomic_json', before_history), self.assertRaises(Interrupted):
            m.activate()
        (m.data / vad).unlink()
        (m.data / vad).symlink_to('user-choice')
        m.recover()
        self.assertEqual(os.readlink(m.data / ui), '../legacy')
        self.assertEqual(os.readlink(m.data / vad), 'user-choice')
        self.assertEqual(m.target.resolve(), m.store / self.new)

    def test_snapshot_format_change_preserves_active_identity(self):
        m = self.manager
        m.profile('3.0.4.702')['data_compatibility'] = 'legacy'
        m.request_rollback()
        self.assertTrue(m.activate()['changed'])
        self.assertEqual(self.user.read_text(), 'old')
        self.assertEqual(self.identity.read_text(), 'current')
        self.assertFalse(m.journal.exists() or m.pending.exists())

    def test_wrong_target_never_uses_previous_snapshot(self):
        m = self.manager
        m.request_rollback()
        pending = runtime.read_json(m.pending)
        pending['generation'] = 'unrelated'
        runtime.atomic_json(m.pending, pending)
        with self.assertRaises(ValueError):
            m.activate()
        self.assertEqual(m.target.resolve(), m.store / self.new)
        self.assertEqual(self.user.read_text(), 'new')

    def test_manual_update_releases_suppression(self):
        m = self.manager
        m.request_rollback()
        m.activate()
        self.assertEqual(runtime.read_json(self.policy)['suppressed_default'], m.catalog['default'])
        self.prepare(self.new)
        self.assertTrue(m.activate()['changed'])
        self.assertNotIn('suppressed_default', runtime.read_json(self.policy))

    def test_legacy_pending_and_busy_backend(self):
        m = self.manager
        runtime.atomic_json(m.pending, {'action': 'rollback', 'version': '3.0.4.702'})
        with runtime.lock(m.state / 'backend.lock'):
            self.assertTrue(m.activate()['deferred'])
        self.assertTrue(m.activate()['changed'])
        self.assertEqual(m.target.resolve(), m.store / self.old)

    def test_failed_restore_does_not_leave_partial_user_directory(self):
        m = self.manager
        m.profile('3.0.4.702')['data_compatibility'] = 'legacy'
        m.request_rollback()
        copy_private = runtime.copy_private

        def partial(source, target):
            copy_private(source, target)
            if '-restore-' in target.name:
                raise OSError(errno.ENOSPC, 'synthetic disk full')

        with patch.object(runtime, 'copy_private', partial), self.assertRaises(OSError):
            m.activate()
        self.assertEqual(m.target.resolve(), m.store / self.new)
        self.assertEqual(self.user.read_text(), 'new')
        self.assertFalse(list(m.state.glob('.user-restore-*')))
        self.assertTrue(m.activate()['changed'])
        self.assertEqual(self.user.read_text(), 'old')

    def test_interrupted_data_exchange_can_be_recovered(self):
        m = self.manager
        m.profile('3.0.4.702')['data_compatibility'] = 'legacy'
        m.request_rollback()
        atomic = runtime.atomic_json

        def before_history(path, value):
            if path == m.history:
                raise Interrupted()
            atomic(path, value)

        with patch.object(runtime, 'atomic_json', before_history), self.assertRaises(Interrupted):
            m.activate()
        self.assertTrue(m.journal.exists())
        self.assertEqual(self.user.read_text(), 'old')
        m.recover()
        self.assertEqual(m.target.resolve(), m.store / self.new)
        self.assertEqual(self.user.read_text(), 'new')
        self.assertTrue(m.activate()['changed'])
        self.assertEqual(self.identity.read_text(), 'current')

    def test_automatic_stage_cannot_replace_manual_target(self):
        m = self.manager
        m.catalog['default'] = '3.0.5.709'
        m.request_rollback()
        m.activate()
        self.assertTrue(m.status()['update_available'])
        self.assertFalse(m.stage(automatic=True)['pending'])
        self.policy.unlink()
        self.prepare(self.old)
        self.assertEqual(m.stage(automatic=True)['pending']['generation'], self.old)
