#!/usr/bin/env python3
"""Fail the build if AGP expanded the disk or stripped an executable."""
import hashlib
from pathlib import Path
import sys
import tarfile
from zipfile import ZipFile, ZIP_STORED

apk, libs = map(Path, sys.argv[1:3])
release = sys.argv[3:] == ['--release']


def sha256(stream):
    with stream:
        digest = hashlib.sha256()
        while chunk := stream.read(1024 * 1024):
            digest.update(chunk)
        return digest.hexdigest()


with ZipFile(apk) as package:
    package.getinfo('assets/generated/wine-pe.so')
    with package.open('assets/generated/wine-tools.tar') as stream, tarfile.open(fileobj=stream, mode='r|') as tools:
        files = {part.name.removeprefix('./') for part in tools if part.isfile()}
        for driver in ('winewayland.so', 'system32/winewayland.drv', 'syswow64/winewayland.drv',
                       'runners/OFFICE/crypt32.dll', 'runners/OFFICE/wintrust.dll', 'licenses/Wine4Office-C2R-LICENSE',
                       'runners/OFFICE/d2d1.dll', 'runners/OFFICE/wined3d.dll', 'runners/OFFICE/user32.dll',
                       'runners/OFFICE/kernelbase.dll', 'licenses/Wine4Office-LGPL', 'licenses/Wine4Office-LICENSE',
                       'runners/WINE_1123/win32u.so', 'runners/WINE_1123/ntdll.so', 'runners/WINE_1123/winewayland.so', 'runners/WINE_1123/winex11.so',
                       'runners/PROTON_1103/winewayland.so', 'runners/CACHY_1204/wineserver',
                       'runners/GE_1120/winewayland.so', 'runners/CACHY_1204/winewayland.so',
                       'turnip-26.3.2.json', 'turnip-26.3.3.json', 'turnip-26.3.3/libvulkan_freedreno.so',
                       'winex11.so', 'office/libGL.so.1', 'office/mt-pe.so', 'licenses/Mesa-Xlib',
                       'lib/libdrm.so.2', 'licenses/libdrm2', 'lib/libwayland-client.so.0', 'lib/libxkbcommon.so.0', 'mt-ime.exe',
                       'lib/libvulkan_freedreno.so', 'lib/libvulkan.so.1', 'lib/libxcb-xfixes.so.0', 'winevulkan.so',
                       'system32/mt-xinput.dll', 'syswow64/mt-xinput.dll'):
            if driver not in files:
                raise SystemExit('Missing Wine component: ' + driver)
    if b'X-Resource' not in package.read('lib/arm64-v8a/libxwayland.so'):
        raise SystemExit('Rebuild XWayland with XRes for Wine container identification')
    addons = 'assets/generated/winetricks/'
    bundled = set()
    for name in ('defaults', 'liberation', 'wenquanyi', 'wenquanyizenhei'):
        path = addons + name + '.tzst'
        info = package.getinfo(path)
        spec = package.read(addons + name + '.spec').decode().strip()
        if info.compress_type != ZIP_STORED or spec != f'{name}.tzst,{info.file_size},{sha256(package.open(path))}':
            raise SystemExit('Invalid bundled Wine extension: ' + name)
        bundled.add(path)
    if any((item not in bundled and item.endswith(('.tzst', '/wine-winlator.zip', '/wine-gpu.zip', '/wine-addons.zip')))
           or ('wine4office-' in item and item.endswith('.tar.zst'))
           for item in package.namelist()):
        raise SystemExit('Do not bundle Winlator or Wine4Office runtime archives in the APK')
    if not any(item.startswith('lib/arm64-v8a/libzstd-jni-') for item in package.namelist()):
        raise SystemExit('Wine installer is missing the Zstandard decoder')
    assets = 'assets/generated/uml/'
    image = package.getinfo(assets + 'debian-docker.imgz')
    if apk.stat().st_size > sum(item.compress_size for item in package.infolist()) + 16 * 1024 * 1024:
        raise SystemExit('Unexpected APK padding. Run a clean build after changing the disk image.')
    if image.compress_type != ZIP_STORED:
        raise SystemExit('The pre-compressed disk must be directly streamable')
    expected = package.read(assets + 'rootfs.sha256').decode().split()[0]
    if sha256(package.open(image)) != expected:
        raise SystemExit('UML disk checksum mismatch in APK')
    for name in ('uml', 'uml16k', 'stub', 'stub16k', 'umlconsole', 'umnetx', 'virgl', 'vulkan_freedreno', 'waypipe'):
        path = f'arm64-v8a/lib{name}.so'
        if sha256(package.open('lib/' + path)) != sha256((libs / path).open('rb')):
            raise SystemExit(f'Packaged program differs from the checked ELF: {path}')
    for name in ('tawcroot', 'umlvideo', 'compositor', 'xwayland', 'xcb', 'Xau'):
        package.getinfo(f'lib/arm64-v8a/lib{name}.so')
    # Stale cross-build caches can include a working launcher without the
    # Debian sudo path check. Fail before shipping an unbootable Bash backend.
    if b'/usr/bin/sudo' not in package.read('lib/arm64-v8a/libtawcroot.so'):
        raise SystemExit('Rebuild tawcroot with upstream/tawc-debian-sudo.patch')
    if b'UMNETX_SHELL_PATH' not in package.read('lib/arm64-v8a/libumnetx.so'):
        raise SystemExit('Rebuild umnetx with the UML Bash route')
    package.getinfo(assets + 'waypipe-COPYING')
    with package.open(assets + 'wayland-guest.tar') as archive, tarfile.open(fileobj=archive, mode='r|') as tar:
        names = {Path(item.name).name for item in tar if item.isfile() and item.size and item.mode & 0o111}
        expected_wayland = {'uml-waypipe', 'uml-wayland', 'umarm-init', 'uml-browser', 'uml-shell'}
        if not release: expected_wayland.add('uml-docker-hello')
        if names != expected_wayland:
            raise SystemExit('Incomplete UML Wayland upgrade archive')
    with package.open(assets + 'virgl-guest.tar') as archive, tarfile.open(fileobj=archive, mode='r|') as tar:
        names = {Path(item.name).name for item in tar if item.isfile() and item.size}
        required = {'uml_drv_video.so', 'libva-COPYING', 'uml-prime.h', 'uml-desktop', 'uml-jobs', 'uml14.json', 'libvulkan.so.1', 'Loader-LICENSE', 'uml-webgpu', 'uml-webgpu.cjs',
                    'webgpu.html', 'webgpu-verify.js', 'video.html', 'uml-chromium-video.cjs',
                    'node', 'dawn.node', 'Node-LICENSE', 'Dawn-LICENSE', 'uml-media', 'uml-egl-window', 'uml-vk-window', 'libwayland-client.so.0', 'Wayland-COPYING',
                    'libGL.so.1', 'libEGL.so.1', 'libGLESv2.so.2', 'swrast_dri.so', 'uml-gpu-probe',
                    'uml-vk-check', 'uml-vk-dispatch', 'libvulkan_uml.so', 'uml.json', 'uml-gpu', 'uml-gpu-bench', 'uml-gpu-electron.js', 'uml-electron-drain.cjs', 'webgl.html', 'install.sh'}
        if release:
            fixtures = {'uml-webgpu', 'uml-webgpu.cjs', 'webgpu.html', 'webgpu-verify.js', 'dawn.node',
                        'uml-egl-window', 'uml-vk-window', 'uml-gpu-probe', 'uml-vk-check', 'uml-vk-dispatch',
                        'uml-gpu-bench', 'uml-gpu-electron.js', 'webgl.html', 'glxgears', 'es2gears_x11'}
            required -= fixtures
            if fixtures & names:
                raise SystemExit(f'Test fixtures in release: {sorted(fixtures & names)}')
        if required - names:
            raise SystemExit(f'Missing GPU tools: {sorted(required - names)}')
    print(f'Verified 9 UML executables and {image.file_size} disk bytes ({expected})')
