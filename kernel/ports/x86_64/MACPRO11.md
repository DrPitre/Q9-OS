# First boot on the 2006 Mac Pro

## Source baseline

GitHub reports `DrPitre/Q9-OS` as a fork of `Q9-Forge/Q9-OS`. The remote `main` tips inspected were `4e9c39e` and `ee15384`, respectively. The fork's `main` tip is an ancestor of upstream `main`. The Dell UEFI implementation starts at `6624288` and is on the fork's `winman-file-browser` branch. The Mac worktree starts from that branch's remote tip `3671945`, 18 commits ahead of upstream `main`. The original checkout had two untracked `.DS_Store` files and no uncommitted bootloader changes. The local stash was labeled as Pico RP2040 work. [Upstream repository](https://github.com/Q9-Forge/Q9-OS) · [Dell branch](https://github.com/DrPitre/Q9-OS/tree/winman-file-browser)

## Boot protocol

- **Dell.** `uefi/build.sh` links `q9x64.efi` as an x86-64 PE32+ application. `uefi/boot.c` selects a linear XRGB framebuffer through GOP, reserves `0x100000` through `0x77ffff` and allocates a separate SATA staging buffer below 4 GiB. It converts the final EFI memory descriptors to Multiboot v1 memory ranges, supplies a boot-stream module and Q9-specific video and SATA fields, and retries a stale `ExitBootServices` key once. The EFI trampoline installs its own GDT and stack, leaves long mode, disables paging and enters the flat 32-bit stage at `0x200000` with the handoff address in `EBX`.
- **Mac Pro.** `q9ia32.efi` is a PE32 IA32 application. It uses the same EFI map and handoff code and enters the existing standalone 32-bit stage with its embedded kernel-first `q9boot` stream. The Mac profile requires no Q9 SATA partition. On firmware that offers GOP it uses the existing GOP path. With Apple EFI it can read a 32-bit framebuffer aperture through Apple Framebuffer Info and use a 1024×768 viewport with the firmware's actual pitch. The preferred PE load address is 256 MiB. IA32 OVMF had loaded the default-base image at 4 MiB, inside the range Q9 needs to reserve. [IA32 EFI calling convention](https://uefi.org/specs/UEFI/2.9_A/02_Overview.html) · [Apple framebuffer protocol definition](https://raw.githubusercontent.com/acidanthera/OpenCorePkg/master/Include/Apple/Protocol/AppleFramebufferInfo.h)
- **Kernel.** `usb_entry.S` stages the boot stream at `0x600000`, installs the 32-bit shim at `0x100000`, copies the sealed Q9 kernel to `0x400000` and transfers control to the shim with Multiboot magic `0x2badb002` in `EAX`. `entry.S` checks CPUID for long mode, establishes a 64 GiB identity map with 2 MiB pages, switches to 64-bit execution, sets a kernel stack and calls `pc_boot`. `boot.c` validates the map and probes the top usable page before `kernel/native/main.c` starts Q9. The native path uses a PIT/8259 ticker, TSC calibration, PC PCI configuration ports and a COM1 serial mirror. Its USB keyboard driver targets xHCI. Input on the Mac Pro's built-in USB controller and operation of its legacy timer path remain hardware checks.

