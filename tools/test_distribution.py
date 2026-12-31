"""在不访问外部服务的情况下验证软件源发布条件和 AUR 模板。"""
import base64
import hashlib
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent))
import prepare_distribution as dist
import publish_release as publisher


class DistributionTests(unittest.TestCase):
    tag = 'v3.0.4.702-10'
    package_name = 'fcitx5-wetypex-next'

    def setUp(self):
        self.release = dict(tag_name=self.tag, draft=False, prerelease=False,
                            assets=[dict(name=name, size=1, state='uploaded')
                                    for name in dist.release_files(self.tag, self.package_name)])
        self.releases = [self.release]
        mock = patch.object(dist, 'pages', return_value=self.releases)
        mock.start()
        self.addCleanup(mock.stop)

    @unittest.skipUnless(shutil.which('zstd'), '便携包需要 zstd')
    def test_portable_archive_matches_release_file_set(self):
        project = Path(__file__).resolve().parents[1]
        for arch in ('x86_64', 'aarch64', 'arm64'):
            with self.subTest(arch=arch), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                (root / 'CMakeLists.txt').write_text('project(fcitx5-wetypex VERSION 3.0.4.702 LANGUAGES C CXX)\n')
                packaging = root / 'packaging'
                packaging.mkdir()
                (packaging / 'PKGBUILD.in').write_text('pkgrel=10\n')
                for script in (project / 'packaging').glob('*.sh'):
                    shutil.copy(script, packaging)
                # 不运行宿主上的编译、makepkg 或容器，仍执行归档和校验清单流程。
                (packaging / 'stage.sh').write_text('#!/bin/sh\necho fixture > "$1/item"\n')
                (packaging / 'stage.sh').chmod(0o755)
                binary = root / 'bin'
                binary.mkdir()
                for tool in ('bash', 'dirname', 'sed', 'head', 'mkdir', 'find', 'rm',
                             'cut', 'sha256sum', 'sort', 'basename', 'tar', 'zstd'):
                    (binary / tool).symlink_to(shutil.which(tool))
                (binary / 'uname').write_text(f'#!/bin/sh\necho {arch}\n')
                (binary / 'uname').chmod(0o755)
                subprocess.run(['bash', packaging / 'build-packages.sh'], env={'PATH': str(binary)},
                               check=True, capture_output=True, timeout=10)
                [archive] = (root / 'dist').glob('*.tar.zst')
                self.assertIn(archive.name, dist.release_files(self.tag, self.package_name))
                payload = subprocess.check_output(['tar', '--zstd', '-xOf', archive, './item'], timeout=10)
                self.assertEqual(payload, b'fixture\n')
                self.assertTrue(archive.name.endswith(
                    '-linux-x86_64.tar.zst' if arch == 'x86_64' else '-linux-aarch64.tar.zst'))
                self.assertEqual((root / 'dist/SHA256SUMS').read_text(),
                                 f'{hashlib.sha256(archive.read_bytes()).hexdigest()}  {archive.name}\n')

    def test_block_drafts_prereleases_and_incomplete_uploads(self):
        for flag in ('draft', 'prerelease'):
            self.release[flag] = True
            with self.assertRaises(ValueError):
                dist.select_release(self.tag, self.package_name)
            self.release[flag] = False
        self.release['assets'][0]['state'] = 'starter'
        with self.assertRaises(ValueError):
            dist.select_release(self.tag, self.package_name)
        self.release['assets'].pop(0)
        with self.assertRaises(ValueError):
            dist.select_release(self.tag, self.package_name)

    def test_never_downgrade_on_rerun(self):
        self.releases.extend([dict(self.release, tag_name='v3.0.4.702-9'),
                              dict(self.release, tag_name='v3.0.5.709-1', prerelease=True)])
        self.assertIs(dist.select_release(self.tag, self.package_name), self.release)
        self.releases.append(dict(self.release, tag_name='v3.0.4.702-11'))
        self.assertIsNone(dist.select_release(self.tag, self.package_name))

    def test_release_source_controls_public_artifact_names(self):
        commit = 'a' * 40
        for package_name, revision in (('fcitx5-wetypex', 3), ('fcitx5-wetypex-next', 4)):
            tag = f'v3.0.4.702-{revision}'
            responses = {
                '/git/ref/tags/' + tag: {'object': {'sha': commit, 'type': 'commit'}},
                '/git/ref/heads/main': {'object': {'sha': commit}},
                '/compare/' + commit + '...' + commit: {'status': 'identical'},
                '/contents/CMakeLists.txt?ref=' + commit: {
                    'content': base64.b64encode(b'project(fcitx5-wetypex VERSION 3.0.4.702)\n')
                },
                '/contents/packaging/PKGBUILD.in?ref=' + commit: {
                    'content': base64.b64encode(f'pkgname={package_name}\npkgrel={revision}\n'.encode())
                },
            }
            with self.subTest(package_name=package_name), patch.object(publisher, 'get', responses.__getitem__):
                source, name = publisher.release_source(tag)
                self.assertEqual((source, name), (commit, package_name))
                required = dist.release_files(tag, name)
                self.assertEqual(len(required), 12)
                self.assertIn(f'{name}-{tag[1:]}-aarch64.pkg.tar.zst', required)
                self.assertIn(f'{name}_{tag[1:]}_amd64.deb', required)
                self.assertIn(f'{name}-legacy_{tag[1:]}_arm64.deb', required)
                self.assertIn(f'{name}-{tag[1:]}.x86_64.rpm', required)
                self.assertIn('fcitx5-wetypex-3.0.4.702.tar.gz', required)
                self.assertIn(f'fcitx5-wetypex-{tag[1:]}-linux-aarch64.tar.zst', required)
                other_name = 'fcitx5-wetypex' if name.endswith('-next') else 'fcitx5-wetypex-next'
                manifest = ''.join(f'{"0" * 64}  {file}\n' for file in sorted(required - {'SHA256SUMS'}))
                self.assertEqual(publisher.checksums(manifest.encode(), required).keys(), required - {'SHA256SUMS'})
                with self.assertRaisesRegex(ValueError, 'wrong artifact set'):
                    publisher.checksums(manifest.encode(), dist.release_files(tag, other_name))

    def test_binary_package_sources(self):
        for package_name in ('fcitx5-wetypex', self.package_name):
            with self.subTest(package_name=package_name), tempfile.TemporaryDirectory() as tmp:
                out = Path(tmp) / 'aur'
                manifest = {f'{package_name}-{self.tag[1:]}-{arch}.pkg.tar.zst': str(i) * 64
                            for i, arch in enumerate(dist.ARCHES)}
                dist.render_aur(out, self.tag, package_name, manifest)
                recipe = (out / 'PKGBUILD').read_text()
                self.assertIn('pkgname=fcitx5-wetypex-next-bin', recipe)
                self.assertIn('pkgver=3.0.4.702\npkgrel=10\n', recipe)
                self.assertIn('_native_package=' + package_name + '\n', recipe)
                self.assertNotIn('SKIP', recipe)
                for i, arch in enumerate(dist.ARCHES):
                    self.assertIn(f"sha256sums_{arch}=('{str(i) * 64}')", recipe)
                self.assertTrue((out / 'fcitx5-wetypex.install').is_file())

    def test_never_render_aur_with_corrupt_assets(self):
        hashes = {name: '0' * 64 for name in dist.release_files(self.tag, self.package_name)}
        with tempfile.TemporaryDirectory() as tmp, \
                patch.object(dist, 'release_source', return_value=('a' * 40, self.package_name)), \
                patch.object(dist, 'remote_manifest', return_value=hashes), \
                patch.object(dist, 'read_asset', return_value=b'corrupt'):
            with self.assertRaisesRegex(ValueError, 'checksum mismatch'):
                dist.prepare(self.tag, Path(tmp))
            self.assertFalse((Path(tmp) / 'aur').exists())
