#!/bin/sh
# Builds a static OpenSSL to bundle into a wheel:  build_openssl.sh <Configure target> <output folder> [options...]
# The version is pinned: raise it (and the checksum) for every OpenSSL security release, then publish new wheels.
set -eu
VER=3.5.10
SHA=809c73022dfbda5dc7c6c6908cb838d59cbbace61c02f4e6b5cbf0b3c456ca03
target=$1; out=$2; shift 2
work=$(mktemp -d); cd "$work"
curl -fsSLO "https://github.com/openssl/openssl/releases/download/openssl-$VER/openssl-$VER.tar.gz"
echo "$SHA  openssl-$VER.tar.gz" | sha256sum -c -
tar xzf "openssl-$VER.tar.gz"; cd "openssl-$VER"
# --openssldir must be a system folder: OpenSSL reads its configuration from there on the user's machine
case $target in android-*) dir=/system/etc/security ;; *) dir=/etc/ssl ;; esac
./Configure "$target" no-shared no-tests no-apps no-docs no-module no-dso no-engine \
    --prefix="$out" --libdir=lib --openssldir="$dir" "$@"
make -j"$(nproc)" build_libs
make install_dev
cp LICENSE.txt "$out/OPENSSL-LICENSE.txt"
