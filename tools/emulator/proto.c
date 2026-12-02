/*
 * The station's interface in a browser: make emulator.
 *
 * emcc builds the station firmware's own interface for WebAssembly -- fw/app/ui_station.c (the encoder, the buttons, the
 * menu and the timers in the dock), settings_station.c, home_station.c (the home screens), oled.c (the drawing and the
 * panel's SPI), fonts.c, logo.c, qr.c and version.c -- and this file puts a model of the rest of the station and of the
 * iron under it, the way tools/screens/harness.c puts stubs under the drawing for make screens. Nothing of the interface
 * lives here or in the page (tools/emulator/shell.html): proto_button() and proto_encoder() set the pins the firmware
 * reads, proto_dock() and proto_iron_button() move the iron and press its button, proto_step() gives the firmware
 * milliseconds, and the SSD1306 below gives back what the firmware has sent to it over SPI: the pixels, the display on
 * or off and the contrast.
 *
 * What runs as on the station: ui_station_init() once, from proto_init(), then in every millisecond of the model the TMR2
 * interrupt (the encoder, sampled from PA5 and PA6, while the firmware has the timer and its interrupt on) and
 * ui_station_poll(), as the main loop calls it. The buttons are PA0 and PA1 and the encoder's phases PA5 and PA6 of
 * R32_PA_PIN, read from the register buffer (overrides.h); TMOS_GetSystemClock() counts the model's milliseconds in its
 * ticks of 625 us.
 *
 * What stands in for the rest, each part below saying where it stops being true: the link to the iron (ble_station.c)
 * with a model of the iron behind it; the check of an iron put in the dock (pair_station.c), passed after the time it
 * takes on the bench; the dock sensor, which says what the page says (dock_station.c); USB PD, the 12 V 3 A contract of
 * the owner's charger (tools/screens/charger.h) in place of pd.c; the buzzer, a count of beeps the page plays; the
 * settings page of the DataFlash, kept in RAM, so that a reload of the page starts from the defaults, with no iron
 * paired; and the log, text the page shows.
 */

#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <emscripten.h>

#include "CH57xBLE_LIB.H"

#include "../../fw/app/ble_station.h"
#include "../../fw/app/buzzer_station.h"
#include "../../fw/app/dock_station.h"
#include "../../fw/app/protocol.h"
#include "../../fw/app/oled.h"
#include "../../fw/app/pair_station.h"
#include "../../fw/app/settings_station.h"
#include "../../fw/app/ui_station.h"
#include "../../fw/app/version.h"
#include "../../fw/common/board.h"
#include "../../fw/common/flash.h"
#include "../../fw/common/log.h"
#include "../../fw/common/ts1c.h"
#include "../screens/charger.h"

/* The interrupt handler of the encoder (ui_station.c); on the chip the vector table names it. */
void TMR2_IRQHandler(void);

static uint32_t now_ms;                         /* the model's milliseconds since the reset, the main loop's clock */

/* True once now_ms is at or past t. */
static bool reached(uint32_t t)
{
    return (int32_t)(now_ms - t) >= 0;
}

uint32_t TMOS_GetSystemClock(void)
{
    return (uint32_t)((uint64_t)now_ms * 8u / 5u);
}

/* The waits of oled_init() pass by without the clock moving: proto_step() owns it. */
void spin_ms(uint32_t ms)
{
    (void)ms;
}

/* ---- the registers -------------------------------------------------------------------------------
 *
 * The peripheral space and the NVIC's two registers that ui_station.c writes, as memory (overrides.h). A register that
 * does something when written or read does it here only where the model below looks at it: the pins, TMR2 and the
 * panel's SPI.
 */

volatile uint8_t proto_sfr[0x10000] __attribute__((aligned(4)));
volatile uint32_t proto_nvic_iser, proto_nvic_icpr;     /* the last word written; only ui_station.c writes them here */

/* The Miniware loader's version string, as at 0x1004 of the station's loader (docs/station.md 1.4). */
const char proto_loader_version[] = "1.80";

/* The version string of this build and the vector slot that holds its address (version.c, ts1c.h). */
static const char version_text[] = VERSION_STR;
const char *const proto_version = version_text;

/* ---- the panel -----------------------------------------------------------------------------------
 *
 * The SSD1306 as oled.c drives it over SPI0: a byte with D/C (PB17) low is a command, with it high a pixel byte, both
 * only while CS (PB18) is low. Of the commands the model keeps what the page shows -- the display on or off, the
 * contrast, the column and page window of horizontal addressing (the mode oled.c sets) -- and skips the parameters of
 * the rest. A byte goes out when the firmware writes R8_SPI0_BUFFER and is taken in when it reads R8_SPI0_INT_FLAG,
 * which oled.c does right after every byte; the flag then says the transfer is over, at once.
 */

#define PIN_DC              (1u << 17)          /* PB17, PB18, as oled.c drives them */
#define PIN_CS              (1u << 18)
#define PANEL_PAGES         (OLED_HEIGHT / 8)

static uint8_t panel_ram[OLED_WIDTH * PANEL_PAGES];     /* the panel's own memory, in the layout of oled_fb */
static uint32_t panel_version;                  /* raised by every pixel byte: the page blits when it changes */
static bool panel_on;                           /* the SSD1306 starts with its display off */
static uint8_t panel_contrast = 0x7F;           /* and this contrast */

static volatile uint8_t spi_buffer, spi_flag;
static bool spi_pending, spi_data, spi_selected;

