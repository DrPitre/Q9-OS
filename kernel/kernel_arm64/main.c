/* Q9 ARM64 cold start, UART and allocator bring-up; then enter the process runtime. */
#include <stdint.h>
#include "boot_info.h"
#if defined(Q9A_BOARD_PI400) || defined(Q9A_RAW_BOOT)
#include "boot_modules.h"
#include "q9x86_string.h"
#endif
#include "platform.h"
#ifdef Q9A_BOARD_PI400
#include "pi400/native/memory.h"
extern int q9_pi_memory_reservations(struct q9_memory_map *);
extern unsigned char __data_load[],__data_start[],__data_end[];
extern void q9_pi_power(uint64_t);
#endif
#include "q9x86_arena.h"
#include "q9x86_errno.h"

#ifdef Q9A_IDENTITY_MMU
#define HEAP_ALIGNMENT 4096
#else
#define HEAP_ALIGNMENT 16
#endif
static unsigned char heap[1024 * 1024] __attribute__((aligned(HEAP_ALIGNMENT)));

static void (*early_console)(unsigned char);
static void (*runtime_console)(void *,unsigned char);
static void *console_context;
static const void *platform_boot_context;
void q9a_early_putchar(unsigned char ch) { if(early_console) early_console(ch); }
const void *q9a_boot_context(void) { return platform_boot_context; }
void q9a_set_console(void (*put)(void *,unsigned char),void *context)
{ console_context=context;runtime_console=put; }
void q9a_putchar(unsigned char ch)
{ if(runtime_console) runtime_console(console_context,ch);else q9a_early_putchar(ch); }
void q9a_puts(const char *text) { while(*text) q9a_putchar((unsigned char)*text++); }

#ifdef Q9A_TEST
static void finish(unsigned int result)
{
    /* AArch64 semihosting SYS_EXIT_EXTENDED, enabled explicitly by the runner. */
    uint64_t block[2] = {0x20026, result};
    register uint64_t operation __asm__("x0") = 0x20;
    register uint64_t argument __asm__("x1") = (uintptr_t)block;
    __asm__ volatile("hlt #0xf000" : "+r"(operation), "+r"(argument) : : "memory");
    for (;;) __asm__ volatile("wfe");
}

#endif

void q9a_power(uint64_t operation)
{
#ifdef Q9A_BOARD_PI400
    q9_pi_power(operation);
#else
    register uint64_t function __asm__("x0") = operation;
    __asm__ volatile("hvc #0" : "+r"(function) : : "x1", "x2", "x3", "memory");
#endif
}

#if defined(Q9A_BOARD_PI400) && Q9A_PI_DEBUG
static void memory_amount(uint64_t bytes)
{
    char digits[24];unsigned n=0;uint64_t value=bytes/1024;
    do { digits[n++]=(char)('0'+value%10);value/=10; } while(value);
    while(n) q9a_putchar((unsigned char)digits[--n]);
    q9a_puts(" KiB");
}
#endif
extern void q9a_enable_identity_mmu(void *, size_t);
extern void q9a_start_runtime(Q9X_Arena *, uint64_t, uint64_t, const struct q9a_boot_info *);

