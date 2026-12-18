#!/usr/bin/env python3
"""Exercise the guest launcher as desktop, with a private XDG data directory."""
import base64
import hashlib
import json
import os
from pathlib import Path
import select
import subprocess
import sys
import tempfile

with tempfile.TemporaryDirectory() as temp:
    root = Path(temp)
    apps = root / 'applications'
    apps.mkdir()
    os.environ.update(XDG_DATA_HOME=temp, XDG_DATA_DIRS="/usr/share", HOME=temp)
    launcher = [sys.executable, '-I', sys.argv[1]]
    desktop = apps / 'demo.desktop'
    key = hashlib.sha256(desktop.name.encode()).hexdigest()
    target = root / 'file with spaces'
    icon = root / 'demo.svg'
    icon.write_text('<svg xmlns="http://www.w3.org/2000/svg" width="48" height="48">'
                    '<rect width="48" height="48" fill="red"/></svg>')
    body = ('[Desktop Entry]\nType=Application\nName=Dock Test\n'
            f'Exec=/usr/bin/touch "{target}" %U\nIcon={icon}\n')

    def scan():
        return [row for row in json.loads(subprocess.check_output([*launcher, "scan"])) if row["key"] == key]

    assert scan() == []
    desktop.write_text(body)
    row, = scan()
    assert row['name'] == 'Dock Test' and row['key'] == key
    assert base64.b64decode(row['icon']).startswith(b'\x89PNG\r\n\x1a\n')
    assert not target.exists()
    subprocess.run([*launcher, 'launch', key], check=True)
    assert target.exists()
    for hidden in ('NoDisplay', 'Hidden', 'Terminal'):
        desktop.write_text(body + hidden + '=true\n')
        assert scan() == []
    for section, name in [('Adwaita/48x48/legacy', 'utilities-terminal'),
                          ('Adwaita/48x48/categories', 'preferences-system'),
                          ('breeze/apps/48', 'custom-breeze')]:
        folder = root / 'icons' / section
        folder.mkdir(parents=True)
        (folder / (name + '.svg')).write_bytes(icon.read_bytes())
        desktop.write_text(body.replace(str(icon), name))
        assert scan()[0]['icon'] == row['icon']
    desktop.unlink()
    assert scan() == []
    assert subprocess.run([*launcher, 'launch', key], stderr=subprocess.DEVNULL).returncode != 0
    with subprocess.Popen([*launcher, 'watch'], stdout=subprocess.PIPE, bufsize=0) as watcher:
        def notification():
            assert select.select([watcher.stdout], [], [], 18)[0], 'No desktop change notification'
            assert watcher.stdout.readline() == b'changed\n'

        try:
            notification()
            desktop.write_text(body)
            notification()
            desktop.write_text(body.replace('Dock Test', 'Updated'))
            notification()
            assert scan()[0]['name'] == 'Updated'
            icon.write_text(icon.read_text().replace('red', 'green'))
            notification()
            assert scan()[0]['icon'] != row['icon']
            theme = root / 'icons/hicolor/scalable/apps'
            theme.mkdir(parents=True)
            desktop.write_text(body.replace(str(icon), 'demo-icon'))
            notification()
            (theme / 'demo-icon.svg').write_bytes(icon.read_bytes())
            notification()
            assert scan()[0]['icon']
            desktop.unlink()
            notification()
            assert not scan()
        finally:
            watcher.terminate()
    print('UML desktop launch, hidden entries, edits, icon changes and removal passed')
