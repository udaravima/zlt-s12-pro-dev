/* Village, the fourth look: paints the parts of the scene, once, each on its own sheet. No picture is loaded; everything
 * is drawn here from seeds. It is painted in its daylight colours; village.js puts the light of the moon, the morning and the
 * lantern on it, so the light can move and flicker without painting again.
 * Lengths on the rope bed are in its own units: the front rail runs from (0, 0) to (1000, 0). */
'use strict';
window.PAINT = (() => {
const TAU = Math.PI * 2, dice = s => { const r = () => { s = (s + 0x6D2B79F5) | 0; let t = Math.imul(s ^ (s >>> 15), 1 | s); t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t; return ((t ^ (t >>> 14)) >>> 0) / 4294967296; }; return (a = 1, b) => b === undefined ? r() * a : a + r() * (b - a); };
const hex = h => [1, 3, 5].map(i => parseInt(h.slice(i, i + 2), 16)), ink = (c, a = 1) => `rgba(${c.map(v => Math.round(v)).join()},${a})`;
const mix = (a, b, t) => a.map((v, i) => v + (b[i] - v) * t), clamp = (v, a = 0, b = 1) => Math.min(b, Math.max(a, v)), ease = (a, b, v) => { v = clamp((v - a) / (b - a)); return v * v * (3 - 2 * v); };
/* a smooth line through points */
const curve = (pts, closed, n = 14) => { const o = [], N = pts.length, at = i => closed ? pts[(i + N) % N] : pts[clamp(i, 0, N - 1)]; for (let i = 0; i < (closed ? N : N - 1); i++) { const [a, b, c, d] = [at(i - 1), at(i), at(i + 1), at(i + 2)]; for (let j = 0; j < n; j++) { const t = j / n, t2 = t * t, t3 = t2 * t; o.push(b.map((_, k) => .5 * (2 * b[k] + (c[k] - a[k]) * t + (2 * a[k] - 5 * b[k] + 4 * c[k] - d[k]) * t2 + (3 * b[k] - a[k] - 3 * c[k] + d[k]) * t3))); } } if (!closed) o.push(pts[N - 1].slice()); return o; };
const trace = (c, p, shut = true) => { c.beginPath(); p.forEach((q, i) => i ? c.lineTo(q[0], q[1]) : c.moveTo(q[0], q[1])); if (shut) c.closePath(); };
const down = (c, y0, y1, ...stops) => { const g = c.createLinearGradient(0, y0, 0, y1); stops.forEach((s, i) => g.addColorStop(i / (stops.length - 1), s)); return g; };
const across = (c, x0, x1, ...stops) => { const g = c.createLinearGradient(x0, 0, x1, 0); stops.forEach((s, i) => g.addColorStop(i / (stops.length - 1), s)); return g; };
const line = (c, col, w, ...p) => { c.strokeStyle = col; c.lineWidth = w; c.lineCap = 'round'; c.beginPath(); c.moveTo(p[0], p[1]); if (p.length === 4) c.lineTo(p[2], p[3]); else c.quadraticCurveTo(p[2], p[3], p[4], p[5]); c.stroke(); };
/* a blade or simple leaf from (x, y) along angle a */
const blade = (c, col, x, y, a, l, w, bend = 0) => { const ex = x + Math.cos(a) * l, ey = y + Math.sin(a) * l + bend, mx = x + Math.cos(a) * l * .5, my = y + Math.sin(a) * l * .5 - Math.abs(bend) * .4, nx = -Math.sin(a) * w, ny = Math.cos(a) * w; c.fillStyle = col; c.beginPath(); c.moveTo(x, y); c.quadraticCurveTo(mx + nx, my + ny, ex, ey); c.quadraticCurveTo(mx - nx, my - ny, x, y); c.fill(); };
/* Stamps: a plant painted a few times, then printed a thousand times. Every single shape is work for the graphics chip: with 40 000 blades
 * of grass in one sheet its driver gave up at some window sizes, and other pages in that browser got no 3D either. Keep a sheet under about 15 000. */
const stamps = (c, w, h, n, paint) => {
	const k = c.getTransform().a || 1, cw = Math.ceil(w * k) + 2, ch = Math.ceil(h * k) + 2, row = Math.min(n, 9), o = new OffscreenCanvas(cw * row, ch * Math.ceil(n / row)), g = o.getContext('2d');
	for (let i = 0; i < n; i++) { g.setTransform(k, 0, 0, k, i % row * cw + 1, Math.floor(i / row) * ch + 1); paint(g, i); } const pic = o.transferToImageBitmap(); c.imageSmoothingQuality = 'medium';
	return (i, x, y, zx = 1, zy = zx) => c.drawImage(pic, i % row * cw, Math.floor(i / row) * ch, cw, ch, x, y, cw / k * zx, ch / k * zy);
};
/* smooth noise in one and two dimensions */
const grid = new Float32Array(65536); { const R = dice(77); for (let i = 0; i < 65536; i++) grid[i] = R(); }
const noise = (x, y) => { const i = Math.floor(x), j = Math.floor(y), f = x - i, g = y - j, u = f * f * (3 - 2 * f), v = g * g * (3 - 2 * g), at = (a, b) => grid[((b & 255) << 8) | (a & 255)]; return (at(i, j) * (1 - u) + at(i + 1, j) * u) * (1 - v) + (at(i, j + 1) * (1 - u) + at(i + 1, j + 1) * u) * v; };
const fbm = (x, y, n = 5) => { let s = 0, a = .5; for (let i = 0; i < n; i++) { s += a * noise(x, y); x = x * 2.03 + 17.1; y = y * 2.03 + 9.2; a *= .5; } return s; };

/* ---------- the sky: night blue, the Milky Way, small stars, and the real bright ones around the Milky Way's middle */
/* the moon's face: seven dark seas, each of some soft blots */
function seas(c, ox, oy, r, face, sea) { const M = dice(12); c.fillStyle = face; c.beginPath(); c.arc(ox, oy, r, 0, TAU); c.fill(); c.save(); c.clip(); c.fillStyle = sea; for (const [x, y, s] of [[-.35, -.35, .34], [-.05, -.42, .24], [.28, -.28, .26], [.42, .02, .2], [-.52, .08, .3], [-.25, .32, .22], [.12, .1, .14]]) for (let i = 0; i < 9; i++) { c.beginPath(); c.arc(ox + (x + M(-.1, .1)) * r, oy + (y + M(-.1, .1)) * r, r * s * M(.5, 1), 0, TAU); c.fill(); } c.restore(); }
/* ---------- the sky, early in the morning */
function morning(c, W, H, L) {
	const u = L.u, hz = L.hz, [sx, sy] = L.sun, [mx, my, r] = L.moon; c.fillStyle = down(c, 0, hz, '#6f9ad0', '#a3c1e4', '#e6d9d2', '#ffd7a6'); c.fillRect(-60, -60, W + 120, H + 120);
	for (const [k, a, col] of [[900, .55, '255,214,150'], [420, .55, '255,226,170'], [150, .8, '255,240,206']]) { const g = c.createRadialGradient(sx, sy, 0, sx, sy, k * u); g.addColorStop(0, `rgba(${col},${a})`); g.addColorStop(1, `rgba(${col},0)`); c.fillStyle = g; c.fillRect(-60, -60, W + 120, H + 120); }
	c.fillStyle = '#fffbea'; c.beginPath(); c.arc(sx, sy, 24 * u, 0, TAU); c.fill(); seas(c, mx, my, r * .8, 'rgba(255,255,255,.5)', 'rgba(176,190,214,.07)');
	return [];
}
function sky(c, W, H, L) {
	c.fillStyle = down(c, 0, L.hz, '#070b24', '#0d1644', '#1c3277', '#3a5aa4'); c.fillRect(-60, -60, W + 120, H + 120);
	const q = 3, w = Math.ceil((W + 80) / q), h = Math.ceil((L.hz + 60) / q), pic = new OffscreenCanvas(w, h), p = pic.getContext('2d'), im = p.createImageData(w, h), [mx, my] = L.milky, dx = Math.cos(L.tilt), dy = Math.sin(L.tilt), S = L.band;
	const where = (x, y) => [(x - mx) * dx + (y - my) * dy, -(x - mx) * dy + (y - my) * dx];
	for (let j = 0; j < h; j++) for (let i = 0; i < w; i++) {
		const [a, b] = where(i * q - 40, j * q - 40), u = a / S, v = b / S, wob = (fbm(u * 1.6 + 5, v * 1.6, 3) - .45) * .55, d = (v + wob * .5), body = Math.exp(-d * d * 17), core = Math.exp(-d * d * 60) * Math.exp(-u * u * .22);
		const n = fbm(u * 4.2 + 30, v * 4.2 + 8), m = fbm(u * 9 + 3, v * 9 + 40), rift = ease(.44, .62, fbm(u * 2.6 + 70, v * 6.5 + 11, 4)) * Math.exp(-(d + .02) * (d + .02) * 95);
		const lit = body * (.22 + n * .75) * (1 - rift * .85), hot = core * ease(.42, .72, n * .6 + m * .5) * (1 - rift * .9), o = (j * w + i) * 4;
		im.data[o] = 70 * lit + 235 * hot; im.data[o + 1] = 62 * lit + 150 * hot; im.data[o + 2] = 190 * lit + 245 * hot; im.data[o + 3] = 255;
	}
	p.putImageData(im, 0, 0); c.save(); c.globalCompositeOperation = 'lighter'; c.imageSmoothingQuality = 'high'; c.drawImage(pic, -40, -40, w * q, h * q);
	const R = dice(5), top = L.hz + 10, many = Math.round(W * top / 260);
	for (let i = 0; i < many; i++) { let x = R(-30, W + 30), y = R(-30, top); if (i % 2) { const a = R(-1.6, 1.6) * S, b = (R() + R() + R() - 1.5) * .33 * S; x = mx + a * dx - b * dy; y = my + a * dy + b * dx; } if (y > top) continue; const s = Math.pow(R(), 6), low = 1 - ease(L.hz * .55, L.hz, y) * .75; c.fillStyle = ink(mix([190, 205, 255], [255, 235, 235], R()), (.25 + .6 * R()) * low); c.beginPath(); c.arc(x, y, (.35 + s * .75) * L.u, 0, TAU); c.fill(); }
	/* the catalogue of the Polaris look, laid so that the galaxy's plane follows the painted band */
	const A = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_', D = window.SKY_STARS || '', v = i => A.indexOf(D[i]), rad = Math.PI / 180, bright = [], sg = Math.sin(27.1284 * rad), cg = Math.cos(27.1284 * rad);
	for (let i = 0; i < D.length; i += 6) {
		const ra = (v(i) * 64 + v(i + 1)) / 4095 * 360 * rad, de = Math.PI / 2 - (v(i + 2) * 64 + v(i + 3)) / 4095 * Math.PI, mag = v(i + 4) / 10 - 1.5, bv = v(i + 5) / 25 - .4, k = ra - 192.8595 * rad;
		const b = Math.asin(Math.sin(de) * sg + Math.cos(de) * cg * Math.cos(k)), l = 122.932 * rad - Math.atan2(Math.cos(de) * Math.sin(k), Math.sin(de) * cg - Math.cos(de) * sg * Math.cos(k)), far = ((l / rad - 25 + 540) % 360 - 180) * rad; if (Math.abs(far) > 1.5) continue;
		const a = -far * S * .95, bb = -b * S * .95, x = mx + a * dx - bb * dy, y = my + a * dy + bb * dx; if (x < -20 || x > W + 20 || y < -20 || y > L.hz * .97) continue;
		const size = (.5 + Math.pow(Math.max(0, 5.2 - mag), 1.35) * .17) * L.u, col = bv < .2 ? [188, 208, 255] : bv < .8 ? [250, 248, 255] : [255, 216, 170], low = 1 - ease(L.hz * .6, L.hz, y) * .7;
		const g = c.createRadialGradient(x, y, 0, x, y, size * 4); g.addColorStop(0, ink(col, .38 * low)); g.addColorStop(1, ink(col, 0)); c.fillStyle = g; c.fillRect(x - size * 4, y - size * 4, size * 8, size * 8); c.fillStyle = ink(col, low); c.beginPath(); c.arc(x, y, size * .75, 0, TAU); c.fill();
		if (mag < 3.4) bright.push([x, y, size, col, i]);
	}
	/* the moon, full */
	const [ox, oy, r] = L.moon; let g = c.createRadialGradient(ox, oy, r, ox, oy, r * 9); g.addColorStop(0, 'rgba(150,178,255,.42)'); g.addColorStop(.25, 'rgba(110,140,240,.16)'); g.addColorStop(1, 'rgba(90,120,230,0)'); c.fillStyle = g; c.fillRect(ox - r * 9, oy - r * 9, r * 18, r * 18); c.restore();
	seas(c, ox, oy, r, '#f6f1e2', 'rgba(164,160,166,.12)'); c.save(); c.beginPath(); c.arc(ox, oy, r, 0, TAU); c.clip();
	g = c.createRadialGradient(ox - r * .2, oy - r * .2, r * .3, ox, oy, r); g.addColorStop(0, 'rgba(255,255,255,.25)'); g.addColorStop(.8, 'rgba(255,255,255,0)'); g.addColorStop(1, 'rgba(120,130,190,.4)'); c.fillStyle = g; c.fillRect(ox - r, oy - r, r * 2, r * 2); c.restore();
	return bright;
}

/* ---------- heaped clouds, lit from the moon's side. They repeat at the sheet's edges, so they can drift for ever. */
function clouds(c, W, H, o) {
	const R = dice(o.seed), puffs = [], [hi, mid, lo] = o.ink.map(hex);
	for (const [cx, w, h] of o.heaps) {
		const top = t => Math.pow(Math.max(0, 1 - t * t), .5) * h * (.36 + .80 * noise(t * 3.1 + cx * 40, o.seed));      // the outline: towers and dips
		for (let i = 0; i < 26; i++) { const t = R(-.8, .8), k = R(.1, .75); puffs.push([cx * W + t * w, o.base - k * top(t), h * R(.17, .27) * (1.1 - Math.abs(t) * .5), k]); }
		for (let i = 0; i < 150; i++) { const t = R(-1, 1), k = 1 - Math.pow(R(), 2.2) * .75, r = h * R(.045, .13) * (1.1 - Math.abs(t) * .4); puffs.push([cx * W + t * w, o.base - k * top(t) + r * .3, r, k]); }
	}
	const h0 = x => Math.max(0, ...o.heaps.map(([cx, w, h]) => Math.abs(x - cx * W) < w * 1.05 ? h * 1.15 : 0));
	puffs.sort((a, b) => a[1] - a[2] * .4 - b[1] + b[2] * .4);
	for (const [x, y, r, k] of puffs) { if (y + r < o.base - h0(x) * 1.05) continue; const l = mix(mid, hi, clamp(Math.pow(k, 1.5) * R(.55, 1.1))), d = mix(lo, mid, clamp(.18 + .5 * k + R(-.08, .08)));
		for (const s of [-W, 0, W]) { if (x + s + r < 0 || x + s - r > W) continue; const X = x + s, g = c.createLinearGradient(X + o.from[0] * r, y + o.from[1] * r, X - o.from[0] * r, y - o.from[1] * r); g.addColorStop(0, ink(l)); g.addColorStop(.28, ink(mix(l, d, .35))); g.addColorStop(.62, ink(mix(l, d, .86))); g.addColorStop(1, ink(d)); c.fillStyle = g; c.beginPath(); c.arc(X, y, r, 0, TAU); c.fill(); } }
	c.globalCompositeOperation = 'source-atop'; c.fillStyle = down(c, o.base - o.fade * 1.5, o.base, `rgba(${o.haze},0)`, `rgba(${o.haze},.75)`); c.fillRect(0, o.base - o.fade * 1.5, W, H);
	c.globalCompositeOperation = 'destination-out'; c.fillStyle = down(c, o.base - o.fade, o.base + o.fade * .3, 'rgba(0,0,0,0)', 'rgba(0,0,0,.6)', 'rgba(0,0,0,1)'); c.fillRect(0, o.base - o.fade, W, H); c.globalCompositeOperation = 'source-over';
}

/* ---------- far away: hills, trees, and houses with somebody still awake */
function crown(c, R, x, y, w, h, dark, light) { for (let i = 0; i < 260; i++) { const a = R(TAU), d = Math.sqrt(R()), px = x + Math.cos(a) * d * w, py = y + Math.sin(a) * d * h, up = clamp(.5 - (py - y) / h * .6 + R(-.25, .25)); c.fillStyle = ink(mix(dark, light, up * up)); c.beginPath(); c.ellipse(px, py, w * R(.05, .12), h * R(.07, .14), R(-.5, .5), 0, TAU); c.fill(); } }
function far(c, W, H, L) {
	const R = dice(31), u = L.u, hz = L.hz, windows = [];
	[['#5a78b4', 46, .0021, 3], ['#43619a', 30, .0036, 9], ['#2e4a72', 17, .006, 21]].forEach(([col, h, f, s]) => { c.fillStyle = col; c.beginPath(); c.moveTo(-60, hz + 4); for (let x = -60; x <= W + 60; x += 3) c.lineTo(x, hz - (fbm(x / u * f * 2.2 + s, s, 5) - .12) * h * 2.1 * u); c.lineTo(W + 60, hz + 4); c.fill(); });
	const dark = hex('#16302f'), light = hex('#3f6a5a');
	const B = 17 * u, bush = stamps(c, 2.4 * B, 2.4 * B, 9, g => crown(g, R, 1.2 * B, 1.2 * B, B, B, dark, mix(light, dark, .3)));
	for (let x = -40; x < W + 40; x += R(16, 40) * u) { const h = R(7, 17) * u, w = h * R(1, 1.7); bush(Math.floor(R(9)), x - 1.2 * w, hz - 1.9 * h, w / B, h / B); }
	const tree = (x, h) => { x *= W; line(c, '#1c2420', h * .06, x, hz + 6 * u, x + h * .02, hz - h * .3, x - h * .02, hz - h * .6); for (const s of [-1, 1]) line(c, '#1c2420', h * .03, x, hz - h * .3, x + s * h * .12, hz - h * .45, x + s * h * .26, hz - h * .58); crown(c, R, x, hz - h * .72, h * .46, h * .3, dark, light); crown(c, R, x + h * .2, hz - h * .6, h * .3, h * .18, dark, light); crown(c, R, x - h * .24, hz - h * .58, h * .28, h * .17, dark, light); };
	const house = (x, w, y, holes) => {
		x *= W; w *= u; const h = w * .30, by = hz + y * u; c.fillStyle = down(c, by - h, by, '#8d7a66', '#5b4d44'); c.fillRect(x - w / 2, by - h, w, h);
		for (const [a, b, ww, hh] of holes) { const r = [x + a * w, by - h * b, w * ww, h * hh]; c.fillStyle = '#241a14'; c.fillRect(...r); windows.push(r); c.fillStyle = '#4a3a2c'; c.fillRect(r[0] + r[2] * .46, r[1], Math.max(.6, r[2] * .08), r[3]); }
		const top = by - h * 2.05, eave = by - h * .92; c.fillStyle = down(c, top, eave, '#8fa0b4', '#5f5f66'); trace(c, [[x - w * .40, top], [x + w * .40, top], [x + w * .60, eave], [x - w * .60, eave]]); c.fill();
		for (let i = 0; i < w * .9 / u; i++) { const t = R(-1, 1), k = R(); line(c, ink(mix([70, 76, 92], [168, 180, 200], R()), .55), .7 * u, x + t * w * (.40 + .2 * k), top + (eave - top) * k, x + t * w * (.41 + .2 * Math.min(1, k + .3)), top + (eave - top) * Math.min(1, k + .28)); }
		c.fillStyle = 'rgba(20,20,34,.55)'; c.fillRect(x - w * .58, eave - .5, w * 1.16, 2 * u);
	};
	const V = L.village; tree(V[0] - .055, 58 * u); tree(V[1] + .045, 74 * u); house(V[0], 78, 5, [[-.36, .62, .11, .34], [.18, .62, .11, .34], [-.09, .74, .14, .74]]); house(V[1], 58, 3, [[-.3, .62, .13, .36], [.12, .7, .16, .7]]);
	tree(V[2], 150 * u); house(V[3], 70, 4, [[-.34, .62, .12, .36], [.2, .62, .12, .36]]); house(V[4], 112, 9, [[-.38, .62, .09, .34], [-.16, .76, .13, .76], [.12, .62, .09, .34], [.31, .62, .09, .34]]); tree(V[4] + .075, 92 * u);
	const x = V[5] * W, r = 21 * u; c.fillStyle = across(c, x - r, x + r, '#c2ad84', '#8a7350'); c.beginPath(); c.moveTo(x - r, hz + 9 * u); c.quadraticCurveTo(x - r * .95, hz - r * 1.05, x, hz - r * 1.15); c.quadraticCurveTo(x + r * .95, hz - r * 1.05, x + r, hz + 9 * u); c.fill(); for (let i = 0; i < 60; i++) { const a = R(-1, 1), b = R(); line(c, ink(mix([110, 88, 56], [225, 205, 160], R()), .6), .6 * u, x + a * r * b, hz - r * 1.1 + b * r * 1.4, x + a * r * (b + .15), hz - r * 1.1 + (b + .13) * r * 1.4); }
	return windows;
}

/* ---------- the field: rows of plants, from a few pixels far away to whole leaves near by */
function field(c, W, H, L) {
	const R = dice(8), hz = L.hz + 4 * L.u, end = L.ground + 30 * L.u, u = L.u; c.fillStyle = down(c, hz, end, '#5f9a6d', '#3f7f49', '#1f4a2a', '#1a3f22'); c.fillRect(-60, hz, W + 120, end - hz + 60);
	/* far rows: six small plants to a stamp, 4 sizes x 4 tones x 4 of each; near rows: one plant to a stamp, 3 kinds x 3 tones x 5 of each */
	const A = 5 * u, B = 28.6 * u, dots = stamps(c, 6 * A, A, 64, (g, i) => { const t = (i % 4 + 1) / 4, tone = (i >> 2) % 4 / 3; for (let j = 0; j < 6; j++) { g.fillStyle = ink(mix(mix([40, 92, 58], [20, 58, 32], t), mix([128, 184, 120], [84, 146, 76], t), tone * .7 + R(.3)), .85); g.beginPath(); g.ellipse((.75 + .75 * j + R(-.2, .2)) * A, .5 * A, A * .6, A * .32, 0, 0, TAU); g.fill(); } });
	const plant = stamps(c, 2.8 * B, 1.5 * B, 45, (g, i) => { const n = [7, 9, 11][i % 3], tone = Math.floor(i / 3) % 3 / 2; for (let j = 0; j < n; j++) { const a = -Math.PI / 2 + R(-1.35, 1.35), up = j / n; blade(g, ink(mix(mix([18, 52, 28], [58, 122, 58], up), [150, 196, 110], Math.pow(R(), 3) * up * (.5 + tone * .6))), (1.4 + R(-.15, .15)) * B, 1.25 * B, a, B * R(.55, 1.05), B * R(.14, .24), B * .18 * Math.abs(Math.cos(a))); } });
	for (let y = hz; y < end;) {
		const p = (y - hz) / (end - hz), s = (1.6 + 27 * Math.pow(p, 1.25)) * u, small = s < A; c.fillStyle = `rgba(8,28,16,${.10 + .32 * p})`; c.fillRect(-60, y + s * .1, W + 120, s * .55);
		for (let x = -60 + R(s) - (small ? s : 0); x < W + 60; x += s * (small ? 4.5 : R(.55, .95))) {
			const g = noise(x / (60 * u), y / (14 * u)); if (small) dots(clamp(Math.round(s / A * 4) - 1, 0, 3) + 4 * clamp(Math.floor(g * 4 + R(-.3, .3)), 0, 3) + 16 * Math.floor(R(4)), x - .75 * s, y - .5 * s, s / A);
			else plant(clamp(Math.floor(p * 3), 0, 2) + 3 * clamp(Math.floor(g * 3 + R(-.3, .3)), 0, 2) + 9 * Math.floor(R(5)), x - 1.4 * s, y - .9 * s, s / B);
		}
		y += s * (small ? .62 : .42);
	}
	c.fillStyle = down(c, hz, hz + (end - hz) * .62, 'rgba(120,164,176,.62)', 'rgba(96,146,140,.34)', 'rgba(70,120,100,0)'); c.fillRect(-60, hz, W + 120, (end - hz) * .62);
}
const tuft = (c, R, x, y, s, n, a, b) => { for (let i = 0; i < n; i++) blade(c, ink(mix(a, b, Math.pow(R(), 1.6))), x + R(-.5, .5) * s, y + R(.12) * s, -Math.PI / 2 + R(-.75, .75), s * R(.5, 1.15), s * .045, s * R(.18)); };

/* wood: a tapering limb along a curve, points [x, y, radius] */
function limb(c, R, pts, o = {}) {
	const p = curve(pts, false, 16), side = s => p.map((q, i) => { const a = p[Math.max(0, i - 1)], b = p[Math.min(p.length - 1, i + 1)], l = Math.hypot(b[0] - a[0], b[1] - a[1]) || 1; return [q[0] - (b[1] - a[1]) / l * q[2] * s, q[1] + (b[0] - a[0]) / l * q[2] * s]; });
	const A = side(1), B = side(-1), [dk, md, lt] = (o.ink || ['#2a1a12', '#6d4a33', '#b98d66']).map(hex); trace(c, [...A, ...B.reverse()]); c.fillStyle = ink(mix(dk, md, .55)); c.fill(); B.reverse();
	const len = p.reduce((s, q, i) => i ? s + Math.hypot(q[0] - p[i - 1][0], q[1] - p[i - 1][1]) : 0, 0), avg = p.reduce((s, q) => s + q[2], 0) / p.length, n = Math.min(2600, len * avg / (o.grain || 9)); c.save(); trace(c, [...A, ...B.slice().reverse()]); c.clip();
	for (let i = 0; i < n; i++) { const at = Math.floor(R(p.length - 1)), s = R(-1, 1), run = 2 + Math.floor(R(5)), wob = R(-.08, .08), to = Math.min(p.length - 1, at + run), pos = (k, s) => [p[k][0] + (A[k][0] - p[k][0]) * s, p[k][1] + (A[k][1] - p[k][1]) * s], [x, y] = pos(at, s), [x1, y1] = pos(to, s + wob), [xm, ym] = pos((at + to) >> 1, s + wob * 2), lit = clamp((1 - s * s) * .75 + R(-.35, .3)); line(c, ink(R() < .42 ? mix(dk, md, R(.5)) : mix(md, lt, lit), .8), avg * R(.03, .13), x, y, xm, ym, x1, y1); }
	c.restore();
}

/* ---------- the tree: returns where its leaves hang */
function tree(c, W, H, L) {
	const R = dice(64), u = L.u, [x, y] = L.tree, s = L.canopy, seats = [], P = (a, b, r) => [x + a * s, y + b * s, r * s];
	const twigs = (pts, n, k = 1) => { const p = curve(pts, false, 10); for (let i = 0; i < n; i++) { const q = p[Math.floor(p.length * R(.18, 1))], a = Math.PI * R(.08, .92) * (R() < .82 ? 1 : -1), l = s * R(.05, .13) * k, e = [q[0] + Math.cos(a) * l, q[1] + Math.sin(a) * l * .8 + l * .2]; line(c, '#5a3d2a', q[2] * .28 + .8 * u, q[0], q[1], (q[0] + e[0]) / 2, (q[1] + e[1]) / 2 - l * .15, e[0], e[1]); const m = 4 + Math.floor(R(5)); for (let j = 0; j < m; j++) { const t = R(.25, 1.1); seats.push([q[0] + (e[0] - q[0]) * t + R(-.022, .022) * s, q[1] + (e[1] - q[1]) * t + R(-.015, .03) * s, R()]); } } };
	const big = [P(-.10, -.40, .072), P(-.20, -.56, .060), P(-.40, -.70, .046), P(-.66, -.78, .032), P(-.95, -.86, .018), P(-1.2, -.96, .008)], low = [P(-.16, -.50, .045), P(-.30, -.55, .030), P(-.46, -.545, .019), P(-.60, -.50, .009)], high = [P(-.30, -.64, .036), P(-.42, -.82, .024), P(-.56, -1.0, .014)], up = [P(.02, -.10, .10), P(.015, -.36, .085), P(-.015, -.62, .066), P(-.04, -.84, .055), P(-.10, -1.1, .045)];
	limb(c, R, up); limb(c, R, high); limb(c, R, low); limb(c, R, big);
	limb(c, R, [P(.10, .42, .20), P(.045, .30, .145), P(.02, .1, .118), P(.03, -.12, .110), P(-.01, -.32, .105), P(-.08, -.42, .082), P(-.17, -.53, .06)], { grain: 6 });
	twigs(big, 50); twigs(low, 21, .9); twigs(high, 18); twigs(up, 12, 1.2); return seats;
}
/* four heart-shaped leaves with long tips, on one small sheet of 4 x 1 */
function leaves(c, S) {
	const R = dice(3); for (let i = 0; i < 4; i++) {
		c.save(); c.translate(S * (i + .5), S * .06); const w = S * [.36, .33, .30, .24][i], h = S * .86, b = [-.05, .06, .02, .1][i] * S; line(c, '#8a9a4a', S * .018, 0, 0, 0, S * .06, 0, S * .12);
		const half = s => { c.moveTo(0, S * .14); c.bezierCurveTo(s * w * .55, S * .02, s * w * 1.32, S * .24, s * w * .95, S * .44); c.bezierCurveTo(s * w * .66, S * .62, s * w * .16, S * .66, b, h); c.bezierCurveTo(b * .4, S * .6, 0, S * .4, 0, S * .14); };
		for (const [s, a, d] of [[-1, '#7f9c3c', '#4a7426'], [1, '#a3bb58', '#648c34']]) { c.beginPath(); half(s); c.fillStyle = down(c, S * .1, h, a, d); c.fill(); }
		c.globalAlpha = .75; line(c, '#cfdc92', S * .012, 0, S * .14, b * .1, S * .45, b * .9, h * .95); for (let k = 0; k < 5; k++) for (const s of [-1, 1]) line(c, '#bccb7c', S * .006, b * .1, S * (.20 + k * .085), s * w * .4, S * (.20 + k * .085), s * w * (.82 - k * .13), S * (.30 + k * .075)); c.globalAlpha = 1;
		for (let k = 0; k < 14; k++) { c.fillStyle = `rgba(40,70,20,${R(.05, .16)})`; c.beginPath(); c.arc(R(-.6, .6) * w, S * R(.22, .55), S * R(.01, .05), 0, TAU); c.fill(); } c.restore();
	}
}

/* ---------- behind the bear: grass and earth, the fence, the rope bed */
function ground(c, W, H, L) {
	const R = dice(19), u = L.u, y0 = L.ground; c.fillStyle = down(c, y0 - 10 * u, H, '#24482a', '#3a4a28', '#4c4128', '#2e3a20'); c.beginPath(); c.moveTo(-60, H + 60); c.lineTo(-60, y0); for (let x = -60; x <= W + 60; x += 12) c.lineTo(x, y0 + (noise(x / (90 * u), 3) - .5) * 14 * u); c.lineTo(W + 60, H + 60); c.fill();
	const [bx, by, s] = L.bed; c.save(); c.translate(bx + 500 * s, by + 250 * s); c.scale(1, .2); const g = c.createRadialGradient(0, 0, 10, 0, 0, 640 * s); g.addColorStop(0, 'rgba(126,92,56,.95)'); g.addColorStop(.6, 'rgba(104,78,48,.7)'); g.addColorStop(1, 'rgba(90,70,40,0)'); c.fillStyle = g; c.fillRect(-700 * s, -700 * s, 1400 * s, 1400 * s); c.restore();
	const post = (x, h) => limb(c, R, [[bx + x * s, by + 70 * s, 15 * s], [bx + (x - 3) * s, by - h * .5 * s, 13 * s], [bx + (x + 4) * s, by - h * s, 12 * s]], { ink: ['#241812', '#5e4433', '#a58264'], grain: 3 }); for (const y of [-150, -62]) limb(c, R, [[bx - 330 * s, by + (y - 4) * s, 8 * s], [bx - 100 * s, by + (y + 6) * s, 9 * s], [bx + 130 * s, by + (y - 6) * s, 8 * s]], { ink: ['#241812', '#5e4433', '#a58264'], grain: 3 }); post(-300, 215); post(-30, 230);
	const B = 46 * u, grass = stamps(c, 2.8 * B, 1.7 * B, 36, g => tuft(g, R, 1.4 * B, 1.25 * B, B, 7, [22, 46, 22], [120, 156, 74]));
	for (let y = y0; y < H + 40; y += 7 * u) { const p = (y - y0) / (H - y0); for (let x = -50; x < W + 50; x += R(8, 22) * u) { const m = Math.hypot((x - bx - 500 * s) / (560 * s), (y - by - 250 * s) / (120 * s)); if (m < 1 && R() < .88 - m * .3) { if (R() < .3) { c.fillStyle = ink(mix([70, 50, 32], [150, 118, 80], R()), .5); c.beginPath(); c.ellipse(x, y, R(1, 4) * u, R(.6, 1.6) * u, 0, 0, TAU); c.fill(); } continue; } const z = (12 + 26 * p) * u * R(.6, 1.2); grass(Math.floor(R(36)), x - 1.4 * z, y - 1.25 * z, z / B); } }
}
function bed(c, L) {
	const R = dice(23); c.save(); c.translate(L.bed[0], L.bed[1]); c.scale(L.bed[2], L.bed[2]); const wood = ['#2c1a10', '#7a4f30', '#c8935c'];
	let g = c.createRadialGradient(500, 235, 20, 500, 235, 560); g.addColorStop(0, 'rgba(10,12,8,.62)'); g.addColorStop(1, 'rgba(10,12,8,0)'); c.save(); c.translate(0, 190); c.scale(1, .2); c.fillStyle = g; c.translate(0, 0); c.fillRect(-120, -400, 1240, 1300); c.restore();
	const leg = (x, y0, y1, r) => { for (const [a, b, w] of [[y0, y0 + (y1 - y0) * .1, .8], [y0 + (y1 - y0) * .1, y0 + (y1 - y0) * .45, 1.05], [y0 + (y1 - y0) * .45, y0 + (y1 - y0) * .55, .78], [y0 + (y1 - y0) * .55, y0 + (y1 - y0) * .66, 1.02], [y0 + (y1 - y0) * .66, y0 + (y1 - y0) * .9, .7], [y0 + (y1 - y0) * .9, y1, .86]]) { c.fillStyle = across(c, x - r * w, x + r * w, '#3a2416', '#a8754a', '#d3a06a', '#8a5c38', '#2c1a10'); c.beginPath(); c.roundRect(x - r * w, a, r * w * 2, b - a + 2, r * .35); c.fill(); c.fillStyle = 'rgba(30,16,8,.45)'; c.fillRect(x - r * w, b - 3, r * w * 2, 4); } for (let i = 0; i < 26; i++) { const x0 = x + R(-.6, .6) * r, y = R(y0, y1 - 30); line(c, 'rgba(50,28,14,.35)', 1.6, x0, y, x0 + R(-2, 2), y + R(10, 34)); } };
	leg(70, -165, 40, 17); leg(935, -170, 40, 17); limb(c, R, [[50, -116, 13], [500, -122, 13], [950, -124, 13]], { ink: wood, grain: 3 });
	/* the net of ropes */
	c.save(); trace(c, [[-6, -8], [1006, -8], [944, -126], [56, -118]]); c.fillStyle = '#4a3520'; c.fill(); c.clip(); for (const s of [1, -1]) for (let x = -260; x < 1300; x += 27) { const a = [x, 4, x + s * 150, -132]; line(c, 'rgba(40,24,12,.8)', 11, ...a.map((v, i) => v + (i % 2 ? 3 : 2))); line(c, '#c9a878', 8, ...a); line(c, '#ecd6ac', 2.4, ...a.map((v, i) => v - (i % 2 ? 1.6 : .8))); } c.fillStyle = down(c, -126, 0, 'rgba(30,18,10,.55)', 'rgba(30,18,10,0)'); c.fillRect(0, -130, 1000, 130); c.restore();
	limb(c, R, [[-14, 8, 20], [500, 12, 21], [1014, 8, 20]], { ink: wood, grain: 2.5 });
	for (let x = 34; x < 985; x += 62) for (let i = 0; i < 4; i++) { const a = x + i * 10.5 + R(-1, 1); line(c, 'rgba(36,20,10,.85)', 11, a + 1.5, -14, a - 3, 12, a + 1, 36); line(c, '#c7a474', 8.4, a, -15, a - 4, 10, a, 34); line(c, '#f0dcb4', 2.2, a - 2, -12, a - 5.5, 8, a - 2, 26); }
	leg(0, -52, 214, 25); leg(1000, -52, 214, 25); c.restore();
}

/* ---------- the bear, asleep on its front: chin on the pillow, one arm over the edge */
const HEAD = [[706, -238], [738, -284], [790, -302], [838, -286], [874, -250], [920, -226], [962, -208], [976, -184], [964, -160], [930, -146], [870, -132], [790, -118], [722, -132], [696, -180]];
const BODY = [[150, -66], [112, -120], [118, -196], [168, -262], [250, -300], [350, -312], [450, -296], [540, -290], [620, -306], [690, -298], [752, -262], [780, -190], [770, -110], [700, -62], [420, -50]];
function fur(c, R, shape, n, len, flow, tone) { c.save(); trace(c, shape); c.clip(); const xs = shape.map(p => p[0]), ys = shape.map(p => p[1]), x0 = Math.min(...xs), x1 = Math.max(...xs), y0 = Math.min(...ys), y1 = Math.max(...ys); for (let i = 0; i < n; i++) { const x = R(x0, x1), y = R(y0, y1), a = flow(x, y) + R(-.35, .35), l = len * R(.6, 1.4), t = tone((x - x0) / (x1 - x0), (y - y0) / (y1 - y0)) + R(-.16, .16); line(c, ink(mix([120, 140, 168], [255, 253, 246], clamp(t)), .5), R(1.4, 3.6), x, y, x + Math.cos(a) * l * .5, y + Math.sin(a) * l * .5 - 2, x + Math.cos(a) * l, y + Math.sin(a) * l + 2); } c.restore(); }
function fringe(c, R, shape, len, lean) { for (let i = 0; i < shape.length; i++) { const a = shape[i], b = shape[(i + 1) % shape.length], l = Math.hypot(b[0] - a[0], b[1] - a[1]), n = Math.ceil(l / 4.5); for (let j = 0; j < n; j++) { const t = j / n, x = a[0] + (b[0] - a[0]) * t, y = a[1] + (b[1] - a[1]) * t, d = Math.atan2(b[1] - a[1], b[0] - a[0]) - Math.PI / 2 + lean + R(-.4, .4); blade(c, ink(mix([170, 186, 206], [255, 253, 248], R())), x - Math.cos(d) * 6, y - Math.sin(d) * 6, d, len * R(.7, 1.5), 2.6); } } }
function coat(c, R, shape, y0, y1, n, flow, len = 26) { fringe(c, R, shape, 11, .7); trace(c, shape); c.fillStyle = down(c, y0, y1, '#f7f6f0', '#e6eaec', '#c3cedb', '#8d9fb8'); c.fill(); fur(c, R, shape, n, len, flow, (x, y) => 1.02 - y * .85 + (.5 - Math.abs(x - .5)) * .15); }
function plaid(c, shape, base, a, b, w, turn, at) { c.save(); trace(c, shape); c.fillStyle = base; c.fill(); c.clip(); c.translate(...at); c.rotate(turn); for (let i = -14; i < 15; i++) { c.fillStyle = a; c.fillRect(i * w, -900, w * .42, 1800); c.fillRect(-900, i * w, 1800, w * .42); c.fillStyle = b; c.fillRect(i * w + w * .62, -900, w * .07, 1800); c.fillRect(-900, i * w + w * .62, 1800, w * .07); } c.restore(); }
function bear(c, s) {
	const R = dice(44); c.save(); c.scale(s, s); c.translate(60, 360);
	/* the pillow */
	const pillow = curve([[728, -78], [742, -128], [800, -146], [900, -140], [990, -150], [1030, -116], [1022, -66], [960, -44], [840, -40], [752, -46]], true); plaid(c, pillow, '#8c5f42', 'rgba(52,34,30,.42)', 'rgba(236,204,160,.6)', 46, .12, [800, -90]); c.save(); trace(c, pillow); c.clip(); c.fillStyle = down(c, -150, -40, 'rgba(255,240,220,.22)', 'rgba(0,0,0,0)', 'rgba(24,12,10,.6)'); c.fillRect(700, -160, 360, 130); for (let i = 0; i < 9; i++) line(c, 'rgba(40,22,16,.35)', 3, 760 + i * 30, -44, 768 + i * 30, -66, 764 + i * 32 + R(-8, 8), -84); c.restore();
	/* hind feet, soles to us */
	for (const [x, y, k] of [[78, -118, .86], [66, -84, 1]]) { const f = curve([[x + 74 * k, y - 40 * k], [x + 20 * k, y - 48 * k], [x - 26 * k, y - 34 * k], [x - 40 * k, y + 2], [x - 24 * k, y + 34 * k], [x + 26 * k, y + 40 * k], [x + 90 * k, y + 34 * k]], true, 8); coat(c, R, f, y - 48, y + 44, 260, () => Math.PI * .95, 14); c.fillStyle = '#4b4650'; c.beginPath(); c.ellipse(x - 6 * k, y + 6 * k, 15 * k, 19 * k, .1, 0, TAU); c.fill(); for (const [a, b] of [[-27, -14], [-19, -27], [-4, -32], [-31, 4]]) { c.beginPath(); c.ellipse(x + a * k, y + b * k, 5.4 * k, 6.4 * k, 0, 0, TAU); c.fill(); } }
	const body = curve(BODY, true); coat(c, R, body, -315, -50, 3600, (x, y) => Math.PI * (.93 - (y + 180) * .0012), 30);
	/* the blanket over its back half */
	const cloth = curve([[236, -304], [330, -322], [430, -308], [512, -298], [540, -220], [548, -120], [552, -20], [560, 84], [500, 98], [420, 88], [340, 100], [262, 90], [204, 98], [206, 0], [198, -120], [206, -230]], true, 10); c.save(); trace(c, cloth); c.shadowColor = 'rgba(16,18,40,.55)'; c.shadowBlur = 16 * s; c.shadowOffsetY = 5 * s; c.fillStyle = '#e4d3b0'; c.fill(); c.shadowColor = 'transparent'; c.clip();
	const wave = (y, x) => y + Math.sin(x * .021) * 7 - Math.sin((x - 200) / 350 * Math.PI) * 14 * clamp(-y / 300); [[-322, 26, '#8c2f2b'], [-290, 9, '#2f3d63'], [-262, 40, '#c9b48a'], [-214, 12, '#8c2f2b'], [-196, 26, '#2f3d63'], [-160, 9, '#d9a24e'], [-140, 40, '#8c2f2b'], [-92, 9, '#e8dcc0'], [-74, 26, '#2f3d63'], [-40, 12, '#d9a24e'], [-20, 40, '#8c2f2b'], [28, 9, '#e8dcc0'], [44, 26, '#2f3d63'], [78, 16, '#8c2f2b']].forEach(([y, h, col]) => { c.fillStyle = col; c.beginPath(); for (let x = 190; x <= 570; x += 10) c.lineTo(x, wave(y, x)); for (let x = 570; x >= 190; x -= 10) c.lineTo(x, wave(y + h, x)); c.fill(); if (h > 30) for (let x = 200; x < 570; x += 34) { c.fillStyle = '#ecdcb6'; const m = wave(y + h / 2, x + 9); trace(c, [[x, m], [x + 9, m - 11], [x + 18, m], [x + 9, m + 11]]); c.fill(); } });
	for (let i = 0; i < 4200; i++) { const x = R(190, 566), y = R(-325, 104); c.fillStyle = R() < .5 ? 'rgba(255,246,224,.12)' : 'rgba(20,12,24,.14)'; c.fillRect(x, y, R(3, 9), 1.6); }
	for (const [x, w] of [[252, 26], [330, 34], [418, 28], [496, 30]]) { c.fillStyle = across(c, x - w, x + w, 'rgba(18,14,34,0)', 'rgba(18,14,34,.36)', 'rgba(255,244,220,.16)', 'rgba(255,244,220,0)'); c.fillRect(x - w, -60, w * 2, 170); } c.fillStyle = down(c, -330, 100, 'rgba(255,250,235,.16)', 'rgba(0,0,0,0)', 'rgba(16,14,40,.34)', 'rgba(16,14,40,.12)'); c.fillRect(180, -330, 400, 440); c.restore();
	for (let x = 208; x < 558; x += 9) { const y = 92 + Math.sin(x * .024) * 5; line(c, R() < .5 ? '#e4d3b0' : '#b9a27a', 3.2, x, y, x + R(-4, 4), y + 16, x + R(-7, 5), y + R(24, 34)); }
	/* the arm that hangs over the edge */
	const arm = curve([[596, -214], [640, -238], [700, -206], [716, -120], [712, -40], [716, 34], [728, 74], [720, 108], [688, 122], [652, 112], [640, 78], [642, 20], [630, -50], [602, -130]], true, 12); c.save(); c.shadowColor = 'rgba(20,26,54,.5)'; c.shadowBlur = 14 * s; c.shadowOffsetX = -4 * s; trace(c, arm); c.fillStyle = '#dfe5ea'; c.fill(); c.restore(); coat(c, R, arm, -240, 124, 1300, (x, y) => Math.PI * .52, 24); for (const x of [662, 682, 702]) { line(c, 'rgba(70,84,110,.55)', 3, x, 88, x - 1, 104, x - 1, 113); line(c, '#3a3640', 4.6, x - 9, 113, x - 10, 119, x - 9, 124); } line(c, '#3a3640', 4.6, 712, 106, 713, 112, 711, 118);
	{ const sh = c.createRadialGradient(652, -206, 16, 652, -206, 74); sh.addColorStop(0, 'rgba(238,241,243,.96)'); sh.addColorStop(.55, 'rgba(236,239,242,.8)'); sh.addColorStop(1, 'rgba(236,239,242,0)'); c.save(); trace(c, body); c.clip(); c.fillStyle = sh; c.fillRect(570, -290, 170, 170); c.restore(); const spot = curve([[590, -200], [604, -252], [650, -276], [700, -252], [716, -196], [700, -140], [650, -126], [606, -146]], true, 8); fur(c, R, spot, 520, 26, () => Math.PI * .72, (x, y) => .98 - y * .3); }
	/* far paw under the chin */
	const paw = curve([[842, -112], [900, -128], [968, -124], [1004, -104], [1000, -82], [950, -74], [870, -78]], true, 8); coat(c, R, paw, -128, -70, 320, () => .1, 16); for (const y of [-112, -100, -89]) line(c, '#3a3640', 4, 1000, y, 1008, y + 1, 1012, y + 4);
	/* the head: far ear, skull, near ear */
	const ear = (x, y, r) => { const e = curve([[x - r, y + r * .5], [x - r * .8, y - r * .5], [x, y - r], [x + r * .8, y - r * .4], [x + r * .9, y + r * .6]], true, 8); coat(c, R, e, y - r, y + r, 120, () => -Math.PI / 2, 10); c.fillStyle = 'rgba(92,84,104,.5)'; c.beginPath(); c.ellipse(x + 1, y + r * .12, r * .46, r * .52, 0, 0, TAU); c.fill(); };
	ear(822, -290, 19); const head = curve(HEAD, true); c.save(); c.shadowColor = 'rgba(20,26,54,.45)'; c.shadowBlur = 14 * s; c.shadowOffsetY = 5 * s; trace(c, head); c.fillStyle = '#e9edf0'; c.fill(); c.restore(); coat(c, R, head, -304, -116, 2300, (x, y) => Math.PI * (1.02 - (x - 700) * .0004) + (y + 210) * -.003, 17); ear(752, -286, 25);
	c.save(); trace(c, head); c.clip(); let g = c.createRadialGradient(925, -168, 6, 915, -172, 78); g.addColorStop(0, 'rgba(255,255,250,.5)'); g.addColorStop(1, 'rgba(255,255,250,0)'); c.fillStyle = g; c.fillRect(820, -260, 180, 160); g = c.createRadialGradient(842, -214, 4, 842, -214, 40); g.addColorStop(0, 'rgba(96,112,142,.38)'); g.addColorStop(1, 'rgba(96,112,142,0)'); c.fillStyle = g; c.fillRect(790, -260, 110, 100); c.restore();
	line(c, '#2c2a34', 5.4, 826, -212, 842, -198, 862, -206); for (const [x, y, a] of [[834, -205, 2.0], [845, -202, 1.6], [856, -204, 1.2]]) line(c, '#2c2a34', 2.8, x, y, x + Math.cos(a) * 9, y + Math.sin(a) * 9); line(c, 'rgba(110,126,154,.6)', 3, 822, -238, 842, -246, 860, -236);
	c.fillStyle = '#26232c'; c.beginPath(); c.moveTo(948, -212); c.quadraticCurveTo(972, -212, 981, -196); c.quadraticCurveTo(980, -180, 966, -176); c.quadraticCurveTo(948, -184, 944, -200); c.fill(); c.fillStyle = 'rgba(200,214,240,.55)'; c.beginPath(); c.ellipse(960, -205, 9, 3.4, .25, 0, TAU); c.fill(); line(c, '#4a4652', 3.6, 964, -176, 956, -158, 926, -160); line(c, '#4a4652', 3.4, 926, -160, 898, -148, 880, -168); line(c, 'rgba(110,126,154,.55)', 2.6, 874, -174, 878, -168, 886, -166);
	/* the scarf */
	const scarf = curve([[672, -304], [706, -312], [742, -290], [762, -230], [764, -160], [748, -104], [712, -90], [690, -102], [708, -160], [706, -230], [690, -276]], true, 10); c.save(); c.shadowColor = 'rgba(20,20,44,.5)'; c.shadowBlur = 12 * s; trace(c, scarf); c.fillStyle = '#3a3442'; c.fill(); c.restore(); plaid(c, scarf, '#47404f', 'rgba(22,20,34,.5)', 'rgba(226,190,140,.75)', 30, .3, [720, -200]); c.save(); trace(c, scarf); c.clip(); for (const x of [700, 722, 744]) line(c, 'rgba(12,10,22,.4)', 6, x - 14, -300, x + 12, -210, x - 6, -96); c.restore();
	const tail = curve([[700, -112], [742, -118], [752, -60], [762, 10], [752, 40], [716, 44], [706, 0], [704, -60]], true, 8); plaid(c, tail, '#47404f', 'rgba(22,20,34,.5)', 'rgba(226,190,140,.75)', 30, .08, [724, -40]); for (let x = 716; x < 754; x += 6) line(c, '#5d5464', 3, x, 38, x + 1, 50, x + R(-3, 3), 60); c.restore();
}
/* the same eye, open */
function eye(c, s) { c.save(); c.scale(s, s); c.translate(24, 24); const g = c.createRadialGradient(0, 0, 6, 0, 0, 24); g.addColorStop(0, '#e2e7ec'); g.addColorStop(.7, '#e2e7ec'); g.addColorStop(1, 'rgba(226,231,236,0)'); c.fillStyle = g; c.fillRect(-24, -24, 48, 48); c.fillStyle = '#211d26'; c.beginPath(); c.ellipse(0, 0, 11, 10, 0, 0, TAU); c.fill(); c.fillStyle = '#5a3c26'; c.beginPath(); c.arc(1, 1, 6.4, 0, TAU); c.fill(); c.fillStyle = '#120e14'; c.beginPath(); c.arc(1, 1, 3.8, 0, TAU); c.fill(); c.fillStyle = '#fff'; c.beginPath(); c.arc(4, -3.4, 2.6, 0, TAU); c.fill(); line(c, '#2c2a34', 4, -15, -3, 0, -14, 15, -2); c.restore(); }

/* ---------- in front: the box with the lantern, a flask, a cup and a book */
function table(c, s) {
	const R = dice(51); c.save(); c.scale(s, s); c.translate(-740, 150);
	const plank = (p, col) => { trace(c, p); c.fillStyle = col; c.fill(); c.save(); c.clip(); const [a, b, , d] = p; for (let i = 0; i < 46; i++) { const t = R(), x = a[0] + (d[0] - a[0]) * t, y = a[1] + (d[1] - a[1]) * t, r = R(.75), e = r + R(.1, .35); line(c, `rgba(${R() < .6 ? '52,28,14' : '236,188,128'},${R(.12, .4)})`, R(1, 2.6), x + (b[0] - a[0]) * r, y + (b[1] - a[1]) * r, x + (b[0] - a[0]) * e, y + (b[1] - a[1]) * e + R(-2, 2)); } c.restore(); };
	for (let i = 0; i < 4; i++) { const a = i / 4, b = (i + .94) / 4, y = 120, h = 46; plank([[790 - 34 * a, y + h * a], [1150 + 30 * a, y + h * a], [1150 + 30 * b, y + h * b], [790 - 34 * b, y + h * b]], ['#9a6a40', '#a87648', '#94643c', '#a06e42'][i]); }
	for (let i = 0; i < 3; i++) plank([[758, 168 + i * 42], [1180, 168 + i * 42], [1180, 206 + i * 42], [758, 206 + i * 42]], ['#6f4a2c', '#644226', '#5a3a22'][i]); for (const x of [766, 1146]) plank([[x, 166], [x + 28, 166], [x + 28, 292], [x, 292]], '#7a5232'); c.fillStyle = 'rgba(24,12,6,.7)'; for (const y of [207, 249]) c.fillRect(758, y, 422, 4); c.fillStyle = '#c0b4a0'; for (const x of [780, 1160]) for (const y of [186, 228, 270]) { c.beginPath(); c.arc(x, y, 3, 0, TAU); c.fill(); }
	const shade = (x, y, w) => { const g = c.createRadialGradient(x, y, 2, x, y, w); g.addColorStop(0, 'rgba(24,12,8,.6)'); g.addColorStop(1, 'rgba(24,12,8,0)'); c.save(); c.translate(0, y * .74); c.scale(1, .26); c.fillStyle = g; c.fillRect(x - w, y - w, w * 2, w * 2); c.restore(); };
	const steel = (x, y, w, h, r) => { c.fillStyle = across(c, x, x + w, '#5a6068', '#d7dde3', '#8b939d', '#eef2f5', '#9aa2ab', '#4a5058'); c.beginPath(); c.roundRect(x, y, w, h, r); c.fill(); };
	/* book */
	shade(1112, 152, 60); trace(c, [[1050, 146], [1130, 138], [1166, 154], [1080, 166]]); c.fillStyle = '#a85a2c'; c.fill(); trace(c, [[1050, 146], [1080, 166], [1080, 180], [1050, 160]]); c.fillStyle = '#713a1c'; c.fill(); trace(c, [[1080, 167], [1166, 155], [1166, 167], [1080, 179]]); c.fillStyle = '#eadcc0'; c.fill(); for (let i = 0; i < 4; i++) line(c, 'rgba(120,96,66,.6)', 1, 1082, 169 + i * 2.8, 1165, 157 + i * 2.8); line(c, '#713a1c', 3, 1080, 180, 1166, 168); line(c, 'rgba(255,214,150,.6)', 1.6, 1064, 147, 1130, 141);
	/* flask and cup */
	shade(872, 150, 46); steel(842, 48, 60, 104, 12); steel(850, 30, 44, 24, 8); steel(862, 20, 20, 13, 5); c.fillStyle = 'rgba(40,44,54,.5)'; c.fillRect(842, 62, 60, 3); c.fillRect(842, 134, 60, 3); c.strokeStyle = '#a9b1ba'; c.lineWidth = 6; c.beginPath(); c.moveTo(844, 66); c.bezierCurveTo(816, 66, 816, 116, 844, 118); c.stroke(); shade(812, 164, 34); steel(790, 118, 42, 46, 6); c.fillStyle = '#3b2a20'; c.beginPath(); c.ellipse(811, 120, 19, 5, 0, 0, TAU); c.fill(); c.strokeStyle = '#dfe5ea'; c.lineWidth = 2.6; c.stroke();
	/* lantern: foot, tank, glass, cap, guard wires, handle */
	const x = 986; shade(x, 154, 76); const iron = (a, y, w, h, r) => { c.fillStyle = across(c, x - w, x + w, '#241d1c', '#7c6a5c', '#4c403a', '#8f7a68', '#241d1c'); c.beginPath(); c.roundRect(x - w, y, w * 2, h, r); c.fill(); }; c.strokeStyle = '#4c403a'; c.lineWidth = 4.4; c.beginPath(); c.moveTo(x - 50, 24); c.bezierCurveTo(x - 66, -110, x + 66, -110, x + 50, 24); c.stroke();
	iron(0, 138, 50, 16, 7); iron(0, 112, 44, 30, 10); iron(0, 100, 24, 14, 4); const glass = curve([[x - 22, 100], [x - 40, 62], [x - 30, 18], [x - 18, 2], [x + 18, 2], [x + 30, 18], [x + 40, 62], [x + 22, 100]], false, 8); trace(c, glass); c.fillStyle = across(c, x - 40, x + 40, 'rgba(255,214,150,.55)', 'rgba(255,190,110,.22)', 'rgba(255,214,150,.5)'); c.fill(); c.strokeStyle = 'rgba(255,240,214,.55)'; c.lineWidth = 2; c.stroke(); line(c, 'rgba(255,255,255,.7)', 3, x - 28, 74, x - 33, 50, x - 23, 24);
	iron(0, -8, 27, 13, 4); iron(0, -26, 18, 20, 5); iron(0, -36, 25, 11, 4); iron(0, -46, 8, 11, 3); c.strokeStyle = '#5d4e44'; c.lineWidth = 5; for (const k of [-1, 1]) { c.beginPath(); c.moveTo(x + k * 44, 126); c.bezierCurveTo(x + k * 58, 80, x + k * 54, 0, x + k * 22, -18); c.stroke(); } c.lineWidth = 2.6; for (const y of [40, 74]) { c.beginPath(); c.ellipse(x, y, 45, 9, 0, 0, Math.PI); c.stroke(); } c.restore();
}
/* very near, out of focus: grass and leaves at the lower edge */
function near(c, W, H, L) { const R = dice(90), u = L.u; c.filter = `blur(${3.2 * u * (c.getTransform().a || 1)}px)`; for (const [x0, x1, h, n] of L.near) for (let i = 0; i < n; i++) { const x = R(x0, x1) * W, a = -Math.PI / 2 + R(-.7, .7), l = h * R(.5, 1.1) * u; blade(c, ink(mix([16, 34, 20], [84, 118, 50], Math.pow(R(), 2))), x, H + 26 * u, a, l, l * R(.05, .15), R(.2) * l); } c.filter = 'none'; }
return { sky, morning, clouds, far, field, tree, leaves, ground, bed, bear, eye, table, near, dice, clamp };
})();
