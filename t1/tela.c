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

void tela_fecha(tela *t)
{
	if (t->fd >= 0) close(t->fd);
	t->fd = -1;
}

static void larga(int fd, uint32_t h)
{
	struct drm_gem_close c = { .handle = h };

	if (h) io(fd, DRM_IOCTL_GEM_CLOSE, &c);
}

/* A row of the screen's memory, which the CPU reads slowly a pixel at a time
 * and well enough in blocks: whole into `de`, in cached memory, first */
static void linha(uint32_t *para, const uint8_t *de, int w, int passo, uint32_t formato)
{
	static uint32_t t[TELA_MAX_W + 16];
	int x = 0;

	if (formato == DRM_FORMAT_RGB565) {
		const uint16_t *s = (const uint16_t *)(const void *)t;

		memcpy(t, de, (size_t)w * 2);
		for (x = 0; x < w / passo; x++) {
			uint32_t v = s[x * passo], r = v >> 11, g = v >> 5 & 63, b = v & 31;

			para[x] = (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
		}
		return;
	}
	memcpy(t, de, (size_t)w * 4);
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
static int inventa(tela *t, quadro *q, int passo)
{
	int w = 640 / passo, h = 480 / passo, k = (int)(t->volta++ * 4 % 600) / passo;
	uint32_t *p = (uint32_t *)(void *)q->px;

	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++)
			*p++ = (uint32_t)(x * 255 / w) << 16 | (uint32_t)(y * 255 / h) << 8 | (((x + k) * passo / 40) & 1 ? 200u : 40u);
	p = (uint32_t *)(void *)q->px;
	for (int y = h / 2; y < h / 2 + 40 / passo; y++)
		for (int x = k; x < k + 40 / passo && x < w; x++) p[y * w + x] = 0xffffff;
	q->w = w;
	q->h = h;
	q->soma = soma(q->px, (size_t)w * h * 4);
	return 1;
}

int tela_le(tela *t, quadro *q, int passo, long agora)
{
	struct drm_mode_fb_cmd2 melhor = { 0 };
	struct drm_prime_handle ph;
	uint32_t qual = 0;
	size_t bytes;
	void *m;
	int r = -1;

	if (t->fonte) return inventa(t, q, passo);
	if (t->fd < 0) return -1;
	for (int i = 0; i < t->n; i++) {
		struct drm_mode_get_plane p = { .plane_id = t->plano[i] };
		struct drm_mode_fb_cmd2 f;

		if (io(t->fd, DRM_IOCTL_MODE_GETPLANE, &p) != 0 || !p.fb_id) continue;
		/* The one read last still up: nothing new, but for a program that
		 * draws over it */
		if (p.fb_id == t->fb && agora - t->fb_ms < 100) {
			larga(t->fd, melhor.handles[0]);
			return 0;
		}
		memset(&f, 0, sizeof f);
		f.fb_id = p.fb_id;
		if (io(t->fd, DRM_IOCTL_MODE_GETFB2, &f) != 0) continue;
		if ((uint64_t)f.width * f.height > (uint64_t)melhor.width * melhor.height) {
			larga(t->fd, melhor.handles[0]);
			melhor = f;
			qual = p.fb_id;
		} else {
			larga(t->fd, f.handles[0]);
		}
	}
	if (!qual || !melhor.handles[0]) return -1;
	t->fb = qual;
	t->fb_ms = agora;
	memset(&ph, 0, sizeof ph);
	ph.handle = melhor.handles[0];
	ph.flags = O_CLOEXEC;
	ph.fd = -1;
	bytes = melhor.offsets[0] + (size_t)melhor.pitches[0] * melhor.height;
	if (melhor.width <= TELA_MAX_W && melhor.height <= TELA_MAX_H &&
	    (!melhor.modifier[0] || melhor.modifier[0] == DRM_FORMAT_MOD_INVALID) &&
	    io(t->fd, DRM_IOCTL_PRIME_HANDLE_TO_FD, &ph) == 0) {
		m = mmap(NULL, bytes, PROT_READ, MAP_SHARED, ph.fd, 0);
		if (m != MAP_FAILED) {
			struct dma_buf_sync s = { DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ };
			const uint8_t *de = (const uint8_t *)m + melhor.offsets[0];
			int w = (int)melhor.width / passo, h = (int)melhor.height / passo;
			uint32_t *para = (uint32_t *)(void *)q->px;

			ioctl(ph.fd, DMA_BUF_IOCTL_SYNC, &s);
			for (int y = 0; y < h; y++, para += w)
				linha(para, de + (size_t)y * passo * melhor.pitches[0], (int)melhor.width, passo, melhor.pixel_format);
			s.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
			ioctl(ph.fd, DMA_BUF_IOCTL_SYNC, &s);
			munmap(m, bytes);
			if (melhor.pixel_format == DRM_FORMAT_XBGR8888 || melhor.pixel_format == DRM_FORMAT_ABGR8888)
				troca((uint32_t *)(void *)q->px, w * h);
			q->w = w;
			q->h = h;
			q->soma = soma(q->px, (size_t)w * h * 4);
			r = 1;
		}
		close(ph.fd);
	}
	larga(t->fd, melhor.handles[0]);
	return r;
}
