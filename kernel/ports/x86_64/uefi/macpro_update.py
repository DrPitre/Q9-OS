"""Publish and inspect a managed Q9 build on the Mac Pro from the Studio."""

import argparse
import fcntl
from ipaddress import IPv4Address
import json
import os
from pathlib import Path
import secrets
import socket
import struct
import sys
import time

from macpro_netboot import publish


def make_release(output, studio, mac):
    generation = secrets.token_hex(8)
    directory = output.parent / "reboot-keys"
    directory.mkdir(mode=0o700, parents=True, exist_ok=True)
    key = directory / generation
    with os.fdopen(os.open(key, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), "w") as file:
        file.write(f"{generation} {secrets.token_hex(32)}\n")
    try:
        publish(output, key, studio, mac)
    except Exception:
        key.unlink(missing_ok=True)
        raise
    return generation


def status(connection):
    connection.send(b"Q9STATUS")
    reply = connection.recv(64)
    if len(reply) != 16 or any(c not in b"0123456789abcdef" for c in reply):
        raise ValueError("Unexpected Mac Pro status reply")
    return reply.decode("ascii")


SATA_HEADER = struct.Struct("<6I")
SATA_PORT = struct.Struct("<QIII41s21sB5x")


def sata_inventory(connection):
    drives = []
    for bank in range(2):
        connection.send(f"Q9DRIVE{bank}".encode())
        report = connection.recv(512)
        if len(report) != SATA_HEADER.size + 3*SATA_PORT.size:
            raise ValueError("Unexpected SATA report length")
        _, _, _, _, implemented, version = SATA_HEADER.unpack_from(report)
        if version != 1:
            raise ValueError(f"Unsupported SATA report version {version}")
        for index, record in enumerate(SATA_PORT.iter_unpack(report[SATA_HEADER.size:])):
            sectors, size, link, _, model, serial, identify = record
            port = bank*3+index
            if identify == 0 and sectors and implemented & (1 << port):
                model = model.rstrip(b"\0").decode("ascii")
                serial = serial.rstrip(b"\0").decode("ascii")
                print(f"SATA {port}: {model}, {sectors} sectors of {size} bytes", file=sys.stderr)
                if port < 4 and size == 512:
                    drives.append(dict(port=port, sectors=sectors, serial=serial))
            else:
                print(f"SATA {port}: no ATA drive identified (link 0x{link:x})", file=sys.stderr)
    return drives


def check_sata(connection, image):
    active = status(connection)
    saved, ticket = (image.parent / "reboot-keys" / active).read_text().split()
    if saved != active or len(bytes.fromhex(ticket)) != 32:
        raise ValueError("Invalid restart ticket for the running build")
    drives = sata_inventory(connection)
    if not drives:
        raise SystemExit("Q9 reported no supported SATA drives in the four bays.")
    failed = False
    for disk in drives:
        port = disk["port"]
        connection.send(f"Q9TESTH{port}".encode() + ticket.encode())
        result, = struct.unpack("!i", connection.recv(4))
        if result:
            print(f"/h{port}: write/readback check returned {result}", file=sys.stderr)
            failed = True
        else:
            print(f"/h{port}: write, readback and removal verified")
    if failed:
        raise SystemExit(1)


def deploy(output, studio, mac, port, timeout, dhcp=False):
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as control:
        control.settimeout(2)
        control.bind((str(studio), 0))
        control.connect((str(mac), port))
        try:
            active = status(control)
        except OSError as error:
            raise SystemExit("The Mac Pro did not answer. Boot the managed Q9 image before deploying.") from error
        key = output.parent / "reboot-keys" / active
        if not key.is_file():
            raise SystemExit(f"The Studio does not have the restart ticket for build {active}.")
        recorded, ticket = key.read_text().split()
        if recorded != active or len(bytes.fromhex(ticket)) != 32:
            raise ValueError(f"Unexpected restart ticket for build {active}")

        next_build = make_release(output, studio, "dhcp" if dhcp else mac)
        if status(control) != active:
            raise SystemExit("The Mac Pro changed builds during publishing. The new image is ready for NetBoot.")
        control.send(b"Q9REBOOT" + ticket.encode("ascii"))
        print(f"Requested restart of {active}. Waiting for {next_build}.", flush=True)
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            try:
                if status(control) == next_build:
                    print(f"Mac Pro is running Q9 build {next_build}.")
                    return
            except OSError:
                pass
            time.sleep(1)
        raise SystemExit(f"Build {next_build} is published, but the Mac Pro did not report booting it.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("publish", "deploy", "inventory", "check-sata"))
    parser.add_argument("image", type=Path)
    parser.add_argument("--studio", type=IPv4Address, default=IPv4Address("172.31.79.1"))
    parser.add_argument("--mac", type=IPv4Address, default=IPv4Address("172.31.79.2"))
    parser.add_argument("--dhcp", action="store_true", help="Build Q9 to obtain its address from the LAN router")
    parser.add_argument("--port", type=int, default=7791)
    parser.add_argument("--timeout", type=int, default=180)
    args = parser.parse_args()
    output = args.image.resolve()
    if args.action in ("inventory", "check-sata"):
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as control:
            control.settimeout(15)
            control.bind((str(args.studio), 0))
            control.connect((str(args.mac), args.port))
            if args.action == "inventory":
                print(json.dumps(sata_inventory(control), indent=2))
            else:
                check_sata(control, output)
        sys.exit(0)
    output.parent.mkdir(parents=True, exist_ok=True)
    lock = output.with_name(f".{output.name}.lock")
    with os.fdopen(os.open(lock, os.O_WRONLY | os.O_CREAT, 0o600), "w") as file:
        try:
            fcntl.flock(file, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            raise SystemExit("Another managed Q9 publish or deployment is already running.")
        if args.action == "publish":
            address = "dhcp" if args.dhcp else args.mac
            print(f"Published managed Q9 build {make_release(output, args.studio, address)}.")
        else:
            deploy(output, args.studio, args.mac, args.port, args.timeout, args.dhcp)