static void panel_byte(uint8_t b, bool data)
{
    static uint8_t cmd, args[2];
    static unsigned want, got;                  /* parameter bytes of cmd, and those taken */
    static unsigned col, page, col0, col1 = OLED_WIDTH - 1u, page0, page1 = PANEL_PAGES - 1u;

    if (data) {
        panel_ram[page * OLED_WIDTH + col] = b;
        panel_version++;
        if (++col > col1) {
            col = col0;
            if (++page > page1) {
                page = page0;
            }
        }
        return;
    }
    if (got < want) {
        args[got++] = b;
        if (got < want) {
            return;
        }
        if (cmd == 0x81) {
            panel_contrast = args[0];
        } else if (cmd == 0x21) {
            col0 = col = args[0] & 0x7Fu;
            col1 = args[1] & 0x7Fu;
        } else if (cmd == 0x22) {
            page0 = page = args[0] & 7u;
            page1 = args[1] & 7u;
        }
        return;
    }
    cmd = b;
    got = 0;
    switch (b) {
    case 0xAE:
    case 0xAF:
        panel_on = b == 0xAF;
        want = 0;
        break;
    case 0x21:                                  /* the column window, the page window */
    case 0x22:
        want = 2;
        break;
    case 0x20:                                  /* the contrast and the rest of oled.c's init that take a parameter */
    case 0x81:
    case 0x8D:
    case 0xA8:
    case 0xD3:
    case 0xD5:
    case 0xD9:
    case 0xDA:
    case 0xDB:
        want = 1;
        break;
    default:
        want = 0;
        break;
    }
}

/*
 * R8_SPI0_BUFFER: the byte the firmware writes here goes to the panel with the levels of D/C and CS now. Those come out
 * of R32_PB_OUT, after the bits that the firmware has asked R32_PB_CLR to clear since the last byte are cleared: oled.c
 * writes R32_PB_CLR just before a byte, and nothing else reads port B here.
 */
volatile uint8_t *proto_spi0_out(void)
{
    R32_PB_OUT &= ~R32_PB_CLR;
    R32_PB_CLR = 0;
    spi_selected = (R32_PB_OUT & PIN_CS) == 0;
    spi_data = (R32_PB_OUT & PIN_DC) != 0;
    spi_pending = true;
    return &spi_buffer;
}

/* R8_SPI0_INT_FLAG: the byte written last is taken in by the panel, and the transfer is over. */
volatile uint8_t *proto_spi0_flag(void)
{
    if (spi_pending) {
        spi_pending = false;
        if (spi_selected) {
            panel_byte(spi_buffer, spi_data);
        }
    }
    spi_flag = RB_SPI_FREE;
    return &spi_flag;
}

/* ---- the encoder, the buttons and TMR2 ----------------------------------------------------------- */

#define PIN_KEY_A           (1u << 0)           /* the pins of ui_station.c: inputs with pull-ups, pressed = 0 */
#define PIN_KEY_B           (1u << 1)
#define PIN_ENC_A           (1u << 5)
#define PIN_ENC_B           (1u << 6)

/*
 * The phases (PA5 << 1 | PA6) of one click, a change every millisecond from the rest at 3, both high (ENC_DETENT of
 * ui_station.c): clockwise 3, 2, 0, 1, anticlockwise 3, 1, 0, 2, then a millisecond at rest before the next click.
 */
static const uint8_t click_cw[4] = { 3, 2, 0, 1 };
static const uint8_t click_ccw[4] = { 3, 1, 0, 2 };

static bool key_down[2];                        /* A, B: what the page says the finger does */
static int32_t enc_queue;                       /* clicks the page asked for and not begun, + clockwise */
static int enc_dir;                             /* the click being turned, +1 or -1; 0 at rest */
static unsigned enc_phase;                      /* its step, 1..3 */
static uint32_t tmr2_cycles;                    /* Fsys cycles TMR2 has counted towards its R32_TMR2_CNT_END */

static void encoder_ms(void)
{
    if (enc_dir != 0) {
        if (++enc_phase == 4u) {
            enc_dir = 0;
        }
    } else if (enc_queue != 0) {
        enc_dir = enc_queue > 0 ? 1 : -1;
        enc_queue -= enc_dir;
        enc_phase = 1;
    }
}

static void pins_set(void)
{
    unsigned state = enc_dir > 0 ? click_cw[enc_phase] : enc_dir < 0 ? click_ccw[enc_phase] : 3u;

    R32_PA_PIN = (key_down[0] ? 0 : PIN_KEY_A) | (key_down[1] ? 0 : PIN_KEY_B) | ((state & 2u) ? PIN_ENC_A : 0)
                 | ((state & 1u) ? PIN_ENC_B : 0);
}

/* A millisecond of TMR2: its interrupt at every R32_TMR2_CNT_END cycles of Fsys, while the timer, it and the NVIC allow. */
static void tmr2_ms(void)
{
    if (!(R8_TMR2_CTRL_MOD & RB_TMR_COUNT_EN) || !(R8_TMR2_INTER_EN & RB_TMR_IE_CYC_END)
        || !(NVIC_ISER & (1u << TMR2_IRQn)) || R32_TMR2_CNT_END == 0) {
        return;
    }
    for (tmr2_cycles += F_SYS_HZ / 1000u; tmr2_cycles >= R32_TMR2_CNT_END; tmr2_cycles -= R32_TMR2_CNT_END) {
        TMR2_IRQHandler();
    }
}

