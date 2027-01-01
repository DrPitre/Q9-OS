#ifndef Q9_SATA_H
#define Q9_SATA_H
#include <stdint.h>

enum { Q9_SATA_PORTS = 6 };
struct q9_sata_port {
    uint64_t sectors;
    uint32_t sector_size, status, signature;
    char model[41], serial[21];
    uint8_t identify, reserved;
};
struct q9_sata_report {
    uint32_t pci_id, pci_class, pci_command, bar, implemented;
    uint32_t version;
    struct q9_sata_port port[Q9_SATA_PORTS];
};
#endif
