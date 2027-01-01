/* Read-only SCSI transparent command set over USB Bulk-Only Transport. */
#include "../host/usb.h"
#include "../../../include/q9driver.h"

static void put_le32(uint8_t *p,uint32_t value)
{
    for(unsigned i=0;i<4;i++) p[i]=(uint8_t)(value>>(8*i));
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;
}

static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0]<<24|(uint32_t)p[1]<<16|(uint32_t)p[2]<<8|p[3];
}

static int bulk_transfer(const struct q9_usb_controller *hc, unsigned handle, uint8_t endpoint,
                         void *buffer, unsigned length, unsigned *actual)
{
    if (hc->submit(hc->ctx, handle, endpoint, buffer, length)) return -1;
    uint32_t start = hc->millis(hc->ctx);
    do {
        int result = hc->complete(hc->ctx, handle, endpoint, actual);
        if (result) return result == 1 ? 0 : -1;
        hc->delay(hc->ctx, 1);
    } while (hc->millis(hc->ctx) - start < 1000);
    /* The caller marks this interface failed. It must not complete this
       request into the borrowed buffer or retry it before device removal. */
    return -1;
}

static int command(struct q9_usb_bus *bus,struct q9_usb_device *d,
                   const uint8_t *cdb,unsigned cdb_size,void *data,unsigned size)
{
    struct q9_usb_msc *msc=&d->storage;
    const struct q9_usb_controller *hc=&bus->hc;
    uint8_t cbw[31]={0},csw[13];
    unsigned actual=0,received=0;
    uint32_t tag=++msc->tag;

    put_le32(cbw,0x43425355);
    put_le32(cbw+4,tag);
    put_le32(cbw+8,size);
    cbw[12]=size?0x80:0;
    cbw[14]=(uint8_t)cdb_size;
    for(unsigned i=0;i<cdb_size;i++) cbw[15+i]=cdb[i];

    if(bulk_transfer(hc,d->handle,msc->output,cbw,sizeof(cbw),&actual) || actual!=sizeof(cbw) ||
       (size && bulk_transfer(hc,d->handle,msc->input,data,size,&received)) ||
       bulk_transfer(hc,d->handle,msc->input,csw,sizeof(csw),&actual) || actual!=sizeof(csw) ||
       le32(csw)!=0x53425355 || le32(csw+4)!=tag || received>size ||
       le32(csw+8)>size || csw[12]>1) {
        /* Keep the interface offline until it is re-enumerated. A new CBW
         * cannot safely start after a transport error halfway through a TD. */
        msc->failed=1;
        return -1;
    }
    if(csw[12]) return 1;
    return received==size && !le32(csw+8)?0:-1;
}

static int geometry(struct q9_usb_bus *bus,struct q9_usb_device *d)
{
    static const uint8_t capacity[10]={0x25};
    static const uint8_t request_sense[6]={3,0,0,0,18};
    uint8_t data[18];
    if(d->storage.sectors) return 0;
    int status=command(bus,d,capacity,sizeof(capacity),data,8);
    if(status==1 && !command(bus,d,request_sense,sizeof(request_sense),data,sizeof(data)))
        status=command(bus,d,capacity,sizeof(capacity),data,8);
    if(status || be32(data+4)!=512 || be32(data)==UINT32_MAX) return -1;
    d->storage.sectors=(uint64_t)be32(data)+1;
    return 0;
}

int64_t q9_usb_storage(struct q9_usb_bus *bus,uint64_t op,uintptr_t a,uintptr_t b)
{
    /* Check the root change latch even inside the normal polling interval.
     * This also catches disconnect/reconnect between two sector requests. */
    for(unsigned i=0;i<Q9_USB_DEVICES;i++) {
        struct q9_usb_device *d=&bus->devices[i];
        if(d->active!=1 || !d->storage.generation) continue;
        unsigned root=i;
        while(bus->devices[root].parent) root=bus->devices[root].parent-1;
        unsigned speed=0,port=bus->devices[root].port;
        if(bus->hc.port_status(bus->hc.ctx,port,&speed)<=0 ||
           (bus->hc.port_changed && bus->hc.port_changed(bus->hc.ctx,port)))
            bus->next_scan=bus->hc.millis(bus->hc.ctx);
    }
    q9_usb_poll(bus);
    struct q9_usb_device *d=NULL;
    for(unsigned i=0;i<Q9_USB_DEVICES;i++) {
        struct q9_usb_device *device=&bus->devices[i];
        if(device->active==1 && device->storage.generation && !device->storage.failed &&
           (!d || device->storage.generation<d->storage.generation)) d=device;
    }
    if(op==Q9D_BLOCK_MEDIA) return d?d->storage.generation:0;
    if(!d) return -246;
    if(op==Q9D_BLOCK_WRITE) return -214;
    if(op==Q9D_BLOCK_SYNC || op==Q9D_PROBE) return 0;
    if(op==Q9D_BLOCK_INFO && a && b==sizeof(struct q9a_block_info)) {
        if(geometry(bus,d)) return -246;
        *(struct q9a_block_info *)a=(struct q9a_block_info){d->storage.sectors,512,1};
        return 0;
    }
    if(op==Q9D_BLOCK_READ && a && b==sizeof(struct q9a_removable_read)) {
        const struct q9a_removable_read *request=(const void *)a;
        if(request->generation!=d->storage.generation) return -246;
        const struct q9a_block_read *read=&request->read;
        if(!read->buffer || geometry(bus,d) || read->sector>=d->storage.sectors) return -246;
        uint32_t lba=(uint32_t)read->sector;
        uint8_t cdb[10]={0x28,0,(uint8_t)(lba>>24),(uint8_t)(lba>>16),
                         (uint8_t)(lba>>8),(uint8_t)lba,0,0,1,0};
        return command(bus,d,cdb,sizeof(cdb),read->buffer,512)?-244:0;
    }
    return -1;
}
