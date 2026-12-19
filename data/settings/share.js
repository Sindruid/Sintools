// The settings page's Share window section: a window of what OBS shows, with the stream's sound, to
// share as one window in Discord (src/share/share.cpp, and its own app sintools-share.exe).
//   GET  /settings/api/share              its state
//   POST /settings/api/share  {...}       a patch: on, title, show (program | preview | source), source, fps,
//                                         topmost, borderless, hideCursor, keepShape, audio, mix ([1, -2]: tracks
//                                         added, taken away), volume, device ("" Auto), sync, extraDelay,
//                                         hotkey: {key: "OBS_KEY_F8", control, alt, shift} | {clear: true}
//   POST /settings/api/share?do=raise|canvas|1080|720
'use strict';

(() => {
	const KEY = new URLSearchParams(location.search).get('k') || '';
	const box = document.getElementById('shRows');
	const sound = document.getElementById('shSound');
	if (!box || !sound) return;

	let s = null;
	let busy = false;

	async function api(body, action) {
		const q = new URLSearchParams({ k: KEY, ...(action ? { do: action } : {}) });
		const r = await fetch(`/settings/api/share?${q}`, {
			method: body !== undefined || action ? 'POST' : 'GET', cache: 'no-store',
			...(body !== undefined ? { body: JSON.stringify(body), headers: { 'Content-Type': 'application/json' } } : {}),
		});
		let j = {};
		try { j = await r.json(); } catch { /* not json */ }
		if (!r.ok || j.error) throw new Error(j.error || r.statusText || 'error');
		return j.share;
	}

	const toggle = (key, label) =>
		`<label class="toggle" title="${label}"><input type="checkbox" data-sh="${key}" aria-label="${label}"><span class="toggle-track"></span></label>`;

	box.innerHTML = `
		<div class="set">
			<div class="set-name">Open it</div>
			<div class="set-hint" data-sh="onHint"></div>
			<div class="ctl"><button type="button" class="small" data-sh="raise">Bring to front</button>${toggle('on', 'Share window open')}</div>
		</div>
		<div class="set">
			<div class="set-name">What it shows</div>
			<div class="set-hint" data-sh="showHint"></div>
			<div class="ctl"><span class="seg" data-sh="show"><button type="button" data-v="program">Program</button><button type="button" data-v="preview">Preview</button><button type="button" data-v="source">A scene or source</button></span></div>
		</div>
		<div class="set" data-sh="srcRow" hidden>
			<div class="set-name">Scene or source</div>
			<div class="set-hint" data-sh="srcHint"></div>
			<div class="ctl"><select data-sh="source" aria-label="Scene or source to show"></select></div>
		</div>
		<div class="set">
			<div class="set-name">Window title</div>
			<div class="set-hint">What it's called in Discord's list of windows.</div>
			<div class="ctl"><input type="text" data-sh="title" maxlength="120" aria-label="Window title" spellcheck="false" autocomplete="off"><button type="button" class="small" data-sh="titleGo">Save</button></div>
		</div>
		<div class="set">
			<div class="set-name">Size</div>
			<div class="set-hint" data-sh="sizeHint"></div>
			<div class="ctl"><button type="button" class="small" data-size="canvas">Canvas</button><button type="button" class="small" data-size="1080">1920 × 1080</button><button type="button" class="small" data-size="720">1280 × 720</button></div>
		</div>
		<div class="set">
			<div class="set-name">Keep its shape</div>
			<div class="set-hint">Resizing keeps the picture's shape, so there are no black bars.</div>
			<div class="ctl">${toggle('keepShape', 'Keep its shape')}</div>
		</div>
		<div class="set">
			<div class="set-name">Frame rate</div>
			<div class="set-hint" data-sh="fpsHint"></div>
			<div class="ctl"><select data-sh="fps" aria-label="Share window frame rate"></select></div>
		</div>
		<div class="set">
			<div class="set-name">Always on top</div>
			<div class="ctl">${toggle('topmost', 'Always on top')}</div>
		</div>
		<div class="set">
			<div class="set-name">No title bar</div>
			<div class="set-hint">Just the picture. Drag it anywhere to move it, and drag its edges to resize it.</div>
			<div class="ctl">${toggle('borderless', 'No title bar')}</div>
		</div>
		<div class="set">
			<div class="set-name">Hide the mouse pointer</div>
			<div class="set-hint">Over the window, so it doesn't show in the share.</div>
			<div class="ctl">${toggle('hideCursor', 'Hide the mouse pointer')}</div>
		</div>
		<div class="set">
			<div class="set-name">Hotkey</div>
			<div class="set-hint">Opens or closes it.</div>
			<div class="ctl"><button type="button" class="small hk" data-hk="toggle"></button><button type="button" class="small ghost" data-hk-clear="toggle" title="Remove the hotkey">Clear</button></div>
		</div>`;

	sound.innerHTML = `
		<div class="set">
			<div class="set-name">Sound</div>
			<div class="set-hint" data-sh="audioHint"></div>
			<div class="ctl">${toggle('audio', 'Share the sound')}</div>
		</div>
		<div data-sh="tracks"></div>
		<div class="set wide" data-sh="heardRow">
			<div class="set-name">Discord hears</div>
			<div class="set-hint" data-sh="heard"></div>
		</div>
		<div class="set">
			<div class="set-name">Play it on</div>
			<div class="set-hint" data-sh="devHint"></div>
			<div class="ctl"><select data-sh="device" aria-label="Device the share's sound plays on" style="max-width:320px"></select></div>
		</div>
		<div class="set">
			<div class="set-name">Volume</div>
			<div class="ctl slider"><input type="range" min="0" max="200" step="5" data-sh="volume" aria-label="Share volume"><span class="value" data-sh="volumeVal"></span></div>
		</div>
		<div class="set">
			<div class="set-name">Picture waits for the sound</div>
			<div class="set-hint" data-sh="syncHint"></div>
			<div class="ctl">${toggle('sync', 'Picture waits for the sound')}</div>
		</div>
		<div class="set">
			<div class="set-name">Picture delay</div>
			<div class="set-hint">Extra delay, in ms. Use it if the share still looks out of sync. With the setting above on, it can be negative.</div>
			<div class="ctl"><input type="number" data-sh="extraDelay" min="-500" max="1000" step="10" style="width:90px" aria-label="Extra picture delay in ms"><span class="muted small">ms</span></div>
		</div>`;

	const el = k => box.querySelector(`[data-sh="${k}"]`) || sound.querySelector(`[data-sh="${k}"]`);
	const esc = t => String(t).replace(/[&<>"']/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
	let titleDirty = false;
	let srcKey = '', devKey = '', fpsKey = '', trackKey = '';

	function sources() {
		const sel = el('source');
		const list = s.sources || [];
		const key = JSON.stringify([list, s.source]);
		if (key === srcKey || document.activeElement === sel) return;
		srcKey = key;
		sel.textContent = '';
		const opt = (v, t) => { const o = document.createElement('option'); o.value = v; o.textContent = t; sel.append(o); };
		opt('', 'Pick one...');
		for (const [label, xs] of [['Scenes', list.filter(x => x.scene)], ['Sources', list.filter(x => !x.scene)]]) {
			if (!xs.length) continue;
			const g = document.createElement('optgroup');
			g.label = label;
			for (const x of xs) { const o = document.createElement('option'); o.value = x.name; o.textContent = x.name; g.append(o); }
			sel.append(g);
		}
		if (s.source && !list.some(x => x.name === s.source)) opt(s.source, s.source + ' (not in OBS now)');
		sel.value = s.source || '';
	}

	function devicesSel() {
		const sel = el('device');
		const key = JSON.stringify([s.devices, s.device, s.deviceUsed]);
		if (key === devKey || document.activeElement === sel) return;
		devKey = key;
		sel.textContent = '';
		const opt = (v, t) => { const o = document.createElement('option'); o.value = v; o.textContent = t; sel.append(o); };
		const auto = s.device === '' && s.deviceUsed && s.deviceUsed.id ? s.deviceUsed.name : '';
		opt('', auto ? `Auto: ${auto}` : 'Auto (none found)');
		for (const d of s.devices || []) opt(d.id, d.monitor ? `${d.name} (OBS's monitoring: you'd hear it)` : d.name);
		opt('default', "Windows' default device (you'd hear it)");
		if (s.device && s.device !== 'default' && !(s.devices || []).some(d => d.id === s.device)) opt(s.device, 'A device that isn\'t plugged in');
		sel.value = s.device || '';
	}

	function fpsSel() {
		const sel = el('fps');
		const list = s.fpsChoices || [60, 30, 20, 15];
		const key = JSON.stringify([list, s.obsFps]);
		if (key !== fpsKey) {
			fpsKey = key;
			sel.textContent = '';
			for (const f of list) {
				const o = document.createElement('option');
				o.value = String(f);
				o.textContent = s.obsFps && f > s.obsFps ? `${f} fps (OBS runs at ${s.obsFps})` : `${f} fps`;
				sel.append(o);
			}
		}
		if (document.activeElement !== sel) sel.value = String(s.fps);
		el('fpsHint').textContent = "Discord shares at up to 30 fps without Nitro. Lower is lighter on your PC.";
	}

	// one row per OBS track: off, added, or taken away
	function tracks() {
		const mix = s.mix || [];
		const key = JSON.stringify([s.tracks, mix]);
		if (key === trackKey) return;
		trackKey = key;
		const box = el('tracks');
		box.innerHTML = (s.tracks || []).map(t => {
			const m = mix.find(x => Math.abs(x) === t.n);
			const v = !m ? '0' : m > 0 ? '1' : '-1';
			const name = `Track ${t.n}${t.name ? ' · ' + esc(t.name) : ''}${t.stream ? ' <span class="chip">your stream\'s</span>' : ''}`;
			const who = t.sources.length ? esc(t.sources.join(', ')) : 'Nothing playing on it now.';
			return `<div class="set" data-track="${t.n}">
				<div class="set-name">${name}</div>
				<div class="set-hint">${who}</div>
				<div class="ctl"><span class="seg">${[['0', 'Off'], ['1', 'Add'], ['-1', 'Take away']]
					.map(([x, l]) => `<button type="button" data-v="${x}" class="${x === v ? 'on' : ''}">${l}</button>`).join('')}</span></div>
			</div>`;
		}).join('');
		for (const row of box.querySelectorAll('[data-track]')) {
			const n = Number(row.dataset.track);
			for (const b of row.querySelectorAll('button')) {
				b.onclick = () => {
					const rest = (s.mix || []).filter(x => Math.abs(x) !== n);
					const v = Number(b.dataset.v);
					change({ mix: v ? [...rest, v * n].sort((a, b2) => Math.abs(a) - Math.abs(b2)) : rest });
				};
			}
		}
	}

	function show() {
		if (!s) return;
		const st = s.status;
		el('on').checked = !!s.on;
		el('onHint').textContent = st === 'failed' ? (s.error || "It couldn't open.")
			: st === 'starting' ? 'Opening…'
			: st === 'on' ? `In Discord: Share Your Screen → Windows → "${s.title}".`
			: s.helper === false ? 'sintools-share.exe is missing. Install Sintools again.'
			: 'Off.';
		el('onHint').classList.toggle('warn', st === 'failed' || s.helper === false);
		el('raise').hidden = st !== 'on';
		const mode = s.show || 'program';
		for (const b of el('show').querySelectorAll('button')) b.classList.toggle('on', b.dataset.v === mode);
		el('showHint').textContent = mode === 'program' ? "What's live, as your viewers see it."
			: mode === 'preview' ? (s.studio ? "Studio Mode's preview." : "Studio Mode's preview. Studio Mode is off, so it shows Program for now.")
			: 'One scene or source, on its own.';
		el('srcRow').hidden = mode !== 'source';
		sources();
		el('srcHint').textContent = s.source && !s.sourceFound ? `"${s.source}" isn't in OBS right now, so it shows Program.` : 'Fitted to the window.';
		el('srcHint').classList.toggle('warn', !!(s.source && !s.sourceFound));
		if (!titleDirty && document.activeElement !== el('title')) el('title').value = s.title || '';
		el('sizeHint').textContent = s.size ? `Now ${s.size[0]} × ${s.size[1]}. Discord shares the window at its own size.`
			: 'Discord shares the window at its own size.';
		for (const b of box.querySelectorAll('[data-size]')) b.disabled = st !== 'on';
		if (s.canvas) box.querySelector('[data-size="canvas"]').textContent = `Canvas (${s.canvas[0]} × ${s.canvas[1]})`;
		for (const k of ['keepShape', 'topmost', 'borderless', 'hideCursor', 'audio', 'sync']) el(k).checked = !!s[k];
		fpsSel();
		hotkeys();

		// sound
		const as = s.audioState;
		el('audioHint').textContent = !s.audio ? 'Off: the share is silent.'
			: as === 'nodevice' ? 'Pick a device to play it on, below.'
			: as === 'failed' ? "That device didn't work. Trying again…"
			: 'Only this window\'s sound goes to Discord: never your desktop, monitoring or chat sounds.';
		el('audioHint').classList.toggle('warn', !!s.audio && (as === 'nodevice' || as === 'failed'));
		for (const k of ['tracks', 'heardRow']) el(k).hidden = !s.audio;
		tracks();
		const heard = s.heard || [];
		const mics = heard.filter(h => h.mic && h.times > 0).map(h => h.name);
		const flipped = heard.filter(h => h.times < 0).map(h => h.name);
		el('heard').innerHTML = !heard.length ? 'Nothing right now.'
			: esc(heard.filter(h => h.times > 0).map(h => h.times > 1 ? `${h.name} (×${h.times})` : h.name).join(', ') || 'Nothing.')
			+ (mics.length ? `<br><b>${esc(mics.join(', '))}</b> sounds like a mic. Discord already sends your voice, so take away a track that has only your mic.` : '')
			+ (flipped.length ? `<br><b>${esc(flipped.join(', '))}</b> is only on a track you take away, so Discord hears it anyway (upside down).` : '');
		el('heard').classList.toggle('warn', mics.length > 0 || flipped.length > 0);
		devicesSel();
		const used = s.deviceUsed || {};
		el('devHint').innerHTML = s.device === 'default' || (used.id && (s.devices || []).some(d => d.id === used.id && d.monitor))
			? "You'll hear the share on this one too."
			: !used.id ? 'No device nobody listens to was found. Install the free <b>VB-CABLE</b> and pick <b>CABLE Input</b>, or pick a speaker that isn\'t plugged in.'
			: "Pick one you don't listen to. Discord takes the window's sound whichever device it plays on.";
		el('devHint').classList.toggle('warn', !used.id || s.device === 'default');
		el('volume').value = s.volume;
		el('volumeVal').textContent = s.volume + '%';
		if (document.activeElement !== el('extraDelay')) el('extraDelay').value = s.extraDelay || 0;
		el('syncHint').textContent = s.soundDelay != null && st === 'on' && s.audio
			? `OBS's sound runs ${s.soundDelay} ms behind its picture here. The picture waits ${s.delay} ms.`
			: "OBS's sound runs a little behind its picture. This holds the picture back to match.";
	}

	// The hotkey: click it, then press the keys. Esc cancels; Backspace or Delete removes it.
	let recording = false;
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
	const hkBtn = box.querySelector('[data-hk="toggle"]');
	const hkClear = box.querySelector('[data-hk-clear="toggle"]');
	function hotkeys() {
		const keys = (s && s.hotkey) || [];
		hkBtn.classList.toggle('primary', recording);
		hkBtn.textContent = recording ? 'Press a key…' : keys.length ? keys.join(', ') : 'Set hotkey';
		hkClear.hidden = !keys.length || recording;
	}
	hkBtn.onclick = () => { recording = !recording; hotkeys(); };
	hkBtn.onblur = () => { if (recording) { recording = false; hotkeys(); } };
	hkClear.onclick = () => change({ hotkey: { clear: true } });
	document.addEventListener('keydown', e => {
		if (!recording) return;
		if (['Shift', 'Control', 'Alt', 'Meta'].includes(e.key)) return;
		e.preventDefault();
		e.stopPropagation();
		recording = false;
		if (e.key === 'Escape') { hotkeys(); return; }
		if (e.key === 'Backspace' || e.code === 'Delete') { change({ hotkey: { clear: true } }); return; }
		const key = obsKey(e.code);
		if (!key) { toast("That key can't be a hotkey."); hotkeys(); return; }
		change({ hotkey: { key, control: e.ctrlKey, alt: e.altKey, shift: e.shiftKey, command: e.metaKey } });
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
	el('raise').onclick = () => change(undefined, 'raise');
	for (const b of el('show').querySelectorAll('button')) {
		b.onclick = () => { if (s && b.dataset.v !== (s.show || 'program')) change({ show: b.dataset.v }); };
	}
	el('source').onchange = e => { srcKey = ''; change({ source: e.target.value }); };
	const sendTitle = () => { titleDirty = false; change({ title: el('title').value }); };
	el('title').oninput = () => { titleDirty = true; };
	el('title').onkeydown = e => { if (e.key === 'Enter') sendTitle(); };
	el('titleGo').onclick = sendTitle;
	for (const b of box.querySelectorAll('[data-size]')) b.onclick = () => change(undefined, b.dataset.size);
	for (const k of ['keepShape', 'topmost', 'borderless', 'hideCursor', 'audio', 'sync']) {
		el(k).onchange = e => change({ [k]: e.target.checked });
	}
	el('fps').onchange = e => change({ fps: Number(e.target.value) });
	el('device').onchange = e => { devKey = ''; change({ device: e.target.value }); };
	el('volume').oninput = e => { el('volumeVal').textContent = e.target.value + '%'; };
	el('volume').onchange = e => change({ volume: Number(e.target.value) });
	el('extraDelay').onchange = e => change({ extraDelay: Math.round(Number(e.target.value) || 0) });

	async function refresh(first) {
		if (busy || document.hidden || (!first && box.closest('[data-page]')?.hidden)) return;
		try { s = await api(); show(); } catch { /* OBS closed: the page says so */ }
	}
	refresh(true);
	setInterval(refresh, 2000);
})();
