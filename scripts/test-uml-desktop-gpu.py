#!/usr/bin/python3 -I
"""Run as desktop in Debian. Exercise actual GIO launch and field expansion."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

assert os.geteuid() != 0
launcher = Path(sys.argv[1] if len(sys.argv) > 1 else '/usr/local/bin/uml-desktop').resolve()
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    app = root / 'app'
    app.mkdir()
    (app / 'icudtl.dat').touch()
    (app / 'resources').mkdir()
    (app / 'resources/app.asar').touch()
    exe = app / 'editor'
    exe.write_text("""#!/usr/bin/python3 -I
import os, sys, json
print(json.dumps([os.getcwd(), sys.argv[1:], dict(os.environ)]))
""")
    exe.chmod(0o755)
    (root / 'editor').symlink_to(exe)
    (root / 'applications').mkdir()
    entry = root / 'applications/test.desktop'
    key = hashlib.sha256(entry.name.encode()).hexdigest()

    def launch(options='', mode='virgl', choice='auto', name='editor', session='wayland', dock='', prefix='', hint=None):
        entry.write_text(f"""[Desktop Entry]
Name=Test
Type=Application
Path={root}
Exec={prefix}{root}/{name} "two words" {options} %U
X-UML-GPU={choice}
""")
        env = dict(PATH='/usr/bin:/bin', HOME=tmp, XDG_DATA_HOME=tmp, XDG_DATA_DIRS=tmp,
                   XDG_SESSION_TYPE=session, UML_DESKTOP_GPU=mode, UML_DOCK_GPU=dock, LIBGL_ALWAYS_SOFTWARE='1')
        if hint:
            rows = json.loads(subprocess.check_output(['/usr/bin/python3', '-I', launcher, 'scan'], env=env, timeout=10))
            assert next(row for row in rows if row['key'] == key)['rendering'] == hint
        data = subprocess.check_output(['/usr/bin/python3', '-I', launcher, 'launch', key], env=env, timeout=10)
        cwd, args, child = json.loads(data)
        assert cwd == tmp and args[0] == 'two words' and '%U' not in args
        assert 'UML_DESKTOP_GPU' not in child and 'UML_DOCK_GPU' not in child and '--no-sandbox' not in args
        return args[1:], child

    flags, child = launch()
    assert '--use-angle=gles-egl' in flags and child['UML_ANGLE_WAYLAND'] == '1'
    assert child['GALLIUM_DRIVER'] == 'virpipe' and 'VK_DRIVER_FILES' not in child
    assert ('--in-process-gpu' in flags) == Path('/dev/dri/renderD128').is_char_device()
    assert not any(a.startswith('--disable-features=Vulkan') for a in launch('--disable-features=Other')[0])
    assert launch('--')[0] == ['--']
    assert launch('--use-angle=vulkan')[0] == ['--use-angle=vulkan']
    assert 'GALLIUM_DRIVER' not in launch('--disable-gpu')[1]
    for kwargs in (dict(mode='off'), dict(session='x11'), dict(choice='software'), dict(choice='zink')):
        args, child = launch(**kwargs)
        assert not args and 'GALLIUM_DRIVER' not in child and 'LD_LIBRARY_PATH' not in child
    flags, child = launch(mode='vulkan', choice='zink-turnip')
    assert not flags and child['MESA_LOADER_DRIVER_OVERRIDE'] == 'zink' and child['UML_VK_DRIVER'] == 'turnip'
    assert 'LIBGL_ALWAYS_SOFTWARE' not in child
    # Per-launch dock preference overrides the publisher hint only for this process.
    flags, child = launch(mode='vulkan', choice='software', dock='virgl')
    assert '--use-angle=gles-egl' in flags and child['GALLIUM_DRIVER'] == 'virpipe'
    flags, child = launch(mode='off', choice='zink', dock='software')
    assert '--disable-gpu' in flags and child['GALLIUM_DRIVER'] == 'llvmpipe'
    assert 'LD_LIBRARY_PATH' not in child and 'VK_DRIVER_FILES' not in child
    assert launch('--use-angle=vulkan', dock='software')[0] == ['--use-angle=vulkan']
    assert 'GALLIUM_DRIVER' not in launch(dock='bad-mode')[1]
    assert 'MESA_LOADER_DRIVER_OVERRIDE' not in launch(mode='virgl', dock='zink')[1]
    assert 'MESA_LOADER_DRIVER_OVERRIDE' not in launch(mode='vulkan', session='x11', dock='zink')[1]
    for dock, driver in [('zink', 'vulkan'), ('zink-turnip', 'turnip')]:
        flags, child = launch(mode='vulkan', choice='software', dock=dock)
        assert child['MESA_LOADER_DRIVER_OVERRIDE'] == 'zink' and child['UML_VK_DRIVER'] == driver
        assert not flags and 'X-UML-GPU=software' in entry.read_text()
    prefix = '/usr/bin/env CHECK=1 SECOND=ok '
    for dock in ('virgl', 'zink', 'zink-turnip', 'software'):
        flags, child = launch(mode='vulkan', choice='software', prefix=prefix, dock=dock, hint='software')
        assert child['CHECK'] == '1' and child['SECOND'] == 'ok' and child['SHELL'] == '/bin/bash'
        if dock.startswith('zink'):
            assert child['MESA_LOADER_DRIVER_OVERRIDE'] == 'zink'
            assert child['UML_VK_DRIVER'] == ('turnip' if dock == 'zink-turnip' else 'vulkan')
        else:
            assert child['GALLIUM_DRIVER'] == ('virpipe' if dock == 'virgl' else 'llvmpipe')
            assert ('--use-angle=gles-egl' if dock == 'virgl' else '--disable-gpu') in flags
    for prefix in ('/usr/bin/env -i ', '/usr/bin/env CHECK=1 /usr/bin/env ',
                   '/usr/bin/env PATH=/usr/bin ', '/usr/bin/env MESA_LOADER_DRIVER_OVERRIDE=other '):
        flags, child = launch(mode='vulkan', prefix=prefix, dock='virgl', hint='blocked')
        assert not flags and 'GALLIUM_DRIVER' not in child
    assert 'GALLIUM_DRIVER' not in launch('--disable-gpu', dock='virgl', hint='blocked')[1]
    (app / 'resources/app.asar').unlink()
    args, child = launch(mode='vulkan')
    assert not args and 'UML_ANGLE_WAYLAND' not in child and child['VK_DRIVER_FILES'].endswith('/uml14.json')
    assert child['LD_LIBRARY_PATH'] == '/usr/local/lib/uml-vk14'
    (root / 'flatpak').write_bytes(exe.read_bytes())
    (root / 'flatpak').chmod(0o755)
    assert 'LD_LIBRARY_PATH' not in launch(name='flatpak', mode='vulkan')[1]
print('Desktop GIO, Electron, Zink and opt-out checks passed')
