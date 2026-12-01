# Q9 USB host support

This branch provides a controller-independent USB bus core, a polled xHCI backend
and HID boot-keyboard input through the existing SCF manager. USB is a bus service;
it does not introduce a new OS-9 file manager. Future mass-storage class drivers
can attach to RBF/PCF and serial class drivers to SCF.

The real Q9 shell is tested with QEMU xHCI keyboards both directly and behind a
USB2 hub. Enable it with `Q9A_USB_HOST=1`; normal builds keep their serial console.
The current runtime PCI backend targets QEMU virt. BCM2711 PCIe/VL805 setup and
physical Pi 400 verification remain outstanding. This is not a completed Pi port.

See [the handoff](../../USB_HOST_HANDOFF.md) for architecture, commands, verified
results, limitations and remaining hardware work. No proprietary OS-9 binaries
or third-party USB implementations are included.
