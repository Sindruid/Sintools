// The settings page's Screen overlay section: Sintools' own click-through window over your game
// (chat, a web page or an OBS source), which your stream can't see (src/screen/screen.cpp).
//   GET  /settings/api/screenoverlay              its state
//   POST /settings/api/screenoverlay  {...}       a patch: on, hideCapture, locked, moderating, opacity, fps, follow, test,
//                                                 show (chat | url | source), url, source (a source's or scene's name),
//                                                 hotkeys: {toggle|move|moderate: {key: "OBS_KEY_F8", control, alt, shift} | {clear: true}}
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
		<div class="set">
			<div class="set-name">Show it</div>
			<div class="set-hint" data-so="onHint"></div>
			<div class="ctl"><label class="toggle" title="Screen overlay on or off"><input type="checkbox" data-so="on" aria-label="Screen overlay"><span class="toggle-track"></span></label></div>
		</div>
		<div class="set">
			<div class="set-name">Show or hide hotkey</div>
			<div class="set-hint">Press once to show it, again to hide it.</div>
			<div class="ctl"><button type="button" class="small hk" data-hk="toggle"></button><button type="button" class="small ghost" data-hk-clear="toggle" title="Remove the hotkey">Clear</button></div>
		</div>
		<div class="set">
			<div class="set-name">What it shows</div>
			<div class="ctl"><span class="seg" data-so="show"><button type="button" data-v="chat">Chat</button><button type="button" data-v="url">A link</button><button type="button" data-v="source">An OBS source</button></span></div>
		</div>
		<div class="set" data-so="urlRow" hidden>
			<div class="set-name">Link</div>
			<div class="set-hint" data-so="urlHint"></div>
			<div class="ctl"><input type="text" data-so="url" placeholder="https://..." aria-label="Link to show" spellcheck="false" autocomplete="off" style="min-width:260px"><button type="button" class="small primary" data-so="urlGo">Show it</button></div>
		</div>
		<div class="set" data-so="srcRow" hidden>
			<div class="set-name">Source</div>
			<div class="set-hint" data-so="srcHint"></div>
			<div class="ctl"><select data-so="source" aria-label="Source to show"></select></div>
		</div>
		<div class="set">
			<div class="set-name">Hide it from your stream</div>
			<div class="set-hint" data-so="capHint"></div>
			<div class="ctl"><label class="toggle" title="Left out of every capture"><input type="checkbox" data-so="hideCapture" aria-label="Hide it from your stream"><span class="toggle-track"></span></label></div>
		</div>
		<div class="set">
			<div class="set-name">Place it</div>
			<div class="set-hint">Drag to move, drag the corner to scale, right-click for more. Its chat's shape, size and scale: Chat look, <b>Size</b>.</div>
			<div class="ctl"><button type="button" class="small primary" data-so="move">Move and scale</button><button type="button" class="small" data-so="center" title="Back to the right of your main screen">Reset place</button></div>
		</div>
		<div class="set">
			<div class="set-name">Move and scale hotkey</div>
			<div class="set-hint">Press once to unlock it, again to lock it.</div>
			<div class="ctl"><button type="button" class="small hk" data-hk="move"></button><button type="button" class="small ghost" data-hk-clear="move" title="Remove the hotkey">Clear</button></div>
		</div>
		<div class="set" data-so="modRow">
			<div class="set-name">Moderate from it</div>
			<div class="set-hint">Click a message for the viewer card. Stops on <b>Done</b>, or after a minute idle.</div>
			<div class="ctl"><button type="button" class="small" data-so="moderating">Moderate</button></div>
		</div>
		<div class="set" data-so="modHkRow">
			<div class="set-name">Moderate hotkey</div>
			<div class="set-hint">Press to start moderating, again to stop.</div>
			<div class="ctl"><button type="button" class="small hk" data-hk="moderate"></button><button type="button" class="small ghost" data-hk-clear="moderate" title="Remove the hotkey">Clear</button></div>
		</div>
		<div class="set" data-so="testRow">
			<div class="set-name">Made-up chat</div>
			<div class="set-hint">Sample messages, for placing it.</div>
			<div class="ctl"><label class="toggle"><input type="checkbox" data-so="test" aria-label="Made-up chat"><span class="toggle-track"></span></label></div>
		</div>
		<div class="set">
			<div class="set-name">Opacity</div>
			<div class="ctl slider"><input type="range" min="20" max="100" step="5" data-so="opacity" aria-label="Screen overlay opacity"><span class="value" data-so="opacityVal"></span></div>
		</div>
		<div class="set">
			<div class="set-name">Frame rate</div>
			<div class="set-hint">Lower is lighter on your PC.</div>
			<div class="ctl"><select data-so="fps" aria-label="Screen overlay frame rate">${[60, 30, 20, 15, 10].map(f => `<option value="${f}">${f} fps</option>`).join('')}</select></div>
		</div>
		<div class="set" data-so="lookRow">
			<div class="set-name">Its look</div>
			<div class="set-hint" data-so="lookHint"></div>
			<div class="ctl"><span class="seg" data-so="follow"><button type="button" data-v="1">Same as on stream</button><button type="button" data-v="0">Its own</button></span><button type="button" class="small" data-so="look">Edit its look</button></div>
		</div>`;

	const el = k => box.querySelector(`[data-so="${k}"]`);
	let liveOwn = []; // names of the chats on stream that don't use the shared look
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
		const failed = s.capture === 'failed', black = s.capture === 'black';
		el('on').checked = !!s.on;
		el('onHint').textContent = !s.on ? ''
			: s.moderating ? 'Moderating: click a message.'
			: s.locked ? ''
			: 'Drag it into place, then click Done.';
		el('hideCapture').checked = !!s.hideCapture;
		el('capHint').textContent = failed
			? `Windows wouldn't hide it from captures (error ${s.captureError || '?'}), so it's see-through until it does. Untick this to see it anyway (then your stream shows it too).`
			: black ? 'This Windows is older than 10 (2004), so captures show a black box where it is.'
			: s.hideCapture ? 'Captures and screen shares can\'t see it.'
			: 'Display Capture will show it on stream.';
		el('capHint').classList.toggle('warn', failed || black);
		el('move').textContent = s.on && !s.locked ? 'Done' : 'Move and scale';
		hotkeys();
		el('moderating').textContent = s.moderating ? 'Stop moderating' : 'Moderate';
		el('moderating').classList.toggle('primary', !!s.moderating);
		el('test').checked = !!s.test;
		el('opacity').value = s.opacity;
		el('opacityVal').textContent = s.opacity + '%';
		if (document.activeElement !== el('fps')) el('fps').value = String(s.fps || 30);
		for (const b of el('follow').querySelectorAll('button')) b.classList.toggle('on', b.dataset.v === (s.follow ? '1' : '0'));
		const mode = s.show || 'chat';
		for (const b of el('show').querySelectorAll('button')) b.classList.toggle('on', b.dataset.v === mode);
		el('urlRow').hidden = mode !== 'url';
		el('srcRow').hidden = mode !== 'source';
		for (const k of ['modRow', 'modHkRow', 'testRow']) el(k).hidden = mode !== 'chat';
		if (!urlDirty && document.activeElement !== el('url')) el('url').value = s.url || '';
		el('urlHint').textContent = s.browser === false
			? "OBS has no Browser source, so it can't show a web page."
			: 'A web page or an .html file. Its sound plays only on your monitoring device.';
		el('urlHint').classList.toggle('warn', s.browser === false);
		sources();
		el('srcHint').textContent = s.source && !s.sourceFound
			? `"${s.source}" isn't in OBS right now.`
			: 'Any source or scene, fitted to the window.';
		el('srcHint').classList.toggle('warn', !!(s.source && !s.sourceFound));
		el('lookHint').textContent = mode === 'url' ? "The page's size, CSS and more."
			: mode === 'source' ? 'Changes it on stream too.'
			: !s.follow ? ''
			: liveOwn.length
			? `${liveOwn.join(', ')} on stream ${liveOwn.length === 1 ? 'has its' : 'have their'} own look, so ${liveOwn.length === 1 ? "it doesn't" : "they don't"} match.`
			: '';
		el('lookHint').classList.toggle('warn', mode === 'chat' && !!s.follow && liveOwn.length > 0);
		el('follow').hidden = mode !== 'chat';
		el('look').hidden = mode === 'chat' && !!s.follow;
		el('look').textContent = mode === 'chat' ? 'Edit its look' : 'Open its settings';
		for (const k of ['move', 'center', 'look']) el(k).disabled = !s.on;
		if (mode === 'source' && !s.sourceFound) el('look').disabled = true;
	}

	// The hotkeys: click one, then press the keys. Esc cancels; Backspace or Delete removes it.
	let recording = null; // which one is waiting for keys
	const CODES = {
		Space: 'SPACE', Insert: 'INSERT', Delete: 'DELETE', Home: 'HOME', End: 'END', PageUp: 'PAGEUP', PageDown: 'PAGEDOWN',
		ArrowUp: 'UP', ArrowDown: 'DOWN', ArrowLeft: 'LEFT', ArrowRight: 'RIGHT', Enter: 'RETURN', Tab: 'TAB',
		Pause: 'PAUSE', ScrollLock: 'SCROLLLOCK', PrintScreen: 'PRINT', Backquote: 'QUOTELEFT', Minus: 'MINUS', Equal: 'EQUAL',
		BracketLeft: 'BRACKETLEFT', BracketRight: 'BRACKETRIGHT', Backslash: 'BACKSLASH', Semicolon: 'SEMICOLON',
		Quote: 'APOSTROPHE', Comma: 'COMMA', Period: 'PERIOD', Slash: 'SLASH', NumpadAdd: 'NUMPLUS', NumpadSubtract: 'NUMMINUS',
		NumpadMultiply: 'NUMASTERISK', NumpadDivide: 'NUMSLASH', NumpadDecimal: 'NUMPERIOD', NumpadEnter: 'ENTER',
	};
	function obsKey(code) {
		let m;
		if ((m = /^Key([A-Z])$/.exec(code))) return 'OBS_KEY_' + m[1];
		if ((m = /^Digit(\d)$/.exec(code))) return 'OBS_KEY_' + m[1];
		if ((m = /^Numpad(\d)$/.exec(code))) return 'OBS_KEY_NUM' + m[1];
		if ((m = /^F(\d{1,2})$/.exec(code))) return 'OBS_KEY_F' + m[1];
		return CODES[code] ? 'OBS_KEY_' + CODES[code] : '';
	}
	function hotkeys() {
		const hk = s.hotkeys || {};
		for (const b of box.querySelectorAll('[data-hk]')) {
			const k = b.dataset.hk;
			const keys = hk[k] || [];
			b.classList.toggle('primary', recording === k);
			b.textContent = recording === k ? 'Press a key…' : keys.length ? keys.join(', ') : 'Set hotkey';
			box.querySelector(`[data-hk-clear="${k}"]`).hidden = !keys.length || recording === k;
		}
	}
	for (const b of box.querySelectorAll('[data-hk]')) {
		b.onclick = () => { recording = recording === b.dataset.hk ? null : b.dataset.hk; if (s) hotkeys(); };
		b.onblur = () => { if (recording === b.dataset.hk) { recording = null; if (s) hotkeys(); } };
	}
	for (const b of box.querySelectorAll('[data-hk-clear]')) {
		b.onclick = () => change({ hotkeys: { [b.dataset.hkClear]: { clear: true } } });
	}
	document.addEventListener('keydown', e => {
		if (!recording) return;
		if (['Shift', 'Control', 'Alt', 'Meta'].includes(e.key)) return; // (waits for the key itself)
		e.preventDefault();
		e.stopPropagation();
		const which = recording;
		recording = null;
		if (e.key === 'Escape') { hotkeys(); return; }
		if (e.key === 'Backspace' || e.code === 'Delete') { change({ hotkeys: { [which]: { clear: true } } }); return; }
		const key = obsKey(e.code);
		if (!key) { toast("That key can't be a hotkey."); hotkeys(); return; }
		change({ hotkeys: { [which]: { key, control: e.ctrlKey, alt: e.altKey, shift: e.shiftKey, command: e.metaKey } } });
	}, true);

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
		try {
			// the chats on stream with a look of their own: "Same as on stream" isn't, for them
			const r = await fetch(`/settings/api/chatlook/sources?${new URLSearchParams({ k: KEY })}`, { cache: 'no-store' });
			const list = r.ok ? await r.json() : [];
			liveOwn = Array.isArray(list) ? list.filter(c => !c.follow && c.active).map(c => c.name) : [];
		} catch { liveOwn = []; }
		try { s = await api(); show(); } catch { /* OBS closed: the page says so */ }
	}
	refresh();
	setInterval(refresh, 3000); // (the hotkeys and the window's own menu change it too)
})();
