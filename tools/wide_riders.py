"""More than 31 riders in a race (28 Dec 2026, thrash_field.cpp). LGPL-2.1-or-later. Original author code.

The PS1 game gives everything on the road a number: kind << 5 | place. That is room for 32 riders, and many sets of
riders are 32-bit words. A rider past the first 31 gets a wide number instead (rr_num in thrash_field.cpp):
    0x4000 | s >> 5 << 6 | kind << 5 | (s & 31),   s = seat + 1, kind 0 a rider, 1 the person on the bike
The first 31 keep the game's own numbers, so nothing changes in any other race. Here the generated code that takes a
number apart, or puts a rider in a set, is changed to know both kinds. One line of the generated code is one PS1
instruction, with its address and its word in a comment: a change is found by those, and the build stops when one is
not there. The replacements have no branches, so the speed profile (recipe/game.profdata) still fits these functions.
Four functions are played by C++ (thrash_field.cpp rr_big_fn) in a race with more riders than the disc's own 18."""
import re

HEAD = '''/* wide_riders.py: rider numbers past the first 31 */
#ifndef RR_WIDE_RIDERS
#define RR_WIDE_RIDERS
extern int g_rr_big; extern uint32_t g_rr_att, g_rr_row, g_rr_more;
extern void rr_big_fn(CPUState*, uint32_t), rr_count_write(CPUState*), rr_count_link(CPUState*), rr_line_ask(CPUState*), rr_line(CPUState*); extern void rr_sets_clear(uint32_t);
extern uint32_t rr_num(uint32_t), rr_slot(uint32_t, uint32_t), rr_mark(uint32_t, uint32_t, uint32_t, uint32_t), rr_mark_test(uint32_t, uint32_t, uint32_t);
extern uint32_t rr_set_add(uint32_t, uint32_t, uint32_t), rr_set_has(uint32_t, uint32_t, uint32_t), rr_seat_add(uint32_t, uint32_t, uint32_t), rr_seat_has(uint32_t, uint32_t);
#define RR_W(n) (((n) >> 14) & ~((n) >> 15) & 1u)
#define RR_WM(n) (0u - RR_W(n))
#define RR_K(n) (((n) >> 5) & ~(RR_WM(n) << 1))
#define RR_I(n) (((n) & 0x1Fu) + (((((n) >> 1) & 0x60u) - 1u) & RR_WM(n)))
#define RR_XW(x) (0u - ((2244607u - (x)) >> 31))
#define RR_S(x) (((x) << 3) ^ ((((x) << 3) ^ (RR_I((x) / 137u) * 1096u)) & RR_XW(x)))
#define RR_SMALL(s) (0u - ((((s) & 0xE0u) - 1u) >> 31))
#define RR_SH(v, s) (((v) << ((s) & 31u)) & RR_SMALL(s))
#define RR_LOW(n, m) ((n) & ~(RR_WM(n) & ~(uint32_t)(m)))
#define RR_ROW(n) (((n) >> 4) ^ ((((n) >> 4) ^ (g_rr_row + (((n) >> 4) & 0xCu) + (((n) >> 4) & 1u))) & RR_WM(n)))
#define RR_CODE(n) (((n) & 0xFFFFu) ^ ((((n) & 0xFFFFu) ^ (2u + RR_I(n) % 29u)) & RR_WM(n)))
#define RR_SEATK(n) ((n) ^ (((n) ^ (RR_I(n) + ((((n) >> 5) & 1u) << 12))) & RR_WM(n)))
#endif
'''

