/*
 * USB PD sink of the station and of the iron, see pd.h. The board-specific parts are the #if blocks: the station's chip
 * is on its own bus and timer, INT_N on PB0, and its dock hangs on the voltage; the iron's is on the sensor bus and
 * TMR2, INT_N on PB13, and its CC search never gives up.
 *
 * Where it runs. Everything after pd_init() runs in the timer interrupt (TMR3 on the station, TMR2 on the iron, where
 * nothing else uses it), every 1 ms, at the lowest of the CH579's four NVIC priorities (the top two bits of the IPR
 * byte = 3; every other interrupt keeps 0 from the reset): the Bluetooth link layer, the iron's TMR1, the station's
 * encoder TMR2 and the dock's over-current GPIO interrupt preempt it, and it preempts the main loop. The main loop
 * would not do: a frame of home screen D takes up to 17 ms and a Source_Capabilities exchange over this software I2C up
 * to 12 ms, together more than the source's shortest tSenderResponse, 24 ms, after which it sends Hard Reset and VBUS
 * drops, the station's own power. The GPIO interrupt would not either: it shares the Bluetooth's priority. A tick
 * without work takes 1-2 us: it counts the time by SysTick and serves the chip only while INT_N is low or a timer
 * of the state machine is due. The interrupt does not log (log.c has no lock): it queues events, a code and up to three
 * numbers, in a ring of 16 that pd_poll() prints from the main loop. On the station TMR3's output is never enabled: it
 * is PA2, the dock sensor.
 *
 * The chip: Power 0x0F (everything on, also after transmitting), Control3 0x07 (3 automatic retries, no automatic soft
 * or hard reset), only I_ALERT, I_COLLISION, I_RETRYFAIL, I_TXSENT, I_SOFTRST, I_HARDRST and I_GCRCSENT unmasked;
 * Control1 and Control2 keep their reset values (no SOP' or SOP'', no toggling). Both CC lines keep their Rd (PDWN1,
 * PDWN2: the station is a sink only); the CC is the one with the higher BC_LVL, from 1 up, measured 1 ms or more after
 * MEAS_CC. Every service reads the 7 registers from Status0a on (the interrupt ones clear on reading), then: a hard
 * reset first, nothing else; the outcome of the message in flight (I_TXSENT, I_RETRYFAIL) before the receive FIFO,
 * since the answer to that message comes after its GoodCRC; the FIFO drained to RX_EMPTY (no RX_FLUSH after a packet),
 * each packet's CRC-32 checked here, which also catches a slip of the software I2C; a collision last: the message went
 * nowhere and is sent once more. A message whose I_TXSENT, I_RETRYFAIL or I_COLLISION has not come in 10 ms failed.
 *
 * The protocol, revision 2.0 whatever the source's: Source_Capabilities -> Request -> Accept -> PS_RDY; Get_Sink_Cap
 * answered with Sink_Capabilities; DR_Swap, PR_Swap, VCONN_Swap, GotoMin and Get_Source_Cap rejected; Ping, BIST and
 * Vendor_Defined ignored; GoodCRC and a repeated MessageID dropped; anything else dropped with a log line (the
 * specification would send Soft_Reset). No caps in 620 ms: one Soft_Reset, then no PD; no Accept in 30 ms or no PS_RDY in
 * 550 ms: Soft_Reset. Never Hard Reset: it takes VBUS to 0 V, the station lives on it, the iron charges from it. After Reject the PDO is not asked
 * for again until new caps; after Wait the Request goes again in 100 ms. Two failed transitions above 5 V: 5 V only
 * until the reset. Without PD the interrupt stays alive: late caps or a source's Soft_Reset are still taken.
 *
 * The station's dock (dock_station.c), as the stock's ladder does it: its contacts are switched on only at 5 V or without
 * PD, and the voltages above 5 V are asked for only once the power has been on for a while (pd_dock_low()); the power
 * stays on while the source moves to the new voltage. 12 V switched onto the contacts at once tripped the over-current at
 * that moment (bench). pd_dock_may_power() is true in Ready at 5 V and without PD, while no voltage change runs; a Hard Reset cuts
 * the power (dock_station_pd_cut(): PB9 = 0 and a flag for its tick).
 *
 * The iron asks by power (pd_choose_power(), up to 12 V), but for 5 V only while charge.c holds it (pd_hv_hold(),
 * HV_OFF_NODE): the node follows USB-C, and while the dock switch may conduct it would reach the station's contacts,
 * while the reverse mode runs or its 12 V has not come down it would meet the source. So a source plugged in then is
 * taken at 5 V, and at its own voltage once the hold ends (ready_check()). Its source can go and come back with no
 * word to the chip: charge.c calls pd_vbus_lost() when USB-C VBUS reads below 3.5 V twice in a row, and the search for the CC starts
 * again with every cap and the contract forgotten; so it does when, without PD, the taken CC's BC_LVL reads 0 (the
 * plug turned over between two VBUS readings). The search itself never gives up.
 */

#include <stdbool.h>
#include <stdint.h>

#include "../common/board.h"
#include "../common/log.h"
#include "i2c.h"
#include "pd.h"
#include "pd_msg.h"

#if defined(BOARD_STATION)
#include "ble_station.h"
#include "dock_station.h"

#define PD_BUS              (&i2c_pd)
#define PIN_INT_N           (1u << 0)   /* PB0: the chip's INT_N, an input with the pull-up, read in the tick */
#define PD_IRQn             TMR3_IRQn
#define PD_IRQ_HANDLER      TMR3_IRQHandler
#define PD_TMR_CTRL_MOD     R8_TMR3_CTRL_MOD
#define PD_TMR_CNT_END      R32_TMR3_CNT_END
#define PD_TMR_INT_FLAG     R8_TMR3_INT_FLAG
#define PD_TMR_INTER_EN     R8_TMR3_INTER_EN
#else
#define PD_BUS              (&i2c_sensors)
#define PIN_INT_N           (1u << 13)  /* PB13: the chip's INT_N, an input with the pull-up, read in the tick */
#define PD_IRQn             TMR2_IRQn
#define PD_IRQ_HANDLER      TMR2_IRQHandler
#define PD_TMR_CTRL_MOD     R8_TMR2_CTRL_MOD
#define PD_TMR_CNT_END      R32_TMR2_CNT_END
#define PD_TMR_INT_FLAG     R8_TMR2_INT_FLAG
#define PD_TMR_INTER_EN     R8_TMR2_INTER_EN
#endif

