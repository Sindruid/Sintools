// A copy of sources/kick/kick.js from the stream-tools repo (used by Chat+ here): anonymous, read-only Kick chat.
// Kick's own site reads chat over Pusher, with no login. This file opens one such socket and turns
// every event into the same IRC-shaped object that sources/twitch/twitch.js gives, so each page
// handles both platforms with one onMessage:
//   { platform: "kick", cmd, nick, chan, text, tags }
// User and room ids get a "k" in front ("k123"), so they never clash with Twitch's numbers. Message
// ids are UUIDs on both platforms. Emotes go into tags.emotes as "kick_<id>:<from>-<to>", which
// Twitch.twitchEmotes turns into image URLs.
//
//   KickChat.connect(slug, onMessage, onStatus, opts) -> Promise<info>
//     opts: { key, cluster } (Kick's Pusher app; tools/kick-auth.mjs saves the current one in
//           config.js, since Kick changes it now and then), { info } (ids from config.js, used when
//           kick.com can't be reached)
//     info: { slug, name, channelId, userId, chatroomId, roomId: "k<userId>", subBadges, modes }
//   KickChat.info(slug)               -> Promise<info>  (kick.com's channel API; CORS is open)
//   KickChat.history(info)            -> Promise<[msg]> the last messages, oldest first
//   KickChat.event(name, data, info)  -> [msg]          one Pusher event, mapped (also for tests)
//   KickChat.badgeIcon(type)          -> data: URL      a small icon for Kick's role badges
//
// Events used: ChatMessageEvent, MessageDeletedEvent, UserBannedEvent, UserUnbannedEvent,
// ChatroomClearEvent, SubscriptionEvent, GiftedSubscriptionsEvent, StreamHostedEvent,
// RewardRedeemedEvent, KicksGifted, ChatSettingsChanged (and the older ChatroomUpdatedEvent). Extra
// commands beside Twitch's: REDEEM (a channel-point reward), KICKS (a Kicks gift), UNBAN.
"use strict";

