/* SPDX-License-Identifier: GPL-3.0-only */
/* Jade BR: what two handhelds say to each other while one plays the other's
 * Port, inside the sealed line (cano.h). Little-endian, first a letter:
 *
 *   to who plays along
 *   'E'  state (0 waits, 1 plays, 2 the end), the player's number, two
 *        zeros, the game's title: at each change, and twice a second
 *   'V'  a piece of a picture: i, n, kind, the picture's number (4), its
 *        bytes in all (4), the screen's width (2) and height (2), the bytes.
 *        Kind 0 is piece i of n; kind 1 the parity of the group i of eight
 *        pieces, their XOR, so one lost in each group is no loss
 *   'O'  the sound: a zero, its number (2), a packet's length (2), that
 *        Opus packet of 20 ms, then the one before it again
 *
 *   to who has the game
 *   'B'  the pad: a number (2), the buttons (4, 1 << BT_*), four sticks (-127
 *        to 127): at each change three times, and twenty times a second
 *   'R'  how it goes, four times a second: pictures whole (2) and lost (2)
 *        since the last, the last whole one's number (4), and how long ago it
 *        came (2, ms)
 *   'F'  goodbye */
#ifndef JADETELA_CONVERSA_H
#define JADETELA_CONVERSA_H

#include <stdint.h>

#include "cano.h"

#define CV_CABECA  16
#define CV_PEDACO  (CANO_MSG - CV_CABECA)
#define CV_GRUPO   8
#define CV_PEDACOS 200                  /* a picture's most: 238 KB */
#define CV_FOTO    (CV_PEDACOS * CV_PEDACO)

#define CV_SOM_HZ  48000
#define CV_SOM_N   960                  /* 20 ms */

enum { CV_ESPERA, CV_JOGA, CV_FIM };

static inline void cv_p16(uint8_t *p, unsigned v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

static inline void cv_p32(uint8_t *p, uint32_t v)
{
	cv_p16(p, v & 0xffff);
	cv_p16(p + 2, v >> 16);
}

static inline unsigned cv_16(const uint8_t *p) { return p[0] | (unsigned)p[1] << 8; }
static inline uint32_t cv_32(const uint8_t *p) { return cv_16(p) | (uint32_t)cv_16(p + 2) << 16; }

#endif
