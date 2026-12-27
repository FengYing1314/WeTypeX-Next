"""把账户工具的公开操作映射到原版业务接口，保持原有响应字段。"""
from contextlib import contextmanager
import json
import os
from pathlib import Path
import re
import subprocess
import sys

import engine_sandbox
import preferences

OPERATIONS = {
    "pairing-code": "PAIRING_CODE",
    "pairing-status": "PAIRING_STATUS_CODE",
    "confirm-bind": "CONFIRM_BIND_ID",
    "pending-file-invite": "GROUP_INFO",
    "group-info": "GROUP_INFO",
    "set-functions": "SET_FUNCTIONS",
    "send-clipboard": "SEND_CLIPBOARD",
    "send-image": "SEND_CLIPBOARD_IMAGE",
    "send-image-cos": "SEND_CLIPBOARD_IMAGE_COS",
    "apply-cos-token": "APPLY_COS_TOKEN",
    "p2p-code": "P2P_CODE",
    "p2p-peer": "P2P_PEER",
    "p2p-init": "P2P_INIT_UIN",
    "p2p-update": "P2P_UPDATE",
    "unbind": "UNBIND_UIN",
}


def arguments(args):
    if args == ["--stdin"]:
        args = json.loads(sys.stdin.buffer.read(131073))
    if (not isinstance(args, list) or not args or
            not all(isinstance(arg, str) and "\0" not in arg for arg in args) or
            args[0] not in OPERATIONS):
        raise ValueError("无效账户操作，可用命令 " + ", ".join(OPERATIONS))
    return args


def unsigned(value):
    return bool(re.fullmatch("[0-9]+", value)) and int(value) < 2**64


@contextmanager
def operation(args, state):
    name, first, second = (args + ["", ""])[:3]
    group, value = "0", first
    values = {"WETYPE_VOICE_POLISH": os.environ.get("WETYPE_VOICE_POLISH", "1")}
    source = target = None
    temporary = False
    if name in ("pairing-code", "p2p-code"):
        value = "1"
    elif name == "pairing-status":
        if not re.fullmatch("[0-9]{6}", value):
            raise ValueError("pairing-status requires the 6-digit match code")
    elif name == "pending-file-invite":
        values["WETYPE_PENDING_FILE_INVITE"] = "1"
        value = "0"
    elif name == "group-info":
        value = first or "0"
        if not unsigned(value):
            raise ValueError("group-info requires a clipboard version")
    elif name in ("set-functions", "send-clipboard", "send-image", "send-image-cos"):
        group, value = first, second
        if not unsigned(group) or not int(group):
            raise ValueError("invalid device group")
        if name == "set-functions" and not unsigned(value):
            raise ValueError("set-functions requires an unsigned 64-bit mask")
        if name == "send-clipboard" and len(value.encode("utf-8")) > 16384:
            raise ValueError("clipboard text is too large")
        if name in ("send-image", "send-image-cos"):
            filename = "clipboard-upload.bin" if name == "send-image" else "clipboard-upload.json"
            source, target = Path(second), state / "business" / filename
            maximum = 8388608 if name == "send-image" else 16384
            value = "/work/business/" + filename
            temporary = True
    elif name == "apply-cos-token":
        value = first or '{"log_fully_custom_path":"mac_clipboard.png"}'
        if len(value.encode("utf-8")) > 1024 or not isinstance(json.loads(value), dict):
            raise ValueError("apply-cos-token requires a JSON object up to 1024 bytes")
    elif name in ("p2p-init", "unbind") and not unsigned(value):
        raise ValueError("invalid device id")
    if not value:
        raise ValueError(name + " requires a non-empty argument")
    if name in ("p2p-code", "p2p-init", "p2p-update"):
        path = first if name == "p2p-code" else second
        if name == "p2p-update" and not path:
            raise ValueError("p2p-update requires transfer info")
        if path:
            source, target = Path(path), state / "business/p2p-info.json"
            maximum = 8388608
    values["WETYPE_GROUP_ID"] = group
    values["WETYPE_" + OPERATIONS[name]] = value
    if source:
        if not source.is_file() or not 0 < source.stat().st_size <= maximum:
            raise ValueError(name + " requires a valid payload file")
        with source.open("rb") as stream:
            payload = stream.read(maximum + 1)
        if not 0 < len(payload) <= maximum:
            raise ValueError("invalid payload size")
    try:
        if target:
            target.write_bytes(payload)
            target.chmod(0o600)
        yield values
    finally:
        if temporary:
            target.unlink(missing_ok=True)


