// Sintools' settings page (opened from OBS: Tools → Sintools: Settings, or Chat+'s gear
// menu). It talks to the plugin on 127.0.0.1 (src/settings.cpp) with the key in its address:
//   GET  /settings/api/state        Chat+'s settings, the sign-in, whether the dock is open
//   POST /settings/api/chat         {"key": value}: saves it, and Chat+ takes it at once
//   POST /settings/api/account      sign in, cancel, sign out, open the sign-in page again
//   POST /settings/api/chime        hear the chat sound
//   POST /settings/api/overlay      the chat overlays' look: {"stream"|"screen": {...}} or {"screenOwn": bool}
//   POST /settings/api/screenchat   ?on=1|0: Screen chat's link works, or doesn't
//   POST /settings/api/alerts       Sintools Alerts' settings: {"hold": 6} | {"paper": {...}} | {"ev": {"follow": {...}}}
//   POST /settings/api/alerts/file  ?kind=&slot=sound|image, the file as the body
//   POST /settings/api/alerts/link  ?kind=&slot=sound|image, {"url": "https://..."}: the file from a link (or what a page shares)
//   POST /settings/api/alerts/do    ?what=test|skip|replay|pause|resume|clear&kind=
//   POST /settings/api/alerts/reset ?part=all|paper|onyx
//   GET  /settings/api/alerts/preview?look=&kind=   a PNG of that alert
//   POST /settings/api/activity     the Activity dock's settings: {"keep": 500} | {"kinds": {"raid": {"min": 50}}}
//   POST /settings/api/activity/do  ?what=test|clear|read|show|play
//   POST /settings/api/activity/reset, /settings/api/activity/file (a .wav as the body)
// The Update card and the Uninstall dialog are update.js's and uninstall.js's.
'use strict';

