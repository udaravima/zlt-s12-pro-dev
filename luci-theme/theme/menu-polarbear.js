'use strict';
'require baseclass';
'require rpc';
'require ui';

/* The polarbear theme's menu. Same job as LuCI's menu-bootstrap.js: main menu, tabs, modes.
   Extra: which way the house reaches the internet, and the day/night switch. */

const callDump = rpc.declare({ object: 'network.interface', method: 'dump', expect: { interface: [] } });

return baseclass.extend({
	__init__() {
		ui.menu.load().then((tree) => this.render(tree));
		this.renderDayNight();
		this.renderLinks();
	},

	render(tree) {
		let node = tree, url = '';

		this.renderModeMenu(tree);

		if (L.env.dispatchpath.length >= 3) {
			for (let i = 0; i < 3 && node; i++) {
				node = node.children[L.env.dispatchpath[i]];
				url = url + (url ? '/' : '') + L.env.dispatchpath[i];
			}

			if (node)
				this.renderTabMenu(node, url);
		}

		const button = document.querySelector('#menubutton'), nav = document.querySelector('#topmenu');
		button.addEventListener('click', () => {
			const open = nav.classList.toggle('open');
			button.setAttribute('aria-expanded', open);
		});
	},

	renderTabMenu(tree, url, level) {
		const container = document.querySelector('#tabmenu');
		const ul = E('ul', { 'class': 'tabs' });
		const children = ui.menu.getChildren(tree);
		let activeNode = null;

		children.forEach(child => {
			const isActive = (L.env.dispatchpath[3 + (level || 0)] == child.name);

			ul.appendChild(E('li', { 'class': 'tabmenu-item-%s %s'.format(child.name, isActive ? 'active' : '') }, [
				E('a', { 'href': L.url(url, child.name), 'aria-current': isActive ? 'page' : null }, [ _(child.title) ])
			]));

			if (isActive)
				activeNode = child;
		});

		if (ul.children.length == 0)
			return;

		container.appendChild(ul);
		container.style.display = '';

		if (activeNode)
			this.renderTabMenu(activeNode, url + '/' + activeNode.name, (level || 0) + 1);
	},

	renderMainMenu(tree, url) {
		const nav = document.querySelector('#topmenu');

		ui.menu.getChildren(tree).forEach(section => {
			const pages = ui.menu.getChildren(section);
			const here = (L.env.dispatchpath[1] == section.name);

			if (!pages.length) {
				nav.appendChild(E('a', { 'class': 'single', 'href': L.url(url, section.name), 'aria-current': here ? 'page' : null }, [ _(section.title) ]));
				return;
			}

			nav.appendChild(E('details', here ? { 'open': '' } : {}, [
				E('summary', {}, [ _(section.title) ]),
				E('ul', {}, pages.map(page => E('li', {}, [
					E('a', {
						'href': L.url(url, section.name, page.name),
						'aria-current': (here && L.env.dispatchpath[2] == page.name) ? 'page' : null
					}, [ _(page.title) ])
				])))
			]));
		});
	},

	renderModeMenu(tree) {
		const ul = document.querySelector('#modemenu');
		const children = ui.menu.getChildren(tree);

		children.forEach((child, index) => {
			const isActive = L.env.requestpath.length ? child.name === L.env.requestpath[0] : index === 0;

			ul.appendChild(E('li', { 'class': isActive ? 'active' : '' }, [ E('a', { 'href': L.url(child.name) }, [ _(child.title) ]) ]));

			if (isActive)
				this.renderMainMenu(child, child.name);
		});

		if (ul.children.length > 1)
			ul.style.display = '';
	},

	renderDayNight() {
		const box = document.querySelector('#daynight');
		const names = { auto: _('Auto'), day: _('Day'), night: _('Night') };
		const show = (mode) => box.querySelectorAll('button').forEach(b => b.setAttribute('aria-pressed', b.value == mode));

		Object.keys(names).forEach(mode => box.appendChild(E('button', {
			'type': 'button', 'value': mode, 'click': () => show(window.polarbearMode(mode))
		}, [ names[mode] ])));

		show(window.polarbearMode());
	},

	/* The links from /etc/config/luci. The one whose default route costs least carries the
	   traffic. Read when a page opens and when the tab comes back into view, not on a timer:
	   a timer would keep a forgotten tab signed in for ever. */
	renderLinks() {
		const ul = document.querySelector('#links');

		if (!ul)
			return;

		const wanted = ul.dataset.links.split('\n').map(l => l.split('=')).filter(l => l.length == 2 && l[0] && l[1]);
		const cost = (i) => Math.min(...(i.route || []).filter(r => r.mask === 0 && r.target == '0.0.0.0').map(r => r.metric ?? i.metric ?? 0));
		const update = () => callDump().then(list => {
			const rows = wanted.map(([ name, label ]) => {
				const i = list.find(x => x.interface == name);
				return { label, up: !!(i && i.up), cost: (i && i.up) ? cost(i) : Infinity };
			});
			const best = Math.min(...rows.map(r => r.cost));
			let used = false;

			if (!list.length)
				return;

			ul.replaceChildren(...rows.map(r => {
				const uses = !used && r.up && r.cost == best && best != Infinity;
				used = used || uses;
				return E('li', { 'class': uses ? 'used' : (r.up ? 'ready' : 'down') }, [
					uses ? _('%s in use').format(r.label) : (r.up ? _('%s ready').format(r.label) : _('%s down').format(r.label))
				]);
			}));
			ul.hidden = false;
		}).catch(() => { ul.hidden = true; });	/* a person without the right to see it sees nothing */

		update();
		document.addEventListener('visibilitychange', () => { if (!document.hidden) update(); });
	}
});
