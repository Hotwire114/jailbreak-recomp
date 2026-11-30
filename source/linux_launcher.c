/* Road Rash Jailbreak launcher for Linux (SDL3). LGPL-2.1-or-later. Original author code.
 * No original/translated game code or game artwork is linked into this binary: the player
 * imports their own disc, and the native game is compiled on their PC (tools/setup_game.py).
 *
 * The same steps as the Windows launcher, in one window driven by keyboard, mouse or a
 * controller (Steam Deck): find your game (.bin/.cue/.iso, checked against the original
 * disc), set up (the Linux build tools, then the local build, with its progress), Play.
 * Settings beyond these live in the game's own PC menu. Paths follow XDG: the player's data
 * (disc copy, build, saves, launcher.ini) is in $XDG_DATA_HOME/RoadRashJailbreak, by default
 * ~/.local/share/RoadRashJailbreak. Text is our own HD lettering (Roboto Flex, OFL). */
#define _GNU_SOURCE
#include <SDL3/SDL.h>
#include "disc_reader.h"          /* linux-compat/windows.h underneath */
#include <zlib.h>
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdatomic.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define GAME_EXE_SHA256 "52a3e28b2f97e49d8122eb4f510041e64dce046fd8fa9d4cdc49f9e64ff66a7b"
extern char **environ;
#include "linux_launcher_draw.h"
static uint64_t rr_ticks(void) { return SDL_GetTicks(); }
static atomic_int worker_busy, worker_result;

/* ---- Paths ---------------------------------------------------------------------------- */
static char appdir[4096], store[4096];
static void path_join(char *out, size_t cap, const char *a, const char *b) { snprintf(out, cap, "%s/%s", a, b); }
static int exists(const char *p) { struct stat st; return !stat(p, &st); }
static void make_dirs(const char *path) {
    char tmp[4096]; snprintf(tmp, sizeof tmp, "%s", path);
    for (char *p = tmp + 1; *p; p++) if (*p == '/') { *p = 0; mkdir(tmp, 0755); *p = '/'; }
    mkdir(tmp, 0755);
}
static void find_paths(void) {
    ssize_t n = readlink("/proc/self/exe", appdir, sizeof appdir - 1);
    if (n <= 0) snprintf(appdir, sizeof appdir, ".");
    else { appdir[n] = 0; char *s = strrchr(appdir, '/'); if (s) *s = 0; }
    const char *xdg = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
    if (getenv("RR_DATA_ROOT") && *getenv("RR_DATA_ROOT")) snprintf(store, sizeof store, "%s", getenv("RR_DATA_ROOT"));
    else if (xdg && *xdg) snprintf(store, sizeof store, "%s/RoadRashJailbreak", xdg);
    else snprintf(store, sizeof store, "%s/.local/share/RoadRashJailbreak", home && *home ? home : "/tmp");
    make_dirs(store);
}
/* UTF-8 POSIX path -> wide (disc_reader.h takes wide paths, linux-compat turns them back). */
static void widen(const char *in, wchar_t *out, int cap) { if (!MultiByteToWideChar(CP_UTF8, 0, in, -1, out, cap)) out[0] = 0; }
static char *read_text(const char *path, size_t limit) {
    FILE *f = fopen(path, "rb"); if (!f) return NULL;
    char *b = malloc(limit + 1); size_t n = b ? fread(b, 1, limit, f) : 0; fclose(f);
    if (b) b[n] = 0; return b;
}

/* ---- State ------------------------------------------------------------------------------ */
static char discfile[4200], receipt[4200], game_exe[4200];
static pid_t builder = -1, game = -1; static Uint64 game_started;

static SDL_Mutex *lock; static char *pending_file;   /* chosen in the file dialog or dropped */

