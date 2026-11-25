#include <stddef.h>

#include "usb.h"
#include "board.h"
#include "ts1c.h"

#define EP0_SIZE            64u

static const uint8_t device_descr[] = {
    0x12, USB_DESCR_TYP_DEVICE,
    0x10, 0x01,                         /* bcdUSB 1.10 */
    0x00, 0x00, 0x00,                   /* class defined by the interface */
    EP0_SIZE,
    USB_VID & 0xFF, USB_VID >> 8,
    USB_PID & 0xFF, USB_PID >> 8,
    0x00, 0x01,                         /* bcdDevice 1.00 */
    0x01, 0x02, 0x00,                   /* manufacturer, product, no serial number */
    0x01,                               /* one configuration */
};

static const uint8_t config_descr[] = {
    0x09, USB_DESCR_TYP_CONFIG, 0x12, 0x00, 0x01, 0x01, 0x00, 0x80, 0x32,   /* 18 bytes, bus powered, 100 mA */
    0x09, USB_DESCR_TYP_INTERF, 0x00, 0x00, 0x00, 0xFF, 0x00, 0x00, 0x00,   /* interface 0, no endpoints, vendor class */
};

static const uint8_t lang_descr[]  = {0x04, USB_DESCR_TYP_STRING, 0x09, 0x04};
static const uint8_t manuf_descr[] = {0x10, USB_DESCR_TYP_STRING,
                                      't', 0, 's', 0, '1', 0, 'c', 0, '_', 0, 'f', 0, 'w', 0};
static const uint8_t prod_loader_descr[] = {0x18, USB_DESCR_TYP_STRING,
                                            't', 0, 's', 0, '1', 0, 'c', 0, ' ', 0, 'l', 0,
                                            'o', 0, 'a', 0, 'd', 0, 'e', 0, 'r', 0};
static const uint8_t prod_app_descr[]    = {0x12, USB_DESCR_TYP_STRING,
                                            't', 0, 's', 0, '1', 0, 'c', 0, ' ', 0, 'a', 0, 'p', 0, 'p', 0};

static const uint8_t zero_status[2];    /* GET_STATUS and the one-byte GET_INTERFACE answer */

static const struct usb_config *cfg;

static uint8_t ep0_buf[EP0_SIZE] __attribute__((aligned(4)));

/* Data stage of the control read in progress. */
static const uint8_t *tx_ptr;
static uint16_t tx_left;

/* The control request in progress; a control write with a data stage waits for its data (out_pending). */
static struct usb_setup setup;
static bool out_pending;

static uint8_t configuration;
static bool addr_pending;               /* SET_ADDRESS takes effect after its status stage */
static uint8_t new_addr;
static bool reset_pending;              /* RESET runs after its status stage */
static bool reset_to_loader;
static bool vendor_requested;
static struct info info_reply;

/* Byte-wise volatile copy: the source may be flash at address 0 or any other mapped memory. */
static void read_memory(uint8_t *dst, const uint8_t *src, uint16_t len)
{
    const volatile uint8_t *s = src;

    for (uint16_t i = 0; i < len; i++) {
        dst[i] = s[i];
    }
}

static void ep0_stall(void)
{
    R8_UEP0_CTRL = RB_UEP_R_TOG | RB_UEP_T_TOG | UEP_R_RES_STALL | UEP_T_RES_STALL;
}

/* Load the next chunk (up to 64 bytes) of the data stage into the EP0 buffer. */
static void ep0_load_chunk(void)
{
    uint16_t len = tx_left < EP0_SIZE ? tx_left : EP0_SIZE;

    read_memory(ep0_buf, tx_ptr, len);
    tx_ptr += len;
    tx_left -= len;
    R8_UEP0_T_LEN = len;
}

/* Answer the status stage of a control write: a zero-length IN packet. */
static void ep0_status_ack(void)
{
    R8_UEP0_T_LEN = 0;
    R8_UEP0_CTRL = RB_UEP_R_TOG | RB_UEP_T_TOG | UEP_R_RES_ACK | UEP_T_RES_ACK;
}

void usb_off(void)
{
    R8_USB_CTRL = 0x00;
    R8_UDEV_CTRL = 0x00;
    spin_ms(20);
}

void usb_init(const struct usb_config *config)
{
    cfg = config;
    vendor_requested = false;
    R8_USB_CTRL = 0x00;
    R8_UEP4_1_MOD = 0;                  /* EP0 only */
    R8_UEP2_3_MOD = 0;
    R16_UEP0_DMA = (uint16_t)(uintptr_t)ep0_buf;
    R8_UEP0_CTRL = UEP_R_RES_ACK | UEP_T_RES_NAK;
    R8_USB_DEV_AD = 0x00;
    R8_USB_CTRL = RB_UC_DEV_PU_EN | RB_UC_INT_BUSY | RB_UC_DMA_EN;
    R8_USB_INT_FG = 0xFF;
    R16_PIN_ANALOG_IE |= RB_PIN_USB_IE; /* keep UD+/UD- from floating */
    R8_UDEV_CTRL = RB_UD_PD_DIS | RB_UD_PORT_EN;
    /* Kept as in the WCH example so the flags are latched; the NVIC line stays disabled and we only poll. */
    R8_USB_INT_EN = RB_UIE_SUSPEND | RB_UIE_BUS_RST | RB_UIE_TRANSFER;
}

