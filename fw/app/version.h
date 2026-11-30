/*
 * The firmware version. The application image carries it as a NUL-terminated string, the output of
 * git describe (the Makefile's VERSION): "v0.1.0" on a tagged commit, "v0.1.0-3-gabc1234-dirty" after it,
 * a bare hash before the first tag. The address of the string is the word at APP_VERSION_PTR_ADDR.
 */

#ifndef VERSION_H
#define VERSION_H

#include <stdint.h>

/* Bit 31 of version_word(): the build is not exactly a tagged release. */
#define TS1C_VERSION_DEV    0x80000000u

/* The string in this image's flash. */
const char *version_string(void);

/* X << 16 | Y << 8 | Z of the leading "vX.Y.Z" of the string, TS1C_VERSION_DEV if anything follows it; 0.0.0 with
 * TS1C_VERSION_DEV without one. */
uint32_t version_word(void);

/* Writes "vX.Y.Z" for the numbers of a version_word() and a NUL at s, returns the position of the NUL. */
char *version_put(char *s, uint32_t word);

#endif
