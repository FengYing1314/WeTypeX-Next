#!/usr/bin/env python3
"""使用合成发布列表检查适配层更新，测试期间不访问网络。"""
import hashlib
import html
import json
import os
import sys
import tempfile
import unittest
from types import ModuleType, SimpleNamespace
from pathlib import Path
from unittest.mock import patch


SOURCE = Path(__file__).resolve().parents[1] / 'scripts/fcitx5-wetypex-update.py.in'


def updater_module(enabled, package_name='fcitx5-wetypex'):
    template = SOURCE.read_text(encoding='utf-8')
    source = (template.replace('@WETYPE_PACKAGE_UPDATES_VALUE@', str(enabled))
              .replace('@WETYPE_NATIVE_PACKAGE_NAME@', package_name))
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

    def test_assets_prefer_new_name_for_the_same_release(self):
        cases = (
            ('arch', 'x86_64', 'glibc 2.39', '-1.0.0.0-2-x86_64.pkg.tar.zst'),
            ('debian', 'x86_64', 'glibc 2.35', '_1.0.0.0-2_amd64.deb'),
            ('debian', 'aarch64', 'glibc 2.31', '-legacy_1.0.0.0-2_arm64.deb'),
            ('fedora', 'aarch64', 'glibc 2.39', '-1.0.0.0-2.aarch64.rpm'),
        )
        for family, arch, glibc, suffix in cases:
            with self.subTest(family=family, arch=arch, glibc=glibc), \
                    patch.object(updater.platform, 'machine', return_value=arch), \
                    patch.object(updater.os, 'confstr', return_value=glibc):
                old = {'name': 'fcitx5-wetypex' + suffix}
                new = {'name': 'fcitx5-wetypex-next' + suffix}
                wrong_revision = {'name': new['name'].replace('1.0.0.0-2', '1.0.0.0-3')}
                if arch == 'x86_64':
                    wrong_arch = {'name': new['name'].replace('x86_64', 'aarch64').replace('amd64', 'arm64')}
                else:
                    wrong_arch = {'name': new['name'].replace('aarch64', 'x86_64').replace('arm64', 'amd64')}
                self.assertEqual(updater.select_asset([wrong_revision, wrong_arch, old, new],
                                                       family, 'v1.0.0.0-2'), new)
                self.assertEqual(updater.select_asset([wrong_revision, wrong_arch, old],
                                                       family, 'v1.0.0.0-2'), old)

    def test_bridge_only_offers_a_newer_release_and_new_package_stays_on_its_name(self):
        new_updater = updater_module(True, 'fcitx5-wetypex-next')
        releases = [
            {'tag_name': 'v1.0.0.0-3', 'assets': [
                {'name': 'fcitx5-wetypex-1.0.0.0-3-x86_64.pkg.tar.zst'}, {'name': 'SHA256SUMS'}]},
            {'tag_name': 'v1.0.0.0-2', 'assets': [
                {'name': 'fcitx5-wetypex-next-1.0.0.0-2-x86_64.pkg.tar.zst'}, {'name': 'SHA256SUMS'}]},
        ]
        cases = (
            (updater, releases[1:], '1', 'available', '1.0.0.0-2'),
            (updater, releases[1:], '2', 'current', '1.0.0.0-2'),
            (updater, releases[1:], '3', 'current', '1.0.0.0-2'),
            (new_updater, releases, '2', 'current', '1.0.0.0-2'),
        )
        for module, published, revision, status, selected in cases:
            with self.subTest(package=module.PACKAGE_NAME, revision=revision), \
                    patch.object(module.platform, 'machine', return_value='x86_64'), \
                    patch.object(module, 'linux_family', return_value='arch'), \
                    patch.object(module, 'CURRENT_VERSION', '1.0.0.0'), \
                    patch.object(module, 'CURRENT_PACKAGE_RELEASE', revision), \
                    patch.object(module, 'request_bytes', return_value=json.dumps(published).encode()):
                result = module.check_only()
                self.assertEqual((result['status'], result['version']), (status, selected))

    def test_apt_reads_the_package_identity_matching_this_build(self):
        for name in ('fcitx5-wetypex', 'fcitx5-wetypex-next'):
            module = updater_module(True, name)
            with self.subTest(package=name), patch.object(module.shutil, 'which', return_value=True), \
                    patch.object(module.subprocess, 'run', side_effect=(
                        SimpleNamespace(returncode=0, stdout='install ok installed\t1.0.0.0-2'),
                        SimpleNamespace(returncode=0, stdout='  Candidate: 1.0.0.0-3\n'),
                        SimpleNamespace(returncode=0))) as run:
                result = module.apt_update_candidate()
                self.assertEqual((result['source'], result['package'], result['version']),
                                 ('apt', name, '1.0.0.0-3'))
                self.assertEqual(run.call_args_list[0].args[0][-1], name)
                self.assertEqual(run.call_args_list[1].args[0], ['apt-cache', 'policy', name])

    def test_verified_cache_of_either_package_name_can_be_retired(self):
        names = ('fcitx5-wetypex-1.0.0.0-2-x86_64.pkg.tar.zst',
                 'fcitx5-wetypex-next-legacy_1.0.0.0-2_arm64.deb',
                 'fcitx5-wetypex-next-1.0.0.0-2.aarch64.rpm')
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for name in names:
                with self.subTest(package=name):
                    package = root / name
                    data = b'verified package'
                    package.write_bytes(data)
                    state = dict(package=str(package), sha256=hashlib.sha256(data).hexdigest())
                    updater.retire_package(root, state, (1, 0, 0, 0, 2))
                    self.assertFalse(package.exists())

    def test_first_rename_on_arch_prompts_for_interactive_pacman(self):
        path = Path('/tmp/WeTypeX 更新/fcitx5-wetypex-next-1.0.0.0-2-x86_64.pkg.tar.zst')
        with patch.object(updater.shutil, 'which', side_effect=lambda name: '/usr/bin/' + name), \
                patch.object(updater.subprocess, 'run', return_value=SimpleNamespace(returncode=0)) as run, \
                patch.object(updater.subprocess, 'Popen') as install:
            self.assertTrue(updater.notify_and_offer_install(path, '1.0.0.0-2', 'arch'))
            run.assert_called_once()
            message = html.unescape(run.call_args.args[0][-1])
            self.assertIn(f"sudo pacman -U '{path}'", message)
            self.assertIn('确认替换旧软件包', message)
            self.assertIn('重启 Fcitx5', message)
            install.assert_not_called()

    def test_first_rename_deb_or_rpm_can_install_after_confirmation(self):
        cases = (('debian', 'fcitx5-wetypex-next_1.0.0.0-2_amd64.deb', 'apt-get'),
                 ('fedora', 'fcitx5-wetypex-next-1.0.0.0-2.x86_64.rpm', 'dnf'))
        for family, name, manager in cases:
            with self.subTest(family=family), \
                    patch.object(updater.shutil, 'which', side_effect=lambda name: '/usr/bin/' + name), \
                    patch.object(updater.subprocess, 'run', side_effect=(
                        SimpleNamespace(returncode=0, stdout=b'--action', stderr=b''),
                        SimpleNamespace(returncode=0, stdout='install'))) as run, \
                    patch.object(updater.subprocess, 'Popen') as install:
                path = Path('/tmp') / name
                self.assertTrue(updater.notify_and_offer_install(path, '1.0.0.0-2', family))
                self.assertIn('重启 Fcitx5', run.call_args.args[0][-1])
                self.assertEqual(install.call_args.args[0],
                                 ['/usr/bin/pkexec', '/usr/bin/' + manager, 'install', '-y', str(path)])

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
