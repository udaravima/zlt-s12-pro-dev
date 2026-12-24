// PC-only. Opens real LuCI pages with the theme in a throwaway OpenWrt, and checks what a person does.
// Needs podman, Chrome, and playwright-core (PLAYWRIGHT=/path/to/node_modules/playwright-core).
//   node theme/check-pages.js [folder for screenshots]            the polarbear look
//   LOOK=polaris node theme/check-pages.js [folder]               Polaris
//   LOOK=blackforest node theme/check-pages.js [folder]           Black Forest; all three can run at the same time
const { execFileSync, execSync } = require('child_process'), path = require('path'), fs = require('fs');
const pw = require(process.env.PLAYWRIGHT || 'playwright-core');
const out = process.argv[2] || fs.mkdtempSync(path.join(require('os').tmpdir(), 'theme-')), LOOK = process.env.LOOK || 'polarbear', C = 'theme-pages-' + LOOK, port = { polarbear: 18091, polaris: 18092, blackforest: 18093 }[LOOK];
const B = `http://127.0.0.1:${port}/cgi-bin/luci/`, sh = c => execFileSync('podman', ['exec', C, 'sh', '-c', c]).toString();
let pass = 0, fail = 0; const check = (n, got, want) => { if (String(got) === String(want)) pass++; else { fail++; console.log(`FAIL ${n}: got [${got}] want [${want}]`); } };
const phone = { viewport: { width: 390, height: 844 }, screen: { width: 390, height: 844 }, isMobile: true, hasTouch: true };
const pages = ['admin/status/overview', 'admin/status/routes', 'admin/status/nftables', 'admin/status/logs', 'admin/status/processes', 'admin/status/realtime', 'admin/system/system', 'admin/system/admin', 'admin/system/package-manager', 'admin/system/startup', 'admin/system/crontab', 'admin/system/flash', 'admin/system/reboot', 'admin/network/network', 'admin/network/dhcp', 'admin/network/dns', 'admin/network/routes', 'admin/network/diagnostics', 'admin/network/firewall'];
let links = null; // [fibre up, 4G up]: what the pretend router answers
const open = async (b, o) => { const c = await b.newContext({ viewport: { width: 1280, height: 900 }, colorScheme: 'light', ...o }), pg = await c.newPage(); pg.errs = [];
	pg.on('pageerror', e => { if (!/uci\/get failed|Access denied/.test(e)) pg.errs.push(String(e).slice(0, 160)); });
	await pg.route(/\/ubus/, async r => { const q = r.request().postDataJSON(), res = await r.fetch(); if (!links) return r.fulfill({ response: res }); const j = await res.json(), l = [].concat(q), a = [].concat(j);
		const i = (n, up, m) => ({ interface: n, up, metric: m, route: up ? [{ target: '0.0.0.0', mask: 0 }] : [] });
		l.forEach((x, k) => { if (x.params?.[1] == 'network.interface' && x.params?.[2] == 'dump') a[k] = { jsonrpc: '2.0', id: x.id, result: [0, { interface: [i('wan', links[0], 10), i('wwan_4', links[1], 20)] }] }; });
		return r.fulfill({ response: res, json: Array.isArray(j) ? a : a[0] }); });
	return pg; };
