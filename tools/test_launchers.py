"""验证真实工具入口和模拟沙盒的交界，所有操作只使用临时用户目录。"""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

SCRIPTS = Path(__file__).resolve().parents[1] / 'scripts'
with patch.object(sys, 'path', [str(SCRIPTS), *sys.path]):
    import account
    import engine_sandbox
    import flatpak_sandbox

SANDBOX = r'''#!/usr/bin/env python3
import json
import os
from pathlib import Path
import sys
args = sys.argv
assert args[1] == "--args" and not any("fixture-" in arg for arg in args)
with os.fdopen(int(args[2]), 'rb') as stream:
    data = stream.read().rstrip(b'\0').decode().split('\0')
assert all(op == '--setenv' for op in data[::3])
private = dict(zip(data[1::3], data[2::3]))
assert "WETYPE_NETWORK_LIVE" in args
work = Path(args[args.index("--bind") + 1])
if args[-1] == "llm-service":
    assert private["WETYPE_CORE_DEVICE_CODE"] == "fixture-device"
    assert sys.stdin.buffer.read() == b"fixture-question"
    print("<!DOCTYPE html>partial\n<!DOCTYPE html>complete\nLLM_RESULT")
elif args[-1] == "business-service":
    if "WETYPE_SEND_CLIPBOARD" in private:
        assert private["WETYPE_SEND_CLIPBOARD"] == "fixture-text\n"
        print(json.dumps(dict(pairing_error=0, response_error_code=0, clipboard_version=4)))
    elif "WETYPE_PAIRING_STATUS_CODE" in private:
        assert private["WETYPE_PAIRING_STATUS_CODE"] == "000000"
        print(json.dumps(dict(pairing_error=0, status=0)))
    elif "WETYPE_GROUP_INFO" in private:
        print(json.dumps(dict(pairing_error=0, response_error_code=0, group_id=8, func_switch=7)))
    elif "WETYPE_SEND_CLIPBOARD_IMAGE" in private:
        assert (work / "business/clipboard-upload.bin").read_bytes() == b"fixture-image"
        print(json.dumps(dict(pairing_error=0, response_error_code=0, clipboard_version=5)))
    else:
        sys.exit(3)
else:
    sys.exit(4)
'''


class LauncherTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.home = Path(tmp.name)
        self.root = self.home / "data/fcitx5-wetypex"
        self.config = self.home / "config/fcitx5/wetypex.json"
        self.config.parent.mkdir(parents=True)
        self.account = self.root / "account"
        self.account.mkdir(parents=True)
        (self.account / 'identity.json').write_bytes(b'{"uin":1,"device_code":"fixture-device"}')
        (self.root / 'runtime').mkdir()
        (self.root / 'runtime/manifest.txt').touch()
        sandbox = self.home / 'sandbox'
        sandbox.write_text(SANDBOX)
        sandbox.chmod(0o700)
        self.env = dict(PATH=os.environ['PATH'], HOME=str(self.home), XDG_CONFIG_HOME=str(self.home / 'config'),
                        XDG_DATA_HOME=str(self.home / 'data'), WETYPE_SANDBOX=str(sandbox))
        share = self.home / "share/fcitx5-wetypex"
        share.mkdir(parents=True)
        for name in ('account', 'ai_request', 'engine_sandbox', 'preferences'):
            shutil.copy(SCRIPTS / (name + '.py'), share)
        shutil.copy(SCRIPTS / 'runtime_lease.sh.in', share / 'runtime-lease.sh')
        for command in ('account', 'ai'):
            template = (SCRIPTS / f'fcitx5-wetypex-{command}.sh.in').read_text()
            (self.home / command).write_text(template.replace('@CMAKE_INSTALL_FULL_DATADIR@', str(share.parent)))

    def invoke(self, command, *args, data=b'', ok=True):
        result = subprocess.run(['sh', str(self.home / command), *args], env=self.env, input=data,
                                capture_output=True, timeout=10)
        self.assertEqual(result.returncode == 0, ok)
        return json.loads(result.stdout) if result.stdout else {}

    def test_private_account_commands_and_legacy_cli(self):
        response = self.invoke('account', '--stdin', data=json.dumps(
            ['send-clipboard', '8', 'fixture-text\n']).encode())
        self.assertEqual(response['version'], 4)
        self.assertTrue(self.invoke('account', '--stdin',
                                    data=b'["pairing-status","000000"]')['ok'])
        self.assertEqual(self.invoke('account', 'group-info')['func_switch'], 7)
        sample = self.home / 'image'
        sample.write_bytes(b'fixture-image')
        self.assertEqual(self.invoke('account', 'send-image', '8', str(sample))['version'], 5)
        self.assertFalse((self.account / "business/clipboard-upload.bin").exists())
        self.invoke('account', 'set-functions', '8', str(2**64), ok=False)
        self.assertEqual((self.account / 'last-network.log').stat().st_mode & 0o777, 0o600)

    def test_ai_fetch_and_standalone(self):
        target = self.home / "answer"
        self.invoke('ai', '--fetch', str(target), '--stdin', data=b'fixture-question')
        self.assertEqual(target.read_bytes(), b'<!DOCTYPE html>complete')
        self.assertEqual(target.stat().st_mode & 0o777, 0o600)
        target.unlink()
        self.config.write_bytes(b'{"standalone":1}')
        self.invoke('ai', '--fetch', str(target), '--stdin', data=b'fixture-question', ok=False)
        self.assertFalse(target.exists())
        self.assertFalse(self.invoke('account', 'group-info', ok=False)['ok'])
        self.assertFalse((self.account / "last-network.log").exists())

    def test_private_arguments_when_memfd_is_unavailable(self):
        with patch.object(os, 'memfd_create', create=True, side_effect=PermissionError), \
             engine_sandbox.private_args(['bwrap', 'engine'], {'PRIVATE': 'fixture-值'}) as (args, fds):
            self.assertEqual(args, ['bwrap', '--args', str(fds[0]), 'engine'])
            self.assertEqual(os.read(fds[0], 128), '--setenv\0PRIVATE\0fixture-值\0'.encode())
            self.assertEqual(os.fstat(fds[0]).st_nlink, 0)

    @unittest.skipUnless(hasattr(os, 'memfd_create'), '需要 Flatpak 使用的匿名描述符')
    def test_flatpak_private_environment_and_offline_child(self):
        support, work = self.home / 'support', self.home / 'work'
        support.mkdir()
        work.mkdir()
        command = engine_sandbox.engine('launcher', self.root / 'runtime', support, work, parent=False)
        command.extend(['/support/wetypex-engine-host', '/input', 'serve'])

        def inspect_launch(executable, args, env):
            self.assertEqual(executable, '/usr/bin/flatpak-spawn')
            self.assertIn('--no-network', args)
            self.assertIn('--sandbox', args)
            self.assertEqual(args[-3], str(support / 'wetypex-engine-host'))
            self.assertFalse(any('fixture-' in arg for arg in args))
            self.assertNotIn('WETYPE_CORE_DEVICE_CODE', env)
            fd = int(next(x.split('=', 1)[1] for x in args if x.startswith('--env-fd=')))
            with os.fdopen(fd, 'rb') as stream:
                block = stream.read().split(b'\0')
            self.assertIn(b'WETYPE_CORE_DEVICE_CODE=fixture-device', block)
            self.assertIn(os.fsencode('HOME=' + str(work)), block)

        with engine_sandbox.private_args(command, {'WETYPE_CORE_DEVICE_CODE': 'fixture-device'}) as (args, fds), \
             patch.object(Path, 'is_file', return_value=True), patch.object(Path, 'is_socket', return_value=True), \
             patch.object(Path, 'iterdir', return_value=()), patch.object(os, 'chdir'), \
             patch.object(os, 'execve', side_effect=inspect_launch) as launch:
            # 模拟子进程只关闭自己的文件描述符，禁止触及测试进程的套接字和目录。
            flatpak_sandbox.main(['--args', str(os.dup(fds[0])), *args[3:]])
            launch.assert_called_once()

    def test_network_is_opt_in(self):
        for online in (True, False):
            args = engine_sandbox.engine('test', '/runtime', '/support', '/work', network=online)
            self.assertEqual('--unshare-net' in args, not online)
            self.assertEqual('WETYPE_NETWORK_LIVE' in args, online)
            self.assertEqual('/etc/resolv.conf' in args, online)
        with account.operation(['set-functions', '8', str(2**63)], self.root) as private:
            self.assertEqual(private['WETYPE_SET_FUNCTIONS'], str(2**63))
