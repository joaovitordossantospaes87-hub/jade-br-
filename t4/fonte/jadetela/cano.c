/* SPDX-License-Identifier: GPL-3.0-only */
#include "cano.h"

#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>

static void nonce(uint8_t n[12], uint8_t ponta, uint64_t k)
{
	memset(n, 0, 12);
	n[0] = ponta;
	for (int i = 0; i < 8; i++) n[4 + i] = (uint8_t)(k >> (8 * i));
}

bool cano_abre(cano *c, const char *ip, int porta, int minha, const uint8_t chave[32], bool convida)
{
	struct addrinfo pede = { .ai_socktype = SOCK_DGRAM, .ai_flags = AI_NUMERICHOST | AI_NUMERICSERV }, *a = NULL;
	struct sockaddr_storage eu;
	int um = 1, cabe = 1 << 19;
	char p[8];

	memset(c, 0, sizeof *c);
	c->fd = -1;
	c->meu = convida ? 1 : 2;
	snprintf(p, sizeof p, "%d", porta);
	if (getaddrinfo(ip, p, &pede, &a) != 0 || !a) return false;
	c->fd = socket(a->ai_family, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	memset(&eu, 0, sizeof eu);
	eu.ss_family = (sa_family_t)a->ai_family;
	if (a->ai_family == AF_INET6) ((struct sockaddr_in6 *)(void *)&eu)->sin6_port = htons((uint16_t)minha);
	else ((struct sockaddr_in *)(void *)&eu)->sin_port = htons((uint16_t)minha);
	if (c->fd >= 0) {
		setsockopt(c->fd, SOL_SOCKET, SO_REUSEADDR, &um, sizeof um);
		setsockopt(c->fd, SOL_SOCKET, SO_REUSEPORT, &um, sizeof um);
		setsockopt(c->fd, SOL_SOCKET, SO_SNDBUF, &cabe, sizeof cabe);
		setsockopt(c->fd, SOL_SOCKET, SO_RCVBUF, &cabe, sizeof cabe);
	}
	if (c->fd < 0 || bind(c->fd, (struct sockaddr *)&eu, a->ai_family == AF_INET6 ? sizeof(struct sockaddr_in6) : sizeof(struct sockaddr_in)) != 0 ||
	    connect(c->fd, a->ai_addr, a->ai_addrlen) != 0) {
		fprintf(stderr, "jadetela: sem o caminho: %s\n", strerror(errno));
		freeaddrinfo(a);
		cano_fecha(c);
		return false;
	}
	freeaddrinfo(a);
	c->fecha = EVP_CIPHER_CTX_new();
	c->abre = EVP_CIPHER_CTX_new();
	if (!c->fecha || !c->abre || EVP_EncryptInit_ex(c->fecha, EVP_chacha20_poly1305(), NULL, chave, NULL) != 1 ||
	    EVP_DecryptInit_ex(c->abre, EVP_chacha20_poly1305(), NULL, chave, NULL) != 1) {
		cano_fecha(c);
		return false;
	}
	return true;
}

void cano_fecha(cano *c)
{
	if (c->fd >= 0) close(c->fd);
	EVP_CIPHER_CTX_free(c->fecha);
	EVP_CIPHER_CTX_free(c->abre);
	c->fecha = c->abre = NULL;
	memset(c->resposta, 0, sizeof c->resposta);
	c->resposta_n = 0;
	c->fd = -1;
}

bool cano_manda(cano *c, const uint8_t *m, size_t n)
{
	uint8_t p[CANO_MSG + CANO_SOBRA], v[12];
	int k = 0, r = 0;

	if (c->fd < 0 || n > CANO_MSG) return false;
	c->conta++;
	p[0] = 'T';
	for (int i = 0; i < 8; i++) p[1 + i] = (uint8_t)(c->conta >> (8 * i));
	nonce(v, c->meu, c->conta);
	if (EVP_EncryptInit_ex(c->fecha, NULL, NULL, NULL, v) != 1 || EVP_EncryptUpdate(c->fecha, NULL, &k, p, 9) != 1 ||
	    EVP_EncryptUpdate(c->fecha, p + 9, &k, m, (int)n) != 1 || EVP_EncryptFinal_ex(c->fecha, p + 9 + k, &r) != 1 ||
	    EVP_CIPHER_CTX_ctrl(c->fecha, EVP_CTRL_AEAD_GET_TAG, 16, p + 9 + n) != 1)
		return false;
	return send(c->fd, p, n + CANO_SOBRA, 0) == (ssize_t)(n + CANO_SOBRA);
}

int cano_pega(cano *c, uint8_t m[CANO_MSG])
{
	uint8_t p[2048], v[12];
	uint64_t k = 0;
	int n = 0, r = 0;
	ssize_t t;

	if (c->fd < 0) return -1;
	do t = recv(c->fd, p, sizeof p, 0);
	while (t < 0 && errno == EINTR);
	if (t < 0) return errno == ECONNREFUSED ? 0 : -1;      /* its port closed: silence tells the rest */
	/* The hello again: the answer to it was lost */
	if (t > 5 && !memcmp(p, "JDT1H", 5)) {
		if (c->resposta_n) (void)!send(c->fd, c->resposta, c->resposta_n, 0);
		return 0;
	}
	if (t < CANO_SOBRA || t > CANO_MSG + CANO_SOBRA || p[0] != 'T') return 0;
	for (int i = 0; i < 8; i++) k |= (uint64_t)p[1 + i] << (8 * i);
	if (!k || (k <= c->visto && (c->visto - k >= 64 || c->janela >> (c->visto - k) & 1))) return 0;
	nonce(v, c->meu ^ 3, k);
	t -= CANO_SOBRA;
	if (EVP_DecryptInit_ex(c->abre, NULL, NULL, NULL, v) != 1 || EVP_DecryptUpdate(c->abre, NULL, &n, p, 9) != 1 ||
	    EVP_DecryptUpdate(c->abre, m, &n, p + 9, (int)t) != 1 || EVP_CIPHER_CTX_ctrl(c->abre, EVP_CTRL_AEAD_SET_TAG, 16, p + 9 + t) != 1 ||
	    EVP_DecryptFinal_ex(c->abre, m + n, &r) != 1)
		return 0;
	if (k > c->visto) {
		c->janela = k - c->visto >= 64 ? 1 : c->janela << (k - c->visto) | 1;
		c->visto = k;
	} else {
		c->janela |= 1ull << (c->visto - k);
	}
	return n;
}
