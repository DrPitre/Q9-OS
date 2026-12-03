/* Board reset only. Device I/O is owned by IOMan and descriptor-bound modules. */
#include <stdint.h>
void q9_pi_power(uint64_t operation)
{
    if(operation==0x84000009) {
        *(volatile uint32_t *)(uintptr_t)0xfe100024=0x5a000020;
        *(volatile uint32_t *)(uintptr_t)0xfe10001c=0x5a000020;
    }
    for(;;) __asm__ volatile("wfe");
}