/* ---- the iron ------------------------------------------------------------------------------------
 *
 * The iron behind the link: what fw/app/heat.c, charge.c and the power hold of main.c do with it, as far as the station
 * sees it in the words of its telemetry (enum ts1c_tel) that the station's code reads; the other words stay 0. The tip
 * is one heat capacity that loses heat to the room, and the regulator puts in that loss at the setpoint and more the
 * colder the tip is, up to what the source gives. Out of the dock that is the supercapacitor through the reverse mode,
 * whose node on the heater gives V^2 / R at the most, the full power the iron reports (heat.c, duty x V^2 / R), and
 * less once the supercapacitor's current would pass the reverse mode's limit. In the dock it is the station's 12 V dock
 * with the budget of its dock word (charge.c, charge_dock_hv()), where the charge comes first: IBUS_LIM is what the
 * converter needs to reach the charge's IBAT_LIM at 4.1 V (dock_ibus()), and the heater gets the rest of the budget
 * through PB1, k = (budget - IBUS_LIM) / (V / R) of V^2 / R (heat.c, node_pulse_ok()); the setpoint is at most the
 * preheat word. An iron with no dock word (no link, or under the check before it is paired) gets the dock's 1 A for its
 * charge and no heat. The supercapacitor (750 F, 2.6 to 4.1 V) gives the heater's power through the converter out of
 * the dock, down to 2.6 V where reg stops, and takes the charge in the dock, at most the SC8815's charge current, up to
 * 4.1 V and again from 95 % of it. The iron holds its own power while the dock powers it or, linked, while the
 * supercapacitor reads 2.6 V or more; HOLD_OFF_MS without either it goes off and the link with it, and the dock's power
 * starts it again with its factory settings. The handle's button held over 0.5 s out of the dock gives the boost
 * setpoint, every press starts the off time again, and so do the start of the heat and the lift.
 * Not here: the iron's own USB-C (nothing is plugged into it), the rest from the phone, the low charge that refuses the
 * boost, the PI regulator's pulses, the steps of PB1's curve (k here is exactly the heater's share), and the station's
 * dock power itself: its 2.5 s before it powers the contacts, its 5 V before the 12 V and its cut for the check.
 */

#define AMBIENT_C           25.0
#define TIP_J_PER_K         1.7                 /* tools/screens/bench.log: the tip cools 2.5-2.9 C/s at 280-285 C */
#define TIP_LOSS_W_PER_K    0.018               /* 4.7 W hold 285 C */
#define REG_GAIN_W_PER_K    2.0                 /* the regulator: the loss at the setpoint, and this a degree below it */
#define HEATER_OHM          4.19                /* the hot heater, HEATER_MOHM of charge.h */
#define OTG_NODE_MV         12200u              /* the node in the reverse mode (bench.log): 35.5 W on the heater */
#define OTG_IBAT_MAX_A      9.96                /* charge.c's IBAT_LIM in the reverse mode, out of the supercapacitor */
#define DOCK_DROP_MV        100u                /* the node below the dock's contacts, through the dock's switch */
#define CHARGE_IBAT_MAX_A   3.046               /* charge.c's IBAT_LIM while charging, into the supercapacitor */
#define IBUS_STEP_MA        (3000.0 / 128.0)    /* the SC8815's IBUS_LIM step (charge.c, ibus_set()) */
#define HEATER_K_MIN        0.28                /* HEATER_K_MIN_PERMILLE of charge.h: PB1 at 100 % */
#define DOCK_HV_BUDGET_MIN_MA 1000u             /* charge.c: a dock word's budget below this is none */
#define CAP_F               750.0
#define CAP_START_V         3.7                 /* the supercapacitor at the reset of the page */
#define CAP_EMPTY_MV        2600                /* heat.c's reg stops below it, main.c's hold wants it while linked */
#define CAP_FULL_MV         4100                /* charge.c's VCELL */
#define CAP_RESTART_MV      3895                /* EOC_RESTART_MV: the charge starts again below 95 % of it */
#define CONVERTER_EFF       0.9
#define HOLD_OFF_MS         7000u               /* POWER_OFF_MS of board.h, the iron's */
#define VINREG_ABOVE_MV     300                 /* charge.c's vinreg_set() at 100x, the dock's contacts at 10.5 V or more */
#define VINREG_STEP_MV      100
#define VINREG_MIN_MV       3800
#define VINREG_MAX_MV       4500
#define BOOST_HOLD_MS       500u
#define SETPOINT_MAX_C      400u                /* :TEMP 1..400 on, 0 off */

/* The iron's factory settings (SET_* of heat.c), in RAM from its start until the station writes its own. */
static const uint16_t iron_factory[TS1C_SET_COUNT] = {
    [TS1C_SET_PREHEAT_C] = 250, [TS1C_SET_OFF_S] = 2400, [TS1C_SET_BOOST_C] = 400,
};

static uint16_t iron_set[TS1C_SET_COUNT];
static bool iron_on;                            /* the iron holds its own power */
static bool hold_low;                           /* neither the dock nor the link with the supercapacitor holds it, since hold_low_ms */
static uint32_t hold_low_ms;
static bool dock_in = true;                     /* the page: the iron sits in the dock, its contacts powered */
static double tip_c = AMBIENT_C;
static double vbat_v = CAP_START_V;
static unsigned sp_user;                        /* :TEMP: the user's setpoint, 0 with the heat off */
static bool eoc;                                /* the charge has reached the supercapacitor's full and not restarted */
static bool word_valid, word_in, word_sleep;    /* the station's dock word in this link */
static uint16_t word_mv, word_budget_ma;
static bool button;                             /* the handle's button down, since button_ms */
static uint32_t button_ms;
static uint32_t on_ms;                          /* reg out of the dock since the start of the heat, the lift or the last press */
static bool was_docked = true;
static double heat_j;                           /* the heater's energy since the last reading of the telemetry, over heat_ms */
static uint32_t heat_ms;
static double charge_w;                         /* the charge from the dock now, W at the node */

