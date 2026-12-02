/* Text commands in the form of SCPI: see scpi.h. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "scpi.h"

/* ---- Text out ------------------------------------------------------------- */

void scpi_put_n(struct scpi_out *o, const char *s, unsigned n)
{
    while (n-- != 0 && o->len + 1u < o->size) {
        o->buf[o->len++] = *s++;
    }
}

void scpi_put(struct scpi_out *o, const char *s)
{
    while (*s != '\0' && o->len + 1u < o->size) {
        o->buf[o->len++] = *s++;
    }
}

void scpi_put_char(struct scpi_out *o, char c)
{
    scpi_put_n(o, &c, 1);
}

void scpi_put_uint(struct scpi_out *o, uint32_t v)
{
    char text[10];                          /* 2^32 - 1 */
    unsigned n = 0;

    do {
        text[n++] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v != 0);
    while (n != 0) {
        scpi_put_char(o, text[--n]);
    }
}

void scpi_put_int(struct scpi_out *o, int32_t v)
{
    if (v < 0) {
        scpi_put_char(o, '-');
        scpi_put_uint(o, 0u - (uint32_t)v);
    } else {
        scpi_put_uint(o, (uint32_t)v);
    }
}

void scpi_put_hex(struct scpi_out *o, uint32_t v, unsigned digits)
{
    while (digits-- != 0) {
        scpi_put_char(o, "0123456789ABCDEF"[(v >> (digits * 4u)) & 0xFu]);
    }
}

void scpi_put_bool(struct scpi_out *o, bool v)
{
    scpi_put(o, v ? "ON" : "OFF");
}

void scpi_end_line(struct scpi_out *o)
{
    if (o->len < o->size) {
        o->buf[o->len++] = '\n';
    }
}

static unsigned decimal_digits(unsigned v)
{
    unsigned n = 1;

    while (v >= 10u) {
        v /= 10u;
        n++;
    }
    return n;
}

unsigned scpi_block_room(const struct scpi_out *o)
{
    unsigned room = o->len + 1u < o->size ? o->size - 1u - o->len : 0;     /* the last byte is the LF's */

    /* the header is '#', the count of the length's digits and the length: at most as many digits as room has */
    return room > 2u + decimal_digits(room) ? room - 2u - decimal_digits(room) : 0;
}

char *scpi_put_block(struct scpi_out *o, unsigned len)
{
    unsigned digits = decimal_digits(len);
    char *data;

    if (o->len + 2u + digits + len + 1u > o->size) {
        return NULL;
    }
    scpi_put_char(o, '#');
    scpi_put_char(o, (char)('0' + digits));
    scpi_put_uint(o, len);
    data = &o->buf[o->len];
    o->len = (uint16_t)(o->len + len);
    return data;
}

/* ---- Lines in -------------------------------------------------------------- */

enum { LINE_TEXT, LINE_HASH, LINE_DIGITS, LINE_DATA };

void scpi_line_reset(struct scpi_line *l)
{
    l->len = 0;
    l->overrun = false;
    l->done = false;
    l->state = LINE_TEXT;
}

bool scpi_line_feed(struct scpi_line *l, uint8_t c)
{
    if (l->done) {
        scpi_line_reset(l);
    }
    switch (l->state) {
    case LINE_DATA:                         /* a block's byte, whatever it is */
        if (--l->left == 0) {
            l->state = LINE_TEXT;
        }
        break;
    case LINE_HASH:                         /* #<n>: n digits of the length follow; #0 and anything else are text */
        if (c >= '1' && c <= '9') {
            l->digits = (uint8_t)(c - '0');
            l->left = 0;
            l->state = LINE_DIGITS;
            break;
        }
        l->state = LINE_TEXT;
        goto text;
    case LINE_DIGITS:
        if (c >= '0' && c <= '9') {
            l->left = l->left * 10u + (uint32_t)(c - '0');
            if (--l->digits == 0) {
                l->state = l->left != 0 ? LINE_DATA : LINE_TEXT;
            }
            break;
        }
        l->state = LINE_TEXT;
        goto text;
    default:
    text:
        if (c == '\n') {
            l->done = true;
            return true;
        }
        if (c == '\r') {
            return false;
        }
        if (c == '#') {
            l->state = LINE_HASH;
        }
        break;
    }
    if (l->len < l->size) {
        l->buf[l->len++] = (char)c;
    } else {
        l->overrun = true;
    }
    return false;
}