/* The Windows launcher's checks (launcher.c validate_disc), the reasons in the same words. */
static int open_ok_disc(const wchar_t *path) {
    Disc d = {0}; Entry root, entry; unsigned char *bytes = NULL; char hash[65]; int ok = 0;
    if (!open_disc(path, &d, &root)) {
        unsigned char m[8] = {0}; char p8[4200]; WideCharToMultiByte(CP_UTF8, 0, path, -1, p8, sizeof p8, NULL, NULL);
        FILE *f = fopen(p8, "rb"); size_t n = f ? fread(m, 1, 8, f) : 0; if (f) fclose(f);
        if (!f) fail("The file could not be opened. If you picked a .cue, keep its .bin in the same folder.");
        else if (n >= 4 && !memcmp(m, "PK\3\4", 4)) fail("This is a zip file. Extract it first, then pick the .bin or .cue inside.");
        else if (n >= 6 && !memcmp(m, "7z\xBC\xAF\x27\x1C", 6)) fail("This is a 7z archive. Extract it first, then pick the .bin or .cue inside.");
        else if (n >= 4 && !memcmp(m, "Rar!", 4)) fail("This is a RAR archive. Extract it first, then pick the .bin or .cue inside.");
        else if (n >= 8 && !memcmp(m, "MComprHD", 8)) fail("CHD images aren't supported. Pick a .bin/.cue rip of your disc instead.");
        else fail("This file isn't a PlayStation disc image. Pick the .bin (or .cue) of your Road Rash: Jailbreak disc.");
    } else if (!find_file(&d, root, "/SLUS_010.53", &entry)) {
        fail("This is a different game or another region's version. Only the USA disc, SLUS-01053, is supported.");
    } else {
        bytes = read_entry(&d, entry);
        if (bytes && entry.size >= 2048 && !memcmp(bytes, "PS-X EXE", 8) && sha256(bytes, entry.size, hash) && !strcmp(hash, GAME_EXE_SHA256)) ok = 1;
        else fail("This is Road Rash: Jailbreak (USA), but its game file doesn't match the original disc: the copy is modified, patched or damaged. Rip it again from your disc.");
    }
    free(bytes); if (d.fp) fclose(d.fp);
    return ok;
}
static int validate(const char *path) { wchar_t w[4200]; widen(path, w, 4200); return open_ok_disc(w); }

static int build_current(void) {
    if (!exists(game_exe) || !exists(receipt)) return 0;
    char *data = read_text(receipt, 65536), idfile[4200]; path_join(idfile, sizeof idfile, appdir, "game-build-id.txt");
    char *id = read_text(idfile, 64); int ok = 0;
    if (data) ok = id && strlen(id) >= 64 ? (id[64] = 0, strstr(data, id) != NULL) : strstr(data, "rr-pc-1.2") != NULL;
    free(data); free(id);
    return ok;
}
static void refresh_state(void) {
    if (state == S_RUNNING || state == S_BUILDING || state == S_IMPORTING) return;
    if (!exists(discfile) || !validate(discfile)) { state = S_NO_GAME; return; }
    state = build_current() ? S_READY : (state == S_FAILED ? S_FAILED : S_NEED_BUILD);
}

