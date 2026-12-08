"""Recipe: OpenBIOS_dispatch.c with the BIOS-table search skipped when it must miss.

bios_dispatch_fast.py <framework generated/OpenBIOS_dispatch.c> <output .c>

Every guest call and return goes through the trampoline psx_dispatch_impl. Before a
call into the game's own code reaches the game dispatcher (dirty_ram_dispatch), the
trampoline binary-searches the BIOS function table (3,990 entries, 12 probes, the
deep ones cache misses) for the address, and for game code that search always
misses. Measured with a line-table build (6 Dec 2026, max settings, Jail Break):
the search was about 2.6% of the emulation thread.

The table is static const, so a filter built once from its keys is exact for the
whole run: one bit per hash of a key (8 KB). An address whose bit is clear is
not a key, so the search would find nothing and is skipped; a set bit (a key, or
a hash collision, about 6% of non-keys) runs the search exactly as before. Same
result for every address, only fewer memory reads.
Independently authored; LGPL-2.1-or-later."""
import pathlib, re, sys

SEARCH = ('        uint32_t phys = normalize(addr);\n'
          '        if (!found) {\n'
          '        while (lo <= hi) {\n')
SEARCH_NEW = ('        uint32_t phys = normalize(addr);\n'
              '        if (!found && rr_bios_key_maybe(phys)) {   /* RR: skip searches that must miss */\n'
              '        while (lo <= hi) {\n')
IMPL = 'static void psx_dispatch_impl(CPUState* cpu, uint32_t addr, uint32_t stop_addr) {\n'
TABLE = re.compile(r'^static const DispatchEntry dispatch_table\[(\d+)\] = \{$', re.M)
BOUNDS = '        int lo = 0, hi = {n} - 1;\n'

FILTER = '''/* RR (tools/bios_dispatch_fast.py): exact pre-check for the BIOS-table search below.
 * dispatch_table is static const; a clear bit means the address is not a key. */
#define RR_BIOS_KEY_BITS 16u
static uint64_t rr_bios_key_filter[(1u << RR_BIOS_KEY_BITS) / 64u];
static int rr_bios_key_filter_built = 0;
static inline uint32_t rr_bios_key_hash(uint32_t phys) {
    return ((phys >> 2) * 0x9E3779B1u) >> (32u - RR_BIOS_KEY_BITS);
}
static void rr_bios_key_filter_build(void) {
    for (unsigned i = 0; i < {n}u; i++) {
        uint32_t h = rr_bios_key_hash(dispatch_table[i].addr);
        rr_bios_key_filter[h >> 6] |= 1ull << (h & 63u);
    }
    rr_bios_key_filter_built = 1;
}
static inline int rr_bios_key_maybe(uint32_t phys) {
    if (__builtin_expect(!rr_bios_key_filter_built, 0)) rr_bios_key_filter_build();
    uint32_t h = rr_bios_key_hash(phys);
    return (int)((rr_bios_key_filter[h >> 6] >> (h & 63u)) & 1u);
}

'''

# Direct calls (direct_calls.py) must not run past the stop address of the innermost dispatch
# (its caller's C continuation runs there): the trampoline keeps it in g_rr_tramp_stop, and the
# exception entry saves it (interrupt_edges.py), since an escape unwinds past this restore.
STOP = '''uint32_t g_rr_tramp_stop = 0u;   /* RR (tools/bios_dispatch_fast.py): innermost dispatch's stop address */
static void psx_dispatch_impl_body(CPUState* cpu, uint32_t addr, uint32_t stop_addr);
static void psx_dispatch_impl(CPUState* cpu, uint32_t addr, uint32_t stop_addr) {
    const uint32_t rr_saved_stop = g_rr_tramp_stop;
    g_rr_tramp_stop = stop_addr;
    psx_dispatch_impl_body(cpu, addr, stop_addr);
    g_rr_tramp_stop = rr_saved_stop;
}
'''

def extend(source):
    tables = TABLE.findall(source)
    if len(tables) != 1:
        raise ValueError('OpenBIOS_dispatch.c changed: review the dispatch_table definition')
    n = tables[0]
    for old in (SEARCH, IMPL, BOUNDS.format(n=n)):
        if source.count(old) != 1:
            raise ValueError('OpenBIOS_dispatch.c changed: review ' + repr(old[:48]))
    if source.index(TABLE.search(source).group(0)) > source.index(IMPL):
        raise ValueError('OpenBIOS_dispatch.c changed: dispatch_table after psx_dispatch_impl')
    source = source.replace(SEARCH, SEARCH_NEW)
    return source.replace(IMPL, FILTER.replace('{n}', n) + STOP + IMPL.replace('psx_dispatch_impl(', 'psx_dispatch_impl_body('))

if __name__ == '__main__':
    src, out = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2])
    text = extend(src.read_text(encoding='utf-8', errors='surrogateescape'))
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(text, encoding='utf-8', errors='surrogateescape')
