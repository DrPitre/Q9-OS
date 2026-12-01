/* Optional QEMU PCI USB-host console; board discovery is a separate platform hook. */
#include "../../driver/usb/xhci/xhci.h"
#include "../../driver/usb/host/console.h"
static struct q9_xhci usb_controller;
static struct q9_usb_bus usb_bus;
static struct q9_usb_console_binding usb_console_binding;
static uintptr_t usb_mmio;
static uint32_t usb_read32(void *ctx,unsigned int offset)
{ (void)ctx;return *(volatile uint32_t *)(usb_mmio+offset); }
static void usb_write32(void *ctx,unsigned int offset,uint32_t value)
{ (void)ctx;*(volatile uint32_t *)(usb_mmio+offset)=value; }
static uint32_t usb_millis(void *ctx)
{ (void)ctx;return (uint32_t)(counter()/(counter_frequency/1000)); }
static void usb_delay(void *ctx,unsigned int ms)
{
 uint32_t start=usb_millis(ctx);while((uint32_t)(usb_millis(ctx)-start)<ms) __asm__ volatile("yield");
}
static void *usb_dma_allocate(void *ctx,size_t bytes,size_t alignment,uint64_t *bus)
{
 (void)ctx;if(alignment<64) alignment=64;
 size_t used=(bytes+63)&~(size_t)63,reserved=used+alignment-1;void *block=0;
 if(module_alloc(&reserved,&block)) return 0;
 uintptr_t base=(uintptr_t)block,aligned=(base+alignment-1)&~(uintptr_t)(alignment-1);
 size_t prefix=aligned-base,suffix=reserved-prefix-used;
 if(prefix) system_release(block,prefix);if(suffix) system_release((void *)(aligned+used),suffix);
 *bus=aligned;return (void *)aligned;
}
static void usb_dma_release(void *ctx,void *p,size_t size)
{ (void)ctx;system_release(p,(size+63)&~(size_t)63); }
static void usb_dma_sync(void *ctx,void *p,size_t size,int write)
{
 (void)ctx;if(!size) return;uint64_t ctr;
 __asm__ volatile("mrs %0,ctr_el0":"=r"(ctr));size_t line=(size_t)4<<((ctr>>16)&15);
 uintptr_t end=(uintptr_t)p+size;
 for(uintptr_t a=(uintptr_t)p&~(uintptr_t)(line-1);a<end;a+=line) {
  if(write) __asm__ volatile("dc cvac,%0"::"r"(a):"memory");
  else __asm__ volatile("dc ivac,%0"::"r"(a):"memory");
 }
 __asm__ volatile("dsb sy":::"memory");
}
static void usb_console_output(void *ctx,unsigned char byte)
{
 (void)ctx;volatile uint32_t *uart=(void *)(uintptr_t)0x09000000;
 while(uart[6]&(1U<<5)) { }uart[0]=byte;
}
static int start_usb_console(void)
{
 /* This discovery backend targets QEMU virt ECAM. Pi PCIe needs its own bring-up. */
 uintptr_t config=0;
 for(unsigned int slot=0;slot<32;slot++) {
  uintptr_t a=UINT64_C(0x4010000000)+((uintptr_t)slot<<15);
  if((*(volatile uint32_t *)(a+8)>>8)==0x0c0330) { config=a;break; }
 }
 if(!config) return -1;
 usb_mmio=0x10000000;
 *(volatile uint32_t *)(config+0x10)=(uint32_t)usb_mmio|4;
 *(volatile uint32_t *)(config+0x14)=0;*(volatile uint16_t *)(config+4)=6;
 struct q9_xhci_platform platform={0,usb_read32,usb_write32,usb_dma_allocate,usb_dma_release,usb_dma_sync,usb_millis,usb_delay};
 struct q9_usb_controller hc;
 if(q9_xhci_init(&usb_controller,&platform,&hc) || q9_usb_init(&usb_bus,&hc)) return -1;
 usb_console_binding=(struct q9_usb_console_binding){&usb_bus,0,usb_console_output};
 q9_usb_console_bind((struct q9_usb_console *)driver_state,&usb_console_binding,usb_mmio);
 q9_usb_poll(&usb_bus);return 0;
}
