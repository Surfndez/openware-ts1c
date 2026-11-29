/*
 * USB PD messages of the sink of the station and of the iron (pd.c), without the hardware: the message header, the
 * source's power data objects, the choice of one of them, the request and sink capabilities objects, the CRC-32 of a
 * packet and the bytes of a message for the FUSB302B's transmit FIFO. Pure functions, also built on the computer for
 * make pdtest. The layouts are those of USB PD 3.0 V2.0: the header Table 6-1, the source PDOs Table 6-9, the sink PDOs Table
 * 6-14, the request Table 6-18, the CRC section 5.6.2; the FIFO tokens are the FUSB302B datasheet's Table 41.
 */

#ifndef PD_MSG_H
#define PD_MSG_H

#include <stdbool.h>
#include <stdint.h>

#define PD_MAX_PDO          7u          /* data objects of a message, the source PDOs among them (NDO is 3 bits) */
#define PD_HV_MAX_MV        12000u      /* the rule's ceiling: the highest fixed PDO at most this ... */
#define PD_SAFE_MV          5000u       /* ... or, with the higher voltages barred, this one, PDO 1 */
/* the rule by power takes a fixed PDO above PD_SAFE_MV only with this current or more: the iron heats from such a
 * contract, and its budget there, the current less 200 mA, must be at least 1 A (charge.c) */
#define PD_POWER_HV_MIN_MA  1200u
#define PD_REQUEST_MAX_MA   3000u       /* ... with at least this current; the current asked for is at most this */

/* Control messages (no data objects), Table 6-5. */
enum pd_ctrl {
    PD_CTRL_GOODCRC = 1,
    PD_CTRL_GOTOMIN = 2,
    PD_CTRL_ACCEPT = 3,
    PD_CTRL_REJECT = 4,
    PD_CTRL_PING = 5,
    PD_CTRL_PS_RDY = 6,
    PD_CTRL_GET_SOURCE_CAP = 7,
    PD_CTRL_GET_SINK_CAP = 8,
    PD_CTRL_DR_SWAP = 9,
    PD_CTRL_PR_SWAP = 10,
    PD_CTRL_VCONN_SWAP = 11,
    PD_CTRL_WAIT = 12,
    PD_CTRL_SOFT_RESET = 13,
};

/* Data messages (one or more data objects), Table 6-6. */
enum pd_data {
    PD_DATA_SOURCE_CAP = 1,
    PD_DATA_REQUEST = 2,
    PD_DATA_BIST = 3,
    PD_DATA_SINK_CAP = 4,
    PD_DATA_VENDOR_DEFINED = 15,
};

/* The header of a message this sink sends: not extended, port power role sink, revision 2.0, data role UFP. */
uint16_t pd_header(unsigned type, unsigned ndo, unsigned id);

static inline unsigned pd_hdr_type(uint16_t h)
{
    return h & 0x1Fu;
}

/* The specification revision field: 0 is 1.0, 1 is 2.0, 2 is 3.0. */
static inline unsigned pd_hdr_rev(uint16_t h)
{
    return (h >> 6) & 3u;
}

static inline unsigned pd_hdr_id(uint16_t h)
{
    return (h >> 9) & 7u;
}

static inline unsigned pd_hdr_ndo(uint16_t h)
{
    return (h >> 12) & 7u;
}

static inline bool pd_hdr_extended(uint16_t h)
{
    return (h >> 15) != 0;
}

/* The kind of a source PDO, bits 31..30. */
enum pd_pdo_kind { PD_PDO_FIXED, PD_PDO_BATTERY, PD_PDO_VARIABLE, PD_PDO_AUGMENTED };

static inline unsigned pd_pdo_kind(uint32_t pdo)
{
    return pdo >> 30;
}

/* The voltage of a fixed PDO, bits 19..10 in 50 mV. */
static inline uint32_t pd_pdo_mv(uint32_t pdo)
{
    return ((pdo >> 10) & 0x3FFu) * 50u;
}