#define FUSB_ADDR           0x22u
#define REG_DEVICE_ID       0x01u
#define REG_SWITCHES0       0x02u
#define REG_SWITCHES1       0x03u
#define REG_CONTROL0        0x06u
#define REG_CONTROL1        0x07u
#define REG_CONTROL3        0x09u
#define REG_MASK            0x0Au
#define REG_POWER           0x0Bu
#define REG_RESET           0x0Cu
#define REG_MASKA           0x0Eu
#define REG_MASKB           0x0Fu
#define REG_STATUS0A        0x3Cu       /* the block: Status0a, Status1a, Interrupta, Interruptb, Status0, Status1, Interrupt */
#define REG_STATUS0         0x40u
#define REG_STATUS1         0x41u
#define REG_FIFO            0x43u       /* no address increment: every byte of a transfer is the FIFO's */
#define BLOCK_LEN           7u
#define BLOCK_INTERRUPTA    2u
#define BLOCK_STATUS1       5u
#define BLOCK_INTERRUPT     6u

#define RESET_SW_RES        0x01u
#define RESET_PD_RESET      0x02u
#define POWER_ALL           0x0Fu       /* bandgap, receiver and references, measure block, oscillator */
#define CONTROL3_RETRIES    0x07u       /* AUTO_RETRY, N_RETRIES 3; AUTO_SOFTRESET and AUTO_HARDRESET 0 */
#define MASK_OPEN           0xF5u       /* unmasked: I_ALERT, I_COLLISION */
#define MASKA_OPEN          0xE8u       /* unmasked: I_RETRYFAIL, I_TXSENT, I_SOFTRST, I_HARDRST */
#define MASKB_OPEN          0x00u       /* unmasked: I_GCRCSENT, a packet came and its GoodCRC went out */
#define CONTROL0_INT_ON     0x00u       /* INT_MASK 0; the reset value 0x24 masks every interrupt */
#define CONTROL0_TX_FLUSH   0x40u
#define CONTROL1_RX_FLUSH   0x04u
#define SWITCHES0_CC1       0x07u       /* PDWN1, PDWN2, MEAS_CC1 */
#define SWITCHES0_CC2       0x0Bu       /* PDWN1, PDWN2, MEAS_CC2 */
#define SWITCHES1_CC1       0x25u       /* GoodCRC as revision 2.0, sink, UFP; AUTO_CRC; TXCC1 */
#define SWITCHES1_CC2       0x26u       /* ... TXCC2 */
#define STATUS0_BC_LVL      0x03u
#define STATUS1_RX_EMPTY    0x20u
#define INTA_HARDRST        0x01u
#define INTA_TXSENT         0x04u
#define INTA_RETRYFAIL      0x10u
#define INT_COLLISION       0x02u
#define TOKEN_SOP_MASK      0xE0u       /* RxFIFO token 111b_bbbb: an SOP packet (Table 42) */
#define TOKEN_SOP           0xE0u

#define NVIC_ISER           (*(volatile uint32_t *)0xE000E100u)
#define NVIC_ICPR           (*(volatile uint32_t *)0xE000E280u)
/* NVIC_IPR0..7: a byte per IRQ, word access only on the Cortex-M0 (CMSIS core_cm0.h NVIC_SetPriority does the same) */
#define NVIC_IPR(n)         (*(volatile uint32_t *)(0xE000E400u + 4u * (n)))
#define PRIO_LOWEST         0xC0u       /* __NVIC_PRIO_BITS 2 (CH579SFR.h): the top two bits of the byte, 3 the lowest */

#define RESET_WAIT_MS       10u
#define ID_TRIES            5u
#define ID_RETRY_MS         10u
#define CC_SETTLE_MS        2u          /* at least 1 ms of the measure block on one CC before BC_LVL is read */
#define CC_RETRY_MS         100u
#define BC_POLL_MS          1000u       /* no PD: the taken CC's BC_LVL read again, a source without PD may change its Rp */
#if defined(BOARD_STATION)
#define CC_TRIES            10u         /* the iron's search never gives up */
#endif
#define WAIT_CAPS_MS        620u        /* tTypeCSinkWaitCap, its longest */
#define SENDER_RESPONSE_MS  30u         /* tSenderResponse, its longest, from the GoodCRC */
#define PS_TRANSITION_MS    550u        /* tPSTransition, its longest */
#define SINK_REQUEST_MS     100u        /* tSinkRequest: the Request again after Wait */
#define TX_TIMEOUT_MS       10u         /* 4 tries of tTransmit 195 us + tReceive 1.1 ms take ~5 ms */
#define TX_SENDS            2u          /* sends of one message stopped by collisions */
#define HV_FAILS_MAX        2u
#define TICK_CLK            (F_SYS_HZ / 1000u)

#define PDTEST_PERIOD_MS    5000u
#define HV_OFF_TEST         0x02u       /* PDTEST: on the station the 5 V half of the cycle, on the iron a step of the test */
#if defined(BOARD_STATION)
#define HV_OFF_DOCK         0x01u       /* pd_hv_block() */
#define HV_OFF_RAMP         0x04u       /* pd_dock_low(): not one of the blocks pd_status_get() reports */
#else
#define HV_OFF_NODE         0x01u       /* pd_hv_hold(): the node may reach where 9-12 V must not go */
#endif

enum state {
    S_OFF,                  /* the chip did not answer: no PD until the reset, the timer not started */
    S_CC,                   /* measuring CC1 and CC2; on the iron also while there is no Rp on either */
    S_WAIT_CAPS,
    S_REQUEST,              /* the Request on its way, until I_TXSENT */
    S_WAIT_ACCEPT,
    S_WAIT_PS_RDY,
    S_READY,
    S_SOFT_RESET,           /* our Soft_Reset on its way */
    S_SOFT_RESET_ACCEPT,    /* ... sent, its Accept awaited */
    S_NO_PD,                /* no contract known; late caps and a source's Soft_Reset still taken */
};

enum tx_kind { TX_REQUEST, TX_SOFT_RESET, TX_REPLY };

