/* Bounded file access to the Q9 partition from an IA32 EFI utility. */
#include "efi.h"
#include "ahci_host.h"
#include "q9driver.h"
#include "ff.h"
#include "diskio.h"
#include "sata-target.h"

static _Alignas(1024) uint8_t workspace[AHCI_BYTES];
static struct ahci disk;
static FATFS volume;
static efi_status (*delay_callback)(size_t);

static void wait_us(void *unused,unsigned delay)
{
    (void)unused;
    (void)delay_callback(delay);
}

int q9_boot_disk_open_at(struct efi_boot *boot,unsigned port,uint64_t sectors,const char *serial)
{
    delay_callback=boot->stall;
    if (bind_ahci_host(&disk,port,workspace)) return -2;
    disk.host.delay_us=wait_us;
    if (ahci_start(&disk)) return -3;
    char identified[20];
    ahci_serial(&disk,identified);
    int error=-4;
    for (unsigned i=0;i<20;i++)
        if (identified[i]!=serial[i]) goto fail;
    error=-5;
    if (disk.media.sectors!=sectors || ahci_select_q9(&disk)) goto fail;
    if (f_mount(&volume,"",1)==FR_OK && volume.fs_type==FS_FAT32) return 0;
    (void)f_mount(0,"",0);
    error=-6;
fail:
    ahci_stop(&disk);
    return error;
}

int q9_boot_disk_open(struct efi_boot *boot)
{
    static const char serial[20]=Q9_TARGET_SERIAL;
    return q9_boot_disk_open_at(boot,Q9_TARGET_PORT,Q9_TARGET_SECTORS,serial);
}

int q9_boot_disk_close(void)
{
    f_mount(0,"",0);
    return ahci_stop(&disk);
}

int q9_boot_disk_esp(uint8_t *record)
{
    uint8_t sector[512];
    if (ahci_read(&disk,2,sector)) return -1;
    for (unsigned i=0;i<128;i++) record[i]=sector[i];
    return 0;
}

DSTATUS disk_status(BYTE unit)
{
    return unit || !disk.ready || !disk.slice.count ? STA_NOINIT : 0;
}
DSTATUS disk_initialize(BYTE unit) { return disk_status(unit); }

static int block(uint64_t operation,LBA_t sector,void *buffer)
{
    struct q9a_block_read request={.sector=sector,.buffer=buffer};
    return ahci_driver(&disk,operation,(uintptr_t)&request,sizeof(request))!=0;
}

DRESULT disk_read(BYTE unit,BYTE *bytes,LBA_t sector,UINT count)
{
    if (disk_status(unit)) return RES_NOTRDY;
    for (unsigned i=0;i<count;i++)
        if (block(Q9D_BLOCK_READ,sector+i,bytes+(size_t)i*512)) return RES_ERROR;
    return RES_OK;
}

DRESULT disk_write(BYTE unit,const BYTE *bytes,LBA_t sector,UINT count)
{
    if (disk_status(unit)) return RES_NOTRDY;
    for (unsigned i=0;i<count;i++)
        if (block(Q9D_BLOCK_WRITE,sector+i,(void *)(bytes+(size_t)i*512))) return RES_ERROR;
    return RES_OK;
}

DRESULT disk_ioctl(BYTE unit,BYTE op,void *buffer)
{
    if (disk_status(unit)) return RES_NOTRDY;
    if (op==CTRL_SYNC) return ahci_driver(&disk,Q9D_BLOCK_SYNC,0,0)?RES_ERROR:RES_OK;
    if (op==GET_SECTOR_COUNT) { *(LBA_t *)buffer=(LBA_t)disk.slice.count; return RES_OK; }
    if (op==GET_SECTOR_SIZE) { *(WORD *)buffer=512; return RES_OK; }
    if (op==GET_BLOCK_SIZE) { *(DWORD *)buffer=1; return RES_OK; }
    return RES_PARERR;
}