The direct IA32 loader is the shortest route because it reuses the Q9 handoff and consumes the sealed Q9 stream directly. GRUB `i386-efi` is a candidate for chainloading the IA32 app from media the firmware discovers. Its Linux loader would require a separate Q9 adapter to replace this handoff. Published MacPro1,1 reports describe USB boots through IA32 GRUB and differences between machines in which media appear in Startup Manager. The Q9 USB image still needs that check on this machine. [MacPro1,1 USB boot report](https://blog.sergem.net/boot-ubuntu-18-04-1-live-usb-on-macpro-11/) · [Startup Manager troubleshooting report](https://apple.stackexchange.com/questions/476769/mac-pro-1-1-linux-boot-issue)

## Build and emulator check

Run from the Q9-OS worktree root with the sibling Q9-Tools checkout, Python 3, Homebrew LLVM tools, `ld.lld`, `lld-link` and QEMU. The first build used Q9-Tools `5a87259`. Use a new build directory to preserve a previously generated image.

```sh
out=build/macpro11
Q9_X64_MACPRO11=1 sh kernel/ports/x86_64/build.sh "$out"
sh kernel/ports/x86_64/uefi/build.sh "$out" ia32
python3 kernel/ports/x86_64/uefi/macpro_image.py "$out/q9ia32.efi" "$out/q9-macpro11.img"
python3 kernel/ports/x86_64/test_macpro11.py "$out/q9-macpro11.img" /opt/homebrew/share/qemu
```

The image contains a protective MBR, primary and backup GPT tables and one FAT32 EFI System Partition starting at LBA 2048. Its only file is `EFI/BOOT/BOOTIA32.EFI`. The loader includes the stage, shim and Q9 stream. Use `q9-macpro11.img` for EFI testing. The shared build also emits `q9-usb.img` for BIOS boot.

QEMU with IA32 OVMF and the `Conroe` CPU model discovered the image over emulated USB and reached the x86-64 Q9 shell. `mfree -s` reported 1006.00 MB across three segments on a 1 GiB guest. The test captured a populated 1024×768 framebuffer. The x64 OVMF regression also passed at 3840×2160, 1920×1080 and 1024×768, including native SATA readback, Ethernet and Files. This exercises OVMF's GOP path. The Apple framebuffer protocol, Startup Manager and actual Mac peripherals require the physical boot.

## First physical boot

1. Boot the Mac Pro's current OS and collect its model, firmware, CPU, installed RAM, GPU, SATA and Ethernet details. On macOS, run `system_profiler SPHardwareDataType SPDisplaysDataType SPMemoryDataType SPSerialATADataType SPPCIDataType SPEthernetDataType` and `diskutil list`. `ioreg -l -p IODeviceTree | grep firmware-abi` can report `EFI32`. If Linux is already available, collect `lspci -nnk`, `lsblk -o NAME,SIZE,MODEL,FSTYPE,MOUNTPOINT` and `free -h`. Record both Ethernet PCI IDs, subsystem IDs and revisions. Apple lists a GeForce 7300 GT as the original standard GPU, and other cards were available. Check the installed GPU and whether it shows the Apple boot picker. [Apple Mac Pro developer note](https://leopard-adc.pepas.com/documentation/HardwareDrivers/Conceptual/Mac_Pro_0704/Articles/arch.html)
2. On the Studio, plug in a disposable USB stick. Use `diskutil list external physical` and `diskutil info /dev/diskN` to verify the device and capacity. Substitute its identifier for `diskN` below. These commands overwrite the selected USB stick. Keep the Mac Pro's internal disk out of the preparation process.

   ```sh
   diskutil unmountDisk /dev/diskN
   sudo dd if=build/macpro11/q9-macpro11.img of=/dev/rdiskN bs=4m
   diskutil eject /dev/diskN
   ```

3. Connect the display and a wired USB keyboard directly to the Mac Pro. Insert the prepared stick, power on while holding Option (Alt), and select its **EFI Boot** entry. Record whether the boot picker lists the stick, whether Q9 displays its startup message and whether `q9$` appears. [Apple Startup Manager key combinations](https://support.apple.com/en-us/102603)
4. If keyboard input works in Q9, run `mfree -s` and `mdir`. Record the available memory, console behavior and any faults after the prompt. Photograph any firmware error or the banner. The firmware keyboard working in Startup Manager does not establish native Q9 keyboard support. If the kernel comes up and the built-in keyboard path is absent, a Q9-compatible PCIe xHCI controller is an option for the next test.
5. If the USB entry is missing, record the GPU and Boot ROM version and try another direct USB port. If known-good IA32 EFI media appears while this stick does not, test chainloading `BOOTIA32.EFI` through that medium or use a spare SATA drive. If the loader reports a framebuffer failure, record the installed graphics card, display and connection. First boot needs a firmware-provided linear framebuffer at least 1024×768 with 32-bit pixels below 4 GiB. If it reports a reservation failure, record the firmware revision so the low-memory map can be diagnosed.

## Ethernet after physical first light

The one-time USB bootstrap uses IA32 `ipxe-legacy.efi` from the iPXE v2.0.0 `ipxeboot.tar.gz` release. If the network boot fails, it launches the Q9 copy on the stick. On a direct cable, the bootstrap uses `192.168.79.2` to reach the Studio at `192.168.79.1:8079`. On a trusted LAN, use the DHCP variant so the Mac Pro has an address assigned by the router. Keep the Studio's wired address stable across lease renewals. [iPXE release](https://github.com/ipxe/ipxe/releases/tag/v2.0.0) · [iPXE chainloading](https://ipxe.org/cmd/chain)

On the Studio, add `192.168.79.1/24` as an alias on the wired interface connected to the Mac Pro. For the Studio's built-in Ethernet port on this switch, that interface is `en0`. The alias does not replace its existing address. Reapply the alias and restart the server if the Studio restarts.

```sh
sudo ifconfig en0 inet 192.168.79.1 netmask 255.255.255.0 alias
python3 kernel/ports/x86_64/uefi/macpro_netboot.py publish build/macpro-net/q9ia32.efi
python3 kernel/ports/x86_64/uefi/macpro_netboot.py serve build/macpro-net/q9ia32.efi
```

To build the USB media, extract `ipxeboot/i386/ipxe-legacy.efi` from the release and pass the existing standalone Q9 EFI application as recovery. Set `--disk-bytes` to the exact size reported by `diskutil info` so the backup GPT lands at the end of that stick. Flash only the identified disposable USB. Leave it connected to the Mac Pro and select it in Startup Manager. Confirm an HTTP 200 for `/q9ia32.efi` in the Studio's log and the Q9 banner on the Mac Pro. On future iterations, run `publish` again and restart the Mac Pro. A failed build leaves the previous image available. The Mac Pro's internal disk is outside this boot path.

```sh
python3 kernel/ports/x86_64/uefi/macpro_netboot.py bootstrap \
  /path/to/ipxeboot/i386/ipxe-legacy.efi build/macpro11/q9ia32.efi \
  build/macpro-net/q9-netboot.img --disk-bytes 1006632960
python3 kernel/ports/x86_64/test_macpro11.py build/macpro-net/q9-netboot.img \
  /opt/homebrew/share/qemu --served-loader build/macpro-net/q9ia32.efi
```

The IA32 OVMF test reaches the Q9 shell through both HTTP over an emulated Intel NIC and the offline Q9 copy. Physical iPXE startup and network transfer still need verification. iPXE runs before Q9 starts. Restart control from the Studio after Q9 takes over requires a native Q9 network path or a separate hardware restart control.

### Shared switch with existing DHCP

The LAN variant uses the Studio's ordinary wired address and a boot key stored on the USB and the Studio. The server requires the key before sending the EFI image. This setup uses HTTP on the local wired LAN. Keep the key file private and the boot endpoint on that trusted LAN.

```sh
(umask 077; python3 -c 'import secrets; print(secrets.token_hex(32))' > build/macpro-net/lan-boot-key)
python3 kernel/ports/x86_64/uefi/macpro_netboot.py bootstrap \
  /path/to/ipxeboot/i386/ipxe-legacy.efi build/macpro11/q9ia32.efi \
  build/macpro-net/q9-lan-netboot.img --disk-bytes 1006632960 \
  --lan-server 10.2.0.2 --key-file build/macpro-net/lan-boot-key
python3 kernel/ports/x86_64/uefi/macpro_netboot.py serve build/macpro-net/q9ia32.efi \
  --bind 10.2.0.2 --key-file build/macpro-net/lan-boot-key
```

The DHCP variant was tested at `10.2.0.2` in QEMU. iPXE received a lease, received HTTP 401 on the first request, retried with the key, received HTTP 200 and ran Q9. It also ran the local recovery image with networking disabled.

### Direct cable when DHCP fails

Connect the Mac Pro directly to a spare Studio Ethernet adapter. Leave the Studio's normal wired LAN connection in place. The Studio's Thunderbolt Ethernet adapter is `en11` on this machine. Give it `172.31.79.1/24` and use `--direct-server 172.31.79.1` with the same `--key-file` when creating the bootstrap. The Mac Pro uses `172.31.79.2/24` without a gateway or DHCP. Bind the server to `172.31.79.1` and test with `--boot-host 172.31.79.1`. If the fetch fails, the bootstrap displays iPXE's interface status before starting local Q9.

### Apple firmware NetBoot on the direct cable

The Q9 Apple NetBoot test uses firmware Ethernet before iPXE runs. It needs the same direct cable and Studio address `172.31.79.1` on `en11`. Its sockets are bound to that interface. DHCP and BSDP accept only this Mac Pro's two Ethernet addresses. TFTP serves only the published Q9 EFI application after the Mac selects the NetBoot image. Keep the direct cable isolated from the LAN.

```sh
sudo /usr/bin/python3 -I -u kernel/ports/x86_64/uefi/macpro_apple_netboot.py \
  build/macpro-net/q9ia32.efi | tee build/macpro-net/apple-netboot.log
```

Start the Mac Pro into Startup Manager with Option and press N to look for a boot image. The Studio log shows DHCP, BSDP discovery and selection, and the TFTP transfer separately. Leave the USB stick in place as local recovery. Ctrl+C stops the Studio's temporary service. The physical Mac Pro requested an 8192-byte TFTP block size and declined option negotiation. The server uses classic 512-byte TFTP by default, which completed a 698,880-byte download to the Mac Pro. The server reads the current published EFI application on each request, so a successful `publish` takes effect at the next NetBoot. [Apple NetBoot startup instructions](https://help.apple.com/advancedserveradmin/mac/4.0/en.lproj/apd5F974D2C-6150-4F4EA510E50C.html) · [BSDP packet format](https://studylib.net/doc/7603315/boot-server-discovery-protocol---open-source)

The reported MacPro1,1 Ethernet family is Intel 80003ES2LAN. Q9's current `driver/network/e1000/e1000.c` accepts `8086:100e` for QEMU and `8086:1502` for the Dell 82579. Use the actual PCI IDs to decide how much can be reused. Verify BARs, MAC/PHY initialization, DMA address limits and TX/RX descriptor behavior for the identified controller. Confirm simple frame round trips before enabling interrupts. The QEMU e1000 test exercises a different device. [MacPro1,1 Linux PCI probes](https://github.com/linuxhw/LsPCI/tree/master/Desktop/Apple/MacPro1/MacPro1%2C1)