#if defined(Q9A_BOARD_PI400) || defined(Q9A_RAW_BOOT)
static int boot_read(void *context,void *out,size_t size)
{
    const uint8_t **source=context;
    memcpy(out,*source,size);*source+=size;return 0;
}
static const struct q9a_boot_info *prepare_boot(const struct q9a_boot_info *input)
{
    uintptr_t p=(uintptr_t)input;
    if(p<Q9A_BOOT_ADDRESS || p>Q9A_KERNEL_ADDRESS-sizeof(*input)) return 0;
    if(input->magic!=Q9A_BOOT_FILE_MAGIC) return input;
    if((uintptr_t)input->modules!=Q9A_BOOT_FILE_ADDRESS ||
       input->count>Q9A_BOOT_FILE_LIMIT || input->count<Q9A_BOOT_ENTRY_OFFSET+4) return 0;
    struct q9a_boot_info *output=(void *)Q9A_BOOT_POOL_ADDRESS;
    struct q9a_boot_module *modules=(void *)(Q9A_BOOT_POOL_ADDRESS+0x40);
    const uint8_t *source=(const void *)input->modules,*kernel;
    size_t size;
    if(q9_boot_bundle(boot_read,&source,input->count,(void *)(Q9A_BOOT_POOL_ADDRESS+0x1000),0xff000,
                      modules,output,&kernel,&size)) return 0;
    extern const uint8_t q9a_kernel_module[],__bss_start[];
    /* The raw stream must begin with this exact kernel image. All format,
     * profile, type and directory checks remain in the kernel runtime. */
    if(size!=(size_t)(__bss_start-q9a_kernel_module) ||
       q9a_read32(kernel+0x24)!=Q9A_BOOT_ENTRY_OFFSET ||
       memcmp(kernel,q9a_kernel_module,size)) return 0;
    output->early_put=input->early_put;
    return output;
}
#endif
void q9a_main(const struct q9a_boot_info *boot_info, const void *firmware_dtb)
{
    (void)boot_info;
    (void)firmware_dtb;
#ifdef Q9A_BOARD_PI400
    for(size_t i=0;i<(size_t)(__data_end-__data_start);i++) __data_start[i]=__data_load[i];
#endif
#if defined(Q9A_BOARD_PI400) || defined(Q9A_RAW_BOOT)
    /* Diagnostics use the bootstrap console until native drivers start. */
    if((uintptr_t)boot_info>=Q9A_BOOT_ADDRESS && (uintptr_t)boot_info<=Q9A_KERNEL_ADDRESS-sizeof(*boot_info))
        early_console=boot_info->early_put;
    boot_info=prepare_boot(boot_info);
    if(!boot_info) {
        q9a_puts("Q9 kernel: invalid boot module stream\r\n");
        goto fail;
    }
#endif
#if !defined(Q9A_BOARD_PI400) && !defined(Q9A_RAW_BOOT)
    if(boot_info) early_console=boot_info->early_put;
#endif
    static Q9X_Arena arena;
    void *first = 0, *second = 0;
    size_t a = 1, b = 4097;
    uint64_t level, start, now, frequency;
    __asm__ volatile("mrs %0, CurrentEL" : "=r"(level));
    if (level != 4 || sizeof(void *) != 8) goto fail;
    q9a_enable_identity_mmu(heap,sizeof(heap));
    Q9X_ArenaInit(&arena);
    if (Q9X_ArenaAddRegion(&arena, heap, sizeof(heap)) != Q9_ERR_OK) goto fail;
    if (Q9X_ArenaAlloc(&arena, &a, &first) != Q9_ERR_OK || a != 16) goto fail;
    if (Q9X_ArenaAlloc(&arena, &b, &second) != Q9_ERR_OK || b != 4112) goto fail;
    if (first == second || ((uintptr_t)first & 15) || ((uintptr_t)second & 15)) goto fail;
    *(volatile uint64_t *)first = UINT64_C(0x123456789abcdef0);
    *(volatile uint64_t *)second = UINT64_C(0xfedcba9876543210);
    if (*(volatile uint64_t *)first != UINT64_C(0x123456789abcdef0)) goto fail;
    if (Q9X_ArenaFree(&arena, first, a) != Q9_ERR_OK) goto fail;
    if (Q9X_ArenaFree(&arena, second, b) != Q9_ERR_OK) goto fail;
    if (arena.free_size != sizeof(heap) || Q9X_ArenaLargestFree(&arena) != sizeof(heap)) goto fail;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(frequency));
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(start));
    if (frequency == 0) goto fail;
    do { __asm__ volatile("mrs %0, cntpct_el0" : "=r"(now)); } while (now == start);
#ifdef Q9A_TEST
    q9a_puts("Q9 ARM64: BOOTSTRAP PASS\r\n");
    finish(0);
#else
#ifdef Q9A_BOARD_PI400
    early_console=boot_info->early_put;
    platform_boot_context=firmware_dtb;
    struct q9_memory_map map;
    if(q9_memory_parse(firmware_dtb,256*1024,&map) &&
       q9_memory_exclude(&map,0,0x01000000) &&
       q9_memory_exclude(&map,0xfc000000,UINT64_MAX-0xfc000000) &&
       q9_pi_memory_reservations(&map)) {
        /* The initial arena has no outstanding allocations. Replace it only
         * after the complete map and every exclusion have been validated. */
        uint64_t usable=0;
        for(unsigned i=0;i<map.count;i++) {
            map.range[i].start=(map.range[i].start+4095)&~UINT64_C(4095);
            map.range[i].end &= ~UINT64_C(4095);
            if(map.range[i].end>map.range[i].start) usable+=map.range[i].end-map.range[i].start;
        }
        if(usable>=sizeof(heap)) {
            Q9X_ArenaInit(&arena);
            for(unsigned i=0;i<map.count;i++) if(map.range[i].end>map.range[i].start &&
                Q9X_ArenaAddRegion(&arena,(void *)(uintptr_t)map.range[i].start,
                    map.range[i].end-map.range[i].start)!=Q9_ERR_OK) goto fail;
#if Q9A_PI_DEBUG
            q9a_puts("RAM: ");memory_amount(map.discovered);
            q9a_puts(" discovered, ");memory_amount(arena.total_size);
            q9a_puts(" usable (firmware map)\r\n");
#endif
        } else q9a_puts("RAM: no usable banks; 1 MiB fallback\r\n");
    } else q9a_puts("RAM: invalid or missing firmware map; 1 MiB fallback\r\n");
#endif
    q9a_start_runtime(&arena, start, frequency, boot_info);
#endif
fail:
    q9a_puts("Q9 ARM64: BOOTSTRAP FAIL\r\n");
#ifdef Q9A_TEST
    finish(1);
#else
    for (;;) __asm__ volatile("wfe");
#endif
}
