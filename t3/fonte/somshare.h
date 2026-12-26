/* SPDX-License-Identifier: GPL-3.0-only */
/* Jade BR: a Port's sound on its way to who plays with it from afar. The
 * equalizer's plugin (plastron's zyperos-eq), which every Port plays through,
 * leaves a copy of what it plays in this ring while the file is there;
 * jadetela makes the file as a Port opens for two, and reads it. Nobody waits
 * for anybody: a reader too late finds the newest, and loses the rest. */
#ifndef JADETELA_SOMSHARE_H
#define JADETELA_SOMSHARE_H

#include <stdint.h>

#define JTS_PATH   "/run/zyperos/tela-som"
#define JTS_MAGIC  0x4a54534fu
#define JTS_FRAMES 16384u              /* 341 ms at 48 kHz: a power of two */
#define JTS_VEZ_MS 300u                /* a second stream waits for this much silence of the first */

typedef struct {
	uint32_t magic;                /* written last by who makes it */
	uint32_t rate;                 /* the plugin's */
	uint32_t dono;                 /* which stream writes: two at once would be noise */
	uint32_t dono_ms;              /* when it last did */
	uint32_t pos;                  /* frames written in all, wrapping */
	uint32_t vazio[11];
	int16_t  s[JTS_FRAMES * 2];    /* left, right */
} jts;

static inline int16_t jts_16(float v)
{
	v *= 32767.0f;
	return (int16_t)(v > 32767.0f ? 32767 : v < -32768.0f ? -32768 : v);
}

/* The plugin: one period in. `eu` tells its stream from another program's */
static inline void jts_poe(jts *r, uint32_t eu, uint32_t agora, uint32_t rate, const float *l, const float *d, unsigned long n)
{
	uint32_t p;

	if (r->magic != JTS_MAGIC) return;
	if (r->dono != eu && agora - r->dono_ms < JTS_VEZ_MS) return;
	r->dono = eu;
	r->dono_ms = agora;
	r->rate = rate;
	p = r->pos;
	for (unsigned long i = 0; i < n; i++, p++) {
		r->s[(p % JTS_FRAMES) * 2] = jts_16(l[i]);
		r->s[(p % JTS_FRAMES) * 2 + 1] = jts_16(d[i]);
	}
	__atomic_store_n(&r->pos, p, __ATOMIC_RELEASE);
}

/* The reader: `n` frames after `*lido` into `s`; 0 when they are not all
 * there yet. One that fell behind the ring starts again at the newest. */
static inline int jts_tira(const jts *r, uint32_t *lido, int16_t *s, uint32_t n)
{
	uint32_t p = __atomic_load_n(&r->pos, __ATOMIC_ACQUIRE);

	if (p - *lido > JTS_FRAMES - 4096u) *lido = p - n;
	if (p - *lido < n) return 0;
	for (uint32_t i = 0; i < n; i++, (*lido)++) {
		s[i * 2] = r->s[(*lido % JTS_FRAMES) * 2];
		s[i * 2 + 1] = r->s[(*lido % JTS_FRAMES) * 2 + 1];
	}
	return 1;
}

#endif
