"""剪贴板同步状态。远端游标属于设备组，本机基准只在连续观察期间有效。"""
from dataclasses import dataclass
import hashlib
import time


@dataclass
class ClipboardCursor:
    group_id: int = 0
    remote_version: int = 0
    local_kind: str = ""
    local_digest: str = ""
    enabled: bool = False
    baseline_pending: bool = True
    generation: str = ""

    @classmethod
    def restore(cls, snapshot, continuous=False):
        try:
            cursor = cls(int(snapshot.get("group_id", 0)), int(snapshot.get("remote_version", 0)))
        except (TypeError, ValueError):
            return cls()
        cursor.local_kind = snapshot.get("local_kind", "")
        cursor.local_digest = snapshot.get("local_digest", "")
        cursor.enabled = bool(snapshot.get("clipboard_enabled"))
        cursor.generation = snapshot.get("clipboard_generation", "")
        if continuous and cursor.enabled and cursor.local_digest:
            cursor.baseline_pending = bool(snapshot.get("clipboard_baseline_pending", False))
        return cursor

    def snapshot(self):
        return dict(group_id=self.group_id, remote_version=self.remote_version,
                    local_kind=self.local_kind, local_digest=self.local_digest,
                    clipboard_enabled=self.enabled, clipboard_baseline_pending=self.baseline_pending,
                    clipboard_generation=self.generation)

    def select_group(self, group, generation=""):
        if generation != self.generation:
            self.generation = generation
            self.baseline_pending = True
        group_id = int(group.get("group_id", 0))
        if self.group_id != group_id:
            self.group_id = group_id
            self.remote_version = 0
            self.baseline_pending = True
        self.enabled = bool(group_id and int(group.get("func_switch", 0)) & 1)
        if not self.enabled:
            self.baseline_pending = True

    def observe(self, local):
        """只在读到有效本地值后建立基准；失败不能授权发送或覆盖。"""
        if not self.enabled or local is None:
            return None
        kind, _, digest = local[:3]
        if self.baseline_pending:
            self.remember(local)
            self.baseline_pending = False
        return (kind, digest) != (self.local_kind, self.local_digest)

    def remember(self, local, version=0):
        self.local_kind, self.local_digest = local[0], local[2]
        self.remote_version = max(self.remote_version, version)

    def remote(self, group):
        version = int(group.get("clipboard_version", 0))
        if not self.enabled or self.baseline_pending or version <= self.remote_version:
            return None
        expire = int(group.get("clipboard_expire_at", 0))
        if 0 < expire < 100000000000:
            expire *= 1000
        sender = int(group.get("clipboard_from_uin", 0))
        if ((expire and expire <= int(time.time() * 1000)) or
                (sender and sender == int(group.get("self_uin", 0)))):
            self.remote_version = version
            return None
        return version

    def received(self, kind, data, version):
        self.remember((kind, data, hashlib.sha256(data).hexdigest()), version)
