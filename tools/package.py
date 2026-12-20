"""Packs the built plugin: dist/Sintools-<version>-setup.exe and dist/Sintools-<version>-windows-x64.zip.

    python tools/package.py [--build] [--dll PATH] [--pdb PATH | --no-pdb] [--source-url URL]
                            [--no-installer] [--sign "signtool sign /fd sha256 ... $f"]

--build first builds the release dll into build_release/. Without --build it packs the dll already
in build_release/.

The version comes from buildspec.json.

The setup .exe is what the website offers, free. It is tools/installer/sintools.iss, built with
Inno Setup 6.7+ (winget install JRSoftware.InnoSetup). It copies sintools\\ to
%ProgramData%\\obs-studio\\plugins\\sintools, where OBS loads it, removes the old streaminfo,
multistream and ears plugins it replaces, and adds Sintools to Windows' Installed apps.

The zip is for installing by hand (its README.txt says how):

    README.txt, LICENSE.txt, SOURCE.txt          (tools/zip/, LICENSE)
    sintools/sintools.dll  (+ .pdb)              the build
    sintools/sintools-share.exe                  the Share window's own app (built beside the dll)
    sintools/tts/...                             the AI voices' own app (built into tts/ beside the dll)
    sintools/bin/64bit/...dll, ...exe (+ .pdb)   the same, for OBS 32
    sintools/data/...                            data/ (locale, sounds, the chat, settings and update pages)

Stdlib only.
"""
import argparse
import json
import os
import shutil
import struct
import subprocess
import sys
import time
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
PLUGIN = os.path.normpath(os.path.join(HERE, ".."))
BUILD = os.path.join(PLUGIN, "build_release")
DATA = os.path.join(PLUGIN, "data")
DIST_FILES = os.path.join(HERE, "zip")
INSTALLER = os.path.join(HERE, "installer", "sintools.iss")
SOURCE_URL = ""   # where the source is published (GPL). The stream-tools repo is private: publish it first
SKIP = {"thumbs.db", "desktop.ini", ".ds_store"}
CONFIG = "RelWithDebInfo"


def die(msg):
    print("package.py: " + msg, file=sys.stderr)
    sys.exit(1)


def find_cmake():
    c = shutil.which("cmake")
    if c:
        return c
    vs = os.path.join(os.environ.get("ProgramFiles", r"C:\Program Files"), "Microsoft Visual Studio", "2022")
    for ed in ("Community", "Professional", "Enterprise", "BuildTools"):
        p = os.path.join(vs, ed, "Common7", "IDE", "CommonExtensions", "Microsoft", "CMake", "CMake", "bin", "cmake.exe")
        if os.path.isfile(p):
            return p
    die("cmake isn't on PATH (and Visual Studio 2022's copy wasn't found)")


def build():
    cmake = find_cmake()
    for cmd in ([cmake, "--preset", "windows-x64", "-B", BUILD],
                [cmake, "--build", BUILD, "--config", CONFIG]):
        print("> " + " ".join(cmd[1:]))
        if subprocess.run(cmd, cwd=PLUGIN).returncode:
            die("the build failed")


def find_dll(given):
    path = given or os.path.join(BUILD, CONFIG, "sintools.dll")
    if not os.path.isfile(path):
        die(f"there's no dll at {path}. Pass --build to build it.")
    return os.path.abspath(path)


HELPERS = ("sintools-share.exe",)  # built beside the dll, shipped beside it


def find_helpers(dll):
    """The helper apps beside the built dll (CI signs them there before packing)."""
    out = []
    for name in HELPERS:
        p = os.path.join(os.path.dirname(dll), name)
        if not os.path.isfile(p):
            die(f"there's no {name} beside {dll}. Build it (it's a target of the same CMake project).")
        out.append(p)
    return out


# (not its two DLLs: the first AI voice downloads them, see data/tts/catalog.json "runtime")
TTS_FILES = ("sintools-tts.exe", "THIRD-PARTY.txt")
# data/ files the first AI voice downloads with the runtime instead (the English dictionaries)
RUNTIME_DATA = ("tts/en-us.lex", "tts/en-gb.lex")


