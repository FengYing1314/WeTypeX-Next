#!/usr/bin/env python3
"""在私有 D-Bus、空用户目录和断网沙盒内驱动实际 Fcitx 插件。"""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time

PROFILE = """[Groups/0]
Name=Default
Default Layout=us
DefaultIM=wetypex

[Groups/0/Items/0]
Name=keyboard-us

[Groups/0/Items/1]
Name=wetypex

[GroupOrder]
0=Default
"""

ROOT = Path("/test")
CONFIG = ROOT / "config/fcitx5/wetypex.json"
STATE = ROOT / "isolated-state"
HOLD = ROOT / "hold"
ACCOUNT = ROOT / "account.log"
VOICE = STATE / "voice-inbox.json"


def launch():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--prefix", type=Path, required=True, help="使用 /usr 安装前缀暂存的 usr 目录")
    parser.add_argument("--runtime", type=Path, required=True, help="已准备好的只读原版运行时")
    parser.add_argument("--kimpanel", action="store_true", help="额外测试桌面多行候选，需要 Fcitx Kimpanel 模块")
    opts = parser.parse_args()
    prefix = opts.prefix.resolve()
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        for name in ["config/fcitx5", "isolated-state", "work", "dbus"]:
            (root / name).mkdir(parents=True, mode=0o700)
        (root / "fonts").mkdir()
        (root / "fonts.conf").write_text("<fontconfig><dir>/test/fonts</dir><cachedir>/test/cache</cachedir></fontconfig>")
        (root / "config/fcitx5/profile").write_text(PROFILE)
        (root / CONFIG.relative_to(ROOT)).write_text(json.dumps(dict(
            auto_update=False, smart_input=True, auto_space=True, auto_space_digit=True,
            voice_launch_key="F8", language_switch_keys="F9", english_completion=True)))
        dictionary = root / "data/fcitx5/spell/en_dict.fscd"
        dictionary.parent.mkdir(parents=True)
        words = (b"the", b"that", b"then", b"this", b"these", b"those", b"there")
        dictionary.write_bytes(b"FSCD0000" + len(words).to_bytes(4, "little") +
                               b"".join(b"\x01\x00" + word + b"\0" for word in words))
        (root / "isolated-state/sync-state.json").write_text('{"group_id":8,"func_switch":3}')
        (root / "config/fcitx5/wetype-local.tsv").write_text("dizhang\t第5章\n", encoding="utf-8")
        shutil.copy(__file__, root / "client.py")
        for name in ["backend", "account", "voice", "ai", "vmode", "update", "dummy"]:
            helper = root / name
            helper.write_text(f'#!/bin/sh\nexec /usr/bin/python3 /test/client.py {name} "$@"\n')
            helper.chmod(0o700)
        # 不依赖主机已安装的同名程序或空挂载点。/usr/bin 和 /usr/share 在
        # 沙盒内独立构造，其余 Fcitx 数据和系统工具按需从只读目录查找。
        [addon] = prefix.glob("lib*/**/fcitx5/wetypex.so")
        [host] = prefix.glob("lib*/**/fcitx5-wetypex/wetypex-engine-host")
        module_dirs = [str(path.parent) for path in Path("/usr").glob("lib*/fcitx5/libdbus.so")]
        module_dirs += [str(path.parent) for path in Path("/usr").glob("lib*/*/fcitx5/libdbus.so")]
        command = ["bwrap", "--unshare-net", "--unshare-pid", "--die-with-parent",
                   "--ro-bind", "/usr", "/system", "--ro-bind", "/etc", "/etc",
                   "--ro-bind", "/lib", "/lib", "--ro-bind-try", "/lib64", "/lib64",
                   "--ro-bind", "/usr/lib", "/usr/lib", "--ro-bind-try", "/usr/lib64", "/usr/lib64",
                   "--ro-bind", "/bin", "/bin", "--proc", "/proc", "--dev", "/dev",
                   "--tmpfs", "/tmp", "--bind", root, "/test", "--chdir", "/test",
                   "--ro-bind", opts.runtime.resolve(strict=True), "/input",
                   "--bind", root / "work", "/work",
                   "--ro-bind", host.parent, "/support", "--ro-bind", addon.parent, "/addons",
                   "--ro-bind-try", "/usr/share/X11", "/usr/share/X11",
                   "--ro-bind-try", "/usr/share/xkeyboard-config-2", "/usr/share/xkeyboard-config-2",
                   "--ro-bind", "/usr/share/dbus-1", "/usr/share/dbus-1",
                   "--ro-bind", prefix / "share/fcitx5", "/usr/share/fcitx5",
                   "--ro-bind", prefix / "share/fcitx5-wetypex", "/usr/share/fcitx5-wetypex",
                   "--ro-bind", prefix / "bin/fcitx5-wetypex-sync", "/usr/bin/fcitx5-wetypex-sync"]
        for exe in ("dbus-daemon", "dbus-run-session", "env", "python3", "fcitx5"):
            command += ["--ro-bind", "/usr/bin/" + exe, "/usr/bin/" + exe]
        for name in ["account", "voice", "ai", "vmode", "update"]:
            command += ["--ro-bind", root / name, "/usr/bin/fcitx5-wetypex-" + name]
        env = dict(PATH="/usr/bin:/system/bin", HOME="/test", USER="test", LANG="C.UTF-8",
                   XDG_DATA_DIRS="/usr/share:/system/share", FCITX_ADDON_DIRS=os.pathsep.join(["/addons", *module_dirs]),
                   XDG_RUNTIME_DIR="/test/dbus", XDG_CONFIG_HOME="/test/config",
                   XDG_DATA_HOME="/test/data", XDG_CACHE_HOME="/test/cache",
                   XDG_STATE_HOME="/test/state", WETYPE_STATE_DIR=str(STATE),
                   WETYPE_SUPPORT_DIR="/support", WETYPE_BACKEND_LAUNCHER="/test/backend",
                   WETYPE_SYNCD_LAUNCHER="/test/dummy", WETYPE_ACCOUNT_TOOL="/test/account",
                   FONTCONFIG_FILE="/test/fonts.conf", QT_QPA_PLATFORM="offscreen")
        command += ["dbus-run-session", "--", "python3", "/test/client.py", "run"]
        if opts.kimpanel:
            command.append("--kimpanel")
        subprocess.run(command, env=env, check=True, timeout=200)


