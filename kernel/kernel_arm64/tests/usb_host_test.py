#!/usr/bin/env python3
"""Controller-independent USB/HID validation and SCF binding tests."""
from pathlib import Path
import os,subprocess
root=Path(__file__).resolve().parents[1];repo=root.parents[1];out=root/'build/usb-host-test';out.mkdir(parents=True,exist_ok=True)
subprocess.run([os.environ.get('Q9A_HOST_CC','cc'),'-std=c11','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-g',
 '-I'+str(repo),'-I'+str(root),str(root/'tests/usb/host_test.c'),str(repo/'driver/usb/host/bus.c'),str(repo/'driver/usb/host/keyboard.c'),
 str(repo/'driver/usb/host/console.c'),str(repo/'driver/scf/scusb/scusb.c'),'-o',str(out/'check')],check=True)
subprocess.run([str(out/'check')],check=True)

subprocess.run([os.environ.get('Q9A_HOST_CC','cc'),'-std=c11','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-g',
 '-I'+str(repo),str(root/'tests/usb/xhci_failure_test.c'),str(repo/'driver/usb/xhci/xhci.c'),'-o',str(out/'failure')],check=True)
subprocess.run([str(out/'failure')],check=True)
