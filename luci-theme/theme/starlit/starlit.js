/* Starlit, the fifth look: Black Forest's dots in a wide valley, under a sky that is made of dots too. By night the Milky Way,
 * by day a band of clouds in the early morning, in the same place. This file is only the sky, the colours and the planting;
 * ../blackforest/forest.js, loaded after it, draws the woods, the bear, the lantern and the fireflies, and asks for the sky here.
 *
 * Touch the sky: a ring runs through the dots, and a star falls (or, in the morning, a flock of birds flies up).
 * Nothing is downloaded, and nothing is drawn at rest. */
(function () {
'use strict';
/* ---- the workshop for the sky. It runs in the background (a web worker gets this function as text), so it uses nothing from outside.
 * Every dot is a direction, a colour with its strength, a size (below 0: a soft light) and a twinkle. 9 numbers each. */
function skyshop() {
const dice = seed => { const next = () => { seed = seed + 0x6D2B79F5 | 0; let v = Math.imul(seed ^ seed >>> 15, 1 | seed); v = v + Math.imul(v ^ v >>> 7, 61 | v) ^ v; return ((v ^ v >>> 14) >>> 0) / 4294967296; }; const R = (a = 0, b = 1) => a + (b - a) * next(); return { R, G: () => (next() + next() + next() - 1.5) * .82 }; };
const grid = new Float32Array(65536); { const { R } = dice(1609); for (let i = 0; i < 65536; i++) grid[i] = R(); }
const noise = (x, y) => { const i = Math.floor(x), j = Math.floor(y), f = x - i, g = y - j, u = f * f * (3 - 2 * f), v = g * g * (3 - 2 * g), at = (a, b) => grid[(b & 255) << 8 | a & 255]; return (at(i, j) * (1 - u) + at(i + 1, j) * u) * (1 - v) + (at(i, j + 1) * (1 - u) + at(i + 1, j + 1) * u) * v; };
const fbm = (x, y, n = 5) => { let s = 0, a = .5; for (let i = 0; i < n; i++) { s += a * noise(x, y); x = x * 2.03 + 17.1; y = y * 2.03 + 9.2; a *= .5; } return s; };
const dir = (az, el) => [Math.sin(az) * Math.cos(el), Math.sin(el), Math.cos(az) * Math.cos(el)], mix = (a, b, k) => a.map((v, i) => v + (b[i] - v) * k), cl = v => Math.min(1, Math.max(0, v)), step = (a, b, v) => { v = cl((v - a) / (b - a)); return v * v * (3 - 2 * v); };
/* strip: the band lies flatter and thinner. round: one can turn all the way round, so the sky goes round too. */
return function make({ strip, round, small, day }) {
	const { R, G } = dice(4711), out = [], put = (d, c, a, size, twinkle = 0) => { out.push(d[0], d[1], d[2], c[0], c[1], c[2], a, size, twinkle); }, soft = [], far = round ? 1.6 : 1, less = small ? .55 : 1;
	/* the band: a great circle. c is its middle, low over the woods; u leads along it, n across it. s and b are angles along and across. */
	const [az, el] = strip ? [.30, .10] : [.20, .24], tilt = strip ? 1.22 : .62, c = dir(az, el), up = [-Math.sin(az) * Math.sin(el), Math.cos(el), -Math.cos(az) * Math.sin(el)], left = [-Math.cos(az), 0, Math.sin(az)];
	const u = up.map((v, i) => v * Math.cos(tilt) + left[i] * Math.sin(tilt)), n = [c[1] * u[2] - c[2] * u[1], c[2] * u[0] - c[0] * u[2], c[0] * u[1] - c[1] * u[0]], thin = strip ? .42 : 1, end = round ? 3.4 : 1.7;
	const band = (s, b) => { const cb = Math.cos(b), sb = Math.sin(b), cs = Math.cos(s), ss = Math.sin(s); return c.map((v, i) => cb * (cs * v + ss * u[i]) + sb * n[i]); };
	/* a young moon: the lit side, and the dark side in the light of the earth. In the morning it is still there, pale */
	const moon = () => {
		const at = strip ? dir(-.18, .165) : dir(-.12, .50), r = strip ? .019 : .030, k = [-at[0] * at[1], 1 - at[1] * at[1], -at[2] * at[1]], l = Math.hypot(...k), U = k.map(v => v / l), V = [at[1] * U[2] - at[2] * U[1], at[2] * U[0] - at[0] * U[2], at[0] * U[1] - at[1] * U[0]];
		if (!day) put(at, [.62, .74, 1], .30, -(strip ? 60 : 150));
		for (let i = 0; i < 5200 * (small ? .5 : 1); i++) {
			const q = Math.sqrt(R()), a = R(0, 6.283), x = q * Math.cos(a), y = q * Math.sin(a), sun = x * .80 - y * .34 - Math.sqrt(1 - q * q) * .50, lit = cl(sun * 3.2) * (.55 + .9 * cl((fbm(x * 2.2 + 9, y * 2.2 + 9) - .25) * 2)), d = at.map((v, i) => v + (U[i] * y + V[i] * x) * r);
			if (day) { if (sun > 0) put(d, [1, 1, 1], .30 + .45 * lit, strip ? 1 : 1.35); } else put(d, sun > 0 ? [1, .96, .86] : [.42, .54, .86], (sun > 0 ? .25 + .75 * lit : .10) * (strip ? .5 : 1), strip ? 1 : 1.35);
		}
	};
	let first = 0;                                   // so many are always drawn: the soft lights
	if (!day) {
		const BLUE = [.26, .42, 1], VIOLET = [.60, .36, 1], ROSE = [1, .46, .74], CREAM = [1, .84, .72];
		const pick = () => { const s = R() < .42 / far ? G() * .55 : R(-.9, end), bulge = Math.exp(-s * s / .16), w = (.075 + .075 * bulge) * thin; return [s, G() * w * 1.5, bulge, w]; };
		const thick = (s, b, w) => {                 // clouds of stars, and the dark lane that splits them
			const f = 5 / Math.sqrt(thin), x = s * f + 40, y = b * f / thin * .8 + 40, lane = (b / thin - .012 - .05 * (fbm(s * 4 + 9, 3) - .5)) / (.020 + .030 * noise(s * 7, 60));
			return cl((fbm(x, y) - .27) * 3.1) * (1 - .90 * Math.exp(-lane * lane) * cl(.35 + fbm(x * 1.7, y * 1.7) * 1.5)) * Math.exp(-b * b / (w * w * 3.4)); };
		const tone = (s, b, bulge, w) => { const m = cl(1 - Math.abs(b) / (w * 1.5)), k = fbm(s * 6 + 90, b / thin * 6 + 90), v = mix(mix(BLUE, VIOLET, cl(m * 1.25)), ROSE, cl((k - .42) * 3.2) * .75 * m + bulge * .28 * m); return mix(v, CREAM, bulge * m * m * .75); };
		for (let i = 0; i < 420 * far;) { const [s, b, g, w] = pick(), B = b * .8, k = .25 + .75 * thick(s, B, w); if (R() > k) continue; i++; put(band(s, B), tone(s, B, g, w), .052 * k * (1 + .9 * g), -(strip ? 40 : 105) * R(.5, 1.5)); }
		first = out.length / 9;
		for (let left = 210000 * far * less * (strip ? .5 : 1), i = 0; left > 0 && i < 3e6; i++) { const [s, b, g, w] = pick(); if (R() > thick(s, b, w)) continue; left--; const v = Math.pow(R(), 2.4); put(band(s, b), mix(tone(s, b, g, w), [1, 1, 1], v * .5), .20 + .62 * v, .9 + v); }
		/* single stars: many weak ones, few bright ones with a halo */
		const HOT = [.68, .80, 1], WARM = [1, .82, .62], wide = round ? 3.1416 : 1.35;
		for (let i = (strip ? 1700 : 5200) * (round ? 2.3 : 1) * (small ? .6 : 1); i > 0; i--) {
			const d = dir(R(-wide, wide), Math.asin(R(0, strip ? .42 : .98))), m = Math.pow(R(), 13), col = mix(HOT, WARM, Math.pow(R(), 2)); put(d, col, .24 + .5 * Math.pow(R(), 2) + .3 * m, .9 + 1.5 * m + .5 * R(), .2 + R());
			if (m > .66) { const e = Math.pow((m - .66) / .34, 2), t = .2 + R(); put(d, mix(col, [1, 1, 1], .6), .95, 1.8 + 2.2 * e, t); put(d, col, .20 + .28 * e, -(7 + 26 * e), t); }
		}
	} else {
		/* the sun has just come over the woods, where the Milky Way was brightest */
		const sun = strip ? dir(.30, .055) : dir(.215, .125), side = Math.hypot(sun[0], sun[2]), V = [sun[2] / side, 0, -sun[0] / side], U = [-V[2] * sun[1], V[2] * sun[0] - V[0] * sun[2], V[0] * sun[1]], big = strip ? .45 : 1;
		for (const [size, a, col] of [[760, .34, [1, .80, .56]], [420, .40, [1, .87, .66]], [170, .65, [1, .95, .80]]]) put(sun, col, a, -size * big);
		const WHITE = [1, .985, .955], PEACH = [1, .80, .62], ROSE = [.97, .66, .62], MAUVE = [.60, .58, .76];
		const wide = w => w * thin, cloud = (s, b) => {      // heaps, broken into rows as high clouds are
			const f = 4.2 / Math.sqrt(thin), x = s * f + 12, y = b / thin * f * 1.5 + 70, bent = fbm(x * .7 + 5, y * .7, 3) * 2.2, rows = .5 + .5 * Math.sin(x * 5.5 + bent * 6 + y * 2.2), w = wide(.16 + .05 * Math.sin(s * 3 + 1));
			return cl((fbm(x, y) - .34 + .10 * (rows - .5)) * 3.6) * Math.exp(-b * b / (w * w * 1.7)); };
		const pick = () => [R(-.75, end), G() * wide(.25)], toSun = (s, b) => { const l = Math.hypot(s + .06, b) || 1; return [-(s + .06) / l * .035, -b / l * .035 * thin]; };
		const tone = (s, b, k) => { const [ds, db] = toSun(s, b), edge = cl(.5 + (k - cloud(s + ds, b + db)) * 1.7), near = Math.exp(-(s * s + b * b) / .28), lit = mix(WHITE, PEACH, cl(near * 1.15)), dim = mix(MAUVE, ROSE, cl(near * 1.3 + .1)); return mix(dim, lit, step(.18, .82, edge)); };
		for (let i = 0; i < 300 * far;) { const [s, b] = pick(), k = cloud(s, b); if (R() > k + .02) continue; i++; put(band(s, b), mix(tone(s, b, k), WHITE, .35), .10 * k, -(strip ? 34 : 80) * R(.5, 1.4)); }
		first = out.length / 9;
		for (let left = 170000 * far * less * (strip ? .5 : 1), i = 0; left > 0 && i < 3e6; i++) { const [s, b] = pick(), k = cloud(s, b); if (R() > k) continue; left--; put(band(s, b), tone(s, b, k), .45 + .5 * R(), 1 + .9 * Math.pow(R(), 2)); }
		for (let i = 0; i < 6500 * (small ? .6 : 1) * (strip ? .6 : 1); i++) { const r = (strip ? .017 : .034) * (R() < .8 ? Math.sqrt(R()) : 1 + Math.abs(G()) * .5), a = R(0, 6.283); put(sun.map((v, k) => v + (U[k] * Math.sin(a) + V[k] * Math.cos(a)) * r), [1, .985, .90], .85, 1.5); }
		/* the last stars, high up */
		for (let i = 0; i < (strip ? 40 : 170) * far; i++) put(dir(R(round ? -3.1416 : -1.35, round ? 3.1416 : 1.35), R(strip ? .15 : .36, strip ? .30 : 1.2)), [1, 1, 1], R(.25, .7), R(1, 1.9), .2 + R());
	}
	moon();
	const d = new Float32Array(out), all = d.length / 9, { R: Q } = dice(8);      // in random order, so that a weaker device draws the first part
	for (let i = all - 1; i > first; i--) { const j = first + Math.floor(Q(0, i - first + 1)); for (let e = 0; e < 9; e++) { const v = d[i * 9 + e]; d[i * 9 + e] = d[j * 9 + e]; d[j * 9 + e] = v; } }
	return { d, first };
};
}

const unit = v => { const l = Math.hypot(...v) || 1; return v.map(n => n / l); }, SHARE = { full: 1, medium: .65, light: .35, picture: .6 };
/* the air behind the dots, from above to the horizon, and the ground's own dark below it */
const AIR = { night: { top: [.016, .018, .075], mid: [.034, .042, .150], low: [.086, .130, .350], soil: [.022, .038, .095], near: [.006, .012, .026] }, day: { top: [.32, .49, .76], mid: [.62, .74, .90], low: [.98, .84, .72], soil: [.80, .76, .76], near: [.70, .74, .76] } };

function sky({ gl, cv, sh, dice, strip, small, still, changed }) {
	const program = (v, f) => { const p = gl.createProgram(); gl.attachShader(p, sh(gl.VERTEX_SHADER, v)); gl.attachShader(p, sh(gl.FRAGMENT_SHADER, f)); gl.linkProgram(p); return p; };
	const stars = program(`attribute vec3 d; attribute vec4 k; attribute vec2 z; uniform mat4 m; uniform vec3 cam; uniform vec4 lamp, ring; uniform float t, px, show, force, day; varying vec4 c; varying float soft;
		void main() { vec3 q = d; float a = acos(clamp(dot(q, ring.xyz), -1., 1.)), w = (a - ring.w) / (a > ring.w ? .025 : .13), hit = force * exp(-w * w), o = distance(q, lamp.xyz) / .13, near = lamp.w * exp(-o * o);
			q += normalize(q - ring.xyz * dot(q, ring.xyz) + 1e-5) * hit * .016; gl_Position = m * vec4(cam + q * 140., 1.); soft = z.x < 0. ? 1. : 0.;
			float twinkle = z.y > 0. ? .72 + .28 * sin(t * (1. + z.y * 1.6) + z.y * 40.) : 1.;
			c = vec4(mix(k.rgb, day > .5 ? vec3(1., .95, .78) : vec3(1., .90, .74), min(.8, hit * .7 + near * .35)), k.a * twinkle * (1. + hit * 2.6 + near * 1.9) * smoothstep(-.01, .09, q.y) * show);
			gl_PointSize = clamp(abs(z.x) * px * (1. + hit * .7 + near * .3), 1., soft > .5 ? 1000. : 40.); }`,
		`precision mediump float; varying vec4 c; varying float soft; void main() { float l = length(gl_PointCoord - .5) * 2.; if (l > 1.) discard; gl_FragColor = vec4(c.rgb, c.a * (soft > .5 ? pow(1. - l, 2.) : smoothstep(1., .55, l))); }`);
	const air = program(`attribute vec2 d; varying float y; void main() { y = d.y; gl_Position = vec4(d, 0., 1.); }`,
		`precision highp float; varying float y; uniform float hz; uniform vec3 top, mid, low, soil, near;
		void main() { float u = (y - hz) / (1. - hz), v = max(u, 0.); vec3 above = mix(low, mix(mid, top, smoothstep(.25, 1., v)), pow(smoothstep(0., .62, v), .75)), below = mix(soil, near, min(1., max(-u, 0.) * 4.));
			gl_FragColor = vec4(mix(below, above, smoothstep(-.10, .07, u)) + (fract(sin(dot(gl_FragCoord.xy, vec2(12.9898, 78.233))) * 43758.5453) - .5) / 200., 1.); }`);
	const U = {}, V = {}, A = {}; for (const n of ['m', 'cam', 'lamp', 'ring', 't', 'px', 'show', 'force', 'day']) U[n] = gl.getUniformLocation(stars, n); for (const n of ['hz', 'top', 'mid', 'low', 'soil', 'near']) V[n] = gl.getUniformLocation(air, n);
	for (const n of ['d', 'k', 'z']) A[n] = gl.getAttribLocation(stars, n); const flat = gl.getAttribLocation(air, 'd'), sheet = gl.createBuffer(), few = gl.createBuffer(); gl.bindBuffer(gl.ARRAY_BUFFER, sheet); gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1, -1, 3, -1, -1, 3]), gl.STATIC_DRAW);

	/* the two skies are made when they are needed first, and again when the view changes between the valley and the one tree */
	const skies = {}, luck = dice(Date.now() | 0).R; let worker = null, code = '', asked = '', shown = '', here = 0;
	function order(job, name) {
		if (asked === name) return; asked = name;
		const done = ({ d, first, name }) => {       // the answer carries its own name: two orders can be on their way
			if (asked === name) asked = ''; const key = name.split(' ')[0], s = skies[key] || (skies[key] = { buffer: gl.createBuffer() });
			Object.assign(s, { name, first, count: d.length / 9 }); gl.bindBuffer(gl.ARRAY_BUFFER, s.buffer); gl.bufferData(gl.ARRAY_BUFFER, d, gl.STATIC_DRAW); changed();
		};
		const byHand = () => { worker = null; setTimeout(() => done({ ...skyshop()(job), name })); };
		try {
			if (!code) code = URL.createObjectURL(new Blob([`const make = (${skyshop})(); onmessage = e => { const s = make(e.data.job); s.name = e.data.name; postMessage(s, [s.d.buffer]); };`], { type: 'text/javascript' }));
			worker = worker || new Worker(code); worker.onmessage = e => done(e.data); worker.onerror = byHand; worker.postMessage({ job, name });
		} catch (e) { byHand(); }                    // no workers here: then the page has to wait
	}
	const ring = { at: [0, 1, 0], r: 0, force: 0, age: 9, full: 1 }; let fall = null, flock = null;
	/* a star with its trail, and the birds: few dots, so they are placed here and not on the chip */
	const trail = () => { const { R } = dice(5), d = new Float32Array(170 * 9), go = 1 - Math.pow(1 - Math.min(1, fall.age), 1.6), end = Math.max(0, 1 - Math.max(0, fall.age - .8) / .9);
		for (let i = 0; i < 170; i++) { const v = i / 170, s = go - Math.pow(v, 1.3) * .55, p = unit(fall.from.map((a, k) => a + (fall.to[k] - a) * Math.max(0, s) + (R() - .5) * .012 * v)); d.set([...p, 1, .95 - .3 * v, .85 - .1 * v, (s > 0 || !i ? 1 : 0) * Math.pow(1 - v, 1.4) * end, i ? 2.6 - 1.4 * v : 4.5, 0], i * 9); } return d; };
	const DOTS = 17, birds = () => { const d = new Float32Array(flock.all.length * DOTS * 9), t = flock.age, seen = Math.min(1, t * 3) * Math.max(0, Math.min(1, (6 - t) / 1.6)), size = (strip ? .011 : .018) / (1 + t * .16), up = [0, 1, 0], side = unit([flock.at[2], 0, -flock.at[0]]);
		flock.all.forEach((b, n) => { const x = (b.x + flock.way * (t * .062 + .5 * t * t * .006)) * (strip ? .8 : 1), y = (b.y + t * .034 + .006 * Math.sin(t * 1.7 + b.p)) * (strip ? .45 : 1), beat = Math.sin(t * b.f + b.p);
			for (let i = 0; i < DOTS; i++) { const w = (i - (DOTS - 1) / 2) / ((DOTS - 1) / 2), l = Math.abs(w), lift = l * (.30 + .55 * beat) - l * l * (.42 + .20 * beat), p = unit(flock.at.map((v, k) => v + side[k] * (x + w * size * (1 - .12 * beat)) + up[k] * (y + lift * size))); d.set([...p, .17, .20, .31, .92 * seen, strip ? 1.3 : 2.1 - .8 * l, 0], (n * DOTS + i) * 9); } }); return d; };
	const feed = (buffer, count) => { gl.bindBuffer(gl.ARRAY_BUFFER, buffer); for (const [n, s, o] of [['d', 3, 0], ['k', 4, 12], ['z', 2, 28]]) { gl.enableVertexAttribArray(A[n]); gl.vertexAttribPointer(A[n], s, gl.FLOAT, false, 36, o); } gl.drawArrays(gl.POINTS, 0, count); };
	return {
		ring, get fall() { return fall; }, get flock() { return flock; }, get dots() { return skies[shown] ? skies[shown].count : 0; }, get name() { return shown && skies[shown].name; },
		state: () => [ring.force.toFixed(2), fall ? fall.age.toFixed(2) : '', flock ? flock.age.toFixed(2) : '', here.toFixed(2)].join(),
		touch(d, day, strength) {
			d = unit(d); const way = luck(0, 1) < .5 ? -1 : 1; Object.assign(ring, { at: d, r: 0, age: 0, full: Math.min(1, strength), force: Math.min(1, strength) });
			if (!day) fall = { from: unit([d[0] - way * .10, d[1] + .10, d[2]]), to: unit([d[0] + way * .42, Math.max(.05, d[1] - .20), d[2]]), age: 0 };
			else flock = { at: d, way, age: 0, all: Array.from({ length: 11 }, (_, i) => { const row = i + 1 >> 1, s = i % 2 ? 1 : -1; return { x: -way * row * .021 + luck(-.004, .004), y: s * row * .010 + luck(-.004, .004), p: luck(0, 6.28), f: luck(9, 12) }; }) };
		},
		step(dt) {                                   // true while something is on its way
			if (skies[shown]) here = still ? 1 : Math.min(1, here + dt / .7);
			if (ring.age < 2.6) { ring.age += dt; ring.r = 1.5 * (1 - Math.exp(-ring.age * .8)); ring.force = ring.full * Math.max(0, 1 - Math.pow(ring.age / 2.6, 2)); } else ring.force = 0;
			if (fall && (fall.age += dt) > 1.7) fall = null; if (flock && (flock.age += dt) > 6) flock = null; return !!(ring.force || fall || flock);
		},
		draw({ m, t, eye, ahead, day, lamp, level, round }) {
			const now = day ? 'day' : 'night', name = now + (round ? ' round' : ''); if (day) fall = null; else flock = null;
			if (!skies[now] || skies[now].name !== name) order({ day, strip, round, small }, name); else if (shown !== now) { here = shown || still ? 1 : 0; shown = now; }
			const clip = (p, i) => m[i] * p[0] + m[4 + i] * p[1] + m[8 + i] * p[2] + m[12 + i], P = unit([ahead[0], 0, ahead[2]]).map((v, i) => eye[i] + v * 1000), hues = AIR[now];
			gl.disable(gl.DEPTH_TEST); gl.depthMask(false); gl.disable(gl.BLEND); gl.useProgram(air); gl.bindBuffer(gl.ARRAY_BUFFER, sheet); gl.enableVertexAttribArray(flat); gl.vertexAttribPointer(flat, 2, gl.FLOAT, false, 0, 0);
			gl.uniform1f(V.hz, clip(P, 1) / clip(P, 3)); for (const n in hues) gl.uniform3fv(V[n], hues[n]); gl.drawArrays(gl.TRIANGLES, 0, 3); gl.disableVertexAttribArray(flat); gl.enable(gl.BLEND);
			const s = skies[now]; if (s && s.name) {
				gl.useProgram(stars); gl.blendFunc(gl.SRC_ALPHA, day ? gl.ONE_MINUS_SRC_ALPHA : gl.ONE); gl.uniformMatrix4fv(U.m, false, m); gl.uniform3fv(U.cam, eye); gl.uniform4f(U.lamp, ...unit(lamp.at.map((v, i) => v - eye[i])), lamp.power); gl.uniform4f(U.ring, ...ring.at, ring.r); gl.uniform1f(U.force, ring.force); gl.uniform1f(U.day, day ? 1 : 0);
				gl.uniform1f(U.t, t); gl.uniform1f(U.px, cv.height / (cv.clientHeight || 1) * (strip ? .9 : Math.min(1.5, Math.max(.8, cv.clientHeight / 850)))); gl.uniform1f(U.show, here); feed(s.buffer, Math.round(s.first + (s.count - s.first) * SHARE[level]));
				for (const d of [fall && trail(), flock && birds()]) if (d) { gl.uniform1f(U.force, 0); gl.uniform4f(U.lamp, 0, 0, 0, 0); gl.uniform1f(U.show, 1); gl.bindBuffer(gl.ARRAY_BUFFER, few); gl.bufferData(gl.ARRAY_BUFFER, d, gl.DYNAMIC_DRAW); feed(few, d.length / 9); }
				for (const n in A) gl.disableVertexAttribArray(A[n]);
			}
			gl.blendFunc(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA); gl.enable(gl.DEPTH_TEST); gl.depthMask(true);
		}
	};
}
/* What forest.js asks for. Tones: [day, night]. View: how far it looks up, in the strip, in a wide window and on a phone. */
window.FOREST_LOOK = { name: 'starlit', title: 'Starlit', open: true, view: [.72, .27, .24], sky, tones: {
	low: ['.13, .20, .24', '.06, .27, .36'], high: ['.40, .50, .50', '.72, .93, 1.'], far: ['.86, .77, .76', '.15, .27, .56'], soil: ['.46, .54, .50', '.04, .13, .19'], grass: '.34, .62, .66', shadow: ['.30, .37, .42', '.010, .020, .050'] } };
})();
