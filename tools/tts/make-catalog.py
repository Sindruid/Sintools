"""Writes data/tts/catalog.json's "files": what each AI voice downloads, pinned to a commit, with sizes
and SHA-256s (the plugin checks every file it downloads against them).

    python tools/tts/make-catalog.py

The engines, voices, speeds and words are written by hand in data/tts/engines.json; this adds the
files and writes catalog.json from both, with the runtime's (the voice process's DLLs and the English dictionaries) sizes and
checksums too. Stdlib only.
"""
import hashlib, json, os, urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
DATA = os.path.normpath(os.path.join(HERE, "..", "..", "data", "tts"))

# engine id -> (Hugging Face repo, [(file in the repo, name on disk)])
SOURCES = {
    "supertonic": ("csukuangfj2/sherpa-onnx-supertonic-3-tts-int8-2026-05-11", [
        ("duration_predictor.int8.onnx", None), ("text_encoder.int8.onnx", None),
        ("vector_estimator.int8.onnx", None), ("vocoder.int8.onnx", None), ("tts.json", None),
        ("unicode_indexer.bin", None), ("voice.bin", None), ("LICENSE", None)]),
    "kokoro": ("csukuangfj/kokoro-int8-multi-lang-v1_0", [
        ("model.int8.onnx", None), ("voices.bin", None), ("tokens.txt", None),
        ("lexicon-us-en.txt", None), ("lexicon-gb-en.txt", None), ("LICENSE", None)]),
    "piper-cori": ("csukuangfj/vits-piper-en_GB-cori-high", [
        ("en_GB-cori-high.onnx", "model.onnx"), ("tokens.txt", None), ("MODEL_CARD", None)]),
    "piper-libritts": ("csukuangfj/vits-piper-en_US-libritts_r-medium", [
        ("en_US-libritts_r-medium.onnx", "model.onnx"), ("tokens.txt", None), ("MODEL_CARD", None)]),
}


def get(url):
    req = urllib.request.Request(url, headers={"User-Agent": "sintools-make-catalog"})
    with urllib.request.urlopen(req, timeout=120) as r:
        return r.read()


def main():
    engines = json.load(open(os.path.join(DATA, "engines.json"), encoding="utf-8"))
    for e in engines["engines"]:
        repo, files = SOURCES[e["id"]]
        info = json.loads(get(f"https://huggingface.co/api/models/{repo}"))
        sha = info["sha"]
        tree = {t["path"]: t for t in json.loads(get(f"https://huggingface.co/api/models/{repo}/tree/{sha}"))}
        out = []
        for path, name in files:
            t = tree[path]
            url = f"https://huggingface.co/{repo}/resolve/{sha}/{path}"
            if "lfs" in t:
                digest, size = t["lfs"]["oid"], t["lfs"]["size"]
            else:  # a small file kept in git itself: its SHA-256 isn't listed, so it's fetched
                body = get(url)
                digest, size = hashlib.sha256(body).hexdigest(), len(body)
            out.append({"name": name or path, "url": url, "size": size, "sha256": digest})
            print(f"{e['id']:15} {name or path:30} {size:>11,}")
        e["files"] = out
        e["bytes"] = sum(f["size"] for f in out)
    # the runtime (our signed DLLs and the dictionaries, on a GitHub release): fetched to size and hash them
    for f in engines["runtime"]["files"]:
        body = get(f["url"])
        f["size"], f["sha256"] = len(body), hashlib.sha256(body).hexdigest()
        print(f"{'runtime':15} {f['name']:30} {f['size']:>11,}")
    with open(os.path.join(DATA, "catalog.json"), "w", encoding="utf-8", newline="\n") as f:
        json.dump(engines, f, ensure_ascii=False, indent=1)
        f.write("\n")
    print("wrote data/tts/catalog.json")


if __name__ == "__main__":
    main()
