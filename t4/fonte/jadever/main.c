/* SPDX-License-Identifier: GPL-3.0-only */
/* Jade BR: jadever, somebody else's Port on this handheld: its picture and
 * its sound come over the sealed line (src/jadetela/cano.h, conversa.h), and
 * this handheld's buttons go there, a second controller of that game. Nothing
 * of the game is here, nor needs to be.
 *
 * Jogar Junto (usr/share/jade/loja, loja_junto.py) finds the room and opens
 * the way (tela.py), then becomes this program, with what it found in a file:
 *
 *   jadever FILE      ip= porta= minha= chave=HEX titulo= quem= fonte= fundo=
 *
 * One thread has the line: a button goes out as it is pressed, whatever the
 * picture is doing; the pieces of the pictures come together and the sound is
 * unpacked as it comes. The other draws the newest whole picture. */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <time.h>
#include <unistd.h>

#include <SDL.h>
#include <SDL_ttf.h>
#include <opus.h>
#include <turbojpeg.h>

#include "../jadetela/conversa.h"
#include "../jadetela/pad.h"
#include "../monoclock.h"

#define FRACA_MS   1500L               /* with no word: said on the screen */
#define CAIU_MS    15000L              /* and given up */
#define PRIMEIRA_MS 10000L             /* the first word */

/* ---- what tela.py wrote --------------------------------------------------- */

static char g_ip[64], g_titulo[160], g_quem[80], g_fonte[200], g_fundo[200], g_foto[200];
static int g_porta, g_minha;
static uint8_t g_chave[32];

static bool le(const char *arq)
{
	char l[400];
	FILE *f = fopen(arq, "r");
	bool chave = false;

	if (!f) return false;
	while (fgets(l, sizeof l, f)) {
		char *v = strchr(l, '=');

		l[strcspn(l, "\r\n")] = '\0';
		if (!v) continue;
		*v++ = '\0';
		if (!strcmp(l, "ip")) snprintf(g_ip, sizeof g_ip, "%s", v);
		else if (!strcmp(l, "porta")) g_porta = atoi(v);
		else if (!strcmp(l, "minha")) g_minha = atoi(v);
		else if (!strcmp(l, "titulo")) snprintf(g_titulo, sizeof g_titulo, "%s", v);
		else if (!strcmp(l, "quem")) snprintf(g_quem, sizeof g_quem, "%s", v);
		else if (!strcmp(l, "fonte")) snprintf(g_fonte, sizeof g_fonte, "%s", v);
		else if (!strcmp(l, "fundo")) snprintf(g_fundo, sizeof g_fundo, "%s", v);
		else if (!strcmp(l, "chave") && strlen(v) == 64) {
			chave = true;
			for (int i = 0; i < 32; i++) {
				unsigned b;

				if (sscanf(v + 2 * i, "%2x", &b) != 1) chave = false;
				else g_chave[i] = (uint8_t)b;
			}
		}
	}
	fclose(f);
	unlink(arq);                   /* the line's key was in it */
	return chave && *g_ip && g_porta > 0;
}

/* ---- the pictures, from their pieces -------------------------------------- */

typedef struct {
	uint32_t num;                      /* 0 for none */
	uint32_t total;
	int n, tem;
	int w, h;
	uint8_t chegou[CV_PEDACOS];
	struct { uint8_t x[CV_PEDACO]; uint8_t dados, par; } g[(CV_PEDACOS + CV_GRUPO - 1) / CV_GRUPO];
	uint8_t *b;                        /* CV_FOTO */
} montagem;

#define MONTA 4                            /* pictures coming together at once */

static montagem g_m[MONTA];
static uint32_t g_inteira;                 /* the last whole one */
static uint32_t g_maior;                   /* the highest number seen */

/* To the drawing thread */
static struct {
	pthread_mutex_t m;
	uint8_t *b;                        /* CV_FOTO */
	size_t n;
	int w, h;                          /* the other screen's */
	uint32_t num;
	int estado, jogador;
	long ouvi;                         /* the last word that came, 0 none yet */
	bool fim;
} V = { .m = PTHREAD_MUTEX_INITIALIZER, .estado = CV_ESPERA };
static unsigned g_chegou;                  /* since the last report */

