// The settings page's "Uninstall Sintools" dialog. The plugin (src/core/updater.cpp) does the
// work with the uninstaller Windows' "Installed apps" runs: Windows asks for permission, OBS closes,
// the uninstaller removes Sintools (and its files, if asked) and OBS opens again without it.
// A copy installed by hand can't do that: the dialog says which folder to delete instead.
//
// A [data-uninstall] link or button on the page opens it (so does window.SINTOOLS_UNINSTALL()).
// It uses update.js's dialog styles (upd-*).
'use strict';

(() => {
	const KEY = new URLSearchParams(location.search).get('k') || '';
	if (!KEY) return;
	const API = '/settings/api/self-update';
	const NAME = 'Sintools';
	const OPTIONS = [
		{
			id: 'files',
			label: 'Also delete its saved settings',
			hint: 'The Twitch and Kick sign-in, Chat+\'s settings, Stream Info\'s recent titles, and Multistream\'s destinations and stream keys.',
		},
	];
	const STEPS = [
		['permission', 'Windows asks for permission'],
		['closing', 'OBS closes'],
		['removing', `${NAME} is removed and OBS opens again without it`],
	];

	let st = null;        // the plugin's last answer
	let open = false;
	let mine = false;     // this page started an uninstall
	let gone = 0;         // when OBS stopped answering, after it began closing for us
	let starting = false;
	let startError = '';
	let timer = null;
	const picked = { files: false };

	const busy = (p) => p === 'permission' || p === 'cleaning' || p === 'closing';

	async function call(params = {}, init = {}) {
		const q = new URLSearchParams({ ...params, k: KEY });
		const r = await fetch(`${API}?${q}`, { cache: 'no-store', ...init });
		let body = {};
		try { body = await r.json(); } catch { /* not json */ }
		if (!r.ok) throw Object.assign(new Error(body.error || r.statusText || 'error'), { status: r.status });
		return body;
	}

	async function poll() {
		clearTimeout(timer);
		if (!open && !mine) return;
		try {
			st = await call();
			gone = 0;
			if (busy(st.u_phase)) mine = true;
		} catch {
			// OBS closed for the uninstaller (or it can't be reached)
			if (mine && st && (st.u_phase === 'closing' || st.u_phase === 'cleaning')) gone = gone || Date.now();
		}
		render();
		if (gone) return;   // (nothing answers any more: the uninstaller has it from here)
		timer = setTimeout(poll, mine ? 500 : 2000);
	}

	function el(tag, props = {}, ...kids) {
		const n = document.createElement(tag);
		for (const [k, v] of Object.entries(props)) {
			if (v == null || v === false) continue;
			if (k === 'class') n.className = v;
			else if (k === 'text') n.textContent = v;
			else if (k.startsWith('on')) n.addEventListener(k.slice(2), v);
			else if (k === 'checked') n.checked = !!v;
			else n.setAttribute(k, v === true ? '' : v);
		}
		for (const c of kids.flat()) if (c != null && c !== false) n.append(c instanceof Node ? c : document.createTextNode(String(c)));
		return n;
	}

	let overlay = null;
	function mount() {
		if (overlay) return;
		document.head.append(el('style', { text: CSS }));
		overlay = el('div', { class: 'upd-overlay uni-overlay', hidden: true, role: 'dialog', 'aria-modal': 'true', 'aria-labelledby': 'uniTitle' });
		overlay.addEventListener('click', (e) => { if (e.target === overlay && !locked()) hide(); });
		document.addEventListener('keydown', (e) => { if (e.key === 'Escape' && open && !locked()) { e.stopPropagation(); hide(); } }, true);
		document.body.append(overlay);
	}

	const locked = () => starting || gone || (st && busy(st.u_phase));

	function show() {
		mount();
		open = true;
		overlay.hidden = false;
		lastSig = '';
		render();
		poll();
	}
	function hide() {
		open = false;
		overlay.hidden = true;
		startError = '';
		if (st && st.u_phase === 'error') call({ do: 'dismiss' }, { method: 'POST' }).catch(() => {});
		mine = false;
	}

	async function start() {
		if (starting) return;
		starting = true;
		startError = '';
		render();
		try {
			mine = true;
			await call({ do: 'uninstall', files: picked.files ? '1' : '0' }, { method: 'POST' });
		} catch (e) {
			mine = false;
			startError = e.message || String(e);
		}
		starting = false;
		poll();
	}

	async function openFolder() {
		try { await call({ do: 'open_folder' }, { method: 'POST' }); } catch (e) { startError = e.message || String(e); render(); }
	}

	let lastSig = '';
	function render() {
		if (!open || !overlay) return;
		const s = st || {};
		const sig = JSON.stringify([s.u_phase, s.u_error, s.u_hint, s.u_blocked, s.manual, s.folder, !!gone, starting, startError, picked, mine]);
		if (sig === lastSig) return;
		lastSig = sig;
		const dlg = el('div', { class: 'upd-dialog uni-dialog' });

		if (gone) {
			dlg.append(
				el('h2', { id: 'uniTitle', text: `Uninstalling ${NAME}` }),
				steps(2),
				el('p', { class: 'upd-sub uni-done', text: `OBS closed and ${NAME} is being removed. OBS opens again by itself in a few seconds. You can close this page.` }),
			);
		} else if (mine && busy(s.u_phase)) {
			const at = s.u_phase === 'permission' ? 0 : s.u_phase === 'cleaning' ? 1 : 2;
			dlg.append(el('h2', { id: 'uniTitle', text: `Uninstalling ${NAME}` }), steps(at, s));
		} else if (s.u_phase === 'error' || startError) {
			dlg.append(
				el('h2', { id: 'uniTitle', text: `${NAME} wasn't uninstalled` }),
				el('p', { class: 'upd-sub', text: startError || s.u_error || 'Something went wrong.' }),
				el('div', { class: 'upd-actions' },
					el('button', { type: 'button', text: 'Close', onclick: hide }),
					s.manual ? null : el('button', { type: 'button', class: 'uni-danger', text: 'Try again', disabled: !!s.u_blocked || starting, onclick: () => { startError = ''; call({ do: 'dismiss' }, { method: 'POST' }).catch(() => {}).then(start); } })),
			);
		} else if (s.manual) {
			dlg.append(
				el('h2', { id: 'uniTitle', text: `Uninstall ${NAME}` }),
				el('p', { class: 'upd-sub', text: `This copy of ${NAME} was installed by hand, so remove it by hand:` }),
				el('ol', { class: 'upd-list uni-howto' },
					el('li', { text: 'Close OBS (File, then Exit).' }),
					el('li', {}, 'Delete this folder: ', el('code', { text: s.folder || '' })),
					el('li', {}, 'To remove its saved files too, delete ', el('code', { text: s.config_folder || '' }), '.')),
				el('div', { class: 'upd-actions' },
					el('button', { type: 'button', text: 'Close', onclick: hide }),
					el('button', { type: 'button', class: 'primary', text: 'Open the folder', onclick: openFolder })),
			);
		} else if (!st) {
			dlg.append(el('h2', { id: 'uniTitle', text: `Uninstall ${NAME}` }), el('p', { class: 'upd-sub', text: 'Asking OBS…' }),
				el('div', { class: 'upd-actions' }, el('button', { type: 'button', text: 'Cancel', onclick: hide })));
		} else {
			const why = s.u_blocked || '';
			dlg.append(
				el('h2', { id: 'uniTitle', text: `Uninstall ${NAME}?` }),
				el('p', { class: 'upd-sub', text: `OBS closes, ${NAME} is removed, and OBS opens again by itself, without it. Windows asks for permission first: click Yes.` }),
				el('div', { class: 'uni-options' }, OPTIONS.map((o) => el('label', { class: 'uni-option' },
					el('input', { type: 'checkbox', checked: picked[o.id], onchange: (e) => { picked[o.id] = e.target.checked; } }),
					el('span', {}, el('span', { class: 'uni-label', text: o.label }), el('span', { class: 'uni-hint', text: o.hint }))))),
			);
			if (why) dlg.append(el('div', { class: 'upd-note warn', text: why }));
			dlg.append(el('div', { class: 'upd-actions' },
				el('button', { type: 'button', text: 'Cancel', onclick: hide }),
				el('button', { type: 'button', class: 'uni-danger', text: starting ? 'Starting…' : 'Uninstall and restart OBS', disabled: !!why || starting, onclick: start })));
		}
		overlay.replaceChildren(dlg);
	}

	// the steps, with STEPS[now] under way
	function steps(now, s = {}) {
		return el('ol', { class: 'upd-steps' }, STEPS.map(([id, text], i) => {
			const li = el('li', { class: i < now ? 'done' : i === now ? 'now' : '' }, el('span', { class: 'upd-mark' }), el('span', { class: 'upd-step', text }));
			if (i === now && id === 'permission') li.append(el('div', { class: 'upd-detail muted', text: 'Click Yes in the Windows prompt. Not seeing it? Look for a flashing shield in the taskbar.' }));
			if (i === now && id === 'closing') li.append(el('div', { class: 'upd-detail muted', text: s.u_hint || 'OBS saves your scenes and closes.' }));
			return li;
		}));
	}

	const CSS = `
.uni-overlay { z-index: 205; }
.uni-options { display: grid; gap: 10px; margin: 14px 0 2px; }
.uni-option { display: grid; grid-template-columns: 18px 1fr; gap: 10px; align-items: start; cursor: pointer; font-size: 13.5px; }
.uni-option input { margin: 2px 0 0; width: 16px; height: 16px; accent-color: var(--accent, #e24b1a); }
.uni-label { display: block; font-weight: 600; }
.uni-hint { display: block; color: var(--muted); font-size: 12.5px; margin-top: 2px; }
.uni-howto { margin: 4px 0 0; }
.uni-howto li { margin: 6px 0; }
.uni-howto code { font-size: 12px; overflow-wrap: anywhere; color: var(--text); }
.uni-done { margin-top: 12px; }
button.uni-danger { background: var(--danger, #ef6b6b); border-color: var(--danger, #ef6b6b); color: #fff; font-weight: 600; }
button.uni-danger:hover { filter: brightness(1.08); background: var(--danger, #ef6b6b); border-color: var(--danger, #ef6b6b); }
`;

	window.SINTOOLS_UNINSTALL = show;
	// (and any [data-uninstall] link or button on the page)
	document.addEventListener('click', (e) => {
		if (!e.target.closest?.('[data-uninstall]')) return;
		e.preventDefault();
		show();
	});
})();