K = '''12FE8 13048 18178 18668 18EF8 193E0 19498 1951C 19578 19690 2079C 27438 37470 3909C 39E70 39FB0 3A018 3A194 3A200 3A238
3ABBC 3AFB8 3C36C 3CD40 3E034 80DA0 84C2C 87464 8A9F4 8B9B4 8BA4C 8BC08 8C570 8F4CC 8F870 90FD8 91084 93B3C 9520C 95EC8 96EC4
97714 97B10 97C18 98024 98868 992D4 9ACEC 9DDD0 9E19C 9F950 9FA14 9FCC8 A469C A7820 A791C A79FC A8E24 A96F0 A98B4 A9DF8 AA08C
AB07C AB090 AB2A4 AB5E4 AD0A4 AE8F4 AEF88 AF1B8 AF40C AF460 AF9E8 B0A28 B0B6C B0DC8 B20F4 B21D4 B2384 B2608 B26A8 B2B2C B2C30
B2F00 B2F24 B3B60 B3D20 B461C B46D4 B4CB8 B511C B5214 B5428 B5768 B663C BC510 BD660 BD6D4 BD754 BDE44 BE660 BEBC0 BEC60 BEEAC
BF094 BF1CC BF2C8 BF34C C2FFC C3F14 C476C'''
I = '''1818C 18674 193DC 194A4 207CC 2084C 208C0 27448 390F8 39E7C 3A024 3ABC8 3B110 3C378 6693C 84C44 8B9C8 8C580 8F4DC 90FE8 93B4C
9521C 97724 97B20 97C28 98034 98878 992E4 9FC9C 9FCD0 A7898 A78D0 A9E08 AA09C AD0B4 AF470 B0AAC B2118 B21E4 B2394 B2620 B26B8
B2F0C B2F30 B3B6C B46E0 B4CC4 B5220 B57A4 B57DC B5828 B664C BD6E0 BD7A8 BD840 BD8E8 BE8C8 BE8FC BEBE4 BEC3C BF12C CA360'''
S = '''1A7A4 1AE6C 208DC 36DD0 36FCC 390BC 3917C 3A060 3A260 3AFD8 3CD64 3F698 3F880 61548 810B4 81834 8B974 9DDF4 9FA70 A0614 A7848
A7A20 A7A5C A7B74 B8BD8 B8C3C B8EA0 BAFAC BB2D0 BB608 BBA64 BBC64 BBE44 BBF04 BC6E4 BC750 BD7C0 C03C8 C1F10 C4EBC C66C8 C7A68
C95D0 C9770 C97AC'''

