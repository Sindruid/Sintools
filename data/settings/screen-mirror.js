// Live Scene Mirror: draws your live OBS scene's pets, Sintools Chat and Sintools Alerts over your game
// at their stream positions, click-through and hidden from capture (obs-shared/sintools-chat/mirror.cpp).
// Syncs three surfaces:
//   #smRows          Full Live Scene Mirror card (Screen Overlay page)
//   #alScreenMirror  Inline "Show Alerts on Your Screen" bar (Alerts page)
//   #clScreenMirror  Inline "Show Stream Chat on Your Screen" bar (Stream Chat page)
'use strict';

(() => {
	const KEY = new URLSearchParams(location.search).get('k') || '';
	const box = document.getElementById('smRows');
	const alBar = document.getElementById('alScreenMirror');
	const clBar = document.getElementById('clScreenMirror');
	if (!box && !alBar && !clBar) return;

	let s = null;
	let committed = null; // the last state OBS confirmed (what a failed save goes back to)
	let busy = 0;
	let chain = Promise.resolve();
	let savedTimer = null;
	let toastTimer = null;

	function saved(kind, text) {
		const el = document.getElementById('saved');
		if (!el) return;
		clearTimeout(savedTimer);
		el.className = 'saved ' + kind;
		el.textContent = text;
		if (kind === 'ok') savedTimer = setTimeout(() => el.classList.add('fade'), 1600);
	}

	function toast(text, err = false) {
		const t = document.getElementById('toast');
		if (!t) return;
		t.textContent = text;
		t.className = 'toast' + (err ? ' err' : '');
		t.hidden = false;
		clearTimeout(toastTimer);
		toastTimer = setTimeout(() => { t.classList.add('out'); setTimeout(() => { t.hidden = true; }, 400); }, 3200);
	}

	async function api(body) {
		const r = await fetch(`/settings/api/screenmirror?${new URLSearchParams({ k: KEY })}`, {
			method: body !== undefined ? 'POST' : 'GET', cache: 'no-store',
			...(body !== undefined ? { body: JSON.stringify(body), headers: { 'Content-Type': 'application/json' } } : {}),
		});
		let j = {};
		try { j = await r.json(); } catch { /* not json */ }
		if (!r.ok || j.error) throw Object.assign(new Error(j.error || r.statusText || 'error'), { status: r.status });
		return j.mirror;
	}

	if (box) {
		box.innerHTML = `
			<div class="set">
				<div class="set-name">Show Pets on Your Screen</div>
				<div class="set-hint" data-sm="petsHint"></div>
				<div class="ctl"><select data-sm="petsFps" aria-label="Pets frame rate" hidden></select><label class="toggle"><input type="checkbox" data-sm="pets" aria-label="Show Pets on Your Screen"><span class="toggle-track"></span></label></div>
			</div>
			<div class="set">
				<div class="set-name">Show Stream Chat on Your Screen</div>
				<div class="set-hint" data-sm="chatHint"></div>
				<div class="ctl"><select data-sm="chatFps" aria-label="Stream Chat frame rate" hidden></select><label class="toggle"><input type="checkbox" data-sm="chat" aria-label="Show Stream Chat on Your Screen"><span class="toggle-track"></span></label></div>
			</div>
			<div class="set">
				<div class="set-name">Show Alerts on Your Screen</div>
				<div class="set-hint" data-sm="alertsHint"></div>
				<div class="ctl"><select data-sm="alertsFps" aria-label="Alerts frame rate" hidden></select><label class="toggle"><input type="checkbox" data-sm="alerts" aria-label="Show Alerts on Your Screen"><span class="toggle-track"></span></label></div>
			</div>
			<div class="set" data-sm="screenRow" hidden>
				<div class="set-name">Display</div>
				<div class="ctl"><select data-sm="screen" aria-label="Display"></select></div>
			</div>
			<div class="set" data-sm="onRow" hidden>
				<div class="set-name">Mirror Visible</div>
				<div class="set-hint" data-sm="onHint"></div>
				<div class="ctl"><label class="toggle"><input type="checkbox" data-sm="on" aria-label="Mirror Visible"><span class="toggle-track"></span></label></div>
			</div>`;
	}

	function buildInlineBar(host, kind, title) {
		if (!host) return null;
		host.innerHTML = `
			<div class="sm-bar" data-bar="${kind}">
				<div>
					<div class="sm-bar-title">${title}</div>
					<div class="sm-bar-meta" data-meta="${kind}"></div>
				</div>
				<div class="sm-bar-ctls">
					<button type="button" class="small primary" data-bar-unhide="${kind}" hidden>Show Mirror</button>
					<select data-bar-fps="${kind}" aria-label="${title} frame rate" hidden></select>
					<select data-bar-screen="${kind}" aria-label="Display" hidden></select>
					<button type="button" class="small ghost" data-bar-more="${kind}">Screen Overlay</button>
					<label class="toggle"><input type="checkbox" data-bar-on="${kind}" aria-label="${title}"><span class="toggle-track"></span></label>
				</div>
			</div>`;
		const onEl = host.querySelector(`[data-bar-on="${kind}"]`);
		const fpsEl = host.querySelector(`[data-bar-fps="${kind}"]`);
		const scrEl = host.querySelector(`[data-bar-screen="${kind}"]`);
		const unhideEl = host.querySelector(`[data-bar-unhide="${kind}"]`);
		onEl.disabled = true;
		onEl.onchange = e => change({ [kind]: e.target.checked });
		fpsEl.onchange = e => change({ [kind + 'Fps']: Number(e.target.value) });
		scrEl.onchange = e => change({ screen: e.target.value });
		unhideEl.onclick = () => change({ on: true });
		host.querySelector(`[data-bar-more="${kind}"]`).onclick = () => {
			if (window.SINTOOLS_GOTO) window.SINTOOLS_GOTO('mirror');
			else document.querySelector('#pages [data-go="screenoverlay"]')?.click();
		};
		return {
			wrap: host.querySelector(`[data-bar="${kind}"]`),
			meta: host.querySelector(`[data-meta="${kind}"]`),
			onEl, fpsEl, scrEl, unhideEl,
		};
	}

	const bars = {
		alerts: buildInlineBar(alBar, 'alerts', 'Show Alerts on Your Screen'),
		chat: buildInlineBar(clBar, 'chat', 'Show Stream Chat on Your Screen'),
	};

	const el = k => box?.querySelector(`[data-sm="${k}"]`);
	const count = (n, one, many) => `${n} ${n === 1 ? one : many} in live scene`;

	// force: also reset a focused dropdown (a failed save, where it still has focus)
	function fillScreens(sel, force) {
		if (!sel || (!force && document.activeElement === sel)) return;
		const list = s.screens || [];
		const key = JSON.stringify([list, s.screen]);
		if (sel.dataset.key === key) { sel.value = s.screen || ''; return; }
		sel.dataset.key = key;
		sel.textContent = '';
		const opt = (v, t) => { const o = document.createElement('option'); o.value = v; o.textContent = t; sel.append(o); };
		opt('', 'Primary Display');
		for (const x of list) opt(x.id, x.label);
		if (s.screen && !list.some(x => x.id === s.screen)) opt(s.screen, 'Disconnected display (using primary)');
		sel.value = s.screen || '';
	}

	function fillFps(sel, value, force) {
		if (!sel) return;
		const list = s.fpsChoices || [60, 30, 20, 15, 10];
		const obs = s.obsFps || 0;
		const key = JSON.stringify([list, obs]);
		if (sel.dataset.key !== key) {
			sel.dataset.key = key;
			sel.textContent = '';
			for (const f of list) {
				const o = document.createElement('option');
				o.value = String(f);
				o.textContent = obs && f > obs ? `${f} fps (OBS ${obs})` : `${f} fps`;
				sel.append(o);
			}
		}
		if (force || document.activeElement !== sel) sel.value = String(value);
	}

	function failMsg() {
		return s.oldWindows
			? 'Hiding from capture needs Windows 10 (2004) or newer. Mirror turned off.'
			: `Couldn't hide the mirror from capture (error ${s.error || '?'}). Mirror turned off.`;
	}

	// The mirror's show/hide hotkey, as OBS Settings → Hotkeys lists it (mirror.cpp registers it).
	const hotkeyName = () => s.runs === 'obspet'
		? 'OBSPETS: show or hide your pets and chat on your screen'
		: 'Sintools: show or hide your pets, chat and alerts on your screen';

	function show(force) {
		if (!s || s.status === 'busy') return;
		const live = s.status === 'on' || s.status === 'empty';
		const failed = s.status === 'failed';
		const f = s.found || {};
		const any = !!(s.pets || s.chat || s.alerts);

		if (box) {
			for (const k of ['pets', 'chat', 'alerts', 'on']) el(k).disabled = false;
			el('pets').checked = !!s.pets;
			el('chat').checked = !!s.chat;
			el('alerts').checked = !!s.alerts;
			el('on').checked = !!s.on;

			el('petsHint').textContent = !s.pets || !live ? ''
				: f.pets ? count(f.pets, 'pet source', 'pet sources')
				: 'No OBSPETS source in live scene.';
			el('petsHint').classList.toggle('warn', !!(s.pets && live && !f.pets));
			el('chatHint').textContent = !s.chat || !live ? ''
				: f.chat ? count(f.chat, 'chat source', 'chat sources')
				: 'No Sintools Chat source in live scene.';
			el('chatHint').classList.toggle('warn', !!(s.chat && live && !f.chat));
			el('alertsHint').textContent = !s.alerts ? 'Visual only — audio still plays from OBS.'
				: !live ? ''
				: f.alerts ? count(f.alerts, 'alerts source', 'alerts sources')
				: 'No Sintools Alerts source in live scene.';
			el('alertsHint').classList.toggle('warn', !!(s.alerts && live && !f.alerts));

			el('petsFps').hidden = !s.pets;
			el('chatFps').hidden = !s.chat;
			el('alertsFps').hidden = !s.alerts;
			if (s.pets) fillFps(el('petsFps'), s.petsFps, force);
			if (s.chat) fillFps(el('chatFps'), s.chatFps, force);
			if (s.alerts) fillFps(el('alertsFps'), s.alertsFps, force);

			el('screenRow').hidden = !any;
			el('onRow').hidden = !any;
			el('onHint').textContent = failed ? failMsg() : `Hotkey: OBS Settings → Hotkeys → "${hotkeyName()}".`;
			el('onHint').classList.toggle('warn', failed);
			fillScreens(el('screen'), force);
		}

		for (const [kind, b] of Object.entries(bars)) {
			if (!b) continue;
			const on = !!s[kind];
			b.onEl.disabled = false;
			b.wrap.classList.toggle('on', on && !!s.on && !failed);
			b.onEl.checked = on;
			b.unhideEl.hidden = !(on && !s.on && !failed);
			b.fpsEl.hidden = !on;
			b.scrEl.hidden = !on;
			if (on) {
				fillFps(b.fpsEl, s[kind + 'Fps'], force);
				fillScreens(b.scrEl, force);
			}
			const n = f[kind] || 0;
			const srcLabel = kind === 'alerts' ? 'Sintools Alerts' : 'Sintools Chat';
			let text = '', warn = false;
			if (!on) {
				text = 'Click-through over your game, hidden from capture.';
			} else if (failed) {
				text = failMsg();
				warn = true;
			} else if (!s.on) {
				text = 'Mirror hidden. Turn on Mirror Visible or press its hotkey.';
				warn = true;
			} else if (live && !n) {
				text = `No ${srcLabel} source in live scene.`;
				warn = true;
			} else if (live) {
				text = `Showing ${count(n, 'source', 'sources')}${kind === 'alerts' ? ' (visual only)' : ''}.`;
			}
			b.meta.textContent = text;
			b.meta.classList.toggle('warn', warn);
		}
	}

	function change(patch) {
		if (!s) return;
		s = { ...s, ...patch };
		// The backend (mirror.cpp patch_ui) unhides the mirror when a layer is turned on: match it,
		// so the bar doesn't flash "hidden" until the reply arrives.
		if ((patch.pets || patch.chat || patch.alerts) && !('on' in patch)) s.on = true;
		show();
		saved('busy', 'Saving…');
		busy++;
		chain = chain.then(async () => {
			let failed = false;
			try {
				const res = await api(patch);
				if (res) committed = res;
				if (busy === 1 && res) s = res;
				saved('ok', 'Saved');
			} catch (e) {
				failed = true;
				if (busy === 1 && committed) s = committed;
				saved('err', e.status ? 'Not saved' : "Can't reach OBS");
				toast(e.message || "Can't reach OBS", true);
			} finally {
				busy--;
				show(failed);
			}
		});
	}

	if (box) {
		for (const k of ['pets', 'chat', 'alerts', 'on']) el(k).disabled = true;
		el('pets').onchange = e => change({ pets: e.target.checked });
		el('chat').onchange = e => change({ chat: e.target.checked });
		el('alerts').onchange = e => change({ alerts: e.target.checked });
		el('on').onchange = e => change({ on: e.target.checked });
		el('screen').onchange = e => change({ screen: e.target.value });
		el('petsFps').onchange = e => change({ petsFps: Number(e.target.value) });
		el('chatFps').onchange = e => change({ chatFps: Number(e.target.value) });
		el('alertsFps').onchange = e => change({ alertsFps: Number(e.target.value) });
	}

	async function refresh() {
		if (busy || document.hidden) return;
		// Only while one of its cards or bars is showing (and once at load, to fill them).
		if (s && ![box, alBar, clBar].some(h => h && h.offsetParent)) return;
		try {
			const res = await api();
			if (res) committed = res;
			if (!busy && res) { s = res; show(); }
		} catch { /* OBS closing */ }
	}
	refresh();
	setInterval(refresh, 3000);
	document.addEventListener('visibilitychange', () => { if (!document.hidden) refresh(); });
	window.addEventListener('focus', refresh);
	window.addEventListener('sintools-page', () => refresh());
})();