enum event_code {
    EV_CC,                  /* a: BC_LVL of CC1, b: of CC2, c: the CC taken */
    EV_NO_RP,
    EV_CAPS,                /* a: the revision's major number, b: the PDO count; EV_CAPS_PDOS follow */
    EV_CAPS_PDOS,           /* up to three PDOs, in order */
    EV_REQUEST,             /* a: position << 16 | mV, b: mA, c: ms since the caps */
    EV_ACCEPT,
    EV_REJECT,
    EV_WAIT,
    EV_CONTRACT,            /* a: mV << 16 | mA, b: ms since the Request's GoodCRC, c: the longest service, us */
    EV_NO_CAPS,
    EV_SOFT_RESET_FAILED,
    EV_TIMEOUT,             /* a: 0 Accept, 1 PS_RDY */
    EV_NOT_SENT,            /* the Request got no GoodCRC */
    EV_SOURCE_SOFT_RESET,
    EV_HARD_RESET,
    EV_SINK_CAPS,
    EV_REJECTED,            /* a: the type */
    EV_UNEXPECTED,          /* a: the type, b: 1 for a data message */
    EV_BAD_CRC,
    EV_DUPLICATE,           /* a: the MessageID */
    EV_GOODCRC_ID,          /* a: the GoodCRC's MessageID, b: the one of our last message */
    EV_BC_ZERO,             /* a: the CC taken; without PD its BC_LVL read 0, the search again */
};

#define EVENTS              16u

static volatile struct event {
    uint8_t code;
    uint32_t a, b, c;
} events[EVENTS];
static volatile uint32_t ev_head;       /* the interrupt's, moved after the entry is written */
static volatile uint32_t ev_tail;       /* pd_poll()'s */
static volatile uint32_t ev_lost;       /* events the full ring could not take */

/* Shared with the main loop: the interrupt writes all of them but hv_off, which only the main loop writes. */
static volatile uint8_t state = S_OFF;
#if defined(BOARD_STATION)
static volatile bool transition;        /* a voltage change runs: the dock is not switched on until it is over */
#endif
static volatile uint32_t contract_mv, contract_ma, budget_ma;
static volatile uint8_t hv_off;         /* HV_OFF_*; on the iron HV_OFF_NODE, in its PDTEST also HV_OFF_TEST */
#if !defined(BOARD_STATION) && defined(PDTEST)
static volatile uint32_t test_mv = PD_SAFE_MV;  /* PDTEST: the ceiling of the iron's choice, stepped by pd_poll() */
#endif
static bool no_rp;                      /* neither CC had an Rp: S_NO_PD on the station, S_CC on the iron */
static uint8_t cc_taken, cc_taken_bc;   /* the CC taken, 0 none yet, and its BC_LVL */
static uint8_t caps_rev;                /* the major PD revision of the caps kept, 0 none */
static uint32_t longest_all_us;         /* the longest service since the start; longest_us restarts at each contract */
static volatile uint32_t now_ms;        /* the interrupt's clock */

/* The interrupt's own. */
static uint32_t last_cvr, clk;          /* SYST_CVR at the last count, SysTick cycles not yet counted into now_ms */
static bool timer_on;
static uint32_t timer_at;
static uint8_t cc_step, cc_bc1;
#if defined(BOARD_STATION)
static uint8_t cc_tries;                /* searches that found no Rp */
#endif
static uint8_t tx_id;                   /* the MessageID of our next message */
static int rx_id = -1;                  /* the MessageID last received, -1 none */
static struct {
    bool pending;                       /* sent, no outcome yet */
    uint8_t kind;                       /* enum tx_kind */
    uint16_t header;
    uint32_t obj[PD_SINK_PDOS];
    uint8_t sends;
    uint32_t at;                        /* failed if no outcome by then */
    uint32_t seq;                       /* counts the messages, to tell a collision of this one from one of the last */
} tx;
/* The interrupt's; the main loop copies them with interrupts off (pd_status_get(), pd_source_hv()). */
static uint32_t caps[PD_MAX_PDO];
static unsigned caps_count;
static uint32_t caps_ms;
static unsigned rejected;               /* the position Reject answered since the caps, 0 none */
static struct pd_choice req;            /* the one asked for */
static uint32_t req_ms;                 /* its GoodCRC */
static unsigned contract_pos;           /* 0: no contract known */
static bool soft_reset_done;            /* our Soft_Reset went out since the last caps */
static uint8_t hv_fails;
static uint8_t hv_seen;                 /* hv_off as the last choice saw it */
static uint32_t longest_us;

static void soft_reset_start(void);

static bool reached(uint32_t at)
{
    return (int32_t)(now_ms - at) >= 0;
}

/* now_ms from SysTick: the interrupt comes every 1 ms, far closer than the 100 ms SysTick period. */
static void clock_update(void)
{
    clk += systick_elapsed(&last_cvr);
    while (clk >= TICK_CLK) {
        clk -= TICK_CLK;
        now_ms++;
    }
}

/* The state machine's one timer, from now: an I2C transfer before it may have taken milliseconds. */
static void timer(uint32_t ms)
{
    clock_update();
    timer_on = true;
    timer_at = now_ms + ms;
}

static bool wr(uint8_t reg, uint8_t value)
{
    return i2c_write(PD_BUS, FUSB_ADDR, reg, value);
}

static bool rd(uint8_t reg, uint8_t *buf, unsigned len)
{
    return i2c_read(PD_BUS, FUSB_ADDR, reg, buf, len);
}

static void event(uint8_t code, uint32_t a, uint32_t b, uint32_t c)
{
    uint32_t head = ev_head;
    volatile struct event *e;

    if (head - ev_tail >= EVENTS) {
        ev_lost++;
        return;
    }
    e = &events[head % EVENTS];
    e->code = code;
    e->a = a;
    e->b = b;
    e->c = c;
    ev_head = head + 1u;
}

/* The message in tx into the transmit FIFO, after a flush, in one write; a NACK shows as the 10 ms timeout. */
static void tx_write(void)
{
    uint8_t buf[PD_TX_MAX];
    unsigned n = pd_tx_bytes(buf, tx.header, tx.obj);

    tx.sends++;
    (void)wr(REG_CONTROL0, CONTROL0_TX_FLUSH);
    (void)i2c_write_buf(PD_BUS, FUSB_ADDR, REG_FIFO, buf, n);
    clock_update();
    tx.pending = true;
    tx.at = now_ms + TX_TIMEOUT_MS;
}

/* A new message with our next MessageID; it replaces one still in flight. */
static void tx_send(uint8_t kind, unsigned type, unsigned ndo, const uint32_t *obj)
{
    tx.kind = kind;
    tx.header = pd_header(type, ndo, tx_id);
    for (unsigned i = 0; i < ndo; i++) {
        tx.obj[i] = obj[i];
    }
    tx.sends = 0;
    tx.seq++;
    tx_write();
}

