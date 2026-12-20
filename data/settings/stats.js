// The settings page's Stream stats (src/stats/stats.hpp is the plugin's side):
//   GET  /settings/api/stats            {cfg, platforms, sources, capture, moving, stats: [{id, label, platforms}]}
//   POST /settings/api/stats            a patch of cfg's keys
//   POST /settings/api/stats/do?what=   add | reset | move | lock | center | defaults
//   GET  /settings/api/stats/preview    {png}: the panel as it draws now (made-up numbers while offline)
'use strict';

(() => {
	const KEY = new URLSearchParams(location.search).get('k') || '';
	const $ = (s, root = document) => root.querySelector(s);
	const $$ = (s, root = document) => [...root.querySelectorAll(s)];
	const card = $('#stats');
	if (!card) return;

	let data = null; // the plugin's last answer
	let busy = 0, chain = Promise.resolve();
	let tab = (() => { try { return localStorage.getItem('statsTab') || 'what'; } catch { return 'what'; } })();
	let prevTimer = null, prevSeq = 0;

	async function api(path, { method = 'GET', query = {}, body } = {}) {
		const q = new URLSearchParams({ ...query, k: KEY });
		const r = await fetch(`/settings/api/${path}?${q}`, {
			method, cache: 'no-store',
			...(body !== undefined ? { body: JSON.stringify(body), headers: { 'Content-Type': 'application/json' } } : {}),
		});
		let j = {};
		try { j = await r.json(); } catch { /* not json */ }
		if (!r.ok || j.error) throw Object.assign(new Error(j.error || r.statusText || 'error'), { status: r.status });
		return j;
	}

	function saved(kind, text) {
		const s = $('#saved');
		if (!s) return;
		s.className = 'saved ' + kind;
		s.textContent = text;
		if (kind === 'ok') setTimeout(() => s.classList.add('fade'), 1600);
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

	const cfg = () => data?.cfg || {};
	const shown = () => !card.hidden && document.visibilityState === 'visible';

	// ------------------------------------------------------------ the rows
	// [key, kind, name, hint, extra, when]: toggle | seg "v:Label,..." | range [min, max, step, unit] |
	// color | alpha (a color and how solid, key + 'Alpha' / bgAlpha) | text | stats (chips) | pfs
	const ROWS = {
		what: [
			['stats', 'stats', 'What it shows', 'Tap to show or hide each one. Viewers, peak and live-for come from Twitch, Kick and YouTube themselves; the rest is counted this stream.'],
			['split', 'seg', 'Platforms', 'All added up on one line, a line for each platform, or both.', 'total:All together,each:Each platform,both:Both'],
			['pfs', 'pfs', 'Which platforms', 'The ones you\'re signed in to (Kick: its channel). Sign in on the left.'],
			['liveOnly', 'toggle', 'Only the ones you\'re live on', 'A platform you aren\'t live on is left out (while you\'re live somewhere).', null, () => cfg().split !== 'total'],
			['offline', 'seg', 'While you\'re offline', 'Nothing is live: show the counts, fade them, or show nothing.', 'show:Show,dim:Faded,hide:Hide'],
			['test', 'toggle', 'Made-up numbers', 'To place it and design it before you go live. The preview above always has them while you\'re offline.'],
		],
		layout: [
			['layout', 'seg', 'Layout', 'One line, a list, or a card for each number.', 'row:In a row,column:A list,cards:Cards'],
			['cols', 'range', 'Cards in a row', '0: as many as fit, up to 4.', [0, 8, 1, ''], () => cfg().layout === 'cards'],
			['size', 'range', 'Size', 'The numbers. Everything else grows with them.', [12, 96, 1, ' px']],
			['gap', 'range', 'Space between', '', [0, 80, 1, ' px']],
			['title', 'text', 'Title', 'A line above it, like LIVE STATS. Empty: none.'],
			['labels', 'toggle', 'Names', 'VIEWERS, SUBS... beside each number.'],
			['icons', 'toggle', 'Pictures', 'A small picture for each number.'],
			['colorIcons', 'toggle', 'Colored pictures', 'Each its own color, or all in the accent color.', null, () => cfg().icons],
			['marks', 'toggle', 'Platform logos', 'Twitch, Kick and YouTube\'s logos at the start of each line.'],
			['compact', 'toggle', 'Short numbers', '12.3K instead of 12,345.'],
			['seconds', 'toggle', 'Seconds in Live for', '1:23:45 instead of 1h 23m.'],
		],
		look: [
			['theme', 'seg', 'Style', 'Ink: dark and solid. Glass: see-through. Clean: just the text, with a shadow. Custom: your colors.', 'ink:Ink,glass:Glass,clean:Clean,custom:Custom'],
			['accent', 'color', 'Accent', 'The title, and the pictures when they aren\'t colored.'],
			['font', 'text', 'Font', 'Any font on this PC.'],
			['bold', 'toggle', 'Bold numbers', ''],
			['text', 'color', 'Number color', '', null, () => cfg().theme === 'custom'],
			['label', 'color', 'Name color', '', null, () => cfg().theme === 'custom'],
			['bgKind', 'seg', 'Background', 'Behind it all, behind each card, or none.', 'none:None,panel:One panel,cards:Each card', () => cfg().theme === 'custom'],
			['bg', 'alpha', 'Background color', '', null, () => cfg().theme === 'custom' && cfg().bgKind !== 'none'],
			['radius', 'range', 'Corners', '', [0, 60, 1, ' px'], () => cfg().theme !== 'clean'],
			['padding', 'range', 'Padding', 'Inside the panel.', [0, 80, 1, ' px'], () => cfg().theme !== 'clean'],
			['shadow', 'toggle', 'Shadow', '', null, () => cfg().theme !== 'clean'],
		],
		screen: [
			['winScale', 'range', 'Size on your screen', 'On top of the size in Layout.', [25, 300, 5, '%']],
			['winOpacity', 'range', 'How solid', '', [10, 100, 5, '%']],
			['winHideCapture', 'toggle', 'Hide it from your stream', 'Windows leaves it out of Display Capture, screenshots and Discord, so only you see it. Untick it to capture it like any window.'],
		],
	};

	const hex2 = n => n.toString(16).padStart(2, '0');

	function change(patch) {
		data = { ...data, cfg: { ...cfg(), ...patch } };
		render();
		saved('busy', 'Saving…');
		busy++;
		chain = chain.then(async () => {
			try {
				const j = await api('stats', { method: 'POST', body: patch });
				if (busy === 1) data = j;
				saved('ok', 'Saved');
			} catch (e) {
				saved('err', e.status ? 'Not saved' : "Can't reach OBS");
			} finally {
				busy--;
				render();
				preview();
			}
		});
	}

	async function act(what) {
		try {
			const j = await api('stats/do', { method: 'POST', query: { what } });
			if (j.stats) data = j.stats;
			if (j.note) toast(j.note);
			render();
			preview();
			return true;
		} catch (e) {
			toast(e.message || "Can't reach OBS", true);
			return false;
		}
	}

	function build() {
		for (const [pane, rows] of Object.entries(ROWS)) {
			const box = $(pane === 'screen' ? '#stScreenPane' : `#st${pane[0].toUpperCase()}${pane.slice(1)}`);
			box.textContent = '';
			for (const [k, kind, name, hint, extra, when] of rows) {
				const set = document.createElement('div');
				set.className = 'set' + (['text', 'stats', 'pfs'].includes(kind) ? ' wide' : '');
				set.dataset.st = k;
				set.innerHTML = '<div class="set-name"></div><div class="set-hint"></div><div class="ctl"></div>';
				$('.set-name', set).textContent = name;
				$('.set-hint', set).textContent = hint;
				const ctl = $('.ctl', set);
				if (kind === 'seg') {
					ctl.classList.add('seg');
					for (const pair of extra.split(',')) {
						const [v, label] = pair.split(':');
						const b = document.createElement('button');
						b.type = 'button';
						b.dataset.v = v;
						b.textContent = label;
						b.onclick = () => change({ [k]: v });
						ctl.append(b);
					}
				} else if (kind === 'range') {
					const [lo, hi, step, unit] = extra;
					ctl.classList.add('slider');
					ctl.innerHTML = `<input type="range" min="${lo}" max="${hi}" step="${step}"><span class="value"></span>`;
					const r = $('input', ctl);
					r.setAttribute('aria-label', name);
					const show = () => {
						r.style.setProperty('--pct', ((+r.value - lo) / (hi - lo) * 100) + '%');
						$('.value', ctl).textContent = (k === 'cols' && +r.value === 0 ? 'Auto' : r.value + unit);
					};
					r.oninput = show;
					r.onchange = () => change({ [k]: +r.value });
					set._show = show;
				} else if (kind === 'toggle') {
					ctl.innerHTML = '<label class="toggle"><input type="checkbox"><span class="toggle-track"></span></label>';
					const c = $('input', ctl);
					c.setAttribute('aria-label', name);
					c.onchange = () => change({ [k]: c.checked });
				} else if (kind === 'color' || kind === 'alpha') {
					ctl.innerHTML = '<input type="color">' + (kind === 'alpha' ? '<input type="range" class="alpha" min="0" max="100" step="1" title="How solid">' : '');
					const c = $('input[type=color]', ctl), a = $('.alpha', ctl);
					c.setAttribute('aria-label', name);
					c.onchange = () => change({ [k]: c.value });
					if (a) {
						a.oninput = () => a.style.setProperty('--pct', a.value + '%');
						a.onchange = () => change({ bgAlpha: +a.value });
					}
				} else if (kind === 'text') {
					ctl.innerHTML = '<input type="text" spellcheck="false" autocomplete="off">';
					const t = $('input', ctl);
					t.setAttribute('aria-label', name);
					if (k === 'font') t.setAttribute('list', 'goFonts'); // (Goals' list of fonts)
					t.onchange = () => change({ [k]: t.value.trim() });
				} else if (kind === 'stats') {
					ctl.classList.add('chips');
				} else if (kind === 'pfs') {
					ctl.classList.add('chips');
					for (const [v, label] of [['twitch', 'Twitch'], ['kick', 'Kick'], ['youtube', 'YouTube']]) {
						const b = document.createElement('button');
						b.type = 'button';
						b.dataset.v = v;
						b.onclick = () => change({ [v]: !cfg()[v] });
						b.innerHTML = `<span class="st-pf"><span class="n"></span><span class="muted"></span></span>`;
						$('.n', b).textContent = label;
						ctl.append(b);
					}
				}
				set._when = when;
				set._kind = kind;
				box.append(set);
			}
		}
	}

	// the stats' chips, in the order they show
	function renderStats(set) {
		const ctl = $('.ctl', set);
		const all = data?.stats || [];
		if (ctl.childElementCount !== all.length) {
			ctl.textContent = '';
			for (const s of all) {
				const b = document.createElement('button');
				b.type = 'button';
				b.dataset.v = s.id;
				b.textContent = s.label;
				b.title = 'From ' + s.platforms.map(p => ({ twitch: 'Twitch', kick: 'Kick', youtube: 'YouTube' })[p]).join(', ') +
					(s.id === 'tips' ? ', and tip sites (in the total)' : '');
				b.onclick = () => {
					const on = new Set(cfg().stats || []);
					if (on.has(s.id)) on.delete(s.id); else on.add(s.id);
					change({ stats: all.map(x => x.id).filter(x => on.has(x)) });
				};
				ctl.append(b);
			}
		}
		const on = cfg().stats || [];
		for (const b of $$('button', ctl)) {
			b.classList.toggle('on', on.includes(b.dataset.v));
			b.setAttribute('aria-pressed', String(on.includes(b.dataset.v)));
		}
	}

	function render() {
		if (!data?.cfg) return;
		const c = cfg();
		// the live chip
		const pf = data.platforms || {};
		const live = Object.entries(pf).filter(([, x]) => x.live).map(([k]) => ({ twitch: 'Twitch', kick: 'Kick', youtube: 'YouTube' })[k]);
		const chip = $('#stLive');
		chip.textContent = live.length ? 'Live on ' + live.join(', ') : 'Offline';
		chip.classList.toggle('live', live.length > 0);
		$('#stPrevLabel').textContent = c.test ? 'Made-up numbers (on stream too)' : live.length ? 'As it looks now' : "Made-up numbers while you're offline";
		$('#stSince').textContent = data.since ? 'Counting since ' + new Date(data.since).toLocaleString([], { weekday: 'short', hour: 'numeric', minute: '2-digit' }) : '';

		// where
		$('#stStream').checked = !!c.stream;
		$('#stScreen').checked = !!c.screen;
		$('#stStream').closest('.st-place').classList.toggle('on', !!c.stream);
		$('#stScreen').closest('.st-place').classList.toggle('on', !!c.screen);
		const n = data.sources || 0;
		$('#stStreamHint').textContent = !n ? 'Not in any scene yet. Add it to the scene you\'re on, then drag it into place in OBS.'
			: !c.stream ? `Hidden: your ${n === 1 ? 'Sintools Stats source draws' : n + ' Sintools Stats sources draw'} nothing until you tick this.`
			: `In OBS as ${n === 1 ? 'a Sintools Stats source' : n + ' Sintools Stats sources'}. Drag ${n === 1 ? 'it' : 'them'} into place there.`;
		$('#stAdd').textContent = n ? 'Add to this scene too' : 'Add to this scene';
		const sh = $('#stScreenHint');
		const failed = c.screen && data.capture === 'failed';
		sh.classList.toggle('warn', failed);
		sh.textContent = failed ? `Windows wouldn't hide it from captures (error ${data.captureError || '?'}), so it stays hidden. Untick "Hide it from your stream" under On your screen to see it anyway.`
			: !c.screen ? 'A small window over your game, only for you. Hotkeys for it: OBS Settings → Hotkeys → Sintools: … stream stats.'
			: data.moving ? 'Drag it where you want it, then Lock it (or double-click it).'
			: 'Over your game. Clicks go through it.';
		$('#stMove').textContent = data.moving ? 'Lock it' : 'Move it';
		$('#stMove').classList.toggle('primary', !!data.moving);

		for (const b of $$('#stTabs button')) {
			const on = b.dataset.tab === tab;
			b.classList.toggle('on', on);
			b.setAttribute('aria-selected', String(on));
		}
		for (const el of $$('[data-stpane]')) el.hidden = el.dataset.stpane !== tab;
		for (const set of $$('#stats [data-st]')) {
			const k = set.dataset.st, v = c[k];
			set.hidden = !!(set._when && !set._when());
			const kind = set._kind;
			if (kind === 'seg') for (const b of $$('.seg button', set)) b.classList.toggle('on', String(v) === b.dataset.v);
			else if (kind === 'range') { const r = $('input', set); if (document.activeElement !== r) { r.value = v ?? 0; set._show(); } }
			else if (kind === 'toggle') $('input', set).checked = !!v;
			else if (kind === 'color' || kind === 'alpha') {
				const ci = $('input[type=color]', set), a = $('.alpha', set);
				if (typeof v === 'string') ci.value = v;
				if (a && document.activeElement !== a) { a.value = c.bgAlpha ?? 80; a.style.setProperty('--pct', a.value + '%'); }
			} else if (kind === 'text') { const t = $('input', set); if (document.activeElement !== t) t.value = v ?? ''; }
			else if (kind === 'stats') renderStats(set);
			else if (kind === 'pfs') {
				for (const b of $$('button', set)) {
					const p = b.dataset.v, x = pf[p] || {};
					b.classList.toggle('on', !!c[p]);
					$('.muted', b).textContent = !x.known ? 'not set up' : x.live ? `live · ${Number(x.viewers || 0).toLocaleString()}` : 'offline';
				}
			}
		}
	}

	// the preview: the panel as the plugin draws it
	function preview(delay = 120) {
		clearTimeout(prevTimer);
		prevTimer = setTimeout(async () => {
			const img = $('#stPrev'), seq = ++prevSeq;
			img.classList.add('busy');
			try {
				const j = await api('stats/preview');
				if (seq !== prevSeq) return;
				if (j.png) { img.src = 'data:image/png;base64,' + j.png; img.hidden = false; } else img.hidden = true;
			} catch { /* OBS closed */ }
			if (seq === prevSeq) img.classList.remove('busy');
		}, delay);
	}

	async function refresh() {
		if (busy) return;
		try {
			data = await api('stats');
			render();
		} catch { /* OBS closed: the page says so */ }
	}

	function bind() {
		build();
		for (const b of $$('#stTabs button')) {
			b.onclick = () => {
				tab = b.dataset.tab;
				try { localStorage.setItem('statsTab', tab); } catch { /* no storage */ }
				render();
			};
		}
		$('#stStream').onchange = e => change({ stream: e.target.checked });
		$('#stScreen').onchange = e => change({ screen: e.target.checked });
		$('#stAdd').onclick = async () => { if (await act('add')) toast('Added. Drag it into place in OBS.'); };
		$('#stMove').onclick = () => act(data?.moving ? 'lock' : 'move');
		$('#stCorner').onclick = () => act('center');
		$('#stReset').onclick = () => { if (confirm('Start counting from zero? New followers, subs, chat messages and the rest go back to 0.')) act('reset'); };
		$('#stDefaults').onclick = () => { if (confirm('Put the look back to how it came? What it shows and where stay as they are.')) act('defaults'); };
		refresh().then(() => preview(0));
		// the live numbers move: again every few seconds while you're looking
		setInterval(() => { if (shown()) { refresh(); preview(0); } }, 5000);
		document.addEventListener('visibilitychange', () => { if (shown()) { refresh(); preview(0); } });
		new MutationObserver(() => { if (shown()) { refresh(); preview(0); } }).observe(card, { attributes: true, attributeFilter: ['hidden'] });
	}

	if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', bind);
	else bind();
})();
