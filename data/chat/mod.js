// Chat+'s Twitch moderation, as the channel signed in with Sintools (Stream Tools' sign-in).
// The token comes from the plugin (GET /chat/api/token, src/chat/chat.cpp), which renews it through
// sindruid.com; when Twitch refuses it, this asks for a fresh one once. No requests until the first
// call. (The same calls as sources/twitch/mod.js in the stream-tools repo, which reads config.js.)
//   const mod = TwitchMod({ key, signedIn }, log);
//   mod.remove(broadcasterId, messageId)            ->  Promise<boolean>
//   mod.ban(broadcasterId, userId, seconds, reason) ->  Promise<string>  "" or the error (seconds 0 = ban)
//   mod.unban(broadcasterId, userId)                ->  Promise<string>  "" or the error
//   mod.send(broadcasterId, text, replyId)          ->  Promise<string>  "" or the error (needs user:write:chat)
//   mod.api(method, path, body)                     ->  Promise<json | { error }>  any Helix call
//   await mod.who()                                 ->  { id, login, scopes } | null
"use strict";

const SIGN_IN_AGAIN = { twitch: "sign out of Twitch and back in (gear button, All settings)", kick: "sign out of Kick and back in (gear button, All settings)" };
const NO_LOGIN = { twitch: "Not signed in with Twitch: sign in from the gear button, All settings",
                   kick: "Not signed in with Kick: sign in from the gear button, All settings" };

// The plugin's token for `pf` ("twitch", "kick"): { token, client_id, login, user_id }, or null
// (signed out, or OBS didn't answer). `stale`: the one the platform refused.
async function pluginToken(cfg, pf, stale = "") {
  const q = new URLSearchParams({ k: cfg.key || "", pf, ...(stale ? { stale } : {}) });
  const r = await fetch("/chat/api/token?" + q, { cache: "no-store" }).catch(() => null);
  const j = r ? await r.json().catch(() => ({})) : {};
  if (r?.ok && j.token) return j;
  if (r?.status === 401) cfg.signedIn = false;
  return null;
}

function TwitchMod(cfg, log = (...a) => console.log("[mod]", ...a)) {
  let tok = null;     // the plugin's answer
  let me = null;      // { id, login, scopes } of whoever the token belongs to
  let ready = null;
  const hasLogin = () => !!cfg.signedIn;
  const H = () => ({ "Client-Id": tok?.client_id || "", Authorization: "Bearer " + (tok?.token || "") });

  const validate = async () => {
    me = null;
    if (!tok) return;
    const v = await fetch("https://id.twitch.tv/oauth2/validate", { headers: { Authorization: "OAuth " + tok.token } })
      .then(r => r.json()).catch(() => ({}));
    me = v.user_id ? { id: v.user_id, login: v.login, scopes: v.scopes || [] } : null;
    if (!me) log("Twitch refused the sign-in: " + SIGN_IN_AGAIN.twitch);
  };
  const renew = async () => { tok = await pluginToken(cfg, "twitch", tok?.token || "") || tok; await validate(); };
  const start = () => ready ??= hasLogin() ? (async () => {
    tok = await pluginToken(cfg, "twitch");
    await validate();
  })() : Promise.resolve();
  const can = s => !!me?.scopes.includes(s);

  async function api(method, path, body) {
    if (!hasLogin()) return { error: NO_LOGIN.twitch };
    await start();
    if (!tok) return { error: NO_LOGIN.twitch };
    const go = () => fetch("https://api.twitch.tv/helix/" + path, { method,
      headers: { ...H(), ...(body ? { "Content-Type": "application/json" } : {}) }, body: body && JSON.stringify(body) });
    let r = await go().catch(() => null);
    if (r?.status === 401) { await renew(); r = await go().catch(() => null); }
    if (!r) return { error: "Can't reach Twitch" };
    if (r.status === 204) return {};
    const j = await r.json().catch(() => ({}));
    return r.ok ? j : { error: j.message || "HTTP " + r.status };
  }

  async function remove(broadcasterId, messageId) {
    if (!hasLogin()) { log("not signed in with Twitch: can't delete messages"); return false; }
    await start();
    if (!can("moderator:manage:chat_messages")) { log("the Twitch sign-in can't delete messages: " + SIGN_IN_AGAIN.twitch); return false; }
    if (!broadcasterId || !messageId) return false;
    const j = await api("DELETE", "moderation/chat?" + new URLSearchParams({ broadcaster_id: broadcasterId, moderator_id: me.id, message_id: messageId }));
    if (!j.error) return true;
    log("couldn't delete the message: " + j.error);
    return false;
  }

  async function ban(broadcasterId, userId, seconds = 0, reason = "") {
    await start();
    if (!me) return NO_LOGIN.twitch;
    if (!can("moderator:manage:banned_users")) return "The Twitch sign-in can't ban: " + SIGN_IN_AGAIN.twitch;
    const data = { user_id: userId, ...(seconds > 0 ? { duration: seconds } : {}), ...(reason ? { reason } : {}) };
    const j = await api("POST", "moderation/bans?" + new URLSearchParams({ broadcaster_id: broadcasterId, moderator_id: me.id }), { data });
    return j.error || "";
  }

  async function unban(broadcasterId, userId) {
    await start();
    if (!me) return NO_LOGIN.twitch;
    if (!can("moderator:manage:banned_users")) return "The Twitch sign-in can't unban: " + SIGN_IN_AGAIN.twitch;
    const j = await api("DELETE", "moderation/bans?" + new URLSearchParams({ broadcaster_id: broadcasterId, moderator_id: me.id, user_id: userId }));
    return j.error || "";
  }

  async function send(broadcasterId, message, replyId = "") {
    await start();
    if (!me) return NO_LOGIN.twitch;
    if (!can("user:write:chat")) return "The Twitch sign-in can't chat: " + SIGN_IN_AGAIN.twitch;
    const j = await api("POST", "chat/messages", { broadcaster_id: broadcasterId, sender_id: me.id, message,
      ...(replyId ? { reply_parent_message_id: replyId } : {}) });
    const d = j.data?.[0];
    return j.error || (d && !d.is_sent ? d.drop_reason?.message || "Twitch didn't send it" : "");
  }

  const who = async () => { await start(); return me; };
  // the token, for EventSub (its subscriptions are made with it)
  const token = async () => { await start(); return tok; };

  return { remove, ban, unban, send, api, who, token, hasLogin };
}
