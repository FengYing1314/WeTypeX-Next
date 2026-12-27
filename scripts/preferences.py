"""共享偏好读取与可选的首次初始化。只在用户文件缺失时使用包内默认值。"""
import argparse
import json
import os
from pathlib import Path
import stat
import tempfile

MAX_BYTES = 16 * 1024
DEFAULTS = Path(__file__).with_name("default-settings.json")


def data_root():
    return Path(os.environ.get("XDG_DATA_HOME") or Path.home() / ".local/share") / "fcitx5-wetypex"


def state_directory():
    return Path(os.environ.get("WETYPE_STATE_DIR") or data_root() / "state")


def account_directory():
    return Path(os.environ.get("WETYPE_ACCOUNT_STATE_DIR") or data_root() / "account")


def config_path():
    config = Path(os.environ.get("XDG_CONFIG_HOME") or ".")
    if not config.is_absolute():
        config = Path.home() / ".config"
    return config / "fcitx5/wetypex.json"


def missing(path):
    # 断开的符号链接也属于已有配置，不能当作初次启动。
    try:
        path.lstat()
    except FileNotFoundError:
        return True
    return False


def read_file(path):
    with os.fdopen(os.open(path, os.O_RDONLY | os.O_NONBLOCK | os.O_NOCTTY), "rb") as source:
        if not stat.S_ISREG(os.fstat(source.fileno()).st_mode):
            raise ValueError("偏好路径不是普通文件")
        payload = source.read(MAX_BYTES + 1)
    if len(payload) > MAX_BYTES:
        raise ValueError("偏好文件超过 16 KiB")
    value = json.loads(payload.decode("utf-8"))
    if not isinstance(value, dict):
        raise ValueError("偏好文件格式错误")
    flag = value.get("standalone", False)
    if not isinstance(flag, int) or flag not in (0, 1):
        raise ValueError("偏好文件格式错误")
    return value, payload


def read_preferences(path=None):
    path = path or config_path()
    if missing(path):
        if missing(DEFAULTS):
            return {}
        path = DEFAULTS
    return read_file(path)[0]


def offline():
    try:
        return bool(read_preferences().get("standalone", False))
    except (OSError, ValueError):
        # 已有文件不可读时，不能假定用户允许联网。
        return True


def initialize():
    path = config_path()
    if not missing(path) or missing(DEFAULTS):
        return
    _, payload = read_file(DEFAULTS)
    path.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=path.parent, prefix=".wetypex-") as output:
        output.write(payload)
        output.flush()
        os.fsync(output.fileno())
        try:
            os.link(output.name, path)
        except FileExistsError:
            pass


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--initialize", action="store_true", help="仅为新用户写入包内默认值")
    parser.add_argument("--online", action="store_true", help="仅当允许联网时成功退出")
    args = parser.parse_args()
    if args.initialize:
        try:
            initialize()
        except OSError as error:
            if not args.online:
                parser.exit(1, f"无法初始化偏好文件，{error}\n")
            # 后端首次启动也支持只读配置目录，仍需按包内偏好选择网络分支。
        except ValueError as error:
            parser.exit(1, f"{error}\n")
    return int(args.online and offline())


if __name__ == "__main__":
    raise SystemExit(main())
