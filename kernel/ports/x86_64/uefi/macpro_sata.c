/* IA32 EFI application. Installation targets are bound to observed ATA serials. */
#include "efi.h"
#include "ahci_host.h"

struct run {
    uint32_t lba, sectors, offset;
};
struct target {
    unsigned port;
    uint32_t sectors;
    char serial[21];
    unsigned first, count;
    unsigned esp_lba;
};
#include "sata-plan.h"

#define ZERO_RUN UINT32_MAX
static _Alignas(1024) uint8_t dma[AHCI_BYTES];
static uint8_t buffer[4096], check[4096];
static uint8_t executable[(LOADER_BYTES + 511) & ~511U];
static struct ahci disk;
static struct efi_text_output *console;
static efi_status (*stall)(size_t);

static void efi_delay(void *unused, unsigned us)
{
    (void)unused;
    (void)stall(us);
}

static void say(const uint16_t *line)
{
    if (console) console->write(console,line);
}

static void location(uint32_t value)
{
    uint16_t line[11];
    for (unsigned i=0;i<8;++i) line[i]=u"0123456789abcdef"[(value>>(28-i*4))&15];
    line[8]=13; line[9]=10; line[10]=0;
    say(line);
}
extern uint8_t sata_payload[], sata_recovery[];

static efi_status boot_binary(void *handle, struct efi_system *system, const void *data, size_t size)
{
    void *child;
    struct efi_boot *boot=system->boot;
    efi_status result=boot->load_image(0,handle,NULL,data,size,&child);
    return result ? result : boot->start_image(child,NULL,NULL);
}

static int equal(const uint8_t *a,const uint8_t *b,unsigned n)
{
    for (unsigned i=0;i<n;++i)
        if (a[i]!=b[i]) return 0;
    return 1;
}

static int open_target(const struct target *target)
{
    if (bind_ahci_host(&disk,target->port,dma)) return -1;
    disk.host.delay_us=efi_delay;
    if (ahci_start(&disk)) return -1;
    char serial[21];
    const uint8_t *id=dma+AHCI_BYTES/2;
    for (unsigned i=0;i<20;++i) serial[i]=(char)id[20+(i^1)];
    unsigned end=20;
    while (end && serial[end-1]==' ') --end;
    for (;end<sizeof(serial);++end) serial[end]=0;
    if (disk.media.sector_size==512 && disk.extended && disk.media.sectors==target->sectors &&
        equal((const uint8_t *)serial,(const uint8_t *)target->serial,sizeof(serial))) return 0;
    ahci_stop(&disk);
    return -1;
}

#ifndef Q9_SATA_VERIFY_ONLY
static int apply(const struct run *run,int write)
{
    for (unsigned done=0;done<run->sectors;) {
        unsigned n=run->sectors-done < 8 ? run->sectors-done : 8;
        for (unsigned i=0;i<n*512;++i)
            buffer[i]=run->offset==ZERO_RUN ? 0 : sata_payload[run->offset+done*512+i];
        if (write && ahci_install_io(&disk,run->lba+done,n,buffer,1)) {
            unsigned port=256+disk.unit*128;
            say(u"Q9 SATA write LBA / IS / TFD / CI / bytes / sectors\r\n");
            location(run->lba+done);
            location(mmio_read(disk.host.context,port+16));
            location(mmio_read(disk.host.context,port+32));
            location(mmio_read(disk.host.context,port+56));
            location((uint32_t)dma[4] | (uint32_t)dma[5]<<8);
            location(n);
            return -1;
        }
        if (!write && (ahci_install_io(&disk,run->lba+done,n,check,0) ||
            !equal(buffer,check,n*512))) return -1;
        done+=n;
    }
    return 0;
}

