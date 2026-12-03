/* SCF console multiplexer over independent display, keyboard and CDC drivers. */
#include "io.h"
#include "drivers/native.h"
static int read_byte(void *state)
{
    struct q9a_console_devices *d=state;
    int64_t c=q9a_driver_call(&d->keyboard,Q9D_READ,0,0);
    return (int)(c>=0?c:q9a_driver_call(&d->serial,Q9D_READ,0,0));
}
static void write_byte(void *state,unsigned char c)
{
    struct q9a_console_devices *d=state;
    (void)q9a_driver_call(&d->display,Q9D_WRITE,c,0);
    (void)q9a_driver_call(&d->serial,Q9D_WRITE,c,0);
}
int q9a_usb_start(void *ctx,size_t size,const struct q9a_device_config *config,struct q9a_char_ops *ops)
{
    struct q9a_console_devices *d=ctx;
    if(size<sizeof(*d) || d->magic!=Q9A_CONSOLE_DEVICES_MAGIC ||
       !d->display.entry || !d->keyboard.entry || !d->serial.entry || config->port!=0xfe980000) return -225;
    *ops=(struct q9a_char_ops){Q9A_IO_ABI,ctx,read_byte,write_byte};return 0;
}
