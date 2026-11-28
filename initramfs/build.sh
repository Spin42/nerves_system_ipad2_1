#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Build initramfs.gz from the finished target directory: BusyBox, the flash
# driver with its preparation modules and tools, and the firmware-environment
# reader. Called from post-createfs.sh with Buildroot's environment.
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
readelf=$(ls "$HOST_DIR"/bin/*-readelf | head -n 1)
linux=$(ls -d "$BUILD_DIR"/linux-[0-9]* | head -n 1)
moddir=$(find "$TARGET_DIR/lib/modules" -name k93_linux_nand.ko -printf '%h\n' | head -n 1)
prepdir=$(find "$TARGET_DIR/lib/modules" -name k93_fmi_stop.ko -printf '%h\n' | head -n 1)
[ -n "$moddir" ] && [ -n "$prepdir" ] || { echo "the k93-nand modules are missing from the target" >&2; exit 1; }
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

# A program from the target with the shared libraries it names.
add_program() { # list, target path
    echo "file $2 $TARGET_DIR$2 0755 0 0" >> "$1"
    "$readelf" -d "$TARGET_DIR$2" 2>/dev/null | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p' >> "$1.libs"
    "$readelf" -l "$TARGET_DIR$2" 2>/dev/null | sed -n 's/.*program interpreter: \/lib\/\(.*\)\]/\1/p' >> "$1.libs"
}
add_libraries() { # list
    seen=""
    while :; do
        todo=$(sort -u "$1.libs" | while read -r lib; do case " $seen " in *" $lib "*) ;; *) echo "$lib";; esac; done)
        [ -n "$todo" ] || break
        for lib in $todo; do
            seen="$seen $lib"
            path=$(find "$TARGET_DIR/lib" "$TARGET_DIR/usr/lib" -maxdepth 1 -name "$lib" | head -n 1)
            [ -n "$path" ] || { echo "library $lib is missing from the target" >&2; exit 1; }
            echo "file /lib/$lib $(readlink -f "$path") 0755 0 0" >> "$1"
            "$readelf" -d "$path" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p' >> "$1.libs"
        done
    done
}
skeleton() { # list, init script, busybox applets...
    list=$1; init=$2; shift 2
    : > "$list"; : > "$list.libs"
    for d in /bin /sbin /usr /usr/bin /usr/sbin /usr/lib /lib /lib/k93 /etc /proc /sys /dev /run /mnt /boot /tmp; do
        echo "dir $d 0755 0 0" >> "$list"
    done
    echo 'nod /dev/console 0600 0 0 c 5 1' >> "$list"
    echo "file /init $here/$init 0755 0 0" >> "$list"
    echo "file /common.sh $here/common.sh 0644 0 0" >> "$list"
    add_program "$list" /bin/busybox
    for applet in "$@"; do echo "slink /bin/$applet busybox 0777 0 0" >> "$list"; done
    echo "file /lib/k93/k93_linux_nand.ko $moddir/k93_linux_nand.ko 0644 0 0" >> "$list"
}
image() { # list, output
    "$linux/usr/gen_init_cpio" "$1" | gzip -9n > "$BINARIES_DIR/$2"
}

# The init scripts may use these BusyBox applets and no other program. The
# build stops if one of them is not enabled in the target's BusyBox.
applets="sh cat sleep usleep mount umount kill ip setsid cttyhack sync reboot dmesg ls rmmod insmod grep wc head tail cmp mkdir switch_root"
config=$(ls "$BUILD_DIR"/busybox-*/.config | head -n 1)
for applet in $applets; do
    name=$(echo "$applet" | tr a-z A-Z)
    [ "$name" != SH ] || name=ASH
    grep -q "^CONFIG_$name=y" "$config" || { echo "BusyBox applet $applet is not enabled; see busybox.fragment" >&2; exit 1; }
done

l="$work/list"
# shellcheck disable=SC2086
skeleton "$l" init $applets
for m in k93_fmi_stop k93_cdma_abort5 k93_cdma_abort_rest k93_iop_clock_off k93_cdma_pause5 k93_cdma_pause_rest; do
    echo "file /lib/k93/$m.ko $prepdir/$m.ko 0644 0 0" >> "$l"
done
echo 'dir /usr/lib/k93-nand 0755 0 0' >> "$l"
add_program "$l" /usr/lib/k93-nand/load-module-once
echo "file /usr/lib/k93-nand/k93-prepare $TARGET_DIR/usr/lib/k93-nand/k93-prepare 0755 0 0" >> "$l"
add_program "$l" /usr/sbin/fw_printenv
echo "file /etc/fw_env.config $TARGET_DIR/etc/fw_env.config 0644 0 0" >> "$l"
add_libraries "$l"
image "$l" initramfs.gz
ls -l "$BINARIES_DIR/initramfs.gz"