def publish_voice(message):
    path = VOICE.with_suffix(".tmp")
    path.write_text(json.dumps(message))
    path.replace(VOICE)


def helper(role, args):
    if role == "backend":
        offline = bool(json.loads(CONFIG.read_bytes()).get("standalone"))
        with subprocess.Popen(
                ["/support/wetypex-engine-host", "/input", "serve"], cwd="/work",
                env=dict(PATH="/usr/bin", HOME="/work", WETYPE_SUPPORT_DIR="/support", FONTCONFIG_FILE="/test/fonts.conf"),
                stdout=subprocess.PIPE, stderr=subprocess.DEVNULL) as host:
            for line in host.stdout:
                while HOLD.exists():
                    time.sleep(.005)
                sys.stdout.buffer.write(line)
                sys.stdout.buffer.flush()
                if b'"ready"' in line:
                    (ROOT / "ready").write_text("offline" if offline else "online")
    elif role == "voice":
        if args[0] == "start":
            publish_voice(dict(session=int(args[1]), epoch=int(args[2]), token=args[3],
                               version=1, state="recording", text=""))
        elif args[0] == "finish":
            message = json.loads(VOICE.read_bytes())
            assert message["token"] == args[1]
            publish_voice(dict(message, version=2, state="final", text="第5章"))
    elif role == "vmode":
        if (ROOT / "native-menu").exists():
            raise SystemExit(69)
        message = dict(session=int(args[0]), epoch=int(args[3]), token=args[4],
                       action="commit", text="第5章")
        path = STATE / "vmode-action.json"
        path.with_suffix(".tmp").write_text(json.dumps(message))
        path.with_suffix(".tmp").replace(path)
    elif role == "ai":
        data = sys.stdin.buffer.read()
        with (ROOT / "ai.log").open("a") as stream:
            print(json.dumps([args == ["--preview-stdin"], len(data),
                              data.decode("utf-8").endswith("fixture")]), file=stream)
    elif role == "account":
        with ACCOUNT.open("a") as output:
            print(*args, file=output)
        if args[0] == "group-info":
            print('{"ok":true,"group_id":8,"func_switch":259}')
        else:
            print(json.dumps({"ok": not (ROOT / "reject").exists()}))


