// Backgrounds & Transitions (src/themes/themes.hpp): the themes, their one-click setup, the look,
// the transition's sound, the menu scenes' text and the countdown.
'use strict';

(() => {
	const KEY = new URLSearchParams(location.search).get('k') || '';
	const $ = (s, root = document) => root.querySelector(s);
	const $$ = (s, root = document) => [...root.querySelectorAll(s)];
	const card = $('#themes');
	if (!card) return;

	let data = null;
	let busy = 0, chain = Promise.resolve();
	const VALID_TABS = new Set(['look', 'sound', 'text', 'count']);
	let tab = (() => {
		if (location.hash === '#countdown') return 'count';
		try { const t = localStorage.getItem('themesTab'); return VALID_TABS.has(t) ? t : 'look'; }
		catch { return 'look'; }
	})();
	const SCENES = [['start', 'Starting Soon'], ['brb', 'Be Right Back'], ['end', 'Ending']];
	let pick = new Set(SCENES.map(s => s[0])); // the scenes Set Up makes
	let stopPreview = null, previewPalette = '';

	async function api(path, { method = 'GET', query = {}, body } = {}) {
		const q = new URLSearchParams({ ...query, k: KEY });
		const r = await fetch(`/settings/api/${path}?${q}`, {
			method, cache: 'no-store',
			...(body !== undefined ? { body: JSON.stringify(body), headers: { 'Content-Type': 'application/json' } } : {}),
		});
		let j = {};
		try { j = await r.json(); } catch { /* not json */ }
		if (!r.ok || j.error) throw Object.assign(new Error(j.error || r.statusText || 'error'), { status: r.status, data: j });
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
		}, 4200);
	}

	const cfg = () => data?.cfg || {};
	const state = () => data?.state || {};
	const shown = () => !card.hidden && document.visibilityState === 'visible';

	// [key, kind, name, hint, extra, shown-when]
	const ROWS = {
		look: [
			['glow', 'range', 'Cell Glow', 'How brightly the hex cells’ edges glow during the transition.', [0, 200, 5, '%', 100]],
			['grain', 'toggle', 'Film Grain', 'A fine grain over the Crimson backdrop.', null, () => cfg().palette === 'crimson'],
			['uiOut', 'range', 'Text Fade-Out', 'How long a menu scene’s text takes to leave before the hexes.', [0, 2, 0.05, ' s']],
			['uiIn', 'range', 'Text Fade-In', 'How long it takes to come back after them. Inked text takes at least 1.1 s.', [0.05, 2, 0.05, ' s']],
		],
		sound: [
			['sound', 'toggle', 'Transition Sound', 'A soft swell as the cells cover the screen and a lift as they reveal the next scene. It reaches your stream and recordings on every audio track.'],
			['volume', 'range', 'Volume', '', [0, 200, 5, '%'], () => cfg().sound],
			['monitor', 'toggle', 'Hear It in Your Headphones', 'Plays it to OBS’s monitoring device too (Settings → Advanced → Audio Monitoring Device).', null, () => cfg().sound],
		],
		text: [
			['spaced', 'toggle', 'Letter-Spaced Titles', 'S t a r t i n g   S o o n, and the subtitles in spaced capitals.'],
			...SCENES.flatMap(([k, name]) => [
				['title.' + k, 'text', name + ' · Title', '', name],
				['sub.' + k, 'text', name + ' · Subtitle', '', k === 'start' ? 'Your channel name' : ''],
			]),
		],
		count: [
			['autoMin', 'range', 'Start by Itself', 'When Starting Soon goes on air (or you go live on it) and no countdown is running.', [0, 30, 1, ' min']],
			['finished', 'text', 'When It Reaches Zero', 'What the countdown shows once it’s done.', '00:00'],
		],
	};

	const getVal = k => {
		const c = cfg();
		if (k.startsWith('title.')) return c.titles?.[k.slice(6)] ?? '';
		if (k.startsWith('sub.')) return c.subs?.[k.slice(4)] ?? '';
		if (k === 'glow') return Math.round((c.glow ?? 1) * 100);
		return c[k];
	};
	const patchFor = (k, v) => {
		if (k.startsWith('title.')) return { titles: { ...(cfg().titles || {}), [k.slice(6)]: v } };
		if (k.startsWith('sub.')) return { subs: { ...(cfg().subs || {}), [k.slice(4)]: v } };
		if (k === 'glow') return { glow: v / 100 };
		return { [k]: v };
	};

	function change(patch) {
		data = { ...data, cfg: { ...cfg(), ...patch } };
		render();
		saved('busy', 'Saving…');
		busy++;
		chain = chain.then(async () => {
			try {
				const j = await api('themes', { method: 'POST', body: patch });
				if (busy === 1 && j.cfg) data = j;
				saved('ok', 'Saved');
			} catch (e) {
				saved('err', e.status ? 'Not saved' : "Can't reach OBS");
			} finally {
				busy--;
				render();
			}
		});
	}

	async function act(what, body = {}, done) {
		try {
			const j = await api('themes/do', { method: 'POST', query: { what }, body });
			if (j.cfg) data = j;
			if (j.note) toast(j.note);
			else if (done) toast(done);
			render();
			return true;
		} catch (e) {
			if (e.data?.cfg) data = e.data;
			render();
			toast(e.status ? e.message : "Can't reach OBS", true);
			return false;
		}
	}

	// ------------------------------------------------------------ the gallery

	const SWATCH = {
		onyx: 'linear-gradient(135deg, #0b1016 0 30%, #5ee0c4 30% 52%, #5aa0f0 52% 74%, #aa82ff 74%)',
		crimson: 'linear-gradient(135deg, #060405 0 45%, #c42a1f 45% 78%, #e6dcd6 78%)',
	};

	function buildGallery() {
		const g = $('#thGallery');
		g.textContent = '';
		for (const t of data?.themes || []) {
			const el = document.createElement('div');
			el.className = 'th-theme on';
			el.dataset.theme = t.id;
			el.innerHTML = `<div class="th-prev"><canvas aria-hidden="true"></canvas><span class="th-prev-tag">Live preview</span></div>
				<div class="th-theme-body">
					<div class="th-theme-head"><b class="th-name"></b><span class="chip">In use</span></div>
					<p class="muted small th-desc"></p>
					<div class="th-pals" role="radiogroup" aria-label="Colors"></div>
				</div>`;
			$('.th-name', el).textContent = t.name;
			$('.th-desc', el).textContent = t.desc;
			const pals = $('.th-pals', el);
			for (const p of t.palettes) {
				const b = document.createElement('button');
				b.type = 'button';
				b.dataset.v = p.id;
				b.setAttribute('role', 'radio');
				b.innerHTML = '<span class="th-sw"></span><span class="th-pal-text"><b></b><span class="muted"></span></span>';
				$('.th-sw', b).style.background = SWATCH[p.id] || '#333';
				$('b', b).textContent = p.name;
				$('.muted', b).textContent = p.hint;
				b.onclick = () => change({ palette: p.id });
				pals.append(b);
			}
			g.append(el);
		}
		const more = document.createElement('div');
		more.className = 'th-theme th-more';
		more.innerHTML = '<div><b>More themes are coming</b><p class="muted small">Each one brings its own animated background and a transition made for it, and sets up the same way.</p></div>';
		g.append(more);
		previewPalette = '';
	}

	function runPreview() {
		const canvas = $('#thGallery .th-theme[data-theme="hex"] canvas');
		const pal = cfg().palette || 'onyx';
		if (!canvas || !window.sintoolsHexPreview) return;
		if (pal === previewPalette && stopPreview) return;
		stopPreview?.();
		// a fresh canvas for each palette (a WebGL context can't be reused once lost)
		const fresh = canvas.cloneNode();
		canvas.replaceWith(fresh);
		try { stopPreview = window.sintoolsHexPreview(fresh, { palette: pal }); previewPalette = pal; }
		catch { stopPreview = null; fresh.closest('.th-prev')?.classList.add('nogl'); }
	}

	// ------------------------------------------------------------ the settings rows

	function build() {
		for (const [pane, rows] of Object.entries(ROWS)) {
			const box = pane === 'count' ? $('#thCount') : $(`#th${pane[0].toUpperCase()}${pane.slice(1)}`);
			for (const el of $$('[data-th]', box)) el.remove();
			for (const [k, kind, name, hint, extra, when] of rows) {
				const set = document.createElement('div');
				set.className = 'set';
				set.dataset.th = k;
				set.innerHTML = '<div class="set-name"></div><div class="set-hint"></div><div class="ctl"></div>';
				$('.set-name', set).textContent = name;
				$('.set-hint', set).textContent = hint;
				const ctl = $('.ctl', set);
				if (kind === 'range') {
					const [lo, hi, step, unit] = extra;
					ctl.classList.add('slider');
					ctl.innerHTML = `<input type="range" min="${lo}" max="${hi}" step="${step}"><span class="value"></span>`;
					const r = $('input', ctl);
					r.setAttribute('aria-label', name);
					const show = () => {
						const pct = Math.max(0, Math.min(100, ((+r.value - lo) / (hi - lo)) * 100));
						r.style.setProperty('--pct', pct + '%');
						const v = +r.value;
						$('.value', ctl).textContent = k === 'autoMin' && v === 0 ? 'Off' : (step < 1 ? v.toFixed(2) : v) + unit;
					};
					r.oninput = show;
					r.onchange = () => change(patchFor(k, +r.value));
					set._show = show;
					set._min = lo;
				} else if (kind === 'toggle') {
					ctl.innerHTML = '<label class="toggle"><input type="checkbox"><span class="toggle-track"></span></label>';
					const c = $('input', ctl);
					c.setAttribute('aria-label', name);
					c.onchange = () => change(patchFor(k, c.checked));
				} else if (kind === 'text') {
					ctl.innerHTML = '<input type="text" spellcheck="false" autocomplete="off" maxlength="120">';
					const t = $('input', ctl);
					t.setAttribute('aria-label', name);
					if (extra) t.placeholder = extra;
					t.onchange = () => change(patchFor(k, t.value.trim()));
				}
				set._when = when;
				set._kind = kind;
				box.append(set);
			}
		}
		const hint = $('#thCountHint');
		hint.parentElement.append(hint); // (under the rows)
	}

	// ------------------------------------------------------------ render

	function fmtList(a) {
		return a.length <= 1 ? (a[0] || '') : a.slice(0, -1).join(', ') + ' and ' + a[a.length - 1];
	}

	function render() {
		if (!data?.cfg) return;
		const c = cfg(), s = state();
		if (!$('#thGallery .th-theme')) buildGallery();

		// gallery
		for (const b of $$('#thGallery .th-pals button')) {
			const on = b.dataset.v === c.palette;
			b.classList.toggle('on', on);
			b.setAttribute('aria-checked', String(on));
		}
		if (shown()) runPreview();

		// setup
		const menus = s.menuScenes || [];
		const wave = s.transition; // current | listed | none
		const made = s.made || {};
		const ready = menus.length > 0 && wave === 'current';
		const chip = $('#thChip');
		chip.textContent = ready ? 'Set up' : '';
		chip.classList.toggle('live', ready);

		const stepScenes = $('#thStepScenes'), stepWave = $('#thStepWave'), stepOwn = $('#thStepOwn');
		stepScenes.classList.toggle('done', menus.length > 0);
		const have = SCENES.map(([k]) => (s.have || {})[k]).filter(n => n && !menus.includes(n));
		$('#thScenesHint').textContent = menus.length
			? `Menu scenes in this scene collection: ${fmtList(menus)}.`
			: have.length
				? `You already have ${fmtList(have.map(n => '“' + n + '”'))}, so Set Up leaves ${have.length > 1 ? 'them' : 'it'} as ${have.length > 1 ? 'they are' : 'it is'}. To use the backdrop there, open the scene and use Add below.`
				: 'Set Up makes these scenes, each with the backdrop, a title, a subtitle and, on Starting Soon, a countdown. Pick the ones you want:';
		const pk = $('#thScenePick');
		pk.hidden = SCENES.every(([k]) => made[k]);
		if (pk.childElementCount !== SCENES.length) {
			pk.textContent = '';
			for (const [k, name] of SCENES) {
				const b = document.createElement('button');
				b.type = 'button';
				b.dataset.v = k;
				b.textContent = name;
				b.onclick = () => { if (pick.has(k)) pick.delete(k); else pick.add(k); render(); };
				pk.append(b);
			}
		}
		for (const b of $$('button', pk)) {
			const k = b.dataset.v, isMade = !!made[k];
			b.classList.toggle('on', isMade || pick.has(k));
			b.disabled = isMade;
			b.title = isMade ? `You already have “${(s.have || {})[k] || b.textContent}”: Set Up leaves it as it is` : '';
			b.setAttribute('aria-pressed', String(isMade || pick.has(k)));
		}
		const toMake = SCENES.filter(([k]) => !made[k] && pick.has(k));

		stepWave.classList.toggle('done', wave === 'current');
		$('#thWaveHint').textContent = wave === 'current' ? 'Hex Wave is your scene transition. Its length is set for you.'
			: wave === 'listed' ? `Hex Wave is in OBS’s transitions, but ${s.transitionName ? '“' + s.transitionName + '”' : 'another one'} is the one in use.`
			: 'Hex Wave isn’t in OBS’s transitions yet.';
		$('#thUseWave').hidden = wave === 'current';
		$('#thPreviewWave').hidden = wave === 'none';

		$('#thOwnHint').textContent = s.currentIsMenu
			? `“${s.currentScene}” is a menu scene: everything above its backdrop fades out and in with the hexes.`
			: `Any scene with the backdrop at the bottom is a menu scene: everything above it fades out and in with the hexes. Alerts and sound stay untouched.`;
		const add = $('#thAddBackdrop');
		add.hidden = !!s.currentIsMenu || !s.currentScene;
		add.textContent = s.currentScene ? `Add to “${s.currentScene}”` : 'Add Backdrop';

		const setupBtn = $('#thSetup');
		const needs = toMake.length > 0 || wave !== 'current';
		setupBtn.hidden = !needs;
		setupBtn.textContent = toMake.length && wave !== 'current' ? `Set Up ${toMake.length === 3 ? 'Everything' : fmtList(toMake.map(x => x[1]))}`
			: toMake.length ? `Make ${fmtList(toMake.map(x => x[1]))}`
			: 'Use Hex Wave';
		const live = $('#thLive');
		live.hidden = !(s.live && needs);
		live.textContent = 'You’re live or recording: new scenes show up in OBS, but your stream only changes when you switch to them.';

		// tabs and rows
		for (const b of $$('#thTabs button')) {
			const on = b.dataset.tab === tab;
			b.classList.toggle('on', on);
			b.setAttribute('aria-selected', String(on));
		}
		for (const el of $$('[data-thpane]')) el.hidden = el.dataset.thpane !== tab;
		for (const set of $$('#themes [data-th]')) {
			const k = set.dataset.th, v = getVal(k);
			set.hidden = !!(set._when && !set._when());
			const kind = set._kind;
			if (kind === 'range') { const r = $('input', set); if (document.activeElement !== r) { r.value = v ?? set._min ?? 0; set._show(); } }
			else if (kind === 'toggle') $('input', set).checked = !!v;
			else if (kind === 'text') {
				const t = $('input', set);
				if (document.activeElement !== t) t.value = v ?? '';
				if (k === 'sub.start') t.placeholder = data.channel ? data.channel.toUpperCase() : 'Your channel name';
			}
		}

		// countdown
		const cd = s.countdown || {};
		$('#thCountNow').textContent = cd.text || '--:--';
		$('#thCountNow').classList.toggle('on', !!cd.running);
		$('#thCountStop').disabled = !cd.running;
		$('#thCountHint').textContent = (cd.sources ? '' : 'No countdown in OBS yet: Set Up puts one on Starting Soon, or add the Sintools Countdown filter to any Text source. ')
			+ 'You can also type a time as the countdown’s text in OBS (10, 90s, 1h30, 7:30pm) or use hotkeys (Settings → Hotkeys → Sintools: Countdown).';
	}

	async function refresh() {
		if (busy) return;
		try {
			data = await api('themes');
			render();
		} catch { /* OBS closed */ }
	}

	function bind() {
		build();
		for (const b of $$('#thTabs button')) {
			b.onclick = () => {
				tab = b.dataset.tab;
				try { localStorage.setItem('themesTab', tab); } catch { /* no storage */ }
				render();
			};
		}
		$('#thSetup').onclick = async () => {
			const b = $('#thSetup');
			b.disabled = true;
			const scenes = SCENES.filter(([k]) => !state().made?.[k] && pick.has(k)).map(x => x[0]);
			await act('setup', { scenes });
			b.disabled = false;
		};
		$('#thUseWave').onclick = () => act('transition');
		$('#thPreviewWave').onclick = () => act('props', {}, 'Opened Hex Wave’s Properties in OBS: its preview plays the transition.');
		$('#thAddBackdrop').onclick = () => act('backdrop');
		for (const b of $$('#thCount [data-count]')) b.onclick = () => act('count', { minutes: +b.dataset.count });
		for (const b of $$('#thCount [data-add]')) b.onclick = () => act('add', { minutes: +b.dataset.add });
		$('#thCountStop').onclick = () => act('stop');

		refresh();
		// (while showing: every second on the Countdown tab, which ticks, else every 4 s)
		let ticks = 0;
		setInterval(() => { if (shown() && !busy && (tab === 'count' || ++ticks % 4 === 0)) refresh(); }, 1000);
		const wake = () => {
			if (shown()) { previewPalette = ''; refresh(); }
			else { stopPreview?.(); stopPreview = null; previewPalette = ''; }
		};
		document.addEventListener('visibilitychange', wake);
		new MutationObserver(wake).observe(card, { attributes: true, attributeFilter: ['hidden'] });
	}

	if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', bind);
	else bind();
})();
