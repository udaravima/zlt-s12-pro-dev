// PC only. Makes demo/: real LuCI pages with each look, taken from a throwaway OpenWrt and frozen as plain HTML.
// Needs podman, Chrome and playwright-core (PLAYWRIGHT=/path/to/node_modules/playwright-core).   node tools/make-demo.js
const { execFileSync, execSync } = require('child_process'), path = require('path'), fs = require('fs');
const pw = require(process.env.PLAYWRIGHT || 'playwright-core');
const ROOT = path.dirname(__dirname), OUT = path.join(ROOT, 'demo'), C = 'theme-demo', port = 18096, B = `http://127.0.0.1:${port}/cgi-bin/luci/`;
const LOOKS = { polarbear: 'polarbear', polaris: 'Polaris', blackforest: 'Black Forest', starlit: 'Starlit', village: 'Village' };
const PAGES = { index: '', overview: 'admin/status/overview', firewall: 'admin/network/firewall', system: 'admin/system/system' };
const sh = c => execFileSync('podman', ['exec', C, 'sh', '-c', c], { stdio: ['ignore', 'pipe', 'ignore'] }).toString();
const wait = ms => new Promise(r => setTimeout(r, ms));
// what a page shows about the computer that made the demo is replaced by an example router
const SHOWN = { Hostname: 'router', Model: 'Example router', Architecture: 'MediaTek MT7621 ver:1 eco:3', 'Target Platform': 'ramips/mt7621', 'Kernel Version': '6.12.90', 'Local Time': '24 Dec 2026, 18:00:00', Uptime: '6d 3h 12m 5s', 'Load Average': '0.21, 0.18, 0.15',
	'Total Available': [ 113, 248 ], Used: [ 128, 248 ], Buffered: [ 1, 248 ], Cached: [ 41, 248 ], 'Disk space': [ 21, 96 ], 'Temp space': [ 2, 124 ] };

