/*
 * Bluetooth of the application: the WCH BLE library V2.10 (vendor/wch/ble/) with the HAL of the WCH
 * examples ported here (ble.c), and the board's role on top of it: the iron serves its text commands over the Nordic
 * UART Service (ble_iron.c, cmd_iron.c), the station finds the iron and polls it with them (ble_station.c). The debug
 * build (make BTLOG=1) has ble_log.c in place of both: the log broadcast in advertising, no link.
 */

#ifndef BLE_H
#define BLE_H

#include <stdbool.h>

/* The library's buffer for one link-layer data packet's payload: the stock firmware's, ATT MTU up to 146 on both boards. */
#define BLE_BUF_MAX_LEN     150u
/* The ATT MTU that fits it: less the L2CAP header of 4 bytes. */
#define BLE_ATT_MTU         (BLE_BUF_MAX_LEN - 4u)

/* The chip's MAC, 6 bytes little-endian; BLE_LibInit takes it from here. */
#define ROM_MAC_ADDR        0x40608u

/*
 * Start the 32768 Hz crystal and the RTC from it, initialise the library and its HAL task, then the
 * board's role. Call once from main() after usb_init() and the SysTick setup; it serves USB and feeds
 * the watchdog while it waits for the crystal. false (and a log line): Bluetooth stays off.
 */
bool ble_init(void);

/* Run the library's pending events; call from the main loop when ble_init() returned true. */
void ble_poll(void);

/* The board's role, called by ble_init() once the library runs (ble_iron.c, ble_station.c; ble_log.c with BTLOG=1). */
void ble_role_init(void);

/* Iron only (ble_iron.c; always false in ble_log.c): a central (the station, a phone) is connected now. */
bool ble_iron_linked(void);

#endif
