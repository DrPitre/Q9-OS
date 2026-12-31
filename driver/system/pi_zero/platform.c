#include "q9param_platform.h"
#include "bcm_board.h"
#include "../bcm/watchdog.h"

#define BCM2835_BASE 0x20000000U
#define TIMER(offset) (*(volatile uint32_t *)(BCM2835_BASE + 0x3000U + (offset)))
#define IRQ(offset) (*(volatile uint32_t *)(BCM2835_BASE + 0xb200U + (offset)))

static uint32_t period;

static void pic_init(void)
{
    IRQ(0x1c) = IRQ(0x20) = IRQ(0x24) = UINT32_MAX;
}

static void pic_unmask(uint8_t irq)
{
    if (!irq) IRQ(0x10) = 2;
}

static void pit_init(uint32_t hz)
{
    period = 1000000U / hz;
    TIMER(0) = 2;
    TIMER(0x10) = TIMER(4) + period;
}

static void pic_eoi(uint8_t irq)
{
    (void)irq;
    TIMER(0) = 2;
    TIMER(0x10) = TIMER(4) + period;
}

static void reset(void)
{
    __asm__ volatile("cpsid i" ::: "memory");
    q9_bcm_watchdog(BCM2835_BASE, 32);
    q9_bcm_barrier();
    for (;;) {}
}

uint32_t q9_zero_platform_start(Q9_ParamPlatformOps *ops)
{
    *ops = (Q9_ParamPlatformOps){Q9_PARAM_PLATFORM_ABI, sizeof(*ops),
        pic_init, pic_unmask, pic_eoi, pit_init, reset};
    return 0;
}
