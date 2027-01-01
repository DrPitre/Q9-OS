/* Opt-in authenticated listener for a native Q9 system with /sock. */
#include "q9rt.h"
#include "q9sock.h"
#include "q9errno.h"
#include "q9sha256.h"
#ifdef Q9_REMOTE_SATA
#include "q9sata.h"
#endif
#include "q9io_abi.h"
#include "q9socket.h"
#include "q9-remote-control-config.h"

static const char generation[] = Q9_REBOOT_ID;
static const uint8_t ticket_digest[32] = Q9_REBOOT_TICKET_DIGEST;

static int match(const uint8_t *input, const void *expected, unsigned count)
{
    const uint8_t *reference = expected;
    volatile unsigned difference = 0;
    for (unsigned i = 0; i < count; i++) difference |= input[i] ^ reference[i];
    return difference == 0;
}

static int valid_ticket(const struct q9_datagram *packet, const char *request)
{
    if (q9_be_get(packet->length, 2) != 72 || !match(packet->data, request, 8)) return 0;
    uint8_t digest[32];
    q9_sha256(packet->data + 8, 64, digest);
    return match(digest, ticket_digest, sizeof(digest));
}

#ifdef Q9_REMOTE_SATA
static void verify_volume(int control,struct q9_datagram *packet)
{
    char name[]="/h0/Q9CHECK.TMP";
    name[2]=(char)packet->data[7];
    int result=q9_create(name,Q9_WRITE|Q9A_MODE_EXCL,3);
    if (result>=0) {
        static const uint8_t marker[]="Q9 SATA write and readback";
        uint8_t actual[sizeof(marker)];
        int count=q9_write(result,marker,sizeof(marker));
        int closed=q9_close(result);
        result=count==(int)sizeof(marker) ? closed : -Q9_ERR_NOTRDY;
        if (!result) {
            int file=q9_open(name,Q9_READ);
            if (file<0) result=file;
            else {
                count=q9_read(file,actual,sizeof(actual));
                q9_close(file);
                if (count!=(int)sizeof(actual) || !match(actual,marker,sizeof(marker)))
                    result=-Q9_ERR_NOTRDY;
            }
        }
        int removed=q9_delete(name,Q9_WRITE);
        if (!result) result=removed;
    }
    q9_be_put(packet->data,4,(uint32_t)result);
    q9_be_put(packet->length,2,4);
    (void)q9_setstat(control,Q9_SS_SENDTO,packet);
}

#endif

/* Return a byte stream to the Studio so the host can test SSH with its
 * own server and credentials. No connection is accepted by Q9. */
static void ssh_transport_test(int control,struct q9_datagram *packet)
{
    int fd=q9_socket(Q9_SOCK_STREAM);
    int result=fd;
    if (fd>=0) {
        for (unsigned retry=0;retry<300;++retry) {
            result=q9_connect(fd,Q9_REBOOT_HOST,7792);
            if (result!=-Q9_ERR_EAGAIN) break;
            (void)q9_sleep(2);
        }
        if (!result) {
            uint8_t bytes[Q9_NET_CAP];
            unsigned used=0,sent=0;
            for (unsigned attempt=0;attempt<3000;++attempt) {
                if (sent==used) {
                    result=q9_read(fd,bytes,sizeof(bytes));
                    if (result!=-Q9_ERR_EAGAIN) {
                        if (result<=0) break;
                        used=(unsigned)result;
                        sent=0;
                    }
                }
                if (sent<used) {
                    result=q9_write(fd,bytes+sent,used-sent);
                    if (result>0) sent+=(unsigned)result;
                    else if (result!=-Q9_ERR_EAGAIN) break;
                }
                (void)q9_sleep(2);
            }
        }
        q9_close(fd);
    }
    q9_be_put(packet->data,4,(uint32_t)result);
    q9_be_put(packet->length,2,4);
    (void)q9_setstat(control,Q9_SS_SENDTO,packet);
}

#ifdef Q9_REMOTE_SATA
static void send_drives(int fd, struct q9_datagram *packet)
{
    struct q9_sata_report report;
    int sata=q9_open("/bays",Q9_READ);
    if(sata<0) return;
    int count=q9_read(sata,&report,sizeof(report));
    q9_close(sata);
    if(count!=(int)sizeof(report)) return;
    unsigned bank=packet->data[7]-'0';
    unsigned header=offsetof(struct q9_sata_report,port), size=3*sizeof(report.port[0]);
    for(unsigned i=0;i<header;i++) packet->data[i]=((const uint8_t *)&report)[i];
    for(unsigned i=0;i<size;i++) packet->data[header+i]=((const uint8_t *)&report.port[bank*3])[i];
    q9_be_put(packet->length,2,header+size);
    (void)q9_setstat(fd,Q9_SS_SENDTO,packet);
}
_Static_assert(offsetof(struct q9_sata_report,port)+3*sizeof(struct q9_sata_port)<=Q9_NET_CAP,
               "SATA status datagram");

