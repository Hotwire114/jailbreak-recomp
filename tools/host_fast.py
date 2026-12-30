"""Recipes for four framework files whose work on the game thread was all overhead (29 Dec 2026, a race of 100 riders).

host_fast.py <framework file> <output file>

mod_runtime.cpp: psx_mod_counter_add() looked its counter up by comparing the name with every counter before it, some
20,000 string compares a frame. The names are literals, so the counter is now found by the name's address; the first use of an
address still goes by content, so two copies of one name share a counter as before.

iso_reader.cpp: a race streams its music from the disc, and every sector was a seek and a read of its own through Windows
(50 microseconds each). Sectors that follow one another now come 32 at a time; a sector out of turn is read alone, as before.

host_sampler.c: a developer's profiler, on in every build: a thread of the highest priority paused the game thread 1,000 times a
second to note where it was (Linux: a signal each millisecond). It cost time everywhere, and a pause that landed while the game
was closing was never ended: the process stayed behind, without a window, until the PC was restarted (4 of about 25 quits).
Off unless RR_HOST_SAMPLER=1.

freeze_heartbeat.c: the freeze watcher looked ten times a second and each time wrote its 20 KB file through to the disk. It still
looks ten times a second; the file is written once a second, and at once when something is wrong. Its "spin freeze" (pictures
keep coming, the game's code stands still) is also what waiting for the disc looks like: every start wrote a false report of 2 to
14 MB beside the game, for good (974 of 1,025 looked at; none was a real one). It is not looked for any more, nor is anything
while the game starts (frame 0 for two seconds is a slow disc). Of real reports the newest three are kept; false ones go at the
next start. RR_FREEZE_ALL=1 (developers): as it was.
"""
import pathlib, sys

def _sub(src, old, new, count=1):
    if src.count(old) != count:
        raise RuntimeError(f'host_fast: expected {count} of {old[:70]!r}, found {src.count(old)}')
    return src.replace(old, new)

def counters(src):
    src = _sub(src, '''extern "C" void psx_mod_counter_add(const char* name, uint32_t delta) {
    if (!name || !name[0]) return;
    for (size_t i = 0; i < g_mod_counter_count; i++) {
        ModCounter& c = g_mod_counters[i];
        if (c.name == name || std::strcmp(c.name, name) == 0) {
''', '''/* RR (host_fast.py): the name's address (upper 48 bits) and its counter's place (lower 16), written as one. */
static std::atomic<uint64_t> g_rr_counter_at[512];
extern "C" void psx_mod_counter_add(const char* name, uint32_t delta) {
    const uint64_t rr_key = (uint64_t)(uintptr_t)name << 16;
    std::atomic<uint64_t>& rr_slot = g_rr_counter_at[((uintptr_t)name ^ ((uintptr_t)name >> 9)) & 511u];
    const uint64_t rr_seen = rr_slot.load(std::memory_order_acquire);
    if (rr_seen && (rr_seen & ~(uint64_t)0xFFFF) == rr_key) {
        ModCounter& c = g_mod_counters[rr_seen & 0xFFFF];
        c.count += delta;
        c.last_frame = g_mod_vblanks;
        return;
    }
    if (!name || !name[0]) return;
    for (size_t i = 0; i < g_mod_counter_count; i++) {
        ModCounter& c = g_mod_counters[i];
        if (c.name == name || std::strcmp(c.name, name) == 0) {
            rr_slot.store(rr_key | i, std::memory_order_release);
''')
    if '#include <atomic>' not in src: src = '#include <atomic>\n' + src
    return src

def disc(src):
    src = _sub(src, '#include <limits>\n', '#include <limits>\n#include <atomic>\n')
    # The stretch read ahead belongs to one open file: opening or closing any disc forgets it.
    src = _sub(src, 'bool ISOReader::Open(const std::string& filename) {\n', '''/* RR (host_fast.py): sectors that follow one another are read 32 at a time. */
static std::atomic<uint32_t> g_rr_disc_epoch{1};
namespace {
struct RrAhead {
    const void* seg = nullptr;
    uint32_t epoch = 0;
    uint64_t at = 0, next = 0;      /* first byte held; where the last read ended */
    std::vector<uint8_t> held;
};
}
static bool rr_read_ahead(BinSegment& seg, uint64_t offset, uint8_t* out, size_t n) {
    static thread_local RrAhead a;
    const uint32_t epoch = g_rr_disc_epoch.load(std::memory_order_acquire);
    if (a.seg != &seg || a.epoch != epoch) { a.seg = &seg; a.epoch = epoch; a.at = 0; a.held.clear(); a.next = ~0ull; }
    if (offset >= a.at && offset + n <= a.at + a.held.size()) {
        std::memcpy(out, a.held.data() + (offset - a.at), n);
        a.next = offset + n;
        return true;
    }
    const bool in_turn = a.next != ~0ull && offset >= a.next && offset - a.next <= RAW_SECTOR_SIZE;
    a.next = offset + n;
    if (!in_turn) return false;
    a.held.resize(32u * RAW_SECTOR_SIZE);
    seg.file.clear();
    seg.file.seekg((std::streamoff)offset, std::ios::beg);
    size_t got = 0;
    if (seg.file.good()) {
        seg.file.read(reinterpret_cast<char*>(a.held.data()), (std::streamsize)a.held.size());
        got = (size_t)seg.file.gcount();
    }
    seg.file.clear();
    a.at = offset;
    a.held.resize(got);
    if (got < n) return false;       /* the end of the file, or a bad read: the usual way decides */
    std::memcpy(out, a.held.data(), n);
    return true;
}

bool ISOReader::Open(const std::string& filename) {
    g_rr_disc_epoch.fetch_add(1);
''')
    src = _sub(src, 'void ISOReader::Close() {\n', 'void ISOReader::Close() {\n    g_rr_disc_epoch.fetch_add(1);\n')
    src = _sub(src, '''            static_cast<std::streampos>(local_lba) * RAW_SECTOR_SIZE + RAW_DATA_OFFSET;
''', '''            static_cast<std::streampos>(local_lba) * RAW_SECTOR_SIZE + RAW_DATA_OFFSET;
        if (rr_read_ahead(*seg, (uint64_t)local_lba * RAW_SECTOR_SIZE + RAW_DATA_OFFSET, buffer, SECTOR_SIZE)) return true;
''')
    src = _sub(src, '''    std::streampos offset = static_cast<std::streampos>(local_lba) * RAW_SECTOR_SIZE;
''', '''    if (rr_read_ahead(*seg, (uint64_t)local_lba * RAW_SECTOR_SIZE, buffer, RAW_SECTOR_SIZE)) return true;
    std::streampos offset = static_cast<std::streampos>(local_lba) * RAW_SECTOR_SIZE;
''')
    return src

