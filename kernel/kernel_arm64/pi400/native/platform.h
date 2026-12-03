#ifndef Q9_PI_PLATFORM_H
#define Q9_PI_PLATFORM_H
#include <stdint.h>
int q9_pi_mailbox(volatile uint32_t *);
void q9_pi_power(uint64_t);
#endif
