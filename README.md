# Sintools plugin

An OBS Studio plugin (Windows, OBS 32+) with six docks, all in **Docks → Sintools** and all native Qt (no browser):

- **Chat+**: Twitch, Kick and YouTube chat in one dock, with moderation, an activity feed and a chat sound that only you hear.
- **Activity**: follows, subs, gifts, raids, cheers and the rest in a list of their own, for when chat moves too fast to spot them.
- **Stream Info**: your title, category and tags on Twitch, Kick or both at once.
- **Multistream**: more platforms at once (Kick, YouTube, Facebook, any RTMP, RTMPS, SRT or RIST server), next to OBS's own stream and without encoding again.
- **Ads**: run an ad on Twitch and Kick at once, see when Twitch's next auto ad is, and snooze it.
- **Goals**: every goal bar's progress, with − and + and an amount to add by hand.

It also adds sources for your scenes, drawn natively and not as browser sources: **Sintools Chat** (chat on stream), **Sintools Alerts** (follows, subs, raids and the rest) and **Sintools Goal** (a goal bar that counts Twitch, Kick and YouTube together; see *Goals* below). **Sintools Direct Mic** brings your mic in from AudioCleaner without a virtual cable (see *Sintools Direct Mic* below). And a transition with its backdrop: **Hex Wave** and **Sintools Hex Backdrop**, the Onyx hex menu handoff (see *Hex Wave* below).

It replaces three separate plugins from this repo (`streaminfo`, `multistream` and `ears`). The installer removes them. Their settings move in by themselves the first time it loads (see *Where things are kept*).

**Tools → Sintools: Settings** opens the settings page in your browser. A menu on the left shows one section at a time (Chat+, Chat overlays, Alerts, Activity dock, Goals, Direct Mic), and **Find a setting** (or `/`) searches every setting, then opens its section and tab and lights it up. It has the Twitch, Kick and YouTube sign-in, every Chat+ setting with a preview, the Activity dock's settings, the chat overlays' look and Screen chat's link, every alert setting with a preview, every goal with a live preview, the Direct Mic setup, the update check, and Uninstall.

