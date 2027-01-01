"""Build options for the shared, opt-in native Q9 management listener."""
from hashlib import sha256
from ipaddress import IPv4Address
import json
import os
from pathlib import Path


def remote_options(output, compatibility=None):
    compatibility = compatibility or {}

    def setting(name, default=None):
        return os.getenv("Q9_REMOTE_CONTROL_" + name, compatibility.get(name) or default)

    key = setting("KEY")
    if key is None:
        return [], None
    generation, ticket = Path(key).read_text().split()
    if (len(generation) != 16 or len(ticket) != 64 or
            any(c not in "0123456789abcdef" for c in generation + ticket)):
        raise ValueError("Invalid Q9 management key record")
    host = IPv4Address(setting("HOST", "172.31.79.1"))
    guest = setting("GUEST", "dhcp" if not compatibility.get("KEY") else "172.31.79.2")
    digest = ", ".join(f"0x{byte:02x}" for byte in sha256(ticket.encode("ascii")).digest())
    header = (f"#define Q9_REBOOT_ID {json.dumps(generation)}\n"
              f"#define Q9_REBOOT_TICKET_DIGEST {{{digest}}}\n"
              f"#define Q9_REBOOT_HOST {int(host)}U\n")
    if setting("PROBE") == "1":
        header += f"#define Q9_REBOOT_PROBE_HOST {json.dumps(str(host))}\n"
    (output/"q9-remote-control-config.h").write_text(header)
    return ["-DQ9_REMOTE_CONTROL", f"-I{output}"], None if guest == "dhcp" else IPv4Address(guest)
