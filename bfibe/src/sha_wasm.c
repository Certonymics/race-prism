/*
 * SHA-256 (FIPS 180-4) in portable C for the WebAssembly build.
 *
 * The WASM build used to call crypto.subtle.digest, which is asynchronous.
 * That needed -sASYNCIFY, made every export return before its work was done,
 * and on failure left the digest unwritten, which bf_encrypt then used to
 * mask the random seed. This version is synchronous and cannot fail.
 *
 * Only SHA-256 is provided; security.c accepts only level 3 under
 * __EMSCRIPTEN__.
 */
#include "sha_wasm.h"

#include <string.h>

typedef struct {
  uint32_t state[8];
  uint64_t bit_len;
  uint8_t block[64];
  size_t block_len;
} sha256_ctx;

static const uint32_t K256[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1,
    0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
    0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786,
    0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
    0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
    0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
    0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a,
    0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
    0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

static uint32_t rotr(uint32_t x, unsigned n) { return (x >> n) | (x << (32 - n)); }

static void sha256_compress(uint32_t state[8], const uint8_t block[64]) {
  uint32_t w[64];
  for (int i = 0; i < 16; i++) {
    w[i] = ((uint32_t)block[4 * i] << 24) | ((uint32_t)block[4 * i + 1] << 16) |
           ((uint32_t)block[4 * i + 2] << 8) | (uint32_t)block[4 * i + 3];
  }
  for (int i = 16; i < 64; i++) {
    uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
    uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }

  uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
  uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
  for (int i = 0; i < 64; i++) {
    uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
    uint32_t ch = (e & f) ^ (~e & g);
    uint32_t t1 = h + S1 + ch + K256[i] + w[i];
    uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
    uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
    uint32_t t2 = S0 + maj;
    h = g;
    g = f;
    f = e;
    e = d + t1;
    d = c;
    c = b;
    b = a;
    a = t1 + t2;
  }
  state[0] += a;
  state[1] += b;
  state[2] += c;
  state[3] += d;
  state[4] += e;
  state[5] += f;
  state[6] += g;
  state[7] += h;

  volatile uint32_t *vw = w;
  for (int i = 0; i < 64; i++) vw[i] = 0;
}

static void sha256_init(sha256_ctx *ctx) {
  static const uint32_t iv[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  memcpy(ctx->state, iv, sizeof(iv));
  ctx->bit_len = 0;
  ctx->block_len = 0;
}

static void sha256_update(sha256_ctx *ctx, const uint8_t *d, size_t n) {
  ctx->bit_len += (uint64_t)n * 8;
  while (n > 0) {
    size_t take = 64 - ctx->block_len;
    if (take > n) take = n;
    memcpy(ctx->block + ctx->block_len, d, take);
    ctx->block_len += take;
    d += take;
    n -= take;
    if (ctx->block_len == 64) {
      sha256_compress(ctx->state, ctx->block);
      ctx->block_len = 0;
    }
  }
}

static void sha256_final(sha256_ctx *ctx, uint8_t out[SHA256_DIGEST_LENGTH]) {
  uint64_t bit_len = ctx->bit_len;
  ctx->block[ctx->block_len++] = 0x80;
  if (ctx->block_len > 56) {
    memset(ctx->block + ctx->block_len, 0, 64 - ctx->block_len);
    sha256_compress(ctx->state, ctx->block);
    ctx->block_len = 0;
  }
  memset(ctx->block + ctx->block_len, 0, 56 - ctx->block_len);
  for (int i = 0; i < 8; i++) {
    ctx->block[56 + i] = (uint8_t)(bit_len >> (56 - 8 * i));
  }
  sha256_compress(ctx->state, ctx->block);
  for (int i = 0; i < 8; i++) {
    out[4 * i] = (uint8_t)(ctx->state[i] >> 24);
    out[4 * i + 1] = (uint8_t)(ctx->state[i] >> 16);
    out[4 * i + 2] = (uint8_t)(ctx->state[i] >> 8);
    out[4 * i + 3] = (uint8_t)ctx->state[i];
  }
}

/*
 * Same contract as OpenSSL's one-shot SHA256: md may alias d (the input is
 * consumed before the digest is written), and a NULL md uses a static buffer.
 */
uint8_t *SHA256(const uint8_t *d, size_t n, uint8_t *md) {
  static uint8_t m[SHA256_DIGEST_LENGTH];
  sha256_ctx ctx;

  if (md == NULL) {
    md = m;
  }
  sha256_init(&ctx);
  sha256_update(&ctx, d, n);
  sha256_final(&ctx, md);

  volatile uint8_t *vc = (volatile uint8_t *)&ctx;
  for (size_t i = 0; i < sizeof(ctx); i++) vc[i] = 0;
  return md;
}
