"""Run the compositor and Pi renderer against an instrumented host framebuffer."""
from pathlib import Path
import os, subprocess, sys, tempfile
here=Path(__file__).resolve().parents[1]
drivers=here.parents[1]/'driver'
with tempfile.TemporaryDirectory() as tmp:
    exe=Path(tmp)/'windows'
    subprocess.run([os.getenv('Q9A_HOST_CC','cc'),'-std=c11','-O2','-Wall','-Wextra','-Werror',
        '-fsanitize=address,undefined','-I'+str(here),here/'tests/usb/windows_test.c',
        drivers/'video/pi400/framebuffer.c',drivers/'usb/host/keyboard.c',drivers/'usb/host/bus.c',
        '-o',exe],check=True)
    scripts=here/'pi400/native/windows'
    staged=Path(sys.argv[1])/'rootfs/DD/CMDS' if len(sys.argv)>1 else scripts
    names=sorted(p.name for p in scripts.glob('w*'))
    names.remove('wreset')
    subprocess.run([exe,*(staged/n for n in names+['wreset'])],check=True)
