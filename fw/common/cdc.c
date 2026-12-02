/*
 * USB CDC-ACM serial port of the application and the loader, see cdc.h. The descriptors are those of the WCH CDC
 * example for the CH583 (EVT/EXAM/USB/Device/COM), with an interface association so that Windows takes the pair of
 * interfaces as one function: the communication interface (ACM, no AT commands) with its interrupt endpoint EP4 IN,
 * which every host driver wants and which is never armed (it always NAKs), and the data interface with the bulk
 * endpoints EP1 OUT and IN of 64 bytes.
 * The four ACM requests are answered with success: SET_LINE_CODING and GET_LINE_CODING keep and give back the 7 bytes
 * (the rate means nothing here), SEND_BREAK does nothing, SET_CONTROL_LINE_STATE with DTR rising starts a new session.
 * The serial number string is the MAC, 12 hex digits, as *IDN? gives it.
 *
 * Polled: no interrupts, and RB_UC_INT_BUSY makes the chip NAK every endpoint while a transfer's flag waits
 * for cdc_poll(). A packet of EP1 OUT stays in its buffer, and the endpoint NAKs the next one, until the parser has
 * taken all its bytes; the parser takes none while a reply waits to go out (session->out.len not 0), so a line's reply
 * is out whole before the next line runs. The reply goes from session->out in packets of 64 bytes, with a zero-length
 * packet after a full one that ends it (the host's driver reads in transfers of several packets and would hold the
 * reply back otherwise).
 *
 * EP1 is double-buffered (RB_UEP1_BUF_MOD), OUT and IN each in two buffers picked by the data toggle. With one buffer
 * a packet held while the endpoint NAKs the host's next one came out with some of its bytes overwritten by its own
 * bytes from further on (on the bench, on both boards: the first word by the one at 56..59 in 17 to 20 lines of 20
 * whose first packet ends in a run of one byte, sent by one write of the host as back-to-back packets; none of 15 with
 * 20 ms between the packets).
 * The packet the endpoint NAKs has the other toggle, so whatever the chip writes for it lands in the other buffer.
 */

#include <stddef.h>

#include "board.h"
#include "cdc.h"
#include "ts1c.h"

#define EP0_SIZE            64u
#define DATA_SIZE           64u     /* EP1 OUT and IN, bulk */
#define NOTIFY_SIZE         8u      /* EP4 IN, interrupt */

#define CDC_SET_LINE_CODING         0x20u
#define CDC_GET_LINE_CODING         0x21u
#define CDC_SET_CONTROL_LINE_STATE  0x22u
#define CDC_SEND_BREAK              0x23u
#define CDC_DTR                     0x0001u     /* the bit of SET_CONTROL_LINE_STATE's wValue */
#define LINE_CODING_SIZE            7u

static const uint8_t device_descr[] = {
    0x12, USB_DESCR_TYP_DEVICE,
    0x00, 0x02,                         /* bcdUSB 2.00, as an interface association wants */
    0xEF, 0x02, 0x01,                   /* miscellaneous, common class, interface association */
    EP0_SIZE,
    USB_VID & 0xFF, USB_VID >> 8,
    USB_PID & 0xFF, USB_PID >> 8,
    0x00, 0x01,                         /* bcdDevice 1.00 */
    0x01, 0x02, 0x03,                   /* manufacturer, product, serial number */
    0x01,                               /* one configuration */
};

#define CONFIG_LEN          (9u + 8u + 9u + 5u + 5u + 4u + 5u + 7u + 9u + 7u + 7u)

