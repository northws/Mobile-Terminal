#!/bin/bash
# UML boot shim and interactive console service. Never interpret exchange files as commands.
set -u
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
export HOME=/root TERM=xterm-256color LANG=C.UTF-8 DISPLAY=10.0.2.2:0
export GDK_BACKEND=x11 QT_X11_NO_MITSHM=1 LIBGL_ALWAYS_SOFTWARE=1
exec </dev/console >/dev/console 2>&1
if [[ $$ == 1 ]]; then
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
    # Boot a dedicated unit so Docker remains on demand and no getty
    # competes for con0. Keep standalone init for disks without both buses.
    if [[ ${uml_init:-systemd} == systemd && -x /lib/systemd/systemd && -f /lib/systemd/system/dbus.service &&
          -f /usr/lib/systemd/user/dbus.socket && ! -e /etc/mobile-terminal-legacy-init ]]; then
        mkdir -p /run/systemd/system
        cat >/run/systemd/system/mobile-terminal.service <<'UNIT'
[Unit]
Description=Mobile Terminal UML console
Wants=dbus.service systemd-logind.service user@1000.service
After=dbus.service systemd-logind.service user@1000.service
[Service]
ExecStart=/umarm-init console
Restart=on-failure
StandardOutput=journal+console
StandardError=journal+console
TimeoutStopSec=70
UNIT
        exec /lib/systemd/systemd --system --unit=mobile-terminal.service --show-status=no
    fi
fi
# systemd may have restored the template hostname before starting us.
hostname mobile-terminal-uml
# No udev rules run in the minimal guest. FUSE is required by the user portal.
if [[ -c /dev/fuse ]]; then chmod 0666 /dev/fuse; fi
# The minimal boot target does not run udev. Limit VGEM and udmabuf to
# the local desktop group. Leave the DRM primary node root-only.
for node in /dev/dri/renderD128 /dev/udmabuf; do
    if [[ -c $node ]]; then chgrp desktop "$node" && chmod 0660 "$node"; fi
done
runtime=/run/desktop
session=(dbus-run-session --)
if [[ $$ != 1 && -S /run/user/1000/bus ]]; then
    runtime=/run/user/1000
    session=(env DBUS_SESSION_BUS_ADDRESS=unix:path=$runtime/bus)
fi
desktop_dirs=/home/desktop/.local/share/flatpak/exports/share:/var/lib/flatpak/exports/share:/usr/local/share:/usr/share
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
    if [[ $$ != 1 ]]; then
        systemctl --no-block poweroff && exit 0
        echo 'Poweroff request failed.' >&2
        return 1
    fi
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
    runuser -u desktop -- env XDG_DATA_DIRS="$desktop_dirs" HOME=/home/desktop XDG_RUNTIME_DIR="$runtime" \
        "${session[@]}" "$@" >/dev/null 2>&1 || echo "$1 exited with status $?. If no window opened, check the selected display mode."
}

# The user manager has no DISPLAY. A GTK portal activated over D-Bus
# otherwise waits 25 seconds for a display on every GTK application start.
# Give the stock Debian service its own Waypipe connection on demand. Keep
# custom units and X11 sessions intact and never export an app's socket.
wayland_portal() {
    [[ $runtime == /run/user/1000 && -x /usr/libexec/xdg-desktop-portal-gtk ]] || return 0
    runuser -u desktop -- env XDG_RUNTIME_DIR="$runtime" "${session[@]}" /bin/bash <<'PORTAL'
set -eC
unit=xdg-desktop-portal-gtk.service
vendor=/usr/lib/systemd/user/$unit
[[ $(systemctl --user show -p FragmentPath --value "$unit") == "$vendor" ]] || exit 0
[[ -z $(systemctl --user show -p DropInPaths --value "$unit") ]] || exit 0
grep -qxF 'ExecStart=/usr/libexec/xdg-desktop-portal-gtk' "$vendor" || exit 0
folder=$XDG_RUNTIME_DIR/systemd/user/$unit.d
mkdir -p "$folder"
cat >"$folder/50-uml-wayland.conf" <<'UNIT'
[Service]
ExecStart=
ExecStart=/usr/local/bin/uml-wayland /usr/libexec/xdg-desktop-portal-gtk
UNIT
systemctl --user daemon-reload
PORTAL
}

