"""输入、业务请求、探针和语音共用的沙盒参数。默认不共享网络。"""
from contextlib import contextmanager
import json
import os
from pathlib import Path
import shutil
import tempfile

import preferences


def sandbox(launcher, *, network=False, localtime=False, parent=True):
    args = [launcher, "--unshare-pid"]
    if not network:
        args.append("--unshare-net")
    if parent:
        args.append("--die-with-parent")
    paths = Path(__file__).with_name("sandbox-paths.json")
    # Nix 的库、证书和时区文件都在只读 store 内，普通安装沿用系统目录。
    store = json.loads(paths.read_bytes()) if paths.is_file() else None
    if store:
        args += ["--ro-bind", "/nix/store", "/nix/store",
                 "--setenv", "PATH", store["path"], "--setenv", "TZDIR", store["zoneinfo"],
                 "--setenv", "SSL_CERT_FILE", store["ca"], "--setenv", "CURL_CA_BUNDLE", store["ca"]]
    else:
        args += ["--ro-bind", "/usr", "/usr", "--symlink", "usr/lib", "/lib",
                 "--ro-bind-try", "/lib64", "/lib64", "--symlink", "usr/bin", "/bin",
                 "--setenv", "PATH", "/usr/bin"]
    args += ["--proc", "/proc", "--dev", "/dev", "--tmpfs", "/tmp", "--dir", "/etc"]
    if localtime:
        args += ["--ro-bind-try", "/etc/localtime", "/etc/localtime",
                 "--setenv", "TZ", os.environ.get("TZ") or "/etc/localtime"]
    if network:
        args += ["--ro-bind", "/etc/resolv.conf", "/etc/resolv.conf",
                 "--ro-bind", "/etc/hosts", "/etc/hosts",
                 "--ro-bind", store["nsswitch"] if store else "/etc/nsswitch.conf",
                 "/etc/nsswitch.conf"]
        if not store:
            for path in ("/etc/ssl", "/etc/pki", "/etc/ca-certificates"):
                args += ["--ro-bind-try", path, path]
        args += ["--setenv", "WETYPE_NETWORK_LIVE", "1"]
    return args


def engine(launcher, runtime, support, work, **options):
    return sandbox(launcher, **options) + [
        "--ro-bind", str(runtime), "/input", "--ro-bind", str(support), "/support",
        "--bind", str(work), "/work", "--chdir", "/work", "--setenv", "HOME", "/work",
        "--setenv", "WETYPE_SUPPORT_DIR", "/support",
        "--setenv", "WETYPE_ENGINE_PROVIDER", os.environ.get("WETYPE_ENGINE_PROVIDER") or "auto"]


@contextmanager
def private_args(command, values):
    """通过继承的匿名文件传入原版所需变量，不把内容拼到进程命令行。"""
    if not values:
        yield command, ()
        return
    parts = []
    for key, value in values.items():
        parts.extend((b"--setenv", key.encode("ascii"), str(value).encode("utf-8")))
    if any(b"\0" in part for part in parts):
        raise ValueError("原版接口参数包含无效字符")
    try:
        descriptor = os.memfd_create("wetypex-env")
    except (AttributeError, OSError):
        # Python 有接口时，旧内核或受限的运行环境仍可能拒绝该调用。
        stream = tempfile.TemporaryFile()
    else:
        stream = os.fdopen(descriptor, "w+b")
    with stream:
        stream.write(b"\0".join(parts) + b"\0")
        stream.seek(0)
        fd = stream.fileno()
        yield [command[0], "--args", str(fd), *command[1:]], (fd,)


def read_object(path):
    try:
        data = json.loads(path.read_bytes())
        return data if isinstance(data, dict) else {}
    except (OSError, ValueError):
        return {}


def identity(account):
    data = read_object(account / "identity.json")
    if data.get("uin") and data.get("device_code"):
        return {"WETYPE_CORE_UIN": data["uin"], "WETYPE_CORE_DEVICE_CODE": data["device_code"]}
    return {}


def device_model():
    try:
        return Path("/sys/class/dmi/id/product_name").read_text(encoding="utf-8").strip() or "LINUX"
    except (OSError, UnicodeError):
        return "LINUX"


def command(mode, work, *, network=True):
    launcher = shutil.which(os.environ.get("WETYPE_SANDBOX") or "bwrap")
    if not launcher:
        raise FileNotFoundError("缺少沙盒启动程序")
    args = engine(launcher, os.environ["WETYPE_RUNTIME_DIR"], os.environ["WETYPE_SUPPORT_DIR"],
                  work, network=network, localtime=mode == "serve")
    if network:
        args += ["--setenv", "WETYPE_DEVICE_MODEL", device_model()]
    if mode == "business-service":
        args += ["--setenv", "WETYPE_WORK_DIR", "/work/business",
                 "--setenv", "WETYPE_IDENTITY_FILE", "/work/identity.json",
                 "--setenv", "WETYPE_P2P_INFO_FILE", "/work/business/p2p-info.json"]
    return args + ["/support/wetypex-engine-host", "/input", mode]


def serve():
    try:
        preferences.initialize()
    except (OSError, ValueError):
        pass  # 只读目录下仍能用包内默认值，无法读取时走断网分支。
    state = Path(os.environ["WETYPE_STATE_DIR"])
    values = {} if preferences.offline() else identity(Path(os.environ["WETYPE_ACCOUNT_STATE_DIR"]))
    if values:
        snapshot = read_object(state / "sync-state.json")
        for name, key in [("GROUP_ID", "group_id"), ("GROUP_FUNCTIONS", "func_switch"),
                          ("HOTWORD_VERSION", "hotword_version")]:
            value = snapshot.get(key)
            values["WETYPE_" + name] = value if type(value) is int and value > 0 else 0
    args = command("serve", state, network=bool(values))
    with private_args(args, values) as (args, fds):
        for fd in fds:
            os.set_inheritable(fd, True)
        os.execve(args[0], args, {})


if __name__ == "__main__":
    serve()
