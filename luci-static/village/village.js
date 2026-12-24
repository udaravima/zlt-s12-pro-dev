/* Village, the fourth look: a rope bed under a tree, a polar bear asleep on it, and the village behind the field. paint.js paints
 * the sheets once; here the graphics chip lights and moves them. By night there is a moon, a lantern and fireflies, by day it is early morning.
 * On the sign-in page the scene fills the window, on all other pages it is a strip at the top.
 * It costs nothing at rest: some seconds after the last touch the wind dies down and nothing is drawn. No library, nothing is downloaded. */
'use strict';
(() => {
const P = window.PAINT, cv = document.createElement('canvas'), gl = P && cv.getContext('webgl2', { alpha: false, antialias: false, powerPreference: 'low-power' }); if (!gl) return;
const { dice, clamp } = P, root = document.documentElement, signin = document.querySelector('.signin'), strip = !signin; cv.id = 'forest'; document.body.prepend(cv);       // the name the Black Forest styles know; they place it
/* what a person can choose; kept in the browser */
const LISTS = { quality: ['auto', 'full', 'light', 'picture'], flies: ['on', 'off'] }, opt = { quality: 'auto', flies: 'on' };
const store = (k, v) => { try { if (v === undefined) return localStorage.getItem('polarbear.village.' + k); localStorage.setItem('polarbear.village.' + k, v); } catch (e) { /* private window: not kept */ } return null; };
for (const k in opt) { const v = store(k); if (LISTS[k].includes(v)) opt[k] = v; }
const info = gl.getExtension('WEBGL_debug_renderer_info'), noChip = /swiftshader|llvmpipe|software/i.test(info ? gl.getParameter(info.UNMASKED_RENDERER_WEBGL) : '');
const calm = noChip || matchMedia('(prefers-reduced-motion: reduce)').matches, M = strip ? 16 : 40, AWAKE = strip ? 4000 : 20000;      // milliseconds of wind after a touch
const weak = (navigator.hardwareConcurrency || 8) < 4 || (navigator.deviceMemory || 8) < 4; let slowed = false;
const level = () => noChip ? 'picture' : opt.quality !== 'auto' ? opt.quality : weak || slowed ? 'light' : 'full'; let still = calm || level() === 'picture', day = root.getAttribute('data-darkmode') !== 'true';
const began = performance.now(), sh = (t, s) => { const o = gl.createShader(t); gl.shaderSource(o, '#version 300 es\nprecision highp float;\n' + s); gl.compileShader(o); if (!gl.getShaderParameter(o, gl.COMPILE_STATUS)) throw Error(gl.getShaderInfoLog(o)); return o; };
const program = (v, f) => { const p = gl.createProgram(); gl.attachShader(p, sh(gl.VERTEX_SHADER, v)); gl.attachShader(p, sh(gl.FRAGMENT_SHADER, f)); gl.linkProgram(p); const u = {}; for (let i = 0; i < gl.getProgramParameter(p, gl.ACTIVE_UNIFORMS); i++) { const n = gl.getActiveUniform(p, i).name; u[n] = gl.getUniformLocation(p, n); } return { p, u }; };

/* light: what the moon gives (amb) and what the lantern gives (lamp: place, reach, strength). The paint's own bright and dark tell where it bulges. */
const LIGHT = `uniform sampler2D tex; uniform vec2 texel; uniform vec4 lamp; uniform vec3 amb; uniform float relief, warm, reach;
	float lum(vec2 q) { return dot(texture(tex, q).rgb, vec3(.3, .6, .1)); }
	vec3 lit(vec4 a, vec2 q, vec2 pos) {
		vec2 to = lamp.xy - pos; float d = length(to) / (lamp.z * reach), fall = lamp.w * warm * (1. / (1. + 7. * d * d)) * smoothstep(1.9, .3, d); vec2 g = vec2(0.);
		if (relief > 0.) g = vec2(lum(q + vec2(texel.x * 1.5, 0.)) - lum(q - vec2(texel.x * 1.5, 0.)), lum(q + vec2(0., texel.y * 1.5)) - lum(q - vec2(0., texel.y * 1.5))) * relief;
		float side = clamp(1. - dot(g, normalize(to + .01)) * 2.4, .25, 2.2), sky = clamp(1. + dot(g, vec2(.25, .97)) * 1.2, .5, 1.9);
		return a.rgb * (amb * sky + vec3(1.9, 1.05, .40) * fall * side); }`;
const sheet = program(`in vec2 at; uniform vec4 box; uniform vec2 res; out vec2 uv, pos; void main() { uv = at; pos = box.xy + at * box.zw; gl_Position = vec4(pos / res * vec2(2., -2.) + vec2(-1., 1.), 0., 1.); }`,
	LIGHT + `in vec2 uv, pos; out vec4 o; uniform float t, sway, breath, rest, scroll, span, alpha;
	void main() { vec2 q = vec2(uv.x * span + scroll, uv.y);
		if (sway > 0.) q.x += sway * texel.x * (sin(t * 1.15 + pos.x * .017 + pos.y * .03) + .5 * sin(t * 2.6 + pos.x * .06));
		if (breath != 0. && q.y < rest) q.y = rest - (rest - q.y) / (1. + breath * smoothstep(.10, .40, uv.x) * smoothstep(.70, .52, uv.x));
		vec4 a = texture(tex, q) * alpha; o = vec4(lit(a, q, pos), a.a); }`);
const leaf = program(`in vec2 at; in vec4 where; in vec4 how; uniform vec2 res, shift; uniform float t, gust; out vec2 uv, pos; out float dim;
	void main() { float a = where.w + (sin(t * 1.5 + how.x) + .55 * sin(t * 3.4 + how.x * 2.3)) * (.07 + .30 * gust) * how.w + gust * .35 * how.w; vec2 p = vec2((at.x - .5), at.y - .06) * where.z; p = vec2(p.x * cos(a) - p.y * sin(a), p.x * sin(a) + p.y * cos(a));
		pos = where.xy + shift + p + vec2(sin(t * .9 + how.x * .2) * 2.5, 0.) * how.w; uv = vec2((at.x + how.y) / 4., at.y); dim = how.z; gl_Position = vec4(pos / res * vec2(2., -2.) + vec2(-1., 1.), 0., 1.); }`,
	LIGHT + `in vec2 uv, pos; in float dim; out vec4 o; void main() { vec4 a = texture(tex, uv); if (a.a < .02) discard; o = vec4(lit(a, uv, pos) * dim, a.a); }`);
const glow = program(`in vec2 at; in vec4 where; in vec4 col; in float kind; uniform vec2 res; out vec2 q; out vec4 c; flat out float k; void main() { q = at * 2. - 1.; c = col; k = kind; gl_Position = vec4((where.xy + (at - .5) * where.zw) / res * vec2(2., -2.) + vec2(-1., 1.), 0., 1.); }`,
	`in vec2 q; in vec4 c; flat in float k; out vec4 o; void main() { float d = length(q), a;
		if (k > 3.5) { float x = abs(q.x), y = q.y - .1 + (c.r * .55) * x * (1.4 - x) - .12 * c.r; a = smoothstep(.17 - .10 * x, .04, abs(y)) * smoothstep(1., .85, x) * c.a; o = vec4(vec3(.24, .24, .34) * a, a); return; }
		if (k < .5) a = pow(max(0., 1. - d), 2.2); else if (k < 1.5) a = smoothstep(.24, .05, d) + pow(max(0., 1. - d), 2.8) * .5;
		else if (k < 2.5) { vec2 e = smoothstep(vec2(1.), vec2(.86), abs(q)); a = e.x * e.y * (.72 + .28 * q.y); }
		else { float w = mix(.95, .12, smoothstep(.55, -1., q.y)) * smoothstep(1.02, .55, q.y); a = smoothstep(w, w * .25, abs(q.x)) * smoothstep(-1., -.6, q.y); }
		vec3 rgb = c.rgb; if (k > .5 && k < 1.5) rgb = mix(rgb, vec3(1., 1., .8), smoothstep(.24, .05, d)); if (k > 2.5) rgb = mix(rgb, vec3(1., .95, .74), smoothstep(.9, .2, abs(q.x) * 1.5 + abs(q.y - .35)));
		o = vec4(rgb * a * c.a, 0.); }`);
const corner = gl.createBuffer(); gl.bindBuffer(gl.ARRAY_BUFFER, corner); gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([0, 0, 1, 0, 0, 1, 1, 1]), gl.STATIC_DRAW);
const use = (g, buf, stride, ...f) => { gl.useProgram(g.p); gl.bindBuffer(gl.ARRAY_BUFFER, corner); let a = gl.getAttribLocation(g.p, 'at'); gl.enableVertexAttribArray(a); gl.vertexAttribPointer(a, 2, gl.FLOAT, false, 0, 0); gl.vertexAttribDivisor(a, 0); if (buf) { gl.bindBuffer(gl.ARRAY_BUFFER, buf); for (const [n, s, o] of f) { a = gl.getAttribLocation(g.p, n); gl.enableVertexAttribArray(a); gl.vertexAttribPointer(a, s, gl.FLOAT, false, stride * 4, o * 4); gl.vertexAttribDivisor(a, 1); } } };
gl.enable(gl.BLEND); gl.pixelStorei(gl.UNPACK_PREMULTIPLY_ALPHA_WEBGL, true);

/* ---------- where things stand */
let W, H, K, L, S = {}, bright = [], windows = [], seats = 0, leafBuf = gl.createBuffer(), glowBuf = gl.createBuffer(), longest = 0;
function layout() {
	W = cv.clientWidth; H = cv.clientHeight; K = level() === 'light' ? Math.min(devicePixelRatio || 1, 1) : Math.min(devicePixelRatio || 1, W * H > 2.2e6 ? 1 : 1.5);
	const put = (o, right, by, s) => ({ ...o, bed: [W * right - 1000 * s, by, s], ground: by - 118 * s }), tall = W <= 860 && H > W;
	if (strip) { const u = H / 330, s = Math.min(H * 1.28, W * .60) / 1000, small = W <= 860; L = put({ u, hz: H * (small ? .52 : .37), moon: [W * (small ? .52 : .47), H * .16, 20 * u], milky: [W * .66, H * .10], tilt: .30, band: 420 * u, sun: [W * .56, H * (small ? .48 : .33)], tree: [W * (small ? 1.02 : .985), H * (small ? .95 : .82)], canopy: H * 1.02, village: small ? [.05, .22, .33, .44, .66, .54] : [.30, .38, .47, .56, .70, .43], near: [], leaf: 32 * u }, small ? .93 : .915, H * (small ? .85 : .62), s); }
	else if (!tall) { const u = clamp(Math.min(W / 1440, H / 900), .42, 2), s = Math.min(W * .42, H * .72) / 1000; L = put({ u, hz: H * .555, moon: [W * .435, H * .30, 31 * u], milky: [W * .64, H * .20], tilt: .60, band: 560 * u, sun: [W * .495, H * .50], tree: [W * .975, H * .62], canopy: H * .64, village: [.37, .445, .585, .665, .765, .515], near: [[-.02, .36, 120, 100], [.36, .60, 60, 40]], leaf: 46 * u }, .905, H * .785, s); }
	else { const u = clamp(W / 620, .5, 1.4), form = signin.querySelector('form').getBoundingClientRect().top - cv.getBoundingClientRect().top, s = Math.min(W * .77, H * .42, form * .86) / 1000, by = Math.max(H * .28, Math.min(H * .475, form - 105 * s)); L = put({ u, hz: by * .705, moon: [W * .20, by * .41, 25 * u], milky: [W * .46, by * .27], tilt: .72, band: 400 * u, sun: [W * .20, by * .63], tree: [W * 1.03, by * .84], canopy: by * .84, village: [.10, .30, .50, .66, .85, .405], near: [], leaf: 36 * u }, .845, by, s); }
}
function sheetOf(name, x, y, w, h, paint, scale = K) {
	const c = new OffscreenCanvas(Math.max(1, Math.round(w * scale)), Math.max(1, Math.round(h * scale))), g = c.getContext('2d'); g.scale(scale, scale); g.lineJoin = 'round'; const out = paint(g);
	const o = S[name] = S[name] || { tex: gl.createTexture() }; Object.assign(o, { x, y, w, h, cw: c.width, ch: c.height }); gl.bindTexture(gl.TEXTURE_2D, o.tex); gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, c); gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR); gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, /^cloud/.test(name) ? gl.REPEAT : gl.CLAMP_TO_EDGE); gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE); return out;
}
const whole = (name, f) => sheetOf(name, -M, -M, W + 2 * M, H + 2 * M, c => { c.translate(M, M); return f(c, W, H, L); });
/* the sky and its clouds, for the time of day */
function above() {
	const u = L.u, cw = Math.max(W * 1.6, 900 * u), hz = L.hz, ink = day ? [['#fff3dd', '#f2c6a6', '#a7aecb'], ['#ffffff', '#ffe2c4', '#c9bccb']] : [['#a9bdf0', '#5470b6', '#22356f'], ['#d3defb', '#7a93d2', '#33488a']], haze = day ? '255,214,170' : '70,104,180', k = Math.min(K, 1);
	bright = whole('sky', day ? P.morning : P.sky);
	sheetOf('cloudA', -M, 0, cw, hz + 20 * u, c => P.clouds(c, cw, hz + 20 * u, { seed: 4, u, haze, base: hz + 6 * u, fade: 90 * u, from: [-.15, -.8], ink: ink[0], heaps: [[.04, 190 * u, 150 * u], [.16, 230 * u, 165 * u], [.30, 220 * u, 105 * u], [.45, 260 * u, 235 * u], [.61, 250 * u, 150 * u], [.77, 230 * u, 150 * u], [.91, 210 * u, 200 * u]] }), k);
	sheetOf('cloudB', -M, 0, cw, hz, c => P.clouds(c, cw, hz, { seed: 9, u, haze, base: hz * .86, fade: 30 * u, from: [-.1, -.8], ink: ink[1], heaps: [[.12, 120 * u, 44 * u], [.40, 150 * u, 60 * u], [.71, 110 * u, 38 * u]] }), k);
}
const breathe = () => new Promise(r => setTimeout(r));
let order = 0;
async function paint() {      // in steps, so that the page can be used meanwhile
	const mine = ++order, [bx, by, s] = L.bed, u = L.u; let at, dusk;
	const steps = [() => { dusk = day; above(); }, () => { windows = whole('far', P.far); }, () => whole('field', P.field), () => whole('ground', P.ground), () => { at = whole('tree', P.tree); },
		() => sheetOf('bed', bx - 60 * s, by - 200 * s, 1140 * s, 620 * s, c => { c.translate(-bx + 60 * s, -by + 200 * s); P.bed(c, L); }), () => sheetOf('bear', bx - 60 * s, by - 360 * s, 1140 * s, 510 * s, c => P.bear(c, s)),
		() => { sheetOf('eye', bx + 820 * s, by - 230 * s, 48 * s, 48 * s, c => P.eye(c, s)); sheetOf('table', bx + 740 * s, by - 150 * s, 450 * s, 450 * s, c => P.table(c, s)); if (L.near.length) whole('near', P.near); sheetOf('leaves', 0, 0, 4 * 96, 96, c => P.leaves(c, 96), 1.5); }];
	for (const f of steps) { const t = performance.now(); f(); longest = Math.max(longest, Math.round(performance.now() - t)); await breathe(); if (mine !== order) return false; }
	if (dusk !== day) above();
	const R = dice(71), few = level() === 'light' ? .6 : 1, list = at.map(([x, y, k]) => [x, y, L.leaf * R(.62, 1.25), R(-.75, .75), R(40), Math.floor(k * 4), R(.55, 1.15), 1]).filter(l => R() < few && !(strip && l[0] < bx + 1060 * s && l[0] > bx - 60 * s && l[1] + l[2] > by - 335 * s)).sort((a, b) => a[6] - b[6]); seats = list.length; S.seats = list;
	gl.bindBuffer(gl.ARRAY_BUFFER, leafBuf); gl.bufferData(gl.ARRAY_BUFFER, new Float32Array(list.flat().concat(new Array(8 * 40).fill(0))), gl.DYNAMIC_DRAW);
	const Q = dice(15); lights = windows.map(r => ({ r, on: +!day, now: +!day, warm: Q(.75, 1.1), next: Q(30, 160) })); fallen = []; hatch(); return true;
}
function hatch() {
	const Q = dice(16), [bx, by, s] = L.bed, many = day || opt.flies === 'off' || level() === 'picture' ? 0 : Math.round(clamp(W / 26, 18, 46) * (strip ? .4 : 1) * (level() === 'light' ? .6 : 1));
	flies = Array.from({ length: many }, () => { const home = Q() < .6 ? [Q(.02, .98) * W, L.hz + Q(.1, 1) * (L.ground - L.hz + 60 * L.u)] : [bx + Q(-250, 1050) * s, by + Q(-420, 200) * s]; return { home, at: home.slice(), v: [0, 0], p: [Q(6.28), Q(6.28), Q(6.28)], f: [Q(.4, 1), Q(.4, 1), Q(.8, 1.6)], keen: Q() < .5, size: (home[1] - L.hz) / (H - L.hz) }; });
}