/* The maximum current of a fixed PDO, bits 9..0 in 10 mA. */
static inline uint32_t pd_pdo_ma(uint32_t pdo)
{
    return (pdo & 0x3FFu) * 10u;
}

/* One PDO chosen: its position 1..count (0: nothing to ask for), its voltage and the current asked for. */
struct pd_choice {
    unsigned pos;
    uint32_t mv;
    uint32_t ma;
};

/*
 * The rule: among the fixed PDOs at most max_mv with at least PD_REQUEST_MAX_MA the highest; if there is none, PDO 1
 * (5 V). The current asked for is min(the PDO's current, PD_REQUEST_MAX_MA). skip is a position not to be chosen (a
 * rejected one), 0 none; PDO 1 skipped with no other one qualifying gives pos 0. Only pdo[0 .. count - 1] is read, and
 * at most PD_MAX_PDO of them.
 */
void pd_choose(const uint32_t *pdo, unsigned count, uint32_t max_mv, unsigned skip, struct pd_choice *out);

/* The rule with PD_HV_MAX_MV would take a fixed PDO above PD_SAFE_MV from these caps. */
bool pd_caps_hv(const uint32_t *pdo, unsigned count);

/*
 * The rule by power (the iron's): among the fixed PDOs at most max_mv the one with the highest voltage x current, the
 * current taken as min(the PDO's, PD_REQUEST_MAX_MA), those above PD_SAFE_MV only with PD_POWER_HV_MIN_MA or more; a tie
 * goes to the lower voltage. skip as in pd_choose(). pos 0
 * when no fixed PDO qualifies. The current asked for is that same min(). Only pdo[0 .. count - 1] is read, and at most
 * PD_MAX_PDO of them.
 */
void pd_choose_power(const uint32_t *pdo, unsigned count, uint32_t max_mv, unsigned skip, struct pd_choice *out);

/* pd_choose_power() with PD_HV_MAX_MV would take a fixed PDO above PD_SAFE_MV from these caps. */
bool pd_caps_power_hv(const uint32_t *pdo, unsigned count);

/*
 * A fixed request (Table 6-18): object position pos, operating and maximum current both ma, no GiveBack, no capability
 * mismatch, USB communications capable and no USB suspend (as the stock station asks), chunked.
 */
uint32_t pd_rdo(unsigned pos, uint32_t ma);

/*
 * The PDOs of the sink's Sink_Capabilities, the fixed voltages the rule may ask for: 5 V 3 A with higher capability
 * and USB communications, 9 V 3 A, 12 V 3 A.
 */
#define PD_SINK_PDOS        3u
extern const uint32_t pd_sink_pdos[PD_SINK_PDOS];

/* The CRC-32 of a packet (5.6.2): the Ethernet / zlib CRC-32, reflected, initial FFFFFFFFh, the remainder inverted. */
uint32_t pd_crc32(const uint8_t *data, unsigned len);

/* A received packet's header and objects (len - 4 bytes) followed by its CRC, low byte first: true if the CRC matches. */
bool pd_crc_ok(const uint8_t *packet, unsigned len);

static inline uint32_t pd_get32(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* The longest message for the transmit FIFO: 4 SOP tokens, PACKSYM, the header, 7 objects, JAM_CRC, EOP, TXOFF, TXON. */
#define PD_TX_MAX           (4u + 1u + 2u + 4u * PD_MAX_PDO + 4u)

/*
 * The bytes of one message for the transmit FIFO (0x43), in one write: SOP1 SOP1 SOP1 SOP2, PACKSYM | (2 + 4 x NDO),
 * the header and the pd_hdr_ndo(header) objects of obj low byte first, JAM_CRC, EOP, TXOFF, TXON. Returns how many.
 */
unsigned pd_tx_bytes(uint8_t out[PD_TX_MAX], uint16_t header, const uint32_t *obj);

#endif
