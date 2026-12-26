/* SPDX-License-Identifier: GPL-3.0-only */
#include "pad.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <linux/input.h>
#include <linux/uinput.h>

#define NOME "H700 Gamepad"           /* the RG35XX H's and SP's (src/device/rg35xxsp_input.h) */

/* The caps' codes on it: A is BTN_EAST, B BTN_SOUTH, X BTN_NORTH, Y BTN_WEST */
static const uint16_t CODIGO[BT_N] = {
	[BT_B] = BTN_SOUTH, [BT_Y] = BTN_WEST, [BT_SELECT] = BTN_SELECT, [BT_START] = BTN_START,
	[BT_CIMA] = BTN_DPAD_UP, [BT_BAIXO] = BTN_DPAD_DOWN, [BT_ESQ] = BTN_DPAD_LEFT, [BT_DIR] = BTN_DPAD_RIGHT,
	[BT_A] = BTN_EAST, [BT_X] = BTN_NORTH, [BT_L] = BTN_TL, [BT_R] = BTN_TR, [BT_L2] = BTN_TL2, [BT_R2] = BTN_TR2,
	[BT_L3] = BTN_THUMBL, [BT_R3] = BTN_THUMBR,
};
static const uint16_t EIXO[4] = { ABS_X, ABS_Y, ABS_RX, ABS_RY };

#define TEM(v, b) ((v)[(b) / (8 * sizeof *(v))] >> ((b) % (8 * sizeof *(v))) & 1)

int pad_acha(const char *nome)
{
	for (int i = 0; i < 32; i++) {
		char p[40], n[80] = "";
		int fd;

		snprintf(p, sizeof p, "/dev/input/event%d", i);
		fd = open(p, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0) continue;
		if (ioctl(fd, EVIOCGNAME(sizeof n - 1), n) > 0 && !strcmp(n, nome ? nome : NOME)) return fd;
		close(fd);
	}
	return -1;
}

bool pad_novo(pad *p, int modelo)
{
	unsigned long k[KEY_CNT / (8 * sizeof(long)) + 1] = { 0 }, a[ABS_CNT / (8 * sizeof(long)) + 1] = { 0 };
	struct uinput_setup u;
	int fd = open("/dev/uinput", O_RDWR | O_NONBLOCK | O_CLOEXEC);

	memset(p, 0, sizeof *p);
	p->fd = -1;
	if (fd < 0) {
		fprintf(stderr, "jadetela: sem uinput: %s\n", strerror(errno));
		return false;
	}
	memset(&u, 0, sizeof u);
	if (ioctl(modelo, EVIOCGID, &u.id) < 0 || ioctl(modelo, EVIOCGNAME(sizeof u.name - 1), u.name) <= 0 ||
	    ioctl(modelo, EVIOCGBIT(EV_KEY, sizeof k), k) < 0 || ioctl(modelo, EVIOCGBIT(EV_ABS, sizeof a), a) < 0 ||
	    ioctl(fd, UI_SET_EVBIT, EV_KEY) < 0 || ioctl(fd, UI_SET_EVBIT, EV_ABS) < 0)
		goto erro;
	/* Every button the handheld's has, MENU too, which is never pressed here:
	 * SDL numbers a pad's buttons by which there are */
	for (int i = BTN_MISC; i < KEY_CNT; i++)
		if (TEM(k, i) && ioctl(fd, UI_SET_KEYBIT, i) < 0) goto erro;
	for (int i = 0; i < ABS_CNT; i++) {
		struct uinput_abs_setup s = { .code = (uint16_t)i };

		if (!TEM(a, i)) continue;
		if (ioctl(modelo, EVIOCGABS(i), &s.absinfo) < 0) goto erro;
		s.absinfo.value = (s.absinfo.minimum + s.absinfo.maximum) / 2;
		if (ioctl(fd, UI_ABS_SETUP, &s) < 0) goto erro;
		for (int j = 0; j < 4; j++)
			if (EIXO[j] == i) {
				p->min[j] = s.absinfo.minimum;
				p->max[j] = s.absinfo.maximum;
			}
	}
	if (ioctl(fd, UI_SET_PHYS, PAD_PHYS) < 0 || ioctl(fd, UI_DEV_SETUP, &u) < 0 || ioctl(fd, UI_DEV_CREATE) < 0) goto erro;
	p->fd = fd;
	return true;
erro:
	fprintf(stderr, "jadetela: o controle nao foi feito: %s\n", strerror(errno));
	close(fd);
	return false;
}

static void ev(struct input_event *e, uint16_t tipo, uint16_t codigo, int32_t v)
{
	memset(e, 0, sizeof *e);
	e->type = tipo;
	e->code = codigo;
	e->value = v;
}

void pad_poe(pad *p, const padestado *e)
{
	struct input_event v[BT_N + 5];
	uint32_t mudou = (p->e.botoes ^ e->botoes) & BT_TODOS;
	int n = 0;

	for (int i = 0; i < BT_N; i++)
		if (mudou >> i & 1) ev(&v[n++], EV_KEY, CODIGO[i], (int)(e->botoes >> i & 1));
	for (int i = 0; i < 4; i++) {
		long meia = ((long)p->max[i] - p->min[i]) / 2;

		if (p->e.eixo[i] == e->eixo[i] || !meia) continue;
		ev(&v[n++], EV_ABS, EIXO[i], (int)(p->min[i] + meia + e->eixo[i] * meia / 32767));
	}
	p->e = *e;
	if (!n || p->fd < 0) return;
	ev(&v[n++], EV_SYN, SYN_REPORT, 0);
	if (write(p->fd, v, sizeof *v * (size_t)n) < 0)
		fprintf(stderr, "jadetela: o controle nao aceitou: %s\n", strerror(errno));
}

void pad_larga(pad *p)
{
	static const padestado nada;

	if (p->fd < 0) return;
	pad_poe(p, &nada);
	ioctl(p->fd, UI_DEV_DESTROY);
	close(p->fd);
	p->fd = -1;
}

void pad_faixa(int fd, int min[4], int max[4])
{
	for (int i = 0; i < 4; i++) {
		struct input_absinfo a;

		min[i] = max[i] = 0;
		if (ioctl(fd, EVIOCGABS(EIXO[i]), &a) < 0) continue;
		min[i] = a.minimum;
		max[i] = a.maximum;
	}
}

bool pad_ouve(int fd, padestado *e, const int min[4], const int max[4])
{
	struct input_event v[32];
	padestado era = *e;
	ssize_t t;

	while ((t = read(fd, v, sizeof v)) > 0)
		for (size_t i = 0; i < (size_t)t / sizeof *v; i++) {
			if (v[i].type == EV_KEY) {
				for (int b = 0; b < BT_N; b++)
					if (CODIGO[b] == v[i].code) e->botoes = v[i].value ? e->botoes | 1u << b : e->botoes & ~(1u << b);
			} else if (v[i].type == EV_ABS) {
				for (int j = 0; j < 4; j++) {
					long meia = ((long)max[j] - min[j]) / 2, d = v[i].value - min[j] - meia;

					if (EIXO[j] != v[i].code || !meia) continue;
					d = d * 32767 / meia;
					/* A stick at rest is not always at its middle */
					if (d > -3300 && d < 3300) d = 0;
					e->eixo[j] = (int16_t)(d > 32767 ? 32767 : d < -32767 ? -32767 : d);
				}
			}
		}
	return memcmp(&era, e, sizeof era) != 0;
}
