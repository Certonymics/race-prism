/*
 * Zeroisation helpers for secrets held in byte buffers and GMP integers.
 */

#pragma once
#include <gmp.h>
#include <stddef.h>

/* A memset the compiler cannot drop as a dead store. */
static inline void bf_memzero(void *ptr, size_t len) {
  volatile unsigned char *p = (volatile unsigned char *)ptr;
  if (p == NULL) {
    return;
  }
  while (len--) {
    *p++ = 0;
  }
}

/*
 * Zero every allocated limb of x, then mpz_clear it. GMP frees without
 * clearing, so mpz_clear alone leaves the value in freed memory.
 */
static inline void bf_mpz_wipe_clear(mpz_t x) {
  bf_memzero(x->_mp_d, (size_t)x->_mp_alloc * sizeof(mp_limb_t));
  mpz_clear(x);
}
