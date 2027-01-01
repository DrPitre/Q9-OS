"""Build a serial-bound IA32 EFI installer for identified Mac Pro SATA disks."""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tempfile
from uuid import UUID, uuid4
from zlib import crc32

from macpro_image import ESP_START, ESP_TYPE, SECTOR, build_image, ia32_image

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
Q9_TYPE = UUID("a70b04be-9cb2-59ef-80f6-1b485bdc6163")
ZERO_RUN = 0xffffffff


def gpt(sectors, esp_size, q9_start):
    last = sectors - 1
    mbr = bytearray(SECTOR)
    struct.pack_into("<B3sB3sII", mbr, 446, 0, b"\0\2\0", 0xee, b"\xff"*3, 1, last)
    mbr[510:512] = b"\x55\xaa"
    table = bytearray(32 * SECTOR)
    for index, (kind, start, end, name) in enumerate((
        (ESP_TYPE, ESP_START, ESP_START + esp_size - 1, "EFI System Partition"),
        (Q9_TYPE, q9_start, last - 33, "Q9"),
    )):
        struct.pack_into("<16s16sQQQ72s", table, 128 * index, kind.bytes_le,
                         uuid4().bytes_le, start, end, 0, name.encode("utf-16le"))
    disk_id = uuid4().bytes_le

    def header(current, backup, array):
        data = bytearray(SECTOR)
        struct.pack_into("<8sIIIIQQQQ16sQIII", data, 0, b"EFI PART", 0x10000, 92, 0, 0,
                         current, backup, 34, last - 33, disk_id, array, 128, 128, crc32(table))
        struct.pack_into("<I", data, 16, crc32(data[:92]))
        return data

    return [(last - 32, table + header(last, 1, last - 32)),
            (1, header(1, last, 2) + table), (0, mbr)]


def fat_geometry(boot):
    reserved = struct.unpack_from("<H", boot, 14)[0]
    fat_size = struct.unpack_from("<I", boot, 36)[0]
    return reserved + boot[16]*fat_size, boot[13]


def image_prefix(path, start, loader=None):
    with path.open("rb") as image:
        image.seek(start * SECTOR)
        boot = image.read(SECTOR)
        first_data, cluster = fat_geometry(boot)
        sectors = struct.unpack_from("<I", boot, 32)[0]
        limit = first_data + (3*cluster if loader else cluster)
        if loader:
            limit += (len(loader) + cluster*SECTOR - 1) // (cluster*SECTOR) * cluster
        image.seek(start * SECTOR)
        data = bytearray(image.read(limit * SECTOR))
    struct.pack_into("<I", data, 28, start)
    backup = struct.unpack_from("<H", data, 50)[0]
    struct.pack_into("<I", data, backup * SECTOR + 28, start)
    return sectors, data