publish_apps() {
    # Only the init process sees the control mount. Parse desktop files and
    # render icons without privileges, and publish only complete snapshots.
    cd /home/desktop || return 1
    runuser -u desktop -- env XDG_DATA_DIRS="$desktop_dirs" /usr/local/bin/uml-desktop watch | while read -r change; do
        rm -f "$control/apps-render-v1"
        if timeout 45 runuser -u desktop -- env XDG_DATA_DIRS="$desktop_dirs" /usr/local/bin/uml-desktop scan >"$control/apps.next"; then
            mv -f "$control/apps.next" "$control/apps.json" && touch "$control/apps-render-v1"
        fi
    done
}

# Modes travel in the same atomic marker as the application ID. Never parse
# command lines from the control directory or modify installed desktop files.
dock_launch() {
    local key=$1 choice=$2 gpu=off
    if [[ -f $control/virgl-ready && -f $control/desktop-gpu-v1 ]]; then
        gpu=virgl
        if [[ -f $control/desktop-vulkan ]]; then gpu=vulkan; fi
    fi
    case $choice in
        '') ;;
        software) gpu=off ;;
        virgl) [[ $gpu != off ]] || return 1 ;;
        zink|zink-turnip|vulkan|turnip) [[ $gpu == vulkan ]] || return 1 ;;
        *) return 1 ;;
    esac
    case $key in
        chromium|chromium-gpu)
            local browser=chromium profile=() option=--chromium
            if [[ $key == chromium-gpu ]]; then
                local dir=/home/desktop/.config/uml-gpu-chromium
                if [[ -x /opt/chromium-uml/chrome ]]; then
                    browser=/opt/chromium-uml/chrome
                    dir+=-uml
                    option=--chromium-uml
                fi
                profile=(--user-data-dir="$dir")
            fi
            case $choice in
                software) desktop_app "${bridge[@]}" "$browser" "${profile[@]}" "${flags[@]}" --no-first-run about:blank ;;
                virgl) desktop_app "${bridge[@]}" env UML_DOCK_BROWSER="$key" uml-gpu "$option" ;;
                vulkan|turnip) desktop_app "${bridge[@]}" env UML_DOCK_BROWSER="$key" uml-gpu --chromium-vulkan "$choice" ;;
            esac ;;
        mousepad)
            case $choice in
                software) desktop_app "${bridge[@]}" mousepad ;;
                virgl) desktop_app "${bridge[@]}" uml-gpu mousepad ;;
                zink) desktop_app "${bridge[@]}" uml-gpu --zink vulkan mousepad ;;
                zink-turnip) desktop_app "${bridge[@]}" uml-gpu --zink turnip mousepad ;;
            esac ;;
        *) desktop_app "${bridge[@]}" env UML_DESKTOP_GPU="$gpu" UML_DOCK_GPU="$choice" /usr/local/bin/uml-desktop launch "$key" ;;
    esac
}

