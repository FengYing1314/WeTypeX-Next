"""验证离线模型自身和共享组件的缓存归属，不下载或加载真实模型。"""
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

SCRIPTS = Path(__file__).resolve().parents[1] / 'scripts'
with patch.object(sys, 'path', [str(SCRIPTS), *sys.path]):
    import optional_voice as models


class ModelProgressTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        paths = patch.multiple(models, ROOT=self.root / 'models', CACHE=self.root / 'cache', ARCH='x86_64')
        paths.start()
        self.addCleanup(paths.stop)

    @staticmethod
    def partial(name, spec):
        directory = models.CACHE / name
        directory.mkdir(parents=True, exist_ok=True)
        (directory / (spec['sha256'] + '.part')).write_bytes(bytes(1024))

    def test_runtime_cannot_authorize_unrelated_model(self):
        self.partial('runtime', models.runtime_profile())
        for name in models.CATALOG['models']:
            with self.subTest(name=name):
                status = models.status(name)
                self.assertEqual(status['runtime_downloaded_bytes'], 1024)
                self.assertEqual(status['downloaded_bytes'], 0)
                self.assertFalse(status['removable'])
                with self.assertRaisesRegex(RuntimeError, '确认'):
                    models.install(name)

    def test_only_current_model_and_revision_count_as_resumable(self):
        self.partial('qwen3', models.profile('qwen3'))
        self.partial('qwen3', {'sha256': '0' * 64})
        self.partial('xasr', next(iter(models.profile('xasr')['files'].values())))
        for name in ('qwen3', 'xasr'):
            status = models.status(name)
            self.assertEqual(status['downloaded_bytes'], 1024)
            self.assertTrue(status['removable'])
            self.assertEqual(status['runtime_downloaded_bytes'], 0)
        self.assertEqual(models.status('firered')['downloaded_bytes'], 0)
