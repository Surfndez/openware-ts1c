/*
 * Layout constants shared by the TS1C loader (station or iron), the application and the host tool, and the vendor
 * protocol of the loader (the application speaks the text commands over a USB serial port, fw/common/cdc.c).
 *
 * Keep in sync with: fw/common/image.ld, fw/loader/link.ld, fw/app/link.ld,
 * tools/ts1c.py.
 */

#ifndef TS1C_H
#define TS1C_H

#include <stddef.h>
#include <stdint.h>

/* ---- Flash map ----------------------------------------------------------- */

#define LOADER_BASE         0x00004000u     /* entered by the Miniware bootloader at 0x0 */
#define LOADER_SIZE         0x2000u         /* 8 KB, up to APP_BASE */
#define APP_BASE            0x00006000u
#define APP_IMAGE_ID_ADDR   (APP_BASE + 0x1Cu)  /* reserved vector slot 7 */
#ifndef APP_VERSION_PTR_ADDR                /* the browser emulator points it at a buffer (tools/emulator/overrides.h) */
#define APP_VERSION_PTR_ADDR (APP_BASE + 0x20u) /* reserved vector slot 8: the address of the version string (the application only) */
#endif
#define APP_END             0x0003E800u     /* the application must end below DataFlash */
#define FLASH_WRITE_END     0x0003F000u     /* the loader writes [APP_BASE, FLASH_WRITE_END) */
#define FLASH_PAGE_SIZE     0x200u
#define ROM_MAC_ADDR        0x00040608u     /* the chip's MAC, 6 bytes little-endian; BLE_LibInit takes it from here */

/* ---- RAM map (both images) ------------------------------------------------ */

#define RAM_BASE            0x20000000u     /* 0x20000000-0x200000FF: the vector table forwarded by Miniware */
#define RAM_DATA_BASE       0x20000100u
#define RAM_END             0x20008000u
#define NOINIT_BASE         0x20007000u
#define NOINIT_SIZE         0x800u
#define PERIPH_BASE         0x40000000u
#define PERIPH_END          0x40010000u
#define FLASH_CTRL_BASE     0x40001800u     /* R32_FLASH_DATA .. R16_FLASH_STATUS, closed to POKE */
#define FLASH_CTRL_END      0x40001810u

#define VECTOR_COPY_SIZE    0x100u          /* bytes of the vector table copied to RAM_BASE */

/*
 * Exception state saved by the application's fault handler. The registers are the hardware frame
 * stacked at the fault; sp is the stack pointer before it. Valid when magic == FAULT_MAGIC.
 */
struct fault_record {
    uint32_t magic;                         /* FAULT_MAGIC, 0 = none */
    uint32_t image_id;                      /* word at APP_IMAGE_ID_ADDR of the image that faulted */
    uint32_t ipsr;                          /* exception number: 2 NMI, 3 HardFault, 16+ IRQ n-16 */
    uint32_t sp;
    uint32_t r0, r1, r2, r3, r12, lr, pc, xpsr;
};

/* Ring buffer of the application's log text; head counts every byte ever written. */
#define LOG_SIZE            1024u           /* power of two */

struct log_ring {
    uint32_t magic;                         /* LOG_MAGIC once the ring is initialised */
    uint32_t head;                          /* total bytes written, wraps at 2^32; next byte goes to buf[head % LOG_SIZE] */
    char     buf[LOG_SIZE];
};

/* Survives every reset except power-on: neither startup code nor the Miniware bootloader touches it. */
struct noinit {
    uint32_t            boot_magic;         /* BOOT_MAGIC: the next start stays in the loader */
    struct fault_record fault;
    struct log_ring     log;
    uint32_t            loop_step;          /* the name (a string in the image) of the main loop step running now, main.c */
    uint32_t            log_read;           /* the count of head that :LOG? returned up to; 0 when log_init() empties the ring */
};

#define BOOT_MAGIC          0x4C4F4144u     /* "LOAD" */
#define FAULT_MAGIC         0x464C5421u     /* "FLT!" */
#define LOG_MAGIC           0x4C4F4731u     /* "LOG1" */

/* Offsets inside struct noinit, mirrored in tools/ts1c.py. */
#define NOINIT_FAULT_OFFSET 0x04u
#define NOINIT_LOG_OFFSET   0x34u           /* magic, head at +4, buf at +8 */
#define NOINIT_LOG_READ_OFFSET 0x440u

_Static_assert(sizeof(struct noinit) <= NOINIT_SIZE, "struct noinit does not fit");
_Static_assert(offsetof(struct noinit, fault) == NOINIT_FAULT_OFFSET, "fault offset");
_Static_assert(offsetof(struct noinit, log) == NOINIT_LOG_OFFSET, "log offset");
_Static_assert(offsetof(struct log_ring, buf) == 8u, "log buf offset");
_Static_assert(offsetof(struct noinit, log_read) == NOINIT_LOG_READ_OFFSET, "log read offset");
_Static_assert(sizeof(struct fault_record) == 48u, "fault record size");
_Static_assert((LOG_SIZE & (LOG_SIZE - 1u)) == 0u, "LOG_SIZE must be a power of two");

extern struct noinit noinit;

/* ---- USB ---------------------------------------------------------------- */

#define USB_VID             0x1209

/*
 * Per board: the USB product ID (pid.codes test PIDs) and the identification string at 0x4300 that
 * makes the Miniware bootloader start the loader (the iron's is the stock iron application's string).
 */
#if defined(BOARD_STATION)
#define USB_PID             0x0001
#define IMAGE_IDENT         "TS1C Pedestal APP"
#elif defined(BOARD_IRON)
#define USB_PID             0x0002
#define IMAGE_IDENT         "TS1C Controler APP"
#else
#error "define BOARD_STATION or BOARD_IRON"
#endif

/* ---- Vendor protocol of the loader (fw/common/usb.c) ------------------------ */

#define PROTOCOL_VERSION    1
#define MODE_LOADER         1

/* Reply to REQ_INFO, 16 bytes. */
struct info {
    char     magic[4];                      /* "TS1C" */
    uint8_t  mode;                          /* MODE_LOADER */
    uint8_t  protocol;                      /* PROTOCOL_VERSION */
    uint8_t  reset_flag;                    /* R8_RESET_STATUS & RB_RESET_FLAG of the last reset */
    uint8_t  reserved;
    uint32_t app_base;
    uint32_t image_id;                      /* 0 */
};

/*
 * Vendor requests on EP0, device recipient. The address of READ, ERASE, WRITE
 * and POKE is (wIndex << 16) | wValue; data is at most 64 bytes. Every error
 * is a STALL.
 */
#define REQ_INFO            0x00u   /* IN  0xC0, 16 bytes: struct info */
#define REQ_READ            0x01u   /* IN  0xC0, any address, wLength <= 64 */
#define REQ_ERASE           0x02u   /* OUT 0x40, no data: 512-aligned page in the writable range */
#define REQ_WRITE           0x03u   /* OUT 0x40: words into the writable range, read back and compared */
#define REQ_POKE            0x04u   /* OUT 0x40: RAM 0x20000000-0x20007FFF or peripherals 0x40000000-0x4000FFFF except the flash controller */
#define REQ_RESET           0x06u   /* OUT 0x40, wValue RESET_NORMAL or RESET_LOADER */

#define RESET_NORMAL        0       /* the loader starts the application */
#define RESET_LOADER        1       /* stay in the loader */

#endif