const freeze = async ({ look, page, SHOWN, LOOKS, PAGES }) => {
	for (const row of document.querySelectorAll('.table .tr')) {
		const [ a, b ] = row.children, name = a && a.textContent.trim(), v = SHOWN[name]; if (!v && b && b.querySelector('.cbi-progressbar')) { row.remove(); continue; }	/* the disks of this computer */ if (!v || !b) continue;
		if (typeof v === 'string') { b.textContent = v; continue; }
		const bar = b.querySelector('.cbi-progressbar'), p = Math.round(v[0] / v[1] * 100); if (!bar) { b.textContent = `${v[0]} MiB`; continue; }
		bar.title = `${v[0]}.00 MiB / ${v[1]}.00 MiB (${p}%)`; bar.firstElementChild.style.width = p + '%';
	}
	document.querySelectorAll('input').forEach(i => i.setAttribute('value', i.type == 'password' ? '' : i.value)); document.querySelectorAll('input[type=checkbox], input[type=radio]').forEach(i => i.toggleAttribute('checked', i.checked));
	document.querySelectorAll('option').forEach(o => o.toggleAttribute('selected', o.selected));
	document.querySelectorAll('[id="modal_overlay"], .cbi-tooltip, #forest, #sky, .forestbox').forEach(e => e.remove()); document.querySelector('#indicators')?.replaceChildren();
	const looks = document.querySelector('.looks'), dn = document.querySelector('#daynight'); if (dn) { dn.replaceChildren(); if (looks) looks.replaceWith(dn); }
	const keep = [ ...document.scripts ].filter(s => /polarbearMode = /.test(s.textContent) || /\/(sky-data|sky|starlit|forest|paint|village)\.js/.test(s.src)); [ ...document.scripts ].forEach(s => keep.includes(s) || s.remove());
	const local = u => '../' + new URL(u, location.href).pathname.replace(/^\//, '');
	document.querySelectorAll('link[href]').forEach(l => l.setAttribute('href', local(l.href))); keep.forEach(s => s.src && s.setAttribute('src', local(s.src)));
	document.querySelectorAll('img').forEach(i => i.setAttribute('src', local(i.src)));
	for (const a of document.querySelectorAll('a[href]')) { if (/^https?:/.test(a.getAttribute('href'))) continue; const to = Object.keys(PAGES).find(p => PAGES[p] && a.pathname.endsWith(PAGES[p])); a.setAttribute('href', to ? to + '.html' : /logout$/.test(a.pathname) || (a.classList.contains('home') && page != 'index') ? (a.classList.contains('home') ? 'overview.html' : 'index.html') : '#'); }
	const form = document.querySelector('.signin form'); if (form) { form.setAttribute('action', 'overview.html'); form.setAttribute('method', 'get'); form.querySelectorAll('[name]').forEach(i => i.removeAttribute('name')); form.querySelector('#luci_username').setAttribute('value', 'root'); }
	const links = document.querySelector('#links'); if (links) { links.hidden = false; links.innerHTML = '<li class="used">Fibre in use</li><li class="ready">4G ready</li>'; }
	document.title = `${LOOKS[look]}: demo of a look for LuCI`;
	document.documentElement.removeAttribute('data-darkmode'); document.documentElement.removeAttribute('data-scene'); document.body.removeAttribute('style');
	const s = document.createElement('script'); s.defer = true; s.src = '../demo.js'; document.head.append(s);
	return '<!DOCTYPE html>\n' + document.documentElement.outerHTML.replace(/\?v=[^"&]*/g, '');
};

(async () => {
	fs.rmSync(OUT, { recursive: true, force: true }); fs.mkdirSync(OUT, { recursive: true });
	try { execSync(`podman rm -f -t 0 ${C}`, { stdio: 'ignore' }); } catch (e) { }
	execSync(`podman run -d --name ${C} --hostname router.example.net -p 127.0.0.1:${port}:80 docker.io/openwrt/rootfs:x86-64-25.12.6 /sbin/init`, { stdio: 'ignore' });
	try {
		for (let i = 0; i < 40; i++) { try { if (/bootstrap/.test(sh('ubus list system && uci get luci.main.mediaurlbase'))) break; } catch (e) { } await wait(700); }
		execFileSync('podman', [ 'cp', path.join(ROOT, 'theme'), `${C}:/root/theme` ]); sh('printf "test\\ntest\\n" | passwd root >/dev/null 2>&1; uci set attendedsysupgrade.client.login_check_for_upgrades=0; uci set system.@system[0].hostname=router; uci commit');
		const b = await pw.chromium.launch({ executablePath: process.env.CHROME || '/usr/bin/google-chrome', args: [ '--ignore-gpu-blocklist', '--enable-gpu', '--use-angle=gl-egl' ] });
		for (const look of Object.keys(LOOKS)) {
			sh(`sh /root/theme/install.sh apply --look ${look} --network "Example home" --link wan=Fibre --link wwan=4G`); for (let i = 0; i < 40; i++) { if (await fetch(B).then(r => r.text(), () => '').then(t => /luci_password/.test(t))) break; await wait(300); }
			fs.mkdirSync(path.join(OUT, look));
			const c = await b.newContext({ viewport: { width: 1280, height: 860 } }), pg = await c.newPage();
			for (const p of Object.keys(PAGES)) {
				await pg.goto(B + PAGES[p]); if (p == 'overview') { await pg.fill('#luci_password', 'test'); await pg.keyboard.press('Enter'); await pg.waitForSelector('#topmenu details', { state: 'attached', timeout: 20000 }); }
				if (p != 'index') await pg.waitForFunction(() => { const v = document.querySelector('#view'); return v && !v.querySelector(':scope > .spinning') && v.children.length; }, null, { timeout: 12000 }); await wait(p == 'overview' ? 2500 : 1200);
				fs.writeFileSync(path.join(OUT, look, p + '.html'), await pg.evaluate(freeze, { look, page: p, SHOWN, LOOKS, PAGES }));
			}
			await c.close();
		}
		await b.close();
		fs.mkdirSync(path.join(OUT, 'luci-static', 'resources'), { recursive: true });
		for (const d of [ 'bootstrap', ...Object.keys(LOOKS), 'resources/icons' ]) execFileSync('podman', [ 'cp', `${C}:/www/luci-static/${d}`, path.join(OUT, 'luci-static', d) ]);
	} finally { execSync(`podman rm -f -t 0 ${C}`, { stdio: 'ignore' }); }
	for (const f of [ 'demo.js', 'index.html' ]) fs.copyFileSync(path.join(__dirname, 'demo', f), path.join(OUT, f));
	fs.cpSync(path.join(ROOT, 'pictures'), path.join(OUT, 'pictures'), { recursive: true });
	console.log('demo made: ' + execSync(`du -sh ${OUT}`).toString().split('\t')[0]);
})();
