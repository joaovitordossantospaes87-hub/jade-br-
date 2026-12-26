/* SPDX-License-Identifier: GPL-3.0-only */
#include "tela.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <drm/drm.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_mode.h>
#include <linux/dma-buf.h>
#ifdef __ARM_NEON
#include <arm_neon.h>
#endif

static int io(int fd, unsigned long n, void *p)
{
	int r;

	do r = ioctl(fd, n, p);
	while (r < 0 && (errno == EINTR || errno == EAGAIN));
	return r;
}

bool tela_abre(tela *t, const char *fonte)
{
	memset(t, 0, sizeof *t);
	t->fd = -1;
	if (fonte) {
		t->fonte = fonte;
		return true;
	}
	for (int i = 0; i < 4 && t->fd < 0; i++) {
		struct drm_set_client_cap c = { DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1 };
		struct drm_mode_get_plane_res r;
		char p[32];
		int fd;

		snprintf(p, sizeof p, "/dev/dri/card%d", i);
		fd = open(p, O_RDWR | O_CLOEXEC);
		if (fd < 0) continue;
		/* The first to open a display with no master is made its master: let
		 * go of at once, or the game that starts next could not show a thing */
		ioctl(fd, DRM_IOCTL_DROP_MASTER, 0);
		io(fd, DRM_IOCTL_SET_CLIENT_CAP, &c);
		memset(&r, 0, sizeof r);
		r.plane_id_ptr = (uint64_t)(uintptr_t)t->plano;
		r.count_planes = 32;
		if (io(fd, DRM_IOCTL_MODE_GETPLANERESOURCES, &r) != 0 || !r.count_planes) {
			close(fd);
			continue;
		}
		t->fd = fd;
		t->n = r.count_planes > 32 ? 32 : (int)r.count_planes;
	}
	return t->fd >= 0;
}

static void solta(telamapa *m)
{
	if (m->m) munmap(m->m, m->bytes);
	if (m->fb && m->fd >= 0) close(m->fd);
	memset(m, 0, sizeof *m);
}

void tela_fecha(tela *t)
{
	for (int i = 0; i < 4; i++) solta(&t->mapa[i]);
	if (t->fd >= 0) close(t->fd);
	t->fd = -1;
	t->fb = 0;
}

static void larga(int fd, uint32_t h)
{
	struct drm_gem_close c = { .handle = h };

	if (h) io(fd, DRM_IOCTL_GEM_CLOSE, &c);
}

/* `n` bytes of the screen's memory, which no cache holds. On the RG35XX H the
 * way it is read is most of its cost: 640x480 in 8.0 ms with pairs of 16-byte
 * registers, 12.7 with memcpy, 31.8 with ld1 of four (measured 2026-12-26) */
static void copia(void *para, const uint8_t *de, size_t n)
{
	uint8_t *d = para;
#ifdef __aarch64__
	for (; n >= 64; n -= 64, de += 64, d += 64)
		__asm__ volatile("ldp q0, q1, [%0]\n ldp q2, q3, [%0, #32]\n"
		                 "stp q0, q1, [%1]\n stp q2, q3, [%1, #32]\n"
		                 : : "r"(de), "r"(d) : "v0", "v1", "v2", "v3", "memory");
#endif
	memcpy(d, de, n);
}

/* A row of the picture: whole into cached memory first, its pixels from there */
static void linha(uint32_t *para, const uint8_t *de, int w, int passo, uint32_t formato)
{
	static uint32_t t[TELA_MAX_W + 16];
	int x = 0;

	if (formato == DRM_FORMAT_RGB565) {
		const uint16_t *s = (const uint16_t *)(const void *)t;

		copia(t, de, (size_t)w * 2);
		for (x = 0; x < w / passo; x++) {
			uint32_t v = s[x * passo], r = v >> 11, g = v >> 5 & 63, b = v & 31;

			para[x] = (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
		}
		return;
	}
	copia(t, de, (size_t)w * 4);
	if (passo == 1) {
		memcpy(para, t, (size_t)w * 4);
	} else {
		w /= 2;
#ifdef __ARM_NEON
		for (; x + 4 <= w; x += 4) {
			uint32x4x2_t v = vld2q_u32(t + x * 2);

			vst1q_u32(para + x, vreinterpretq_u32_u8(vrhaddq_u8(vreinterpretq_u8_u32(v.val[0]), vreinterpretq_u8_u32(v.val[1]))));
		}
#endif
		for (; x < w; x++) {
			uint32_t a = t[x * 2], b = t[x * 2 + 1];

			para[x] = (a | b) - (((a ^ b) >> 1) & 0x7f7f7f7fu);
		}
	}
}

/* R G B X memory (some games' pictures) as B G R X */
static void troca(uint32_t *p, int n)
{
	for (int i = 0; i < n; i++) p[i] = (p[i] & 0xff00ff00u) | (p[i] & 0xff) << 16 | (p[i] >> 16 & 0xff);
}

/* A sum that tells one picture from the next, not one that hides from anybody */
static uint64_t soma(const uint8_t *px, size_t n)
{
	const uint64_t *p = (const uint64_t *)(const void *)px;
	uint64_t a = 0x9e3779b97f4a7c15ull, b = 0;

	for (n /= 8; n; n--, p++) {
		a = (a ^ *p) * 0x100000001b3ull;
		b = b << 1 ^ b >> 63 ^ *p;
	}
	return a ^ b;
}

/* Tests: bars that move, and a square whose place says which picture it is */
static int inventa(tela *t, quadro *q, int passo, int salta)
{
	int w = 640 / passo, h = 480 / salta, k = (int)(t->volta++ * 4 % 600) / passo;
	uint32_t *p = (uint32_t *)(void *)q->px;

	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++)
			*p++ = (uint32_t)(x * 255 / w) << 16 | (uint32_t)(y * 255 / h) << 8 | (((x + k) * passo / 40) & 1 ? 200u : 40u);
	p = (uint32_t *)(void *)q->px;
	for (int y = h / 2; y < h / 2 + 40 / salta; y++)
		for (int x = k; x < k + 40 / passo && x < w; x++) p[y * w + x] = 0xffffff;
	q->w = w;
	q->h = h;
	q->tela_w = 640;
	q->tela_h = 480;
	q->soma = soma(q->px, (size_t)w * h * 4);
	return 1;
}

