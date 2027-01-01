"""Boot the Mac Pro GPT USB image through IA32 OVMF on an emulated Core 2."""

import argparse
from ipaddress import IPv4Address, IPv4Network
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import tempfile
from threading import Thread

from test_disk import exchange
from q9_qmp import qmp


def test(image, firmware, work, netboot=None, boot_host=None):
    variables = work / "vars.fd"
    shutil.copyfile(firmware / "edk2-i386-vars.fd", variables)
    monitor = work / "qmp"
    args = ["qemu-system-x86_64", "-m", "1024", "-machine", "q35", "-cpu", "Conroe",
            "-nodefaults", "-device", "VGA,vgamem_mb=4", "-device", "qemu-xhci,id=usb",
            "-drive", f"if=pflash,format=raw,readonly=on,file={firmware}/edk2-i386-code.fd",
            "-drive", f"if=pflash,format=raw,file={variables}",
            "-drive", f"if=none,format=raw,readonly=on,file={image},id=esp",
            "-device", "usb-storage,bus=usb.0,drive=esp,bootindex=1",
            "-display", "none", "-serial", "stdio", "-no-reboot",
            "-qmp", f"unix:{monitor},server,nowait", "-monitor", "none"]
    if netboot is True:
        subnet = IPv4Network((boot_host, 24), strict=False)
        args += ["-netdev", f"user,id=net,net={subnet},host={boot_host}",
                 "-device", "e1000,netdev=net,romfile="]
    else:
        args += ["-nic", "none"]
    with subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as vm:
        try:
            boot = exchange(vm, timeout=60)
            assert b"GOP active 1024x768" in boot, boot
            assert b"Q9 kernel initialized on Mac Pro 1,1" in boot, boot
            if netboot is True:
                assert b"Fetching Q9 from the Mac Studio" in boot, boot
                assert b"Ethernet boot unavailable" not in boot, boot
            if netboot is False:
                assert b"Ethernet boot unavailable, starting the local Q9 image" in boot, boot
            memory = exchange(vm, "mfree -s")
            assert b"Total RAM" in memory, memory
            assert b"mfree" in exchange(vm, "mdir")

            frame = work / "frame.ppm"
            with socket.socket(socket.AF_UNIX) as sock:
                sock.settimeout(10)
                sock.connect(str(monitor))
                with sock.makefile("rwb") as stream:
                    qmp(stream)("screendump", filename=str(frame))
            magic, size, depth, pixels = frame.read_bytes().split(b"\n", 3)
            assert (magic, size, depth) == (b"P6", b"1024 768", b"255")
            assert len(pixels) == 1024 * 768 * 3 and len(set(pixels)) > 1
        finally:
            vm.kill()
    print(memory.decode(errors="replace").strip())
    source = {None: "direct USB", True: "iPXE over HTTP", False: "iPXE local fallback"}[netboot]
    print(f"PASS IA32 {source}, x86-64 Q9 shell, RAM, and framebuffer")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("firmware", type=Path)
    parser.add_argument("--served-loader", type=Path, help="test the iPXE image online and offline")
    parser.add_argument("--boot-host", type=IPv4Address, default=IPv4Address("192.168.79.1"))
    parser.add_argument("--key-file", type=Path)
    args = parser.parse_args()
    image, firmware = args.image.resolve(), args.firmware.resolve()
    with tempfile.TemporaryDirectory(prefix="q9-macpro-") as tmp:
        if not args.served_loader:
            test(image, firmware, Path(tmp))
        else:
            sys.path.insert(0, str(Path(__file__).resolve().parent / "uefi"))
            from macpro_netboot import boot_server, read_key

            key = read_key(args.key_file) if args.key_file else None
            with boot_server(args.served_loader.resolve(), "127.0.0.1", key) as server:
                worker = Thread(target=server.serve_forever)
                worker.start()
                try:
                    online = Path(tmp) / "online"
                    online.mkdir()
                    test(image, firmware, online, netboot=True, boot_host=args.boot_host)
                finally:
                    server.shutdown()
                    worker.join()
            test(image, firmware, Path(tmp), netboot=False)
