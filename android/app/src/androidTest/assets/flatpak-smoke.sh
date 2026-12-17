#!/bin/bash
# Only on the disposable instrumentation disk. This local, generated
# repository never contacts a public remote or downloads a runtime.
set -euo pipefail
work=$(mktemp -d)
cd "$work"
arch=$(uname -m)
mkdir -p rt/usr/{bin,lib/aarch64-linux-gnu,etc} rt/files app/files/bin
cp -L /bin/dash rt/usr/bin/sh
cp -L /lib/aarch64-linux-gnu/libc.so.6 rt/usr/lib/aarch64-linux-gnu/
cp -L /lib/ld-linux-aarch64.so.1 rt/usr/lib/
ln -s aarch64-linux-gnu/libc.so.6 rt/usr/lib/libc.so.6
printf '[Runtime]\nname=org.example.ReviewPlatform\n' > rt/metadata
printf '[Application]\nname=org.example.ReviewTest\nruntime=org.example.ReviewPlatform/%s/test\ncommand=demo\n' "$arch" >app/metadata
printf '#!/usr/bin/sh\n[ -f /.flatpak-info ] && echo FLATPAK_SANDBOX_OK\n' > app/files/bin/demo
chmod +x app/files/bin/demo
flatpak build-export --runtime --files=usr repo rt test
flatpak build-finish app
flatpak build-export repo app test
flatpak --user remote-add --no-gpg-verify review-local "file://$work/repo"
flatpak --user install --noninteractive -y review-local org.example.ReviewPlatform org.example.ReviewTest
flatpak --user run org.example.ReviewTest | grep -Fx FLATPAK_SANDBOX_OK
flatpak --user uninstall -y org.example.ReviewTest org.example.ReviewPlatform
flatpak --user remote-delete review-local
