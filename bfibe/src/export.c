/*
 * Copyright (c) 2019-2020 SRI International.
 * All rights reserved.
 */

#include "base64.h"
#include "bfibe.h"
#include "security.h"
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static const int MPZ_OUTPUT_BASE = 36;

void bf_params_to_file(FILE *out, BFPublicParameters *params) {
  fprintf(out, "security %" PRIu8 "\n", params->security.level);
  element_fprintf(out, "%B\n%B\n", params->P, params->P_pub);
  mpz_out_str(out, MPZ_OUTPUT_BASE, params->q);
  fprintf(out, "\n");
  pbc_param_out_str(out, params->pbc_par);
}

/*
 * Peek at PBC's type A parameters. This mirrors the private struct in PBC's
 * ecc/a_param.c (field order exp2, exp1, sign1, sign0, r, q, h), as
 * bfibe.c already does for bf_setup.
 */
typedef struct {
  int exp2;
  int exp1;
  int sign1;
  int sign0;
  mpz_t r;
  mpz_t q;
  mpz_t h;
} * bf_a_param_ptr;

/*
 * Upper bound on the serialised parameter text for a level whose field has
 * n_p bits. The text is about 1.9 bytes per bit of n_p (measured: 1,025
 * bytes at level 1, 2,890 at level 3, 7,084 at level 4, 14,042 at level 5),
 * so 2 * n_p + 1024 leaves at least 1 KB of headroom at every level.
 * BF_PARAMS_TEXT_MAX is that bound for the largest level, n_p = 7680.
 */
#define BF_PARAMS_TEXT_MAX_FOR(n_p) (2 * (size_t)(n_p) + 1024)
#define BF_PARAMS_TEXT_MAX BF_PARAMS_TEXT_MAX_FOR(7680)

/* Miller-Rabin rounds for the primality checks on r and q. */
#define BF_PRIME_REPS 25

/*
 * Read the whole stream into a NUL-terminated heap buffer of at most
 * BF_PARAMS_TEXT_MAX bytes. Returns NULL if the stream is longer. The
 * tighter bound for the stated level is checked once the level is read.
 */
static char *read_bounded(FILE *in, size_t *len_out) {
  char *buf = malloc(BF_PARAMS_TEXT_MAX + 2);
  if (buf == NULL) {
    return NULL;
  }
  size_t len = fread(buf, 1, BF_PARAMS_TEXT_MAX + 1, in);
  if (len == 0 || len > BF_PARAMS_TEXT_MAX || ferror(in)) {
    free(buf);
    return NULL;
  }
  buf[len] = '\0';
  *len_out = len;
  return buf;
}

/* Cut the next '\n'-terminated line off *cursor. Returns NULL if there is
 * none. The newline is replaced by a NUL. */
static char *next_line(char **cursor) {
  char *line = *cursor;
  char *nl = strchr(line, '\n');
  if (nl == NULL) {
    return NULL;
  }
  *nl = '\0';
  *cursor = nl + 1;
  return line;
}

static bool all_chars_in(const char *s, const char *set) {
  if (*s == '\0') {
    return false;
  }
  for (; *s; s++) {
    if (strchr(set, *s) == NULL) {
      return false;
    }
  }
  return true;
}

/*
 * The pbc text must be exactly what pbc_param_out_str writes for a type A
 * pairing: these keys, in this order, each once. Anything else (another
 * pairing type, repeated or extra keys) is rejected before PBC parses it.
 */
static bool pbc_text_shape_ok(const char *text) {
  static const char *keys[] = {"type", "q", "h", "r", "exp2", "exp1", "sign1", "sign0"};
  const char *p = text;
  for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
    size_t klen = strlen(keys[i]);
    if (strncmp(p, keys[i], klen) != 0 || p[klen] != ' ') {
      return false;
    }
    p += klen + 1;
    const char *nl = strchr(p, '\n');
    if (nl == NULL || nl == p) {
      return false;
    }
    if (i == 0) {
      if (nl - p != 1 || *p != 'a') {
        return false;
      }
    } else {
      for (const char *c = p; c < nl; c++) {
        if (!((*c >= '0' && *c <= '9') || (*c == '-' && c == p && i >= 4))) {
          return false;
        }
      }
    }
    p = nl + 1;
  }
  return *p == '\0';
}