static const uint8_t config_descr[] = {
    0x09, USB_DESCR_TYP_CONFIG, CONFIG_LEN, 0x00, 0x02, 0x01, 0x00, 0x80, 0x32,   /* 2 interfaces, bus powered, 100 mA */
    0x08, 0x0B, 0x00, 0x02, 0x02, 0x02, 0x00, 0x00,                             /* association: interfaces 0 and 1, ACM */
    0x09, USB_DESCR_TYP_INTERF, 0x00, 0x00, 0x01, 0x02, 0x02, 0x00, 0x00,       /* 0: communication, ACM, no protocol */
    0x05, USB_DESCR_TYP_CS_INTF, 0x00, 0x10, 0x01,                              /* header, CDC 1.10 */
    0x05, USB_DESCR_TYP_CS_INTF, 0x01, 0x00, 0x01,                              /* call management: none, data on 1 */
    0x04, USB_DESCR_TYP_CS_INTF, 0x02, 0x02,                                    /* ACM: line coding, control line state */
    0x05, USB_DESCR_TYP_CS_INTF, 0x06, 0x00, 0x01,                              /* union: 0 controls 1 */
    0x07, USB_DESCR_TYP_ENDP, 0x84, 0x03, NOTIFY_SIZE, 0x00, 0x10,              /* EP4 IN, interrupt, 16 ms */
    0x09, USB_DESCR_TYP_INTERF, 0x01, 0x00, 0x02, 0x0A, 0x00, 0x00, 0x00,       /* 1: data */
    0x07, USB_DESCR_TYP_ENDP, 0x01, 0x02, DATA_SIZE, 0x00, 0x00,                /* EP1 OUT, bulk */
    0x07, USB_DESCR_TYP_ENDP, 0x81, 0x02, DATA_SIZE, 0x00, 0x00,                /* EP1 IN, bulk */
};
_Static_assert(sizeof config_descr == CONFIG_LEN, "the configuration's length");

static const uint8_t lang_descr[]  = {0x04, USB_DESCR_TYP_STRING, 0x09, 0x04};
static const uint8_t manuf_descr[] = {0x10, USB_DESCR_TYP_STRING,
                                      't', 0, 's', 0, '1', 0, 'c', 0, '_', 0, 'f', 0, 'w', 0};
#if defined(TS1C_LOADER)
static const uint8_t prod_descr[]  = {0x18, USB_DESCR_TYP_STRING,
                                      't', 0, 's', 0, '1', 0, 'c', 0, ' ', 0, 'l', 0,
                                      'o', 0, 'a', 0, 'd', 0, 'e', 0, 'r', 0};
#else
static const uint8_t prod_descr[]  = {0x12, USB_DESCR_TYP_STRING,
                                      't', 0, 's', 0, '1', 0, 'c', 0, ' ', 0, 'a', 0, 'p', 0, 'p', 0};
#endif
static uint8_t serial_descr[2u + 2u * 12u] = {sizeof serial_descr, USB_DESCR_TYP_STRING};  /* the MAC, cdc_init() */

static const uint8_t zero_status[2];    /* GET_STATUS and the one-byte GET_INTERFACE answer */
static uint8_t line_coding[LINE_CODING_SIZE] = {0x00, 0xC2, 0x01, 0x00, 0x00, 0x00, 0x08};    /* 115200 8N1 */

static uint8_t ep0_buf[EP0_SIZE + 64u] __attribute__((aligned(4)));          /* EP0, then the 64 bytes of EP4 IN */
static uint8_t ep1_buf[4u * DATA_SIZE] __attribute__((aligned(4)));          /* EP1 OUT DATA0, DATA1, IN DATA0, DATA1 */

/* The control request in progress (8 bytes of SETUP) and the data stage of a control read. */
static struct {
    uint8_t  bmRequestType;
    uint8_t  bRequest;
    uint16_t wValue;
    uint16_t wIndex;
    uint16_t wLength;
} setup;
static const uint8_t *tx_ptr;
static uint16_t tx_left;
static bool out_pending;                /* a control write waits for its data stage */
static uint8_t configuration;
static bool addr_pending;               /* SET_ADDRESS takes effect after its status stage */
static uint8_t new_addr;
static bool dtr;
static bool host_seen;                  /* the port was opened or data came, since cdc_init() */

static struct scpi *session;
static const uint8_t *rx_buf;           /* the buffer of the EP1 OUT packet held */
static uint8_t rx_len;                  /* its length, the endpoint NAKing */
static uint8_t rx_pos;                  /* its bytes the parser has taken */
static uint16_t tx_sent;                /* the bytes of session->out the host has taken */
static uint8_t tx_armed;                /* the length of the EP1 IN packet armed */
static bool tx_busy;                    /* an EP1 IN packet is armed */

static void ep0_stall(void)
{
    R8_UEP0_CTRL = RB_UEP_R_TOG | RB_UEP_T_TOG | UEP_R_RES_STALL | UEP_T_RES_STALL;
}

