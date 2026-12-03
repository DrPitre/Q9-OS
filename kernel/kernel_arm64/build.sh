#!/bin/sh
# Build the freestanding Q9 ARM64 bootstrap with Clang and LLVM's ELF linker.
set -eu
here=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
out=${1:-"$here/build"}
mkdir -p "$out"
out=$(CDPATH= cd -- "$out" && pwd)
PATH="/opt/homebrew/bin:$PATH"
if [ -n "${Q9A_CC:-}" ]; then
    cc=$Q9A_CC
elif [ "$(uname -s)" = Darwin ]; then
    cc=$(xcrun --find clang)
else
    cc=clang
fi
ld=${Q9A_LD:-ld.lld}
common="$here/../kernel_x86"
case "${Q9A_VARIANT:-console}" in
    console) defs= ;;
    test) defs=-DQ9A_TEST ;;
    *) echo "Q9A_VARIANT must be console or test" >&2; exit 2 ;;
esac
kernel_script="$here/kernel.ld"
boot_script="$here/boot/boot.ld"
case "${Q9A_BOARD:-virt}" in
    virt) ;;
    pi400)
        defs="$defs -DQ9A_BOARD_PI400=1 -DQ9A_PI_RECOVERY=${Q9A_PI_RECOVERY:-0} -DQ9A_PI_DEBUG=${Q9A_PI_DEBUG:-0}"
        export Q9A_RESIDENT_COMMANDS=all
        export Q9A_INIT_CONFIG=${Q9A_INIT_CONFIG:-"$here/pi400/native/init.json"}
        export Q9A_TERM_CONFIG=${Q9A_TERM_CONFIG:-"$here/pi400/native/term.json"}
        sed 's/0x40200000/0x00200000/g' "$here/kernel.ld" > "$out/kernel-pi.ld"
        sed -e 's/0x40080000/0x00080000/g' -e 's/0x40200000/0x00200000/g' "$here/boot/boot.ld" > "$out/boot-pi.ld"
        kernel_script="$here/pi400/native/kernel.ld"; boot_script="$out/boot-pi.ld"
        if [ "${Q9A_MMU:-off}" != off ]; then echo "Native Pi currently requires Q9A_MMU=off" >&2; exit 2; fi ;;
    *) echo "Q9A_BOARD must be virt or pi400" >&2; exit 2 ;;
esac
case "${Q9A_MMU:-off}" in
    off) ;;
    identity)
        defs="$defs -DQ9A_IDENTITY_MMU=1"
        # Translation tables require page-aligned BSS; keep CRC at the file/BSS boundary.
        sed 's/ALIGN(\. + 4, 16)/ALIGN(. + 4, 4096)/' "$here/kernel.ld" > "$out/kernel.ld"
        kernel_script="$out/kernel.ld" ;;
    *) echo "Q9A_MMU must be off or identity" >&2; exit 2 ;;
esac
python3 "$here/tools_build_modules.py" "$out" "$cc" "$ld"
# Reuse Q9's existing arena, module validation and directory implementations.
for source in "$here/main.c" "$here/identity_mmu.c" "$here/runtime.c" "$here/context.S" "$here/entry.S" "$here/kernel_header.S" \
    "$common/q9x86_arena.c" "$common/q9x86_module.c" "$common/q9x86_moddir.c" \
    "$common/q9x86_string.c" "$common/q9x86_initmod.c"; do
    name=$(basename "$source"); name=${name%.*}
    "$cc" --target=aarch64-none-elf -mcpu=cortex-a72 -std=c11 -O2 -g \
        -ffreestanding -fno-builtin -fno-stack-protector -fno-pic \
        $defs -DQ9X_MODULE_SYNC=0xFF79U -mgeneral-regs-only -mstrict-align -Wall -Wextra -Werror -I"$common" \
        -c "$source" -o "$out/$name.o"
done
# Paths are passed as distinct arguments, including workspaces with spaces.
set --
for name in main identity_mmu runtime context entry kernel_header q9x86_arena q9x86_module q9x86_moddir q9x86_string q9x86_initmod; do
    set -- "$@" "$out/$name.o"
done
if [ "${Q9A_BOARD:-virt}" = pi400 ]; then
    sh "$here/pi400/native/build_platform.sh" "$out" "$cc"
    for object in "$out"/pinative_*.o; do set -- "$@" "$object"; done
fi
"$ld" -m aarch64elf -T "$kernel_script" --build-id=none \
    -o "$out/q9arm64.elf" "$@"
echo "Built $out/q9arm64.elf"

python3 "$here/tools_build_kernel.py" "$out"
for source in "$here/boot/entry.S" "$here/boot/loader.c" "$out/kernel_payload.S" "$out/bootmodules.S"; do
    name=$(basename "$source"); name=${name%.*}
    "$cc" --target=aarch64-none-elf -mcpu=cortex-a72 -O2 -ffreestanding \
        -fno-builtin -fno-stack-protector -mgeneral-regs-only -mstrict-align \
        -Wall -Wextra -Werror $defs -c "$source" -o "$out/boot_$name.o"
done
set -- "$out/boot_entry.o" "$out/boot_loader.o" "$out/boot_kernel_payload.o" "$out/boot_bootmodules.o"
if [ "${Q9A_BOARD:-virt}" = pi400 ]; then
    "$cc" --target=aarch64-none-elf -mcpu=cortex-a72 -O2 -ffreestanding -fno-builtin -mgeneral-regs-only \
        -DQ9A_PI_DEBUG=${Q9A_PI_DEBUG:-0} -c "$here/../../driver/video/pi400/display.c" -o "$out/boot_pi_video.o"
    "$cc" --target=aarch64-none-elf -mcpu=cortex-a72 -O2 -ffreestanding -fno-builtin -mgeneral-regs-only \
        -c "$here/../../driver/video/pi400/framebuffer.c" -o "$out/boot_pi_framebuffer.o"
    set -- "$@" "$out/boot_pi_video.o" "$out/boot_pi_framebuffer.o" "$out/pinative_firmware.o" "$out/pinative_memory.o" "$out/q9x86_string.o"
fi
"$ld" -m aarch64elf -T "$boot_script" --build-id=none -o "$out/q9boot.elf" "$@"
echo "Built $out/q9boot.elf (Q9 module boot loader)"

if [ "${Q9A_BOARD:-virt}" = pi400 ]; then
    llvm-objcopy -O binary "$out/q9boot.elf" "$out/q9pi400.img"
    echo "Built $out/q9pi400.img (standalone Pi 400 image)"
    python3 "$here/pi400/native/update_tool.py" pack "$out/q9pi400.img" "$out/q9pi400.q9u"
fi