/* The parsed parameters must print back to exactly the input text. */
static bool pbc_text_is_canonical(pbc_param_t par, const char *text) {
  char *out = NULL;
  size_t out_len = 0;
  FILE *fp = open_memstream(&out, &out_len);
  if (fp == NULL) {
    return false;
  }
  pbc_param_out_str(fp, par);
  bool ok = fclose(fp) == 0 && out != NULL && strcmp(out, text) == 0;
  free(out);
  return ok;
}

/*
 * Check type A parameters against what pbc_param_init_a_gen produces for
 * this security level: r = 2^exp2 + sign1 * 2^exp1 + sign0 is a prime of
 * n_q bits, q = h * r - 1 is a prime of about n_p bits with 12 | h, and
 * bfibe's own q line equals r. This bounds every size PBC derives from the
 * text (exp2 sizes the pairing precomputation, q the field) and keeps PBC's
 * curve set-up away from the inputs that make it loop (even or composite q).
 */
static bool a_params_ok(BFPublicParameters *params) {
  bf_a_param_ptr sp = params->pbc_par->data;
  int n_q = (int)params->security.n_q;
  long n_p = (long)params->security.n_p;
  bool ok = false;

  if (!((sp->exp2 == n_q - 1 && sp->sign1 == 1) ||
        (sp->exp2 == n_q && sp->sign1 == -1))) {
    return false;
  }
  if (sp->exp1 < 1 || sp->exp1 >= sp->exp2) {
    return false;
  }
  if (sp->sign0 != 1 && sp->sign0 != -1) {
    return false;
  }

  mpz_t t, u;
  mpz_inits(t, u, NULL);

  // r == 2^exp2 + sign1 * 2^exp1 + sign0
  mpz_set_ui(t, 0);
  mpz_setbit(t, sp->exp2);
  mpz_set_ui(u, 0);
  mpz_setbit(u, sp->exp1);
  if (sp->sign1 > 0) {
    mpz_add(t, t, u);
  } else {
    mpz_sub(t, t, u);
  }
  if (sp->sign0 > 0) {
    mpz_add_ui(t, t, 1);
  } else {
    mpz_sub_ui(t, t, 1);
  }
  if (mpz_cmp(t, sp->r) != 0 || mpz_sizeinbase(sp->r, 2) != (size_t)n_q) {
    goto out;
  }
  if (mpz_cmp(params->q, sp->r) != 0) {
    goto out;
  }

  // q == h * r - 1, 12 | h, size close to n_p bits
  if (mpz_sgn(sp->h) <= 0 || !mpz_divisible_ui_p(sp->h, 12)) {
    goto out;
  }
  mpz_mul(t, sp->h, sp->r);
  mpz_sub_ui(t, t, 1);
  if (mpz_cmp(t, sp->q) != 0) {
    goto out;
  }
  long q_bits = (long)mpz_sizeinbase(sp->q, 2);
  if (q_bits < n_p - 64 || q_bits > n_p + 1) {
    goto out;
  }

  if (!mpz_probab_prime_p(sp->r, BF_PRIME_REPS) ||
      !mpz_probab_prime_p(sp->q, BF_PRIME_REPS)) {
    goto out;
  }
  ok = true;

out:
  mpz_clears(t, u, NULL);
  return ok;
}

/*
 * Parse a point of G1 from the whole of `s`, and check that it is not the
 * identity and lies in the subgroup of order r. PBC itself checks that
 * the point is on the curve.
 */
static bool set_subgroup_point(element_t e, const char *s,
                               BFPublicParameters *params) {
  if (*s != '[' || element_set_str(e, s, 10) != (int)strlen(s)) {
    return false;
  }
  if (element_is0(e)) {
    return false;
  }
  element_t t;
  element_init_same_as(t, e);
  element_mul_mpz(t, e, params->q);
  bool ok = element_is0(t);
  element_clear(t);
  return ok;
}

