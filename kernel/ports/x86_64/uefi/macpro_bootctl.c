/* Inspect and configure Apple EFI startup from an identified internal disk. */
#include "efi.h"
#include "ff.h"
#include "q9boot_slots.h"
#include "sata-target.h"

static const struct efi_guid apple={0x7c436110,0xab2a,0x4bbb,{0xa8,0x80,0xfe,0x41,0x99,0x5c,0x9f,0x82}};
static const struct efi_guid global={0x8be4df61,0x93ca,0x11d2,{0xaa,0x0d,0x00,0xe0,0x98,0x03,0x2b,0x8c}};
static const struct efi_guid path_protocol={0x09576e91,0x6d3f,0x11d2,{0x8e,0x39,0x00,0xa0,0xc9,0x69,0x72,0x3b}};
static const struct efi_guid block_protocol={0x964e5b21,0x6459,0x11d2,{0x8e,0x39,0x00,0xa0,0xc9,0x69,0x72,0x3b}};
static const struct efi_guid fs_protocol={0x964e5b22,0x6459,0x11d2,{0x8e,0x39,0x00,0xa0,0xc9,0x69,0x72,0x3b}};
static const struct efi_guid pci_protocol={0x4cf5b200,0x68b8,0x4ca5,{0x9e,0xec,0xb2,0x3e,0x3f,0x50,0x02,0x9a}};
static const uint16_t filename[]=u"\\EFI\\BOOT\\BOOTIA32.EFI";

struct runtime {
    struct efi_header header;
    void *before_get_variable[6];
    efi_status (*get)(const uint16_t *,const struct efi_guid *,uint32_t *,size_t *,void *);
    void *next_variable;
    efi_status (*set)(const uint16_t *,const struct efi_guid *,uint32_t,size_t,const void *);
    void *next_count;
    void (*reset)(unsigned,efi_status,size_t,const void *);
};

int q9_boot_disk_open(struct efi_boot *);
int q9_boot_disk_open_at(struct efi_boot *,unsigned,uint64_t,const char *);
int q9_boot_disk_close(void);
int q9_boot_disk_esp(uint8_t *);
extern const uint8_t sata_recovery[];
static char report[8192];
static unsigned used;
static uint8_t target_path[512];
static size_t target_size;
static uint8_t esp[128];
static uint8_t value[1536];

static void append(const char *s)
{
    while (*s && used<sizeof(report)) report[used++]=*s++;
}

static void hex(unsigned n)
{
    for (unsigned i=0;i<8;i++)
        if (used<sizeof(report)) report[used++]="0123456789abcdef"[(n>>(28-i*4))&15];
}

static void bytes(const uint8_t *p,size_t n)
{
    static const char digit[]="0123456789abcdef";
    for (size_t i=0;i<n && used+2<=sizeof(report);i++) {
        report[used++]=digit[p[i]>>4];
        report[used++]=digit[p[i]&15];
    }
    append("\r");
}

static void variable(struct runtime *runtime,const char *label,const uint16_t *name,
                     const struct efi_guid *guid)
{
    size_t size=sizeof(value);
    uint32_t attr=0;
    efi_status result=runtime->get(name,guid,&attr,&size,value);
    append(label);append(" ");hex(result);append(" ");hex(attr);append(" ");
    if (!result) bytes(value,size);
    else append("\r");
}

static unsigned le16(const uint8_t *p)
{
    return p[0] | (unsigned)p[1]<<8;
}

static int same(const uint8_t *a,const uint8_t *b,unsigned n)
{
    for (unsigned i=0;i<n;i++) if (a[i]!=b[i]) return 0;
    return 1;
}

