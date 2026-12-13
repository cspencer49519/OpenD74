/* IMBE 7200x4400 (P25 Phase 1) frame ECC + parameter decode (port of mbelib, see imbe.c). */
#ifndef IMBE_H
#define IMBE_H
#include "mbelib.h"

/* fr[8][23] in mbelib's order (c0..c7) -> 88 data bits; fr is corrected/descrambled in place.
   Returns corrected bits over all codewords; *errs0 (may be NULL) gets c0's. */
int imbe_ecc(char fr[8][23], char d[88], int *errs0);
/* Hamming(15,11) codeword (bit j at [j], data 14..4) -> corrected; 1 if a bit was fixed (used by imbe_ecc) */
int imbe_hamming1511(const char *in, char *out);
/* 0 = ok, 1 = invalid / silence (repeat the last frame) */
int imbe_decode_parms(const char *d, mbe_parms *cur, mbe_parms *prev);

/* quantizer tables (imbe_tab.h, defined in imbe.c; shared with the encoder imbe_enc.c) */
#include <stdint.h>
extern const float   imbe_quantstep[];
extern const float   imbe_standdev[];
extern const float   imbe_B2[64];
extern const uint8_t imbe_ba_bits[48][5];
extern const float   imbe_ba_step[48][5];
extern const uint8_t imbe_hoba[48][50];
extern const uint8_t imbe_bo[48][79][2];
extern const uint8_t imbe_ji[48][6];

#endif