def sampler(src):
    src = _sub(src, 'void host_sampler_start(void) {\n    if (s_supported) return;\n',
               'void host_sampler_start(void) {\n    { const char *on = getenv("RR_HOST_SAMPLER"); if (!on || *on != \'1\') return; }   /* RR (host_fast.py) */\n'
               '    if (s_supported) return;\n', 2)
    return '#if defined(__linux__) && !defined(_GNU_SOURCE)\n#define _GNU_SOURCE 1\n#endif\n#include <stdlib.h>\n' + src if '#include <stdlib.h>' not in src else src

TIDY = '''/* RR (host_fast.py): freeze reports beside the game: the false ones go, of the rest the newest three stay (the name holds the time). */
static int rr_false_report(const char *path) {
    char b[4096]; FILE *f = fopen(path, "rb");
    if (!f) return 0;
    const size_t n = fread(b, 1, sizeof b - 1, f); fclose(f); b[n] = 0;
    const char *at = strstr(b, "\\"frame_count\\":"); const long long frame = at ? atoll(at + 14) : -1;
    return strstr(b, "\\"spin_freeze\\"") || (frame >= 0 && frame < 600 && (strstr(b, "\\"hard_freeze\\"") || strstr(b, "\\"slow_frames\\"")));
}
static void rr_tidy_reports(void) {
    char keep[3][MAX_PATH] = { "", "", "" };
    WIN32_FIND_DATAA f;
    HANDLE h = FindFirstFileA("psx_freeze_dump_*.json", &f);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (rr_false_report(f.cFileName)) { DeleteFileA(f.cFileName); continue; }
        char out[MAX_PATH]; strncpy(out, f.cFileName, MAX_PATH - 1); out[MAX_PATH - 1] = 0;
        for (int i = 0; i < 3; i++) if (strcmp(out, keep[i]) > 0) { char t[MAX_PATH]; strcpy(t, keep[i]); strcpy(keep[i], out); strcpy(out, t); }
        if (out[0]) DeleteFileA(out);
    } while (FindNextFileA(h, &f));
    FindClose(h);
}
'''
def watcher(src):
    src = _sub(src, 'extern uint32_t g_present_slow_count;\n', 'extern uint32_t g_present_slow_count;\n#include <stdlib.h>\n'
               'static int rr_all_reports(void) { static int on = -1; if (on < 0) { const char *e = getenv("RR_FREEZE_ALL"); on = e && *e == \'1\'; } return on; }   /* RR (host_fast.py) */\n')
    src = _sub(src, '        else if (logic_pinned && !mdec_recently_active(', '        else if (logic_pinned && rr_all_reports() && !mdec_recently_active(')
    src = _sub(src, '    if (!s_wedge_classification_paused &&\n        freeze_dump_policy_observe(', '    { static unsigned rr_age;   /* RR (host_fast.py): the first minute, before the 600th picture: starting, not frozen */\n'
               '      if (rr_age < 600u) { rr_age++; if (frame < 600 && !rr_all_reports()) wedge_kind = 0; } }\n'
               '    if (!s_wedge_classification_paused &&\n        freeze_dump_policy_observe(')
    src = _sub(src, 'static DWORD WINAPI heartbeat_thread(LPVOID arg) {\n    (void)arg;\n', TIDY + 'static DWORD WINAPI heartbeat_thread(LPVOID arg) {\n    (void)arg;\n    rr_tidy_reports();\n')
    return _sub(src, '    /* Timer1/RootCounter1 decode (Tomba 2 RCnt-wait diagnosis): if the game\n',
                '    { static unsigned rr_tick;   /* RR (host_fast.py): the file once a second */\n'
                '      if (!wedge_kind && !g_psx_fatal_reason && rr_tick++ % 10u) return; }\n'
                '    /* Timer1/RootCounter1 decode (Tomba 2 RCnt-wait diagnosis): if the game\n')

if __name__ == '__main__':
    kind = {'mod_runtime.cpp': counters, 'iso_reader.cpp': disc, 'host_sampler.c': sampler, 'freeze_heartbeat.c': watcher}[pathlib.Path(sys.argv[1]).name]
    pathlib.Path(sys.argv[2]).write_text(kind(pathlib.Path(sys.argv[1]).read_text(encoding='latin-1')), encoding='latin-1')