/* No PD from now on, the contract and the caps not known; code says why. */
static void no_pd(uint8_t code)
{
    state = S_NO_PD;
    no_rp = code == EV_NO_RP;
    caps_count = 0;
    caps_rev = 0;
    timer_on = false;
    if (cc_taken != 0) {
        timer(BC_POLL_MS);              /* a source without PD: its BC_LVL followed (on_timeout()) */
    }
#if defined(BOARD_STATION)
    transition = false;                /* no PS_RDY is coming: the dock may power again (the iron sees no word) */
#endif
    contract_pos = 0;
    contract_mv = contract_ma = budget_ma = 0;
    event(code, 0, 0, 0);
}

/*
 * The message in flight is over: sent (its GoodCRC came) or failed. counted: its MessageID is used up, after I_TXSENT,
 * I_RETRYFAIL or the timeout, not after collisions.
 */
static void tx_over(bool sent, bool counted)
{
    tx.pending = false;
    if (counted) {
        tx_id = (uint8_t)((tx_id + 1u) & 7u);
    }
    if (tx.kind == TX_REQUEST) {
        if (sent) {
            req_ms = now_ms;
            state = S_WAIT_ACCEPT;
            timer(SENDER_RESPONSE_MS);
        } else {
            event(EV_NOT_SENT, 0, 0, 0);
            soft_reset_start();
        }
    } else if (tx.kind == TX_SOFT_RESET) {
        if (sent) {
            state = S_SOFT_RESET_ACCEPT;
            timer(SENDER_RESPONSE_MS);
        } else {
            no_pd(EV_SOFT_RESET_FAILED);
        }
    }
}

/* The voltages above 5 V are barred while hv_off is set and after two failed transitions. */
static bool hv_barred(void)
{
    return hv_off != 0 || hv_fails >= HV_FAILS_MAX;
}

/*
 * The station: the rule (pd_choose()) on the caps kept, with the voltages above 5 V barred as hv_barred() says. The iron:
 * the rule by power (pd_choose_power(), at most PD_HV_MAX_MV), with the voltages above 5 V barred as hv_barred() says
 * (the latch, and HV_OFF_NODE, pd_hv_hold()); in
 * its PDTEST build the rule of the station under the test's step (test_mv), 5 V for the first contract after a
 * (re)connection and after two failed transitions.
 */
static void choose(struct pd_choice *c)
{
#if defined(BOARD_STATION)
    pd_choose(caps, caps_count, hv_barred() ? PD_SAFE_MV : PD_HV_MAX_MV, rejected, c);
#elif defined(PDTEST)
    /* the first contract after a (re)connection at 5 V: charge.c drops the dock only within ~1.3 s of the CC */
    pd_choose(caps, caps_count, hv_fails >= HV_FAILS_MAX || contract_pos == 0 ? PD_SAFE_MV : test_mv, rejected, c);
#else
    pd_choose_power(caps, caps_count, hv_barred() ? PD_SAFE_MV : PD_HV_MAX_MV, rejected, c);
#endif
}

/* Asks for c: on the station a voltage change keeps the dock from being switched on until it is over. */
static void request_start(const struct pd_choice *c)
{
    uint32_t rdo = pd_rdo(c->pos, c->ma);

    hv_seen = hv_off;
#if defined(BOARD_STATION)
    if (c->mv != contract_mv) {
        transition = true;
    }
#endif
    req.pos = c->pos;
    req.mv = c->mv;
    req.ma = c->ma;
    state = S_REQUEST;
    timer_on = false;
    tx_send(TX_REQUEST, PD_DATA_REQUEST, 1, &rdo);
    /* caps_ms is the tick that found the caps; now_ms is past the Request's write into the FIFO */
    event(EV_REQUEST, (uint32_t)c->pos << 16 | c->mv, c->ma, now_ms - caps_ms);
}

/* In Ready: the choice again (hv_off changed, or the time after Wait has come); a Request if it is not the contract. */
static void ready_check(void)
{
    struct pd_choice c;

    hv_seen = hv_off;
    if (timer_on) {
        return;                         /* the Request after Wait goes when its time comes */
    }
    choose(&c);
    if (c.pos != 0 && (c.pos != contract_pos || c.ma != contract_ma)) {
        request_start(&c);
    }
}

/* Our Soft_Reset: the MessageIDs from 0, sent with 0. */
static void soft_reset_start(void)
{
    tx_id = 0;
    rx_id = -1;
    soft_reset_done = true;
    state = S_SOFT_RESET;
    timer_on = false;
    tx_send(TX_SOFT_RESET, PD_CTRL_SOFT_RESET, 0, 0);
}

/* The source's Soft_Reset: the MessageIDs from 0, Accept, the caps awaited; the voltage stays, so does the dock. */
static void source_soft_reset(void)
{
    tx_id = 0;
    rx_id = -1;
    event(EV_SOURCE_SOFT_RESET, 0, 0, 0);
    state = S_WAIT_CAPS;
    timer(WAIT_CAPS_MS);
    tx_send(TX_REPLY, PD_CTRL_ACCEPT, 0, 0);
}

/* Hard Reset signalling received: the dock off, the PD logic and both FIFOs reset, no contract. VBUS goes to 0 V next. */
static void hard_reset(void)
{
#if defined(BOARD_STATION)
    (void)dock_station_pd_cut();
#endif
    (void)wr(REG_RESET, RESET_PD_RESET);
    (void)wr(REG_CONTROL0, CONTROL0_TX_FLUSH);
    (void)wr(REG_CONTROL1, CONTROL1_RX_FLUSH);
    tx.pending = false;
    tx_id = 0;
    rx_id = -1;
    soft_reset_done = false;
    contract_pos = 0;
    contract_mv = contract_ma = budget_ma = 0;
    event(EV_HARD_RESET, 0, 0, 0);
    state = S_WAIT_CAPS;
    timer(WAIT_CAPS_MS);
}

static void rx_data(uint16_t header, unsigned type, unsigned ndo, const uint32_t *obj)
{
    struct pd_choice c;

    if (type == PD_DATA_SOURCE_CAP && (state == S_WAIT_CAPS || state == S_READY || state == S_NO_PD)) {
        for (unsigned i = 0; i < ndo; i++) {
            caps[i] = obj[i];
        }
        caps_count = ndo;
        caps_rev = (uint8_t)(pd_hdr_rev(header) + 1u);
        caps_ms = now_ms;
        rejected = 0;
        soft_reset_done = false;
        event(EV_CAPS, pd_hdr_rev(header) + 1u, ndo, 0);
        for (unsigned i = 0; i < ndo; i += 3u) {
            event(EV_CAPS_PDOS, caps[i], i + 1u < ndo ? caps[i + 1u] : 0, i + 2u < ndo ? caps[i + 2u] : 0);
        }
        choose(&c);
        request_start(&c);
    } else if (type != PD_DATA_BIST && type != PD_DATA_VENDOR_DEFINED) {
        event(EV_UNEXPECTED, type, 1, 0);
    }
}

