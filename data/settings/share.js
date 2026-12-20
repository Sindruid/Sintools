// Share Window: dedicated OBS output window + isolated audio mix for Discord screen sharing (src/share/share.cpp).
'use strict';

(() => {
	const KEY = new URLSearchParams(location.search).get('k') || '';
	const box = document.getElementById('shRows');
	const sound = document.getElementById('shSound');
	if (!box || !sound) return;

	let s = null;
	let busy = 0, chain = Promise.resolve();

	async function api(body, action) {
		const q = new URLSearchParams({ k: KEY, ...(action ? { do: action } : {}) });
		const r = await fetch(`/settings/api/share?${q}`, {
			method: body !== undefined || action ? 'POST' : 'GET', cache: 'no-store',
			...(body !== undefined ? { body: JSON.stringify(body), headers: { 'Content-Type': 'application/json' } } : {}),
		});
		let j = {};
		try { j = await r.json(); } catch { /* not json */ }
		if (!r.ok || j.error) throw Object.assign(new Error(j.error || r.statusText || 'error'), { status: r.status });
		return j.share;
	}

	let savedTimer = null;
	function saved(kind, text) {
		const el2 = document.getElementById('saved');
		if (!el2) return;
		clearTimeout(savedTimer);
		el2.className = 'saved ' + kind;
		el2.textContent = text;
		if (kind === 'ok') savedTimer = setTimeout(() => el2.classList.add('fade'), 1600);
	}

	let toastTimer = null, toastHideTimer = null;
	function toast(msg, err = true) {
		const t = document.getElementById('toast');
		if (!t) return;
		clearTimeout(toastTimer);
		clearTimeout(toastHideTimer);
		t.textContent = msg;
		t.className = 'toast' + (err ? ' err' : '');
		t.hidden = false;
		toastTimer = setTimeout(() => {
			t.classList.add('out');
			toastHideTimer = setTimeout(() => { t.hidden = true; }, 400);
		}, 3200);
	}

	const toggle = (key, label) =>
		`<label class="toggle"><input type="checkbox" data-sh="${key}" aria-label="${label}"><span class="toggle-track"></span></label>`;

	box.innerHTML = `
		<div class="set">
			<div class="set-name">Enable Share Window</div>
			<div class="set-hint" data-sh="onHint"></div>
			<div class="ctl"><button type="button" class="small" data-sh="raise">Bring to Front</button>${toggle('on', 'Enable Share Window')}</div>
		</div>
		<div class="set">
			<div class="set-name">Window Content</div>
			<div class="set-hint" data-sh="showHint"></div>
			<div class="ctl"><span class="seg" data-sh="show"><button type="button" data-v="program">Program</button><button type="button" data-v="preview">Preview</button><button type="button" data-v="source">Scene / Source</button></span></div>
		</div>
		<div class="set" data-sh="srcRow" hidden>
			<div class="set-name">Scene or Source</div>
			<div class="set-hint" data-sh="srcHint"></div>
			<div class="ctl"><select data-sh="source" aria-label="Scene or Source"></select></div>
		</div>
		<div class="set">
			<div class="set-name">Frame Rate</div>
			<div class="set-hint">Discord streams at up to 30 fps without Nitro.</div>
			<div class="ctl"><select data-sh="fps" aria-label="Frame Rate"></select></div>
		</div>
		<div class="set">
			<div class="set-name">Window Size</div>
			<div class="set-hint" data-sh="sizeHint"></div>
			<div class="ctl"><button type="button" class="small" data-size="canvas">Canvas</button><button type="button" class="small" data-size="1080">1920 × 1080</button><button type="button" class="small" data-size="720">1280 × 720</button></div>
		</div>
		<div class="set">
			<div class="set-name">Window Title</div>
			<div class="ctl"><input type="text" data-sh="title" maxlength="120" aria-label="Window Title" spellcheck="false" autocomplete="off"><button type="button" class="small" data-sh="titleGo">Save</button></div>
		</div>
		<div class="set">
			<div class="set-name">Lock Aspect Ratio</div>
			<div class="ctl">${toggle('keepShape', 'Lock Aspect Ratio')}</div>
		</div>
		<div class="set">
			<div class="set-name">Hide Cursor</div>
			<div class="ctl">${toggle('hideCursor', 'Hide Cursor')}</div>
		</div>
		<div class="set">
			<div class="set-name">Borderless Window</div>
			<div class="set-hint">Drag anywhere to move; drag edges to resize.</div>
			<div class="ctl">${toggle('borderless', 'Borderless Window')}</div>
		</div>
		<div class="set">
			<div class="set-name">Always on Top</div>
			<div class="ctl">${toggle('topmost', 'Always on Top')}</div>
		</div>
		<div class="set">
			<div class="set-name">Toggle Window Hotkey</div>
			<div class="ctl"><button type="button" class="small hk" data-hk="toggle"></button><button type="button" class="small ghost" data-hk-clear="toggle" title="Clear hotkey">Clear</button></div>
		</div>`;

	sound.innerHTML = `
		<div class="set">
			<div class="set-name">Enable Share Audio</div>
			<div class="set-hint" data-sh="audioHint"></div>
			<div class="ctl">${toggle('audio', 'Enable Share Audio')}</div>
		</div>
		<div data-sh="audioBody">
			<div class="set" style="border-top:1px solid var(--line);padding-top:11px">
				<div class="set-name">Output Device</div>
				<div class="set-hint" data-sh="devHint"></div>
				<div class="ctl"><select data-sh="device" aria-label="Output Device" style="max-width:320px"></select></div>
			</div>
			<div class="set">
				<div class="set-name">Volume</div>
				<div class="ctl slider"><input type="range" min="0" max="200" step="5" data-sh="volume" aria-label="Volume"><span class="value" data-sh="volumeVal"></span></div>
			</div>
			<div class="set-group">Audio Track Mix</div>
			<p class="muted small go-hint">Include the tracks Discord should hear. If your mic is on them, put your mic alone on a spare track and set that track to Subtract.</p>
			<div data-sh="tracks"></div>
			<div class="set wide" data-sh="heardRow">
				<div class="set-name">Discord Hears</div>
				<div class="set-hint" data-sh="heard"></div>
			</div>
			<div class="set-group">Audio / Video Sync</div>
			<div class="set">
				<div class="set-name">Auto Audio Sync</div>
				<div class="set-hint" data-sh="syncHint"></div>
				<div class="ctl">${toggle('sync', 'Auto Audio Sync')}</div>
			</div>
			<div class="set">
				<div class="set-name">Video Delay Offset</div>
				<div class="set-hint" data-sh="delayHint"></div>
				<div class="ctl"><input type="number" data-sh="extraDelay" min="-500" max="1000" step="10" style="width:90px" aria-label="Video Delay Offset (ms)"><span class="muted small">ms</span></div>
			</div>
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
		opt('', 'Select source…');
		for (const [label, xs] of [['Scenes', list.filter(x => x.scene)], ['Sources', list.filter(x => !x.scene)]]) {
			if (!xs.length) continue;
			const g = document.createElement('optgroup');
			g.label = label;
			for (const x of xs) { const o = document.createElement('option'); o.value = x.name; o.textContent = x.name; g.append(o); }
			sel.append(g);
		}
		if (s.source && !list.some(x => x.name === s.source)) opt(s.source, s.source + ' (missing)');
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
		opt('', s.device === '' ? (auto ? `Auto (${auto})` : 'Auto (no silent device)') : 'Auto (silent virtual device)');
		for (const d of s.devices || []) opt(d.id, d.monitor ? `${d.name} (OBS monitor — audible)` : d.name);
		opt('default', 'Windows Default (audible)');
		if (s.device && s.device !== 'default' && !(s.devices || []).some(d => d.id === s.device)) opt(s.device, 'Disconnected device');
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
				o.textContent = s.obsFps && f > s.obsFps ? `${f} fps (OBS ${s.obsFps})` : `${f} fps`;
				sel.append(o);
			}
		}
		if (document.activeElement !== sel) sel.value = String(s.fps);
	}

	function tracks() {
		const mix = s.mix || [];
		const key = JSON.stringify([s.tracks, mix]);
		if (key === trackKey) return;
		trackKey = key;
		const box2 = el('tracks');
		box2.innerHTML = (s.tracks || []).map(t => {
			const m = mix.find(x => Math.abs(x) === t.n);
			const v = !m ? '0' : m > 0 ? '1' : '-1';
			const hasOtherInclude = mix.some(x => x > 0 && x !== t.n);
			const name = `Track ${t.n}${t.name ? ' · ' + esc(t.name) : ''}${t.stream ? ' <span class="chip">Stream</span>' : ''}`;
			const mic = new Set(t.mics || []);
			const who = t.sources.length ? t.sources.map(n => mic.has(n) ? `<b>${esc(n)}</b> <span class="chip">Mic</span>` : esc(n)).join(', ') : 'No sources assigned';
			return `<div class="set" data-track="${t.n}">
				<div class="set-name">${name}</div>
				<div class="set-hint">${who}</div>
				<div class="ctl"><span class="seg">${[['0', 'Off'], ['1', 'Include'], ['-1', 'Subtract']]
					.map(([x, l]) => {
						const dis = x === '-1' && v !== '-1' && !hasOtherInclude;
						return `<button type="button" data-v="${x}" class="${x === v ? 'on' : ''}${dis ? ' dim' : ''}"${dis ? ' data-need-include' : ''}>${l}</button>`;
					}).join('')}</span></div>
			</div>`;
		}).join('');
		for (const row of box2.querySelectorAll('[data-track]')) {
			const n = Number(row.dataset.track);
			for (const b of row.querySelectorAll('button')) {
				b.onclick = () => {
					// Not disabled: a disabled button can't show why (no hover), so say it here.
					if (b.hasAttribute('data-need-include')) { toast('Include another track first: Subtract removes a track from the included ones.', true); return; }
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
		el('onHint').textContent = st === 'failed' ? (s.error || 'Failed to open.')
			: st === 'starting' ? 'Opening…'
			: st === 'on' ? `In Discord: Share Screen → Windows → "${s.title}".`
			: s.helper === false ? 'sintools-share.exe missing — reinstall Sintools.'
			: '';
		el('onHint').classList.toggle('warn', st === 'failed' || s.helper === false);
		el('raise').hidden = st !== 'on';
		const mode = s.show || 'program';
		for (const b of el('show').querySelectorAll('button')) b.classList.toggle('on', b.dataset.v === mode);
		el('showHint').textContent = mode === 'preview' && !s.studio ? 'Studio Mode is off — showing Program.' : '';
		el('srcRow').hidden = mode !== 'source';
		sources();
		el('srcHint').textContent = s.source && !s.sourceFound ? `"${s.source}" not found — showing Program.` : '';
		el('srcHint').classList.toggle('warn', !!(s.source && !s.sourceFound));
		if (!titleDirty && document.activeElement !== el('title')) el('title').value = s.title || '';
		el('sizeHint').textContent = st !== 'on' ? 'Open the window to resize it.' : s.size ? `Current: ${s.size[0]} × ${s.size[1]}` : '';
		for (const b of box.querySelectorAll('[data-size]')) b.disabled = st !== 'on';
		if (s.canvas) box.querySelector('[data-size="canvas"]').textContent = `Canvas (${s.canvas[0]} × ${s.canvas[1]})`;
		for (const k of ['keepShape', 'topmost', 'borderless', 'hideCursor', 'audio', 'sync']) el(k).checked = !!s[k];
		fpsSel();
		hotkeys();

		const as = s.audioState;
		el('audioHint').textContent = !s.audio ? ''
			: as === 'nodevice' ? 'No output device active — select one below.'
			: as === 'failed' ? 'Audio device error — retrying…'
			: '';
		el('audioHint').classList.toggle('warn', !!s.audio && (as === 'nodevice' || as === 'failed'));
		el('audioBody').hidden = !s.audio;
		tracks();
		const heard = s.heard || [];
		const pos = heard.filter(h => h.times > 0);
		const mics = pos.filter(h => h.mic).map(h => h.name);
		const doubled = pos.filter(h => h.times > 1).map(h => h.name);
		const flipped = heard.filter(h => h.times < 0).map(h => h.name);
		el('heard').innerHTML = !heard.length ? 'No audio sources in mix.'
			: esc(pos.map(h => h.times > 1 ? `${h.name} (×${h.times})` : h.name).join(', ') || 'No audio sources in mix.')
			+ (mics.length ? `<br><b>${esc(mics.join(', '))}</b> ${mics.length === 1 ? 'is' : 'are'} in the shared audio, so Discord hears your voice twice. In OBS → Edit → Advanced Audio Properties, put only your mic on a spare track, then set that track to Subtract.` : '')
			+ (doubled.length ? `<br><b>${esc(doubled.join(', '))}</b> ${doubled.length === 1 ? 'is' : 'are'} on more than one included track, so ${doubled.length === 1 ? 'it plays' : 'they play'} louder.` : '')
			+ (flipped.length ? `<br><b>${esc(flipped.join(', '))}</b> ${flipped.length === 1 ? 'is' : 'are'} on a subtracted track but no included track, so Discord still hears ${flipped.length === 1 ? 'it' : 'them'}. Remove ${flipped.length === 1 ? 'it' : 'them'} from that track in Advanced Audio Properties.` : '');
		el('heard').classList.toggle('warn', mics.length > 0 || doubled.length > 0 || flipped.length > 0);
		devicesSel();
		const used = s.deviceUsed || {};
		const isDisconnected = !!(s.device && s.device !== 'default' && !used.id);
		const isMonitor = !!(used.id && (s.devices || []).some(d => d.id === used.id && d.monitor));
		const isDefault = s.device === 'default';
		el('devHint').innerHTML = isDisconnected
			? 'The selected device is disconnected. Select another.'
			: !used.id
			? 'No unused output found. Install <b>VB-CABLE</b> (free) and select <b>CABLE Input</b>.'
			: isDefault
			? "You'll hear the shared audio twice on Windows Default. Select VB-CABLE or an output you don't use."
			: isMonitor
			? "You'll hear the shared audio twice on OBS's monitoring device. Select VB-CABLE or an output you don't use."
			: '';
		el('devHint').classList.toggle('warn', isDisconnected || !used.id || isDefault || isMonitor);
		const vol = el('volume');
		if (document.activeElement !== vol) {
			const v = Math.max(0, Math.min(200, s.volume ?? 100));
			vol.value = v;
			vol.style.setProperty('--pct', (v / 200 * 100) + '%');
			el('volumeVal').textContent = v + '%';
		}
		if (document.activeElement !== el('extraDelay')) el('extraDelay').value = s.extraDelay || 0;
		el('syncHint').textContent = s.soundDelay != null && st === 'on' && s.audio
			? `Audio latency ${s.soundDelay} ms · video delayed ${s.delay} ms.`
			: '';
		el('delayHint').textContent = !s.sync && (s.extraDelay || 0) < 0
			? 'Negative offsets only apply when Auto Audio Sync is enabled.'
			: '';
	}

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
		hkBtn.textContent = recording ? 'Press a key…' : keys.length ? keys.join(', ') : 'Set Hotkey';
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
		if (!key) { toast('Key not supported for hotkeys.'); hotkeys(); return; }
		change({ hotkey: { key, control: e.ctrlKey, alt: e.altKey, shift: e.shiftKey, command: e.metaKey } });
	}, true);

	function change(patch, action) {
		saved('busy', 'Saving…');
		busy++;
		chain = chain.then(async () => {
			try {
				s = await api(action ? undefined : patch, action);
				if (s && s.notice) toast(s.notice, true);
				saved('ok', 'Saved');
			} catch (e) {
				saved('err', e.status ? 'Not saved' : "Can't reach OBS");
				toast(e.status ? e.message : "Can't reach OBS", true);
			} finally {
				busy--;
				show();
			}
		});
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
	el('volume').oninput = e => {
		const v = Math.max(0, Math.min(200, +e.target.value || 0));
		el('volumeVal').textContent = v + '%';
		e.target.style.setProperty('--pct', (v / 200 * 100) + '%');
	};
	el('volume').onchange = e => change({ volume: Number(e.target.value) });
	el('extraDelay').onchange = e => change({ extraDelay: Math.round(Number(e.target.value) || 0) });

	async function refresh(first) {
		if (busy || document.hidden || (!first && box.closest('[data-page]')?.hidden)) return;
		try { s = await api(); show(); } catch { /* OBS closed */ }
	}
	refresh(true);
	setInterval(refresh, 2000);
})();