/* ---- Import (worker thread) ------------------------------------------------------------- */
static int resolve_cue(char *path, size_t cap) {
    size_t n = strlen(path); if (n < 4 || strcasecmp(path + n - 4, ".cue")) return 1;
    char *b = read_text(path, 8192); if (!b) return fail("The .cue file could not be opened.");
    int ok = 0;
    if (strlen(b) >= 8192 || !strstr(b, "INDEX 01 00:00:00") || strstr(b, "TRACK 02")) fail("This .cue describes more than one track, which isn't the Road Rash: Jailbreak (USA) layout. Pick the game's .bin file directly.");
    else {
        char *first = strstr(b, "FILE \"");
        if (!first) fail("This .cue doesn't name a .bin file. Pick the .bin file directly.");
        else {
            first += 6; char *last = strchr(first, '"');
            if (!last || last - first > 2000) fail("This .cue's .bin file name couldn't be read. Pick the .bin file directly.");
            else { *last = 0; char *slash = strrchr(path, '/'); if (slash) slash[1] = 0; else path[0] = 0;
                if (strlen(path) + strlen(first) + 1 < cap) {
                    size_t dir_len = strlen(path); strcat(path, first); ok = 1;
                    /* Cues made on Windows often name GAME.BIN for game.bin: Linux names are exact. */
                    if (!exists(path)) {
                        path[dir_len] = 0; DIR *d = opendir(dir_len ? path : ".");
                        struct dirent *e; int found = 0;
                        while (d && (e = readdir(d))) if (!strcasecmp(e->d_name, first) && dir_len + strlen(e->d_name) + 1 < cap) { strcat(path, e->d_name); found = 1; break; }
                        if (d) closedir(d);
                        if (!found) { strcat(path, first); ok = fail("The .bin this .cue names isn't next to it. Keep the .cue and its .bin in the same folder, or pick the .bin directly."); }
                    }
                } }
        }
    }
    free(b); return ok;
}
static int copy_with_progress(const char *from, const char *to) {
    int in = open(from, O_RDONLY | O_CLOEXEC); if (in < 0) return 0;
    struct stat st; if (fstat(in, &st)) { close(in); return 0; }
    int out = open(to, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644); if (out < 0) { close(in); return 0; }
    static char buf[1 << 20]; off_t done = 0; int ok = 1;
    for (;;) {
        ssize_t n = read(in, buf, sizeof buf); if (n < 0) { if (errno == EINTR) continue; ok = 0; break; } if (!n) break;
        for (ssize_t w = 0; w < n;) { ssize_t k = write(out, buf + w, (size_t)(n - w)); if (k < 0) { if (errno == EINTR) continue; ok = 0; break; } w += k; }
        if (!ok) break; done += n; if (st.st_size) import_progress = (int)(done * 100 / st.st_size);
    }
    if (fsync(out)) ok = 0; if (close(out)) ok = 0; close(in);
    return ok;
}
static int import_thread(void *arg) {
    char *source = arg, temp[4200]; path_join(temp, sizeof temp, store, "installed-disc.importing");
    error_text[0] = 0;
    int ok = resolve_cue(source, 4096) && validate(source);
    if (ok && !(copy_with_progress(source, temp) && validate(temp) && !rename(temp, discfile))) {
        ok = 0; unlink(temp); fail("Your game file is fine, but it couldn't be copied into the launcher's folder. Check your free disk space and try again.");
    }
    free(source); worker_result = ok; worker_busy = 0; return 0;
}
static void start_import(const char *path) {
    if (worker_busy || state == S_RUNNING || state == S_BUILDING) return;
    char *copy = malloc(4200); if (!copy) return; snprintf(copy, 4200, "%s", path);
    worker_busy = 1; import_progress = 0; state = S_IMPORTING;
    snprintf(notice, sizeof notice, "INSTALLING YOUR GAME DATA - YOU ONLY NEED TO IMPORT ONCE"); detail[0] = 0;
    SDL_Thread *t = SDL_CreateThread(import_thread, "import", copy);
    if (!t) { free(copy); worker_busy = 0; state = S_NO_GAME; snprintf(notice, sizeof notice, "Could not start the game import."); }
    else SDL_DetachThread(t);
}
static void dialog_done(void *user, const char *const *files, int filter) {
    (void)user; (void)filter;
    if (!files || !files[0]) return;
    SDL_LockMutex(lock); free(pending_file); pending_file = strdup(files[0]); SDL_UnlockMutex(lock);
}

/* ---- Processes ------------------------------------------------------------------------- */
/* argv[0] run in cwd (NULL: appdir) with stdout+stderr in log (NULL: /dev/null); env NULL: ours.
 * group: its own process group (setup: closing the launcher stops the compilers under it too).
 * Signals start at their defaults (the launcher ignores SIGPIPE; children should not). */
static pid_t spawn_ex(char *const argv[], const char *cwd, const char *log, char *const env[], int group) {
    posix_spawn_file_actions_t fa; posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&fa, 1, log ? log : "/dev/null", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    posix_spawn_file_actions_adddup2(&fa, 1, 2);
    posix_spawn_file_actions_addchdir_np(&fa, cwd ? cwd : appdir);
    posix_spawnattr_t at; posix_spawnattr_init(&at);
    sigset_t none, defaults; sigemptyset(&none); sigemptyset(&defaults); sigaddset(&defaults, SIGPIPE);
    posix_spawnattr_setsigmask(&at, &none); posix_spawnattr_setsigdefault(&at, &defaults);
    short flags = POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF;
    if (group) { posix_spawnattr_setpgroup(&at, 0); flags |= POSIX_SPAWN_SETPGROUP; }
    posix_spawnattr_setflags(&at, flags);
    pid_t pid = -1;
    int r = posix_spawn(&pid, argv[0], &fa, &at, argv, env ? env : environ);
    posix_spawn_file_actions_destroy(&fa); posix_spawnattr_destroy(&at);
    if (r) { errno = r; return -1; }
    return pid;
}
static pid_t spawn(char *const argv[], const char *cwd, const char *log, char *const env[]) { return spawn_ex(argv, cwd, log, env, 0); }
/* Helpers we never wait for (xdg-open): reaped in the main loop so none stays a zombie. */
static pid_t helpers[16];
static void reap_helpers(void) { for (int i = 0; i < 16; i++) if (helpers[i] > 0 && waitpid(helpers[i], NULL, WNOHANG) == helpers[i]) helpers[i] = 0; }
static void open_in_desktop(const char *path) {
    char *argv[] = { "/usr/bin/xdg-open", (char *)path, NULL };
    if (!exists(argv[0])) argv[0] = "/bin/xdg-open";
    pid_t p = spawn(argv, NULL, NULL, NULL);
    if (p < 0) { snprintf(notice, sizeof notice, "COULD NOT OPEN IT"); snprintf(detail, sizeof detail, "%s", path); return; }
    for (int i = 0; i < 16; i++) if (helpers[i] <= 0) { helpers[i] = p; break; }
}
static const char *system_python(void) {
    static const char *c[] = { "/usr/bin/python3", "/usr/local/bin/python3", "/bin/python3" };
    for (unsigned i = 0; i < 3; i++) if (exists(c[i])) return c[i];
    return NULL;
}
/* Setup: tools/linux_toolkit.py (system Python) installs the verified Linux build tools on
 * first use, then hands over to the tools' own Python running tools/setup_game.py. */
