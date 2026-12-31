#!/usr/bin/env bash
# 在不联网的临时容器中从已校验的软件包生成静态仓库。签名子密钥只从标准输入读取。
set -euo pipefail
export LC_ALL=C.UTF-8 HOME=/tmp/home GNUPGHOME=/tmp/home/.gnupg
base=https://fengying1314.github.io/WeTypeX-Next
native_package=$(cat /input/package-name)
case "$native_package" in
    fcitx5-wetypex|fcitx5-wetypex-next) ;;
    *) printf '无效的软件包名：%s\n' "$native_package" >&2; exit 1 ;;
esac
mkdir -p -m 700 "$GNUPGHOME"
gpg --batch --import
gpg --batch --dearmor -o /tmp/trusted.gpg /src/packaging/keys/wetypex-next.asc
gpg --batch --export | cmp - /tmp/trusted.gpg
key=$(gpg --batch --with-colons --list-secret-keys | awk -F: '$1=="fpr" && !found {print $10; found=1}')
test -n "$key"
sign() { gpg --batch -u "$key" --digest-algo SHA256 --detach-sign "$1"; }
cd /site
cp /src/packaging/keys/wetypex-next.asc .
tar -czf fcitx5-wetypex-next-bin.tar.gz -C /input/aur PKGBUILD .SRCINFO fcitx5-wetypex.install
sign fcitx5-wetypex-next-bin.tar.gz

# Arch 的数据库和包都使用独立签名，Pages 发布目录不保留符号链接。
for arch in x86_64 aarch64; do
    (
        mkdir -p "arch/$arch"
        cd "arch/$arch"
        cp /input/native/*-"$arch".pkg.tar.zst .
        sign ./*.pkg.tar.zst
        mkdir "/tmp/db-$arch"
        repo-add --sign --key "$key" "/tmp/db-$arch/wetypex-next.db.tar.gz" ./*.pkg.tar.zst
        cp -L "/tmp/db-$arch"/wetypex-next.{db,files}{,.sig} .
        gpgv --keyring /tmp/trusted.gpg wetypex-next.db.sig wetypex-next.db
    )
done

# 两种 deb 使用同一包名，各自独立的 suite 避免混装。
mkdir -p apt/pool/{stable,legacy}
cp /input/native/"$native_package"_*.deb apt/pool/stable/
cp /input/native/"$native_package"-legacy_*.deb apt/pool/legacy/
for suite in stable legacy; do
    (
        cd apt
        root="dists/$suite"
        for arch in amd64 arm64; do
            dst="$root/main/binary-$arch"
            mkdir -p "$dst"
            dpkg-scanpackages --arch "$arch" "pool/$suite" >"$dst/Packages"
            grep -Fx "Architecture: $arch" "$dst/Packages"
            gzip -n -9c "$dst/Packages" >"$dst/Packages.gz"
        done
        apt-ftparchive -o APT::FTPArchive::Release::Origin=WeTypeX-Next \
            -o APT::FTPArchive::Release::Suite="$suite" -o APT::FTPArchive::Release::Codename="$suite" \
            -o APT::FTPArchive::Release::Architectures="amd64 arm64" -o APT::FTPArchive::Release::Components=main \
            release "$root" >/tmp/Release
        mv /tmp/Release "$root/Release"
        gpg --batch -u "$key" --digest-algo SHA256 --clearsign -o "$root/InRelease" "$root/Release"
        gpg --batch -u "$key" --digest-algo SHA256 --armor --detach-sign -o "$root/Release.gpg" "$root/Release"
        gpgv --keyring /tmp/trusted.gpg "$root/InRelease"
    )
done

# RPM 在副本上添加包签名，生成索引之后再签署 repomd。
rpm --import wetypex-next.asc
for arch in x86_64 aarch64; do
    dir="rpm/$arch"
    mkdir -p "$dir"
    cp /input/native/*."$arch".rpm "$dir/"
    rpmsign --define "_gpg_name $key" --define "__gpg /usr/bin/gpg" \
        --define '_gpg_digest_algo sha256' --addsign "$dir"/*.rpm
    rpmkeys --checksig "$dir"/*.rpm
    createrepo_c --quiet "$dir"
    gpg --batch -u "$key" --digest-algo SHA256 --armor --detach-sign "$dir/repodata/repomd.xml"
done
cat >wetypex-next.repo <<REPO
[wetypex-next]
name=WeTypeX-Next
baseurl=$base/rpm/\$basearch/
enabled=1
gpgcheck=1
repo_gpgcheck=1
gpgkey=$base/wetypex-next.asc
REPO

# 导入已通过两种架构安装测试的 Fcitx5 扩展，分别签署提交和摘要。
ostree --repo=flatpak init --mode=archive-z2
for arch in x86_64 aarch64; do
    file="fcitx5-wetypex-flatpak-$arch"
    (
        cd "/input/$file"
        test "$(sha256sum "./$file.flatpak")" = "$(cat SHA256SUMS)"
    )
    flatpak build-import-bundle --gpg-sign="$key" --no-update-summary flatpak "/input/$file/$file.flatpak"
    ostree --repo=flatpak rev-parse "runtime/org.fcitx.Fcitx5.Addon.WeTypeX/$arch/stable"
done
flatpak build-update-repo --gpg-sign="$key" --title=WeTypeX-Next --default-branch=stable flatpak
cat >wetypex-next.flatpakrepo <<REPO
[Flatpak Repo]
Title=WeTypeX-Next
Url=$base/flatpak/
Homepage=https://github.com/FengYing1314/WeTypeX-Next
DefaultBranch=stable
GPGKey=$(base64 -w 0 /tmp/trusted.gpg)
REPO

[[ "$RELEASE_TAG" =~ ^v[0-9]+\.[0-9]+\.[0-9]+\.[0-9]+-[0-9]+$ ]]
cp /src/data/icons/hicolor/128x128/apps/fcitx5-wetypex.png icon.png
sed -e "s|@BASE@|$base|g" -e "s|@TAG@|$RELEASE_TAG|g" -e "s|@KEY@|$key|g" \
    -e "s|@NATIVE_PACKAGE@|$native_package|g" \
    /src/packaging/repositories/index.html >index.html