def find_tts(dll):
    """The AI voices' app, in tts/ beside the built dll (CI signs it there)."""
    d = os.path.join(os.path.dirname(dll), "tts")
    for name in TTS_FILES:
        if not os.path.isfile(os.path.join(d, name)):
            die(f"there's no tts/{name} beside {dll}. Build the sintools-tts target (same CMake project).")
    return d


def check_dll(path):
    """A 64-bit (x64) Windows dll, or OBS won't load it."""
    with open(path, "rb") as f:
        data = f.read()
    if data[:2] != b"MZ" or len(data) < 64:
        die(f"{path} isn't a Windows dll")
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe:pe + 4] != b"PE\0\0":
        die(f"{path} isn't a Windows dll")
    machine = struct.unpack_from("<H", data, pe + 4)[0]
    if machine != 0x8664:
        die(f"{path} isn't an x64 dll (machine 0x{machine:04x})")


def warn_if_stale(dll):
    src = [os.path.join(b, f) for d in ("src", "data") for b, _, fs in os.walk(os.path.join(PLUGIN, d)) for f in fs]
    newer = [p for p in src if os.path.getmtime(p) > os.path.getmtime(dll)]
    if newer:
        names = ", ".join(sorted(os.path.basename(p) for p in newer)[:5])
        print(f"warning: {len(newer)} source file(s) changed after the dll was built ({names}). Pass --build?")


def crlf(text):
    return text.replace("\r\n", "\n").replace("\n", "\r\n").encode("utf-8")


def find_iscc():
    """Inno Setup's compiler: $ISCC, then PATH, then where its installer puts it."""
    cands = [os.environ.get("ISCC"), shutil.which("ISCC")]
    if os.environ.get("LOCALAPPDATA"):
        cands.append(os.path.join(os.environ["LOCALAPPDATA"], "Programs", "Inno Setup 6", "ISCC.exe"))
    for var in ("ProgramFiles(x86)", "ProgramFiles"):
        if os.environ.get(var):
            cands.append(os.path.join(os.environ[var], "Inno Setup 6", "ISCC.exe"))
    return next((c for c in cands if c and os.path.isfile(c)), None)


def stage(root, dll, pdb, texts, helpers=(), tts=None):
    """The files as they're installed: root/sintools/ (dll, pdb, data), the text files beside it."""
    if os.path.isdir(root):
        shutil.rmtree(root)
    dest = os.path.join(root, "sintools")
    os.makedirs(dest)
    # OBS 33 loads sintools/sintools.dll; OBS 32 only looks in sintools/bin/64bit/ (both use data/).
    # OBS 33 skips the bin/64bit copy once it has the other, so one install works on both.
    legacy = os.path.join(dest, "bin", "64bit")
    os.makedirs(legacy)
    for d in (dest, legacy):
        shutil.copy2(dll, os.path.join(d, "sintools.dll"))
        if pdb:
            shutil.copy2(pdb, os.path.join(d, "sintools.pdb"))
        for h in helpers:  # (sintools.dll starts them from its own folder)
            shutil.copy2(h, os.path.join(d, os.path.basename(h)))
    if tts:  # one copy, in sintools/tts/ (both dll copies find it there)
        os.makedirs(os.path.join(dest, "tts"))
        for name in TTS_FILES:
            shutil.copy2(os.path.join(tts, name), os.path.join(dest, "tts", name))
    count = 0
    for base, dirs, files in os.walk(DATA):
        dirs[:] = sorted(d for d in dirs if not d.startswith("."))
        for f in sorted(files):
            if f.lower() in SKIP or f.startswith("."):
                continue
            src = os.path.join(base, f)
            if os.path.relpath(src, DATA).replace(os.sep, "/") in RUNTIME_DATA:
                continue
            to = os.path.join(dest, "data", os.path.relpath(src, DATA))
            os.makedirs(os.path.dirname(to), exist_ok=True)
            shutil.copy2(src, to)
            count += 1
    for name, data in texts.items():
        with open(os.path.join(root, name), "wb") as f:
            f.write(data)
    return count


