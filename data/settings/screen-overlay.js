// The settings page's Screen overlay rows (in Chat overlays → Screen chat): Sintools' own window of
// chat over your game, which your stream can't see (src/screen/screen.cpp).
//   GET  /settings/api/screenoverlay              its state
//   POST /settings/api/screenoverlay  {...}       a patch: on, hideCapture, locked, moderating, opacity, follow, test
//   POST /settings/api/screenoverlay?do=look      its look in OBS (the source's Properties)
//   POST /settings/api/screenoverlay?do=center    back to the right of the main screen
'use strict';

(() => {
	const KEY = new URLSearchParams(location.search).get('k') || '';
	const box = document.getElementById('soRows');
	if (!box) return;

	let s = null;
	let busy = false;

	async function api(body, action) {
		const q = new URLSearchParams({ k: KEY, ...(action ? { do: action } : {}) });
		const r = await fetch(`/settings/api/screenoverlay?${q}`, {
			method: body !== undefined || action ? 'POST' : 'GET', cache: 'no-store',
			...(body !== undefined ? { body: JSON.stringify(body), headers: { 'Content-Type': 'application/json' } } : {}),
		});
		let j = {};
		try { j = await r.json(); } catch { /* not json */ }
		if (!r.ok || j.error) throw new Error(j.error || r.statusText || 'error');
		return j.screenOverlay;
	}

	box.innerHTML = `
		<p class="muted small pane-intro"><b>Built in:</b> Sintools puts your chat in a see-through window over your game. Clicks go through it to the game. Your stream doesn't see it, even with Display Capture.</p>
		<div class="set">
			<div class="set-name">Screen overlay</div>
			<div class="set-hint" data-so="onHint">Off.</div>
			<div class="ctl"><label class="toggle" title="Screen overlay on or off"><input type="checkbox" data-so="on" aria-label="Screen overlay"><span class="toggle-track"></span></label></div>
		</div>
		<div class="set">
			<div class="set-name">Hide it from your stream</div>
			<div class="set-hint" data-so="capHint">You see it. OBS, Discord's screen share and screenshots don't. Needs Windows 10 (2004) or newer.</div>
			<div class="ctl"><label class="toggle" title="Left out of every capture"><input type="checkbox" data-so="hideCapture" aria-label="Hide it from your stream"><span class="toggle-track"></span></label></div>
		</div>
		<div class="set">
			<div class="set-name">Place it</div>
			<div class="set-hint">Drag it to move it, and drag its corner to resize it. Right-click it for more. A hotkey can do this mid-game: OBS Settings → Hotkeys → <b>Sintools: move or resize the screen overlay</b>.</div>
			<div class="ctl"><button type="button" class="small primary" data-so="move">Move and resize</button><button type="button" class="small" data-so="center" title="Back to the right of your main screen">Reset place</button></div>
		</div>
		<div class="set">
			<div class="set-name">Moderate from it</div>
			<div class="set-hint">Click a message on it for Chat+'s viewer card: Delete, timeouts, Warn, Ban, Unban, Pop out. While you moderate, clicks land on it, not the game. It goes back to letting clicks through when you click <b>Done</b> on it, or after a minute without your mouse on it. Hotkey: <b>Sintools: moderate from the screen overlay</b>.</div>
			<div class="ctl"><button type="button" class="small" data-so="moderating">Moderate</button></div>
		</div>
		<div class="set">
			<div class="set-name">Made-up chat</div>
			<div class="set-hint">Sample messages, to see where it sits before chat starts.</div>
			<div class="ctl"><label class="toggle"><input type="checkbox" data-so="test" aria-label="Made-up chat"><span class="toggle-track"></span></label></div>
		</div>
		<div class="set">
			<div class="set-name">Opacity</div>
			<div class="set-hint">Lower lets more of the game show through.</div>
			<div class="ctl slider"><input type="range" min="20" max="100" step="5" data-so="opacity" aria-label="Screen overlay opacity"><span class="value" data-so="opacityVal"></span></div>
		</div>
		<div class="set">
			<div class="set-name">Its look</div>
			<div class="set-hint" data-so="lookHint"></div>
			<div class="ctl"><span class="seg" data-so="follow"><button type="button" data-v="1">Same as on stream</button><button type="button" data-v="0">Its own</button></span><button type="button" class="small" data-so="look">Edit its look</button></div>
		</div>
		<p class="muted small pane-intro" style="margin-top:14px"><b>Or in another app:</b></p>`;

	const el = k => box.querySelector(`[data-so="${k}"]`);

	function show() {
		if (!s) return;
		const failed = s.capture === 'failed';
		el('on').checked = !!s.on;
		el('onHint').textContent = !s.on ? 'Off.'
			: s.moderating ? 'On, moderating: click a message on it.'
			: s.locked ? 'On, over your game. Clicks go through it.'
			: 'On, ready to move: drag it into place, then click Done.';
		el('hideCapture').checked = !!s.hideCapture;
		el('capHint').textContent = failed
			? "Windows wouldn't hide it, so your stream can see it with Display Capture. It needs Windows 10 version 2004 or newer."
			: s.hideCapture ? "You see it. OBS, Discord's screen share and screenshots don't, even with Display Capture."
			: 'Shown in captures: Display Capture puts it on your stream.';
		el('capHint').classList.toggle('warn', failed);
		el('move').textContent = s.on && !s.locked ? 'Done' : 'Move and resize';
		el('moderating').textContent = s.moderating ? 'Stop moderating' : 'Moderate';
		el('moderating').classList.toggle('primary', !!s.moderating);
		el('test').checked = !!s.test;
		el('opacity').value = s.opacity;
		el('opacityVal').textContent = s.opacity + '%';
		for (const b of el('follow').querySelectorAll('button')) b.classList.toggle('on', b.dataset.v === (s.follow ? '1' : '0'));
		el('lookHint').textContent = s.follow
			? 'It looks like Sintools Chat on stream (On stream, above).'
			: 'Its own: Edit its look opens its settings in OBS.';
		el('look').hidden = !!s.follow;
		for (const k of ['move', 'center', 'look']) el(k).disabled = !s.on;
	}

	async function change(patch, action) {
		if (busy) return;
		busy = true;
		try {
			s = await api(action ? undefined : patch, action);
		} catch (e) {
			const t = document.getElementById('toast');
			if (t) { t.textContent = e.message; t.className = 'toast err'; t.hidden = false; setTimeout(() => { t.hidden = true; }, 3200); }
		}
		busy = false;
		show();
	}

	el('on').onchange = e => change({ on: e.target.checked });
	el('hideCapture').onchange = e => change({ hideCapture: e.target.checked });
	el('test').onchange = e => change({ test: e.target.checked });
	el('move').onclick = () => change(s && s.on ? { locked: !s.locked } : { on: true, locked: false });
	el('center').onclick = () => change(undefined, 'center');
	el('moderating').onclick = () => change({ moderating: !(s && s.moderating) });
	el('look').onclick = () => change(undefined, 'look');
	el('opacity').oninput = e => { el('opacityVal').textContent = e.target.value + '%'; };
	el('opacity').onchange = e => change({ opacity: Number(e.target.value) });
	for (const b of el('follow').querySelectorAll('button')) {
		b.onclick = () => { if (s && (b.dataset.v === '1') !== !!s.follow) change({ follow: b.dataset.v === '1' }); };
	}

	async function refresh() {
		if (busy || document.hidden) return;
		try { s = await api(); show(); } catch { /* OBS closed: the page says so */ }
	}
	refresh();
	setInterval(refresh, 3000); // (the hotkeys and the window's own menu change it too)
})();
