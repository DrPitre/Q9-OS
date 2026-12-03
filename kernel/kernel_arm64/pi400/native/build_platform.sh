#!/bin/sh
# Compile native kernel platform services. Hardware drivers are separate modules.
set -eu
here=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
out=$1
cc=$2
for source in "$here/memory.c" "$here/firmware.c" "$here/platform.c" "$here/update.c" "$here/update_format.c"; do
    name=$(basename "$source" .c)
    "$cc" --target=aarch64-none-elf -mcpu=cortex-a72 -std=c11 -O2 -g \
        -ffreestanding -fno-builtin -fno-stack-protector -fno-pic -mgeneral-regs-only \
        -mstrict-align -DQ9A_PI_DEBUG=${Q9A_PI_DEBUG:-0} -Wall -Wextra -Werror \
        -I"$here/../.." -I"$here" -I"${Q9_TOOLS_ROOT:?}/ports/arm64/include" -c "$source" -o "$out/pinative_$name.o"
done
"$cc" --target=aarch64-none-elf -mcpu=cortex-a72 -c "$here/update_jump.S" -o "$out/pinative_update_jump.o"