static void rx_control(unsigned type)
{
    switch (type) {
    case PD_CTRL_ACCEPT:
        if (state == S_WAIT_ACCEPT) {
            event(EV_ACCEPT, 0, 0, 0);
            state = S_WAIT_PS_RDY;
            timer(PS_TRANSITION_MS);
            return;
        }
        if (state == S_SOFT_RESET_ACCEPT) {
            state = S_WAIT_CAPS;
            timer(WAIT_CAPS_MS);
            return;
        }
        break;
    case PD_CTRL_REJECT:
    case PD_CTRL_WAIT:
        if (state == S_WAIT_ACCEPT) {
            event(type == PD_CTRL_REJECT ? EV_REJECT : EV_WAIT, 0, 0, 0);
#if defined(BOARD_STATION)
            transition = false;         /* the source keeps its voltage */
#endif
            if (contract_pos == 0) {
                state = S_WAIT_CAPS;
                timer(WAIT_CAPS_MS);
            } else if (type == PD_CTRL_REJECT) {
                rejected = req.pos;
                state = S_READY;
                timer_on = false;
            } else {
                state = S_READY;
                timer(SINK_REQUEST_MS);
            }
            return;
        }
        break;
    case PD_CTRL_PS_RDY:
        if (state == S_WAIT_PS_RDY) {
            contract_pos = req.pos;
            contract_mv = req.mv;
            contract_ma = req.ma;
            budget_ma = pd_budget_of(req.ma);
#if defined(BOARD_STATION)
            transition = false;
#endif
            state = S_READY;
            timer_on = false;
            event(EV_CONTRACT, req.mv << 16 | req.ma, now_ms - req_ms, longest_us);
            longest_us = 0;
            return;
        }
        break;
    case PD_CTRL_GET_SINK_CAP:
        if (state == S_READY) {
            tx_send(TX_REPLY, PD_DATA_SINK_CAP, PD_SINK_PDOS, pd_sink_pdos);
            event(EV_SINK_CAPS, 0, 0, 0);
            return;
        }
        break;
    case PD_CTRL_GOTOMIN:
    case PD_CTRL_GET_SOURCE_CAP:
    case PD_CTRL_DR_SWAP:
    case PD_CTRL_PR_SWAP:
    case PD_CTRL_VCONN_SWAP:
        if (state == S_READY) {
            tx_send(TX_REPLY, PD_CTRL_REJECT, 0, 0);
            event(EV_REJECTED, type, 0, 0);
            return;
        }
        break;
    case PD_CTRL_PING:
        return;
    default:
        break;
    }
    event(EV_UNEXPECTED, type, 0, 0);
}

/*
 * One packet out of the receive FIFO: token, header, objects, CRC; read whole whatever it is. false if the I2C failed:
 * the drain stops there, the next service goes on.
 */
static bool rx_packet(void)
{
    uint8_t p[3u + 4u * PD_MAX_PDO + 4u];
    uint32_t obj[PD_MAX_PDO];
    uint16_t header;
    unsigned ndo, type, id;

    if (!rd(REG_FIFO, p, 3)) {
        return false;
    }
    header = (uint16_t)(p[1] | p[2] << 8);
    ndo = pd_hdr_ndo(header);
    if (!rd(REG_FIFO, &p[3], 4u * ndo + 4u)) {
        return false;
    }
    if ((p[0] & TOKEN_SOP_MASK) != TOKEN_SOP) {
        return true;
    }
    if (!pd_crc_ok(&p[1], 2u + 4u * ndo + 4u)) {
        event(EV_BAD_CRC, 0, 0, 0);
        return true;
    }
    if (pd_hdr_extended(header)) {
        return true;
    }
    type = pd_hdr_type(header);
    id = pd_hdr_id(header);
    if (ndo == 0 && type == PD_CTRL_GOODCRC) {
        if (id != pd_hdr_id(tx.header)) {
            event(EV_GOODCRC_ID, id, pd_hdr_id(tx.header), 0);
        }
        return true;
    }
    if (ndo == 0 && type == PD_CTRL_SOFT_RESET) {
        source_soft_reset();
        return true;
    }
    if ((int)id == rx_id) {
        event(EV_DUPLICATE, id, 0, 0);
        return true;
    }
    rx_id = (int)id;
    for (unsigned i = 0; i < ndo; i++) {
        obj[i] = pd_get32(&p[3u + 4u * i]);
    }
    if (ndo != 0) {
        rx_data(header, type, ndo, obj);
    } else {
        rx_control(type);
    }
    return true;
}

/* The CC search, one step per timer: CC1 measured, CC2 measured, the higher BC_LVL from 1 up taken. */
static void cc_step_run(void)
{
    uint8_t status0 = 0;
    uint8_t block[BLOCK_LEN];
    unsigned bc2, cc;

    if (cc_step == 0) {
        (void)wr(REG_SWITCHES0, SWITCHES0_CC1);
        cc_step = 1;
        timer(CC_SETTLE_MS);
        return;
    }
    (void)rd(REG_STATUS0, &status0, 1);
    if (cc_step == 1) {
        cc_bc1 = status0 & STATUS0_BC_LVL;
        (void)wr(REG_SWITCHES0, SWITCHES0_CC2);
        cc_step = 2;
        timer(CC_SETTLE_MS);
        return;
    }
    bc2 = status0 & STATUS0_BC_LVL;
    cc_step = 0;
    if (cc_bc1 == 0 && bc2 == 0) {
#if defined(BOARD_STATION)
        if (++cc_tries >= CC_TRIES) {
            no_pd(EV_NO_RP);
            return;
        }
#else
        if (!no_rp) {
            event(EV_NO_RP, 0, 0, 0);   /* once while the search goes on */
        }
        no_rp = true;
#endif
        timer(CC_RETRY_MS);
        return;
    }
    no_rp = false;
    cc = bc2 > cc_bc1 ? 2u : 1u;
    cc_taken = (uint8_t)cc;
    cc_taken_bc = (uint8_t)(cc == 1u ? cc_bc1 : bc2);
    (void)wr(REG_SWITCHES0, cc == 1u ? SWITCHES0_CC1 : SWITCHES0_CC2);
    (void)wr(REG_CONTROL0, CONTROL0_TX_FLUSH);
    (void)wr(REG_CONTROL1, CONTROL1_RX_FLUSH);
    (void)wr(REG_RESET, RESET_PD_RESET);
    (void)rd(REG_STATUS0A, block, BLOCK_LEN);   /* the old interrupts cleared */
    /* AUTO_CRC last: a message acknowledged before the flushes and the clear above would be lost unanswered */
    (void)wr(REG_SWITCHES1, cc == 1u ? SWITCHES1_CC1 : SWITCHES1_CC2);
    event(EV_CC, cc_bc1, bc2, cc);
    tx_id = 0;
    rx_id = -1;
    state = S_WAIT_CAPS;
    timer(WAIT_CAPS_MS);
}