const login = async pg => { await pg.goto(B); await pg.fill('#luci_password', 'test'); await pg.keyboard.press('Enter'); await pg.waitForSelector('#topmenu details', { state: 'attached', timeout: 20000 }); };
(async () => {
	try { execSync(`podman rm -f ${C}`, { stdio: 'ignore' }); } catch (e) { }
	execSync(`podman run -d --name ${C} --hostname polarbear.example.net -p 127.0.0.1:${port}:80 docker.io/openwrt/rootfs:x86-64-25.12.6 /sbin/init`, { stdio: 'ignore' });
	try {
		for (let i = 0; i < 30; i++) { try { if (/bootstrap/.test(sh('ubus list system && uci get luci.main.mediaurlbase'))) break; } catch (e) { } await new Promise(r => setTimeout(r, 1000)); }
		execFileSync('podman', ['cp', __dirname, `${C}:/root/theme`]);
		sh('printf "test\\ntest\\n" | passwd root >/dev/null 2>&1; uci set attendedsysupgrade.client.login_check_for_upgrades=0; uci commit; sh /root/theme/install.sh apply --look ' + LOOK + ' --network Snowfield --link wan=Fibre --link wwan_4=4G');
		for (let i = 0; i < 30; i++) { if (await fetch(B).then(r => r.text(), () => '').then(t => /luci_password/.test(t))) break; await new Promise(r => setTimeout(r, 500)); }	// the web server may start later than ubus
		const b = await pw.chromium.launch({ executablePath: process.env.CHROME || '/usr/bin/google-chrome' });
		// every page, by day, by night, on a phone: no script error, a title or content, nothing sticking out sideways
		const visit = async (tag, o, list) => { const pg = await open(b, o); await login(pg);
			for (const p of list) { await pg.goto(B + p); await pg.waitForFunction(() => { const v = document.querySelector('#view'); return !v || !v.querySelector(':scope > .spinning'); }, null, { timeout: 15000 }).catch(() => { }); await pg.waitForTimeout(700);
				const r = await pg.evaluate(() => ({ wide: document.documentElement.scrollWidth - innerWidth, font: document.fonts.check('15px "Schibsted Grotesk"'), here: document.querySelectorAll('#topmenu a[aria-current]').length }));
				check(`${tag} ${p}`, `${r.wide} ${r.font} ${r.here}`, '0 true 1'); await pg.screenshot({ path: path.join(out, `${tag}-${p.replace(/\W/g, '-')}.png`), fullPage: true }); }
			check(`${tag} script errors`, [...new Set(pg.errs)].join(' | '), ''); };
		// Polaris: the sky is there, reacts, turns by hand and back, and draws nothing when left alone
		const sky = async () => {
			const watch = async o => { const pg = await open(b, { colorScheme: 'dark', ...o }); await pg.addInitScript(() => { window.asked = 0; const r = requestAnimationFrame; window.requestAnimationFrame = f => { window.asked++; return r(f); }; }); await pg.goto(B); return pg; };
			const pic = pg => pg.evaluate(() => { const c = document.querySelector('#sky'), d = c.getContext('2d').getImageData(0, 0, c.width, c.height).data; let h = 0, lit = 0; for (let i = 3; i < d.length; i += 4) if (d[i]) { lit++; h = (h * 31 + d[i] + i) | 0; } return { h, lit }; });
			const rest = async pg => { const n = await pg.evaluate(() => window.asked); await pg.waitForTimeout(2000); return await pg.evaluate(() => window.asked) - n; };
			const pg = await watch({}); await pg.waitForTimeout(6000);
			const first = await pic(pg); check('the sky is drawn', first.lit > 5000, true); check('asleep when left alone', await rest(pg), 0);
			for (let i = 0; i < 12; i++) { await pg.mouse.move(600 + i * 6, 420); await pg.waitForTimeout(30); }
			check('the dust makes way', (await pic(pg)).h != first.h, true); await pg.waitForTimeout(5000);
			check('and sleeps again with the pointer still there', await rest(pg), 0);
			const note = await pg.textContent('.skynote'); await pg.mouse.move(1100, 450); await pg.mouse.down(); await pg.mouse.move(1080, 300, { steps: 6 }); await pg.waitForTimeout(200);
			check('turning by hand names the time', /^The sky on \w+ \d\d:\d\d/.test(await pg.textContent('.skynote')), true); await pg.mouse.up(); await pg.waitForTimeout(1500); check('let go: back to now', await pg.textContent('.skynote'), note);
			await pg.click('#luci_password'); await pg.keyboard.type('abc'); check('the form still takes text', await pg.inputValue('#luci_password'), 'abc'); check('sky script errors', pg.errs.join('|'), '');
			const still = await watch({ reducedMotion: 'reduce' }); await still.waitForTimeout(1500); const a = await pic(still); await still.mouse.move(700, 420, { steps: 5 }); await still.waitForTimeout(800); check('"reduce motion": drawn, but the dust stays', a.lit > 5000 && await rest(still) == 0, true);
		};
		// Black Forest: drawn, wakes when touched, sleeps when left alone, keeps the choices. With the graphics chip and without
		const forest = async () => {
			const chip = await pw.chromium.launch({ executablePath: process.env.CHROME || '/usr/bin/google-chrome', args: ['--ignore-gpu-blocklist', '--enable-gpu', '--use-angle=gl-egl'] });
			const at = async (br, o) => { const pg = await open(br, { colorScheme: 'dark', ...o }); await pg.goto(B); await pg.waitForFunction(() => window.FOREST && FOREST.dots > 0 && document.querySelector('#forest.on'), null, { timeout: 15000 }); return pg; };
			const F = (pg, k) => pg.evaluate(k => FOREST[k], k), asleep = (pg, ms) => pg.waitForFunction(() => !FOREST.awake, null, { timeout: ms }).then(() => true, () => false);
			const rest = async pg => { const n = await F(pg, 'pictures'); await pg.waitForTimeout(1500); return await F(pg, 'pictures') - n; };
			const light = async pg => { const s = await pg.screenshot({ clip: { x: 760, y: 450, width: 300, height: 260 } }); return pg.evaluate(async u => { const i = new Image(); i.src = u; await i.decode(); const c = document.createElement('canvas'); c.width = i.width; c.height = i.height; const x = c.getContext('2d'); x.drawImage(i, 0, 0); const d = x.getImageData(0, 0, c.width, c.height).data; let r = 0, b = 0; for (let k = 0; k < d.length; k += 4) { r += d[k]; b += d[k + 2]; } return [r, b]; }, 'data:image/png;base64,' + s.toString('base64')); };
			const signin = async () => { const pg = await at(chip); if (await F(pg, 'noChip')) return console.log('no graphics chip here: the moving forest was NOT checked');
				await pg.waitForTimeout(5500); const cold = await light(pg); check('the forest is drawn', cold[1] > 1e5, true);
				await pg.mouse.move(900, 560); await pg.waitForTimeout(1200); const warm = await light(pg); check('the lantern warms what the pointer touches', warm[0] / warm[1] > cold[0] / cold[1] * 1.08, true);
				await pg.click('#luci_password'); await pg.keyboard.type('abc'); check('the form still takes text', await pg.inputValue('#luci_password'), 'abc');
				await pg.click('.forestbox summary'); await pg.selectOption('.forestbox label:has-text("Quality") select', 'full'); await pg.waitForFunction(() => FOREST.dots > 1e6, null, { timeout: 15000 }); const many = await F(pg, 'dots'); await pg.selectOption('.forestbox label:has-text("Quality") select', 'light'); await pg.waitForFunction(n => FOREST.dots < n * .6, many, { timeout: 15000 }); check('a lower quality has fewer dots', true, true);
				await pg.selectOption('.forestbox label:has-text("Scene") select', 'tree'); await pg.waitForFunction(() => document.documentElement.dataset.scene == 'tree', null, { timeout: 8000 });
				await pg.keyboard.press('Escape'); check('Escape closes the box', await pg.isVisible('.forestbox select'), false);
				const yaw = () => pg.evaluate(() => FOREST.orbit.yaw), a = await yaw(); await pg.mouse.move(800, 300); await pg.mouse.down(); await pg.mouse.move(950, 310, { steps: 6 }); await pg.mouse.up(); check('dragging turns the tree', Math.abs(await yaw() - a) > .3, true);
				await pg.reload(); await pg.waitForFunction(() => window.FOREST && FOREST.dots > 0); check('the choices are kept', await pg.evaluate(() => FOREST.level + ' ' + FOREST.opt.scene), 'light tree');
				check('sign-in: asleep 20 s after the last touch', await asleep(pg, 40000), true); check('and then draws nothing', await rest(pg), 0); await pg.mouse.move(700, 300); check('and wakes when touched', await F(pg, 'awake'), true); check('sign-in script errors', pg.errs.join('|'), ''); };
			const inside = async () => { const pg = await at(chip); if (await F(pg, 'noChip')) return; await login(pg); await pg.goto(B + 'admin/system/reboot'); await pg.waitForFunction(() => window.FOREST && FOREST.dots > 0);
				check('a page: asleep soon after', await asleep(pg, 15000), true); check('a page: draws nothing at rest', await rest(pg), 0);
				await pg.mouse.move(700, 600); check('a pointer over the page wakes nothing', await F(pg, 'awake'), false); await pg.mouse.move(700, 60); check('over the trees it does', await F(pg, 'awake'), true);
				check('day/night and Forest on one line', await pg.evaluate(() => { const y = s => { const r = document.querySelector(s).getBoundingClientRect(); return r.top + r.height / 2; }; return Math.abs(y('#daynight') - y('.forestbox')) < 4; }), true); check('a page has no scene to choose', await pg.locator('.forestbox select').count(), 4); check('a page: script errors', pg.errs.join('|'), ''); };
			// scrolled: the forest stays, the page moves over it, and what lies under a sheet doesn't feel the pointer
			const scrolled = async () => { const pg = await at(chip); if (await F(pg, 'noChip')) return; await login(pg); await pg.goto(B + 'admin/network/firewall'); await pg.waitForFunction(() => window.FOREST && FOREST.dots > 0 && document.querySelector('.cbi-section select')); await asleep(pg, 15000);
				await pg.evaluate(() => scrollTo(0, 200)); await pg.waitForTimeout(300); check('scrolled: the page moved, the forest did not', await pg.evaluate(() => scrollY + ' ' + document.querySelector('#forest').getBoundingClientRect().top), '200 0'); check('scrolling wakes nothing', await F(pg, 'awake'), false);
				const y = await pg.evaluate(() => { for (let y = 5; y < 220; y += 5) if (document.elementFromPoint(700, y)?.closest('.cbi-section') && document.elementFromPoint(700, y + 20)?.closest('.cbi-section')) return y + 10; }); check('a sheet lies over the trees', y > 0, true);
				await pg.mouse.move(700, y); await pg.waitForTimeout(200); check('a pointer over that sheet wakes nothing', await F(pg, 'awake'), false); await pg.evaluate(() => scrollTo(0, 0)); await pg.waitForTimeout(200); await pg.mouse.move(700, 40); check('back at the top it does', await F(pg, 'awake'), true); check('scrolled: script errors', pg.errs.join('|'), ''); };
			const plain = async () => { const pg = await at(b); check('no graphics chip: the still picture', await F(pg, 'level') + ' ' + await F(pg, 'noChip'), 'picture true'); check('it sleeps by itself', await asleep(pg, 15000), true); check('and draws nothing', await rest(pg), 0);
				const n = await F(pg, 'pictures'); await pg.evaluate(() => polarbearMode('day')); await pg.waitForFunction(n => FOREST.pictures > n, n, { timeout: 5000 }); check('day comes at once', true, true); };
			const calm = async () => { const pg = await at(chip, { reducedMotion: 'reduce' }); check('"reduce motion": asleep without waiting', await asleep(pg, 10000), true); };
			// first seen long after it was opened (a tab in the background, a slow line): the forest must still come up whole
			const late = async () => { const pg = await open(chip, { colorScheme: 'dark' }); await pg.route(/forest\.js/, async r => { await new Promise(f => setTimeout(f, 21500)); await r.continue(); }); await pg.goto(B, { waitUntil: 'commit' }); await pg.waitForFunction(() => window.FOREST && FOREST.dots > 0, null, { timeout: 40000 });
				if (await F(pg, 'noChip')) return; await pg.waitForTimeout(6500); const before = (await light(pg))[1]; await pg.mouse.move(60, 60); await pg.waitForTimeout(5500); const after = (await light(pg))[1]; check('opened late: the whole forest is there without a touch', before > after * .9 || `${before} of ${after}`, true); };
			// the sliders under "Advanced", and how soon a forest is there. The orders to the workshop are written down: [how many of the dots]
			const knobs = async () => {
				const go = async (kept, session = {}) => { const pg = await open(chip, { colorScheme: 'dark', permissions: ['clipboard-read', 'clipboard-write'] });
					await pg.addInitScript(([l, s]) => { if (!sessionStorage.getItem('set')) { for (const k in l) localStorage.setItem('polarbear.forest.' + k, l[k]); for (const k in s) sessionStorage.setItem('polarbear.forest.' + k, s[k]); sessionStorage.setItem('set', 1); }
						window.jobs = []; window.workers = 0; const W = Worker; window.Worker = class extends W { constructor(...a) { super(...a); workers++; } postMessage(j, ...r) { jobs.push(j); return super.postMessage(j, ...r); } }; }, [kept, session]);
					await pg.goto(B); await pg.waitForFunction(() => window.FOREST && FOREST.dots > 0, null, { timeout: 15000 }); return pg; };
				const settle = pg => pg.evaluate(async () => { for (let d = -1, n = 0; n < 6;) { await new Promise(r => setTimeout(r, 200)); n = FOREST.dots === d && !FOREST.building ? n + 1 : 0; d = FOREST.dots; } });
				const box = async pg => { await pg.click('.forestbox > summary'); if (!await pg.isVisible('.advanced .words')) await pg.click('.advanced > summary'); };
				const first = async () => { const pg = await go({ far: 3, near: 5, branching: .6 }, { auto: 'full' }); if (await F(pg, 'noChip')) return; await settle(pg);
					check('a device known from before: few dots first, not more for a high density, then all', await pg.evaluate(() => jobs.map(j => [j.amount, j.far, j.near, j.branching].join('/')).join(' ')), '0.18/1.2/1.5/0.6 1/3/5/0.6'); check('and it stays at its quality', await F(pg, 'level'), 'full'); };
				const drag = async () => { const pg = await go({ quality: 'full' }); if (await F(pg, 'noChip')) return; await settle(pg); await box(pg);
					const r = await pg.evaluate(async () => { const i = document.querySelectorAll('.advanced input[type=range]')[2], w = workers; let changes = 0, d = FOREST.dots; for (let k = 1; k <= 60; k++) { i.value = 1.2 + k * .03; i.dispatchEvent(new Event('input', { bubbles: true })); await new Promise(r => setTimeout(r, 40)); if (FOREST.dots !== d) { changes++; d = FOREST.dots; } } return { changes, workers: workers - w }; });
					check('the forest changes while a density slider moves', r.changes > 1 || r.changes, true); check('and no build is thrown away for each step', r.workers, 0);
					await settle(pg); check('then all the dots come, once', await pg.evaluate(() => { const j = jobs.slice(3); return j.filter(j => j.amount === 1).length + ' ' + jobs[jobs.length - 1].amount + ' ' + jobs[jobs.length - 1].far; }), '1 1 3');
					await pg.reload(); await pg.waitForFunction(() => window.FOREST && FOREST.dots > 0); check('the slider is remembered', await pg.evaluate(() => FOREST.opt.far + ' ' + document.querySelector('.words').value), '3 far=3'); check('sliders: script errors', pg.errs.join('|'), ''); };
				const again = async () => { const pg = await go({ far: 3 }, { auto: 'light' }); if (await F(pg, 'noChip')) return; await settle(pg); await box(pg); const n = await pg.evaluate(() => jobs.length); await pg.evaluate(() => sessionStorage.removeItem('polarbear.forest.auto')); await pg.click('.advanced .quiet'); await settle(pg);
					check('Start again: nothing stays written down', await pg.evaluate(() => Object.keys(localStorage).filter(k => /forest/.test(k)).join()), ''); check('the line says so', await pg.inputValue('.words'), 'as delivered');
					check('and the device is measured anew', await pg.evaluate(n => jobs[n].amount + ' ' + (sessionStorage.getItem('polarbear.forest.auto') === FOREST.level), n), '0.18 true'); };
				const turn = async () => { const pg = await go({ scene: 'tree', quality: 'light' }); if (await F(pg, 'noChip')) return; await settle(pg); await box(pg);
					await pg.mouse.move(500, 200); await pg.mouse.down(); await pg.mouse.move(700, 205, { steps: 6 }); await pg.mouse.up(); await pg.mouse.wheel(0, 300); await pg.waitForTimeout(3500); await box(pg);
					await pg.click('.advanced .row button:first-child'); await pg.waitForTimeout(200); const l = await pg.inputValue('.words'), o = await pg.evaluate(() => FOREST.orbit), yaw = Math.atan2(Math.sin(o.yaw), Math.cos(o.yaw));
					check('a view turned by hand is in the line', Math.abs(+(/yaw=([-\d.]+)/.exec(l) || [])[1] - yaw) < .02 && Math.abs(+(/dist=([\d.]+)/.exec(l) || [])[1] - o.dist) < .1 || l, true); check('Copied: it is on the clipboard', await pg.evaluate(() => navigator.clipboard.readText()), l);
					await pg.waitForTimeout(1600); await pg.evaluate(() => { navigator.clipboard.writeText = () => Promise.reject(new Error('no')); document.execCommand = () => false; }); await pg.click('.advanced .row button:first-child'); check('no clipboard: it does not say Copied', await pg.textContent('.advanced .row button:first-child'), 'Now press Ctrl+C'); };
				await Promise.all([first(), drag(), again(), turn()]); };
			// fireflies and the shockwave
			const lights = async () => {
				const go = async (kept = {}, o = {}) => { const pg = await open(chip, { colorScheme: 'dark', ...o }); await pg.addInitScript(l => { if (sessionStorage.getItem('set')) return; for (const k in l) localStorage.setItem('polarbear.forest.' + k, l[k]); sessionStorage.setItem('set', 1); }, { quality: 'full', ...kept }); await pg.goto(B); await pg.waitForFunction(() => window.FOREST && FOREST.dots > 0 && !FOREST.building, null, { timeout: 20000 }); await pg.waitForTimeout(300); return pg; };
				const waves = pg => pg.evaluate(() => (FOREST.waves || []).map(w => w.full).join()), flies = pg => pg.evaluate(() => (FOREST.flies || []).length), none = pg => pg.waitForFunction(() => FOREST.waves && !FOREST.waves.length, null, { timeout: 6000 }).then(() => true, () => false);
				const wave = async () => { const pg = await go(); if (await F(pg, 'noChip')) return; await pg.mouse.move(1000, 330); await pg.waitForTimeout(2500); check('fireflies at night', await flies(pg), 60);
					const near = () => pg.evaluate(() => (FOREST.flies || []).filter(f => Math.hypot(...f.at.map((v, i) => v - FOREST.lamp.at[i])) < 4).length), n = await near(); await pg.waitForTimeout(5000); await pg.mouse.move(1001, 330); await pg.waitForTimeout(500); check('some gather round the lantern', await near() > Math.max(1, n - 3) || `${n}, then ${await near()}`, true);
					const before = (await light(pg))[0]; await pg.mouse.click(1000, 330); check('a tree gives a full wave', await waves(pg), '1'); let most = 0, fast = 0; for (const end = Date.now() + 1200; Date.now() < end;) { most = Math.max(most, (await light(pg))[0]); fast = Math.max(fast, await pg.evaluate(() => Math.max(0, ...(FOREST.flies || []).map(f => Math.hypot(...f.v))))); }
					check('it lights up the ground far from the tree', most > before * 1.25 || `${before}, then ${most}`, true); check('and throws the fireflies', fast > 3 || fast, true); check('then it is gone', await none(pg), true);
					await pg.mouse.click(700, 760); check('the ground gives a weaker one', await waves(pg), '0.55'); await none(pg); await pg.click('#luci_password'); check('the form gives none', await waves(pg), ''); for (let i = 0; i < 5; i++) await pg.mouse.click(1000, 330); check('never more than three', (await waves(pg)).split(',').length <= 3, true);
					await pg.click('.forestbox > summary'); await pg.selectOption('.forestbox label:has-text("Fireflies") select', 'off').catch(() => { }); await pg.waitForTimeout(300); check('no fireflies when not wanted', await flies(pg), 0); await pg.reload(); await pg.waitForFunction(() => window.FOREST && FOREST.dots > 0); await pg.waitForTimeout(500); check('and that is remembered', await pg.evaluate(() => FOREST.opt.flies + ' ' + (FOREST.flies || []).length), 'off 0'); check('fireflies: script errors', pg.errs.join('|'), ''); };
				const rests = async () => { const pg = await go(); if (await F(pg, 'noChip')) return; await pg.mouse.click(1000, 330); check('after a wave: asleep again', await asleep(pg, 40000), true); check('with fireflies too it draws nothing at rest', await rest(pg), 0); };
				const drag = async () => { const pg = await go({ scene: 'tree', wave: 1.5 }); if (await F(pg, 'noChip')) return; await pg.mouse.move(800, 300); await pg.mouse.down(); await pg.mouse.move(950, 310, { steps: 6 }); await pg.mouse.up(); check('turning the tree is no touch', await waves(pg), ''); await pg.mouse.click(760, 300); check('the slider makes it stronger', await waves(pg), '1.5'); };
				const day = async () => { const pg = await go({}, { colorScheme: 'light' }); if (await F(pg, 'noChip')) return; await pg.mouse.move(1000, 330); await pg.waitForTimeout(600); check('no fireflies by day', await flies(pg), 0); await pg.mouse.click(1000, 330); check('but the wave', await waves(pg), '1'); await pg.evaluate(() => polarbearMode('night')); await pg.waitForTimeout(500); check('night falls: there they are', await flies(pg), 60); };
				const quiet = async () => { const pg = await go({}, { reducedMotion: 'reduce' }); if (await F(pg, 'noChip')) return; await pg.mouse.click(1000, 330); await pg.waitForTimeout(400); check('"reduce motion": no wave, no fireflies', `${await waves(pg)} ${await flies(pg)}`, ' 0'); };
				const page = async () => { const pg = await go(); if (await F(pg, 'noChip')) return; await login(pg); await pg.goto(B + 'admin/system/reboot'); await pg.waitForFunction(() => window.FOREST && FOREST.dots > 0 && !FOREST.building); await pg.mouse.move(900, 60); await pg.waitForTimeout(500); check('a page: fewer fireflies', await flies(pg), 24); await pg.mouse.click(900, 60); check('a page: the trees answer', (await waves(pg)) !== '', true); await none(pg); await pg.mouse.click(700, 600); check('a page: the work area does not', await waves(pg), ''); };
				await Promise.all([wave(), rests(), drag(), day(), quiet(), page()]); };
			await Promise.all([signin(), inside(), scrolled(), plain(), calm(), late(), knobs()]); await lights(); await chip.close();
		};
		const half = Math.ceil(pages.length / 2);
		const talk = async () => {
			const pg = await open(b, { colorScheme: 'dark' }); await pg.goto(B); const eye = () => pg.evaluate(() => getComputedStyle(document.querySelector('.eye')).transform);
			check('sign-in shows the short name', await pg.textContent('h1'), 'polarbear'); if (LOOK == 'polarbear') check('eyes open', await eye(), 'none'); await pg.type('#luci_password', 'wrong'); await pg.waitForTimeout(400); if (LOOK == 'polarbear') check('eyes shut while typing', /0\.14/.test(await eye()), true);
			await pg.keyboard.press('Enter'); await pg.waitForSelector('.alert-message'); check('wrong password is said', /Invalid/.test(await pg.textContent('.alert-message')), true);
			await login(pg); check('follows a dark device', await pg.getAttribute('html', 'data-darkmode'), 'true');
			await pg.click('#daynight button[value=day]'); await pg.reload(); check('chosen day is kept', await pg.getAttribute('html', 'data-darkmode'), 'false');
			await pg.waitForSelector('#topmenu .single'); await pg.click('#topmenu .single'); await pg.waitForSelector('#luci_password'); check('log out', await pg.isVisible('#luci_password'), true);
			const m = await open(b, phone); await login(m); check('phone menu starts closed', await m.isVisible('#topmenu'), false); await m.click('#menubutton'); await m.click('#topmenu summary:has-text("Network")'); await m.click('#topmenu a:has-text("Interfaces")'); await m.waitForURL(/network\/network/); check('phone menu opens a page', true, true);
		};
		await Promise.all([visit('day', {}, pages.slice(0, half)), visit('day', {}, pages.slice(half)), visit('night', { colorScheme: 'dark' }, pages.slice(0, half)), visit('night', { colorScheme: 'dark' }, pages.slice(half)), visit('phone', phone, pages.slice(0, half)), visit('phone', phone, pages.slice(half)), talk(), LOOK == 'polaris' && sky(), LOOK == 'blackforest' && forest()]);
		const pg = await open(b, {}); links = [true, true]; await login(pg);
		for (const [l, want] of [[[true, true], 'Fibre in use|4G ready'], [[false, true], 'Fibre down|4G in use'], [[true, false], 'Fibre in use|4G down'], [[false, false], 'Fibre down|4G down']]) { links = l; await pg.goto(B + 'admin/system/reboot'); await pg.waitForSelector('#links:not([hidden])'); check('links ' + l, (await pg.locator('#links li').allTextContents()).join('|'), want); }
		await b.close();
	} finally { execSync(`podman rm -f ${C}`, { stdio: 'ignore' }); }
	console.log(`theme page tests, ${LOOK}: ${pass} passed, ${fail} failed; screenshots in ${out}`); process.exit(fail ? 1 : 0);
})();