# Sets of riders. 0: 0x800A77B0's own; 1: 0x800CCF80 (both by number). 2, 3, 4: who is left alone this step, who turned
# to a fight, who was sent off (0x800B941C's three words on its stack); 5: who may attack (0x800B8018): these by seat.
# d, s, t: the instruction's own registers.
E = {
    0xA798C: 'rr_set_add(0u, {t}, {s})', 0xA7A30: 'rr_set_has(0u, {t}, {s})',
    0xAB8F0: 'rr_set_add(1u, {t}, {s})', 0xAB944: 'rr_set_add(1u, {t}, {s})',
    0xABE0C: 'RR_SH({t}, {s}) & ~RR_WM({s})', 0xABE10: '({s} & {t}) | rr_set_has(1u, 0u, cpu->gpr[4])',
    0xA7994: 'RR_ROW({t})', 0xAB874: 'RR_ROW({t})', 0xAB8C0: 'RR_ROW({t})', 0xAB914: 'RR_ROW({t})',
    0xB9908: 'rr_seat_add(2u, {t}, {s})',
    0xBA360: 'RR_SH({t}, {s})', 0xBA364: '({s} & {t}) | rr_seat_has(2u, cpu->gpr[20])',
    0xBA398: '({s} | {t}) | rr_seat_add(4u, 0u, cpu->gpr[20])', 0xBA3D8: '({s} | {t}) | rr_seat_add(3u, 0u, cpu->gpr[20])',
    0xBA520: 'RR_SH({t}, {s})', 0xBA524: '({s} & {t}) | rr_seat_has(2u, cpu->gpr[19])',
    0xBA6E0: 'RR_SH({t}, {s})', 0xBA6E4: '({s} & {t}) | rr_seat_has(3u, cpu->gpr[19])',
    0xBCDA0: 'RR_SH({t}, {s})', 0xBCDA4: '({s} & {t}) | rr_seat_has(2u, cpu->gpr[18])',
    0xBCE54: '({s} & {t}) | rr_seat_has(4u, cpu->gpr[18])',
    # A race's first stretch (bit 0 of the byte at +0x43C): the disc's AI riders keep to their line and do not look for cars. Sixteen get
    # away with it; in a pack one car took a whole column off their bikes, so with more riders they look from the start.
    0xBCDF8: '{s} & (g_rr_big ? 0u : 1u)',
    0xB89C4: 'RR_SH({t}, {s})', 0xB89D0: '({s} | {t}) | rr_seat_add(5u, 0u, cpu->gpr[23])',
    0xB8B64: '((uint32_t)((int32_t){t} >> ({s} & 31u)) & RR_SMALL({s})) | rr_seat_has(5u, {s})',
    0xB8B78: '19u + g_rr_more',                                     # "no one to hit": past the last rider
    # Who is after a player, a bit each: riders past 16 share the bits, so the game's limit on attackers still holds.
    0xBA5A0: '{t} << ({s} & g_rr_att)', 0xBC66C: '{t} << ({s} & g_rr_att)', 0xB8C98: '{t} << ({s} & g_rr_att)', 0xB8CCC: '{t} << ({s} & g_rr_att)',
    0x76F44: 'RR_LOW({t}, 15u) << 1', 0xBCA20: 'RR_LOW({t}, 15u) << 1',
    # A road piece's 16 bits "came round this way" (+118), a bit a rider: the finish, the wrong way sign.
    0x3B0F0: 'rr_mark(cpu->gpr[5], {t}, RR_I({s}), 1u)', 0x3B250: 'rr_mark(cpu->gpr[16], {t}, RR_I({s}), 1u)',
    0x3B2C0: 'rr_mark(cpu->gpr[4], {t}, RR_I({s}), 0u)', 0x3B300: 'rr_mark(cpu->gpr[4], {t}, RR_I({s}), 0u)',
    0x3B3C0: 'rr_mark(cpu->gpr[5], {t}, RR_I({s}), 1u)', 0x3C3A4: 'rr_mark(cpu->gpr[6], {t}, {s}, 1u)', 0x3C3B0: 'rr_mark(cpu->gpr[6], {t}, {s}, 0u)',
    0x60A84: 'rr_mark_test({t}, {s}, cpu->gpr[18])', 0x95434: 'rr_mark_test({t}, {s}, cpu->gpr[4])', 0xB9C60: 'rr_mark_test({t}, {s}, cpu->gpr[17])',
    # A rider's last six attackers, five bits each.
    0xA8BF0: 'RR_CODE({s})', 0xA8C18: 'RR_CODE({s})', 0xA8C4C: 'RR_CODE({s})',
    # A rider's look (0x800D38B0 + number).
    0x1AEC0: 'rr_slot({s}, {t})', 0xB87AC: 'rr_slot({s}, {t})',
    0x61508: '(uint32_t)((int32_t)RR_SEATK({s}) < (int32_t){t})',
    0xBF10C: 'RR_K({t}) << 4',
}
A = {   # after an instruction
    0xAD8C0: 'cpu->gpr[2] = RR_LOW(cpu->gpr[2], 63u);',                # "a rider or a person?" is number < 64
    0xBD0C8: 'cpu->gpr[2] = RR_LOW(cpu->gpr[2], 255u);', 0xBD23C: 'cpu->gpr[2] = RR_LOW(cpu->gpr[2], 255u);',   # against a byte
    0x9D9A4: 'cpu->gpr[3] = RR_I((uint32_t)cpu->read_half(cpu->gpr[21] + 172));',
    0xB9798: 'rr_sets_clear(2u);', 0xB801C: 'rr_sets_clear(5u);', 0xB8ACC: 'rr_sets_clear(5u);',
    # A rider's colours are a slot, 0-63 (object +0x24, bits 12-17); the game's bank ends at 47 (row 496). 48 and up are ours: the
    # palette word gets its unused top bit, and the renderer reads them from its own rows (poly_fast.h RR_CLUT_ROW).
    0xBA858: 'rr_line_ask(cpu);', 0xBA9C8: 'rr_line(cpu);',             # the line a rider keeps to: thrash_field.cpp
    0x25534: 'cpu->gpr[3] |= (uint32_t)((cpu->gpr[3] >> 22) < 496u) << 31;',
    0x60A58: 'rr_count_write(cpu);', 0x60BE4: 'rr_count_link(cpu);',    # the race counter's digits, and a third one
}
NATIVE = (0xA4774, 0x8AE94, 0x8B428, 0xA7AB4)
# The race loader: the numbers as they are given out, and a rider's look.
L = {0x659D4: ('(uint16_t)cpu->gpr[5])', '(uint16_t)rr_num(cpu->gpr[5]))'),
     0x65A68: ('cpu->gpr[3] = cpu->gpr[4] + 32;', 'cpu->gpr[3] = rr_num(cpu->gpr[4]) + 32;')}
L.update((a, ('cpu->gpr[3] = cpu->gpr[3] + cpu->gpr[2];', 'cpu->gpr[3] = rr_slot(cpu->gpr[3], cpu->gpr[2]);')) for a in (0x653C4, 0x65DB8, 0x671A0))

