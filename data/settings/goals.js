// Goals settings (src/goals/goals.hpp).
'use strict';

(() => {
	const KEY = new URLSearchParams(location.search).get('k') || '';
	const $ = (s, root = document) => root.querySelector(s);
	const $$ = (s, root = document) => [...root.querySelectorAll(s)];
	const esc = s => String(s ?? '').replace(/[&<>"']/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' })[c]);
	const card = $('#goals');
	if (!card) return;

	let data = null;
	let sel = null;
	let busy = 0, chain = Promise.resolve();
	const VALID_TABS = new Set(['goal', 'count', 'look', 'text', 'motion']);
	let tab = (() => {
		try { const t = localStorage.getItem('goalsTab'); return VALID_TABS.has(t) ? t : 'goal'; }
		catch { return 'goal'; }
	})();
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

	const goal = () => data?.goals?.find(g => g.id === sel) || null;
	const stateOf = id => data?.state?.[id] || {};
	const shown = () => !card.hidden && document.visibilityState === 'visible';

	const KINDS = [
		['follow', 'Follows', ['each', 'each', 'each'], 'Follows & public YouTube subscribers'],
		['sub', 'Subs', ['each', 'each', 'each'], 'Subs, resubs, gifts & YouTube members'],
		['tip', 'Bits, Kicks & Super Chats', ['per Bit', 'per Kick', 'per 1'], 'Cheers, power-ups, Kicks & Super Chats. Super Chats count in their own currency, not converted.'],
		['raid', 'Raids', ['each', 'each', null], 'Twitch raids & Kick hosts'],
		['redeem', 'Redemptions', ['each', 'each', null], 'Channel point rewards'],
		['charity', 'Charity', ['per 1', null, null], 'Twitch Charity donations, in their own currency (not converted)'],
	];
	const PF = [['twitch', 'Twitch'], ['kick', 'Kick'], ['youtube', 'YouTube']];

	const SCHEMA = {
		goal: [
			['name', 'Goal Name', 'text', { max: 80 }],
			['target', 'Target Amount', 'num', { min: 0.01, step: 'any' }],
			['atEnd', 'When Target Reached', 'seg', { choices: '0:Stay Full,1:Restart at 0' }],
			['reset', 'Reset Each Stream', 'toggle', { asInt: true, hint: 'Skipped after a reconnect within 30 min.' }],
			['_ms', 'Milestones', 'milestones'],
			['barTo', 'Bar Fill Target', 'seg', { choices: '0:Full Target,1:Next Milestone', show: g => g.milestones.length && g.atEnd === 0 }],
			['step', 'Manual Step Amount', 'num', { min: 0.01, step: 'any' }],
			['_numbers', 'Number Formatting', 'group'],
			['format', 'Format', 'seg', { choices: '0:Number,1:Currency' }],
			['prefix', 'Prefix', 'text', { placeholder: '$', max: 8, short: true }],
			['suffix', 'Suffix', 'text', { placeholder: ' subs', max: 24, short: true }],
			['decimals', 'Decimal Places', 'seg', { choices: '-1:Auto,0:0,1:1,2:2' }],
			['compact', 'Abbreviate Numbers (1.2K)', 'toggle'],
		],
		count: [
			['_kinds', 'Event Weights', 'kinds'],
			['resubs', 'Include Resubs & Milestones', 'toggle', { show: g => anyW(g, 'sub') }],
			['tiers', 'Tier 2 & 3 Sub Value', 'seg', { choices: '0:1 Each,1:Sub Points (2/6),2:By Price (2/5)', show: g => anyW(g, 'sub') }],
			['raidViewers', 'Raid Value', 'seg', { choices: 'false:Per Raid,true:Per Viewer', show: g => anyW(g, 'raid') }],
			['reward', 'Filter Rewards', 'text', { hint: 'Comma-separated; matches part of the reward name.', placeholder: 'All rewards', max: 300, show: g => anyW(g, 'redeem') }],
			['followTotal', 'Sync Channel Follower Total', 'toggle', { show: g => anyW(g, 'follow') }],
			['liveOnly', 'Count Only While Live', 'toggle'],
			['_from', 'Connected Channels (All Goals)', 'group'],
			['_channels', '', 'channels'],
		],
		look: [
			['_themes', 'Preset', 'themes'],
			['style', 'Layout Style', 'seg', { choices: 'bar:Bar,inside:Text Inside,side:Single Line,ring:Ring' }],
			['thickness', 'Thickness', 'range', { min: 2, max: 120, step: 1, unit: 'px' }],
			['radius', 'Corner Radius', 'range', { min: 0, max: 100, step: 5, unit: '%' }],
			['inset', 'Fill Inset', 'range', { min: 0, max: 16, step: 1, unit: 'px' }],
			['_fill', 'Fill', 'group'],
			['split', 'Color-Code by Platform', 'toggle'],
			['fill', 'Fill Color', 'color', { show: g => !g.split }],
			['gradient', 'Use Gradient', 'toggle', { show: g => !g.split }],
			['fill2', 'Gradient End Color', 'color', { show: g => !g.split && g.gradient }],
			['twitchC', 'Twitch Color', 'color', { show: g => g.split || g.legend }],
			['kickC', 'Kick Color', 'color', { show: g => g.split || g.legend }],
			['youtubeC', 'YouTube Color', 'color', { show: g => g.split || g.legend }],
			['manualC', 'Manual Color', 'color', { show: g => g.split || g.legend }],
			['_text', 'Typography', 'group'],
			['font', 'Font', 'font'],
			['textSize', 'Text Size', 'range', { min: 10, max: 96, step: 1, unit: 'px' }],
			['text', 'Text Color', 'color'],
			['weight', 'Font Weight', 'seg', { choices: '400:Regular,500:Medium,600:Semibold,700:Bold,900:Black' }],
			['shadow', 'Text Shadow', 'toggle'],
			['_track', 'Track', 'group'],
			['track', 'Track Color', 'color'],
			['trackA', 'Track Opacity', 'range', { min: 0, max: 100, step: 2, unit: '%' }],
			['outline', 'Outline Width', 'range', { min: 0, max: 8, step: 1, unit: 'px' }],
			['outlineC', 'Outline Color', 'color', { show: g => g.outline > 0 }],
			['outlineA', 'Outline Opacity', 'range', { min: 0, max: 100, step: 5, unit: '%', show: g => g.outline > 0 }],
			['ticks', 'Show Milestone Ticks', 'toggle', { show: g => g.milestones.length }],
			['tickLabels', 'Show Milestone Labels', 'toggle', { show: g => g.milestones.length && g.ticks && g.style !== 'ring' }],
			['_panel', 'Background Panel', 'group'],
			['panel', 'Show Background Panel', 'toggle'],
			['panelC', 'Panel Color', 'color', { show: g => g.panel }],
			['panelA', 'Panel Opacity', 'range', { min: 0, max: 100, step: 2, unit: '%', show: g => g.panel }],
			['panelPad', 'Panel Padding', 'range', { min: 0, max: 60, step: 1, unit: 'px', show: g => g.panel }],
			['panelRadius', 'Panel Corner Radius', 'range', { min: 0, max: 60, step: 1, unit: 'px', show: g => g.panel }],
			['_fx', 'Visual Effects', 'group'],
			['glow', 'Fill Glow', 'range', { min: 0, max: 100, step: 5, unit: '%' }],
			['gloss', 'Glossy Highlight', 'toggle'],
			['shine', 'Animated Shine Sweep', 'toggle'],
			['stripes', 'Animated Stripes', 'toggle'],
		],
		text: [
			['title', 'Title Template', 'text', { wide: true, placeholder: 'None', max: 200 }],
			['numbers', 'Counter Template', 'text', { wide: true, placeholder: 'None', max: 200 }],
			['foot', 'Footer Template', 'text', { wide: true, placeholder: 'None', max: 200 }],
			['reachedText', 'Goal Reached Text', 'text', { wide: true, placeholder: 'None', hint: 'Replaces the counter for a few seconds.', max: 120 }],
			['_vars', '', 'hint', { text: 'Variables: {current} {target} {left} {percent} {total} {goal} {laps} {next} {nextAt} {last} {lastAmount} {twitch} {kick} {youtube} {manual}. Text in [brackets] hides when its variable is empty, e.g. [Next: {next}].' }],
			['align', 'Text Alignment', 'seg', { choices: '0:Left & Right,1:Centered', show: g => g.style !== 'ring' && g.style !== 'side' }],
			['legend', 'Show Platform Breakdown', 'toggle'],
		],
		motion: [
			['popups', 'Floating Contribution Popups', 'toggle'],
			['hideIdle', 'Auto-Hide When Idle', 'seg', { choices: '0:Always Visible,10:After 10s,30:After 30s,60:After 1m' }],
			['speed', 'Animation Speed', 'range', { min: 25, max: 300, step: 5, unit: '%' }],
			['_party', 'Celebration', 'group'],
			['celebrate', 'Celebrate on Goal Reached', 'toggle'],
			['_sound', 'Celebration Sound', 'sound', { show: g => g.celebrate, hint: 'Plays from the Sintools Goal source in your live scene (its own Audio Mixer fader).' }],
			['volume', 'Sound Volume', 'range', { min: 0, max: 100, step: 5, unit: '%', show: g => g.celebrate && g.sound !== 'none' }],
			['confetti', 'Show Confetti', 'toggle', { show: g => g.celebrate }],
			['milestoneFx', 'Celebrate Milestones', 'toggle', { show: g => g.celebrate && g.milestones.length }],
		],
	};

	const anyW = (g, k) => PF.some(([p]) => (g.count?.[k]?.[p] || 0) > 0);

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

	function change(patch) {
		const g = goal();
		if (!g) return;
		for (const k of Object.keys(patch)) delete livePending[k];
		if (!Object.keys(livePending).length) clearTimeout(liveTimer);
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
		if (!g) return false;
		try {
			await api('goals/do', { method: 'POST', query: { id: g.id, what, n: n ?? 0 } });
			if (done) toast(done);
			setTimeout(poll, 250);
			return true;
		} catch (e) {
			toast(e.status ? e.message : "Can't reach OBS", true);
			return false;
		}
	}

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
					el.querySelector('input').onchange = e => change({ [key]: o.asInt ? (e.target.checked ? 1 : 0) : e.target.checked });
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
						const pct = Math.max(0, Math.min(100, ((+r.value - o.min) / (o.max - o.min)) * 100));
						r.style.setProperty('--pct', pct + '%');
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
					el = row(label, '', '<div class="go-ms"></div>', { key, wide: true });
				} else if (type === 'themes') {
					el = row(label, '', '<div class="chips go-themes"></div>', { key, wide: true });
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
					el = row(label, o.hint || '', '<div class="seg go-snd"><button type="button" data-v="none">None</button><button type="button" data-v="chime">Chime</button><button type="button" data-v="*">Custom…</button></div><button type="button" class="small" data-play>Test</button>', { key });
					for (const b of el.querySelectorAll('.go-snd button'))
						b.onclick = () => (b.dataset.v === '*' ? $('#goSoundUp').click() : change({ sound: b.dataset.v }));
					el.querySelector('[data-play]').onclick = () => act('celebrate', 0, 'Celebration triggered.');
				}
				el._show = o.show;
				el._key = key;
				el._type = type;
				el._o = o;
				host.append(el);
			}
		}
	}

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
		wrap.innerHTML = `<div class="go-k go-k-head muted small"><span>Event</span>${PF.map(([, n]) => `<span>${n}</span>`).join('')}</div>`;
		for (const [id, label, units, hint] of KINDS) {
			const r = document.createElement('div');
			r.className = 'go-k';
			r.dataset.kind = id;
			r.innerHTML = `<div class="go-k-name" title="${esc(hint)}">${esc(label)}<span class="muted small">${esc(hint)}</span></div>` +
				PF.map(([p, n], i) => units[i] === null ? '<span class="go-k-na muted small">—</span>' :
					`<label class="go-w"><input type="number" min="0" step="any" data-pf="${p}" placeholder="Off" aria-label="${esc(label)} on ${n}"><span>${esc(units[i])}</span></label>`).join('');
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
		const note = document.createElement('p');
		note.className = 'muted small go-hint';
		note.textContent = 'Value per event; blank = off. For a money goal, enter what each is worth (e.g. Bit 0.01, sub 2.50).';
		wrap.append(note);
		return wrap;
	}

	function buildChannels() {
		const wrap = document.createElement('div');
		wrap.className = 'go-chans';
		const one = (pf, name, chanKey, placeholder) => {
			const d = row(name, '', `${chanKey ? `<input type="text" spellcheck="false" autocomplete="off" placeholder="${placeholder}" aria-label="${name} channel">` : ''}<label class="toggle"><input type="checkbox" aria-label="${name}"><span class="toggle-track"></span></label>`, { key: '_' + pf });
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
		one('twitch', 'Twitch', 'twitchChannel', 'Signed-in channel');
		one('kick', 'Kick', 'kickChannel', 'Signed-in channel');
		one('youtube', 'YouTube', null, '');
		return wrap;
	}

	function renderMilestones(host, g) {
		const list = g.milestones || [];
		const key = JSON.stringify([g.id, list]);
		if (host.contains(document.activeElement) || host.dataset.key === key) return;
		host.dataset.key = key;
		host.replaceChildren(...list.map((m, i) => {
			const d = document.createElement('div');
			d.className = 'go-m';
			d.innerHTML = `<input type="number" min="0" step="any" placeholder="Amount" value="${esc(m.at)}" aria-label="Milestone amount"><input type="text" maxlength="60" spellcheck="false" placeholder="Label (optional)" value="${esc(m.label)}" aria-label="Milestone label"><button type="button" class="small ghost" aria-label="Remove milestone">✕</button>`;
			const [at, lab] = d.querySelectorAll('input');
			const put = () => {
				const ms = list.map(x => ({ ...x }));
				ms[i] = { at: Math.max(0, +at.value || 0), label: lab.value };
				host.dataset.key = '';
				change({ milestones: ms.filter(x => x.at > 0) });
			};
			at.onchange = put;
			lab.onchange = put;
			d.querySelector('button').onclick = () => { host.dataset.key = ''; change({ milestones: list.filter((_, j) => j !== i) }); };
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
				host.dataset.key = '';
				change({ milestones: [...list, { at: +at.toFixed(2), label: '' }] });
			};
			host.append(b);
		}
	}

	function splitBg(g, s) {
		const parts = [['twitch', g.twitchC], ['kick', g.kickC], ['youtube', g.youtubeC], ['manual', g.manualC]]
			.map(([k, c]) => [Math.max(0, s[k] || 0), c]).filter(([v]) => v > 0);
		const sum = parts.reduce((a, [v]) => a + v, 0);
		if (!sum) return g.twitchC;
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
		if (!data?.goals) return;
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
				const key = el._key, type = el._type;
				if (!key) continue;
				el.hidden = el._show ? !el._show(g) : false;
				const v = g[key];
				if (type === 'toggle') el.querySelector('input').checked = !!v;
				else if (type === 'seg') for (const b of el.querySelectorAll('.seg button')) b.classList.toggle('on', String(v) === b.dataset.v);
				else if (type === 'range') { const r = el.querySelector('input'); if (document.activeElement !== r) { r.value = v ?? el._o.min; r._paint?.(); } }
				else if (type === 'color') { const c = el.querySelector('input'); if (document.activeElement !== c) c.value = v || '#ffffff'; }
				else if (type === 'text' || type === 'font' || type === 'num') { const t = el.querySelector('input'); if (document.activeElement !== t) t.value = v ?? ''; }
				else if (type === 'milestones') renderMilestones(el.querySelector('.go-ms'), g);
				else if (type === 'sound') {
					const own = !!stateOf(g.id).ownSound;
					for (const b of el.querySelectorAll('.go-snd button')) {
						b.classList.toggle('on', b.dataset.v === '*' ? own : b.dataset.v === g.sound);
						if (b.dataset.v === '*') b.textContent = own ? 'Replace…' : 'Custom…';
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
						set.classList.toggle('off', !data[pf]);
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
			let head = null, any = false;
			const close = () => { if (head) head.hidden = !any; };
			for (const el of pane.children) {
				if (el._type === 'group') { close(); head = el; any = false; } else if (!el.hidden) any = true;
			}
			close();
		}
		const idx = data.goals.findIndex(x => x.id === g.id);
		$('#goUp').disabled = idx <= 0;
		$('#goDown').disabled = idx < 0 || idx >= data.goals.length - 1;
		renderNow();
	}

	function renderNow() {
		const g = goal();
		if (!g) return;
		const s = stateOf(g.id);
		$('#goNow').textContent = s.shown ? s.shown + (s.laps > 0 ? ` ×${s.laps}` : '') : '';
		const parts = [];
		for (const [k, n] of [['twitch', 'Twitch'], ['kick', 'Kick'], ['youtube', 'YouTube'], ['manual', 'Manual']])
			if (Math.abs(s[k] || 0) > 1e-9) parts.push(`${n} ${fmtNum(g, s[k])}`);
		if (s.lastName) parts.push(`Last: ${s.lastName} (${fmtNum(g, s.lastAmount)})`);
		$('#goSplit').textContent = parts.join('  ·  ');
		$('#goMinus').title = `Subtract ${fmtNum(g, g.step)}`;
		$('#goPlus').title = `Add ${fmtNum(g, g.step)}`;
	}

	function fmtNum(g, v) {
		const dec = g.decimals >= 0 ? g.decimals : g.format === 1 ? (Math.abs(v - Math.round(v)) < 0.005 ? 0 : 2) : (Math.abs(v - Math.round(v)) < 0.05 ? 0 : 1);
		return (v < 0 ? '-' : '') + (g.prefix || '') + Math.abs(v).toLocaleString(undefined, { minimumFractionDigits: dec, maximumFractionDigits: dec }) + (g.suffix || '');
	}

	function select(id) {
		sel = id;
		try { localStorage.setItem('goalsSel', id); } catch { /* no storage */ }
		render();
		schedulePreview(0);
	}

	let prevTimer = null, prevBusy = false, prevUrl = null;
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
		} catch { /* OBS closed */ }
		prevBusy = false;
		schedulePreview();
	}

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
		} catch { /* OBS closed */ }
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
					tab = 'goal';
					select(j.id);
					toast('Goal created. Add a Sintools Goal source to show it in OBS.');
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
			const v = prompt(`Set "${g.name}" progress to:`, String(+(s.total || 0).toFixed(2)));
			if (v === null) return;
			const n = parseFloat(v.replace(',', '.'));
			if (isFinite(n)) act('set', n);
		};
		$('#goReset').onclick = () => { const g = goal(); if (g && confirm(`Reset "${g.name}" progress to 0?`)) act('reset'); };
		$('#goTest').onclick = () => act('test');
		$('#goParty').onclick = () => act('celebrate', 0, 'Celebration triggered.');
		$('#goDup').onclick = async () => {
			const g = goal();
			if (!g) return;
			if (!(await act('dup'))) return;
			await poll();
			const last = data.goals[data.goals.length - 1];
			if (last) select(last.id);
			toast('Goal duplicated.');
		};
		$('#goDel').onclick = async () => {
			const g = goal();
			if (!g || !confirm(`Delete "${g.name}" and its progress?`)) return;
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
			if (f.size > 24 * 1024 * 1024) { toast('Audio file must be under 24 MB.', true); return; }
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
	setInterval(() => { if (shown()) poll(); }, 1500);
	schedulePreview(300);
})();