static void enumerate(struct efi_boot *boot,const char *label,const struct efi_guid *proto)
{
    void **handles;
    size_t n=0;
    efi_status result=boot->locate_handles(2,proto,NULL,&n,&handles);
    append(label);append(" ");hex(result);append(" ");hex(n);append("\r");
    if (result) return;
    for (size_t i=0;i<n;i++) {
        void *buffer;
        if (boot->handle_protocol(handles[i],&path_protocol,&buffer)) continue;
        const uint8_t *path=buffer;
        unsigned length=0;
        int match=0;
        while (length+4<=400) {
            const uint8_t *node=path+length;
            unsigned next=le16(node+2);
            if (next<4 || next>400-length) break;
            if (node[0]==4 && node[1]==1 && next==42 && node[41]==2 &&
                same(node+24,esp+16,16)) match=1;
            if (node[0]==0x7f && node[1]==0xff) {
                bytes(path,length+4);
                if (match && !target_size) {
                    for (unsigned j=0;j<length;j++) target_path[j]=path[j];
                    uint8_t *file=target_path+length;
                    unsigned size=4+sizeof(filename);
                    file[0]=4; file[1]=4; file[2]=(uint8_t)size; file[3]=(uint8_t)(size>>8);
                    for (unsigned j=0;j<sizeof(filename);j++) file[4+j]=((const uint8_t *)filename)[j];
                    file[size]=0x7f; file[size+1]=0xff; file[size+2]=4; file[size+3]=0;
                    target_size=length+size+4;
                }
                break;
            }
            length+=next;
        }
    }
    boot->free_pool(handles);
}

static void connect_sata(struct efi_boot *boot)
{
    void **handles;
    size_t count;
    efi_status (*connect)(void *,void **,void *,uint8_t)=
        (efi_status (*)(void *,void **,void *,uint8_t))boot->before_locate_handles[1];
    if (boot->locate_handles(2,&pci_protocol,NULL,&count,&handles)) return;
    for (size_t i=0;i<count;++i) {
        void *protocol;
        if (boot->handle_protocol(handles[i],&pci_protocol,&protocol)) continue;
        efi_status (*location)(void *,size_t *,size_t *,size_t *,size_t *)=
            (efi_status (*)(void *,size_t *,size_t *,size_t *,size_t *))((void **)protocol)[14];
        size_t segment,bus,device,function;
        if (!location(protocol,&segment,&bus,&device,&function) &&
            segment==0 && bus==0 && device==31 && function==2) {
            append("SATA ConnectController ");hex(connect(handles[i],NULL,NULL,1));append("\r");
            break;
        }
    }
    boot->free_pool(handles);
}

#define REPORT_DIRECTORY "LOGS"

static void write_report(const char *path)
{
    (void)f_mkdir(REPORT_DIRECTORY);
    FIL file;
    if (f_open(&file,path,FA_WRITE|FA_CREATE_ALWAYS)==FR_OK) {
        UINT written;
        (void)f_write(&file,report,used,&written);
        (void)f_close(&file);
    }
}

static void save_report(struct efi_boot *boot)
{
    if (q9_boot_disk_open(boot)) return;
    write_report(REPORT_DIRECTORY "/efi-startup.txt");
    q9_boot_disk_close();
}

#if Q9_STARTUP_MODE
#if Q9_REQUIRE_REQUEST
static const uint16_t boot_entry[] = u"BootE952";
#define BOOT_ENTRY_REPORT "Set BootE952 "
enum { boot_number=0xe952 };
#else
static const uint16_t boot_entry[] = u"BootE951";
#define BOOT_ENTRY_REPORT "Set BootE951 "
enum { boot_number=0xe951 };
#endif
static const uint16_t boot_next[] = u"BootNext";
static const uint16_t boot_order[] = u"BootOrder";
static const uint16_t apple_next[] = u"efi-boot-next-data";
static const uint16_t apple_device[] = u"efi-boot-device-data";
static const uint16_t description[] = u"Q9 internal SATA";
enum { variable_attrs=7 };

