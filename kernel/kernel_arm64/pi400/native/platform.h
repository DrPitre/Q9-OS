#ifndef Q9_PI_PLATFORM_H
#define Q9_PI_PLATFORM_H
#include "../../drivers/native.h"
enum { Q9_PI_DISPLAY, Q9_PI_USB_HOST, Q9_PI_USB_DEVICE, Q9_PI_SD, Q9_PI_FATFM, Q9_PI_DRIVER_COUNT };
int q9_pi_sd_probe(void);
struct q9a_driver_instance *q9_pi_driver_slot(unsigned);
int q9_pi_driver_start(unsigned);
void q9_pi_early_console(void (*)(unsigned char));
int q9_pi_mailbox(volatile uint32_t *);
int q9_pi_usb_ready(void);
void q9_pi_usb_update_poll(void);
void q9_pi_usb_quiet(int);
int q9_pi_keyboard_getchar(void);
int q9_pi_keyboard_stop(void);
uint32_t q9_pi_millis(void);
int q9_pi_cdc_connected(void);
unsigned q9_pi_cdc_available(void);
unsigned q9_pi_cdc_read(void *,unsigned);
unsigned q9_pi_cdc_write_available(void);
void q9_pi_cdc_write_char(unsigned char);
void q9_pi_cdc_write_flush(void);
void q9_pi_cdc_read_flush(void);
void q9_pi_cdc_stop(void);
int q9_pi_usb_status(void);
void q9_pi_usb_reconnect(void);
#endif