bool usb_vendor_seen(void)
{
    return vendor_requested;
}

static void send(const uint8_t *data, uint16_t len, uint16_t requested)
{
    tx_ptr = data;
    tx_left = len < requested ? len : requested;
}

/* ---- Vendor requests ------------------------------------------------------ */

static bool in_range(uint32_t addr, uint32_t len, uint32_t start, uint32_t end)
{
    return addr >= start && addr <= end && len <= end - addr;
}

/* Write RAM or peripheral registers with the widest access the address and length allow. */
static bool poke(uint32_t addr, const uint8_t *data, uint16_t len)
{
    if (!in_range(addr, len, RAM_BASE, RAM_END) && !in_range(addr, len, PERIPH_BASE, PERIPH_END)) {
        return false;
    }
    /* The flash controller needs no safe access: poking it would bypass flash_writable() and could
     * erase the Miniware bootloader, the only way back in without a programmer. */
    if (addr < FLASH_CTRL_END && addr + len > FLASH_CTRL_BASE) {
        return false;
    }
    if (((addr | len) & 3u) == 0) {
        volatile uint32_t *dst = (volatile uint32_t *)addr;
        const uint32_t *src = (const uint32_t *)data;

        for (uint16_t i = 0; i < len / 4u; i++) {
            dst[i] = src[i];
        }
    } else if (((addr | len) & 1u) == 0) {
        volatile uint16_t *dst = (volatile uint16_t *)addr;
        const uint16_t *src = (const uint16_t *)data;

        for (uint16_t i = 0; i < len / 2u; i++) {
            dst[i] = src[i];
        }
    } else {
        volatile uint8_t *dst = (volatile uint8_t *)addr;

        for (uint16_t i = 0; i < len; i++) {
            dst[i] = data[i];
        }
    }
    return true;
}

static bool vendor_in(const struct usb_setup *req)
{
    switch (req->bRequest) {
    case REQ_INFO:
        info_reply.magic[0] = 'T';
        info_reply.magic[1] = 'S';
        info_reply.magic[2] = '1';
        info_reply.magic[3] = 'C';
        info_reply.mode = cfg->mode;
        info_reply.protocol = PROTOCOL_VERSION;
        info_reply.reset_flag = reset_flag();
        info_reply.reserved = 0;
        info_reply.app_base = APP_BASE;
        info_reply.image_id = cfg->image_id;
        send((const uint8_t *)&info_reply, sizeof info_reply, req->wLength);
        return true;
    case REQ_READ:
        if (req->wLength > EP0_SIZE) {
            return false;
        }
        send((const uint8_t *)(uintptr_t)usb_setup_addr(req), req->wLength, req->wLength);
        return true;
    }
    return false;
}

static bool vendor_out(const struct usb_setup *req, const uint8_t *data, uint16_t len)
{
    switch (req->bRequest) {
    case REQ_POKE:
        return poke(usb_setup_addr(req), data, len);
    case REQ_RESET:
        if (len != 0 || req->wValue > RESET_LOADER) {
            return false;
        }
        reset_pending = true;
        reset_to_loader = req->wValue == RESET_LOADER;
        return true;
    }
    return cfg->extra_out != NULL && cfg->extra_out(req, data, len);
}

/* ---- Standard requests ---------------------------------------------------- */

static bool descriptor_request(const struct usb_setup *req)
{
    switch (req->wValue >> 8) {
    case USB_DESCR_TYP_DEVICE:
        send(device_descr, sizeof device_descr, req->wLength);
        return true;
    case USB_DESCR_TYP_CONFIG:
        send(config_descr, sizeof config_descr, req->wLength);
        return true;
    case USB_DESCR_TYP_STRING:
        switch (req->wValue & 0xFF) {
        case 0:
            send(lang_descr, sizeof lang_descr, req->wLength);
            return true;
        case 1:
            send(manuf_descr, sizeof manuf_descr, req->wLength);
            return true;
        case 2:
            if (cfg->mode == MODE_LOADER) {
                send(prod_loader_descr, sizeof prod_loader_descr, req->wLength);
            } else {
                send(prod_app_descr, sizeof prod_app_descr, req->wLength);
            }
            return true;
        }
        return false;
    }
    return false;
}

static bool standard_request(const struct usb_setup *req)
{
    switch (req->bRequest) {
    case USB_GET_DESCRIPTOR:
        return descriptor_request(req);
    case USB_SET_ADDRESS:
        new_addr = req->wValue & MASK_USB_ADDR;
        addr_pending = true;
        return true;
    case USB_GET_CONFIGURATION:
        send(&configuration, 1, req->wLength);
        return true;
    case USB_SET_CONFIGURATION:
        configuration = req->wValue & 0xFF;
        return true;
    case USB_GET_INTERFACE:
        send(zero_status, 1, req->wLength);
        return true;
    case USB_GET_STATUS:
        send(zero_status, 2, req->wLength);
        return true;
    }
    return false;
}