#endif

#ifdef Q9_REBOOT_PROBE_HOST
static void print_hex(uint32_t value)
{
    static const char digits[]="0123456789abcdef";
    char text[9];
    for(unsigned i=0;i<8;i++) text[i]=digits[(value>>(28-i*4))&15];
    text[8]=0;
    q9_puts(1,text);
}

static void report_link(int fd)
{
    struct q9_link_diagnostics d;
    int result=q9_getstat(fd,Q9_SS_LINK_DIAGNOSTICS,&d);
    if(result) {
        q9_puts(1,"Ethernet status error ");
        q9_putu32(1,-result);
        q9_putln(1,"");
        return;
    }
    q9_puts(1,"Ethernet status/PCI/control ");
    print_hex(d.status);q9_puts(1," ");
    print_hex(d.pci_command);q9_puts(1," ");
    print_hex(d.ctrl);q9_putln(1,"");
    q9_puts(1,"RX head/status ");
    q9_putu32(1,d.rx_head);q9_puts(1," ");
    print_hex(d.rx_status);q9_putln(1,"");
    q9_puts(1,"TX head/tail/status ");
    q9_putu32(1,d.tx_head);q9_puts(1," ");
    q9_putu32(1,d.tx_tail);q9_puts(1," ");
    print_hex(d.tx_status);q9_putln(1,"");
    q9_puts(1,"MAC RX/TX/CRC and TX bytes ");
    q9_putu32(1,d.rx_good);q9_puts(1," ");
    q9_putu32(1,d.tx_good);q9_puts(1," ");
    q9_putu32(1,d.rx_errors);q9_puts(1," ");
    q9_putu32(1,d.tx_length);q9_putln(1,"");
}
#endif

static int open_control(void)
{
    int fd = q9_open("/sock", Q9_UPDATE);
    if (fd < 0) return fd;
    struct q9_socket_info endpoint = {.version=1,.size=sizeof(endpoint),.type=Q9_SOCK_DGRAM};
    int status = q9_setstat(fd, Q9_SS_SOCKET, &endpoint);
    q9_be_put(endpoint.port, 2, 7791);
    if (!status) {
        do {
            status = q9_setstat(fd, Q9_SS_BIND, &endpoint);
            if (status == -Q9_ERR_EAGAIN) (void)q9_sleep(10);
        } while (status == -Q9_ERR_EAGAIN);
    }
    if (!status) return fd;
    q9_close(fd);
    return status;
}

int32_t q9_remote_control_service(void)
{
#ifdef Q9_REBOOT_PROBE_HOST
    unsigned announced = 0;
#endif
    for (;;) {
        int fd = open_control();
        if (fd < 0) {
            (void)q9_sleep(25);
            continue;
        }
#ifdef Q9_REBOOT_PROBE_HOST
        if (!announced) {
            q9_putln(1, "Studio reboot control ready");
            report_link(fd);
            (void)q9_fork("ping", Q9_REBOOT_PROBE_HOST, sizeof(Q9_REBOOT_PROBE_HOST), 3U);
            announced = 1;
        }
        unsigned polls = 0;
#endif
        for (;;) {
            struct q9_datagram packet;
            int result=q9_getstat(fd, Q9_SS_RECVFROM, &packet);
            if (result == -Q9_ERR_NOTRDY) break;
            if (!result && q9_be_get(packet.address, 4) == Q9_REBOOT_HOST) {
                if (q9_be_get(packet.length, 2) == 8 && match(packet.data, "Q9STATUS", 8)) {
                    for (unsigned i = 0; i < sizeof(generation)-1; i++) packet.data[i] = generation[i];
                    q9_be_put(packet.length, 2, sizeof(generation)-1);
                    (void)q9_setstat(fd, Q9_SS_SENDTO, &packet);
                }
#ifdef Q9_REMOTE_SATA
                else if (q9_be_get(packet.length, 2) == 8 && match(packet.data, "Q9DRIVE", 7) &&
                           (packet.data[7]=='0' || packet.data[7]=='1')) {
                    send_drives(fd,&packet);
                } else if (packet.data[7]>='0' && packet.data[7]<='3') {
                    char request[]="Q9TESTH0";
                    request[7]=(char)packet.data[7];
                    if (valid_ticket(&packet,request))
                        verify_volume(fd,&packet);
                }
#endif
                else if (valid_ticket(&packet,"Q9SSHCHK")) {
                    ssh_transport_test(fd,&packet);
                } else if (valid_ticket(&packet,"Q9REBOOT")) {
                    q9_close(fd);
                    return q9_power(1);
                }
            }
            (void)q9_sleep(2);
#ifdef Q9_REBOOT_PROBE_HOST
            if (polls < 200 && ++polls == 200) report_link(fd);
#endif
        }
        q9_close(fd);
        (void)q9_sleep(10);
    }
}
