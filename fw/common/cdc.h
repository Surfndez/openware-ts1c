/*
 * The USB device of the application and of the loader: a CDC-ACM serial port (a tty on the host) that carries the text
 * commands of fw/common/scpi.c, polled from the main loop. The lines a host writes run against the session's table, the
 * replies go back on the same port; DTR rising (the port opened) starts a new session, as a new Bluetooth link does.
 * The two images differ in the product string only: "ts1c app", and "ts1c loader" in the loader's build (TS1C_LOADER).
 */

#ifndef CDC_H
#define CDC_H

#include <stdbool.h>

#include "scpi.h"

/*
 * Connects to the bus with the session s, whose table, reply text and name the caller has set: the replies are sent
 * from s->out, a line's whole reply before the next line runs.
 */
void cdc_init(struct scpi *s);

/* Handles at most one pending USB event; the lines a packet of the host brings run in it, while no reply waits to go out. */
void cdc_poll(void);

/* The host has opened the port (DTR rising) or sent bytes to it since cdc_init(). */
bool cdc_host_seen(void);

/* Pull-up off, then a pause long enough for the host to notice the disconnect. */
void cdc_off(void);

#endif
