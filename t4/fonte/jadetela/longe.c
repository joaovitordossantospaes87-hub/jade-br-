/* SPDX-License-Identifier: GPL-3.0-only */
#include "longe.h"

#include <stdio.h>
#include <string.h>

bool longe_abre(longe *l, const char *ip, int porta, int minha, const uint8_t chave[32], const uint8_t *resposta, size_t n,
                const char *nome, bool perto, long agora)
{
	memset(l, 0, sizeof *l);
	if (!cano_abre(&l->c, ip, porta, minha, chave, true)) return false;
	if (n <= sizeof l->c.resposta) {
		memcpy(l->c.resposta, resposta, n);
		l->c.resposta_n = n;
	}
	snprintf(l->nome, sizeof l->nome, "%s", nome);
	l->perto = perto;
	l->nasceu = l->ouvi = agora;
	l->estado = -1;
	return true;
}

void longe_fecha(longe *l)
{
	cano_fecha(&l->c);
}

bool longe_ouve(longe *l, long agora, padestado *e, bool *novo)
{
	uint8_t m[CANO_MSG];
	int n;

	*novo = false;
	while ((n = cano_pega(&l->c, m)) >= 0) {
		if (n < 1) continue;
		l->falou = true;
		l->ouvi = agora;
		if (m[0] == 'B' && n == 11) {
			uint16_t num = (uint16_t)cv_16(m + 1);

			if (l->bt_num && (int16_t)(num - l->bt_num) <= 0) continue;
			l->bt_num = num ? num : 1;
			e->botoes = cv_32(m + 3) & BT_TODOS;
			for (int i = 0; i < 4; i++) {
				int v = (int8_t)m[7 + i];

				e->eixo[i] = (int16_t)(v < -126 ? -32767 : v * 32767 / 127);
			}
			*novo = true;
		} else if (m[0] == 'R' && n == 11) {
			uint32_t num = cv_32(m + 5);

			l->chegou += cv_16(m + 1);
			l->perdeu += cv_16(m + 3);
			if (num && l->fotos - num < 60) {
				double v = (double)(agora - l->partiu[num % 64]) - cv_16(m + 9);

				if (v < 1) v = 1;
				l->volta = l->volta ? l->volta + (v - l->volta) * 0.4 : v;
				if (!l->volta_min || v < l->volta_min) l->volta_min = v;
			}
		} else if (m[0] == 'F') {
			return false;
		}
	}
	return agora - l->ouvi < (l->falou ? LONGE_SOME_MS : LONGE_CHEGA_MS);
}

void longe_diz(longe *l, int estado, int jogador, const char *titulo, long agora)
{
	uint8_t m[4 + 120];
	size_t n = strlen(titulo);

	if (estado == l->estado && agora - l->disse < 500) return;
	if (n > sizeof m - 4) n = sizeof m - 4;
	m[0] = 'E';
	m[1] = (uint8_t)estado;
	m[2] = (uint8_t)jogador;
	m[3] = 0;
	memcpy(m + 4, titulo, n);
	cano_manda(&l->c, m, 4 + n);
	l->estado = estado;
	l->disse = agora;
}

bool longe_escuta(const longe *l, long agora)
{
	return l->falou && agora - l->ouvi < LONGE_CALA_MS;
}

void longe_foto(longe *l, uint32_t num, const uint8_t *j, size_t n, int w, int h, long agora)
{
	size_t k = (n + CV_PEDACO - 1) / CV_PEDACO;
	uint8_t m[CANO_MSG], par[CV_PEDACO];

	if (num == l->veio || !n || k > CV_PEDACOS) return;
	l->veio = num;
	l->fotos++;
	l->partiu[l->fotos % 64] = agora;
	m[0] = 'V';
	m[2] = (uint8_t)k;
	cv_p32(m + 4, l->fotos);
	cv_p32(m + 8, (uint32_t)n);
	cv_p16(m + 12, (unsigned)w);
	cv_p16(m + 14, (unsigned)h);
	memset(par, 0, sizeof par);
	for (size_t i = 0; i < k; i++) {
		size_t t = i + 1 < k ? CV_PEDACO : n - i * CV_PEDACO;
		const uint8_t *d = j + i * CV_PEDACO;

		m[1] = (uint8_t)i;
		m[3] = 0;
		memcpy(m + CV_CABECA, d, t);
		cano_manda(&l->c, m, CV_CABECA + t);
		for (size_t b = 0; b < t; b++) par[b] ^= d[b];
		if (i % CV_GRUPO == CV_GRUPO - 1 || i + 1 == k) {
			/* One alone in its group is its own parity: as long as it is */
			size_t pt = i % CV_GRUPO ? CV_PEDACO : t;

			m[1] = (uint8_t)(i / CV_GRUPO);
			m[3] = 1;
			memcpy(m + CV_CABECA, par, pt);
			cano_manda(&l->c, m, CV_CABECA + pt);
			memset(par, 0, sizeof par);
		}
	}
}

void longe_som(longe *l, uint16_t num, const uint8_t *este, size_t en, const uint8_t *antes, size_t an)
{
	uint8_t m[CANO_MSG];

	if (en + an + 6 > sizeof m) an = 0;
	if (en + 6 > sizeof m) return;
	m[0] = 'O';
	m[1] = 0;
	cv_p16(m + 2, num);
	cv_p16(m + 4, (unsigned)en);
	memcpy(m + 6, este, en);
	memcpy(m + 6 + en, antes, an);
	cano_manda(&l->c, m, 6 + en + an);
}

double longe_conta(longe *l)
{
	double c = l->chegou + l->perdeu >= 5 ? (double)l->chegou / (l->chegou + l->perdeu) : 1;

	/* All of it arrives, but later and later: somebody's line is full, and
	 * the pictures wait in a queue */
	if (l->volta_min && l->volta > l->volta_min + 160 && c > 0.6) c = 0.6;
	l->chegou = l->perdeu = 0;
	return c;
}
