/*
 * Text commands in the form of SCPI (docs/development.md, "Bluetooth demo"): splitting the input into lines, running
 * a line of commands against a table of headers, their parameters, the reply line and the error queue; and what a
 * client builds a command line and reads a reply with. No board code and no log, so that any image can take it.
 *
 * A line ends at LF, CR is dropped. Its commands are separated by ';', each absolute: an optional leading ':', the
 * header in the table's form (the case does not matter, there are no long forms), then the parameters after white
 * space, separated by ','. A parameter is an integer (decimal, or 0x and hex digits), a boolean (ON, OFF, 1, 0) or an
 * IEEE 488.2 definite block #<n><len><len bytes>, whose bytes may be anything, LF and ';' too. The replies of a line's
 * queries go out as one line, joined by ';' and ended by LF; a line without queries gets none. Errors go to a queue
 * of SCPI_ERRORS, read by :SYST:ERR? (scpi_cmd_syst_err()), oldest first.
 */

#ifndef SCPI_H
#define SCPI_H

#include <stdbool.h>
#include <stdint.h>

#define SCPI_LINE_MAX               256u    /* a command line without its LF; a longer one is dropped whole (-363) */
#define SCPI_ERRORS                 8u      /* the error queue; an error that finds it full is dropped */

#define SCPI_NO_ERROR               0
#define SCPI_ERR_MISSING_PARAM      (-109)
#define SCPI_ERR_UNDEFINED_HEADER   (-113)
#define SCPI_ERR_SETTINGS_CONFLICT  (-221)  /* a valid command the device cannot do in its state now */
#define SCPI_ERR_DATA_RANGE         (-222)  /* also a parameter that is not a number or a boolean where one is wanted */
#define SCPI_ERR_OVERRUN            (-363)

/* ---- Text out ------------------------------------------------------------- */

/*
 * Text written into buf[0, size): a reply line or a client's command line. The last byte is kept for the LF of
 * scpi_end_line(), so a line cut short at the end of buf still ends.
 */
struct scpi_out {
    char *buf;
    uint16_t size;
    uint16_t len;
};

void scpi_put(struct scpi_out *o, const char *s);
void scpi_put_n(struct scpi_out *o, const char *s, unsigned n);
void scpi_put_char(struct scpi_out *o, char c);
void scpi_put_int(struct scpi_out *o, int32_t v);
void scpi_put_uint(struct scpi_out *o, uint32_t v);
void scpi_put_hex(struct scpi_out *o, uint32_t v, unsigned digits);    /* upper case, no prefix */
void scpi_put_bool(struct scpi_out *o, bool v);                         /* ON or OFF */
void scpi_end_line(struct scpi_out *o);                                 /* the LF */

/* ---- Lines in -------------------------------------------------------------- */

/* Input split into lines: LF ends one, CR is dropped, a definite block is taken whole, whatever bytes it holds. */
struct scpi_line {
    char *buf;
    uint16_t size;
    uint16_t len;
    bool overrun;               /* the line was longer than size: what did not fit is dropped */
    bool done;                  /* the last byte ended a line: the next one starts a new line */
    uint8_t state;
    uint8_t digits;             /* of a block's length still to come */
    uint32_t left;              /* a block's length, then its bytes still to come */
};

/* One byte of input; true when it ended a line: buf[0, len) holds it, overrun says it was cut. */
bool scpi_line_feed(struct scpi_line *l, uint8_t c);

/* Forget a line begun: the next byte starts a new one. */
void scpi_line_reset(struct scpi_line *l);

/*
 * An integer at p[0, n): an optional sign, then decimal digits or 0x and hex digits, nothing else. Values from -2^31
 * to 2^32 - 1 are taken, the ones above 2^31 - 1 wrap (an unsigned 32-bit word in an int32_t).
 */
bool scpi_parse_int(const char *p, unsigned n, int32_t *v);

/* ---- Commands ---------------------------------------------------------------- */

struct scpi;

struct scpi_cmd {
    const char *header;         /* upper case, without the leading ':': "*IDN?", "MEAS?", "SETT:PREHEAT" */
    void (*run)(struct scpi *s);
    uint8_t arg;                /* for run(), which may serve several headers */
};

struct scpi {
    /* The owner's: the table, the text the replies go to and, if not NULL, a function told of every error queued
     * (head[0, head_len) is the header of the command, head_len 0 for an input overrun). */
    const struct scpi_cmd *cmds;
    uint8_t ncmds;
    struct scpi_out out;
    void (*on_error)(int16_t code, const char *text, const char *head, unsigned head_len);
    /* The parser's. */
    char line_buf[SCPI_LINE_MAX];
    struct scpi_line line;
    const struct scpi_cmd *cmd; /* the command running */
    const char *head;
    uint8_t head_len;
    const char *arg_at;         /* its parameters not yet taken */
    const char *arg_end;
    bool replied;               /* the line has a reply part already */
    int16_t errors[SCPI_ERRORS];
    uint8_t err_first;
    uint8_t err_count;
};

/* Bytes of input: every line they end is run (scpi_execute()), a line too long queues -363. */
void scpi_input(struct scpi *s, const uint8_t *data, unsigned len);

/* Runs the commands of one line (without its LF); the replies, if any, go to s->out as one line. */
void scpi_execute(struct scpi *s, const char *line, unsigned len);

/* A new session (a new link): the line begun, the replies not sent (out.len 0) and the error queue are forgotten. */
void scpi_reset(struct scpi *s);

/* For a command's run(). */
void scpi_error(struct scpi *s, int16_t code);
/* The next parameter: false, with the error queued, if there is none (-109) or it is not one in [min, max] (-222). */
bool scpi_arg_int(struct scpi *s, int32_t min, int32_t max, int32_t *v);
bool scpi_arg_bool(struct scpi *s, bool *v);
bool scpi_arg_block(struct scpi *s, const uint8_t **data, unsigned *len);
/* A query's reply: its part of the reply line begins (after a ';' unless it is the first); write it to the text returned. */
struct scpi_out *scpi_reply(struct scpi *s);

/* :SYST:ERR?: the oldest error of the queue, taken off it, as <code>,"<text>"; 0,"No error" if there is none. */
void scpi_cmd_syst_err(struct scpi *s);

#endif
