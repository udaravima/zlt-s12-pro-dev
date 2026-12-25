'use strict';
/* The demo's own few lines: day and night, the phone menu, the way to the other looks. On a router LuCI's scripts do this. */
(function() {
	const look = location.pathname.split('/').slice(-2)[0], looks = { polarbear: 'polarbear', polaris: 'Polaris', blackforest: 'Black Forest', starlit: 'Starlit', village: 'Village' };
	const make = (tag, props, ...kids) => { const e = Object.assign(document.createElement(tag), props); e.append(...kids); return e; };

	const box = document.querySelector('#daynight') || document.querySelector('.looks');
	if (box && window.polarbearMode) {
		const show = mode => box.querySelectorAll('button').forEach(b => b.setAttribute('aria-pressed', b.value == mode));
		for (const [ mode, name ] of [ [ 'auto', 'Auto' ], [ 'day', 'Day' ], [ 'night', 'Night' ] ]) { const b = make('button', { type: 'button', value: mode, textContent: name }); b.addEventListener('click', () => show(polarbearMode(mode))); box.append(b); }
		show(polarbearMode());
	}
	const button = document.querySelector('#menubutton'), nav = document.querySelector('#topmenu');
	if (button && nav) { nav.classList.remove('open'); button.addEventListener('click', () => button.setAttribute('aria-expanded', nav.classList.toggle('open'))); }

	const page = location.pathname.split('/').pop() || 'index.html', bar = make('nav', { className: 'demobar', ariaLabel: 'Demo' }, make('a', { href: '../index.html', ariaLabel: 'Demo: all looks' }, make('span', { textContent: 'Demo' })));
	for (const l in looks) { const a = make('a', { href: `../${l}/${page}`, textContent: looks[l] }); if (l == look) a.setAttribute('aria-current', 'page'); bar.append(a); }
	document.body.append(make('style', { textContent: `.demobar { position: fixed; z-index: 50; left: 50%; bottom: 14px; transform: translateX(-50%); display: flex; gap: 2px; padding: 5px; border-radius: 12px; background: var(--ink); font-size: .9rem; white-space: nowrap; }
		.demobar a { padding: 5px 12px; border-radius: 8px; color: var(--water); text-decoration: none; } .demobar a[aria-current] { background: var(--water); color: var(--ink); font-weight: 650; } .demobar a:first-child { opacity: .8; }
		main { padding-bottom: 80px !important; } @media (max-width: 480px) { .demobar { font-size: .82rem; gap: 1px; } .demobar a { padding: 5px 5px; } .demobar a:first-child { padding: 5px 8px; } .demobar a:first-child span { display: none; } .demobar a:first-child::before { content: "\\2039"; } } @media (max-width: 760px) { .signin .forestbox { bottom: 68px; } .signin .forestbox > div { max-height: calc(100vh - 124px); } ${look == 'village' ? '.signin form { padding-bottom: 126px !important; }' : ''} .skynote { padding-bottom: 68px !important; } }` }), bar);

	/* nothing here is a real router: buttons and links that would need one say so */
	const note = make('div', { role: 'status', hidden: true }); note.style.cssText = 'position:fixed;z-index:51;left:50%;bottom:66px;transform:translateX(-50%);padding:8px 14px;border-radius:10px;background:var(--floe);color:var(--ink);box-shadow:0 6px 30px var(--shade)'; document.body.append(note);
	let timer = 0; const say = () => { note.textContent = 'This is a demo without a router behind it.'; note.hidden = false; clearTimeout(timer); timer = setTimeout(() => { note.hidden = true; }, 2200); };
	document.addEventListener('click', e => { const a = e.target.closest('a[href="#"], .btn, .cbi-button'); if (a && a.id != 'menubutton' && !a.closest('.signin form')) { e.preventDefault(); say(); } });
})();
