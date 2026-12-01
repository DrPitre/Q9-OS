# Q9 USB host stack handoff

Work paused at the user's request to continue on another computer.

## Objective and current boundary

The user wants Q9 running bare-metal on physical hardware, preferably the Pi
400 already owned. BananaPro/ARM32 work was explicitly put aside. The user then
requested a proper USB host stack and asked whether it needs a file manager.
USB itself does not: keyboard/serial class drivers feed SCF; storage class drivers
would feed RBF/PCF. This branch implements the first host stack and keyboard path.

The stack runs in the real Q9 kernel under QEMU. It has NOT been tested on a
physical Pi and does NOT yet initialize the Pi's PCIe/VL805 hardware. Do not
claim the Pi 400 keyboard is working yet. The optional runtime discovery backend
is explicitly QEMU virt PCI ECAM, not a Pi hardware backend.

## Repositories and isolation

- Repository: https://github.com/DrPitre/Q9-OS.git
- This branch: `feature/usb-host`, based on `b1925a4` from `feature/arm64-system`.
- Original machine worktree: `/Users/boisy/Projects/Q9-OS-usb-host`.
- Working QEMU/main branch and PR 60 remain separate and unchanged by USB work.
- Q9-Tools dependency: `feature/arm64-tools`, last known commit `18cba51`,
  https://github.com/DrPitre/Q9-Tools.git (upstream PR 3).
- The user wants to retain 32 local paths per process; do not optimize that away.
- Standing user authorization covers commit/push/PR workflow (`c/p/pr`).
- Do not use subagents unless the user explicitly requests them.

The old `/Users/boisy/Projects/Q9-OS-pi400` worktree has uncommitted native
HDMI/USB-C *device-mode* experiments. They were left untouched. A transport backup
was saved outside Git at `/Users/boisy/Projects/Q9-Handoff/`:
`pi400-uncommitted.patch` and `pi400-native-untracked.tgz`. Those files need a
separate private transfer if needed on the next machine. They are not necessary
for the new QEMU USB tests. Do not replace them or confuse device mode with the
Pi keyboard's xHCI host path.

## Implemented code

- `driver/usb/host/usb.h`, `bus.c`: controller interface; bounded enumeration;
  USB2 hubs; EP0 descriptors/configuration; keyboard binding; topology scans;
  reset recovery; disconnect cleanup and slot quarantine on failed close.
- `driver/usb/host/keyboard.c`: HID boot reports, US layout, Shift/Ctrl/Alt,
  Caps Lock, repeat, rollover suppression, duplicate suppression, queue bounds.
- `driver/usb/xhci/`: command/event/transfer rings; EP0 setup/data/status;
  slot/context management; interrupt-IN; TT/route fields; scratchpads;
  DMA-width checks; deadlines; EP0 STALL recovery; safe DMA retention if halt fails.
- `driver/usb/host/console.*`: binds bus input and a supplied output sink.
- `driver/scf/scusb/`: immutable native SCF character-driver module and descriptor.
- `kernel/kernel_arm64/usb_host_runtime.h`: opt-in QEMU PCI discovery and DMA
  integration with Q9's arena; cache maintenance; UART output and USB input.
- Build integration is opt-in via `Q9A_USB_HOST=1`. Normal builds retain PL011
  console behavior. The USB profile builds `scusb` as a native driver module.

No third-party implementation source was copied into this stack. Root MIT
license applies. Intel xHCI/USB specifications and QEMU's controller model were
used as protocol references. Prior Circle/TinyUSB experiments remain separate.

## How to resume and test

Clone/check out this branch. Put Q9-Tools next to Q9-OS or set `Q9_TOOLS_ROOT`.
Requirements: Python 3, Clang, LLVM tools (`ld.lld`, `llvm-objcopy`, `llvm-readelf`,
`llvm-nm`) and `qemu-system-aarch64`. Host sanitizers must be supported.

From the Q9-OS repository root:

```sh
python3 kernel/kernel_arm64/tests/usb_host_test.py
python3 kernel/kernel_arm64/tests/usb_xhci_test.py
python3 kernel/kernel_arm64/tests/usb_console_test.py
python3 kernel/kernel_arm64/tests/console_test.py
```

For a manual USB-console image:

