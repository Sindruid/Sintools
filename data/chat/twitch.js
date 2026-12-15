// A copy of sources/twitch/twitch.js from the stream-tools repo (used by Chat+ here). Anonymous, read-only Twitch chat
// over IRC WebSocket: no login, no token, no API calls. One socket, idle except when messages
// arrive. Every message says platform: "twitch"; sources/kick/kick.js gives Kick chat the same shape.
"use strict";

const Twitch = (() => {
  // "@a=1;b=x\sy :nick!u@h CMD #chan :text" -> { tags, nick, cmd, chan, text }
  const unesc = v => v.replace(/\\(.)/g, (_, c) => c === "s" ? " " : c === ":" ? ";" : c === "n" ? "\n" : c === "r" ? "\r" : c);
  function parse(line) {
    const m = { platform: "twitch", tags: {}, nick: "", cmd: "", chan: "", text: "" };
    let i = 0;
    if (line[0] === "@") {
      const sp = line.indexOf(" ");
      for (const kv of line.slice(1, sp).split(";")) {
        const eq = kv.indexOf("=");
        if (eq < 0) m.tags[kv] = "";
        else m.tags[kv.slice(0, eq)] = unesc(kv.slice(eq + 1));
      }
      i = sp + 1;
    }
    if (line[i] === ":") {
      const sp = line.indexOf(" ", i);
      const pre = line.slice(i + 1, sp);
      m.nick = pre.split("!")[0];
      i = sp + 1;
    }
    const t = line.indexOf(" :", i);
    const head = (t < 0 ? line.slice(i) : line.slice(i, t)).split(" ");
    m.cmd = head[0];
    m.chan = (head[1] || "").replace(/^#/, "");
    // the text: after " :", or, for one word, the last parameter without the colon (IRC allows it;
    // recent-messages.robotty.de sends history that way)
    if (t >= 0) m.text = line.slice(t + 2);
    else if (head.length > 2) m.text = head.slice(2).join(" ");
    return m;
  }

  // Split text into [{text}|{emote:url}] using the IRC emotes tag ("id:0-4,6-10/id2:...").
  // Positions count Unicode code points, not UTF-16 units, so index with Array.from.
  // Kick emotes (sources/kick/kick.js) come in the same tag with ids "kick_<id>".
  function twitchEmotes(text, tag, theme) {
    if (!tag) return [{ text }];
    const cp = Array.from(text), spans = [];
    for (const part of tag.split("/")) {
      const [id, ranges] = part.split(":");
      if (!ranges) continue;
      for (const r of ranges.split(",")) {
        const [a, b] = r.split("-").map(Number);
        spans.push({ a, b, id });
      }
    }
    spans.sort((x, y) => x.a - y.a);
    const out = [];
    let at = 0;
    for (const s of spans) {
      if (s.a > at) out.push({ text: cp.slice(at, s.a).join("") });
      out.push({ emote: s.id.startsWith("kick_") ? `https://files.kick.com/emotes/${s.id.slice(5)}/fullsize`
        : `https://static-cdn.jtvnw.net/emoticons/v2/${s.id}/default/${theme}/2.0`, name: cp.slice(s.a, s.b + 1).join("") });
      at = s.b + 1;
    }
    if (at < cp.length) out.push({ text: cp.slice(at).join("") });
    return out;
  }

  // Connects and calls onMessage(parsedMsg) for every line. Reconnects with backoff.
  function connect(channel, onMessage, onStatus = () => {}) {
    channel = channel.toLowerCase().replace(/^#/, "");
    let ws, delay = 1000, pingTimer;
    const open = () => {
      ws = new WebSocket("wss://irc-ws.chat.twitch.tv:443");
      ws.onopen = () => {
        ws.send("CAP REQ :twitch.tv/tags twitch.tv/commands");
        ws.send("NICK justinfan" + (10000 + Math.floor(Math.random() * 80000)));
        ws.send("JOIN #" + channel);
      };
      ws.onmessage = e => {
        for (const line of e.data.split("\r\n")) {
          if (!line) continue;
          if (line.startsWith("PING")) { ws.send("PONG" + line.slice(4)); continue; }
          const m = parse(line);
          if (m.cmd === "001") { delay = 1000; onStatus("connected"); }
          else if (m.cmd === "RECONNECT") ws.close();
          else onMessage(m);
        }
        // Twitch PINGs every ~5 min; if nothing arrives for 6 min the socket is dead.
        clearTimeout(pingTimer);
        pingTimer = setTimeout(() => ws.close(), 360000);
      };
      ws.onclose = () => {
        clearTimeout(pingTimer);
        onStatus("disconnected");
        setTimeout(open, delay);
        delay = Math.min(delay * 2, 30000);
      };
    };
    open();
  }

  const params = new URLSearchParams(location.search);
  const param = (k, d) => params.has(k) ? params.get(k) : d;

  return { parse, twitchEmotes, connect, param };
})();