def client(kimpanel, pid):
    from gi.repository import GLib, Gio
    bus = Gio.bus_get_sync(Gio.BusType.SESSION)
    name = "org.fcitx.Fcitx5"
    interface = "org.fcitx.Fcitx.InputContext1"

    def call(path, iface, method, signature=None, *args):
        variant = GLib.Variant(signature, args) if signature else None
        return bus.call_sync(name, path, iface, method, variant, None, 0, 5000, None).unpack()

    def wait(until, timeout=10):
        end = time.monotonic() + timeout
        context = GLib.MainContext.default()
        while True:
            while context.pending():
                context.iteration(False)
            if until():
                return
            if time.monotonic() > end:
                raise TimeoutError(f"等待第 {until.__code__.co_firstlineno} 行的事件超时")
            time.sleep(.005)

    def controller(*args):
        return call("/controller", "org.fcitx.Fcitx.Controller1", *args)

    def show_settings():
        return controller("GetConfig", "(s)", "fcitx://config/addon/wetypex")[0]

    def save_settings(values):
        value = GLib.Variant("a{sv}", {section: GLib.Variant("a{sv}", {
            key: GLib.Variant("s", str(enabled)) for key, enabled in options.items()})
            for section, options in values.items()})
        controller("SetConfig", "(sv)", "fcitx://config/addon/wetypex", value)

    def set_config(section, key, enabled):
        save_settings({section: {key: enabled}})

    def settings():
        return json.loads(CONFIG.read_bytes())

    wait((ROOT / "ready").exists, 55)
    loaded = Path(f"/proc/{pid}/maps").read_bytes()
    assert b"/addons/wetypex.so" in loaded, "未加载暂存的 Fcitx 插件"
    ic = call("/org/freedesktop/portal/inputmethod", "org.fcitx.Fcitx.InputMethod1",
              "CreateInputContext", "(a(ss))", [("program", "regression"), ("display", "test")])[0]
    commits, candidates = [], []
    cursor = 0

    def on_signal(bus, sender, path, iface, method, params, *unused):
        nonlocal cursor
        args = params.unpack()
        if method == "CommitString":
            commits.append(args[0])
        elif method == "UpdateClientSideUI":
            candidates[:] = [text if label else text.removeprefix(str(i + 1))
                             for i, (label, text) in enumerate(args[4])]
            cursor = args[5]

    bus.signal_subscribe(name, interface, None, ic, None, 0, on_signal)
    def context(*args):
        return call(ic, interface, *args)

    def key(sym, mods=0):
        if isinstance(sym, str):
            sym = ord(sym)
        accepted = context("ProcessKeyEvent", "(uuubu)", sym, 0, mods, False, 1)[0]
        context("ProcessKeyEvent", "(uuubu)", sym, 0, mods, True, 2)
        return accepted

    base = 2 | 16 | 64 | (1 << 39)
    context("SetCapability", "(t)", base)
    context("FocusIn")
    controller("SetCurrentIM", "(s)", "wetypex")
    (ROOT / "ready").unlink()
    # 旧客户端可能在另一个窗口读取配置后再提交过期的整张表单。
    legacy_devices = {"ClipboardSync": "True", "DictionarySync": "False", "PhraseSync": "True"}
    assert "Devices" not in show_settings()
    group_file = STATE / "sync-state.json"
    group_file.write_text('{"group_id":8,"func_switch":7}')
    assert "Devices" not in show_settings()
    save_settings({"Input": {"SmartInput": False}, "Devices": legacy_devices})
    wait(lambda: not settings().get("smart_input", True))
    wait((ROOT / "ready").exists, 55)
    group_file.write_text('{"group_id":9,"func_switch":7}')
    save_settings({"Devices": legacy_devices})
    assert not ACCOUNT.exists()

    # 独立设置页传入用户点击的位和组号。重查后保留服务端的其他位。
    sync_tool = "/usr/bin/fcitx5-wetypex-sync"
    result = subprocess.run([sync_tool, "--set-functions", "9", "4", "4"],
                            capture_output=True, timeout=10)
    assert result.returncode != 0
    assert ACCOUNT.read_text().splitlines() == ["group-info 0"]
    result = subprocess.check_output([sync_tool, "--set-functions", "8", "4", "4"],
                                     timeout=10)
    assert json.loads(result) == {"ok": True, "group_id": 8, "enabled": 7}
    assert ACCOUNT.read_text().splitlines() == [
        "group-info 0", "group-info 0", "set-functions 8 263"]
    assert not any(key.startswith("device_") for key in settings())
    ready = ROOT / "ready"
    # 模拟独立设置窗口启动单机模式，再提交先前打开的旧通用表单。
    assert "Standalone" not in show_settings()["Input"]
    ready.unlink()
    CONFIG.write_text(json.dumps(dict(settings(), standalone=True)))
    controller("ReloadAddonConfig", "(s)", "wetypex")
    wait(lambda: ready.exists() and ready.read_text() == "offline", 55)
    assert "Standalone" not in show_settings()["Input"]
    ready.unlink()
    save_settings({"Input": {"SmartInput": True, "Standalone": False}})
    wait(lambda: ready.exists() and ready.read_text() == "offline", 55)
    assert settings()["standalone"] and settings()["smart_input"]
    ready.unlink()
    CONFIG.write_text(json.dumps(dict(settings(), standalone=False)))
    controller("ReloadAddonConfig", "(s)", "wetypex")
    wait(lambda: ready.exists() and ready.read_text() == "online", 55)
    print("旧配置表单不会改动联网策略和设备，显式修改核对组号并保留其他位，通过")
    # 配置管理器可能将共享 Classic UI 配置指向另一个可写文件。
    if "CandidateSize" in show_settings()["Appearance"]:
        classic = CONFIG.parent / "conf/classicui.conf"
        classic.parent.mkdir(exist_ok=True)
        original = "# fixture\nFont=Sans Bold 11px\n[Other]\nKey=Value\n"
        external = ROOT / "classic.conf"
        external.write_text(original)
        classic.symlink_to(external)
        set_config("Appearance", "CandidateSize", 17)
        wait(lambda: settings().get("candidate_size") == 17)
        assert classic.is_symlink() and external.read_text() == original.replace("11px", "17px")
        backup = CONFIG.parent / "wetype-appearance-backup.json"
        assert json.loads(backup.read_bytes()) == {"existed": True, "content": original}
        classic.unlink()
        classic.mkdir()
        set_config("Appearance", "CandidateSize", 14)
        assert settings()["candidate_size"] == 17
        assert show_settings()["Appearance"]["CandidateSize"] == "17"
        classic.rmdir()
        classic.symlink_to(external)
        print("共享外观保留符号链接与首次备份，保存失败不更改偏好，通过")
    event_file = ROOT / "ai.log"
    def ai_events():
        if not event_file.exists():
            return []
        return [json.loads(line) for line in event_file.read_text().splitlines()]
    preceding = "测" * 1600 + "fixture"
    for flag in (8, 1 << 36, 1 << 32, 1 << 12, 1 << 7, 1 << 8, 1 << 13, 1 << 14, 0):
        context("SetCapability", "(t)", base | flag)
        context("SetSurroundingText", "(suu)", preceding, len(preceding), len(preceding))
        key("=")
    wait(lambda: bool(ai_events()))
    assert ai_events() == [[True, 4096, True]]
    context("SetSurroundingText", "(suu)", "", 0, 0)
    commits.clear()
    print("敏感与特殊输入框不提取，普通输入框只预览，通过")

    def compose(text):
        for char in text:
            key(char)

    def compose_snapshot(text):
        # 让整串字母先进入插件，确保首个非空列表属于完整拼写，排除前缀候选。
        HOLD.touch()
        compose(text)
        HOLD.unlink()

    def commit(action, expected, release=False):
        commits.clear()
        if callable(action):
            action()
        else:
            key(action)
        if release:
            HOLD.unlink()
        wait(lambda: commits and not candidates)
        assert commits == [expected], (commits, expected)

    # 先记录本次学习状态下的选中项，再取消并以相同拼写重放快速输入。
    escape, page_down, down, right = 0xff1b, 0xff56, 0xff54, 0xff53
    for spelling, nav in (("shi", page_down), ("zhong", down), ("hao", right), ("xiao", "=")):
        compose_snapshot(spelling)
        wait(lambda: len(candidates) >= 3)
        first = candidates[0]
        key(nav)
        wait(lambda: candidates and candidates[cursor] != first)
        expected = candidates[cursor]
        key(escape)
        wait(lambda: not candidates)
        HOLD.touch()
        compose(spelling)
        key(nav)
        commit(" ", expected, release=True)
    HOLD.touch()
    compose("shi")
    key(page_down)
    key(escape)
    HOLD.unlink()
    compose("dizhang")
    wait(lambda: "第5章" in candidates)
    assert commits == [expected]
    print("分页与方向键在快慢两种回复顺序下选中同一项，Esc 可取消，通过")
    commit(str(candidates.index("第5章") + 1), "第5章")
    compose("dizhang")
    wait(lambda: "第5章" in candidates)
    commit(lambda: context("SelectCandidate", "(i)", candidates.index("第5章")), "第5章")
    key("v")
    commit(" ", "第5章")
    context("SetSurroundingText", "(suu)", "章", 1, 1)
    commit("5", " 5")
    context("SetSurroundingText", "(suu)", "", 0, 0)
    assert len(ai_events()) == 1
    print("数字键、点击和 V 工具栏保留原文，后续普通输入继续加空格，通过")

    language_switch = 0xffc6  # F9
    assert key(language_switch)
    compose("th")
    wait(lambda: len(candidates) == 5)
    first_page = candidates.copy()
    assert key(page_down)
    key(right)
    wait(lambda: cursor == 1)
    assert candidates == first_page
    commit(0xff09, first_page[1])  # Tab
    assert key(language_switch)
    print("英文单页补全保留输入，方向键与 Tab 选择高亮词，通过")

    context("SetSurroundingText", "(suu)", " ", 1, 1)
    compose_snapshot("shi")
    wait(lambda: len(candidates) == 5)
    key(right)
    wait(lambda: cursor == 1)
    highlighted = candidates[cursor]
    set_config("Appearance", "AutoSpace", False)
    wait(lambda: settings().get("auto_space") is False)
    set_config("PhrasesClipboard", "Clipboard", True)
    wait(lambda: settings().get("clipboard_enabled"))
    save_settings({"Appearance": {"AutoSpace": True}, "PhrasesClipboard": {"Clipboard": False}})
    wait(lambda: settings()["auto_space"] and not settings()["clipboard_enabled"])
    assert len(candidates) == 5 and candidates[cursor] == highlighted, candidates
    commit(" ", highlighted)
    print("编辑自动空格及历史展示时保留输入和高亮，通过")

    # 独立工具栏不可用时触发 Fcitx 原生菜单，不访问系统剪贴板。
    history = STATE / "clipboard-history.json"
    history.write_text('["第5章"]', encoding="utf-8")
    (ROOT / "native-menu").touch()

    def open_history():
        compose("v ")
        wait(lambda: "剪贴板" in candidates)
        context("SelectCandidate", "(i)", candidates.index("剪贴板"))
        wait(lambda: "剪贴板" not in candidates)

    open_history()
    assert not candidates, "关闭本地剪贴板展示后仍能看到旧记录"
    assert json.loads(history.read_bytes()) == ["第5章"]
    key(escape)
    set_config("PhrasesClipboard", "Clipboard", True)
    wait(lambda: settings().get("clipboard_enabled"))
    open_history()
    wait(lambda: "第5章" in candidates)
    commit("1", "第5章")
    open_history()
    wait(lambda: "第5章" in candidates)
    set_config("PhrasesClipboard", "Clipboard", False)
    wait(lambda: not candidates)
    assert json.loads(history.read_bytes()) == ["第5章"]
    print("原生菜单隐藏已关闭的剪贴板历史，开启后保留原文，通过")

    enter, backspace = 0xff0d, 0xff08

    # 语音助手只发布合成消息。首个快捷键需先提交排队中的普通拼写。
    voice_key = 0xffc5  # F8
    context("SetSurroundingText", "(suu)", "第5章 ", 4, 4)
    commits.clear()
    # 用真实设置变更重启核心，挂起 ready 信号，期间仍要能排队按键。
    ready.unlink()
    HOLD.touch()
    smart_input = not settings().get("smart_input", True)
    set_config("Input", "SmartInput", smart_input)
    wait(lambda: settings().get("smart_input") is smart_input)
    compose("ni")
    assert key(voice_key)
    HOLD.unlink()
    wait(ready.exists, 55)
    wait(lambda: VOICE.exists() and commits)
    assert commits == ["ni"], commits
    commit(enter, "第5章")
    terminal = json.loads(VOICE.read_bytes())
    publish_voice(dict(terminal, version=3, text="重复结果"))
    key(voice_key)
    wait(lambda: json.loads(VOICE.read_bytes())["token"] != terminal["token"])
    cancelled = json.loads(VOICE.read_bytes())
    key(escape)
    publish_voice(dict(cancelled, version=4, state="final", text="迟到结果"))
    compose("dizhang")
    wait(lambda: "第5章" in candidates)
    assert commits == ["第5章"], commits
    key(escape)
    wait(lambda: not candidates)
    print("语音前先提交未完成拼写，Enter 只提交一次，取消后拒绝迟到结果，通过")

    def calendar_ready():
        return len(candidates) >= 4 and candidates[0][:4].isdigit()

    for code, index in (("vdate", 1), ("vrq", 0), ("vriqi", 2),
                        ("vtime", 3), ("vshijian", 0), ("vsj", 1)):
        compose(code)
        wait(calendar_ready)
        snapshot = candidates[index]
        if code == "vtime":
            assert ":" in snapshot
            # 让时钟跨过一秒，点击仍需提交刚刚显示的版本。
            time.sleep(1.1)
        if index >= 2:
            commit(lambda: context("SelectCandidate", "(i)", index), snapshot)
        else:
            commit("2" if index else " ", snapshot)
    compose("vdate")
    wait(calendar_ready)
    commit(enter, "vdate")
    compose("vdate")
    wait(calendar_ready)
    key("x")
    wait(lambda: candidates and not calendar_ready())
    commit(enter, "vdatex")
    compose("vdatex")
    key(backspace)
    wait(calendar_ready)
    key(escape)
    wait(lambda: not candidates)
    HOLD.touch()
    compose("vtime")
    key(backspace)
    commit(enter, "vtim", release=True)
    compose("date")
    wait(lambda: len(candidates) >= 2 and candidates[1][:4].isdigit())
    assert not candidates[0][:4].isdigit()
    commit(" ", candidates[0])
    compose("v2+3")
    wait(lambda: candidates and candidates[0] == "5")
    commit(" ", "5")
    set_config("Shortcuts", "VMode", False)
    wait(lambda: not settings().get("v_mode", True))
    compose("vdate")
    wait(lambda: len(candidates) >= 2)
    assert not calendar_ready()
    commit(enter, "vdate")
    print("六种 V 日期和时间入口、时间快照、继续编辑、普通编码与计算器，通过")

    # 未回复的翻页和空格不能在新焦点恢复后提交。
    commits.clear()
    HOLD.touch()
    compose("shi")
    key(page_down)
    key(" ")
    context("FocusOut")
    # Fcitx 可在失焦时立即提交内嵌预编辑。此刻核心回复仍被冻结。
    wait(lambda: True)
    assert commits in ([], ["shi"]), commits
    commits.clear()
    context("FocusIn")
    HOLD.unlink()
    compose("dizhang")
    wait(lambda: "第5章" in candidates)
    assert not commits, commits
    key(escape)
    wait(lambda: not candidates)

    # 文件由外部工具修改，没有发送 ReloadAddonConfig。聚焦必须重建联网策略。
    ready = ROOT / "ready"
    wait(ready.exists, 55)
    for offline in (True, False):
        context("FocusOut")
        ready.unlink()
        CONFIG.write_text(json.dumps(dict(settings(), standalone=offline)))
        context("FocusIn")
        wait(lambda: ready.exists() and ready.read_text() == ("offline" if offline else "online"), 55)
        assert settings()["standalone"] is offline
        compose_snapshot("shi")
        wait(lambda: len(candidates) >= 3)
        commit(" ", candidates[0])
    print("丢失配置重载通知后重新聚焦，双向切换联网策略并可正常输入，通过")

    if not kimpanel:
        return
    # 与真实 Fcitx Kimpanel 模块握手。仅模拟面板提供的行数与显示接口。
    grid = "org.fcitx.WeTypeX.CandidateGrid"
    xml = f"""<node><interface name="{grid}">
        <method name="GetRows"><arg type="i" direction="out"/></method>
        <method name="SupportsCandidateActions"><arg type="b" direction="out"/></method>
        </interface><interface name="org.kde.impanel2">
        <method name="SetLookupTable">
        {''.join('<arg type="' + kind + '" direction="in"/>' for kind in ('as','as','as','b','b','i','i'))}
        </method></interface></node>"""
    table, rows = [], []

    def panel(bus, sender, path, interface, method, params, invocation):
        if method == "GetRows":
            rows.append(3)
            invocation.return_value(GLib.Variant("(i)", (3,)))
        elif method == "SupportsCandidateActions":
            invocation.return_value(GLib.Variant("(b)", (False,)))
        else:
            _, words, _, _, _, selected, _ = params.unpack()
            table[:] = [words, selected]
            invocation.return_value(None)

    info = Gio.DBusNodeInfo.new_for_xml(xml)
    for endpoint, proxy in zip(("/org/kde/impanel/candidate_grid", "/org/kde/impanel"), info.interfaces):
        bus.register_object(endpoint, proxy, panel, None, None)
    dbus = "org.freedesktop.DBus"
    for service in ("org.kde.impanel", "org.kde.kimpanel", grid):
        bus.call_sync(dbus, "/org/freedesktop/DBus", dbus, "RequestName",
                      GLib.Variant("(su)", (service, 0)), None, 0, 2000, None)
    wait(lambda: rows)
    context("SetCapability", "(t)", base & ~(1 << 39))

    def grid_start():
        compose_snapshot("shi")
        wait(lambda: table and len(table[0]) == 5)
        key(page_down)
        wait(lambda: len(table[0]) == 15 and table[1] == 5)
        key(right)
        wait(lambda: table[1] == 6)

    def selected_word():
        words, index = table
        return words[index] if 0 <= index < len(words) else ""

    grid_start()
    # 第 11 行第 2 项越过第一批的 50 个候选。先逐行等待，再阻塞补充请求。
    for _ in range(9):
        old = selected_word()
        key(page_down)
        wait(lambda: selected_word() and selected_word() != old)
    assert table[1] == 11
    expected = selected_word()
    key(escape)
    wait(lambda: len(table[0]) == 5)
    key(escape)
    wait(lambda: not table[0])
    def delayed_page():
        grid_start()
        HOLD.touch()
        for _ in range(9):
            key(page_down)

    delayed_page()
    commits.clear()
    key(" ")
    key(escape)
    HOLD.unlink()
    wait(lambda: len(table[0]) == 5)
    key(escape)
    wait(lambda: not table[0])
    delayed_page()
    assert not commits, commits
    commit(" ", expected, release=True)
    wait(lambda: not table[0])
    print("Kimpanel 三行候选跨批次保留列号，快速翻页后空格选择匹配，通过")


def run():
    args = ["fcitx5", "-D", "-k", "--disable=all",
            "--enable=keyboard,dbus,dbusfrontend,wetypex"]
    kimpanel = "--kimpanel" in sys.argv
    if kimpanel:
        args[-1] += ",kimpanel"
        args.append("--ui=kimpanel")
    with subprocess.Popen(args, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) as fcitx:
        try:
            client(kimpanel, fcitx.pid)
        finally:
            HOLD.unlink(missing_ok=True)
            fcitx.terminate()
            fcitx.wait(timeout=8)


if __name__ == "__main__":
    if len(sys.argv) == 1 or sys.argv[1].startswith("-"):
        launch()
    elif sys.argv[1] == "run":
        run()
    else:
        helper(sys.argv[1], sys.argv[2:])