def response(command, data):
    transport_error = data.get("pairing_error", -1)
    if command == "pairing-code":
        code = data.get("match_code", "")
        result = {"ok": transport_error == 0 and len(code) == 6,
                  "match_code": code if transport_error == 0 else "",
                  "error": transport_error}
    elif command == "pairing-status":
        status = data.get("status", -1)
        result = {"ok": transport_error == 0 and status in (0, 1, 2, 3),
                  "status": status,
                  "status_name": {0:"waiting",1:"success",2:"cancelled",3:"timeout"}.get(status,"unknown"),
                  "bind_id": data.get("bind_id", ""),
                  "show_reconfirm": bool(data.get("show_reconfirm", False)),
                  "error": transport_error}
    elif command == "confirm-bind":
        service_error = data.get("response_error_code", -1)
        result = {"ok": transport_error == 0 and service_error == 0,
                  "group_id": data.get("group_id", 0),
                  "error": transport_error,
                  "service_error": service_error}
    elif command == "pending-file-invite":
        service_error = data.get("response_error_code", -1)
        peers = {d.get("uin") for d in data.get("devices", [])}
        invites = [i for i in data.get("pending_invites", [])
                   if isinstance(i, dict) and i.get("sender_uin") in peers
                   and i.get("sender_uin") != data.get("uin")
                   and isinstance(i.get("transfer_code"), str)
                   and 0 < len(i["transfer_code"]) <= 1024
                   and all(32 < ord(c) < 127 for c in i["transfer_code"])]
        result = {"ok": transport_error == 0 and service_error == 0,
                  "pending_invites": invites, "self_uin": data.get("uin", 0),
                  "devices": data.get("devices", []),
                  "error": transport_error, "service_error": service_error}
    elif command == "group-info":
        service_error = data.get("response_error_code", -1)
        result = {"ok": transport_error == 0 and service_error == 0,
                  "group_id": data.get("group_id", 0),
                  "self_uin": data.get("uin", 0),
                  "func_switch": data.get("func_switch", 0),
                  "devices": data.get("devices", []),
                  "clipboard": data.get("clipboard", ""),
                  "clipboard_version": data.get("clipboard_version", 0),
                  "clipboard_type": data.get("clipboard_type", 0),
                  "clipboard_binary": data.get("clipboard_binary", ""),
                  "clipboard_expire_at": data.get("clipboard_expire_at", 0),
                  "clipboard_expiration": data.get("clipboard_expiration", 0),
                  "clipboard_from_uin": data.get("clipboard_from_uin", 0),
                  "hotword_version": data.get("hotword_version", 0),
                  "error": transport_error, "service_error": service_error}
    elif command in ("send-clipboard", "send-image", "send-image-cos"):
        service_error = data.get("response_error_code", -1)
        result = {"ok": transport_error == 0 and service_error == 0,
                  "version": data.get("clipboard_version", 0),
                  "error": transport_error, "service_error": service_error}
    elif command == "apply-cos-token":
        service_error = data.get("response_error_code", -1)
        upload_url = data.get("cos_upload_url", "")
        download_url = data.get("cos_download_url", "")
        result = {"ok": transport_error == 0 and service_error == 0 and bool(upload_url) and bool(download_url),
                  "upload_url": upload_url,
                  "download_url": download_url,
                  "file_size_limit_in_kb": data.get("cos_file_size_limit_in_kb", 0),
                  "error": transport_error, "service_error": service_error}
    elif command in ("p2p-code", "p2p-init"):
        service_error = data.get("response_error_code", -1)
        code = data.get("transfer_code", "")
        result = {"ok": transport_error == 0 and service_error == 0 and bool(code),
                  "transfer_code": code,
                  "transfer_url": data.get("transfer_url", ""),
                  "transfer_image": data.get("transfer_image", ""),
                  "expire_at": data.get("transfer_expire_at", 0),
                  "expiration": data.get("transfer_expiration", 0),
                  "error": transport_error, "service_error": service_error}
    elif command in ("p2p-peer", "p2p-update"):
        service_error = data.get("response_error_code", -1)
        result = {"ok": transport_error == 0 and service_error == 0,
                  "peer": data.get("peer", {}),
                  "dispatch_buf": data.get("dispatch_buf", ""),
                  "peer_dispatch_buf": data.get("peer_dispatch_buf", ""),
                  "error": transport_error, "service_error": service_error}
    else:
        service_error = data.get("response_error_code", -1)
        result = {"ok": transport_error == 0 and service_error == 0,
                  "error": transport_error, "service_error": service_error}
    return result


def run(name, values, state):
    if preferences.offline():
        raise RuntimeError("单机模式已开启或偏好不可读")
    command = engine_sandbox.command("business-service", state)
    with (state / "last-network.log").open("wb") as log, \
            engine_sandbox.private_args(command, values) as (args, fds):
        os.fchmod(log.fileno(), 0o600)
        result = subprocess.run(args, pass_fds=fds, env={}, stdin=subprocess.DEVNULL,
                                stdout=subprocess.PIPE, stderr=log)
    identity = state / "identity.json"
    if identity.is_file():
        identity.chmod(0o600)
    if result.returncode:
        raise RuntimeError("无法启动原版账户服务")
    data = json.loads(result.stdout)
    if not isinstance(data, dict):
        raise RuntimeError("原版账户服务响应无效")
    return response(name, data)


def main():
    os.umask(0o077)
    args = arguments(sys.argv[1:])
    state = Path(os.environ["WETYPE_ACCOUNT_STATE_DIR"])
    with operation(args, state) as values:
        result = run(args[0], values, state)
        if args[0] == "pairing-code" and not result["ok"]:
            # 新分配的身份需要重启一次原版网络上下文。
            result = run(args[0], values, state)
    print(json.dumps(result, ensure_ascii=False))
    return 0 if result["ok"] else 1


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, RuntimeError) as error:
        print(json.dumps({"ok": False, "error": str(error)}))
        raise SystemExit(1)
    except (ValueError, TypeError, RecursionError):
        print('账户命令参数或响应无效。可用命令 ' + ', '.join(OPERATIONS), file=sys.stderr)
        raise SystemExit(64)
