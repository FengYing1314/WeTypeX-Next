"""用临时用户目录检查资源修复、链接和运行时文件操作。"""
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

SCRIPTS = Path(__file__).resolve().parents[1] / 'scripts'
with patch.object(sys, 'path', [str(SCRIPTS), *sys.path]):
    import setup_runtime


class FileTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.data = Path(temp.name) / 'user'
        self.data.mkdir()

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
