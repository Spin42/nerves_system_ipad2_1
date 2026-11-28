# SPDX-License-Identifier: GPL-2.0-only
# Functions of the initramfs init script. Sourced, not run.
export PATH=/sbin:/bin:/usr/sbin:/usr/bin
modules=/lib/k93
disk=/dev/k93nerves
driver_options='enable=1 recover_dirty=1 defer_checkpoint=1 blank_check=0 volume_name=Nerves'

# To the screen, and to the kernel log as an error so that it also reaches
# the serial console of the 30-pin connector.
say() {
    echo "nerves-ipad2: $*" > /dev/console
    echo "<3>nerves-ipad2: $*" > /dev/kmsg
}

# iBoot leaves the USB port in its own state. A disconnect and reconnect
# makes the host enumerate the Linux gadget afresh. The pauses are busy
# loops: the tick may depend on USB activity while the port is disconnected.
# The network interface is raised at once, and the host is given time to
# finish configuring the gadget, whose serial port it hangs up while it does.
usb_reconnect() {
    for u in /sys/class/udc/*/soft_connect; do [ ! -e "$u" ] || echo disconnect > "$u"; done
    n=0; while [ "$n" -lt 5000 ]; do n=$((n + 1)); done
    for u in /sys/class/udc/*/soft_connect; do [ ! -e "$u" ] || echo connect > "$u"; done
    n=0; while [ ! -d /sys/class/net/usb0 ] && [ "$n" -lt 20000 ]; do n=$((n + 1)); done
    ip link set usb0 up 2>/dev/null
    n=0; state=
    while [ "$state" != configured ] && [ "$n" -lt 60000 ]; do
        n=$((n + 1))
        for u in /sys/class/udc/*/state; do read -r state < "$u" || state=; done
    done
}

# Unread data on the gadget's serial function stalls its network function,
# so something always reads the port. The kernel hangs the port up whenever
# the host enumerates, hence the loop.
drain_serial() {
    setsid sh -c 'while :; do cat /dev/ttyGS0 > /dev/null 2>&1; sleep 1; done' &
    drain=$!
}
# The loop and the cat it is waiting for: setsid made them one process group.
stop_drain() {
    [ -z "${drain:-}" ] || kill -- "-$drain" 2>/dev/null
    drain=
}

# Hands the port to the root filesystem. One reader that is never stopped
# bridges the time until the root filesystem's own drain starts: a single
# process keeps running after switch_root frees the initramfs, where the
# loop would no longer find its programs. It is started before the loop
# stops, so the port is never left unread.
hand_over_serial() {
    cat /dev/ttyGS0 > /dev/null 2>&1 &
    stop_drain
}

# Nothing else can be done: a root shell on the USB serial port (the host's
# /dev/ttyACM0), restarted when it exits. The reason is kept in /run/reason.
# The iPad returns to iOS by itself after ten minutes, at once with
# "reboot -f", and never while /run/stay exists.
recovery() {
    say "$*"
    echo "$*" > /run/reason
    say 'Recovery shell on the USB serial port; back to iOS in 10 minutes.'
    stop_drain
    ( sleep 600; [ -e /run/stay ] || reboot -f ) &
    while :; do
        setsid cttyhack sh < /dev/ttyGS0 > /dev/ttyGS0 2>&1
        sleep 1
    done
}

early_mounts() {
    mount -t proc proc /proc
    mount -t sysfs sysfs /sys
    mount -t devtmpfs devtmpfs /dev 2>/dev/null || true
    mount -t tmpfs tmpfs /run
}

wait_for() { # path, tenths of a second
    tries=0
    while [ ! -e "$1" ] && [ "$tries" -lt "$2" ]; do tries=$((tries + 1)); usleep 100000; done
    [ -e "$1" ]
}
