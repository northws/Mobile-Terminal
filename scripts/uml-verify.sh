#!/bin/bash
set -euo pipefail
if (( EUID != 0 )); then exec sudo -- /usr/local/bin/mobile-terminal-verify; fi
stage() { printf 'UML-CHECK %s\n' "$1"; }
stage kernel
uname -a
ps -p 1 -o args=
grep MemTotal /proc/meminfo
df -h /
stage files
[[ $(cat <(printf fd-ok)) == fd-ok ]]
mountpoint /host
ip route
stage dns
getent ahostsv4 registry-1.docker.io
stage https
curl -4fsSL --max-time 30 -o /dev/null https://deb.debian.org/debian/
stage apt
apt-get -o APT::Update::Error-Mode=any update
stage daemon
mobile-terminal-docker
stage pull
for attempt in 1 2 3; do
    if docker pull hello-world; then break; fi
    if [[ $attempt == 3 ]]; then
        echo 'Cannot pull hello-world from Docker Hub. Check registry-1.docker.io and auth.docker.io connectivity.' >&2
        exit 1
    fi
    sleep 4
done
stage run
docker run --rm hello-world | grep -F 'Hello from Docker!'