static size_t pedaco_n(const montagem *m, int i)
{
	return i + 1 < m->n ? CV_PEDACO : m->total - (size_t)i * CV_PEDACO;
}

static void inteira(montagem *m)
{
	if (m->num > g_inteira) {
		uint8_t *b;

		g_inteira = m->num;
		pthread_mutex_lock(&V.m);
		b = V.b;
		V.b = m->b;
		m->b = b;
		V.n = m->total;
		V.w = m->w;
		V.h = m->h;
		V.num = m->num;
		pthread_mutex_unlock(&V.m);
	}
	g_chegou++;
	m->num = 0;
}

static void pedaco(const uint8_t *p, int n)
{
	uint32_t num = cv_32(p + 4), total = cv_32(p + 8);
	int i = p[1], k = p[2], grupo, no_grupo;
	size_t t = (size_t)n - CV_CABECA;
	montagem *m = NULL, *velha = &g_m[0];

	if (n <= CV_CABECA || k < 1 || k > CV_PEDACOS || total > (uint32_t)k * CV_PEDACO || total <= (uint32_t)(k - 1) * CV_PEDACO || p[3] > 1) return;
	if (num <= g_inteira) return;
	if (num > g_maior) g_maior = num;
	for (int j = 0; j < MONTA; j++) {
		if (g_m[j].num == num) m = &g_m[j];
		if (g_m[j].num < velha->num) velha = &g_m[j];
	}
	if (!m) {
		if (velha->num > num) return;
		m = velha;
		m->num = num;
		m->total = total;
		m->n = k;
		m->tem = 0;
		m->w = (int)cv_16(p + 12);
		m->h = (int)cv_16(p + 14);
		memset(m->chegou, 0, sizeof m->chegou);
		memset(m->g, 0, sizeof m->g[0] * (size_t)((k + CV_GRUPO - 1) / CV_GRUPO));
	}
	if (m->total != total || m->n != k) return;
	grupo = p[3] ? i : i / CV_GRUPO;
	if (grupo * CV_GRUPO >= k) return;
	if (p[3]) {
		if (m->g[grupo].par) return;
		m->g[grupo].par = 1;
	} else {
		if (i >= k || m->chegou[i] || t != pedaco_n(m, i)) return;
		m->chegou[i] = 1;
		m->g[grupo].dados++;
		m->tem++;
		memcpy(m->b + (size_t)i * CV_PEDACO, p + CV_CABECA, t);
	}
	for (size_t b = 0; b < t; b++) m->g[grupo].x[b] ^= p[CV_CABECA + b];
	/* One missing in a group whose parity is here: what is left of the XOR */
	no_grupo = k - grupo * CV_GRUPO < CV_GRUPO ? k - grupo * CV_GRUPO : CV_GRUPO;
	if (m->g[grupo].par && m->g[grupo].dados == no_grupo - 1)
		for (int j = grupo * CV_GRUPO; j < grupo * CV_GRUPO + no_grupo; j++)
			if (!m->chegou[j]) {
				memcpy(m->b + (size_t)j * CV_PEDACO, m->g[grupo].x, pedaco_n(m, j));
				m->chegou[j] = 1;
				m->g[grupo].dados++;
				m->tem++;
			}
	if (m->tem == m->n) inteira(m);
}

/* ---- the sound ------------------------------------------------------------ */

static SDL_AudioDeviceID g_som;
static OpusDecoder *g_op;
static unsigned g_som_perdeu;

static void toca(const uint8_t *p, int n)
{
	int16_t s[CV_SOM_N * 2];

	if (opus_decode(g_op, p, n, s, CV_SOM_N, 0) == CV_SOM_N) SDL_QueueAudio(g_som, s, sizeof s);
}

