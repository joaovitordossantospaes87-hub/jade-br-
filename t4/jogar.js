/* SPDX-License-Identifier: GPL-3.0-only */
/* Jade BR: quem joga junto um Port do console: a tela dele aqui, e daqui os
 * botoes do controle 2 (ou 3, ou 4) para ele. O outro lado e src/jadetela.
 *
 * Um WebSocket, /ws. Do console, o estado em texto ("S" e uma linha de JSON:
 * pin, wrong, locked, closed, taken, waiting, playing, ended) e a tela em
 * binario: 'J', 0, o numero (4), o tamanho da tela (2, 2), a taxa do som (2),
 * quantas amostras (2), as amostras (16 bits, um canal) e o JPEG. Daqui: 'A' e
 * o numero do que foi mostrado, 'Q' com os botoes e as duas alavancas, 'S' 1
 * ou 0 para o som, 'N' e o PIN. */
'use strict';
const $ = (id) => document.getElementById(id);
const corpo = document.body, tela = $('tela'), pincel = tela.getContext('2d', { alpha: false });
const jt = window.jt = { fotos: 0, foto: 0, botoes: 0, eixos: [0, 0, 0, 0], som: 0 };       /* o que o teste le */

/* ---- o recado do meio ---------------------------------------------------- */
let estado = '', jogador = 2, jogo = '';
const FALAS = {
	ligando: ['Conectando ao console', 'O celular e o console precisam estar no mesmo Wi-Fi.'],
	espera: ['', 'Esperando o jogo começar no console…'],
	cheia: ['A sala está cheia', 'Assim que alguém sair, você entra.'],
	acabou: ['O jogo acabou', 'Se abrirem outro, você entra sozinho.'],
	pin: ['Digite o PIN', 'São os 4 números que aparecem no console.'],
	tranca: ['Espere um pouco', 'Muitos PINs errados. Tente de novo em 30 segundos.'],
	fechada: ['Sala fechada', 'Foram muitos PINs errados. Peça para abrir a sala de novo.'],
};
function mostra(e, texto) {
	estado = e;
	corpo.dataset.estado = e;
	const [t, p] = FALAS[e] || ['', ''];
	$('titulo').textContent = e === 'espera' ? 'Você é o jogador ' + jogador : t;
	$('texto').textContent = texto || (e === 'espera' && jogo ? p.replace('o jogo', jogo) : p);
	$('porta').hidden = e !== 'pin';
	$('nome').textContent = e === 'joga' || e === 'espera' ? 'Jogador ' + jogador + (jogo ? ' · ' + jogo : '') : 'Jogar Junto';
	document.title = e === 'joga' ? 'Jogador ' + jogador : 'Jogar Junto';
	aparece();
}

/* A barra some sozinha enquanto se joga deitado; um toque no jogo a traz */
let some = 0;
function aparece() {
	corpo.classList.remove('quieto');
	clearTimeout(some);
	if (estado === 'joga') some = setTimeout(() => corpo.classList.add('quieto'), 4000);
}

/* ---- a tela do console --------------------------------------------------- */
let tw = 640, th = 480;
function cabe() {
	const r = $('palco').getBoundingClientRect(), pe = innerHeight > innerWidth;
	const w = r.width, h = pe ? innerHeight * 0.55 : innerHeight, k = Math.min(w / tw, h / th);
	tela.style.width = Math.floor(tw * k) + 'px';
	tela.style.height = Math.floor(th * k) + 'px';
}
addEventListener('resize', cabe);
async function abre(bytes) {
	const b = new Blob([bytes], { type: 'image/jpeg' });
	if (window.createImageBitmap) return createImageBitmap(b);
	const i = new Image(), u = URL.createObjectURL(b);
	try { i.src = u; await i.decode(); return i; } finally { URL.revokeObjectURL(u); }
}
async function foto(s, buf, num, em) {
	if (!document.hidden && buf.byteLength > em) {
		try {
			const i = await abre(new Uint8Array(buf, em));
			if (tela.width !== i.width || tela.height !== i.height) { tela.width = i.width; tela.height = i.height; }
			pincel.drawImage(i, 0, 0);
			if (i.close) i.close();
			jt.fotos++;
			jt.foto = num;
		} catch (e) { /* uma que nao abriu: a proxima vem inteira */ }
	}
	if (s.readyState === 1) s.send(Uint8Array.of(0x41, num & 255, num >>> 8 & 255, num >>> 16 & 255, num >>> 24));
}

