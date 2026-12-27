"""在不访问外部服务的情况下验证软件源发布条件和 AUR 模板。"""
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent))
import prepare_distribution as dist


class DistributionTests(unittest.TestCase):
    tag = 'v3.0.4.702-10'

    def setUp(self):
        self.release = dict(tag_name=self.tag, draft=False, prerelease=False,
                            assets=[dict(name=name, size=1, state='uploaded')
                                    for name in dist.release_files(self.tag)])
        self.releases = [self.release]
        mock = patch.object(dist, 'pages', return_value=self.releases)
        mock.start()
        self.addCleanup(mock.stop)

    def test_block_drafts_prereleases_and_incomplete_uploads(self):
        for flag in ('draft', 'prerelease'):
            self.release[flag] = True
            with self.assertRaises(ValueError):
                dist.select_release(self.tag)
            self.release[flag] = False
        self.release['assets'][0]['state'] = 'starter'
        with self.assertRaises(ValueError):
            dist.select_release(self.tag)
        self.release['assets'].pop(0)
        with self.assertRaises(ValueError):
            dist.select_release(self.tag)

    def test_never_downgrade_on_rerun(self):
        self.releases.extend([dict(self.release, tag_name='v3.0.4.702-9'),
                              dict(self.release, tag_name='v3.0.5.709-1', prerelease=True)])
        self.assertIs(dist.select_release(self.tag), self.release)
        self.releases.append(dict(self.release, tag_name='v3.0.4.702-11'))
        self.assertIsNone(dist.select_release(self.tag))

    def test_binary_package_sources(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / 'aur'
            manifest = {f'fcitx5-wetypex-3.0.4.702-10-{arch}.pkg.tar.zst': str(i) * 64
                        for i, arch in enumerate(dist.ARCHES)}
            dist.render_aur(out, self.tag, manifest)
            text = (out / 'PKGBUILD').read_text()
            self.assertIn('pkgname=fcitx5-wetypex-next-bin', text)
            self.assertIn('pkgver=3.0.4.702\npkgrel=10\n', text)
            self.assertNotIn('SKIP', text)
            for i, arch in enumerate(dist.ARCHES):
                self.assertIn(f"sha256sums_{arch}=('{str(i) * 64}')", text)
            self.assertTrue((out / 'fcitx5-wetypex.install').is_file())

    def test_never_render_aur_with_corrupt_assets(self):
        hashes = {name: '0' * 64 for name in dist.release_files(self.tag)}
        with tempfile.TemporaryDirectory() as tmp, patch.object(dist, 'target_commit'), \
                patch.object(dist, 'remote_manifest', return_value=hashes), \
                patch.object(dist, 'read_asset', return_value=b'corrupt'):
            with self.assertRaisesRegex(ValueError, 'checksum mismatch'):
                dist.prepare(self.tag, Path(tmp))
            self.assertFalse((Path(tmp) / 'aur').exists())
