"""Serve the Q9 IA32 EFI app to one Mac Pro on a direct Ethernet cable."""

import argparse
from ipaddress import IPv4Address
import os
from pathlib import Path
import select
import socket
import struct
import sys


SERVER = "172.31.79.1"
INTERFACE = "en11"
CLIENTS = {
    bytes.fromhex("0017f20e03de"): "172.31.79.2",
    bytes.fromhex("0017f20e03df"): "172.31.79.3",
}
IP_BOUND_IF = 25  # Darwin netinet/in.h
COOKIE = bytes.fromhex("63825363")
BOOTFILE = b"q9ia32.efi"
IMAGE_ID = struct.pack("!I", 0x01000001)
IMAGE_NAME = b"Q9 Mac Pro"


def options(data):
    fields = {}
    offset = 0
    while offset < len(data):
        tag = data[offset]
        offset += 1
        if tag == 255:
            break
        if tag == 0:
            continue
        if offset == len(data) or offset + 1 + data[offset] > len(data):
            raise ValueError("Truncated option")
        size = data[offset]
        fields[tag] = data[offset + 1:offset + 1 + size]
        offset += 1 + size
    return fields


def option(tag, data):
    return bytes((tag, len(data))) + data


def dhcp_reply(packet):
    if len(packet) < 240 or packet[:3] != b"\x01\x01\x06" or packet[236:240] != COOKIE:
        return None
    mac = packet[28:34]
    if mac not in CLIENTS or any(packet[24:28]):
        return None
    fields = options(packet[240:])
    server_ip = IPv4Address(SERVER).packed
    client = CLIENTS[mac]
    client_ip = IPv4Address(client).packed
    dest = ("255.255.255.255", 68)
    lease = b"\0" * 4
    bootfile = b""
    selected = False
    kind = fields.get(53)
    if not fields.get(60, b"").startswith(b"AAPLBSDPC"):
        return None
    if kind in (b"\x01", b"\x03"):
        if kind == b"\x03" and fields.get(54, server_ip) != server_ip:
            return None
        requested = fields.get(50, packet[12:16])
        if kind == b"\x03" and requested not in (client_ip, b"\0" * 4):
            label, response, extra = "DHCP NAK", b"\x06", b""
        else:
            label, response = ("DHCP OFFER", b"\x02") if kind == b"\x01" else ("DHCP ACK", b"\x05")
            lease = client_ip
            extra = option(1, b"\xff\xff\xff\0") + option(51, struct.pack("!I", 3600))
    elif kind == b"\x08":
        vendor = options(fields.get(43, b""))
        if packet[12:16] != client_ip:
            return None
        port_data = vendor.get(5, b"\0\x44")
        if len(port_data) != 2 or not 0 < struct.unpack("!H", port_data)[0] < 1024:
            return None
        dest = (client, struct.unpack("!H", port_data)[0])
        action = vendor.get(1)
        if action == b"\x01":
            label = "BSDP LIST"
            entry = IMAGE_ID + bytes((len(IMAGE_NAME),)) + IMAGE_NAME
            data = (option(1, action) + option(3, server_ip) + option(4, b"\xff\xff") +
                    option(7, IMAGE_ID) + option(9, entry))
        elif action == b"\x02" and vendor.get(3) == server_ip and vendor.get(8) == IMAGE_ID:
            label, selected, bootfile = "BSDP SELECT", True, BOOTFILE
            data = option(1, action) + option(8, IMAGE_ID)
        else:
            return None
        response = b"\x05"
        extra = option(60, b"AAPLBSDPC") + option(43, data)
        if bootfile:
            extra += option(67, bootfile)
    else:
        return None

    header = bytearray(240)
    header[:3] = b"\x02\x01\x06"
    header[4:12] = packet[4:12]
    header[12:16] = packet[12:16]
    header[16:20], header[20:24] = lease, server_ip
    header[28:34] = mac
    header[108:108 + len(bootfile)] = bootfile
    header[236:240] = COOKIE
    reply = bytes(header) + option(53, response) + option(54, server_ip) + extra + b"\xff"
    return reply.ljust(300, b"\0"), dest, client, label, selected