def write_zip(out, root, names):
    tmp = out + ".part"
    stamp = time.localtime()[:6]

    def add(z, path, arc):
        info = zipfile.ZipInfo(arc, stamp)
        info.compress_type = zipfile.ZIP_DEFLATED
        info.external_attr = 0o644 << 16
        with open(path, "rb") as f:
            z.writestr(info, f.read())

    with zipfile.ZipFile(tmp, "w", zipfile.ZIP_DEFLATED) as z:
        for name in names:
            add(z, os.path.join(root, name), name)
        for base, dirs, files in os.walk(os.path.join(root, "sintools")):
            dirs.sort()
            for f in sorted(files):
                path = os.path.join(base, f)
                add(z, path, os.path.relpath(path, root).replace(os.sep, "/"))
    os.replace(tmp, out)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--build", action="store_true", help="build the release dll into build_release/ first")
    ap.add_argument("--dll", help="the built sintools.dll (default: build_release's)")
    ap.add_argument("--pdb", help="its .pdb (default: next to the dll, if there)")
    ap.add_argument("--no-pdb", action="store_true", help="leave the debug symbols out")
    ap.add_argument("--source-url", default=SOURCE_URL,
                    help="where the plugin's source code is published (SOURCE.txt; GPL)")
    ap.add_argument("--no-installer", action="store_true", help="build only the zip (no Inno Setup needed)")
    ap.add_argument("--sign", help="a command that signs file $f (Inno Setup SignTool syntax); "
                                   "signs Setup and its uninstaller")
    a = ap.parse_args()

    if a.build:
        build()
    spec = json.load(open(os.path.join(PLUGIN, "buildspec.json"), encoding="utf-8"))
    version = spec["version"]
    dll = find_dll(a.dll)
    check_dll(dll)
    warn_if_stale(dll)
    helpers = find_helpers(dll)
    tts = find_tts(dll)
    pdb = None
    if not a.no_pdb:
        pdb = a.pdb or os.path.splitext(dll)[0] + ".pdb"
        if not os.path.isfile(pdb):
            if a.pdb:
                die(f"there's no pdb at {a.pdb}")
            pdb = None
    source = a.source_url
    if not source:
        print("warning: no --source-url. The plugin is GPL, so a build for the public needs one; "
              "SOURCE.txt says (not published yet).")
        source = "(not published yet)"
    iscc = None if a.no_installer else find_iscc()
    if not a.no_installer and not iscc:
        die("Inno Setup 6 isn't installed, so the setup .exe can't be built. Install it with\n"
            "  winget install JRSoftware.InnoSetup\n"
            "or set ISCC to its ISCC.exe, or pass --no-installer to build only the zip.")

    dist = os.path.join(PLUGIN, "dist")
    os.makedirs(dist, exist_ok=True)
    fill = lambda t: t.replace("{version}", version).replace("{source}", source)
    text = lambda name: crlf(fill(open(os.path.join(DIST_FILES, name), encoding="utf-8").read()))
    texts = {
        "README.txt": text("README.txt"),
        "SOURCE.txt": text("SOURCE.txt"),
        "LICENSE.txt": crlf(open(os.path.join(PLUGIN, "LICENSE"), encoding="utf-8").read()),
    }
    root = os.path.join(dist, "stage")
    count = stage(root, dll, pdb, texts, helpers, tts)

    out = os.path.join(dist, f"Sintools-{version}-windows-x64.zip")
    write_zip(out, root, list(texts))
    print(f"{out}  ({os.path.getsize(out) / 1024:.0f} KB)")

    if iscc:
        exe = os.path.join(dist, f"Sintools-{version}-setup.exe")
        # (quiet, except in CI: there the log has to show what a failing sign tool printed)
        quiet = [] if os.environ.get("GITHUB_ACTIONS") else ["/Q"]
        cmd = [iscc, *quiet, f"/DAppVersion={version}", f"/DStage={root}", f"/DOutDir={dist}"]
        if a.sign:
            cmd += ["/DSignCmd=1", f"/Ssintools={a.sign}"]
        r = subprocess.run(cmd + [INSTALLER])
        if r.returncode or not os.path.isfile(exe):
            die(f"Inno Setup failed (exit {r.returncode})")
        print(f"{exe}  ({os.path.getsize(exe) / 1024:.0f} KB" + (")" if a.sign else ", not signed)"))

    print(f"  dll: {dll}" + (f"\n  pdb: {pdb}" if pdb else "\n  pdb: (none)"))
    for h in helpers:
        print(f"  helper: {h}")
    print(f"  tts: {tts}")
    print(f"  data: {count} files")


if __name__ == "__main__":
    main()