Its page is [sindruid.com/streamtools/sintools](https://sindruid.com/streamtools/sintools) (`sindruidToolsPage` in `streamtools/backend/src/pages.js`, product `sintools`). The backend also serves its sign-in and update check.

## Chat+

- **The dock is native Qt, not a browser.** The chat list is drawn by hand, and only the lines in view are painted. Emotes and badges are decoded once, scaled to the size they're drawn at, and kept within a 48 MB budget. Twitch's chat comes over anonymous IRC and Kick's over its Pusher socket, both on Windows' own WebSockets (WinHTTP), because OBS ships neither Qt WebSockets nor Qt TLS. Everything else goes over OBS's libcurl.
- **Sign-in comes from the plugin.** Chat+ asks the sign-in (`si::Service::token`) for a Twitch, Kick or YouTube token, and the plugin renews it through sindruid.com when it's stale.
- **Settings** live in the plugin (`settings.json`, under `chat`; the chat overlays' look is under `overlay`, so changing it never restarts Chat+). A change on the settings page reaches the dock at once: the sound, the activity feed, the text size and deleted messages apply as they are, and anything else starts Chat+ over. The dock's gear has the chat modes (slow, followers-only, …), the activity feed, the chat sound and a link to the settings page. Where the box sends (every chat that's on, or one of them) is kept in `chatplus-ui.json`.
- **Not signed in:** the dock shows sign-in buttons. Or type a channel in the settings to read any chat without signing in.
- **The chat sound** is played by Ears (below).
- **Typing:** Tab completes names (who chatted lately) and emotes, and `/` commands run in the dock instead of being sent: `/ban`, `/timeout user [10m] [reason]`, `/unban`, `/untimeout`, `/warn`, `/user`, `/clear`, `/slow`, `/followers`, `/subscribers`, `/emoteonly`, `/uniquechat` (each with an `…off`), `/marker` and `/help`. Kick and YouTube have an API only for the bans and timeouts. YouTube lifts only bans made from this OBS (it needs the ban's id); others are lifted in YouTube Studio.
- **The viewer card** (click a line) has Delete, timeouts, Reply, Warn, Ban and Unban, their last messages, and **Pop out**, which opens Twitch's own viewer card in your browser. Hold Shift over a line for Delete, 10m and Reply.
- **YouTube** shows your own channel's live chat while you're live: Super Chats and Super Stickers (gold), new members, milestones and gifted memberships (green) and Jewels (pink), with owner, moderator and member badges, and new subscribers in the activity feed. Sending, Delete, timeouts and bans need Sintools' own YouTube sign-in. A YouTube message has 200 characters at most and no replies, so a reply starts with `@name`. Viewer cards have no account age or follow date: YouTube's API doesn't say.
  - **One reader per channel** (`src/youtube/`): Sintools reads the live chat (one streamed call, as OBSPETS does) unless OBSPETS is signed in to the same channel, which then reads it, and Sintools takes its lines. Every listener (Chat+, Activity, Goals, Sintools Chat) gets them on the `sintools_chat_broadcast` signal (`youtube`, `youtube_gone`, `youtube_follow`, `account_changed`), whichever plugin reads. Every 15 s Sintools asks whether OBSPETS reads now. OBSPETS 0.17.3 and newer also send new subscribers (`yt_follows`); with an older one, Sintools asks YouTube for them itself while live.
- **Optional, on the settings page:** a 24-hour clock, alternate line backgrounds, deleted messages gone instead of struck through, chat holding still under the pointer, highlight words, and viewers and uptime on top while live (one ask to each platform a minute, only while the dock shows).

### Ears: the sound only you hear

Each sound file gets one **private** media source ("Ears: chat-sound.wav"), made the first time it's played and kept until OBS closes. That's how OBSPETS plays the sounds only you hear.

- **Private:** it's in no scene and no output channel, so OBS never mixes it into any track, and the Audio Mixer and the source lists don't show it. It isn't saved in the scene collection either.
- **On no audio tracks** as well.
- **Monitored:** OBS 33 turns monitoring on or off (`obs_source_set_monitoring_enabled`, looked up at run time). Older OBS gets Monitor Only.
- **Kept active**, because OBS's monitor only plays a source that's active.

The sound goes to whatever the monitoring device is (Settings → Advanced → Audio Monitoring Device), so the stream hears it only if something records that device back into OBS.

Ears also keeps the obs-websocket vendor the old Ears plugin had, so pages that talk to OBS over obs-websocket (like `sources/chat-dock/`) still work:

```js
CallVendorRequest {
  vendorName: "ears", requestType: "Play",
  requestData: { file: "C:/.../chat-sound.wav", volume: 0.64 }
}
// responseData.responseData: { ok: true }, or { ok: false, error: "file not found" }
```

## Activity

**Docks → Sintools → Activity.** One line per event: the time, the platform, a coloured tag, who and what (the amount in bold), and the viewer's message under it. It's meant for channels whose chat moves too fast to catch these in Chat+'s activity feed.

- **What it shows:** Twitch and Kick follows, subs, resubs, gift subs, gift bombs (with who got them, on one line), raids, Kick hosts, cheers, Kicks, channel-point redemptions, emote unlocks and other automatic rewards, hype trains (start, each level, end and the top contributor), power-ups, charity, shoutouts, ad breaks, watch streaks and first messages. From YouTube: new subscribers, Super Chats, Super Stickers, new members, member milestones, gifted memberships and Jewels. Tips from other sites (see **Tips and donations** below), with a coin icon. A Super Chat's or tip's amount is shown in its own currency; the Min and Highlight-at settings compare a rough US dollar value.
- **No sockets of its own.** It listens to the ones Sintools Alerts uses (`overlay/events.cpp` and the shared chat feed): Twitch's and Kick's anonymous chat, Twitch's EventSub with the sign-in (the signed-in channel's) and Kick's follows through sindruid.com. Kick's follows are only asked for while follows are shown. YouTube's events come from the YouTube reader (see Chat+), only while **YouTube** is on in the Feed settings. EventSub also carries `channel.channel_points_automatic_reward_redemption.add` and `channel.ad_break.begin` for it; Alerts ignores them.
- **The dock:** search, a filter menu (each kind, only unread, only highlighted), **Mark all read**, **Pause** (new events wait, counted on the button) and the gear (**Settings…**, **Test event**, **Clear**). Scrolled away from the newest, the list holds still and a pill counts what came. Click a line to mark it read. Right-click it for **Replay alert** (on every Sintools Alerts source, through `ov::alerts_show`), **Copy name**, **Copy line**, **Open channel** and **Remove**.
- **Drawn by hand** like Chat+: each line is laid out once per width and settings, and only the lines in view are painted. "Time ago" repaints every 30 s; nothing else ticks.
- **Settings** are on the settings page (**Activity dock**), in `activity.json`, and the dock takes a change at once:
  - **Events:** per kind, show or hide, its colour, a smallest amount, a highlight from an amount, and its sound.
  - **Feed:** Twitch and Kick (a channel, or the signed-in one), newest on top or at the bottom, how many it keeps, what going live does (nothing, a divider or a clear), keeping the list after a restart (`activity-events.json`, saved at most 3 s after a change; YouTube's events aren't kept, as the privacy policy promises), unread marks and gift bomb recipients.
  - **Look:** text size, spacing, the time (off, 12-hour, 24-hour, time ago), the platform icon, the tag, the colour bar, alternate rows, messages and how many lines, the toolbar, and the background and text colours (the OBS theme's by default).
  - **Sound:** on or off, Chime, Low or an uploaded `.wav` (`activity-sound.wav`), its volume, and how often at most. It's played by Ears, so only you hear it.

## Goals

A goal counts what you pick from Twitch, Kick and YouTube together, and a **Sintools Goal** source shows it as a bar or a ring. A goal is kept apart from the sources that show it: every source showing it, in every scene, looks the same, and it keeps counting while no source shows it. Its progress survives OBS closing (`goal-state.json`).

- **What counts:** follows, subs, Bits/Kicks/Super Chats, raids, redemptions and charity, each with its own weight per platform. 1 counts it once, 0 leaves it out, and a money goal puts what each is worth (a Twitch sub 2.50, a Bit 0.01). Options:
  - whether resubs count;
  - how Tier 2 and 3 subs count (1 each, Twitch's sub points 2 and 6, or by price 2 and 5);
  - whether a raid counts once or by its viewers;
  - which rewards count;
  - whether it starts from your follower totals, kept in sync every 3 minutes;
  - whether it counts only while you're live.

  One setting for every goal can take Twitch and Kick from another channel instead of the signed-in one.
- **Where it comes from:**
  - Twitch and Kick events come from the Activity dock's collector (`act::Collector`). Goals run their own collector, and only while some goal counts Twitch or Kick.
  - YouTube comes from the YouTube reader (Sintools', or OBSPETS' when it reads your channel; see Chat+): Super Chats, Super Stickers, memberships and new subscribers, on the `sintools_chat_broadcast` signal. Lines older than 2 minutes are skipped, and ids are counted once.
  - Follower totals come from Helix `channels/followers` (Twitch, with the sign-in) and `kick.com/api/v2/channels/<slug>` (Kick).
- **The goal:**
  - A target, and milestones with names. A passed milestone's name turns bright; the ones still to come stay dim.
  - The bar fills to the target, or to the next milestone.
  - When it's reached, it stays full or starts over (`{laps}` counts the times).
  - It can go back to 0 each stream. A restart or a dropped stream isn't a new stream if you were live in the last 30 minutes.
  - The step size for − and +.
  - The numbers as a number or as money, with text before and after, decimals and short numbers (1.2K).
- **The look:**
  - Four styles: a bar with the texts over it, the texts inside the bar, one line, and a ring.
  - The fill is one colour, a gradient, or each platform's part in its own colour (Twitch, Kick, YouTube and by hand).
  - The track's colour and outline, the font, its weight, size and shadow (a tight, hard one), and a panel behind it. The numbers keep every digit the same width, so they hold still while they count.
  - By default it's Sintools' own look: one orange, square corners, nothing glowing. Eight ready-made looks to start from: Clean, Platforms, Broadcast, Outline, Onyx, Paper, Minimal and Ring.
  - Effects, all off unless you turn them on: glow, gloss, a shine that sweeps over it now and then, and moving stripes.
- **The texts:** a title, the numbers, a line under the bar, a legend (each platform's part) and the text shown when the goal is reached. They take `{current}` `{target}` `{left}` `{percent}` `{next}` `{nextAt}` `{last}` `{lastAmount}` `{twitch}` `{kick}` `{youtube}` `{manual}` and the rest. A `[ … ]` part is left out when a value in it is empty, as in `[Next: {next} at {nextAt}]`.
- **Motion and sound:**
  - The numbers count up to the new value, and "+5 name" rises over the bar.
  - It can hide when idle and show for a while after a change.
  - Reaching a goal or a milestone brings a flash, confetti if you turn it on, and a sound (the built-in confetti pop `data/sounds/goal-reached.wav`, or an uploaded `.wav`, at its own volume).
  - The source is kept out of the Audio Mixer when it's made, because its only sound is the goal's. Unhide it there if you want a fader.
- **The Goals dock:** each goal's value, with − and +, an amount field and a menu (**Set to…**, **Start over**, **Test**, **Celebrate**, **Sync follower totals**, **Edit**). Hover a value to see its parts by platform and who gave last.
- **Hotkeys:** each source has *add one step*, *take one step off* and *start it over*.
- **Drawn on the GPU** with `data/goals.effect`: the track, the fill, the split, the glow, the ticks, the shine and stripes, and the flash. The texts are drawn with Qt only when they change.
- **Settings page (Goals):** the list of goals, a live preview with the dock's buttons, and the tabs *What counts*, *Goal*, *Look*, *Text* and *Motion and sound*.
  - The preview is the real source, drawn off screen (`/settings/api/goals/preview`).
  - **Test** shows made-up progress for 5 seconds, which is never saved.

## Stream Info

- **Docks → Sintools → Stream Info.** A title, a category, tags, a tick for Twitch, Kick and YouTube, and **Apply**. One line at the bottom says what happened, per platform ("Twitch ✓ · Kick: …"). Hover it for the details.
- **Category:** type 2 letters or more and it suggests categories from the ticked platforms' own search. A category only one of them has says "Twitch only" or "Kick only". You can also type a name and Apply: each platform looks it up.
- **Empty fields are left alone.** An empty title or category isn't sent. Tags are sent only when you've changed them. Commas go between tags (up to 10). Twitch takes letters and numbers only, up to 25 each.
- **YouTube** sets your live broadcast's title, tags and category (the active one, else the next scheduled one). Its API can't set the game, so a game sets the Gaming category and YouTube Studio picks the game; Just Chatting sets People & Blogs, and YouTube's own categories (Music, Education, …) are suggested as "YouTube category". The rest of the video's details (the description, languages) are kept. Titles are cut to 100 characters, without `<` or `>`, and tags to 500 characters in all.
- **When OBS opens** (and when you open the dock, after a minute or more), it fills in what the platforms have now. If the ticked platforms have different titles, or Twitch and Kick different categories, the line says so; hover it to see them. Anything typed and not applied yet is kept.
- **The gear:** sign in and out per platform, reload the current title and category, the last 10 titles (**Recent**), show or hide tags, and **Sintools settings…**.
- Nothing runs while idle: no polling, and every call to Twitch, Kick, YouTube and sindruid.com runs on one worker thread, never on OBS's window thread. One thread also means two token renewals never race (Kick takes each refresh token once).

## Multistream

- **Docks → Sintools → Multistream.** Each destination gets one line with a status dot, its name, live stats and a play/stop button. A live one gets a red **LIVE** tag and a slow ripple on its dot (repainted only while it's live and the dock can be seen). Double-click a line to edit it, or right-click it for its menu. The gear has **Add destination…**, **Start all**, **Stop all** and the encoder it shares.
- **No second encode.** Each destination gets the packets OBS's own stream encoder already made. An extra destination costs one socket and its upload, and no CPU or GPU. The one exception: a destination started before OBS's own stream has gone live once since OBS opened gets its own encoder (a copy of OBS's), and moves onto OBS's once it goes live.
- **Go live with OBS's stream** (on by default): it goes live when OBS's stream does, and ends when you click Stop Streaming. A Twitch drop doesn't end Kick.
- It follows OBS's reconnect, stream delay, bind IP and network settings. libobs reconnects a live output itself. A first connect that fails, or a reconnect that ran out of tries, is retried by the destination: the wait doubles up to 60 s. A refused key or a bad URL isn't retried.
- Kick and Twitch take H.264 only. If OBS's stream encoder is HEVC or AV1, those destinations get their own H.264 encoder.
- **Enhanced Broadcasting (multitrack video)** for a Twitch destination: a checkbox in its edit dialog, with "Video tracks, at most" and "Total bitrate, at most" (both Auto by default). It works like OBS's own (`multistream/multitrack.cpp`, after OBS 31's `MultitrackVideoOutput.cpp`). Each time it goes live, it asks Twitch's `GetClientConfiguration` for the tracks, sending the stream key, this PC's GPU, CPU and Windows version, and OBS's canvas and audio. It encodes every track itself, as one encoder group so their keyframes line up, and sends them all in one enhanced-RTMP connection to the ingest Twitch names. These tracks are its own encoders (one GPU encoder session per track), not OBS's. If Twitch says no, the request fails, or the tracks can't start (usually: not enough free GPU encoder sessions), that run goes out as one ordinary track. The reason shows under the row and in its tooltip. Not ported: OBS's extra canvas, the VOD audio track and Twitch's broadcast performance metrics (BPM isn't in the plugin SDK).
- If OBS's own stream is Enhanced Broadcasting, the other destinations share its top track, but only while OBS's stream is live. A grouped encoder sends nothing until its whole group has started, so at any other time they get their own encoder.
- Hotkeys: Settings → Hotkeys → "Multistream: start all / stop all destinations".
- On exit, every output is force-stopped on its own thread, so one stuck connect doesn't hold OBS up.

## Ads

The native version of the old browser dock (`sources/ad-dock/`), using the plugin's sign-in instead of `config.js`. **Docks → Sintools → Ads**; it fits under **Controls**.

- **Auto ad:** a countdown to Twitch's next scheduled ad, with a bar that fills up toward it. It turns amber under 2 min and red under 30 s, and says *playing* while an ad runs. **Snooze** pushes it back 5 min; the number is how many snoozes are left. Shown when signed in to Twitch.
- **Run Ad:** click once to arm it and again within 3 s to start, so a stray click never runs one. The button next to it cycles the length (30/60/90/120/180 s; Kick alone stops at 90). The gear opens Sintools' settings at the sign-ins. It starts an ad only where you're live right now (Twitch, Kick or both), and says "not live on Kick" instead of an error. After an ad it counts down Twitch's cooldown.
- **Kick line:** how many ad breaks are left, or the one playing. Shown when signed in to Kick.
- **Status line:** when the last ad ran and how much pre-roll-free time is left, or what the platform said when it refused.
- It asks Twitch for the schedule every 30 s (every 5 s near and during an ad) and Kick every 30 s, and only while the dock shows.
- **Signed in before Ads existed:** the dock says to sign out of Twitch (or Kick) and back in, with a **Sign in again…** button that opens the sign-ins, so the token gets the ad scopes (Twitch `channel:edit:commercial`, `channel:read:ads`, `channel:manage:ads`; Kick `ads:read`, `ads:write`). On Kick, the app on sindruid.com's side needs `ads:read` and `ads:write` ticked too.
- The length is kept in `ads.json`.

How often Twitch schedules ads, and for how long, is set in the Creator Dashboard's Ads Manager; Twitch has no API for that.

## Sintools Chat and Sintools Alerts (sources)

These are the native versions of the browser overlays `sources/chat/` and `sources/alerts/`, with the same look. Add them with **+ → Sintools Chat** or **+ → Sintools Alerts**. An empty channel means the one you're signed in to. **Made-up chat** and **Made-up alerts** in their properties are for positioning.

- **No browser and almost no work.** A message or an alert is drawn once with Qt when it arrives, on OBS's UI thread, and uploaded once as a texture. After that, each frame only moves and fades a few quads on the GPU (`data/overlay.effect`). That covers the list sliding up, a line rising in and fading out, the seal's stamp and the strip's wipe. While chat is quiet nothing animates; the only timer is a check every 5 s for chats no source wants any more.
  - An animated emote is one texture per frame, shared by every line that shows it.
  - A line waits up to 1.5 s for its emotes to load, so it never changes size on stream.
  - Only the lines inside the source are drawn.
- **Chat comes from the shared chat code's sockets** (`obs-shared/sintools-chat/twitch.cpp`, `kick.cpp`, which Chat+ uses too), anonymous and read-only. Each channel has one socket, shared by every overlay that shows it, and the socket closes a few seconds after the last of those overlays goes. 7TV (Twitch and Kick), BTTV and FFZ emotes load once per channel.
- **Sintools Chat** is the same chat OBSPETS ships (`obs-shared/sintools-chat/`). Paper, Ink or a custom look: font, size, bold or italic, colors, outline, shadow, a box behind each line or one panel behind them all, its corners, padding and gaps. Names in Twitch colors (made readable), one color or the text's; badges, pronouns, a name line or a colon. Messages kept, fade after, newest at the bottom or the top, left or right, slide, fade or pop. 7TV, BTTV and FFZ emotes (and big ones when a line is only emotes), first-time chatters, highlighted messages, replies, mentions of you and role marks. Hidden chatters (common bots by default), `!commands` shown or not, blocked words (hide the line or mask the word), links hidden, and Twitch, Kick and YouTube in one list. Deleted messages, timeouts, bans and cleared chats go away at once.
  - **One look, shared** (`plugin_config/sintools-chat/look.json`): the settings page (**Chat overlays → On stream**, with a preview the plugin draws) and OBSPETS' settings page both edit it, and every following source changes at once. When OBSPETS is installed too, both pages say "Shared with …". Untick **Use the shared look** in a source's properties to give that one its own. The channels, hidden chatters, emotes and size stay each source's own.
  - **Wait for Auto mod** (with OBSPETS signed in and its Auto mod running) holds each line back until Auto mod has checked it.
- **Sintools Alerts:** two looks, Paper (a red seal stamped beside a paper strip that wipes in) and Onyx (a centered serif name, a red hairline and a small caps line on a dark scrim). Alerts come one at a time; each source picks its look in its properties.
  - **Twitch, from anonymous chat:** subs, resubs, gift subs, gift bombs (one alert), raids and cheers.
  - **Twitch, over EventSub** with the plugin's Twitch sign-in, on one socket for every source: follows, channel-point redemptions, hype trains (start, each new level, end), power-ups (Gigantify, message effects, On-screen Celebrations, custom ones), charity donations and shoutouts. They are the signed-in channel's, whatever channel the source shows. A type the sign-in has no scope for is left out and logged.
  - **Kick:** subs, gifted subs, hosts, Kicks and channel-point redemptions from Kick's chat socket, and follows of the signed-in Kick channel through sindruid.com (Kick's follow webhook, asked every 10 s with the Kick sign-in, as Chat+'s activity feed does).
  - **YouTube**, from the YouTube reader while you're live: Super Chats and Super Stickers (**Super Chat**), new members (**Member**) and gifted memberships (**Gifted memberships**). A source can leave them out in its properties.
  - **Tips and donations** (`src/tips/`, the page's **Alerts → Tips and donations** tab): **Tip** alerts (Extra Life and Streamlabs Charity as **Charity**), also in the Activity dock. A source can leave them out in its properties. Each service is turned on by itself:
    - **Streamlabs**: its Socket API token, over Streamlabs' socket (socket.io).
    - **StreamElements**: its JWT, over StreamElements' Astro socket (`channel.tips`).
    - **Extra Life**: a participant ID (or the page's link), from DonorDrive's public API every 30 s, no sign-in.
    - **Ko-fi, Buy Me a Coffee, Fourthwall and Throne** only send webhooks, so they go through sindruid.com (`streamtools/backend/src/tips.js`). The plugin makes a random key; each webhook address carries half of the key's SHA-256, and the plugin fetches new tips with the key every 8 s. sindruid.com keeps the name, message, amount and what it was for, for a day, and no emails. Ko-fi's verification token, if given, is checked in the plugin. **New addresses** makes a new key. Throne's webhook format isn't published, so it's read loosely and untested.
    - Tokens and the key are kept with DPAPI in `tips.json`. **Test** sends a made-up tip. A tip seen twice (after a reconnect) shows once.
- **Its settings come from the settings page** (**Alerts**), the same for every source, in `settings.json` under `alerts`:
  - **Each kind** (18 of them): on or off, a smallest amount (bits, Kicks, viewers, months, gifted subs, points, hype level, dollars), its line under the name (`{var}` is put in bold, `[ … ]` drops out when a `{var}` in it is empty, `{s}` pluralizes the number before it), Paper's seal, its sound (the look's, none, or an uploaded WAV, MP3, M4A, FLAC or Ogg) and volume, how long it stays, whether it shows the viewer's message, whether a voice reads it out, and a picture, animated GIF or video above it.
  - **Each look:** the accent, text and background colours, the scrim's strength (Onyx), the size, where it sits (across, up and down), the motion (full, fade, none), its speed, and the name's font.
  - **Every alert:** how long it stays, the gap between alerts, the most waiting, viewers' messages and their length, links left out, blocked words (the name shows as "Someone", with no message and no voice), the sound and its volume, and the voice.
  - **The voice** is a Windows one (SAPI; the desktop voices and the newer OneCore ones), made on a worker thread and played after the sound; the alert stays up until it has spoken. A viewer's text is never read as SAPI XML. Each voice is brought to the alert sounds' peak level.
  - The page has a preview the plugin draws, **Test** for each kind (a made-up alert on every source), and **Pause**, **Skip**, **Replay** and **Clear**. Each source also has hotkeys for Skip, Replay and Pause in Settings → Hotkeys.
  - Uploaded sounds and pictures are checked by reading them, then kept in the config folder's `alerts/`; one replaced or removed is deleted.
  - **Alert packs:** a sound that isn't a `.wav` is decoded once with Windows' Media Foundation (`audio.cpp`): MP3, M4A/AAC, FLAC, and Ogg where Windows has the codec. A **WebM** or **MP4** picture plays through a private OBS Media Source (a WebM keeps its transparency; no FFmpeg is linked) and is drawn where the picture goes. It's muted, restarts with each alert, loops, and the alert stays until it has played once. Its size and length come from the file's header (`paint.cpp`, `probe_video`).
  - **From a link…** takes the picture or sound from an https link (`/settings/api/alerts/link`): the file itself, or what a page shares in its `og:` tags (GIPHY's GIF). At most 24 MB and 5 redirects, with the same checks as an upload. Streamlabs' and StreamElements' own alert themes are licensed for their platforms only, so don't take those.
  - Before 0.3.0 each source had its own hold, smallest cheer, sound switch and follows switch. The first source with any of them moves them onto the page once, and every source drops its own.
- **The sound comes out of the source itself.** It has its own fader in the Audio Mixer and comes through whole every time. Before, the browser cut off part of short sounds, and the "Alert SFX" media source had to be restarted over obs-websocket.
  - The built-in sounds are `data/sounds/alert-seal.wav` (Paper) and `alert-hex.wav` (Onyx). A source's properties can also give it one sound file for every alert; a kind's own sound on the page comes first.
  - When an OBSPETS pet in the program scene will answer the alert with its own sound, the alert's sound is left out. This is the page's `petSpeaks` check, done through libobs.
  - The fonts both looks use (Zhi Mang Xing, Cormorant Garamond; SIL Open Font License, in `data/fonts/`) are loaded with the plugin, so the looks are the same on every PC.
- **Next to OBSPETS:** both plugins build in the same chat (`sintools_chat`). Sintools registers it; OBSPETS registers it only when Sintools isn't installed, so the + menu never shows it twice. With OBSPETS installed it's **Sintools Chat (OBSPETS)** either way, so it's clear the pets use it. A pet sits on any Sintools Chat and pulls lines out of it, whichever plugin draws it, over the source's `sintools_chat` proc.
  - Sources from before the rename still load, hidden from the + menu: `sindruid_chat` and `sindruid_alerts` (0.3.0, as Sindruid Tools) and OBSPETS' old browser chat, `obspet_chat`.
  - Up to 0.3.0 the plugin was **Sindruid Tools** (`sindruid-tools.dll`). Its settings move from `plugin_config/sindruid-tools` to `plugin_config/sintools` the first time this version loads, and the installer removes the old folder.
- **Moving the scenes over:** `python tools/obs/native-overlays.py --write`, run with OBS closed, turns the Chat Overlay and Alert Overlay browser sources into these sources. It keeps their names, sizes, filters, volume and place in every scene, and turns the page's URL parameters into settings. A chat page whose address set a look keeps it as the source's own; the others take the settings page's.

## Hex Wave and Sintools Hex Backdrop

The Onyx hex menu handoff (from Onyx2D-Small's main menu), as a transition and a source. They replace the browser page `sources/menu-backdrop/`, the obs-shaderfilter transition `transitions/hex-wave.shader` and the Lua script that drove it; the repo's top README describes the look and the modes.

- **Sintools Hex Backdrop** (source): the animated hex lattice with its sweep, twinkling cells and tracers. One full-screen pass and one draw of about 40 quads a frame (`data/hex/backdrop.effect`), only while it's on screen. It has no tick, so it costs nothing while hidden. Palette: Onyx (teal, blue, violet) or Crimson (black and red).
- **Hex Wave (Sintools)** (transition): any scene holding a Sintools Hex Backdrop is a menu scene. Going into one, hex cells pop in already showing the live backdrop. Leaving one, the UI fades out and the backdrop's own cells spin away. Between two, only the UI fades. Between two other scenes, cells cover and then reveal. The transition also fades each menu scene's UI (a private Color Correction filter, "Onyx UI Fade", or the source's own "Ink Reveal" filter), restarts the two sound sources on the wave's beats, and carries a wave over when you switch mid-way. Its tick does nothing unless a handoff is running.
- Both draw the lattice on OBS's frame clock, so the cells land on the backdrop's lines exactly.
- Only the run on program fades the UI and plays the sounds. The preview in the transition's Properties, and a scene item's show or hide transition, only draw.
- Carrying a wave over mid-switch needs OBS 32.1 or newer. From 32.1, a new switch first cuts the running one to its destination, so the wave starts from what's on screen.
- **Moving a collection over:** `python tools/obs/native-hex.py --write`, with OBS closed (see the script).

## Sintools Direct Mic (source)

Your mic from **AudioCleaner** straight into OBS, with no virtual cable. AudioCleaner is Sindruid's Windows mic cleaner (AI noise removal, a room-noise cleaner, low cut, gate, compressor). It isn't released yet, so the settings page's **Direct Mic** card says so, with no link. Link it there once AudioCleaner is out.

- **Setup:** the card's **Add to audio mixer** button (`POST /settings/api/directmic/mixer`) puts a Direct Mic in the first free Mic/Aux slot of Settings → Audio. A source there is in the mixer without being in any scene, and OBS saves it with the scene collection. If a Direct Mic already exists (say, in a scene) that one is used, because two would play the voice twice.

- **How:** AudioCleaner still plays the clean mic into its virtual cable for Discord and other apps. It also writes every cleaned 10 ms block into shared memory (`Local\AudioCleaner.DirectMic`), stamped with the moment it was spoken: the mic's own capture time, less the cleaning's delay. The source reads that on one thread that waits on AudioCleaner's event, and hands it to OBS with those timestamps.
- **Why:** it skips the cable's output buffer and a Windows audio engine pass. And OBS places the voice when it was said, not when it arrived, because a WASAPI source with *Use device timestamps* off stamps arrival less the packet length. Measured on this PC against the cable (Safety buffer None) on the same samples: the voice gets to OBS 22 ms sooner, and OBS places it 37 ms closer to when it was spoken.
- **Clock drift:** the mic runs on its own crystal (the AT2020USB+ is 43 ppm off the PC, about 2.6 ms a minute) and OBS counts samples. The reader keeps a sample clock. When the clock is more than 1 ms off the stamps, it adds or drops up to 24 samples in a near-silent block, or one sample a block over speech once it's 5 ms off. More than 60 ms off, it starts the clock over (logged).
- **USB timestamps:** WASAPI says a capture packet's timestamp is its first frame's, but the AT2020USB+ stamps the end. A packet arrived ~3 ms after its stamp. So AudioCleaner takes the packet length off a stamp that is less than a packet old.
- **The contract:** the shared memory's layout is in AudioCleaner's `src/AudioCleaner/Core/DirectMicFeed.cs` and in `src/directmic/directmic.cpp`. Change both together and bump the version. A reader that sees another version says so in the log and waits.
- **Status:** the source's properties and the settings page (`GET /settings/api/directmic`) show whether AudioCleaner is feeding and how many ms after you speak your voice gets to OBS.

## Screen overlay

Your chat in a see-through window over your game, drawn by Sintools itself (`src/screen/`): no second app and no browser. Your stream can't see it, even with Display Capture.

- **Turn it on** from OBS's **Tools → Sintools: Screen overlay** (ticked while it's on), Chat+'s gear menu (**Screen overlay: On / Off / Move**), or the settings page (**Chat overlays → Screen chat → Screen overlay**). The first time, it comes up ready to place: a dashed frame with made-up chat in it. Drag it, then right-click it and **Lock it here**, and the real chat takes over. It's always on top, clicks go through it to the game, and it never takes the game's focus.
- **Hide it from your stream** (on by default) asks Windows to leave the window out of every capture (`SetWindowDisplayAffinity`, `WDA_EXCLUDEFROMCAPTURE`, Windows 10 2004 or newer). You still see it, but OBS (Display Capture too), Discord's screen share and screenshots don't. If Windows refuses, the card says so.
- **Place it** with **Move and resize**, or with the hotkey **Sintools: move or resize the screen overlay** (OBS Settings → Hotkeys) mid-game. Then it gets a dashed frame: drag it, drag its corner, and right-click it to lock it, hide it from captures, show made-up chat, edit its look or close it. **Sintools: show or hide the screen overlay** is the other hotkey.
- **Moderate from it** with **Moderate** on the settings page, or the hotkey **Sintools: moderate from the screen overlay**. Then clicks land on it instead of the game, and a click on a message opens Chat+'s viewer card in the overlay: **Delete**, **1m**, **10m**, **1h**, **24h**, **Warn**, **Ban** (click twice), **Unban** and **Pop out**. It acts as your signed-in account, with the same calls as the dock (`src/screen/mod.cpp`, through `cp::Api`). Your own messages can only be deleted, and Kick has no warnings. YouTube lines can't be moderated.
  - **No typing:** the overlay never takes the game's keyboard, so a warning's reason comes from a short list. To type one, or to send messages, use the dock, or Screen chat's moderation link (below), which can take typing.
  - **The card is part of the overlay window**, not a window of its own, so it's hidden from captures along with it. It has no tooltips for the same reason, because a tooltip is a window of its own. The right-click menu (while you place it) is a window of its own, so it gets the same "hide from captures" setting.
  - **It stops by itself:** click **Done** on its bar, press the hotkey again, or leave the mouse off it for a minute. Then clicks go through to the game again.
  - **How it knows the message:** the chat source answers `hit {x, y}` with the line under the mouse: its id, the chatter, platform, channel and text (`obs-shared/sintools-chat/pet-link.hpp`).
- **It's a Sintools Chat**, a private one that no scene holds: the shared look (**Same as on stream**), or **Its own**, which **Edit its look** opens in OBS's Properties. Its size is the window's, in screen pixels.
- **How it draws:** OBS's graphics thread renders that source into a texture (at most 30 times a second), reads it back a frame later, and hands the window the pixels only when they changed. Quiet chat costs almost nothing.
- **Like every overlay app**, it shows over borderless or windowed games, not over exclusive fullscreen.

## Screen chat

Chat+'s chats over your game, for your eyes only. It's a link for an app that shows a web page on top of a game, like [Transparent Twitch Chat Overlay](https://github.com/baffler/Transparent-Twitch-Chat-Overlay) (tick **Custom URL**, paste the link).

- **Turn it on** in the settings page: **Chat overlays → Screen chat**. It gives the link (`http://127.0.0.1:<port>/`), **Copy**, and **Try it** (made-up messages).
- **Its look is your stream's** (**On stream**: the same chips, text size, messages, fade, side and `!commands`) until you pick **Its own**. Then it has a look of its own, which can also be text only (no chips, a soft shadow). The link never changes with the look: the page asks the plugin every 3 s and takes a new look at once (new chips start it over). For a second window that differs, the link takes `?look=ink|paper|bare`, `?size=`, `?max=`, `?fade=`, `?align=` and `?commands=1` over the settings, and `?test=1` for made-up messages.
- **It shows what Chat+ shows**: the chats under **Chats** (a typed channel, else the signed-in one), without Chat+'s hidden users and the usual bots, with 7TV, BTTV and FFZ emotes when Chat+ has them. It starts over when the chats change.
- **Moderate from it** (off by default): turn on **Moderate from it**, and the card gives a second link, the first one with `?mod=<key>`. Paste that one into the app instead, and use the app's "interact" mode, its hotkey that stops clicks going through the window. A click on a message then opens Chat+'s viewer card in the page: **Delete**, the timeouts, **Warn** (a listed reason or a typed one), **Ban** (click twice), **Unban** and **Pop out** (it opens in your browser). `?test=1` on that link pretends: nothing is sent.
  - The page sends each one as `POST /mod`, with the key in an `X-Sintools-Mod` header. The plugin does it as your signed-in account, with the dock's calls. The token stays in OBS.
  - The page names only the chatter and the message. The plugin works out the channel itself: the one the page shows on that platform. So the link can moderate only the chats it shows, and only what the viewer card can do.
  - **New link** makes a new key, and the old link stops working. Turning it off stops the key working too. The key is saved encrypted (DPAPI) in `server.json`.
- **It reads Twitch and Kick itself**, anonymously (`data/chat/twitch.js`, `kick.js`), like the on-stream chat. The plugin gives it Kick's ids too, for when kick.com won't answer the app it's in.
- **The first link is safe to leak.** It runs on a port of its own, so it's another origin than the settings page: nothing on it can read the settings page's API or the key, even if a chat message got a script into it. It answers only `127.0.0.1` (a leaked link opens nothing anywhere else), holds no key, and serves only public things (the page, the chat scripts, which channels, Chat+'s hidden users and the look). Its Content-Security-Policy lets it load scripts only from itself and talk only to Twitch, Kick and the emote services. Every name and message goes in as text, never HTML.
- **The moderation link isn't safe to leak, so keep it off stream.** Its key lets a page on this PC moderate the chats it shows. Nothing more: it can't reach the settings page's API, the settings key or the sign-in.
  - `/mod` takes the key only from that header, only with this port's own `Origin` and only as JSON. Another site's page would have to ask the browser first (CORS), and the port says no. A request without the right key, or while moderating is off, gets a 403 before its body is read.
  - What the page sends is checked: plain short ids and a login, only Twitch and Kick, only the viewer card's actions. It never runs a Twitch or Kick API call of the page's choosing.
- **It keeps its port** between runs (`server.json`), and the page server starts with OBS while Screen chat is on, so the link works without the settings page being opened. If another program took the port, the card shows the new link.
- **Your stream won't show it** while OBS captures the game with Game Capture and the game runs borderless windowed. Display Capture and Window Capture of the desktop do show it.

## Signing in

It uses a Stream Tools account on sindruid.com, like OBSPETS. Stream Tools holds the Twitch, Kick and YouTube app secrets, so the plugin holds none.

1. **Sign in** (on the settings page, in the Chat+ dock or in Stream Info's gear) opens sindruid.com in your browser. It shows a code, and the settings page shows the same code.
2. Twitch, Kick or Google asks you to allow Sintools: managing the stream info, reading and moderating chat, and running ads (Twitch and Kick). For YouTube that's seeing your channel, live chat, Super Chats, members and new subscribers, changing the stream's title and tags, and moderating and chatting as you. The full scope list is the `sintools` product in `streamtools/backend/src/products.js`.
3. Within a few seconds the settings page and the docks say you're signed in.

It shows as its own "OBS on <PC>" under **Your OBS** on the account page. Tokens are renewed through sindruid.com when they run out.

## Updates

The settings page checks sindruid.com (`/streamtools/api/sindruidtools/update`) and shows an update card when there's a newer version. Installed with the installer, **Update** downloads the new installer, checks its SHA-256, closes OBS gracefully, updates it and opens OBS again. Installed by hand, the card only says a new version is out. Clicking the version at the bottom of the page checks again.

## Where things are kept

`%APPDATA%\obs-studio\plugin_config\sintools\`:

- `account.json`: the sign-in (the Stream Tools install token and the Twitch, Kick and YouTube tokens), encrypted with Windows DPAPI, so only this Windows account on this PC can read it.
- `settings.json`: the Chat+ settings (`chat`), the chat overlays' look (`overlay`: the stream's, Screen chat's own, and whether it uses its own) and Sintools Alerts' (`alerts`).
- `alerts/`: the sounds, pictures and videos uploaded on the settings page's Alerts card (or taken from a link).
- `tips.json`: Tips and donations: each service on or off, the Streamlabs and StreamElements tokens, Ko-fi's verification token and the webhook key (all DPAPI), and the Extra Life participant.
- `streaminfo.json`: Stream Info's ticks, whether tags show, and recent titles.
- `targets.json`: the Multistream destinations and hotkeys. Stream keys are encrypted with DPAPI.
- `ads.json`: the Ads dock's ad length.
- `activity.json`: the Activity dock's settings. `activity-events.json`: the events it keeps between restarts. `activity-sound.wav`: its uploaded sound.
- `goals.json`: the goals and how they look. `goal-state.json`: their progress and when you were last live. `goals/`: their uploaded sounds.
- `screen-overlay.json`: the Screen overlay's switches, place and hotkeys (show or hide, move, moderate), and its chat's settings (`source`).
- `server.json`: the local page server's port and key (DPAPI), so the docks' addresses stay the same between runs, whether Screen chat is on and its port, and whether moderating from it is on and its moderation key (DPAPI).

The first time it loads, it copies `plugin_config\streaminfo\settings.json` and `plugin_config\multistream\targets.json` from the old plugins. The old sign-in isn't copied (it belonged to another Stream Tools product), so sign in again once.

## Build, package and test

It uses the same obs-plugintemplate setup as OBSPETS (OBS 31.1.1 sources, obs-deps and Qt6 2025-07-11). `.deps` can be a junction to `obspet/plugin/.deps` to skip the download (PowerShell: `New-Item -ItemType Junction -Path .deps -Target ..\..\obspet\plugin\.deps`).

```bash
cmake --preset windows-x64
cmake --build build_x64 --config RelWithDebInfo
python tools/package.py --build     # dist/Sintools-<version>-setup.exe and -windows-x64.zip
```

The version is in `buildspec.json`. `package.py` needs Inno Setup 6.7+ for the installer, and a `--source-url` for a public build (it's GPL, and this repo is private). `tools/installer/make-art.py` draws the installer's icon and pictures.

For testing, use a portable OBS copy (not the real install):

- `SINTOOLS_BACKEND=http://127.0.0.1:8799`: a local `wrangler dev` of `streamtools/backend` instead of sindruid.com.
- `SINTOOLS_YOUTUBE_API=http://127.0.0.1:8798`: a fake YouTube Data API instead of googleapis.com (Chat+, the YouTube reader and Stream Info).
- `SINTOOLS_NO_BROWSER=1`: the sign-in page's address goes to OBS's log instead of the browser.
- `SINTOOLS_PAGES=<folder>`: serve the pages from that folder (live edits) instead of `data/`. The page server also starts with OBS then, and while Screen chat is on; otherwise it starts when the settings page opens.
- `SINTOOLS_CHAT_TEST=1`: Chat+ opens its dock and shows a made-up chat. Nothing goes to Twitch or Kick: mod actions and sending play back what the platform would send.
- `SINTOOLS_ADS_TEST=1`: the Ads dock floats open with a made-up schedule and Kick status. Run Ad and Snooze only pretend; nothing goes to Twitch or Kick.
- `SINTOOLS_ACTIVITY_TEST=1`: the Activity dock floats open and gets a made-up event every 1.5 s. Any other value only floats it open.
- `/settings/open` on the page server redirects to the settings page with its key.

## Layout

| File | What |
|---|---|
| `src/plugin-main.cpp` | Loads the module, adds the docks, the Tools menu item, and follows OBS's events. |
| `src/settings.cpp` | The Chat+ settings, the settings page's API, moving old settings in, the chime. |
| `src/chat/chat.cpp` | The Chat+ dock in OBS: made, started, told about settings and sign-ins, stopped. |
| `src/chat/panel.cpp`, `session.cpp`, `session_ui.cpp` | Chat+'s widgets, and the chat itself (lines, moderation, the activity feed, the card, commands). |
| `src/chat/view.cpp` | The chat list, drawn by hand. |
| `src/chat/api.cpp` | Moderation and API calls as the signed-in channel. |
| `src/ads/dock.cpp` | The Ads dock (its calls go through Chat+'s `api.cpp`). |
| `src/activity/` | The Activity dock (`dock.cpp`: the list, the toolbar and menus), what it hears (`collect.cpp`), and its kinds, settings and the settings page's side of them (`activity.cpp`). |
| `src/goals/` | Goals: the goals, counting, their files and the settings page's side (`goals.cpp`), the Sintools Goal source and its off-screen preview (`source.cpp`, drawn by `data/goals.effect`), and the Goals dock (`dock.cpp`). |
| `../../obs-shared/sintools-chat/` | Sintools Chat, shared with OBSPETS (which builds a copy, `tools/sync-shared-chat.py`): the source (`engine.cpp`), its look (`look.cpp`), the chat sockets (`feed.cpp`, `twitch.cpp`, `kick.cpp`, `ws.cpp`), drawing a line with Qt (`chat-paint.cpp`) and on the GPU every frame (`gfx.cpp`, `data/overlay.effect`), and the pets' calls (`pet-link.hpp`). Chat+ uses its Twitch, Kick and WebSocket code too, and its images (`images.cpp`), worker threads (`async.cpp`), HTTP over OBS's libcurl (`net.cpp`) and helpers (`util.cpp`). |
| `src/overlay/` | Sintools Alerts (`alert-source.cpp`, `paint.cpp`, `audio.cpp`, `alerts.hpp`), the EventSub socket and Kick follows (`events.cpp`), and what Sintools Chat asks this plugin for (`provider.cpp`: the sign-ins and channel badges). |
| `src/ears.cpp` | The sound only you hear, and the obs-websocket vendor. |
| `src/hex/` | Hex Wave (`wave.cpp`: the transition and the handoff it drives) and Sintools Hex Backdrop (`backdrop.cpp`), drawn by `data/hex/*.effect`. |
| `src/directmic/` | Sintools Direct Mic: reads AudioCleaner's shared-memory feed and hands it to OBS with its timestamps (`directmic.cpp`). |
| `src/streaminfo/` | The sign-in (`service.cpp`: device sign-in, token renewal, the worker thread, Twitch, Kick and YouTube calls) and the Stream Info dock. |
| `src/tips/` | Tips and donations (`tips.cpp`): Streamlabs, StreamElements, Extra Life, and the webhook sites through sindruid.com, for Sintools Alerts and the Activity dock. |
| `src/youtube/` | The YouTube reader: your live chat and new subscribers while you're live, unless OBSPETS reads the same channel, sent to every listener on `sintools_chat_broadcast`. |
| `src/multistream/` | The destinations (`targets.cpp`), Enhanced Broadcasting (`multitrack.cpp`) and the Multistream dock. |
| `src/core/` | The local page server (and Screen chat's port) and the updater. |
| `data/chat/` | The browser version of Chat+ that the native dock replaced. Only its `twitch.js` and `kick.js` are still used, by Screen chat. |
| `src/screen/` | The Screen overlay: its window, the capture setting, the graphics-thread readback of its private Sintools Chat, and its viewer card (`screen.cpp`). The moderating both it and Screen chat's moderation link do (`mod.cpp`). |
| `data/screenchat/` | Screen chat's page. |
| `data/settings/`, `data/update/` | The settings page, and its update and uninstall parts. |
| `tools/` | Packaging and the installer. |

The backend side is `streamtools/backend/src/sintools.js` (the update check), the `sintools` product in `products.js` and the page in `pages.js`.