static void start_build(void) {
    if (state == S_BUILDING || state == S_RUNNING) return;
    char status[4200]; path_join(status, sizeof status, store, "build-status.txt"); unlink(status);
    const char *py = system_python();
    if (!py) { state = S_FAILED; snprintf(notice, sizeof notice, "SETUP NEEDS PYTHON 3"); snprintf(detail, sizeof detail, "Setup needs Python 3 for its first download (most Linux systems and SteamOS have it). Install python3, then choose Run setup again."); return; }
    char script[4200], log[4200]; path_join(script, sizeof script, appdir, "tools/linux_toolkit.py"); path_join(log, sizeof log, store, "setup-console.log");
    char *argv[] = { (char *)py, "-I", script, "--package", appdir, "--data-root", store, NULL };
    builder = spawn_ex(argv, NULL, log, NULL, 1);
    if (builder < 0) { state = S_FAILED; snprintf(notice, sizeof notice, "SETUP COULD NOT START"); snprintf(detail, sizeof detail, "The setup script could not be started (%s).", strerror(errno)); return; }
    state = S_BUILDING; build_percent = -1;
    snprintf(notice, sizeof notice, "PREPARING YOUR LOCAL NATIVE BUILD"); snprintf(detail, sizeof detail, "Starting setup...");
}
static void poll_build(void) {
    /* Exit first, then the status file: a "SETUP FAILED: ..." written just before the exit is
     * then always the one shown. */
    int status = 0; pid_t r = builder > 0 ? waitpid(builder, &status, WNOHANG) : 0;
    char path[4200]; path_join(path, sizeof path, store, "build-status.txt");
    char *t = read_text(path, 4096);
    if (t) {
        char *nl = strchr(t, '\n'); char *p = strstr(t, "progress=");
        if (p) build_percent = atoi(p + 9);
        if (nl) *nl = 0;
        if (t[0]) snprintf(detail, sizeof detail, "%s", t);
        free(t);
    }
    if (builder > 0) {
        if (r == builder) {
            builder = -1;
            int ok = WIFEXITED(status) && WEXITSTATUS(status) == 0 && build_current();
            if (ok) { state = S_READY; snprintf(notice, sizeof notice, "LOCAL GAME BUILD READY - SELECT PLAY"); detail[0] = 0; }
            else {
                state = S_FAILED; snprintf(notice, sizeof notice, "SETUP STOPPED");
                if (!strncmp(detail, "SETUP FAILED: ", 14)) memmove(detail, detail + 14, strlen(detail + 14) + 1);
                else if (!detail[0]) snprintf(detail, sizeof detail, "Setup stopped. Choose Run setup again; the log says what went wrong.");
            }
        }
    }
}

