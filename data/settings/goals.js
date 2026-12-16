// The settings page's Goals section (src/goals/goals.hpp is the plugin's side):
//   GET  /settings/api/goals            the goals and their progress
//   POST /settings/api/goals            {"goal": {"id": ..., keys}} | {"twitch": true, "kickChannel": ...}
//   POST /settings/api/goals/new?preset=, /delete?id=, /move?id=&by=, /sound?id= (a .wav as the body)
//   POST /settings/api/goals/do?id=&what=add|set|reset|test|celebrate|sync|dup&n=
//   GET  /settings/api/goals/preview?id=&w=   the goal as its Sintools Goal source draws it now (PNG)
// The controls are built from SCHEMA below, so every setting looks and behaves the same.
'use strict';

(() => {
	const KEY = new URLSearchParams(location.search).get('k') || '';
	const $ = (s, root = document) => root.querySelector(s);
	const $$ = (s, root = document) => [...root.querySelectorAll(s)];
	const esc = s => String(s ?? '').replace(/[&<>"']/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' })[c]);
	const card = $('#goals');
	if (!card) return;

	let data = null;    // the plugin's last answer: {goals: [...], state: {...}, twitch, kick, ...}
	let sel = null;     // the goal being edited
	let busy = 0, chain = Promise.resolve();
	let tab = (() => { try { return localStorage.getItem('goalsTab') || 'count'; } catch { return 'count'; } })();
	try { sel = localStorage.getItem('goalsSel'); } catch { /* no storage */ }

	async function api(path, { method = 'GET', query = {}, body, raw } = {}) {
		const q = new URLSearchParams({ ...query, k: KEY });
		const r = await fetch(`/settings/api/${path}?${q}`, {
			method, cache: 'no-store',
			...(raw !== undefined ? { body: raw } : body !== undefined ? { body: JSON.stringify(body), headers: { 'Content-Type': 'application/json' } } : {}),
		});
		let j = {};
		try { j = await r.json(); } catch { /* not json */ }
		if (!r.ok) throw Object.assign(new Error(j.error || r.statusText || 'error'), { status: r.status });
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

	const goal = () => data?.goals.find(g => g.id === sel) || null;
	const stateOf = id => data?.state?.[id] || {};
	const shown = () => !card.hidden && document.visibilityState === 'visible';

	// ------------------------------------------------------------ the schema

	// kind rows of "What counts": [id, label, unit per platform (null: that platform hasn't it), hint]
	const KINDS = [
		['follow', 'Follows', ['each', 'each', 'each'], 'One per follow. YouTube: a new subscriber (only those who show their subscriptions).'],
		['sub', 'Subs', ['each', 'each', 'each'], 'Subs, resubs and gifted subs (a gift bomb counts each sub). YouTube: new members, milestones and gifted memberships.'],
		['tip', 'Bits, Kicks, Super Chats', ['per Bit', 'per Kick', 'per 1'], 'Cheers and power-ups in Bits, Kicks, and Super Chats and Super Stickers by their amount in the currency they came in.'],
		['raid', 'Raids', ['each', 'each', null], 'Twitch raids and Kick hosts: one each, or their viewers (below).'],
		['redeem', 'Redemptions', ['each', 'each', null], 'Channel-point rewards. Only some rewards? List them below.'],
		['charity', 'Charity', ['per 1', null, null], "Twitch Charity donations, by their amount."],
	];
	const PF = [['twitch', 'Twitch'], ['kick', 'Kick'], ['youtube', 'YouTube']];

	// Each setting: [key, label, type, options]. Types: toggle, seg (choices "v:Label,..."), range
	// (min, max, step, unit), color, text, num, hint (a line of text), group (a heading).
	// opts.show(g): shown only when true. opts.hint: under the label.
	const SCHEMA = {
		count: [
			['_kinds', 'Counts', 'kinds'],
			['resubs', 'Resubs count', 'toggle', { hint: 'And YouTube member milestones.', show: g => anyW(g, 'sub') }],
			['tiers', 'Tier 2 and 3 subs', 'seg', { choices: '0:Count 1,1:Sub points,2:By price', hint: 'Sub points: Tier 2 counts 2 and Tier 3 counts 6, like Twitch\'s. By price: 2 and 5, for a money goal.', show: g => anyW(g, 'sub') }],
			['raidViewers', 'A raid counts', 'seg', { choices: 'false:One,true:Its viewers', show: g => anyW(g, 'raid') }],
			['reward', 'Only these rewards', 'text', { hint: 'Part of the reward\'s name, commas between. Empty: every reward.', placeholder: 'Every reward', show: g => anyW(g, 'redeem') }],
			['followTotal', 'Start from your follower count', 'toggle', { hint: 'The follows part is your channels\' follower totals, kept in sync every few minutes. Twitch needs the sign-in; Kick\'s comes from kick.com when it answers.', show: g => anyW(g, 'follow') }],
			['liveOnly', 'Only while you\'re live', 'toggle', { hint: 'Nothing counts while OBS isn\'t streaming.' }],
			['_from', 'Where from', 'group'],
			['_channels', '', 'channels'],
		],
		goal: [
			['name', 'Name', 'text', { hint: 'In the Goals dock and the source\'s list.', max: 80 }],
			['target', 'Target', 'num', { min: 0.01, step: 'any' }],
			['_ms', 'Milestones', 'milestones'],
			['barTo', 'The bar fills to', 'seg', { choices: '0:The target,1:The next milestone', show: g => g.milestones.length && g.atEnd === 0, hint: 'The next milestone: it fills up for each one in turn.' }],
			['atEnd', 'When it\'s reached', 'seg', { choices: '0:It stays full,1:It starts over', hint: 'It stays full and keeps counting, or starts again from 0 ({laps} counts the times).' }],
			['reset', 'Start over each stream', 'toggle', { hint: 'Back to 0 when you go live, unless you were live in the last 30 minutes (a restart or a dropped stream isn\'t a new one).' }],
			['step', 'One step', 'num', { min: 0.01, step: 'any', hint: 'What − and + add, in the dock, the source\'s hotkeys and above.' }],
			['_numbers', 'Numbers', 'group'],
			['format', 'Show as', 'seg', { choices: '0:A number,1:Money' }],
			['prefix', 'Before', 'text', { placeholder: '$', max: 8, short: true }],
			['suffix', 'After', 'text', { placeholder: ' subs', max: 24, short: true }],
			['decimals', 'Decimals', 'seg', { choices: '-1:Auto,0:0,1:1,2:2' }],
			['compact', 'Short numbers', 'toggle', { hint: '1.2K, 3.4M.' }],
		],
		look: [
			['_themes', 'Start from', 'themes'],
			['style', 'Style', 'seg', { choices: 'bar:Bar,inside:Text inside,side:One line,ring:Ring' }],
			['thickness', 'Thickness', 'range', { min: 2, max: 120, step: 1, unit: 'px' }],
			['radius', 'Roundness', 'range', { min: 0, max: 100, step: 5, unit: '%', hint: 'A ring\'s ends are square at 0.' }],
			['inset', 'Inset', 'range', { min: 0, max: 16, step: 1, unit: 'px', hint: 'Room between the track and the fill.' }],
			['_fill', 'Fill', 'group'],
			['split', 'Each platform in its colour', 'toggle', { hint: 'Twitch\'s, Kick\'s and YouTube\'s parts side by side, so you see where it came from.' }],
			['fill', 'Colour', 'color', { show: g => !g.split }],
			['gradient', 'Gradient', 'toggle', { show: g => !g.split }],
			['fill2', 'To', 'color', { show: g => !g.split && g.gradient }],
			['twitchC', 'Twitch', 'color', { show: g => g.split || g.legend }],
			['kickC', 'Kick', 'color', { show: g => g.split || g.legend }],
			['youtubeC', 'YouTube', 'color', { show: g => g.split || g.legend }],
			['manualC', 'Added by hand', 'color', { show: g => g.split || g.legend }],
			['_track', 'Track', 'group'],
			['track', 'Colour', 'color'],
			['trackA', 'Opacity', 'range', { min: 0, max: 100, step: 2, unit: '%' }],
			['outline', 'Outline', 'range', { min: 0, max: 8, step: 1, unit: 'px' }],
			['outlineC', 'Outline colour', 'color', { show: g => g.outline > 0 }],
			['outlineA', 'Outline opacity', 'range', { min: 0, max: 100, step: 5, unit: '%', show: g => g.outline > 0 }],
			['ticks', 'Milestone marks', 'toggle', { show: g => g.milestones.length }],
			['tickLabels', 'Their names under the bar', 'toggle', { show: g => g.milestones.length && g.ticks && g.style !== 'ring' }],
			['_text', 'Text', 'group'],
			['font', 'Font', 'font'],
			['weight', 'Weight', 'seg', { choices: '400:Regular,500:Medium,600:Semibold,700:Bold,900:Black' }],
			['textSize', 'Size', 'range', { min: 10, max: 96, step: 1, unit: 'px' }],
			['text', 'Colour', 'color'],
			['shadow', 'Shadow', 'toggle', { hint: 'Keeps it readable over a bright game.' }],
			['_panel', 'Panel behind it', 'group'],
			['panel', 'Panel', 'toggle'],
			['panelC', 'Colour', 'color', { show: g => g.panel }],
			['panelA', 'Opacity', 'range', { min: 0, max: 100, step: 2, unit: '%', show: g => g.panel }],
			['panelPad', 'Padding', 'range', { min: 0, max: 60, step: 1, unit: 'px', show: g => g.panel }],
			['panelRadius', 'Corners', 'range', { min: 0, max: 60, step: 1, unit: 'px', show: g => g.panel }],
			['_fx', 'Effects', 'group'],
			['glow', 'Glow', 'range', { min: 0, max: 100, step: 5, unit: '%' }],
			['gloss', 'Gloss', 'toggle', { hint: 'Lighter at the top, like a tube.' }],
			['shine', 'Shine', 'toggle', { hint: 'A light sweeps over the fill now and then.' }],
			['stripes', 'Moving stripes', 'toggle'],
		],
		text: [
			['title', 'Title', 'text', { wide: true, placeholder: 'Nothing', max: 200 }],
			['numbers', 'Numbers', 'text', { wide: true, placeholder: 'Nothing', max: 200 }],
			['foot', 'Under the bar', 'text', { wide: true, placeholder: 'Nothing', max: 200 }],
			['_vars', '', 'hint', { text: 'Put in: {current} {target} {left} {percent} {total} {goal} {laps} {next} {nextAt} {last} {lastAmount} {twitch} {kick} {youtube} {manual}. Text in [square brackets] is left out when a {thing} in it is empty, like [Next: {next}] or [Last: {last}].' }],
			['legend', 'Each platform\'s part', 'toggle', { hint: 'Under the bar: Twitch 34 · Kick 12 · YouTube 4.' }],
			['align', 'Text', 'seg', { choices: '0:Title left numbers right,1:Centred', show: g => g.style !== 'ring' && g.style !== 'side' }],
			['reachedText', 'When it\'s reached', 'text', { wide: true, placeholder: 'The numbers stay', max: 120, hint: 'Shown in place of the numbers for a few seconds.' }],
		],
		motion: [
			['speed', 'Speed', 'range', { min: 25, max: 300, step: 5, unit: '%', hint: 'How fast the fill and the numbers move.' }],
			['popups', '+5 rises from the bar', 'toggle', { hint: 'With who it was.' }],
			['hideIdle', 'Shown', 'seg', { choices: '0:Always,10:10 s after a change,30:30 s after,60:A minute after', hint: 'Hidden the rest of the time: it fades in when something counts.' }],
			['_party', 'When it\'s reached', 'group'],
			['celebrate', 'Celebrate', 'toggle', { hint: 'A flash, and the text above.' }],
			['confetti', 'Confetti', 'toggle', { show: g => g.celebrate }],
			['milestoneFx', 'Milestones too', 'toggle', { hint: 'A smaller flash and the sound.', show: g => g.celebrate && g.milestones.length }],
			['_sound', 'Sound', 'sound', { show: g => g.celebrate }],
			['volume', 'Volume', 'range', { min: 0, max: 100, step: 5, unit: '%', show: g => g.celebrate && g.sound !== 'none' }],
			['_soundHint', '', 'hint', { text: 'The sound comes out of the Sintools Goal source itself (its own fader in the Audio Mixer), and only from one in your live scene.' }],
		],
	};

	const anyW = (g, k) => PF.some(([p]) => (g.count?.[k]?.[p] || 0) > 0);

	// Looks to start from: each sets only the look
	const THEMES = {
		clean: ['Clean', { style: 'bar', font: 'Segoe UI', weight: 600, textSize: 26, thickness: 12, radius: 0, inset: 0, fill: '#e24b1a', gradient: false, split: false, legend: false, track: '#ffffff', trackA: 12, outline: 0, text: '#ffffff', shadow: true, panel: false, glow: 0, gloss: false, shine: false, stripes: false }],
		platforms: ['Platforms', { split: true, legend: true, twitchC: '#9146ff', kickC: '#53fc18', youtubeC: '#ff0033', manualC: '#8a8f98', track: '#ffffff', trackA: 12, glow: 0, gloss: false, shine: false, stripes: false }],
		broadcast: ['Broadcast', { style: 'inside', font: 'Bahnschrift', weight: 600, textSize: 22, thickness: 40, radius: 0, inset: 0, fill: '#e24b1a', gradient: false, split: false, track: '#0b0b0b', trackA: 85, outline: 1, outlineC: '#ffffff', outlineA: 14, text: '#ffffff', shadow: false, panel: false, glow: 0, gloss: false, shine: false, stripes: false }],
		outline: ['Outline', { style: 'bar', font: 'Segoe UI', weight: 600, textSize: 24, thickness: 18, radius: 0, inset: 4, fill: '#ffffff', gradient: false, split: false, track: '#ffffff', trackA: 0, outline: 2, outlineC: '#ffffff', outlineA: 80, text: '#ffffff', shadow: true, panel: false, glow: 0, gloss: false, shine: false, stripes: false }],
		onyx: ['Onyx', { style: 'bar', font: 'Cormorant Garamond', weight: 600, textSize: 32, fill: '#d7263d', gradient: false, split: false, track: '#ffffff', trackA: 12, thickness: 6, radius: 0, inset: 0, outline: 0, text: '#f3efe6', shadow: true, panel: true, panelC: '#07070a', panelA: 72, panelPad: 22, panelRadius: 0, glow: 0, gloss: false, shine: false, stripes: false }],
		paper: ['Paper', { style: 'bar', font: 'Zhi Mang Xing', weight: 400, textSize: 30, fill: '#c8102e', gradient: false, split: false, track: '#1d1a16', trackA: 14, thickness: 10, radius: 0, inset: 0, outline: 0, text: '#1d1a16', shadow: false, panel: true, panelC: '#f4ecd8', panelA: 100, panelPad: 22, panelRadius: 0, glow: 0, gloss: false, shine: false, stripes: false }],
		minimal: ['Minimal', { style: 'side', font: 'Segoe UI', weight: 500, textSize: 20, thickness: 4, fill: '#ffffff', gradient: false, split: false, track: '#ffffff', trackA: 18, outline: 0, radius: 0, inset: 0, text: '#ffffff', shadow: true, panel: false, glow: 0, gloss: false, shine: false, stripes: false }],
		ring: ['Ring', { style: 'ring', font: 'Bahnschrift', weight: 600, textSize: 34, thickness: 12, fill: '#e24b1a', gradient: false, split: false, track: '#ffffff', trackA: 12, radius: 0, inset: 0, outline: 0, text: '#ffffff', shadow: true, panel: false, glow: 0, gloss: false, shine: false, stripes: false }],
	};

	// ------------------------------------------------------------ saving

	function change(patch) {
		const g = goal();
		if (!g) return;
		Object.assign(g, patch);
		render();
		send({ goal: { id: g.id, ...patch } });
		schedulePreview(0);
	}

	function send(body) {
		saved('busy', 'Saving…');
		busy++;
		chain = chain.then(async () => {
			try {
				const j = await api('goals', { method: 'POST', body });
				if (busy === 1 && j.goals) data = j.goals;
				saved('ok', 'Saved');
			} catch (e) {
				saved('err', e.status ? 'Not saved' : "Can't reach OBS");
			} finally {
				busy--;
				render();
			}
		});
	}

	async function act(what, n, done) {
		const g = goal();
		if (!g) return;
		try {
			await api('goals/do', { method: 'POST', query: { id: g.id, what, n: n ?? 0 } });
			if (done) toast(done);
			setTimeout(poll, 250);
		} catch (e) { toast(e.status ? e.message : "Can't reach OBS", true); }
	}

	// ------------------------------------------------------------ building the panes

	function row(name, hint, ctl, { wide = false, key = '' } = {}) {
		const d = document.createElement('div');
		d.className = 'set' + (wide ? ' wide' : '');
		if (key) d.dataset.go = key;
		d.innerHTML = `<div class="set-name">${esc(name)}</div>${hint ? `<div class="set-hint">${esc(hint)}</div>` : ''}<div class="ctl"></div>`;
		if (typeof ctl === 'string') d.querySelector('.ctl').innerHTML = ctl;
		else if (ctl) d.querySelector('.ctl').append(ctl);
		return d;
	}

	function build() {
		for (const [pane, items] of Object.entries(SCHEMA)) {
			const host = $(`#go${pane[0].toUpperCase()}${pane.slice(1)}`);
			host.replaceChildren();
			for (const [key, label, type, o = {}] of items) {
				let el;
				if (type === 'group') {
					el = document.createElement('div');
					el.className = 'go-group';
					el.textContent = label;
				} else if (type === 'hint') {
					el = document.createElement('p');
					el.className = 'muted small go-hint';
					el.textContent = o.text;
				} else if (type === 'toggle') {
					el = row(label, o.hint, `<label class="toggle"><input type="checkbox" aria-label="${esc(label)}"><span class="toggle-track"></span></label>`, { key });
					el.querySelector('input').onchange = e => change({ [key]: e.target.checked });
				} else if (type === 'seg') {
					const seg = document.createElement('div');
					seg.className = 'seg';
					for (const pair of o.choices.split(/,(?=[^,]*:)/)) {
						const i = pair.indexOf(':');
						const v = pair.slice(0, i), l = pair.slice(i + 1);
						const b = document.createElement('button');
						b.type = 'button';
						b.dataset.v = v;
						b.textContent = l;
						b.onclick = () => change({ [key]: v === 'true' ? true : v === 'false' ? false : isNaN(+v) ? v : +v });
						seg.append(b);
					}
					el = row(label, o.hint, seg, { key });
				} else if (type === 'range') {
					el = row(label, o.hint, `<div class="slider"><input type="range" min="${o.min}" max="${o.max}" step="${o.step}" aria-label="${esc(label)}"><span class="value"></span></div>`, { key });
					const r = el.querySelector('input');
					const paint = () => {
						r.style.setProperty('--pct', ((+r.value - o.min) / (o.max - o.min) * 100) + '%');
						r.parentElement.querySelector('.value').textContent = r.value + (o.unit === '%' ? '%' : o.unit ? ' ' + o.unit : '');
					};
					r.oninput = () => { paint(); const g = goal(); if (g) { g[key] = +r.value; schedulePreview(60); livePatch({ [key]: +r.value }); } };
					r.onchange = () => change({ [key]: +r.value });
					r._paint = paint;
				} else if (type === 'color') {
					el = row(label, o.hint, `<input type="color" aria-label="${esc(label)}">`, { key });
					const c = el.querySelector('input');
					c.oninput = () => livePatch({ [key]: c.value });
					c.onchange = () => change({ [key]: c.value });
				} else if (type === 'text' || type === 'font') {
					const list = type === 'font' ? ' list="goFonts"' : '';
					el = row(label, o.hint, `<input type="text" spellcheck="false" autocomplete="off" maxlength="${o.max || 80}" placeholder="${esc(o.placeholder || '')}" aria-label="${esc(label)}"${list}>`, { key, wide: !!o.wide });
					const t = el.querySelector('input');
					if (o.short) t.classList.add('short');
					let timer = null;
					const commit = () => { clearTimeout(timer); const g = goal(); if (g && t.value !== (g[key] ?? '')) change({ [key]: t.value }); };
					t.oninput = () => { clearTimeout(timer); timer = setTimeout(commit, 600); };
					t.onchange = commit;
				} else if (type === 'num') {
					el = row(label, o.hint, `<input type="number" min="${o.min ?? 0}" step="${o.step || 'any'}" aria-label="${esc(label)}">`, { key });
					const n = el.querySelector('input');
					n.onchange = () => { const v = +n.value; if (isFinite(v) && v >= (o.min ?? 0)) change({ [key]: v }); };
				} else if (type === 'kinds') {
					el = buildKinds();
				} else if (type === 'channels') {
					el = buildChannels();
				} else if (type === 'milestones') {
					el = row(label, 'Marks on the way to the target, with a name if you like ("Hat on at 25"). Reaching one can celebrate too.', '<div class="go-ms"></div>', { key, wide: true });
				} else if (type === 'themes') {
					el = row(label, 'Sets the look only; what counts and the texts stay.', '<div class="chips go-themes"></div>', { key, wide: true });
					const chips = el.querySelector('.chips');
					for (const [id, [name, patch]] of Object.entries(THEMES)) {
						const b = document.createElement('button');
						b.type = 'button';
						b.textContent = name;
						b.onclick = () => change(patch);
						b.dataset.theme = id;
						chips.append(b);
					}
				} else if (type === 'sound') {
					el = row(label, '', '<div class="seg go-snd"><button type="button" data-v="none">None</button><button type="button" data-v="chime">Confetti</button><button type="button" data-v="*">Your own…</button></div><button type="button" class="small" data-play>Try it</button>', { key });
					for (const b of el.querySelectorAll('.go-snd button'))
						b.onclick = () => (b.dataset.v === '*' ? $('#goSoundUp').click() : change({ sound: b.dataset.v }));
					el.querySelector('[data-play]').onclick = () => act('celebrate', 0, 'Celebrating on every source that shows this goal.');
				}
				el._show = o.show;
				el._key = key;
				el._type = type;
				el._o = o;
				host.append(el);
			}
		}
	}

	// While a slider or colour moves: the preview follows without saving each step
	let liveTimer = null, livePending = {};
	function livePatch(p) {
		Object.assign(livePending, p);
		clearTimeout(liveTimer);
		liveTimer = setTimeout(() => {
			const g = goal();
			if (!g) return;
			const body = { goal: { id: g.id, ...livePending } };
			livePending = {};
			Object.assign(g, body.goal);
			api('goals', { method: 'POST', body }).then(() => schedulePreview(0)).catch(() => {});
		}, 120);
	}

	function buildKinds() {
		const wrap = document.createElement('div');
		wrap.className = 'go-kinds';
		wrap.innerHTML = `<div class="go-k go-k-head muted small"><span>Counts</span>${PF.map(([, n]) => `<span>${n}</span>`).join('')}</div>`;
		for (const [id, label, units, hint] of KINDS) {
			const r = document.createElement('div');
			r.className = 'go-k';
			r.dataset.kind = id;
			r.innerHTML = `<div class="go-k-name" title="${esc(hint)}">${esc(label)}<span class="muted small">${esc(hint)}</span></div>` +
				PF.map(([p, n], i) => units[i] === null ? '<span class="go-k-na muted small">—</span>' :
					`<label class="go-w"><input type="number" min="0" step="any" data-pf="${p}" placeholder="Off" aria-label="${esc(label)} on ${n}: what one counts as"><span>${esc(units[i])}</span></label>`).join('');
			for (const inp of r.querySelectorAll('input')) {
				inp.onchange = () => {
					const v = Math.max(0, +inp.value || 0);
					const g = goal();
					if (!g) return;
					const count = JSON.parse(JSON.stringify(g.count || {}));
					count[id] = { ...(count[id] || {}), [inp.dataset.pf]: v };
					change({ count });
				};
			}
			wrap.append(r);
		}
		const p = document.createElement('p');
		p.className = 'muted small go-hint';
		p.textContent = 'What one counts as on each platform: 1 counts it once, 0 or empty leaves it out. For a money goal, put what you get for each (a Twitch sub 2.50, a Bit 0.01). Hover a name for what it covers.';
		wrap.append(p);
		return wrap;
	}

	function buildChannels() {
		const wrap = document.createElement('div');
		wrap.className = 'go-chans';
		const one = (pf, name, chanKey, placeholder, hint) => {
			const d = row(name, hint, `${chanKey ? `<input type="text" spellcheck="false" autocomplete="off" placeholder="${placeholder}" aria-label="${name} channel">` : ''}<label class="toggle"><input type="checkbox" aria-label="${name}"><span class="toggle-track"></span></label>`, { key: '_' + pf });
			d.querySelector('input[type=checkbox]').onchange = e => { data[pf] = e.target.checked; send({ [pf]: e.target.checked }); };
			const t = d.querySelector('input[type=text]');
			if (t) {
				let timer = null;
				const commit = () => { clearTimeout(timer); if (t.value.trim() !== (data[chanKey] || '')) { data[chanKey] = t.value.trim(); send({ [chanKey]: t.value.trim() }); } };
				t.oninput = () => { clearTimeout(timer); timer = setTimeout(commit, 900); };
				t.onchange = commit;
			}
			wrap.append(d);
		};
		one('twitch', 'Twitch', 'twitchChannel', 'Signed-in channel', 'Follows, redemptions, power-ups and charity come from the signed-in channel.');
		one('kick', 'Kick', 'kickChannel', 'Signed-in channel', 'Follows come from the signed-in channel.');
		one('youtube', 'YouTube', null, '', 'Super Chats, memberships and new subscribers, once Sintools or OBSPETS is signed in to YouTube.');
		const p = document.createElement('p');
		p.className = 'muted small go-hint';
		p.textContent = 'For every goal. Goals keep counting while no source shows them.';
		wrap.append(p);
		return wrap;
	}

	function renderMilestones(host, g) {
		const list = g.milestones || [];
		host.replaceChildren(...list.map((m, i) => {
			const d = document.createElement('div');
			d.className = 'go-m';
			d.innerHTML = `<input type="number" min="0" step="any" value="${esc(m.at)}" aria-label="At"><input type="text" maxlength="60" spellcheck="false" placeholder="Name (optional)" value="${esc(m.label)}" aria-label="Name"><button type="button" class="small ghost" aria-label="Remove">✕</button>`;
			const [at, lab] = d.querySelectorAll('input');
			const put = () => {
				const ms = list.map(x => ({ ...x }));
				ms[i] = { at: Math.max(0, +at.value || 0), label: lab.value };
				change({ milestones: ms.filter(x => x.at > 0) });
			};
			at.onchange = put;
			lab.onchange = put;
			d.querySelector('button').onclick = () => change({ milestones: list.filter((_, j) => j !== i) });
			return d;
		}));
		if (list.length < 12) {
			const b = document.createElement('button');
			b.type = 'button';
			b.className = 'small';
			b.textContent = '+ Milestone';
			b.onclick = () => {
				const last = list.length ? list[list.length - 1].at : 0;
				const at = Math.min(g.target * 0.99, last + Math.max(g.step, Math.round(g.target / 4)));
				change({ milestones: [...list, { at: +at.toFixed(2), label: '' }] });
			};
			host.append(b);
		}
	}

	// ------------------------------------------------------------ showing it


	// A split goal's bar in the list: each platform's share, in its colour (as the source draws it)
	function splitBg(g, s) {
		const parts = [['twitch', g.twitchC], ['kick', g.kickC], ['youtube', g.youtubeC], ['manual', g.manualC]]
			.map(([k, c]) => [Math.max(0, s[k] || 0), c]).filter(([v]) => v > 0);
		const sum = parts.reduce((a, [v]) => a + v, 0);
		if (!sum)
			return g.twitchC;
		let at = 0;
		const stops = parts.map(([v, c]) => { const a = at; at += v / sum * 100; return `${c} ${a}% ${at}%`; });
		return `linear-gradient(90deg, ${stops.join(', ')})`;
	}
	function renderList() {
		const list = $('#goList');
		const gs = data?.goals || [];
		$('#goNone').hidden = gs.length > 0;
		$('#goEditor').hidden = !goal();
		const have = new Map($$('.go-item', list).map(b => [b.dataset.id, b]));
		const order = [];
		for (const g of gs) {
			let b = have.get(g.id);
			if (!b) {
				b = document.createElement('button');
				b.type = 'button';
				b.className = 'go-item';
				b.setAttribute('role', 'tab');
				b.dataset.id = g.id;
				b.innerHTML = '<span class="go-i-name"></span><span class="go-i-val num"></span><span class="go-i-bar"><i></i></span>';
				b.onclick = () => select(g.id);
			}
			const s = stateOf(g.id);
			b.querySelector('.go-i-name').textContent = g.name;
			b.querySelector('.go-i-val').textContent = s.shown || '';
			const bar = b.querySelector('.go-i-bar i');
			bar.style.width = Math.round((s.frac || 0) * 100) + '%';
			bar.style.background = g.split ? splitBg(g, s) : g.gradient ? `linear-gradient(90deg, ${g.fill}, ${g.fill2})` : g.fill;
			b.classList.toggle('on', g.id === sel);
			b.setAttribute('aria-selected', String(g.id === sel));
			order.push(b);
		}
		list.replaceChildren(...order);
		const live = $('#goLive');
		live.textContent = data ? (data.live ? 'Live' : '') : '';
		live.classList.toggle('live', !!data?.live);
	}

	function render() {
		if (!data) return;
		if (sel && !goal()) sel = null;
		if (!sel && data.goals.length) sel = data.goals[0].id;
		renderList();
		const g = goal();
		if (!g) return;
		for (const b of $$('#goTabs button')) {
			const on = b.dataset.tab === tab;
			b.classList.toggle('on', on);
			b.setAttribute('aria-selected', String(on));
		}
		for (const el of $$('[data-gopane]')) el.hidden = el.dataset.gopane !== tab;
		for (const pane of $$('[data-gopane]')) {
			for (const el of pane.children) {
				const key = el._key, type = el._type, o = el._o || {};
				if (!key) continue;
				el.hidden = el._show ? !el._show(g) : false;
				const v = g[key];
				if (type === 'toggle') el.querySelector('input').checked = !!v;
				else if (type === 'seg') for (const b of el.querySelectorAll('.seg button')) b.classList.toggle('on', String(v) === b.dataset.v);
				else if (type === 'range') { const r = el.querySelector('input'); if (document.activeElement !== r) { r.value = v; r._paint?.(); } }
				else if (type === 'color') { const c = el.querySelector('input'); if (document.activeElement !== c) c.value = v || '#ffffff'; }
				else if (type === 'text' || type === 'font' || type === 'num') { const t = el.querySelector('input'); if (document.activeElement !== t) t.value = v ?? ''; }
				else if (type === 'milestones') renderMilestones(el.querySelector('.go-ms'), g);
				else if (type === 'sound') {
					const own = !!stateOf(g.id).ownSound;
					for (const b of el.querySelectorAll('.go-snd button')) {
						b.classList.toggle('on', b.dataset.v === '*' ? own : b.dataset.v === g.sound);
						if (b.dataset.v === '*') b.textContent = own ? 'Your own (replace…)' : 'Your own…';
					}
				} else if (type === 'kinds') {
					for (const r of el.querySelectorAll('.go-k[data-kind]')) {
						let on = false;
						for (const inp of r.querySelectorAll('input')) {
							const w = g.count?.[r.dataset.kind]?.[inp.dataset.pf] || 0;
							on = on || w > 0;
							if (document.activeElement !== inp) inp.value = w > 0 ? w : '';
						}
						r.classList.toggle('off', !on);
					}
				} else if (type === 'channels') {
					for (const [pf, ck] of [['twitch', 'twitchChannel'], ['kick', 'kickChannel'], ['youtube', null]]) {
						const set = el.querySelector(`[data-go="_${pf}"]`);
						set.querySelector('input[type=checkbox]').checked = !!data[pf];
						const t = set.querySelector('input[type=text]');
						if (t && document.activeElement !== t) { t.value = data[ck] || ''; t.disabled = !data[pf]; }
					}
				} else if (type === 'themes') {
					for (const b of el.querySelectorAll('[data-theme]')) {
						const [, patch] = THEMES[b.dataset.theme];
						b.classList.toggle('on', Object.entries(patch).every(([k, x]) => String(g[k]) === String(x)));
					}
				}
			}
			// a group heading with nothing shown under it goes too
			let head = null, any = false;
			const close = () => { if (head) head.hidden = !any; };
			for (const el of pane.children) {
				if (el._type === 'group') { close(); head = el; any = false; } else if (!el.hidden) any = true;
			}
			close();
		}
		renderNow();
	}

	function renderNow() {
		const g = goal();
		if (!g) return;
		const s = stateOf(g.id);
		$('#goNow').textContent = s.shown ? s.shown + (s.laps > 0 ? ` ×${s.laps}` : '') : '';
		const parts = [];
		for (const [k, n] of [['twitch', 'Twitch'], ['kick', 'Kick'], ['youtube', 'YouTube'], ['manual', 'By hand']])
			if (Math.abs(s[k] || 0) > 1e-9) parts.push(`${n} ${fmtNum(g, s[k])}`);
		if (s.lastName) parts.push(`Last: ${s.lastName} (${fmtNum(g, s.lastAmount)})`);
		$('#goSplit').textContent = parts.join('  ·  ');
		$('#goMinus').title = `Take ${fmtNum(g, g.step)} off`;
		$('#goPlus').title = `Add ${fmtNum(g, g.step)}`;
	}

	function fmtNum(g, v) {
		const dec = g.decimals >= 0 ? g.decimals : g.format === 1 ? (Math.abs(v - Math.round(v)) < 0.005 ? 0 : 2) : (Math.abs(v - Math.round(v)) < 0.05 ? 0 : 1);
		return (v < 0 ? '-' : '') + (g.prefix || '') + Math.abs(v).toLocaleString(undefined, { minimumFractionDigits: dec, maximumFractionDigits: dec }) + (g.suffix || '');
	}

	function select(id) {
		sel = id;
		try { localStorage.setItem('goalsSel', id); } catch { /* no storage */ }
		lastPrevKey = '';
		render();
		schedulePreview(0);
	}

	// ------------------------------------------------------------ the live preview

	let prevTimer = null, prevBusy = false, prevUrl = null, lastPrevKey = '';
	function schedulePreview(ms = 110) {
		clearTimeout(prevTimer);
		prevTimer = setTimeout(preview, ms);
	}
	async function preview() {
		const g = goal();
		if (!g || !shown()) { schedulePreview(600); return; }
		if (prevBusy) { schedulePreview(60); return; }
		prevBusy = true;
		try {
			const w = g.style === 'ring' ? 380 : 800;
			const r = await fetch(`/settings/api/goals/preview?${new URLSearchParams({ id: g.id, w, k: KEY })}`, { cache: 'no-store' });
			if (r.ok) {
				const url = URL.createObjectURL(await r.blob());
				const img = $('#goPrev');
				img.onload = () => { if (prevUrl) URL.revokeObjectURL(prevUrl); prevUrl = url; };
				img.src = url;
				img.style.maxWidth = (w * 0.85) + 'px';
			}
		} catch { /* OBS closed: settings.js says so */ }
		prevBusy = false;
		schedulePreview(); // (about 9 a second while it's on screen: it moves)
	}

	// ------------------------------------------------------------ talking to OBS

	async function poll() {
		if (busy) return;
		try {
			const j = await api('goals');
			if (!busy && j.goals) {
				const first = !data;
				data = j.goals;
				if (first) build();
				render();
			}
		} catch { /* settings.js shows the banner */ }
	}

	function bind() {
		for (const b of $$('#goTabs button')) {
			b.onclick = () => {
				tab = b.dataset.tab;
				try { localStorage.setItem('goalsTab', tab); } catch { /* no storage */ }
				render();
			};
		}
		const menu = $('#goNewMenu'), nb = $('#goNew');
		const close = () => { menu.hidden = true; nb.setAttribute('aria-expanded', 'false'); };
		nb.onclick = e => { e.stopPropagation(); menu.hidden = !menu.hidden; nb.setAttribute('aria-expanded', String(!menu.hidden)); };
		document.addEventListener('click', e => { if (!menu.contains(e.target)) close(); });
		document.addEventListener('keydown', e => { if (e.key === 'Escape') close(); });
		for (const b of $$('[data-preset]', menu)) {
			b.onclick = async () => {
				close();
				try {
					const j = await api('goals/new', { method: 'POST', query: { preset: b.dataset.preset } });
					data = j.goals;
					tab = 'count';
					select(j.id);
					toast('Made. Add a Sintools Goal source to a scene to show it.');
				} catch (e) { toast(e.status ? e.message : "Can't reach OBS", true); }
			};
		}
		$('#goMinus').onclick = () => { const g = goal(); if (g) act('add', -g.step); };
		$('#goPlus').onclick = () => { const g = goal(); if (g) act('add', g.step); };
		const amount = $('#goAmount');
		const add = () => {
			const n = parseFloat(amount.value.replace(',', '.'));
			if (!isFinite(n) || n === 0) { amount.focus(); return; }
			amount.value = '';
			act('add', n);
		};
		$('#goAdd').onclick = add;
		amount.onkeydown = e => { if (e.key === 'Enter') add(); };
		$('#goSet').onclick = () => {
			const g = goal();
			if (!g) return;
			const s = stateOf(g.id);
			const v = prompt(`${g.name}: what is it at now?`, String(+(s.total || 0).toFixed(2)));
			if (v === null) return;
			const n = parseFloat(v.replace(',', '.'));
			if (isFinite(n)) act('set', n);
		};
		$('#goReset').onclick = () => { const g = goal(); if (g && confirm(`Put ${g.name} back to 0?`)) act('reset'); };
		$('#goTest').onclick = () => act('test');
		$('#goParty').onclick = () => act('celebrate', 0, 'Celebrating on every source that shows this goal.');
		$('#goDup').onclick = async () => {
			const g = goal();
			if (!g) return;
			await act('dup');
			await poll();
			const last = data.goals[data.goals.length - 1];
			if (last) select(last.id);
		};
		$('#goDel').onclick = async () => {
			const g = goal();
			if (!g || !confirm(`Delete ${g.name}? Its progress goes too, and sources showing it show nothing.`)) return;
			try {
				data = (await api('goals/delete', { method: 'POST', query: { id: g.id } })).goals;
				sel = null;
				render();
				schedulePreview(0);
			} catch (e) { toast(e.status ? e.message : "Can't reach OBS", true); }
		};
		const move = async by => {
			const g = goal();
			if (!g) return;
			try { data = (await api('goals/move', { method: 'POST', query: { id: g.id, by } })).goals; render(); } catch { /* */ }
		};
		$('#goUp').onclick = () => move(-1);
		$('#goDown').onclick = () => move(1);
		const up = $('#goSoundUp');
		up.onchange = async () => {
			const f = up.files?.[0];
			up.value = '';
			const g = goal();
			if (!f || !g) return;
			if (f.size > 24 * 1024 * 1024) { toast('That file is over 24 MB.', true); return; }
			saved('busy', 'Uploading…');
			try {
				data = (await api('goals/sound', { method: 'POST', query: { id: g.id }, raw: f })).goals;
				saved('ok', 'Saved');
				render();
			} catch (e) { saved('err', 'Not saved'); toast(e.status ? e.message : "Can't reach OBS", true); }
		};
	}

	bind();
	poll();
	// the numbers move while you watch: ask often while Goals is on screen
	setInterval(() => { if (shown()) poll(); }, 1500);
	schedulePreview(300);
})();
