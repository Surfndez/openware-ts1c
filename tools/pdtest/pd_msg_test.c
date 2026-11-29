/*
 * Host test of fw/app/pd_msg.c (make pdtest): the header built and taken apart, the source PDOs read, the choice of
 * the station's sink and the choice by power of the iron's on the source lists below, whether the caps allow more than
 * 5 V by either rule, the request object and its bytes in the transmit FIFO, the Sink_Capabilities objects, the CRC-32. The expected CRCs are zlib.crc32() of the same bytes, the GoodCRC one also
 * the example of USB PD 3.0 V2.0 Appendix A (packet data 0x0101, CRC 2FC51328h). Prints every failed check, exits 1 if
 * any failed.
 */

#include <stdio.h>

#include "pd_msg.h"

static unsigned checks, failed;

#define CHECK(cond)                                                                 \
    do {                                                                            \
        checks++;                                                                   \
        if (!(cond)) {                                                              \
            failed++;                                                               \
            printf("%s:%d: failed: %s\n", __FILE__, __LINE__, #cond);               \
        }                                                                           \
    } while (0)

#define FIXED(mv, ma)       ((uint32_t)(mv) / 50u << 10 | (uint32_t)(ma) / 10u)
#define SRC_5V_FLAGS        0x2A000000u     /* the flags a source's PDO 1 carries: USB communications, unconstrained, DRD */
#define PPS_3V3_11V_3A      0xC0DC213Cu     /* augmented, PPS 3.3..11 V 3 A; read as a fixed PDO it would be 38.8 V 3.16 A */
#define PPS_3V3_21V_3A      0xC1A4213Cu
#define APDO_LIKE_9V_3A     0xC002D12Cu     /* augmented, with the bits of a fixed 9 V 3 A below */
#define BATTERY_LIKE_9V_3A  0x4002D12Cu
#define VARIABLE_LIKE_9V_3A 0x8002D12Cu

#define COUNT(a)            (sizeof(a) / sizeof((a)[0]))

static void check_choice(const uint32_t *pdo, unsigned count, uint32_t max_mv, unsigned skip, unsigned pos,
                         uint32_t mv, uint32_t ma, int line)
{
    struct pd_choice c;

    pd_choose(pdo, count, max_mv, skip, &c);
    checks++;
    if (c.pos != pos || c.mv != mv || c.ma != ma) {
        failed++;
        printf("%s:%d: chose %u %umV %umA, expected %u %umV %umA\n", __FILE__, line, c.pos, (unsigned)c.mv,
               (unsigned)c.ma, pos, (unsigned)mv, (unsigned)ma);
    }
}

#define CHOICE(pdo, count, max_mv, skip, pos, mv, ma) check_choice(pdo, count, max_mv, skip, pos, mv, ma, __LINE__)

static void check_choice_power(const uint32_t *pdo, unsigned count, uint32_t max_mv, unsigned skip, unsigned pos,
                               uint32_t mv, uint32_t ma, int line)
{
    struct pd_choice c;

    pd_choose_power(pdo, count, max_mv, skip, &c);
    checks++;
    if (c.pos != pos || c.mv != mv || c.ma != ma) {
        failed++;
        printf("%s:%d: chose by power %u %umV %umA, expected %u %umV %umA\n", __FILE__, line, c.pos, (unsigned)c.mv,
               (unsigned)c.ma, pos, (unsigned)mv, (unsigned)ma);
    }
}

#define CHOICE_POWER(pdo, count, max_mv, skip, pos, mv, ma) \
    check_choice_power(pdo, count, max_mv, skip, pos, mv, ma, __LINE__)

static void test_header(void)
{
    uint16_t caps = 0x57A1;         /* Source_Capabilities, 5 objects, id 3, source, revision 3.0, DFP */

    CHECK(pd_header(PD_DATA_REQUEST, 1, 0) == 0x1042);
    CHECK(pd_header(PD_DATA_REQUEST, 1, 5) == (0x1042 | 5u << 9));
    CHECK(pd_header(PD_DATA_REQUEST, 1, 8) == 0x1042);          /* the id is 3 bits */
    CHECK(pd_header(PD_CTRL_ACCEPT, 0, 0) == 0x0043);
    CHECK(pd_header(PD_CTRL_REJECT, 0, 0) == 0x0044);
    CHECK(pd_header(PD_CTRL_SOFT_RESET, 0, 0) == 0x004D);
    CHECK(pd_header(PD_DATA_SINK_CAP, 2, 0) == 0x2044);
    CHECK(pd_header(PD_DATA_SINK_CAP, 2, 7) == (0x2044 | 7u << 9));

    CHECK(pd_hdr_type(caps) == PD_DATA_SOURCE_CAP);
    CHECK(pd_hdr_ndo(caps) == 5);
    CHECK(pd_hdr_id(caps) == 3);
    CHECK(pd_hdr_rev(caps) == 2);
    CHECK(!pd_hdr_extended(caps));
    CHECK(pd_hdr_extended(caps | 0x8000u));
    CHECK(pd_hdr_type(0x0101) == PD_CTRL_GOODCRC && pd_hdr_ndo(0x0101) == 0 && pd_hdr_id(0x0101) == 0);
    CHECK(pd_hdr_type(0x0E46) == PD_CTRL_PS_RDY && pd_hdr_id(0x0E46) == 7);
}

static void test_pdo(void)
{
    uint32_t p5 = FIXED(5000, 3000) | SRC_5V_FLAGS;

    CHECK(p5 == 0x2A01912Cu);
    CHECK(pd_pdo_kind(p5) == PD_PDO_FIXED && pd_pdo_mv(p5) == 5000 && pd_pdo_ma(p5) == 3000);
    CHECK(pd_pdo_kind(FIXED(20000, 2250)) == PD_PDO_FIXED && pd_pdo_mv(FIXED(20000, 2250)) == 20000
          && pd_pdo_ma(FIXED(20000, 2250)) == 2250);
    CHECK(pd_pdo_kind(PPS_3V3_11V_3A) == PD_PDO_AUGMENTED);
    CHECK(pd_pdo_kind(BATTERY_LIKE_9V_3A) == PD_PDO_BATTERY);
    CHECK(pd_pdo_kind(VARIABLE_LIKE_9V_3A) == PD_PDO_VARIABLE);
}

static void test_choice(void)
{
    const uint32_t only_5v3a[] = { FIXED(5000, 3000) | SRC_5V_FLAGS };
    const uint32_t only_5v15a[] = { FIXED(5000, 1500) | SRC_5V_FLAGS };
    const uint32_t only_5v5a[] = { FIXED(5000, 5000) | SRC_5V_FLAGS };
    const uint32_t full[] = { FIXED(5000, 3000) | SRC_5V_FLAGS, FIXED(9000, 3000), FIXED(15000, 3000),
                              FIXED(20000, 2250) };
    const uint32_t nine_2a[] = { FIXED(5000, 3000) | SRC_5V_FLAGS, FIXED(9000, 2000) };
    const uint32_t nine_2a_12v[] = { FIXED(5000, 3000) | SRC_5V_FLAGS, FIXED(9000, 2000), FIXED(12000, 1500) };
    const uint32_t five_2a[] = { FIXED(5000, 2000) | SRC_5V_FLAGS };
    const uint32_t five_2a_nine_2a[] = { FIXED(5000, 2000) | SRC_5V_FLAGS, FIXED(9000, 2000) };
    const uint32_t nine_5a[] = { FIXED(5000, 3000) | SRC_5V_FLAGS, FIXED(9000, 5000) };
    const uint32_t with_pps[] = { FIXED(5000, 3000) | SRC_5V_FLAGS, FIXED(9000, 3000), FIXED(15000, 3000),
                                  PPS_3V3_11V_3A, PPS_3V3_21V_3A };
    const uint32_t pps_no_9v[] = { FIXED(5000, 3000) | SRC_5V_FLAGS, FIXED(15000, 3000), PPS_3V3_11V_3A,
                                   APDO_LIKE_9V_3A };
    const uint32_t not_fixed_9v[] = { FIXED(5000, 3000) | SRC_5V_FLAGS, BATTERY_LIKE_9V_3A, VARIABLE_LIKE_9V_3A,
                                      APDO_LIKE_9V_3A };
    const uint32_t seven[] = { FIXED(5000, 3000) | SRC_5V_FLAGS, FIXED(9000, 3000), FIXED(12000, 3000),
                               FIXED(15000, 3000), FIXED(20000, 3250), PPS_3V3_11V_3A, PPS_3V3_21V_3A };
    const uint32_t seven_no_9v[] = { FIXED(5000, 3000) | SRC_5V_FLAGS, FIXED(12000, 3000), FIXED(15000, 3000),
                                     FIXED(20000, 3250), PPS_3V3_11V_3A, PPS_3V3_21V_3A, APDO_LIKE_9V_3A };
    const uint32_t seven_no_hv[] = { FIXED(5000, 3000) | SRC_5V_FLAGS, FIXED(9000, 2000), FIXED(12000, 2000),
                                     FIXED(15000, 3000), FIXED(20000, 3250), PPS_3V3_11V_3A, APDO_LIKE_9V_3A };
    const uint32_t twelve[] = { FIXED(5000, 3000) | SRC_5V_FLAGS, FIXED(9000, 3000), FIXED(12000, 3000),
                                FIXED(15000, 3000), FIXED(20000, 2250) };
    const uint32_t twelve_2a[] = { FIXED(5000, 3000) | SRC_5V_FLAGS, FIXED(9000, 3000), FIXED(12000, 2000) };
    const uint32_t twelve_no_9v[] = { FIXED(5000, 3000) | SRC_5V_FLAGS, FIXED(12000, 3000) };
    const uint32_t twelve_5a[] = { FIXED(5000, 3000) | SRC_5V_FLAGS, FIXED(9000, 3000), FIXED(12000, 5000) };
    /* the PDOs past the count look attractive: none of them may be read */
    const uint32_t past_one[] = { FIXED(5000, 2000) | SRC_5V_FLAGS, FIXED(9000, 3000), FIXED(9000, 3000) };
    const uint32_t past_seven[] = { FIXED(5000, 3000) | SRC_5V_FLAGS, FIXED(15000, 3000), FIXED(20000, 3250),
                                    PPS_3V3_11V_3A, PPS_3V3_21V_3A, APDO_LIKE_9V_3A, BATTERY_LIKE_9V_3A,
                                    FIXED(12000, 3000) };

    /* the rule: the highest fixed PDO <= 12 V with >= 3 A, else PDO 1; the current min(PDO, 3 A) */
    CHOICE(only_5v3a, COUNT(only_5v3a), PD_HV_MAX_MV, 0, 1, 5000, 3000);
    CHOICE(only_5v15a, COUNT(only_5v15a), PD_HV_MAX_MV, 0, 1, 5000, 1500);
    CHOICE(only_5v5a, COUNT(only_5v5a), PD_HV_MAX_MV, 0, 1, 5000, 3000);
    CHOICE(full, COUNT(full), PD_HV_MAX_MV, 0, 2, 9000, 3000);
    CHOICE(nine_2a, COUNT(nine_2a), PD_HV_MAX_MV, 0, 1, 5000, 3000);
    CHOICE(nine_2a_12v, COUNT(nine_2a_12v), PD_HV_MAX_MV, 0, 1, 5000, 3000);
    CHOICE(five_2a, COUNT(five_2a), PD_HV_MAX_MV, 0, 1, 5000, 2000);
    CHOICE(five_2a_nine_2a, COUNT(five_2a_nine_2a), PD_HV_MAX_MV, 0, 1, 5000, 2000);
    CHOICE(nine_5a, COUNT(nine_5a), PD_HV_MAX_MV, 0, 2, 9000, 3000);
    CHOICE(with_pps, COUNT(with_pps), PD_HV_MAX_MV, 0, 2, 9000, 3000);
    CHOICE(pps_no_9v, COUNT(pps_no_9v), PD_HV_MAX_MV, 0, 1, 5000, 3000);
    CHOICE(not_fixed_9v, COUNT(not_fixed_9v), PD_HV_MAX_MV, 0, 1, 5000, 3000);
    CHOICE(seven, COUNT(seven), PD_HV_MAX_MV, 0, 3, 12000, 3000);
    CHOICE(seven_no_9v, COUNT(seven_no_9v), PD_HV_MAX_MV, 0, 2, 12000, 3000);
    CHOICE(seven_no_hv, COUNT(seven_no_hv), PD_HV_MAX_MV, 0, 1, 5000, 3000);
    CHOICE(twelve, COUNT(twelve), PD_HV_MAX_MV, 0, 3, 12000, 3000);
    CHOICE(twelve_2a, COUNT(twelve_2a), PD_HV_MAX_MV, 0, 2, 9000, 3000);
    CHOICE(twelve_no_9v, COUNT(twelve_no_9v), PD_HV_MAX_MV, 0, 2, 12000, 3000);
    CHOICE(twelve_5a, COUNT(twelve_5a), PD_HV_MAX_MV, 0, 3, 12000, 3000);

    /* never past the count, and never past PD_MAX_PDO */
    CHOICE(past_one, 1, PD_HV_MAX_MV, 0, 1, 5000, 2000);
    CHOICE(past_seven, COUNT(past_seven), PD_HV_MAX_MV, 0, 1, 5000, 3000);
    CHOICE(past_seven, 7, PD_HV_MAX_MV, 0, 1, 5000, 3000);
    CHOICE(full, 0, PD_HV_MAX_MV, 0, 0, 0, 0);

    /* the higher voltages barred (over-current, two failed transitions, PDTEST): PDO 1 */
    CHOICE(full, COUNT(full), PD_SAFE_MV, 0, 1, 5000, 3000);
    CHOICE(seven, COUNT(seven), PD_SAFE_MV, 0, 1, 5000, 3000);
    CHOICE(twelve, COUNT(twelve), PD_SAFE_MV, 0, 1, 5000, 3000);
    CHOICE(five_2a_nine_2a, COUNT(five_2a_nine_2a), PD_SAFE_MV, 0, 1, 5000, 2000);

    /* a rejected position is not asked for again until new caps */
    CHOICE(full, COUNT(full), PD_HV_MAX_MV, 2, 1, 5000, 3000);
    CHOICE(full, COUNT(full), PD_HV_MAX_MV, 1, 2, 9000, 3000);
    CHOICE(twelve, COUNT(twelve), PD_HV_MAX_MV, 3, 2, 9000, 3000);
    CHOICE(twelve, COUNT(twelve), PD_HV_MAX_MV, 2, 3, 12000, 3000);
    CHOICE(only_5v3a, COUNT(only_5v3a), PD_HV_MAX_MV, 1, 0, 0, 0);
    CHOICE(full, COUNT(full), PD_SAFE_MV, 1, 0, 0, 0);
}

static void test_caps_hv(void)
{
    const uint32_t v5[] = { SRC_5V_FLAGS | FIXED(5000, 3000) };
    const uint32_t v9_2a[] = { SRC_5V_FLAGS | FIXED(5000, 3000), FIXED(9000, 2000) };
    const uint32_t v9[] = { SRC_5V_FLAGS | FIXED(5000, 3000), FIXED(9000, 3000) };
    const uint32_t v15_20[] = { SRC_5V_FLAGS | FIXED(5000, 3000), FIXED(15000, 3000), FIXED(20000, 3000) };
    const uint32_t pps[] = { SRC_5V_FLAGS | FIXED(5000, 3000), PPS_3V3_21V_3A };
    const uint32_t v12[] = { SRC_5V_FLAGS | FIXED(5000, 3000), FIXED(9000, 3000), FIXED(12000, 3000) };

    CHECK(!pd_caps_hv(v5, 0));
    CHECK(!pd_caps_hv(v5, COUNT(v5)));
    CHECK(!pd_caps_hv(v9_2a, COUNT(v9_2a)));
    CHECK(pd_caps_hv(v9, COUNT(v9)));
    CHECK(!pd_caps_hv(v15_20, COUNT(v15_20)));
    CHECK(!pd_caps_hv(pps, COUNT(pps)));
    CHECK(pd_caps_hv(v12, COUNT(v12)));
}

static void test_choice_power(void)
{
    const uint32_t only_5v3a[] = { FIXED(5000, 3000) | SRC_5V_FLAGS };
    const uint32_t only_5v15a[] = { FIXED(5000, 1500) | SRC_5V_FLAGS };
    const uint32_t nine_2a[] = { FIXED(5000, 3000) | SRC_5V_FLAGS, FIXED(9000, 2000) };
    const uint32_t nine_3a_12v_15a[] = { FIXED(5000, 3000) | SRC_5V_FLAGS, FIXED(9000, 3000), FIXED(12000, 1500) };
    const uint32_t tie_9v_first[] = { FIXED(5000, 3000) | SRC_5V_FLAGS, FIXED(9000, 2000), FIXED(12000, 1500) };
    const uint32_t tie_12v_first[] = { FIXED(5000, 3000) | SRC_5V_FLAGS, FIXED(12000, 1500), FIXED(9000, 2000) };
    const uint32_t nine_1a[] = { FIXED(5000, 3000) | SRC_5V_FLAGS, FIXED(9000, 1000) };
    const uint32_t nine_5a[] = { FIXED(5000, 3000) | SRC_5V_FLAGS, FIXED(9000, 5000) };
    const uint32_t twelve_3a_20v[] = { FIXED(5000, 3000) | SRC_5V_FLAGS, FIXED(12000, 3000), FIXED(20000, 3250) };
    const uint32_t hv_only[] = { FIXED(15000, 3000), FIXED(20000, 3250) };
    const uint32_t not_fixed[] = { FIXED(5000, 3000) | SRC_5V_FLAGS, BATTERY_LIKE_9V_3A, VARIABLE_LIKE_9V_3A,
                                   APDO_LIKE_9V_3A };
    const uint32_t past_one[] = { FIXED(5000, 2000) | SRC_5V_FLAGS, FIXED(9000, 3000) };
    const uint32_t weak_5v_9v_1a[] = { FIXED(5000, 1500) | SRC_5V_FLAGS, FIXED(9000, 1000) };
    const uint32_t weak_5v_9v_12a[] = { FIXED(5000, 1500) | SRC_5V_FLAGS, FIXED(9000, 1200) };

    CHOICE_POWER(only_5v3a, COUNT(only_5v3a), PD_HV_MAX_MV, 0, 1, 5000, 3000);
    CHOICE_POWER(only_5v15a, COUNT(only_5v15a), PD_HV_MAX_MV, 0, 1, 5000, 1500);
    CHOICE_POWER(nine_2a, COUNT(nine_2a), PD_HV_MAX_MV, 0, 2, 9000, 2000);                  /* 18 W over 15 W */
    CHOICE_POWER(nine_3a_12v_15a, COUNT(nine_3a_12v_15a), PD_HV_MAX_MV, 0, 2, 9000, 3000);  /* 27 W over 18 W */
    CHOICE_POWER(tie_9v_first, COUNT(tie_9v_first), PD_HV_MAX_MV, 0, 2, 9000, 2000);        /* 18 W both: 9 V */
    CHOICE_POWER(tie_12v_first, COUNT(tie_12v_first), PD_HV_MAX_MV, 0, 3, 9000, 2000);
    CHOICE_POWER(nine_1a, COUNT(nine_1a), PD_HV_MAX_MV, 0, 1, 5000, 3000);                  /* 9 W under 15 W */
    CHOICE_POWER(nine_5a, COUNT(nine_5a), PD_HV_MAX_MV, 0, 2, 9000, 3000);                  /* the current at most 3 A */
    CHOICE_POWER(twelve_3a_20v, COUNT(twelve_3a_20v), PD_HV_MAX_MV, 0, 2, 12000, 3000);     /* 20 V is over the ceiling */
    CHOICE_POWER(hv_only, COUNT(hv_only), PD_HV_MAX_MV, 0, 0, 0, 0);
    CHOICE_POWER(not_fixed, COUNT(not_fixed), PD_HV_MAX_MV, 0, 1, 5000, 3000);
    CHOICE_POWER(past_one, 1, PD_HV_MAX_MV, 0, 1, 5000, 2000);
    CHOICE_POWER(nine_2a, 0, PD_HV_MAX_MV, 0, 0, 0, 0);
    CHOICE_POWER(nine_2a, COUNT(nine_2a), PD_SAFE_MV, 0, 1, 5000, 3000);
    CHOICE_POWER(nine_2a, COUNT(nine_2a), PD_HV_MAX_MV, 2, 1, 5000, 3000);
    CHOICE_POWER(only_5v3a, COUNT(only_5v3a), PD_HV_MAX_MV, 1, 0, 0, 0);
    /* above 5 V only with PD_POWER_HV_MIN_MA or more: 9 W at 9 V 1 A loses to 7.5 W at 5 V */
    CHOICE_POWER(weak_5v_9v_1a, COUNT(weak_5v_9v_1a), PD_HV_MAX_MV, 0, 1, 5000, 1500);
    CHOICE_POWER(weak_5v_9v_12a, COUNT(weak_5v_9v_12a), PD_HV_MAX_MV, 0, 2, 9000, 1200);
}

static void test_caps_power_hv(void)
{
    const uint32_t v5[] = { SRC_5V_FLAGS | FIXED(5000, 3000) };
    const uint32_t v9_2a[] = { SRC_5V_FLAGS | FIXED(5000, 3000), FIXED(9000, 2000) };
    const uint32_t v9_3a_v12_15a[] = { SRC_5V_FLAGS | FIXED(5000, 3000), FIXED(9000, 3000), FIXED(12000, 1500) };
    const uint32_t tie[] = { SRC_5V_FLAGS | FIXED(5000, 3000), FIXED(9000, 2000), FIXED(12000, 1500) };
    const uint32_t v9_1a[] = { SRC_5V_FLAGS | FIXED(5000, 3000), FIXED(9000, 1000) };
    const uint32_t pps[] = { SRC_5V_FLAGS | FIXED(5000, 3000), PPS_3V3_21V_3A };
    const uint32_t v15_20[] = { SRC_5V_FLAGS | FIXED(5000, 3000), FIXED(15000, 3000), FIXED(20000, 3000) };

    CHECK(!pd_caps_power_hv(v5, 0));
    CHECK(!pd_caps_power_hv(v5, COUNT(v5)));
    CHECK(pd_caps_power_hv(v9_2a, COUNT(v9_2a)));
    CHECK(pd_caps_power_hv(v9_3a_v12_15a, COUNT(v9_3a_v12_15a)));
    CHECK(pd_caps_power_hv(tie, COUNT(tie)));
    CHECK(!pd_caps_power_hv(v9_1a, COUNT(v9_1a)));
    CHECK(!pd_caps_power_hv(pps, COUNT(pps)));
    CHECK(!pd_caps_power_hv(v15_20, COUNT(v15_20)));
    {
        const uint32_t weak_v9_1a[] = { SRC_5V_FLAGS | FIXED(5000, 1500), FIXED(9000, 1000) };

        CHECK(!pd_caps_power_hv(weak_v9_1a, COUNT(weak_v9_1a)));
    }
}

static void test_rdo(void)
{
    const uint8_t request[] = { 0x12, 0x12, 0x12, 0x13, 0x86, 0x42, 0x10, 0x2C, 0xB1, 0x04, 0x23,
                                0xFF, 0x14, 0xFE, 0xA1 };
    uint8_t buf[PD_TX_MAX];
    uint32_t rdo = pd_rdo(2, 3000);
    unsigned n = pd_tx_bytes(buf, pd_header(PD_DATA_REQUEST, 1, 0), &rdo);
    unsigned same = 0;

    CHECK(rdo == 0x2304B12Cu);
    CHECK(pd_rdo(1, 3000) == 0x1304B12Cu);
    CHECK(pd_rdo(1, 2000) == (1u << 28 | 3u << 24 | 200u << 10 | 200u));
    CHECK(n == sizeof(request));
    for (unsigned i = 0; i < n && i < sizeof(request); i++) {
        same += buf[i] == request[i];
    }
    CHECK(same == sizeof(request));
    CHECK(buf[7] == 0x2C && buf[8] == 0xB1 && buf[9] == 0x04 && buf[10] == 0x23);
}

static void test_sink_caps(void)
{
    uint8_t buf[PD_TX_MAX];
    unsigned n = pd_tx_bytes(buf, pd_header(PD_DATA_SINK_CAP, PD_SINK_PDOS, 0), pd_sink_pdos);

    CHECK(PD_SINK_PDOS == 3);
    CHECK(pd_sink_pdos[0] == 0x1401912Cu);
    CHECK(pd_sink_pdos[1] == 0x0002D12Cu);
    CHECK(pd_sink_pdos[2] == 0x0003C12Cu);
    CHECK(n == 4 + 1 + 2 + 12 + 4);
    CHECK(buf[4] == 0x8E);                              /* PACKSYM, 14 bytes */
    CHECK(buf[5] == 0x44 && buf[6] == 0x30);
    CHECK(buf[7] == 0x2C && buf[8] == 0x91 && buf[9] == 0x01 && buf[10] == 0x14);
    CHECK(buf[11] == 0x2C && buf[12] == 0xD1 && buf[13] == 0x02 && buf[14] == 0x00);
    CHECK(buf[15] == 0x2C && buf[16] == 0xC1 && buf[17] == 0x03 && buf[18] == 0x00);
    CHECK(buf[19] == 0xFF && buf[20] == 0x14 && buf[21] == 0xFE && buf[22] == 0xA1);

    n = pd_tx_bytes(buf, pd_header(PD_CTRL_SOFT_RESET, 0, 0), NULL);
    CHECK(n == 11 && buf[4] == 0x82 && buf[5] == 0x4D && buf[6] == 0x00 && buf[7] == 0xFF);
}

static void test_crc(void)
{
    const uint8_t check[] = "123456789";
    const uint8_t goodcrc[] = { 0x01, 0x01, 0x28, 0x13, 0xC5, 0x2F };     /* PD 3.0 Appendix A */
    const uint8_t request[] = { 0x42, 0x10, 0x2C, 0xB1, 0x04, 0x23 };
    const uint8_t accept[] = { 0x43, 0x00 };
    const uint8_t sink_caps[] = { 0x44, 0x30, 0x2C, 0x91, 0x01, 0x14, 0x2C, 0xD1, 0x02, 0x00, 0x2C, 0xC1, 0x03, 0x00 };
    /* Source_Capabilities 5 V 3 A, 9 V 3 A (header 0x21A1), its CRC 0xC3485CEB low byte first */
    uint8_t caps[] = { 0xA1, 0x21, 0x2C, 0x91, 0x01, 0x2A, 0x2C, 0xD1, 0x02, 0x00, 0xEB, 0x5C, 0x48, 0xC3 };

    CHECK(pd_crc32(check, 9) == 0xCBF43926u);
    CHECK(pd_crc32(goodcrc, 2) == 0x2FC51328u);
    CHECK(pd_crc_ok(goodcrc, sizeof(goodcrc)));
    CHECK(pd_crc32(request, sizeof(request)) == 0x7BC1AD91u);
    CHECK(pd_crc32(accept, sizeof(accept)) == 0x9A8D0E39u);
    CHECK(pd_crc32(sink_caps, sizeof(sink_caps)) == 0x2A9A4D7Du);
    CHECK(pd_crc_ok(caps, sizeof(caps)));
    caps[3] ^= 0x04;                                    /* one bit off: a software I2C slip */
    CHECK(!pd_crc_ok(caps, sizeof(caps)));
    caps[3] ^= 0x04;
    caps[13] ^= 0x80;
    CHECK(!pd_crc_ok(caps, sizeof(caps)));
    CHECK(!pd_crc_ok(caps, 3));
}

int main(void)
{
    test_header();
    test_pdo();
    test_choice();
    test_caps_hv();
    test_choice_power();
    test_caps_power_hv();
    test_rdo();
    test_sink_caps();
    test_crc();
    printf("pdtest: %u checks, %u failed\n", checks, failed);
    return failed != 0;
}