/* The iron starts, from the dock's power: the factory's settings, no heat, its power held. */
static void iron_boot(void)
{
    memcpy(iron_set, iron_factory, sizeof(iron_set));
    iron_on = true;
    hold_low = false;
    sp_user = 0;
    eoc = false;
    on_ms = 0;
}

/* The dock's contacts: the station's contract while the iron sits in the dock. */
static uint32_t contacts_mv(void)
{
    return dock_in ? pd_contract_mv() : 0;
}

/* charge_docked(): the station's dock word while it is valid in this link, else the contacts. */
static bool iron_docked(void)
{
    return word_valid ? word_in : dock_in;
}

/* The charge runs from the dock: the contacts are powered and the word, while valid, does not say out (charge.c). */
static bool dock_charging(void)
{
    return dock_in && (!word_valid || word_in);
}

/* charge_dock_hv(): the dock word gives a contract of 9 or 12 V and a budget, so the heater may take from the dock. */
static bool dock_hv(void)
{
    return word_valid && word_mv >= TS1C_DOCK_HV_MV && word_budget_ma >= DOCK_HV_BUDGET_MIN_MA;
}

/* The heater's current at the dock word's voltage, mA (charge_dock_heater_ma()). */
static double dock_heater_ma(void)
{
    return word_mv / HEATER_OHM;
}

/*
 * dock_ibus() of charge.c in a dock with a budget, mA: what the converter needs to reach IBAT_LIM at 4.1 V, rounded up
 * to the SC8815's step, at most the budget less the share PB1 leaves the heater at the least.
 */
static double dock_ibus_ma(void)
{
    double need = ceil(CHARGE_IBAT_MAX_A * 1000.0 * CAP_FULL_MV / CONVERTER_EFF / word_mv / IBUS_STEP_MA) * IBUS_STEP_MA;
    double most = word_budget_ma - HEATER_K_MIN * dock_heater_ma();

    return need < most ? need : most;
}

/* The heater's k through PB1: in a dock with a budget its share, the budget less IBUS_LIM, over V / R; else 1. */
static double heater_k(void)
{
    double k;

    if (!dock_charging() || !dock_hv()) {
        return 1;
    }
    k = (word_budget_ma - dock_ibus_ma()) / dock_heater_ma();
    return k < 1 ? k : 1;
}

/* The SC8815 node: the dock's contacts through its switch while the charge runs from it, else the reverse mode's. */
static uint32_t node_mv(void)
{
    return dock_charging() ? contacts_mv() - DOCK_DROP_MV : OTG_NODE_MV;
}

/* The heater on the node at full duty, W: V^2 / R. */
static double full_w(uint32_t mv)
{
    return (double)mv * mv / 1e6 / HEATER_OHM;
}

/* The setpoint the regulator works to now, 0 with the heat off. */
static unsigned reg_sp(void)
{
    unsigned sp = sp_user;

    if (sp == 0) {
        return 0;
    }
    if (iron_docked()) {
        return sp < iron_set[TS1C_SET_PREHEAT_C] ? sp : iron_set[TS1C_SET_PREHEAT_C];
    }
    return button && now_ms - button_ms > BOOST_HOLD_MS ? iron_set[TS1C_SET_BOOST_C] : sp;
}

/* VINREG as charge.c sets it at 100x: VINREG_ABOVE_MV over the supercapacitor, in its steps and limits. */
static int32_t vinreg_mv(double vbat_mv)
{
    int32_t mv = ((int32_t)vbat_mv + VINREG_ABOVE_MV + VINREG_STEP_MV - 1) / VINREG_STEP_MV * VINREG_STEP_MV;

    return mv < VINREG_MIN_MV ? VINREG_MIN_MV : mv > VINREG_MAX_MV ? VINREG_MAX_MV : mv;
}

/* Joules into the supercapacitor, or out of it when negative: E = C V^2 / 2. */
static void cap_take(double j)
{
    double v2 = vbat_v * vbat_v + 2.0 * j / CAP_F;

    vbat_v = v2 > 0 ? sqrt(v2) : 0;
}

/* :TEMP sent: 1..400 the heat with that setpoint, on its place if it runs, 0 the heat off. */
static void iron_set_temperature(unsigned c)
{
    if (c > SETPOINT_MAX_C) {
        return;                                 /* -222 at the iron; the station never sends one */
    }
    if (sp_user == 0 && c != 0) {
        on_ms = 0;
    }
    sp_user = c;
}