class Payload:
    def __init__(self):
        self.data = bytearray()
        self.offsets = {}

    def runs(self, lba, data):
        runs = []
        offset = 0
        while offset < len(data):
            zero = not any(data[offset:offset + SECTOR])
            end = offset + SECTOR
            while end < len(data) and (not any(data[end:end + SECTOR])) == zero:
                end += SECTOR
            pos = ZERO_RUN
            if not zero:
                chunk = bytes(data[offset:end])
                if chunk not in self.offsets:
                    self.offsets[chunk] = len(self.data)
                    self.data.extend(chunk)
                pos = self.offsets[chunk]
            runs.append((lba + offset//SECTOR, (end-offset)//SECTOR, pos))
            offset = end
        return runs


def build(install, recovery, targets, output, boot_port, verify_only=False, refresh=False):
    loader = ia32_image(install)
    ia32_image(recovery)
    if not targets or len({d["port"] for d in targets}) != len(targets):
        raise ValueError("Expected a nonempty list of distinct SATA ports")
    if len({d["serial"] for d in targets}) != len(targets):
        raise ValueError("Expected distinct ATA serials")
    for disk in targets:
        if not (0 <= disk["port"] < 4 and 0x500000 < disk["sectors"] <= ZERO_RUN and
                re.fullmatch(r"[A-Za-z0-9 _.-]{1,20}", disk["serial"])):
            raise ValueError(f"Invalid 512-byte SATA bay target {disk}")
    boot_index = next(i for i, target in enumerate(targets) if target["port"] == boot_port)
    with tempfile.TemporaryDirectory(prefix="q9-sata-", dir=output.parent) as temp:
        work = Path(temp)
        esp = work/"esp.img"
        build_image(install, esp)
        esp_size, esp_data = image_prefix(esp, ESP_START, loader)
        loader_start = esp_data.find(loader)
        if loader_start < 0 or loader_start % SECTOR:
            raise ValueError("The packed EFI executable is not contiguous")
        q9_start = (ESP_START + esp_size + 2047) & ~2047
        vendor = ROOT/"manager/fatfm/vendor"
        packer = work/"fat"
        if not (refresh or verify_only):
            subprocess.run([os.environ.get("HOSTCC", "cc"), "-O2", "-DFF_USE_MKFS=1", "-I", vendor,
                            ROOT/"packaging/fat_image.c", vendor/"ff.c", vendor/"ffunicode.c",
                            "-o", packer], check=True)
        payload = Payload()
        shared = payload.runs(ESP_START, esp_data)
        loader_offset = next(pos + loader_start - (lba-ESP_START)*SECTOR
                             for lba, n, pos in shared if pos != ZERO_RUN and
                             (lba-ESP_START)*SECTOR <= loader_start < (lba+n-ESP_START)*SECTOR)
        # The data comparison uses a contiguous copy even if the actual file has zero sectors.
        if payload.data[loader_offset:loader_offset+len(loader)] != loader:
            loader_offset = len(payload.data)
            payload.data.extend(loader)
        runs = []
        records = []
        for disk in targets:
            first = len(runs)
            runs.extend(shared)
            if not (refresh or verify_only):
                volume = work/"q9.img"
                subprocess.run([packer, "--sectors", str(disk["sectors"] - 33 - q9_start), volume],
                               check=True)
                _, data = image_prefix(volume, 0)
                backup = struct.unpack_from("<H", data, 50)[0]
                for sector in (0, backup):
                    struct.pack_into("<I", data, sector*SECTOR+28, q9_start)
                volume.unlink()
                runs.extend(payload.runs(q9_start, data))
                # Primary GPT and protective MBR commit last.
                for lba, chunk in gpt(disk["sectors"], esp_size, q9_start):
                    runs.append((lba, len(chunk)//SECTOR, len(payload.data)))
                    payload.data.extend(chunk)
            records.append(f'    {{{disk["port"]}, {disk["sectors"]}, {json.dumps(disk["serial"])}, '
                           f'{first}, {len(runs)-first}, {ESP_START + loader_start//SECTOR}}},')
        (work/"sata-plan.h").write_text(
            f"#define LOADER_BYTES {len(loader)}\n#define LOADER_OFFSET {loader_offset}\n"
            f"#define RECOVERY_BYTES {recovery.stat().st_size}\n#define BOOT_TARGET {boot_index}\n"
            f"#define ESP_FIRST {ESP_START}U\n#define ESP_LAST {ESP_START+esp_size-1}U\n"
            "static const struct target targets[] = {\n" + "\n".join(records) + "\n};\n"
            "static const struct run runs[] = {\n" +
            "".join(f"    {{{lba}, {count}, {offset}U}},\n" for lba, count, offset in runs) + "};\n")
        (work/"payload").write_bytes(payload.data)
        cc = [os.environ.get("Q9_EFI_CC", "clang"), "--target=i686-pc-windows-msvc"]
        ahci = ROOT/"driver/block/ahci"
        flags = ["-std=c11", "-Os", "-ffreestanding", "-fno-builtin", "-fno-stack-protector",
                 "-mstack-alignment=16", "-mstackrealign", "-DQ9_AHCI_EFI_INSTALL",
                 "-I", work, "-I", ROOT/"include", "-I", HERE/"../../x86/port", "-I", HERE/"../../x86", "-I", ahci]
        if verify_only:
            flags.append("-DQ9_SATA_VERIFY_ONLY")
        if refresh:
            flags.append("-DQ9_SATA_REFRESH")
        for source in (HERE/"macpro_sata.c", ahci/"ahci.c"):
            subprocess.run([*cc, *flags, "-c", source, "-o", work/(source.stem+".obj")], check=True)
        subprocess.run([*cc, f'-DQ9_SATA_PAYLOAD="{work/"payload"}"',
                        f'-DQ9_SATA_RECOVERY="{recovery}"', "-c", HERE/"macpro_sata_entry.S",
                        "-o", work/"payload.obj"], check=True)
        subprocess.run([os.environ.get("Q9_EFI_LD", "lld-link"), "/machine:x86", "/safeseh:no",
                        "/base:0x12000000", "/subsystem:efi_application", "/entry:efi_main",
                        "/nodefaultlib", f"/out:{work/'installer.efi'}",
                        *work.glob("*.obj")], check=True)
        ia32_image(work/"installer.efi")
        shutil.move(work/"installer.efi", output)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("loader", type=Path)
    parser.add_argument("recovery", type=Path)
    parser.add_argument("targets", type=Path, help="JSON array with port, sectors and ATA serial")
    parser.add_argument("output", type=Path)
    parser.add_argument("--boot-port", type=int, required=True)
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument("--verify-only", action="store_true", help="Boot an installed copy without writing")
    modes.add_argument("--refresh", action="store_true", help="Replace only the existing EFI boot partition contents")
    args = parser.parse_args()
    build(args.loader.resolve(), args.recovery.resolve(), json.loads(args.targets.read_text()),
          args.output.resolve(), args.boot_port, args.verify_only, args.refresh)