static void som(const uint8_t *p, int n)
{
	static uint16_t ult;
	static bool ja;
	static const int16_t nada[CV_SOM_N * 2 * 3];
	const Uint32 ms = CV_SOM_HZ * 4 / 1000;
	uint16_t num;
	int t, falta;
	Uint32 fila;

	if (!g_som || !g_op || n < 7) return;
	num = (uint16_t)cv_16(p + 2);
	t = (int)cv_16(p + 4);
	if (t < 1 || 6 + t > n) return;
	falta = ja ? (int16_t)(num - ult) - 1 : 0;
	if (falta < 0) {
		if (falta > -200) return;              /* late, or the same again */
		falta = 0;
	}
	ult = num;
	ja = true;
	fila = SDL_GetQueuedAudioSize(g_som);
	/* Run dry: a little silence first, so the next late one is not another hole */
	if (!fila) SDL_QueueAudio(g_som, nada, sizeof nada);
	/* Too much waits, the lines' clocks or a burst: one less keeps it close to the picture */
	if (fila > 130 * ms) return;
	g_som_perdeu += (unsigned)falta;
	if (falta > 5) falta = 0;
	for (int i = 0; i < falta; i++) toca(i == falta - 1 && n > 6 + t ? p + 6 + t : NULL, i == falta - 1 && n > 6 + t ? n - 6 - t : 0);
	toca(p + 6, t);
}

/* ---- the line ------------------------------------------------------------- */

static cano g_c = { .fd = -1 };
static volatile sig_atomic_t g_sai;

static void botoes(padestado e)
{
	static uint16_t num;
	uint8_t m[11];

	/* The two that close it here do not close it there */
	if ((e.botoes >> BT_SELECT & 1) && (e.botoes >> BT_START & 1)) e.botoes &= ~(1u << BT_SELECT | 1u << BT_START);
	if (!++num) num = 1;
	m[0] = 'B';
	cv_p16(m + 1, num);
	cv_p32(m + 3, e.botoes);
	for (int i = 0; i < 4; i++) m[7 + i] = (uint8_t)(int8_t)(e.eixo[i] * 127 / 32767);
	cano_manda(&g_c, m, sizeof m);
}

static void relato(long agora, long veio)
{
	static uint32_t era;
	unsigned viu = g_maior - era, perdeu = viu > g_chegou ? viu - g_chegou : 0;
	long faz = veio ? agora - veio : 0;
	uint8_t m[11];

	era = g_maior;
	m[0] = 'R';
	cv_p16(m + 1, g_chegou);
	cv_p16(m + 3, perdeu > 65535 ? 65535 : perdeu);
	cv_p32(m + 5, faz < 2000 ? g_inteira : 0);
	cv_p16(m + 9, (unsigned)(faz > 60000 ? 60000 : faz));
	g_chegou = 0;
	cano_manda(&g_c, m, sizeof m);
}

/* The handheld's own pad, or the file a test writes its events to */
static int controle(int min[4], int max[4])
{
	const char *p = getenv("JADEVER_PAD");
	int fd = p ? open(p, O_RDONLY | O_NONBLOCK | O_CLOEXEC) : pad_acha(NULL);

	memset(min, 0, 4 * sizeof *min);
	memset(max, 0, 4 * sizeof *max);
	if (fd >= 0) pad_faixa(fd, min, max);
	return fd;
}