static void iron_ms(void)
{
    bool docked = iron_docked();
    unsigned sp = reg_sp();
    double max = !docked ? fmin(full_w(OTG_NODE_MV), OTG_IBAT_MAX_A * vbat_v * CONVERTER_EFF)
                 : dock_charging() && dock_hv() ? heater_k() * full_w(node_mv()) : 0;
    double p = 0;

    if (sp != 0) {
        p = TIP_LOSS_W_PER_K * (sp - AMBIENT_C) + REG_GAIN_W_PER_K * (sp - tip_c);
        p = p < 0 ? 0 : p > max ? max : p;
    }
    tip_c += (p - TIP_LOSS_W_PER_K * (tip_c - AMBIENT_C)) / TIP_J_PER_K / 1000.0;
    heat_j += p / 1000.0;
    heat_ms++;
    charge_w = 0;
    if (dock_charging() && !eoc) {
        charge_w = node_mv() / 1000.0 * (dock_hv() ? dock_ibus_ma() : TS1C_DOCK_MA) / 1000.0;
        charge_w = fmin(charge_w, CHARGE_IBAT_MAX_A * vbat_v / CONVERTER_EFF);
        cap_take(charge_w * CONVERTER_EFF / 1000.0);
        if (vbat_v * 1000.0 >= CAP_FULL_MV) {
            vbat_v = CAP_FULL_MV / 1000.0;
            eoc = true;
        }
    } else if (!docked && sp != 0) {
        cap_take(-p / CONVERTER_EFF / 1000.0);
        if (vbat_v * 1000.0 < CAP_EMPTY_MV) {
            sp_user = 0;                        /* heat.c: reg stops, the supercapacitor below 2.6 V */
        }
    }
    if (vbat_v * 1000.0 < CAP_RESTART_MV) {
        eoc = false;
    }
    if (was_docked && !docked) {
        on_ms = 0;                              /* the lift */
    }
    was_docked = docked;
    if (!docked && sp_user != 0 && iron_set[TS1C_SET_OFF_S] != 0 && ++on_ms >= iron_set[TS1C_SET_OFF_S] * 1000u) {
        sp_user = 0;                            /* heat.c's off time */
    }
}

/* The telemetry words the station reads, as the iron sends them now; the heater's power is its mean since the last reading. */
static void iron_telemetry(int32_t tel[TS1C_TEL_COUNT])
{
    bool docked = iron_docked();
    unsigned sp = reg_sp();
    double p = heat_ms != 0 ? heat_j * 1000.0 / heat_ms : 0;
    double vbat_mv = vbat_v * 1000.0;
    uint32_t node = node_mv();

    heat_j = 0;
    heat_ms = 0;
    memset(tel, 0, TS1C_TEL_COUNT * sizeof(tel[0]));
    tel[TS1C_TEL_TIP_DC] = (int32_t)lround(tip_c * 10.0);
    tel[TS1C_TEL_SETPOINT_C] = (int32_t)sp_user;
    tel[TS1C_TEL_REG_SP_C] = (int32_t)sp;
    tel[TS1C_TEL_REG_SRC] = sp != 0 && docked ? TS1C_TEL_SRC_USB : TS1C_TEL_SRC_CAP;
    tel[TS1C_TEL_POWER_DW] = (int32_t)lround(p * 10.0);
    tel[TS1C_TEL_DUTY_PERMILLE] = (int32_t)lround(p * 1000.0 / (heater_k() * full_w(node)));
    tel[TS1C_TEL_VBAT_MV] = (int32_t)lround(vbat_mv);
    tel[TS1C_TEL_SC_OK] = 1;
    tel[TS1C_TEL_DOCK_MV] = (int32_t)contacts_mv();
    tel[TS1C_TEL_VERSION] = (int32_t)version_word();
    if (dock_charging()) {
        tel[TS1C_TEL_CHARGE_STATE] = eoc ? TS1C_TEL_CHARGE_EOC : TS1C_TEL_CHARGE_ON;
        tel[TS1C_TEL_VBUS_MV] = (int32_t)node;
        tel[TS1C_TEL_VINREG_MV] = vinreg_mv(vbat_mv);
        tel[TS1C_TEL_SWITCHES] = TS1C_SW_DOCK | TS1C_SW_SC8815;
        tel[TS1C_TEL_IBUS_MA] = (int32_t)lround(charge_w * 1e6 / node);
        tel[TS1C_TEL_IBAT_MA] = (int32_t)lround(charge_w * 1e6 * CONVERTER_EFF / vbat_mv);
    } else if (!docked && sp != 0) {
        tel[TS1C_TEL_CHARGE_STATE] = TS1C_TEL_CHARGE_OTG;
        tel[TS1C_TEL_VBUS_MV] = (int32_t)node;
        tel[TS1C_TEL_SWITCHES] = TS1C_SW_SC8815 | TS1C_SW_REVERSE;
        tel[TS1C_TEL_IBUS_MA] = (int32_t)lround(p * 1e6 / node);
        tel[TS1C_TEL_IBAT_MA] = (int32_t)lround(p * 1e6 / CONVERTER_EFF / vbat_mv);
    }
    if (p > 0) {
        tel[TS1C_TEL_SWITCHES] |= TS1C_SW_HEATER;
    }
}

/* ---- the link (ble_station.c) --------------------------------------------------------------------
 *
 * The station connects LINK_MS after the iron is on and one it may connect to (pair_station_may_connect(): under the
 * check any iron, otherwise the paired one), and writes the dock word and the settings first to the paired iron only,
 * as ble_station.c does in the first pass of a link. The telemetry is read every TEL_PERIOD_MS, the rate the bench reads
 * it at, and stored for any iron connected but shown (linked) only for the paired one; a write goes out WRITE_MS after it
 * is asked for, the telemetry read at once after it, and the iron takes it with the values as they are when it goes out.
 * The link ends when the station drops it (ble_station_disconnect()) or the iron goes off; the iron then forgets the dock
 * word and ends the heat the link commanded (heat.c). The iron's PD snapshot says that nothing is on its USB-C. The log
 * says what the firmware's says at the ends of a link.
 */

