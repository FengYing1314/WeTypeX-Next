#!/usr/bin/env python3
"""只从最新、完整且可追溯的正式版准备 Linux 发行渠道。"""
import argparse
import hashlib
from pathlib import Path
import shutil

from publish_release import read_asset, remote_manifest, retry, target_commit
from update_upstream import pages, release_files, release_version

ROOT = Path(__file__).resolve().parents[1]
ARCHES = ('x86_64', 'aarch64')


def select_release(tag):
    required = release_files(tag)
    releases = retry(lambda: pages('/releases'))
    public = [r for r in releases if not r['draft'] and not r['prerelease']]
    current = next((r for r in public if r['tag_name'] == tag), None)
    if not current:
        raise ValueError('expected a public stable release')
    if any(release_version(r['tag_name']) > release_version(tag) for r in public):
        return None
    assets = [a for a in current['assets'] if a['name'] in required]
    if (len(assets) != len(required) or {a['name'] for a in assets} != required
            or any(a['state'] != 'uploaded' or a['size'] <= 0 for a in assets)):
        raise ValueError('missing, duplicate or unfinished release assets')
    return current


def render_aur(directory, tag, manifest):
    release_files(tag)
    version, revision = tag[1:].split('-')
    template = ROOT / 'packaging/aur'
    text = (template / 'PKGBUILD.in').read_text()
    values = {'VERSION': version, 'REVISION': revision}
    for arch in ARCHES:
        values[arch.upper()] = manifest[f'fcitx5-wetypex-{tag[1:]}-{arch}.pkg.tar.zst']
    for key, value in values.items():
        placeholder = f'@{key}@'
        if text.count(placeholder) != 1:
            raise ValueError('unexpected AUR template: ' + placeholder)
        text = text.replace(placeholder, value)
    directory.mkdir()
    (directory / 'PKGBUILD').write_text(text)
    shutil.copyfile(template / 'fcitx5-wetypex.install', directory / 'fcitx5-wetypex.install')


def prepare(tag, directory):
    release = select_release(tag)
    if release is None:
        print('A newer stable release exists. Skipping historical release.')
        return
    sha = target_commit(tag)
    manifest = remote_manifest(release, tag)
    if not manifest:
        raise ValueError('release digests do not match SHA256SUMS')
    native = directory / 'native'
    native.mkdir(parents=True)
    for asset in release['assets']:
        name = asset['name']
        if name not in manifest or not name.endswith(('.pkg.tar.zst', '.deb', '.rpm')):
            continue
        data = read_asset(asset)
        if hashlib.sha256(data).hexdigest() != manifest[name]:
            raise ValueError('download checksum mismatch: ' + name)
        (native / name).write_bytes(data)
    if target_commit(tag) != sha:
        raise ValueError('release tag moved during preparation')
    render_aur(directory / 'aur', tag, manifest)
    (directory / 'commit').write_text(sha + '\n')
    print('Verified', tag, sha)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('tag')
    parser.add_argument('directory', type=Path)
    args = parser.parse_args()
    prepare(args.tag, args.directory)
