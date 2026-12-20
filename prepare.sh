#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu
arch=$1
root=$PWD/build/$arch
mkdir -p build/cache "$root"
while read -r target hash snapshot path; do
    case "$target" in host|"$arch") ;; *) continue ;; esac
    pkg=build/cache/${path##*/}
    if ! echo "$hash  $pkg" | sha256sum -c --status 2>/dev/null; then
        tmp=$(mktemp build/cache/download.XXXXXX)
        trap 'rm -f "$tmp"' EXIT
        curl -fsSL --retry 3 "https://deb.debian.org/debian/$path" -o "$tmp" ||
            curl -fsSL --retry 2 "https://snapshot.debian.org/file/$snapshot" -o "$tmp"
        echo "$hash  $tmp" | sha256sum -c -
        mv "$tmp" "$pkg"
        trap - EXIT
    fi
    dpkg-deb -x "$pkg" "$root"
done < packages.lock
for header in "$root"/usr/src/linux-headers-*-"$arch"/Makefile; do
    printf 'include %s/Makefile\n' "$root"/usr/src/linux-headers-*-common > "$header"
done
for option in MODULES PCI OF I2C SPI GPIOLIB HWMON BLK_DEV_INITRD RD_GZIP DEVTMPFS SYSFS PROC_FS; do
    grep -qx "CONFIG_$option=y" "$root"/boot/config-* || {
        echo "Missing CONFIG_$option for $arch" >&2
        exit 1
    }
done
touch "$root/.ready"