#define LINK_MS             1500u
#define TEL_PERIOD_MS       420u
#define WRITE_MS            30u
#define IRON_OFF_S          2400u               /* ble_station.c: the off time out of the dock it writes, not a setting */
#define REASON_TIMEOUT      0x08u               /* the link's supervision timeout: the iron went off */
#define REASON_LOCAL        0x16u               /* ended by the station */

/* The iron's BLE address as the scan reports it, and printed the way pair_station.c prints one. */
static const uint8_t iron_addr[6] = { 0x3C, 0x2A, 0x91, 0x5E, 0xC4, 0x38 };
#define ADDR_FMT            "%02X:%02X:%02X:%02X:%02X:%02X"
#define ADDR_ARGS(a)        (a)[5], (a)[4], (a)[3], (a)[2], (a)[1], (a)[0]

static struct station_link link = { .pd = { [TS1C_PDW_STATE] = PD_ST_NO_SOURCE } };
static bool connecting;                         /* the station has heard the iron and connects at connect_at */
static uint32_t connect_at;
static uint32_t read_at;                        /* the next exchange with the iron */
static bool write_pending, settings_pending, dock_pending;
static uint16_t write_value;

static bool seeking;                            /* pair_station.c: an iron is in the dock and which one it is is checked */

const struct station_link *ble_station_link(void)
{
    return &link;
}

/* pair_station_ours() of the iron on the link. */
static bool link_ours(void)
{
    return pair_station_paired() && memcmp(station_settings.iron_addr, link.addr, sizeof(link.addr)) == 0;
}

static void exchange_soon(void)
{
    if (!reached(read_at - WRITE_MS)) {
        read_at = now_ms + WRITE_MS;
    }
}

bool ble_station_set_temperature(uint16_t c)
{
    if (!link.linked || !link_ours()) {
        return false;
    }
    write_value = c;
    write_pending = true;
    link.write_busy = true;
    link.write_c = c;
    exchange_soon();
    return true;
}

bool ble_station_send_settings(void)
{
    if (!link.connected || !link_ours()) {
        return false;
    }
    settings_pending = true;
    exchange_soon();
    return true;
}

bool ble_station_send_dock(void)
{
    if (!link.connected || !link_ours()) {
        return false;
    }
    dock_pending = true;
    exchange_soon();
    return true;
}

/* The link is over: for the station, which scans again, and for the iron. */
static void link_end(unsigned reason)
{
    log_printf("ble: disconnected, reason 0x%02x\n", reason);
    link.connected = false;
    link.linked = false;
    link.pd_valid = false;
    link.write_busy = false;
    link.seq++;
    write_pending = settings_pending = dock_pending = false;
    word_valid = false;                         /* the iron forgets the dock word with the link */
    sp_user = 0;                                /* and ends the heat that came over it */
}

void ble_station_disconnect(void)
{
    if (!link.connected) {
        return;
    }
    log_printf("ble: disconnecting\n");
    link_end(REASON_LOCAL);
}

/* settings_words() of ble_station.c: after Idle Time in the dock the iron holds the lower of Preheat Temp and Idle Temp. */
static void settings_words(void)
{
    iron_set[TS1C_SET_PREHEAT_C] = ui_station_dock_idle() && station_settings.idle_c < station_settings.preheat_c
                                   ? station_settings.idle_c : station_settings.preheat_c;
    iron_set[TS1C_SET_BOOST_C] = station_settings.boost_c;
    iron_set[TS1C_SET_OFF_S] = IRON_OFF_S;
}

static bool released;                           /* pair_station.c: the paired iron is released, no link to any */

static void link_ms(void)
{
    if (!link.connected) {
        if (!iron_on || released || !(seeking || pair_station_paired())) {
            connecting = false;                 /* pair_station_may_connect(): the only iron here is the paired one */
            return;
        }
        if (!connecting) {
            connecting = true;
            connect_at = now_ms + LINK_MS;
        }
        if (!reached(connect_at)) {
            return;
        }
        connecting = false;
        memcpy(link.addr, iron_addr, sizeof(link.addr));
        link.connected = true;
        log_printf("ble: connected to " ADDR_FMT "\n", ADDR_ARGS(link.addr));
        dock_pending = settings_pending = link_ours();
        read_at = now_ms;
        return;
    }
    if (!reached(read_at)) {
        return;
    }
    if (dock_pending) {
        dock_pending = false;
        word_valid = true;
        word_in = dock_station_iron_in();
        word_mv = (uint16_t)pd_contract_mv();
        word_budget_ma = (uint16_t)pd_budget_ma();
        word_sleep = ui_station_asleep();
    }
    if (settings_pending) {
        settings_pending = false;
        settings_words();
    }
    if (write_pending) {
        write_pending = false;
        iron_set_temperature(write_value);
    }
    iron_telemetry(link.tel);
    link.tel_seq++;
    if (link_ours()) {
        link.write_busy = false;
        link.linked = true;
        link.pd_valid = true;
        link.seq++;
    }
    read_at = now_ms + TEL_PERIOD_MS;
}

/* main.c's power hold: the dock's power, or the link with the supercapacitor at CAP_EMPTY_MV or more; HOLD_OFF_MS
 * without either and the iron is off, until the dock powers it again. */
static void iron_power_ms(void)
{
    if (!iron_on) {
        if (dock_in) {
            iron_boot();
        }
        return;
    }
    if (dock_in || (link.connected && vbat_v * 1000.0 >= CAP_EMPTY_MV)) {
        hold_low = false;
    } else if (!hold_low) {
        hold_low = true;
        hold_low_ms = now_ms;
    } else if (reached(hold_low_ms + HOLD_OFF_MS)) {
        iron_on = false;
        sp_user = 0;
        if (link.connected) {
            link_end(REASON_TIMEOUT);
        }
    }
}

