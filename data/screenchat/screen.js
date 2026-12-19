// Screen chat (index.html): Chat+'s chats on the streamer's own screen. Reads Twitch (twitch.js) and
// Kick (kick.js) anonymously, straight from them: no sign-in and no token, nothing from the plugin
// but /config (which chats, Chat+'s hidden users, whether 7TV/BTTV/FFZ emotes show, and the look
// from the settings page's Chat overlays card). /config is asked again every 3 s: the look and the
// hidden users change at once; the page starts over when the chats or the chips changed.
//
// Chat is text anyone can type: every name and message goes into the page as text (textContent,
// append) or an <img> src, never as HTML.
//
// With the moderation link (?mod=<key>, from the settings page: off unless turned on there), a click
// on a message opens Chat+'s viewer card: Delete, timeouts, Warn, Ban, Unban, Pop out. Each is one
// POST /mod to the plugin, with the key in a header; the plugin does it as the signed-in channel
// (the token never comes here) and only on the chats this page shows. ?test=1 pretends.
"use strict";

(() => {
	const Q = new URLSearchParams(location.search);
	const testing = Q.get("test") === "1";
	const MODKEY = Q.get("mod") || "";
	const modding = /^[0-9a-f]{64}$/i.test(MODKEY);
	const chans = { twitch: "", kick: "" }; // the channels shown (their own messages can't be banned)
	const root = document.documentElement;
	const list = document.getElementById("list");

	// The look, from /config; any part of it can be set in the address instead (?look= ?size= ?max=
	// ?fade= ?align= ?commands=), for a second window that differs.
	let look = "", dark = true, max = 12, fade = 0, showCommands = false;
	function applyLook(L) {
		L = { ...(L || {}) };
		for (const k of ["look", "size", "max", "fade", "align", "commands"]) if (Q.has(k)) L[k] = Q.get(k);
		const lk = ["ink", "paper", "bare"].includes(L.look) ? L.look : "ink";
		// (the name colors and emotes already shown were picked for the old chips)
		if (look && lk !== look) { location.reload(); return; }
		look = lk;
		dark = look !== "paper";
		root.classList.remove("ink", "paper", "bare", "left", "right");
		root.classList.add(look, L.align === "right" ? "right" : "left");
		root.style.setProperty("--size", Math.min(64, Math.max(8, +L.size || 18)) + "px");
		max = Math.min(100, Math.max(1, +L.max || 12));
		fade = Math.max(0, +L.fade || 0);
		showCommands = L.commands === true || L.commands === "1";
		while (list.childElementCount > max) list.firstElementChild.remove();
	}

	const BOTS = "nightbot,streamelements,streamlabs,moobot,fossabot,wizebot,sery_bot,soundalerts,botrix,kickbot";
	let hide = new Set(BOTS.split(",")), hidePf = {}; // every platform; { twitch, kick, youtube }: that one only
	let extraOn = true;
	let both = false;

	const svg = s => "data:image/svg+xml," + encodeURIComponent(`<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 16 16">${s}</svg>`);
	const PF_ICON = {
		twitch: svg('<path fill="#a970ff" d="M3 1 1.5 4v10H5v2h2l2-2h3l3-3V1zm10.5 9.3-2 2H8.3l-2 2v-2H4V2.5h9.5z"/><path fill="#a970ff" d="M10 4.5h1.5V9H10zm-3.5 0H8V9H6.5z"/>'),
		kick: svg('<rect width="16" height="16" rx="3" fill="#53fc18"/><path fill="#000" d="M4 3h3v3h1V5h1V3h3v4h-1v1h-1v0h1v1h1v4H9v-2H8v-1H7v3H4z"/>'),
	};

	// Name colors: the user's own, kept readable on the chip (dark on paper, light on the others).
	const colorCache = new Map();
	function nameColor(hex) {
		if (!/^#[0-9a-f]{6}$/i.test(hex || "")) return "";
		let c = colorCache.get(hex);
		if (c !== undefined) return c;
		const n = parseInt(hex.slice(1), 16), r = (n >> 16) / 255, g = (n >> 8 & 255) / 255, b = (n & 255) / 255;
		const mx = Math.max(r, g, b), mn = Math.min(r, g, b), l = (mx + mn) / 2, d = mx - mn;
		let h = 0, s = 0;
		if (d) {
			s = d / (1 - Math.abs(2 * l - 1));
			h = mx === r ? ((g - b) / d) % 6 : mx === g ? (b - r) / d + 2 : (r - g) / d + 4;
		}
		const L = dark ? Math.max(l, .7) : Math.min(l, .36);
		c = `hsl(${Math.round(h * 60 + 360) % 360} ${Math.round(Math.min(s, look === "bare" ? .4 : .8) * 100)}% ${Math.round(L * 100)}%)`;
		colorCache.set(hex, c);
		return c;
	}

	// 7TV, BTTV and FFZ emotes, fetched once per platform when its room id is known (Kick: 7TV only).
	const extra = new Map();
	const extraLoaded = new Set();
	async function loadExtra(roomId, platform) {
		if (!extraOn || extraLoaded.has(platform)) return;
		extraLoaded.add(platform);
		const get = u => fetch(u, { credentials: "omit" }).then(r => r.ok ? r.json() : null).catch(() => null);
		const kick = platform === "kick", id = encodeURIComponent(String(roomId).replace(/^k/, ""));
		const [stvG, stvC, btG, btC, ffz] = await Promise.all([
			get("https://7tv.io/v3/emote-sets/global"),
			get(`https://7tv.io/v3/users/${platform}/` + id),
			kick ? null : get("https://api.betterttv.net/3/cached/emotes/global"),
			kick ? null : get("https://api.betterttv.net/3/cached/users/twitch/" + id),
			kick ? null : get("https://api.betterttv.net/3/cached/frankerfacez/users/twitch/" + id),
		]);
		const https = u => typeof u === "string" && u.startsWith("https://") ? u : "";
		for (const e of Array.isArray(ffz) ? ffz : []) { const u = https(e.images?.["2x"] || e.images?.["1x"]); if (u) extra.set(e.code, u); }
		for (const e of [...(Array.isArray(btG) ? btG : []), ...(btC?.channelEmotes || []), ...(btC?.sharedEmotes || [])])
			if (/^[0-9a-f]+$/i.test(e.id || "")) extra.set(e.code, `https://cdn.betterttv.net/emote/${e.id}/2x`);
		for (const e of [...(stvG?.emotes || []), ...(stvC?.emote_set?.emotes || [])]) {
			const host = e.data?.host?.url;
			if (typeof host === "string" && host.startsWith("//")) extra.set(e.name, `https:${host}/2x.webp`);
		}
	}

	function emote(url, name) {
		const img = document.createElement("img");
		img.className = "e"; img.src = url; img.alt = name; img.decoding = "async";
		return img;
	}

	function build(m) {
		const t = m.tags;
		let text = m.text, action = false;
		if (text.startsWith("\x01ACTION ") && text.endsWith("\x01")) { text = text.slice(8, -1); action = true; }
		const el = document.createElement("div");
		el.className = "m" + (action ? " act" : "");
		el.dataset.id = t.id || "";
		el.dataset.user = t["user-id"] || "";
		el.dataset.platform = m.platform || "twitch";
		el.dataset.login = String(t.login || m.nick || "").toLowerCase();
		el.dataset.name = t["display-name"] || m.nick || "";
		const badges = t.badges || "";
		if (/broadcaster|moderator|vip/.test(badges)) el.classList.add("role");
		if (badges.includes("broadcaster")) el.classList.add("host");
		if (both) {
			const pf = document.createElement("img");
			pf.className = "pf"; pf.src = PF_ICON[m.platform] || PF_ICON.twitch; pf.alt = "";
			el.append(pf);
		}
		const name = document.createElement("span");
		name.className = "n";
		name.textContent = t["display-name"] || m.nick;
		const col = nameColor(t.color);
		if (col && !badges.includes("broadcaster")) name.style.color = col;
		const body = document.createElement("span");
		body.className = "t";
		for (const part of Twitch.twitchEmotes(text, t.emotes, dark ? "dark" : "light")) {
			if (part.emote) { body.append(emote(part.emote, part.name)); continue; }
			if (!extra.size) { body.append(part.text); continue; }
			// swap whole words that are 3rd-party emote codes
			let buf = "";
			for (const w of part.text.split(/( +)/)) {
				const url = extra.get(w);
				if (url) { if (buf) body.append(buf); buf = ""; body.append(emote(url, w)); }
				else buf += w;
			}
			if (buf) body.append(buf);
		}
		el.append(name, body);
		return el;
	}

	function note(text) {
		const el = document.createElement("div");
		el.className = "m note";
		el.textContent = text;
		return el;
	}

	// New messages are batched per frame; the list slides up by the added height in one animation.
	let pending = [], scheduled = false;
	function flush() {
		scheduled = false;
		const added = pending;
		pending = [];
		list.append(...added);
		while (list.childElementCount > max) list.firstElementChild.remove();
		const gap = parseFloat(getComputedStyle(list).rowGap) || 6;
		let d = 0;
		for (const el of added) if (el.isConnected) d += el.offsetHeight + gap;
		d = Math.min(d, 400);
		if (d > 0) list.animate([{ transform: `translateY(${d}px)` }, { transform: "none" }], { duration: 260, easing: "cubic-bezier(.2,.8,.2,1)" });
	}
	function add(el) {
		if (fade > 0) { el.classList.add("fading"); el.style.setProperty("--fade", fade + "s"); }
		pending.push(el);
		if (pending.length > max) pending.shift();
		if (!scheduled) { scheduled = true; requestAnimationFrame(flush); }
	}
	list.addEventListener("animationend", e => { if (e.animationName === "out") e.target.remove(); });

	const removeWhere = pred => { for (const el of [...list.children]) if (pred(el)) el.remove(); };

	function onMessage(m) {
		const platform = m.platform || "twitch";
		if (m.cmd === "PRIVMSG") {
			const who = String(m.nick).toLowerCase();
			if (hide.has(who) || hidePf[platform]?.has(who)) return;
			if (!showCommands && m.text.startsWith("!")) return;
			add(build(m));
		} else if (m.cmd === "ROOMSTATE" && m.tags["room-id"]) {
			loadExtra(m.tags["room-id"], platform);
		} else if (m.cmd === "CLEARMSG") {
			const id = m.tags["target-msg-id"];
			removeWhere(el => el.dataset.id === id);
		} else if (m.cmd === "CLEARCHAT") {
			const uid = m.tags["target-user-id"];
			removeWhere(el => !uid || el.dataset.user === uid);
		}
	}

	// ------------------------------------------------------------ which chats (from the plugin)

	const getConfig = () => fetch("/config", { cache: "no-store" }).then(r => r.ok ? r.json() : null).catch(() => null);
	const chats = c => `${c.twitch || ""}|${c.kick || ""}|${!!c.emotes}|${!!c.kickInfo}`;

	function applyHide(c) {
		const names = s => String(s || "").toLowerCase().split(",").map(x => x.trim().replace(/^@/, "")).filter(Boolean);
		hide = new Set([...BOTS.split(","), ...names(c.hide)]);
		hidePf = { twitch: new Set(names(c.hideTwitch)), kick: new Set(names(c.hideKick)), youtube: new Set(names(c.hideYoutube)) };
	}

	function startTest() {
		both = true;
		const names = [["inkwell", "#1E90FF", "", "twitch"], ["kurobune", "#FF4500", "", "kick"], ["paperlantern", "#9ACD32", "", "twitch"],
			["you", "#B22222", "broadcaster/1", "twitch"], ["mossgarden", "#8A2BE2", "moderator/1", "kick"], ["drywash", "", "", "twitch"]];
		const lines = ["that play was so clean", "Kappa Kappa", "gg", "where do you put this window so it doesn't cover the minimap?",
			"\x01ACTION waves from the back\x01", "first time catching the stream live", "LUL"];
		let i = 0;
		setInterval(() => {
			const [n, c, b, pf] = names[i % names.length], text = lines[i % lines.length];
			const em = text.startsWith("Kappa") ? "25:0-4,6-10" : text === "LUL" ? "425618:0-2" : "";
			onMessage({ platform: pf, cmd: "PRIVMSG", nick: n, text, tags: { "display-name": n, color: c, badges: b, emotes: em, id: "t" + i, "user-id": "u" + (i % 6) } });
			i++;
		}, 1400);
	}

	async function boot() {
		let cfg = await getConfig();
		if (testing) {
			applyLook(cfg?.look);
			startTest();
			setInterval(async () => { const c = await getConfig(); if (c) applyLook(c.look); }, 3000);
			return;
		}
		for (let wait = 2000; !cfg; wait = Math.min(wait * 2, 30000)) {
			await new Promise(r => setTimeout(r, wait));
			cfg = await getConfig();
		}
		applyLook(cfg.look);
		applyHide(cfg);
		chans.twitch = cfg.twitch || "";
		chans.kick = cfg.kick || "";
		extraOn = !!cfg.emotes;
		both = !!(cfg.twitch && cfg.kick);
		if (cfg.twitch) Twitch.connect(cfg.twitch, onMessage);
		if (cfg.kick) KickChat.connect(cfg.kick, onMessage, undefined, { info: cfg.kickInfo || null });
		if (!cfg.twitch && !cfg.kick) add(note("No chat to show: sign in, or turn a chat on, in Sintools' settings (Tools → Sintools: Settings)."));
		// The settings can change while this runs: the look and hidden users at once, the chats by
		// starting over.
		const was = chats(cfg);
		setInterval(async () => {
			const c = await getConfig();
			if (!c) return;   // (OBS closed: the chats carry on by themselves)
			if (chats(c) !== was) location.reload();
			else { applyHide(c); applyLook(c.look); }
		}, 3000);
	}

	// ------------------------------------------------------------ moderating (the moderation link)

	function modCard() {
		const mk = (tag, cls, text) => {
			const e = document.createElement(tag);
			if (cls) e.className = cls;
			if (text !== undefined) e.textContent = text;
			return e;
		};
		const btn = (text, a, secs) => {
			const b = mk("button", "", text);
			b.type = "button";
			b.dataset.a = a;
			if (secs) b.dataset.s = String(secs);
			return b;
		};
		const card = mk("div", "card");
		card.id = "card";
		card.hidden = true;
		const head = mk("div", "ch"), who = mk("span", "who"), x = mk("button", "x", "\u2715");
		x.type = "button";
		x.setAttribute("aria-label", "Close");
		head.append(who, x);
		const quote = mk("div", "q");
		const r1 = mk("div", "row"), r2 = mk("div", "row");
		const del = btn("Delete", "del");
		const tos = [[60, "1m"], [600, "10m"], [3600, "1h"], [86400, "24h"]].map(([s, l]) => btn(l, "t", s));
		r1.append(del, ...tos);
		const warn = btn("Warn", "warn"), ban = btn("Ban", "ban"), unban = btn("Unban", "unban"), pop = btn("Pop out \u2197", "pop");
		r2.append(warn, ban, unban, pop);
		const warns = mk("div", "warns");
		warns.hidden = true;
		for (const r of ["Please follow the chat rules.", "No spam, please.", "Keep it kind.", "No self-promotion, please."]) {
			const b = btn(r, "warnr");
			b.className = "wr";
			warns.append(b);
		}
		const wrow = mk("div", "wrow"), input = mk("input"), wsend = btn("Send warning", "warnsend");
		input.type = "text"; input.maxLength = 500; input.placeholder = "Or type a reason"; input.spellcheck = false;
		wrow.append(input, wsend);
		warns.append(wrow);
		const say = mk("div", "say");
		card.append(head, quote, r1, r2, warns, say);
		document.body.append(card);

		let target = null, armed = false, armT = 0, serial = 0;
		const all = () => card.querySelectorAll("button:not(.x)");
		const own = tg => !!tg.login && tg.login === chans[tg.platform];
		function buttons() {
			const pfOk = target.platform === "twitch" || target.platform === "kick";
			const them = pfOk && !!target.user && !own(target);
			del.disabled = !pfOk || !target.id;
			for (const b of tos) b.disabled = !them;
			ban.disabled = unban.disabled = !them;
			warn.disabled = !them || target.platform === "kick";
			pop.disabled = !pfOk || !target.login;
			for (const b of warns.querySelectorAll("button")) b.disabled = false;
		}
		function tell(text, bad) { say.textContent = text || ""; say.classList.toggle("bad", !!bad); }
		function disarm() { armed = false; clearTimeout(armT); ban.classList.remove("armed"); ban.textContent = "Ban"; }
		function close() { serial++; disarm(); card.hidden = true; target = null; }
		function place(el) {
			const r = el.getBoundingClientRect(), W = innerWidth, H = innerHeight;
			card.style.width = Math.min(320, W - 16) + "px";
			const h = card.offsetHeight, w = card.offsetWidth;
			let y = r.bottom + 4;
			if (y + h > H - 8) y = r.top - h - 4;
			card.style.top = Math.max(8, Math.min(y, H - h - 8)) + "px";
			card.style.left = Math.max(8, Math.min(r.left, W - w - 8)) + "px";
		}
		function open(el) {
			const d = el.dataset;
			if (target && !card.hidden && target.id === d.id && target.user === d.user) return close();
			serial++;
			disarm();
			target = { platform: d.platform, user: d.user, login: d.login, name: d.name, id: d.id, el };
			const pf = target.platform === "kick" ? "Kick" : target.platform === "youtube" ? "YouTube" : "Twitch";
			who.textContent = (target.name || target.login) + "  \u00b7  " + pf;
			const q = (el.querySelector(".t")?.textContent || "").replace(/\s+/g, " ").trim();
			quote.textContent = q.length > 140 ? q.slice(0, 139) + "\u2026" : q;
			quote.hidden = !q;
			warns.hidden = true;
			input.value = "";
			buttons();
			tell(own(target) ? "Your own message." : "");
			card.hidden = false;
			place(el);
		}
		// made-up chat: what the chat itself would do after it
		function pretend(a, tg) {
			if (a === "del") removeWhere(e => e.dataset.id === tg.id);
			else if (a === "t" || a === "ban") removeWhere(e => e.dataset.user === tg.user);
		}
		async function act(a, secs, reason) {
			const tg = target, at = serial;
			if (!tg) return;
			for (const b of all()) b.disabled = true;
			tell("\u2026");
			let j;
			if (testing) {
				const said = { del: "Deleted", t: "Timed out", ban: "Banned", unban: "Unbanned", warn: "Warned", pop: "Their viewer card would open" }[a];
				j = { ok: true, said: said + " (made-up chat: nothing was sent)" };
			} else {
				try {
					const r = await fetch("/mod", {
						method: "POST", cache: "no-store", credentials: "omit",
						headers: { "Content-Type": "application/json", "X-Sintools-Mod": MODKEY },
						body: JSON.stringify({ what: a, platform: tg.platform, user: tg.user, login: tg.login, name: tg.name, id: tg.id, seconds: secs || 0, reason: reason || "" }),
					});
					j = await r.json().catch(() => ({ error: r.statusText || "OBS didn't answer." }));
				} catch {
					j = { error: "Can't reach OBS. Is it open?" };
				}
			}
			if (at !== serial) return;
			buttons();
			if (!j.ok) { tell(j.error || "That didn't work.", true); return; }
			tell(j.said);
			warns.hidden = true;
			if (testing) pretend(a, tg);
			if (a !== "unban" && a !== "warn" && a !== "pop") setTimeout(() => { if (at === serial) close(); }, 700);
		}
		card.addEventListener("click", e => {
			e.stopPropagation();
			const b = e.target.closest("button");
			if (!b || b.disabled) return;
			const a = b.dataset.a;
			if (b === x) return close();
			if (a === "warn") { warns.hidden = !warns.hidden; if (!warns.hidden) input.focus(); return; }
			if (a === "warnr") return act("warn", 0, b.textContent);
			if (a === "warnsend") { const why = input.value.trim(); if (!why) { input.focus(); return; } return act("warn", 0, why); }
			if (a === "ban" && !armed) {
				armed = true; ban.classList.add("armed"); ban.textContent = "Click again to ban";
				armT = setTimeout(disarm, 3000);
				return;
			}
			if (a === "ban") disarm();
			act(a, +(b.dataset.s || 0));
		});
		input.addEventListener("keydown", e => { if (e.key === "Enter") wsend.click(); if (e.key === "Escape") close(); });
		document.addEventListener("keydown", e => { if (e.key === "Escape" && !card.hidden) close(); });
		list.addEventListener("click", e => {
			const el = e.target.closest(".m");
			if (!el || el.classList.contains("note") || !el.dataset.platform) return;
			e.stopPropagation();
			open(el);
		});
		document.addEventListener("click", () => { if (!card.hidden) close(); });
	}

	if (modding) {
		root.classList.add("modding");
		modCard();
	}

	boot();
})();
