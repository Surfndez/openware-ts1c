/*
 * Layout constants and the vendor protocol shared by the TS1C station loader,
 * the application and the host tool.
 *
 * Keep in sync with: fw/common/image.ld, fw/loader/link.ld, fw/app/link.ld,
 * tools/ts1c.py.
 */

#ifndef TS1C_H
#define TS1C_H

#include <stdint.h>

/* ---- Flash map ----------------------------------------------------------- */

#define LOADER_BASE         0x00004000u     /* entered by the Miniware bootloader at 0x0 */
#define LOADER_SIZE         0x2000u         /* 8 KB, up to APP_BASE */
#define APP_BASE            0x00006000u
#define APP_IMAGE_ID_ADDR   (APP_BASE + 0x1Cu)  /* reserved vector slot 7 */
#define APP_END             0x0003E800u     /* the application must end below DataFlash */
#define FLASH_WRITE_END     0x0003F000u     /* the loader writes [APP_BASE, FLASH_WRITE_END) */
#define FLASH_PAGE_SIZE     0x200u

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

/* Survives every reset except power-on: neither startup code nor the Miniware bootloader touches it. */
struct noinit {
    uint32_t boot_magic;                    /* BOOT_MAGIC: the next start stays in the loader */
    uint32_t reserved[(NOINIT_SIZE - 4u) / 4u];     /* for a log and a fault record */
};

#define BOOT_MAGIC          0x4C4F4144u     /* "LOAD" */

extern struct noinit noinit;

/* ---- Vendor protocol ------------------------------------------------------ */

#define USB_VID             0x1209
#define USB_PID             0x0001

#define PROTOCOL_VERSION    1
#define MODE_LOADER         1
#define MODE_APP            2

/* Reply to REQ_INFO, 16 bytes. */
struct info {
    char     magic[4];                      /* "TS1C" */
    uint8_t  mode;                          /* MODE_LOADER or MODE_APP */
    uint8_t  protocol;                      /* PROTOCOL_VERSION */
    uint8_t  reset_flag;                    /* R8_RESET_STATUS & RB_RESET_FLAG of the last reset */
    uint8_t  reserved;
    uint32_t app_base;
    uint32_t image_id;                      /* word at APP_IMAGE_ID_ADDR in the app, 0 in the loader */
};

/*
 * Vendor requests on EP0, device recipient. The address of READ, ERASE, WRITE
 * and POKE is (wIndex << 16) | wValue; data is at most 64 bytes. Every error
 * is a STALL.
 */
#define REQ_INFO            0x00u   /* IN  0xC0, 16 bytes: struct info */
#define REQ_READ            0x01u   /* IN  0xC0, any address, wLength <= 64 */
#define REQ_ERASE           0x02u   /* OUT 0x40, no data, loader only: 512-aligned page in the writable range */
#define REQ_WRITE           0x03u   /* OUT 0x40, loader only: words into the writable range, read back and compared */
#define REQ_POKE            0x04u   /* OUT 0x40: RAM 0x20000000-0x20007FFF or peripherals 0x40000000-0x4000FFFF except the flash controller */
#define REQ_RESET           0x06u   /* OUT 0x40, wValue RESET_NORMAL or RESET_LOADER */

#define RESET_NORMAL        0       /* the loader starts the application */
#define RESET_LOADER        1       /* stay in the loader */

#endif