/* ---------- what moves */
let clock = 0, wind = 0, gust = 0, awake = false, before = 0, touched = began, mouse = null, look = [0, 0], lamp = { on: +!day, now: +!day }, lids = 0, opened = -99, lights = [], flies = [], fallen = [], star = null, drawn = 0, ready = false, slow = 0;
const wake = () => { touched = performance.now(); if (ready && !awake && !still) { awake = true; before = 0; requestAnimationFrame(frame); } };
function step(dt) {
	const idle = performance.now() - touched; wind = idle < AWAKE ? wind + (1 - wind) * Math.min(1, dt * 2) : Math.max(0, wind - dt * (strip ? .7 : .35)); clock += dt * wind; gust *= Math.exp(-dt * .9);
	const e = Math.min(1, dt * 3.5), to = mouse ? [mouse[0] / W - .5, mouse[1] / H - .5] : [0, 0]; look = look.map((v, i) => v + (to[i] - v) * e); lamp.now += (lamp.on - lamp.now) * Math.min(1, dt * 5); lids += ((clock - opened < 3.2 ? 1 : 0) - lids) * Math.min(1, dt * 7);
	for (const l of lights) { l.now += (l.on - l.now) * Math.min(1, dt * 6); if (!day && clock > l.next) { l.on = l.on ? 0 : 1; l.next = clock + (l.on ? 60 + 120 * Math.random() : 15 + 30 * Math.random()); } }
	for (const f of flies) { const near = mouse && f.keen && Math.hypot(mouse[0] - f.at[0], mouse[1] - f.at[1]) < 260 * L.u, goal = near ? [mouse[0] + Math.cos(clock * f.f[0] * 1.4 + f.p[0]) * 46 * L.u, mouse[1] + Math.sin(clock * f.f[1] * 1.7 + f.p[1]) * 34 * L.u] : f.home; for (let k = 0; k < 2; k++) { f.v[k] += ((goal[k] - f.at[k]) * (near ? 1.3 : .25) + Math.sin(clock * f.f[k] + f.p[k]) * 34 * L.u - f.v[k] * 1.3) * dt * wind; f.at[k] += f.v[k] * dt * wind; } }
	for (const l of fallen) { l.age += dt; l.y += l.vy * dt; l.x += Math.sin(l.age * 2.2 + l.p) * 34 * L.u * dt - 8 * dt; if (l.y > l.floor) { l.y = l.floor; l.vy = 0; l.lie += dt; } } fallen = fallen.filter(l => l.lie < 9);
	if (star && (star.age += dt) > (star.birds ? 9 : 1.1)) star = null;
}
const move = d => [-look[0] * d * L.u, -look[1] * d * .55 * L.u];
function put(name, depth, amb, o = {}) {
	const s = S[name], u = sheet.u, [mx, my] = move(depth); gl.bindTexture(gl.TEXTURE_2D, s.tex); const w = o.span ? W + 2 * M : s.w;
	gl.uniform4f(u.box, s.x + mx, s.y + my, w, s.h); gl.uniform2f(u.texel, 1 / s.cw, 1 / s.ch); gl.uniform3f(u.amb, ...amb); gl.uniform1f(u.relief, o.relief || 0); gl.uniform1f(u.warm, o.warm || 0); gl.uniform1f(u.reach, o.reach || 1); gl.uniform1f(u.sway, o.sway || 0); gl.uniform1f(u.breath, o.breath || 0); gl.uniform1f(u.rest, o.rest || 0); gl.uniform1f(u.span, o.span || 1); gl.uniform1f(u.scroll, o.scroll || 0); gl.uniform1f(u.alpha, o.alpha === undefined ? 1 : o.alpha); gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
}
function draw() {
	drawn++; const [bx, by, s] = L.bed, u = L.u, [fx, fy] = move(16), flick = 1 + .07 * Math.sin(clock * 9.1) * Math.sin(clock * 5.3 + 1) + .05 * Math.sin(clock * 17.7 + 2), P0 = [bx + 986 * s + fx, by + 56 * s + fy], power = lamp.now * flick, dark = 1 + .16 * (1 - lamp.now);
	const amb = (r, g, b, m) => day ? m : [r * dark, g * dark, b * dark], common = g => { gl.uniform2f(g.u.res, W, H); gl.uniform1i(g.u.tex, 0); gl.uniform1f(g.u.t, clock); if (g.u.lamp) gl.uniform4f(g.u.lamp, ...P0, 620 * s, power); };
	gl.viewport(0, 0, cv.width, cv.height); gl.blendFunc(gl.ONE, gl.ONE_MINUS_SRC_ALPHA); use(sheet); common(sheet);
	const drift = clock * u / S.cloudA.w; put('sky', 2, [1, 1, 1]); shine([...bright.map(([x, y, r, c, i]) => [x + move(2)[0], y + move(2)[1], r * 8, r * 8, c[0] / 255, c[1] / 255, c[2] / 255, .55 * Math.pow(.5 + .5 * Math.sin(clock * (1.4 + i % 7 * .23) + i), 2), 0]), ...streak()]); use(sheet); common(sheet); gl.blendFunc(gl.ONE, gl.ONE_MINUS_SRC_ALPHA);
	put('cloudA', 4, day ? [1, 1, 1] : [.80, .86, 1], { span: (W + 2 * M) / S.cloudA.w, scroll: drift * 2.2 }); put('cloudB', 6, day ? [1, 1, 1] : [.86, .9, 1], { span: (W + 2 * M) / S.cloudB.w, scroll: .22 + drift * 5 });
	put('far', 7, amb(.50, .58, .82, [1.02, .94, .90])); shine(lights.flatMap(l => { const [x, y, w, h] = l.r, [mx, my] = move(7), c = [1, .68, .28]; return [[x + w / 2 + mx, y + h / 2 + my, w * 1.15, h * 1.15, ...c, l.now * l.warm, 2], [x + w / 2 + mx, y + h / 2 + my, 46 * u, 40 * u, 1, .55, .2, l.now * .34, 0]]; })); use(sheet); common(sheet); gl.blendFunc(gl.ONE, gl.ONE_MINUS_SRC_ALPHA);
	if (star && star.birds) birds();
	if (day) { const [x, y] = L.sun; shine([[x + move(7)[0], L.hz + 4 * L.u, 1500 * L.u, 170 * L.u, 1, .78, .50, .34, 0]]); use(sheet); common(sheet); gl.blendFunc(gl.ONE, gl.ONE_MINUS_SRC_ALPHA); }
	put('field', 9, amb(.40, .50, .62, [1.12, 1.04, .80]), { sway: 1.3 * K, warm: .6, relief: 1, reach: 1.5 }); put('ground', 14, amb(.38, .48, .62, [1.06, .98, .80]), { warm: 1.1, relief: 1.2, reach: 1.35 }); put('tree', 15, amb(.28, .34, .52, [.86, .78, .72]), { warm: 1.15, relief: 1.6, reach: 1.45 });
	put('bed', 16, amb(.36, .42, .60, [.98, .90, .84]), { warm: 1, relief: 1.1 }); put('bear', 16, amb(.50, .58, .82, [1.02, .97, .93]), { warm: .74, relief: .9, reach: 1.25, breath: .030 * Math.sin(clock * 1.25), rest: 300 / 510 }); if (lids > .01) put('eye', 16, amb(.50, .58, .82, [1.02, .97, .93]), { warm: .74, reach: 1.25, alpha: lids }); put('table', 16, amb(.32, .38, .55, [.95, .88, .82]), { warm: .85, relief: .8 });
	/* leaves on the tree and the ones that fall */
	use(leaf, leafBuf, 8, ['where', 4, 0], ['how', 4, 4]); common(leaf); const f = fallen.slice(-40); if (f.length) gl.bufferSubData(gl.ARRAY_BUFFER, seats * 32, new Float32Array(f.flatMap(l => [l.x, l.y, l.size * Math.min(1, (9 - l.lie)), l.a + l.age * l.spin * (l.lie ? 0 : 1), l.p, l.cell, 1, .2]))); gl.bindTexture(gl.TEXTURE_2D, S.leaves.tex); gl.uniform2f(leaf.u.shift, ...move(20)); gl.uniform1f(leaf.u.gust, gust); gl.uniform2f(leaf.u.texel, 1 / S.leaves.cw, 1 / S.leaves.ch); gl.uniform3f(leaf.u.amb, ...amb(.40, .52, .66, [1.06, 1.04, .80])); gl.uniform1f(leaf.u.relief, .5); gl.uniform1f(leaf.u.warm, strip ? .45 : 1.25); gl.uniform1f(leaf.u.reach, 1.9); gl.drawArraysInstanced(gl.TRIANGLE_STRIP, 0, 4, seats + f.length);
	/* lights in the air: lantern, breath in the cold, fireflies */
	const out = Math.max(0, Math.sin(clock * 1.25 + 2.2)), nose = [bx + 985 * s + fx, by - 172 * s + fy];
	shine([[P0[0], P0[1] - 2 * s, 900 * s, 760 * s, 1, .50, .16, .26 * power, 0], [P0[0], P0[1], 240 * s, 220 * s, 1, .62, .24, .55 * power, 0], [P0[0] + Math.sin(clock * 7) * 1.2 * s, P0[1] - 2 * s, 34 * s, (78 + 7 * Math.sin(clock * 11)) * s, 1, .60, .16, 1.0 * Math.min(1, power), 3],
		[nose[0] + (10 + 34 * out) * s, nose[1] - 10 * out * s, (40 + 80 * out) * s, (30 + 44 * out) * s, .62, .70, .9, (day ? 0 : .11) * out * wind, 0], ...flies.map(f => { const b = Math.pow(Math.max(0, Math.sin(clock * f.f[2] + f.p[2])), 2), z = (15 + 22 * f.size) * u; return [f.at[0] + move(12)[0], f.at[1] + move(12)[1], z, z, .74, .95, .30, (.08 + .92 * b) * (still ? .6 : Math.min(1, wind * 1.6)), 1]; })]);
	if (L.near.length) { use(sheet); common(sheet); gl.blendFunc(gl.ONE, gl.ONE_MINUS_SRC_ALPHA); put('near', 34, amb(.34, .42, .56, [.90, .86, .70]), { sway: 2.4 * K, warm: .8 }); }
}
/* by day the sky answers with a flight of birds: the same small quads, dark instead of glowing */
function birds() { const list = star.flock.map(([x, y, p]) => { const t = star.age, z = 15 * L.u; return [star.x + star.dir * (t * 95 + x) * L.u, star.y + (y - t * 9 + Math.sin(t * 1.3 + p) * 5) * L.u, z, z, Math.sin(t * 9 + p), 0, 0, Math.min(1, t * 2, (9 - t) * 1.5) * .72, 4]; }); shine(list, gl.ONE_MINUS_SRC_ALPHA); use(sheet); gl.blendFunc(gl.ONE, gl.ONE_MINUS_SRC_ALPHA); }
const streak = () => { if (!star || star.birds) return []; const p = star.age / 1.1, a = Math.sin(Math.PI * Math.min(1, p * 1.05)); return Array.from({ length: 90 }, (_, i) => { const b = p * 1.25 - i * .0035; return b < 0 ? null : [star.x + star.dx * b, star.y + star.dy * b, (11 - i * .09) * L.u, (11 - i * .09) * L.u, .85, .9, 1, a * .8 * Math.pow(1 - i / 90, 1.5), 0]; }).filter(Boolean); };
function shine(list, over = gl.ONE) { if (!list.length) return; gl.bindBuffer(gl.ARRAY_BUFFER, glowBuf); gl.bufferData(gl.ARRAY_BUFFER, new Float32Array(list.flat()), gl.DYNAMIC_DRAW); use(glow, glowBuf, 9, ['where', 4, 0], ['col', 4, 4], ['kind', 1, 8]); gl.uniform2f(glow.u.res, W, H); gl.blendFunc(gl.ONE, over); gl.drawArraysInstanced(gl.TRIANGLE_STRIP, 0, 4, list.length); }
function frame(now) {
	if (!awake) return; requestAnimationFrame(frame); if (before && now - before < (level() === 'light' ? 48 : 31)) return; const gap = before ? now - before : 33, dt = Math.min(.1, gap / 1000); before = now; step(dt); draw();
	if (opt.quality === 'auto' && !slowed && clock > 2 && gap < 1000 && (slow = slow * .95 + (gap - 33) * .05) > 22) { slowed = true; return start(); }      // too slow after all: fewer pixels, fewer leaves
	if (!wind && !star && gust < .01 && !fallen.length && Math.abs(lamp.on - lamp.now) < .01) awake = false;
}

