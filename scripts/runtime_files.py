"""运行时文件落盘、原子交换与资源链接。"""
import ctypes
import errno
import os
from pathlib import Path
import tempfile
import uuid


def install_theme_file(path, contents):
    """只补缺失文件，保留自定义主题和用户管理的符号链接。"""
    if path.parent.is_symlink() or path.is_symlink() or path.exists():
        return
    path.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
    # 不继承只读包目录/文件的权限，也不覆盖并发创建的同名文件。
    with tempfile.NamedTemporaryFile(dir=path.parent) as output:
        output.write(contents)
        output.flush()
        try:
            os.link(output.name, path)
        except FileExistsError:
            pass


def sync_directory(path):
    fd = os.open(path, os.O_RDONLY | os.O_DIRECTORY)
    try:
        os.fsync(fd)
    finally:
        os.close(fd)


def sync_tree(path):
    for directory, _children, files in os.walk(path, followlinks=False):
        for name in files:
            file = Path(directory) / name
            if file.is_symlink() or not file.is_file():
                continue
            fd = os.open(file, os.O_RDONLY | os.O_CLOEXEC)
            try:
                os.fsync(fd)
            finally:
                os.close(fd)
    for directory, _children, _files in os.walk(path, topdown=False, followlinks=False):
        sync_directory(directory)


def exchange(left, right):
    """Linux permits exchanging a nonempty legacy directory with a symlink."""
    libc = ctypes.CDLL(None, use_errno=True)
    rename = getattr(libc, 'renameat2', None)
    if rename is None:
        raise OSError(errno.ENOSYS, 'atomic directory exchange is unavailable')
    rename.argtypes = (ctypes.c_int, ctypes.c_char_p, ctypes.c_int,
                       ctypes.c_char_p, ctypes.c_uint)
    if rename(-100, os.fsencode(left), -100, os.fsencode(right), 2):
        error = ctypes.get_errno()
        raise OSError(error, os.strerror(error))
    sync_directory(Path(left).parent)


def relative_target(path, target):
    # 内核从真实父目录解释相对链接。目标里的 runtime 必须随以后切换而变化。
    return os.path.relpath(target, path.parent.resolve(strict=True))


def replace_link(path, target):
    temporary = path.with_name('.' + path.name + '-' + uuid.uuid4().hex)
    temporary.symlink_to(target)
    try:
        os.replace(temporary, path)
        sync_directory(path.parent)
    finally:
        if temporary.is_symlink():
            temporary.unlink()


def point(path, target, legacy_backup=None):
    path = Path(path)
    link = relative_target(path, target)
    if path.exists() and not path.is_symlink():
        if legacy_backup is None:
            raise ValueError('legacy directory needs a preserved destination')
        # 直接与已记入日志的备份名交换，避免崩溃时旧目录留在随机临时名下。
        legacy_backup = Path(legacy_backup)
        legacy_backup.symlink_to(link)
        try:
            exchange(path, legacy_backup)
            sync_directory(legacy_backup.parent)
            return
        except OSError as error:
            if not legacy_backup.is_symlink() or error.errno not in (
                    errno.ENOSYS, errno.EINVAL, errno.EOPNOTSUPP):
                raise
        finally:
            if legacy_backup.is_symlink():
                legacy_backup.unlink()
        # 老内核在独占运行时锁下使用两次重命名，恢复逻辑也能处理其间的中断。
        os.rename(path, legacy_backup)
        sync_directory(path.parent)
        sync_directory(legacy_backup.parent)
    replace_link(path, link)


def restore_asset_link(path, target, backup, previous):
    # 中断后用户可能已接管路径，只撤销指向本次运行时的链接。
    if path.is_symlink():
        if os.readlink(path) != relative_target(path, target):
            return
    elif path.exists():
        return
    if backup.exists() and not backup.is_symlink():
        path.unlink(missing_ok=True)
        os.rename(backup, path)
        sync_directory(backup.parent)
    elif previous is not None:
        replace_link(path, previous)
        return
    elif path.is_symlink():
        path.unlink()
    sync_directory(path.parent)
