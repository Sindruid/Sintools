// Alerts > Tips & Donations tab (src/tips/tips.hpp).
'use strict';

(() => {
	const KEY = new URLSearchParams(location.search).get('k') || '';
	const $ = (s, root = document) => root.querySelector(s);
	const esc = s => String(s ?? '').replace(/[&<>"']/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' })[c]);
	const box = $('#tipSvcs');
	if (!box) return;

	const SVCS = [
		{ id: 'streamlabs', name: 'Streamlabs', type: 'token', ph: 'Socket API token',
		  what: 'Tips & charity',
		  how: 'Settings → API Settings → API Tokens → <b>Socket API Token</b>.' },
		{ id: 'streamelements', name: 'StreamElements', type: 'token', ph: 'JWT token',
		  what: 'Tips',
		  how: 'Profile → Channel → <b>JWT Token</b>.' },
		{ id: 'kofi', name: 'Ko-fi', type: 'hook',
		  what: 'Donations, memberships & shop',
		  how: 'More → API → Webhooks → paste URL and save.' },
		{ id: 'throne', name: 'Throne', type: 'hook',
		  what: 'Wishlist gifts',
		  how: 'Settings → Webhooks → paste URL.' },
		{ id: 'fourthwall', name: 'Fourthwall', type: 'hook',
		  what: 'Shop donations',
		  how: 'Settings → For developers → Webhooks → paste URL (<b>Donation</b>).' },
		{ id: 'bmc', name: 'Buy Me a Coffee', type: 'hook',
		  what: 'Coffees & memberships',
		  how: 'Webhooks → paste URL and enable <b>Donation created</b>.' },
		{ id: 'extralife', name: 'Extra Life', type: 'participant', ph: 'Participant ID or page URL',
		  what: 'Charity donations',
		  how: 'Paste your participant ID or Extra Life fundraising page URL.' },
	];

	let data = null;
	let busy = 0, chain = Promise.resolve();
	const drafts = {};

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

	function send(patch) {
		saved('busy', 'Saving…');
		busy++;
		chain = chain.then(async () => {
			try {
				const j = await api('tips', { method: 'POST', body: patch });
				if (busy === 1) data = j.tips;
				saved('ok', 'Saved');
			} catch (e) {
				saved('err', e.status ? 'Not saved' : "Can't reach OBS");
			} finally {
				busy--;
				render();
			}
		});
		return chain;
	}

	const STATE_TEXT = {
		off: 'Off', connecting: 'Connecting…', connected: 'Connected', waiting: 'Listening', error: 'Error',
	};

	function build() {
		box.replaceChildren(...SVCS.map(s => {
			const el = document.createElement('div');
			el.className = 'tip-svc';
			el.dataset.svc = s.id;
			el.innerHTML = `
				<div class="set">
					<div class="set-name">${esc(s.name)}<span class="tip-state"></span></div>
					<div class="set-hint">${esc(s.what)}</div>
					<div class="ctl">
						<button type="button" class="small" data-t="test">Test</button>
						<label class="toggle"><input type="checkbox" data-t="on" aria-label="Enable ${esc(s.name)}"><span class="toggle-track"></span></label>
					</div>
				</div>
				<div class="tip-more">
					<div class="set-hint">${s.how}</div>
					${s.type === 'token' ? `
					<div class="tip-row">
						<input type="password" data-t="token" autocomplete="off" spellcheck="false" placeholder="${esc(s.ph)}" aria-label="${esc(s.ph)}">
						<button type="button" class="small primary" data-t="save">Save</button>
						<button type="button" class="small ghost" data-t="forget" hidden>Remove</button>
					</div>` : ''}
					${s.type === 'participant' ? `
					<div class="tip-row">
						<input type="text" data-t="participant" autocomplete="off" spellcheck="false" placeholder="${esc(s.ph)}" aria-label="${esc(s.ph)}">
						<button type="button" class="small primary" data-t="save">Save</button>
					</div>` : ''}
					${s.type === 'hook' ? `
					<div class="tip-row">
						<input type="text" class="tip-url" data-t="url" readonly spellcheck="false" aria-label="${esc(s.name)} webhook URL">
						<button type="button" class="small" data-t="copy">Copy</button>
					</div>` : ''}
					${s.id === 'kofi' ? `
					<div class="set-hint">Optional: Ko-fi <b>Verification Token</b> (same page). Rejects webhooks not sent by Ko-fi.</div>
					<div class="tip-row">
						<input type="password" data-t="verify" autocomplete="off" spellcheck="false" placeholder="Verification token" aria-label="Ko-fi verification token">
						<button type="button" class="small" data-t="saveVerify">Save</button>
						<button type="button" class="small ghost" data-t="forgetVerify" hidden>Remove</button>
					</div>` : ''}
					<div class="tip-err" data-t="err" hidden></div>
				</div>`;
			const q = t => el.querySelector(`[data-t="${t}"]`);
			q('on').onchange = e => send({ [s.id]: { on: e.target.checked } });
			const save = () => {
				const inp = q('token') || q('participant');
				const v = inp.value.trim();
				if (s.type === 'token' && !v) return;
				drafts[s.id] = undefined;
				const payload = s.type === 'token' ? { token: v, on: true } : { participant: v, ...(v ? { on: true } : {}) };
				send({ [s.id]: payload }).then(() => { if (s.type === 'token') inp.value = ''; });
			};
			q('save') && (q('save').onclick = save);
			for (const t of ['token', 'participant']) {
				const inp = q(t);
				if (!inp) continue;
				inp.oninput = () => { drafts[s.id] = inp.value; };
				inp.onkeydown = e => { if (e.key === 'Enter') save(); };
			}
			q('forget') && (q('forget').onclick = () => {
				if (confirm(`Remove saved ${s.name} token?`)) send({ [s.id]: { token: '-', on: false } });
			});
			q('url') && (q('url').onfocus = () => q('url').select());
			q('copy') && (q('copy').onclick = async () => {
				const url = q('url').value;
				if (!url) return;
				try { await navigator.clipboard.writeText(url); toast('Webhook URL copied.'); }
				catch { q('url').select(); toast('Selected — press Ctrl+C.', true); }
			});
			const saveVerify = () => {
				const v = q('verify').value.trim();
				if (v) send({ kofi: { verify: v } }).then(() => { q('verify').value = ''; });
			};
			q('saveVerify') && (q('saveVerify').onclick = saveVerify);
			q('verify') && (q('verify').onkeydown = e => { if (e.key === 'Enter') saveVerify(); });
			q('forgetVerify') && (q('forgetVerify').onclick = () => {
				if (confirm('Remove saved Ko-fi verification token?')) send({ kofi: { verify: '-' } });
			});
			q('test').onclick = async () => {
				try {
					await api('tips/do', { method: 'POST', query: { what: 'test', service: s.id } });
					toast(`Sent test ${s.name} tip.`);
				} catch (e) { toast(e.status ? 'Test failed.' : "Can't reach OBS", true); }
			};
			return el;
		}));
		const nu = $('#tipNewUrl');
		if (nu) nu.onclick = async () => {
			if (!confirm('Regenerate webhook URLs? Existing URLs will stop working.')) return;
			try { data = (await api('tips/do', { method: 'POST', query: { what: 'newurl' } })).tips; render(); toast('Webhook URLs regenerated. Paste the new ones into each service.'); }
			catch (e) { toast(e.status ? 'Failed to regenerate URLs.' : "Can't reach OBS", true); }
		};
	}

	function render() {
		if (!data) return;
		const S = data.services || {};
		let anyHook = false;
		for (const s of SVCS) {
			const el = box.querySelector(`[data-svc="${s.id}"]`), v = S[s.id] || {};
			if (!el) continue;
			const q = t => el.querySelector(`[data-t="${t}"]`);
			el.classList.toggle('off', !v.on);
			q('on').checked = !!v.on;
			const st = el.querySelector('.tip-state');
			const missing = v.on && ((s.type === 'token' && !v.set) || (s.type === 'participant' && !v.participant));
			const state = !v.on || missing ? 'off' : (v.state === 'off' ? 'connecting' : v.state);
			st.className = 'tip-state ' + state;
			st.textContent = missing ? (s.type === 'token' ? 'Token required' : 'ID required') : STATE_TEXT[state] || '';
			q('test').hidden = !v.on;
			q('err').textContent = v.on ? v.error || '' : '';
			q('err').hidden = !q('err').textContent;
			if (q('token')) {
				q('token').placeholder = v.set ? 'Saved — paste new token to replace' : s.ph;
				q('forget').hidden = !v.set;
			}
			if (q('participant') && document.activeElement !== q('participant') && drafts[s.id] === undefined)
				q('participant').value = v.participant || '';
			if (q('url')) {
				q('url').value = v.url || '';
				anyHook = anyHook || !!v.url;
			}
			if (q('verify')) {
				q('verify').placeholder = v.verifySet ? 'Saved — paste new token to replace' : 'Verification token';
				q('forgetVerify').hidden = !v.verifySet;
			}
		}
		const nu = $('#tipNewUrl');
		if (nu) nu.hidden = !anyHook;
	}

	async function refresh() {
		if (busy) return;
		try {
			const j = await api('tips');
			if (!busy) {
				data = j.tips;
				render();
			}
		} catch { /* OBS closed */ }
	}

	build();
	refresh();
	setInterval(() => {
		if (document.visibilityState === 'visible' && box.offsetParent) refresh();
	}, 4000);
})();
