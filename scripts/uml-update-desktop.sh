#!/bin/bash
# Run from a verified, root-owned copy on the guest. Replace PID 1 for the next boot.
set -euo pipefail
cd "$(dirname "$0")"
[[ $EUID == 0 && ${1:-} == --enable-passwordless-sudo ]] || {
    echo 'Run as guest root with --enable-passwordless-sudo to grant desktop guest admin access.' >&2
    exit 2
}
[[ $(dpkg --print-architecture) == arm64 && $(id -u desktop) == 1000 && $(id -g desktop) == 1000 ]]
getent group docker >/dev/null
sha256sum --quiet -c packages.sha256
sha256sum -c - <<'SUMS'
139cfce3cec132e4612197e8396f3c02f327d0bfa43a11b6ab1d5193a3e5d01d  /umarm-init
dcaea770c9c2781a6b8e4bca61353f75796d1d64e67d301006e59e1757a0fa1b  /usr/local/sbin/mobile-terminal-docker
c52cdff51774a2b3d64731b839cab5ff4b76c95d211c805289a7dddf51062c44  /usr/local/bin/mobile-terminal-verify
SUMS
for file in /umarm-init.before-desktop /etc/sudoers.d/mobile-terminal /usr/local/bin/{mobile-terminal-docker,uml-desktop}; do
    if [[ -e $file || -L $file ]]; then echo "Already exists: $file" >&2; exit 1; fi
done
bash -n uml-guest-init.sh
mkdir -p empty-sources
touch empty.list
DEBIAN_FRONTEND=noninteractive apt-get -o Dir::Etc::sourcelist="$PWD/empty.list" \
    -o Dir::Etc::sourceparts="$PWD/empty-sources" -o Dpkg::Use-Pty=0 --no-remove --no-install-recommends -y install "$PWD"/debs/*.deb
python3 -I -c 'import gi; gi.require_version("GdkPixbuf", "2.0"); from gi.repository import Gio, GdkPixbuf'
printf '%s\n' 'desktop ALL=(ALL:ALL) NOPASSWD: ALL' >mobile-terminal
visudo -cf mobile-terminal
visudo -c
grep -qw mobile-terminal-uml /etc/hosts || printf '127.0.1.1 mobile-terminal-uml\n' >>/etc/hosts
ln /umarm-init /umarm-init.before-desktop
install -m755 uml-desktop uml-shell uml-browser /usr/local/bin/
install -m755 uml-verify.sh /usr/local/bin/mobile-terminal-verify
install -m755 uml-docker-start.sh /usr/local/sbin/mobile-terminal-docker
ln -s ../sbin/mobile-terminal-docker /usr/local/bin/mobile-terminal-docker
install -m755 uml-guest-init.sh /umarm-init.next
install -m0440 mobile-terminal /etc/sudoers.d/mobile-terminal
usermod -aG docker desktop
mv -T /umarm-init.next /umarm-init
sync
echo 'Desktop installed. Exit UML normally and start it again.'
