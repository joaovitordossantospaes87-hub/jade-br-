/* SPDX-License-Identifier: GPL-3.0-only */
/* Jade BR: jadetela, a Port played by two or more: the game runs on this
 * handheld alone, whoever plays along sees its screen from where they are and
 * holds one more controller of it. So any Port with two players on one screen
 * can be played from afar, whatever it knows of networks, and only one of
 * them needs to have it.
 *
 * Jogar Junto's page (usr/share/jade/loja, loja_junto.py) starts it as a room
 * for a Port is opened, and the room's code is on the screen: from then on a
 * phone or a computer on the same Wi-Fi may open the page (res/web/jogar) and
 * wait. launch.sh says when the Port is about to start (USR1): the pads are
 * made (pad.h), so the game finds them there, and the screen goes out from
 * then on; and when it ended (TERM).
 *
 *   jadetela --raiz DIR --ip IP [--porta N]... [--pin DIGITS] [--titulo NAME]
 *            [--jogadores N] [--pai PID] [--pasta DIR]
 *   jadetela --qr TEXT      the text's QR code, a row a line, 1 dark
 *
 * In --pasta (/tmp): jade-tela.pid; jade-tela-estado, a line of JSON for the
 * page, at each change; jade-tela-pronta, once the pads are there. With no
 * USR1 a minute after the page (--pai) is gone, it ends by itself: a room
 * nobody opened a game for.
 *
 * Two threads. One reads the screen (tela.h) and packs it (libjpeg-turbo)
 * while somebody watches; the other has the sockets, so a button pressed far
 * away never waits for a picture. The page and the rules at its door are
 * p2d's (src/p2d: guest.h, door.h, ws.h), and the server the launcher's
 * (src/httpd.h). A picture goes to each guest when it has drawn the one
 * before the last, so a slow link gets fewer pictures, never old ones; and
 * one that gets too few, or a game that needs the processor, brings the
 * quality down a step at a time (NIVEL). */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <turbojpeg.h>

#include "../captive.h"
#include "../httpd.h"
#include "../monoclock.h"
#include "../p2d/door.h"
#include "../p2d/guest.h"
#include "../p2d/ws.h"
#include "../qr.h"
#include "pad.h"
#include "somshare.h"
#include "tela.h"

#define LUGARES    3               /* players 2 to 4 */
#define VISITAS    (LUGARES + 3)   /* and who is being told there is no room */
#define PORTA_MS   5000L           /* at the door without a PIN */
#define SOLTA_MS   1000L           /* a pad with no news: let go (the page repeats it every 100 ms) */
#define ORFA_MS    60000L          /* from the page's end to the Port's start */
#define ADEUS_MS   500L            /* for the guests to hear the end */
#define CABECA     14              /* a picture's message before its bytes */
#define SOM_MAX    4800            /* a message's most sound: 200 ms of 24 kHz */

/* The steps of quality: every n-th pixel and row, the JPEG's, and a picture
 * each so many ms. Measured on the RG35XX H at its top clock (2026-12-26),
 * 640x480: 8 ms to read and 6.5 to pack; 320x240: 4 and 2. */
static const struct { int passo, salta, q, ms; } NIVEL[] = {
	{ 1, 1, 72, 33 }, { 1, 1, 58, 33 }, { 1, 1, 46, 40 },
	{ 2, 2, 72, 33 }, { 2, 2, 56, 40 }, { 2, 2, 45, 66 },
};
#define NIVEIS ((int)(sizeof NIVEL / sizeof *NIVEL))

static const char *g_raiz, *g_ip, *g_pasta = "/tmp", *g_titulo = "", *g_fonte, *g_som_arq = JTS_PATH;
static char g_pin[GUEST_PIN_MAX + 1];
static int g_jogadores = 2;
static pid_t g_pai;
static bool g_sem_pad;             /* tests: the pads' changes on stdout */
static volatile sig_atomic_t g_term, g_comeca;

/* ---- the pictures: a thread of its own ------------------------------------ */

typedef struct {
	unsigned char *b;
	unsigned long cabe, n;     /* its room, its bytes */
	uint32_t num;              /* the picture's number, 0 for none */
	int tela_w, tela_h;
} foto;

