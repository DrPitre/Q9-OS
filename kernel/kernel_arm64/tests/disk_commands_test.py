#!/usr/bin/env python3
"""Boot the default QEMU system and execute utilities only available on disk."""
from pathlib import Path
import json
import os
import selectors
import socket
import subprocess
import sys
import tempfile
import time

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root))
from system_image import DISK_COMMANDS
out = Path(os.environ.get('Q9A_TEST_BUILD_DIR', root/'build'))
boot_names = json.loads((out/'bootmodules.json').read_text())
assert not set(DISK_COMMANDS).intersection(boot_names), boot_names
for name in DISK_COMMANDS:
    assert (out/'rootfs/DD/CMDS'/name).read_bytes() == (out/'modules'/(name+'.mod')).read_bytes()
with socket.socket() as reservation:
    reservation.bind(('127.0.0.1', 0))
    port = reservation.getsockname()[1]
with tempfile.TemporaryDirectory(prefix='q9-disk-commands-') as temp:
    env = {**os.environ, 'Q9A_BUILD_DIR': str(out), 'Q9A_DRIVEWIRE_PORT': str(port),
           'Q9A_RESIDENT_COMMANDS': 'core', 'Q9A_BOARD': 'virt', 'Q9A_BOOT_SOURCE': 'memory'}
    process = subprocess.Popen(['sh', str(root/'run_rfm.sh'), temp], env=env,
        stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
        start_new_session=True)
    log = bytearray()
    selector = selectors.DefaultSelector()
    selector.register(process.stdout, selectors.EVENT_READ)
    def expect(marker, start=0):
        deadline = time.monotonic() + 30
        while marker not in log[start:]:
            if time.monotonic() > deadline:
                raise AssertionError((marker, bytes(log[-3000:])))
            for key, _ in selector.select(.1):
                data = os.read(key.fd, 4096)
                if not data:
                    raise AssertionError(('launcher exited', bytes(log[-3000:])))
                log.extend(data)
    def command(text, marker):
        start = len(log)
        process.stdin.write(text.encode() + b'\r'); process.stdin.flush()
        expect(text.encode() + b'\r\n', start)
        begin = log.index(text.encode() + b'\r\n', start) + len(text) + 2
        expect(marker, begin)
        position = log.index(marker, begin) + len(marker)
        expect(b'q9> ', position)
        return bytes(log[begin:])
    try:
        expect(b'q9> ')
        for name in DISK_COMMANDS:
            assert (Path(temp)/'DD/CMDS'/name).is_file(), name
        listing = command('mdir', b'Module Directory')
        assert b'mfree' not in listing and b'procs' not in listing, listing
        command('mfree', b'Current total free RAM:')
        command('procs', b'sysgo')
        command('version', b'Q9 ARM64 0.2')
        command('ident -q /dd/q9boot', b' . q9sh')
        command('echo disk commands work', b'disk commands work\r\n')
        process.stdin.write(b'halt\r'); process.stdin.flush()
        assert process.wait(timeout=10) == 0
        print('All 24 utilities staged outside q9boot; disk execution and shutdown passed.')
    finally:
        if process.poll() is None:
            import signal
            os.killpg(process.pid, signal.SIGTERM)
            process.wait(timeout=5)
        selector.close()
        (out/'disk-commands-test.log').write_bytes(log)
