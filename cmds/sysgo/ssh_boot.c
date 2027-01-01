/* Optional enrollment for a native boot image with a resident q9ssh command. */
#include "q9rt.h"
#include "q9io_abi.h"
#include "q9-ssh-boot-config.h"

#ifndef Q9_SSH_BOOT_DISK
#define Q9_SSH_BOOT_DISK "/h0"
#endif

static const char authorized[]="/dd/SYS/sshuser.bin";

static int enroll(void)
{
    int fd=q9_open(authorized,Q9_READ);
    if (fd>=0) {
        uint8_t current[sizeof(q9_ssh_boot_key)+1];
        int length=q9_read(fd,current,sizeof(current));
        q9_close(fd);
        if (length!=(int)sizeof(q9_ssh_boot_key)) return -1;
        for (unsigned i=0;i<sizeof(q9_ssh_boot_key);++i)
            if (current[i]!=q9_ssh_boot_key[i]) return -1;
        return 0;
    }
    (void)q9_makdir("/dd/SYS",Q9_UPDATE,0x033);
    fd=q9_create(authorized,Q9_WRITE|Q9A_MODE_EXCL,3);
    if (fd<0) return fd;
    int length=q9_write(fd,q9_ssh_boot_key,sizeof(q9_ssh_boot_key));
    int closed=q9_close(fd);
    if (!closed && length==(int)sizeof(q9_ssh_boot_key)) return 0;
    (void)q9_delete(authorized,0);
    return -1;
}

int q9_ssh_boot_disk(void)
{
    int error=q9_alias_native("/dd",Q9_SSH_BOOT_DISK);
    if (error) {
        q9_puts(2,"SSH startup: system disk alias failed - ");
        q9_perr(2,-error);
    }
    return error;
}

void q9_ssh_boot(void)
{
    int error=enroll();
    if (error) {
        q9_puts(2,"SSH startup: authorization unavailable");
        if (error!=-1) {
            q9_puts(2," - ");
            q9_perr(2,-error);
        } else q9_putln(2,"");
        return;
    }
    int fd=q9_open("/dd/SYS/sshhost.der",Q9_READ);
    if (fd>=0) q9_close(fd);
    else {
        int pid=q9_fork("q9ssh","hostkeygen",sizeof("hostkeygen"),3);
        uint32_t status=0;
        if (pid<0 || q9_wait(&status)!=pid || status) {
            q9_putln(2,"SSH startup: host key generation failed");
            return;
        }
    }
    if (q9_fork("q9ssh","daemon",sizeof("daemon"),3)<0)
        q9_putln(2,"SSH startup: daemon could not start");
}
