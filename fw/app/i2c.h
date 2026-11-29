/*
 * Software I2C master of the iron and the station (the CH579 has no I2C master), open drain by direction: a line is
 * pulled low by making it an output with its latch at 0 and released by making it an input, with the
 * internal pull-up on as the stock firmware has it on SDA. About 50 kHz, within standard mode; a slave
 * may stretch the clock for a short while.
 *   - the iron's sensor bus: SCL PB9, SDA PA7 (FUSB302 0x22; no accelerometer answers on it);
 *   - the iron's charger bus: SCL PB16, SDA PB17 (SC8815 0x74);
 *   - the station's PD bus: SCL PB1, SDA PB2 (ET7301B, FUSB302B-compatible, 0x22).
 * One bus, one context: the station's bus and the iron's sensor bus from pd_init(), then only from the PD interrupt
 * (pd.c), the iron's charger bus only from the main loop. A bus changes the DIR register of its pins' port by read-modify-write and always leaves its lines
 * released, so another context that writes the same DIR register must not run while it is in use.
 */

#ifndef I2C_H
#define I2C_H

#include <stdbool.h>
#include <stdint.h>

/* The registers of one GPIO port of the CH579, in their order from R32_Px_DIR. */
struct gpio_port {
    volatile uint32_t dir;          /* 1 = output */
    volatile uint32_t pin;
    volatile uint32_t out;
    volatile uint32_t clr;          /* write 1: clear the output latch */
    volatile uint32_t pu;           /* pull-up */
    volatile uint32_t pd_drv;       /* input: pull-down; output: 20 mA drive */
};

#define GPIO_PA     ((struct gpio_port *)0x400010A0u)
#define GPIO_PB     ((struct gpio_port *)0x400010C0u)

struct i2c_bus {
    struct gpio_port *scl_port;
    uint32_t scl;
    struct gpio_port *sda_port;
    uint32_t sda;
};

#if defined(BOARD_IRON)
extern const struct i2c_bus i2c_sensors;    /* FUSB302 */
extern const struct i2c_bus i2c_charger;    /* SC8815 */
#else
extern const struct i2c_bus i2c_pd;         /* ET7301B */
#endif

/* Release both lines and clock out a slave left holding SDA low by a reset in the middle of a read. */
void i2c_init(const struct i2c_bus *bus);

/* Read len bytes from register reg on, one transaction with a repeated start; false on a NACK or a stuck SCL. */
bool i2c_read(const struct i2c_bus *bus, uint8_t addr7, uint8_t reg, uint8_t *buf, unsigned len);

/* Write one register; false on a NACK or a stuck SCL. */
bool i2c_write(const struct i2c_bus *bus, uint8_t addr7, uint8_t reg, uint8_t value);

/* Write len bytes from register reg on in one transaction (into a FIFO register: all of them to it); false as above. */
bool i2c_write_buf(const struct i2c_bus *bus, uint8_t addr7, uint8_t reg, const uint8_t *buf, unsigned len);

#endif
