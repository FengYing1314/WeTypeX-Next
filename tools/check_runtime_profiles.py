#!/usr/bin/env python3
"""在一次性目录里验证高于默认版本的可选核心、真实数据迁移和回退。"""
import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile
import time


def rollback(run, expected):
    # 语音服务确认退出时可能还占用运行时锁。只续办同一个回退请求，避免再次回退切回新版。
    result = json.loads(run('setup', '--rollback'))
    deadline = time.monotonic() + 8
    while result.get('deferred'):
        pending = result['pending']
        if (pending.get('action') != 'rollback' or pending.get('version') != expected
                or pending.get('error') or time.monotonic() >= deadline):
            raise RuntimeError(f"回退未完成，阻塞项为 {result.get('blocked_on')}")
        time.sleep(.1)
        result = json.loads(run('setup', '--activate-pending'))
    status = json.loads(run('setup', '--status'))
    if status['current'] != expected or status['pending']:
        raise RuntimeError('未能恢复原核心')


def check(prefix, cache, root):
    catalog = json.loads((prefix / 'share/fcitx5-wetypex/runtime-profiles.json').read_text())
    default = catalog['default']
    versions = [value for value in catalog['profiles']
                if tuple(map(int, value.split('.'))) > tuple(map(int, default.split('.')))]
    if not versions:
        return
    env = dict(PATH=os.environ['PATH'], HOME=str(root), XDG_DATA_HOME=str(root / 'data'),
               XDG_CONFIG_HOME=str(root / 'config'), XDG_CACHE_HOME=str(root / 'cache'),
               WETYPE_RUNTIME_CACHE=str(cache), WETYPE_KEEP_ARCHIVES='1')
    config = root / 'config/fcitx5/wetypex.json'
    config.parent.mkdir(parents=True)
    config.write_text(json.dumps(dict(auto_update=False, voice_provider='original',
                                      voice_copy_to_clipboard=False)))
    speech = root / 'speech.wav'
    subprocess.run(['espeak-ng', '-v', 'en-us', '-s', '135', '-w', speech,
                    'Hello, this is a voice input compatibility check. One two three.'],
                   env=env, check=True)

    def run(tool, *args, payload=None):
        return subprocess.run([prefix / 'bin' / ('fcitx5-wetypex-' + tool), *args],
                              input=payload, env=env, stdout=subprocess.PIPE,
                              check=True, timeout=2100 if tool == 'setup' else 120).stdout

    def install(version):
        run('setup', '--update', '--version', version, '--download', '--accept-upstream-license')
        status = json.loads(run('setup', '--check', '--transport'))
        if (status['current'] != version or status['default'] != default or status['pending']
                or status['update_available'] or not status['core_ready'] or not status['transport_checked']):
            raise RuntimeError('运行时未切换到待测版本或自检失败')

    def phrases(operation='hotword_list', **fields):
        request = dict(op=operation, session=1, epoch=1, seq=1, **fields)
        reply = run('backend', payload=json.dumps(request).encode() + b'\n')
        return {row['id']: row for row in json.loads(reply.splitlines()[-1])['hotwords']}

    install(default)
    before = phrases('hotword_set', key='compat', words='常用语迁移测试')
    if not any(row['words'] == '常用语迁移测试' for row in before.values()):
        raise RuntimeError('无法写入测试常用语')
    for version in versions:
        print(f'验证 {default} → {version} → {default}', flush=True)
        install(version)
        if phrases() != before:
            raise RuntimeError('升级后常用语发生变化')
        added = phrases('hotword_set', key='newer', words='新版词条' + version)
        if added == before:
            raise RuntimeError('新版未写入测试常用语')
        if not json.loads(run('account', 'pairing-code'))['ok']:
            raise RuntimeError('匿名配对码请求失败')
        try:
            result = json.loads(run('voice', 'transcribe', speech, '--realtime'))
            if not result['ok'] or not result['text'].strip():
                raise RuntimeError('原版语音识别失败')
        finally:
            run('voice', 'shutdown')
        rollback(run, default)
        profiles = catalog['profiles']
        if profiles[version]['data_compatibility'] == profiles[default]['data_compatibility']:
            before = added
        if phrases() != before:
            raise RuntimeError('回退后常用语发生变化')
        if any((root / 'data/fcitx5-wetypex').rglob('.*-restore-*')):
            raise RuntimeError('回退完成后仍有临时数据目录')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('prefix', type=Path)
    parser.add_argument('--cache', type=Path)
    parser.add_argument('--accept-upstream-license', action='store_true', required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='wetypex-profiles-') as directory:
        check(args.prefix.resolve(), args.cache or Path(directory) / 'archives', Path(directory))
