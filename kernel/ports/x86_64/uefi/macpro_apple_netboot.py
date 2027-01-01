"""Serve the Q9 IA32 EFI app to one Mac Pro on a direct Ethernet cable."""

import argparse
from contextlib import contextmanager
import errno
import fcntl
from ipaddress import IPv4Address, IPv4Interface
import os
from pathlib import Path
import select
import socket
import struct
import sys
import time


SERVER = "172.31.79.1"
INTERFACE = "en11"
IP_BOUND_IF = 25  # Darwin netinet/in.h
BIOCSETIF = 0x8020426c  # Darwin net/bpf.h, 32-byte ifreq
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


def dhcp_reply(packet, clients, server=SERVER, lan=None):
    if len(packet) < 240 or packet[:3] != b"\x01\x01\x06" or packet[236:240] != COOKIE:
        return None
    mac = packet[28:34]
    if mac not in clients or any(packet[24:28]):
        return None
    fields = options(packet[240:])
    server_ip = IPv4Address(server).packed
    kind = fields.get(53)
    if lan is None:
        client = clients[mac]
        client_ip = IPv4Address(client).packed
    else:
        # The LAN router owns address allocation. Only answer the Mac's BSDP
        # DHCPINFORM once it has obtained an address on this interface.
        assigned = IPv4Address(packet[12:16])
        if kind != b"\x08" or assigned not in lan or assigned in (
            lan.network_address, lan.broadcast_address, IPv4Address(server)
        ):
            return None
        client, client_ip = str(assigned), assigned.packed
    dest = ("255.255.255.255", 68)
    lease = b"\0" * 4
    bootfile = b""
    selected = False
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
        blocksize = min(8192, int(value))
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
                return True
            if len(reply) >= 4 and reply.startswith(b"\0\x05"):
                code = struct.unpack_from("!H", reply, 2)[0]
                message = reply[4:].split(b"\0", 1)[0].decode("ascii", errors="replace")
                if code == 8 and block == 0 and not message and requested.get(b"tsize") == b"0":
                    return False
                raise OSError(f"TFTP error {code} at block {block}: {message!r}")
        raise TimeoutError(f"No acknowledgement for TFTP block {block}")

    if negotiated:
        if not exchange(b"\0\x06" + b"\0".join(negotiated) + b"\0", 0):
            return False
    for index, offset in enumerate(range(0, len(data) + 1, blocksize), start=1):
        exchange(struct.pack("!HH", 3, index) + data[offset:offset + blocksize], index)
    return True


def ethernet_reply(payload, destination, mac, server=SERVER):
    address, port = destination
    udp = struct.pack("!HHHH", 67, port, 8 + len(payload), 0)
    header = struct.pack("!BBHHHBBH4s4s", 0x45, 0, 20 + len(udp) + len(payload),
                         0, 0, 64, 17, 0, IPv4Address(server).packed, IPv4Address(address).packed)
    checksum = sum(struct.unpack("!10H", header))
    while checksum >> 16:
        checksum = (checksum & 0xffff) + (checksum >> 16)
    header = header[:10] + struct.pack("!H", checksum ^ 0xffff) + header[12:]
    peer = b"\xff" * 6 if address == "255.255.255.255" else mac
    # Darwin BPF fills the source address using the attached interface.
    return peer + b"\0" * 6 + b"\x08\0" + header + udp + payload


@contextmanager
def ethernet_writer(interface=INTERFACE):
    # A socket scoped to en11 has no route to 255.255.255.255. Write the
    # DHCP frame through BPF, as bootpd does, without adding a host route.
    for index in range(256):
        try:
            fd = os.open(f"/dev/bpf{index}", os.O_WRONLY)
            break
        except OSError as error:
            if error.errno != errno.EBUSY:
                raise
    else:
        raise OSError("No available BPF device")
    try:
        fcntl.ioctl(fd, BIOCSETIF, struct.pack("16s16x", interface.encode()))
        yield fd
    finally:
        os.close(fd)


def bound_socket(address, port, interface):
    stream = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        stream.setsockopt(socket.IPPROTO_IP, IP_BOUND_IF, interface)
        stream.bind((address, port))
    except OSError:
        stream.close()
        raise
    return stream


def serve(loader, clients, interface_name=INTERFACE, server=SERVER, lan=None):
    if sys.platform != "darwin":
        raise SystemExit("This server requires Darwin interface-scoped sockets")
    interface = socket.if_nametoindex(interface_name)
    selected_clients = {}
    with bound_socket("0.0.0.0", 67, interface) as dhcp, \
            bound_socket(server, 69, interface) as tftp, ethernet_writer(interface_name) as frames:
        if os.geteuid() == 0 and "SUDO_UID" in os.environ:
            os.setgroups([])
            os.setgid(int(os.environ["SUDO_GID"]))
            os.setuid(int(os.environ["SUDO_UID"]))
        mode = "Router DHCP" if lan else "Dedicated DHCP"
        print(f"Apple NetBoot ready on {interface_name} ({server}). {mode}. Waiting for the Mac Pro.")
        while True:
            ready, _, _ = select.select((dhcp, tftp), [], [])
            for stream in ready:
                payload, peer = stream.recvfrom(2048)
                if stream is dhcp:
                    try:
                        reply = dhcp_reply(payload, clients, server, lan)
                    except ValueError:
                        continue
                    if reply is None:
                        continue
                    data, dest, client, label, selected = reply
                    try:
                        frame = ethernet_reply(data, dest, payload[28:34], server)
                        if os.write(frames, frame) != len(frame):
                            raise OSError("Short Ethernet write")
                    except OSError as error:
                        print(f"{label} for {client} failed: {error}")
                        continue
                    if selected:
                        selected_clients[client] = time.monotonic() + 180
                    print(f"{label} for {payload[28:34].hex(':')} ({client})")
                elif selected_clients.get(peer[0], 0) > time.monotonic():
                    requested = tftp_request(payload)
                    if requested is None:
                        continue
                    print(f"TFTP read from {peer[0]} for {BOOTFILE.decode()}, options {requested!r}")
                    try:
                        with bound_socket(server, 0, interface) as transfer:
                            transfer.settimeout(2)
                            transfer.connect(peer)
                            data = loader.read_bytes()
                            complete = tftp_transfer(transfer, data, requested)
                        if complete:
                            print(f"Sent {len(data)} bytes to {peer[0]}")
                        else:
                            print(f"Size negotiation ended at block zero for {peer[0]}. Waiting for the file read.")
                    except OSError as error:
                        print(f"TFTP transfer failed: {error}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("loader", type=Path)
    parser.add_argument("--interface", default=INTERFACE)
    parser.add_argument("--lan", type=IPv4Interface, metavar="SERVER/PREFIX",
                        help="Use the LAN router for DHCP and answer only BSDP")
    parser.add_argument("--client", action="append", required=True, metavar="MAC[=IP]",
                        help="Accept this Ethernet address, with its static address for dedicated DHCP")
    args = parser.parse_args()
    clients = {}
    for entry in args.client:
        raw, _, address = entry.partition("=")
        try:
            mac = bytes.fromhex(raw.replace(":", ""))
            if len(mac) != 6 or mac in clients or (not args.lan and not address):
                raise ValueError
            clients[mac] = str(IPv4Address(address)) if address else None
        except ValueError:
            parser.error(f"Invalid client {entry!r}. Supply MAC=IP on a dedicated link or MAC on a LAN.")
    try:
        serve(args.loader.resolve(strict=True), clients, args.interface,
              str(args.lan.ip) if args.lan else SERVER, args.lan.network if args.lan else None)
    except KeyboardInterrupt:
        pass