static int make_path(struct runtime *runtime)
{
    static const uint8_t type[16]={0x28,0x73,0x2a,0xc1,0x1f,0xf8,0xd2,0x11,
                                      0xba,0x4b,0,0xa0,0xc9,0x3e,0xc9,0x3b};
    if (target_size) return 0;
    if (!same(esp,type,sizeof(type))) return -1;
    size_t count=sizeof(value);
    if (runtime->get(apple_device,&apple,NULL,&count,value)) return -1;
    unsigned prefix=0;
    for (unsigned offset=0;offset+4<=count;) {
        unsigned length=le16(value+offset+2);
        if (length<4 || length>count-offset) return -1;
        if (value[offset]==3 && value[offset+1]==0x12 && length==10) {
            prefix=offset+length;
            for (unsigned i=0;i<prefix;i++) target_path[i]=value[i];
            target_path[offset+4]=Q9_TARGET_PORT;
            target_path[offset+5]=0;
            break;
        }
        offset+=length;
    }
    if (!prefix || prefix+42+sizeof(filename)+8>sizeof(target_path)) return -1;
    uint8_t *hd=target_path+prefix;
    for (unsigned i=0;i<42;i++) hd[i]=0;
    hd[0]=4; hd[1]=1; hd[2]=42; hd[4]=1;
    uint64_t first=q9a_read32(esp+32) | (uint64_t)q9a_read32(esp+36)<<32;
    uint64_t last=q9a_read32(esp+40) | (uint64_t)q9a_read32(esp+44)<<32;
    if (last<first || last>=Q9_TARGET_SECTORS) return -1;
    uint64_t sectors=last-first+1;
    for (unsigned i=0;i<8;i++) {
        hd[8+i]=(uint8_t)(first>>(8*i));
        hd[16+i]=(uint8_t)(sectors>>(8*i));
    }
    for (unsigned i=0;i<16;i++) hd[24+i]=esp[16+i];
    hd[40]=2; hd[41]=2;
    uint8_t *file=hd+42;
    unsigned size=4+sizeof(filename);
    file[0]=4; file[1]=4; file[2]=(uint8_t)size; file[3]=(uint8_t)(size>>8);
    for (unsigned j=0;j<sizeof(filename);j++) file[4+j]=((const uint8_t *)filename)[j];
    file[size]=0x7f; file[size+1]=0xff; file[size+2]=4; file[size+3]=0;
    target_size=prefix+42+size+4;
    return 0;
}

static int arm_startup(struct runtime *runtime)
{
    if (make_path(runtime)) {
        append("Unable to identify the SATA firmware path\r");
        return -1;
    }
    append("Prepared boot path ");bytes(target_path,target_size);
    size_t prior=sizeof(value);
    efi_status check=runtime->get(boot_entry,&global,NULL,&prior,value);
    if (check!=EFI_ERROR(14) &&
        (check || prior<6+sizeof(description) ||
         !same(value+6,(const uint8_t *)description,sizeof(description)))) return -1;
    uint8_t option[6+sizeof(description)+512];
    option[0]=1; option[1]=0; option[2]=0; option[3]=0;
    option[4]=(uint8_t)target_size; option[5]=(uint8_t)(target_size>>8);
    for (unsigned i=0;i<sizeof(description);i++) option[6+i]=((const uint8_t *)description)[i];
    for (unsigned i=0;i<target_size;i++) option[6+sizeof(description)+i]=target_path[i];
    efi_status result=runtime->set(boot_entry,&global,variable_attrs,
                                  6+sizeof(description)+target_size,option);
    append(BOOT_ENTRY_REPORT);hex(result);append("\r");
    if (result) return -1;
    uint16_t selected=boot_number;
    uint8_t previous[512];
    size_t previous_size=sizeof(previous);
    uint32_t previous_attr=0;
#if Q9_STARTUP_MODE == 1
    size_t existing_size=sizeof(uint16_t);
    uint16_t existing;
    efi_status next_status=runtime->get(boot_next,&global,NULL,&existing_size,&existing);
    if (next_status!=EFI_ERROR(14) &&
        (next_status || existing_size!=sizeof(existing) || existing!=selected)) return -1;
    const uint16_t *apple_path=apple_next;
#else
    const uint16_t *apple_path=apple_device;
#endif
    efi_status previous_status=runtime->get(apple_path,&apple,&previous_attr,&previous_size,previous);
    if (previous_status!=EFI_ERROR(14) && previous_status) return -1;
#if Q9_STARTUP_MODE == 1
    result=runtime->set(apple_path,&apple,variable_attrs,target_size,target_path);
    append("Set Apple one-time path ");hex(result);append("\r");
    if (result) return -1;
    result=runtime->set(boot_next,&global,variable_attrs,sizeof(selected),&selected);
    append("Set BootNext ");hex(result);append("\r");
#else
    uint16_t order[129];
    size_t size=sizeof(order)-sizeof(order[0]);
    result=runtime->get(boot_order,&global,NULL,&size,order+1);
    if (result || size%2) return -1;
    unsigned length=1;
    order[0]=selected;
    for (unsigned i=1;i<=size/2;i++) if (order[i]!=selected) order[length++]=order[i];
    result=runtime->set(apple_path,&apple,variable_attrs,target_size,target_path);
    append("Set Apple default path ");hex(result);append("\r");
    if (result) return -1;
    result=runtime->set(boot_order,&global,variable_attrs,length*sizeof(order[0]),order);
    append("Set BootOrder ");hex(result);append("\r");
#endif
    if (!result) return 0;
    efi_status rollback=previous_status ? runtime->set(apple_path,&apple,0,0,NULL) :
        runtime->set(apple_path,&apple,previous_attr,previous_size,previous);
    append("Restore Apple path ");hex(rollback);append("\r");
    return -1;
}
#endif