/* ---- o som --------------------------------------------------------------- */
let ac = null, toca = 0, somLigado = false;
function som(buf, em, n, taxa) {
	jt.som += n;
	if (!ac || ac.state !== 'running' || !taxa) return;
	const a = new Int16Array(buf.slice(em, em + n * 2)), b = ac.createBuffer(1, n, taxa), f = b.getChannelData(0), t = ac.currentTime;
	for (let i = 0; i < n; i++) f[i] = a[i] / 32768;
	if (toca < t + 0.01) toca = t + 0.08;           /* o comeco, ou faltou: um pouco de folga */
	if (toca > t + 0.4) return;                     /* sobrou demais: fica o que e de agora */
	const q = ac.createBufferSource();
	q.buffer = b;
	q.connect(ac.destination);
	q.start(toca);
	toca += b.duration;
}
$('bsom').onclick = () => {
	somLigado = !somLigado;
	$('bsom').setAttribute('aria-pressed', somLigado);
	if (somLigado && !ac) {
		const A = window.AudioContext || window.webkitAudioContext;
		try { ac = new A({ sampleRate: 24000, latencyHint: 'interactive' }); } catch (e) { ac = A ? new A() : null; }
	}
	if (ac) somLigado ? ac.resume() : ac.suspend();
	manda(Uint8Array.of(0x53, somLigado ? 1 : 0));
	aparece();
};

/* ---- a ligacao ----------------------------------------------------------- */
let ws = null, volta = 0, fila = Promise.resolve();
let pin = /^#(\d{4,8})$/.test(location.hash) ? location.hash.slice(1) : '';
const manda = (b) => { if (ws && ws.readyState === 1) ws.send(b); };
const diz = (p) => manda(Uint8Array.of(0x4e, ...[...p].map((c) => c.charCodeAt(0))));
function liga() {
	clearTimeout(volta);
	if (!estado) mostra('ligando');
	const s = ws = new WebSocket('ws://' + location.host + '/ws');
	s.binaryType = 'arraybuffer';
	s.onmessage = (e) => {
		if (s !== ws) return;
		if (typeof e.data === 'string') { if (e.data[0] === 'S') recebe(JSON.parse(e.data.slice(1))); return; }
		const v = new DataView(e.data);
		if (v.byteLength < 14 || v.getUint8(0) !== 0x4a) return;
		const num = v.getUint32(2, true), w = v.getUint16(6, true), h = v.getUint16(8, true), n = v.getUint16(12, true);
		if (w && h && (w !== tw || h !== th)) { tw = w; th = h; cabe(); }
		if (n) som(e.data, 14, n, v.getUint16(10, true));
		fila = fila.then(() => foto(s, e.data, num, 14 + n * 2));
	};
	s.onclose = () => {
		if (s !== ws) return;
		ws = null;
		if (estado === 'joga' || estado === 'espera') mostra('ligando', 'A conexão caiu. Tentando de novo…');
		if (estado !== 'pin' && estado !== 'fechada') volta = setTimeout(liga, estado === 'tranca' ? 30000 : estado === 'ligando' ? 1000 : 2500);
	};
}
function recebe(m) {
	if (m.player) jogador = m.player;
	if (m.title !== undefined) jogo = m.title;
	if (m.state === 'pin') { if (pin) diz(pin); else { mostra('pin'); const s = ws; ws = null; s.close(); $('porta').elements[0].focus(); } }
	else if (m.state === 'wrong') { pin = ''; mostra('pin', 'PIN errado. ' + (m.left === 1 ? 'Falta 1 tentativa.' : 'Faltam ' + m.left + ' tentativas.')); for (const i of $('porta').elements) i.value = ''; $('porta').elements[0].focus(); }
	else if (m.state === 'locked') mostra('tranca');
	else if (m.state === 'closed') mostra('fechada');
	else if (m.state === 'taken') mostra('cheia');
	else if (m.state === 'waiting') mostra('espera');
	else if (m.state === 'playing') { mostra('joga'); if (somLigado) manda(Uint8Array.of(0x53, 1)); envia(); }
	else if (m.state === 'ended') { mostra('acabou'); fila = fila.then(() => pincel.fillRect(0, 0, tela.width, tela.height)); }
}
for (const i of $('porta').elements) i.oninput = () => {
	i.value = i.value.replace(/\D/g, '').slice(-1);
	const todos = [...$('porta').elements], p = todos.map((x) => x.value).join('');
	if (p.length === 4) { pin = p; i.blur(); mostra('ligando'); liga(); }
	else if (i.value && i.nextElementSibling) i.nextElementSibling.focus();
};
$('porta').onsubmit = (e) => e.preventDefault();

