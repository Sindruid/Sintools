// Chat+'s Kick moderation and sending, as the channel signed in with Sintools. Same calls as
// mod.js (TwitchMod), so the page uses either for a message's platform. The token comes from the
// plugin (pluginToken, in mod.js), which renews it through sindruid.com (Kick hands out a new
// refresh token each time, so only the plugin renews: never two at once).
//   const kick = KickMod({ key, signedIn }, log);
//   kick.remove(roomId, messageId)            ->  Promise<boolean>
//   kick.ban(roomId, userId, seconds, reason) ->  Promise<string>  "" or the error (seconds 0 = ban)
//   kick.unban(roomId, userId)                ->  Promise<string>
//   kick.send(roomId, text, replyId)          ->  Promise<string>
//   kick.api(method, path, body)              ->  Promise<json | { error }>  any /public/v1 call
//   await kick.who()                          ->  { id, login, scopes } | null
//   await kick.accessToken()                  ->  the current token, or "" (sindruid.com's Kick follows)
// roomId and userId may carry the "k" that kick.js puts in front; it's taken off here.
"use strict";

function KickMod(cfg = {}, log = (...a) => console.log("[kick]", ...a)) {
  const hasLogin = () => !!cfg.signedIn;
  const num = id => String(id ?? "").replace(/^k/, "");
  let tok = null, me = null, ready = null;

  async function call(method, url, body, retry = true) {
    if (!tok) return { error: NO_LOGIN.kick };
    const r = await fetch(url, { method, headers: { Authorization: "Bearer " + tok.token, Accept: "application/json",
      ...(body ? { "Content-Type": "application/json" } : {}) }, body: body && JSON.stringify(body) }).catch(() => null);
    if (r?.status === 401 && retry) {
      tok = await pluginToken(cfg, "kick", tok.token) || tok;
      return call(method, url, body, false);
    }
    if (!r) return { error: "Can't reach Kick" };
    if (r.status === 204) return {};
    const j = await r.json().catch(() => ({}));
    return r.ok ? j : { error: j.message || j.error || "HTTP " + r.status };
  }
  const api = (method, path, body) => hasLogin() ? start().then(() => call(method, "https://api.kick.com/public/v1/" + path, body))
    : Promise.resolve({ error: NO_LOGIN.kick });

  const start = () => ready ??= hasLogin() ? (async () => {
    tok = await pluginToken(cfg, "kick");
    if (!tok) return;
    const u = await call("GET", "https://api.kick.com/public/v1/users");
    const d = u.data?.[0];
    if (!d) { log("Kick refused the sign-in: " + SIGN_IN_AGAIN.kick); return; }
    const i = await call("POST", "https://api.kick.com/oauth/token/introspect");
    me = { id: "k" + d.user_id, login: (tok.login || d.name || "").toLowerCase(), name: d.name,
      scopes: String(i.data?.scope || "").split(/\s+/).filter(Boolean) };
  })() : Promise.resolve();
  // scopes unknown (introspect failed): try, and let Kick say no
  const can = s => !!me && (!me.scopes.length || me.scopes.includes(s));
  const again = what => `The Kick sign-in can't ${what}: ${SIGN_IN_AGAIN.kick}`;

  async function remove(roomId, messageId) {
    if (!hasLogin()) { log("not signed in with Kick: can't delete messages"); return false; }
    await start();
    if (!can("moderation:chat_message:manage")) { log(again("delete messages")); return false; }
    if (!messageId) return false;
    const j = await api("DELETE", "chat/" + encodeURIComponent(messageId));
    if (!j.error) return true;
    log("couldn't delete the Kick message: " + j.error);
    return false;
  }
  async function ban(roomId, userId, seconds = 0, reason = "") {
    await start();
    if (!me) return NO_LOGIN.kick;
    if (!can("moderation:ban")) return again("ban");
    // Kick counts timeouts in minutes, up to a week
    const body = { broadcaster_user_id: +num(roomId || me.id), user_id: +num(userId),
      ...(seconds > 0 ? { duration: Math.min(10080, Math.max(1, Math.round(seconds / 60))) } : {}), ...(reason ? { reason: reason.slice(0, 100) } : {}) };
    return (await api("POST", "moderation/bans", body)).error || "";
  }
  async function unban(roomId, userId) {
    await start();
    if (!me) return NO_LOGIN.kick;
    if (!can("moderation:ban")) return again("unban");
    return (await api("DELETE", "moderation/bans", { broadcaster_user_id: +num(roomId || me.id), user_id: +num(userId) })).error || "";
  }
  async function send(roomId, content, replyId = "") {
    await start();
    if (!me) return NO_LOGIN.kick;
    if (!can("chat:write")) return again("chat");
    const j = await api("POST", "chat", { broadcaster_user_id: +num(roomId || me.id), content: content.slice(0, 500), type: "user",
      ...(replyId ? { reply_to_message_id: replyId } : {}) });
    return j.error || (j.data && j.data.is_sent === false ? "Kick didn't send it" : "");
  }
  const who = async () => { await start(); return me; };

  const accessToken = async () => {
    if (!hasLogin()) return "";
    await start();
    if (!me) return "";
    tok = await pluginToken(cfg, "kick") || tok;   // (the plugin renews it when it's about to run out)
    return tok?.token || "";
  };

  return { remove, ban, unban, send, api, who, can: s => (start(), can(s)), hasLogin, accessToken };
}
