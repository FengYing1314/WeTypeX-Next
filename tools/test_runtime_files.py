"""用临时用户目录检查资源修复、链接和运行时文件操作。"""
import errno
import hashlib
import io
import json
import shutil
import subprocess
import zipfile
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

SCRIPTS = Path(__file__).resolve().parents[1] / 'scripts'
with patch.object(sys, 'path', [str(SCRIPTS), *sys.path]):
    import setup_runtime
    import runtime_files
    import runtime_manager as runtime
    import wechat_emoticons


class FileTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.data = Path(temp.name) / 'user'
        self.data.mkdir()
        env = patch.dict(os.environ, {'HOME': temp.name, 'XDG_DATA_HOME': str(self.data)}, clear=True)
        env.start()
        self.addCleanup(env.stop)
        self.manager = runtime.RuntimeManager(self.data, self.data / 'fcitx5-wetypex/runtime',
                                              lambda *args: (True, ''), None, None)
        self.manager.store.mkdir(parents=True)

    def test_empty_overrides_keep_user_data_in_the_default_locations(self):
        with patch.dict(os.environ, WETYPE_STATE_DIR='', WETYPE_ACCOUNT_STATE_DIR='',
                        WETYPE_RUNTIME_CACHE='', XDG_CACHE_HOME=''):
            manager = runtime.RuntimeManager(self.data, self.manager.target, None, None, None)
            self.assertEqual(manager.state, self.manager.state)
            self.assertEqual(manager.account, self.manager.account)
            self.assertEqual(manager.cache, self.manager.cache)

    def test_font_tool_help_and_untrusted_archive(self):
        tool = SCRIPTS / 'wechat_emoticons.py'
        help_result = subprocess.run([sys.executable, tool, '--help'], capture_output=True, timeout=10)
        self.assertEqual(help_result.returncode, 0, help_result.stderr)
        self.assertIn(b'--archive', help_result.stdout)
        archive = self.data / 'invalid.zip'
        archive.write_bytes(b'fixture')
        result = subprocess.run([sys.executable, tool, '--archive', archive], capture_output=True, timeout=10)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn(b'SHA-256 mismatch', result.stderr)
        self.assertFalse((self.data / 'fonts').exists())

    def test_standalone_font_uses_default_profiles_assets_archive(self):
        from PIL import Image
        from fontTools.ttLib import TTFont

        share = self.data.parent / 'support'
        share.mkdir()
        for name in ('runtime_manager.py', 'runtime_catalog.py', 'runtime_files.py', 'wechat_emoticons.py'):
            shutil.copy(SCRIPTS / name, share)
        picture = io.BytesIO()
        Image.new('RGBA', (8, 8), 'orange').save(picture, 'PNG')
        archive = self.data / 'fixture.zip'
        with zipfile.ZipFile(archive, 'w') as output:
            output.writestr(wechat_emoticons.ARCHIVE_PREFIX + 'test.png', picture.getvalue())
        (share / 'wechat-emoticons.json').write_text(json.dumps(dict(
            version=1, font_family=wechat_emoticons.FAMILY, entries=[dict(codepoint=0xe001, asset='test.png')])))
        (share / 'runtime-profiles.json').write_text(json.dumps(dict(
            schema=1, default='new', profiles=dict(new=dict(assets_archive='shared')),
            archives=dict(new=dict(sha256='0' * 64),
                          shared=dict(sha256=hashlib.sha256(archive.read_bytes()).hexdigest())))))
        # 禁止调用系统 fc-cache，所有写入留在测试用户下。
        result = subprocess.run([sys.executable, share / 'wechat_emoticons.py', '--archive', archive],
                                env=dict(os.environ, PATH=str(share)), capture_output=True, timeout=15)
        self.assertEqual(result.returncode, 0, result.stderr)
        with TTFont(self.data / runtime.FONT_ASSET) as font:
            self.assertIn(0xe001, font.getBestCmap())
            self.assertIn(32, font['sbix'].strikes)

    def test_icons_only_fills_missing_theme_assets(self):
        package = self.data.parent / 'share'
        source = package / 'fcitx5/themes/wetypex-light'
        source.mkdir(parents=True)
        (source / 'theme.conf').write_bytes(b'package')
        (source / 'panel.svg').write_bytes(b'panel')
        (source / 'panel.svg').chmod(0o444)
        target = self.data / 'fcitx5/themes/wetypex-light'
        target.mkdir(parents=True)
        (target / 'theme.conf').write_bytes(b'custom')
        (target / 'prev.svg').write_bytes(b'custom arrow')
        external = self.data / 'external'
        external.mkdir()
        (target.parent / 'wetypex-dark').symlink_to(external)
        with patch.object(setup_runtime, '__file__', str(package / 'fcitx5-wetypex/setup_runtime.py')), \
                patch.object(setup_runtime.zipfile, 'ZipFile') as archive, \
                patch.dict(sys.modules, wechat_emoticons=None), patch('builtins.print'):
            archive.return_value.__enter__.return_value.read.return_value = b'icon'
            setup_runtime.install_ui_resources('synthetic', self.data)
        self.assertEqual((target / 'theme.conf').read_bytes(), b'custom')
        self.assertEqual((target / 'prev.svg').read_bytes(), b'custom arrow')
        self.assertEqual((target / 'next.svg').read_bytes(), b'icon')
        self.assertEqual((target / 'panel.svg').read_bytes(), b'panel')
        self.assertTrue((target / 'panel.svg').stat().st_mode & 0o200)
        self.assertFalse(list(external.iterdir()))

    def test_legacy_exchange_fallback_survives_interrupted_second_rename(self):
        old = self.data / 'old'
        old.mkdir()
        (old / 'content').write_bytes(b'legacy')
        new = self.data / 'new'
        new.mkdir()
        backup = self.manager.store / 'asset'
        with patch.object(runtime_files, 'exchange', side_effect=OSError(errno.ENOSYS, 'renameat2')), \
                patch.object(runtime_files, 'replace_link', side_effect=OSError(errno.ENOSPC, 'full')), \
                self.assertRaises(OSError):
            runtime.point(old, new, backup)
        self.assertFalse(old.exists())
        runtime_files.restore_asset_link(old, new, backup, None)
        self.assertEqual((old / 'content').read_bytes(), b'legacy')
        self.assertFalse(backup.exists())

    @patch('subprocess.run')
    def test_font_follows_runtime_in_redirected_parent(self, run):
        manager = self.manager
        fonts = self.data.parent / 'redirected' / 'extra' / 'fonts'
        fonts.mkdir(parents=True)
        (self.data / 'fonts').symlink_to(fonts)
        current = self.data / runtime.FONT_ASSET
        source = manager.target / 'assets' / runtime.FONT_ASSET
        for name in ('before', 'after'):
            generation = manager.store / name
            font = generation / 'assets' / runtime.FONT_ASSET
            font.parent.mkdir(parents=True)
            font.write_text(name)
            runtime.point(manager.target, generation)
            if name == 'before':
                self.assertEqual(manager.register_font(source), [])
            self.assertTrue(current.samefile(font))
            self.assertEqual(current.read_text(), name)
        run.assert_called_once()

    def test_no_partial_snapshot_after_disk_full(self):
        manager = self.manager
        for key in ('user', 'user_dict'):
            source = manager.roots[key]
            source.mkdir(parents=True)
            (source / 'content').write_text('example')
        unknown = manager.store / ('data-' + '0' * 32)
        unknown.mkdir()
        retained = manager.store / ('data-' + '1' * 32)
        manager.snapshot(retained)
        runtime.atomic_json(manager.history, {'snapshot': retained.name})
        target = manager.store / ('data-' + '2' * 32)
        copy = runtime.copy_private

        def fail(source, path):
            if path.name == 'user_dict':
                raise OSError(errno.ENOSPC, 'synthetic disk full')
            copy(source, path)

        with patch.object(runtime, 'copy_private', side_effect=fail), self.assertRaises(OSError):
            manager.snapshot(target)
        self.assertEqual(set(manager.store.iterdir()), {unknown, retained})
        self.assertTrue((manager.roots['user'] / 'content').is_file())
        # 模拟硬中断，未运行 Python 清理逻辑。
        with patch.object(runtime, 'copy_private', side_effect=KeyboardInterrupt), \
                self.assertRaises(KeyboardInterrupt):
            manager.snapshot(target)
        self.assertFalse(target.exists())
        result = manager.cleanup()
        self.assertEqual(result['removed_generations'], [manager.quarantine_prefix + target.name])
        self.assertEqual(set(manager.store.iterdir()), {unknown, retained})