/* ---- o controle ---------------------------------------------------------- */
const CIMA = 16, BAIXO = 32, ESQ = 64, DIR = 128;
const OITO = [DIR, DIR | BAIXO, BAIXO, BAIXO | ESQ, ESQ, ESQ | CIMA, CIMA, CIMA | DIR];
const dedos = new Map(), teclas = new Map(), botoes = [...document.querySelectorAll('[data-b]')], setas = [...document.querySelectorAll('[data-d]')];
let ultimo = 0, extra = 0, eixosExtra = null;
const TECLA = { ArrowUp: 4, ArrowDown: 5, ArrowLeft: 6, ArrowRight: 7, KeyX: 8, KeyZ: 0, KeyS: 9, KeyA: 1, KeyQ: 10, KeyW: 11, Digit1: 12, Digit2: 13, Enter: 3, ShiftLeft: 2, ShiftRight: 2, Backspace: 2 };

function envia() {
	const b = jt.botoes, e = jt.eixos;
	ultimo = performance.now();
	manda(Uint8Array.of(0x51, b & 255, b >>> 8 & 255, 0, 0, ...e.map((v) => Math.round(v * 127) & 255)));
}
function junta() {
	let b = extra;
	const e = eixosExtra ? [...eixosExtra] : [0, 0, 0, 0];
	for (const d of dedos.values()) { b |= d.b; if (d.eixo !== undefined) { e[d.eixo] = d.x; e[d.eixo + 1] = d.y; } }
	for (const t of teclas.values()) b |= 1 << t;
	/* os dois lados do direcional ao mesmo tempo: nenhum */
	if ((b & (CIMA | BAIXO)) === (CIMA | BAIXO)) b &= ~(CIMA | BAIXO);
	if ((b & (ESQ | DIR)) === (ESQ | DIR)) b &= ~(ESQ | DIR);
	if (b === jt.botoes && e.every((v, i) => v === jt.eixos[i])) return;
	const novo = b & ~jt.botoes;
	jt.botoes = b;
	jt.eixos = e;
	for (const k of botoes) k.classList.toggle('on', (b >> k.dataset.b & 1) !== 0);
	for (const k of setas) k.classList.toggle('on', (b >> k.dataset.d & 1) !== 0);
	envia();
	return novo;
}
function treme() { if (navigator.vibrate) navigator.vibrate(12); }

