'use strict';
/* The sky behind the Polaris theme: the real stars, turned to where they are now, and the Milky Way
 * as a cloud of dust that makes way for the pointer.
 *
 * It is built to cost nothing at rest. There is no running animation: a frame is drawn only while
 * something still moves, at most 30 a second, and only the patch around the pointer is redrawn.
 * When the pointer stops the dust closes again, and then the loop ends. Once a minute the sky is drawn again, a quarter of a
 * degree further on. No WebGL, no blur, nothing on the router except serving this file once. */
(function() {
	const canvas = document.createElement('canvas'), ctx = canvas.getContext('2d');
	if (!ctx || !window.SKY_STARS) return;

	const signin = document.querySelector('.signin'), mark = document.querySelector('.mark'), root = document.documentElement;
	const calm = matchMedia('(prefers-reduced-motion: reduce)');
	const A = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_', RAD = Math.PI / 180;
	const ALWAYS = ['Great Bear', 'Little Bear', 'Orion'];	/* these show their lines without being asked */
	const REACH = 130, PAUSE = 18, HOLD = 500;	/* px around the pointer; ms of rest between two frames; ms the dust stays apart after the last move */

	/* ---------- the catalogue: angle around the pole, distance from it in degrees */
	const S = window.SKY_STARS, val = i => A.indexOf(S[i]), stars = [];
	for (let i = 0; i < S.length; i += 6)
		stars.push({ a: (val(i) * 64 + val(i + 1)) / 4095 * 360 * RAD, d: (val(i + 2) * 64 + val(i + 3)) / 4095 * 180,
			size: .55 + Math.pow(Math.max(0, 5.2 - (val(i + 4) / 10 - 1.5)), 1.35) * .21, bv: val(i + 5) / 25 - .4, x: 0, y: 0 });
	const figures = window.SKY_LINES.map(t => {
		const [ name, runs ] = t.split(':');
		return { name, always: ALWAYS.includes(name), glow: 0, box: null,
			runs: runs.split('|').map(r => r.split(';').map(p => { const [ a, d ] = p.split(','); return { a: a / 10 * RAD, d: d / 10, x: 0, y: 0 }; })) };
	});

	/* ---------- the Milky Way: dust along the galaxy's plane, thicker towards its centre, with the
	   dark rift from Cygnus on. The same dust every time: the dice are fixed. */
	let seed = 20261222;
	const dice = () => { seed = (seed + 0x6D2B79F5) | 0; let t = Math.imul(seed ^ (seed >>> 15), 1 | seed); t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t; return ((t ^ (t >>> 14)) >>> 0) / 4294967296; };
	const bell = () => Math.sqrt(-2 * Math.log(1 - dice())) * Math.cos(2 * Math.PI * dice());
	const clouds = Array.from({ length: 26 }, () => [ dice() * 360, bell() * 3, 3 + dice() * 9 ]);
	const small = Math.min(innerWidth, innerHeight) < 600, MOST = signin ? (small ? 1500 : 5000) : (small ? 700 : 3200);
	const da = new Float32Array(MOST), dd = new Float32Array(MOST), shade = new Uint8Array(MOST);	/* fixed */
	const hx = new Float32Array(MOST), hy = new Float32Array(MOST), ox = new Float32Array(MOST), oy = new Float32Array(MOST), vx = new Float32Array(MOST), vy = new Float32Array(MOST);
	for (let i = 0; i < MOST;) {
		let l = dice() * 360, b = bell() * 7;
		if (dice() < .45) { const c = clouds[Math.floor(dice() * clouds.length)]; l = c[0] + bell() * c[2]; b = c[1] + bell() * c[2] * .4; }
		if (dice() > .45 + .55 * (.5 + .5 * Math.cos(l * RAD))) continue;
		const lon = ((l % 360) + 360) % 360;
		if (lon < 85 && Math.abs(b - 1 + lon * .02) < 2 && dice() < .8) continue;
		const p = (122.932 - l) * RAD, sb = Math.sin(b * RAD), cb = Math.cos(b * RAD), sg = Math.sin(27.1284 * RAD), cg = Math.cos(27.1284 * RAD);
		dd[i] = 90 - Math.asin(sg * sb + cg * cb * Math.cos(p)) / RAD;
		da[i] = 192.8595 * RAD + Math.atan2(cb * Math.sin(p), cg * sb - sg * cb * Math.cos(p));
		shade[i++] = Math.floor(Math.pow(dice(), 2) * 4);
	}
	let count = MOST;
	const glow = document.createElement('canvas'), gtx = glow.getContext('2d'), CELL = 16;

	/* ---------- where things are on the screen */
	let W = 0, H = 0, px = 0, py = 0, scale = 1, turned = 0, ink = {};
	/* how far the sky has turned, seen from this time zone's middle (no location is asked for) */
	const turn = () => (280.46062 + 360.98564737 * (Date.now() / 864e5 - 10957.5) - new Date().getTimezoneOffset() / 4) * RAD + turned;
	const place = (p, now) => { const h = now - p.a, r = p.d * scale; p.x = px - r * Math.sin(h); p.y = py - r * Math.cos(h); };

	function layout() {
		W = innerWidth; H = innerHeight;
		const k = Math.min(devicePixelRatio || 1, 1.5), w = Math.round(W * k), h = Math.round(H * k);
		if (canvas.width != w || canvas.height != h) { canvas.width = w; canvas.height = h; }
		ctx.setTransform(k, 0, 0, k, 0, 0);
		if (signin && W > 860) { px = W * .65; py = H * .5; scale = Math.min(H, W * .7) * .47 / 95; }
		else if (signin) { px = W / 2; scale = Math.min(W, H * .6) * .47 / 95; py = H - 100 * scale; }
		else { const m = mark.getBoundingClientRect(); px = m.left + m.width / 2; py = m.top + scrollY * (W <= 860) + m.height / 2; scale = Math.max(6.5, Math.min(14, Math.hypot(W, H) / 230)); }
		sky();
	}
	function sky() {
		const now = turn();
		stars.forEach(s => place(s, now));
		for (const f of figures) {
			let x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
			for (const r of f.runs) for (const p of r) { place(p, now); x0 = Math.min(x0, p.x); y0 = Math.min(y0, p.y); x1 = Math.max(x1, p.x); y1 = Math.max(y1, p.y); }
			f.box = [ x0 - 60, y0 - 8, x1 + 60, y1 + 30 ];
		}
		for (let i = 0; i < count; i++) { const h = now - da[i], r = dd[i] * scale; hx[i] = px - r * Math.sin(h); hy[i] = py - r * Math.cos(h); }
		haze(); paint(0, 0, W, H);
	}
	/* The glow between the grains: how much dust there is in each 16 px cell, smoothed, as a tiny
	   picture. The browser blows it up when it is drawn, which costs next to nothing. */
	function haze() {
		const w = glow.width = Math.ceil(W / CELL) + 2, h = glow.height = Math.ceil(H / CELL) + 2; let d = new Float32Array(w * h), e = new Float32Array(w * h);
		for (let i = 0; i < count; i++) { const x = Math.round(hx[i] / CELL), y = Math.round(hy[i] / CELL); if (x >= 0 && y >= 0 && x < w && y < h) d[y * w + x] += 1; }
		for (let pass = 0; pass < (signin ? 3 : 8); pass++) {
			for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) { const k = y * w + x; e[k] = (d[k] * 2 + d[x ? k - 1 : k] + d[x < w - 1 ? k + 1 : k]) / 4; }
			for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) { const k = y * w + x; d[k] = (e[k] * 2 + e[y ? k - w : k] + e[y < h - 1 ? k + w : k]) / 4; }
		}
		const pic = gtx.createImageData(w, h), [ r, g, b ] = ink.haze, much = 5 * scale * scale / 20 * 5000 / count * CELL * CELL / 256;
		for (let k = 0; k < w * h; k++) { pic.data[k * 4] = r; pic.data[k * 4 + 1] = g; pic.data[k * 4 + 2] = b; pic.data[k * 4 + 3] = 255 * ink.most * (1 - Math.exp(-d[k] * much / 5)); }
		gtx.putImageData(pic, 0, 0);
	}
	function colours() {
		const c = getComputedStyle(root), v = n => c.getPropertyValue(n).trim();
		ink = { dust: v('--dust'), haze: v('--haze').split(' ').map(Number), most: +v('--haze-most'), line: v('--figure'), name: v('--figure-name'), stars: [ v('--star-blue'), v('--star-white'), v('--star-sun'), v('--star-red') ] };
	}

	/* ---------- drawing: everything inside one rectangle, nothing outside it */
	function paint(x0, y0, x1, y1) {
		x0 = Math.max(0, Math.floor(x0)); y0 = Math.max(0, Math.floor(y0)); x1 = Math.min(W, Math.ceil(x1)); y1 = Math.min(H, Math.ceil(y1));
		if (x1 <= x0 || y1 <= y0) return;
		ctx.save(); ctx.beginPath(); ctx.rect(x0, y0, x1 - x0, y1 - y0); ctx.clip(); ctx.clearRect(x0, y0, x1 - x0, y1 - y0);

		const soft = signin ? 1 : .7;
		ctx.globalAlpha = soft; ctx.drawImage(glow, -CELL / 2, -CELL / 2, glow.width * CELL, glow.height * CELL);
		ctx.fillStyle = ink.dust;
		for (let s = 0; s < 4; s++) {
			ctx.globalAlpha = [ .22, .38, .6, .95 ][s] * soft; const w = [ 1.6, 1.4, 1.3, 1.5 ][s];
			for (let i = 0; i < count; i++) if (shade[i] == s) { const x = hx[i] + ox[i], y = hy[i] + oy[i]; if (x > x0 - 2 && x < x1 && y > y0 - 2 && y < y1) ctx.fillRect(x, y, w, w); }
		}
		ctx.strokeStyle = ink.line; ctx.lineWidth = 1.2;
		for (const f of figures) {
			const glow = Math.max(f.glow, f.always ? (signin ? .55 : .3) : 0);
			if (glow < .02 || f.box[0] > x1 || f.box[2] < x0 || f.box[1] > y1 || f.box[3] < y0) continue;
			ctx.globalAlpha = glow * soft; ctx.beginPath();
			for (const r of f.runs) for (let i = 1; i < r.length; i++) {	/* like in an atlas, a line stops short of its stars */
				const a = r[i - 1], b = r[i], l = Math.hypot(b.x - a.x, b.y - a.y); if (l < 12) continue;
				const gx = (b.x - a.x) / l * 5, gy = (b.y - a.y) / l * 5; ctx.moveTo(a.x + gx, a.y + gy); ctx.lineTo(b.x - gx, b.y - gy);
			}
			ctx.stroke();
			if (!signin) continue;
			ctx.globalAlpha = Math.min(1, glow * 1.5); ctx.fillStyle = ink.name; ctx.font = 'italic 15px Georgia, "Times New Roman", serif'; ctx.textAlign = 'center';
			ctx.fillText(f.name, (f.box[0] + f.box[2]) / 2, f.box[3] - 10);
		}
		ctx.globalAlpha = soft;
		for (const s of stars) {
			if (s.x < x0 - 4 || s.x > x1 + 4 || s.y < y0 - 4 || s.y > y1 + 4) continue;
			ctx.fillStyle = ink.stars[s.bv < .05 ? 0 : s.bv < .6 ? 1 : s.bv < 1.25 ? 2 : 3];
			ctx.beginPath(); ctx.arc(s.x, s.y, s.size, 0, 6.2832); ctx.fill();
		}
		ctx.restore();
	}

	/* ---------- moving */
	const ptr = { x: 0, y: 0, on: false, at: 0 }; let near = null, waiting = false, dirty = null, slow = 0;
	const wake = () => { if (!waiting) { waiting = true; setTimeout(() => requestAnimationFrame(step), PAUSE); } };
	const grow = (b, x0, y0, x1, y1) => b ? [ Math.min(b[0], x0), Math.min(b[1], y0), Math.max(b[2], x1), Math.max(b[3], y1) ] : [ x0, y0, x1, y1 ];

	function step() {
		waiting = false;
		const idle = performance.now() - ptr.at, push = ptr.on ? 5 * Math.max(0, Math.min(1, 1 - (idle - HOLD) / 400)) : 0;
		const begun = performance.now(); let box = null, moving = push > 0;
		for (let i = 0; i < count; i++) {
			if (push) {
				const dx = hx[i] + ox[i] - ptr.x, dy = hy[i] + oy[i] - ptr.y, q = dx * dx + dy * dy;
				if (q < REACH * REACH && q > .01) { const d = Math.sqrt(q), f = (1 - d / REACH) * (1 - d / REACH) * push / d; vx[i] += (dx - dy * .35) * f; vy[i] += (dy + dx * .35) * f; }
			}
			if (!ox[i] && !oy[i] && !vx[i] && !vy[i]) continue;
			vx[i] = (vx[i] - ox[i] * .035) * .8; vy[i] = (vy[i] - oy[i] * .035) * .8;
			if (Math.abs(vx[i]) + Math.abs(vy[i]) > .04) moving = true;
			else if (Math.abs(ox[i]) + Math.abs(oy[i]) < .4) vx[i] = vy[i] = ox[i] = oy[i] = 0;
			const x = hx[i] + ox[i], y = hy[i] + oy[i]; ox[i] += vx[i]; oy[i] += vy[i];
			box = grow(box, Math.min(x, x + vx[i], hx[i]) - 3, Math.min(y, y + vy[i], hy[i]) - 3, Math.max(x, x + vx[i], hx[i]) + 3, Math.max(y, y + vy[i], hy[i]) + 3);
		}
		for (const f of figures) {
			const want = f == near ? 1 : 0; if (Math.abs(f.glow - want) < .02) { if (f.glow == want) continue; f.glow = want; }
			else { f.glow += (want - f.glow) * .22; moving = true; }
			box = grow(box, ...f.box);
		}
		const now = box; if (dirty && box) box = grow(box, ...dirty); dirty = now;
		if (box) paint(...box);
		/* a machine that finds this hard gets half the dust, and again half */
		slow = performance.now() - begun > 8 ? slow + 1 : 0;
		if (slow > 12 && count > 150) { count >>= 1; slow = 0; paint(0, 0, W, H); }
		if (moving && idle < 8000) return wake();
		dirty = null;
	}

	/* the figure whose lines are closest to the pointer */
	function closest(x, y) {
		let best = null, least = 34 * 34;
		for (const f of figures) {
			if (x < f.box[0] || x > f.box[2] || y < f.box[1] - 30 || y > f.box[3]) continue;
			for (const r of f.runs) for (let i = 1; i < r.length; i++) {
				const a = r[i - 1], b = r[i], lx = b.x - a.x, ly = b.y - a.y, k = Math.max(0, Math.min(1, ((x - a.x) * lx + (y - a.y) * ly) / (lx * lx + ly * ly || 1)));
				const q = (x - a.x - k * lx) ** 2 + (y - a.y - k * ly) ** 2; if (q < least) { least = q; best = f; }
			}
		}
		return best;
	}

	/* ---------- the pointer. Over a sheet, a field or a button the sky stays quiet. */
	const open = e => e.target instanceof Element && !e.target.closest('.cbi-section, .alert-message, .modal, #modal_overlay, .cbi-page-actions, form, input, button, .btn, .cbi-dropdown');
	const say = document.querySelector('.skynote'), words = say && say.textContent;
	let due = false; const soon = () => { if (!due) { due = true; setTimeout(() => requestAnimationFrame(() => { due = false; sky(); }), PAUSE); } };
	let grip = null;	/* sign-in page: the sky can be turned by hand, like a star wheel */
	const angle = e => Math.atan2(e.clientX - px, e.clientY - py);

	addEventListener('pointermove', e => {
		if (grip !== null) {
			let by = angle(e) - grip; by -= Math.round(by / (2 * Math.PI)) * 2 * Math.PI; grip += by; turned += by; soon();
			if (say) say.textContent = say.dataset.at.replace('%s', new Date(Date.now() + turned / (2 * Math.PI) * 86164e3).toLocaleString([], { weekday: 'long', hour: '2-digit', minute: '2-digit' }));
			return;
		}
		const on = open(e); if (!on && !ptr.on) return;
		ptr.on = on && !calm.matches; ptr.at = performance.now(); ptr.x = e.clientX; ptr.y = e.clientY; near = on ? closest(ptr.x, ptr.y) : null; wake();
	}, { passive: true });
	const leave = () => { if (ptr.on || near) { ptr.on = false; ptr.at = performance.now(); near = null; wake(); } };
	root.addEventListener('pointerleave', leave); addEventListener('blur', leave);
	if (signin) {
		addEventListener('pointerdown', e => { if (open(e) && e.button == 0) { grip = angle(e); leave(); root.classList.add('turning'); } });
		const back = () => {
			if (grip === null) return; grip = null; root.classList.remove('turning'); if (say) say.textContent = words;
			const from = turned % (2 * Math.PI), start = performance.now(), ms = calm.matches ? 0 : 900;
			(function home(t) { const k = ms ? Math.min(1, Math.max(0, (t - start) / ms)) : 1; if (grip !== null) return; turned = from * Math.pow(1 - k, 3); sky(); if (k < 1) requestAnimationFrame(home); })(start);
		};
		addEventListener('pointerup', back); addEventListener('pointercancel', back);
	}

	/* ---------- start */
	canvas.id = 'sky'; canvas.setAttribute('aria-hidden', 'true'); document.body.prepend(canvas);
	colours();
	if (signin && !calm.matches) { for (let i = 0; i < count; i++) { ox[i] = bell() * 45; oy[i] = bell() * 45; } wake(); }	/* once: the cloud gathers */
	layout();
	new MutationObserver(() => { colours(); sky(); }).observe(root, { attributes: true, attributeFilter: [ 'data-darkmode' ] });
	addEventListener('resize', layout);
	setInterval(() => { if (!document.hidden && grip === null && !turned) sky(); }, 60000);
	document.addEventListener('visibilitychange', () => { if (!document.hidden) sky(); });
})();
