#!/usr/bin/env bash
# 仅用于一次性 Arch 容器，不挂载凭据或宿主机的包数据库。
set -euo pipefail
arch=${1:?expected architecture}
[[ $(uname -m) == "$arch" ]]
name=fcitx5-wetypex-next-bin
native=(/input/native/*-"$arch".pkg.tar.zst)
[[ ${#native[@]} == 1 && -f ${native[0]} ]]

# ARM runner 的内核不支持 pacman 的 Landlock 下载规则。
flags=(--noconfirm)
if [[ $arch == aarch64 ]]; then
    flags+=(--disable-sandbox-filesystem)
fi
pacman -Syu "${flags[@]}"
# 用正式版同名包提供真实依赖和文件，检查切换时的冲突声明。
pacman -U "${flags[@]}" "${native[0]}"
read -r native_name version < <(pacman -Qp "${native[0]}")
pacman -Q "$native_name"
useradd -m builder
cd /home/builder
cp /input/aur/PKGBUILD /input/aur/*.install /input/native/*.pkg.tar.zst .
chown builder:builder PKGBUILD *.install *.pkg.tar.zst
runuser -u builder -- makepkg --verifysource --noconfirm
runuser -u builder -- makepkg --printsrcinfo > .SRCINFO
grep -Fx "pkgbase = $name" .SRCINFO
grep -Fx "pkgname = $name" .SRCINFO
runuser -u builder -- makepkg --noconfirm
pkg=$(runuser -u builder -- makepkg --packagelist)
[[ $(pacman -Qp "$pkg") == "$name $version" ]]
bsdtar -xOf "$pkg" .PKGINFO > /tmp/pkginfo
grep -Fx "arch = $arch" /tmp/pkginfo
grep -Fx 'conflict = fcitx5-wetypex' /tmp/pkginfo
grep -Fx 'conflict = fcitx5-wetypex-next' /tmp/pkginfo
grep -Fx "provides = fcitx5-wetypex=${version%-*}" /tmp/pkginfo
grep -Fx "provides = fcitx5-wetypex-next=${version%-*}" /tmp/pkginfo

pacman -R --noconfirm "$native_name"
pacman -U "${flags[@]}" "$pkg"
pacman -Qk "$name"
pacman -T fcitx5-wetypex fcitx5-wetypex-next
test -s "/usr/share/licenses/$name/LICENSE"
grep -Fx 'PACKAGE_UPDATES = False' /usr/bin/fcitx5-wetypex-update