/* An integer's sign and magnitude, as scpi_parse_int() takes it. */
static bool parse_number(const char *p, unsigned n, bool *neg, uint32_t *mag)
{
    const char *end = p + n;
    uint32_t base = 10u;
    uint32_t v = 0;

    *neg = false;
    if (p < end && (*p == '+' || *p == '-')) {
        *neg = *p++ == '-';
    }
    if (end - p > 2 && p[0] == '0' && (p[1] | 0x20) == 'x') {
        base = 16u;
        p += 2;
    }
    if (p == end) {
        return false;
    }
    for (; p < end; p++) {
        uint32_t c = (uint32_t)(uint8_t)*p;
        uint32_t d;

        if (c >= '0' && c <= '9') {
            d = c - '0';
        } else if (base == 16u && (c | 0x20u) >= 'a' && (c | 0x20u) <= 'f') {
            d = (c | 0x20u) - 'a' + 10u;
        } else {
            return false;
        }
        if (v > (0xFFFFFFFFu - d) / base) {
            return false;
        }
        v = v * base + d;
    }
    *mag = v;
    return true;
}

bool scpi_parse_int(const char *p, unsigned n, int32_t *v)
{
    bool neg;
    uint32_t mag;

    if (!parse_number(p, n, &neg, &mag) || (neg && mag > 0x80000000u)) {
        return false;
    }
    *v = (int32_t)(neg ? 0u - mag : mag);
    return true;
}

/* ---- Commands ---------------------------------------------------------------- */

static bool is_space(char c)
{
    return c == ' ' || c == '\t';
}

static char upper(char c)
{
    return c >= 'a' && c <= 'z' ? (char)(c - 'a' + 'A') : c;
}

/* p at a '#': past the definite block that starts there, or p + 1 if none does (the '#' is text). */
static const char *skip_block(const char *p, const char *end)
{
    const char *q = p + 2;
    unsigned digits;
    uint32_t len = 0;

    if (end - p < 2 || p[1] < '1' || p[1] > '9') {
        return p + 1;
    }
    digits = (unsigned)(p[1] - '0');
    if ((unsigned)(end - q) < digits) {
        return p + 1;
    }
    for (; digits != 0; digits--, q++) {
        if (*q < '0' || *q > '9') {
            return p + 1;
        }
        len = len * 10u + (uint32_t)(*q - '0');
    }
    return (uint32_t)(end - q) >= len ? q + len : p + 1;
}

/* The first sep in [p, end) outside a block, or end. */
static const char *find(const char *p, const char *end, char sep)
{
    while (p < end && *p != sep) {
        p = *p == '#' ? skip_block(p, end) : p + 1;
    }
    return p;
}

static const char *error_text(int16_t code)
{
    switch (code) {
    case SCPI_ERR_MISSING_PARAM:
        return "Missing parameter";
    case SCPI_ERR_UNDEFINED_HEADER:
        return "Undefined header";
    case SCPI_ERR_SETTINGS_CONFLICT:
        return "Settings conflict";
    case SCPI_ERR_DATA_RANGE:
        return "Data out of range";
    case SCPI_ERR_MEMORY:
        return "Memory error";
    case SCPI_ERR_OVERRUN:
        return "Input buffer overrun";
    default:
        return "No error";
    }
}