def tftp_request(packet):
    if not packet.startswith(b"\0\x01") or not packet.endswith(b"\0"):
        return None
    parts = packet[2:-1].split(b"\0")
    if len(parts) < 2 or len(parts) % 2:
        return None
    name, mode = parts[:2]
    if name.lstrip(b"/") != BOOTFILE or mode.lower() != b"octet":
        return None
    return dict(zip(parts[2::2], parts[3::2]))


def tftp_transfer(stream, data, requested):
    blocksize = 512
    negotiated = []
    value = requested.get(b"blksize", b"")
    if value.isdigit() and 8 <= int(value) <= 65464:
        blocksize = min(1468, int(value))
        negotiated.extend((b"blksize", str(blocksize).encode()))
    if requested.get(b"tsize") == b"0":
        negotiated.extend((b"tsize", str(len(data)).encode()))

    def exchange(payload, block):
        for _ in range(5):
            stream.send(payload)
            try:
                reply = stream.recv(516)
            except socket.timeout:
                continue
            if reply == struct.pack("!HH", 4, block):
                return
            if reply.startswith(b"\0\x05"):
                raise OSError("TFTP client declined the transfer")
        raise TimeoutError(f"No acknowledgement for TFTP block {block}")

    if negotiated:
        exchange(b"\0\x06" + b"\0".join(negotiated) + b"\0", 0)
    for index, offset in enumerate(range(0, len(data) + 1, blocksize), start=1):
        exchange(struct.pack("!HH", 3, index) + data[offset:offset + blocksize], index)


def bound_socket(address, port, interface, *, broadcast=False):
    stream = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        stream.setsockopt(socket.IPPROTO_IP, IP_BOUND_IF, interface)
        if broadcast:
            stream.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
        stream.bind((address, port))
    except OSError:
        stream.close()
        raise
    return stream


def serve(loader):
    if sys.platform != "darwin":
        raise SystemExit("This server requires Darwin interface-scoped sockets")
    interface = socket.if_nametoindex(INTERFACE)
    selected_clients = set()
    with bound_socket("0.0.0.0", 67, interface, broadcast=True) as dhcp, \
            bound_socket(SERVER, 69, interface) as tftp:
        if os.geteuid() == 0 and "SUDO_UID" in os.environ:
            os.setgroups([])
            os.setgid(int(os.environ["SUDO_GID"]))
            os.setuid(int(os.environ["SUDO_UID"]))
        print(f"Apple NetBoot ready on {INTERFACE} ({SERVER}). Waiting for the Mac Pro.")
        while True:
            ready, _, _ = select.select((dhcp, tftp), [], [])
            for stream in ready:
                payload, peer = stream.recvfrom(2048)
                if stream is dhcp:
                    try:
                        reply = dhcp_reply(payload)
                    except ValueError:
                        continue
                    if reply is None:
                        continue
                    data, dest, client, label, selected = reply
                    stream.sendto(data, dest)
                    if selected:
                        selected_clients.add(client)
                    print(f"{label} for {payload[28:34].hex(':')} ({client})")
                elif peer[0] in selected_clients:
                    requested = tftp_request(payload)
                    if requested is None:
                        continue
                    print(f"TFTP read from {peer[0]} for {BOOTFILE.decode()}")
                    try:
                        with bound_socket(SERVER, 0, interface) as transfer:
                            transfer.settimeout(2)
                            transfer.connect(peer)
                            data = loader.read_bytes()
                            tftp_transfer(transfer, data, requested)
                        print(f"Sent {len(data)} bytes to {peer[0]}")
                    except OSError as error:
                        print(f"TFTP transfer failed: {error}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("loader", type=Path)
    args = parser.parse_args()
    try:
        serve(args.loader.resolve(strict=True))
    except KeyboardInterrupt:
        pass
