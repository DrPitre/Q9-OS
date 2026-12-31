/* ARM32 binding for the shared parameter-block platform contract. */
#include "q9_port.h"
#include "q9k_sysglob.h"
#include "q9param_platform.h"

/* Preserve the module's ARM PIC base across calls into its platform callbacks. */
extern uint32_t zero_platform_call(void *data, uintptr_t entry, uintptr_t arg);
static void *platform_data;
static Q9_ParamPlatformOps platform;

uint32_t zero_platform_bind(void)
{
    Q9X_ModDirEntry *module;
    uint32_t error = Q9X_ModDirFind(&Q9X_g.moddir, "platform", Q9X_MT_SYSTEM, &module);
    if (error) return error;
    uint32_t entry;
    error = Q9X_ModuleInstantiate("platform", Q9X_MT_SYSTEM, &entry, &platform_data);
    if (error) return error;
    if (zero_platform_call(platform_data, entry, (uintptr_t)&platform) ||
        !q9_param_platform_valid(&platform, (uintptr_t)module->module, module->info.size))
        return Q9_ERR_BMID;
    return Q9_ERR_OK;
}

void Q9X_PicInit(void)
{
    zero_platform_call(platform_data, (uintptr_t)platform.pic_init, 0);
}

void Q9X_PicUnmask(uint8_t irq)
{
    if (irq) Q9X_Panic("unknown interrupt", 0);
    zero_platform_call(platform_data, (uintptr_t)platform.pic_unmask, irq);
}

void Q9X_PicEoi(uint8_t irq)
{
    zero_platform_call(platform_data, (uintptr_t)platform.pic_eoi, irq);
}

void Q9X_PitInit(uint32_t hz)
{
    zero_platform_call(platform_data, (uintptr_t)platform.pit_init, hz);
}

uint32_t Q9X_PlatformReset(void)
{
    zero_platform_call(platform_data, (uintptr_t)platform.reset, 0);
    return Q9_ERR_UNKSVC;
}