/*
 * Reads the format written by bf_params_to_file. On success every field of
 * params is initialised, and the caller releases them. On failure nothing
 * is left initialised.
 */
bool bf_params_from_file(FILE *in, BFPublicParameters *params) {
  bool ok = false;
  bool q_init = false, par_init = false, pairing_init = false,
       points_init = false;
  size_t text_len = 0;
  char *text = NULL;

  if (in == NULL || params == NULL) {
    return false;
  }
  text = read_bounded(in, &text_len);
  if (text == NULL || strlen(text) != text_len) {
    goto out;
  }

  char *cursor = text;
  char *level_line = next_line(&cursor);
  char *P_line = next_line(&cursor);
  char *P_pub_line = next_line(&cursor);
  char *q_line = next_line(&cursor);
  char *pbc_text = cursor;
  if (q_line == NULL) {
    goto out;
  }

  // Read security level
  const char *prefix = "security ";
  size_t prefix_len = strlen(prefix);
  if (strncmp(level_line, prefix, prefix_len) != 0 ||
      !all_chars_in(level_line + prefix_len, "0123456789") ||
      strlen(level_line + prefix_len) > 3) {
    goto out;
  }
  unsigned long level = strtoul(level_line + prefix_len, NULL, 10);
  if (level > UINT8_MAX ||
      !setup_security(&(params->security), (uint8_t)level) ||
      text_len > BF_PARAMS_TEXT_MAX_FOR(params->security.n_p)) {
    goto out;
  }

  // Read q (bfibe's copy of the subgroup order)
  if (!all_chars_in(q_line, "0123456789abcdefghijklmnopqrstuvwxyz")) {
    goto out;
  }
  mpz_init(params->q);
  q_init = true;
  if (mpz_set_str(params->q, q_line, MPZ_OUTPUT_BASE) != 0) {
    goto out;
  }

  // Read pbc_par
  if (!pbc_text_shape_ok(pbc_text)) {
    goto out;
  }
  if (pbc_param_init_set_str(params->pbc_par, pbc_text)) {
    goto out;
  }
  par_init = true;
  if (!pbc_text_is_canonical(params->pbc_par, pbc_text) ||
      !a_params_ok(params)) {
    goto out;
  }
  pairing_init_pbc_param(params->pairing, params->pbc_par);
  pairing_init = true;

  // Initialize P and P_Pub
  element_init_G1(params->P, params->pairing);
  element_init_same_as(params->P_pub, params->P);
  points_init = true;
  if (!set_subgroup_point(params->P, P_line, params) ||
      !set_subgroup_point(params->P_pub, P_pub_line, params)) {
    goto out;
  }
  pairing_pp_init(params->P_pub_precomp, params->P_pub, params->pairing);
  ok = true;

out:
  if (!ok) {
    if (points_init) {
      element_clear(params->P);
      element_clear(params->P_pub);
    }
    if (pairing_init) {
      pairing_clear(params->pairing);
    }
    if (par_init) {
      pbc_param_clear(params->pbc_par);
    }
    if (q_init) {
      mpz_clear(params->q);
    }
  }
  free(text);
  return ok;
}

size_t bf_params_to_string(uint8_t **out, BFPublicParameters *params) {
  size_t written_bytes;
  FILE *fp = open_memstream((char **)out, &written_bytes);
  bf_params_to_file(fp, params);
  fclose(fp);
  return written_bytes;
}

bool bf_params_from_string(uint8_t *in, BFPublicParameters *params) {
  size_t len = strlen((char *)in);
  if (len == 0) {
    return false;
  }
  FILE *fp = fmemopen(in, len, "r");
  if (fp == NULL) {
    return false;
  }
  bool retval = bf_params_from_file(fp, params);
  fclose(fp);
  return retval;
}

