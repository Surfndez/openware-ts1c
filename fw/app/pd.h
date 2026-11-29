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

#include "pd_msg.h"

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

/* What the station tells about its USB-C power source. */
enum pd_state {
    PD_ST_NO_CHIP,          /* the chip does not answer */
    PD_ST_NO_SOURCE,        /* no Rp on either CC */
    PD_ST_NO_PD,            /* an Rp, but no caps, or a Soft_Reset failed */
    PD_ST_WAIT_CAPS,        /* the CC search or the wait for Source_Capabilities */
    PD_ST_NEGOTIATING,      /* the Request up to PS_RDY, or a Soft_Reset */
    PD_ST_READY,
};

struct pd_status {
    uint8_t state;          /* enum pd_state */
    uint8_t cc;             /* the CC taken, 1 or 2, 0 none yet */
    uint8_t bc_lvl;         /* its BC_LVL: 1 default USB, 2 1.5 A, 3 3 A */
    uint8_t rev;            /* the major PD revision of the caps, 0 none */
    uint8_t pdo_count;      /* the caps' PDO count, 0 none */
    uint8_t req_pos;        /* the last Request: position (0 none), voltage, current */
    bool hv_block;          /* only 5 V is asked for now (the dock over-current, two failed transitions, PDTEST) */
    bool transition;        /* a change from the contract to another voltage runs, the Request up to PS_RDY */
    uint32_t pdo[PD_MAX_PDO];
    uint32_t req_mv, req_ma;
    uint32_t contract_mv, contract_ma;  /* 0 without a contract */
    uint32_t budget_ma;     /* the dock's budget */
    uint32_t longest_us;    /* the longest service of the interrupt since the start */
};

/* A consistent copy of the above, taken with interrupts off. */
void pd_status_get(struct pd_status *out);

/*
 * The source's caps hold a fixed PDO the rule would take above 5 V (at most PD_HV_MAX_MV, 3 A or more): what it can
 * give, not the momentary contract, so the dock over-current block (pd_hv_block()) and a running voltage change do not
 * count against it. The latch of two failed transitions above 5 V does: it keeps the station at 5 V until the reset,
 * so the dock never gets more, and false is returned while it holds.
 */
bool pd_source_hv(void);

/*
 * true: only 5 V from now on (the dock over-current at a contract above 5 V; logged), until false (the iron has left
 * the dock). PD asks for the voltage again in Ready.
 */
void pd_hv_block(bool on);

#endif

#endif
