"""Read, reject writes, unplug and reinsert a removable FAT32 disk in QEMU."""
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import tempfile
import time

repo = Path(__file__).resolve().parents[3]
sys.path[:0] = [str(repo / subdir) for subdir in
                ('tools/image/x86', 'tools/image/common', 'tools', 'packaging', 'kernel/ports/x86_64/uefi')]
from macpro_image import build_image
from q9_qmp import qmp
from release import fat
from test_q9_volume import START, prepare
from test_usb import exchange


def fat_image(work, name, files):
    folder = work / name
    folder.mkdir()
    return fat(files, folder)


def test(out, work, controller):
    root = out / 'rootfs/Q9X64'
    files = {path.relative_to(root.parent).as_posix(): path.read_bytes()
             for path in root.rglob('*') if path.is_file()}
    files['Q9X64/FILES/SATA.TXT'] = b'sata-online\r'
    source = fat_image(work, 'root', files)
    sata = work / 'sata.img'
    prepare(sata)
    with source.open('rb') as src, sata.open('r+b') as dst:
        src.seek(int.from_bytes(src.read(512)[454:458], 'little') * 512)
        dst.seek(START * 512)
        shutil.copyfileobj(src, dst)
    stick = fat_image(work, 'first', {'PROBE.TXT': b'usb-first\r'})
    replacement = work / 'replacement.img'
    loader = work / 'fixture.efi'
    # The image packer checks IA32 PE headers. This test never executes the EFI file.
    loader.write_bytes(b'MZ' + bytes(58) + b'\x40\0\0\0PE\0\0\x4c\x01')
    build_image(loader, replacement, {'PROBE.TXT': b'usb-replacement\r'})
    monitor = work / 'monitor'
    args = [
        'qemu-system-x86_64', '-machine', 'q35,usb=off', '-cpu', 'max', '-m', '1024',
        '-nodefaults', '-display', 'none', '-serial', 'stdio', '-nic', 'none',
        '-device', 'VGA', '-qmp', f'unix:{monitor},server,nowait',
        '-device', f'{controller},id=usb',
        '-drive', f'if=none,id=boot,format=raw,snapshot=on,file={out / "q9-usb.img"}',
        '-device', 'ide-hd,drive=boot,bus=ide.2,bootindex=1',
        '-drive', f'if=none,id=sata,format=raw,file={sata}',
        '-device', 'ide-hd,drive=sata,bus=ide.0',
        '-drive', f'if=none,id=first,format=raw,file={stick}',
        '-drive', f'if=none,id=second,format=raw,file={replacement}',
        '-device', 'usb-storage,id=stick,bus=usb.0,drive=first,port=1',
        '-device', 'usb-kbd,bus=usb.0,port=2',
    ]
    with subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as vm:
        try:
            boot = exchange(vm, timeout=40)
            assert b'Q9-OS/x86-64' in boot, boot
            def check(command, expected):
                response = exchange(vm, command)
                assert expected in response, (command, response)
            check('list /dd/FILES/SATA.TXT', b'\nsata-online\n')
            check('list /u0/PROBE.TXT', b'\nusb-first\n')
            check('echo changed >/u0/PROBE.TXT', b'Error #000:203')
            check('list /u0/PROBE.TXT', b'\nusb-first\n')
            with socket.socket(socket.AF_UNIX) as sock:
                sock.settimeout(5)
                sock.connect(str(monitor))
                with sock.makefile('rwb') as stream:
                    execute = qmp(stream)
                    execute('device_del', id='stick')
                    time.sleep(.35)
                    check('list /u0/PROBE.TXT', b'unable to open')
                    check('list /dd/FILES/SATA.TXT', b'\nsata-online\n')
                    execute('device_add', driver='usb-storage', id='replacement',
                            bus='usb.0', drive='second', port='1')
                    time.sleep(.35)
                    check('list /u0/PROBE.TXT', b'\nusb-replacement\n')
                    execute('device_del', id='replacement')
                    time.sleep(.35)
                    check('list /u0/PROBE.TXT', b'unable to open')
                    check('list /dd/FILES/SATA.TXT', b'\nsata-online\n')
        finally:
            vm.terminate()
    print(f'PASS {controller}: USB FAT32 readback, write rejection, hot unplug and replacement; SATA remained online')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='q9-msc-') as tmp:
        test(Path(sys.argv[1]).resolve(), Path(tmp), sys.argv[2])
