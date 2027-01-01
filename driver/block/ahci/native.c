/* Native block binding. Only export a GPT-validated Q9 volume. */
#include "q9driver.h"
#include "ahci_host.h"

static struct ahci disk;
static struct q9_slice esp;
static unsigned char workspace[AHCI_BYTES+1023];

static int read_gpt_sector(void *state,uint64_t sector,void *buffer)
{ return ahci_read(state,sector,buffer); }

static int64_t esp_io(uint64_t op,uintptr_t a,uintptr_t b)
{
    if(!esp.count && q9_find_esp(read_gpt_sector,&disk,disk.media.sectors,&esp)) return -249;
    struct q9_slice volume=disk.slice;
    disk.slice=esp;
    int64_t result=ahci_driver(&disk,op,a,b);
    disk.slice=volume;
    return result;
}

int64_t q9a_driver_dispatch(void *data,uint64_t op,uintptr_t a,uintptr_t b)
{
    (void)data;
    if(op==Q9D_START) {
        if(b>=32) return -246;
        if(disk.ready && disk.slice.count) return disk.unit==b ? 0 : -246;
        esp.count=0;
        uintptr_t dma=((uintptr_t)workspace+1023)&~(uintptr_t)1023;
        if(bind_ahci_host(&disk,(unsigned)b,(void *)dma) || ahci_start(&disk)) return -246;
        if(ahci_select_q9(&disk)) {
            ahci_stop(&disk);
            return -249;
        }
        return 0;
    }
    if(op==Q9D_STOP) return ahci_stop(&disk)?-247:0;
    if(!disk.ready || !disk.slice.count) return -246;
    if(op==Q9D_PROBE) return 0;
    /* Never forward START or raw-disk operations after selecting the slice. */
    switch(op) {
    case Q9D_ESP_INFO: return esp_io(Q9D_BLOCK_INFO,a,b);
    case Q9D_ESP_READ: return esp_io(Q9D_BLOCK_READ,a,b);
    case Q9D_ESP_WRITE: return esp_io(Q9D_BLOCK_WRITE,a,b);
    case Q9D_ESP_SYNC: return esp_io(Q9D_BLOCK_SYNC,a,b);
    case Q9D_BLOCK_INFO:
    case Q9D_BLOCK_READ:
    case Q9D_BLOCK_WRITE:
    case Q9D_BLOCK_SYNC:
        return ahci_driver(&disk,op,a,b);
    default: return -208;
    }
}
