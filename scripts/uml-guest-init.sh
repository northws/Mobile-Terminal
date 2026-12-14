#!/bin/bash
# PID 1 on the UML disk. Never interpret exchange files as commands.
set -u
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
export HOME=/root TERM=xterm-256color LANG=C.UTF-8 DISPLAY=10.0.2.2:0
export GDK_BACKEND=x11 QT_X11_NO_MITSHM=1 LIBGL_ALWAYS_SOFTWARE=1
exec </dev/console >/dev/console 2>&1
mount -t proc proc /proc
mount -t sysfs sysfs /sys
mountpoint -q /dev || mount -t devtmpfs devtmpfs /dev
mkdir -p /dev/pts /dev/shm /run /host /mnt/mobile-terminal-control
mount -t devpts -o gid=5,mode=620 devpts /dev/pts
mount -t tmpfs -o mode=1777 tmpfs /dev/shm
mount -t tmpfs -o mode=1777 tmpfs /tmp
mount -t tmpfs tmpfs /run
mount -t cgroup2 cgroup2 /sys/fs/cgroup
mount -o remount,rw /
hostname mobile-terminal-uml
ip link set lo up
if ip link show vec0 >/dev/null 2>&1; then
    ip link set vec0 up
    ip address replace 10.0.2.15/24 dev vec0
    ip route replace default via 10.0.2.2
    rm -f /etc/resolv.conf
    printf 'nameserver 10.0.2.3\n' >/etc/resolv.conf
else
    echo 'UML vec0 missing. Check the BESS connection.' >&2
fi
control=/mnt/mobile-terminal-control
if mount -t hostfs -o exchange none /host; then
    mkdir -p /host/Downloads
    [ -e /root/Downloads ] || ln -s /host/Downloads /root/Downloads
else
    echo 'File exchange unavailable.' >&2
fi
install -d -o desktop -g desktop -m 700 /run/desktop

shutdown_guest() {
    trap '' USR1 TERM INT
    if [[ -n ${watcher_pid:-} ]]; then kill "$watcher_pid" 2>/dev/null || true; fi
    echo 'Stopping UML Debian...'
    for service in dockerd containerd; do
        [[ -r /run/mobile-terminal-$service.pid ]] || continue
        read -r pid <"/run/mobile-terminal-$service.pid"
        if [[ $pid =~ ^[1-9][0-9]+$ && $(cat "/proc/$pid/comm" 2>/dev/null) == "$service" ]]; then
            kill -TERM "$pid"
            for _ in {1..30}; do kill -0 "$pid" 2>/dev/null || break; sleep 1; done
        fi
    done
    # PID 1 belongs to the guest. Give remaining guest sessions time to exit.
    if [[ $$ == 1 ]]; then
        kill -TERM -1 2>/dev/null || true
        sleep 2
    fi
    sync
    mount -o remount,ro / || echo 'Root still busy during shutdown.' >&2
    /sbin/poweroff -f -d || /sbin/halt -f
    echo 'Guest shutdown failed.' >&2
    while :; do sleep 60; done
}

desktop_app() {
    cd /home/desktop || return 1
    runuser -u desktop -- env HOME=/home/desktop XDG_RUNTIME_DIR=/run/desktop DISPLAY="$DISPLAY" \
        dbus-run-session -- "$@" >/dev/null 2>&1 || echo "Unable to start $1. Check DISPLAY and Xwayland."
}

gles_demo() {
    # Request the fixed GLES scene through the private control mount, then await pixel verification.
    rm -f "$control/gles-pass" "$control/gles-fail"
    touch "$control/draw-rgb" || return 1
    for _ in {1..120}; do
        if [[ -e $control/gles-pass ]]; then echo 'Adreno GLES RGB readback passed.'; return; fi
        if [[ -e $control/gles-fail ]]; then echo 'Adreno GLES verification failed.'; return 1; fi
        sleep 1
    done
    rm -f "$control/draw-rgb"
    echo 'GLES request timed out.'
}

watch_requests() {
    while :; do
        for action in shutdown start-docker mousepad xeyes chromium electron gles; do
            [[ -f $control/req-$action ]] && rm "$control/req-$action" || continue
            case "$action" in
                shutdown) kill -USR1 1; return ;;
                start-docker) mobile-terminal-docker & ;;
                mousepad|xeyes) desktop_app "$action" & ;;
                chromium) desktop_app chromium --ozone-platform=x11 --in-process-gpu --disable-gpu --no-first-run about:blank & ;;
                electron) desktop_app /opt/electron/electron --ozone-platform=x11 --in-process-gpu --disable-gpu /opt/electron/demo.js & ;;
                gles) gles_demo & ;;
            esac
        done
        sleep 1
    done
}
cd /root || exit 1
trap shutdown_guest USR1 TERM
if mount -t hostfs -o control none "$control"; then
    watch_requests </dev/null &
    watcher_pid=$!
else
    echo 'Control mount failed. Use exit to shut down.' >&2
fi
echo 'Mobile Terminal UML Debian. Use exit to power off, mobile-terminal-verify to test networking and Docker.'
setsid --ctty --wait /bin/bash --login -i </dev/console >/dev/console 2>&1 &
wait "$!"
shutdown_guest
