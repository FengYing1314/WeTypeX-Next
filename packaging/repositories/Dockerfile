FROM debian:bookworm-slim@sha256:8fc23199a66929a35c183c2592c022cd5a99f07fd512fc0e1b9cee4b7329fe2c
RUN apt-get -o Acquire::Retries=3 update -qq && \
    DEBIAN_FRONTEND=noninteractive apt-get -o Acquire::Retries=3 install -y --no-install-recommends \
    apt-utils dpkg-dev rpm createrepo-c flatpak ostree zstd gnupg libarchive-tools \
    pacman-package-manager makepkg xz-utils python3
WORKDIR /tmp