_reg = lambda n: f'cpu->gpr[{n}]' if n else '0u'

def _expr(a, w):
    """The new right-hand side for the instruction at a (word w), and the register it sets."""
    op, s, t, d, sa, fn = w >> 26, w >> 21 & 31, w >> 16 & 31, w >> 11 & 31, w >> 6 & 31, w & 63
    if a in _K:
        if op or fn not in (2, 3) or sa != 5: raise RuntimeError(f'wide_riders: 0x{a:05X} is not a shift by 5')
        return d, f'RR_K({_reg(t)})'
    if a in _I:
        if op != 12 or w & 0xFFFF != 31: raise RuntimeError(f'wide_riders: 0x{a:05X} is not "& 31"')
        return t, f'RR_I({_reg(s)})'
    if a in _S:
        if op or fn or sa != 3: raise RuntimeError(f'wide_riders: 0x{a:05X} is not a shift by 3')
        return d, f'RR_S({_reg(t)})'
    return (t if op else d), E[a].format(s=_reg(s), t=_reg(t))

_set = lambda t: {int(x, 16) for x in t.split()}
_K, _I, _S = _set(K), _set(I), _set(S)
_MAIN, _RACE, _LOADER = 'main', 'race', 'loader'
_NOTE = re.compile(r'/\* 0x80([0-9A-F]{6}): 0x([0-9A-F]{8}) \*/')
_where = lambda a: _MAIN if a < 0x5B5E8 else _RACE
_ALL = _K | _I | _S | set(E) | set(A)

def kind_of(name, src):
    if re.search(r'SLUS_010\.53_full_\d+\.c$', name): return _MAIN
    if not re.search(r'overlays_static_\d+\.c$', name): return None
    if '/* 0x800A4774: 0x27BDFF' in src and '/* 0x800B9C60: 0x00621007 */' in src: return _RACE
    if '/* 0x800659D4: 0xA4E500AC */' in src and '/* 0x80065A68: 0x24830020 */' in src: return _LOADER
    return None

def patch(src, name, seen):
    """The unit with its changes, and how many. seen collects the addresses changed (check_all)."""
    kind = kind_of(name, src)
    if not kind: return src, 0
    out, pos, n = [], 0, 0
    for m in _NOTE.finditer(src):
        a, w = int(m[1], 16), int(m[2], 16)
        if kind == _LOADER:
            if a not in L: continue
        elif a not in _ALL or _where(a) != kind: continue
        start = max(src.rfind('#endif\n', pos, m.start()) + 7, pos); text = src[start:m.end()]
        if kind == _LOADER:
            old, new = L[a]
            if text.count(old) != 1: raise RuntimeError(f'wide_riders: {name} 0x{a:05X} has another shape')
            text = text.replace(old, new)
        elif a in A: text += ' ' + A[a]
        else:
            r, x = _expr(a, w); at = [i for i in re.finditer(r'(?<![\w>])cpu->gpr\[%d\] = ([^;\n]*);' % r, text)]
            if len(at) != 1: raise RuntimeError(f'wide_riders: {name} 0x{a:05X} has another shape')
            text = text[:at[0].start(1)] + x + text[at[0].end(1):]
        out += [src[pos:start], text]; pos = m.end(); n += 1; seen.add((kind, a))
    src = ''.join(out) + src[pos:]
    if kind == _RACE:
        for a in NATIVE:
            line = f'    debug_server_log_call_entry(0x800{a:05X}u);\n'
            if src.count(line) != 1: raise RuntimeError(f'wide_riders: {name} has {src.count(line)} functions 0x{a:05X}')
            src = src.replace(line, line + f'    if (__builtin_expect(g_rr_big, 0)) {{ rr_big_fn(cpu, 0x800{a:05X}u); return; }}   /* wide_riders.py */\n'); n += 1
    if n:
        first = re.search(r'^(?:__attribute__[^\n]*?)?void \w+\(CPUState\* cpu\);?\n', src, re.M).start()
        src = src[:first] + HEAD + src[first:]
    return src, n

def check_all(seen):
    """Every change was made (all the units of a build have been through patch)."""
    need = {(_where(a), a) for a in _ALL} | {(_LOADER, a) for a in L}
    left = sorted(need - seen)
    if left: raise RuntimeError('wide_riders: not found: ' + ' '.join(f'{k}:{a:05X}' for k, a in left))