/* ---- Play -------------------------------------------------------------------------------- */
static void toml_string(FILE *f, const char *s) { fputc('"', f); for (; *s; s++) { if (*s == '"' || *s == '\\') fputc('\\', f); fputc(*s, f); } fputc('"', f); }
static const char *control_buttons[] = { "cross", "square", "left", "right", "r1", "l1", "r2", "start", "select", "up", "down", "circle", "triangle", "l2", "l3", "r3" };
static const char *key_defaults[] = { "X", "Z", "Left", "Right", "W", "Q", "R", "Return", "Right Shift", "Up", "Down", "S", "A", "E", "T", "Y", "F6", "F7" };
static const char *pad_defaults[] = { "a", "x", "dpleft", "dpright", "rightshoulder", "leftshoulder", "righttrigger", "start", "back", "dpup", "dpdown", "b", "y", "lefttrigger", "leftstick", "rightstick" };
/* launcher.ini [controls] keyN / padN (shared with the Windows launcher's Controls page). */
static void control_value(int pad, int i, char *out, size_t cap) {
    char ini[4200]; path_join(ini, sizeof ini, store, "launcher.ini");
    wchar_t wini[4200], key[16], def[40], val[64]; widen(ini, wini, 4200);
    swprintf(key, 16, L"%ls%d", pad ? L"pad" : L"key", i);
    widen(pad ? pad_defaults[i] : key_defaults[i], def, 40);
    GetPrivateProfileStringW(L"controls", key, def, val, 64, wini);
    WideCharToMultiByte(CP_UTF8, 0, val, -1, out, (int)cap, NULL, NULL);
}
static int write_runtime_settings(int pad_connected) {
    char runtime[4200], path[4200], exe[4200], saves[4200];
    path_join(runtime, sizeof runtime, store, "runtime"); path_join(exe, sizeof exe, store, "inputs/SLUS_010.53");
    path_join(saves, sizeof saves, store, "saves"); make_dirs(saves);
    char cue[4200]; path_join(cue, sizeof cue, store, "installed-disc.cue");
    path_join(path, sizeof path, store, "game.toml");
    FILE *f = fopen(path, "wb"); if (!f) return 0;
    fputs("[game]\nname=\"Road Rash Jailbreak\"\nid=\"SLUS-01053\"\nexe=", f); toml_string(f, exe);
    fputs("\ndisc=", f); toml_string(f, exists(cue) ? cue : discfile);
    fputs("\nplayers=2\nload_address=\"0x80010000\"\nentry_pc=\"0x8004032C\"\ntext_size=\"0x4B800\"\nstack_base=\"0x801FFFF0\"\n[recompiler]\nseeds=\"inputs/seeds.txt\"\nstrict=true\nout_dir=\"compile/framework-generated\"\n[runtime]\nwindow_title=\"Road Rash Jailbreak\"\nbios_hle=false\nopenbios=true\nidle_skip=true\nfast_boot=true\n[controller]\n", f);
    /* A controller connected at Play (the Steam Deck's own) is Player 1's, as a DualShock. */
    fprintf(f, "p1_device=\"%s\"\np1_mode=\"%s\"\nlock_mode=true\np2_device=\"none\"\np2_mode=\"digital\"\n", pad_connected ? "gamepad" : "keyboard", pad_connected ? "analog" : "digital");
    fputs("[video]\nrenderer=\"opengl\"\nwindow_width=1280\ninternal_resolution=\"720p\"\ndynamic_resolution=false\ntexture_filtering=\"nearest\"\naspect_ratio=\"4:3\"\nrender_thread=true\nframe_generation=false\nantialiasing_mode=\"off\"\nvsync=\"on\"\nlow_latency_input=true\nscanlines=false\nscanline_strength=0.50\n", f);
    int ok = !ferror(f); if (fclose(f)) ok = 0;
    char v[64];
    path_join(path, sizeof path, runtime, "keybinds.ini"); f = fopen(path, "wb");
    if (f) {
        fputs("[player1]\n", f);
        for (int i = 0; i < 16; i++) { control_value(0, i, v, sizeof v); fprintf(f, "%s=%s\n", control_buttons[i], v); }
        const char *axes[] = { "rs_up", "rs_down", "ls_left", "ls_right" };
        for (int i = 0; i < 4; i++) { control_value(0, i, v, sizeof v); fprintf(f, "%s=%s\n", axes[i], v); }
        control_value(0, 9, v, sizeof v); fprintf(f, "ls_up=%s\n", v); control_value(0, 10, v, sizeof v); fprintf(f, "ls_down=%s\n", v);
        if (ferror(f)) ok = 0; if (fclose(f)) ok = 0;
    } else ok = 0;
    path_join(path, sizeof path, runtime, "input.ini"); f = fopen(path, "wb");
    if (f) {
        fputs("[controller]\nenabled=true\ndevice=0\ndeadzone=3277\n[mapping]\n", f);
        for (int i = 0; i < 16; i++) { control_value(1, i, v, sizeof v); fprintf(f, "%s=%s\n", control_buttons[i], v); }
        fputs("ls_left=leftx-\nls_right=leftx+\nls_up=lefty-\nls_down=lefty+\nrs_up=righty-\nrs_down=righty+\nrs_left=rightx-\nrs_right=rightx+\n", f);
        if (ferror(f)) ok = 0; if (fclose(f)) ok = 0;
    } else ok = 0;
    path_join(path, sizeof path, runtime, "settings.toml"); f = fopen(path, "wb");
    if (f) { fputs("# Written by the launcher on every launch: Players 3 and 4 (controllers on the multitap).\n[controller]\n", f); if (fclose(f)) ok = 0; } else ok = 0;
    path_join(path, sizeof path, runtime, "rider-options.ini"); f = fopen(path, "wb");
    if (f) {
        char menu[64], music[64]; control_value(0, 16, menu, sizeof menu); control_value(0, 17, music, sizeof music);
        fprintf(f, "[pc]\nin_game_menu=1\nmenu_key=%s\nmusic_key=%s\n[hud]\nlarger_text=1\n[riders]\nrename=0\nname1=\nname2=\n", menu, music);
        if (fclose(f)) ok = 0;
    } else ok = 0;
#ifdef RR_PUBLIC_RELEASE
    path_join(path, sizeof path, runtime, "config.ini"); f = fopen(path, "wb");
    if (f) { fputs("; Written by the launcher on every launch.\n[KeyMap]\nTurbo=None\nTurboToggle=None\nSaveStateMenu=None\nDisplayPerf=None\nRewind=None\nCaptureMark=None\nScanlines=None\nFullscreen=Alt+Return\n", f); if (fclose(f)) ok = 0; } else ok = 0;
#endif
    return ok;
}
static char **game_environment(void) {
    size_t n = 0; while (environ[n]) n++;
    char **env = calloc(n + 2, sizeof *env); size_t o = 0; if (!env) return NULL;
    /* Stray developer or engine overrides never reach the game. */
    for (size_t i = 0; i < n; i++) if (strncmp(environ[i], "PSX_", 4) && strncmp(environ[i], "RR_", 3)) env[o++] = environ[i];
    env[o++] = "PSX_DYNRES=0"; env[o] = NULL;
    return env;
}
static int pad_connected(void) { int n = 0; SDL_JoystickID *ids = SDL_GetGamepads(&n); SDL_free(ids); return n > 0; }
/* The game's SDL loads its sound backend at run time (PulseAudio, else ALSA). A minimal system
   (WSL's Ubuntu, a server install) may have neither: SDL then plays silently with no error. */
