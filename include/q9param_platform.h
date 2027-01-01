/* Runtime interrupt, timer and reset callbacks for the parameter-block kernel. */
#ifndef Q9_PARAM_PLATFORM_H
#define Q9_PARAM_PLATFORM_H
#include <stdint.h>

#define Q9_PARAM_PLATFORM_ABI 2U

typedef struct {
    uint32_t abi;
    uint32_t size;
    void (*pic_init)(void);
    void (*pic_unmask)(uint8_t irq);
    void (*pic_eoi)(uint8_t irq);
    void (*pit_init)(uint32_t hz);
    void (*reset)(void);
} Q9_ParamPlatformOps;

static inline int q9_param_platform_valid(const Q9_ParamPlatformOps *ops,
                                         uintptr_t base, uint32_t size)
{
    return ops->abi == Q9_PARAM_PLATFORM_ABI && ops->size == sizeof(*ops) &&
        (uintptr_t)ops->pic_init - base < size &&
        (uintptr_t)ops->pic_unmask - base < size &&
        (uintptr_t)ops->pic_eoi - base < size &&
        (uintptr_t)ops->pit_init - base < size &&
        (uintptr_t)ops->reset - base < size;
}
#endif