static void *linha(void *x)
{
	padestado e = { 0 };
	int min[4], max[4], pad_fd = controle(min, max), repete = 0;
	long disse = 0, contou = 0, veio = 0, procurou = now_ms();
	uint8_t m[CANO_MSG];

	(void)x;
	while (!g_sai) {
		struct pollfd p[2] = { { .fd = g_c.fd, .events = POLLIN }, { .fd = pad_fd, .events = POLLIN } };
		long agora;
		bool mudou = false;
		int n;

		poll(p, pad_fd >= 0 ? 2 : 1, repete ? 8 : 20);
		agora = now_ms();
		if (pad_fd >= 0 && p[1].revents) {
			mudou = pad_ouve(pad_fd, &e, min, max);
			if (p[1].revents & (POLLERR | POLLHUP)) {
				close(pad_fd);
				pad_fd = -1;
				memset(&e, 0, sizeof e);
				mudou = true;
			}
		} else if (pad_fd < 0 && agora - procurou > 1000) {
			procurou = agora;
			pad_fd = controle(min, max);
		}
		if (mudou) repete = 3;
		if (repete || agora - disse >= 50) {
			botoes(e);
			disse = agora;
			if (repete) repete--;
		}
		while ((n = cano_pega(&g_c, m)) >= 0) {
			if (n < 1) continue;
			pthread_mutex_lock(&V.m);
			V.ouvi = agora;
			if (m[0] == 'E' && n >= 4) {
				V.estado = m[1];
				V.jogador = m[2];
				if (n > 4) snprintf(g_titulo, sizeof g_titulo, "%.*s", n - 4, (const char *)m + 4);
			}
			pthread_mutex_unlock(&V.m);
			if (m[0] == 'V') {
				uint32_t antes = g_inteira;

				pedaco(m, n);
				if (g_inteira != antes) veio = agora;
			} else if (m[0] == 'O') {
				som(m, n);
			}
		}
		if (agora - contou >= 250) {
			contou = agora;
			relato(agora, veio);
		}
	}
	for (int i = 0; i < 3; i++) {
		cano_manda(&g_c, (const uint8_t *)"F", 1);
		usleep(8000);
	}
	return NULL;
}

/* ---- the screen ----------------------------------------------------------- */

static SDL_Renderer *g_r;
static TTF_Font *g_grande, *g_meio, *g_peq;
static int g_w = 640, g_h = 480;

static int texto(TTF_Font *f, const char *s, int x, int y, SDL_Color c, int maxw)
{
	SDL_Surface *u;
	SDL_Texture *t;
	SDL_Rect r;

	if (!f || !*s || !(u = TTF_RenderUTF8_Blended(f, s, c))) return 0;
	t = SDL_CreateTextureFromSurface(g_r, u);
	r = (SDL_Rect){ 0, 0, u->w, u->h };
	if (r.w > maxw) {
		r.h = r.h * maxw / r.w;
		r.w = maxw;
	}
	r.x = x - r.w / 2;
	r.y = y;
	SDL_FreeSurface(u);
	SDL_RenderCopy(g_r, t, NULL, &r);
	SDL_DestroyTexture(t);
	return r.w;
}

static void cor(int r, int g, int b, int a)
{
	SDL_SetRenderDrawColor(g_r, (Uint8)r, (Uint8)g, (Uint8)b, (Uint8)a);
}

/* A box with round corners, a row at a time */
static void caixa(int x, int y, int w, int h, int raio)
{
	for (int i = 0; i < h; i++) {
		int d = i < raio ? raio - i : i >= h - raio ? raio - (h - 1 - i) : 0, r = raio, e = 0;

		if (d > 0) while (e < r && (r - e) * (r - e) + d * d > r * r) e++;
		SDL_RenderDrawLine(g_r, x + e, y + i, x + w - 1 - e, y + i);
	}
}

static void disco(int cx, int cy, int r)
{
	caixa(cx - r, cy - r, 2 * r, 2 * r, r);
}

static SDL_Texture *fundo(void)
{
	tjhandle j = tjInitDecompress();
	SDL_Texture *t = NULL;
	FILE *f = fopen(g_fundo, "rb");
	uint8_t *b = NULL, *px = NULL;
	long n;
	int w, h, sub, esp;

	if (f && j && fseek(f, 0, SEEK_END) == 0 && (n = ftell(f)) > 0 && n < 4 << 20 && (b = malloc((size_t)n))) {
		rewind(f);
		if (fread(b, 1, (size_t)n, f) == (size_t)n && tjDecompressHeader3(j, b, (unsigned long)n, &w, &h, &sub, &esp) == 0 && w <= 1280 && h <= 960 &&
		    (px = malloc((size_t)w * h * 4)) && tjDecompress2(j, b, (unsigned long)n, px, w, w * 4, h, TJPF_BGRX, 0) == 0 &&
		    (t = SDL_CreateTexture(g_r, SDL_PIXELFORMAT_RGB888, SDL_TEXTUREACCESS_STATIC, w, h)))
			SDL_UpdateTexture(t, NULL, px, w * 4);
	}
	if (f) fclose(f);
	if (j) tjDestroy(j);
	free(b);
	free(px);
	return t;
}

