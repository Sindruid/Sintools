"""Makes data/tts/previews/: one clip a voice, "This is how <engine> sounds.", and one a Japanese-accent
preset, spoken by sintools-tts itself (so a preview sounds exactly like the voice once it's installed).
It also measures each engine's speed, for engines.json's "speed".

    python tools/tts/make-previews.py --helper build_x64/RelWithDebInfo/tts/sintools-tts.exe --models DIR

DIR holds one folder an engine, named by its id and laid out as the plugin downloads it (catalog.json's
file names), e.g. after installing them all from the settings page:
%APPDATA%/obs-studio/plugin_config/sintools/tts. Needs ffmpeg on PATH. Stdlib only.
"""
import argparse, json, os, struct, subprocess, sys, tempfile, wave

HERE = os.path.dirname(os.path.abspath(__file__))
DATA = os.path.normpath(os.path.join(HERE, "..", "..", "data", "tts"))
SPOKEN = {"supertonic": "Supertonic", "kokoro": "Kokoro", "piper": "Piper"}  # how each engine's name is said
SPEED_LINE = "Thanks for the follow, Pixel Wizard forty two! We're at three out of five wins tonight, so let's go."


class Helper:
    def __init__(self, exe):
        self.p = subprocess.Popen([exe], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)

    def speak(self, engine, models, voice, text, accent="-"):
        d = os.path.join(models, engine["id"])
        f = ["speak", engine["kind"], d, DATA, str(voice["sid"]), "1", accent or "-", voice["dialect"],
             str(engine.get("noise", 0)), str(engine.get("noiseW", 0)), text]
        self.p.stdin.write(("\t".join(f) + "\n").encode("utf-8"))
        self.p.stdin.flush()
        head = self.p.stdout.readline().decode().rstrip("\n").split("\t")
        if head[0] != "ok":
            sys.exit(f"{engine['id']}/{voice['id']}: {head}")
        rate, n, ms = int(head[1]), int(head[2]), int(head[3])
        return struct.unpack(f"<{n}f", self.p.stdout.read(4 * n)), rate, ms


def mp3(samples, rate, out):
    with tempfile.NamedTemporaryFile(suffix=".wav", delete=False) as t:
        tmp = t.name
    with wave.open(tmp, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(b"".join(struct.pack("<h", max(-32767, min(32767, int(x * 32767)))) for x in samples))
    # a short fade in and out, 64 kbps mono
    subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-i", tmp, "-af",
                    "afade=t=in:d=0.01,areverse,afade=t=in:d=0.05,areverse", "-ac", "1", "-b:a", "64k", out],
                   check=True)
    os.remove(tmp)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--helper", required=True)
    ap.add_argument("--models", required=True)
    ap.add_argument("--only", help="one engine id")
    a = ap.parse_args()
    cat = json.load(open(os.path.join(DATA, "engines.json"), encoding="utf-8"))
    out = os.path.join(DATA, "previews")
    os.makedirs(out, exist_ok=True)
    h = Helper(a.helper)
    for e in cat["engines"]:
        if a.only and e["id"] != a.only:
            continue
        name = SPOKEN[e["kind"]]
        for v in e["voices"]:
            s, rate, _ = h.speak(e, a.models, v, f"This is how {name} sounds.")
            mp3(s, rate, os.path.join(out, f"{e['id']}-{v['id']}.mp3"))
            print(f"{e['id']}-{v['id']}.mp3")
        # the accent presets, in the voice they suit best
        voice = next((v for v in e["voices"] if v["id"].startswith("jf_")), e["voices"][0])
        for acc in e.get("accents", []):
            s, rate, _ = h.speak(e, a.models, voice, f"Thanks for the follow! This is how {name} sounds with a Japanese accent.", acc)
            mp3(s, rate, os.path.join(out, f"{e['id']}-accent-{acc}.mp3"))
            print(f"{e['id']}-accent-{acc}.mp3")
        # speed: the best of three, after a warm-up
        h.speak(e, a.models, e["voices"][0], "Warm up.")
        best = 0
        for _ in range(3):
            s, rate, ms = h.speak(e, a.models, e["voices"][0], SPEED_LINE)
            best = max(best, len(s) / rate * 1000 / max(ms, 1))
        print(f"{e['id']}: {best:.1f}x real time")


if __name__ == "__main__":
    main()