static int sound_library_present(void) {
    static const char *const names[] = { "libpulse.so.0", "libasound.so.2" };
    for (int i = 0; i < 2; i++) {
        void *h = dlopen(names[i], RTLD_LAZY | RTLD_LOCAL);
        if (h) { dlclose(h); return 1; }
    }
    return 0;
}
static void play(void) {
    if (state == S_RUNNING || state == S_BUILDING || worker_busy) return;
    if (!exists(discfile) || !validate(discfile)) { state = S_NO_GAME; snprintf(notice, sizeof notice, "Installed game data is missing or damaged. Import your game again."); return; }
    if (!build_current()) { start_build(); return; }
    if (!write_runtime_settings(pad_connected())) { snprintf(notice, sizeof notice, "Game settings could not be written. Check your free disk space."); return; }
    char cwd[4200], config[4200], saves[4200], log[4200];
    path_join(cwd, sizeof cwd, store, "runtime"); path_join(config, sizeof config, store, "game.toml");
    path_join(saves, sizeof saves, store, "saves"); path_join(log, sizeof log, store, "runtime.log");
    char *argv[] = { game_exe, "--game", config, "--debug-port", "4376", "--memcard-dir", saves, NULL };
    char **env = game_environment();
    game = spawn(argv, cwd, log, env);
    free(env);
    if (game < 0) { snprintf(notice, sizeof notice, "The local game build could not start (%s). Choose Rebuild.", strerror(errno)); return; }
    char pidfile[4200]; path_join(pidfile, sizeof pidfile, store, "runtime.pid");
    FILE *f = fopen(pidfile, "wb"); if (f) { fprintf(f, "%ld\n", (long)game); fclose(f); }
    game_started = SDL_GetTicks(); state = S_RUNNING;
    snprintf(notice, sizeof notice, "GAME RUNNING - CLOSE ITS WINDOW TO RETURN HERE"); detail[0] = 0;
    if (!sound_library_present())
        snprintf(detail, sizeof detail, "No sound: this system has no PulseAudio or ALSA library for the game to play through. "
                 "Install libpulse (Ubuntu/Debian: sudo apt install libpulse0), then start the game again.");
}
static void poll_game(void) {
    if (game <= 0) return;
    int status; pid_t r = waitpid(game, &status, WNOHANG);
    if (r != game) return;
    game = -1; state = S_READY;
    int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    if (code && SDL_GetTicks() - game_started < 15000) {
        snprintf(notice, sizeof notice, "THE GAME STOPPED AT START");
        snprintf(detail, sizeof detail, "It closed with %s %d. runtime.log in the game folder says why; Report it on GitHub with that file if it keeps happening.", WIFEXITED(status) ? "code" : "signal", WIFEXITED(status) ? code : WTERMSIG(status));
    } else { snprintf(notice, sizeof notice, "READY"); detail[0] = 0; }
}

