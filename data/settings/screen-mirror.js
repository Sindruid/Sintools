// The settings page's "On your screen too" rows (in Chat overlays → Screen chat): your stream's own
// pets, Sintools Chat and Sintools Alerts, drawn over your game where they are on stream, for your eyes only
// (obs-shared/sintools-chat/mirror.cpp).
//   GET  /settings/api/screenmirror           its state
//   POST /settings/api/screenmirror  {...}    a patch: on, pets, chat, alerts, screen, petsFps, chatFps, alertsFps
'use strict';

(() => {
	const KEY = new URLSearchParams(location.search).get('k') || '';
	const box = document.getElementById('smRows');
	if (!box) return;

	let s = null;
	let busy = false;

	async function api(body) {
		const r = await fetch(`/settings/api/screenmirror?${new URLSearchParams({ k: KEY })}`, {
			method: body !== undefined ? 'POST' : 'GET', cache: 'no-store',
			...(body !== undefined ? { body: JSON.stringify(body), headers: { 'Content-Type': 'application/json' } } : {}),
		});
		let j = {};
		try { j = await r.json(); } catch { /* not json */ }
		if (!r.ok || j.error) throw new Error(j.error || r.statusText || 'error');
		return j.mirror;
	}

	box.innerHTML = `
		<p class="muted small pane-intro"><b>On your screen too:</b> your live scene's pets, chat and alerts over your game, where they sit on stream. Click-through, and hidden from captures.</p>
		<div class="set">
			<div class="set-name">Pets</div>
			<div class="set-hint" data-sm="petsHint"></div>
			<div class="ctl"><label class="toggle" title="Pets on your screen"><input type="checkbox" data-sm="pets" aria-label="Pets on your screen"><span class="toggle-track"></span></label></div>
		</div>
		<div class="set">
			<div class="set-name">Chat</div>
			<div class="set-hint" data-sm="chatHint"></div>
			<div class="ctl"><label class="toggle" title="Chat on your screen"><input type="checkbox" data-sm="chat" aria-label="Chat on your screen"><span class="toggle-track"></span></label></div>
		</div>
		<div class="set">
			<div class="set-name">Alerts</div>
			<div class="set-hint" data-sm="alertsHint"></div>
			<div class="ctl"><label class="toggle" title="Alerts on your screen"><input type="checkbox" data-sm="alerts" aria-label="Alerts on your screen"><span class="toggle-track"></span></label></div>
		</div>
		<div class="set" data-sm="petsFpsRow" hidden>
			<div class="set-name">Pets frame rate</div>
			<div class="set-hint" data-sm="petsFpsHint"></div>
			<div class="ctl"><select data-sm="petsFps" aria-label="Pets frame rate on your screen"></select></div>
		</div>
		<div class="set" data-sm="chatFpsRow" hidden>
			<div class="set-name">Chat frame rate</div>
			<div class="set-hint" data-sm="chatFpsHint"></div>
			<div class="ctl"><select data-sm="chatFps" aria-label="Chat frame rate on your screen"></select></div>
		</div>
		<div class="set" data-sm="alertsFpsRow" hidden>
			<div class="set-name">Alerts frame rate</div>
			<div class="set-hint" data-sm="alertsFpsHint"></div>
			<div class="ctl"><select data-sm="alertsFps" aria-label="Alerts frame rate on your screen"></select></div>
		</div>
		<div class="set" data-sm="onRow" hidden>
			<div class="set-name">Showing</div>
			<div class="set-hint" data-sm="onHint"></div>
			<div class="ctl"><label class="toggle" title="Show or hide them (the hotkey's switch)"><input type="checkbox" data-sm="on" aria-label="Showing on your screen"><span class="toggle-track"></span></label></div>
		</div>
		<div class="set" data-sm="screenRow">
			<div class="set-name">Screen</div>
			<div class="set-hint">Your canvas is fitted to it.</div>
			<div class="ctl"><select data-sm="screen" aria-label="Screen to show them on"></select></div>
		</div>`;

	const el = k => box.querySelector(`[data-sm="${k}"]`);
	let screensKey = '';

	function screens() {
		const sel = el('screen');
		const list = s.screens || [];
		const key = JSON.stringify([list, s.screen]);
		if (key === screensKey || document.activeElement === sel) return;
		screensKey = key;
		sel.textContent = '';
		const opt = (v, t) => { const o = document.createElement('option'); o.value = v; o.textContent = t; sel.append(o); };
		opt('', 'Your main screen');
		for (const x of list) opt(x.id, x.label);
		if (s.screen && !list.some(x => x.id === s.screen)) opt(s.screen, 'A screen that isn\'t plugged in (main screen for now)');
		sel.value = s.screen || '';
	}

	const count = (n, one, many) => `${n} ${n === 1 ? one : many}`;

	// a frame rate's choices (OBS's own rate is the most it gets: higher ones say so)
	function fps(key, hint, what) {
		const sel = el(key);
		const list = s.fpsChoices || [60, 30, 20, 15, 10];
		const obs = s.obsFps || 0;
		if (sel.options.length !== list.length || sel.dataset.obs !== String(obs)) {
			sel.dataset.obs = String(obs);
			sel.textContent = '';
			for (const f of list) {
				const o = document.createElement('option');
				o.value = String(f);
				o.textContent = obs && f > obs ? `${f} fps (OBS runs at ${obs})` : `${f} fps`;
				sel.append(o);
			}
		}
		if (document.activeElement !== sel) sel.value = String(s[key]);
		el(hint).textContent = obs && s[key] > obs ? `Capped at OBS's ${obs} fps.` : 'Lower is lighter on your PC.';
	}

	function show() {
		if (!s) return;
		if (s.status === 'busy') return; // (OBS is busy or closing: keep what's shown)
		el('pets').checked = !!s.pets;
		el('chat').checked = !!s.chat;
		el('alerts').checked = !!s.alerts;
		el('on').checked = !!s.on;
		const live = s.status === 'on' || s.status === 'empty';
		const f = s.found || {};
		el('petsHint').textContent = !s.pets || !live ? ''
			: f.pets ? `${count(f.pets, 'pet source', 'pet sources')} in your live scene.`
			: 'None in your live scene.';
		el('chatHint').textContent = !s.chat || !live ? ''
			: f.chat ? `${count(f.chat, 'chat', 'chats')} in your live scene.`
			: 'None in your live scene.';
		el('alertsHint').textContent = !s.alerts || !live ? 'Only the picture: the sound plays once, from OBS.'
			: f.alerts ? `${count(f.alerts, 'alerts source', 'alerts sources')} in your live scene.`
			: 'No Sintools Alerts in your live scene.';
		const any = s.pets || s.chat || s.alerts;
		el('onRow').hidden = !any;
		el('onHint').textContent = s.status === 'failed'
			? (s.oldWindows ? "Windows couldn't hide them from captures, so they stay off. Needs Windows 10 (2004) or newer."
				: `Windows wouldn't hide them from captures (error ${s.error || '?'}), so they stay off.`)
			: s.on ? '' : 'Hidden.';
		el('onHint').classList.toggle('warn', s.status === 'failed');
		el('screenRow').hidden = !any;
		el('petsFpsRow').hidden = !s.pets;
		el('chatFpsRow').hidden = !s.chat;
		el('alertsFpsRow').hidden = !s.alerts;
		if (s.pets) fps('petsFps', 'petsFpsHint', 'pets');
		if (s.chat) fps('chatFps', 'chatFpsHint', 'chat lines');
		if (s.alerts) fps('alertsFps', 'alertsFpsHint', 'alerts');
		screens();
	}

	async function change(patch) {
		busy = true;
		try {
			s = await api(patch);
		} catch (e) {
			console.warn('screen mirror:', e);
		}
		busy = false;
		show();
	}

	el('pets').onchange = e => change({ pets: e.target.checked });
	el('chat').onchange = e => change({ chat: e.target.checked });
	el('alerts').onchange = e => change({ alerts: e.target.checked });
	el('on').onchange = e => change({ on: e.target.checked });
	el('screen').onchange = e => change({ screen: e.target.value });
	el('petsFps').onchange = e => change({ petsFps: Number(e.target.value) });
	el('chatFps').onchange = e => change({ chatFps: Number(e.target.value) });
	el('alertsFps').onchange = e => change({ alertsFps: Number(e.target.value) });

	async function refresh() {
		if (busy || document.hidden) return;
		try {
			s = await api();
			show();
		} catch { /* OBS closing: the page says so elsewhere */ }
	}
	refresh();
	setInterval(refresh, 3000);
})();