/* ---------- touch: lantern, windows, bear, tree, sky */
const page = e => strip && e.clientY > H || e.target.closest && e.target.closest('form, a, button, summary, .forestbox, #topmenu, #links, #maincontent, footer, #modal_overlay, .demobar');
const at = e => { const r = cv.getBoundingClientRect(); return [e.clientX - r.left, e.clientY - r.top]; };
addEventListener('pointermove', e => { if (page(e)) return; mouse = at(e); wake(); }); document.addEventListener('pointerleave', () => { mouse = null; });
addEventListener('click', e => {
	if (page(e) || !ready) return; const [x, y] = at(e), [bx, by, s] = L.bed, X = (x - bx) / s, Y = (y - by) / s, near = lights.map(l => [Math.hypot(x - l.r[0] - l.r[2] / 2, y - l.r[1] - l.r[3] / 2), l]).sort((a, b) => a[0] - b[0])[0]; let what;
	if (X > 910 && X < 1065 && Y > -110 && Y < 160) { lamp.on = lamp.on ? 0 : 1; what = 'lantern'; }
	else if (X > 60 && X < 1000 && Y > -320 && Y < 110) { opened = clock; what = 'bear'; }
	else if (S.seats.some(l => Math.hypot(l[0] - x, l[1] + l[2] * .5 - y) < l[2] * .7) || x > L.tree[0] - .12 * L.canopy) { gust = 1; const near = S.seats.filter(l => Math.hypot(l[0] - x, l[1] - y) < 260 * L.u).sort(() => Math.random() - .5).slice(0, 7); for (const l of near) fallen.push({ x: l[0], y: l[1], size: l[2] * .8, a: l[3], p: l[4], cell: l[5], vy: (46 + 40 * Math.random()) * L.u, spin: Math.random() * 1.6 - .8, age: 0, lie: 0, floor: L.ground + (40 + 170 * Math.random()) * L.u }); what = 'tree'; }
	else if (near && near[0] < 26 * L.u) { near[1].on = near[1].on ? 0 : 1; what = 'window'; }
	else if (y < L.hz * .9 && day) { star = { birds: true, x, y, dir: x > W / 2 ? -1 : 1, age: 0, flock: Array.from({ length: 7 }, (_, i) => [-(i + 1 >> 1) * 21, (i % 2 ? 1 : -1) * (i + 1 >> 1) * 11, i * 1.7]) }; what = 'sky'; }
	else if (y < L.hz * .9) { star = { x, y, dx: (Math.random() < .5 ? -1 : 1) * 420 * L.u, dy: 190 * L.u, age: 0 }; what = 'sky'; }
	VILLAGE.last = what; wake(); if (still) { lamp.now = lamp.on; for (const l of lights) l.now = l.on; draw(); }
});
/* ---------- start, and again when the window, the quality or the time of day changes */
async function start() { awake = false; ready = false; still = calm || level() === 'picture'; slow = 0; layout(); if (!await paint()) return; ready = true; cv.width = Math.round(W * K); cv.height = Math.round(H * K); draw(); cv.classList.add('on'); if (!VILLAGE.startedIn) VILLAGE.startedIn = Math.round(performance.now() - began); wake(); }
let later; addEventListener('resize', () => { clearTimeout(later); later = setTimeout(() => { const w = cv.clientWidth, h = cv.clientHeight; if (w !== W || h !== H && (W > 860 || Math.abs(h - H) > 250 && document.activeElement.localName !== 'input')) start(); }, 200); });      // a phone's address bar and keyboard are no reason
new MutationObserver(() => { const d = root.getAttribute('data-darkmode') !== 'true'; if (d === day) return; day = d; lamp.on = lamp.now = +!day; star = null; if (!ready) return; above(); for (const l of lights) l.on = l.now = +!day; hatch(); draw(); wake(); }).observe(root, { attributes: true, attributeFilter: ['data-darkmode'] });
cv.addEventListener('webglcontextlost', () => { awake = ready = false; order++; cv.classList.remove('on'); });      // the page stays plain, in the right colours
window.VILLAGE = { opt, lamp, startedIn: 0, last: '', noChip, get longest() { return longest; }, get ready() { return ready; }, get day() { return day; }, get level() { return level(); }, get drawn() { return drawn; }, get awake() { return awake; }, get lights() { return lights; }, get flies() { return flies.length; }, get leaves() { return seats; }, get seats() { return S.seats; }, get fallen() { return fallen.length; }, get star() { return star; }, get L() { return L; }, get lids() { return lids; },
	set(k, v) { if (!LISTS[k] || !LISTS[k].includes(v)) return; opt[k] = v; store(k, v); if (k === 'quality') { slowed = false; start(); } else if (ready) { hatch(); draw(); wake(); } } };