/* ---- the pairing (pair_station.c) ----------------------------------------------------------------
 *
 * An iron put in the dock is checked from then on, and once it is connected and the check's time has gone since the
 * docking it has followed the dock's power: CHECK_KNOWN_MS if the paired iron was on the link before the dock powered
 * its contacts, else CHECK_MS. Passed, it is stored as the paired iron, if it is not already, as pair_station.c stores
 * it, and gets the dock word and the settings. The check of a stay in the dock is done once, until the iron leaves; so
 * after a Reset with the iron docked the station connects to nobody until the iron is taken out and put back, as on the
 * station. The paired iron released (three presses of B) is disconnected and not connected to until it is taken back
 * (three presses again), an iron is put in the dock or the page is loaded again, as pair_station.c releases it.
 * Not here: the dock's power that the iron's contacts follow and its cut, and what there is no other iron or dock for --
 * the irons turned down, the 45 s of the search, the paired iron forgotten in another dock.
 */

#define CHECK_MS            8000u               /* the bench: an iron not paired yet, the waiting sign about 8 s from the docking */
/* The paired iron on the link: its contacts read unpowered, the dock powers them DOCK_POWER_MS after the docking, they
 * hold powered SETTLE_MS (600 ms) and the next reading, at most 420 ms on, passes it. */
#define CHECK_KNOWN_MS      3500u
#define DOCK_POWER_MS       2500u               /* dock_station.c: the contacts powered this long after the docking */

static bool settled;                            /* the check of this stay in the dock is over */
static bool known;                              /* the paired iron was on the link before the dock powered its contacts */
static bool confirmed;                          /* the iron passed it */
static uint32_t seek_ms;                        /* when it began */

bool pair_station_paired(void)
{
    bool any = false;

    for (unsigned i = 0; i < sizeof(station_settings.iron_addr); i++) {
        any |= station_settings.iron_addr[i] != 0;
    }
    return any;
}

bool pair_station_checking(void)
{
    return seeking;
}

bool pair_station_docked(void)
{
    return confirmed && link.connected;
}

bool pair_station_release(bool on, const char *why)
{
    if (on && !pair_station_paired()) {
        return false;
    }
    if (on != released) {
        released = on;
        log_printf("pair: " ADDR_FMT " %s (%s)\n", ADDR_ARGS(station_settings.iron_addr), on ? "released" : "taken back",
                   why);
    }
    return true;
}

bool pair_station_released(void)
{
    return released;
}

/* The connected iron has followed the dock's power. */
static void confirm(void)
{
    if (!link_ours()) {
        memcpy(station_settings.iron_addr, link.addr, sizeof(station_settings.iron_addr));
        settings_station_changed(TMOS_GetSystemClock());
        log_printf("pair: " ADDR_FMT " follows the dock power, paired\n", ADDR_ARGS(link.addr));
    } else {
        log_printf("pair: " ADDR_FMT " follows the dock power\n", ADDR_ARGS(link.addr));
    }
    confirmed = true;
    settled = true;
    seeking = false;
    ble_station_send_dock();                    /* both were held back while the iron was not the paired one */
    ble_station_send_settings();
}

static void pair_ms(void)
{
    if (!pair_station_paired()) {
        released = false;
    }
    if (!dock_station_iron_in()) {
        seeking = settled = confirmed = false;
    } else if (!seeking && !settled) {
        pair_station_release(false, "an iron in the dock");
        seeking = true;
        seek_ms = now_ms;
        known = false;
        log_printf("pair: iron in the dock, checking which\n");
    }
    if (seeking && !reached(seek_ms + DOCK_POWER_MS)) {
        known |= link.connected && link_ours();
    }
    if (seeking && link.connected && reached(seek_ms + (known ? CHECK_KNOWN_MS : CHECK_MS))) {
        confirm();
    }
    if (link.connected && (released || (!seeking && !link_ours()))) {
        ble_station_disconnect();               /* released, or a Reset forgot it */
    }
}

/* ---- the rest of the station ---------------------------------------------------------------------- */

bool dock_station_iron_in(void)
{
    return dock_in;
}

/* The charger's contract, which the dock gives at once: no 5 V first, no overcurrent. */
uint32_t pd_contract_mv(void)
{
    return charger.contract_mv;
}

uint32_t pd_budget_ma(void)
{
    return charger.budget_ma;
}

bool pd_source_hv(void)
{
    return true;
}

void pd_status_get(struct pd_status *out)
{
    *out = charger;
}

static unsigned beeps;                          /* the last buzzer_beep() the page has not played */

void buzzer_beep(unsigned count)
{
    beeps = count;
}

/* The DataFlash page of the settings (RECORD_ADDR, overrides.h), erased at the start. */
uint8_t proto_dataflash[FLASH_PAGE_SIZE] __attribute__((aligned(4))) = { [0 ... FLASH_PAGE_SIZE - 1u] = 0xFF };

bool flash_erase_page(uint32_t addr)
{
    if (addr != RECORD_ADDR) {
        return false;
    }
    memset(proto_dataflash, 0xFF, sizeof(proto_dataflash));
    return true;
}