const KickChat = (() => {
  const KEY = "34bf7a0ff419a2a775b9", CLUSTER = "us2";   // Kick's Pusher app (Nov 2026)

  async function info(slug) {
    slug = String(slug).toLowerCase().replace(/^@/, "");
    const get = u => fetch(u, { credentials: "omit" }).then(r => r.ok ? r.json() : null).catch(() => null);
    const [c, room] = await Promise.all([get("https://kick.com/api/v2/channels/" + slug), get(`https://kick.com/api/v2/channels/${slug}/chatroom`)]);
    if (!c?.chatroom?.id) return null;
    return {
      slug: c.slug, name: c.user?.username || c.slug, channelId: c.id, userId: c.user_id, chatroomId: c.chatroom.id,
      roomId: "k" + c.user_id, avatar: c.user?.profile_pic || "",
      subBadges: (c.subscriber_badges || []).map(b => ({ months: b.months, url: b.badge_image?.src })).sort((a, b) => b.months - a.months),
      modes: modesFrom(room || c.chatroom),
    };
  }

  // Chat modes as Twitch's ROOMSTATE tags: slow (s), followers-only (min, -1 off), subs-only, emote-only.
  function modesFrom(r) {
    if (!r) return {};
    const on = x => !!(x && (x.enabled ?? x));
    const t = {};
    const slow = r.slow_mode, fol = r.followers_mode || r.followers_only_mode;
    if (slow !== undefined) t.slow = on(slow) ? String(slow.message_interval ?? slow.interval_seconds ?? slow.duration_seconds ?? r.message_interval ?? 0) : "0";
    if (fol !== undefined) t["followers-only"] = on(fol) ? String(fol.min_duration ?? (fol.duration_seconds !== undefined ? Math.round(fol.duration_seconds / 60) : r.following_min_duration ?? 0)) : "-1";
    const subs = r.subscribers_mode ?? r.subscribers_only_mode, em = r.emotes_mode ?? r.emotes_only_mode;
    if (subs !== undefined) t["subs-only"] = on(subs) ? "1" : "0";
    if (em !== undefined) t["emote-only"] = on(em) ? "1" : "0";
    return t;
  }

  // "[emote:123:name] hi" -> text "name hi" and the emotes tag "kick_123:0-3"
  function emotes(content) {
    const out = [], spans = [];
    let at = 0, last = 0;
    const re = /\[emote:(\d+):([^\]\s]*)\]/g;
    let m;
    while ((m = re.exec(content))) {
      const before = content.slice(last, m.index);
      out.push(before); at += Array.from(before).length;
      const name = m[2] || "emote", n = Array.from(name).length;
      spans.push({ id: m[1], a: at, b: at + n - 1 });
      out.push(name); at += n;
      last = re.lastIndex;
    }
    out.push(content.slice(last));
    const byId = new Map();
    for (const s of spans) byId.set(s.id, [...(byId.get(s.id) || []), `${s.a}-${s.b}`]);
    return { text: out.join(""), tag: [...byId].map(([id, r]) => `kick_${id}:${r.join(",")}`).join("/") };
  }

  // Kick's role badges -> Twitch-style "set/version" list (so `/broadcaster|moderator|vip/` checks
  // work the same), plus the months for subscriber.
  function badgeTags(list = []) {
    const out = [];
    let months = 0;
    for (const b of list) {
      const type = String(b.type || "").replace(/_/g, "-");
      if (!type) continue;
      if (type === "subscriber") months = +b.count || 1;
      out.push(type + "/" + (+b.count || 1));
    }
    return { badges: out.join(","), info: months ? "subscriber/" + months : "" };
  }

  const ts = s => String(Date.parse(s) || Date.now());
  const user = (u = {}) => ({ "user-id": u.id ? "k" + u.id : "", login: (u.slug || u.username || "").toLowerCase(), "display-name": u.username || u.slug || "" });

  function chatMessage(d, ctx) {
    const s = d.sender || {}, id = s.identity || {};
    const { text, tag } = emotes(d.content || "");
    const b = badgeTags(id.badges);
    let meta = d.metadata;
    if (typeof meta === "string") { try { meta = JSON.parse(meta); } catch { meta = {}; } }
    meta ||= {};
    const tags = {
      ...user(s), id: d.id, color: id.color || "", badges: b.badges, "badge-info": b.info, emotes: tag,
      "room-id": ctx?.roomId || "", "tmi-sent-ts": ts(d.created_at),
    };
    if (d.type === "reply" && meta.original_sender) {
      tags["reply-parent-display-name"] = meta.original_sender.username || "";
      tags["reply-parent-user-login"] = (meta.original_sender.slug || meta.original_sender.username || "").toLowerCase();
      tags["reply-parent-msg-body"] = emotes(meta.original_message?.content || "").text;
      tags["reply-parent-msg-id"] = meta.original_message?.id || "";
    }
    const m = { platform: "kick", cmd: "PRIVMSG", nick: tags.login, chan: ctx?.slug || "", text, tags };
    // the images Kick shows: the channel's subscriber badge, and the global ones the viewer picked
    m.kickBadges = (id.badges_v2 || []).filter(x => x.selected && x.image_url).map(x => ({ url: x.image_url, title: x.name }));
    if (d.type === "celebration" || meta.celebration) {
      const c = meta.celebration || {}, months = +c.total_months || +(c.metadata?.total_months) || 0;
      m.cmd = "USERNOTICE";
      tags["msg-id"] = "resub";
      tags["msg-param-cumulative-months"] = String(months || 1);
      tags["system-msg"] = `${tags["display-name"]} resubscribed${months ? ` for ${months} months` : ""}!`;
    }
    return m;
  }

  const gifts = new Set();   // chunked gift events: only the first chunk counts
  function event(name, d, ctx = {}) {
    const ev = String(name).replace(/^App\\Events\\/, "");
    const base = (cmd, tags = {}, text = "") => ({ platform: "kick", cmd, nick: tags.login || "", chan: ctx.slug || "", text,
      tags: { "room-id": ctx.roomId || "", "tmi-sent-ts": String(Date.now()), ...tags } });
    switch (ev) {
      case "ChatMessageEvent": return [chatMessage(d, ctx)];
      case "MessageDeletedEvent": return [base("CLEARMSG", { "target-msg-id": d.message?.id || d.id || "" })];
      case "ChatroomClearEvent": return [base("CLEARCHAT")];
      case "UserBannedEvent": {
        const mins = d.permanent ? 0 : +d.duration || Math.max(1, Math.round((Date.parse(d.expires_at) - Date.now()) / 60e3)) || 0;
        return [base("CLEARCHAT", { "target-user-id": d.user?.id ? "k" + d.user.id : "", ...(mins ? { "ban-duration": String(mins * 60) } : {}),
          moderator: d.banned_by?.username || "" }, d.user?.username || "")];
      }
      case "UserUnbannedEvent":
        return [base("UNBAN", { "target-user-id": d.user?.id ? "k" + d.user.id : "", moderator: d.unbanned_by?.username || "" }, d.user?.username || "")];
      case "SubscriptionEvent": {
        const months = +d.months || 1, who = d.username || "";
        return [base("USERNOTICE", { login: who.toLowerCase(), "display-name": who, "msg-id": months > 1 ? "resub" : "sub",
          "msg-param-cumulative-months": String(months), "system-msg": `${who} subscribed${months > 1 ? ` for ${months} months` : ""}!` })];
      }
      case "GiftedSubscriptionsEvent": {
        const c = d.chunk_details;
        if (c?.correlation_id) { if (gifts.has(c.correlation_id)) return []; gifts.add(c.correlation_id); }
        const names = d.gifted_usernames || [], n = +d.gifted_total || names.length || 1, who = d.gifter_username || "Anonymous";
        const gid = c?.correlation_id || "kg" + Date.now();
        if (n === 1) return [base("USERNOTICE", { login: who.toLowerCase(), "display-name": who, "msg-id": "subgift", "msg-param-recipient-display-name": names[0] || "someone",
          "system-msg": `${who} gifted a sub to ${names[0] || "someone"}!` })];
        return [base("USERNOTICE", { login: who.toLowerCase(), "display-name": who, "msg-id": "submysterygift", "msg-param-mass-gift-count": String(n),
          "msg-param-community-gift-id": gid, "system-msg": `${who} gifted ${n} subs to the community!` })];
      }
      case "StreamHostedEvent": {
        const who = d.user?.username || d.host_username || "", n = +(d.message?.numberOfViewers ?? d.number_viewers ?? 0);
        return [base("USERNOTICE", { login: who.toLowerCase(), "display-name": who, "msg-id": "raid", "msg-param-displayName": who,
          "msg-param-viewerCount": String(n), "system-msg": `${who} is hosting with ${n} viewer${n === 1 ? "" : "s"}!` }, d.message?.optionalMessage || d.optional_message || "")];
      }
      case "RewardRedeemedEvent":
        return [base("REDEEM", { "user-id": d.user_id ? "k" + d.user_id : "", login: (d.username || "").toLowerCase(), "display-name": d.username || "",
          "reward-title": d.reward_title || "", "reward-color": d.reward_background_color || "", id: d.id || "" }, d.user_input || "")];
      case "KicksGifted": {
        const s = d.sender || {}, g = d.gift || {};
        return [base("KICKS", { ...user(s), color: s.username_color || "", kicks: String(+g.amount || 0), "gift-name": g.name || "", id: d.gift_transaction_id || "" }, d.message || "")];
      }
      case "ChatSettingsChanged": if (d.settings?.channel_id && ctx.channelId && d.settings.channel_id !== ctx.channelId) return [];
        return [base("ROOMSTATE", modesFrom(d.settings || d))];
      case "ChatroomUpdatedEvent": return [base("ROOMSTATE", modesFrom(d))];
    }
    return [];
  }

  async function history(ctx) {
    if (!ctx?.channelId) return [];
    const j = await fetch(`https://kick.com/api/v2/channels/${ctx.channelId}/messages`, { credentials: "omit" })
      .then(r => r.ok ? r.json() : null).catch(() => null);
    return (j?.data?.messages || []).slice().reverse().map(d => chatMessage(d, ctx));
  }

  function connect(slug, onMessage, onStatus = () => {}, opts = {}) {
    let delay = 1000;
    return (async () => {
      let ctx = null;
      for (let wait = 2000; !ctx; wait = Math.min(wait * 2, 60000)) {
        ctx = await info(slug);
        if (!ctx && opts.info?.chatroomId) ctx = { slug, name: slug, roomId: "k" + opts.info.userId, subBadges: [], modes: {}, ...opts.info };
        if (!ctx) { onStatus("disconnected"); await new Promise(r => setTimeout(r, wait)); }
      }
      const open = () => {
        const ws = new WebSocket(`wss://ws-${opts.cluster || CLUSTER}.pusher.com/app/${opts.key || KEY}?protocol=7&client=js&version=8.4.0&flash=false`);
        let idle = 0, dead = 0, activity = 120;
        const alive = () => {
          clearTimeout(idle); clearTimeout(dead);
          idle = setTimeout(() => { ws.send(JSON.stringify({ event: "pusher:ping", data: {} })); dead = setTimeout(() => ws.close(), 30000); }, activity * 1000);
        };
        ws.onmessage = e => {
          alive();
          let m; try { m = JSON.parse(e.data); } catch { return; }
          if (m.event === "pusher:connection_established") {
            try { activity = JSON.parse(m.data).activity_timeout || activity; } catch {}
            const r = ctx.chatroomId, c = ctx.channelId;
            for (const ch of [`chatrooms.${r}.v2`, `chatroom_${r}`, `chatrooms.${r}`, `channel_${c}`, `channel.${c}`])
              ws.send(JSON.stringify({ event: "pusher:subscribe", data: { auth: "", channel: ch } }));
            delay = 1000;
            onStatus("connected");
            if (Object.keys(ctx.modes || {}).length) onMessage({ platform: "kick", cmd: "ROOMSTATE", nick: "", chan: ctx.slug, text: "", tags: { "room-id": ctx.roomId, ...ctx.modes } });
            return;
          }
          if (m.event === "pusher:ping") { ws.send(JSON.stringify({ event: "pusher:pong", data: {} })); return; }
          if (m.event === "pusher:error") { console.warn("[kick] pusher:", JSON.stringify(m.data)); return; }
          if (!m.event || m.event.startsWith("pusher")) return;
          let d = m.data;
          if (typeof d === "string") { try { d = JSON.parse(d); } catch { return; } }
          for (const x of event(m.event, d || {}, ctx)) onMessage(x);
        };
        ws.onclose = () => {
          clearTimeout(idle); clearTimeout(dead);
          onStatus("disconnected");
          setTimeout(open, delay);
          delay = Math.min(delay * 2, 30000);
        };
      };
      open();
      return ctx;
    })();
  }

  // Small icons for Kick's role badges (Kick draws these itself, there are no image URLs).
  const ICONS = {
    broadcaster: ["#53fc18", "#000", "M5 5h6v6H5z M11 7l3-2v6l-3-2z"],
    moderator: ["#00c7ff", "#000", "M4 12 10 6l1-2 1 1-2 1-6 6z M9 9l3 3"],
    vip: ["#ffc800", "#000", "M3 7l2-3h6l2 3-5 6z"],
    og: ["#00e5ff", "#000", "M4 8a4 4 0 1 0 8 0 4 4 0 1 0-8 0"],
    founder: ["#ffd700", "#000", "M8 3l1.5 3.5L13 7l-2.6 2.4L11 13 8 11l-3 2 .6-3.6L3 7l3.5-.5z"],
    verified: ["#1475e1", "#fff", "M5 8l2 2 4-4"],
    staff: ["#e9113c", "#fff", "M5 5h6v6H5z"],
    "sub-gifter": ["#a970ff", "#fff", "M4 7h8v6H4z M3 5h10v2H3z M8 5v8"],
    "sidekick": ["#ff6a4a", "#000", "M8 3l5 5-5 5-5-5z"],
  };
  const cache = new Map();
  function badgeIcon(type) {
    if (cache.has(type)) return cache.get(type);
    const i = ICONS[type];
    const svg = !i ? "" : `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 16 16"><rect width="16" height="16" rx="3" fill="${i[0]}"/>` +
      `<path d="${i[2]}" fill="${/z$|z /.test(i[2]) && type !== "verified" && type !== "moderator" ? i[1] : "none"}" stroke="${i[1]}" stroke-width="1.4" stroke-linecap="round" stroke-linejoin="round"/></svg>`;
    const url = svg ? "data:image/svg+xml," + encodeURIComponent(svg) : "";
    cache.set(type, url);
    return url;
  }

  return { connect, info, history, event, badgeIcon, emotes, KEY, CLUSTER };
})();

if (typeof module !== "undefined") module.exports = KickChat;
