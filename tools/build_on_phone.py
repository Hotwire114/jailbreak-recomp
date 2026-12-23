"""Make the Android app on the phone itself, for players without a PC (PROGRESS-android.md).

Runs in Termux (a free Linux terminal app for Android: F-Droid or GitHub, not the old Play
Store one). Once, in Termux:

    pkg upgrade -y
    pkg install -y python clang cmake ninja mesa-dev binutils
    termux-setup-storage            (lets Termux read your Downloads folder; tap Allow)

Then, with this package unzipped in Termux and your game's .bin in Downloads:

    python RoadRashJailbreak/tools/build_on_phone.py --disc "~/storage/downloads/<your game>.bin"

It does what the PC launcher's setup does, with the phone's own compiler: downloads the same
pinned engine sources (recipe/toolkit-linux.json, about 35 MB, checksummed), builds the
recompiler, generates the game's code from your disc (tools/install_game.py), compiles it for
this phone (tools/build_android.py) and saves "Jailbreak Recomp (Android).apk" in Downloads.
Open it there to install; the app asks for your .bin once more on first start.
Android 12 and newer stop big background jobs of apps ("phantom processes"): keep Termux open on
screen while it builds, or on Android 14+ turn on Developer options > "Disable child process
restrictions".
About 1-2 hours on a recent phone (leave it charging, screen on or Termux's wake lock on);
needs about 6 GB free. Nothing here leaves the phone except the two source downloads.
Independently authored. LGPL-2.1-or-later."""
import argparse, hashlib, json, os, pathlib, shutil, subprocess, sys, time, urllib.request, zipfile

package = pathlib.Path(__file__).resolve().parent.parent
p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
p.add_argument('--disc', type=pathlib.Path, required=True, help='your Road Rash: Jailbreak .bin (or .cue/.iso)')
p.add_argument('--data-root', type=pathlib.Path, default=pathlib.Path.home() / 'jailbreak-android')
args = p.parse_args()
prefix = os.environ.get('PREFIX', '')
if 'com.termux' not in prefix:
    sys.exit('Run this in Termux on your phone (see the top of this file). On a PC, use the launcher: Game installation > Make the Android app.')
NEED = ['clang', 'clang++', 'cmake', 'ninja']
missing = [t for t in NEED if not shutil.which(t)]
if missing or not (pathlib.Path(prefix) / 'include/GLES3/gl3.h').is_file():
    sys.exit('Some tools are missing. Run these first, then try again:\n    pkg upgrade -y\n    pkg install -y python clang cmake ninja mesa-dev binutils')
if not pathlib.Path('/system/lib64/libGLESv3.so').exists():
    sys.exit('This phone runs 32-bit Android: the app needs a 64-bit phone (Android 10 or newer).')
store = args.data_root.expanduser().resolve(); store.mkdir(parents=True, exist_ok=True)
ws = store / 'toolkit'
disc = pathlib.Path(os.path.expanduser(str(args.disc)))
def say(m): print(m, flush=True)
def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''): h.update(b)
    return h.hexdigest()
def run(command, **kw):
    say('> ' + ' '.join(str(c) for c in command[:4]) + (' ...' if len(command) > 4 else ''))
    r = subprocess.run([str(c) for c in command], **kw)
    if r.returncode: sys.exit(f'Stopped: {pathlib.Path(str(command[0])).name} failed (exit {r.returncode}). The details are above.')

# ---- your disc ----
if not disc.is_file():
    sys.exit(f'Your game file was not found: {disc}\n(Run termux-setup-storage first if it is in Downloads.)')
if disc.suffix.lower() == '.cue':
    import re
    m = re.search(r'FILE\s+"([^"]+)"', disc.read_text(errors='replace'))
    if not m: sys.exit('That .cue names no .bin file.')
    disc = disc.parent / m.group(1)
image = store / 'game-disc.bin'
if not image.is_file() or image.stat().st_size != disc.stat().st_size:
    say('Copying your game file (once)')
    shutil.copyfile(disc, store / 'game-disc.bin.part'); os.replace(store / 'game-disc.bin.part', image)