/* The picture `fb`'s memory, NULL when it is not one this reads. Mapped again
 * every two seconds, as a number can come to be another picture's. */
static telamapa *mapa_de(tela *t, uint32_t fb, long agora)
{
	telamapa *m = &t->mapa[0];
	struct drm_mode_fb_cmd2 f;
	struct drm_prime_handle ph;

	for (int i = 0; i < 4; i++) {
		if (t->mapa[i].fb == fb) {
			if (agora - t->mapa[i].desde < 2000) return t->mapa[i].m ? &t->mapa[i] : NULL;
			m = &t->mapa[i];
			break;
		}
		if (t->mapa[i].desde < m->desde) m = &t->mapa[i];
	}
	solta(m);
	memset(&f, 0, sizeof f);
	f.fb_id = fb;
	if (io(t->fd, DRM_IOCTL_MODE_GETFB2, &f) != 0) return NULL;
	memset(&ph, 0, sizeof ph);
	ph.handle = f.handles[0];
	ph.flags = O_CLOEXEC;
	ph.fd = -1;
	m->fb = fb;
	m->desde = agora;
	m->fd = -1;
	if (f.handles[0] && f.width <= TELA_MAX_W && f.height <= TELA_MAX_H &&
	    (!f.modifier[0] || f.modifier[0] == DRM_FORMAT_MOD_INVALID) &&
	    io(t->fd, DRM_IOCTL_PRIME_HANDLE_TO_FD, &ph) == 0) {
		m->fd = ph.fd;
		m->w = f.width;
		m->h = f.height;
		m->passo = f.pitches[0];
		m->em = f.offsets[0];
		m->formato = f.pixel_format;
		m->bytes = m->em + (size_t)m->passo * m->h;
		m->m = mmap(NULL, m->bytes, PROT_READ, MAP_SHARED, m->fd, 0);
		if (m->m == MAP_FAILED) m->m = NULL;
	}
	larga(t->fd, f.handles[0]);
	return m->m ? m : NULL;
}

bool quadro_novo(quadro *q)
{
	memset(q, 0, sizeof *q);
	return (q->px = malloc((size_t)TELA_MAX_W * TELA_MAX_H * 4)) != NULL;
}

int tela_le(tela *t, quadro *q, int passo, int salta, long agora)
{
	struct dma_buf_sync s = { DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ };
	telamapa *melhor = NULL;
	const uint8_t *de;
	uint32_t *para;
	int w, h;

	if (t->fonte) return inventa(t, q, passo, salta);
	if (t->fd < 0) return -1;
	for (int i = 0; i < t->n; i++) {
		struct drm_mode_get_plane p = { .plane_id = t->plano[i] };
		telamapa *m;

		if (io(t->fd, DRM_IOCTL_MODE_GETPLANE, &p) != 0 || !p.fb_id) continue;
		/* The one read last still up: nothing new, but for a program that
		 * draws over it */
		if (p.fb_id == t->fb && agora - t->fb_ms < 100) return 0;
		m = mapa_de(t, p.fb_id, agora);
		if (m && (!melhor || (uint64_t)m->w * m->h > (uint64_t)melhor->w * melhor->h)) melhor = m;
	}
	if (!melhor) return -1;
	t->fb = melhor->fb;
	t->fb_ms = agora;
	de = (const uint8_t *)melhor->m + melhor->em;
	para = (uint32_t *)(void *)q->px;
	w = (int)melhor->w / passo;
	h = (int)melhor->h / salta;
	ioctl(melhor->fd, DMA_BUF_IOCTL_SYNC, &s);
	for (int y = 0; y < h; y++, para += w)
		linha(para, de + (size_t)y * salta * melhor->passo, (int)melhor->w, passo, melhor->formato);
	s.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
	ioctl(melhor->fd, DMA_BUF_IOCTL_SYNC, &s);
	if (melhor->formato == DRM_FORMAT_XBGR8888 || melhor->formato == DRM_FORMAT_ABGR8888)
		troca((uint32_t *)(void *)q->px, w * h);
	q->w = w;
	q->h = h;
	q->tela_w = (int)melhor->w;
	q->tela_h = (int)melhor->h;
	q->soma = soma(q->px, (size_t)w * h * 4);
	return 1;
}