/* the small box with the choices: beside day and night, or in the corner of the sign-in page */
const say = s => window._ ? _(s) : s, make = (tag, props, ...kids) => { const e = Object.assign(document.createElement(tag), props); e.append(...kids); return e; };
const WORDS = { quality: ['Quality', 'Automatic', 'Full', 'Light', 'Still picture'], flies: ['Fireflies', 'At night', 'None'] };
const drop = k => { const s = make('select', {}, ...LISTS[k].map((value, i) => make('option', { value, textContent: say(WORDS[k][i + 1]), selected: opt[k] === value }))); s.addEventListener('change', () => VILLAGE.set(k, s.value)); return make('label', {}, make('span', { textContent: say(WORDS[k][0]) }), s); };
const box = make('details', { className: 'forestbox' }, make('summary', { textContent: say('Village') }), make('div', {}, drop('quality'), drop('flies'), make('p', { textContent: say('Touch the bear, the lantern, the tree, a window or the sky.') })));
addEventListener('keydown', e => { if (e.key === 'Escape') box.open = false; }); document.addEventListener('click', e => { if (!box.contains(e.target)) box.open = false; });
const colours = document.querySelector('#daynight'); if (signin) signin.append(box); else if (colours) { const both = make('span', { className: 'looks' }); colours.replaceWith(both); both.append(colours, box); }
start();
})();
