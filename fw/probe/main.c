/*
 * TS1C station probe: a tiny image for the Miniware TS1C base (WCH CH579M).
 *
 * It is flashed through the stock USB-disk updater and does three things:
 *   - keeps the dock power switch and the current-limit reference off,
 *   - beeps to show that the image runs,
 *   - enumerates as a USB device whose vendor request reads any memory
 *     address, so the host can dump the Miniware bootloader (tools/dump.py).
 *
 * No interrupts are used: everything is polled from the main loop.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "CH579SFR.h"

/* ---- Image markers copied from the stock image (see link.ld) ----------- */

/* Identification string of the stock application, at 0x4300 (the bootloader keeps its "TS1C Pedestal DFU" at offset 0x300 too). */
__attribute__((section(".ident"), used))
static const char image_ident[] = "TS1C Pedestal APP";

/* 512-byte block at 0x36600 of the stock hex: AD AD AD AD FF FF FF FF, then zeros. */
__attribute__((section(".marker"), used))
static const uint8_t image_marker[512] = {0xAD, 0xAD, 0xAD, 0xAD, 0xFF, 0xFF, 0xFF, 0xFF};

/* ---- Board ------------------------------------------------------------- */

#define F_SYS_HZ        32000000u

#define PIN_DOCK_POWER  (1u << 9)   /* PB9: dock power switch, high = charging */
#define PIN_ILIMIT_REF  (1u << 3)   /* PB3: current-limit reference (PWM9 in the stock firmware) */
#define PIN_BUZZER      (1u << 19)  /* PB19: buzzer, TMR0 PWM after remap */

#define BEEP_START_MS   200u
#define BEEP_CONFIG_MS  50u
#define BUZZER_PERIOD   8000u       /* 32 MHz / 8000 = 4 kHz */
#define BUZZER_ACTIVE   1000u       /* 12.5 % duty */

/* Drive the dock power switch and the current-limit reference low as outputs. */
static void board_outputs_off(void)
{
    R32_PB_CLR = PIN_DOCK_POWER | PIN_ILIMIT_REF;
    R32_PB_DIR |= PIN_DOCK_POWER | PIN_ILIMIT_REF;
}

/* ---- Timing ------------------------------------------------------------ */

static inline void safe_access_enter(void)
{
    R8_SAFE_ACCESS_SIG = SAFE_ACCESS_SIG1;
    R8_SAFE_ACCESS_SIG = SAFE_ACCESS_SIG2;
}

static inline void safe_access_leave(void)
{
    R8_SAFE_ACCESS_SIG = SAFE_ACCESS_SIG0;
}

/*
 * Crude busy wait, used before the system clock is known to be running.
 * One iteration takes at least 4 cycles, so a delay is never shorter than
 * requested at any clock up to 32 MHz.
 */
#define SPIN_PER_MS (F_SYS_HZ / 1000u / 4u)

static void spin_ms(uint32_t ms)
{
    for (volatile uint32_t n = ms * SPIN_PER_MS; n != 0; n--) {
        __asm__ volatile("nop");
    }
}

/* Fsys = 32 MHz from the external crystal (SetSysClock(CLK_SOURCE_HSE_32MHz) in the WCH SDK), PLL on for USB. */
static void clock_init(void)
{
    safe_access_enter();
    R8_HFCK_PWR_CTRL |= RB_CLK_XT32M_PON;
    safe_access_leave();
    spin_ms(2);                                             /* crystal start-up, the SDK waits 1.2 ms */

    safe_access_enter();
    R16_CLK_SYS_CFG = RB_CLK_OSC32M_XT | (2u << 6) | 0x08;  /* HSE 32 MHz, no divider (0x288) */
    safe_access_leave();

    safe_access_enter();
    R8_HFCK_PWR_CTRL |= RB_CLK_PLL_PON;
    safe_access_leave();
    spin_ms(5);                                             /* PLL lock, as in the WCH USB example */
}

/* SysTick as a polled millisecond counter (its interrupt stays off). */
#define SYST_CSR            (*(volatile uint32_t *)0xE000E010u)
#define SYST_RVR            (*(volatile uint32_t *)0xE000E014u)
#define SYST_CVR            (*(volatile uint32_t *)0xE000E018u)
#define SYST_CSR_ENABLE     (1u << 0)
#define SYST_CSR_CLKSOURCE  (1u << 2)   /* 1 = core clock */
#define SYST_CSR_COUNTFLAG  (1u << 16)  /* set on wrap, cleared by reading CSR */

static uint32_t ticks_ms;

static void tick_init(void)
{
    SYST_RVR = F_SYS_HZ / 1000u - 1u;
    SYST_CVR = 0;
    SYST_CSR = SYST_CSR_CLKSOURCE | SYST_CSR_ENABLE;
}

static void tick_poll(void)
{
    if (SYST_CSR & SYST_CSR_COUNTFLAG) {
        ticks_ms++;
    }
}

/* ---- Buzzer ------------------------------------------------------------ */

static bool beeping;
static uint32_t beep_end_ms;

static void buzzer_init(void)
{
    R32_PB_CLR = PIN_BUZZER;                    /* idle level low */
    R32_PB_PD_DRV |= PIN_BUZZER;                /* 20 mA drive, as in the stock firmware */
    R32_PB_DIR |= PIN_BUZZER;
    R16_PIN_ALTERNATE |= RB_PIN_TMR0;           /* TMR0 PWM on PB19 instead of PA3 */
}

