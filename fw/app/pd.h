/*
 * USB PD sink of the station on its own USB-C (pd.c): the ET7301B (FUSB302B registers) on the software I2C of PB1/PB2,
 * its INT_N on PB0, served in the TMR3 interrupt at 1 kHz with the lowest NVIC priority. It asks for the highest fixed
 * PDO up to 12 V with 3 A or more, else for PDO 1 (5 V), at min(the PDO's current, 3 A); the dock's budget is that
 * current less 200 mA. It never sends Hard Reset: with no caps it tries one Soft_Reset, then stays without PD, and the
 * dock, USB and Bluetooth work as they do without it. Station only.
 */

#ifndef PD_H
#define PD_H

#if defined(BOARD_STATION)

#include <stdbool.h>
#include <stdint.h>

/*
 * Blocking, once, before ble_init(): PB0 an input with the pull-up, the bus released, the chip reset and set up as a
 * sink with every interrupt but the ones PD needs masked; logs its Device ID, or that it does not answer (PD stays off
 * until the reset, pd_dock_may_power() is then always true).
 */
void pd_init(void);

/* Right after the main loop's SysTick is running: TMR3 at 1 kHz, its interrupt at the lowest priority, the CC search. */
void pd_start(void);

/*
 * From the main loop: the log lines of the interrupt's events (it does not log itself), once the NVIC priorities, and
 * the dock word to the iron (ble_station_send_dock()) when the contract's voltage or the budget changes. With PDTEST the
 * wanted voltage alternates every 5 s between the rule's and 5 V while the iron is out of the dock and PD is in Ready.
 */
void pd_poll(void);

/*
 * The dock's power may be switched on now: PD is in Ready or there is none (no source, no Rp, the chip silent), and no
 * voltage change is running. Read it together with the write PB9 = 1, interrupts off (irq_save()).
 */
bool pd_dock_may_power(void);

/* The contract: its voltage and current, 0 while there is none or it is not known. */
uint32_t pd_contract_mv(void);
uint32_t pd_contract_ma(void);

/* The dock's budget: the contract's current less 200 mA; 0 without a contract. */
uint32_t pd_budget_ma(void);

/*
 * true: only 5 V from now on (the dock over-current at a contract above 5 V; logged), until false (the iron has left
 * the dock). PD asks for the voltage again in Ready.
 */
void pd_hv_block(bool on);

#endif

#endif
