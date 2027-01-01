"""Publish Q9 over a dedicated Mac Studio to Mac Pro Ethernet link."""

import argparse
from base64 import b64encode
from hmac import compare_digest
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


def bootstrap(loader, recovery, output, disk_bytes, lan_server=None, key=None, direct_server=None):
    if (lan_server is not None or direct_server is not None) and key is None:
        raise ValueError("A custom boot server requires a boot key")
    if direct_server is not None and not 1 <= direct_server.packed[-1] <= 253:
        raise ValueError("The server and next address must both be usable on the direct /24 link")
    server = lan_server or direct_server or STUDIO
    authority = f"q9:{key}@{server}" if key else str(server)
    if lan_server is None:
        client = direct_server + 1 if direct_server is not None else MAC_PRO
        configure = f"""iflinkwait --timeout 5000 || goto offline
set ${{ifname}}/ip {client} || goto offline
set ${{ifname}}/netmask 255.255.255.0 || goto offline"""
    else:
        configure = "ifconf --configurator dhcp --timeout 10000 || goto offline"
    script = f"""#!ipxe
{configure}
echo Fetching Q9 from the Mac Studio at {server} (client ${{ip}})
chain --timeout 10000 http://{authority}:{PORT}{BOOT_PATH} || goto offline
exit
:offline
ifstat || echo iPXE could not list network interfaces
prompt --timeout 8000 Press a key to boot the local Q9 image || echo Continuing after timeout
echo Ethernet boot unavailable, starting the local Q9 image
chain file:/EFI/BOOT/q9-local.efi || shell
"""
    build_image(loader, output, {"EFI/BOOT/autoexec.ipxe": script.encode(),
                                 "EFI/BOOT/q9-local.efi": ia32_image(recovery)}, disk_bytes)


def publish(output, control_key=None, control_host=None, control_guest=None):
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="q9-publish-", dir=output.parent) as tmp:
        build = Path(tmp)
        env = dict(os.environ, Q9_X64_MACPRO11="1", Q9_X64_DISK="0")
        env.setdefault("Q9_X64_SSH", "0")
        if control_key:
            env.update(Q9_REMOTE_CONTROL_KEY=str(control_key), Q9_REMOTE_CONTROL_HOST=str(control_host),
                       Q9_REMOTE_CONTROL_GUEST=str(control_guest))
        else:
            env.pop("Q9_REMOTE_CONTROL_KEY", None)
            env.pop("Q9_MACPRO_CONTROL_KEY", None)
        subprocess.run(["sh", PORT_DIR / "build.sh", build], env=env, check=True)
        subprocess.run(["sh", PORT_DIR / "uefi/build.sh", build, "ia32"], check=True)
        loader = build / "q9ia32.efi"
        ia32_image(loader)
        loader.replace(output)
    print(f"Published {output}", flush=True)


def boot_server(image, bind, key=None):
    ia32_image(image)
    if bind not in ("127.0.0.1", STUDIO) and key is None:
        raise ValueError("Serving on a LAN address requires a boot key")
    authorization = b"Basic " + b64encode(f"q9:{key}".encode()) if key else None

    class Handler(BaseHTTPRequestHandler):
        def do_GET(self):
            if self.path != BOOT_PATH:
                self.send_error(404)
                return
            supplied = self.headers.get("Authorization", "").encode()
            if authorization and not compare_digest(supplied, authorization):
                self.send_response(401)
                self.send_header("WWW-Authenticate", 'Basic realm="Q9 boot"')
                self.send_header("Content-Length", "0")
                self.end_headers()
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


def serve(image, bind, key=None):
    with boot_server(image, bind, key) as server:
        print(f"Serving {image} at http://{bind}:{PORT}{BOOT_PATH}", flush=True)
        server.serve_forever()


def read_key(path):
    key = path.read_text().strip()
    if len(key) != 64 or any(c not in "0123456789abcdef" for c in key):
        raise ValueError("Expected a boot key containing 64 lowercase hex digits")
    return key


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    media = commands.add_parser("bootstrap", help="build the one-time GPT bootstrap image")
    media.add_argument("ipxe", type=Path)
    media.add_argument("recovery", type=Path)
    media.add_argument("output", type=Path)
    media.add_argument("--disk-bytes", type=int)
    server_type = media.add_mutually_exclusive_group()
    server_type.add_argument("--lan-server", type=IPv4Address, help="use DHCP and this Studio address on the LAN")
    server_type.add_argument("--direct-server", type=IPv4Address, help="use fixed addresses on a direct cable")
    media.add_argument("--key-file", type=Path)
    upload = commands.add_parser("publish", help="build and atomically publish the next Q9 loader")
    upload.add_argument("output", type=Path)
    server = commands.add_parser("serve", help="serve the latest published Q9 loader")
    server.add_argument("image", type=Path)
    server.add_argument("--bind", type=IPv4Address, default=IPv4Address(STUDIO))
    server.add_argument("--key-file", type=Path)
    args = parser.parse_args()
    key_file = getattr(args, "key_file", None)
    key = read_key(key_file) if key_file else None
    if args.command == "bootstrap":
        bootstrap(args.ipxe, args.recovery, args.output, args.disk_bytes, args.lan_server, key, args.direct_server)
    elif args.command == "publish":
        publish(args.output.resolve())
    else:
        serve(args.image.resolve(), str(args.bind), key)
