/* The firmware version: the string in the image and the number made of it; see version.h. */

#include "../common/ts1c.h"
#include "version.h"

const char *version_string(void)
{
    return *(const char *const volatile *)APP_VERSION_PTR_ADDR;
}

uint32_t version_word(void)
{
    const char *s = version_string();
    uint32_t n[3] = { 0, 0, 0 };

    if (*s != 'v') {
        return TS1C_VERSION_DEV;
    }
    s++;
    for (unsigned i = 0; i < 3; i++) {
        if (*s < '0' || *s > '9') {
            return TS1C_VERSION_DEV;
        }
        while (*s >= '0' && *s <= '9') {
            n[i] = n[i] * 10u + (uint32_t)(*s++ - '0');
        }
        if (i < 2) {
            if (*s != '.') {
                return TS1C_VERSION_DEV;
            }
            s++;
        }
    }
    return n[0] << 16 | n[1] << 8 | n[2] | (*s != '\0' ? TS1C_VERSION_DEV : 0u);
}

static char *put_number(char *s, uint32_t v)
{
    char digits[10];
    unsigned n = 0;

    do {
        digits[n++] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v != 0);
    while (n != 0) {
        *s++ = digits[--n];
    }
    return s;
}

char *version_put(char *s, uint32_t word)
{
    *s++ = 'v';
    s = put_number(s, word >> 16 & 0x7FFFu);
    *s++ = '.';
    s = put_number(s, word >> 8 & 0xFFu);
    *s++ = '.';
    s = put_number(s, word & 0xFFu);
    *s = '\0';
    return s;
}
