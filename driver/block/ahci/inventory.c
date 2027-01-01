/* Read-only PC AHCI inventory. IDENTIFY DEVICE is the only ATA command. */
#include "ahci_host.h"
#include "q9raw.h"
#include "q9errno.h"
#include "q9sata.h"
#include "q9k_string.h"

static struct q9_sata_report report;
static struct ahci disks[Q9_SATA_PORTS];
static _Alignas(1024) uint8_t workspace[Q9_SATA_PORTS][AHCI_BYTES];
static unsigned probed;

static void scan(void)
{
    report.version=1;
    unsigned sata;
    void *base=controller(&sata);
    if (!base) return;
    unsigned previous=pci_port_read(0xcf8);
    report.pci_id=pci_config(sata);
    report.pci_class=pci_config(sata+8)>>8;
    report.pci_command=pci_config(sata+4)&65535;
    report.bar=pci_config(sata+0x24);
    pci_select(previous);
    report.implemented=mmio_read(base,12);
    for (unsigned i=0;i<Q9_SATA_PORTS;i++) {
        if (!(report.implemented&(1U<<i))) continue;
        struct q9_sata_port *p=report.port+i;
        p->status=mmio_read(base,256+i*128+40);
        p->signature=mmio_read(base,256+i*128+36);
        struct ahci *disk=disks+i;
        if (bind_ahci_host(disk,i,workspace[i])) {
            p->identify=AHCI_FAILED;
            continue;
        }
        p->identify=ahci_start(disk);
        if (p->identify==AHCI_OK) {
            p->sectors=disk->media.sectors;
            p->sector_size=disk->media.sector_size;
            memcpy(p->model,disk->media.model,sizeof(p->model));
            ahci_serial(disk,p->serial);
            for (unsigned j=20;j && p->serial[j-1]==' ';j--) p->serial[j-1]=0;
            if (ahci_stop(disk)) p->identify=AHCI_FAILED;
        }
    }
}

int64_t q9a_driver_dispatch(void *data,uint64_t op,uintptr_t a,uintptr_t b)
{
    (void)data;
    if(op==Q9D_START || op==Q9_RAW_CLOSE) return 0;
    if(op==Q9_RAW_OPEN) return !a && b==1 ? 0 : -Q9_ERR_PERMIT;
    if(op!=Q9D_READ || a || !b) return -Q9_ERR_UNKSVC;
    const struct q9_raw_span *span=(const void *)b;
    if(span->count!=sizeof(report) || !span->bytes) return -Q9_ERR_PARAM;
    if(!probed) { scan();probed=1; }
    memcpy(span->bytes,&report,sizeof(report));
    return sizeof(report);
}