void scpi_error(struct scpi *s, int16_t code)
{
    if (s->err_count < SCPI_ERRORS) {
        s->errors[(s->err_first + s->err_count) % SCPI_ERRORS] = code;
        s->err_count++;
    }
    if (s->on_error != NULL) {
        s->on_error(code, error_text(code), s->head, s->head_len);
    }
}

/*
 * The next parameter, [*p, *end) without the white space around it, up to *stop (its ',' or the end of the command);
 * false with -109 if there is none.
 */
static bool next_arg(struct scpi *s, const char **p, const char **end, const char **stop)
{
    const char *a = s->arg_at;
    const char *e;

    while (a < s->arg_end && is_space(*a)) {
        a++;
    }
    e = find(a, s->arg_end, ',');
    *stop = e;
    s->arg_at = e < s->arg_end ? e + 1 : e;
    while (e > a && is_space(e[-1])) {
        e--;
    }
    if (a >= e) {
        scpi_error(s, SCPI_ERR_MISSING_PARAM);
        return false;
    }
    *p = a;
    *end = e;
    return true;
}

bool scpi_arg_int(struct scpi *s, int32_t min, int32_t max, int32_t *v)
{
    const char *p, *end, *stop;
    bool neg;
    uint32_t mag;
    int32_t value;

    if (!next_arg(s, &p, &end, &stop)) {
        return false;
    }
    if (!parse_number(p, (unsigned)(end - p), &neg, &mag) || mag > (neg ? 0x80000000u : 0x7FFFFFFFu)) {
        scpi_error(s, SCPI_ERR_DATA_RANGE);
        return false;
    }
    value = (int32_t)(neg ? 0u - mag : mag);
    if (value < min || value > max) {
        scpi_error(s, SCPI_ERR_DATA_RANGE);
        return false;
    }
    *v = value;
    return true;
}

bool scpi_arg_uint(struct scpi *s, uint32_t min, uint32_t max, uint32_t *v)
{
    const char *p, *end, *stop;
    bool neg;
    uint32_t mag;

    if (!next_arg(s, &p, &end, &stop)) {
        return false;
    }
    if (!parse_number(p, (unsigned)(end - p), &neg, &mag) || neg || mag < min || mag > max) {
        scpi_error(s, SCPI_ERR_DATA_RANGE);
        return false;
    }
    *v = mag;
    return true;
}

/* [p, end) is word, whatever its case. */
static bool word_is(const char *p, const char *end, const char *word)
{
    for (; p < end && *word != '\0'; p++, word++) {
        if (upper(*p) != *word) {
            return false;
        }
    }
    return p == end && *word == '\0';
}

bool scpi_arg_bool(struct scpi *s, bool *v)
{
    const char *p, *end, *stop;

    if (!next_arg(s, &p, &end, &stop)) {
        return false;
    }
    if (word_is(p, end, "ON") || word_is(p, end, "1")) {
        *v = true;
    } else if (word_is(p, end, "OFF") || word_is(p, end, "0")) {
        *v = false;
    } else {
        scpi_error(s, SCPI_ERR_DATA_RANGE);
        return false;
    }
    return true;
}

bool scpi_arg_choice_int(struct scpi *s, const char *const *words, unsigned n, int32_t min, int32_t max,
                         unsigned *index, int32_t *v)
{
    const char *p, *end, *stop;
    bool neg;
    uint32_t mag;

    if (!next_arg(s, &p, &end, &stop)) {
        return false;
    }
    for (unsigned i = 0; i < n; i++) {
        if (word_is(p, end, words[i])) {
            *index = i;
            return true;
        }
    }
    if (v != NULL && parse_number(p, (unsigned)(end - p), &neg, &mag) && mag <= (neg ? 0x80000000u : 0x7FFFFFFFu)) {
        int32_t value = (int32_t)(neg ? 0u - mag : mag);

        if (value >= min && value <= max) {
            *index = n;
            *v = value;
            return true;
        }
    }
    scpi_error(s, SCPI_ERR_DATA_RANGE);
    return false;
}

