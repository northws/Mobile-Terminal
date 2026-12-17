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
# No udev in this image. Bash process substitution and tools such as tee
# expect the usual descriptor aliases in the freshly mounted devtmpfs.
ln -sfn /proc/self/fd /dev/fd
ln -sfn /proc/self/fd/0 /dev/stdin
ln -sfn /proc/self/fd/1 /dev/stdout
ln -sfn /proc/self/fd/2 /dev/stderr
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
    # vec0 supports larger local display transfers. Keep external traffic
    # within umnetx's ordinary Ethernet datagram limit.
    ip route replace default via 10.0.2.2 mtu 1500
    rm -f /etc/resolv.conf
    printf 'nameserver 10.0.2.3\n' >/etc/resolv.conf
else
    echo 'UML vec0 missing. Check the BESS connection.' >&2
fi
control=/mnt/mobile-terminal-control
if mount -t hostfs -o exchange none /host; then
    mkdir -p /host/Downloads
    [ -e /root/Downloads ] || ln -s /host/Downloads /root/Downloads
    runuser -u desktop -- ln -sT /host/Downloads /home/desktop/Downloads 2>/dev/null || true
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
    # Desktop processes can still be closing writable files after TERM. Never
    # report a clean shutdown while ext4 is writable, even if poweroff would succeed.
    local attempt
    for attempt in {1..31}; do
        if mount -o remount,ro / 2>/dev/null; then
            echo 'Root remounted read-only.'
            /sbin/poweroff -f -d || /sbin/halt -f
            break
        fi
        if (( attempt == 31 )); then
            echo 'Shutdown paused. Close remaining writable files, then retry shutdown or type exit.' >&2
            return 1
        fi
        if (( attempt == 1 )); then echo 'Waiting for writable files to close...'; fi
        sleep 1
    done
    echo 'Guest shutdown failed.' >&2
    while :; do sleep 60; done
}

desktop_app() {
    cd /home/desktop || return 1
    runuser -u desktop -- env HOME=/home/desktop XDG_RUNTIME_DIR=/run/desktop \
        dbus-run-session -- "$@" >/dev/null 2>&1 || echo "$1 exited with status $?. If no window opened, check the selected display mode."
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

publish_apps() {
    # Only the init process sees the control mount. Parse desktop files and
    # render icons without privileges, and publish only complete snapshots.
    cd /home/desktop || return 1
    runuser -u desktop -- /usr/local/bin/uml-desktop watch | while read -r change; do
        if timeout 45 runuser -u desktop -- /usr/local/bin/uml-desktop scan >"$control/apps.next"; then
            mv -f "$control/apps.next" "$control/apps.json"
        fi
    done
}

watch_requests() {
    while :; do
        for action in shutdown start-docker mousepad xeyes chromium electron chromium-gpu electron-gpu gles virgl; do
            [[ -f $control/req-$action ]] && rm "$control/req-$action" || continue
            case "$action" in
                shutdown) kill -USR1 1; return ;;
                start-docker) mobile-terminal-docker & ;;
                xeyes) desktop_app xeyes & ;;
                mousepad) desktop_app "${bridge[@]}" mousepad & ;;
                chromium) desktop_app "${bridge[@]}" chromium "${flags[@]}" --no-first-run about:blank & ;;
                electron) desktop_app "${bridge[@]}" /opt/electron/electron "${flags[@]}" /opt/electron/demo.js & ;;
                chromium-gpu)
                    if [[ $ozone == wayland && -x /opt/chromium-uml/chrome ]]; then
                        desktop_app uml-wayland uml-gpu --chromium-uml &
                    else
                        desktop_app "${bridge[@]}" uml-gpu --chromium &
                    fi ;;
                electron-gpu) desktop_app "${bridge[@]}" uml-gpu --electron & ;;
                gles) gles_demo & ;;
                virgl)
                    (
                        if timeout 60 uml-gpu --check; then
                            echo 'VirGL ready. Run uml-gpu --chromium, uml-gpu --electron or uml-gpu PROGRAM.'
                            if [[ $ozone == wayland ]]; then
                                desktop_app uml-wayland uml-gpu uml-egl-window
                            else
                                desktop_app uml-gpu glxgears -geometry 320x320
                            fi
                        else
                            echo 'VirGL check failed. Use uml-gpu --check for diagnostics.' >&2
                        fi
                    ) & ;;
            esac
        done
        for marker in "$control"/req-app-*; do
            key=${marker##*/req-app-}
            [[ $key =~ ^[0-9a-f]{64}$ && -f $marker ]] && rm "$marker" || continue
            desktop_app "${bridge[@]}" /usr/local/bin/uml-desktop launch "$key" &
        done
        sleep 1
    done
}
cd /root || exit 1
mount -t hostfs -o control none "$control" || echo 'Control mount failed. Use exit to shut down.' >&2
bridge=()
ozone=x11
if [[ -f $control/native-wayland ]]; then
    unset DISPLAY
    export GDK_BACKEND=wayland QT_QPA_PLATFORM=wayland XDG_SESSION_TYPE=wayland
    bridge=(uml-wayland)
    ozone=wayland
    if [[ -x /usr/local/bin/uml-waypipe && -x /usr/local/bin/uml-wayland ]]; then
        if [[ -x /usr/local/bin/uml-egl-window && -x /usr/local/bin/uml-vk-window &&
              -f /usr/local/lib/uml-gpu/libwayland-client.so.0 ]]; then
            touch "$control/wayland-gpu-v7"
            if [[ -f /usr/local/lib/uml-gpu/uml-electron-drain.cjs ]]; then
                touch "$control/wayland-gpu-v8"
                if [[ -x /usr/local/bin/uml-docker-hello ]]; then
                    touch "$control/wayland-gpu-v10"
                    if [[ -s /usr/local/lib/uml-gpu/webgpu.html && -s /usr/local/lib/uml-webgpu/uml-chromium-video.cjs ]]; then
                        touch "$control/wayland-gpu-v13"
                        if [[ -x /usr/local/bin/uml-media ]] && grep -q -- '--chromium-video-ahb' /usr/local/bin/uml-gpu; then
                            touch "$control/wayland-gpu-v16"
                            if grep -aq UML_VK_MAP_STATS /usr/local/lib/uml-gpu/libvulkan_uml.so; then
                                touch "$control/wayland-gpu-v17r7"
                            fi
                        fi
                    fi
                    if [[ -x /usr/local/bin/uml-webgpu ]]; then touch "$control/wayland-gpu-v12"; fi
                    if [[ -x /usr/local/bin/uml-media ]]; then touch "$control/wayland-gpu-v11"; fi
                fi
            fi
        fi
        touch "$control/wayland-v6"
    fi
