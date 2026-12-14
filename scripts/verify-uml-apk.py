#!/usr/bin/env python3
"""Fail the build if AGP expanded the disk or stripped an executable."""
import hashlib
from pathlib import Path
import sys
from zipfile import ZipFile, ZIP_STORED

apk, libs = map(Path, sys.argv[1:])


def sha256(stream):
    with stream:
        digest = hashlib.sha256()
        while chunk := stream.read(1024 * 1024):
            digest.update(chunk)
        return digest.hexdigest()


with ZipFile(apk) as package:
    assets = 'assets/generated/uml/'
    image = package.getinfo(assets + 'debian-docker.imgz')
    if apk.stat().st_size > sum(item.compress_size for item in package.infolist()) + 16 * 1024 * 1024:
        raise SystemExit('Unexpected APK padding. Run a clean build after changing the disk image.')
    if image.compress_type != ZIP_STORED:
        raise SystemExit('The pre-compressed disk must be directly streamable')
    expected = package.read(assets + 'rootfs.sha256').decode().split()[0]
    if sha256(package.open(image)) != expected:
        raise SystemExit('UML disk checksum mismatch in APK')
    for name in ('uml', 'uml16k', 'stub', 'stub16k', 'umlconsole', 'umnetx', 'virgl'):
        path = f'arm64-v8a/lib{name}.so'
        if sha256(package.open('lib/' + path)) != sha256((libs / path).open('rb')):
            raise SystemExit(f'Packaged program differs from the checked ELF: {path}')
    for name in ('tawcroot', 'compositor', 'xwayland'):
        package.getinfo(f'lib/arm64-v8a/lib{name}.so')
    package.getinfo(assets + 'virgl-guest.tar')
    print(f'Verified 7 UML executables and {image.file_size} disk bytes ({expected})')
