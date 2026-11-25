/*
 * Polled USB device (EP0 only, 64-byte packets) with the vendor protocol of
 * ts1c.h. No interrupts: usb_poll() is called from the main loop.
 */

#ifndef USB_H
#define USB_H

#include <stdbool.h>
#include <stdint.h>

struct usb_setup {
    uint8_t  bmRequestType;
    uint8_t  bRequest;
    uint16_t wValue;
    uint16_t wIndex;
    uint16_t wLength;
};

/* Address argument of READ, ERASE, WRITE and POKE. */
static inline uint32_t usb_setup_addr(const struct usb_setup *req)
{
    return ((uint32_t)req->wIndex << 16) | req->wValue;
}

/*
 * Vendor OUT request the common code does not know (ERASE and WRITE in the
 * loader). Called after the data stage with the received bytes (len 0 when
 * there is none); the status stage waits until it returns, so it may block.
 * Returning false STALLs the request.
 */
typedef bool (*usb_out_handler)(const struct usb_setup *req, const uint8_t *data, uint16_t len);

struct usb_config {
    uint8_t         mode;           /* MODE_LOADER or MODE_APP, reported by INFO */
    uint32_t        image_id;       /* reported by INFO */
    usb_out_handler extra_out;      /* may be NULL */
};

void usb_init(const struct usb_config *config);

/* Handle at most one pending USB event. */
void usb_poll(void);

/* A vendor request has arrived since usb_init(). */
bool usb_vendor_seen(void);

/* Pull-up off, then a pause long enough for the host to notice the disconnect. */
void usb_off(void);

#endif
