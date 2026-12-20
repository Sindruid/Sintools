// Custom Overlay Window: click-through window over your game showing Chat, a URL, or any OBS source (src/screen/screen.cpp).
'use strict';

(() => {
	const KEY = new URLSearchParams(location.search).get('k') || '';
	const box = document.getElementById('soRows');
	if (!box) return;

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
			<div class="set-name">Enable Custom Overlay</div>
			<div class="set-hint" data-so="onHint"></div>
			<div class="ctl"><label class="toggle"><input type="checkbox" data-so="on" aria-label="Enable Custom Overlay"><span class="toggle-track"></span></label></div>
		</div>
		<div class="set">
			<div class="set-name">Content</div>
			<div class="ctl"><span class="seg" data-so="show"><button type="button" data-v="chat">Stream Chat</button><button type="button" data-v="url">Web Page</button><button type="button" data-v="source">OBS Source</button></span></div>
		</div>
		<div class="set wide" data-so="urlRow" hidden>
			<div class="set-name">Page URL</div>
			<div class="set-hint" data-so="urlHint"></div>
			<div class="ctl"><input type="text" data-so="url" placeholder="https://..." aria-label="Page URL" spellcheck="false" autocomplete="off"><button type="button" class="small primary" data-so="urlGo">Load</button></div>
		</div>
		<div class="set" data-so="srcRow" hidden>
			<div class="set-name">OBS Source</div>
			<div class="set-hint" data-so="srcHint"></div>
			<div class="ctl"><select data-so="source" aria-label="OBS Source"></select></div>
		</div>
		<div class="set">
			<div class="set-name">Position &amp; Size</div>
			<div class="ctl"><button type="button" class="small primary" data-so="move">Move &amp; Resize</button><button type="button" class="small" data-so="center">Reset Position</button></div>
		</div>
		<div class="set">
			<div class="set-name">Opacity</div>
			<div class="ctl slider"><input type="range" min="20" max="100" step="5" data-so="opacity" aria-label="Opacity"><span class="value" data-so="opacityVal"></span></div>
		</div>
		<div class="set">
			<div class="set-name">Frame Rate</div>
			<div class="ctl"><select data-so="fps" aria-label="Frame Rate">${[60, 30, 20, 15, 10].map(f => `<option value="${f}">${f} fps</option>`).join('')}</select></div>
		</div>
		<div class="set" data-so="lookRow">
			<div class="set-name" data-so="lookLabel">Chat Style</div>
			<div class="set-hint" data-so="lookHint"></div>
			<div class="ctl"><span class="seg" data-so="follow"><button type="button" data-v="1">Match Stream</button><button type="button" data-v="0">Custom</button></span><button type="button" class="small" data-so="look">Edit Style</button></div>
		</div>
		<div class="set" data-so="modRow">
			<div class="set-name">Moderation Mode</div>
			<div class="ctl"><button type="button" class="small" data-so="moderating">Moderate</button></div>
		</div>
		<div class="set" data-so="testRow">
			<div class="set-name">Show Test Messages</div>
			<div class="ctl"><label class="toggle"><input type="checkbox" data-so="test" aria-label="Show Test Messages"><span class="toggle-track"></span></label></div>
		</div>
		<div class="set">
			<div class="set-name">Hide from Capture</div>
			<div class="set-hint" data-so="capHint"></div>
			<div class="ctl"><label class="toggle"><input type="checkbox" data-so="hideCapture" aria-label="Hide from Capture"><span class="toggle-track"></span></label></div>
		</div>
		<div class="set-group">Hotkeys</div>
		<div class="set">
			<div class="set-name">Toggle Visibility Hotkey</div>
			<div class="ctl"><button type="button" class="small hk" data-hk="toggle"></button><button type="button" class="small ghost" data-hk-clear="toggle" title="Clear hotkey">Clear</button></div>
		</div>
		<div class="set">
			<div class="set-name">Move &amp; Resize Hotkey</div>
			<div class="ctl"><button type="button" class="small hk" data-hk="move"></button><button type="button" class="small ghost" data-hk-clear="move" title="Clear hotkey">Clear</button></div>
		</div>
		<div class="set" data-so="modHkRow">
			<div class="set-name">Moderation Hotkey</div>
			<div class="ctl"><button type="button" class="small hk" data-hk="moderate"></button><button type="button" class="small ghost" data-hk-clear="moderate" title="Clear hotkey">Clear</button></div>
		</div>`;

	const el = k => box.querySelector(`[data-so="${k}"]`);
	let liveOwn = [];
	let urlDirty = false;
	let srcList = '';

	function sources(force) {
		const sel = el('source');
		const list = s.sources || [];
		const key = JSON.stringify([list, s.source]);
		if (key === srcList || (!force && document.activeElement === sel)) return;
		srcList = key;
		sel.textContent = '';
		const opt = (v, t) => { const o = document.createElement('option'); o.value = v; o.textContent = t; sel.append(o); return o; };
		opt('', 'Select source…');
		const groups = [['Scenes', list.filter(x => x.scene)], ['Sources', list.filter(x => !x.scene)]];
		for (const [label, xs] of groups) {
			if (!xs.length) continue;
			const g = document.createElement('optgroup');
			g.label = label;
			for (const x of xs) { const o = document.createElement('option'); o.value = x.name; o.textContent = x.name; g.append(o); }
			sel.append(g);
		}
		if (s.source && !list.some(x => x.name === s.source)) opt(s.source, s.source + ' (missing)');
		sel.value = s.source || '';
	}

	// force: also reset focused controls (a failed save, where the dropdown still has focus)
	function show(force) {
		if (!s) return;
		const failed = s.capture === 'failed', black = s.capture === 'black';
		el('on').checked = !!s.on;
		el('onHint').textContent = !s.on ? ''
			: s.moderating ? 'Moderating: click messages to act.'
			: s.locked ? ''
			: 'Unlocked: drag to move or resize, then click Done.';
		el('hideCapture').checked = !!s.hideCapture;
		el('capHint').textContent = failed
			? `Failed to hide from capture (error ${s.captureError || '?'}). Turn off to show anyway.`
			: black ? 'Windows 10 (2004+) required — older builds capture a black box.'
			: s.hideCapture ? ''
			: 'Visible in Display Capture.';
		el('capHint').classList.toggle('warn', failed || black);
		el('move').textContent = s.on && !s.locked ? 'Done' : 'Move & Resize';
		hotkeys();
		el('moderating').textContent = s.moderating ? 'Stop Moderating' : 'Moderate';
		el('moderating').classList.toggle('primary', !!s.moderating);
		el('test').checked = !!s.test;
		const op = el('opacity');
		if ((force || document.activeElement !== op) && s.opacity !== undefined) {
			op.value = s.opacity;
			op.style.setProperty('--pct', Math.max(0, Math.min(100, (s.opacity - 20) / 80 * 100)) + '%');
			el('opacityVal').textContent = s.opacity + '%';
		}
		if (force || document.activeElement !== el('fps')) el('fps').value = String(s.fps || 30);
		for (const b of el('follow').querySelectorAll('button')) b.classList.toggle('on', b.dataset.v === (s.follow ? '1' : '0'));
		const mode = s.show || 'chat';
		for (const b of el('show').querySelectorAll('button')) b.classList.toggle('on', b.dataset.v === mode);
		el('urlRow').hidden = mode !== 'url';
		el('srcRow').hidden = mode !== 'source';
		for (const k of ['modRow', 'modHkRow', 'testRow']) el(k).hidden = mode !== 'chat';
		if (!urlDirty && document.activeElement !== el('url')) el('url').value = s.url || '';
		el('urlHint').textContent = s.browser === false ? 'OBS Browser source plugin is not loaded.' : '';
		el('urlHint').classList.toggle('warn', s.browser === false);
		sources(force);
		el('srcHint').textContent = s.source && !s.sourceFound ? `"${s.source}" is not in OBS.` : '';
		el('srcHint').classList.toggle('warn', !!(s.source && !s.sourceFound));
		el('lookLabel').textContent = mode === 'chat' ? 'Chat Style' : mode === 'url' ? 'Page Settings' : 'Source Settings';
		el('lookHint').textContent = mode === 'source' ? 'Edits the OBS source directly.'
			: mode === 'chat' && s.follow && liveOwn.length
			? `${liveOwn.join(', ')} ${liveOwn.length > 1 ? 'use custom styles' : 'uses a custom style'}, not the shared style.`
			: '';
		el('lookHint').classList.toggle('warn', mode === 'chat' && !!s.follow && liveOwn.length > 0);
		el('follow').hidden = mode !== 'chat';
		el('look').hidden = mode === 'chat' && !!s.follow;
		el('look').textContent = mode === 'chat' ? 'Edit Style' : 'Open Properties';
		for (const k of ['center', 'look']) el(k).disabled = !s.on; // (Move & Resize turns the window on itself)
		if (mode === 'source' && !s.sourceFound) el('look').disabled = true;
	}

	let recording = null;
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
			b.textContent = recording === k ? 'Press a key…' : keys.length ? keys.join(', ') : 'Set Hotkey';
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
		if (['Shift', 'Control', 'Alt', 'Meta'].includes(e.key)) return;
		e.preventDefault();
		e.stopPropagation();
		const which = recording;
		recording = null;
		if (e.key === 'Escape') { hotkeys(); return; }
		if (e.key === 'Backspace' || e.code === 'Delete') { change({ hotkeys: { [which]: { clear: true } } }); return; }
		const key = obsKey(e.code);
		if (!key) { toast("Key not supported for hotkeys."); hotkeys(); return; }
		change({ hotkeys: { [which]: { key, control: e.ctrlKey, alt: e.altKey, shift: e.shiftKey, command: e.metaKey } } });
	}, true);

	function toast(msg) {
		const t = document.getElementById('toast');
		if (!t) return;
		t.textContent = msg;
		t.className = 'toast err';
		t.hidden = false;
		clearTimeout(toastTimer);
		toastTimer = setTimeout(() => { t.classList.add('out'); setTimeout(() => { t.hidden = true; }, 400); }, 3200);
	}

	function change(patch, action) {
		// (not hotkeys: the patch is a key spec, not the name → keys map the page shows)
		if (!action && patch && s && !('hotkeys' in patch)) { s = { ...s, ...patch }; show(); }
		saved('busy', 'Saving…');
		busy++;
		chain = chain.then(async () => {
			let failed = false;
			try {
				const res = await api(action ? undefined : patch, action);
				if (res) committed = res;
				if (busy === 1 && res) s = res;
				if (res && res.notice) toast(res.notice);
				saved('ok', 'Saved');
			} catch (e) {
				failed = true;
				if (busy === 1 && committed) s = committed;
				saved('err', 'Not saved');
				toast(e.message || "Can't reach OBS");
			} finally {
				busy--;
				show(failed);
			}
		});
	}

	el('on').onchange = e => change({ on: e.target.checked });
	el('hideCapture').onchange = e => change({ hideCapture: e.target.checked });
	el('test').onchange = e => change({ test: e.target.checked });
	el('move').onclick = () => change(s && s.on ? { locked: !s.locked } : { on: true, locked: false });
	el('center').onclick = () => change(undefined, 'center');
	el('moderating').onclick = () => change({ moderating: !(s && s.moderating) });
	el('look').onclick = () => change(undefined, 'look');
	el('opacity').oninput = e => {
		el('opacityVal').textContent = e.target.value + '%';
		e.target.style.setProperty('--pct', Math.max(0, Math.min(100, (+e.target.value - 20) / 80 * 100)) + '%');
	};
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
		if (busy || document.hidden || !box.offsetParent) return; // (only while Screen Overlay is showing)
		try {
			const r = await fetch(`/settings/api/chatlook/sources?${new URLSearchParams({ k: KEY })}`, { cache: 'no-store' });
			const list = r.ok ? await r.json() : [];
			liveOwn = Array.isArray(list) ? list.filter(c => !c.follow && c.active).map(c => c.name) : [];
		} catch { liveOwn = []; }
		try {
			const res = await api();
			if (res) committed = res;
			if (!busy && res) { s = res; show(); }
		} catch { /* OBS closed */ }
	}
	refresh();
	setInterval(refresh, 3000);
	document.addEventListener('visibilitychange', () => { if (!document.hidden) refresh(); });
	window.addEventListener('focus', refresh);
	window.addEventListener('sintools-page', () => refresh());
})();