watch_requests() {
    local wake_fd="" status
    while :; do
        if [[ -z $wake_fd ]]; then
            # Connect off the marker scan path, even when vec0 is down.
            exec {wake_fd}< <(socat -u TCP4:10.0.2.2:4053,connect-timeout=1 STDOUT 2>/dev/null)
        fi
        for action in shutdown start-docker mousepad chromium chromium-gpu; do
            [[ -f $control/req-$action ]] && rm "$control/req-$action" || continue
            case "$action" in
                shutdown) kill -USR1 "$$"; return ;;
                start-docker) mobile-terminal-docker & ;;
                mousepad) desktop_app "${bridge[@]}" mousepad & ;;
                chromium) desktop_app "${bridge[@]}" chromium "${flags[@]}" --no-first-run about:blank & ;;
                chromium-gpu)
                    if [[ $ozone == wayland && -x /opt/chromium-uml/chrome ]]; then
                        desktop_app uml-wayland uml-gpu --chromium-uml &
                    else
                        desktop_app "${bridge[@]}" uml-gpu --chromium &
                    fi ;;
            esac
        done
        for marker in "$control"/req-shell-*; do
            local ticket=${marker##*/req-shell-}
            [[ $ticket =~ ^[0-9a-f]{32}$ && -f $control/shell-v1 && -f $marker ]] || continue
            rm "$marker" || continue
            printf %s "$ticket" | desktop_app /usr/local/bin/uml-shell &
        done
        for marker in "$control"/req-app-*; do
            local key=${marker##*/req-app-} choice=''
            if [[ $key =~ ^(mousepad|chromium|chromium-gpu|[0-9a-f]{64})-(virgl|software|zink|zink-turnip|vulkan|turnip)$ ]]; then
                key=${BASH_REMATCH[1]}
                choice=${BASH_REMATCH[2]}
                [[ -f $control/dock-render-v1 ]] || continue
            elif [[ ! $key =~ ^[0-9a-f]{64}$ ]]; then
                continue
            fi
            [[ -f $marker ]] && rm "$marker" || continue
            dock_launch "$key" "$choice" &
        done
        IFS= read -r -N1 -t 5 -u "$wake_fd" wake
        status=$?
        # Timeout (>128) rescans. EOF reconnects at the legacy interval.
        if (( status > 0 && status <= 128 )); then
            exec {wake_fd}<&-
            wake_fd=""
            sleep 1
        fi
    done
}
cd /root || exit 1
mount -t hostfs -o control none "$control" || echo 'Control mount failed. Use exit to shut down.' >&2
# Extend only after Android has enlarged the sparse backing file. Never
# reformat, shrink or run fsck on a mounted filesystem. A failed or interrupted
# operation is retried after Android reads the superblock at the next boot.
if mountpoint -q "$control" && command -v resize2fs >/dev/null; then
    touch "$control/grow-supported"
    rm -f "$control/grow-failed"
    if [[ -f $control/grow-root ]]; then
        if resize2fs /dev/ubda; then
            sync
            rm -f "$control/grow-root"
        else
            touch "$control/grow-failed"
            echo 'Disk expansion failed. Check free space and restart UML to retry.' >&2
        fi
    fi
fi
bridge=()
ozone=x11
if [[ -f $control/native-wayland ]]; then
    unset DISPLAY
    export GDK_BACKEND=wayland QT_QPA_PLATFORM=wayland XDG_SESSION_TYPE=wayland
    bridge=(uml-wayland)
    ozone=wayland
    if [[ -x /usr/local/bin/uml-waypipe && -x /usr/local/bin/uml-wayland ]]; then
        wayland_portal || echo "GTK portal setup unavailable"
        if [[ -x /usr/local/bin/uml-gpu && -f /usr/local/lib/uml-gpu/libwayland-client.so.0 ]]; then
            touch "$control/wayland-gpu-v7"
            if [[ -x /usr/local/bin/uml-media && -s /usr/local/lib/uml-gpu/libvulkan_uml.so ]]; then
                touch "$control/wayland-gpu-v17r8"
                if [[ -s /usr/local/lib/uml-va/uml_drv_video.so ]] && grep -q -- '--vaapi' /usr/local/bin/uml-gpu; then
                    touch "$control/wayland-gpu-gl43-va1"
                    if LC_ALL=C grep -aqF UML_RESIZE /usr/local/lib/uml-gpu/libEGL.so.1 &&
                        LC_ALL=C grep -aqF UML_RESIZE /usr/local/lib/uml-gpu/swrast_dri.so &&
                        grep -qF disableTimestampQueries /usr/local/bin/uml-gpu; then
                        touch "$control/wayland-gpu-resize-v1"
                    fi
                fi
            fi
        fi
    fi
fi
if [[ -x /usr/local/bin/uml-browser && -x /usr/bin/chromium ]]; then
    install -d -m755 /run/mobile-terminal/applications
    cat >/run/mobile-terminal/applications/uml-browser.desktop <<'BROWSER'
[Desktop Entry]
Type=Application
Name=Chromium
Exec=/usr/local/bin/uml-browser %U
NoDisplay=true
MimeType=x-scheme-handler/http;x-scheme-handler/https;
BROWSER
    cat >/run/mobile-terminal/applications/mimeapps.list <<'MIME'
[Default Applications]
x-scheme-handler/http=uml-browser.desktop
x-scheme-handler/https=uml-browser.desktop
MIME
    desktop_dirs=/run/mobile-terminal:$desktop_dirs
    export BROWSER=/usr/local/bin/uml-browser XDG_SESSION_TYPE="$ozone"
    if [[ $runtime == /run/user/1000 ]]; then
        runuser -u desktop -- env XDG_RUNTIME_DIR="$runtime" XDG_DATA_DIRS="$desktop_dirs" "${session[@]}" \
            dbus-update-activation-environment --systemd XDG_DATA_DIRS XDG_SESSION_TYPE BROWSER \
            || echo 'Cannot register browser with the session bus.'
    fi
    touch "$control/browser-v1"
fi
# The default 15 s IPC deadline expired during slow ARM64 UML boots.
flags=(--ozone-platform="$ozone" --disable-gpu --ipc-connection-timeout=300)
# In-process Viz can block the Wayland event thread on close with two Ozone windows.
if [[ $ozone == x11 ]]; then flags+=(--in-process-gpu); fi
if [[ $ozone == wayland && -x /usr/local/bin/uml-desktop && -s /usr/local/lib/uml-gpu/swrast_dri.so ]] &&
    grep -q '^def desktop_gpu(' /usr/local/bin/uml-desktop; then
    touch "$control/desktop-gpu-v1"
    if grep -q UML_DOCK_GPU /usr/local/bin/uml-desktop && grep -q UML_DOCK_BROWSER /usr/local/bin/uml-gpu; then
        touch "$control/dock-render-v1"
    fi
fi
# Publish readiness after the launch protocol capabilities, including on cold boot.
if [[ $ozone == wayland && -x /usr/local/bin/uml-waypipe && -x /usr/local/bin/uml-wayland ]]; then
    touch "$control/wayland-v6"
fi
if [[ -x /usr/local/bin/uml-shell && -x /usr/bin/python3 ]]; then
    touch "$control/shell-v1"
fi
touch "$control/virgl-icd-v5" "$control/virgl-dock-v4" "$control/virgl-installed"
# Older disks using just the Wayland tool update keep their original login.
login=(/bin/bash --login -i)
if [[ $runtime == /run/user/1000 ]]; then login=("${session[@]}" "${login[@]}"); fi
login_home=/root
if [[ -x /usr/bin/sudo && -f /etc/sudoers.d/mobile-terminal ]]; then
    login_home=/home/desktop
    login=(setpriv --reuid=desktop --regid=desktop --init-groups env HOME="$login_home"
        USER=desktop LOGNAME=desktop XDG_DATA_DIRS="$desktop_dirs" XDG_RUNTIME_DIR="$runtime" "${login[@]}")
fi
if [[ -x /usr/local/bin/uml-desktop ]] && mountpoint -q "$control"; then
    publish_apps </dev/null &
fi
echo 'Mobile Terminal UML Debian. Use exit to power off, use sudo for administrative commands.'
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
    if (( !shutdown_requested )) && compgen -G "$control/live-shell-*" >/dev/null; then
        echo 'Other Bash tabs are active. Use the power menu to shut down UML.'
        kill "$watcher_pid" 2>/dev/null || true
        login_pid=
        continue
    fi
    shutdown_guest
done