static SDL_Window *window; static int running = 1; static Uint64 quit_armed;
static Uint64 state_changed_at; static int shown_state = -1;
/* A press that arrives just after the screen changed (a held Enter repeating, a double tap on
 * the Deck touchscreen) is not meant for the new screen: after Play, row 0 is "Close the
 * launcher". */
static void act(int action) {
    if (SDL_GetTicks() - state_changed_at < 600) return;
    switch (action) {
    case A_FIND: {
        static const SDL_DialogFileFilter filters[] = { { "Road Rash game disc (.bin, .cue, .iso)", "bin;cue;iso" }, { "All files", "*" } };
        SDL_ShowOpenFileDialog(dialog_done, NULL, window, filters, 2, getenv("HOME"), false);
        snprintf(notice, sizeof notice, "CHOOSE YOUR GAME'S .BIN, .CUE OR .ISO");
        snprintf(detail, sizeof detail, "No file window? Drag the .bin onto this window, or start the launcher with the file's path.");
        break; }
    case A_SETUP: case A_REBUILD: start_build(); break;
    case A_PLAY: play(); break;
    case A_FOLDER: open_in_desktop(store); break;
    case A_LOG: { char p[4200]; path_join(p, sizeof p, store, "setup.log"); open_in_desktop(p); break; }
    case A_QUIT: running = 0; break;
    }
    /* Changed here: presses already queued behind this one (a double click) wait out the pause too. */
    if (state != shown_state) { shown_state = state; state_changed_at = SDL_GetTicks(); }
}