#ifdef Q9_SATA_REFRESH
static int layout_matches(void)
{
    static const uint8_t type[16]={0x28,0x73,0x2a,0xc1,0x1f,0xf8,0xd2,0x11,
                                   0xba,0x4b,0x00,0xa0,0xc9,0x3e,0xc9,0x3b};
    uint8_t table[512];
    if (ahci_select_q9(&disk) || ahci_read(&disk,2,table)) return 0;
    return equal(table,type,sizeof(type)) && gpt64(table+32)==ESP_FIRST &&
           gpt64(table+40)==ESP_LAST && disk.slice.start>ESP_LAST;
}
#endif

static int install(const struct target *target)
{
    const struct run *layout=runs+target->first;
#ifdef Q9_SATA_REFRESH
    if (!layout_matches()) return -1;
    for (unsigned i=0;i<target->count;++i)
        if (layout[i].lba<ESP_FIRST || layout[i].lba>ESP_LAST ||
            layout[i].sectors>ESP_LAST-layout[i].lba+1) return -1;
#else
    /* A valid matching GPT was already committed. Avoid reformatting it. */
    if (!ahci_select_q9(&disk) && !apply(layout+target->count-2,0)) return 0;
#endif
    for (unsigned i=0;i<target->count;++i)
        if (apply(layout+i,1)) {
            say(u"Q9 SATA write failed at extent ");
            location(layout[i].lba);
            return -1;
        }
    if (ahci_install_io(&disk,0,0,NULL,1)) {
        unsigned port=256+disk.unit*128;
        say(u"Q9 SATA flush failed: IS / TFD / CI\r\n");
        location(mmio_read(disk.host.context,port+16));
        location(mmio_read(disk.host.context,port+32));
        location(mmio_read(disk.host.context,port+56));
        return -1;
    }
    for (unsigned i=0;i<target->count;++i)
        if (apply(layout+i,0)) {
            say(u"Q9 SATA verify failed at extent ");
            location(layout[i].lba);
            return -1;
        }
    int result=ahci_select_q9(&disk);
    if (result) say(u"Q9 SATA GPT validation failed\r\n");
    return result;
}

#endif

efi_status efi_main(void *handle,struct efi_system *system)
{
    if (!system || !system->boot) return EFI_INVALID_PARAMETER;
    console=system->output;
    stall=system->boot->stall;
#ifndef Q9_SATA_VERIFY_ONLY
    /* Check every target before issuing a single write. */
    for (unsigned i=0;i<sizeof(targets)/sizeof(*targets);++i) {
        if (open_target(targets+i)) goto recovery;
#ifdef Q9_SATA_REFRESH
        if (!layout_matches()) {
            (void)ahci_stop(&disk);
            goto recovery;
        }
#endif
        if (ahci_stop(&disk)) goto recovery;
    }
    for (unsigned i=0;i<sizeof(targets)/sizeof(*targets);++i) {
        if (open_target(targets+i)) goto recovery;
        say(u"Q9 SATA installing on port ");
        location(targets[i].port);
        int result=install(targets+i);
        if (ahci_stop(&disk)) {
            say(u"Q9 SATA stop failed\r\n");
            goto recovery;
        }
        if (result) goto recovery;
    }
#endif
    if (!open_target(targets+BOOT_TARGET)) {
        uint32_t base=targets[BOOT_TARGET].esp_lba;
        int result=ahci_select_q9(&disk);
        for (unsigned i=0;i<sizeof(executable)/512 && !result;++i)
            result=ahci_install_io(&disk,base+i,1,executable+i*512,0);
        if (!ahci_stop(&disk) && !result &&
            equal(executable,sata_payload+LOADER_OFFSET,LOADER_BYTES)) {
            efi_status boot=boot_binary(handle,system,executable,LOADER_BYTES);
            if (!boot) return boot;
        }
    }
recovery:
    if (system->output) system->output->write(system->output,u"Q9 SATA installation or boot verification failed\r\n");
    return boot_binary(handle,system,sata_recovery,RECOVERY_BYTES);
}
