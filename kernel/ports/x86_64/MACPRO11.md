# First boot on the 2006 Mac Pro

## Source baseline

GitHub reports `DrPitre/Q9-OS` as a fork of `Q9-Forge/Q9-OS`. The remote `main` tips inspected were `4e9c39e` and `ee15384`, respectively. The fork's `main` tip is an ancestor of upstream `main`. The Dell UEFI implementation starts at `6624288` and is on the fork's `winman-file-browser` branch. The Mac worktree starts from that branch's remote tip `3671945`, 18 commits ahead of upstream `main`. The original checkout had two untracked `.DS_Store` files and no uncommitted bootloader changes. The local stash was labeled as Pico RP2040 work. [Upstream repository](https://github.com/Q9-Forge/Q9-OS) · [Dell branch](https://github.com/DrPitre/Q9-OS/tree/winman-file-browser)

## Boot protocol

- **Dell.** `uefi/build.sh` links `q9x64.efi` as an x86-64 PE32+ application. `uefi/boot.c` selects a linear XRGB framebuffer through GOP, reserves `0x100000` through `0x77ffff` and allocates a separate SATA staging buffer below 4 GiB. It converts the final EFI memory descriptors to Multiboot v1 memory ranges, supplies a boot-stream module and Q9-specific video and SATA fields, and retries a stale `ExitBootServices` key once. The EFI trampoline installs its own GDT and stack, leaves long mode, disables paging and enters the flat 32-bit stage at `0x200000` with the handoff address in `EBX`.
- **Mac Pro.** `q9ia32.efi` is a PE32 IA32 application. It uses the same EFI map and handoff code and enters the existing standalone 32-bit stage with its embedded kernel-first `q9boot` stream. The Mac profile requires no Q9 SATA partition. On firmware that offers GOP it uses the existing GOP path. With Apple EFI it uses the current 32-bit framebuffer dimensions and scanline pitch from Apple Framebuffer Info when they fit the renderer and aperture. A 1024×768 viewport remains available when the full geometry falls outside those limits. The preferred PE load address is 256 MiB. IA32 OVMF had loaded the default-base image at 4 MiB, inside the range Q9 needs to reserve. [IA32 EFI calling convention](https://uefi.org/specs/UEFI/2.9_A/02_Overview.html) · [Apple framebuffer protocol definition](https://raw.githubusercontent.com/acidanthera/OpenCorePkg/master/Include/Apple/Protocol/AppleFramebufferInfo.h)
- **Kernel.** `usb_entry.S` stages the boot stream at `0x600000`, installs the 32-bit shim at `0x100000`, copies the sealed Q9 kernel to `0x400000` and transfers control to the shim with Multiboot magic `0x2badb002` in `EAX`. `entry.S` checks CPUID for long mode, establishes a 64 GiB identity map with 2 MiB pages, switches to 64-bit execution, sets a kernel stack and calls `pc_boot`. `boot.c` validates the map and probes the top usable page before `kernel/native/main.c` starts Q9. The native path uses a PIT/8259 ticker, TSC calibration, PC PCI configuration ports and a COM1 serial mirror. The Mac Pro profile supports USB boot keyboards on xHCI and on the built-in UHCI controllers.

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

The framebuffer update NetBooted on the physical Mac Pro as build `278782fee59d8a42`. The console filled the display, and `mfree -s` reported 7.98 GB free. The exact firmware scanout dimensions were not recorded.

Build `3825d9534eb41efc` kept keyboard focus in `/w2` after a mouse click and improved title-bar dragging on the physical Mac Pro. The PC video driver ignores the all-ones status of an absent serial port. The Apple framebuffer uses write combining for complete mapped pages where supported, and WINMAN paints uniform clipped regions in scanline order.

## First physical boot

1. Boot the Mac Pro's current OS and collect its model, firmware, CPU, installed RAM, GPU, SATA and Ethernet details. On macOS, run `system_profiler SPHardwareDataType SPDisplaysDataType SPMemoryDataType SPSerialATADataType SPPCIDataType SPEthernetDataType` and `diskutil list`. `ioreg -l -p IODeviceTree | grep firmware-abi` can report `EFI32`. If Linux is already available, collect `lspci -nnk`, `lsblk -o NAME,SIZE,MODEL,FSTYPE,MOUNTPOINT` and `free -h`. Record both Ethernet PCI IDs, subsystem IDs and revisions. Apple lists a GeForce 7300 GT as the original standard GPU, and other cards were available. Check the installed GPU and whether it shows the Apple boot picker. [Apple Mac Pro developer note](https://leopard-adc.pepas.com/documentation/HardwareDrivers/Conceptual/Mac_Pro_0704/Articles/arch.html)
2. On the Studio, plug in a disposable USB stick. Use `diskutil list external physical` and `diskutil info /dev/diskN` to verify the device and capacity. Substitute its identifier for `diskN` below. These commands overwrite the selected USB stick. Keep the Mac Pro's internal disk out of the preparation process.

   ```sh
   diskutil unmountDisk /dev/diskN
   sudo dd if=build/macpro11/q9-macpro11.img of=/dev/rdiskN bs=4m
   diskutil eject /dev/diskN
   ```

3. Connect the display and a wired USB keyboard directly to the Mac Pro. Insert the prepared stick, power on while holding Option (Alt), and select its **EFI Boot** entry. Record whether the boot picker lists the stick, whether Q9 displays its startup message and whether `q9$` appears. [Apple Startup Manager key combinations](https://support.apple.com/en-us/102603)
4. At the Q9 prompt, use the keyboard to run `mfree -s` and `mdir`. Record the available memory, console behavior and any faults after the prompt. Photograph any firmware error or the banner.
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
  --lan-server 192.0.2.2 --key-file build/macpro-net/lan-boot-key
python3 kernel/ports/x86_64/uefi/macpro_netboot.py serve build/macpro-net/q9ia32.efi \
  --bind 192.0.2.2 --key-file build/macpro-net/lan-boot-key
```

The DHCP variant was tested at `192.0.2.2` in QEMU. iPXE received a lease, received HTTP 401 on the first request, retried with the key, received HTTP 200 and ran Q9. It also ran the local recovery image with networking disabled.

### Direct cable when DHCP fails

Connect the Mac Pro directly to a spare Studio Ethernet adapter. Leave the Studio's normal wired LAN connection in place. The Studio's Thunderbolt Ethernet adapter is `en11` on this machine. Give it `172.31.79.1/24` and use `--direct-server 172.31.79.1` with the same `--key-file` when creating the bootstrap. The Mac Pro uses `172.31.79.2/24` without a gateway or DHCP. Bind the server to `172.31.79.1` and test with `--boot-host 172.31.79.1`. If the fetch fails, the bootstrap displays iPXE's interface status before starting local Q9.

### Apple firmware NetBoot on the direct cable

The Q9 Apple NetBoot test uses firmware Ethernet before iPXE runs. It needs the same direct cable and Studio address `172.31.79.1` on `en11`. Its sockets are bound to that interface. DHCP and BSDP accept only this Mac Pro's two Ethernet addresses. TFTP serves only the published Q9 EFI application after the Mac selects the NetBoot image. Keep the direct cable isolated from the LAN.

```sh
sudo /usr/bin/python3 -I -u kernel/ports/x86_64/uefi/macpro_apple_netboot.py \
  build/macpro-net/q9ia32.efi | tee build/macpro-net/apple-netboot.log
```

Start the Mac Pro into Startup Manager with Option and press N to look for a boot image. The Studio log shows DHCP, BSDP discovery and selection, and the TFTP transfer separately. Leave the USB stick in place as local recovery. Ctrl+C stops the Studio's temporary service. The physical Mac Pro requested an 8192-byte TFTP block size for its boot read. The server honored that size, transferred the complete 698,880-byte EFI application and the Mac Pro displayed Q9. The server reads the current published EFI application on each request, so a successful `publish` takes effect at the next NetBoot. [Apple NetBoot startup instructions](https://help.apple.com/advancedserveradmin/mac/4.0/en.lproj/apd5F974D2C-6150-4F4EA510E50C.html) · [BSDP packet format](https://studylib.net/doc/7603315/boot-server-discovery-protocol---open-source)

### Apple NetBoot on the regular switch

Use the Studio's regular Ethernet connection and the Mac Pro's port 1. Disconnect port 2 during the switch test so Q9 chooses the router-connected port. The LAN image requests a DHCP lease and trusts restart requests from the Studio's regular address. Start the LAN service after stopping the dedicated DHCP server.

```sh
python3 kernel/ports/x86_64/uefi/macpro_update.py publish build/macpro-net/lan/q9ia32.efi \
  --studio 192.0.2.2 --dhcp
sudo /usr/bin/python3 -I -u kernel/ports/x86_64/uefi/macpro_apple_netboot.py \
  build/macpro-net/lan/q9ia32.efi --interface en0 --lan 192.0.2.2/24
```

The router assigns the addresses. The Studio responds to BSDP for the Mac Pro and serves the selected image. A TFTP size negotiation ending at block zero can precede the separate file read. Use the address shown in BSDP SELECT for the first status check and confirm it against the router's lease if Q9 receives a different address.

Verified over the regular switch with the Mac Pro's port 1. The router gave the Mac Pro `192.0.2.22`. The Studio published `ff95a2cdd21a42c3`, restarted build `4fbf3d18049ace3d` over the LAN, and received the new build ID after firmware booted it automatically.

```sh
python3 kernel/ports/x86_64/uefi/macpro_update.py deploy build/macpro-net/lan/q9ia32.efi \
  --studio 192.0.2.2 --mac 192.0.2.22 --dhcp
```

### Publishing and restarting from the Studio

Keep the Apple NetBoot server running with the path above. Publish the first managed build, then boot “Q9 Mac Pro” once from Startup Manager.

```sh
python3 kernel/ports/x86_64/uefi/macpro_update.py publish build/macpro-net/q9ia32.efi
```

Unattended updates require the Mac Pro's startup choice to be set to NetBoot. If holding Control on the highlighted NetBoot entry in Startup Manager changes the arrow to a circular arrow, select the entry while holding Control to save it in firmware.

Once the managed build is running and the firmware starts from NetBoot, run this from the Studio after each change.

```sh
python3 kernel/ports/x86_64/uefi/macpro_update.py deploy build/macpro-net/q9ia32.efi
```

The command queries the running build, builds and publishes its replacement, requests a restart, and waits for the new build ID. It keeps each build's restart ticket under `build/macpro-net/reboot-keys/`. The managed build configures the Q9 side of the direct link as `172.31.79.2` and accepts restart requests only from `172.31.79.1` with the running build's ticket. Keep this link physically isolated since TFTP and the restart protocol use plaintext.

The managed profile supports the Intel 80003ES2LAN (`8086:1096`) and uses the linked port. It restores Kumeran MAC-to-PHY settings after the MAC reset and routes ARP to Q9's receive queue. A build with `Q9_MACPRO_CONTROL_PROBE=1` reports descriptor positions and MAC counters during startup. QEMU exercises the update flow with an emulated 82540EM. [Intel 80003ES2LAN setup in Linux](https://github.com/torvalds/linux/blob/master/drivers/net/ethernet/intel/e1000e/80003es2lan.c)

Verified on the physical MacPro1,1. The Studio read build `50f65cb79c15fc06`, published `5c382e11cf108058` and sent the restart request. The firmware fetched the new image automatically, and Q9 reported the new build ID over Ethernet. The USB and internal disk were untouched. The `deploy` command requires a status reply from the running build before it can send a restart request.

### USB keyboard

Q9 can route the built-in ESB2 ports back from EHCI to the four UHCI companions. The same HID boot protocol handles input from a keyboard on a root port or behind a USB hub. The QEMU test types a command and checks its output for both connections.

The physical Mac Pro accepted keyboard input at the Q9 prompt in build `893ce3f17a12fb5f`. The Studio then published the same driver in build `64b20dacbeb131ab`, sent a remote restart, and verified that the Mac Pro NetBooted the new build. The USB stick and internal disk were untouched.

```sh
python3 kernel/ports/x86_64/test_uhci.py build/macpro-net/q9ia32.efi /opt/homebrew/opt/qemu/share/qemu
```

### Internal SATA volumes and EFI startup

The shared PC AHCI inventory and volume bindings expose the four bay ports as `/h0` through `/h3`. All four descriptors use the same resident `rbahci` module. Each descriptor selects its own AHCI port and mounts only a GPT-validated Q9 FAT32 partition. The inventory also reports the two auxiliary controller ports.

The lab Mac Pro identified two populated ports. Both drives were reinitialized, with an IA32 EFI startup partition and a separate writable Q9 volume on each.

| Port | Q9 path | Drive | ATA serial |
| --- | --- | --- | --- |
| 0 | `/h0` | 250 GB WDC WD2500JS-41MVB1 | (inventory output) |
| 1 | `/h1` | 160 GB WDC WD1600JD-75HBB0 | (inventory output) |

The Studio can collect a target manifest from the running Mac Pro and verify a write, readback, and scratch-file removal on each populated bay. Keep the exact ATA serial bytes in the JSON, including any leading spaces.

```sh
python3 kernel/ports/x86_64/uefi/macpro_update.py inventory build/macpro-net/lan/q9ia32.efi \
  --studio 192.0.2.2 --mac 192.0.2.22 > targets.json
python3 kernel/ports/x86_64/uefi/macpro_update.py check-sata build/macpro-net/lan/q9ia32.efi \
  --studio 192.0.2.2 --mac 192.0.2.22
```

`macpro_sata.py` produces a separate, destructive EFI application that checks every target's port, exact ATA serial, capacity and logical sector size before it writes. The application reads back the installed layout, validates both GPT copies, and starts the EFI executable read from the selected SATA drive. To test an installed copy without writing, rebuild the application with the same installed loader and `--verify-only --boot-port 0` or `--verify-only --boot-port 1`. Use the known-good managed EFI image for recovery. The `--refresh` mode rechecks the installed GPT and updates only the existing EFI partition contents. It preserves the Q9 volume. Preserve the normal NetBoot file and restore it after the test so persistent LAN publishing continues to work.

On this Mac Pro the Studio remotely started Q9 build `e590317f58d0f680` from each SATA drive using the NetBoot verifier. Both `/h0` and `/h1` passed the write and readback check. An emulated four-drive Mac profile also passed writes and readback on every bay. All four test files survived an EFI-only refresh. An IA32 OVMF test booted from each SATA EFI partition with no network or USB boot media. These early tests used LAN NetBoot as the startup preference. The direct SATA section below records the current setup.

### SSH transport check

The Studio completed an OpenSSH public-key login and remote command with the encrypted SSH stream relayed through Q9's native TCP stack on the physical Mac Pro. The client verified the server's host key and the command returned `q9-ssh-transport-ok` after 7,844 bytes traversed Q9. The SSH client and server ran on the Studio. Q9 provided a temporary TCP echo path for the authenticated management test. This was a transport check performed before enabling the native SSH daemon.


### Shared sign-on and restart

Build `89c323f10cff35ce` uses the shared sign-on on both installed SATA copies and on LAN NetBoot. The Mac Pro and other x86-64 profiles use the same init module configuration and shared `sysgo` code for `Q9-OS/x86-64 0.2`. ARM64 and RV64 use the same renderer with their architecture names in the init module. Ethernet and SATA access use the common network and filesystem services. IA32 firmware entry, Apple firmware graphics and NetBoot discovery, and the platform's hardware initialization stay in hardware support.

The shared native `reboot` command calls the kernel power service, which delegates reset to the platform. An SSH-enabled port can run the command remotely through `tools/image/q9ssh.py --reboot`. The optional shared native listener in `cmds/sysgo/remote_control.c` gives bootstrap builds with `/sock` a second authenticated transport to the same power service. The diskless x86-64 and networked Pi profiles take `Q9_REMOTE_CONTROL_KEY` and `Q9_REMOTE_CONTROL_HOST` to enable that listener. Use `Q9_REMOTE_CONTROL_GUEST=dhcp` for LAN configuration.

The Studio verified the shared listener on the physical Mac Pro and on a standard x86-64 QEMU guest. The networked ARM64 Pi modules also built with the listener enabled.


### Native SSH

The standalone Mac Pro profile can start the shared Q9 SSH daemon with an enrolled ECDSA P-256 public key. It generates the host key on the Mac Pro and keeps it on the first Q9 SATA volume under `/dd/SYS`. An existing authorization file must match the configured Studio key. The daemon listens on TCP port 2222 and uses Q9's shared PTY, socket, and reboot services.

The Mac Pro's Xeon predates RDRAND. The optional PC entropy driver supplies the existing `/rng` interface using the pinned upstream Jitterentropy library and its startup and collection health tests. The stock RDRAND driver remains the default when the optional source checkout is absent. The pinned revision is in `tools/q9build/jitterentropy.py`. [Jitterentropy source](https://github.com/smuellerDD/jitterentropy-library) · [Redistribution notice](../../../driver/scf/pcrng/JITTERENTROPY-LICENSE)

To rebuild the native SSH profile, set `Q9_X64_SSH=1`, `Q9_WOLFSSL_ROOT`, `Q9_WOLFSSH_ROOT`, `Q9_JITTERENTROPY_ROOT`, and `Q9_SSH_BOOT_PUBLIC_KEY` before publishing through `macpro_update.py`. The last variable points to the Studio's OpenSSH `.pub` file. The corresponding private key stays on the Studio and the `.known_hosts` file pins the Mac Pro's host key.

```sh
python3 tools/image/q9ssh.py --address 192.0.2.22 --identity build/macpro-net/native-ssh/studio --check
python3 tools/image/q9ssh.py --address 192.0.2.22 --identity build/macpro-net/native-ssh/studio --reboot
```

On the physical Mac Pro, build `15117caeff2ed555` authenticated the Studio's key and ran `mfree -s` over native SSH. The Studio refreshed both internal EFI boot copies, issued `reboot` through the shared SSH client, observed a new firmware download, and authenticated again with the same pinned host key.


### Direct SATA startup and SSH updates

The physical Mac Pro starts the IA32 EFI loader from the primary internal SATA drive. Both internal EFI partitions carry the loader. The current firmware boot order selects the primary SATA drive first and retains LAN NetBoot as a recovery choice. The one-time internal startup succeeded before changing the default.

Set `Q9_X64_SATA_BOOTFILE=1` when building this Mac Pro profile. The IA32 EFI loader uses the shared PC SATA boot selector to load `/dd/q9boot` from the Q9 partition. It validates the candidate against the sealed loader inventory, tries `q9boot.old` when the primary is unavailable or invalid, and carries its embedded recovery stream. Compatible updates publish just `q9boot` through the existing authenticated SSH installer.

```sh
python3 tools/image/q9ssh.py --address 192.0.2.22   --identity build/macpro-net/native-ssh/studio --send /path/to/build/q9boot --reboot
```

The Studio uploaded build `de509dd7fcd5e889` over native SSH, issued `reboot`, and authenticated again with the same pinned host key. The running build reported the new build ID, the on-disk SHA-256 matched the uploaded bootfile, and the NetBoot server recorded no discovery, selection, or TFTP transfer during that reboot.
