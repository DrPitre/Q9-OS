/* Keep the installed SSH entry point while loading the server from disk. */
#include "q9rt.h"

int32_t q9_main_native(const char *args, uint32_t size)
{
    int child = q9_fork_load("q9sshd", args, size, 4);
    if (child < 0) return -child;
    uint32_t status;
    return q9_wait(&status) == child ? (int32_t)(status & 255) : Q9_ERR_NOTRDY;
}
