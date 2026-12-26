/* Ways to read the screen's memory (not cached): which is fastest here */
#include <arm_neon.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <drm/drm.h>
#include <drm/drm_mode.h>
static double ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static uint8_t buf[1280 * 720 * 4] __attribute__((aligned(64)));
static void cp(uint8_t *d, const uint8_t *s, size_t n) { memcpy(d, s, n); }
static void ld1(uint8_t *d, const uint8_t *s, size_t n) {
	for (; n >= 64; n -= 64, s += 64, d += 64) __asm__ volatile("ld1 {v0.16b-v3.16b}, [%0]\n st1 {v0.16b-v3.16b}, [%1]\n" : : "r"(s), "r"(d) : "v0", "v1", "v2", "v3", "memory");
}
static void ldpq(uint8_t *d, const uint8_t *s, size_t n) {
	for (; n >= 64; n -= 64, s += 64, d += 64) __asm__ volatile("ldp q0, q1, [%0]\n ldp q2, q3, [%0, #32]\n stp q0, q1, [%1]\n stp q2, q3, [%1, #32]\n" : : "r"(s), "r"(d) : "v0", "v1", "v2", "v3", "memory");
}
static void ldnp(uint8_t *d, const uint8_t *s, size_t n) {
	for (; n >= 64; n -= 64, s += 64, d += 64) __asm__ volatile("ldnp q0, q1, [%0]\n ldnp q2, q3, [%0, #32]\n stp q0, q1, [%1]\n stp q2, q3, [%1, #32]\n" : : "r"(s), "r"(d) : "v0", "v1", "v2", "v3", "memory");
}
static void cada2(uint8_t *d, const uint8_t *s, size_t n) {           /* one 16-byte beat in two */
	for (; n >= 64; n -= 64, s += 64, d += 32) __asm__ volatile("ldr q0, [%0]\n ldr q1, [%0, #32]\n stp q0, q1, [%1]\n" : : "r"(s), "r"(d) : "v0", "v1", "memory");
}
static struct { const char *n; void (*f)(uint8_t *, const uint8_t *, size_t); } M[] = { { "memcpy", cp }, { "ld1x4", ld1 }, { "ldp q", ldpq }, { "ldnp q", ldnp }, { "1 em 2", cada2 } };
struct trab { int m; const uint8_t *s; int y0, y1, pitch, w, passo; };
static void *faz(void *v) { struct trab *t = v; for (int y = t->y0; y < t->y1; y += t->passo) M[t->m].f(buf + (size_t)y * t->w * 4, t->s + (size_t)y * t->pitch, (size_t)t->w * 4); return NULL; }
int main(void)
{
	uint32_t pl[32]; struct drm_mode_get_plane_res r = { .plane_id_ptr = (uint64_t)(uintptr_t)pl, .count_planes = 32 }; struct drm_mode_fb_cmd2 f = { 0 }; int fd = -1;
	for (int i = 0; i < 3; i++) { char p[32]; struct drm_set_client_cap c = { 2, 1 }; snprintf(p, sizeof p, "/dev/dri/card%d", i); fd = open(p, O_RDWR | O_CLOEXEC); if (fd < 0) continue; ioctl(fd, DRM_IOCTL_DROP_MASTER, 0); ioctl(fd, DRM_IOCTL_SET_CLIENT_CAP, &c);
		if (ioctl(fd, DRM_IOCTL_MODE_GETPLANERESOURCES, &r) == 0 && r.count_planes) break; close(fd); fd = -1; }
	for (unsigned i = 0; i < r.count_planes && i < 32; i++) { struct drm_mode_get_plane p = { .plane_id = pl[i] }; if (ioctl(fd, DRM_IOCTL_MODE_GETPLANE, &p) == 0 && p.fb_id) { f.fb_id = p.fb_id; ioctl(fd, DRM_IOCTL_MODE_GETFB2, &f); if (f.width >= 640) break; } }
	struct drm_prime_handle ph = { .handle = f.handles[0], .flags = O_CLOEXEC }; ioctl(fd, DRM_IOCTL_PRIME_HANDLE_TO_FD, &ph);
	size_t n = f.offsets[0] + (size_t)f.pitches[0] * f.height; uint8_t *m = mmap(NULL, n, PROT_READ, MAP_SHARED, ph.fd, 0); if (m == MAP_FAILED) { perror("mmap"); return 1; }
	printf("%ux%u pitch %u\n", f.width, f.height, f.pitches[0]);
	for (unsigned k = 0; k < sizeof M / sizeof *M; k++) for (int passo = 1; passo <= 2; passo++) for (int th = 1; th <= 2; th++) {
		double melhor = 1e9, soma = 0;
		for (int v = 0; v < 12; v++) { double a = ms(); struct trab t[2]; pthread_t p; int meio = f.height / 2;
			t[0] = (struct trab){ k, m + f.offsets[0], 0, th == 2 ? meio : (int)f.height, f.pitches[0], f.width, passo }; t[1] = t[0]; t[1].y0 = meio; t[1].y1 = f.height;
			if (th == 2) pthread_create(&p, NULL, faz, &t[1]); faz(&t[0]); if (th == 2) pthread_join(p, NULL); a = ms() - a; soma += a; if (a < melhor) melhor = a; }
		printf("%-7s linhas %s, %d fio: %.2f ms (melhor %.2f)\n", M[k].n, passo == 1 ? "todas" : "1 em 2", th, soma / 12, melhor);
	}
	return 0;
}