/* Load the next chunk (up to 64 bytes) of the data stage into the EP0 buffer. */
static void ep0_load_chunk(void)
{
    uint16_t len = tx_left < EP0_SIZE ? tx_left : EP0_SIZE;

    for (uint16_t i = 0; i < len; i++) {
        ep0_buf[i] = tx_ptr[i];
    }
    tx_ptr += len;
    tx_left -= len;
    R8_UEP0_T_LEN = (uint8_t)len;
}

/* Answer the status stage of a control write: a zero-length IN packet. */
static void ep0_status_ack(void)
{
    R8_UEP0_T_LEN = 0;
    R8_UEP0_CTRL = RB_UEP_R_TOG | RB_UEP_T_TOG | UEP_R_RES_ACK | UEP_T_RES_ACK;
}

static void send(const uint8_t *data, uint16_t len)
{
    tx_ptr = data;
    tx_left = len < setup.wLength ? len : setup.wLength;
}

/* ---- The session on EP1 --------------------------------------------------------------- */

static void ep1_rx(uint8_t res)
{
    R8_UEP1_CTRL = (uint8_t)((R8_UEP1_CTRL & ~MASK_UEP_R_RES) | res);
}

static void ep1_tx(uint8_t res)
{
    R8_UEP1_CTRL = (uint8_t)((R8_UEP1_CTRL & ~MASK_UEP_T_RES) | res);
}

/* A new session: the parser's line, its replies not sent and its errors, and the bytes not taken, are dropped. */
static void session_start(void)
{
    scpi_reset(session);
    tx_sent = 0;
    tx_busy = false;
    ep1_tx(UEP_T_RES_NAK);
    rx_len = 0;
    rx_pos = 0;
    ep1_rx(UEP_R_RES_ACK);
}

/* The next packet of the reply from session->out: up to 64 bytes, none after a full one that ended it. */
static void tx_arm(void)
{
    const struct scpi_out *o = &session->out;
    uint16_t n = (uint16_t)(o->len - tx_sent) < DATA_SIZE ? (uint16_t)(o->len - tx_sent) : DATA_SIZE;
    uint8_t *b = &ep1_buf[(R8_UEP1_CTRL & RB_UEP_T_TOG) ? 3u * DATA_SIZE : 2u * DATA_SIZE];     /* the toggle it goes with */

    for (uint16_t i = 0; i < n; i++) {
        b[i] = (uint8_t)o->buf[tx_sent + i];
    }
    tx_armed = (uint8_t)n;
    tx_busy = true;
    R8_UEP1_T_LEN = (uint8_t)n;
    ep1_tx(UEP_T_RES_ACK);
}

/* The held packet's bytes to the parser while no reply waits; then the next packet is let in and the reply sent. */
static void feed(void)
{
    while (rx_pos < rx_len && session->out.len == 0) {
        scpi_input(session, &rx_buf[rx_pos++], 1);
    }
    if (rx_len != 0 && rx_pos == rx_len) {
        rx_len = 0;
        rx_pos = 0;
        ep1_rx(UEP_R_RES_ACK);
    }
    if (!tx_busy && session->out.len != 0) {
        tx_arm();
    }
}

static void ep1_out_done(void)
{
    if (!(R8_USB_INT_ST & RB_UIS_TOG_OK)) {
        return;                         /* the host sent a packet again whose ACK it missed: taken already */
    }
    rx_buf = (R8_UEP1_CTRL & RB_UEP_R_TOG) ? ep1_buf : ep1_buf + DATA_SIZE;    /* toggled already: DATA0 came if DATA1 is next */
    rx_len = R8_USB_RX_LEN;
    rx_pos = 0;
    if (rx_len != 0) {
        ep1_rx(UEP_R_RES_NAK);
        host_seen = true;
    }
    feed();
}

static void ep1_in_done(void)
{
    struct scpi_out *o = &session->out;

    ep1_tx(UEP_T_RES_NAK);
    tx_busy = false;
    tx_sent += tx_armed;
    if (tx_sent < o->len || tx_armed == DATA_SIZE) {
        tx_arm();
        return;
    }
    o->len = 0;
    tx_sent = 0;
    feed();
}

/* The configuration set, or the bus reset: both data toggles DATA0, nothing armed, a new session. */
static void endpoints_reset(void)
{
    R8_UEP1_CTRL = UEP_R_RES_ACK | UEP_T_RES_NAK | RB_UEP_AUTO_TOG;
    R8_UEP4_CTRL = UEP_T_RES_NAK;
    session_start();
}

