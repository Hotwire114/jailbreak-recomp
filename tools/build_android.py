"""Make the Android app from the player's own installed game (launcher: Game installation >
Make the Android app). PROGRESS-android.md.

build_android.py --data-root STORE --workspace TOOLKIT [--accept-licence]

Needs the PC game built first: it compiles the same generated game code (STORE/compile) for
phones (64-bit ARM, Android 10+) with Google's NDK, which it downloads once after the player has
accepted Google's Android SDK licence (licences/android-sdk-license.txt; pinned in
recipe/android.json), with the same speed settings as the PC game (ThinLTO, the speed profile).
The app is then put together and signed in Python (tools/apk_sign.py) with a key made on this PC:
STORE/Jailbreak Recomp (Android).apk. The app holds the game's code but not the disc: on the
phone it asks for the player's .bin once (source/android/java/.../SetupActivity.java).
Progress and the result go to STORE/android-status.txt (first line; "progress=N" second line),
the details to STORE/android-build.log. Nothing here leaves the PC.
Independently authored. LGPL-2.1-or-later."""
import argparse, hashlib, json, os, pathlib, re, shutil, subprocess, sys, time, urllib.request, zipfile
import setup_report, apk_sign

EXE_HASH = '52a3e28b2f97e49d8122eb4f510041e64dce046fd8fa9d4cdc49f9e64ff66a7b'
p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--data-root', type=pathlib.Path, required=True)
p.add_argument('--workspace', type=pathlib.Path, required=True)
p.add_argument('--accept-licence', action='store_true', help='the player accepted the Android SDK licence')
args = p.parse_args()
# On the phone itself (tools/build_on_phone.py): Termux's own clang builds for the phone it runs on,
# so no NDK is downloaded and no licence is needed.
TERMUX = 'com.termux' in os.environ.get('PREFIX', '')
store = setup_report.plain_path(args.data_root.resolve()) or args.data_root.resolve()
workspace = setup_report.plain_path(args.workspace.resolve()) or args.workspace.resolve()
PYTHON = str(setup_report.plain_path(sys.executable) or sys.executable)
package = pathlib.Path(__file__).resolve().parent.parent
X = '.exe' if os.name == 'nt' else ''
HOST = 'windows' if os.name == 'nt' else 'linux'
kit = store / 'android-kit'
kit.mkdir(parents=True, exist_ok=True)
log = (store / 'android-build.log').open('w', encoding='utf-8', buffering=1)
OUT = store / 'Jailbreak Recomp (Android).apk'

def say(m): log.write(m + '\n'); print(m, flush=True)
def status(m, percent=None):
    say(m)
    (store / 'android-status.txt').write_text(m + (f'\nprogress={percent}\n' if percent is not None else '\n'), encoding='utf-8')
def fail(m):
    status('ANDROID FAILED: ' + m); log.close(); sys.exit(1)
def digest(path, algo='sha256'):
    h = hashlib.new(algo)
    with open(path, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''): h.update(b)
    return h.hexdigest()
def long_path(path):
    """Windows: the NDK has deep folders; the \\\\?\\ form has no 260-letter limit."""
    s = str(path)
    return '\\\\?\\' + s if os.name == 'nt' and not s.startswith('\\\\?\\') else s

def run(command, env, cwd=None, progress=None):
    say('Running ' + pathlib.Path(str(command[0])).name + ' ' + ' '.join(str(c) for c in command[1:4]))
    proc = subprocess.Popen([str(c) for c in command], cwd=cwd, env=env, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, text=True, errors='replace')
    last = 0
    for line in proc.stdout:
        log.write(line)
        m = re.match(r'\[(\d+)/(\d+)\]', line)
        if progress and m and time.monotonic() - last > 2:
            last = time.monotonic(); progress(int(m.group(1)), int(m.group(2)))
    if proc.wait():
        say(setup_report.tool_failed(pathlib.Path(str(command[0])).name, proc.returncode, 'Android build', store / 'android-build.log'))
        raise RuntimeError(f'{pathlib.Path(str(command[0])).name} failed (exit {proc.returncode})')

