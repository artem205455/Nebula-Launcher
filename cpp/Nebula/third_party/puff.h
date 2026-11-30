/*
 * puff.h — the interface of the reference inflate in puff.c.
 *
 * puff.c ships without this header in the zlib repository; it is part of the
 * same distribution (zlib licence, see puff.c). Only the one entry point the
 * launcher uses is declared here.
 */
#ifndef PUFF_H
#define PUFF_H

#include <stdio.h>

#define NIL 0

/* Decompress the raw deflate stream in `source` (`sourcelen` bytes available)
 * into `dest`, whose capacity is `*destlen`. On return `*destlen` is the number
 * of bytes written and `*sourcelen` the number of bytes consumed. Returns 0 on
 * success, a negative value for a malformed stream, or a positive value when
 * the output does not fit. */
#ifdef __cplusplus
extern "C" {
#endif
int puff(unsigned char *dest, unsigned long *destlen, const unsigned char *source,
         unsigned long *sourcelen);
#ifdef __cplusplus
}
#endif

#endif /* PUFF_H */