#if !defined(BOARD_STATION)
/* Everything known of the source forgotten, the CC search from the next tick; the interrupt's or under irq_save. */
static void search_again(void)
{
    state = S_CC;
    cc_step = 0;
    cc_taken = cc_taken_bc = 0;
    caps_rev = 0;
    caps_count = 0;
    rejected = 0;
    req.pos = 0;
    req.mv = req.ma = 0;
    contract_pos = 0;
    contract_mv = contract_ma = budget_ma = 0;
    soft_reset_done = false;
    hv_fails = 0;
    no_rp = false;
    tx.pending = false;
    tx_id = 0;
    rx_id = -1;
    timer_on = true;
    timer_at = now_ms;
}
#endif

static void on_timeout(void)
{
    timer_on = false;
    switch (state) {
    case S_CC:
        cc_step_run();
        break;
    case S_WAIT_CAPS:
        if (soft_reset_done) {
            no_pd(EV_SOFT_RESET_FAILED);
        } else {
            event(EV_NO_CAPS, 0, 0, 0);
            soft_reset_start();
        }
        break;
    case S_WAIT_ACCEPT:
        event(EV_TIMEOUT, 0, 0, 0);
        soft_reset_start();
        break;
    case S_WAIT_PS_RDY:
        event(EV_TIMEOUT, 1, 0, 0);
        if (req.mv > PD_SAFE_MV) {
            hv_fails++;
        }
        soft_reset_start();
        break;
    case S_SOFT_RESET_ACCEPT:
        no_pd(EV_SOFT_RESET_FAILED);
        break;
    case S_READY:
        ready_check();
        break;
    case S_NO_PD: {
        uint8_t status0;

        if (rd(REG_STATUS0, &status0, 1)) {
            cc_taken_bc = status0 & STATUS0_BC_LVL;
#if !defined(BOARD_STATION)
            if (cc_taken_bc == 0) {
                event(EV_BC_ZERO, cc_taken, 0, 0);
                search_again();         /* no Rp on the taken CC: the plug turned over, or the source gone */
                break;
            }
#endif
        }
        timer(BC_POLL_MS);
        break;
    }
    default:
        break;
    }
}

static void service(bool int_low)
{
    uint8_t block[BLOCK_LEN];
    uint32_t seq = tx.seq;

    if (int_low && state != S_CC && rd(REG_STATUS0A, block, BLOCK_LEN)) {
        uint8_t status1 = block[BLOCK_STATUS1];

        if (block[BLOCK_INTERRUPTA] & INTA_HARDRST) {
            hard_reset();
            return;
        }
        if (tx.pending && (block[BLOCK_INTERRUPTA] & (INTA_TXSENT | INTA_RETRYFAIL))) {
            tx_over((block[BLOCK_INTERRUPTA] & INTA_TXSENT) != 0, true);
        }
        while (!(status1 & STATUS1_RX_EMPTY)) {
            if (!rx_packet() || !rd(REG_STATUS1, &status1, 1)) {
                break;
            }
        }
        if ((block[BLOCK_INTERRUPT] & INT_COLLISION) && tx.pending && tx.seq == seq) {
            if (tx.sends < TX_SENDS) {
                tx_write();
            } else {
                tx_over(false, false);
            }
        }
    }
    if (tx.pending && reached(tx.at)) {
        tx_over(false, true);
    }
    if (timer_on && reached(timer_at)) {
        on_timeout();
    }
    if (state == S_READY && hv_off != hv_seen) {
        ready_check();
    }
}

void PD_IRQ_HANDLER(void)
{
    uint32_t start = SYST_CVR;
    bool int_low;

    PD_TMR_INT_FLAG = RB_TMR_IF_CYC_END;
    clock_update();
    int_low = !(R32_PB_PIN & PIN_INT_N);
    if (int_low || (timer_on && reached(timer_at)) || (tx.pending && reached(tx.at))
        || (state == S_READY && hv_off != hv_seen)) {
        uint32_t end, us;

        service(int_low);
        end = SYST_CVR;
        us = (start >= end ? start - end : start + SYST_RVR + 1u - end) / (F_SYS_HZ / 1000000u);
        if (us > longest_us) {
            longest_us = us;
        }
        if (us > longest_all_us) {
            longest_all_us = us;
        }
    }
}

void pd_init(void)
{
    uint8_t id = 0;
    bool ok = false;

    R32_PB_DIR &= ~PIN_INT_N;
    R32_PB_PD_DRV &= ~PIN_INT_N;        /* on an input it is the pull-down */
    R32_PB_PU |= PIN_INT_N;
    i2c_init(PD_BUS);
    (void)wr(REG_RESET, RESET_SW_RES);
    spin_ms(RESET_WAIT_MS);
    for (unsigned n = 0; n < ID_TRIES && !ok; n++) {
        ok = rd(REG_DEVICE_ID, &id, 1) && id != 0x00 && id != 0xFF;
        if (!ok) {
            spin_ms(ID_RETRY_MS);
        }
    }
    if (ok) {
        log_printf("pd: chip id 0x%02x\n", id);
        ok = wr(REG_POWER, POWER_ALL) && wr(REG_CONTROL3, CONTROL3_RETRIES) && wr(REG_MASK, MASK_OPEN)
             && wr(REG_MASKA, MASKA_OPEN) && wr(REG_MASKB, MASKB_OPEN) && wr(REG_CONTROL0, CONTROL0_INT_ON);
    }
    if (!ok) {
        log_printf("pd: chip does not answer, no PD\n");
        state = S_OFF;
        return;
    }
    state = S_CC;
}