/* The page around the game: who, what, and what goes on */
static void pagina(SDL_Texture *f, const char *diz, const char *mais, const char *pe, bool gira)
{
	static const SDL_Color claro = { 255, 255, 255, 255 }, fraco = { 190, 214, 204, 255 }, ouro = { 255, 214, 64, 255 };
	int cx = g_w / 2;

	if (f) SDL_RenderCopy(g_r, f, NULL, NULL);
	else {
		cor(6, 48, 40, 255);
		SDL_RenderClear(g_r);
	}
	SDL_SetRenderDrawBlendMode(g_r, SDL_BLENDMODE_BLEND);
	cor(4, 30, 22, 205);
	caixa(cx - 230, g_h / 2 - 130, 460, 260, 22);
	texto(g_peq, g_quem[0] ? g_quem : "Jogar Junto", cx, g_h / 2 - 108, ouro, 400);
	texto(g_grande, g_titulo[0] ? g_titulo : "Port", cx, g_h / 2 - 84, claro, 420);
	if (gira) {
		double a = SDL_GetTicks() / 1000.0 * 2.2;

		for (int i = 0; i < 8; i++) {
			double b = a + i * 0.785398;
			int r = 3 + i / 2;

			cor(255, 214, 64, 60 + i * 27);
			disco(cx + (int)(26 * SDL_cos(b)), g_h / 2 + 8 + (int)(26 * SDL_sin(b)), r);
		}
	}
	texto(g_meio, diz, cx, g_h / 2 + (gira ? 56 : -8), claro, 420);
	if (mais) texto(g_peq, mais, cx, g_h / 2 + (gira ? 88 : 26), fraco, 420);
	if (pe) texto(g_peq, pe, cx, g_h - 40, claro, 500);
}

static void aviso(const char *s)
{
	static const SDL_Color claro = { 255, 255, 255, 255 };
	int w = 0, h = 0;

	if (!g_peq || TTF_SizeUTF8(g_peq, s, &w, &h) != 0) return;
	SDL_SetRenderDrawBlendMode(g_r, SDL_BLENDMODE_BLEND);
	cor(4, 30, 22, 215);
	caixa(g_w / 2 - w / 2 - 18, 14, w + 36, h + 14, (h + 14) / 2);
	texto(g_peq, s, g_w / 2, 21, claro, g_w - 60);
}

static void sinal(int s)
{
	(void)s;
	g_sai = 1;
}

/* The picture's bytes to the screen's own planes */
static bool desenha(tjhandle j, const uint8_t *b, size_t n, SDL_Texture **t, int *tw, int *th)
{
	static uint8_t *yuv;
	static size_t cabe;
	uint8_t *pl[3];
	int passo[3], w, h, sub, esp;
	size_t ty, tc;

	if (tjDecompressHeader3(j, b, n, &w, &h, &sub, &esp) != 0 || sub != TJSAMP_420 || w < 16 || h < 16 || w > 1920 || h > 1200) return false;
	passo[0] = w;
	passo[1] = passo[2] = (w + 1) / 2;
	ty = (size_t)w * h;
	tc = (size_t)passo[1] * ((h + 1) / 2);
	if (cabe < ty + 2 * tc) {
		uint8_t *m = realloc(yuv, ty + 2 * tc);

		if (!m) return false;
		yuv = m;
		cabe = ty + 2 * tc;
	}
	pl[0] = yuv;
	pl[1] = yuv + ty;
	pl[2] = pl[1] + tc;
	if (tjDecompressToYUVPlanes(j, b, n, pl, w, passo, h, TJFLAG_FASTDCT) != 0 && tjGetErrorCode(j) == TJERR_FATAL) return false;
	if (!*t || *tw != w || *th != h) {
		if (*t) SDL_DestroyTexture(*t);
		*t = SDL_CreateTexture(g_r, SDL_PIXELFORMAT_IYUV, SDL_TEXTUREACCESS_STREAMING, w, h);
		*tw = w;
		*th = h;
	}
	return *t && SDL_UpdateYUVTexture(*t, NULL, pl[0], passo[0], pl[1], passo[1], pl[2], passo[2]) == 0;
}