static void usage(void) {
    puts("Jailbreak Recomp " RR_VERSION " launcher for Linux\n"
         "  RoadRashJailbreak [file.bin|file.cue|file.iso]  import a disc image\n"
         "  --play      start the game directly when it is ready\n"
         "  --version   print the version\n"
         "  --help      this text\n"
         "Data folder: $XDG_DATA_HOME/RoadRashJailbreak (default ~/.local/share/RoadRashJailbreak).");
}
int main(int argc, char **argv) {
    int cli_play = 0; const char *cli_file = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--version")) { puts(RR_VERSION); return 0; }
        if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) { usage(); return 0; }
        if (!strcmp(argv[i], "--play")) cli_play = 1;
        else if (argv[i][0] != '-') cli_file = argv[i];
    }
    signal(SIGPIPE, SIG_IGN);
    find_paths();
    path_join(discfile, sizeof discfile, store, "game-disc.bin");
    path_join(receipt, sizeof receipt, store, "local-build.json");
    path_join(game_exe, sizeof game_exe, store, "runtime/RoadRashNativeResearch");
    SDL_SetHint(SDL_HINT_APP_ID, "io.github.hotwire114.JailbreakRecomp");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD | SDL_INIT_EVENTS)) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); return 1; }
    lock = SDL_CreateMutex();
    window = SDL_CreateWindow("Road Rash: Jailbreak - PC Recomp", 1280, 760, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    SDL_Renderer *renderer = window ? SDL_CreateRenderer(window, NULL) : NULL;
    if (!renderer) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); return 1; }
    SDL_SetWindowMinimumSize(window, 640, 380);
    { char logo_path[4200]; path_join(logo_path, sizeof logo_path, appdir, "source/project-logo.png"); load_logo(logo_path); }
    refresh_state();
    if (state == S_NO_GAME) snprintf(notice, sizeof notice, "IMPORT YOUR GAME TO GET STARTED");
    else if (state == S_READY) snprintf(notice, sizeof notice, "READY");
    else snprintf(notice, sizeof notice, "YOUR GAME IS INSTALLED - SET IT UP ONCE");
    if (cli_file) start_import(cli_file);
    else if (cli_play && state == S_READY) play();
    SDL_Texture *tex = NULL; int tw = 0, th = 0;
    while (running) {
        SDL_Event e;
        int timeout = state == S_BUILDING || state == S_IMPORTING ? 50 : 250;
        if (SDL_WaitEventTimeout(&e, timeout)) do {
            switch (e.type) {
            case SDL_EVENT_QUIT:
                /* Mid-setup, the first close only warns: closing stops the build (it can be run again). */
                if (state == S_BUILDING && (!quit_armed || SDL_GetTicks() - quit_armed > 8000)) { quit_armed = SDL_GetTicks(); snprintf(notice, sizeof notice, "SETUP IS RUNNING - CLOSE AGAIN TO STOP IT"); }
                else running = 0;
                break;
            case SDL_EVENT_KEY_DOWN:
                if (e.key.key == SDLK_UP && nitems) sel = (sel + nitems - 1) % nitems;
                else if (e.key.key == SDLK_DOWN && nitems) sel = (sel + 1) % nitems;
                else if ((e.key.key == SDLK_RETURN || e.key.key == SDLK_KP_ENTER || e.key.key == SDLK_SPACE) && !e.key.repeat && nitems) act(items[sel].action);
                else if (e.key.key == SDLK_ESCAPE && state != S_BUILDING) running = 0;
                break;
            case SDL_EVENT_GAMEPAD_ADDED: SDL_OpenGamepad(e.gdevice.which); break;
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
                if (e.gbutton.button == SDL_GAMEPAD_BUTTON_DPAD_UP && nitems) sel = (sel + nitems - 1) % nitems;
                else if (e.gbutton.button == SDL_GAMEPAD_BUTTON_DPAD_DOWN && nitems) sel = (sel + 1) % nitems;
                else if ((e.gbutton.button == SDL_GAMEPAD_BUTTON_SOUTH || e.gbutton.button == SDL_GAMEPAD_BUTTON_START) && nitems) act(items[sel].action);
                else if (e.gbutton.button == SDL_GAMEPAD_BUTTON_EAST && state != S_BUILDING && state != S_RUNNING) running = 0;
                break;
            case SDL_EVENT_MOUSE_MOTION: { float d = SDL_GetWindowPixelDensity(window); hover = hit_row(e.motion.x * d, e.motion.y * d); if (hover >= 0) sel = hover; break; }
            case SDL_EVENT_MOUSE_BUTTON_DOWN: if (e.button.button == SDL_BUTTON_LEFT) { float d = SDL_GetWindowPixelDensity(window); int r = hit_row(e.button.x * d, e.button.y * d); if (r >= 0) { sel = r; act(items[r].action); } } break;
            case SDL_EVENT_DROP_FILE: if (e.drop.data) start_import(e.drop.data); break;
            }
        } while (SDL_PollEvent(&e));
        /* Work that finished elsewhere. */
        SDL_LockMutex(lock); char *chosen = pending_file; pending_file = NULL; SDL_UnlockMutex(lock);
        if (chosen) { start_import(chosen); free(chosen); }
        if (state == S_IMPORTING && !worker_busy) {
            if (worker_result) { state = S_NEED_BUILD; snprintf(notice, sizeof notice, "GAME DATA INSTALLED - THE ORIGINAL DISC FILE IS NO LONGER NEEDED"); detail[0] = 0; start_build(); }
            else { state = S_NO_GAME; refresh_state(); snprintf(notice, sizeof notice, "THAT FILE CAN'T BE USED"); snprintf(detail, sizeof detail, "%s", error_text[0] ? error_text : "Game import failed. Your previous installation was kept."); }
        }
        if (state == S_BUILDING) poll_build();
        if (state == S_RUNNING) poll_game();
        reap_helpers();
        if (state != shown_state) { shown_state = state; state_changed_at = SDL_GetTicks(); }
        build_menu();
        /* Draw. */
        int w, h; SDL_GetWindowSizeInPixels(window, &w, &h);
        if (w < 1 || h < 1) continue;
        if (!tex || w != tw || h != th) {
            if (tex) SDL_DestroyTexture(tex);
            tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, w, h);
            free(px); px = malloc(sizeof(uint32_t) * w * h); tw = w; th = h;
            if (!tex || !px) break;
        }
        W = w; H = h; K = fmin(w / 1280.0, h / 760.0); OX = (w - 1280 * K) / 2; OY = (h - 760 * K) / 2;
        frame();
        SDL_UpdateTexture(tex, NULL, px, w * 4);
        SDL_RenderClear(renderer); SDL_RenderTexture(renderer, tex, NULL, NULL); SDL_RenderPresent(renderer);
    }
    if (builder > 0) kill(-builder, SIGTERM);   /* setup and the compilers under it: a setup left running would hold its folder */
    SDL_DestroyTexture(tex); SDL_DestroyRenderer(renderer); SDL_DestroyWindow(window); SDL_Quit();
    return 0;
}
