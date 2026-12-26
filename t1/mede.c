/* SPDX-License-Identifier: GPL-3.0-only */
/* What reading the screen and packing it costs on this handheld, beside the
 * game that runs: mede SECONDS */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <turbojpeg.h>

#include "tela.h"

static double ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

int main(int argc, char **argv)
{
	static uint8_t px[TELA_MAX_W * TELA_MAX_H * 4];
	quadro q = { .px = px };
	double fim = ms() + (argc > 1 ? atof(argv[1]) : 5) * 1000;
	unsigned char *out;
	tjhandle tj = tjInitCompress();
	tela t;

	if (!tela_abre(&t, argc > 2 ? argv[2] : NULL)) {
		puts("sem tela");
		return 1;
	}
	out = tjAlloc((int)tjBufSize(TELA_MAX_W, TELA_MAX_H, TJSAMP_420));
	for (int passo = 1; passo <= 2; passo++) {
		static const int qs[] = { 45, 60, 75 };
		double le = 0, faz[3] = { 0 }, tam[3] = { 0 }, ate = passo == 1 ? ms() + (fim - ms()) / 2 : fim;
		int n = 0, iguais = 0, nada = 0;

		while (ms() < ate) {
			struct timespec s = { 0, 4000000 };
			double a = ms(), b;
			int r = tela_le(&t, &q, passo, (long)a);

			b = ms();
			if (r <= 0) {
				if (r) nada++;
				else iguais++;
				nanosleep(&s, NULL);
				continue;
			}
			le += b - a;
			for (int i = 0; i < 3; i++) {
				unsigned long size = tjBufSize(TELA_MAX_W, TELA_MAX_H, TJSAMP_420);

				a = ms();
				tjCompress2(tj, q.px, q.w, q.w * 4, q.h, TJPF_BGRX, &out, &size, TJSAMP_420, qs[i], TJFLAG_NOREALLOC | TJFLAG_FASTDCT);
				faz[i] += ms() - a;
				tam[i] += size;
			}
			n++;
		}
		if (n) printf("%dx%d: %d quadros (%d iguais, %d sem tela) | ler %.2f ms | jpeg q45 %.2f ms %.1f KB, q60 %.2f ms %.1f KB, q75 %.2f ms %.1f KB\n", q.w, q.h, n, iguais, nada,
		              le / n, faz[0] / n, tam[0] / n / 1024, faz[1] / n, tam[1] / n / 1024, faz[2] / n, tam[2] / n / 1024);
		else printf("passo %d: nenhum quadro (%d iguais, %d sem tela)\n", passo, iguais, nada);
	}
	tela_fecha(&t);
	return 0;
}