/* ---- Control requests --------------------------------------------------------------------- */

static bool descriptor_request(void)
{
    switch (setup.wValue >> 8) {
    case USB_DESCR_TYP_DEVICE:
        send(device_descr, sizeof device_descr);
        return true;
    case USB_DESCR_TYP_CONFIG:
        send(config_descr, sizeof config_descr);
        return true;
    case USB_DESCR_TYP_STRING:
        switch (setup.wValue & 0xFF) {
        case 0:
            send(lang_descr, sizeof lang_descr);
            return true;
        case 1:
            send(manuf_descr, sizeof manuf_descr);
            return true;
        case 2:
            send(prod_descr, sizeof prod_descr);
            return true;
        case 3:
            send(serial_descr, sizeof serial_descr);
            return true;
        }
        return false;
    }
    return false;                       /* the device qualifier too: a full-speed device */
}

/* CLEAR_FEATURE ENDPOINT_HALT: the host starts the endpoint's data toggle at DATA0 again, so does the device. */
static void clear_halt(void)
{
    if ((setup.bmRequestType & USB_REQ_RECIP_MASK) != USB_REQ_RECIP_ENDP || setup.wValue != 0) {
        return;
    }
    switch (setup.wIndex & 0xFF) {
    case 0x01:
        R8_UEP1_CTRL &= (uint8_t)~RB_UEP_R_TOG;
        break;
    case 0x81:
        R8_UEP1_CTRL &= (uint8_t)~RB_UEP_T_TOG;
        break;
    case 0x84:
        R8_UEP4_CTRL &= (uint8_t)~RB_UEP_T_TOG;
        break;
    }
}

static bool standard_request(void)
{
    switch (setup.bRequest) {
    case USB_GET_DESCRIPTOR:
        return descriptor_request();
    case USB_SET_ADDRESS:
        new_addr = setup.wValue & MASK_USB_ADDR;
        addr_pending = true;
        return true;
    case USB_GET_CONFIGURATION:
        send(&configuration, 1);
        return true;
    case USB_SET_CONFIGURATION:
        configuration = setup.wValue & 0xFF;
        endpoints_reset();
        return true;
    case USB_GET_INTERFACE:
        send(zero_status, 1);
        return true;
    case USB_SET_INTERFACE:
        return setup.wValue == 0;       /* alternate setting 0, the only one */
    case USB_GET_STATUS:
        send(zero_status, 2);
        return true;
    case USB_CLEAR_FEATURE:
        clear_halt();
        return true;
    }
    return false;
}

static bool class_request(void)
{
    switch (setup.bRequest) {
    case CDC_SET_LINE_CODING:
        return setup.wLength == LINE_CODING_SIZE;   /* its data stage comes to ep0_out_done() */
    case CDC_GET_LINE_CODING:
        send(line_coding, sizeof line_coding);
        return true;
    case CDC_SET_CONTROL_LINE_STATE:
        if ((setup.wValue & CDC_DTR) && !dtr) {
            session_start();            /* the port opened */
            host_seen = true;
        }
        dtr = (setup.wValue & CDC_DTR) != 0;
        return true;
    case CDC_SEND_BREAK:
        return true;
    }
    return false;
}

static void ep0_setup(void)
{
    bool ok;

    /* Hold off the host's data and status stages until the answer is ready. */
    R8_UEP0_CTRL = RB_UEP_R_TOG | RB_UEP_T_TOG | UEP_R_RES_ACK | UEP_T_RES_NAK;

    if (R8_USB_RX_LEN != 8u) {
        ep0_stall();
        return;
    }
    setup.bmRequestType = ep0_buf[0];
    setup.bRequest = ep0_buf[1];
    setup.wValue = (uint16_t)(ep0_buf[2] | (ep0_buf[3] << 8));
    setup.wIndex = (uint16_t)(ep0_buf[4] | (ep0_buf[5] << 8));
    setup.wLength = (uint16_t)(ep0_buf[6] | (ep0_buf[7] << 8));

    tx_left = 0;
    addr_pending = false;
    out_pending = false;
    switch (setup.bmRequestType & USB_REQ_TYP_MASK) {
    case USB_REQ_TYP_STANDARD:
        ok = standard_request();
        break;
    case USB_REQ_TYP_CLASS:
        ok = class_request();
        break;
    default:
        ok = false;
        break;
    }
    if (!ok) {
        ep0_stall();
        return;
    }
    if (setup.bmRequestType & USB_REQ_TYP_IN) {
        ep0_load_chunk();
        R8_UEP0_CTRL = RB_UEP_R_TOG | RB_UEP_T_TOG | UEP_R_RES_ACK | UEP_T_RES_ACK;
    } else if (setup.wLength != 0) {
        out_pending = true;             /* EP0 already ACKs the data stage */
    } else {
        ep0_status_ack();
    }
}

