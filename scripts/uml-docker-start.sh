#!/bin/bash
# Accommodate slow starts under UML without racing dockerd's internal containerd timeout.
set -eu
if (( EUID != 0 )); then exec sudo -- /usr/local/sbin/mobile-terminal-docker; fi
exec 9>/run/mobile-terminal-docker.lock
flock -n 9 || { echo 'Docker is starting.'; exit 0; }
ready() { curl -fs --max-time 3 --unix-socket /run/docker.sock http://localhost/_ping | grep -qx OK; }
if ready; then echo 'Docker daemon is already running.'; exit 0; fi
start_service() {
    local name=$1
    shift
    local file=/run/mobile-terminal-$name.pid
    if [[ -r $file ]]; then
        read -r pid <"$file"
        if [[ $pid =~ ^[1-9][0-9]+$ && $(cat "/proc/$pid/comm" 2>/dev/null) == "$name" ]]; then return; fi
    fi
    nohup "$name" "$@" >"/var/log/mobile-terminal-$name.log" 2>&1 </dev/null 9>&- &
    pid=$!
    echo "$pid" >"$file"
}
failed() {
    echo "$1 did not become ready. See /var/log/mobile-terminal-$1.log" >&2
    exit 1
}
echo 'Starting containerd...'
start_service containerd
for _ in {1..120}; do
    kill -0 "$pid" 2>/dev/null || failed containerd
    [[ -S /run/containerd/containerd.sock ]] && break
    sleep 1
done
[[ -S /run/containerd/containerd.sock ]] || failed containerd
echo 'Starting Docker...'
start_service dockerd --containerd=/run/containerd/containerd.sock --host=unix:///var/run/docker.sock
for _ in {1..180}; do
    kill -0 "$pid" 2>/dev/null || failed dockerd
    if ready; then echo 'Docker daemon is ready.'; exit 0; fi
    sleep 1
done
failed dockerd