say(setup_report.header('build_android.py', package, store, workspace))
try:
    pins = json.loads((package / 'recipe' / 'android.json').read_text(encoding='utf-8'))
    ndk_pin = pins['ndk'][HOST] if not TERMUX else None
    # ---- the PC game first: its generated code is what gets compiled for phones ----
    source = store / 'runtime-project'
    exe = store / 'inputs' / 'SLUS_010.53'
    if not (source / 'CMakeLists.txt').is_file() or not (store / 'compile' / 'framework-generated').is_dir() or not exe.is_file():
        fail('Set up the PC game first (Game installation), then make the Android app.')
    if digest(exe) != EXE_HASH:
        fail('The installed game is not the supported disc. Repair / re-import the game first.')
    toolbin = workspace / 'work/tooling/toolchain/bin'
    framework = workspace / 'work/upstream/psxrecomp'
    if not (toolbin / ('cmake' + X)).is_file() or not framework.is_dir():
        fail('The build tools are missing. Choose Run setup again first.')

    # ---- Google's NDK, once, after the licence (a PC; the phone has its own compiler) ----
    if TERMUX:
        ndk = None; llvm = pathlib.Path(os.environ['PREFIX']) / 'bin'
    else:
        accepted = kit / 'licence-accepted.txt'
        if args.accept_licence and not accepted.exists():
            accepted.write_text('Android SDK licence (licences/android-sdk-license.txt) accepted on ' + time.strftime('%Y-%m-%d %H:%M') + '\n', encoding='utf-8')
        if not accepted.exists():
            fail("Google's Android SDK licence has to be accepted before its NDK is downloaded.")
        ndk = kit / pins['ndk']['folder']
        ready = kit / 'ndk-ready.json'
        want = {'version': pins['ndk']['version'], 'sha1': ndk_pin['sha1']}
        if not (ready.is_file() and json.loads(ready.read_text()) == want and ndk.is_dir()):
            downloads = store / 'downloads'; downloads.mkdir(exist_ok=True)
            archive = downloads / ndk_pin['file']
            def archive_ok(path):
                if not path.is_file() or path.stat().st_size != ndk_pin['size']: return False
                if digest(path, 'sha1') != ndk_pin['sha1']: return False
                return 'sha256' not in ndk_pin or digest(path) == ndk_pin['sha256']
            if not archive_ok(archive):
                part = archive.with_suffix('.zip.partial')
                for attempt in range(3):
                    try:
                        with urllib.request.urlopen(ndk_pin['url'], timeout=60) as r, open(part, 'wb') as f:
                            done, total = 0, ndk_pin['size']
                            for b in iter(lambda: r.read(1 << 20), b''):
                                f.write(b); done += len(b)
                                if done % (32 << 20) < (1 << 20):
                                    status(f"Downloading Google's Android NDK: {done >> 20} of {total >> 20} MB (first time only)", done * 30 // total)
                        if archive_ok(part): os.replace(part, archive); break
                        say('Download did not match its checksum; trying again')
                    except OSError as e:
                        say(f'Download stopped ({e}); trying again'); time.sleep(5)
                if not archive_ok(archive):
                    fail("Google's Android NDK could not be downloaded (or failed its checksum). Check the internet connection and try again.")
            status("Unpacking Google's Android NDK (first time only)", 32)
            stage = kit / 'ndk-unpack'
            if stage.exists(): shutil.rmtree(long_path(stage), ignore_errors=True)
            with zipfile.ZipFile(archive) as z:
                names = z.infolist()
                for i, info in enumerate(names):
                    z.extract(info, long_path(stage))
                    if i % 2000 == 0: status("Unpacking Google's Android NDK (first time only)", 32 + i * 6 // len(names))
                    # zip keeps Unix modes: the Linux tools must stay runnable
                    mode = info.external_attr >> 16
                    if mode and os.name != 'nt': os.chmod(stage / info.filename, mode & 0o7777)
            if ndk.exists(): shutil.rmtree(long_path(ndk), ignore_errors=True)
            os.replace(stage / pins['ndk']['folder'], ndk)
            shutil.rmtree(long_path(stage), ignore_errors=True)
            ready.write_text(json.dumps(want))
        llvm = ndk / 'toolchains/llvm/prebuilt' / ('windows-x86_64' if os.name == 'nt' else 'linux-x86_64') / 'bin'

    # ---- the speed profile, in the NDK compiler's format (same counts, older file version) ----
    profile = package / 'recipe' / 'game.profdata'
    ndk_profile = kit / 'game-ndk.profdata'
    env = os.environ.copy()
    env['PATH'] = str(toolbin) + os.pathsep + env.get('PATH', '')
    env['SOURCE_DATE_EPOCH'] = '1792281600'
    temp = store / 'build-temp'; temp.mkdir(exist_ok=True)
    env['TMPDIR'] = env['TEMP'] = env['TMP'] = str(temp)
    pgo = ''
    if profile.is_file():
        src_hash = digest(profile)
        stamp = kit / 'game-ndk.profdata.source'
        if not (ndk_profile.is_file() and stamp.is_file() and stamp.read_text().strip() == src_hash):
            status('Preparing the speed profile for phones', 39)
            try:
                if TERMUX:   # the phone's LLVM is older than the PC toolkit's: it reads the text copy
                    packed = package / 'recipe' / 'game.proftext.xz'   # made by make_phone_profile.py
                    made_from = package / 'recipe' / 'game.proftext.source'
                    if not (packed.is_file() and made_from.is_file() and made_from.read_text().strip() == src_hash):
                        raise RuntimeError('no text copy of this speed profile')
                    import lzma
                    text = kit / 'game.proftext'
                    text.write_bytes(lzma.decompress(packed.read_bytes()))
                    run([llvm / 'llvm-profdata', 'merge', '-o', ndk_profile, text], env)
                    text.unlink()
                else:
                    text = kit / 'game.proftext'
                    run([toolbin / ('llvm-profdata' + X), 'merge', '--text', '-o', text, profile], env)
                    run([llvm / ('llvm-profdata' + X), 'merge', '-o', ndk_profile, text], env)
                    text.unlink()
                stamp.write_text(src_hash)
            except (RuntimeError, OSError):
                say('Speed profile not usable here: building without it (the game is the same, a little slower)')
                ndk_profile.unlink(missing_ok=True)
        pgo = str(ndk_profile) if ndk_profile.is_file() else ''

    # ---- the project: the PC game's, plus the Android parts ----
    status('Preparing the Android build', 40)
    project = store / 'android-project'
    shutil.copytree(source, project, dirs_exist_ok=True)
    (project / 'linux-compat').mkdir(exist_ok=True)
    for f in (package / 'source/linux-compat').iterdir():
        if f.is_file(): shutil.copy2(f, project / 'linux-compat' / f.name)
    (project / 'android').mkdir(exist_ok=True)
    shutil.copy2(package / 'source/android/android_touch.c', project / 'android/android_touch.c')
    for name in ('gles_port.py', 'android_port.py'):
        shutil.copy2(package / 'tools' / name, project / name)
    # Jobs as PC setup sizes them (install_game.py build_jobs): one per CPU thread (one left for
    # the PC), 0.75 GB of free memory each. ThinLTO's link runs that many backends too: with every
    # thread of a 24-thread PC it took ~10 GB (12 Dec), so the memory rule matters here.
    jobs = max(2, (os.cpu_count() or 2) - 1)
    if os.name == 'nt':
        import ctypes
        class Memory(ctypes.Structure):
            _fields_ = [('length', ctypes.c_ulong), ('load', ctypes.c_ulong)] + [(n, ctypes.c_ulonglong) for n in ('total', 'available', 'page_total', 'page_available', 'virtual_total', 'virtual_available', 'extended')]
        m = Memory(); m.length = ctypes.sizeof(m)
        if ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(m)): jobs = max(2, min(jobs, int(m.available / (0.75 * 2**30))))
    elif not TERMUX:
        try:
            for line in open('/proc/meminfo'):
                if line.startswith('MemAvailable:'): jobs = max(2, min(jobs, int(int(line.split()[1]) * 1024 / (0.75 * 2**30))))
        except (OSError, ValueError): pass
    if os.environ.get('RR_BUILD_JOBS'): jobs = int(os.environ['RR_BUILD_JOBS'])
    lto = 'ON'
    if TERMUX:
        # A phone: one job per 1.5 GB of free memory (the biggest game files need about that),
        # and ThinLTO's link (about 2 GB) only with 6 GB or more.
        free = total = 0
        try:
            for line in open('/proc/meminfo'):
                if line.startswith('MemAvailable:'): free = int(line.split()[1]) * 1024
                if line.startswith('MemTotal:'): total = int(line.split()[1]) * 1024
        except (OSError, ValueError): pass
        jobs = max(1, min(os.cpu_count() or 1, int(free / (1.5 * 2**30)) or 1))
        if total and total < 6 * 2**30: lto = 'OFF'
    if os.environ.get('RR_BUILD_THINLTO') == '0': lto = 'OFF'
    build = kit / 'build'
    # SDL3 and zlib for Android come from their pinned, hash-checked upstream archives
    # (framework third_party/deps.manifest): the PC toolkit only carries Windows builds of them.
    configure = [toolbin / ('cmake' + X), '--fresh', '-S', project, '-B', build, '-G', 'Ninja',
                 '-DCMAKE_MAKE_PROGRAM=' + str(toolbin / ('ninja' + X)),
                 '-DCMAKE_BUILD_TYPE=Release', '-DPSXRECOMP_ROOT=' + str(framework), '-DRR_PRIVATE_ROOT=' + str(store / 'compile'),
                 '-DPSX_DEPS_OFFLINE=OFF', '-DPython3_EXECUTABLE=' + PYTHON, '-DPSX_PYTHON=' + PYTHON, '-DPSX_ENABLE_VULKAN=OFF',
                 '-DRR_THINLTO=' + lto, '-DRR_LINK_JOBS=' + str(jobs), '-DRR_PGO_GENERATE=OFF', '-DRR_PGO_USE=' + pgo,
                 '-DRR_NETPLAY=OFF', '-DRR_GLES=ON', '-DCMAKE_DISABLE_FIND_PACKAGE_OpenSSL=TRUE',
                 # -g0: the NDK's toolchain file asks for full debug info on every file, which made the last
                 # step (ThinLTO) take half an hour; the app never carries it (stripped below).
                 '-DCMAKE_C_FLAGS=-fPIC -g0', '-DCMAKE_CXX_FLAGS=-fPIC -g0']
    if TERMUX:
        # Termux's clang builds for the phone it runs on (CMake: system Android). The app may only
        # use the phone's own libraries: C++ library linked in, nothing from Termux's folder.
        # The graphics / window / log libraries are the phone's own (/system/lib64): Termux ships
        # only their headers (mesa-dev). Linked through a folder holding just those four.
        syslibs = kit / 'system-libs'; syslibs.mkdir(exist_ok=True)
        for name in ('libGLESv3.so', 'libEGL.so', 'libandroid.so', 'liblog.so', 'libz.so'):
            link = syslibs / name
            if not link.exists(): os.symlink('/system/lib64/' + name, link)
        # Termux has no static C++ library: libc++_shared.so goes into the app beside libmain.so
        # (Android loads a library's needs from the app's own lib folder).
        flags = f'-L{syslibs}'
        # Only libraries every phone has: the phone's zlib (not Termux's libz.so.1), SDL's own iconv
        # (not Termux's libiconv.so). Checked after linking (TERMUX_FREE below).
        configure += ['-DZLIB_LIBRARY=' + str(syslibs / 'libz.so'), '-DZLIB_INCLUDE_DIR=' + os.path.join(os.environ['PREFIX'], 'include'),
                      '-DSDL_SYSTEM_ICONV=OFF', '-DSDL_LIBICONV=OFF']
        # libwebp's CMake (Android) builds ${ANDROID_NDK}/sources/android/cpufeatures/cpu-features.c,
        # used only on 32-bit ARM (WEBP_ANDROID_NEON). No NDK here: an empty stand-in for 64-bit phones.
        cpuf = kit / 'ndk-standin/sources/android/cpufeatures'; cpuf.mkdir(parents=True, exist_ok=True)
        (cpuf / 'cpu-features.h').write_text('/* empty: 64-bit phones need none of it (build_android.py) */\n')
        (cpuf / 'cpu-features.c').write_text('/* empty: 64-bit phones need none of it (build_android.py) */\nint rr_cpufeatures_standin;\n')
        configure += ['-DANDROID_NDK=' + str(kit / 'ndk-standin')]
        # Termux's clang targets Android 7 (API 24); C11 timespec_get (engine dma.c) is declared from
        # API 29. Same clock through clock_gettime, C files only.
        compat = kit / 'termux-compat.h'
        compat.write_text('#if defined(__ANDROID__) && __ANDROID_API__ < 29\n#include <time.h>\n'
                          'static inline int rr_timespec_get(struct timespec *ts, int base) { return clock_gettime(CLOCK_REALTIME, ts) == 0 ? base : 0; }\n'
                          '#define timespec_get rr_timespec_get\n#ifndef TIME_UTC\n#define TIME_UTC 1\n#endif\n#endif\n')
        configure = [c for c in configure if not str(c).startswith('-DCMAKE_C_FLAGS=')] + [f'-DCMAKE_C_FLAGS=-fPIC -g0 -include {compat}']
        configure += ['-DCMAKE_C_COMPILER=' + str(llvm / 'clang'), '-DCMAKE_CXX_COMPILER=' + str(llvm / 'clang++'),
                      '-DCMAKE_SHARED_LINKER_FLAGS=' + flags, '-DCMAKE_EXE_LINKER_FLAGS=' + flags]
    else:
        configure += ['-DCMAKE_TOOLCHAIN_FILE=' + str(ndk / 'build/cmake/android.toolchain.cmake'),
                      '-DANDROID_ABI=' + pins['abi'], '-DANDROID_PLATFORM=android-' + str(pins['min_android_api'])]
    run(configure, env)
    label = 'Building the Android app'
    def progress(n, t): status(f'{label}: {40 + 55 * n // max(1, t)}% - keep this window open', 40 + 55 * n // max(1, t))
    status(f'{label} ({jobs} jobs) - keep this window open', 41)
    env['NINJA_STATUS'] = '[%f/%t] '
    command = [toolbin / ('cmake' + X), '--build', build, '--target', 'rr-game', '-j', str(jobs)]
    try: run(command, env, progress=progress)
    except RuntimeError: say('Build stopped; trying once more'); time.sleep(5); run(command, env, progress=progress)

    # ---- the app ----
    status('Putting the Android app together', 96)
    lib = kit / 'libmain.so'
    strip = llvm / ('llvm-strip' + X)
    if TERMUX and not strip.is_file(): strip = llvm / 'strip'
    run([strip, '--strip-unneeded', '-o', lib, build / 'RoadRashNativeResearch'], env)
    if TERMUX:   # every library the game needs must be on every phone (or travel in the app)
        PHONE_LIBS = {'libc.so', 'libm.so', 'libdl.so', 'liblog.so', 'libz.so', 'libandroid.so', 'libEGL.so',
                      'libGLESv1_CM.so', 'libGLESv2.so', 'libGLESv3.so', 'libOpenSLES.so', 'libaaudio.so',
                      'libvulkan.so', 'libjnigraphics.so', 'libmediandk.so', 'libc++_shared.so'}
        dyn = subprocess.run(['readelf', '-d', str(lib)], capture_output=True, text=True).stdout
        needed = set(re.findall(r'\(NEEDED\)\s+Shared library: \[([^\]]+)\]', dyn))
        if not needed or needed - PHONE_LIBS:
            raise RuntimeError('the game needs libraries a phone does not have: ' + ', '.join(sorted(needed - PHONE_LIBS) or ['(none read)']))
    assets = kit / 'apk-assets'
    if assets.exists(): shutil.rmtree(assets)
    shutil.copytree(package / 'source/android/setup', assets / 'setup')
    (assets / 'setup/runtime/bios').mkdir(parents=True, exist_ok=True)
    for name in ('openbios.bin', 'OpenBIOS.LICENSE'):
        shutil.copy2(build / 'bios' / name, assets / 'setup/runtime/bios' / name)
    (assets / 'setup/expected-exe.sha256').write_text(digest(exe) + '\n')
    key, cert = apk_sign.load_key(str(kit / 'signing-key.json'))
    abi = pins['abi']
    if TERMUX:
        import platform
        abi = {'aarch64': 'arm64-v8a', 'x86_64': 'x86_64'}.get(platform.machine(), abi)
    extra = [str(pathlib.Path(os.environ['PREFIX']) / 'lib/libc++_shared.so')] if TERMUX else []
    apk = apk_sign.sign_v2(apk_sign.build_zip(str(package / 'android-kit/base.apk'), str(package / 'android-kit/classes.dex'),
                                              str(lib), str(assets), abi, extra), key, cert)
    out = OUT
    if TERMUX:
        # The phone's Downloads folder (termux-setup-storage), where Files can open it to install.
        downloads = pathlib.Path.home() / 'storage' / 'downloads'
        if downloads.is_dir(): out = downloads / OUT.name
    tmp = out.with_suffix('.part'); tmp.write_bytes(apk); os.replace(tmp, out)
    status(f'ANDROID READY: {out}', 100)
    log.close()
except SystemExit:
    raise
except Exception as error:
    say(setup_report.failure(error, 'Android build'))
    status('ANDROID FAILED: the Android build stopped. See android-build.log in the installation folder.')
    log.close(); sys.exit(1)