#if Q9_SEED_BYTES
extern const uint8_t sata_payload[];

static int seed_bootfile(struct efi_boot *boot)
{
    if (q9_boot_disk_open(boot)) return -1;
    FIL file;
    FRESULT opened=f_open(&file,Q9_BOOT_PRIMARY,FA_READ);
    int error=0;
    if (opened==FR_OK) {
        /* Existing systems publish replacements through the authenticated SSH installer. */
        error=f_size(&file)!=Q9_SEED_BYTES;
        for (unsigned done=0;!error && done<Q9_SEED_BYTES;) {
            UINT count=Q9_SEED_BYTES-done;
            if (count>sizeof(value)) count=sizeof(value);
            UINT got;
            error=f_read(&file,value,count,&got)!=FR_OK || got!=count ||
                  !same(sata_payload+done,value,count);
            done+=count;
        }
        if (f_close(&file)!=FR_OK) error=1;
    } else if (opened==FR_NO_FILE) {
        opened=f_open(&file,Q9_BOOT_STAGE,FA_WRITE|FA_CREATE_NEW);
        if (opened!=FR_OK) error=1;
        else {
            UINT written;
            error=f_write(&file,sata_payload,Q9_SEED_BYTES,&written)!=FR_OK ||
                  written!=Q9_SEED_BYTES;
            if (f_close(&file)!=FR_OK) error=1;
            if (!error) error=f_rename(Q9_BOOT_STAGE,Q9_BOOT_PRIMARY)!=FR_OK;
            if (error) (void)f_unlink(Q9_BOOT_STAGE);
        }
    } else error=1;
    if (!error) {
        static const char marker[]="Q9ROOT1\r";
        opened=f_open(&file,"SYS/Q9READY",FA_READ);
        if (opened==FR_NO_FILE) {
            UINT written;
            if (f_open(&file,"SYS/Q9READY",FA_WRITE|FA_CREATE_NEW)!=FR_OK) error=1;
            else {
                error=f_write(&file,marker,sizeof(marker)-1,&written)!=FR_OK ||
                      written!=sizeof(marker)-1;
                if (f_close(&file)!=FR_OK) error=1;
            }
        } else if (opened==FR_OK) {
            UINT got;
            error=f_read(&file,value,sizeof(marker),&got)!=FR_OK ||
                  got!=sizeof(marker)-1 || !same(value,(const uint8_t *)marker,got);
            if (f_close(&file)!=FR_OK) error=1;
        } else error=1;
    }
    return q9_boot_disk_close() || error;
}
#endif