void pd_start(void)
{
    if (state == S_OFF) {
        return;
    }
    last_cvr = SYST_CVR;
    timer_on = true;                    /* the first CC step on the first tick */
    timer_at = now_ms;
    PD_TMR_CTRL_MOD = RB_TMR_ALL_CLEAR;
    PD_TMR_CNT_END = TICK_CLK;
    PD_TMR_INT_FLAG = RB_TMR_IF_CYC_END;
    PD_TMR_INTER_EN = RB_TMR_IE_CYC_END;
    PD_TMR_CTRL_MOD = RB_TMR_COUNT_EN;      /* timer mode, counts up to CNT_END and over again; no RB_TMR_OUT_EN */
    NVIC_IPR(PD_IRQn / 4u) = (NVIC_IPR(PD_IRQn / 4u) & ~(0xFFu << 8u * (PD_IRQn % 4u)))
                           | PRIO_LOWEST << 8u * (PD_IRQn % 4u);
    NVIC_ICPR = 1u << PD_IRQn;
    NVIC_ISER = 1u << PD_IRQn;
}

/* One source PDO of the caps line: fixed ones with their voltage and current, the others by kind. */
static void log_pdo(unsigned pos, uint32_t pdo, bool more)
{
    static const char *const kind[] = { "fixed", "battery", "variable", "pps" };

    if (pd_pdo_kind(pdo) == PD_PDO_FIXED) {
        log_printf(" %u %lumV %lumA%s", pos, pd_pdo_mv(pdo), pd_pdo_ma(pdo), more ? "," : "");
    } else {
        log_printf(" %u %s%s", pos, kind[pd_pdo_kind(pdo)], more ? "," : "");
    }
}

static void log_event(const volatile struct event *e)
{
    static unsigned caps_left, caps_pos;
    uint32_t a = e->a, b = e->b, c = e->c;

    if (caps_left != 0 && e->code != EV_CAPS_PDOS) {
        log_printf(" ...\n");               /* the rest of the caps was lost */
        caps_left = 0;
    }
    switch (e->code) {
    case EV_CC:
        log_printf("pd: cc1 bc_lvl %lu cc2 bc_lvl %lu, cc%lu\n", a, b, c);
        break;
    case EV_NO_RP:
#if defined(BOARD_STATION)
        log_printf("pd: no Rp on CC, no PD\n");
#else
        log_printf("pd: no Rp on CC, searching\n");
#endif
        break;
    case EV_BC_ZERO:
        log_printf("pd: cc%lu bc_lvl 0 without PD, searching again\n", a);
        break;
    case EV_CAPS:
        log_printf("pd: caps rev %lu.0:", a);
        caps_left = b;
        caps_pos = 0;
        if (caps_left == 0) {
            log_printf("\n");
        }
        break;
    case EV_CAPS_PDOS: {
        uint32_t pdo[3] = { a, b, c };

        for (unsigned i = 0; i < 3u && caps_left != 0; i++) {
            caps_left--;
            log_pdo(++caps_pos, pdo[i], caps_left != 0);
        }
        if (caps_left == 0) {
            log_printf("\n");
        }
        break;
    }
    case EV_REQUEST:
        log_printf("pd: request %lu %lumV %lumA, %lums after the caps\n", a >> 16, a & 0xFFFFu, b, c);
        break;
    case EV_ACCEPT:
        log_printf("pd: accept\n");
        break;
    case EV_REJECT:
        log_printf("pd: reject\n");
        break;
    case EV_WAIT:
        log_printf("pd: wait\n");
        break;
    case EV_CONTRACT:
        log_printf("pd: contract %lumV %lumA after %lums, dock budget %lumA, longest service %luus\n", a >> 16,
                   a & 0xFFFFu, b, pd_budget_of(a & 0xFFFFu), c);
        break;
    case EV_NO_CAPS:
        log_printf("pd: no caps in %u ms, soft reset\n", WAIT_CAPS_MS);
        break;
    case EV_SOFT_RESET_FAILED:
        log_printf("pd: soft reset failed, no PD\n");
        break;
    case EV_TIMEOUT:
        log_printf("pd: %s timeout, soft reset\n", a == 0 ? "accept" : "ps_rdy");
        break;
    case EV_NOT_SENT:
        log_printf("pd: request not sent, soft reset\n");
        break;
    case EV_SOURCE_SOFT_RESET:
        log_printf("pd: source soft reset\n");
        break;
    case EV_HARD_RESET:
        log_printf("pd: hard reset received\n");
        break;
    case EV_SINK_CAPS:
        log_printf("pd: sink caps sent\n");
        break;
    case EV_REJECTED:
        log_printf("pd: rejected type %lu\n", a);
        break;
    case EV_UNEXPECTED:
        if (b != 0) {
            log_printf("pd: unexpected data type %lu\n", a);
        } else {
            log_printf("pd: unexpected type %lu\n", a);
        }
        break;
    case EV_BAD_CRC:
        log_printf("pd: bad crc\n");
        break;
    case EV_DUPLICATE:
        log_printf("pd: duplicate id %lu\n", a);
        break;
    case EV_GOODCRC_ID:
        log_printf("pd: goodcrc id %lu, sent %lu\n", a, b);
        break;
    default:
        break;
    }
}

void pd_poll(void)
{
    static bool ipr_logged;
    static uint32_t lost_seen;
    uint32_t lost;

    if (!ipr_logged) {
        ipr_logged = true;
        log_printf("pd: nvic ipr 0x%08lx 0x%08lx 0x%08lx 0x%08lx 0x%08lx\n", NVIC_IPR(0), NVIC_IPR(1), NVIC_IPR(2),
                   NVIC_IPR(3), NVIC_IPR(4));
    }
    while (ev_tail != ev_head) {
        log_event(&events[ev_tail % EVENTS]);
        ev_tail = ev_tail + 1u;
    }
    lost = ev_lost;
    if (lost != lost_seen) {
        log_printf("pd: %lu events lost\n", lost - lost_seen);
        lost_seen = lost;
    }
#if defined(BOARD_STATION)
    {
        static uint32_t sent_mv, sent_budget;
        uint32_t mv = contract_mv;
        uint32_t budget = budget_ma;

        if (mv != sent_mv || budget != sent_budget) {
            sent_mv = mv;
            sent_budget = budget;
            (void)ble_station_send_dock();  /* at the next link it goes anyway */
        }
    }
#if defined(PDTEST)
    {
        static uint32_t test_at;

        if (dock_station_iron_in()) {
            hv_off = (uint8_t)(hv_off & ~HV_OFF_TEST);
            test_at = now_ms + PDTEST_PERIOD_MS;
        } else if (state != S_READY) {
            test_at = now_ms + PDTEST_PERIOD_MS;
        } else if ((int32_t)(now_ms - test_at) >= 0) {
            hv_off = (uint8_t)(hv_off ^ HV_OFF_TEST);
            test_at = now_ms + PDTEST_PERIOD_MS;
        }
    }
#endif
#elif defined(PDTEST)
    {
        /* The iron's test: in Ready the ceiling of the choice (the station's rule) steps 9 V, 12 V, 5 V every period. */
        static const uint16_t steps[] = { 9000u, 12000u, PD_SAFE_MV };
        static uint32_t test_at;
        static unsigned step;

        if (state != S_READY) {
            test_at = now_ms + PDTEST_PERIOD_MS;
        } else if ((int32_t)(now_ms - test_at) >= 0) {
            test_mv = steps[step];
            step = (step + 1u) % (sizeof(steps) / sizeof(steps[0]));
            hv_off = (uint8_t)(hv_off ^ HV_OFF_TEST);   /* the interrupt's ready_check() chooses again */
            test_at = now_ms + PDTEST_PERIOD_MS;
        }
    }
#endif
}