void bf_message_to_file(FILE *out, BFPublicParameters *params, BFMessage *msg) {
  uint8_t *str;
  bf_message_to_string(&str, params, msg);
  fprintf(out, "%s", str);
  free(str);
}

bool bf_message_from_file(FILE *in, BFPublicParameters *params,
                          BFMessage *msg) {
  fseek(in, 0, SEEK_END);
  size_t length = ftell(in);
  fseek(in, 0, SEEK_SET);

  uint8_t *buf = malloc(length + 1);
  if (!buf) {
    return false;
  }
  fread(buf, 1, length, in);
  buf[length] = 0;

  bool retval = bf_message_from_string(buf, params, msg);
  free(buf);
  return retval;
}

size_t bf_message_to_string(uint8_t **out, BFPublicParameters *params,
                            BFMessage *msg) {
  uint8_t *byteBuf;
  size_t blen = bf_message_to_bytes(&byteBuf, params, msg);
  *out = base64_encode(byteBuf, blen);
  free(byteBuf);
  return strlen((char *)*out);
}

bool bf_message_from_string(uint8_t *in, BFPublicParameters *params,
                            BFMessage *msg) {
  uint8_t *byteBuf;
  size_t blen;
  byteBuf = base64_decode(in, &blen);
  if (byteBuf == NULL) {
    return false;
  }
  bool retval = bf_message_from_bytes(byteBuf, blen, params, msg);
  free(byteBuf);
  return retval;
}

// FIXME: message_to_bytes and message_from_bytes probably have endian-ness
// issues
size_t bf_message_to_bytes(uint8_t **out, BFPublicParameters *params,
                           BFMessage *msg) {
  size_t size_size = sizeof(msg->length);
  size_t element_size = element_length_in_bytes(msg->U);
  size_t output_size =
      size_size + 1 + element_size + params->security.hashlen + msg->length;

  *out = malloc(output_size);
  if (*out == NULL) {
    return 0;
  }
  uint8_t *writeptr = *out;

  memcpy(writeptr, &(msg->length), size_size);
  writeptr += size_size;

  *writeptr = params->security.level;
  writeptr++;

  writeptr += element_to_bytes(writeptr, msg->U);

  memcpy(writeptr, msg->V, params->security.hashlen);
  writeptr += params->security.hashlen;

  memcpy(writeptr, msg->W, msg->length);

  return output_size;
}

/*
 * Parses exactly in_len bytes: the 8-byte length, the level byte, U, V and
 * W. The embedded length must equal what is left for W, and must not be 0.
 * On success U is initialised and V and W are allocated; release them with
 * element_clear and free. On failure nothing is left allocated and msg is
 * zeroed.
 */
bool bf_message_from_bytes(uint8_t *in, size_t in_len,
                           BFPublicParameters *params, BFMessage *msg) {
  size_t hlen = params->security.hashlen;
  uint64_t length;

  memset(msg, 0, sizeof(*msg));
  if (in == NULL || in_len < sizeof(length) + 1) {
    return false;
  }
  memcpy(&length, in, sizeof(length));
  if (in[sizeof(length)] != params->security.level) {
    return false;
  }

  element_init_G1(msg->U, params->pairing);
  size_t element_size = (size_t)element_length_in_bytes(msg->U);
  size_t header = sizeof(length) + 1 + element_size + hlen;
  if (in_len <= header || length != (uint64_t)(in_len - header)) {
    goto fail;
  }

  // PBC sets a point that is not on the curve to the identity.
  element_from_bytes(msg->U, in + sizeof(length) + 1);
  if (element_is0(msg->U)) {
    goto fail;
  }

  msg->V = malloc(hlen);
  msg->W = malloc((size_t)length);
  if (msg->V == NULL || msg->W == NULL) {
    goto fail;
  }
  memcpy(msg->V, in + sizeof(length) + 1 + element_size, hlen);
  memcpy(msg->W, in + header, (size_t)length);
  msg->length = length;
  return true;

fail:
  element_clear(msg->U);
  free(msg->V);
  free(msg->W);
  memset(msg, 0, sizeof(*msg));
  return false;
}
