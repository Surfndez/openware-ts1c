/*
 * Memory functions the toolchain has no C library for: __aeabi_memcpy is called by the WCH BLE
 * library (armcc's helper, not in libgcc).
 */

#include <stddef.h>
#include <stdint.h>

void __aeabi_memcpy(void *dst, const void *src, size_t n);

void __aeabi_memcpy(void *dst, const void *src, size_t n)
{
    uint8_t *d = dst;
    const uint8_t *s = src;

    while (n-- != 0) {
        *d++ = *s++;
    }
}
