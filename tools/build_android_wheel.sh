#!/bin/sh
# Cross-builds one Android wheel with the NDK:  build_android_wheel.sh armeabi_v7a|arm64_v8a|x86_64
# (run on x86-64 Linux with ANDROID_NDK_ROOT set and `pip install setuptools wheel`)
set -eu
abi=$1
case $abi in
    armeabi_v7a) triple=armv7a-linux-androideabi; ssl=android-arm ;;
    arm64_v8a)   triple=aarch64-linux-android;    ssl=android-arm64 ;;
    x86_64)      triple=x86_64-linux-android;     ssl=android-x86_64 ;;
    *) echo "unknown ABI: $abi"; exit 2 ;;
esac
API=24                                   # Android 7, the oldest Termux supports
root=$(cd "$(dirname "$0")/.." && pwd)
tools=$ANDROID_NDK_ROOT/toolchains/llvm/prebuilt/linux-x86_64/bin
PATH=$tools:$PATH; export PATH
deps=$(mktemp -d)
sh "$root/tools/build_openssl.sh" "$ssl" "$deps" "-D__ANDROID_API__=$API"
cd "$root"
rm -rf build dist
CC="$tools/$triple$API-clang" AR="$tools/llvm-ar" CAELIX_TARGET=android CAELIX_OPENSSL="$deps" \
    pip wheel . --no-deps --no-build-isolation -w dist
python3 -m wheel tags --remove --platform-tag "android_${API}_$abi" dist/*.whl
mkdir -p wheelhouse; mv dist/*.whl wheelhouse/
