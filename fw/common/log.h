/* Text log in the NOINIT ring buffer, read over USB with tools/ts1c.py log (:LOG?, :LOG:ALL?). Linked into the application only. */

#ifndef LOG_H
#define LOG_H

#include <stdbool.h>
#include <stddef.h>

/* Keep the old contents when the ring is valid (they survive every reset but power-on), else empty it and the read position of :LOG?. */
void log_init(void);

/* log_init emptied the ring: its RAM had been lost, the chip was powered up rather than reset. */
extern bool log_new;

void log_write(const char *s, size_t n);

/*
 * Append the formatted text; the caller writes the '\n'. Supports %s %c %d %u %x %X %%, a width and
 * the '0' flag; 'l' is accepted and ignored (everything is 32-bit).
 */
void log_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#endif
