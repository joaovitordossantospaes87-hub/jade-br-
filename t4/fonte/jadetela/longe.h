/* SPDX-License-Identifier: GPL-3.0-only */
/* Jade BR: a player on another handheld, near or far, from this end of the
 * line (conversa.h over cano.h): the pictures and the sound out, the pad in,
 * and how well it all arrives. */
#ifndef JADETELA_LONGE_H
#define JADETELA_LONGE_H

#include "cano.h"
#include "conversa.h"
#include "pad.h"

#define LONGE_CHEGA_MS 6000L            /* from the way being open to its first word */
#define LONGE_CALA_MS  1200L            /* with no word: nothing big is sent */
#define LONGE_SOME_MS  45000L           /* and gone: a menu open over it there is not leaving */

typedef struct {
	cano     c;                     /* c.fd -1 for none */
	char     nome[40];
	bool     perto;                 /* the same house */
	bool     falou;
	long     nasceu, ouvi, disse;
	int      estado;
	uint32_t fotos;                 /* pictures sent */
	uint32_t veio;                  /* the last of this handheld's it was sent */
	uint16_t bt_num;
	unsigned chegou, perdeu;        /* since longe_conta */
	long     partiu[64];            /* when each picture went, by its number */
	double   volta, volta_min;      /* there and back, ms; 0 not known */
	unsigned segundos;              /* of play, for the log */
} longe;

/* The way tela.py opened: `resposta` is its answer to their hello */
bool longe_abre(longe *l, const char *ip, int porta, int minha, const uint8_t chave[32], const uint8_t *resposta, size_t n,
                const char *nome, bool perto, long agora);
void longe_fecha(longe *l);
/* What came since: `e` and `novo` with the pad. False when they left */
bool longe_ouve(longe *l, long agora, padestado *e, bool *novo);
void longe_diz(longe *l, int estado, int jogador, const char *titulo, long agora);
bool longe_escuta(const longe *l, long agora);
/* `num` is the picture's here, not sent twice */
void longe_foto(longe *l, uint32_t num, const uint8_t *j, size_t n, int w, int h, long agora);
void longe_som(longe *l, uint16_t num, const uint8_t *este, size_t en, const uint8_t *antes, size_t an);
/* The share of the pictures that arrived whole since the last call, less when
 * they arrive late; 1 when there is nothing to tell yet */
double longe_conta(longe *l);

#endif