# ---- the engine sources and the recompiler (as setup_game.py does on a PC) ----
pins = json.loads((package / 'recipe/toolkit-linux.json').read_text())
fw = ws / 'work/upstream/psxrecomp'; downloads = store / 'downloads'; downloads.mkdir(exist_ok=True)
def fetch(pin):
    path = downloads / pin['file']
    if path.is_file() and path.stat().st_size == pin['size'] and sha256(path) == pin['sha256']: return path
    say(f"Downloading {pin['file']} ({pin['size'] >> 20} MB)")
    for attempt in range(3):
        try:
            with urllib.request.urlopen(pin['url'], timeout=60) as r, open(path.with_suffix('.part'), 'wb') as f: shutil.copyfileobj(r, f, 1 << 20)
            if sha256(path.with_suffix('.part')) == pin['sha256']: os.replace(path.with_suffix('.part'), path); return path
            say('The download did not match its checksum; trying again')
        except OSError as e: say(f'Download stopped ({e}); trying again'); time.sleep(5)
    sys.exit(f"{pin['file']} could not be downloaded. Check the internet connection and try again.")
stamp = ws / 'framework-ready.txt'
if not (stamp.is_file() and stamp.read_text() == pins['framework']['sha256'] and fw.is_dir()):
    zpath = fetch(pins['framework']); webp = fetch(pins['webp'])
    say('Unpacking the engine sources')
    if fw.exists(): shutil.rmtree(fw)
    pre = pins['framework']['prefix']
    with zipfile.ZipFile(zpath) as z:
        for info in z.infolist():
            if not info.filename.startswith(pre) or info.filename == pre: continue
            target = fw / info.filename[len(pre):]
            if info.is_dir(): target.mkdir(parents=True, exist_ok=True); continue
            target.parent.mkdir(parents=True, exist_ok=True)
            with z.open(info) as src, open(target, 'wb') as dst: shutil.copyfileobj(src, dst)
            mode = info.external_attr >> 16
            if mode & 0o111: os.chmod(target, 0o755)
    shutil.copy2(webp, fw / 'third_party' / pins['webp']['installed_file'])
    if sha256(fw / 'bios/openbios.bin') != pins['openbios_sha256']: sys.exit('The free OpenBIOS failed its check. Delete ' + str(ws) + ' and try again.')
    stamp.write_text(pins['framework']['sha256'])
# The build steps look for their tools in work/tooling/toolchain/bin: Termux's own, through small
# scripts (not links: clang finds its runtime files next to the path it was started by).
toolbin = ws / 'work/tooling/toolchain/bin'; toolbin.mkdir(parents=True, exist_ok=True)
for t in NEED + ['llvm-profdata', 'llvm-strip', 'llvm-ar', 'llvm-ranlib', 'ld.lld']:
    found = shutil.which(t, path=os.path.join(prefix, 'bin'))
    if not found: continue
    w = toolbin / t
    if w.is_symlink() or w.exists(): w.unlink()
    w.write_text(f'#!{prefix}/bin/sh\nexec "{found}" "$@"\n'); w.chmod(0o755)
recompiler = ws / 'work/build-framework/psxrecomp-game'
if not recompiler.is_file():
    say('Building the recompiler (a few minutes)')
    build = ws / 'work/build-framework'
    run(['cmake', '-S', fw / 'recompiler', '-B', build, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
         '-DCMAKE_C_COMPILER=clang', '-DCMAKE_CXX_COMPILER=clang++', '-DPSXRECOMP_ENABLE_CHD=OFF', '-DBUILD_TESTING=OFF'])
    run(['cmake', '--build', build, '--target', 'psxrecomp-game', '-j', str(max(1, min(4, os.cpu_count() or 1)))])
bios = ws / 'work/build-stage2/bios'; bios.mkdir(parents=True, exist_ok=True)
for name in ('openbios.bin', 'OpenBIOS.LICENSE'): shutil.copy2(fw / 'bios' / name, bios / name)

# ---- the game's code from your disc, then the app ----
env = dict(os.environ, RR_GENERATE_ONLY='1')
# Every time (a few minutes): it also refreshes the project folder from this package's source,
# so a newer package is what gets compiled.
say('Generating the game code from your disc (a few minutes)')
if True:
    run([sys.executable, package / 'tools/install_game.py', '--data-root', store, '--workspace', ws], env=env)
say('Compiling the game for this phone (the long part: about 1 hour; keep the phone charging)')
run([sys.executable, package / 'tools/build_android.py', '--data-root', store, '--workspace', ws])
say((store / 'android-status.txt').read_text().splitlines()[0])
say('Open the .apk from your Downloads folder to install it (allow "install unknown apps" for Files if asked).')
