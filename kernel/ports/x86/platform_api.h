#ifndef Q9X86_PLATFORM_API_H
#define Q9X86_PLATFORM_API_H

#include "q9param_platform.h"

#define Q9X86_PLATFORM_ABI Q9_PARAM_PLATFORM_ABI
typedef Q9_ParamPlatformOps Q9X86_PlatformOps;

uint32_t Q9X86_PlatformBindModules(void);
const Q9X86_PlatformOps *Q9X86_Platform(void);

#endif
