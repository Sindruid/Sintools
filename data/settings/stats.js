// Stream Stats settings (src/stats/stats.hpp).
'use strict';

(() => {
	const KEY = new URLSearchParams(location.search).get('k') || '';
	const $ = (s, root = document) => root.querySelector(s);
	const $$ = (s, root = document) => [...root.querySelectorAll(s)];
	const card = $('#stats');
	if (!card) return;

	let data = null;
	let busy = 0, chain = Promise.resolve();
	const VALID_TABS = new Set(['what', 'layout', 'look', 'screen']);
	let tab = (() => {
		try { const t = localStorage.getItem('statsTab'); return VALID_TABS.has(t) ? t : 'what'; }
		catch { return 'what'; }
	})();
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

	let savedTimer = null;
	function saved(kind, text) {
		const s = $('#saved');
		if (!s) return;
		clearTimeout(savedTimer);
		s.className = 'saved ' + kind;
		s.textContent = text;
		if (kind === 'ok') savedTimer = setTimeout(() => s.classList.add('fade'), 1600);
	}

	let toastTimer = null, toastHideTimer = null;
	function toast(text, err = false) {
		const t = $('#toast');
		if (!t) return;
		clearTimeout(toastTimer);
		clearTimeout(toastHideTimer);
		t.textContent = text;
		t.className = 'toast' + (err ? ' err' : '');
		t.hidden = false;
		toastTimer = setTimeout(() => {
			t.classList.add('out');
			toastHideTimer = setTimeout(() => { t.hidden = true; }, 400);
		}, 3200);
	}

	const cfg = () => data?.cfg || {};
	const shown = () => !card.hidden && document.visibilityState === 'visible';

	const ROWS = {
		what: [
			['stats', 'stats', 'Displayed Stats', ''],
			['pfs', 'pfs', 'Included Platforms', ''],
			['split', 'seg', 'Platform Grouping', '', 'total:Combined,each:Per Platform,both:Both'],
			['liveOnly', 'toggle', 'Hide Offline Platforms', '', null, () => cfg().split !== 'total'],
			['offline', 'seg', 'When Not Live Anywhere', '', 'show:Show,dim:Dim,hide:Hide'],
			['test', 'toggle', 'Show Test Numbers', ''],
		],
		layout: [
			['layout', 'seg', 'Layout', '', 'row:Row,column:Column,cards:Cards'],
			['cols', 'range', 'Cards per Row', '', [0, 8, 1, ''], () => cfg().layout === 'cards'],
			['size', 'range', 'Text Size', '', [12, 96, 1, ' px']],
			['gap', 'range', 'Spacing', '', [0, 80, 1, ' px']],
			['labels', 'toggle', 'Show Stat Labels', ''],
			['icons', 'toggle', 'Show Stat Icons', ''],
			['colorIcons', 'toggle', 'Colored Icons', '', null, () => cfg().icons],
			['marks', 'toggle', 'Show Platform Icons', ''],
			['compact', 'toggle', 'Abbreviate Numbers (1.2K)', ''],
			['seconds', 'toggle', 'Show Seconds in Uptime', ''],
			['title', 'text', 'Header Title', '', 'Optional'],
		],
		look: [
			['theme', 'seg', 'Theme', '', 'ink:Ink,glass:Glass,clean:Clean,custom:Custom'],
			['accent', 'color', 'Accent Color', ''],
			['text', 'color', 'Number Color', '', null, () => cfg().theme === 'custom'],
			['label', 'color', 'Label Color', '', null, () => cfg().theme === 'custom'],
			['bgKind', 'seg', 'Background', '', 'none:None,panel:Panel,cards:Per Card', () => cfg().theme === 'custom'],
			['bg', 'alpha', 'Background Color', '', null, () => cfg().theme === 'custom' && cfg().bgKind !== 'none'],
			['font', 'text', 'Font', '', 'Segoe UI'],
			['bold', 'toggle', 'Bold Numbers', ''],
			['radius', 'range', 'Corner Radius', '', [0, 60, 1, ' px'], () => cfg().theme !== 'clean'],
			['padding', 'range', 'Padding', '', [0, 80, 1, ' px'], () => cfg().theme !== 'clean'],
			['shadow', 'toggle', 'Drop Shadow', '', null, () => cfg().theme !== 'clean'],
		],
		screen: [
			['winScale', 'range', 'Window Scale', '', [25, 300, 5, '%']],
			['winOpacity', 'range', 'Opacity', '', [10, 100, 5, '%']],
			['winHideCapture', 'toggle', 'Hide from Capture', ''],
		],
	};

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

	async function act(what, done) {
		try {
			const j = await api('stats/do', { method: 'POST', query: { what } });
			if (j.stats) data = j.stats;
			if (j.note) toast(j.note);
			else if (done) toast(done);
			render();
			preview();
			return true;
		} catch (e) {
			toast(e.status ? e.message : "Can't reach OBS", true);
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
						const pct = Math.max(0, Math.min(100, ((+r.value - lo) / (hi - lo)) * 100));
						r.style.setProperty('--pct', pct + '%');
						$('.value', ctl).textContent = (k === 'cols' && +r.value === 0 ? 'Auto' : r.value + unit);
					};
					r.oninput = show;
					r.onchange = () => change({ [k]: +r.value });
					set._show = show;
					set._min = lo;
				} else if (kind === 'toggle') {
					ctl.innerHTML = '<label class="toggle"><input type="checkbox"><span class="toggle-track"></span></label>';
					const c = $('input', ctl);
					c.setAttribute('aria-label', name);
					c.onchange = () => change({ [k]: c.checked });
				} else if (kind === 'color' || kind === 'alpha') {
					ctl.innerHTML = '<input type="color">' + (kind === 'alpha' ? '<input type="range" class="alpha" min="0" max="100" step="1" title="Opacity" aria-label="Background Opacity">' : '');
					const c = $('input[type=color]', ctl), a = $('.alpha', ctl);
					c.setAttribute('aria-label', name);
					c.onchange = () => change({ [k]: c.value });
					if (a) {
						a.oninput = () => a.style.setProperty('--pct', Math.max(0, Math.min(100, +a.value)) + '%');
						a.onchange = () => change({ bgAlpha: +a.value });
					}
				} else if (kind === 'text') {
					ctl.innerHTML = '<input type="text" spellcheck="false" autocomplete="off">';
					const t = $('input', ctl);
					t.setAttribute('aria-label', name);
					if (extra) t.placeholder = extra;
					if (k === 'font') t.setAttribute('list', 'goFonts');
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
				b.title = s.id === 'tips' ? 'YouTube Super Chats & tip services'
					: s.platforms.map(p => ({ twitch: 'Twitch', kick: 'Kick', youtube: 'YouTube' })[p]).join(', ');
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
		const pf = data.platforms || {};
		const live = Object.entries(pf).filter(([, x]) => x.live).map(([k]) => ({ twitch: 'Twitch', kick: 'Kick', youtube: 'YouTube' })[k]);
		const chip = $('#stLive');
		chip.textContent = live.length ? 'Live · ' + live.join(', ') : 'Offline';
		chip.classList.toggle('live', live.length > 0);
		$('#stPrevLabel').textContent = c.test ? 'Test numbers' : live.length ? 'Live preview' : 'Sample preview (offline)';
		$('#stSince').textContent = data.since ? 'Since ' + new Date(data.since).toLocaleString([], { weekday: 'short', hour: 'numeric', minute: '2-digit' }) : '';

		$('#stStream').checked = !!c.stream;
		$('#stScreen').checked = !!c.screen;
		$('#stStream').closest('.st-place').classList.toggle('on', !!c.stream);
		$('#stScreen').closest('.st-place').classList.toggle('on', !!c.screen);
		const n = data.sources || 0;
		$('#stStreamHint').textContent = !n ? 'No Sintools Stats source in OBS yet.'
			: !c.stream ? `${n} source${n === 1 ? '' : 's'} in OBS (hidden).`
			: `${n} source${n === 1 ? '' : 's'} active in OBS.`;
		$('#stAdd').textContent = n ? 'Add Another' : 'Add to Scene';
		const sh = $('#stScreenHint');
		const failed = c.screen && data.capture === 'failed';
		sh.classList.toggle('warn', failed);
		sh.textContent = failed ? `Failed to hide from capture (error ${data.captureError || '?'}). Turn off "Hide from Capture" to show anyway.`
			: !c.screen ? (c.winHideCapture ? 'Click-through overlay, hidden from capture.' : 'Click-through overlay (visible in Display Capture).')
			: data.moving ? 'Unlocked — drag to move, then click Lock Position.'
			: c.winHideCapture ? 'Active — click-through, hidden from capture.'
			: 'Active — click-through (visible in Display Capture).';
		$('#stMove').textContent = data.moving ? 'Lock Position' : 'Move Window';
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
			else if (kind === 'range') { const r = $('input', set); if (document.activeElement !== r) { r.value = v ?? set._min ?? 0; set._show(); } }
			else if (kind === 'toggle') $('input', set).checked = !!v;
			else if (kind === 'color' || kind === 'alpha') {
				const ci = $('input[type=color]', set), a = $('.alpha', set);
				if (typeof v === 'string' && document.activeElement !== ci) ci.value = v;
				if (a && document.activeElement !== a) { a.value = c.bgAlpha ?? 80; a.style.setProperty('--pct', Math.max(0, Math.min(100, +a.value)) + '%'); }
			} else if (kind === 'text') { const t = $('input', set); if (document.activeElement !== t) t.value = v ?? ''; }
			else if (kind === 'stats') renderStats(set);
			else if (kind === 'pfs') {
				for (const b of $$('button', set)) {
					const p = b.dataset.v, x = pf[p] || {};
					b.classList.toggle('on', !!c[p]);
					$('.muted', b).textContent = !x.known ? 'not linked' : x.live ? `live · ${Number(x.viewers || 0).toLocaleString()}` : 'offline';
				}
			}
		}
	}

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
		} catch { /* OBS closed */ }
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
		$('#stAdd').onclick = () => act('add', 'Added Sintools Stats source to scene.');
		$('#stMove').onclick = () => act(data?.moving ? 'lock' : 'move');
		$('#stCorner').onclick = () => act('center');
		$('#stReset').onclick = () => { if (confirm('Reset session counters to 0?')) act('reset'); };
		$('#stDefaults').onclick = () => { if (confirm('Reset Stream Stats settings to defaults? Shown stats, the scene and screen switches, and the window position are kept.')) act('defaults'); };
		refresh().then(() => preview(0));
		setInterval(() => { if (shown()) { refresh(); preview(0); } }, 5000);
		document.addEventListener('visibilitychange', () => { if (shown()) { refresh(); preview(0); } });
		new MutationObserver(() => { if (shown()) { refresh(); preview(0); } }).observe(card, { attributes: true, attributeFilter: ['hidden'] });
	}

	if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', bind);
	else bind();
})();
