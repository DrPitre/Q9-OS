"""Boot the IA32 Mac Pro image and type into Q9 through emulated UHCI."""
import argparse
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools/image/x86"))
from test_usb import exchange
from q9_qmp import qmp


def test(image, firmware, folder, hub):
    esp = folder / "esp"
    loader = esp / "EFI/BOOT/BOOTIA32.EFI"
    loader.parent.mkdir(parents=True)
    shutil.copyfile(image, loader)
    variables = folder / "vars.fd"
    shutil.copyfile(firmware / "edk2-i386-vars.fd", variables)
    monitor = folder / "qmp"
    command = [
        "qemu-system-x86_64", "-machine", "q35,usb=off", "-cpu", "Conroe",
        "-m", "1024", "-display", "none", "-monitor", "none", "-serial", "stdio",
        "-nic", "none", "-qmp", f"unix:{monitor},server,nowait",
        "-drive", f"if=pflash,format=raw,readonly=on,file={firmware}/edk2-i386-code.fd",
        "-drive", f"if=pflash,format=raw,file={variables}",
        "-drive", f"if=none,format=raw,file=fat:{esp},snapshot=on,id=esp",
        "-device", "ide-hd,drive=esp,bus=ide.0,bootindex=1",
        "-device", "piix3-usb-uhci,id=first", "-device", "piix3-usb-uhci,id=second",
    ]
    if hub:
        command += ["-device", "usb-hub,bus=second.0,port=1",
                    "-device", "usb-kbd,bus=second.0,port=1.1"]
    else:
        command += ["-device", "usb-kbd,bus=first.0,port=1"]
    with subprocess.Popen(command, stdout=subprocess.PIPE) as vm:
        try:
            boot = exchange(vm, timeout=35)
            assert b"Q9-OS/x86-64 0.2" in boot, boot
            time.sleep(1)
            with socket.socket(socket.AF_UNIX) as sock:
                sock.settimeout(5)
                sock.connect(str(monitor))
                with sock.makefile("rwb") as stream:
                    execute = qmp(stream)
                    for key in ("e", "c", "h", "o", "spc", "u", "h", "c", "i", "ret"):
                        execute("send-key", keys=[{"type": "qcode", "data": key}], **{"hold-time": 60})
                        time.sleep(.12)
            # COM1 captures the console output. All input comes from the USB keyboard.
            result = exchange(vm, timeout=10)
            assert b"echo uhci" in result and b"\nuhci\n" in result, result
        finally:
            vm.terminate()
    print("PASS UHCI keyboard " + ("behind a hub on the second controller" if hub else "on a root port"))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("firmware", type=Path)
    args = parser.parse_args()
    for hub in (False, True):
        with tempfile.TemporaryDirectory(prefix="q9-uhci-") as tmp:
            test(args.image.resolve(), args.firmware.resolve(), Path(tmp), hub)
