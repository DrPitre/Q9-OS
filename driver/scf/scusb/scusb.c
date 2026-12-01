/* SCF character driver for a kernel-owned USB host keyboard console binding. */
#include "io.h"
#include "../../usb/host/console.h"
static int read_byte(void *ctx)
{ struct q9_usb_console *c=ctx;return c->read(c->context); }
static void write_byte(void *ctx,unsigned char byte)
{ struct q9_usb_console *c=ctx;c->write(c->context,byte); }
int q9a_scusb_start(void *ctx,size_t size,const struct q9a_device_config *config,struct q9a_char_ops *ops)
{
 struct q9_usb_console *c=ctx;
 if(!ctx || size<sizeof(*c) || c->magic!=Q9_USB_CONSOLE_MAGIC || !c->context ||
    !c->read || !c->write || !config || config->port!=c->port || config->mode!=3 || !ops) return -225;
 *ops=(struct q9a_char_ops){Q9A_IO_ABI,ctx,read_byte,write_byte};return 0;
}
