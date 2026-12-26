/* SPDX-License-Identifier: GPL-3.0-only */
/* Jade BR: the line between two handhelds that play a Port together: UDP,
 * each packet sealed (ChaCha20-Poly1305) with the key the two made as they met
 * (usr/share/jade/junto/tela.py: an X25519 exchange signed with the code one
 * gave the other), so nobody else can look, or press a button.
 *
 *   'T', the packet's number (8 bytes, little-endian), the sealed message, 16
 *   bytes of seal
 *
 * A number comes once: a packet kept and sent again by somebody is dropped. */
#ifndef JADETELA_CANO_H
#define JADETELA_CANO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <openssl/evp.h>

#define CANO_MSG   1210                 /* a message's most bytes: under every road's packet */
#define CANO_SOBRA 25                   /* what the line adds to it */

typedef struct {
	int             fd;                 /* -1 for none */
	EVP_CIPHER_CTX *fecha, *abre;
	uint8_t         meu;                /* which end this is, in the packet's nonce */
	uint64_t        conta;              /* sent */
	uint64_t        visto, janela;      /* the highest number that came, and the 64 before it */
	uint8_t         resposta[128];      /* the answer to the guest's hello, sent again if it asks again */
	size_t          resposta_n;
} cano;

/* The line to `ip`:`porta` from this handheld's `minha` port, which the hello
 * came to: the road is open there already, a router's too. `convida` on the
 * handheld that has the game. */
bool cano_abre(cano *c, const char *ip, int porta, int minha, const uint8_t chave[32], bool convida);
void cano_fecha(cano *c);
/* False when it could not go now (the socket is full): dropped, never waited for */
bool cano_manda(cano *c, const uint8_t *m, size_t n);
/* The next message, its length, 0 for a packet that says nothing here, -1 for none */
int  cano_pega(cano *c, uint8_t m[CANO_MSG]);

#endif
