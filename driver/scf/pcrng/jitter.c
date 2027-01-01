/* Q9 raw-device adapter for the upstream freestanding Jitterentropy library. */
#include "q9raw.h"
#include "q9errno.h"
#include "jitterentropy.h"

/* The collector has small control allocations and a separate timing buffer.
 * The upstream allocator wipes both kinds of memory before calling free. */
static _Alignas(16) uint8_t small[8][8192], large[2][512 * 1024];
static unsigned small_used, large_used;
static struct rand_data *collector;
static const unsigned options=JENT_DISABLE_INTERNAL_TIMER | JENT_MAX_MEMSIZE_512kB;

static void *allocate(void *base, size_t unit, unsigned count, unsigned *used)
{
    for (unsigned i=0; i<count; ++i) {
        if (*used & (1U<<i)) continue;
        *used|=1U<<i;
        return (uint8_t *)base+i*unit;
    }
    return 0;
}

void *malloc(size_t size)
{
    if (size<=sizeof(small[0])) return allocate(small,sizeof(small[0]),8,&small_used);
    if (size<=sizeof(large[0])) return allocate(large,sizeof(large[0]),2,&large_used);
    return 0;
}

void free(void *pointer)
{
    for (unsigned i=0;i<8;++i)
        if (pointer==small[i]) small_used&=~(1U<<i);
    for (unsigned i=0;i<2;++i)
        if (pointer==large[i]) large_used&=~(1U<<i);
}

int64_t q9a_driver_dispatch(void *state,uint64_t op,uintptr_t unit,uintptr_t arg)
{
    (void)state;
    if (op==Q9D_START) {
        if (!collector && !jent_entropy_init_ex(0,options))
            collector=jent_entropy_collector_alloc(0,options);
        return collector ? 0 : -Q9_ERR_NOTRDY;
    }
    if (op==Q9D_STOP) {
        if (collector) jent_entropy_collector_free(collector);
        collector=0;
        return 0;
    }
    if (unit) return -Q9_ERR_BPNAM;
    if (op==Q9_RAW_CLOSE) return 0;
    if (op==Q9_RAW_OPEN) return arg==1 ? 0 : -Q9_ERR_BMODE;
    if (op!=Q9D_READ || !arg) return -Q9_ERR_UNKSVC;
    if (!collector) return -Q9_ERR_NOTRDY;
    struct q9_raw_span *span=(void *)arg;
    ssize_t count=jent_read_entropy(collector,(char *)span->bytes,span->count);
    return count==(ssize_t)span->count ? count : -Q9_ERR_NOTRDY;
}