fi
# The default 15 s IPC deadline expired during slow ARM64 UML boots.
flags=(--ozone-platform="$ozone" --disable-gpu --ipc-connection-timeout=300)
# In-process Viz can block the Wayland event thread on close with two Ozone windows.
if [[ $ozone == x11 ]]; then flags+=(--in-process-gpu); fi
touch "$control/virgl-icd-v5" "$control/virgl-dock-v4" "$control/virgl-installed"
# Older disks using just the Wayland tool update keep their original login.
login=(/bin/bash --login -i)
login_home=/root
if [[ -x /usr/bin/sudo && -f /etc/sudoers.d/mobile-terminal ]]; then
    login_home=/home/desktop
    login=(setpriv --reuid=desktop --regid=desktop --init-groups env HOME="$login_home"
        USER=desktop LOGNAME=desktop XDG_RUNTIME_DIR=/run/desktop "${login[@]}")
    echo 'Logged in as desktop. Use sudo for administration inside UML.'
fi
if [[ -x /usr/local/bin/uml-desktop ]] && mountpoint -q "$control"; then
    publish_apps </dev/null &
fi
echo 'Mobile Terminal UML Debian. Use exit to power off, mobile-terminal-verify to test networking and Docker.'
while :; do
    # A shutdown request interrupts wait. If the disk stays busy, resume the
    # existing login shell or create one if the user already exited it.
    shutdown_requested=0
    trap 'shutdown_requested=1' USR1 TERM
    if [[ -z ${login_pid:-} ]] || ! kill -0 "$login_pid" 2>/dev/null; then
        (cd "$login_home" && exec setsid --ctty --wait "${login[@]}") </dev/console >/dev/console 2>&1 &
        login_pid=$!
    fi
    if mountpoint -q "$control"; then
        watch_requests </dev/null &
        watcher_pid=$!
    fi
    if (( !shutdown_requested )); then wait "$login_pid"; fi
    shutdown_guest
done
