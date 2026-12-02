/*
 * The application's USB device: a CDC-ACM serial port (a tty on the host) that carries the text commands of
 * fw/common/scpi.c, polled from the main loop like usb.c. The lines a host writes run against the session's table, the
 * replies go back on the same port; DTR rising (the port opened) starts a new session, as a new Bluetooth link does.
 */

#ifndef CDC_H
#define CDC_H

#include "scpi.h"

/*
 * Connects to the bus with the session s, whose table, reply text and name the caller has set: the replies are sent
 * from s->out, a line's whole reply before the next line runs.
 */
void cdc_init(struct scpi *s);

/* Handles at most one pending USB event; the lines a packet of the host brings run in it, while no reply waits to go out. */
void cdc_poll(void);

#endif
