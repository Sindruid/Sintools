// Alerts > Sound > Text-to-Speech: the AI voices (src/tts/tts.hpp). Each engine is a card that says how
// big it is and how fast it speaks before anything is downloaded, with a preview of every voice; one
// click downloads it, and its voices join TTS Voice. The Japanese accent is a preset for all of them.
'use strict';

(() => {
	const KEY = new URLSearchParams(location.search).get('k') || '';
	const $ = (s, root = document) => root.querySelector(s);
	const esc = s => String(s ?? '').replace(/[&<>"']/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' })[c]);
	const box = $('#ttsEngines');
	if (!box) return;

	let data = null, timer = null, gone = false;
	const wasBusy = new Set();

	async function api(path, { method = 'GET', query = {} } = {}) {
		const q = new URLSearchParams({ ...query, k: KEY });
		const r = await fetch(`/settings/api/tts${path}?${q}`, { method, cache: 'no-store' });
		let j = {};
		try { j = await r.json(); } catch { /* not json */ }
		if (!r.ok) throw Object.assign(new Error(j.error || r.statusText || 'error'), { status: r.status });
		return j;
	}
	const url = (path, query = {}) => `/settings/api/tts${path}?${new URLSearchParams({ ...query, k: KEY })}`;

	function toast(text, err = false) {
		const t = $('#toast');
		if (!t) return;
		t.textContent = text;
		t.className = 'toast' + (err ? ' err' : '');
		t.hidden = false;
		clearTimeout(toast.t);
		toast.t = setTimeout(() => { t.classList.add('out'); setTimeout(() => { t.hidden = true; }, 400); }, 3200);
	}

	// ------------------------------------------------------------ playing previews

	const player = new Audio();
	let playingBtn = null;
	function stopPlaying() {
		player.pause();
		playingBtn?.classList.remove('playing');
		playingBtn = null;
	}
	player.onended = player.onerror = stopPlaying;
	function play(btn, src) {
		const again = playingBtn === btn;
		stopPlaying();
		if (again) return; // a second click stops it
		playingBtn = btn;
		btn?.classList.add('playing');
		player.src = src;
		player.play().catch(stopPlaying);
	}

	// ------------------------------------------------------------ speed and size, in words

	const mb = b => b >= 1e9 ? `${(b / 1e9).toFixed(1)} GB` : `${Math.round(b / 1e6)} MB`;
	function speedWord(x) {
		if (x >= 4) return ['Very fast', 'fast'];
		if (x >= 1.5) return ['Fast', 'fast'];
		if (x >= 0.8) return ['Real-time', 'ok'];
		return ['Slow', 'slow'];
	}
	const times = x => `${x >= 10 ? Math.round(x) : x.toFixed(1)}×`;

	function speedChip(e) {
		const x = e.mySpeed || e.speed;
		const [word, cls] = speedWord(x);
		const where = e.mySpeed ? 'on your PC' : `on ${data.speedRef}`;
		const wait = x >= 4 ? 'speaks instantly' : x >= 1.5 ? 'a short wait before long messages' : x >= 0.8 ? 'about as long to make as to say' : 'long messages take a while';
		return `<span class="chip ${cls}" title="Makes ${times(x)} faster than real time ${esc(where)}: ${wait}."><b>${word}</b> · ${times(x)} real time</span>`;
	}

	// ------------------------------------------------------------ cards

	function card(e) {
		const job = e.job || {};
		const busy = !!job.busy;
		const el = document.createElement('div');
		el.className = 'tts-card' + (e.installed ? ' installed' : '');
		el.dataset.id = e.id;

		const voices = e.voices.map(v => v.preview
			? `<button type="button" class="small tts-voice" data-play="${esc(v.preview)}" title="Play ${esc(v.label)}">${esc(v.label)}</button>` : '').join('');
		const accentLabel = id => data.accents.find(a => a.id === id)?.label || id;
		const accents = Object.entries(e.accentPreviews || {}).map(([a, f]) =>
			`<button type="button" class="small tts-voice accent" data-play="${esc(f)}" title="Play the ${esc(accentLabel(a))} preset">${esc(accentLabel(a))}</button>`).join('');

		let actions;
		if (busy) {
			const pct = job.total ? Math.min(100, job.done / job.total * 100) : 0;
			const label = job.stage === 'Testing speed' ? 'Testing speed on your PC…' : `${mb(job.done)} of ${mb(job.total)}`;
			actions = `<div class="tts-bar"><i style="width:${job.stage === 'Testing speed' ? 100 : pct.toFixed(1)}%"></i><span>${esc(label)}</span></div>
				${job.stage === 'Testing speed' ? '' : '<button type="button" class="small ghost" data-act="cancel">Cancel</button>'}`;
		} else if (e.installed) {
			const using = $('#alerts [data-al="ttsVoice"] select')?.value || '';
			const inUse = using.startsWith(`st:${e.id}:`);
			actions = `<span class="tts-mine">✓ Downloaded${e.mySpeed ? ` · ${times(e.mySpeed)} real time on your PC` : ''}</span><span class="grow"></span>
				${inUse ? '<span class="chip live">In use</span>' : `<button type="button" class="small primary" data-act="use">Use</button>`}
				<button type="button" class="small ghost" data-act="remove">Remove</button>`;
		} else {
			const verb = e.outdated ? 'Update' : 'Download';
			actions = `<button type="button" class="small primary" data-act="install">${verb} (${mb(e.bytes)})</button><span class="grow"></span>`;
		}

		el.innerHTML = `
			<div class="tts-head"><h3>${esc(e.name)}</h3><span class="tts-by">by ${esc(e.by)}</span></div>
			<p class="tts-blurb">${esc(e.blurb)}</p>
			<div class="tts-facts">
				<span class="chip" title="Download size"><b>${mb(e.bytes)}</b> download</span>
				${speedChip(e)}
				<span class="chip">${e.voices.length} voice${e.voices.length === 1 ? '' : 's'}</span>
				${(e.accents || []).length ? '<span class="chip">Japanese accent</span>' : ''}
			</div>
			${e.installed ? '' : `<div class="tts-speedline">Speed measured on ${esc(data.speedRef)}; tested on your PC after the download.</div>`}
			<div class="tts-voices"><span class="tts-voices-label">Listen</span>${voices}${accents}</div>
			<div class="tts-actions">${actions}${job.error ? `<div class="tts-err">${esc(job.error)}</div>` : ''}</div>
			<div class="tts-legal">${esc(e.license)}${e.licenseUrl ? ` · <a href="${esc(e.licenseUrl)}" target="_blank" rel="noopener">licence</a>` : ''}${e.credit ? ` · ${esc(e.credit)}` : ''}</div>`;
		return el;
	}

	function render() {
		if (!data) return;
		const keep = playingBtn?.dataset.play;
		box.replaceChildren(...data.engines.map(card));
		if (keep) { // (the card was redrawn while its preview plays)
			playingBtn = box.querySelector(`[data-play="${CSS.escape(keep)}"]`);
			playingBtn?.classList.add('playing');
		}
		renderAccent();
		if (!data.ready) box.insertAdjacentHTML('afterbegin', '<div class="note warn" style="grid-column:1/-1">This Sintools is missing its voice program (tts\\sintools-tts.exe). Install Sintools again to use AI voices.</div>');
	}

	// ------------------------------------------------------------ the accent preset and the try box

	const voiceSel = () => $('#alerts [data-al="ttsVoice"] select');
	function engineOf(voice) {
		const m = /^st:([^:]+):/.exec(voice || '');
		return m && data?.engines.find(e => e.id === m[1]);
	}

	function renderAccent() {
		const sel = $('#ttsAccent');
		if (!sel || !data) return;
		const ids = data.accents.map(a => a.id).join('\n');
		if (sel.dataset.ids !== ids) {
			sel.dataset.ids = ids;
			sel.replaceChildren(...data.accents.map(a => { const o = document.createElement('option'); o.value = a.id; o.textContent = a.label; return o; }));
		}
		if (document.activeElement !== sel) sel.value = data.accent || '';
		const e = engineOf(voiceSel()?.value);
		const hint = data.accents.find(a => a.id === (data.accent || ''))?.hint || '';
		let why;
		if (!e) why = 'For the AI voices only: pick one in TTS Voice to use it.';
		else if (!(e.accents || []).length) why = `${e.name} has no accent preset; Kokoro and Supertonic do.`;
		else why = hint || 'Plain English.';
		$('#ttsAccentHint').textContent = why;
		$('#ttsAccentRow').classList.toggle('off', !e || !(e.accents || []).length);
	}

	function bind() {
		box.addEventListener('click', async ev => {
			const p = ev.target.closest('[data-play]');
			if (p) return play(p, url('/preview', { f: p.dataset.play }));
			const a = ev.target.closest('[data-act]');
			if (!a) return;
			const id = a.closest('.tts-card').dataset.id, e = data.engines.find(x => x.id === id);
			try {
				if (a.dataset.act === 'install') {
					a.disabled = true;
					await api('/install', { method: 'POST', query: { engine: id } });
					wasBusy.add(id);
				} else if (a.dataset.act === 'cancel') {
					await api('/cancel', { method: 'POST', query: { engine: id } });
				} else if (a.dataset.act === 'remove') {
					if (!confirm(`Remove ${e.name} (${mb(e.bytes)})? You can download it again any time.`)) return;
					await api('/remove', { method: 'POST', query: { engine: id } });
					toast(`${e.name} removed`);
					document.dispatchEvent(new Event('sintools-refresh'));
				} else if (a.dataset.act === 'use') {
					use(e);
				}
			} catch (err) { toast(err.message, true); }
			poll(300);
		});

		$('#ttsAccent')?.addEventListener('change', async ev => {
			try {
				await api('/accent', { method: 'POST', query: { v: ev.target.value } });
				data.accent = ev.target.value;
				renderAccent();
				toast(`Accent: ${ev.target.selectedOptions[0].textContent}`);
			} catch (err) { toast(err.message, true); }
		});

		$('#ttsTryPlay')?.addEventListener('click', async ev => {
			const btn = ev.currentTarget;
			const text = $('#ttsTryText').value.trim();
			if (!text) return;
			const speed = $('#alerts [data-al="ttsSpeed"] input[type=range]')?.value || '1';
			const pitch = $('#alerts [data-al="ttsPitch"] input[type=range]')?.value || '0';
			const noexclaim = $('#alerts [data-al="ttsNoExclaim"] input')?.checked === false ? '0' : '1';
			btn.disabled = true;
			btn.textContent = 'Speaking…';
			try {
				const r = await fetch(url('/say', { voice: voiceSel()?.value || '', text, speed, pitch, noexclaim }), { cache: 'no-store' });
				if (!r.ok) throw new Error((await r.json().catch(() => ({}))).error || 'The voice couldn\'t speak.');
				const blob = await r.blob();
				stopPlaying();
				player.src = URL.createObjectURL(blob);
				await player.play();
			} catch (err) { toast(err.message, true); }
			finally { btn.disabled = false; btn.textContent = 'Play'; }
		});
		$('#ttsTryText')?.addEventListener('keydown', ev => { if (ev.key === 'Enter') $('#ttsTryPlay').click(); });
		voiceSel()?.addEventListener('change', () => setTimeout(render, 0));
	}

	// Sets TTS Voice to the engine's first voice (or keeps a voice of it already chosen).
	function use(e) {
		const sel = voiceSel();
		if (!sel) return;
		const v = e.voices[0];
		if (!sel.querySelector(`option[value="${CSS.escape(v.id)}"]`)) {
			const o = document.createElement('option'); // (the voice list catches up on its next refresh)
			o.value = v.id; o.textContent = v.label;
			sel.append(o);
		}
		sel.value = v.id;
		sel.dispatchEvent(new Event('change', { bubbles: true }));
		toast(`TTS Voice: ${e.name}, ${v.label}. Pick another of its voices in TTS Voice.`);
		document.dispatchEvent(new Event('sintools-refresh'));
		setTimeout(render, 0);
		$('#alerts [data-al="ttsVoice"]')?.scrollIntoView({ behavior: 'smooth', block: 'center' });
	}

	// ------------------------------------------------------------ polling (fast while downloading)

	async function refresh() {
		try {
			data = await api('');
			gone = false;
		} catch { gone = true; return; }
		for (const e of data.engines) {
			if (e.job?.busy) wasBusy.add(e.id);
			else if (wasBusy.has(e.id)) {
				wasBusy.delete(e.id);
				if (e.installed) {
					toast(`${e.name} is ready${e.mySpeed ? ` (${times(e.mySpeed)} real time on your PC)` : ''}. Press Use to hear it in alerts.`);
					document.dispatchEvent(new Event('sintools-refresh')); // its voices join TTS Voice
				}
			}
		}
		render();
	}

	function poll(ms) {
		clearTimeout(timer);
		timer = setTimeout(async () => {
			const shown = !document.hidden && box.offsetParent !== null;
			if (shown || !data) await refresh();
			poll(data?.engines.some(e => e.job?.busy) ? 500 : gone ? 4000 : 10000);
		}, ms);
	}

	function boot() {
		bind();
		poll(0);
		document.addEventListener('visibilitychange', () => { if (!document.hidden) poll(0); });
		// show the voice list's choice as "In use" once settings.js has filled it
		new MutationObserver(() => { if (data) renderAccent(); }).observe(voiceSel() || document.body, { childList: true });
	}

	if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', boot);
	else boot();
})();