(() => {
	const KEY = new URLSearchParams(location.search).get('k') || '';
	const $ = (s, root = document) => root.querySelector(s);
	const $$ = (s, root = document) => [...root.querySelectorAll(s)];

	let state = null;      // the plugin's last answer
	let chat = {};         // Chat+'s settings, as shown
	let gone = false;      // OBS stopped answering
	let pollTimer = null;

	const KINDS = { follow: 'Follows', cheer: 'Cheers', hype: 'Hype trains', power: 'Power-ups', unlock: 'Emote unlocks', charity: 'Charity', shoutout: 'Shoutouts' };
	const ICON = {
		twitch: '<svg viewBox="0 0 16 16"><path fill="#a970ff" d="M3 1 1.5 4v10H5v2h2l2-2h3l3-3V1zm10.5 9.3-2 2H8.3l-2 2v-2H4V2.5h9.5z"/><path fill="#a970ff" d="M10 4.5h1.5V9H10zm-3.5 0H8V9H6.5z"/></svg>',
		kick: '<svg viewBox="0 0 16 16"><rect width="16" height="16" rx="3" fill="#53fc18"/><path fill="#000" d="M4 3h3v3h1V5h1V3h3v4h-1v1h-1v0h1v1h1v4H9v-2H8v-1H7v3H4z"/></svg>',
		youtube: '<svg viewBox="0 0 16 16"><rect y="2.5" width="16" height="11" rx="3.2" fill="#ff0033"/><path fill="#fff" d="M6.5 5.4v5.2L10.8 8z"/></svg>',
	};
	const NAME = { twitch: 'Twitch', kick: 'Kick', youtube: 'YouTube' };
	const PFS = ['twitch', 'kick', 'youtube'];
	const SIGN_IN_FOR = {
		twitch: 'For moderating, sending, the activity feed and Stream Info',
		kick: 'For moderating, sending, Kick follows and Stream Info',
		youtube: 'For your live chat, Super Chats and members, moderating, sending and Stream Info',
	};

	// ------------------------------------------------------------ talking to the plugin

	async function api(path, { method = 'GET', query = {}, body } = {}) {
		const q = new URLSearchParams({ ...query, k: KEY });
		const r = await fetch(`/settings/api/${path}?${q}`, {
			method, cache: 'no-store',
			...(body !== undefined ? { body: JSON.stringify(body), headers: { 'Content-Type': 'application/json' } } : {}),
		});
		let j = {};
		try { j = await r.json(); } catch { /* not json */ }
		if (!r.ok) throw Object.assign(new Error(j.error || r.statusText || 'error'), { status: r.status });
		return j;
	}

	function banner(text) {
		const b = $('#banner');
		b.textContent = text || '';
		b.hidden = !text;
	}

	let savedTimer = null;
	function saved(kind, text) {
		const s = $('#saved');
		clearTimeout(savedTimer);
		s.className = 'saved ' + kind;
		s.textContent = text;
		if (kind === 'ok') savedTimer = setTimeout(() => s.classList.add('fade'), 1600);
	}

	let toastTimer = null;
	function toast(text, err = false) {
		const t = $('#toast');
		t.textContent = text;
		t.className = 'toast' + (err ? ' err' : '');
		t.hidden = false;
		clearTimeout(toastTimer);
		toastTimer = setTimeout(() => { t.classList.add('out'); setTimeout(() => { t.hidden = true; }, 400); }, 3200);
	}

	// One change at a time, in order; changes made while one is on its way go together next.
	let pending = {}, sending = null;
	function change(patch) {
		Object.assign(chat, patch);
		Object.assign(pending, patch);
		paint();
		saved('busy', 'Saving…');
		sending ??= (async () => {
			try {
				while (Object.keys(pending).length) {
					const p = pending;
					pending = {};
					const j = await api('chat', { method: 'POST', body: p });
					Object.assign(chat, j.took || {});
				}
				saved('ok', 'Saved');
			} catch (e) {
				saved('err', e.status ? 'Not saved' : "Can't reach OBS");
			} finally {
				sending = null;
				paint();
			}
		})();
	}

	// ------------------------------------------------------------ the sign-in

	function renderAccounts() {
		const box = $('#accounts');
		const a = state.accounts || {};
		box.replaceChildren(...PFS.map(pf => {
			const s = a[pf] || {};
			const row = document.createElement('div');
			row.className = 'pf' + (s.waiting ? ' waiting' : '');
			const icon = document.createElement('div');
			icon.className = 'pf-icon';
			icon.innerHTML = ICON[pf];
			const name = document.createElement('div');
			name.className = 'pf-name';
			name.textContent = NAME[pf];
			const sub = document.createElement('div');
			sub.className = 'pf-sub';
			const ctl = document.createElement('div');
			ctl.className = 'ctl';
			const btn = (text, cls, fn) => { const b = document.createElement('button'); b.type = 'button'; b.className = 'small ' + cls; b.textContent = text; b.onclick = fn; return b; };
			if (s.signed_in) {
				sub.append('Signed in as ');
				const b = document.createElement('b'); b.textContent = s.login || '?'; sub.append(b);
				// (one sign-in for both plugins: signing out here signs OBSPETS out of it too)
				if (s.shared) sub.append(', shared with OBSPETS');
				ctl.append(btn('Sign out', 'ghost', () => account('sign_out', pf)));
			} else if (s.waiting) {
				sub.textContent = 'Finish in your browser';
				if (a.code) {
					sub.append(': it shows the code ');
					const c = document.createElement('span'); c.className = 'code'; c.textContent = a.code; sub.append(c);
				}
				ctl.append(btn('Open it again', '', () => account('open')), btn('Cancel', 'ghost', () => account('cancel')));
			} else if (s.theirs) {
				// OBSPETS is signed in, from before sign-ins were shared: one more OK lets Sintools use it too
				sub.append('Signed in as ');
				const b = document.createElement('b'); b.textContent = s.theirs; sub.append(b);
				sub.append(` in OBSPETS. Allow Sintools to use it too: ${NAME[pf]} asks once more`);
				ctl.append(btn('Use in Sintools', 'primary', () => account('sign_in', pf)));
			} else {
				sub.textContent = SIGN_IN_FOR[pf] + (a.both ? '. Signs in OBSPETS too' : '');
				if (pf === 'youtube' && state.youtube?.reader === 'obspet' && state.youtube.login)
					sub.textContent = `OBSPETS reads ${state.youtube.login}'s chat already. Sign in too to moderate, send and set Stream Info`;
				ctl.append(btn('Sign in', 'primary', () => account('sign_in', pf)));
			}
			row.append(icon, name, sub, ctl);
			return row;
		}));
	}

	async function account(what, pf) {
		try {
			const j = await api('account', { method: 'POST', query: { do: what, ...(pf ? { pf } : {}) } });
			if (j.accounts) state.accounts = j.accounts;
			renderAccounts();
			renderChats();
			schedule(800);
		} catch (e) {
			toast(e.status ? e.message : "Can't reach OBS", true);
		}
	}

	// ------------------------------------------------------------ Chat+'s settings

	// Chats: each platform on or off, and which channel (empty: your own)
	function renderChats() {
		const box = $('#chats');
		const a = state.accounts || {};
		box.replaceChildren(...['twitch', 'kick'].map(pf => {
			const key = pf, chKey = pf + 'Channel';
			const row = document.createElement('div');
			row.className = 'set';
			row.dataset.k = key;
			const own = a[pf]?.signed_in ? a[pf].login : '';
			row.innerHTML = `<div class="set-name"><span class="pf-icon" style="display:inline-grid;width:18px;height:18px;vertical-align:-4px;margin-right:6px">${ICON[pf]}</span>${NAME[pf]} chat</div>
				<div class="set-hint"></div>
				<div class="ctl"><input type="text" spellcheck="false" autocomplete="off" maxlength="40" aria-label="${NAME[pf]} channel"><label class="toggle"><input type="checkbox"><span class="toggle-track"></span></label></div>`;
			const hint = row.querySelector('.set-hint'), text = row.querySelector('input[type=text]'), box2 = row.querySelector('input[type=checkbox]');
			text.placeholder = own ? `${own} (yours)` : 'channel name';
			text.value = chat[chKey] || '';
			box2.checked = !!chat[key];
			const ch = chat[chKey] || own;
			hint.textContent = !chat[key] ? 'Off.'
				: ch ? `Showing ${ch}'s chat.` + (!own ? ` Sign in with ${NAME[pf]} to moderate and send.` : chat[chKey] && chat[chKey] !== own ? ' You moderate it if you\'re a mod there.' : '')
				: `Sign in with ${NAME[pf]}, or type a channel.`;
			row.classList.toggle('off', !chat[key]);
			box2.onchange = () => change({ [key]: box2.checked });
			let t = null;
			const commit = () => { clearTimeout(t); const v = text.value.trim(); if (v !== (chat[chKey] || '')) change({ [chKey]: v }); };
			text.oninput = () => { clearTimeout(t); t = setTimeout(commit, 700); };
			text.onchange = commit;
			text.onkeydown = e => { if (e.key === 'Enter') commit(); };
			return row;
		}), youtubeRow());
	}

	// YouTube: your own channel only (the one Sintools or OBSPETS reads), on or off
	function youtubeRow() {
		const y = state.youtube || {};
		const on = chat.youtube !== false;
		const row = document.createElement('div');
		row.className = 'set';
		row.dataset.k = 'youtube';
		row.innerHTML = `<div class="set-name"><span class="pf-icon" style="display:inline-grid;width:18px;height:18px;vertical-align:-4px;margin-right:6px">${ICON.youtube}</span>YouTube chat</div>
			<div class="set-hint"></div>
			<div class="ctl"><label class="toggle"><input type="checkbox" aria-label="YouTube chat"><span class="toggle-track"></span></label></div>`;
		const hint = row.querySelector('.set-hint'), box = row.querySelector('input[type=checkbox]');
		hint.textContent = on && !y.signedIn ? 'Sign in with YouTube to moderate and send.' : '';
		hint.hidden = !hint.textContent;
		box.checked = on;
		row.classList.toggle('off', !on);
		box.onchange = () => change({ youtube: box.checked });
		return row;
	}

	function fmt(k, v) {
		if (k === 'ac.textSize') return v + ' px';
		if (k === 'ac.volume') return v + '%';
		if (k === 'ac.soundGap') return +v === 0 ? 'Always' : (+v).toFixed(1).replace(/\.0$/, '') + ' s';
		if (['scale', 'speed', 'volume', 'ttsVolume', 'ttsRate', 'hold', 'gap', 'al.hold', 'al.volume'].includes(k)) return fmtAl(k, v);
		if (k === 'textSize') return v + ' px';
		if (k === 'soundVolume') return v + '%';
		if (k === 'scroll') return '×' + (+v).toFixed(2).replace(/\.?0+$/, '');
		return String(v);
	}

	function paintRange(input, k) {
		const lo = +input.min, hi = +input.max;
		input.style.setProperty('--pct', ((+input.value - lo) / (hi - lo) * 100) + '%');
		const v = input.parentElement.querySelector('.value');
		if (v) v.textContent = fmt(k, input.value);
	}

	// binds every [data-k] control once
	function bind() {
		for (const set of $$('[data-k]')) {
			const k = set.dataset.k;
			if (k === 'twitch' || k === 'kick' || k === 'youtube') continue;
			const box = set.matches('label.toggle') ? set.querySelector('input') : set.querySelector('.ctl input[type=checkbox]');
			const range = set.querySelector('input[type=range]');
			const text = set.querySelector('input[type=text]');
			const seg = set.querySelector('.seg');
			const chips = set.querySelector('.chips');
			if (box) box.onchange = () => change({ [k]: box.checked });
			if (range) {
				range.oninput = () => paintRange(range, k);
				range.onchange = () => {
					change({ [k]: +range.value });
					if (k === 'soundVolume') chime();
				};
			}
			if (text) {
				let t = null;
				const commit = () => { clearTimeout(t); if (text.value !== chat[k]) change({ [k]: text.value }); };
				text.oninput = () => { clearTimeout(t); t = setTimeout(commit, 900); };
				text.onchange = commit;
			}
			if (seg) {
				for (const pair of seg.dataset.choices.split(',')) {
					const [v, label] = pair.split(':');
					const b = document.createElement('button');
					b.type = 'button';
					b.dataset.v = v;
					b.textContent = label;
					b.onclick = () => {
						change({ [k]: /^\d+$/.test(v) ? +v : v });
						if (k === 'soundFile') chime();
					};
					seg.append(b);
				}
			}
			if (chips) {
				for (const [id, label] of Object.entries(KINDS)) {
					const b = document.createElement('button');
					b.type = 'button';
					b.dataset.v = id;
					b.textContent = label;
					b.onclick = () => {
						const on = new Set((chat.activityKinds || '').split(',').filter(Boolean));
						on.has(id) ? on.delete(id) : on.add(id);
						change({ activityKinds: Object.keys(KINDS).filter(x => on.has(x)).join(',') });
					};
					chips.append(b);
				}
			}
		}
		$('#testSound').onclick = () => chime(true);
		$('#reset').onclick = async () => {
			if (!confirm("Put all of Chat+'s settings back to the defaults? (The sign-in stays.)")) return;
			try {
				await api('chat/reset', { method: 'POST' });
				await refresh();
				toast("Chat+'s settings are back to the defaults.");
			} catch { toast("Can't reach OBS", true); }
		};
		$('#showDock').onclick = async () => {
			try { await api('dock', { method: 'POST' }); toast('The Chat+ dock is open in OBS.'); schedule(600); } catch { toast("Can't reach OBS", true); }
		};
		const ver = $('#version');
		ver.style.cursor = 'pointer';
		ver.title = 'Check for updates';
		ver.onclick = () => window.SINTOOLS_CHECK_UPDATE?.();
	}

	async function chime(tell = false) {
		if (!chat.soundVolume) { if (tell) toast('The volume is at 0%.'); return; }
		try {
			await api('chime', { method: 'POST', query: { file: chat.soundFile, volume: chat.soundVolume } });
		} catch (e) {
			toast(e.status ? e.message : "Can't reach OBS", true);
		}
	}

	// shows `chat` in every control (a control being edited keeps what's typed)
	function paint() {
		for (const set of $$('[data-k]')) {
			const k = set.dataset.k;
			if (k === 'twitch' || k === 'kick') continue;
			const v = chat[k];
			const box = set.matches('label.toggle') ? set.querySelector('input') : set.querySelector('.ctl input[type=checkbox]');
			const range = set.querySelector('input[type=range]');
			const text = set.querySelector('input[type=text]');
			if (box) box.checked = !!v;
			if (range && document.activeElement !== range) { range.value = v; paintRange(range, k); }
			if (text && document.activeElement !== text) text.value = v ?? '';
			for (const b of set.querySelectorAll('.seg button')) b.classList.toggle('on', String(v) === b.dataset.v);
			const kinds = new Set(String(chat.activityKinds || '').split(','));
			for (const b of set.querySelectorAll('.chips button')) b.classList.toggle('on', kinds.has(b.dataset.v));
		}
		// what depends on what
		$('.set[data-k="clock24"]').classList.toggle('off', !chat.timestamps);
		const act = !!chat.activity;
		for (const k of ['activityKinds', 'kickFollows']) $(`.set[data-k="${k}"]`).classList.toggle('off', !act);
		const snd = chat.sound !== 'off';
		$('.set[data-k="soundQuiet"]').hidden = chat.sound !== 'quiet';
		for (const k of ['soundFile', 'soundVolume']) $(`.set[data-k="${k}"]`).classList.toggle('off', !snd);
		$('#soundHint').textContent = { off: 'No chat sound.', quiet: 'Only the first message after chat was quiet for a while.', all: 'Every message, at most one chime every 3 seconds.' }[chat.sound] || '';
		paintMini();
	}

	// the small preview in the rail
	function paintMini() {
		const m = $('#mini');
		const both = chat.twitch && chat.kick;
		const time = chat.timestamps ? `<span class="ts">${chat.clock24 ? '21:04' : '9:04'}</span>` : '';
		const mark = pf => both ? `<span class="pfm">${ICON[pf].replace('<svg', '<svg class="pfm"')}</span>` : '';
		const lines = [
			[chat.twitch || !chat.kick ? 'twitch' : 'kick', '#ff7f50', 'pixelfox', 'that clutch was clean <i class="e"></i>'],
			[chat.kick ? 'kick' : 'twitch', '#5f9ea0', 'nightowl_', 'gg, what crosshair do you use?'],
			null,
			[chat.twitch || !chat.kick ? 'twitch' : 'kick', '#9acd32', 'mossy', 'first time here, love the overlay'],
		];
		m.innerHTML = lines.map((l, i) => l ? `<div class="l${chat.alternate && i % 2 ? ' alt' : ''}">${time}${mark(l[0])}<span class="n" style="color:${l[1]}">${l[2]}</span>: ${l[3]}</div>`
			: `<div class="ev">${time}<span class="ek">Follow</span><b>quietstorm</b> followed</div>`).join('');
		m.style.fontSize = (chat.textSize || 13) + 'px';
		m.style.lineHeight = Math.round((chat.textSize || 13) * 1.54) + 'px';
		m.classList.toggle('noact', !chat.activity || !String(chat.activityKinds || '').includes('follow'));
		const dock = $('#dockState');
		dock.textContent = !state.browser ? "Chat+ can't show: OBS's browser isn't loaded." : state.dock ? 'The Chat+ dock is open in OBS.' : 'The Chat+ dock is closed.';
		$('#showDock').hidden = !state.browser || state.dock;
	}

	// ------------------------------------------------------------ Chat overlays

	// The Sintools Chat sources' look ("stream") and Screen chat's own ("screen", used only while
	// screenOwn is on). Each change goes to the plugin at once, and both follow it live: the link
	// never changes.
	let ov = { stream: {}, screen: {}, screenOwn: false };
	let ovBusy = 0, ovChain = Promise.resolve();
	let tab = 'stream';
	try { if (localStorage.getItem('overlayTab') === 'screen') tab = 'screen'; } catch { /* no storage */ }

	// what the rows below the tabs change
	const ovTarget = () => 'screen'; // (On stream's look is Sintools Chat's shared one: see below)
	const STYLE_HINT = {
		stream: 'Light paper chips with dark text, or dark chips with light text.',
		screen: 'Dark reads best over most games. Text only: no chips, a soft shadow behind the lines.',
	};

	function ovChange(patch) {
		for (const [k, v] of Object.entries(patch)) {
			if (v && typeof v === 'object') ov[k] = { ...ov[k], ...v };
			else ov[k] = v;
		}
		renderOverlay();
		saved('busy', 'Saving…');
		ovBusy++;
		ovChain = ovChain.then(async () => {
			try {
				const j = await api('overlay', { method: 'POST', body: patch });
				if (ovBusy === 1 && j.overlay) ov = j.overlay;
				saved('ok', 'Saved');
			} catch (e) {
				saved('err', e.status ? 'Not saved' : "Can't reach OBS");
			} finally {
				ovBusy--;
				renderOverlay();
			}
		});
	}

	function renderOverlay() {
		for (const b of $$('#ovTabs button')) {
			const on = b.dataset.tab === tab;
			b.classList.toggle('on', on);
			b.setAttribute('aria-selected', String(on));
		}
		for (const el of $$('#overlay [data-pane]')) el.hidden = el.dataset.pane !== tab;

		const s = state.screenChat || {};
		$('#scOn').checked = !!s.on;
		$('#scHint').textContent = s.on ? 'Works while OBS is open.' : '';
		$('#scLinkRow').hidden = !s.on;
		$('#scUrl').value = s.url || '';
		$('#scModRow').hidden = !s.on;
		$('#scMod').checked = !!s.mod;
		$('#scModLinkRow').hidden = !s.on || !s.mod || !s.modUrl;
		$('#scModUrl').value = s.modUrl || '';
		for (const b of $$('#scOwn button')) b.classList.toggle('on', b.dataset.v === (ov.screenOwn ? '1' : '0'));
		$('#ownHint').textContent = '';
		$('#ovShared').textContent = ov.screenOwn ? '' : 'Screen chat looks like this too.';

		const target = ovTarget(), L = ov[target] || {};
		$('#ovRows').hidden = tab !== 'screen' || !ov.screenOwn; // (On stream: the shared look above)
		for (const set of $$('#ovRows [data-ov]')) {
			const k = set.dataset.ov, v = L[k];
			for (const b of set.querySelectorAll('.seg button')) {
				b.classList.toggle('on', String(v) === b.dataset.v);
				if (b.dataset.v === 'bare') b.hidden = target !== 'screen';
			}
			const r = set.querySelector('input[type=range]');
			if (r && document.activeElement !== r && v !== undefined) { r.value = v; paintRange(r, k === 'size' ? 'textSize' : k); }
			const box = set.querySelector('input[type=checkbox]');
			if (box) box.checked = !!v;
		}
		$('#ovRows [data-ov="look"] .set-hint').textContent = STYLE_HINT[target];
	}

	function bindOverlay() {
		for (const b of $$('#ovTabs button')) {
			b.onclick = () => {
				tab = b.dataset.tab;
				try { localStorage.setItem('overlayTab', tab); } catch { /* no storage */ }
				renderOverlay();
			};
		}
		for (const b of $$('#scOwn button')) {
			b.onclick = () => { if ((b.dataset.v === '1') !== !!ov.screenOwn) ovChange({ screenOwn: b.dataset.v === '1' }); };
		}
		for (const set of $$('#ovRows [data-ov]')) {
			const k = set.dataset.ov;
			const put = v => ovChange({ [ovTarget()]: { [k]: v } });
			const seg = set.querySelector('.seg');
			if (seg) {
				for (const pair of seg.dataset.choices.split(',')) {
					const [v, label] = pair.split(':');
					const b = document.createElement('button');
					b.type = 'button';
					b.dataset.v = v;
					b.textContent = label;
					b.onclick = () => put(/^\d+$/.test(v) ? +v : v);
					seg.append(b);
				}
			}
			const r = set.querySelector('input[type=range]');
			if (r) {
				r.oninput = () => paintRange(r, k === 'size' ? 'textSize' : k);
				r.onchange = () => put(+r.value);
			}
			const box = set.querySelector('input[type=checkbox]');
			if (box) box.onchange = () => put(box.checked);
		}
		$('#scOn').onchange = async e => {
			const on = e.target.checked;
			try {
				const j = await api('screenchat', { method: 'POST', query: { on: on ? '1' : '0' } });
				state.screenChat = j.screenChat;
				if (on) toast('Chat URL on. Copy it into your overlay app.');
			} catch (err) {
				toast(err.status ? err.message : "Can't reach OBS", true);
			}
			renderOverlay();
		};
		$('#scCopy').onclick = async () => {
			const link = state.screenChat?.url || '';
			try { await navigator.clipboard.writeText(link); toast('Copied the link.'); }
			catch { $('#scUrl').select(); toast('Press Ctrl+C to copy it.'); }
		};
		$('#scTry').onclick = () => { const link = state.screenChat?.url; if (link) window.open(link + '?test=1', '_blank', 'noopener'); };
		$('#scUrl').onfocus = e => e.target.select();
		const setMod = async (on, fresh) => {
			try {
				const j = await api('screenchat', { method: 'POST', query: { mod: on ? '1' : '0', ...(fresh ? { new: '1' } : {}) } });
				state.screenChat = j.screenChat;
				if (fresh) toast('New moderation link: the old one no longer works. Paste this one into your overlay app.');
				else if (on) toast('Copy the moderation link into your overlay app.');
			} catch (err) {
				toast(err.status ? err.message : "Can't reach OBS", true);
			}
			renderOverlay();
		};
		$('#scMod').onchange = e => setMod(e.target.checked, false);
		$('#scModNew').onclick = () => setMod(true, true);
		$('#scModCopy').onclick = async () => {
			const link = state.screenChat?.modUrl || '';
			try { await navigator.clipboard.writeText(link); toast('Copied the moderation link. Keep it off stream.'); }
			catch { toast("Couldn't copy it: try again.", true); }
		};
		$('#scModTry').onclick = () => { const link = state.screenChat?.modUrl; if (link) window.open(link + '&test=1', '_blank', 'noopener'); };
	}

	// ------------------------------------------------------------ Sintools Chat's shared look

	// One look for every Sintools Chat in OBS (look.json in OBS's plugin_config/sintools-chat/), the
	// same one OBSPETS' settings change when OBSPETS is installed. Colors are OBS's (0xAABBGGRR).
	let cl = null, clBusy = 0, clChain = Promise.resolve(), clTab = 'look', clPrevTimer = null, clPrevSeq = 0;
	// Whose look the page changes: '' the shared one, or the name of a chat in OBS with a look of its
	// own ("Use the shared look" unticked, as OBSPETS' old chats are). null: not picked yet; the
	// first state picks the chat that's on stream.
	let clSrc = null;
	try { clTab = localStorage.getItem('chatLookTab') || 'look'; } catch { /* no storage */ }
	const clSources = () => state.chatLook?.sources || [];
	const clOwnSources = () => clSources().filter(s => !s.follow && s.look);
	// the look being changed, from a chatLook state ({look, shared, sources})
	function clLookOf(st) {
		if (!st) return null;
		if (clSrc === null) { // first time: the one on stream
			const own = (st.sources || []).filter(s => !s.follow && s.look), follow = (st.sources || []).filter(s => s.follow);
			const live = own.find(s => s.active) || own.find(s => s.showing);
			clSrc = live && !follow.some(s => s.active) ? live.name : own.length && !follow.length ? own[0].name : '';
		}
		if (clSrc) {
			const s = (st.sources || []).find(x => x.name === clSrc && !x.follow && x.look);
			if (s) return s.look;
			clSrc = ''; // (gone, or it follows the shared look now)
		}
		return st.look;
	}
	const custom = () => cl?.theme === 'custom';
	// [key, kind, name, hint, extra]: seg "v:Label,...", range [min, max, step, unit], toggle, color, alpha, text
	const CL_ROWS = {
		// (the Size tab starts with each chat's own width, height, shape and scale: buildSize)
		size: [
			['size', 'range', 'Text size', 'Every chat in this look. Scale above makes it bigger or smaller per chat.', [10, 60, 1, ' px']],
			['emote_scale', 'range', 'Emote size', 'Beside the text.', [50, 300, 5, '%']],
			['max', 'range', 'Messages on screen', 'The oldest goes when a new one comes.', [1, 50, 1, '']],
		],
		look: [
			['theme', 'seg', 'Look', 'Paper and Ink are chips with a brush-pen name. Custom: your font, colors and background.', 'paper:Paper,ink:Ink,custom:Custom'],
			['font', 'font', 'Font', 'Any font installed on this PC.', null, custom],
			['bold', 'toggle', 'Bold', '', null, custom],
			['italic', 'toggle', 'Italic', '', null, custom],
			['text_color', 'color', 'Text color', '', null, custom],
			['outline', 'range', 'Outline', 'A line around every letter, so text reads over anything.', [0, 12, 1, ' px'], custom],
			['outline_color', 'color', 'Outline color', '', null, () => custom() && cl.outline > 0],
			['shadow', 'toggle', 'Shadow', 'A soft shadow under the text.', null, custom],
			['bg', 'seg', 'Background', 'Behind each message, or one panel behind them all.', 'none:None,box:Each message,panel:One panel', custom],
			['bg_color', 'alpha', 'Background color', '', null, () => custom() && cl.bg !== 'none'],
			['radius', 'range', 'Corners', '', [0, 60, 1, ' px'], () => custom() && cl.bg !== 'none'],
			['padding', 'range', 'Padding', '', [0, 60, 1, ' px'], () => custom() && cl.bg !== 'none'],
			['gap', 'range', 'Space between messages', '', [0, 60, 1, ' px'], custom],
		],
		names: [
			['name_colors', 'seg', 'Name colors', "Each chatter's own color from Twitch or Kick, or one for everyone.", 'twitch:Their own,one:One color'],
			['name_color', 'color', 'Name color', '', null, () => cl.name_colors === 'one'],
			['readable', 'toggle', 'Keep names readable', 'Dark names get lighter on a dark look, light ones darker on a light look.', null, () => cl.name_colors !== 'one'],
			['name_line', 'toggle', 'Name on its own line', 'The message starts under the name.'],
			['colon', 'toggle', 'Colon after the name', ''],
			['badges', 'toggle', 'Badges', 'Broadcaster, mod, VIP, subscriber... (Twitch needs the Twitch sign-in for its pictures).'],
			['pronouns', 'toggle', 'Pronouns', 'From pronouns.alejo.io, for Twitch chatters who set theirs.'],
			['roles', 'toggle', 'Mark the broadcaster, mods and VIPs', 'A colored mark beside their messages.'],
			['role_color', 'color', 'Mark color', '', null, () => custom() && cl.roles],
		],
		msgs: [
			['mentions', 'toggle', 'Messages that name you stand out', 'When someone writes your channel name, or @ it.'],
			['mention_color', 'color', 'Mention color', '', null, () => cl.mentions],
			['highlights', 'toggle', 'Highlighted messages stand out', 'Twitch\'s "Highlight my message" (channel points) and YouTube Super Chats.'],
			['first', 'toggle', '"First chat" label', "A chatter's first message in your chat ever."],
			['replies', 'toggle', 'Show what a reply answers', 'A short line above it with the message it answers.'],
			['me_color', 'toggle', '/me in the chatter\'s color', ''],
			['emotes_7tv', 'toggle', '7TV emotes', ''],
			['emotes_bttv', 'toggle', 'BTTV emotes', ''],
			['emotes_ffz', 'toggle', 'FFZ emotes', ''],
			['big_emotes', 'toggle', 'Bigger emotes alone', 'A message of only emotes shows them twice as big.'],
		],
		screen: [
			['fade', 'seg', 'Fade out after', 'Old messages go away by themselves.', '0:Never,15:15s,30:30s,60:1m,120:2m,300:5m'],
			['order', 'seg', 'Newest message', '', 'up:At the bottom,down:At the top'],
			['align', 'seg', 'Side', 'Which edge the messages hug.', 'left:Left,right:Right'],
			['anim', 'seg', 'New messages', '', 'slide:Slide in,fade:Fade in,pop:Pop in,none:Just appear'],
			['history', 'toggle', 'Last messages when it starts', 'The chat shows the channel\'s last few messages when OBS opens, instead of starting empty.'],
		],
		activity: [
			['activity', 'toggle', 'Stream activity in the chat', 'Follows, subs, raids and the rest, each a line of its own among the messages. It comes from the Activity dock, so it shows what that dock hears. (YouTube\'s Super Chats and memberships are in the chat already.)'],
			['activity_kinds', 'kinds', 'Which ones', 'Tap to show or hide each kind. The Activity dock\'s Test event button sends one to try it.', 'follow:Follows,sub:Subs,resub:Resubs,gift:Gift subs,bomb:Gift bombs,raid:Raids,bits:Cheers,kicks:Kicks,host:Hosts,redeem:Redemptions,unlock:Emote unlocks,hype:Hype trains,power:Power-ups,charity:Charity,tip:Tips,shoutout:Shoutouts,streak:Watch streaks,ad:Ad breaks', () => cl.activity],
		],
		filters: [
			['hide_users', 'text', 'Hide these chatters · every platform', 'Comma separated: bots, usually. Only on stream: Chat+ keeps its own list, so you still see them there.'],
			['hide_twitch', 'text', 'Hide on Twitch', 'Only their Twitch messages.'],
			['hide_kick', 'text', 'Hide on Kick', 'Only their Kick messages.'],
			['hide_youtube', 'text', 'Hide on YouTube', 'Only their YouTube messages. Their handle, with or without the @.'],
			['hide_commands', 'toggle', 'Hide !commands', 'Messages that start with !, like !discord.'],
			['hide_links', 'toggle', 'Hide messages with links', ''],
			['words', 'text', 'Words', 'Comma separated. Messages with them are hidden, or the words are turned into ***.'],
			['words_mode', 'seg', 'Those words', '', 'hide:Hide the message,mask:Turn into ***', () => !!cl.words],
			['automod_hold', 'toggle', 'Wait for Auto mod', "A new message waits, unseen, until OBSPETS' Auto mod has checked it, so what it deletes never shows. Needs OBSPETS with Auto mod on."],
		],
	};

	// OBS color (0xAABBGGRR) <-> #rrggbb and alpha 0..255
	const hex2 = n => n.toString(16).padStart(2, '0');
	const obsToHex = c => '#' + hex2(c & 255) + hex2((c >>> 8) & 255) + hex2((c >>> 16) & 255);
	const hexToObs = (h, a) => (((a & 255) << 24) | (parseInt(h.slice(5, 7), 16) << 16) | (parseInt(h.slice(3, 5), 16) << 8) | parseInt(h.slice(1, 3), 16)) >>> 0;

	function clChange(patch) {
		cl = { ...cl, ...patch };
		renderChatLook();
		saved('busy', 'Saving…');
		clBusy++;
		clChain = clChain.then(async () => {
			try {
				const j = await api('chatlook', { method: 'POST', body: patch, query: clSrc ? { src: clSrc } : {} });
				if (clBusy === 1 && j.chatLook) { state.chatLook = j.chatLook; cl = clLookOf(j.chatLook); }
				saved('ok', 'Saved');
			} catch (e) {
				saved('err', e.status ? 'Not saved' : "Can't reach OBS");
			} finally {
				clBusy--;
				renderChatLook();
				clPreview();
			}
		});
	}

	// the preview: a still the plugin draws with the chat's own engine (again while emotes load)
	function clPreview(delay = 120) {
		clearTimeout(clPrevTimer);
		clPrevTimer = setTimeout(async () => {
			const img = $('#clPrev'), seq = ++clPrevSeq;
			if (!img || !cl) return;
			img.classList.add('busy');
			try {
				const w = Math.max(300, Math.min(560, img.parentElement.clientWidth - 20 || 440));
				const j = await api('chatlook/preview', { query: { w, h: 420, look: JSON.stringify(cl) } });
				if (seq !== clPrevSeq) return;
				img.src = 'data:image/png;base64,' + j.png;
				if (j.pending) clPreview(700);
			} catch { /* OBS closed: the banner says so */ }
			if (seq === clPrevSeq) img.classList.remove('busy');
		}, delay);
	}

	// ---- the Size tab's top: one chat's width, height, shape and scale. A chat on stream keeps them in
	// its source (Properties: Width, Height, Scale); the screen overlay in its own chat. The look's
	// sizes (text, emotes, how many messages) follow below, for every chat in that look.
	let szPick = '', szOv = null, szBusy = false, szOvAt = 0;
	let szShape = null; // the shape picked ('' free); null: the one the size matches
	const SZ_SHAPES = [['', 'Free'], ['16:9', '16:9 wide'], ['9:16', '9:16 tall'], ['1:1', '1:1 square'], ['4:3', '4:3'], ['3:4', '3:4']];
	const szRatio = v => { const [a, b] = v.split(':').map(Number); return a / b; };
	function szTargets() {
		const list = clSources().map(s => ({ key: 's:' + s.name, name: s.name, label: s.name, w: s.width, h: s.height, scale: s.scale || 100, live: s.active }));
		// (the overlay's chat: listed whenever it shows chat, at the engine's default size until it has one)
		if (szOv && (szOv.show || 'chat') === 'chat')
			list.push({ key: 'screen', label: 'Screen overlay', w: szOv.chatWidth > 0 ? szOv.chatWidth : 440, h: szOv.chatHeight > 0 ? szOv.chatHeight : 720, scale: szOv.scale || 100 });
		return list;
	}
	const szTarget = () => { const l = szTargets(); return l.find(t => t.key === szPick) || l.find(t => t.live) || l[0] || null; };
	async function szLoadOverlay(force) {
		if (!force && Date.now() - szOvAt < 3000) return;
		szOvAt = Date.now();
		try { szOv = (await api('screenoverlay')).screenOverlay || null; } catch { szOv = null; }
		renderSize();
	}
	async function szChange(patch) {
		const t = szTarget();
		if (!t || szBusy) return;
		szBusy = true;
		saved('busy', 'Saving…');
		try {
			if (t.key === 'screen') {
				const j = await api('screenoverlay', { method: 'POST', body: patch });
				if (j.screenOverlay) szOv = j.screenOverlay;
			} else {
				const j = await api('chatlook', { method: 'POST', body: patch, query: { src: t.name, do: 'size' } });
				if (j.chatLook) state.chatLook = j.chatLook;
			}
			saved('ok', 'Saved');
		} catch (e) {
			saved('err', e.status ? 'Not saved' : "Can't reach OBS");
		}
		szBusy = false;
		renderSize();
	}
	function buildSize() {
		const el = document.createElement('section'); // (not a div: #clRows' first .set keeps its line)
		el.id = 'clSize';
		el.innerHTML = `
			<div class="set wide">
				<div class="set-name">Which chat</div>
				<div class="set-hint" data-sz="whoHint"></div>
				<div class="ctl seg" data-sz="who" role="radiogroup" aria-label="Which chat to size"></div>
			</div>
			<div class="set" data-sz="row">
				<div class="set-name">Shape</div>
				<div class="set-hint">Keeps the width and sets the height to match. Free: any width and height.</div>
				<div class="ctl seg" data-sz="shape">${SZ_SHAPES.map(([v, l]) => `<button type="button" data-v="${v}">${l}</button>`).join('')}</div>
			</div>
			<div class="set" data-sz="row">
				<div class="set-name">Width and height</div>
				<div class="set-hint" data-sz="whHint"></div>
				<div class="ctl"><input type="number" min="100" max="8192" step="10" data-sz="w" aria-label="Chat width in px"><span class="muted">×</span><input type="number" min="50" max="8192" step="10" data-sz="h" aria-label="Chat height in px"><span class="muted">px</span></div>
			</div>
			<div class="set" data-sz="row">
				<div class="set-name">Scale</div>
				<div class="set-hint">The whole chat bigger or smaller (text, emotes, badges, boxes) in the same width and height. 100% is the look as it is.</div>
				<div class="ctl slider"><input type="range" min="25" max="400" step="5" data-sz="scale" aria-label="Chat scale"><span class="value" data-sz="scaleVal"></span><button type="button" class="small ghost" data-sz="scale100" title="Back to 100%">100%</button></div>
			</div>`;
		const q = k => el.querySelector(`[data-sz="${k}"]`);
		for (const b of q('shape').querySelectorAll('button')) {
			b.onclick = () => {
				const t = szTarget();
				if (!t) return;
				if (!b.dataset.v) { szShape = ''; renderSize(); return; }
				szShape = b.dataset.v;
				const h = Math.max(50, Math.min(8192, Math.round(t.w / szRatio(b.dataset.v))));
				szChange({ height: h });
			};
		}
		const wh = () => {
			const t = szTarget();
			if (!t) return;
			let w = Math.max(100, Math.min(8192, Math.round(+q('w').value || t.w)));
			let h = Math.max(50, Math.min(8192, Math.round(+q('h').value || t.h)));
			if (szShape) { // a shape picked: the other side follows the one changed
				if (w !== t.w) h = Math.max(50, Math.min(8192, Math.round(w / szRatio(szShape))));
				else w = Math.max(100, Math.min(8192, Math.round(h * szRatio(szShape))));
			}
			if (w !== t.w || h !== t.h) szChange({ width: w, height: h });
		};
		q('w').onchange = wh;
		q('h').onchange = wh;
		const r = q('scale');
		const show = () => { r.style.setProperty('--pct', ((+r.value - 25) / 375 * 100) + '%'); q('scaleVal').textContent = r.value + '%'; };
		r.oninput = show;
		r.onchange = () => szChange({ scale: +r.value });
		q('scale100').onclick = () => szChange({ scale: 100 });
		el._show = show;
		return el;
	}
	function renderSize() {
		const el = $('#clSize');
		if (!el) return;
		el.hidden = clTab !== 'size';
		if (el.hidden) return;
		szLoadOverlay(false);
		const q = k => el.querySelector(`[data-sz="${k}"]`);
		const list = szTargets(), t = szTarget();
		const who = q('who'), opts = JSON.stringify(list.map(x => [x.key, x.label]));
		if (who.dataset.opts !== opts) {
			who.dataset.opts = opts;
			who.textContent = '';
			for (const x of list) {
				const b = document.createElement('button');
				b.type = 'button';
				b.dataset.v = x.key;
				b.textContent = x.label;
				b.onclick = () => { szPick = x.key; szShape = null; renderSize(); };
				who.append(b);
			}
		}
		for (const b of who.querySelectorAll('button')) {
			b.classList.toggle('on', !!t && b.dataset.v === t.key);
			b.classList.toggle('live', !!list.find(x => x.key === b.dataset.v)?.live);
		}
		q('whoHint').textContent = !t
			? 'Add a Sintools Chat source in OBS, or turn on the screen overlay with chat, to size it here.'
			: t.key === 'screen' ? 'The chat in the window over your game. A wider chat makes the window wider; drag its corner to scale the window.'
			: (t.live ? 'On stream now. ' : '') + "This chat source's size in OBS (its Properties). To fit it in a scene, set it here rather than stretching it.";
		for (const row of el.querySelectorAll('[data-sz="row"]')) row.hidden = !t;
		if (!t) return;
		const match = SZ_SHAPES.find(([v]) => v && Math.abs(t.w / szRatio(v) - t.h) <= 2)?.[0] || '';
		const shape = szShape ?? match;
		for (const b of q('shape').querySelectorAll('button')) b.classList.toggle('on', b.dataset.v === shape);
		if (document.activeElement !== q('w')) q('w').value = t.w;
		if (document.activeElement !== q('h')) q('h').value = t.h;
		q('whHint').textContent = `Now ${t.w} × ${t.h} px` + (shape ? `, ${shape}. Change one side and the other follows.` : '.');
		const r = q('scale');
		if (document.activeElement !== r) { r.value = t.scale; el._show(); }
		q('scale100').hidden = t.scale === 100;
	}

	function buildChatLook() {
		const box = $('#clRows');
		box.textContent = '';
		box.append(buildSize());
		for (const [tabName, rows] of Object.entries(CL_ROWS)) {
			for (const [k, kind, name, hint, extra, when] of rows) {
				const set = document.createElement('div');
				set.className = 'set' + (kind === 'text' || kind === 'font' || kind === 'kinds' ? ' wide' : '');
				set.dataset.cl = k;
				set.dataset.cltab = tabName;
				set.innerHTML = '<div class="set-name"></div><div class="set-hint"></div><div class="ctl"></div>';
				set.querySelector('.set-name').textContent = name;
				set.querySelector('.set-hint').textContent = hint;
				const ctl = set.querySelector('.ctl');
				if (kind === 'seg') {
					ctl.classList.add('seg');
					for (const pair of extra.split(',')) {
						const [v, label] = pair.split(':');
						const b = document.createElement('button');
						b.type = 'button';
						b.dataset.v = v;
						b.textContent = label;
						b.onclick = () => clChange({ [k]: /^\d+$/.test(v) ? +v : v });
						ctl.append(b);
					}
				} else if (kind === 'kinds') { // a comma list of ids, each a chip that's on or off
					ctl.classList.add('chips');
					for (const pair of extra.split(',')) {
						const [v, label] = pair.split(':');
						const b = document.createElement('button');
						b.type = 'button';
						b.dataset.v = v;
						b.textContent = label;
						b.onclick = () => {
							const on = new Set(String(cl[k] || '').split(',').filter(Boolean));
							if (on.has(v)) on.delete(v); else on.add(v);
							clChange({ [k]: extra.split(',').map(x => x.split(':')[0]).filter(x => on.has(x)).join(',') });
						};
						ctl.append(b);
					}
				} else if (kind === 'range') {
					const [lo, hi, step, unit] = extra;
					ctl.classList.add('slider');
					ctl.innerHTML = `<input type="range" min="${lo}" max="${hi}" step="${step}"><span class="value"></span>`;
					const r = ctl.querySelector('input');
					r.setAttribute('aria-label', name);
					const show = () => {
						r.style.setProperty('--pct', ((+r.value - lo) / (hi - lo) * 100) + '%');
						ctl.querySelector('.value').textContent = r.value + unit;
					};
					r.oninput = show;
					r.onchange = () => clChange({ [k]: +r.value });
					set._show = show;
				} else if (kind === 'toggle') {
					ctl.innerHTML = '<label class="toggle"><input type="checkbox"><span class="toggle-track"></span></label>';
					const c = ctl.querySelector('input');
					c.setAttribute('aria-label', name);
					c.onchange = () => clChange({ [k]: c.checked });
				} else if (kind === 'color' || kind === 'alpha') {
					ctl.innerHTML = '<input type="color">' + (kind === 'alpha' ? '<input type="range" class="alpha" min="0" max="255" step="1" title="How solid">' : '');
					const c = ctl.querySelector('input[type=color]'), a = ctl.querySelector('.alpha');
					c.setAttribute('aria-label', name);
					const put = () => clChange({ [k]: hexToObs(c.value, a ? +a.value : 255) });
					c.onchange = put;
					if (a) { a.oninput = () => a.style.setProperty('--pct', (+a.value / 255 * 100) + '%'); a.onchange = put; }
				} else { // text, font
					ctl.innerHTML = '<input type="text" spellcheck="false" autocomplete="off">';
					const t = ctl.querySelector('input');
					t.setAttribute('aria-label', name);
					if (kind === 'font') {
						t.setAttribute('list', 'clFonts');
						t.placeholder = 'Segoe UI';
					}
					t.onchange = () => clChange({ [k]: t.value.trim() });
				}
				set._when = when;
				set._kind = kind;
				box.append(set);
			}
		}
		// fonts on this PC, where the browser can list them (Chrome and Edge ask first)
		const dl = document.createElement('datalist');
		dl.id = 'clFonts';
		for (const f of ['Segoe UI', 'Arial', 'Bahnschrift', 'Calibri', 'Cambria', 'Consolas', 'Georgia', 'Impact', 'Tahoma', 'Trebuchet MS', 'Verdana'])
			dl.append(Object.assign(document.createElement('option'), { value: f }));
		box.append(dl);
	}

	function renderTarget() {
		const own = clOwnSources(), box = $('#clTarget');
		box.hidden = !own.length;
		if (!own.length) return;
		const follow = clSources().filter(s => s.follow);
		const pick = $('#clTargetPick');
		const opts = [['', 'Shared look'], ...own.map(s => [s.name, s.name])];
		if (pick.dataset.opts !== JSON.stringify(opts)) {
			pick.dataset.opts = JSON.stringify(opts);
			pick.textContent = '';
			for (const [v, label] of opts) {
				const b = document.createElement('button');
				b.type = 'button';
				b.dataset.v = v;
				b.textContent = label;
				b.onclick = () => {
					if (clSrc === v || clBusy) return;
					clSrc = v;
					cl = clLookOf(state.chatLook);
					renderChatLook();
					clPreview(0);
				};
				pick.append(b);
			}
		}
		for (const b of pick.querySelectorAll('button')) {
			const s = own.find(x => x.name === b.dataset.v);
			b.classList.toggle('on', b.dataset.v === (clSrc || ''));
			b.title = s ? (s.active ? 'On stream now. ' : '') + 'Has a look of its own' : 'For every chat with "Use the shared look" ticked';
			b.classList.toggle('live', !!s?.active);
		}
		const names = l => l.map(s => s.name).join(', ');
		$('#clTargetHint').textContent = clSrc
			? `${clSrc} has a look of its own (in OBS, "Use the shared look" is unticked in its Properties). What you change here changes only it.`
			: follow.length ? `The shared look: ${names(follow)} use${follow.length === 1 ? 's' : ''} it. ${names(own)} ${own.length === 1 ? 'has' : 'have'} a look of ${own.length === 1 ? 'its' : 'their'} own: pick ${own.length === 1 ? 'it' : 'one'} to change ${own.length === 1 ? 'it' : 'that'}.`
				: `No chat in OBS uses the shared look yet. ${names(own)} ${own.length === 1 ? 'has' : 'have'} a look of ${own.length === 1 ? 'its' : 'their'} own: pick ${own.length === 1 ? 'it' : 'one'} to change what's on stream.`;
		$('#clOwn').hidden = !clSrc;
		if (clSrc) $('#clOwnText').textContent = follow.length
			? `Make ${clSrc}'s look the shared one (${names(follow)} change${follow.length === 1 ? 's' : ''} to it too), or have it use the shared look.`
			: `Make this the shared look, so every new Sintools Chat${state.chatLook?.shared ? ' and OBSPETS' : ''} uses it too.`;
		$('#clPrevLabel').textContent = clSrc ? `Made-up chat in ${clSrc}'s look` : 'Made-up chat in the shared look';
	}

	function renderChatLook() {
		const look = cl;
		renderTarget();
		const sh = state.chatLook?.shared;
		$('#clShared').hidden = !sh || !!clSrc;
		if (sh) $('#clShared').innerHTML = `<b>Shared with ${sh}.</b> ${sh}'s settings change this same look: a change here shows there too, and on every chat either one draws.`;
		for (const b of $$('#clTabs button')) {
			const on = b.dataset.tab === clTab;
			b.classList.toggle('on', on);
			b.setAttribute('aria-selected', String(on));
		}
		renderSize();
		if (!look) return;
		for (const set of $$('#clRows [data-cl]')) {
			const k = set.dataset.cl, v = look[k];
			set.hidden = set.dataset.cltab !== clTab || (set._when && !set._when());
			if (set.hidden) continue;
			const kind = set._kind;
			if (kind === 'seg') for (const b of set.querySelectorAll('.seg button')) b.classList.toggle('on', String(v) === b.dataset.v);
			else if (kind === 'kinds') { const on = String(v || '').split(','); for (const b of set.querySelectorAll('.chips button')) { b.classList.toggle('on', on.includes(b.dataset.v)); b.setAttribute('aria-pressed', String(on.includes(b.dataset.v))); } }
			else if (kind === 'range') { const r = set.querySelector('input'); if (document.activeElement !== r) { r.value = v; set._show(); } }
			else if (kind === 'toggle') set.querySelector('input').checked = !!v;
			else if (kind === 'color' || kind === 'alpha') {
				const c = set.querySelector('input[type=color]'), a = set.querySelector('.alpha');
				c.value = obsToHex(v >>> 0);
				if (a && document.activeElement !== a) { a.value = (v >>> 24) & 255; a.style.setProperty('--pct', (+a.value / 255 * 100) + '%'); }
			} else { const t = set.querySelector('input'); if (document.activeElement !== t) t.value = v ?? ''; }
		}
	}

	function bindChatLook() {
		buildChatLook();
		for (const b of $$('#clTabs button')) {
			b.onclick = () => {
				clTab = b.dataset.tab;
				try { localStorage.setItem('chatLookTab', clTab); } catch { /* no storage */ }
				renderChatLook();
			};
		}
		const follow = async (share) => {
			const name = clSrc;
			if (!name || clBusy) return;
			const others = clSources().filter(s => s.follow).map(s => s.name);
			if (share && others.length && !confirm(`Make ${name}'s look the shared look? ${others.join(', ')} change${others.length === 1 ? 's' : ''} to it too.`)) return;
			if (!share && !confirm(`${name} drops its own look and uses the shared look. Go ahead?`)) return;
			try {
				const j = await api('chatlook', { method: 'POST', query: { src: name, do: share ? 'share' : 'follow' } });
				clSrc = '';
				if (j.chatLook) { state.chatLook = j.chatLook; cl = clLookOf(j.chatLook); }
				renderChatLook();
				clPreview(0);
				toast(share ? `${name}'s look is the shared look now.` : `${name} uses the shared look now.`);
			} catch (e) { toast(e.status ? e.message : "Can't reach OBS", true); }
		};
		$('#clShare').onclick = () => follow(true);
		$('#clFollow').onclick = () => follow(false);
		$('#clReset').onclick = async () => {
			const name = clSrc;
			if (!confirm(name ? `Put ${name}'s look back to how it came?` : 'Put the chat look back to how it came? Every Sintools Chat that uses the shared look changes.')) return;
			try {
				const r = await fetch(`/settings/api/chatlook?${new URLSearchParams({ k: KEY, ...(name ? { src: name } : {}) })}`, { method: 'POST', body: 'reset' });
				const j = await r.json();
				if (j.chatLook) { state.chatLook = j.chatLook; cl = clLookOf(j.chatLook); }
				renderChatLook();
				clPreview(0);
				toast('The chat look is back to how it came.');
			} catch { toast("Can't reach OBS", true); }
		};
	}

	// ------------------------------------------------------------ Alerts

	// Sintools Alerts' settings (the same for every source): what every alert does, each look's
	// ("paper", "onyx") and each kind's ("ev"). Each change goes to the plugin at once; every source
	// takes it on its next frame.
	let al = null, alBusy = 0, alChain = Promise.resolve();
	let alTab = 'events', alLook = 'onyx', alPrevKind = 'follow';
	const alOpen = new Set(); // the kinds opened for editing
	try {
		alTab = localStorage.getItem('alertsTab') || alTab;
	} catch { /* no storage */ }
	// The look is every source's (the plugin sets them all): show the one they have. When sources
	// differ (one changed in its Properties), the saved one, and say so.
	function alSyncLook() {
		const n = state?.alertLooks || {};
		alLook = n.onyx && !n.paper ? 'onyx' : n.paper && !n.onyx ? 'paper' : al?.look === 'paper' ? 'paper' : 'onyx';
		const mixed = $('#alLookMixed');
		if (mixed) mixed.hidden = !(n.onyx && n.paper);
	}
	const esc = s => String(s ?? '').replace(/[&<>"]/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' })[c]);

	function merge(into, patch) {
		for (const [k, v] of Object.entries(patch)) {
			if (v && typeof v === 'object' && !Array.isArray(v)) into[k] = merge({ ...(into[k] || {}) }, v);
			else into[k] = v;
		}
		return into;
	}

	function alChange(patch) {
		merge(al, patch);
		renderAlerts();
		saved('busy', 'Saving…');
		alBusy++;
		alChain = alChain.then(async () => {
			try {
				const j = await api('alerts', { method: 'POST', body: patch });
				if (alBusy === 1 && j.alerts) al = j.alerts;
				saved('ok', 'Saved');
			} catch (e) {
				saved('err', e.status ? 'Not saved' : "Can't reach OBS");
			} finally {
				alBusy--;
				renderAlerts();
				preview();
			}
		});
	}

	async function alDo(what, kind) {
		try {
			const j = await api('alerts/do', { method: 'POST', query: { what, ...(kind ? { kind } : {}) } });
			if (j.alerts) al = j.alerts;
			renderAlerts();
			return true;
		} catch (e) {
			toast(e.status ? e.message : "Can't reach OBS", true);
			return false;
		}
	}

	// the picture of the chosen kind in the chosen look, drawn by the plugin
	let prevTimer = null, prevN = 0;
	function preview() {
		clearTimeout(prevTimer);
		prevTimer = setTimeout(() => {
			const img = $('#alPrev');
			img.classList.add('busy');
			img.onload = img.onerror = () => img.classList.remove('busy');
			img.src = `/settings/api/alerts/preview?${new URLSearchParams({ look: alLook, kind: alPrevKind, k: KEY, n: ++prevN })}`;
		}, 200);
	}

	// a kind's text in the list: its {vars} bold, [ ... ] kept, {s} as an s
	function lineOf(kind) {
		const t = al.ev?.[kind]?.text || '';
		return esc(t).replace(/\[|\]/g, '').replace(/\{s\}/g, 's').replace(/\{(\w+)\}/g, '<b>{$1}</b>');
	}

	const fileName = f => f && f !== 'none' ? f.replace(/^[a-z]+-(sound|image)-[0-9a-f]+\./, 'uploaded .') : '';
	// an uploaded sound as people know it: its own file name (older uploads: "Your uploaded .wav")
	const builtin = v => (state.alertSounds || []).find(b => b.id === v);
	const soundLabel = e => builtin(e.sound)?.label || e.soundName || `Your ${fileName(e.sound)}`;

	function buildEvents() {
		const box = $('#alEvents');
		box.replaceChildren(...(state.alertKinds || []).map(k => {
			const row = document.createElement('div');
			row.className = 'al-ev';
			row.dataset.kind = k.id;
			row.innerHTML = `
				<div class="al-ev-head">
					<label class="toggle" title="${esc(k.label)} alerts on or off"><input type="checkbox" data-e="on" aria-label="${esc(k.label)} alerts"><span class="toggle-track"></span></label>
					<div class="al-ev-name">${esc(k.label)}</div>
					<div class="al-ev-line"></div>
					<select class="al-ev-snd" data-snd aria-label="${esc(k.label)} sound" title="${esc(k.label)}'s sound. Or drop a sound file on this row."></select>
					<button type="button" class="small" data-test>Test</button>
					<button type="button" class="small ghost al-ev-more" aria-expanded="false">Edit</button>
				</div>
				<div class="al-ev-body" hidden>
					<div class="set wide">
						<div class="set-name">Text</div>
						<div class="set-hint">The line under the name. Can use ${['name', ...k.vars.split(',').map(s => s.trim()).filter(Boolean)].map(v => `<code>{${v}}</code>`).join(' ')}. Words in <code>[ ]</code> go when a value in them is empty, and <code>{s}</code> is an s after any number but 1.</div>
						<div class="ctl"><input type="text" data-e="text" maxlength="200" spellcheck="false" aria-label="${esc(k.label)} text"></div>
					</div>
					<div class="set">
						<div class="set-name">Seal</div>
						<div class="set-hint">Paper's red seal, up to 6 letters. Empty: no seal.</div>
						<div class="ctl"><input type="text" data-e="seal" maxlength="6" spellcheck="false" style="width:90px" aria-label="${esc(k.label)} seal"></div>
					</div>
					${k.min ? `<div class="set">
						<div class="set-name">${esc(k.min)}</div>
						<div class="set-hint">Smaller ones get no alert.</div>
						<div class="ctl"><input type="number" data-e="min" min="0" max="1000000" step="1" aria-label="${esc(k.min)}"></div>
					</div>` : ''}
					<div class="set">
						<div class="set-name">Stays for</div>
						<div class="set-hint">0: the same as every alert (Timing and filters).</div>
						<div class="ctl slider"><input type="range" data-e="hold" min="0" max="30" step="0.5" aria-label="${esc(k.label)} stays for"><span class="value"></span></div>
					</div>
					<div class="set">
						<div class="set-name">Message</div>
						<div class="set-hint">The viewer's own words under it, when there are any.</div>
						<div class="ctl"><label class="toggle"><input type="checkbox" data-e="msg" aria-label="${esc(k.label)} message"><span class="toggle-track"></span></label></div>
					</div>
					<div class="set">
						<div class="set-name">Read it out</div>
						<div class="set-hint">The message, in the voice set under Sound and voice.</div>
						<div class="ctl"><label class="toggle"><input type="checkbox" data-e="tts" aria-label="${esc(k.label)} read out"><span class="toggle-track"></span></label></div>
					</div>
					<div class="set">
						<div class="set-name">Sound</div>
						<div class="set-hint" data-sound-hint></div>
						<div class="ctl"><div class="seg" data-e="sound"><button type="button" data-v="">The look's</button><button type="button" data-v="none">None</button><button type="button" data-v="*">Your own…</button></div><button type="button" class="small ghost" data-link="sound">From a link…</button><input type="file" accept=".wav,.mp3,.m4a,.aac,.flac,.ogg,.oga,.opus,audio/*" hidden data-up="sound"></div>
						<div class="al-link" data-link-row="sound" hidden><input type="url" spellcheck="false" placeholder="https:// link to a sound file" aria-label="Link to a sound"><button type="button" class="small primary">Add</button><button type="button" class="small ghost">Cancel</button></div>
					</div>
					<div class="set">
						<div class="set-name">Its volume</div>
						<div class="set-hint">On top of every alert's volume. Over 100%: louder than the file.</div>
						<div class="ctl slider"><input type="range" data-e="volume" min="0" max="200" step="5" aria-label="${esc(k.label)} volume"><span class="value"></span></div>
					</div>
					<div class="set">
						<div class="set-name">Picture</div>
						<div class="set-hint" data-image-hint></div>
						<div class="ctl"><button type="button" class="small" data-pick="image">Choose…</button><button type="button" class="small ghost" data-link="image">From a link…</button><button type="button" class="small ghost" data-clear="image" hidden>Remove</button><input type="file" accept="image/png,image/jpeg,image/gif,image/webp,video/webm,video/mp4,.webm,.mp4" hidden data-up="image"></div>
						<div class="al-link" data-link-row="image" hidden><input type="url" spellcheck="false" placeholder="https:// link to a picture, GIF or video, or a GIPHY page" aria-label="Link to a picture or video"><button type="button" class="small primary">Add</button><button type="button" class="small ghost">Cancel</button></div>
					</div>
				</div>`;
			const put = (key, v) => alChange({ ev: { [k.id]: { [key]: v } } });
			const look = () => { if (alPrevKind !== k.id) { alPrevKind = k.id; $('#alPrevKind').value = k.id; preview(); } };
			row.querySelector('[data-e="on"]').onchange = e => put('on', e.target.checked);
			row.querySelector('[data-test]').onclick = async () => {
				look();
				if (await alDo('test', k.id)) toast(`A made-up ${k.label.toLowerCase()} went to every Sintools Alerts source.`);
			};
			const more = row.querySelector('.al-ev-more');
			more.onclick = () => {
				alOpen.has(k.id) ? alOpen.delete(k.id) : alOpen.add(k.id);
				if (alOpen.has(k.id)) look();
				renderAlerts();
			};
			for (const inp of row.querySelectorAll('input[type=text][data-e]')) {
				let t = null;
				const commit = () => { clearTimeout(t); const key = inp.dataset.e; if (inp.value !== (al.ev[k.id][key] ?? '')) { look(); put(key, inp.value); } };
				inp.oninput = () => { clearTimeout(t); t = setTimeout(commit, 700); };
				inp.onchange = commit;
			}
			const min = row.querySelector('[data-e="min"]');
			if (min) min.onchange = () => { const v = Math.max(0, Math.round(+min.value || 0)); put('min', v); };
			for (const r of row.querySelectorAll('input[type=range][data-e]')) {
				r.oninput = () => paintRange(r, 'al.' + r.dataset.e);
				r.onchange = () => { look(); put(r.dataset.e, +r.value); };
			}
			for (const key of ['msg', 'tts']) row.querySelector(`[data-e="${key}"]`).onchange = e => { look(); put(key, e.target.checked); };
			const upSound = row.querySelector('[data-up="sound"]'), upImage = row.querySelector('[data-up="image"]');
			for (const b of row.querySelectorAll('[data-e="sound"] button')) {
				b.onclick = () => {
					if (b.dataset.v === '*') upSound.click();
					else put('sound', b.dataset.v);
				};
			}
			row.querySelector('[data-pick="image"]').onclick = () => upImage.click();
			row.querySelector('[data-clear="image"]').onclick = () => { look(); put('image', ''); };
			// a picture, GIF, video or sound from a link: the file itself, or what a page shares (GIPHY)
			for (const b of row.querySelectorAll('[data-link]')) {
				const slot = b.dataset.link, box = row.querySelector(`[data-link-row="${slot}"]`);
				const [inp, add, cancel] = box.children;
				const close = () => { box.hidden = true; inp.value = ''; };
				b.onclick = () => { box.hidden = !box.hidden; if (!box.hidden) inp.focus(); };
				cancel.onclick = close;
				const go = async () => {
					const url = inp.value.trim();
					if (!url) return;
					look();
					add.disabled = true;
					saved('busy', 'Downloading…');
					try {
						const r = await fetch(`/settings/api/alerts/link?${new URLSearchParams({ kind: k.id, slot, k: KEY })}`, { method: 'POST', body: JSON.stringify({ url }), headers: { 'Content-Type': 'application/json' }, cache: 'no-store' });
						const j = await r.json().catch(() => ({}));
						if (!r.ok) throw Object.assign(new Error(j.error || 'error'), { status: r.status });
						al = j.alerts;
						saved('ok', 'Saved');
						close();
						renderAlerts();
						preview();
					} catch (e) {
						saved('err', 'Not saved');
						toast(e.status ? e.message : "Can't reach OBS", true);
					}
					add.disabled = false;
				};
				add.onclick = go;
				inp.onkeydown = e => { if (e.key === 'Enter') go(); else if (e.key === 'Escape') close(); };
			}
			const upload = async (slot, f) => {
				if (f.size > 24 * 1024 * 1024) { toast('That file is over 24 MB.', true); return; }
				look();
				saved('busy', 'Uploading…');
				try {
					const r = await fetch(`/settings/api/alerts/file?${new URLSearchParams({ kind: k.id, slot, name: f.name || '', k: KEY })}`, { method: 'POST', body: f, cache: 'no-store' });
					const j = await r.json().catch(() => ({}));
					if (!r.ok) throw Object.assign(new Error(j.error || 'error'), { status: r.status });
					al = j.alerts;
					saved('ok', 'Saved');
					renderAlerts();
					preview();
				} catch (e) {
					saved('err', 'Not saved');
					toast(e.status ? e.message : "Can't reach OBS", true);
				}
			};
			for (const up of [upSound, upImage]) {
				up.onchange = () => {
					const f = up.files?.[0];
					up.value = '';
					if (f) upload(up.dataset.up, f);
				};
			}
			// the row's own sound picker: the look's, none, any sound an alert already has, or a new one
			const snd = row.querySelector('[data-snd]');
			snd.onchange = () => {
				const v = snd.value;
				if (v === '+') { snd.value = al.ev[k.id].sound || ''; upSound.click(); return; }
				const from = Object.values(al.ev || {}).find(e => e.sound === v);
				look();
				alChange({ ev: { [k.id]: { sound: v, soundName: from?.soundName || '' } } });
			};
			// a sound, picture or video dropped on the row
			const isSound = f => /^audio\//.test(f.type) || /\.(wav|mp3|m4a|aac|flac|ogg|oga|opus)$/i.test(f.name);
			const isImage = f => /^(image|video)\//.test(f.type) || /\.(png|jpe?g|gif|webp|webm|mp4)$/i.test(f.name);
			row.addEventListener('dragover', e => {
				if (!e.dataTransfer?.types?.includes('Files')) return;
				e.preventDefault();
				e.dataTransfer.dropEffect = 'copy';
				row.classList.add('drop');
			});
			row.addEventListener('dragleave', e => { if (!row.contains(e.relatedTarget)) row.classList.remove('drop'); });
			row.addEventListener('drop', e => {
				e.preventDefault();
				row.classList.remove('drop');
				const f = e.dataTransfer?.files?.[0];
				if (!f) return;
				if (isSound(f)) upload('sound', f);
				else if (isImage(f)) upload('image', f);
				else toast('Drop a sound (WAV, MP3, M4A, FLAC, Ogg) or a picture or video.', true);
			});
			return row;
		}));
		const sel = $('#alPrevKind');
		sel.replaceChildren(...(state.alertKinds || []).map(k => { const o = document.createElement('option'); o.value = k.id; o.textContent = k.label; return o; }));
		sel.value = alPrevKind;
	}

	function fmtAl(k, v) {
		if (k === 'scale' || k === 'speed' || k === 'volume' || k === 'ttsVolume' || k === 'al.volume') return v + '%';
		if (k === 'hold' || k === 'gap' || k === 'al.hold') return +v === 0 && k === 'al.hold' ? 'Same' : (+v).toFixed(1).replace(/\.0$/, '') + ' s';
		if (k === 'ttsRate') return (+v > 0 ? '+' : '') + v;
		return String(v);
	}

	// Is the alerts' sound heard, on stream and by you? Under the preview, so it's in sight when
	// testing. OBS's side (alerts/audio) every 3 s while the Alerts page shows; ours (sound on,
	// volumes, which kinds are read out) from `al`.
	let alAudio = null, alAudioTimer = null;
	function renderAlertAudio() {
		const box = $('#alAudio');
		if (!box || !alAudio || !al) return;
		const row = (cls, label, text, fix) => `<div class="al-audio-row ${cls}"><span class="mark">${cls === 'ok' ? '✓' : cls === 'warn' ? '!' : '✗'}</span><b>${label}</b><span>${text}</span>${fix ? `<button type="button" class="small" data-fix="${fix[0]}">${fix[1]}</button>` : ''}</div>`;
		const srcs = alAudio.sources || [];
		let h = '';
		if (!srcs.length) {
			h = row('bad', 'No source', 'There is no <b>Sintools Alerts</b> source in any scene, so alerts are neither seen nor heard. Add one with <b>+</b> under Sources.');
		} else {
			const t = alAudio.track;
			for (const s of srcs) {
				const who = srcs.length > 1 ? ` <i>(${esc(s.name)})</i>` : '';
				const silent = s.muted || s.volume < 0.001;
				// on stream
				if (!al.sound) h += row('bad', 'On stream', `Alert sounds are off (Sound and voice tab). Only the voice plays.${who}`);
				else if (silent) h += row('bad', 'On stream', `<b>${esc(s.name)}</b> is muted in the Audio Mixer: nobody hears alerts.`, ['unmute', 'Unmute']);
				else if (s.monitor === 'me') h += row('bad', 'On stream', `<b>${esc(s.name)}</b> is set to <b>Monitor Only</b>: you hear alerts, viewers don't.`, ['monitor', 'Monitor and Output']);
				else if (!s.onTrack) h += row('bad', 'On stream', `<b>${esc(s.name)}</b> isn't on track ${t}, the one your stream sends: viewers don't hear alerts.`, ['track', `Put it on track ${t}`]);
				else if (!al.volume) h += row('bad', 'On stream', 'Volume is 0 (Sound and voice tab).');
				else if (!s.live) h += row('warn', 'On stream', `Viewers will hear alerts on track ${t}, but <b>${esc(s.name)}</b> isn't in the live scene right now, so a test isn't heard on stream.`);
				else h += row('ok', 'On stream', `Viewers hear alerts (track ${t}).${who}`);
				// in your headphones
				if (silent) h += row('bad', 'You', `Muted, so you don't hear alerts either.${who}`);
				else if (s.monitor === 'off') h += row('bad', 'You', `Monitoring is <b>off</b>: alerts go to the stream but not to your headphones, so you won't hear a test.${who}`, ['monitor', 'Turn monitoring on']);
				else h += row('ok', 'You', `Monitoring is on: you hear alerts through <b>${esc(alAudio.device)}</b>${s.monitor === 'me' ? ' (only you)' : ''}.${who}`);
			}
			// the voice
			const kinds = (state?.alertKinds || []).filter(k => al.ev?.[k.id]?.on !== false && al.ev?.[k.id]?.tts);
			if (!kinds.length) h += row('warn', 'Voice', 'No alert has <b>Read it out</b> on (Alerts tab), so nothing is spoken.');
			else if (!al.ttsVolume) h += row('bad', 'Voice', 'Voice volume is 0 (Sound and voice tab).');
			else h += row('ok', 'Voice', `Reads out ${kinds.length > 3 ? kinds.length + ' kinds of alert' : kinds.map(k => esc(k.label)).join(', ')}, when the alert has a message.`);
		}
		box.innerHTML = h;
		box.hidden = false;
	}
	async function pollAlertAudio(fix) {
		clearTimeout(alAudioTimer);
		const shown = !$('#alerts')?.hidden && !document.hidden;
		if (shown || fix) {
			try {
				alAudio = fix ? await api('alerts/audio', { method: 'POST', query: { fix } }) : await api('alerts/audio');
				renderAlertAudio();
			} catch (e) { if (fix) toast(e.status ? e.message : "Can't reach OBS", true); }
		}
		alAudioTimer = setTimeout(() => pollAlertAudio(), 3000);
	}
	function bindAlertAudio() {
		const box = $('#alAudio');
		if (!box) return;
		box.addEventListener('click', e => {
			const b = e.target.closest('[data-fix]');
			if (b) { b.disabled = true; pollAlertAudio(b.dataset.fix); }
		});
		document.addEventListener('visibilitychange', () => { if (!document.hidden) pollAlertAudio(); });
		pollAlertAudio();
	}

	function renderAlerts() {
		if (!al) return;
		renderAlertAudio();
		for (const b of $$('#alTabs button')) {
			const on = b.dataset.tab === alTab;
			b.classList.toggle('on', on);
			b.setAttribute('aria-selected', String(on));
		}
		for (const el of $$('#alerts [data-alpane]')) el.hidden = el.dataset.alpane !== alTab;
		for (const b of $$('#alLookPick button')) b.classList.toggle('on', b.dataset.v === alLook);
		$('#alLookName').textContent = alLook === 'onyx' ? 'Onyx' : 'Paper';
		$('#alPause').textContent = al.paused ? 'Resume' : 'Pause';
		$('#alPause').classList.toggle('primary', !!al.paused);
		$('#alState').textContent = al.paused ? 'Paused: alerts wait in line' : '';

		// every alert's
		for (const set of $$('#alerts [data-al]')) {
			const k = set.dataset.al, v = al[k];
			const box = set.querySelector('input[type=checkbox]'), r = set.querySelector('input[type=range]');
			const text = set.querySelector('input[type=text]'), sel = set.querySelector('select');
			if (box) box.checked = !!v;
			if (r && document.activeElement !== r) { r.value = v; paintRange(r, k); }
			if (text && document.activeElement !== text) text.value = v ?? '';
			if (sel && document.activeElement !== sel) {
				const voices = state.voices || [];
				const want = ['', ...voices, ...(v && !voices.includes(v) ? [v] : [])];
				if (sel.options.length !== want.length)
					sel.replaceChildren(...want.map(n => { const o = document.createElement('option'); o.value = n; o.textContent = n ? n.replace(/^Microsoft /, '') : "Windows' default"; return o; }));
				sel.value = v ?? '';
			}
		}
		for (const k of ['volume', 'petCheck']) $(`#alerts [data-al="${k}"]`).classList.toggle('off', !al.sound);
		for (const k of ['msgMax']) $(`#alerts [data-al="${k}"]`).classList.toggle('off', !al.msgs);
		if (!(state.voices || []).length) $('#alVoiceHint').textContent = "This PC has no Windows voices, so nothing is read out.";
		// how many alerts are read out (each one's Read it out, under Edit in the Alerts tab)
		const kinds = state.alertKinds || [], spoken = kinds.filter(k => al.ev?.[k.id]?.tts && al.ev?.[k.id]?.on !== false);
		const tc = $('#alTtsCount');
		tc.classList.toggle('none', !spoken.length);
		tc.innerHTML = !spoken.length ? '<b>No alert is read out yet.</b>'
			: `<b>${spoken.length} of ${kinds.length} alerts read out</b>${spoken.length <= 4 ? ': ' + spoken.map(k => esc(k.label)).join(', ') : ''}.`;

		// this look's
		const L = al[alLook] || {};
		for (const set of $$('#alerts [data-alook]')) {
			const k = set.dataset.alook, v = L[k];
			const hint = set.querySelector('.set-hint');
			if (hint?.dataset.hintPaper) hint.textContent = alLook === 'onyx' ? hint.dataset.hintOnyx : hint.dataset.hintPaper;
			const col = set.querySelector('input[type=color]'), r = set.querySelector('input[type=range]'), text = set.querySelector('input[type=text]');
			if (col && document.activeElement !== col) col.value = v || '#000000';
			if (r && document.activeElement !== r) { r.value = v; paintRange(r, k); }
			if (text && document.activeElement !== text) text.value = v ?? '';
			for (const b of set.querySelectorAll('.seg button')) b.classList.toggle('on', String(v) === b.dataset.v);
		}
		$('#alerts [data-alook="scrim"]').hidden = alLook !== 'onyx';

		// each kind's; the sounds uploaded so far, for any alert's picker
		const sounds = [...new Map(Object.values(al.ev || {}).filter(e => e.sound && e.sound !== 'none' && !builtin(e.sound))
			.map(e => [e.sound, soundLabel(e)])).entries()].sort((a, b) => a[1].localeCompare(b[1]));
		for (const row of $$('#alEvents .al-ev')) {
			const id = row.dataset.kind, e = al.ev?.[id] || {};
			const open = alOpen.has(id);
			row.classList.toggle('off', !e.on);
			row.classList.toggle('open', open);
			row.querySelector('.al-ev-body').hidden = !open;
			const more = row.querySelector('.al-ev-more');
			more.textContent = open ? 'Close' : 'Edit';
			more.setAttribute('aria-expanded', String(open));
			row.querySelector('[data-e="on"]').checked = !!e.on;
			row.querySelector('.al-ev-line').innerHTML = lineOf(id);
			for (const inp of row.querySelectorAll('input[type=text][data-e], input[type=number][data-e]'))
				if (document.activeElement !== inp) inp.value = e[inp.dataset.e] ?? '';
			for (const r of row.querySelectorAll('input[type=range][data-e]'))
				if (document.activeElement !== r) { r.value = e[r.dataset.e]; paintRange(r, 'al.' + r.dataset.e); }
			row.querySelector('[data-e="msg"]').checked = !!e.msg;
			row.querySelector('[data-e="tts"]').checked = !!e.tts;
			const own = e.sound && e.sound !== 'none' && !builtin(e.sound);
			const snd = row.querySelector('[data-snd]');
			if (document.activeElement !== snd) {
				const opt = ([v, t]) => `<option value="${esc(v)}">${esc(t)}</option>`;
				const group = (label, list) => list.length ? `<optgroup label="${esc(label)}">${list.map(opt).join('')}</optgroup>` : '';
				snd.innerHTML = [['', "Look's sound"], ['none', 'No sound']].map(opt).join('')
					+ group('Sintools sounds', (state.alertSounds || []).map(b => [b.id, b.label]))
					+ group('Your sounds', sounds) + opt(['+', 'Upload a sound…']);
				snd.value = e.sound || '';
			}
			for (const b of row.querySelectorAll('[data-e="sound"] button')) {
				b.classList.toggle('on', b.dataset.v === '*' ? !!own : b.dataset.v === (e.sound || ''));
				if (b.dataset.v === '*') b.textContent = own ? 'Your own (replace…)' : 'Your own…';
			}
			row.querySelector('[data-sound-hint]').textContent = builtin(e.sound) ? `Sintools' ${soundLabel(e)} sound. Pick another in the row above, or drop a sound file on this alert.` : own ? `${soundLabel(e)}. Or drop a sound file on this alert.` : e.sound === 'none' ? 'No sound.' : "The look's own sound, or the source's if it has one in its Properties. Your own: WAV, MP3, M4A, FLAC or Ogg.";
			row.querySelector('[data-image-hint]').textContent = e.image ? (/\.(webm|mp4)$/i.test(e.image) ? `Your ${fileName(e.image)} video, above the card. Plays muted; the alert stays until it ends.` : `Your ${fileName(e.image)} picture, above the card.`) : 'A picture, GIF or video above the card. A WebM can be see-through.';
			row.querySelector('[data-pick="image"]').textContent = e.image ? 'Replace…' : 'Choose…';
			row.querySelector('[data-clear="image"]').hidden = !e.image;
		}
	}

	function bindAlerts() {
		bindAlertAudio();
		for (const b of $$('#alTabs button')) {
			b.onclick = () => {
				alTab = b.dataset.tab;
				try { localStorage.setItem('alertsTab', alTab); } catch { /* no storage */ }
				renderAlerts();
			};
		}
		for (const b of $$('#alLookPick button')) {
			b.onclick = () => {
				if (b.dataset.v === alLook && $('#alLookMixed').hidden) return;
				alLook = b.dataset.v;
				$('#alLookMixed').hidden = true;
				state.alertLooks = null; // (until OBS answers: the sources are changing)
				alChange({ look: alLook }); // every Sintools Alerts source takes it
				preview();
			};
		}
		$('#alPrevKind').onchange = e => { alPrevKind = e.target.value; preview(); };
		$('#alTestPrev').onclick = async () => {
			if (await alDo('test', alPrevKind)) toast('A made-up alert went to every Sintools Alerts source.');
			pollAlertAudio();
		};
		$('#alPause').onclick = () => alDo(al?.paused ? 'resume' : 'pause');
		$('#alSkip').onclick = () => alDo('skip');
		$('#alReplay').onclick = () => alDo('replay');
		$('#alClear').onclick = async () => { if (await alDo('clear')) toast('The waiting alerts are gone.'); };
		const reset = async (part, ask, done) => {
			if (!confirm(ask)) return;
			try {
				const j = await api('alerts/reset', { method: 'POST', query: { part } });
				al = j.alerts;
				renderAlerts();
				preview();
				toast(done);
			} catch { toast("Can't reach OBS", true); }
		};
		for (const b of $$('#alerts [data-go-tab]')) {
			b.onclick = () => {
				alTab = b.dataset.goTab;
				try { localStorage.setItem('alertsTab', alTab); } catch { /* no storage */ }
				renderAlerts();
				$('#alTabs').scrollIntoView({ behavior: 'smooth', block: 'start' });
				const first = $('#alEvents [data-snd]');
				if (first) setTimeout(() => first.focus({ preventScroll: true }), 300);
			};
		}
		$('#alLookReset').onclick = () => reset(alLook, `Put the ${alLook === 'onyx' ? 'Onyx' : 'Paper'} look's colours, size, place and motion back to the defaults?`, 'That look is back to the defaults.');
		$('#alResetAll').onclick = () => reset('all', 'Put every alert setting back to the defaults, and delete the sounds and pictures you uploaded?', 'Alerts are back to the defaults.');

		for (const set of $$('#alerts [data-al]')) {
			const k = set.dataset.al;
			const put = v => alChange({ [k]: v });
			const box = set.querySelector('input[type=checkbox]'), r = set.querySelector('input[type=range]');
			const text = set.querySelector('input[type=text]'), sel = set.querySelector('select');
			if (box) box.onchange = () => put(box.checked);
			if (r) { r.oninput = () => paintRange(r, k); r.onchange = () => put(+r.value); }
			if (sel) sel.onchange = () => put(sel.value);
			if (text) {
				let t = null;
				const commit = () => { clearTimeout(t); if (text.value !== (al[k] ?? '')) put(text.value); };
				text.oninput = () => { clearTimeout(t); t = setTimeout(commit, 900); };
				text.onchange = commit;
			}
		}
		for (const set of $$('#alerts [data-alook]')) {
			const k = set.dataset.alook;
			const put = v => alChange({ [alLook]: { [k]: v } });
			const col = set.querySelector('input[type=color]'), r = set.querySelector('input[type=range]'), text = set.querySelector('input[type=text]');
			const seg = set.querySelector('.seg');
			if (col) col.onchange = () => put(col.value);
			if (r) { r.oninput = () => paintRange(r, k); r.onchange = () => put(+r.value); }
			if (text) {
				let t = null;
				const commit = () => { clearTimeout(t); if (text.value !== ((al[alLook] || {})[k] ?? '')) put(text.value.trim()); };
				text.oninput = () => { clearTimeout(t); t = setTimeout(commit, 900); };
				text.onchange = commit;
			}
			if (seg) {
				for (const pair of seg.dataset.choices.split(',')) {
					const [v, label] = pair.split(':');
					const b = document.createElement('button');
					b.type = 'button';
					b.dataset.v = v;
					b.textContent = label;
					b.onclick = () => put(v);
					seg.append(b);
				}
			}
		}
	}

	// ------------------------------------------------------------ the Activity dock

	let ac = null, acBusy = 0, acChain = Promise.resolve();
	let acTab = (() => { try { return localStorage.getItem('activityTab') || 'events'; } catch { return 'events'; } })();

	function acChange(patch) {
		merge(ac, patch);
		renderActivity();
		saved('busy', 'Saving…');
		acBusy++;
		acChain = acChain.then(async () => {
			try {
				const j = await api('activity', { method: 'POST', body: patch });
				if (acBusy === 1 && j.activity) ac = j.activity;
				saved('ok', 'Saved');
			} catch (e) {
				saved('err', e.status ? 'Not saved' : "Can't reach OBS");
			} finally {
				acBusy--;
				renderActivity();
			}
		});
	}

	async function acDo(what, done) {
		try {
			await api('activity/do', { method: 'POST', query: { what } });
			if (done) toast(done);
		} catch (e) {
			toast(e.status ? e.message : "Can't reach OBS", true);
		}
	}

	function buildActivity() {
		$('#acEvents').replaceChildren(...(state.activityKinds || []).map(k => {
			const row = document.createElement('div');
			row.className = 'ac-ev';
			row.dataset.kind = k.id;
			const num = key => k.unit ? `<div class="ac-num"><input type="number" data-e="${key}" min="0" max="100000000" step="1" placeholder="${key === 'min' ? 'Any' : 'Off'}" aria-label="${esc(k.label)} ${key}"><span>${esc(k.unit)}</span></div>` : '<span></span>';
			row.innerHTML = `
				<label class="toggle"><input type="checkbox" data-e="show" aria-label="${esc(k.label)}"><span class="toggle-track"></span></label>
				<div class="ac-ev-name">${esc(k.label)}</div>
				<input type="color" data-e="color" aria-label="${esc(k.label)} colour">
				${num('min')}
				${num('highlight')}
				<label class="toggle snd"><input type="checkbox" data-e="sound" aria-label="${esc(k.label)} sound"><span class="toggle-track"></span></label>`;
			const put = (key, v) => acChange({ kinds: { [k.id]: { [key]: v } } });
			for (const key of ['show', 'sound']) row.querySelector(`[data-e="${key}"]`).onchange = e => put(key, e.target.checked);
			row.querySelector('[data-e="color"]').onchange = e => put('color', e.target.value);
			for (const inp of row.querySelectorAll('input[type=number]'))
				inp.onchange = () => put(inp.dataset.e, Math.max(0, Math.round(+inp.value || 0)));
			return row;
		}));
	}

	function renderActivity() {
		if (!ac) return;
		for (const b of $$('#acTabs button')) {
			const on = b.dataset.tab === acTab;
			b.classList.toggle('on', on);
			b.setAttribute('aria-selected', String(on));
		}
		for (const el of $$('#activity [data-acpane]')) el.hidden = el.dataset.acpane !== acTab;
		for (const set of $$('#activity [data-ac]')) {
			const k = set.dataset.ac, v = ac[k];
			const box = set.querySelector('input[type=checkbox]'), r = set.querySelector('input[type=range]');
			const col = set.querySelector('input[type=color]'), text = set.querySelector('input[type=text]');
			if (box) box.checked = !!v;
			if (r && document.activeElement !== r) { r.value = v; paintRange(r, 'ac.' + k); }
			if (col && document.activeElement !== col) col.value = v || (k === 'bg' ? '#1f1f23' : '#efeff1');
			if (text && document.activeElement !== text) text.value = ac[set.dataset.chan] ?? '';
			if (text) text.disabled = !v;
			const theme = set.querySelector('[data-theme]');
			if (theme) theme.hidden = !v;
			for (const b of set.querySelectorAll('.seg button')) b.classList.toggle('on', String(v) === b.dataset.v);
		}
		$('#activity [data-ac="msgLines"]').classList.toggle('off', !ac.messages);
		for (const k of ['volume', 'soundGap']) $(`#activity [data-ac="${k}"]`).classList.toggle('off', !ac.sound);
		$('#acSoundPick').classList.toggle('off', !ac.sound);
		const own = ac.soundFile !== 'chime' && ac.soundFile !== 'low';
		for (const b of $$('#acSoundPick .seg button')) {
			b.classList.toggle('on', b.dataset.v === '*' ? own : b.dataset.v === ac.soundFile);
			if (b.dataset.v === '*') b.textContent = own ? 'Your own (replace…)' : 'Your own…';
		}
		$('#acSoundName').textContent = own ? ac.soundName : '';
		$('#acSoundName').hidden = !own;
		$('#acRead').disabled = !ac.unread;
		for (const row of $$('#acEvents .ac-ev')) {
			const e = ac.kinds?.[row.dataset.kind] || {};
			row.classList.toggle('off', !e.show);
			row.querySelector('[data-e="show"]').checked = !!e.show;
			row.querySelector('[data-e="sound"]').checked = !!e.sound;
			const col = row.querySelector('[data-e="color"]');
			if (document.activeElement !== col) col.value = e.color || '#ffffff';
			for (const inp of row.querySelectorAll('input[type=number]'))
				if (document.activeElement !== inp) inp.value = e[inp.dataset.e] || '';
		}
	}

	function bindActivity() {
		for (const b of $$('#acTabs button')) {
			b.onclick = () => {
				acTab = b.dataset.tab;
				try { localStorage.setItem('activityTab', acTab); } catch { /* no storage */ }
				renderActivity();
			};
		}
		$('#acTest').onclick = () => acDo('test');
		$('#acShow').onclick = () => acDo('show');
		$('#acRead').onclick = () => acDo('read');
		$('#acClear').onclick = () => { if (confirm('Clear the Activity dock?')) acDo('clear'); };
		$('#acPlay').onclick = () => acDo('play');
		$('#acReset').onclick = async () => {
			if (!confirm('Put every Activity dock setting back to the defaults?')) return;
			try {
				ac = (await api('activity/reset', { method: 'POST' })).activity;
				renderActivity();
				toast('The Activity dock is back to the defaults.');
			} catch { toast("Can't reach OBS", true); }
		};
		const up = $('#acSoundUp');
		for (const b of $$('#acSoundPick .seg button')) b.onclick = () => (b.dataset.v === '*' ? up.click() : acChange({ soundPick: b.dataset.v, soundFile: b.dataset.v }));
		up.onchange = async () => {
			const f = up.files?.[0];
			up.value = '';
			if (!f) return;
			if (f.size > 24 * 1024 * 1024) { toast('That file is over 24 MB.', true); return; }
			saved('busy', 'Uploading…');
			try {
				const r = await fetch(`/settings/api/activity/file?${new URLSearchParams({ k: KEY })}`, { method: 'POST', body: f, cache: 'no-store' });
				const j = await r.json().catch(() => ({}));
				if (!r.ok) throw Object.assign(new Error(j.error || 'error'), { status: r.status });
				ac = j.activity;
				saved('ok', 'Saved');
				renderActivity();
			} catch (e) {
				saved('err', 'Not saved');
				toast(e.status ? e.message : "Can't reach OBS", true);
			}
		};
		for (const set of $$('#activity [data-ac]')) {
			const k = set.dataset.ac;
			const put = v => acChange({ [k]: v });
			const box = set.querySelector('input[type=checkbox]'), r = set.querySelector('input[type=range]');
			const col = set.querySelector('input[type=color]'), text = set.querySelector('input[type=text]');
			const seg = set.querySelector('.seg[data-choices]'), theme = set.querySelector('[data-theme]');
			if (box) box.onchange = () => put(box.checked);
			if (r) { r.oninput = () => paintRange(r, 'ac.' + k); r.onchange = () => put(+r.value); }
			if (col) col.onchange = () => put(col.value);
			if (theme) theme.onclick = () => put('');
			if (text) {
				const ck = set.dataset.chan;
				let t = null;
				const commit = () => { clearTimeout(t); if (text.value.trim() !== (ac[ck] ?? '')) acChange({ [ck]: text.value.trim() }); };
				text.oninput = () => { clearTimeout(t); t = setTimeout(commit, 900); };
				text.onchange = commit;
			}
			if (seg) {
				for (const pair of seg.dataset.choices.split(/,(?=[^,]*:)/)) {
					const [v, label] = pair.split(':');
					const b = document.createElement('button');
					b.type = 'button';
					b.dataset.v = v;
					b.textContent = label;
					b.onclick = () => put(v === 'true' ? true : v === 'false' ? false : +v);
					seg.append(b);
				}
			}
		}
	}

	function renderVersion() {
		const u = window.SINTOOLS_UPDATE_STATE?.();
		$('#version').textContent = `Version ${state.version}` + (u?.available ? ` · ${u.latest} is out` : u?.checked ? ' · up to date' : '');
	}

	// ------------------------------------------------------------ boot and refresh

	async function refresh() {
		try {
			state = await api('state');
			if (gone) { gone = false; banner(''); }
			// keep what's on its way, show the rest as the plugin has it
			chat = { ...state.chat, ...pending };
			$('#app').hidden = false;
			renderAccounts();
			renderChats();
			paint();
			if (!ovBusy && state.overlay) ov = state.overlay;
			renderOverlay();
			if (!clBusy && state.chatLook) {
				const was = JSON.stringify(cl);
				cl = clLookOf(state.chatLook);
				if (JSON.stringify(cl) !== was) clPreview(was === 'null' ? 0 : 120); // (changed in OBSPETS too)
			}
			renderChatLook();
			const first = !al;
			const lookWas = alLook;
			if (!alBusy && state.alerts) { al = state.alerts; alSyncLook(); }
			if (first && al) { buildEvents(); preview(); }
			else if (al && alLook !== lookWas) preview(); // (changed in a source's Properties)
			renderAlerts();
			const firstAc = !ac;
			if (!acBusy && state.activity) ac = state.activity;
			if (firstAc && ac) buildActivity();
			renderActivity();
			renderVersion();
		} catch (e) {
			if (e.status === 403) banner('This page is out of date: open it again from OBS (Tools → Sintools: Settings).');
			else { gone = true; banner("Can't reach OBS. Is it open? This page carries on once it is."); }
		}
	}

	// Asks again often while a sign-in waits for the browser, else now and then (the dock and the
	// sign-in can change in OBS too).
	function schedule(ms) {
		clearTimeout(pollTimer);
		const waiting = state && PFS.some(pf => state.accounts?.[pf]?.waiting);
		pollTimer = setTimeout(async () => { await refresh(); schedule(); }, ms ?? (gone ? 3000 : waiting ? 1500 : 8000));
	}

	// ------------------------------------------------------------ the menu: one section at a time, and Find a setting

	const PAGES = ['chat', 'overlay', 'screenoverlay', 'share', 'alerts', 'activity', 'goals', 'stats', 'directmic'];
	let page = 'chat';
	try { const p = localStorage.getItem('page'); if (PAGES.includes(p)) page = p; } catch { /* no storage */ }

	const pageOf = el => el.closest('[data-page]')?.dataset.page;

	function showPage(p, { top = true } = {}) {
		if (!PAGES.includes(p)) return;
		page = p;
		try { localStorage.setItem('page', p); } catch { /* no storage */ }
		for (const el of $$('[data-page]')) el.hidden = el.dataset.page !== p;
		for (const b of $$('#pages [data-go]')) b.classList.toggle('on', b.dataset.go === p);
		for (const n of $$('#pages .subnav')) n.hidden = n.dataset.for !== p;
		if (top) window.scrollTo({ top: 0 });
		spy();
	}

	// A section by id (#alerts, ?s=overlay, a card's id): its page, then scroll to it.
	function goTo(id) {
		const el = document.getElementById(id === 'chat' ? 'sec-chats' : id);
		if (!el) return false;
		const p = pageOf(el);
		if (p) showPage(p, { top: false });
		el.scrollIntoView({ block: 'start' });
		return true;
	}

	// Chat+'s sub-menu follows the scroll.
	function spy() {
		const links = $$('#pages .subnav a');
		if (page !== 'chat') { links.forEach(a => a.classList.remove('on')); return; }
		let cur = links[0];
		for (const a of links) {
			const el = $(a.getAttribute('href'));
			if (el && el.getBoundingClientRect().top < 140) cur = a;
		}
		if (window.innerHeight + window.scrollY >= document.body.scrollHeight - 4) cur = links[links.length - 1];
		links.forEach(a => a.classList.toggle('on', a === cur));
	}

	// The tab buttons that show an element, outermost first (a look row sits in On stream › Look).
	const TAB_BARS = [['pane', '#ovTabs'], ['alpane', '#alTabs'], ['acpane', '#acTabs'], ['cltab', '#clTabs'], ['gopane', '#goTabs'], ['stpane', '#stTabs']];
	function tabsOf(el) {
		const out = [];
		for (let n = el; n && n !== document.body; n = n.parentElement) {
			for (const [key, bar] of TAB_BARS) {
				const v = n.dataset?.[key];
				const b = v && $(bar)?.querySelector(`[data-tab="${CSS.escape(v)}"]`);
				if (b) out.unshift(b);
			}
		}
		return out;
	}

	const text = el => (el?.textContent || '').replace(/\s+/g, ' ').trim();
	const tabLabel = b => text(b.childNodes[0]) || text(b);

	// Everything findable, read from the page each time (alert and activity rows are drawn later).
	function findables() {
		const items = [];
		const add = (el, name, more = '') => {
			if (!name || el.closest('.rail')) return;
			const card = el.closest('section.card');
			const p = pageOf(el);
			const where = [text($(`#pages [data-go="${p}"] .pg-name`))];
			const h2 = text(card?.querySelector('h2'));
			if (h2 && h2 !== where[0] && el.tagName !== 'H2') where.push(h2);
			for (const b of tabsOf(el)) if (b !== el) where.push(tabLabel(b));
			items.push({ el, name, more, where: where.filter(Boolean).join(' › ') });
		};
		for (const h of $$('.content section.card h2')) add(h, text(h), text(h.closest('section.card')?.querySelector('.card-head + p')));
		for (const b of $$('.content .seg.tabs [data-tab]')) add(b, tabLabel(b));
		for (const r of $$('.content .set')) add(r, text($('.set-name', r)), text($('.set-hint', r)));
		for (const r of $$('.content .al-ev')) add(r, text($('.al-ev-name', r)), text($('.al-ev-line', r)));
		for (const r of $$('.content .ac-ev:not(.ac-ev-head)')) add(r, text($('.ac-ev-name', r)));
		return items;
	}

	const reEsc = s => s.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
	function marked(s, terms) {
		if (!terms.length) return esc(s);
		const re = new RegExp(`(${terms.map(reEsc).join('|')})`, 'ig');
		return s.split(re).map((part, i) => (i % 2 ? `<mark>${esc(part)}</mark>` : esc(part))).join('');
	}

	let results = [], sel = 0;
	function find(q) {
		const box = $('#findResults');
		const terms = q.toLowerCase().split(/\s+/).filter(Boolean);
		document.body.classList.toggle('find-active', terms.length > 0);
		box.hidden = !terms.length;
		if (!terms.length) { results = []; box.innerHTML = ''; return; }
		const seen = new Set();
		results = findables()
			.map(it => {
				const name = it.name.toLowerCase(), all = `${name} ${it.more} ${it.where}`.toLowerCase();
				if (!terms.every(t => all.includes(t))) return null;
				const score = (name.startsWith(terms[0]) ? 0 : terms.every(t => name.includes(t)) ? 1 : 2) + (it.el.tagName === 'H2' ? -0.5 : 0);
				return { ...it, score };
			})
			.filter(r => r && !seen.has(r.name + r.where) && seen.add(r.name + r.where))
			.sort((a, b) => a.score - b.score)
			.slice(0, 14);
		sel = 0;
		box.innerHTML = results.length
			? results.map((r, i) => `<button type="button" role="option" data-i="${i}"${i === 0 ? ' class="on"' : ''}><span class="fr-name">${marked(r.name, terms)}</span><span class="fr-where">${esc(r.where)}</span></button>`).join('')
			: '<div class="fr-none">No setting matches.</div>';
	}

	function reveal(el) {
		const p = pageOf(el);
		if (p) showPage(p, { top: false });
		for (const b of tabsOf(el)) b.click();
		const d = el.closest('details');
		if (d) d.open = true;
		const target = el.offsetParent ? el : el.closest('section.card');
		target?.scrollIntoView({ block: el.tagName === 'H2' ? 'start' : 'center' });
		const glow = el.tagName === 'H2' || el.matches('.seg.tabs [data-tab]') ? el.closest('section.card') : target;
		if (!glow) return;
		glow.classList.remove('flash');
		void glow.offsetWidth; // restart the animation
		glow.classList.add('flash');
	}

	function pick(i) {
		const r = results[i];
		if (!r) return;
		const f = $('#find');
		f.value = '';
		find('');
		f.blur();
		reveal(r.el);
	}

	function bindNav() {
		for (const b of $$('#pages [data-go]')) b.addEventListener('click', () => showPage(b.dataset.go));
		for (const a of $$('#pages .subnav a')) a.addEventListener('click', e => {
			e.preventDefault();
			$(a.getAttribute('href'))?.scrollIntoView({ block: 'start', behavior: 'smooth' });
		});
		window.addEventListener('scroll', spy, { passive: true });

		const f = $('#find'), box = $('#findResults');
		f.addEventListener('input', () => find(f.value));
		f.addEventListener('keydown', e => {
			const btns = $$('button', box);
			if (e.key === 'ArrowDown' || e.key === 'ArrowUp') {
				e.preventDefault();
				if (!btns.length) return;
				sel = (sel + (e.key === 'ArrowDown' ? 1 : btns.length - 1)) % btns.length;
				btns.forEach((b, i) => b.classList.toggle('on', i === sel));
				btns[sel].scrollIntoView({ block: 'nearest' });
			} else if (e.key === 'Enter') {
				e.preventDefault();
				pick(sel);
			} else if (e.key === 'Escape') {
				f.value = '';
				find('');
			}
		});
		box.addEventListener('mousedown', e => e.preventDefault()); // keep the focus in the box
		box.addEventListener('click', e => { const b = e.target.closest('button[data-i]'); if (b) pick(+b.dataset.i); });
		document.addEventListener('keydown', e => {
			if (e.key !== '/' || e.ctrlKey || e.metaKey || e.altKey) return;
			if (e.target.closest?.('input, textarea, select, [contenteditable]')) return;
			e.preventDefault();
			f.focus();
			f.select();
		});
	}

	// ------------------------------------------------------------ Direct Mic

	// Its live state, every 2 s while the page shows (directmic/directmic.cpp).
	function bindDirectMic() {
		const st = $('#dmStatus'), chip = $('#dmState'), add = $('#dmAdd'), mixer = $('#dmMixer');
		if (!st) return;
		let timer = null;
		function show(d) {
			const live = !!(d.connected && (d.mixer || d.sources));
			chip.classList.toggle('live', live);
			chip.textContent = live ? 'Live' : d.mixer || d.sources ? 'Waiting' : '';
			add.hidden = !!d.mixer;
			mixer.hidden = !d.mixer;
			if (d.mixer) mixer.innerHTML = `In the audio mixer as <b>${esc(d.mixerName || 'Direct Mic')}</b> ✓`;
			st.textContent = !d.connected ? 'Waiting for AudioCleaner.'
				: `Live at ${d.rate / 1000} kHz. Your voice reaches OBS ${Math.round(d.lateMs)} ms after you speak.`;
		}
		async function poll() {
			clearTimeout(timer);
			if (!document.hidden) {
				try { show(await api('directmic')); } catch { st.textContent = "Can't reach OBS."; }
			}
			timer = setTimeout(poll, 2000);
		}
		add.addEventListener('click', async () => {
			add.disabled = true;
			try { show(await api('directmic/mixer', { method: 'POST' })); }
			catch (e) { toast(e.message, true); }
			add.disabled = false;
		});
		poll();
	}

	async function boot() {
		if (!KEY) { banner('Open this page from OBS: Tools → Sintools: Settings.'); return; }
		bind();
		bindOverlay();
		bindChatLook();
		bindAlerts();
		bindActivity();
		bindDirectMic();
		bindNav();
		await refresh();
		// the section to show: #chat, or ?s=chat (from /settings/open?s=chat); else the last one
		const sec = location.hash.slice(1) || new URLSearchParams(location.search).get('s') || '';
		// (from a Sintools Chat source's "Change the look": its look is On stream's)
		if (sec === 'overlay' && tab !== 'stream') { tab = 'stream'; renderOverlay(); }
		showPage(page);
		if (sec) goTo(sec);
		schedule();
		window.addEventListener('focus', () => { refresh(); schedule(); });
	}

	if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', boot);
	else boot();
})();
