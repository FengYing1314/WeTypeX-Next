"""即使图形后端不可加载，也应能校验并转换 PNG。"""
import os
from pathlib import Path
import subprocess
import sys


def main(helper):
    image = Path(__file__).resolve().parents[1] / 'data/icons/hicolor/16x16/apps/fcitx5-wetypex.png'
    for data, status in [(image.read_bytes(), 0), (b'malformed', 65)]:
        output = subprocess.run([helper, '--normalize-image'], input=data,
                                env=dict(os.environ, DISPLAY='', WAYLAND_DISPLAY='',
                                         QT_QPA_PLATFORM='xcb'), capture_output=True, timeout=10)
        if output.returncode != status or (not status and not output.stdout.startswith(b'\x89PNG\r\n')):
            raise RuntimeError(f'无显示器图片转换失败，返回 {output.returncode}')


if __name__ == '__main__':
    main(sys.argv[1])
