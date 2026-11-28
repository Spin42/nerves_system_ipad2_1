#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Run the initramfs's own init script and programs on this computer, in a
# user-namespace chroot under ARM emulation, with the hardware replaced by
# mocks. The controller preparation is fed kernel messages captured from an
# iPad2,1, so its checks are exercised against what the modules really print.
#
#   test/initramfs.sh IMAGES-DIRECTORY
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
image=$(CDPATH= cd -- "$1" && pwd)/initramfs.gz
[ -s "$image" ] || { echo "no $image" >&2; exit 1; }
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

run() { # name, active slot, fixture -> the files $work/$name/tmp/{result,mounts}
    r="$work/$1"
    mkdir "$r"
    (cd "$r" && zcat "$image" | cpio -id --quiet --no-absolute-filenames 2>/dev/null) || true  # the console node needs root
    mkdir -p "$r/tmp"
    cp "$3" "$r/tmp/fixture"
    : > "$r/tmp/kmsg"; : > "$r/proc/modules"; : > "$r/dev/console"; : > "$r/dev/kmsg"; : > "$r/dev/ttyGS0"
    # The USB device controller, already configured by the host.
    mkdir -p "$r/sys/class/udc/usb" "$r/sys/class/net/usb0"
    : > "$r/sys/class/udc/usb/soft_connect"
    echo configured > "$r/sys/class/udc/usb/state"
    mock() { printf '#!/bin/sh\n%s\n' "$2" > "$r/sbin/$1"; chmod 755 "$r/sbin/$1"; }
    mock dmesg 'cat /tmp/kmsg'
    mock rmmod 'exit 0'
    mock usleep 'exit 0'
    mock ip 'echo "ip $*" >> /tmp/mounts'
    mock umount 'exit 0'
    mock reboot 'echo reboot >> /tmp/result'
    mock mount 'echo "$*" >> /tmp/mounts
case "$*" in *squashfs*) /bin/mkdir -p /mnt/sbin; /bin/cat /bin/busybox > /mnt/sbin/init;; esac'
    mock switch_root 'echo "switch_root $*" >> /tmp/result'
    mock cttyhack 'echo "recovery: $(cat /run/reason)" >> /tmp/result; exec sleep 60'
    mock fw_printenv "case \"\$2\" in nerves_fw_active) [ -n \"$2\" ] && echo \"$2\" ;; *) exit 1 ;; esac"
    # Loads a module: the kernel prints that module's lines, and the flash
    # driver's disk appears.
    cat > "$r/usr/lib/k93-nand/load-module-once" <<'MOCK'
#!/bin/sh
name=${1##*/}; name=${name%.ko}
case "$name" in
k93_linux_nand) : > /dev/k93nerves; : > /dev/k93nerves1; : > /dev/k93nerves2; : > /dev/k93nerves3 ;;
*)
    tag=${name#k93_}
    while case "$tag" in *_*) true ;; *) false ;; esac; do tag=${tag%%_*}-${tag#*_}; done
    grep "^k93-$tag-v1:" /tmp/fixture >> /tmp/kmsg ;;
esac
MOCK
    # The mocked squashfs mount fills in /mnt/sbin/init, which init checks
    # for being executable.
    mkdir -p "$r/mnt/sbin"; : > "$r/mnt/sbin/init"; chmod 755 "$r/mnt/sbin/init"
    timeout 25 unshare -r chroot "$r" /init > "$r/tmp/output" 2>&1 || true
}
expect() { # name, pattern in result
    grep -q "$2" "$work/$1/tmp/result" 2>/dev/null || {
        echo "initramfs test $1: expected '$2'" >&2
        cat "$work/$1/tmp/result" "$work/$1/tmp/output" 2>/dev/null | head -20 >&2
        exit 1
    }
}

good=$here/fixtures/prepare-kernel-log.txt
run slot-a a "$good"
expect slot-a 'switch_root -c /dev/console /mnt /sbin/init'
grep -q 'squashfs.*/dev/k93nerves1 /mnt' "$work/slot-a/tmp/mounts" || { echo "slot a did not mount partition 1" >&2; exit 1; }
grep -q '^connect$' "$work/slot-a/sys/class/udc/usb/soft_connect" || { echo "the USB port was not reconnected" >&2; exit 1; }
grep -q 'ip link set usb0 up' "$work/slot-a/tmp/mounts" || { echo "usb0 was not raised" >&2; exit 1; }
run slot-b b "$good"
expect slot-b 'switch_root -c /dev/console /mnt /sbin/init'
grep -q 'squashfs.*/dev/k93nerves2 /mnt' "$work/slot-b/tmp/mounts" || { echo "slot b did not mount partition 2" >&2; exit 1; }

# A controller that an earlier kernel already prepared refuses the step.
sed 's/^k93-iop-clock-off-v1: value=complete.*/k93-iop-clock-off-v1: value=refused no_write=1/' "$good" > "$work/refused.log"
run refused a "$work/refused.log"
expect refused 'recovery: The flash controller could not be prepared'

# A step whose result differs from the expected one stops the sequence.
sed 's/paused=0x00220004/paused=0x00000000/' "$good" > "$work/odd.log"
run odd a "$work/odd.log"
expect odd 'recovery: The flash controller could not be prepared'

run no-slot "" "$good"
expect no-slot 'recovery: The firmware environment names no active slot'
echo "initramfs: slot selection, controller preparation checks and recovery work under emulation"