int main(int argc, char **argv)
{
	SDL_AudioSpec quer = { .freq = CV_SOM_HZ, .format = AUDIO_S16SYS, .channels = 2, .samples = 512 }, deu;
	SDL_Window *w;
	SDL_Texture *f, *t = NULL;
	SDL_GameController *ctl = NULL;
	tjhandle j = tjInitDecompress();
	uint8_t *b = malloc(CV_FOTO);
	pthread_t fio;
	struct sigaction sa;
	int tw = 0, th = 0, ow = 640, oh = 480, erro, fotos = 0;
	uint32_t num = 0;
	long comeco, fim = 0, rel;
	bool caiu = false;
	const char *foto = getenv("JADEVER_FOTO");     /* tests: a picture of the window, now and then */
	double ms_abre = 0;

	if (argc != 2 || !le(argv[1])) {
		fprintf(stderr, "usage: jadever FILE\n");
		return 2;
	}
	memset(&sa, 0, sizeof sa);
	sa.sa_handler = sinal;
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	V.b = malloc(CV_FOTO);
	for (int i = 0; i < MONTA; i++) g_m[i].b = malloc(CV_FOTO);
	if (!cano_abre(&g_c, g_ip, g_porta, g_minha, g_chave, false)) return 1;
	SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
	SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
	if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) {
		fprintf(stderr, "jadever: %s\n", SDL_GetError());
		if (SDL_Init(SDL_INIT_VIDEO) != 0) return 1;
	}
	TTF_Init();
	w = SDL_CreateWindow("Jogar Junto", 0, 0, 640, 480, SDL_WINDOW_SHOWN | (foto ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP));
	g_r = SDL_CreateRenderer(w, -1, SDL_RENDERER_PRESENTVSYNC);
	if (!g_r) g_r = SDL_CreateRenderer(w, -1, 0);
	if (!g_r) {
		fprintf(stderr, "jadever: %s\n", SDL_GetError());
		return 1;
	}
	SDL_ShowCursor(SDL_DISABLE);
	SDL_GetRendererOutputSize(g_r, &g_w, &g_h);
	SDL_SetYUVConversionMode(SDL_YUV_CONVERSION_JPEG);
	if (g_fonte[0]) {
		g_grande = TTF_OpenFont(g_fonte, 26);
		g_meio = TTF_OpenFont(g_fonte, 20);
		g_peq = TTF_OpenFont(g_fonte, 16);
	}
	f = g_fundo[0] ? fundo() : NULL;
	if (SDL_WasInit(SDL_INIT_AUDIO) && (g_som = SDL_OpenAudioDevice(NULL, 0, &quer, &deu, 0))) SDL_PauseAudioDevice(g_som, 0);
	if (g_som) g_op = opus_decoder_create(CV_SOM_HZ, 2, &erro);
	for (int i = 0; i < SDL_NumJoysticks() && !ctl; i++) ctl = SDL_GameControllerOpen(i);
	if (pthread_create(&fio, NULL, linha, NULL) != 0) return 1;
	comeco = rel = now_ms();
	while (!g_sai) {
		SDL_Event ev;
		bool a = false, sai = false, nova = false;
		int estado, jogador;
		long agora = now_ms(), ouvi;
		size_t n = 0;
		char s[120], pq[60];

		while (SDL_PollEvent(&ev)) {
			if (ev.type == SDL_QUIT) g_sai = 1;
			if (ev.type == SDL_CONTROLLERBUTTONDOWN || (ev.type == SDL_KEYDOWN && !ev.key.repeat)) {
				a = true;
				sai |= ev.type == SDL_CONTROLLERBUTTONDOWN ? ev.cbutton.button == SDL_CONTROLLER_BUTTON_A || ev.cbutton.button == SDL_CONTROLLER_BUTTON_B
				                                           : ev.key.keysym.sym == SDLK_ESCAPE;
			}
		}
		pthread_mutex_lock(&V.m);
		if (V.num != num && V.n) {
			n = V.n;
			memcpy(b, V.b, n);
			num = V.num;
			ow = V.w ? V.w : 640;
			oh = V.h ? V.h : 480;
			nova = true;
		}
		estado = V.estado;
		jogador = V.jogador;
		ouvi = V.ouvi;
		pthread_mutex_unlock(&V.m);
		if (nova) {
			Uint64 a0 = SDL_GetPerformanceCounter();

			if (desenha(j, b, n, &t, &tw, &th)) fotos++;
			ms_abre += ((double)(SDL_GetPerformanceCounter() - a0) * 1e3 / (double)SDL_GetPerformanceFrequency() - ms_abre) * 0.1;
		}
		if (estado == CV_FIM && !fim) fim = agora;
		if (!caiu && !fim && ((ouvi && agora - ouvi > CAIU_MS) || (!ouvi && agora - comeco > PRIMEIRA_MS))) {
			caiu = true;
			fim = agora;
		}
		if (fim && ((a && agora - fim > 400) || agora - fim > (caiu ? 10000 : 4000))) break;
		if (estado == CV_ESPERA && sai && !caiu) break;
		cor(0, 0, 0, 255);
		SDL_RenderClear(g_r);
		if (fim) {
			pagina(f, caiu ? (ouvi ? "A conexão caiu" : "Não deu para ligar os dois consoles") : "A sala fechou",
			       caiu ? "Confira o Wi-Fi dos dois e tente de novo" : "Até a próxima!", "Aperte um botão para sair", false);
		} else if (estado == CV_ESPERA || !t) {
			snprintf(s, sizeof s, "Você é o jogador %d", jogador ? jogador : 2);
			pagina(f, estado == CV_ESPERA ? "Esperando o jogo começar" : "Começando…", ouvi ? s : "Ligando os dois consoles", "B  Sair", true);
		} else {
			/* Whole, as wide or as tall as this screen */
			SDL_Rect r = { 0, 0, g_w, g_h };

			if (ow * g_h > oh * g_w) r.h = g_w * oh / ow;
			else r.w = g_h * ow / oh;
			r.x = (g_w - r.w) / 2;
			r.y = (g_h - r.h) / 2;
			SDL_RenderCopy(g_r, t, NULL, &r);
			if (agora - ouvi > FRACA_MS) aviso("Conexão fraca…");
		}
		if (foto && agora - comeco > 0) {
			static long era;
			static int k;

			if (agora - era > 500) {
				SDL_Surface *u = SDL_CreateRGBSurfaceWithFormat(0, g_w, g_h, 32, SDL_PIXELFORMAT_ARGB8888);

				era = agora;
				snprintf(g_foto, sizeof g_foto, "%s/ver%02d.bmp", foto, k++);
				if (u && SDL_RenderReadPixels(g_r, NULL, SDL_PIXELFORMAT_ARGB8888, u->pixels, u->pitch) == 0) SDL_SaveBMP(u, g_foto);
				SDL_FreeSurface(u);
			}
		}
		SDL_RenderPresent(g_r);
		if (agora - rel >= 5000) {
			snprintf(pq, sizeof pq, "%.1f", fotos * 1000.0 / (agora - rel));
			fprintf(stderr, "jadever: %s pictures/s %dx%d, %.1f ms to open one, %u ms of sound waiting, %u of it lost\n", pq, tw, th, ms_abre,
			        g_som ? SDL_GetQueuedAudioSize(g_som) / (CV_SOM_HZ * 4 / 1000) : 0, g_som_perdeu);
			rel = agora;
			fotos = 0;
			g_som_perdeu = 0;
		}
		/* Nothing moves on the game's own page of 30 pictures: half the panel's */
		if (!nova && t && estado == CV_JOGA && !fim) SDL_Delay(2);
	}
	g_sai = 1;
	pthread_join(fio, NULL);
	cano_fecha(&g_c);
	if (g_som) SDL_CloseAudioDevice(g_som);
	SDL_Quit();
	return 0;
}
