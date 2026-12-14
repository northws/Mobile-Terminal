#!/bin/bash
set -euo pipefail
uname -a
ps -p 1 -o args=
grep MemTotal /proc/meminfo
df -h /
mountpoint /host
ip route
getent ahostsv4 registry-1.docker.io
curl -4fsSL --max-time 30 -o /dev/null https://deb.debian.org/debian/
apt-get -o APT::Update::Error-Mode=any update
mobile-terminal-docker
for attempt in 1 2 3; do
    if docker pull hello-world; then break; fi
    [[ $attempt != 3 ]] || exit 1
    sleep 4
done
docker run --rm hello-world | grep -F 'Hello from Docker!'