/* O botao mais perto do dedo, no grupo dele: um polegar rola do B para o A */
function perto(x, y, grupo) {
	let melhor = null, d0 = 1e9;
	for (const k of grupo) {
		if (k.hidden) continue;
		const r = k.getBoundingClientRect(), d = Math.hypot(x - (r.left + r.width / 2), y - (r.top + r.height / 2)) - Math.max(r.width, r.height) / 2;
		if (d < d0) { d0 = d; melhor = k; }
	}
	return d0 < 16 ? 1 << melhor.dataset.b : 0;
}
function segue(e) {
	const d = dedos.get(e.pointerId);
	if (!d) return;
	if (d.alvo === 'cruz') {
		const r = $('cruz').getBoundingClientRect(), x = e.clientX - (r.left + r.width / 2), y = e.clientY - (r.top + r.height / 2);
		d.b = Math.hypot(x, y) < r.width * 0.11 ? 0 : OITO[Math.round(Math.atan2(y, x) / (Math.PI / 4)) & 7];
	} else if (d.alvo === 'alav') {
		let x = (e.clientX - d.cx) / d.raio, y = (e.clientY - d.cy) / d.raio;
		const m = Math.hypot(x, y);
		if (m > 1) { x /= m; y /= m; }
		d.no.firstElementChild.style.transform = 'translate(' + x * d.raio * 0.62 + 'px,' + y * d.raio * 0.62 + 'px)';
		d.x = m < 0.14 ? 0 : x;
		d.y = m < 0.14 ? 0 : y;
	} else {
		d.b = perto(e.clientX, e.clientY, d.grupo);
	}
	if (junta() && e.pointerType !== 'mouse') treme();
}
function desce(e) {
	const a = e.target.closest('#cruz, .alav, .ombros, .meio, #face');
	if (!a) return;
	e.preventDefault();
	const d = { b: 0 };
	if (a.id === 'cruz') d.alvo = 'cruz';
	else if (a.classList.contains('alav')) {
		const r = a.getBoundingClientRect();
		Object.assign(d, { alvo: 'alav', no: a, eixo: +a.dataset.eixo, cx: r.left + r.width / 2, cy: r.top + r.height / 2, raio: r.width / 2, x: 0, y: 0 });
		a.classList.add('on');
	} else d.grupo = [...a.querySelectorAll('[data-b]')];
	try { a.setPointerCapture(e.pointerId); } catch (x) { /* um dedo que ja saiu */ }
	dedos.set(e.pointerId, d);
	segue(e);
}
function sobe(e) {
	const d = dedos.get(e.pointerId);
	if (!d) return;
	if (d.no) { d.no.classList.remove('on'); d.no.firstElementChild.style.transform = ''; }
	dedos.delete(e.pointerId);
	junta();
}
addEventListener('pointerdown', desce, { passive: false });
addEventListener('pointermove', segue);
addEventListener('pointerup', sobe);
addEventListener('pointercancel', sobe);
for (const n of ['contextmenu', 'gesturestart', 'dblclick', 'selectstart']) addEventListener(n, (e) => { if (e.target.tagName !== 'INPUT') e.preventDefault(); });
addEventListener('touchmove', (e) => e.preventDefault(), { passive: false });
$('palco').addEventListener('pointerdown', aparece);
addEventListener('keydown', (e) => {
	if (e.target.tagName === 'INPUT' || e.ctrlKey || e.metaKey || !(e.code in TECLA)) return;
	e.preventDefault();
	if (!e.repeat) { teclas.set(e.code, TECLA[e.code]); junta(); }
});
addEventListener('keyup', (e) => { if (teclas.delete(e.code)) junta(); });
/* Fora da pagina, nada fica apertado */
function solta() { dedos.clear(); teclas.clear(); for (const a of document.querySelectorAll('.alav')) { a.classList.remove('on'); a.firstElementChild.style.transform = ''; } junta(); }
addEventListener('blur', solta);
document.addEventListener('visibilitychange', () => { if (document.hidden) solta(); });

/* Um controle de verdade ligado no celular ou no computador, onde o
 * navegador deixa: A e B pela posicao, como no console */
const PADRAO = [0, 8, 1, 9, 10, 11, 12, 13, 2, 3, 14, 15, 4, 5, 6, 7];
function controle() {
	const g = navigator.getGamepads && [...navigator.getGamepads()].find((x) => x && x.connected);
	let b = 0;
	if (g) {
		g.buttons.forEach((x, i) => { if (x.pressed && i < 16) b |= 1 << PADRAO[i]; });
		eixosExtra = [0, 1, 2, 3].map((i) => Math.abs(g.axes[i] || 0) < 0.14 ? 0 : Math.max(-1, Math.min(1, g.axes[i])));
	} else eixosExtra = null;
	extra = b;
	if (g || jt.botoes) junta();
}
/* O console solta tudo de quem fica 1 s calado: enquanto algo esta apertado,
 * repetido a cada 100 ms */
setInterval(() => {
	controle();
	if ((jt.botoes || jt.eixos.some((v) => v)) && performance.now() - ultimo >= 95) envia();
}, 16);

$('bana').onclick = () => {
	const liga2 = $('alav').hidden;
	$('alav').hidden = !liga2;
	$('cruz').hidden = liga2;
	for (const k of document.querySelectorAll('.l3')) k.hidden = !liga2;
	$('bana').setAttribute('aria-pressed', liga2);
	aparece();
};
$('bcheia').onclick = () => {
	const d = document, r = d.documentElement;
	if (d.fullscreenElement || d.webkitFullscreenElement) (d.exitFullscreen || d.webkitExitFullscreen).call(d);
	else {
		const f = r.requestFullscreen || r.webkitRequestFullscreen;
		if (f) Promise.resolve(f.call(r, { navigationUI: 'hide' })).then(() => screen.orientation && screen.orientation.lock && screen.orientation.lock('landscape')).catch(() => {});
	}
	aparece();
};
if (!(document.documentElement.requestFullscreen || document.documentElement.webkitRequestFullscreen)) $('bcheia').hidden = true;

cabe();
liga();
