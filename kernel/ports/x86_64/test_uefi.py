"""Boot Q9 through UEFI, check its SATA volume and verify actual display size."""

import argparse
from pathlib import Path
import shutil
import socket
import subprocess
import tempfile

from test_disk import exchange, fat, prepare, START
from q9_qmp import qmp


def test(build, firmware, work, expected, ia32=False):
    root = build / "rootfs"
    disk = work / "disk.img"
    prepare(disk)
    files = {p.relative_to(root).as_posix(): p.read_bytes()
             for p in (root / "Q9X64").rglob("*") if p.is_file()}
    files["Q9X64/UEFIPROOF"] = b"UEFI SATA readback\r"
    with fat(files, work).open("rb") as src, disk.open("r+b") as dst:
        src.seek(int.from_bytes(src.read(512)[454:458], "little") * 512)
        dst.seek(START * 512)
        shutil.copyfileobj(src, dst)

    esp = work / "esp"
    efi_arch = "i386" if ia32 else "x86_64"
    suffix = "ia32" if ia32 else "x64"
    loader = esp / "EFI/BOOT" / f"BOOT{suffix.upper()}.EFI"
    loader.parent.mkdir(parents=True)
    shutil.copyfile(build / f"q9{suffix}.efi", loader)
    variables = work / "vars.fd"
    shutil.copyfile(firmware / "edk2-i386-vars.fd", variables)
    card = {(3840, 2160): "VGA,vgamem_mb=64,xres=3840,yres=2160",
            (1920, 1080): "VGA",
            (1024, 768): "VGA,vgamem_mb=4"}[expected]
    args = ["qemu-system-x86_64", "-m", "1024", "-machine", "q35", "-cpu", "Conroe" if ia32 else "max",
            "-nodefaults", "-device", "VGA,vgamem_mb=4" if ia32 else card,
            "-drive", f"if=pflash,format=raw,readonly=on,file={firmware}/edk2-{efi_arch}-code.fd",
            "-drive", f"if=pflash,format=raw,file={variables}",
            "-drive", f"if=none,format=raw,file={disk},id=q9",
            "-device", "ide-hd,drive=q9,bus=ide.0",
            "-drive", f"if=none,format=raw,file=fat:{esp},snapshot=on,id=esp",
            "-device", "ide-hd,drive=esp,bus=ide.1,bootindex=1",
            "-display", "none", "-serial", "stdio", "-nic", "user,model=e1000",
            "-no-reboot", "-monitor", "none"]
    if not ia32:
        args += ["-qmp", f"unix:{work}/qmp,server,nowait"]
    with subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as vm:
        try:
            boot = exchange(vm, timeout=40)
            assert b"GOP active %dx%d" % expected in boot, boot
            expected_banner = b"Q9 kernel initialized on Mac Pro 1,1" if ia32 else b"Q9-OS/x86-64 0.2"
            assert expected_banner in boot, boot
            assert b"embedded x86-64 recovery" not in boot, boot
            assert b"UEFI SATA readback" in exchange(vm, "list /dd/UEFIPROOF")
            if ia32:
                print("PASS IA32 UEFI prompt and native SATA readback")
                return
            assert b"Gateway reply" in exchange(vm, "ping", timeout=35)
            assert b"+" in exchange(vm, "fbrowse /dd <>>>/w &")

            frame = work / "frame.ppm"
            with socket.socket(socket.AF_UNIX) as sock:
                sock.settimeout(10)
                sock.connect(str(work / "qmp"))
                with sock.makefile("rwb") as stream:
                    qmp(stream)("screendump", filename=str(frame))
            with frame.open("rb") as image:
                assert image.readline() == b"P6\n"
                assert image.readline() == b"%d %d\n" % expected
        finally:
            vm.kill()
    print("PASS UEFI %d×%d, native SATA volume, Ethernet, and Files" % expected)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("firmware", type=Path)
    parser.add_argument("--ia32", action="store_true")
    args = parser.parse_args()
    sizes = ((1024, 768),) if args.ia32 else ((3840, 2160), (1920, 1080), (1024, 768))
    for size in sizes:
        with tempfile.TemporaryDirectory(prefix="q9-efi-") as tmp:
            test(args.build.resolve(), args.firmware.resolve(), Path(tmp), size, args.ia32)
