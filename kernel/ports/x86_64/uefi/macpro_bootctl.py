"""Build the IA32 firmware startup utility for one inventoried SATA drive."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile

from macpro_image import ia32_image
from inventory import boot_names

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]


def build(recovery, target, output, seed=None, startup=None, require_request=False, report_target=None):
    ia32_image(recovery)
    mode = {None: 0, "once": 1, "default": 2}[startup]
    if require_request and (mode != 1 or seed is not None):
        raise ValueError("A disk request selects one boot of an already prepared volume")
    if report_target is not None and not require_request:
        raise ValueError("An alternate report disk is only used with an on-disk request")
    if seed:
        data = seed.read_bytes()
        if not (92 <= len(data) <= 1024*1024 and data[:2] == b"X6"
                and boot_names(data)[0] == "kernel"):
            raise ValueError("Expected a sealed native x86-64 q9boot stream")
    port, sectors, serial = (target[k] for k in ("port", "sectors", "serial"))
    if not (0 <= port < 4 and 68 <= sectors < 1 << 32 and 1 <= len(serial) <= 20
            and serial.isascii() and serial.isprintable()):
        raise ValueError("Invalid identified SATA drive")
    with tempfile.TemporaryDirectory(dir=output.parent, prefix="q9-bootctl-") as temp:
        work = Path(temp)
        report_config = ""
        if report_target is not None:
            report_port, report_sectors, report_serial = (report_target[k] for k in ("port", "sectors", "serial"))
            if not (0 <= report_port < 4 and 68 <= report_sectors < 1 << 32 and
                    1 <= len(report_serial) <= 20 and report_serial.isascii() and report_serial.isprintable()):
                raise ValueError("Invalid report disk")
            report_config = (f"#define Q9_REPORT_PORT {report_port}\n"
                             f"#define Q9_REPORT_SECTORS {report_sectors}U\n"
                             f"#define Q9_REPORT_SERIAL {json.dumps(report_serial.ljust(20))}\n")
        (work/"sata-target.h").write_text(
            f"#define Q9_TARGET_PORT {port}\n#define Q9_TARGET_SECTORS {sectors}U\n"
            f"#define Q9_TARGET_SERIAL {json.dumps(serial.ljust(20))}\n"
            f"#define Q9_RECOVERY_BYTES {recovery.stat().st_size}U\n"
            f"#define Q9_SEED_BYTES {seed.stat().st_size if seed else 0}U\n"
            f"#define Q9_REQUIRE_REQUEST {int(require_request)}\n"
            f"#define Q9_STARTUP_MODE {mode}\n" + report_config)
        (work/"empty").touch()
        vendor = ROOT/"manager/fatfm/vendor"
        ahci = ROOT/"driver/block/ahci"
        cc = [os.getenv("Q9_EFI_CC", "clang"), "--target=i686-pc-windows-msvc"]
        flags = ["-U_WIN32", "-U_WIN64", "-Os", "-ffreestanding", "-fno-builtin", "-fno-stack-protector",
                 "-mstack-alignment=16", "-mstackrealign", "-I", work, "-I", ROOT/"include",
                 "-I", HERE/"../../x86/port", "-I", HERE/"../../x86", "-I", ahci, "-I", vendor,
                 "-I", ROOT/"kernel/core", "-I", ROOT/"manager/fatfm/service"]
        sources = (HERE/"macpro_bootctl.c", HERE/"macpro_boot_disk.c", ahci/"ahci.c",
                   vendor/"ff.c", vendor/"ffunicode.c", ROOT/"manager/fatfm/string.c", ROOT/"kernel/core/q9k_string.c")
        objects = []
        for source in sources:
            obj = work/(source.stem+".obj")
            subprocess.run([*cc, *flags, "-c", source, "-o", obj], check=True)
            objects.append(obj)
        entry = work/"payload.obj"
        subprocess.run([*cc, f'-DQ9_SATA_PAYLOAD="{seed or work/"empty"}"',
                        f'-DQ9_SATA_RECOVERY="{recovery}"', "-c", HERE/"macpro_sata_entry.S",
                        "-o", entry], check=True)
        image = work/"bootctl.efi"
        subprocess.run([os.getenv("Q9_EFI_LD", "lld-link"), "/machine:x86", "/safeseh:no",
                        "/base:0x12000000", "/subsystem:efi_application", "/entry:efi_main",
                        "/nodefaultlib", f"/out:{image}", *objects, entry], check=True)
        ia32_image(image)
        image.replace(output)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("recovery", type=Path)
    parser.add_argument("targets", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--port", type=int, required=True)
    parser.add_argument("--seed", type=Path, help="Install the initial sealed x86-64 q9boot stream")
    parser.add_argument("--startup", choices=("once","default"))
    parser.add_argument("--require-request", action="store_true",
                        help="Consume SYS/Q9NEXT on the target volume before arming a one-time boot")
    parser.add_argument("--report-port", type=int, help="Write early failures to this SATA volume")
    args = parser.parse_args()
    targets = json.loads(args.targets.read_text())
    build(args.recovery.resolve(), next(d for d in targets if d["port"] == args.port),
          args.output.resolve(), args.seed.resolve() if args.seed else None, args.startup,
          args.require_request, next(d for d in targets if d["port"] == args.report_port)
          if args.report_port is not None else None)