/* The data stage of SET_LINE_CODING arrived. */
static void ep0_out_done(void)
{
    out_pending = false;
    if (R8_USB_RX_LEN != LINE_CODING_SIZE) {
        ep0_stall();
        return;
    }
    for (unsigned i = 0; i < LINE_CODING_SIZE; i++) {
        line_coding[i] = ep0_buf[i];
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
    R8_UEP0_T_LEN = 0;
    R8_UEP0_CTRL = UEP_R_RES_ACK | UEP_T_RES_NAK;
}

static void bus_reset(void)
{
    R8_USB_DEV_AD = 0;
    R8_UEP0_CTRL = UEP_R_RES_ACK | UEP_T_RES_NAK;
    configuration = 0;
    tx_left = 0;
    addr_pending = false;
    out_pending = false;
    dtr = false;
    endpoints_reset();
}

/* ---- The device ------------------------------------------------------------------------- */

void cdc_init(struct scpi *s)
{
    const volatile uint8_t *mac = (const volatile uint8_t *)ROM_MAC_ADDR;

    session = s;
    host_seen = false;
    for (unsigned i = 0; i < 6u; i++) {         /* the most significant byte first, as *IDN? */
        uint8_t b = mac[5u - i];

        serial_descr[2u + 4u * i] = (uint8_t)"0123456789ABCDEF"[b >> 4];
        serial_descr[2u + 4u * i + 2u] = (uint8_t)"0123456789ABCDEF"[b & 0xFu];
    }
    R8_USB_CTRL = 0x00;
    R8_UEP4_1_MOD = RB_UEP4_TX_EN | RB_UEP1_RX_EN | RB_UEP1_TX_EN | RB_UEP1_BUF_MOD;
    R8_UEP2_3_MOD = 0;
    R16_UEP0_DMA = (uint16_t)(uintptr_t)ep0_buf;
    R16_UEP1_DMA = (uint16_t)(uintptr_t)ep1_buf;
    R8_UEP0_CTRL = UEP_R_RES_ACK | UEP_T_RES_NAK;
    endpoints_reset();
    R8_USB_DEV_AD = 0x00;
    R8_USB_CTRL = RB_UC_DEV_PU_EN | RB_UC_INT_BUSY | RB_UC_DMA_EN;
    R8_USB_INT_FG = 0xFF;
    R16_PIN_ANALOG_IE |= RB_PIN_USB_IE; /* keep UD+/UD- from floating */
    R8_UDEV_CTRL = RB_UD_PD_DIS | RB_UD_PORT_EN;
    /* As in the WCH example, so that the flags are latched; the NVIC line stays disabled and we only poll. */
    R8_USB_INT_EN = RB_UIE_SUSPEND | RB_UIE_BUS_RST | RB_UIE_TRANSFER;
}

bool cdc_host_seen(void)
{
    return host_seen;
}

void cdc_off(void)
{
    R8_USB_CTRL = 0x00;
    R8_UDEV_CTRL = 0x00;
    spin_ms(20);
}

/* One pass of the example's USB_DevTransProcess(), polled instead of run from the interrupt. */
void cdc_poll(void)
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
        case UIS_TOKEN_OUT | 1:
            ep1_out_done();
            break;
        case UIS_TOKEN_IN | 1:
            ep1_in_done();
            break;
        default:
            break;
        }
        R8_USB_INT_FG = RB_UIF_TRANSFER;
    } else if (flags & RB_UIF_BUS_RST) {
        bus_reset();
        R8_USB_INT_FG = RB_UIF_BUS_RST;
    } else if (flags & RB_UIF_SUSPEND) {
        R8_USB_INT_FG = RB_UIF_SUSPEND;
    } else {
        R8_USB_INT_FG = flags;
    }
}
