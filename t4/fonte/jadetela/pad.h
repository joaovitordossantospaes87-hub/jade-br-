/* SPDX-License-Identifier: GPL-3.0-only */
/* Jade BR: the pad a player from afar holds, on this handheld: one more of the
 * handheld's own, made through uinput with the same name, numbers, buttons and
 * sticks, so a Port's mapping for the handheld's pad (its SDL line) is this
 * one's too, and the game takes it for a second controller plugged in. */
#ifndef JADETELA_PAD_H
#define JADETELA_PAD_H

#include <stdbool.h>
#include <stdint.h>

/* The buttons by what is printed on them, libretro's order: what the phone's
 * page and the other handheld send */
enum { BT_B, BT_Y, BT_SELECT, BT_START, BT_CIMA, BT_BAIXO, BT_ESQ, BT_DIR, BT_A, BT_X, BT_L, BT_R, BT_L2, BT_R2, BT_L3, BT_R3, BT_N };
#define BT_TODOS 0xffffu

/* What tells one from the handheld's own (EVIOCGPHYS): portkeys does not read
 * the player's shortcuts from it (tools/portkeys.c) */
#define PAD_PHYS "jade-tela"

typedef struct {
	uint32_t botoes;              /* 1 << BT_* */
	int16_t  eixo[4];             /* left x y, right x y, -32767..32767 */
} padestado;

typedef struct {
	int       fd;                 /* uinput's, -1 for none */
	int       min[4], max[4];     /* its sticks' range, the handheld's own */
	padestado e;                  /* what it holds now */
} pad;

/* The handheld's own pad: its node, or -1. `nome` for another's (tests) */
int  pad_acha(const char *nome);
/* One more like it; false with why on stderr */
bool pad_novo(pad *p, int modelo);
/* It holds `e` from now on: what changed, then a report */
void pad_poe(pad *p, const padestado *e);
/* Nothing held, and gone */
void pad_larga(pad *p);

/* And the other way: what somebody holds on the handheld's own, read from its
 * node (jadever). Its sticks' range, then whatever changed since: true when
 * anything did */
void pad_faixa(int fd, int min[4], int max[4]);
bool pad_ouve(int fd, padestado *e, const int min[4], const int max[4]);

#endif
