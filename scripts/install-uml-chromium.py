"""Stage a locally built, checksum-pinned ARM64 browser in a new UML disk."""
import hashlib
import os
from pathlib import Path
import re
import shutil
import sys
import tarfile
import tempfile


PROGRAMS = {'chrome', 'chrome-sandbox', 'chrome_crashpad_handler'}
LIBRARIES = {'libEGL.so', 'libGLESv2.so', 'libvulkan.so.1', 'libvk_swiftshader.so'}
REQUIRED = PROGRAMS | LIBRARIES | {
    'Chromium-LICENSE', 'ANGLE-LICENSE', 'Debian-copyright', 'icudtl.dat',
    'locales/en-US.pak', 'resources.pak', 'chrome_100_percent.pak',
    'chrome_200_percent.pak', 'vk_swiftshader_icd.json',
}
CAPABILITIES = 'uml-capabilities.txt'
VIEWPORT = b'wayland-egl-viewport-v1\n'
CAPABILITY_SETS = {VIEWPORT, VIEWPORT + b'mediacodec-ahb-v1\n'}
SNAPSHOTS = {'snapshot_blob.bin', 'v8_context_snapshot.bin'}


def unpack(stream, stage):
    seen = set()
    (stage / 'locales').mkdir(mode=0o755)
    with tarfile.open(fileobj=stream, mode='r:') as archive:
        for entry in archive:
            name = entry.name.removeprefix('./')
            if name == 'locales' and entry.isdir():
                continue
            if not entry.isfile() or not entry.size or name in seen or not (
                name in REQUIRED or name in SNAPSHOTS or name == CAPABILITIES or re.fullmatch(r'locales/[\w-]+\.pak', name)
            ):
                raise ValueError(f'Unexpected Chromium archive member: {name!r}')
            target = stage / name
            with archive.extractfile(entry) as src, target.open('xb') as dest:
                shutil.copyfileobj(src, dest, 1024 * 1024)
            if name == CAPABILITIES and (entry.size > max(map(len, CAPABILITY_SETS)) or
                                        target.read_bytes() not in CAPABILITY_SETS):
                raise ValueError('Unexpected Chromium capabilities')
            if name in PROGRAMS | LIBRARIES:
                with target.open('rb') as file:
                    elf = file.read(20)
                if elf[:6] != b'\x7fELF\x02\x01' or elf[18:20] != b'\xb7\x00':
                    raise ValueError(f'{name} is not an ARM64 ELF')
            target.chmod(0o755 if name in PROGRAMS else 0o644)
            seen.add(name)
    if REQUIRED - seen or not seen.intersection(SNAPSHOTS):
        raise ValueError('Incomplete Chromium runtime or missing V8 snapshot')


def install(guest, archive, digest):
    opt = guest / 'opt'
    target = opt / 'chromium-uml'
    if not opt.is_dir() or opt.is_symlink() or target.exists() or target.is_symlink():
        raise ValueError('Expected a fresh guest /opt without chromium-uml')
    with archive.open('rb') as stream:
        checksum = hashlib.sha256()
        while chunk := stream.read(1024 * 1024):
            checksum.update(chunk)
        if checksum.hexdigest() != digest:
            raise ValueError('Chromium SHA-256 mismatch')
        stream.seek(0)
        with tempfile.TemporaryDirectory(dir=opt, prefix='.chromium-') as directory:
            stage = Path(directory)
            unpack(stream, stage)
            (stage / 'archive.sha256').write_text(digest + '\n')
            # All files are newly created by the root image builder. Never
            # inherit owner IDs, setuid or writable modes from the archive.
            (stage / 'chrome-sandbox').chmod(0o4755)
            (stage / 'locales').chmod(0o755)
            stage.chmod(0o755)
            stage.rename(target)


if __name__ == '__main__':
    if os.geteuid() != 0 or len(sys.argv) != 4:
        sys.exit('Run as root in the image builder: GUEST ARCHIVE SHA256')
    install(Path(sys.argv[1]), Path(sys.argv[2]), sys.argv[3])
