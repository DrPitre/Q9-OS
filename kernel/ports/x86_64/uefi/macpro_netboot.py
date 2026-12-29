"""Publish Q9 over a dedicated Mac Studio to Mac Pro Ethernet link."""

import argparse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from ipaddress import IPv4Address
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

from macpro_image import build_image, ia32_image

STUDIO = "192.168.79.1"
MAC_PRO = "192.168.79.2"
PORT = 8079
BOOT_PATH = "/q9ia32.efi"
PORT_DIR = Path(__file__).resolve().parents[1]


def bootstrap(loader, recovery, output, disk_bytes):
    script = f"""#!ipxe
iflinkwait --timeout 5000 || goto offline
set ${{ifname}}/ip {MAC_PRO} || goto offline
set ${{ifname}}/netmask 255.255.255.0 || goto offline
echo Fetching Q9 from the Mac Studio
chain --timeout 10000 http://{STUDIO}:{PORT}{BOOT_PATH} || goto offline
exit
:offline
echo Ethernet boot unavailable, starting the local Q9 image
chain file:/EFI/BOOT/q9-local.efi || shell
"""
    build_image(loader, output, {"EFI/BOOT/autoexec.ipxe": script.encode(),
                                 "EFI/BOOT/q9-local.efi": ia32_image(recovery)}, disk_bytes)


def publish(output):
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="q9-publish-", dir=output.parent) as tmp:
        build = Path(tmp)
        env = dict(os.environ, Q9_X64_MACPRO11="1", Q9_X64_DISK="0", Q9_X64_SSH="0")
        subprocess.run(["sh", PORT_DIR / "build.sh", build], env=env, check=True)
        subprocess.run(["sh", PORT_DIR / "uefi/build.sh", build, "ia32"], check=True)
        loader = build / "q9ia32.efi"
        ia32_image(loader)
        loader.replace(output)
    print(f"Published {output}", flush=True)


def boot_server(image, bind):
    ia32_image(image)

    class Handler(BaseHTTPRequestHandler):
        def do_GET(self):
            if self.path != BOOT_PATH:
                self.send_error(404)
                return
            # Open the current build once. A concurrent publish replaces its
            # directory entry while this request retains the original file.
            with image.open("rb") as loader:
                self.send_response(200)
                self.send_header("Content-Type", "application/octet-stream")
                self.send_header("Content-Length", str(loader.seek(0, 2)))
                self.send_header("Cache-Control", "no-store")
                self.end_headers()
                loader.seek(0)
                shutil.copyfileobj(loader, self.wfile)

    return ThreadingHTTPServer((bind, PORT), Handler)


def serve(image, bind):
    with boot_server(image, bind) as server:
        print(f"Serving {image} at http://{bind}:{PORT}{BOOT_PATH}", flush=True)
        server.serve_forever()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    media = commands.add_parser("bootstrap", help="build the one-time GPT bootstrap image")
    media.add_argument("ipxe", type=Path)
    media.add_argument("recovery", type=Path)
    media.add_argument("output", type=Path)
    media.add_argument("--disk-bytes", type=int)
    upload = commands.add_parser("publish", help="build and atomically publish the next Q9 loader")
    upload.add_argument("output", type=Path)
    server = commands.add_parser("serve", help="serve the latest published Q9 loader")
    server.add_argument("image", type=Path)
    server.add_argument("--bind", type=IPv4Address, default=IPv4Address(STUDIO))
    args = parser.parse_args()
    if args.command == "bootstrap":
        bootstrap(args.ipxe, args.recovery, args.output, args.disk_bytes)
    elif args.command == "publish":
        publish(args.output.resolve())
    else:
        serve(args.image.resolve(), str(args.bind))