bool scpi_arg_choice(struct scpi *s, const char *const *words, unsigned n, unsigned *index)
{
    return scpi_arg_choice_int(s, words, n, 0, 0, index, NULL);
}

bool scpi_arg_present(struct scpi *s)
{
    const char *a = s->arg_at;

    while (a < s->arg_end && is_space(*a)) {
        a++;
    }
    return a < s->arg_end;
}

bool scpi_arg_block(struct scpi *s, const uint8_t **data, unsigned *len)
{
    const char *p, *end, *stop, *q;

    if (!next_arg(s, &p, &end, &stop)) {
        return false;
    }
    /* the block's bytes may end in white space that next_arg() took off: skip_block() measures it again */
    q = *p == '#' ? skip_block(p, stop) : p;
    if (q == p + 1 || q < end) {
        scpi_error(s, SCPI_ERR_DATA_RANGE);
        return false;
    }
    p += 2 + (p[1] - '0');
    *data = (const uint8_t *)p;
    *len = (unsigned)(q - p);
    return true;
}

struct scpi_out *scpi_reply(struct scpi *s)
{
    if (s->replied) {
        scpi_put_char(&s->out, ';');
    }
    s->replied = true;
    return &s->out;
}

void scpi_cmd_syst_err(struct scpi *s)
{
    struct scpi_out *o = scpi_reply(s);
    int16_t code = SCPI_NO_ERROR;

    if (s->err_count != 0) {
        code = s->errors[s->err_first];
        s->err_first = (uint8_t)((s->err_first + 1u) % SCPI_ERRORS);
        s->err_count--;
    }
    scpi_put_int(o, code);
    scpi_put(o, ",\"");
    scpi_put(o, error_text(code));
    scpi_put_char(o, '"');
}

/* One command, [p, end) of a line: its header looked up, then run. */
static void run(struct scpi *s, const char *p, const char *end)
{
    const char *h;

    while (p < end && is_space(*p)) {
        p++;
    }
    if (p == end) {
        return;                             /* an empty command: two ';' in a row, or one at the end */
    }
    if (*p == ':') {
        p++;
    }
    for (h = p; p < end && !is_space(*p); p++) {
    }
    s->head = h;
    s->head_len = (uint8_t)(p - h);
    s->arg_at = p;
    s->arg_end = end;
    for (unsigned i = 0; i < s->ncmds; i++) {
        if (word_is(h, p, s->cmds[i].header)) {
            s->cmd = &s->cmds[i];
            s->cmds[i].run(s);
            return;
        }
    }
    scpi_error(s, SCPI_ERR_UNDEFINED_HEADER);
}

void scpi_execute(struct scpi *s, const char *line, unsigned len)
{
    const char *end = line + len;

    s->replied = false;
    for (const char *p = line; ; p++) {
        const char *stop = find(p, end, ';');

        run(s, p, stop);
        if (stop == end) {
            break;
        }
        p = stop;
    }
    if (s->replied) {
        scpi_end_line(&s->out);
    }
}

void scpi_input(struct scpi *s, const uint8_t *data, unsigned len)
{
    if (s->line.buf == NULL) {
        s->line.buf = s->line_buf;
        s->line.size = sizeof(s->line_buf);
    }
    while (len-- != 0) {
        if (!scpi_line_feed(&s->line, *data++)) {
            continue;
        }
        if (s->line.overrun) {
            s->head = s->line.buf;
            s->head_len = 0;
            scpi_error(s, SCPI_ERR_OVERRUN);
        } else {
            scpi_execute(s, s->line.buf, s->line.len);
        }
    }
}

void scpi_reset(struct scpi *s)
{
    scpi_line_reset(&s->line);
    s->out.len = 0;
    s->err_first = 0;
    s->err_count = 0;
}
