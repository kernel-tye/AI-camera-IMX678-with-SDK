#!/bin/sh
# 重新编 opt_stage/bin/fsck.fat 和 mkfs.fat (dosfstools 4.2, GPL-3.0; 只给自己的相机用)。
# 板子 rootfs 只有 mkfs.vfat 没有 fsck, 卡的 FAT 一出错(录像时断电)内核就切只读, 循环录像删不了旧文件。
# 固件挂卡前跑 fsck.fat -a -w 自动修。2026-11-29 第一次编: sha256(tar.gz)=64926eeb...09b527, 静态 musl, strip 后 112KB。
set -e
W=${1:-/tmp/dosfs_build_$$}
mkdir -p "$W/dl" "$W/build"
cd "$W/dl"
curl -sSL -o dosfstools-4.2.tar.gz https://github.com/dosfstools/dosfstools/releases/download/v4.2/dosfstools-4.2.tar.gz
echo "64926eebf90092dca21b14259a5301b7b98e7b1943e8a201c7d726084809b527  dosfstools-4.2.tar.gz" | sha256sum -c -
tar xzf dosfstools-4.2.tar.gz
cd "$W/build"
PATH=/opt/linux/x86-arm/aarch64-v01c01-linux-musl-gcc/bin:$PATH
"$W/dl/dosfstools-4.2/configure" --host=aarch64-v01c01-linux-musl CC=aarch64-v01c01-linux-musl-gcc \
    --without-iconv LDFLAGS=-static CFLAGS=-Os >/dev/null
make -j8 >/dev/null
aarch64-v01c01-linux-musl-strip -o "$(dirname "$0")/../opt_stage/bin/fsck.fat" src/fsck.fat
aarch64-v01c01-linux-musl-strip -o "$(dirname "$0")/../opt_stage/bin/mkfs.fat" src/mkfs.fat
# mkfs.fat 也用 dosfstools 的: busybox mkfs.vfat 写的卷标 dosfstools 的 fsck 认为不合法, 会把它删掉
echo "ok: opt_stage/bin/fsck.fat mkfs.fat"
