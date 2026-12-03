/* Board policy and driver-instance routing; no USB or display implementation. */
#include "platform.h"
#define REG32(a) (*(volatile uint32_t *)(uintptr_t)(a))
static struct q9a_driver_instance drivers[Q9_PI_DRIVER_COUNT];
static void (*early_put)(unsigned char);
void q9_pi_early_console(void (*put)(unsigned char)) { early_put=put; }
struct q9a_driver_instance *q9_pi_driver_slot(unsigned slot)
{ return slot<Q9_PI_DRIVER_COUNT?&drivers[slot]:0; }
static int64_t invoke(unsigned slot,uint64_t op,uintptr_t a,uintptr_t b)
{ return q9a_driver_call(&drivers[slot],op,a,b); }
int q9_pi_sd_probe(void) { return (int)invoke(Q9_PI_SD,Q9D_PROBE,0,0); }
static void diagnostic(unsigned char c)
{
    if(drivers[Q9_PI_DISPLAY].entry) (void)invoke(Q9_PI_DISPLAY,Q9D_WRITE,c,0);
    else if(early_put) early_put(c);
    if(!(REG32(0xfe201018)&(1U<<5))) REG32(0xfe201000)=c;
}
int q9_pi_driver_start(unsigned slot)
{
    const struct q9a_driver_services services={Q9A_DRIVER_ABI,q9_pi_mailbox,diagnostic};
    return (int)invoke(slot,Q9D_START,(uintptr_t)&services,0);
}
void q9_pi_put(unsigned char c)
{
    diagnostic(c);(void)invoke(Q9_PI_USB_DEVICE,Q9D_WRITE,c,0);
}
int q9_pi_keyboard_getchar(void) { return (int)invoke(Q9_PI_USB_HOST,Q9D_READ,0,0); }
int q9_pi_keyboard_stop(void) { return (int)invoke(Q9_PI_USB_HOST,Q9D_STOP,0,0); }
void q9_pi_driver_state(void *state)
{
    *(struct q9a_console_devices *)state=(struct q9a_console_devices){
        Q9A_CONSOLE_DEVICES_MAGIC,drivers[Q9_PI_DISPLAY],drivers[Q9_PI_USB_HOST],drivers[Q9_PI_USB_DEVICE]};
}
uint32_t q9_pi_millis(void)
{
    uint64_t counter,frequency;
    __asm__ volatile("mrs %0,cntpct_el0":"=r"(counter));
    __asm__ volatile("mrs %0,cntfrq_el0":"=r"(frequency));
    return (uint32_t)(counter/(frequency/1000));
}
int q9_pi_usb_ready(void) { return drivers[Q9_PI_USB_DEVICE].entry!=0; }
void q9_pi_usb_update_poll(void) { (void)invoke(Q9_PI_USB_DEVICE,Q9D_POLL,0,0); }
void q9_pi_usb_quiet(int enabled) { (void)invoke(Q9_PI_USB_DEVICE,Q9D_QUIET,(uintptr_t)enabled,0); }
int q9_pi_cdc_connected(void) { return invoke(Q9_PI_USB_DEVICE,Q9D_CONNECTED,0,0)>0; }
unsigned q9_pi_cdc_available(void) { return (unsigned)invoke(Q9_PI_USB_DEVICE,Q9D_RX_COUNT,0,0); }
unsigned q9_pi_cdc_read(void *p,unsigned n) { return (unsigned)invoke(Q9_PI_USB_DEVICE,Q9D_RX_READ,(uintptr_t)p,n); }
unsigned q9_pi_cdc_write_available(void) { return (unsigned)invoke(Q9_PI_USB_DEVICE,Q9D_TX_SPACE,0,0); }
void q9_pi_cdc_write_char(unsigned char c) { (void)invoke(Q9_PI_USB_DEVICE,Q9D_TX_WRITE,(uintptr_t)&c,1); }
void q9_pi_cdc_write_flush(void) { (void)invoke(Q9_PI_USB_DEVICE,Q9D_TX_FLUSH,0,0); }
void q9_pi_cdc_read_flush(void) { (void)invoke(Q9_PI_USB_DEVICE,Q9D_RX_CLEAR,0,0); }
void q9_pi_cdc_stop(void) { (void)invoke(Q9_PI_USB_DEVICE,Q9D_STOP,0,0); }
void q9_pi_power(uint64_t operation)
{
    if(operation==0x84000009) {
        REG32(0xfe100024)=0x5a000020;REG32(0xfe10001c)=0x5a000020;
    }
    for(;;) { q9_pi_usb_update_poll();__asm__ volatile("wfe"); }
}

void q9_pi_usb_reconnect(void) { (void)invoke(Q9_PI_USB_DEVICE,Q9D_RECONNECT,0,0); }
static void status_text(const char *s) { while(*s) diagnostic((unsigned char)*s++); }
static void status_hex(uint32_t n) {
    for(unsigned i=0;i<8;i++) diagnostic("0123456789abcdef"[(n>>(28-4*i))&15]);
}
int q9_pi_usb_status(void)
{
    struct q9a_usb_status s;
    if(invoke(Q9_PI_USB_DEVICE,Q9D_STATUS,(uintptr_t)&s,sizeof(s))) return -1;
    status_text("USB init/mounted/open: ");status_hex(s.initialized);diagnostic(' ');status_hex(s.mounted);diagnostic(' ');status_hex(s.connected);
    status_text("\r\nUSB resets/enumerations/descriptors: ");status_hex(s.resets);diagnostic(' ');status_hex(s.enumerations);diagnostic(' ');status_hex(s.descriptors);
    status_text("\r\nOTG/INT/MASK/CONFIG: ");status_hex(s.gotgctl);diagnostic(' ');status_hex(s.gintsts);diagnostic(' ');status_hex(s.gintmsk);diagnostic(' ');status_hex(s.gusbcfg);
    status_text("\r\nAHB/DCTL/DSTS/CLOCK: ");status_hex(s.gahbcfg);diagnostic(' ');status_hex(s.dctl);diagnostic(' ');status_hex(s.dsts);diagnostic(' ');status_hex(s.pcgcctl);
    status_text("\r\nCORE/HW2/HW4: ");status_hex(s.gsnpsid);diagnostic(' ');status_hex(s.ghwcfg2);diagnostic(' ');status_hex(s.ghwcfg4);
    status_text("\r\nRX/events/setup: ");status_hex(s.rx_events);diagnostic(' ');status_hex(s.last_rx);diagnostic(' ');status_hex(s.setup_events);
    status_text("\r\nEP0 ctl/size/irq/DCFG: ");status_hex(s.outctl);diagnostic(' ');status_hex(s.outsize);diagnostic(' ');status_hex(s.outint);diagnostic(' ');status_hex(s.dcfg);
    status_text("\r\nSETUP words: ");status_hex(s.setup0);diagnostic(' ');status_hex(s.setup1);
    status_text("\r\nINCTL/TXFIFO/RXFIFO/HW3: ");status_hex(s.inctl);diagnostic(' ');status_hex(s.txfifo);diagnostic(' ');status_hex(s.rxfifo);diagnostic(' ');status_hex(s.ghwcfg3);
    status_text("\r\n");return 0;
}
