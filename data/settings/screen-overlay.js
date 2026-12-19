// The settings page's Screen overlay rows (in Chat overlays → Screen chat): Sintools' own window of
// chat over your game, which your stream can't see (src/screen/screen.cpp).
//   GET  /settings/api/screenoverlay              its state
//   POST /settings/api/screenoverlay  {...}       a patch: on, hideCapture, locked, moderating, opacity, fps, follow, test,
//                                                 show (chat | url | source), url, source (a source's or scene's name)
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
		<p class="muted small pane-intro"><b>Built in:</b> Sintools puts your chat in a see-through window over your game. It can show a web page or one of your OBS sources instead. Clicks go through it to the game. Your stream doesn't see it, even with Display Capture.</p>
		<div class="set">
			<div class="set-name">Screen overlay</div>
			<div class="set-hint" data-so="onHint">Off.</div>
			<div class="ctl"><label class="toggle" title="Screen overlay on or off"><input type="checkbox" data-so="on" aria-label="Screen overlay"><span class="toggle-track"></span></label></div>
		</div>
		<div class="set">
			<div class="set-name">What it shows</div>
			<div class="set-hint" data-so="showHint"></div>
			<div class="ctl"><span class="seg" data-so="show"><button type="button" data-v="chat">Chat</button><button type="button" data-v="url">A link</button><button type="button" data-v="source">An OBS source</button></span></div>
		</div>
		<div class="set" data-so="urlRow" hidden>
			<div class="set-name">Link</div>
			<div class="set-hint" data-so="urlHint">A web page, like an alerts or chat link from another service, or an .html file on this PC. Its sound goes only to OBS's monitoring device (OBS Settings → Audio), not into what OBS streams.</div>
			<div class="ctl"><input type="text" data-so="url" placeholder="https://..." aria-label="Link to show" spellcheck="false" autocomplete="off" style="min-width:260px"><button type="button" class="small primary" data-so="urlGo">Show it</button></div>
		</div>
		<div class="set" data-so="srcRow" hidden>
			<div class="set-name">Source</div>
			<div class="set-hint" data-so="srcHint">Any source or scene in OBS, as it looks in OBS, fitted into the window. It doesn't have to be in a scene you're live on.</div>
			<div class="ctl"><select data-so="source" aria-label="Source to show"></select></div>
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
		<div class="set" data-so="modRow">
			<div class="set-name">Moderate from it</div>
			<div class="set-hint">Click a message on it for Chat+'s viewer card: Delete, timeouts, Warn, Ban, Unban, Pop out. While you moderate, clicks land on it, not the game. It goes back to letting clicks through when you click <b>Done</b> on it, or after a minute without your mouse on it. Hotkey: <b>Sintools: moderate from the screen overlay</b>.</div>
			<div class="ctl"><button type="button" class="small" data-so="moderating">Moderate</button></div>
		</div>
		<div class="set" data-so="testRow">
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
			<div class="set-name">Frame rate</div>
			<div class="set-hint">How often it's drawn again. Lower is lighter on a slow PC.</div>
			<div class="ctl"><select data-so="fps" aria-label="Screen overlay frame rate">${[60, 30, 20, 15, 10].map(f => `<option value="${f}">${f} fps</option>`).join('')}</select></div>
		</div>
		<div class="set" data-so="lookRow">
			<div class="set-name">Its look</div>
			<div class="set-hint" data-so="lookHint"></div>
			<div class="ctl"><span class="seg" data-so="follow"><button type="button" data-v="1">Same as on stream</button><button type="button" data-v="0">Its own</button></span><button type="button" class="small" data-so="look">Edit its look</button></div>
		</div>
		<p class="muted small pane-intro" style="margin-top:14px"><b>Or in another app:</b></p>`;

	const el = k => box.querySelector(`[data-so="${k}"]`);
	let urlDirty = false; // typed in, not sent yet: the refresh leaves it alone
	let srcList = '';     // the source list shown (redrawn only when it changes)

	function sources() {
		const sel = el('source');
		const list = s.sources || [];
		const key = JSON.stringify([list, s.source]);
		if (key === srcList || document.activeElement === sel) return;
		srcList = key;
		sel.textContent = '';
		const opt = (v, t) => { const o = document.createElement('option'); o.value = v; o.textContent = t; sel.append(o); return o; };
		opt('', 'Pick a source...');
		const groups = [['Scenes', list.filter(x => x.scene)], ['Sources', list.filter(x => !x.scene)]];
		for (const [label, xs] of groups) {
			if (!xs.length) continue;
			const g = document.createElement('optgroup');
			g.label = label;
			for (const x of xs) { const o = document.createElement('option'); o.value = x.name; o.textContent = x.name; g.append(o); }
			sel.append(g);
		}
		if (s.source && !list.some(x => x.name === s.source)) opt(s.source, s.source + ' (not in OBS now)');
		sel.value = s.source || '';
	}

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
		if (document.activeElement !== el('fps')) el('fps').value = String(s.fps || 30);
		for (const b of el('follow').querySelectorAll('button')) b.classList.toggle('on', b.dataset.v === (s.follow ? '1' : '0'));
		const mode = s.show || 'chat';
		for (const b of el('show').querySelectorAll('button')) b.classList.toggle('on', b.dataset.v === mode);
		el('showHint').textContent = mode === 'url' ? 'A web page from a link.'
			: mode === 'source' ? 'One of your OBS sources or scenes.'
			: 'Your chat, from Sintools Chat.';
		el('urlRow').hidden = mode !== 'url';
		el('srcRow').hidden = mode !== 'source';
		for (const k of ['modRow', 'testRow']) el(k).hidden = mode !== 'chat';
		if (!urlDirty && document.activeElement !== el('url')) el('url').value = s.url || '';
		el('urlHint').textContent = s.browser === false
			? "OBS has no Browser source here, so it can't show a web page."
			: 'A web page, like an alerts or chat link from another service, or an .html file on this PC. Its sound goes only to OBS\'s monitoring device (OBS Settings → Audio), not into what OBS streams.';
		el('urlHint').classList.toggle('warn', s.browser === false);
		sources();
		el('srcHint').textContent = s.source && !s.sourceFound
			? `There's no source called "${s.source}" in OBS right now. It shows up again once there is.`
			: 'Any source or scene in OBS, as it looks in OBS, fitted into the window. It doesn\'t have to be in a scene you\'re live on.';
		el('srcHint').classList.toggle('warn', !!(s.source && !s.sourceFound));
		el('lookHint').textContent = mode === 'url' ? "The page's settings in OBS: its size, custom CSS, and more."
			: mode === 'source' ? "The source's own settings in OBS. They change it on stream too."
			: s.follow
			? 'It looks like Sintools Chat on stream (On stream, above).'
			: 'Its own: Edit its look opens its settings in OBS.';
		el('follow').hidden = mode !== 'chat';
		el('look').hidden = mode === 'chat' && !!s.follow;
		el('look').textContent = mode === 'chat' ? 'Edit its look' : 'Open its settings';
		for (const k of ['move', 'center', 'look']) el(k).disabled = !s.on;
		if (mode === 'source' && !s.sourceFound) el('look').disabled = true;
	}

	function toast(msg) {
		const t = document.getElementById('toast');
		if (t) { t.textContent = msg; t.className = 'toast err'; t.hidden = false; setTimeout(() => { t.hidden = true; }, 3200); }
	}

	async function change(patch, action) {
		if (busy) return;
		busy = true;
		try {
			s = await api(action ? undefined : patch, action);
			if (s && s.notice) toast(s.notice);
		} catch (e) {
			toast(e.message);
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
	el('fps').onchange = e => change({ fps: Number(e.target.value) });
	for (const b of el('show').querySelectorAll('button')) {
		b.onclick = () => { if (s && b.dataset.v !== (s.show || 'chat')) change({ show: b.dataset.v }); };
	}
	const sendUrl = () => { urlDirty = false; change({ url: el('url').value.trim() }); };
	el('url').oninput = () => { urlDirty = true; };
	el('url').onkeydown = e => { if (e.key === 'Enter') sendUrl(); };
	el('urlGo').onclick = sendUrl;
	el('source').onchange = e => { srcList = ''; change({ source: e.target.value }); };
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