static void buzzer_on(void)
{
    R8_TMR0_CTRL_MOD = RB_TMR_ALL_CLEAR;
    R32_TMR0_CNT_END = BUZZER_PERIOD;
    R32_TMR0_FIFO = BUZZER_ACTIVE;
    R8_TMR0_CTRL_MOD = RB_TMR_COUNT_EN | RB_TMR_OUT_EN;
}

static void buzzer_off(void)
{
    R8_TMR0_CTRL_MOD = 0;                       /* output released, the pin falls back to its low latch */
}

/* Start a beep of the given length without blocking the main loop. */
static void beep(uint32_t duration_ms)
{
    beep_end_ms = ticks_ms + duration_ms;
    beeping = true;
    buzzer_on();
}

static void beep_poll(void)
{
    if (beeping && (int32_t)(ticks_ms - beep_end_ms) >= 0) {
        buzzer_off();
        beeping = false;
    }
}

/* ---- USB device -------------------------------------------------------- */

#define EP0_SIZE            64u
#define REQ_READ_MEMORY     0x01u   /* vendor request, bmRequestType 0xC0 */

#define USB_VID             0x1209
#define USB_PID             0x0001

struct usb_setup {
    uint8_t  bmRequestType;
    uint8_t  bRequest;
    uint16_t wValue;
    uint16_t wIndex;
    uint16_t wLength;
};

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
static const uint8_t prod_descr[]  = {0x1C, USB_DESCR_TYP_STRING,
                                      's', 0, 't', 0, 'a', 0, 't', 0, 'i', 0, 'o', 0, 'n', 0, ' ', 0,
                                      'p', 0, 'r', 0, 'o', 0, 'b', 0, 'e', 0};

static const uint8_t zero_status[2];    /* GET_STATUS and the one-byte GET_INTERFACE answer */

static uint8_t ep0_buf[EP0_SIZE] __attribute__((aligned(4)));

/* Data stage of the control read in progress. */
static const uint8_t *tx_ptr;
static uint16_t tx_left;

static uint8_t usb_config;
static bool addr_pending;               /* SET_ADDRESS takes effect after its status stage */
static uint8_t new_addr;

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

static void usb_init(void)
{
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

static void send(const uint8_t *data, uint16_t len, uint16_t requested)
{
    tx_ptr = data;
    tx_left = len < requested ? len : requested;
}

static bool vendor_request(const struct usb_setup *req)
{
    if (req->bmRequestType != 0xC0 || req->bRequest != REQ_READ_MEMORY || req->wLength > EP0_SIZE) {
        return false;
    }
    send((const uint8_t *)(uintptr_t)(((uint32_t)req->wIndex << 16) | req->wValue),
         req->wLength, req->wLength);
    return true;
}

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
            send(prod_descr, sizeof prod_descr, req->wLength);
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
        send(&usb_config, 1, req->wLength);
        return true;
    case USB_SET_CONFIGURATION:
        usb_config = req->wValue & 0xFF;
        beep(BEEP_CONFIG_MS);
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

static void ep0_setup(void)
{
    struct usb_setup req;
    bool ok;

    /* Hold off the host's data stage until the answer is ready. */
    R8_UEP0_CTRL = RB_UEP_R_TOG | RB_UEP_T_TOG | UEP_R_RES_ACK | UEP_T_RES_NAK;

    if (R8_USB_RX_LEN != sizeof req) {
        ep0_stall();
        return;
    }
    req = *(const struct usb_setup *)ep0_buf;

    tx_left = 0;
    addr_pending = false;
    switch (req.bmRequestType & USB_REQ_TYP_MASK) {
    case USB_REQ_TYP_STANDARD:
        ok = standard_request(&req);
        break;
    case USB_REQ_TYP_VENDOR:
        ok = vendor_request(&req);
        break;
    default:
        ok = false;
        break;
    }
    if (!ok) {
        ep0_stall();
        return;
    }

    if (!(req.bmRequestType & USB_REQ_TYP_IN)) {
        tx_left = 0;                    /* no data stage to send; the status stage is a zero-length IN */
    }
    ep0_load_chunk();
    R8_UEP0_CTRL = RB_UEP_R_TOG | RB_UEP_T_TOG | UEP_R_RES_ACK | UEP_T_RES_ACK;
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

static void usb_bus_reset(void)
{
    R8_USB_DEV_AD = 0;
    R8_UEP0_CTRL = UEP_R_RES_ACK | UEP_T_RES_NAK;
    usb_config = 0;
    tx_left = 0;
    addr_pending = false;
}

/* One pass of the example's USB_DevTransProcess(), polled instead of run from the interrupt. */
static void usb_poll(void)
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
        default:                        /* OUT on EP0 is the status stage of a read; nothing to do */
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

/* ---- Main -------------------------------------------------------------- */

int main(void)
{
    board_outputs_off();
    clock_init();
    tick_init();
    buzzer_init();
    beep(BEEP_START_MS);
    usb_init();

    for (;;) {
        R8_WDOG_COUNT = 0;              /* harmless if the watchdog is off */
        tick_poll();
        beep_poll();
        usb_poll();
    }
}
