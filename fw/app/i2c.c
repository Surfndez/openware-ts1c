/*
 * Software I2C master of the iron and the station, see i2c.h. The stock firmware drives the buses push-pull (SCL
 * always, SDA while it writes: GPIO_ModeOut_PP_20mA) and turns SDA into an input with the pull-up
 * to read (the iron's i2c1_ReadByte 0x6628, i2c2_ReadByte 0xA298; the station's 0x7714..0x7988); here no line is ever
 * driven high. PD_DRV stays 0 on the bus pins: on an input it would switch on the pull-down.
 */

#include "i2c.h"

#define HALF_BIT_SPINS      20u     /* >= 8 us at 32 MHz (14 cycles a spin): about 50 kHz */
#define SCL_RISE_SPINS      2000u   /* a released SCL must read high within this (>= 250 us) */
#define RECOVERY_CLOCKS     9u

#if defined(BOARD_IRON)
const struct i2c_bus i2c_sensors = { GPIO_PB, 1u << 9, GPIO_PA, 1u << 7 };
const struct i2c_bus i2c_charger = { GPIO_PB, 1u << 16, GPIO_PB, 1u << 17 };
#else
const struct i2c_bus i2c_pd = { GPIO_PB, 1u << 1, GPIO_PB, 1u << 2 };
#endif

static void half_bit(void)
{
    for (volatile uint32_t n = HALF_BIT_SPINS; n != 0; n--) {
    }
}

static void sda_low(const struct i2c_bus *bus)
{
    bus->sda_port->dir |= bus->sda;
}

static void sda_release(const struct i2c_bus *bus)
{
    bus->sda_port->dir &= ~bus->sda;
}

static bool sda_high(const struct i2c_bus *bus)
{
    return (bus->sda_port->pin & bus->sda) != 0;
}

static void scl_low(const struct i2c_bus *bus)
{
    bus->scl_port->dir |= bus->scl;
}

/* Release SCL and wait for it to rise: the pull-up, or a slave stretching the clock. */
static bool scl_release(const struct i2c_bus *bus)
{
    bus->scl_port->dir &= ~bus->scl;
    for (uint32_t n = 0; n < SCL_RISE_SPINS; n++) {
        if (bus->scl_port->pin & bus->scl) {
            return true;
        }
    }
    return false;
}

/* Also a repeated start: entered with SCL low after an ACK, or with the bus idle. */
static bool start(const struct i2c_bus *bus)
{
    sda_release(bus);
    half_bit();
    if (!scl_release(bus)) {
        return false;
    }
    half_bit();
    sda_low(bus);
    half_bit();
    scl_low(bus);
    half_bit();
    return true;
}

static void stop(const struct i2c_bus *bus)
{
    sda_low(bus);
    half_bit();
    (void)scl_release(bus);
    half_bit();
    sda_release(bus);
    half_bit();
}

/* Clock one bit out (value) or in (returned); SCL is low before and after. */
static bool clock_bit(const struct i2c_bus *bus, bool value, bool *ok)
{
    bool in;

    if (value) {
        sda_release(bus);
    } else {
        sda_low(bus);
    }
    half_bit();
    if (!scl_release(bus)) {
        *ok = false;
    }
    half_bit();
    in = sda_high(bus);
    scl_low(bus);
    return in;
}

/* Send a byte; true if the slave acknowledged it. */
static bool send(const struct i2c_bus *bus, uint8_t byte)
{
    bool ok = true;

    for (int i = 7; i >= 0; i--) {
        (void)clock_bit(bus, (byte >> i) & 1u, &ok);
    }
    bool nack = clock_bit(bus, true, &ok);
    return ok && !nack;
}

static uint8_t receive(const struct i2c_bus *bus, bool ack, bool *ok)
{
    uint8_t byte = 0;

    for (int i = 0; i < 8; i++) {
        byte = (uint8_t)(byte << 1 | clock_bit(bus, true, ok));
    }
    (void)clock_bit(bus, !ack, ok);
    sda_release(bus);
    return byte;
}

void i2c_init(const struct i2c_bus *bus)
{
    bus->scl_port->clr = bus->scl;              /* the latches stay 0: an output pulls low */
    bus->sda_port->clr = bus->sda;
    bus->scl_port->pd_drv &= ~bus->scl;
    bus->sda_port->pd_drv &= ~bus->sda;
    bus->scl_port->pu |= bus->scl;
    bus->sda_port->pu |= bus->sda;
    sda_release(bus);
    (void)scl_release(bus);
    half_bit();
    for (unsigned n = 0; n < RECOVERY_CLOCKS && !sda_high(bus); n++) {
        scl_low(bus);
        half_bit();
        (void)scl_release(bus);
        half_bit();
    }
    stop(bus);
}

bool i2c_read(const struct i2c_bus *bus, uint8_t addr7, uint8_t reg, uint8_t *buf, unsigned len)
{
    bool ok = start(bus) && send(bus, (uint8_t)(addr7 << 1)) && send(bus, reg)
              && start(bus) && send(bus, (uint8_t)(addr7 << 1 | 1u));

    for (unsigned i = 0; ok && i < len; i++) {
        buf[i] = receive(bus, i + 1u < len, &ok);
    }
    stop(bus);
    return ok;
}

bool i2c_write_buf(const struct i2c_bus *bus, uint8_t addr7, uint8_t reg, const uint8_t *buf, unsigned len)
{
    bool ok = start(bus) && send(bus, (uint8_t)(addr7 << 1)) && send(bus, reg);

    for (unsigned i = 0; ok && i < len; i++) {
        ok = send(bus, buf[i]);
    }
    stop(bus);
    return ok;
}

bool i2c_write(const struct i2c_bus *bus, uint8_t addr7, uint8_t reg, uint8_t value)
{
    return i2c_write_buf(bus, addr7, reg, &value, 1);
}
