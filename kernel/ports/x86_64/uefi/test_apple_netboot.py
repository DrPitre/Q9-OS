"""Exercise Apple NetBoot packet handling without binding a LAN interface."""
from ipaddress import IPv4Address, IPv4Network
import struct
import unittest

from macpro_apple_netboot import BOOTFILE, COOKIE, IMAGE_ID, dhcp_reply, option, options, tftp_request, tftp_transfer


MAC = b'\x02\x00\x00\x00\x00\x01'
CLIENT = '192.0.2.22'
SERVER = '192.0.2.2'
CLIENTS = {MAC: CLIENT}
NETWORK = IPv4Network('192.0.2.0/24')


def request(kind, vendor=b''):
    packet = bytearray(240)
    packet[:3] = b'\x01\x01\x06'
    packet[28:34] = MAC
    packet[236:240] = COOKIE
    if kind == 8:
        packet[12:16] = IPv4Address(CLIENT).packed
    return (bytes(packet) + option(53, bytes((kind,))) + option(60, b'AAPLBSDPC')
            + option(43, vendor) + b'\xff')


class NetBoot(unittest.TestCase):
    def test_lease_and_router_bound_inform(self):
        offer = dhcp_reply(request(1), CLIENTS, SERVER)
        self.assertEqual(offer[0][16:20], IPv4Address(CLIENT).packed)
        self.assertIsNone(dhcp_reply(request(1), CLIENTS, SERVER, NETWORK))
        self.assertIsNone(dhcp_reply(request(1), {}, SERVER))
        query = option(1, b'\x01')
        listing = dhcp_reply(request(8, query), CLIENTS, SERVER, NETWORK)
        self.assertEqual(listing[1], (CLIENT, 68))
        self.assertEqual(listing[3], 'BSDP LIST')
        select = option(1, b'\x02') + option(3, IPv4Address(SERVER).packed) + option(8, IMAGE_ID)
        reply = dhcp_reply(request(8, select), CLIENTS, SERVER, NETWORK)
        self.assertTrue(reply[4])
        self.assertEqual(options(reply[0][240:])[67], BOOTFILE)

    def test_tftp_negotiation_and_final_empty_block(self):
        req = tftp_request(b'\x00\x01' + BOOTFILE + b'\0octet\0blksize\0' + b'8\0tsize\0' + b'0\0')
        self.assertEqual(req, {b'blksize': b'8', b'tsize': b'0'})
        self.assertIsNone(tftp_request(b'\0\1forbidden\0octet\0'))
        packets = []

        class Transfer:
            def send(self, packet):
                packets.append(packet)

            def recv(self, _):
                block = 0 if len(packets) == 1 else len(packets) - 1
                return struct.pack('!HH', 4, block)

        self.assertTrue(tftp_transfer(Transfer(), b'12345678', req))
        self.assertEqual(packets[-1], struct.pack('!HH', 3, 2))


if __name__ == '__main__':
    unittest.main()
