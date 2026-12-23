"""Make recipe/game.proftext.xz: the speed profile (recipe/game.profdata) as compressed text, for
phone builds (build_on_phone.py). The phone's compiler (Termux) is older than the PC toolkit's and
can't read game.profdata itself; the text form works with any version. About 1 MB.

Run it on the PC after every profile retrain, before packaging a release:
    python tools/make_phone_profile.py --llvm-profdata <toolkit>/work/tooling/toolchain/bin/llvm-profdata.exe
It also writes recipe/game.proftext.source (the profile's sha256): a phone build uses the text copy
only when that matches, so a stale copy is skipped (the build still works, a little slower).
"""
import argparse, hashlib, lzma, pathlib, subprocess, tempfile

recipe = pathlib.Path(__file__).resolve().parent.parent / 'recipe'
ap = argparse.ArgumentParser()
ap.add_argument('--llvm-profdata', required=True)
args = ap.parse_args()
profile = recipe / 'game.profdata'
with tempfile.TemporaryDirectory() as tmp:
    text = pathlib.Path(tmp) / 'game.proftext'
    subprocess.run([args.llvm_profdata, 'merge', '--text', '-o', str(text), str(profile)], check=True)
    (recipe / 'game.proftext.xz').write_bytes(lzma.compress(text.read_bytes(), preset=9))
(recipe / 'game.proftext.source').write_text(hashlib.sha256(profile.read_bytes()).hexdigest() + '\n')
print('Wrote', recipe / 'game.proftext.xz', (recipe / 'game.proftext.xz').stat().st_size, 'bytes')
