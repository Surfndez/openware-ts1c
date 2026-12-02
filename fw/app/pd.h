/*
 * USB PD sink of the station and of the iron on their own USB-C (pd.c): the ET7301B (station) or FUSB302 (iron), the
 * FUSB302B's registers, on a software I2C bus, its INT_N polled, served in a timer interrupt at 1 kHz with the lowest
 * NVIC priority: the station's on PB1/PB2, INT_N PB0, TMR3; the iron's on PB9/PA7, INT_N PB13, TMR2. The station asks
 * for the highest fixed PDO up to 12 V with 3 A or more, else for PDO 1 (5 V), at min(the PDO's current, 3 A); the dock's
 * budget is that current less 200 mA. The iron asks by power (pd_choose_power(): the fixed PDO up to 12 V with the most
 * V x min(I, 3 A), above 5 V only from 1.2 A), 5 V only while charge.c holds it (pd_hv_hold()); its USB-C input limit is
 * that current less 200 mA. Neither sends Hard Reset: with no caps one tries one Soft_Reset, then stays without PD, and the
 * dock, USB and Bluetooth work as they do without it.
 */

#ifndef PD_H
#define PD_H

#include <stdbool.h>
#include <stdint.h>

#include "protocol.h"
#include "pd_msg.h"

/*
 * Blocking, once, before ble_init(): the INT_N pin an input with the pull-up, the bus released, the chip reset and set
 * up as a sink with every interrupt but the ones PD needs masked; logs its Device ID, or that it does not answer (PD
 * stays off until the reset; on the station pd_dock_may_power() is then always true).
 */
void pd_init(void);

/* Right after the main loop's SysTick is running: the timer at 1 kHz, its interrupt at the lowest priority, the CC search. */
void pd_start(void);

/*
 * From the main loop: the log lines of the interrupt's events (it does not log itself), once the NVIC priorities and,
 * on the station, the dock word to the iron (ble_station_send_dock()) when the contract's voltage or the budget changes.
 * With PDTEST the wanted voltage alternates every 5 s between the rule's and 5 V while the iron is out of the dock and
 * PD is in Ready.
 */
void pd_poll(void);

/*
 * Left of the contract's current for the budget: on the station its own current and the margin below the 3 A limit of
 * PWM9 (the dock's budget), on the iron the margin below the contract in its USB-C input limit. The station applies the
 * same rule to the iron's contract (home_station.c).
 */
#define PD_BUDGET_RESERVE_MA    200u

/* The budget of a contract of ma: its current less PD_BUDGET_RESERVE_MA, 0 if it is not above that. */
static inline uint32_t pd_budget_of(uint32_t ma)
{
    return ma > PD_BUDGET_RESERVE_MA ? ma - PD_BUDGET_RESERVE_MA : 0u;
}

/*
 * The iron's USB-C input current limit (charge.c), which the station's screens show as what its USB-C can give: with a
 * PD contract (contract_ma not 0) its budget, without one what BC_LVL says (ts1c_source_ma()).
 */
static inline uint32_t pd_usb_limit_ma(uint32_t contract_ma, unsigned bc_lvl)
{
    return contract_ma != 0 ? pd_budget_of(contract_ma) : ts1c_source_ma(bc_lvl);
}

/* The contract: its voltage and current, 0 while there is none or it is not known. */
uint32_t pd_contract_mv(void);
uint32_t pd_contract_ma(void);

/* The budget: the contract's current less 200 mA; 0 without a contract. The station's dock budget, the iron's USB-C limit. */
uint32_t pd_budget_ma(void);

/* What the board tells about its USB-C power source. */
enum pd_state {
    PD_ST_NO_CHIP,          /* the chip does not answer */
    PD_ST_NO_SOURCE,        /* no Rp on either CC (the iron goes on searching: a source may come any time) */
    PD_ST_NO_PD,            /* an Rp, but no caps, or a Soft_Reset failed */
    PD_ST_WAIT_CAPS,        /* the CC search (up to its first miss: then no source) or the wait for Source_Capabilities */
    PD_ST_NEGOTIATING,      /* the Request up to PS_RDY, or a Soft_Reset */
    PD_ST_READY,
};

struct pd_status {
    uint8_t state;          /* enum pd_state */
    uint8_t cc;             /* the CC taken, 1 or 2, 0 none yet */
    uint8_t bc_lvl;         /* its BC_LVL: 1 default USB, 2 1.5 A, 3 3 A; 0 until a CC is taken; read again once a
                               second while there is no PD (0 on the iron: the CC search again), with PD the last read */
    uint8_t rev;            /* the major PD revision of the caps, 0 none */
    uint8_t pdo_count;      /* the caps' PDO count, 0 none */
    uint8_t req_pos;        /* the last Request: position (0 none), voltage, current */
    bool hv_block;          /* only 5 V is asked for now (the dock over-current, two failed transitions, PDTEST; the iron:
                               the latch and pd_hv_hold(), but in its PDTEST it flips with every step
                               of the test, the trigger of the new choice, and means nothing there) */
    bool transition;        /* a change from the contract to another voltage runs, the Request up to PS_RDY */
    uint32_t pdo[PD_MAX_PDO];
    uint32_t req_mv, req_ma;
    uint32_t contract_mv, contract_ma;  /* 0 without a contract */
    uint32_t budget_ma;     /* the contract's current less 200 mA: the dock's budget, the iron's USB-C limit */
    uint32_t longest_us;    /* the longest service of the interrupt since the start */
};

/* A consistent copy of the above, taken with interrupts off. */
void pd_status_get(struct pd_status *out);

/* The words of :PD? (enum ts1c_pdw in protocol.h) of a snapshot. */
void pd_status_words(const struct pd_status *st, int32_t w[TS1C_PDW_COUNT]);

#if defined(BOARD_STATION)

/*
 * The dock's power may be switched on now: PD is in Ready with a 5 V contract or there is none (no source, no Rp, the
 * chip silent), and no voltage change is running. Read it together with the write PB9 = 1, interrupts off (irq_save()).
 */
bool pd_dock_may_power(void);

/*
 * From the main loop (dock_station.c): true asks for 5 V only, while the iron is in the dock and its power has not been on
 * long enough; false lets the interrupt choose again in Ready, with the power left on. Not a block: pd_status_get()
 * leaves it out of hv_block.
 */
void pd_dock_low(bool on);

/* The dock's voltage is above 5 V or on its way there (a Request above 5 V up to its PS_RDY): an over-current now is one above 5 V. */
bool pd_dock_hv(void);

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

#else

/*
 * The source's caps hold a fixed PDO the rule by power (pd_choose_power(), at most PD_HV_MAX_MV) would take above 5 V:
 * what the iron's USB-C source can give, not the contract (5 V while pd_hv_hold() holds it). The latch of two failed
 * transitions above 5 V counts against it, false while it holds.
 */
bool pd_source_power_hv(void);

/*
 * From the main loop (charge.c): true asks for 5 V only from the next choice on, while the node, which follows USB-C,
 * may reach where 9-12 V must not go (the dock switch may conduct, the reverse mode runs or its 12 V has not come down);
 * false lets the interrupt choose again in Ready.
 */
void pd_hv_hold(bool on);

/*
 * From the main loop, when USB-C VBUS reads below 3.5 V in two readings in a row (100 ms apart): the source is gone. The CC search starts again, the caps, the
 * contract and the latch of two failed transitions are forgotten (BC_LVL reads 0 at once), no Hard Reset is sent.
 */
void pd_vbus_lost(void);

#endif

#endif