#if defined(BOARD_STATION)
bool pd_dock_may_power(void)
{
    uint8_t s = state;

    return s == S_OFF || ((s == S_READY || s == S_NO_PD) && !transition && contract_mv <= PD_SAFE_MV);
}

bool pd_dock_hv(void)
{
    uint32_t primask = irq_save();
    bool hv = contract_mv > PD_SAFE_MV || (transition && req.mv > PD_SAFE_MV);

    irq_restore(primask);
    return hv;
}
#endif

uint32_t pd_contract_mv(void)
{
    return contract_mv;
}

uint32_t pd_contract_ma(void)
{
    return contract_ma;
}

uint32_t pd_budget_ma(void)
{
    return budget_ma;
}

void pd_status_get(struct pd_status *out)
{
    uint32_t primask = irq_save();
    uint8_t s = state;

    switch (s) {
    case S_OFF:
        out->state = PD_ST_NO_CHIP;
        break;
    case S_CC:
        out->state = no_rp ? PD_ST_NO_SOURCE : PD_ST_WAIT_CAPS;
        break;
    case S_WAIT_CAPS:
        out->state = PD_ST_WAIT_CAPS;
        break;
    case S_NO_PD:
        out->state = no_rp ? PD_ST_NO_SOURCE : PD_ST_NO_PD;
        break;
    case S_READY:
        out->state = PD_ST_READY;
        break;
    default:
        out->state = PD_ST_NEGOTIATING;
        break;
    }
    out->cc = cc_taken;
    out->bc_lvl = cc_taken_bc;
    out->rev = caps_rev;
    out->pdo_count = (uint8_t)caps_count;
    for (unsigned i = 0; i < PD_MAX_PDO; i++) {
        out->pdo[i] = caps[i];
    }
    out->req_pos = (uint8_t)req.pos;
    out->req_mv = req.mv;
    out->req_ma = req.ma;
    out->contract_mv = contract_mv;
    out->contract_ma = contract_ma;
    out->budget_ma = budget_ma;
#if defined(BOARD_STATION)
    out->hv_block = (hv_off & ~HV_OFF_RAMP) != 0 || hv_fails >= HV_FAILS_MAX;
#else
    out->hv_block = hv_barred();
#endif
    out->transition = contract_pos != 0 && req.mv != contract_mv
                      && (s == S_REQUEST || s == S_WAIT_ACCEPT || s == S_WAIT_PS_RDY);
    out->longest_us = longest_all_us;
    irq_restore(primask);
}

_Static_assert(TS1C_PDW_PDOS == PD_MAX_PDO, "the PD snapshot's PDO words");

void pd_status_words(const struct pd_status *st, int32_t w[TS1C_PDW_COUNT])
{
    w[TS1C_PDW_STATE] = st->state;
    w[TS1C_PDW_CC] = st->cc;
    w[TS1C_PDW_BC_LVL] = st->bc_lvl;
    w[TS1C_PDW_REV] = st->rev;
    w[TS1C_PDW_PDO_COUNT] = st->pdo_count;
    for (unsigned i = 0; i < TS1C_PDW_PDOS; i++) {
        w[TS1C_PDW_PDO + i] = (int32_t)st->pdo[i];
    }
    w[TS1C_PDW_REQ_MV] = (int32_t)st->req_mv;
    w[TS1C_PDW_REQ_MA] = (int32_t)st->req_ma;
    w[TS1C_PDW_CONTRACT_MV] = (int32_t)st->contract_mv;
    w[TS1C_PDW_CONTRACT_MA] = (int32_t)st->contract_ma;
    w[TS1C_PDW_LONGEST_US] = (int32_t)st->longest_us;
}

/* The caps' PDOs and the latch of two failed transitions, taken with interrupts off, then the rule. */
static bool source_hv(bool (*rule)(const uint32_t *pdo, unsigned count))
{
    uint32_t pdo[PD_MAX_PDO];
    unsigned count;
    bool latched;
    uint32_t primask = irq_save();

    count = caps_count;
    for (unsigned i = 0; i < PD_MAX_PDO; i++) {
        pdo[i] = caps[i];
    }
    latched = hv_fails >= HV_FAILS_MAX;
    irq_restore(primask);
    return !latched && rule(pdo, count);
}

#if defined(BOARD_STATION)
bool pd_source_hv(void)
{
    return source_hv(pd_caps_hv);
}

void pd_hv_block(bool on)
{
    if (on && !(hv_off & HV_OFF_DOCK)) {
        log_printf("pd: overcurrent at %lumV (asked %lumV), 5 V until the iron leaves\n", pd_contract_mv(), req.mv);
    }
    hv_off = on ? (uint8_t)(hv_off | HV_OFF_DOCK) : (uint8_t)(hv_off & ~HV_OFF_DOCK);
}

void pd_dock_low(bool on)
{
    hv_off = on ? (uint8_t)(hv_off | HV_OFF_RAMP) : (uint8_t)(hv_off & ~HV_OFF_RAMP);
}
#else
void pd_hv_hold(bool on)
{
    hv_off = on ? (uint8_t)(hv_off | HV_OFF_NODE) : (uint8_t)(hv_off & ~HV_OFF_NODE);
}

bool pd_source_power_hv(void)
{
    return source_hv(pd_caps_power_hv);
}

/*
 * Everything the state machine knows of the source is forgotten, with interrupts off so that the interrupt cannot run
 * in between, and the search for the CC starts at the interrupt's next tick; the chip is set up again when it finds one.
 */
void pd_vbus_lost(void)
{
    uint32_t primask;

    if (state == S_OFF) {
        return;
    }
    primask = irq_save();
    search_again();
    irq_restore(primask);
}
#endif