/* ---- Control transfers ---------------------------------------------------- */

static void ep0_setup(void)
{
    const struct usb_setup *req = &setup;
    bool ok;

    /* Hold off the host's data and status stages until the answer is ready. */
    R8_UEP0_CTRL = RB_UEP_R_TOG | RB_UEP_T_TOG | UEP_R_RES_ACK | UEP_T_RES_NAK;

    if (R8_USB_RX_LEN != sizeof setup) {
        ep0_stall();
        return;
    }
    setup.bmRequestType = ep0_buf[0];
    setup.bRequest = ep0_buf[1];
    setup.wValue = ep0_buf[2] | (ep0_buf[3] << 8);
    setup.wIndex = ep0_buf[4] | (ep0_buf[5] << 8);
    setup.wLength = ep0_buf[6] | (ep0_buf[7] << 8);

    tx_left = 0;
    addr_pending = false;
    reset_pending = false;
    out_pending = false;
    switch (req->bmRequestType & USB_REQ_TYP_MASK) {
    case USB_REQ_TYP_STANDARD:
        ok = standard_request(req);
        break;
    case USB_REQ_TYP_VENDOR:
        vendor_requested = true;
        if ((req->bmRequestType & USB_REQ_RECIP_MASK) != USB_REQ_RECIP_DEVICE) {
            ok = false;
        } else if (req->bmRequestType & USB_REQ_TYP_IN) {
            ok = vendor_in(req);
        } else if (req->wLength == 0) {
            ok = vendor_out(req, ep0_buf, 0);
        } else if (req->wLength <= EP0_SIZE) {
            /* Wait for the data stage: EP0 already ACKs OUT packets. */
            out_pending = true;
            return;
        } else {
            ok = false;
        }
        break;
    default:
        ok = false;
        break;
    }
    if (!ok) {
        ep0_stall();
        return;
    }

    if (req->bmRequestType & USB_REQ_TYP_IN) {
        ep0_load_chunk();
        R8_UEP0_CTRL = RB_UEP_R_TOG | RB_UEP_T_TOG | UEP_R_RES_ACK | UEP_T_RES_ACK;
    } else {
        tx_left = 0;
        ep0_status_ack();
    }
}

/* The data stage of a control write arrived; the status stage answers NAK until the request is done. */
static void ep0_out_done(void)
{
    out_pending = false;
    if (R8_USB_RX_LEN != setup.wLength || !vendor_out(&setup, ep0_buf, setup.wLength)) {
        ep0_stall();
        return;
    }
    ep0_status_ack();
}

/* The host took the previous EP0 IN packet: send the next chunk, or finish the request. */
static void ep0_in_done(void)
{
    if (tx_left != 0) {
        ep0_load_chunk();
        R8_UEP0_CTRL ^= RB_UEP_T_TOG;
        return;
    }
    if (addr_pending) {
        R8_USB_DEV_AD = (R8_USB_DEV_AD & RB_UDA_GP_BIT) | new_addr;
        addr_pending = false;
    }
    if (reset_pending) {
        board_reset(reset_to_loader);   /* the host has its status stage */
    }
    R8_UEP0_T_LEN = 0;
    R8_UEP0_CTRL = UEP_R_RES_ACK | UEP_T_RES_NAK;
}

static void usb_bus_reset(void)
{
    R8_USB_DEV_AD = 0;
    R8_UEP0_CTRL = UEP_R_RES_ACK | UEP_T_RES_NAK;
    configuration = 0;
    tx_left = 0;
    addr_pending = false;
    reset_pending = false;
    out_pending = false;
}

/* One pass of the example's USB_DevTransProcess(), polled instead of run from the interrupt. */
void usb_poll(void)
{
    uint8_t flags = R8_USB_INT_FG;

    if (flags & RB_UIF_TRANSFER) {
        switch (R8_USB_INT_ST & (MASK_UIS_TOKEN | MASK_UIS_ENDP)) {
        case UIS_TOKEN_SETUP:
            ep0_setup();
            break;
        case UIS_TOKEN_IN:
            ep0_in_done();
            break;
        case UIS_TOKEN_OUT:
            if (out_pending) {
                ep0_out_done();
            }                           /* else the status stage of a control read: nothing to do */
            break;
        default:
            break;
        }
        R8_USB_INT_FG = RB_UIF_TRANSFER;
    } else if (flags & RB_UIF_BUS_RST) {
        usb_bus_reset();
        R8_USB_INT_FG = RB_UIF_BUS_RST;
    } else if (flags & RB_UIF_SUSPEND) {
        R8_USB_INT_FG = RB_UIF_SUSPEND;
    } else {
        R8_USB_INT_FG = flags;
    }
}
