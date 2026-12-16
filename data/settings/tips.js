// The settings page's Alerts › Tips and donations tab (src/tips/tips.hpp is the plugin's side):
//   GET  /settings/api/tips                       the services, how each is doing, the webhook addresses
//   POST /settings/api/tips                       {"streamlabs": {"on": true, "token": "..."}, "kofi": {"verify": "..."}, ...}
//   POST /settings/api/tips/do?what=test&service= a made-up tip from that service (alerts and the Activity dock)
//   POST /settings/api/tips/do?what=newurl        new webhook addresses (the old ones stop working)
// A saved token is never sent back to the page: it only says one is set.
'use strict';

(() => {
	const KEY = new URLSearchParams(location.search).get('k') || '';
	const $ = (s, root = document) => root.querySelector(s);
	const esc = s => String(s ?? '').replace(/[&<>"']/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' })[c]);
	const box = $('#tipSvcs');
	if (!box) return;

	// how each service is set up: token (pasted), participant (Extra Life) or hook (a webhook address)
	const SVCS = [
		{ id: 'streamlabs', name: 'Streamlabs', type: 'token', ph: 'Socket API token',
		  what: 'Tips and Streamlabs Charity donations.',
		  how: 'On streamlabs.com: Settings → API Settings → API Tokens. Copy <b>Your Socket API Token</b>.' },
		{ id: 'streamelements', name: 'StreamElements', type: 'token', ph: 'JWT token',
		  what: 'Tips.',
		  how: 'On streamelements.com: your avatar (top right) → your channel → <b>JWT Token</b>.' },
		{ id: 'extralife', name: 'Extra Life', type: 'participant', ph: 'Participant ID or page link',
		  what: 'Donations to your fundraiser, as Charity alerts.',
		  how: 'Your participant ID, or the link to your Extra Life page. No sign-in needed.' },
		{ id: 'kofi', name: 'Ko-fi', type: 'hook',
		  what: 'Donations, memberships, shop orders and commissions.',
		  how: 'On ko-fi.com: More → API → Webhooks. Paste this as the Webhook URL, press Update, then <b>Send Single Donation Test</b>.' },
		{ id: 'bmc', name: 'Buy Me a Coffee', type: 'hook',
		  what: 'Coffees and new memberships.',
		  how: "In Buy Me a Coffee's webhook settings, add this address and tick <b>Donation created</b>." },
		{ id: 'fourthwall', name: 'Fourthwall', type: 'hook',
		  what: 'Donations on your shop.',
		  how: 'In Fourthwall: Settings → For developers → Webhooks. Add this address and pick <b>Donation</b>.' },
		{ id: 'throne', name: 'Throne', type: 'hook',
		  what: 'Wishlist gifts.',
		  how: "In Throne's settings, add this webhook address." },
	];

	let data = null;     // the plugin's last answer: {services: {...}}
	let chain = Promise.resolve();
	const drafts = {};   // what's typed and not saved yet, per service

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

	function saved(kind, text) {
		const s = $('#saved');
		if (!s) return;
		s.className = 'saved ' + kind;
		s.textContent = text;
		if (kind === 'ok') setTimeout(() => s.classList.add('fade'), 1600);
	}

	function toast(text, err = false) {
		const t = $('#toast');
		if (!t) return;
		t.textContent = text;
		t.className = 'toast' + (err ? ' err' : '');
		t.hidden = false;
		setTimeout(() => { t.classList.add('out'); setTimeout(() => { t.hidden = true; }, 400); }, 3200);
	}

	// one change at a time, in order
	function send(patch) {
		saved('busy', 'Saving…');
		chain = chain.then(async () => {
			try {
				const j = await api('tips', { method: 'POST', body: patch });
				data = j.tips;
				saved('ok', 'Saved');
			} catch (e) {
				saved('err', e.status ? 'Not saved' : "Can't reach OBS");
			}
			render();
		});
		return chain;
	}

	const STATE_TEXT = {
		off: 'Off', connecting: 'Connecting…', connected: 'Connected', waiting: 'Listening', error: 'Not working',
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
						<label class="toggle"><input type="checkbox" data-t="on" aria-label="${esc(s.name)} tips"><span class="toggle-track"></span></label>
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
						<input type="text" class="tip-url" data-t="url" readonly spellcheck="false" aria-label="${esc(s.name)} webhook address">
						<button type="button" class="small" data-t="copy">Copy</button>
					</div>` : ''}
					${s.id === 'kofi' ? `
					<div class="set-hint">Optional: Ko-fi's <b>Verification Token</b> (same page), so only Ko-fi can send tips here.</div>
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
				send({ [s.id]: s.type === 'token' ? { token: v, on: true } : { participant: v, on: true } }).then(() => { if (s.type === 'token') inp.value = ''; });
			};
			q('save') && (q('save').onclick = save);
			for (const t of ['token', 'participant']) {
				const inp = q(t);
				if (!inp) continue;
				inp.oninput = () => { drafts[s.id] = inp.value; };
				inp.onkeydown = e => { if (e.key === 'Enter') save(); };
			}
			q('forget') && (q('forget').onclick = () => {
				if (confirm(`Remove the saved ${s.name} token from this PC?`)) send({ [s.id]: { token: '-', on: false } });
			});
			q('url') && (q('url').onfocus = () => q('url').select());
			q('copy') && (q('copy').onclick = async () => {
				try { await navigator.clipboard.writeText(q('url').value); toast(`Copied. Paste it into ${s.name}.`); }
				catch { q('url').select(); toast("Couldn't copy. It's selected: press Ctrl+C.", true); }
			});
			q('saveVerify') && (q('saveVerify').onclick = () => {
				const v = q('verify').value.trim();
				if (v) send({ kofi: { verify: v } }).then(() => { q('verify').value = ''; });
			});
			q('forgetVerify') && (q('forgetVerify').onclick = () => send({ kofi: { verify: '-' } }));
			q('test').onclick = async () => {
				try {
					await api('tips/do', { method: 'POST', query: { what: 'test', service: s.id } });
					toast(`A test ${s.name} tip went to your alerts.`);
				} catch (e) { toast(e.status ? "Couldn't send a test." : "Can't reach OBS", true); }
			};
			return el;
		}));
		const nu = $('#tipNewUrl');
		if (nu) nu.onclick = async () => {
			if (!confirm('Make new addresses? The old ones stop working.')) return;
			try { data = (await api('tips/do', { method: 'POST', query: { what: 'newurl' } })).tips; render(); toast('New addresses made. Paste them into each site again.'); }
			catch (e) { toast(e.status ? "Couldn't make new addresses." : "Can't reach OBS", true); }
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
			const state = v.on ? (v.state === 'off' ? 'connecting' : v.state) : 'off';
			st.className = 'tip-state ' + state;
			st.textContent = v.on && s.type === 'token' && !v.set ? 'Needs a token' : STATE_TEXT[state] || '';
			q('test').hidden = !v.on;
			q('err').textContent = v.on ? v.error || '' : '';
			q('err').hidden = !q('err').textContent;
			if (q('token')) {
				q('token').placeholder = v.set ? 'Saved. Paste a new one to replace it' : s.ph;
				q('forget').hidden = !v.set;
			}
			if (q('participant') && document.activeElement !== q('participant') && drafts[s.id] === undefined)
				q('participant').value = v.participant || '';
			if (q('url')) {
				q('url').value = v.url || '';
				anyHook = anyHook || !!v.url;
			}
			if (q('verify')) {
				q('verify').placeholder = v.verifySet ? 'Saved. Paste a new one to replace it' : 'Verification token';
				q('forgetVerify').hidden = !v.verifySet;
			}
		}
		const nu = $('#tipNewUrl');
		if (nu) nu.hidden = !anyHook;
	}

	async function refresh() {
		try {
			data = (await api('tips')).tips;
			render();
		} catch { /* settings.js says when OBS is gone */ }
	}

	build();
	refresh();
	// how each service is doing, while the tab is in view
	setInterval(() => {
		if (document.visibilityState === 'visible' && box.offsetParent) refresh();
	}, 4000);
})();
