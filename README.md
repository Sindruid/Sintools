# Sintools

> **Download Sintools** at [sindruid.com/streamtools/sintools](https://sindruid.com/streamtools/sintools). This repository is the source code only.

An OBS Studio plugin for Windows (OBS 32+). Its docks and sources are native Qt and GPU drawing, with no browser.

**Docks**, all under **Docks → Sintools**:

- **Chat+**: Twitch, Kick and YouTube chat in one dock, with moderation, an activity feed and a chat sound only you hear.
- **Activity**: follows, subs, gifts, raids, cheers, tips and the rest, in a list of their own.
- **Stream Info**: title, category and tags on Twitch, Kick and YouTube at once.
- **Multistream**: more destinations (Kick, YouTube, Facebook, any RTMP, RTMPS, SRT or RIST server) without encoding again.
- **Ads**: run an ad on Twitch and Kick at once; see and snooze Twitch's next auto ad.
- **Goals**: every goal's progress, with − and + and amounts added by hand.

**Sources:** Sintools Chat, Sintools Alerts, Sintools Goal, Sintools Direct Mic and Sintools Hex Backdrop, the **Hex Wave** transition, and the Ink Reveal and Countdown filters. **Backgrounds & Transitions** on the settings page sets up Starting Soon, Be Right Back and Ending scenes and the transition in one click. **Screen overlay** and **Screen chat** put your chat over your game. **Share window** puts your stream in a window of its own, with its sound, to share in Discord.

**Tools → Sintools: Settings** opens the settings page in your browser: sign-ins, every setting with live previews, search (`/`), updates and Uninstall.

Sintools replaces the older `streaminfo`, `multistream` and `ears` plugins. The installer removes them, and their settings move in the first time it loads.

## Chat+

- **Native Qt.** Only the lines in view are painted, and emotes and badges are decoded once, at the size they're drawn (48 MB budget). Twitch (anonymous IRC) and Kick (Pusher) use Windows' WebSockets (WinHTTP), because OBS ships neither Qt WebSockets nor Qt TLS. Everything else uses OBS's libcurl.
- **Signed out**, it reads any channel you type, anonymously.
- **Typing:** Tab completes names and emotes. These run in the dock: `/ban`, `/timeout user [10m] [reason]`, `/unban`, `/untimeout`, `/warn`, `/user`, `/clear`, `/slow`, `/followers`, `/subscribers`, `/emoteonly`, `/uniquechat` (each with an `…off`), `/marker` and `/help`. Kick and YouTube have APIs only for bans and timeouts, and YouTube lifts only bans made from this OBS.
- **Viewer card** (click a line): Delete, timeouts, Reply, Warn, Ban, Unban, their last messages and Pop out. Hold Shift over a line for Delete, 10m and Reply.
- **YouTube**, your own channel while you're live: Super Chats, Super Stickers, members, milestones, gifted memberships and Jewels, each in its own color, and new subscribers in the activity feed. Sending and moderating need Sintools' own YouTube sign-in. Messages are 200 characters at most, and a reply starts with `@name`.
- **One YouTube reader per channel** (`src/youtube/`): if OBSPETS is signed in to the same channel, it reads and Sintools takes its lines; otherwise Sintools reads. The reader finds the signed-in channel's live stream on its public `/live` page and reads chat the way YouTube's own chat page does (`obs-shared/sintools-chat/yt-web.cpp`), so reading uses none of the Data API's daily quota. Only new subscribers (1 unit a minute while live), sending and moderating use the Data API. A delete first finds the message's Data API id (5 units), because the chat page's ids are different. Every listener (Chat+, Activity, Goals, Sintools Chat) gets them on the `sintools_chat_broadcast` signal.
- **Options:** a 24-hour clock, alternating rows, deleted messages removed instead of struck through, chat holding still under the pointer, highlight words, and viewers and uptime while live.
- **Chat sound:** after a quiet spell or for every message (at most every 3 s), on the monitoring device (Ears, below). **Wait for OBSPETS Auto Mod** (`soundAutomod`, off by default) holds a chat line's sound until Auto mod has left it, and drops it for a line Auto mod deletes, which then doesn't end the quiet spell either. It waits only while Auto mod is running. With no answer in time, the sound plays anyway.

### Ears

Chat+'s and Activity's sounds play through **Ears**: one private media source per file, in no scene, on no audio track, hidden from the Audio Mixer, and monitored. They reach only the monitoring device (Settings → Advanced → Audio Monitoring Device), so the stream hears them only if something records that device. OBSPETS plays its "only you" sounds the same way.

Ears keeps the old Ears plugin's obs-websocket vendor:

```js
CallVendorRequest {
  vendorName: "ears", requestType: "Play",
  requestData: { file: "C:/.../chat-sound.wav", volume: 0.64 }
}
// responseData.responseData: { ok: true }, or { ok: false, error: "file not found" }
```

## Activity

One line per event (time, platform, a colored tag, who and what, and the viewer's message), for when chat moves too fast to spot them.

- **Events:** Twitch and Kick follows, subs, resubs, gift subs, gift bombs, raids, Kick hosts, cheers, Kicks, channel-point redemptions and automatic rewards, hype trains, power-ups, charity, shoutouts, ad breaks, watch streaks and first messages. YouTube subscribers, Super Chats, Super Stickers, members, milestones, gifted memberships and Jewels. Tips. Amounts show in their own currency; the minimum and highlight settings compare a rough US dollar value.
- **No sockets of its own.** It hears what Sintools Alerts hears (anonymous chat, Twitch EventSub for the signed-in channel, Kick follows through sindruid.com) and the YouTube reader.
- **The dock:** search, filters (each kind, unread, highlighted), Mark all read, Pause, Test event and Clear. Right-click a line to replay its alert, copy it, open the channel or remove it.
- **Settings** (`activity.json`): per kind, shown or not, a color, a minimum, a highlight threshold and a sound. The channels, the order, how many it keeps, what going live does, keeping events across restarts (never YouTube's), and the look. The sound (Chime, Low or your own `.wav`) plays through Ears.

## Goals

A goal counts what you pick from Twitch, Kick and YouTube together. A **Sintools Goal** source shows it as a bar or a ring. Every source showing a goal looks the same, the goal keeps counting while none shows it, and its progress survives OBS closing.

- **What counts:** follows, subs, Bits / Kicks / Super Chats, raids, redemptions and charity, each weighted per platform (1 counts it once, 0 leaves it out, and a money goal uses values like 2.50 for a Twitch sub and 0.01 for a Bit). Options for resubs, Tier 2 and 3 subs, raid viewers, which rewards count, starting from your follower totals, counting only while live, and reading another channel.
- **The goal:** a target and named milestones. Reached, it stays full or starts over (`{laps}` counts the times). It can reset each stream; a restart within 30 minutes of being live isn't a new stream.
- **Look:** four styles (a bar with the text over it, the text inside it, one line, a ring), a solid, gradient or per-platform fill, the font and a panel, and optional glow, gloss, shine and stripes. Eight presets: Clean, Platforms, Broadcast, Outline, Onyx, Paper, Minimal and Ring.
- **Text:** a title, the numbers, a line under the bar, a legend and a reached text, with `{current}` `{target}` `{left}` `{percent}` `{next}` `{nextAt}` `{last}` `{lastAmount}` `{twitch}` `{kick}` `{youtube}` `{manual}` and more. A `[ … ]` part drops out when a value in it is empty, as in `[Next: {next} at {nextAt}]`.
- **Motion and sound:** the numbers count up and "+5 name" rises over the bar. It can hide when idle. A goal or milestone reached brings a flash, optional confetti and a sound (built in or your own `.wav`). The source starts hidden from the Audio Mixer.
- **Goals dock:** each goal's value with − and +, an amount field, and Set to, Start over, Test, Celebrate, Sync follower totals and Edit. Hover a value for its parts by platform.
- **Hotkeys** per source: add a step, take a step off, start over.
- Drawn on the GPU (`data/goals.effect`). The text is drawn with Qt only when it changes.

## Stream Info

A title, a category and tags for Twitch, Kick and YouTube, sent with one **Apply**. A line at the bottom says how each platform answered.

- Categories are suggested from the ticked platforms' own search. Empty fields aren't sent, and tags (comma-separated, up to 10; Twitch takes letters and numbers, 25 each) only when changed.
- YouTube updates the live broadcast, else the next scheduled one. Its API can't set a game, so a game sets the Gaming category (YouTube Studio picks the game) and Just Chatting sets People & Blogs. Titles are cut to 100 characters and tags to 500 in all.
- When OBS opens, it fills in what the platforms have now and says where they differ. **Recent** keeps the last 10 titles.
- No polling. Every platform call runs on one worker thread, never OBS's UI thread, so two token renewals never race.

## Multistream

Each destination gets a line with its status, live stats and start / stop.

- **No second encode.** Destinations reuse the packets OBS's stream encoder already made, so each costs only its upload. One started before OBS's stream has been live since OBS opened gets a copy of the encoder until then. Twitch and Kick take H.264 only, so with an HEVC or AV1 stream encoder they get their own H.264 encoder.
- **Go live with OBS's stream** (default): a destination starts with OBS's stream and ends when you click Stop Streaming. A Twitch drop doesn't end Kick.
- **Audio track** for each destination: by default it sends the same track as OBS's stream. If you pick another of OBS's 6 tracks, it sends that track instead, for example one without the music so the music stays off YouTube. The video still comes from OBS's encoder. Only the sound is encoded again (AAC, on the CPU), once per track, shared by every destination that uses that track.
- It follows OBS's reconnect, stream delay, bind IP and network settings. A failed connect retries, doubling the wait up to 60 s; a refused key or a bad URL doesn't.
- **Enhanced Broadcasting** (multitrack video) for a Twitch destination, after OBS 31's own. Going live, it asks Twitch's `GetClientConfiguration` for the tracks (sending the stream key, this PC's GPU, CPU and Windows version, and OBS's canvas and audio settings), encodes them as one group on its own GPU encoders, and sends them on one enhanced-RTMP connection. If that fails, it goes out as one track and says why. Not ported: the extra canvas, the VOD audio track and BPM.
- If OBS's own stream uses Enhanced Broadcasting, the other destinations share its top track while it's live.
- Hotkeys: start all, stop all.

## Ads

- A countdown to Twitch's next scheduled ad, with **Snooze** (5 minutes; the button shows how many are left).
- **Run Ad** (click twice within 3 s) runs an ad wherever you're live right now, 30 to 180 s (Kick up to 90), then counts down Twitch's cooldown.
- Kick's remaining ad breaks, and how much pre-roll-free time is left.
- It asks only while the dock shows: Twitch every 30 s (every 5 s around an ad), Kick every 30 s.
- Needs the ad scopes (Twitch `channel:edit:commercial`, `channel:read:ads`, `channel:manage:ads`; Kick `ads:read`, `ads:write`). A sign-in from before Ads existed is asked to sign in again.
- How often Twitch schedules ads is set in the Creator Dashboard's Ads Manager. Twitch has no API for it.

## Sintools Chat and Sintools Alerts

Chat and alerts on stream, as native sources (**+ → Sintools Chat**, **+ → Sintools Alerts**). Each message or alert is drawn once with Qt and uploaded as a texture. After that, each frame only moves and fades a few quads on the GPU (`data/overlay.effect`), and nothing animates while chat is quiet. Sintools Chat shows the channel you type, and an empty box means the signed-in one. Sintools Alerts always uses the signed-in Twitch and Kick channels. Its channel box is shown only for a platform you aren't signed in to, so a typo can't point it at an empty chat. **Made-up chat** and **Made-up alerts** help with positioning.

### Sintools Chat

The same chat OBSPETS ships (`obs-shared/sintools-chat/`).

- Twitch, Kick and YouTube in one list. Twitch and Kick are read anonymously, on one socket per channel shared by every source. 7TV, BTTV and FFZ emotes.
- Paper, Ink or a custom look (font, colors, outline, shadow, a box per line or one panel), readable name colors, badges, pronouns, and slide, fade or pop.
- Filters: hidden chatters (common bots by default), `!commands`, blocked words (hide the line or mask the word) and links. Deleted messages, timeouts, bans and cleared chats go at once.
- **One shared look** (`plugin_config/sintools-chat/look.json`), edited from Sintools' or OBSPETS' settings page. Untick **Use the shared look** to give a source its own.
- **Wait for Auto mod** (with OBSPETS' Auto mod running) holds each line back until Auto mod has checked it.
- Both plugins build it in. Sintools registers it, and OBSPETS only when Sintools isn't loaded; with both installed, OBS lists it once, as **Sintools Chat (OBSPETS)**. Old ids still load, hidden: `sindruid_chat` and `sindruid_alerts` (Sindruid Tools 0.3.0) and `obspet_chat`.

### Sintools Alerts

One alert at a time, in Paper (a red seal stamped beside a paper strip) or Onyx (a centered serif name on a dark scrim).

- **Twitch:** subs, resubs, gift subs, gift bombs, raids and cheers from chat. Follows, redemptions, hype trains, power-ups, charity and shoutouts over EventSub, for the signed-in channel.
- **Kick:** subs, gifted subs, hosts, Kicks and redemptions from chat. Follows through sindruid.com.
- **YouTube:** Super Chats, Super Stickers, members and gifted memberships.
- **Tips and donations** (`src/tips/`): Streamlabs (Socket API token), StreamElements (JWT), Extra Life (a participant ID, every 30 s), and Ko-fi, Buy Me a Coffee, Fourthwall and Throne (untested) through a webhook relay on sindruid.com. The relay keeps the name, message, amount and what it was for, for a day, and no emails. Tokens are kept with DPAPI in `tips.json`.
- **Each of the 18 kinds:** on or off, a minimum, its line (`{var}` in bold, `[ … ]` drops out when empty, `{s}` pluralizes), sound and volume, how long it stays, the viewer's message, a voice, and a picture, GIF or video.
- **Media:** sounds in WAV, MP3, M4A, FLAC or Ogg (decoded once with Media Foundation); videos in WebM (keeps transparency) or MP4, played by a private Media Source. Upload them, or take them from an https link (24 MB at most). Streamlabs' and StreamElements' own alert themes are licensed for their platforms only.
- **Voice:** a Windows (SAPI) voice or a downloaded AI voice (below) reads the alert after its sound, brought to the alert sounds' level. A viewer's text is never read as SAPI XML.
- **Read Chat Messages** (`ttsChat`, off by default): normal chat lines in the same voice, one at a time and never over an alert, by whichever Sintools Alerts in the program scene gets the line first. Commands, chat bots, blocked words and (with Hide Links) links are left out. A busy chat keeps only the newest 5 waiting, and drops a line after a minute.
- **Don't Read These Chatters** (`ttsIgnore`): usernames whose chat lines are never read (a bot's replies), on top of the built-in bot list. **Read Username Before Message** says a chatter's name once for messages back to back: their next line within 30 s, with no one else or an alert between, goes without it.
- **Leave Out Exclamation Marks** (`ttsNoExclaim`, on by default; `no_exclaim` in `src/overlay/tts-spam.cpp`): some voices trip over "!", so no voice, chat or alert, is given one. One that ends a sentence becomes a full stop, so the pause stays; any other is dropped. What's shown on screen keeps it.
- **Skip Chat Spam** (`ttsSpam`, on by default; `src/overlay/tts-spam.cpp`): rules for chat read out, each with its own setting, and off reads every line as it is. Per-Viewer Cooldown (`ttsSpamCooldown`, off by default, so messages back to back still read) and Skip Repeated Messages (`ttsSpamSame`, 60 s; case, punctuation and stretched letters don't count) are remembered across every Sintools Alerts source. Shorten Repeats (`ttsSpamRepeats`) cuts a run of a letter, a chunk or a few words to three. Leave Out Emotes (`ttsSpamEmotes`) drops Twitch and Kick emotes (the emotes tag), the channel's 7TV, BTTV and FFZ ones and YouTube's `:shortcut:` ones, and skips a line of only emotes. Skip Messages Without Words (`ttsSpamJunk`) skips one with no letters, except a short number answer ("7", "10/10"). Each skip is logged, once a minute per reason.
- **Wait for OBSPETS Auto Mod** (`ttsAutomod`, off by default; `src/automod.cpp`): every voice, chat or alert, waits for Auto mod's verdict while it's running. A chat line, a cheer or a Super Chat uses its line's own verdict. Other text (a resub's, a tip's, a redemption's) is asked about with OBSPETS' `automod_check`, which checks it with the next chat lines and never deletes anything for it. Flagged text, or no answer in time (the account's `hold_max`, at least 30 s), isn't read. The alert stays up while it waits.
- **AI voices** (`src/tts/`, settings page → Alerts → Audio & TTS → AI Voices): free voices that run on the PC, downloaded on request, never shipped in the installer. Each card shows the download size and the speed (× real time, measured on a Ryzen 9 5900X, then on your PC after the download) and has a preview of every voice before anything is downloaded.
  - **Engines:** Supertonic 3 (145 MB, 10 voices), Kokoro (155 MB, 18 US, UK and Japanese voices), Piper Cori (114 MB) and Piper LibriTTS-R (79 MB, 6 voices). `data/tts/engines.json` lists them; `tools/tts/make-catalog.py` writes `catalog.json` with each file's pinned Hugging Face link, size and SHA-256, and `tools/tts/make-previews.py` the previews in `data/tts/previews/`.
  - **TTS Pitch** (`ttsPitch`, −12 to +12 semitones, default 0): any voice, Windows or AI, made at its own pitch and then shifted (`ov::pitch_shift` in `src/overlay/audio.cpp`: a WSOLA stretch, then a resample, so the length stays the same). Formants move with it.
  - **Voice Accent:** a preset for the AI voices: Natural, Japanese accent (light) or Japanese accent (strong). Kokoro and Supertonic have it. Light keeps English vowels with Japanese consonants; strong reads each word as Japanese would (katakana for Supertonic).
  - **Words the dictionary doesn't have** (`src/tts/helper/frontend.cpp`):
    - Japanese written in Latin letters ("mou shindeiru", "arigatou") is read as Japanese: hiragana for Supertonic, Japanese sounds for Kokoro and Piper. Short words the dictionary also has ("wa", "kore") count only beside one.
    - Chat words like "lol" and "lmao" have their own readings.
    - A keyboard smash after a word ("SUPERRRLRLRLR") reads as the word.
    - A one-letter typo ("becuase") reads as the nearest word.
    - Anything else reads by its letters' sounds.
    - Only short vowel-less words ("gg", "brb") and words of up to 3 letters ("omg") are spelled out.
  - **Try the Voice** plays the chosen voice, speed and accent.
  - They're spoken by `tts/sintools-tts.exe` (`src/tts/helper/`), a process of its own that runs sherpa-onnx (Apache-2.0) and ONNX Runtime (MIT), so their licences stay out of the GPL dll, their DLLs can't clash with another plugin's, and a model that crashes can't take OBS down. It starts when a voice first speaks and closes after 10 minutes unused.
  - **The runtime:** those two DLLs (23 MB) and `en-us.lex`/`en-gb.lex` (9 MB) aren't in the installer, which would then be too big for the site to serve (25 MiB a file); `tools/package.py` leaves the dictionaries out of `data/`. The first voice downloaded brings them into `tts/<runtime id>/` in the plugin's config folder, and removing the last voice removes them. `catalog.json`'s `runtime` pins them: our signed copies on the Sintools repo's release `ai-voices-runtime-1`. A new sherpa-onnx or a changed dictionary means a new release and runtime id; `tools/tts/make-catalog.py` checks the files. English words become phonemes through `data/tts/en-us.lex`/`en-gb.lex` (made with eSpeak NG); numbers, money, usernames and emoji are read sensibly (`frontend.cpp`).
- **Sound** comes out of the source itself, with its own Audio Mixer fader. It's left out when an OBSPETS pet in the program scene will answer the alert.
- Pause, Skip, Replay and Clear on the settings page, and Skip, Replay and Pause hotkeys per source.

## Backgrounds & Transitions

Animated backgrounds and a transition that goes with them, as themes. The settings page's **Backgrounds & Transitions** section (`#themes`, also `#transitions` and `#countdown`) has a live preview of each theme and sets everything up in one click. More themes will be added to this section.

- **Set up:** makes the Starting Soon, Be Right Back and Ending scenes, each with a backdrop, a title, a hairline accent and a subtitle (and a countdown on Starting Soon), centred and scaled to your canvas. It also adds Hex Wave to OBS's transition list and selects it. It never changes a scene you already have. You can add just the transition, or put a backdrop in your own scene.
- **Look, Sound, Text and Countdown tabs:** palette (Onyx or Crimson), grain, glow, how fast the menu UI fades out and in, sound volume and monitoring, the scenes' titles and subtitles, and the countdown. Changes apply live to every backdrop, Hex Wave and the scenes Setup made (they're tagged `sintools_theme` in their settings).
- **Sintools Hex Backdrop:** an animated hex lattice with a sweep, twinkling cells and tracers, in Onyx (teal, blue, violet) or Crimson (black and red). One full-screen pass and about 40 quads a frame, and nothing while hidden.
- **Sintools Hex Wave:** a scene holding a Hex Backdrop is a menu scene. Into one, hex cells pop in showing the live backdrop. Out of one, its UI fades and the cells spin away. Between two other scenes, cells cover and then reveal. On program, it also fades the menu scenes' UI, or inks it through an Ink Reveal filter, and plays its cover and reveal sounds on the wave's beats. Audio-only sources and alerts are never faded. Switching mid-wave carries the wave over (OBS 32.1+). Its length is fixed at 2.6 s.
- **Sounds:** built in (`data/sounds/`), played by two private media sources on a spare output channel, so they don't show in the mixer. Volume and "Hear It in Your Headphones" are settings. A transition can instead play two media sources of your own (Sound: Your own sources), or none.
- **Sintools Ink Reveal** (filter): text and shapes paint in like ink, with grain, brush, sheen, drips and a misprint. Hex Wave drives its `reveal`, and without Hex Wave it's a plain setting.
- **Sintools Countdown** (filter on a text source): counts down to a time, then shows the "finished" text. Start it from the page, by typing a time or a length into the text (`10`, `90s`, `1h30`, `7:30pm`, `19:30`), or with the hotkeys (+1, −1, +5 min, restart at 5, 10 or 15 min, stop). It starts by itself (default 5 min) when you switch to Starting Soon or go live with nothing running.
- **Fonts:** Cormorant Garamond (`data/fonts/`, SIL OFL) is loaded privately for OBS's text sources, so nothing needs installing.
- **Coming from the Lua and shader setup:** `python tools/obs/native-hex.py` (stream-tools repo) converts a scene collection to these: Hex SFX sources become built-in sounds, obs-shaderfilter ink filters become Ink Reveal, and `countdown.lua` becomes a Countdown filter.
- **The page's preview** (`data/settings/hex-preview.js`) is generated from the browser backdrop by `python tools/hex-preview.py` (stream-tools repo). `--check` fails if it's stale.

## Sintools Direct Mic

Your mic from AudioCleaner (Sindruid's Windows mic cleaner, not released yet) straight into OBS, with no virtual cable.

- AudioCleaner writes every cleaned 10 ms block into shared memory (`Local\AudioCleaner.DirectMic`), stamped with when it was spoken, and the source hands it to OBS with those timestamps. Measured against the virtual cable, the voice gets to OBS 22 ms sooner and is placed 37 ms closer to when it was said.
- Clock drift between the mic and the PC is corrected by adding or dropping a few samples, in near-silent blocks where it can.
- **Add to audio mixer** on the settings page puts it in the first free Mic/Aux slot, or uses the Direct Mic you already have, so the voice never plays twice. The source and the settings page show whether AudioCleaner is feeding, and how late your voice arrives.
- The shared memory's layout has a version (`src/directmic/directmic.cpp`). A reader that sees another version logs it and waits.

## Screen overlay

Your chat in a see-through window over your game (`src/screen/`). It's always on top, clicks go through it, and it never takes the game's focus. **Hide it from your stream** (default) leaves it out of every capture (`WDA_EXCLUDEFROMCAPTURE`, Windows 10 2004+). You still see it; OBS (Display Capture too), Discord's screen share and screenshots don't. It shows over borderless and windowed games, not exclusive fullscreen.

- Turn it on from **Tools → Sintools: Screen overlay**, Chat+'s gear or the settings page's **Screen overlay** section. Drag it into place, then right-click it and **Lock it here**. Hotkeys: show or hide, move or resize, moderate. **Show or hide** only puts the window away: its chat keeps every message that comes in meanwhile, and moderating picks up where it was. Turning it off (the Tools menu, the window's menu or the settings page) closes its chat.
- **Moderate** lets it take clicks. Click a message for Delete, 1m, 10m, 1h, 24h, Warn (a reason from a list, since it never takes the keyboard), Ban, Unban and Pop out. It stops on **Done** or the hotkey. After a minute without the mouse it pauses, and hiding and showing the overlay (or the hotkey) brings it back. YouTube lines can't be moderated.
- **What it shows** (settings page): **Chat** (default), **A link** or **An OBS source**.
  - **Chat** is a private Sintools Chat, with the shared look or its own.
  - **A link** is a private Browser source of a web address or an `.html` file on this PC, sized to the window. Its sound is Monitor only: it goes to OBS's monitoring device, not into the stream mix (unless something captures that device).
  - **An OBS source** is any source or scene, drawn as OBS draws it (like a projector) and fitted into the window. It follows a rename. If the source is deleted, it waits for one with the same name.
  - Moderating and made-up chat are only for Chat.
- Whatever it shows is rendered at its **Frame rate** (60, 30, 20, 15 or 10 a second; 30 unless you pick another, and never more than OBS's own) and handed to the window only when it changed. A resize shows the last picture on the chat's starting edge until one at the new size comes, so lines don't jump past the new top.

## Share window

Your stream as a window of its own, with its sound, for sharing one window in Discord (or Zoom, Teams, ...) instead of your screen (`src/share/`). Turn it on from **Tools → Sintools: Share window**, its hotkey, or the settings page's **Share window** section. In Discord: **Share Your Screen → Windows →** the window's title.

- **Why a window of its own.** When Discord shares one window, it takes the sound of the app that owns it (Windows' process loopback). The window belongs to a small app of its own, `sintools-share.exe` (`src/share/helper/`), which OBS starts and stops. So Discord gets only the share's sound, never your desktop, OBS's monitoring, Ears or chat sounds.
- **You don't hear it twice.** Process loopback takes an app's sound whichever device it plays on, so the share plays to one you don't listen to. **Auto** picks Steam Streaming Speakers or VB-CABLE's CABLE Input when there's one, and never OBS's monitoring device. The volume is applied inside the app, because turning its session down in Windows' Volume Mixer would quiet the share too.
- **What it shows:** **Program** (default), **Preview** (Studio Mode; Program when it's off) or **a scene or source** by name. It's drawn at the window's own size, fitted, and passed through a shared GPU texture (keyed mutex), with no copies through the CPU. Frame rate 60, 30 (default), 20 or 15 a second.
- **Its sound:** OBS's audio tracks, each **Off**, **Add** or **Take away**, mixed per OBS audio tick from unclamped mixes (`allow_clipping`). Take away a track that has only your mic on it, and the mic cancels out sample for sample, because Discord already sends your voice. The first time, it adds the stream's track and takes away a track that has only a mic on it, if there is one. Nothing in OBS changes. The page lists what's on each track and what Discord will hear, and warns about a mic left in, or a source that's only on a track taken away (that adds it, upside down).
- **Picture waits for the sound** (default): OBS's sound runs behind its picture (its audio buffering, plus the app's ~50 ms cushion). The picture is held back by as much, in a ring of frames on the GPU (at most 60 frames and 384 MB). **Picture delay** adds to it, or takes from it.
- **The window:** a title (what Discord lists), always on top, no title bar (drag it anywhere, resize from its edges), the mouse pointer hidden over it, sizes Canvas, 1920 × 1080 and 1280 × 720, and its shape kept while resizing. Right-click it for the same. Its place is remembered. It comes back on when OBS starts if it was on, and closing it with its X turns it off. Discord can't share a minimized window.
- Costs about 0.6% of one core and 40 MB in the app, plus the drawing on OBS's GPU.
- Needs OBS's Direct3D 11 renderer. The app is a child of OBS, so sharing OBS's own window would include the share's sound too.
- `src/share/proto.hpp` is what OBS and the app share (shared memory, the frame event). Change both sides together and bump its `VERSION`.

## Pets and chat on your screen

Your stream's own OBSPETS pets and Sintools Chats, drawn over your game where they are on stream (`obs-shared/sintools-chat/mirror.cpp`). Turn them on under **Chat overlays → Screen chat → On your screen too**: **Pets** and **Chat** each have a switch, and so does the screen. OBSPETS' settings page has the same switches, under a pet's **Chat & Scene**.

- It mirrors, it doesn't copy: it draws the very sources the program scene shows (nested scenes and groups too), each through its item's transform and crop. So the pets on your screen do what the stream's do, at the same moment. A second set of pets would hear every alert too, and play their sounds again.
- The canvas is fitted to the screen, centred. The window is see-through, click-through, never focused and on top, and always left out of captures, so Display Capture can't show them twice. If Windows won't leave it out (before Windows 10 2004), it doesn't show.
- **Pets frame rate** and **Chat frame rate** are set apart: pets 60 a second unless you pick less, chat 30 (choices 60, 30, 20, 15 and 10; OBS's own rate is the most either gets). With both in the scene, each kind is drawn into a layer of its own at its rate, and the window's picture is put together from them in the scene's order.
- Only the part that's drawn on (the pets are a band along the bottom of a canvas-sized source) goes to the window, only when it changed. In the perf rig (OBS at 60 fps, a 1080p screen, 2 chat messages a second), pets at 60 and chat at 30 cost about 3% of one core more than off; both at 30 about 1%; both at 15 almost nothing. Off, it draws nothing.
- It never covers the top 2 px of the screen: a window over the whole monitor is a fullscreen app to Windows, which then keeps an auto-hidden taskbar down and holds notifications back.
- Hotkey: **Sintools: show or hide your pets and chat on your screen**.
- Sintools runs it. OBSPETS has the same code (it's in the shared chat engine) and runs it only when Sintools isn't installed. The settings are shared, in `plugin_config\sintools-chat\screen-mirror.json`.
- `SINTOOLS_MIRROR_DUMP=<folder>` (testing only) saves what the window shows to `mirror.png` once a second, since the window is left out of screenshots, and how often pets and chat were drawn and the window took a frame to `mirror.txt`.

## Screen chat

Chat+'s chats as a local page (`http://127.0.0.1:<port>/`) for an app that shows a web page over a game, like [Transparent Twitch Chat Overlay](https://github.com/baffler/Transparent-Twitch-Chat-Overlay) (tick **Custom URL**). Turn it on under **Chat overlays → Screen chat**.

- It takes your stream's look or its own (which can be text only). The link also takes `?look=ink|paper|bare`, `?size=`, `?max=`, `?fade=`, `?align=`, `?commands=1` and `?test=1`.
- Game Capture of a borderless game won't show it on stream. Display Capture and Window Capture of the desktop will.
- **The plain link is safe to leak.** It has its own port and origin, answers only `127.0.0.1`, holds no key, serves only public data, has a strict Content-Security-Policy, and puts every name and message in as text.
- **Moderate from it** (off by default) adds a second link, with `?mod=<key>`. Keep that one off stream. It can moderate only the chats it shows, with only the viewer card's actions (`POST /mod`, the key in an `X-Sintools-Mod` header, same origin, JSON only), and it can't reach the settings page's API or the sign-in. **New link** replaces the key, which is kept with DPAPI in `server.json`.

## Signing in

Sign-in uses a Stream Tools account on sindruid.com. It holds the Twitch, Kick and Google app secrets, so the plugin holds none. **Sign in** opens sindruid.com in your browser with a code that matches the settings page's. Twitch and Kick ask for the stream info, reading and moderating chat, and ads. Google asks for your channel, live chat, Super Chats, members and new subscribers, the stream's title and tags, and chatting and moderating as you. Tokens are renewed through sindruid.com.

## Updates

The settings page asks sindruid.com for a newer version. Installed with the installer, **Update** downloads it, checks its SHA-256, closes OBS gracefully, updates and opens OBS again. Installed by hand, it only says a new version is out. Click the version at the bottom of the page to check again.

## Where things are kept

`%APPDATA%\obs-studio\plugin_config\sintools\`. DPAPI means only this Windows account on this PC can read it.

| File | What |
|---|---|
| `account.json` | The sign-in: the Stream Tools token and the Twitch, Kick and YouTube tokens (DPAPI) |
| `settings.json` | Chat+ (`chat`), the chat overlays' look (`overlay`) and Sintools Alerts (`alerts`) |
| `alerts/` | Uploaded alert sounds, pictures and videos |
| `tips.json` | Each tip service, its token and the webhook key (DPAPI), and the Extra Life participant |
| `streaminfo.json` | Stream Info's ticks, the tags switch and recent titles |
| `targets.json` | Multistream's destinations and hotkeys (stream keys DPAPI) |
| `ads.json` | The ad length |
| `activity.json`, `activity-events.json`, `activity-sound.wav` | Activity's settings, kept events and sound |
| `goals.json`, `goal-state.json`, `goals/` | The goals, their progress and their sounds |
| `screen-overlay.json` | The Screen overlay's place, switches, hotkeys and chat settings |
| `share-window.json` | The Share window: what it shows, its tracks, device, window, place and hotkey |
| `..\sintools-chat\screen-mirror.json` | Pets and chat on your screen: the switches, the screen and the hotkey (shared with OBSPETS) |
| `server.json` | The local page server's ports and keys (DPAPI), and Screen chat's switches |
| `tts/` | The downloaded AI voices and their runtime (one folder each, with `installed.json`: their checked SHA-256s), and `state.json`: the accent and each voice's speed on this PC |

Up to 0.3.0 the plugin was Sindruid Tools. Its settings move here from `plugin_config\sindruid-tools` the first time Sintools loads.

## Build and test

The same obs-plugintemplate setup as OBSPETS (OBS 31.1.1 sources, obs-deps and Qt6 2025-07-11).

```bash
cmake --preset windows-x64
cmake --build build_x64 --config RelWithDebInfo
python tools/package.py --build     # dist/Sintools-<version>-setup.exe and -windows-x64.zip
```

The build makes `sintools-share.exe` beside `sintools.dll` (the Share window's app). The package ships it beside the dll in both of the plugin's folders, and CI signs it with the dll.

The version is in `buildspec.json`. The installer needs Inno Setup 6.7+, and a public build needs `--source-url` (the plugin is GPL).

Test in a portable OBS, not your real install:

| Variable | Effect |
|---|---|
| `SINTOOLS_BACKEND=http://127.0.0.1:8799` | A local backend instead of sindruid.com |
| `SINTOOLS_YOUTUBE_API=http://127.0.0.1:8798` | A fake YouTube Data API instead of googleapis.com |
| `SINTOOLS_NO_BROWSER=1` | The sign-in address goes to OBS's log, not the browser |
| `SINTOOLS_PAGES=<folder>` | Serves the pages from that folder (live edits) instead of `data/`, and starts the page server with OBS |
| `SINTOOLS_CHAT_TEST=1` | Chat+ opens with made-up chat. Mod actions and sending only pretend. |
| `SINTOOLS_ADS_TEST=1` | The Ads dock floats open with a made-up schedule. Nothing is sent. |
| `SINTOOLS_ACTIVITY_TEST=1` | The Activity dock floats open and gets a made-up event every 1.5 s (any other value only floats it open) |

`/settings/open` on the page server redirects to the settings page with its key.

## Layout

| Path | What |
|---|---|
| `src/plugin-main.cpp` | Loads the module, adds the docks and Tools menu items, follows OBS's events |
| `src/settings.cpp` | Chat+'s settings, the settings page's API, moving old settings in |
| `src/chat/` | Chat+: the dock (`chat.cpp`), its widgets and the chat itself (`panel.cpp`, `session.cpp`, `session_ui.cpp`), the hand-drawn list (`view.cpp`) and the platform calls (`api.cpp`) |
| `src/activity/` | The Activity dock (`dock.cpp`), what it hears (`collect.cpp`), its kinds and settings (`activity.cpp`) |
| `src/goals/` | Goals and counting (`goals.cpp`), the Sintools Goal source (`source.cpp`), the Goals dock (`dock.cpp`) |
| `src/overlay/` | Sintools Alerts (`alert-source.cpp`, `paint.cpp`, `audio.cpp`), EventSub and Kick follows (`events.cpp`), and what Sintools Chat asks this plugin for (`provider.cpp`) |
| `src/tips/` | Tips and donations |
| `src/youtube/` | The YouTube reader |
| `src/streaminfo/` | The sign-in and platform calls (`service.cpp`), and the Stream Info dock |
| `src/multistream/` | Destinations (`targets.cpp`), Enhanced Broadcasting (`multitrack.cpp`) and the dock |
| `src/ads/dock.cpp` | The Ads dock |
| `src/ears.cpp` | Ears and its obs-websocket vendor |
| `src/hex/` | Hex Wave (`wave.cpp`) and Sintools Hex Backdrop (`backdrop.cpp`), drawn by `data/hex/*.effect` |
| `src/tts/` | AI voices: downloads, the settings page's API and the voice process (`tts.cpp`); that process (`helper/main.cpp`) and its English front end (`helper/frontend.cpp`) |
| `src/themes/` | Backgrounds & Transitions: the settings, Setup, sounds and Countdown (`themes.cpp`), and Sintools Ink Reveal (`ink.cpp`, `data/themes/ink-reveal.effect`) |
| `src/directmic/` | Sintools Direct Mic |
| `src/screen/` | The Screen overlay (`screen.cpp`), and moderating from it or from Screen chat (`mod.cpp`) |
| `src/share/` | The Share window: OBS's side (`share.cpp`), its app `sintools-share.exe` (`helper/main.cpp`), and what they share (`proto.hpp`) |
| `src/core/` | The local page server and the updater |
| `obs-shared/sintools-chat/` | Sintools Chat, shared with OBSPETS: the source (`engine.cpp`), its look, the chat sockets, drawing with Qt and on the GPU, the pets' calls (`pet-link.hpp`), and the images, threads and HTTP Chat+ uses too |
| `data/settings/`, `data/update/` | The settings page, with its update and uninstall parts |
| `data/screenchat/`, `data/chat/` | Screen chat's page, and the `twitch.js` and `kick.js` it reads chat with |
| `tools/` | Packaging and the installer |

## License

GPL-2.0-or-later (`LICENSE`). The fonts in `data/fonts/` (Zhi Mang Xing, Cormorant Garamond) are under the SIL Open Font License.