bool flash_write(uint32_t addr, const uint8_t *data, uint16_t len)
{
    if (addr < RECORD_ADDR || addr - RECORD_ADDR + len > sizeof(proto_dataflash)) {
        return false;
    }
    memcpy(&proto_dataflash[addr - RECORD_ADDR], data, len);
    return true;
}

/* The log, which on the station is the ring that tools/ts1c.py log reads: the text the page has not taken yet. */
#define LOG_ROOM            (64u * 1024u)

static char log_text[LOG_ROOM];
static unsigned log_len;                        /* bytes in log_text */
static unsigned log_read;                       /* bytes the page has taken */

void log_printf(const char *fmt, ...)
{
    va_list ap;
    char line[256];
    int n;

    va_start(ap, fmt);
    n = vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (n <= 0) {
        return;
    }
    if ((unsigned)n >= sizeof line) {
        n = sizeof line - 1;
    }
    if (log_len + (unsigned)n >= LOG_ROOM) {    /* the page is behind: drop what it has read, then the oldest */
        memmove(log_text, log_text + log_read, log_len - log_read);
        log_len -= log_read;
        log_read = 0;
        if (log_len + (unsigned)n >= LOG_ROOM) {
            log_len = 0;
        }
    }
    memcpy(log_text + log_len, line, (unsigned)n);
    log_len += (unsigned)n;
}

/* ---- what the page calls ------------------------------------------------------------------------- */

/* ms milliseconds of the station: in each the pins, TMR2, the iron, the link, the pairing and a pass of the main loop. */
EMSCRIPTEN_KEEPALIVE void proto_step(uint32_t ms)
{
    for (uint32_t i = 0; i < ms; i++) {
        now_ms++;
        encoder_ms();
        pins_set();
        tmr2_ms();
        iron_power_ms();
        iron_ms();
        link_ms();
        pair_ms();
        ui_station_poll(now_ms);
    }
}

/* Button A (0) or B (1) of the page down or up; the firmware debounces and times it. */
EMSCRIPTEN_KEEPALIVE void proto_button(uint32_t which, uint32_t down)
{
    if (which < 2u) {
        key_down[which] = down != 0;
    }
}

/* Clicks of the encoder, + clockwise; they are turned one after another, 4 ms each. */
EMSCRIPTEN_KEEPALIVE void proto_encoder(int32_t clicks)
{
    enc_queue += clicks;
}

/* The iron put in the dock (1) or taken out (0). */
EMSCRIPTEN_KEEPALIVE void proto_dock(uint32_t in)
{
    dock_in = in != 0;
}

/* The button on the iron's handle down or up. */
EMSCRIPTEN_KEEPALIVE void proto_iron_button(uint32_t down)
{
    if (down != 0 && !button) {
        button_ms = now_ms;
        on_ms = 0;                              /* every press starts the off time again */
    }
    button = down != 0;
}

/* The panel's memory: OLED_WIDTH x OLED_HEIGHT pixels, a byte for 8 rows of a column, bit 0 on top. */
EMSCRIPTEN_KEEPALIVE const uint8_t *proto_framebuffer(void)
{
    return panel_ram;
}

/* Raised by every pixel byte the panel takes, so the page blits only a changed picture. */
EMSCRIPTEN_KEEPALIVE uint32_t proto_framebuffer_version(void)
{
    return panel_version;
}

/* The display on (oled_display(), 0xAF) or off (0xAE). */
EMSCRIPTEN_KEEPALIVE uint32_t proto_display_on(void)
{
    return panel_on;
}

/* The panel's contrast, 0..255: Back Light x 25 from the firmware. */
EMSCRIPTEN_KEEPALIVE uint32_t proto_contrast(void)
{
    return panel_contrast;
}

/*
 * The iron's tail LED, lit or not now, as led_iron.c drives it: every 500 ms lit for a share that shrinks with the
 * supercapacitor's energy, the whole period at 2.6 V, 25 ms at 4.1 V; out while the station's dock word says it sleeps
 * and while the iron is off.
 */
EMSCRIPTEN_KEEPALIVE uint32_t proto_led(void)
{
    const uint32_t period = 800u, min_on = 40u, empty = 2600, full_mv = 4100;     /* ticks of 625 us, mV */
    const uint32_t full = (full_mv * full_mv - empty * empty) / 1000u;
    uint32_t mv = (uint32_t)lround(vbat_v * 1000.0);
    uint32_t e, lit;

    mv = mv < empty ? empty : mv > full_mv ? full_mv : mv;
    e = (mv * mv - empty * empty) / 1000u;
    lit = period - e * (period - min_on) / full;
    return iron_on && !(word_valid && word_sleep) && TMOS_GetSystemClock() % period < lit;
}

/* The beeps of the last buzzer_beep() not taken yet, 0 if none: the page plays them, 100 ms at 4 kHz, 100 ms apart. */
EMSCRIPTEN_KEEPALIVE uint32_t proto_beeps(void)
{
    unsigned n = beeps;

    beeps = 0;
    return n;
}

/* The log text the page has not taken yet, as one string; empty when there is none. */
EMSCRIPTEN_KEEPALIVE const char *proto_log_take(void)
{
    const char *from = log_text + log_read;

    if (log_len >= LOG_ROOM) {
        log_len = LOG_ROOM - 1u;
    }
    log_text[log_len] = '\0';
    log_read = log_len;
    return from;
}

/* The reset, once, before the first proto_step(): the iron on in the dock, the pins at rest, then the station's interface
 * from its init. */
EMSCRIPTEN_KEEPALIVE void proto_init(void)
{
    iron_boot();
    pins_set();
    ui_station_init();
}
