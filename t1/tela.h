/* SPDX-License-Identifier: GPL-3.0-only */
/* Jade BR: what is on the handheld's screen now, read from the display itself
 * (KMS), whoever draws it: a Port, an emulator, the in-game menu. Nothing here
 * takes the display or makes the program that has it wait. */
#ifndef JADETELA_TELA_H
#define JADETELA_TELA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TELA_MAX_W 1280
#define TELA_MAX_H 720

typedef struct {
	int       fd;                 /* the display's card, never its master */
	uint32_t  plano[32];
	int       n;
	uint32_t  fb;                 /* the picture last read */
	long      fb_ms;              /* when it came up */
	const char *fonte;            /* tests: a picture made up here instead */
	unsigned  volta;
} tela;

/* One picture, 32 bits a pixel, B G R X in memory, each row w x 4 bytes */
typedef struct {
	uint8_t *px;                  /* TELA_MAX_W x TELA_MAX_H x 4 bytes, the caller's */
	int      w, h;
	uint64_t soma;                /* the same for the same picture */
} quadro;

bool tela_abre(tela *t, const char *fonte);
void tela_fecha(tela *t);

/* The picture on the screen into `q`, every `passo`-th pixel and row of it (1
 * or 2, a pixel then the mean of two side by side). 1 for one read, 0 when it
 * is still the last one read, -1 when nothing is on the screen or it cannot
 * be read. A program that draws over the one picture it shows, instead of
 * turning between two, is looked at again every 100 ms. */
int tela_le(tela *t, quadro *q, int passo, long agora);

#endif
