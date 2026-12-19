// The settings page's "On your screen too" rows (in Chat overlays → Screen chat): your stream's own
// pets and Sintools Chat, drawn over your game where they are on stream, for your eyes only
// (obs-shared/sintools-chat/mirror.cpp).
//   GET  /settings/api/screenmirror           its state
//   POST /settings/api/screenmirror  {...}    a patch: on, pets, chat, screen, petsFps, chatFps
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
		<p class="muted small pane-intro"><b>On your screen too:</b> your stream's own pets and chat, over your game, where they are on stream. They're the same ones your viewers see, doing the same thing at the same moment. Clicks go through them, and your stream never sees them twice: they're left out of every capture.</p>
		<div class="set">
			<div class="set-name">Pets</div>
			<div class="set-hint" data-sm="petsHint">Your OBSPETS pets in the scene you're live on.</div>
			<div class="ctl"><label class="toggle" title="Pets on your screen"><input type="checkbox" data-sm="pets" aria-label="Pets on your screen"><span class="toggle-track"></span></label></div>
		</div>
		<div class="set">
			<div class="set-name">Chat</div>
			<div class="set-hint" data-sm="chatHint">Every Sintools Chat in the scene you're live on, in its look.</div>
			<div class="ctl"><label class="toggle" title="Chat on your screen"><input type="checkbox" data-sm="chat" aria-label="Chat on your screen"><span class="toggle-track"></span></label></div>
		</div>
		<div class="set" data-sm="petsFpsRow" hidden>
			<div class="set-name">Pets frame rate</div>
			<div class="set-hint" data-sm="petsFpsHint">How often your pets are drawn again on your screen. Lower is lighter on a slow PC.</div>
			<div class="ctl"><select data-sm="petsFps" aria-label="Pets frame rate on your screen"></select></div>
		</div>
		<div class="set" data-sm="chatFpsRow" hidden>
			<div class="set-name">Chat frame rate</div>
			<div class="set-hint" data-sm="chatFpsHint">How often your chat is drawn again on your screen. Lower is lighter on a slow PC.</div>
			<div class="ctl"><select data-sm="chatFps" aria-label="Chat frame rate on your screen"></select></div>
		</div>
		<div class="set" data-sm="onRow" hidden>
			<div class="set-name">Showing</div>
			<div class="set-hint" data-sm="onHint"></div>
			<div class="ctl"><label class="toggle" title="Show or hide them (the hotkey's switch)"><input type="checkbox" data-sm="on" aria-label="Showing on your screen"><span class="toggle-track"></span></label></div>
		</div>
		<div class="set" data-sm="screenRow">
			<div class="set-name">Screen</div>
			<div class="set-hint">Your canvas is fitted to it, centred, so they sit where they do on stream.</div>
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
		el(hint).textContent = obs && s[key] > obs
			? `OBS itself runs at ${obs} fps, so your ${what} get ${obs} here too.`
			: `How often your ${what} are drawn again on your screen. Lower is lighter on a slow PC.`;
	}

	function show() {
		if (!s) return;
		if (s.status === 'busy') return; // (OBS is busy or closing: keep what's shown)
		el('pets').checked = !!s.pets;
		el('chat').checked = !!s.chat;
		el('on').checked = !!s.on;
		const live = s.status === 'on' || s.status === 'empty';
		const f = s.found || {};
		el('petsHint').textContent = !s.pets ? 'Your OBSPETS pets in the scene you\'re live on.'
			: !live ? 'On.'
			: f.pets ? `On: ${count(f.pets, 'pet source', 'pet sources')} in your live scene.`
			: 'On, but your live scene has no OBSPETS source.';
		el('chatHint').textContent = !s.chat ? 'Every Sintools Chat in the scene you\'re live on, in its look.'
			: !live ? 'On.'
			: f.chat ? `On: ${count(f.chat, 'chat', 'chats')} in your live scene.`
			: 'On, but your live scene has no Sintools Chat.';
		el('onRow').hidden = !s.pets && !s.chat;
		const hotkey = s.runs === 'obspet' ? 'OBSPETS: show or hide your pets and chat on your screen'
			: 'Sintools: show or hide your pets and chat on your screen';
		el('onHint').textContent = s.status === 'failed'
			? "Windows wouldn't leave them out of captures, so they stay hidden (your stream would show them twice). It needs Windows 10 version 2004 or newer."
			: !s.on ? `Hidden. A hotkey can show them mid-game: OBS Settings → Hotkeys → ${hotkey}.`
			: `Over your game. Hotkey to hide them: OBS Settings → Hotkeys → ${hotkey}.`;
		el('screenRow').hidden = !s.pets && !s.chat;
		el('petsFpsRow').hidden = !s.pets;
		el('chatFpsRow').hidden = !s.chat;
		if (s.pets) fps('petsFps', 'petsFpsHint', 'pets');
		if (s.chat) fps('chatFps', 'chatFpsHint', 'chat lines');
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
	el('on').onchange = e => change({ on: e.target.checked });
	el('screen').onchange = e => change({ screen: e.target.value });
	el('petsFps').onchange = e => change({ petsFps: Number(e.target.value) });
	el('chatFps').onchange = e => change({ chatFps: Number(e.target.value) });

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
