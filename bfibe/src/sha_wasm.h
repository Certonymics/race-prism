#include <stdint.h>
#include <stdlib.h>

#define SHA256_DIGEST_LENGTH 32

/* Synchronous C SHA-256 for the WebAssembly build (see sha_wasm.c). */
uint8_t *SHA256(const uint8_t *d, size_t n, uint8_t *md);