static struct {
	pthread_mutex_t m;
	pthread_cond_t c;
	bool ver, fim;             /* somebody watches; the end */
	int nivel;
	foto f[2];                 /* the newest, and the one being made */
	int nova;
	uint32_t num;
	int aviso;                 /* an eventfd: a new one is there */
	double ler, fazer;         /* ms a picture, for the log */
	int cega;                  /* reads in a row with no picture */
} C = { .m = PTHREAD_MUTEX_INITIALIZER, .c = PTHREAD_COND_INITIALIZER };

static double ms_f(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

/* `q` packed into the picture not being sent, which then is the newest */
static bool foto_faz(tjhandle j, const quadro *q, int nivel)
{
	foto *f = &C.f[C.nova ^ 1];
	unsigned long cabe = tjBufSize(q->w, q->h, TJSAMP_420), n;
	uint64_t um = 1;

	if (f->cabe < cabe) {
		unsigned char *b = realloc(f->b, cabe);

		if (!b) return false;
		f->b = b;
		f->cabe = cabe;
	}
	n = f->cabe;
	if (tjCompress2(j, (const unsigned char *)q->px, q->w, q->w * 4, q->h, TJPF_BGRX, &f->b, &n, TJSAMP_420,
	                NIVEL[nivel].q, TJFLAG_FASTDCT | TJFLAG_NOREALLOC) != 0) {
		fprintf(stderr, "jadetela: a picture did not pack: %s\n", tjGetErrorStr2(j));
		return false;
	}
	pthread_mutex_lock(&C.m);
	f->n = n;
	f->tela_w = q->tela_w;
	f->tela_h = q->tela_h;
	f->num = ++C.num ? C.num : ++C.num;
	C.nova ^= 1;
	pthread_mutex_unlock(&C.m);
	(void)!write(C.aviso, &um, sizeof um);
	return true;
}

static void *captura(void *x)
{
	tjhandle j = tjInitCompress();
	tela t;
	quadro q;
	bool aberta = false;
	double prox = 0;
	uint64_t era = 0;                  /* the last one packed, and how */
	int era_nivel = -1;

	(void)x;
	memset(&t, 0, sizeof t);
	if (!j || !quadro_novo(&q)) return NULL;
	for (;;) {
		double a, b;
		int nivel, passo, salta, r;

		pthread_mutex_lock(&C.m);
		while (!C.ver && !C.fim) {
			/* Nobody watches: not a wakeup, and the screen let go of */
			if (aberta) {
				tela_fecha(&t);
				aberta = false;
			}
			pthread_cond_wait(&C.c, &C.m);
			prox = 0;
		}
		nivel = C.nivel;
		pthread_mutex_unlock(&C.m);
		if (C.fim) break;
		a = ms_f();
		if (!aberta && !(aberta = tela_abre(&t, g_fonte))) {
			C.cega++;
			usleep(250000);
			continue;
		}
		if (a < prox) {
			usleep((useconds_t)((prox - a) * 1000));
			a = ms_f();
		}
		prox = prox + NIVEL[nivel].ms > a ? prox + NIVEL[nivel].ms : a + NIVEL[nivel].ms;
		/* A television on the HDMI port has a screen of its own size */
		passo = NIVEL[nivel].passo;
		salta = NIVEL[nivel].salta;
		if (q.tela_w > 800) passo = salta = 2;
		r = tela_le(&t, &q, passo, salta, (long)a);
		b = ms_f();
		if (r < 0) {
			/* Nothing on the screen for a moment: one program takes it
			 * from another */
			C.cega++;
			continue;
		}
		C.cega = 0;
		/* The same picture again (a pause, a menu) is not packed twice */
		if (r > 0 && (q.soma != era || nivel != era_nivel) && foto_faz(j, &q, nivel)) {
			era = q.soma;
			era_nivel = nivel;
			C.ler += (b - a - C.ler) * 0.1;
			C.fazer += (ms_f() - b - C.fazer) * 0.1;
		}
	}
	if (aberta) tela_fecha(&t);
	free(q.px);
	tjDestroy(j);
	return NULL;
}

static void ver(bool sim, int nivel)
{
	pthread_mutex_lock(&C.m);
	C.ver = sim;
	C.nivel = nivel;
	pthread_cond_signal(&C.c);
	pthread_mutex_unlock(&C.m);
}

/* ---- the sound ------------------------------------------------------------ */

static jts *g_som;

static void som_abre(void)
{
	int fd = open(g_som_arq, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	void *m;

	if (fd < 0 || ftruncate(fd, sizeof(jts)) != 0) {
		fprintf(stderr, "jadetela: no sound to share: %s\n", strerror(errno));
		if (fd >= 0) close(fd);
		return;
	}
	m = mmap(NULL, sizeof(jts), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	close(fd);
	if (m == MAP_FAILED) return;
	g_som = m;
	__atomic_store_n(&g_som->magic, JTS_MAGIC, __ATOMIC_RELEASE);
}

/* ---- who plays ------------------------------------------------------------ */

typedef struct {
	int      visita;           /* its socket's slot, -1 for none */
	pad      p;
	bool     tem;              /* the pad was made */
	padestado quer;            /* what its player holds, once the game runs */
	long     pad_ms;
	uint32_t foto;             /* the last picture sent */
	uint32_t recado;           /* the last message's number */
	long     recado_ms;
	bool     som;
	uint32_t ouvido;           /* the ring, up to where it was sent */
	unsigned foram, cabiam;    /* pictures sent and pictures there were, this second */
} lugar;

static guest g_visita[VISITAS];
static bool g_na_porta[VISITAS];
static long g_porta_ms[VISITAS];
static door_peer g_de[VISITAS];
static lugar g_lugar[LUGARES];
static bool g_jogando, g_mudou = true;
static int g_modelo = -1;          /* the handheld's own pad */
static int g_nivel;

static int gente(void)
{
	int n = 0;

	for (int k = 0; k < LUGARES; k++) n += g_lugar[k].visita >= 0;
	return n;
}

/* One more pad. The first are made as the game starts; a player who comes
 * later than there are gets a new one, and a game that looks for pads as they
 * come finds it. */
static void pad_faz(int k)
{
	lugar *l = &g_lugar[k];

	if (l->tem) return;
	l->tem = true;
	l->p.fd = -1;
	if (g_sem_pad) return;
	if (g_modelo < 0) g_modelo = pad_acha(NULL);
	if (g_modelo < 0) fprintf(stderr, "jadetela: the handheld's own pad was not found\n");
	else if (pad_novo(&l->p, g_modelo)) fprintf(stderr, "jadetela: player %d's pad is there\n", k + 2);
}

static void pad_quer(int k, const padestado *e)
{
	lugar *l = &g_lugar[k];
	padestado n = *e;

	/* SELECT with START closes a game here: who plays along does not close
	 * the other's */
	if ((n.botoes >> BT_SELECT & 1) && (n.botoes >> BT_START & 1)) n.botoes &= ~(1u << BT_SELECT);
	l->quer = n;
	if (!g_jogando || !l->tem) return;
	if (g_sem_pad) {
		if (memcmp(&l->p.e, &n, sizeof n)) {
			printf("pad %d %04x %d %d %d %d\n", k + 2, (unsigned)n.botoes, n.eixo[0], n.eixo[1], n.eixo[2], n.eixo[3]);
			fflush(stdout);
		}
		l->p.e = n;
		return;
	}
	pad_poe(&l->p, &n);
}

static void diz(int k)
{
	char s[400], t[200];
	size_t n = 0;

	/* The title inside a JSON string: what it cannot hold is left out */
	for (const char *c = g_titulo; *c && n + 1 < sizeof t; c++)
		if ((unsigned char)*c >= 32 && *c != '"' && *c != '\\') t[n++] = *c;
	t[n] = '\0';
	snprintf(s, sizeof s, "S{\"state\":\"%s\",\"player\":%d,\"title\":\"%s\"}", g_jogando ? "playing" : "waiting", k + 2, t);
	guest_text(&g_visita[g_lugar[k].visita], s);
}

static void senta(int i)
{
	int k;

	for (k = 0; k < g_jogadores - 1 && g_lugar[k].visita >= 0; k++) ;
	if (k >= g_jogadores - 1) {
		guest_text(&g_visita[i], "S{\"state\":\"taken\"}");
		guest_close(&g_visita[i], 1000);
		return;
	}
	g_lugar[k].visita = i;
	g_lugar[k].foto = 0;
	g_lugar[k].som = false;
	g_lugar[k].foram = g_lugar[k].cabiam = 0;
	if (g_jogando) pad_faz(k);
	diz(k);
	g_mudou = true;
	fprintf(stderr, "jadetela: player %d is here\n", k + 2);
}

static void levanta(int k)
{
	static const padestado nada;
	int i = g_lugar[k].visita;

	if (i < 0) return;
	pad_quer(k, &nada);
	g_lugar[k].visita = -1;
	g_mudou = true;
	fprintf(stderr, "jadetela: player %d left: %s\n", k + 2, g_visita[i].why ? g_visita[i].why : "the end");
}

static int lugar_de(int i)
{
	for (int k = 0; k < LUGARES; k++)
		if (g_lugar[k].visita == i) return k;
	return -1;
}

static void chegou(int fd, void *ctx)
{
	int i;

	(void)ctx;
	for (i = 0; i < VISITAS && g_visita[i].fd >= 0; i++) ;
	if (i == VISITAS) {
		guest_refuse(fd, "S{\"state\":\"taken\"}", 1000);
		return;
	}
	guest_open(&g_visita[i], fd, now_ms());
	g_na_porta[i] = door_on();
	if (!g_na_porta[i]) {
		senta(i);
		return;
	}
	g_porta_ms[i] = now_ms();
	door_peer_of(fd, &g_de[i]);
	guest_text(&g_visita[i], "S{\"state\":\"pin\"}");
}

static void porta(int i, const guest_news *n, long agora)
{
	int faltam;
	char s[48];

	switch (door_knock(&g_de[i], n->pin, n->pin_len, agora, &faltam)) {
	case DOOR_IN:
		g_na_porta[i] = false;
		senta(i);
		return;
	case DOOR_WRONG:
		snprintf(s, sizeof s, "S{\"state\":\"wrong\",\"left\":%d}", faltam);
		guest_text(&g_visita[i], s);
		break;
	case DOOR_LOCKED:
		guest_text(&g_visita[i], "S{\"state\":\"locked\"}");
		break;
	case DOOR_CLOSED:
		guest_text(&g_visita[i], "S{\"state\":\"closed\"}");
		break;
	}
	guest_close(&g_visita[i], 1000);
}

static bool visitas(long agora)
{
	bool andou = false;

	for (int i = 0; i < VISITAS; i++) {
		guest *g = &g_visita[i];
		guest_news n;
		bool vive;
		int k;

		if (g->fd < 0) continue;
		vive = guest_poll(g, agora, &n);
		andou |= n.moved;
		if (g_na_porta[i]) {
			if (vive && !g->closing) {
				if (n.pin_said) porta(i, &n, agora);
				else if (agora - g_porta_ms[i] >= PORTA_MS) guest_close(g, 1000);
			}
			if (!vive) {
				g_na_porta[i] = false;
				guest_drop(g);
			}
			continue;
		}
		k = lugar_de(i);
		if (k >= 0 && (n.quad || n.pad >= 0)) {
			padestado e = { .botoes = n.quad ? n.quad_pad & BT_TODOS : (uint32_t)n.pad };

			for (int a = 0; n.quad && a < 4; a++) e.eixo[a] = (int16_t)(n.quad_axis[a] < -127 ? -32767 : n.quad_axis[a] * 32767 / 127);
			pad_quer(k, &e);
			g_lugar[k].pad_ms = agora;
		}
		if (k >= 0 && n.sound >= 0) {
			g_lugar[k].som = n.sound && g_som;
			if (g_som) g_lugar[k].ouvido = __atomic_load_n(&g_som->pos, __ATOMIC_ACQUIRE);
		}
		if (k >= 0 && n.key) g_lugar[k].foto = 0;
		if (!vive) guest_drop(g);
		if (k >= 0 && (g->fd < 0 || g->closing)) levanta(k);
	}
	return andou;
}

static uint8_t *le16(uint8_t *p, unsigned v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	return p + 2;
}

/* What was played since the last message, at half its rate and one channel */
static unsigned som_poe(lugar *l, uint8_t *p, unsigned max)
{
	uint32_t pos = __atomic_load_n(&g_som->pos, __ATOMIC_ACQUIRE), tem = pos - l->ouvido;
	unsigned n;

	if (tem > g_som->rate / 4) l->ouvido = pos - g_som->rate / 20;      /* too far behind: from now */
	n = (pos - l->ouvido) / 2;
	if (n > max) n = max;
	for (unsigned i = 0; i < n; i++, l->ouvido += 2) {
		const int16_t *a = &g_som->s[l->ouvido % JTS_FRAMES * 2], *b = &g_som->s[(l->ouvido + 1) % JTS_FRAMES * 2];

		p = le16(p, (unsigned)((a[0] + a[1] + b[0] + b[1]) / 4) & 0xffff);
	}
	return n;
}

/* 'J', flags (0), the number (4), the screen's size (2, 2), the sound's rate
 * (2) and samples (2), the sound, the picture's JPEG if there is a new one */
static bool manda(long agora)
{
	bool andou = false;

	for (int k = 0; k < LUGARES; k++) {
		lugar *l = &g_lugar[k];
		const foto *f;
		uint8_t *p, *c, *m;
		size_t cabe;
		unsigned n = 0;
		bool nova;

		if (l->visita < 0 || !g_jogando) continue;
		pthread_mutex_lock(&C.m);
		f = &C.f[C.nova];
		nova = f->num && f->num != l->foto;
		if (!guest_ready(&g_visita[l->visita]) || (!nova && !(l->som && agora - l->recado_ms >= 40))) {
			pthread_mutex_unlock(&C.m);
			continue;
		}
		p = c = m = guest_frame_room(&g_visita[l->visita], &cabe);
		p += CABECA;
		if (l->som) n = som_poe(l, p, SOM_MAX);
		if (!nova && !n) {
			pthread_mutex_unlock(&C.m);
			continue;
		}
		p += n * 2;
		*c++ = 'J';
		*c++ = 0;
		l->recado++;
		c = le16(c, l->recado & 0xffff);
		c = le16(c, l->recado >> 16);
		c = le16(c, (unsigned)f->tela_w);
		c = le16(c, (unsigned)f->tela_h);
		c = le16(c, g_som ? g_som->rate / 2 : 24000);
		le16(c, n);
		if (nova && (size_t)CABECA + n * 2 + f->n <= cabe) {
			memcpy(p, f->b, f->n);
			p += f->n;
			l->foram++;
			l->foto = f->num;
		}
		pthread_mutex_unlock(&C.m);
		guest_frame_put(&g_visita[l->visita], (size_t)(p - m), l->recado);
		l->recado_ms = agora;
		andou = true;
	}
	return andou;
}

/* ---- the quality ---------------------------------------------------------- */

/* The share of the processor in use since the last call, 0 to 1 */
static double ocupado(void)
{
	static unsigned long long era_t, era_p;
	unsigned long long v[8] = { 0 }, t = 0, p, dt, dp;
	FILE *f = fopen("/proc/stat", "r");

	if (!f) return 0;
	if (fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]) != 8) v[3] = 1;
	fclose(f);
	for (int i = 0; i < 8; i++) t += v[i];
	p = v[3] + v[4];
	dt = t - era_t;
	dp = p - era_p;
	era_t = t;
	era_p = p;
	return dt ? 1.0 - (double)dp / (double)dt : 0;
}

static void qualidade(void)
{
	static int bons, espera = 5, desde;
	static uint32_t era;
	double pior = 1, cpu = ocupado();
	uint32_t ha = C.num - era;
	int n = g_nivel;

	era = C.num;
	desde++;
	for (int k = 0; k < LUGARES; k++) {
		lugar *l = &g_lugar[k];

		if (l->visita >= 0 && ha >= 8) {
			double c = (double)l->foram / ha;

			if (c < pior) pior = c;
		}
		l->foram = 0;
	}
	if (desde < 2 || !g_jogando) return;            /* the first second after a change says little */
	if ((pior < 0.7 || cpu > 0.96) && n < NIVEIS - 1) {
		/* Back down right after a step up: longer until the next try */
		if (desde <= 8 && espera < 80) espera *= 2;
		n++;
		bons = 0;
	} else if (pior > 0.92 && cpu < 0.8) {
		if (++bons >= espera && n > 0) {
			n--;
			bons = 0;
		}
	} else {
		bons = 0;
	}
	if (n != g_nivel) {
		fprintf(stderr, "jadetela: quality %d to %d (%.0f%% of the pictures arrive, the processor %.0f%% busy, %.1f ms to read and %.1f to pack)\n",
		        g_nivel, n, pior * 100, cpu * 100, C.ler, C.fazer);
		g_nivel = n;
		desde = 0;
		ver(true, n);
	}
}

/* ---- the page ------------------------------------------------------------- */

static bool nossa(const char *host)
{
	return captive_host_is(host, g_ip);
}

static bool origem(const char *o)
{
	size_t k = strlen(g_ip);
	char porta[8];

	if (!o || strncasecmp(o, "http://", 7) || strncasecmp(o + 7, g_ip, k)) return false;
	o += 7 + k;
	if (!*o) return httpd_port() == 80;
	snprintf(porta, sizeof porta, ":%d", httpd_port());
	return !strcmp(o, porta);
}

static void pedido(httpd_req *r, bool done, void *ctx)
{
	static const struct { const char *url, *arq, *mime; } A[] = {
		{ "/", "index.html", "text/html; charset=utf-8" },
		{ "/jogar.css", "jogar.css", "text/css; charset=utf-8" },
		{ "/jogar.js", "jogar.js", "text/javascript; charset=utf-8" },
		{ "/icone.svg", "icone.svg", "image/svg+xml" },
	};
	const char *u = httpd_path(r);
	char p[600], a[29];

	(void)ctx;
	if (!done) httpd_want_body(r, HTTPD_BODY_NONE, NULL);
	if (strcmp(httpd_method(r), "GET")) {
		httpd_reply_status(r, 405, "GET only");
		return;
	}
	if (!nossa(httpd_header(r, "Host"))) {
		httpd_reply_status(r, 404, "no");
		return;
	}
	if (!strcmp(u, "/ws")) {
		const char *up = httpd_header(r, "Upgrade"), *key = httpd_header(r, "Sec-WebSocket-Key"), *v = httpd_header(r, "Sec-WebSocket-Version");

		if (!up || strcasecmp(up, "websocket") || !v || strcmp(v, "13") || !key || !*key || !ws_accept_key(key, a)) {
			httpd_reply_status(r, 400, "not a WebSocket request");
			return;
		}
		/* Any page may open a WebSocket anywhere: only ours may this one */
		if (!origem(httpd_header(r, "Origin"))) {
			httpd_reply_status(r, 403, "only the game's page may open this");
			return;
		}
		snprintf(p, sizeof p, "Upgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n", a);
		httpd_reply_upgrade(r, p, chegou, NULL);
		return;
	}
	for (size_t i = 0; i < sizeof A / sizeof *A; i++)
		if (!strcmp(u, A[i].url)) {
			snprintf(p, sizeof p, "%s/%s", g_raiz, A[i].arq);
			httpd_reply_static(r, p, A[i].mime);
			return;
		}
	httpd_reply_status(r, 404, "no");
}

/* ---- start, end ----------------------------------------------------------- */

static void arquivo(const char *nome, const char *texto)
{
	char p[256], t[270];
	FILE *f;

	snprintf(p, sizeof p, "%s/%s", g_pasta, nome);
	if (!texto) {
		unlink(p);
		return;
	}
	snprintf(t, sizeof t, "%s.novo", p);
	f = fopen(t, "w");
	if (!f) return;
	fputs(texto, f);
	if (fclose(f) == 0) rename(t, p);
}

static void estado(void)
{
	char s[120];

	if (!g_mudou) return;
	g_mudou = false;
	snprintf(s, sizeof s, "{\"porta\":%d,\"gente\":%d,\"jogando\":%s}\n", httpd_port(), gente(), g_jogando ? "true" : "false");
	arquivo("jade-tela-estado", s);
}

static void comeca(void)
{
	g_jogando = true;
	for (int k = 0; k < LUGARES; k++)
		if (k == 0 || g_lugar[k].visita >= 0) pad_faz(k);
	som_abre();
	for (int k = 0; k < LUGARES; k++)
		if (g_lugar[k].visita >= 0) diz(k);
	/* Below the game from here on, whatever it needs of the processor */
	setpriority(PRIO_PROCESS, 0, 5);
	g_mudou = true;
	estado();
	arquivo("jade-tela-pronta", "1\n");
	fprintf(stderr, "jadetela: the game starts, %d with it\n", gente());
}

static int fim(void)
{
	long ate = now_ms() + ADEUS_MS;
	bool falta = true;

	pthread_mutex_lock(&C.m);
	C.fim = true;
	pthread_cond_signal(&C.c);
	pthread_mutex_unlock(&C.m);
	for (int i = 0; i < VISITAS; i++) {
		if (g_visita[i].fd < 0) continue;
		guest_text(&g_visita[i], "S{\"state\":\"ended\"}");
		guest_close(&g_visita[i], 1001);
	}
	for (int k = 0; k < LUGARES; k++) {
		levanta(k);
		if (g_lugar[k].tem) pad_larga(&g_lugar[k].p);
	}
	while (falta && now_ms() < ate) {
		visitas(now_ms());
		falta = false;
		for (int i = 0; i < VISITAS; i++) falta |= g_visita[i].fd >= 0;
		usleep(2000);
	}
	httpd_stop();
	if (g_som) unlink(g_som_arq);
	arquivo("jade-tela-pronta", NULL);
	arquivo("jade-tela-estado", NULL);
	arquivo("jade-tela.pid", NULL);
	fprintf(stderr, "jadetela: the end\n");
	return 0;
}

static void sinal(int s)
{
	if (s == SIGUSR1) g_comeca = 1;
	else g_term = 1;
}

static int qr(const char *texto)
{
	static unsigned char m[QR_SIZE_MAX * QR_SIZE_MAX];
	int n = qr_encode(texto, m);

	for (int y = 0; y < n; y++) {
		for (int x = 0; x < n; x++) putchar(m[y * n + x] ? '1' : '0');
		putchar('\n');
	}
	return n > 0 ? 0 : 1;
}

/* Until something happens on a socket, a picture is there, or `ms` went by */
static void espera(int ms)
{
	struct pollfd p[2 + VISITAS];
	uint64_t n;
	nfds_t q = 0;

	/* httpd's own connections are not told: looked at again soon */
	if (httpd_conn_count() > 0 && ms > 2) ms = 2;
	p[q++] = (struct pollfd){ .fd = C.aviso, .events = POLLIN };
	p[q++] = (struct pollfd){ .fd = httpd_fd(), .events = POLLIN };
	for (int i = 0; i < VISITAS; i++)
		if (g_visita[i].fd >= 0)
			p[q++] = (struct pollfd){ .fd = g_visita[i].fd, .events = (short)(POLLIN | (g_visita[i].out_end || g_visita[i].ctl_len ? POLLOUT : 0)) };
	if (poll(p, q, ms) > 0 && p[0].revents) (void)!read(C.aviso, &n, sizeof n);
}

static void uso(void)
{
	fprintf(stderr, "usage: jadetela --raiz DIR --ip IP [--porta N]... [--pin DIGITS] [--titulo NAME] [--jogadores N]\n"
	                "                [--pai PID] [--pasta DIR] [--som FILE] [--fonte sintetica] [--sem-pad] [--ja]\n"
	                "       jadetela --qr TEXT\n");
	exit(2);
}

int main(int argc, char **argv)
{
	int portas[6], nportas = 0;
	struct sigaction sa;
	pthread_t fio;
	long agora, segundo, sem_pai = 0;
	bool ja = false;

	for (int i = 1; i < argc; i++) {
		const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;

		if (!strcmp(a, "--sem-pad")) g_sem_pad = true;
		else if (!strcmp(a, "--ja")) ja = true;
		else if (!v) uso();
		else {
			i++;
			if (!strcmp(a, "--qr")) return qr(v);
			else if (!strcmp(a, "--raiz")) g_raiz = v;
			else if (!strcmp(a, "--ip")) g_ip = v;
			else if (!strcmp(a, "--porta") && nportas < 6) portas[nportas++] = atoi(v);
			else if (!strcmp(a, "--titulo")) g_titulo = v;
			else if (!strcmp(a, "--jogadores")) g_jogadores = atoi(v);
			else if (!strcmp(a, "--pai")) g_pai = (pid_t)atoi(v);
			else if (!strcmp(a, "--pasta")) g_pasta = v;
			else if (!strcmp(a, "--som")) g_som_arq = v;
			else if (!strcmp(a, "--fonte")) g_fonte = v;
			else if (!strcmp(a, "--pin") && strlen(v) <= GUEST_PIN_MAX && strspn(v, "0123456789") == strlen(v)) strcpy(g_pin, v);
			else uso();
		}
	}
	if (!g_raiz || !g_ip || g_jogadores < 2 || g_jogadores > LUGARES + 1) uso();
	if (!nportas) {
		portas[nportas++] = 80;
		portas[nportas++] = 8080;
		portas[nportas++] = 8090;
	}
	memset(&sa, 0, sizeof sa);
	sa.sa_handler = sinal;
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGUSR1, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);
	door_init(g_pin, 0);
	C.aviso = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
	for (int i = 0; i < VISITAS; i++)
		if (!guest_alloc(&g_visita[i], CABECA + SOM_MAX * 2 + 400000)) return 1;
	for (int k = 0; k < LUGARES; k++) {
		g_lugar[k].visita = -1;
		g_lugar[k].p.fd = -1;
	}
	httpd_always("Content-Security-Policy: frame-ancestors 'none'\r\nX-Frame-Options: DENY\r\n");
	if (!httpd_start_on(g_ip, portas, nportas)) {
		fprintf(stderr, "jadetela: cannot listen on %s: %s\n", g_ip, strerror(errno));
		return 1;
	}
	if (pthread_create(&fio, NULL, captura, NULL) != 0) return 1;
	{
		char s[24];

		snprintf(s, sizeof s, "%d\n", (int)getpid());
		arquivo("jade-tela-pronta", NULL);
		arquivo("jade-tela.pid", s);
	}
	estado();
	fprintf(stderr, "jadetela: http://%s:%d, for %d players\n", g_ip, httpd_port(), g_jogadores);
	if (ja) g_comeca = 1;
	segundo = now_ms();
	while (!g_term) {
		bool andou, olha;

		if (g_comeca && !g_jogando) comeca();
		andou = httpd_poll(pedido, NULL, NULL) > 0;
		agora = now_ms();
		andou |= visitas(agora);
		olha = g_jogando && gente() > 0;
		if (olha != C.ver) ver(olha, g_nivel);
		andou |= manda(agora);
		for (int k = 0; k < LUGARES; k++) {
			static const padestado nada;

			if (g_lugar[k].visita >= 0 && memcmp(&g_lugar[k].quer, &nada, sizeof nada) && agora - g_lugar[k].pad_ms >= SOLTA_MS) pad_quer(k, &nada);
		}
		if (agora - segundo >= 1000) {
			segundo = agora;
			if (olha) qualidade();
			/* The page that opened the room is gone and no game came */
			if (!g_jogando && g_pai > 0 && kill(g_pai, 0) != 0) {
				if (!sem_pai) sem_pai = agora;
				if (agora - sem_pai >= ORFA_MS) break;
			}
		}
		estado();
		if (!andou) espera(olha ? 10 : 200);
	}
	fim();
	pthread_join(fio, NULL);
	return 0;
}
