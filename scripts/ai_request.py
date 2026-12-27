"""只在用户确认后执行一次问答，重试前重新检查单机模式。"""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

import engine_sandbox
import preferences


def save_response(raw, target):
    # 流式响应包含多份 HTML 快照，使用最后一份完整文档。
    start = raw.rfind(b"<!DOCTYPE html>")
    end = raw.find(b"\nLLM_RESULT", start)
    if start < 0 or end < 0:
        return False
    with tempfile.NamedTemporaryFile(prefix=".wetypex-ai-", dir=target.parent, delete=False) as out:
        temporary = Path(out.name)
        try:
            out.write(raw[start:end].decode("utf-8", errors="replace").encode("utf-8"))
            out.close()
            os.replace(temporary, target)
        finally:
            temporary.unlink(missing_ok=True)
    return True


def fetch(output, question):
    data = Path(os.environ.get("XDG_DATA_HOME") or Path.home() / ".local/share") / "fcitx5-wetypex"
    state = Path(os.environ.get("WETYPE_AI_STATE_DIR") or data / "ai")
    account = Path(os.environ.get("WETYPE_ACCOUNT_STATE_DIR") or data / "account")
    if not question.strip() or len(question) > 131072 or b"\0" in question:
        raise ValueError("提问内容无效或过长")
    if not (Path(os.environ["WETYPE_RUNTIME_DIR"]) / "manifest.txt").is_file():
        raise RuntimeError("请先安装原版运行时")
    state.mkdir(parents=True, exist_ok=True, mode=0o700)
    state.chmod(0o700)
    target = Path(output) if output else state / "response.html"
    with tempfile.TemporaryDirectory(prefix="request.", dir=state) as directory:
        work = Path(directory)
        (work / "user").mkdir(mode=0o700)
        log = work / "last-ai.log"
        try:
            for attempt in range(3):
                if attempt:
                    time.sleep(attempt)
                if preferences.offline():
                    raise RuntimeError("单机模式已开启或偏好不可读")
                identity = engine_sandbox.identity(account)
                if not identity:
                    raise RuntimeError("请先完成设备配对")
                args = engine_sandbox.command("llm-service", work)
                with log.open("wb") as stream, \
                        engine_sandbox.private_args(args, identity) as (command, fds):
                    try:
                        response = subprocess.run(command, env={}, pass_fds=fds, input=question,
                                                  stdout=subprocess.PIPE, stderr=stream, timeout=50)
                    except subprocess.TimeoutExpired:
                        continue
                if not response.returncode and save_response(response.stdout, target):
                    return
            raise RuntimeError("原版 AI 服务未返回完整的回答")
        finally:
            if log.is_file():
                log.replace(state / log.name)


if __name__ == "__main__":
    os.umask(0o077)
    try:
        fetch(sys.argv[1], sys.stdin.buffer.read(131073))
    except (OSError, ValueError, RuntimeError) as error:
        print(error, file=sys.stderr)
        raise SystemExit(1)
