"""Forward device-group snapshots to the running original input core."""
import fcntl
import json
import os
import socket
import time

import preferences


def clipboard_generation(state):
    """同一把锁记录本机剪贴板开关变更，避免漏掉两次轮询间的暂停。"""
    try:
        with (state / 'functions.lock').open('rb') as lock:
            fcntl.flock(lock, fcntl.LOCK_SH | fcntl.LOCK_NB)
            return lock.read(64).decode('ascii')
    except FileNotFoundError:
        return ''
    except (OSError, UnicodeError):
        # 正在修改开关或暂时读不到时，跳过本轮剪贴板收发。
        return None


def request_group_sync(state, group, timeout=10):
    if preferences.offline():
        raise ValueError('单机模式已开启或偏好不可读，无法请求同步')

    def number(name):
        try:
            value = int(group.get(name, 0))
        except (TypeError, ValueError) as error:
            raise ValueError('设备组同步状态无效') from error
        if not 0 <= value < 2**63:
            raise ValueError('设备组同步状态无效')
        return value

    group_id = number('group_id')
    request = {'session': 1, 'seq': time.time_ns(), 'epoch': 1,
               'op': 'group_sync', 'group_id': group_id,
               'func_switch': number('func_switch') if group_id else 0,
               'hotword_version': number('hotword_version') if group_id else 0}
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as client:
        client.settimeout(timeout)
        directory = os.open(state, os.O_RDONLY | os.O_DIRECTORY)
        try:
            # State roots can exceed AF_UNIX's pathname limit.
            client.connect('/proc/self/fd/{}/control.sock'.format(directory))
        finally:
            os.close(directory)
        client.sendall(json.dumps(request).encode() + b'\n')
        reply = bytearray()
        while b'\n' not in reply:
            chunk = client.recv(4096)
            if not chunk or len(reply) + len(chunk) > 65536:
                raise ValueError('输入核心返回了无效同步响应')
            reply.extend(chunk)
    response = json.loads(reply.split(b'\n', 1)[0])
    if (not isinstance(response, dict) or
            response.get('seq') != request['seq'] or
            response.get('session') != request['session']):
        raise ValueError('输入核心返回了无效同步响应')
    if not response.get('requested'):
        raise ValueError(response.get('error', '输入核心未接受同步请求'))
    if any(response.get(name) != request[name]
           for name in ('group_id', 'func_switch', 'hotword_version')):
        raise ValueError('同步组件版本不匹配，请重启 Fcitx5 后重试')
    return response


def query_group(account, state):
    try:
        cursor = int(json.loads((state / 'sync-runtime.json').read_bytes()).get('remote_version', 0))
    except (OSError, ValueError, TypeError, AttributeError):
        cursor = 0
    group = account('group-info', str(max(0, cursor)))
    if not isinstance(group, dict) or not group.get('ok'):
        raise ValueError('无法获取设备组，请检查网络与配对状态')
    if not group.get('group_id'):
        raise ValueError('尚未关联设备，请先完成设备配对')
    return group


def change_functions(account, state, expected, changed, enabled):
    """只合并这次编辑的位。用同一把锁串行化本机两个设置入口。"""
    if expected <= 0 or not 0 < changed <= 7 or not 0 <= enabled <= 7:
        raise ValueError('设备组开关参数无效')
    state.mkdir(mode=0o700, parents=True, exist_ok=True)
    with (state / 'functions.lock').open('a+') as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError as error:
            raise ValueError('正在修改设备组，请稍后重试') from error
        group = query_group(account, state)
        if group['group_id'] != expected:
            raise ValueError('设备组已改变，请刷新后重试')
        current = group.get('func_switch')
        if type(current) is not int or not 0 <= current < 2**64:
            raise ValueError('设备组开关状态无效')
        mask = (current & ~changed) | (enabled & changed)
        if (current ^ mask) & 1:
            # 持锁期间不轮询。即使远端已写入但回复丢失，也必须重新采样。
            lock.truncate(0)
            lock.write(str(time.time_ns()))
            lock.flush()
        if current != mask:
            reply = account('set-functions', str(expected), str(mask))
            if not isinstance(reply, dict) or not reply.get('ok'):
                raise ValueError('设备组开关未保存，请稍后重试')
        # 不写守护进程的轮询快照，不把本机核心离线误报为远端写入失败。
        return {'ok': True, 'group_id': expected, 'enabled': mask & 7}
