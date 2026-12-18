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

    def launch(options='', mode='virgl', choice='auto', name='editor', session='wayland'):
        entry.write_text(f"""[Desktop Entry]
Name=Test
Type=Application
Path={root}
Exec={root}/{name} "two words" {options} %U
X-UML-GPU={choice}
""")
        env = dict(PATH='/usr/bin:/bin', HOME=tmp, XDG_DATA_HOME=tmp, XDG_DATA_DIRS=tmp,
                   XDG_SESSION_TYPE=session, UML_DESKTOP_GPU=mode, LIBGL_ALWAYS_SOFTWARE='1')
        data = subprocess.check_output(['/usr/bin/python3', '-I', launcher, 'launch', key], env=env, timeout=10)
        cwd, args, child = json.loads(data)
        assert cwd == tmp and args[0] == 'two words' and '%U' not in args
        assert 'UML_DESKTOP_GPU' not in child and '--no-sandbox' not in args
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
    (app / 'resources/app.asar').unlink()
    args, child = launch(mode='vulkan')
    assert not args and 'UML_ANGLE_WAYLAND' not in child and child['VK_DRIVER_FILES'].endswith('/uml14.json')
    assert child['LD_LIBRARY_PATH'] == '/usr/local/lib/uml-vk14'
    (root / 'flatpak').write_bytes(exe.read_bytes())
    (root / 'flatpak').chmod(0o755)
    assert 'LD_LIBRARY_PATH' not in launch(name='flatpak', mode='vulkan')[1]
print('Desktop GIO, Electron, Zink and opt-out checks passed')