#if Q9_REQUIRE_REQUEST
static int consume_request(void)
{
    static const char name[]="SYS/Q9NEXT";
    static const uint8_t request[]="Q9NEXT1\r";
    FIL file;
    if (f_open(&file,name,FA_READ)!=FR_OK) return -1;
    uint8_t data[sizeof(request)-1];
    UINT count=0;
    int ok=f_size(&file)==sizeof(data) && f_read(&file,data,sizeof(data),&count)==FR_OK &&
           count==sizeof(data) && same(data,request,sizeof(data));
    return f_close(&file)!=FR_OK || !ok || f_unlink(name)!=FR_OK;
}
#endif

static efi_status start_recovery(void *handle,struct efi_boot *boot)
{
#ifdef Q9_REPORT_PORT
    static const char serial[20]=Q9_REPORT_SERIAL;
    if (!q9_boot_disk_open_at(boot,Q9_REPORT_PORT,Q9_REPORT_SECTORS,serial)) {
        write_report(REPORT_DIRECTORY "/efi-once-fallback.txt");
        q9_boot_disk_close();
    }
#endif
    void *child;
    efi_status result=boot->load_image(0,handle,NULL,sata_recovery,Q9_RECOVERY_BYTES,&child);
    return result ? result : boot->start_image(child,NULL,NULL);
}

efi_status efi_main(void *handle,struct efi_system *system)
{
    struct efi_boot *boot=system->boot;
    struct runtime *runtime=system->runtime;
    int opened=q9_boot_disk_open(boot);
#if Q9_REQUIRE_REQUEST
    if (opened) {
        connect_sata(boot);
        boot->stall(250000);
        opened=q9_boot_disk_open(boot);
    }
    if (opened) {
        append("Target disk open failed ");hex((unsigned)opened);append("\r");
        return start_recovery(handle,boot);
    }
    int target_esp=q9_boot_disk_esp(esp);
    int request=target_esp ? -1 : consume_request();
    if (target_esp || request) {
        append("Target ESP status ");hex((unsigned)target_esp);append(" request status ");
        hex((unsigned)request);append("\r");
        q9_boot_disk_close();
        return start_recovery(handle,boot);
    }
    if (q9_boot_disk_close()) return start_recovery(handle,boot);
#else
    if (!opened) {
        (void)q9_boot_disk_esp(esp);
        q9_boot_disk_close();
    }
#endif
    append("EFI revision ");hex(system->header.revision);append("\r");
    append("GPT ESP ");bytes(esp,sizeof(esp));
    variable(runtime,"apple device",u"efi-boot-device",&apple);
    variable(runtime,"apple data",u"efi-boot-device-data",&apple);
    variable(runtime,"apple next",u"efi-boot-next",&apple);
    variable(runtime,"apple next data",u"efi-boot-next-data",&apple);
    variable(runtime,"BootOrder",u"BootOrder",&global);
    variable(runtime,"BootNext",u"BootNext",&global);
    variable(runtime,"BootCurrent",u"BootCurrent",&global);
    variable(runtime,"Boot0080",u"Boot0080",&global);
    variable(runtime,"Boot0082",u"Boot0082",&global);
    enumerate(boot,"SFS before",&fs_protocol);
    connect_sata(boot);
    enumerate(boot,"SFS after",&fs_protocol);
    enumerate(boot,"Block IO",&block_protocol);
    append("Target ");bytes(target_path,target_size);
    void *local=NULL;
    if (target_size) {
        efi_status result=boot->load_image(0,handle,target_path,NULL,0,&local);
        append("Firmware LoadImage ");hex(result);append("\r");
        if (result) local=NULL;
    }
    int ready=1;
#if Q9_SEED_BYTES
    ready=!seed_bootfile(boot);
    append(ready ? "Q9 bootfile verified on disk\r" : "Q9 bootfile seed failed\r");
#endif
#if Q9_STARTUP_MODE
    if (ready) ready=!arm_startup(runtime);
    variable(runtime,"Resulting BootOrder",u"BootOrder",&global);
    variable(runtime,"Resulting BootNext",u"BootNext",&global);
#endif
    save_report(boot);
#if Q9_STARTUP_MODE
    if (ready) runtime->reset(0,0,0,NULL);
#else
    (void)ready;
#endif
    return start_recovery(handle,boot);
}
