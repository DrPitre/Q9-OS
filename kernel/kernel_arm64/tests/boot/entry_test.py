#!/usr/bin/env python3
"""Run the raw-boot kernel entry on QEMU raspi4b, without emulating SD/USB.

Uses production modules and a kernel with its existing BOOTSTRAP test exit.
The storage adapter is tested separately by boot_test.py.
"""
from pathlib import Path
import os, subprocess, sys, tempfile
here=Path(__file__).resolve().parents[2]
build=Path(sys.argv[1]).resolve()
cc=os.environ.get('Q9A_CC') or subprocess.check_output(['xcrun','--find','clang'],text=True).strip()
flags=['--target=aarch64-none-elf','-mcpu=cortex-a72','-O2','-ffreestanding','-fno-builtin',
       '-fno-stack-protector','-mgeneral-regs-only','-mstrict-align','-DQ9A_BOARD_PI400=1','-DQ9A_TEST',
       '-I'+str(here),'-I'+str(here.parent/'kernel_x86')]
with tempfile.TemporaryDirectory(prefix='q9-boot-entry-') as temp:
    out=Path(temp)
    def compile(source,name):
        obj=out/(name+'.o');subprocess.run([cc,*flags,'-c',str(source),'-o',str(obj)],check=True);return obj
    main=compile(here/'main.c','main')
    names=['identity_mmu','runtime','context','entry','kernel_header','q9x86_arena','q9x86_module',
           'q9x86_moddir','q9x86_string','q9x86_initmod']
    objs=[main]+[build/(name+'.o') for name in names]+sorted(build.glob('pinative_*.o'))
    subprocess.run(['ld.lld','-m','aarch64elf','-T',str(here/'pi400/native/kernel.ld'),'-o',str(out/'q9arm64.elf'),*map(str,objs)],check=True)
    subprocess.run([sys.executable,str(here/'tools_build_kernel.py'),str(out)],check=True,env=dict(os.environ,Q9A_BOARD='pi400'))
    kernel=(out/'kernel.mod').read_bytes()
    original=(build/'kernel.mod').stat().st_size
    stream=kernel+(build/'q9boot').read_bytes()[original:]
    boot=out/'boot.c';boot.write_text('''
#include "boot_info.h"
static void early(unsigned char ch) {
    while(*(volatile unsigned *)(uintptr_t)0xfe201018&(1U<<5)) {}
    *(volatile unsigned *)(uintptr_t)0xfe201000=ch;
}
void q9boot_main(const void *tree) {
    (void)tree;
    struct q9a_boot_info info={Q9A_BOOT_FILE_MAGIC,STREAM_SIZE,(void *)Q9A_BOOT_FILE_ADDRESS,early};
    ((void (*)(const struct q9a_boot_info *,const void *))0x200800)(&info,0);
    for(;;) __asm__ volatile("wfe");
}
'''.replace('STREAM_SIZE',str(len(stream))))
    objs=[compile(here/'boot/entry.S','entry'),compile(boot,'boot')]
    script=out/'boot.ld';script.write_text((here/'boot/boot.ld').read_text().replace('0x40080000','0x80000').replace('0x40200000','0x100000'))
    subprocess.run(['ld.lld','-m','aarch64elf','-T',str(script),'-o',str(out/'boot.elf'),*map(str,objs)],check=True)
    subprocess.run(['llvm-objcopy','-O','binary',str(out/'boot.elf'),str(out/'boot.img')],check=True)
    for corrupt in (False,True):
        data=bytearray(stream)
        if corrupt:data[len(kernel)+100]^=1
        (out/'q9boot').write_bytes(data)
        run=subprocess.run(['qemu-system-aarch64','-M','raspi4b','-display','none','-serial','stdio','-monitor','none',
            '-semihosting-config','enable=on,target=native','-kernel',str(out/'boot.img'),
            '-device',f'loader,file={out/"q9boot"},addr=0x200000,force-raw=on',
            '-device',f'loader,file={out/"q9boot"},addr=0x800000,force-raw=on'],
            text=True,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,timeout=30)
        expected=1 if corrupt else 0
        assert run.returncode==expected,(corrupt,run.returncode,run.stdout)
        assert ('invalid boot module stream' if corrupt else 'BOOTSTRAP PASS') in run.stdout,run.stdout
        print(run.stdout.strip())
print('Native raw-boot kernel entry and corrupt-module rejection passed')