```sh
Q9A_USB_HOST=1 Q9A_RESIDENT_COMMANDS=all \
  sh kernel/kernel_arm64/build.sh kernel/kernel_arm64/build/usb-console
qemu-system-aarch64 -machine virt,gic-version=2 -cpu cortex-a72 -m 128M \
  -kernel kernel/kernel_arm64/build/usb-console/q9boot.elf \
  -display none -monitor none -serial stdio \
  -device qemu-xhci,id=xhci -device usb-kbd,bus=xhci.0,port=1
```

That profile receives input through the USB keyboard, not serial stdin. Use QMP
`send-key` (the integration test shows how), or a graphical QEMU input frontend.
UART captures output. All tests clean up their own QEMU instances.

## Verified results at pause

1. `usb_host_test.py` PASS under ASan/UBSan: malformed descriptors, HID modifiers,
   repeat/time wrap, rollover, queue overflow, disconnect and SCF ABI binding;
   allocation failure at all six xHCI initialization allocations; 32/64-bit DMA;
   BIOS/CNR deadlines; failed-halt retention and later successful cleanup.
2. `usb_xhci_test.py` PASS direct and USB2 hub against actual emulated xHCI,
   with no guest OS: enumeration, `a`/`B`, short control replies, EP0 STALL
   recovery, command/control ring wrap, unplug and complete DMA cleanup.
3. `usb_console_test.py` PASS direct and hub while booting actual Q9: shell
   commands, `procs`, SCF backspace editing, Ctrl-C cancellation, unplug/replug,
   and halt. Latest USB-enabled kernel module size: 68,912 bytes.
4. Normal `console_test.py` PASS (preemption, processes, registers, cleanup,
   reboot). Normal packaged kernel remains 49,760 bytes.

Last transient test issue was fixed before saving: reset recovery advanced the
fake clock by 10 ms, so its disconnect scan at 101 ms was too early. Test now
advances to 201 ms. Both host sanitizer suites passed after that fix.

Generated artifacts/logs are ignored under `kernel/kernel_arm64/build/`.
Original-machine extra logs: `/tmp/q9-usb-console.log`, `/tmp/q9-usb-xhci.log`,
`/tmp/q9-usb-default-console.log`. Do not depend on these paths on another machine.

## Remaining work / limits

- Implement the BCM2711 PCIe/VL805 platform backend: host bridge, BAR/DMA mapping,
  reset/firmware handoff, board power state and console output binding. Integrate
  with a current native Pi boot path rather than silently reusing stale QEMU
  addresses. Then validate on the physical Pi 400 with its internal hub/keyboard.
- xHCI is currently polled; controller interrupts are disabled intentionally.
  Integrate an owned IRQ handler and defer work appropriately later.
- Enumeration/control requests are synchronous with bounded deadlines; topology
  work can delay other kernel work. Async topology/control handling is future work.
- USB2 hubs are supported. USB3 hub descriptors/port protocols are not supported.
- HID boot keyboards only; no general HID report parser, keyboard LED output,
  alternate layouts, mice, USB serial, mass storage or audio class drivers yet.
- Limits: 32 devices, 4 keyboard interfaces/device, 15 ports/hub, 5 route levels,
  1024-byte configurations, 4096-byte controller transfers, 256-byte input queue.
- High-speed hub TT context fields are implemented but physical TT behavior is
  not yet validated; QEMU hub testing does not prove the actual Pi hub topology.
- Add more hotplug/fault stress and hardware traces before calling this production
  ready. The default QEMU path remains the known working configuration.

## Hardware/user context

Pi 400 was previously at `10.2.0.204`, user `pi`. A read-only SSH probe during
this work timed out. No reboot, SD write, firmware change, or deployment was
performed. An asynchronous question is pending asking whether it is powered and
networked and whether its IP changed. The user is moving to another computer now.
A serial adapter is optional for diagnostics, not required by the USB architecture.

The 8 GB Microware BananaPro SD card is reference material only. Its readable
ROMs/extracted modules remain privately at
`/Users/boisy/Projects/OS9-ARM-Reference/banana-sd/` on the original Mac. Do not
publish those binaries or overwrite the card. Its init/descriptor comparison is
already documented in `kernel/kernel_arm64/docs/OS9_ARM_REFERENCE.md`.
