"""render_thread.c recipe: cheaper command publishing to the render thread (PROGRESS-0.15-speed.md).

The emulation thread records every GPU draw as several small commands in the render
thread's ring and publishes each with rt_cmd_commit, which stored the ring's write position
with a sequentially consistent atomic store. On x86 that is a full memory fence (xchg) per
record: rt_cmd_commit alone was 5.4% of a 16-rider race frame.

Publishing ring data only needs release order (the payload is written before the position):
on x86 a plain store. The full order is needed in one place only, the sleep/wake handshake
(producer: publish, then read render_sleeping; render thread: set render_sleeping, then
re-read the write position). wake_render therefore issues a seq_cst fence before it reads
render_sleeping, which keeps that handshake exactly as strong as before. Wakes still happen at
the same thresholds.

19 Dec 2026, batching. A race frame is 6,000 (Precise vertices off) to 13,000 records, and each one
still cost the render thread two clock reads, two locked instructions and a check of the sleeping
flag, and cost both threads the cache line that held both ring positions and the running flag.
Now each side keeps its own line and publishes in small groups:
- the producer publishes its write position every 16 records or 4 KB, and always before it waits,
  drains, hands the context over, stops or ends a frame (publish()); it re-reads the read position
  only when the last one it saw says the ring could be full;
- the render thread takes what is published in groups of up to 64 records, with one clock pair, one
  position store and one wake check each; a frame marker or a due tick ends the group.
- at a frame's end, once the write position is past 3 MB, the producer skips to the start of the
  ring (a pad record): the 32 MB ring stays for bursts, but a race keeps to the same few MB, which
  fit a processor's cache, instead of walking through cold memory.
Order and contents of the records are unchanged.
"""

def _sub(src, old, new):
    if src.count(old) != 1:
        raise RuntimeError(f'render_fast: expected one match for {old[:70]!r}, found {src.count(old)}')
    return src.replace(old, new)

def extend(src):
    # own cache lines: producer position, consumer position, the rarely written flags, the statistics
    src = _sub(src, "    _Atomic uint64_t wpos, rpos;\n",
        "    _Alignas(64) _Atomic uint64_t wpos;   /* RR (render_fast.py): a cache line each */\n"
        "    _Alignas(64) _Atomic uint64_t rpos;\n"
        "    _Alignas(64) uint64_t rr_w;           /* producer: write position, maybe not published yet */\n"
        "    uint64_t rr_seen, rr_unpub_bytes;     /* producer: last read position seen */\n"
        "    uint32_t rr_unpub;\n"
        "    _Alignas(64)\n")
    src = _sub(src, "    _Atomic uint64_t busy_ns, idle_ns;   /* consumer */\n",
        "    _Alignas(64) _Atomic uint64_t busy_ns, idle_ns;   /* consumer */\n")
    src = _sub(src, "    _Atomic uint64_t bp_events;          /* producer writes, any thread reads */\n",
        "    _Alignas(64) _Atomic uint64_t bp_events;          /* producer writes, any thread reads */\n")
    # consumer: groups of records
    src = _sub(src,
        "        uint64_t t0 = now_ns();\n"
        "        const RtCmd *c = (const RtCmd *)(R.ring + (r & R.mask));\n"
        "        if (c->op == OP_PAD) {\n"
        "            if (c->flags & F_FRAME)\n"
        "                atomic_fetch_add(&R.frames_consumed, 1);\n"
        "        } else {\n"
        "            R.exec(R.user, c, (const uint8_t *)c + sizeof(RtCmd));\n"
        "        }\n"
        "        r += c->size;\n"
        "        atomic_store(&R.rpos, r);\n",
        "        uint64_t t0 = now_ns();\n"
        "        for (int n = 0; n < 64 && r != w; n++) {   /* RR (render_fast.py): a group of records */\n"
        "            const RtCmd *c = (const RtCmd *)(R.ring + (r & R.mask));\n"
        "            const uint64_t size = c->size;\n"
        "            if (c->op == OP_PAD) {\n"
        "                r += size;\n"
        "                if (c->flags & F_FRAME) {\n"
        "                    atomic_fetch_add(&R.frames_consumed, 1);\n"
        "                    break;\n"
        "                }\n"
        "            } else {\n"
        "                R.exec(R.user, c, (const uint8_t *)c + sizeof(RtCmd));\n"
        "                r += size;\n"
        "                if (R.tick_at) break;\n"
        "            }\n"
        "        }\n"
        "        atomic_store(&R.rpos, r);\n")
    # producer
    src = _sub(src, "static void wake_render(int force) {\n",
        "/* RR (render_fast.py): make the records written so far visible to the render thread. */\n"
        "static inline void publish(void) {\n"
        "    if (!R.rr_unpub) return;\n"
        "    R.rr_unpub = 0; R.rr_unpub_bytes = 0;\n"
        "    /* release store, no fence per record; wake_render fences */\n"
        "    atomic_store_explicit(&R.wpos, R.rr_w, memory_order_release);\n"
        "}\n"
        "static void wake_render(int force) {\n")
    src = _sub(src,
        "    R.unwoken_bytes = R.unwoken_records = 0;\n"
        "    if (atomic_load(&R.render_sleeping)) {\n",
        "    publish();\n"
        "    R.unwoken_bytes = R.unwoken_records = 0;\n"
        "    atomic_thread_fence(memory_order_seq_cst);   /* RR: publish before the sleep check */\n"
        "    if (atomic_load(&R.render_sleeping)) {\n")
    src = _sub(src, "    if (pred(arg)) return;\n    wake_render(1);\n",
        "    publish();\n    if (pred(arg)) return;\n    wake_render(1);\n")
    src = _sub(src,
        "    uint64_t w = atomic_load_explicit(&R.wpos, memory_order_relaxed);\n"
        "    uint64_t off = w & R.mask;\n"
        "    uint64_t pad = (off + size > R.cap) ? R.cap - off : 0;\n"
        "    if (!pred_space(w + pad + size)) {\n",
        "    uint64_t w = R.rr_w;\n"
        "    uint64_t off = w & R.mask;\n"
        "    uint64_t pad = (off + size > R.cap) ? R.cap - off : 0;\n"
        "    if (w + pad + size - R.rr_seen > R.cap) R.rr_seen = atomic_load(&R.rpos);   /* RR: else there is room */\n"
        "    if (w + pad + size - R.rr_seen > R.cap) {\n")
    src = _sub(src, "        emu_wait(pred_space, w + pad + size);\n        R.full_ns += now_ns() - t0;\n",
        "        emu_wait(pred_space, w + pad + size);\n        R.rr_seen = atomic_load(&R.rpos);\n        R.full_ns += now_ns() - t0;\n")
    src = _sub(src,
        "    uint64_t end = R.pend_start + R.pend_size;\n"
        "    atomic_store(&R.wpos, end);\n",
        "    R.rr_w = R.pend_start + R.pend_size;\n"
        "    R.rr_unpub_bytes += R.pend_size;\n"
        "    if (++R.rr_unpub >= 16u || R.rr_unpub_bytes >= 4096u) publish();   /* RR (render_fast.py) */\n")
    src = _sub(src,
        "    uint64_t depth = end - atomic_load(&R.rpos);\n"
        "    if (depth > R.high_water) R.high_water = depth;\n", "")
    src = _sub(src,
        "    uint64_t w = atomic_load_explicit(&R.wpos, memory_order_relaxed);\n"
        "    uint64_t off = w & R.mask;\n"
        "    uint64_t size = sizeof(RtCmd);\n",
        "    publish();\n"
        "    uint64_t w = R.rr_w;\n"
        "    uint64_t off = w & R.mask;\n"
        "    uint64_t size = sizeof(RtCmd);\n"
        "    { uint64_t depth = w - atomic_load(&R.rpos);   /* RR: once a frame */\n"
        "      if (depth > R.high_water) R.high_water = depth;\n"
        "      /* RR: stay in the first few MB. Only when the whole rest of the ring is free. */\n"
        "      if (off > (3u << 20) && depth + (R.cap - off) <= R.cap) {\n"
        "          RtCmd *p = (RtCmd *)(R.ring + off);\n"
        "          p->size = (uint32_t)(R.cap - off); p->op = OP_PAD; p->flags = 0; p->payload = 0; p->seq = 0;\n"
        "          w += R.cap - off; off = 0;\n"
        "      } }\n")
    src = _sub(src, "    atomic_store(&R.wpos, w + size);\n", "    R.rr_w = w + size;\n    atomic_store(&R.wpos, w + size);\n")
    src = _sub(src, "    uint64_t w = atomic_load(&R.wpos);\n    emu_wait(pred_drained, w);\n",
        "    publish();\n    uint64_t w = atomic_load(&R.wpos);\n    emu_wait(pred_drained, w);\n")
    src = _sub(src, "void rt_drain(void) {\n",
        "/* RR: the queue in words, for a hang's log line (gpu_geometry.py rr_gw_stuck). */\n"
        "void rt_say(char *out, int n) {\n"
        "    snprintf(out, (size_t)n, \"queue: written %llu (%u unpublished), published %llu, read %llu, last seen %llu; render sleeps %d, producer sleeps %d; held %d, asked %d, given %d, pending %d (op %u); frames %llu made, %llu shown\",\n"
        "        (unsigned long long)R.rr_w, (unsigned)R.rr_unpub, (unsigned long long)atomic_load(&R.wpos), (unsigned long long)atomic_load(&R.rpos), (unsigned long long)R.rr_seen,\n"
        "        atomic_load(&R.render_sleeping), atomic_load(&R.emu_sleeping), R.held, R.release_req, atomic_load(&R.released), R.pending, (unsigned)R.pend_op,\n"
        "        (unsigned long long)atomic_load(&R.frames_produced), (unsigned long long)atomic_load(&R.frames_consumed));\n"
        "}\n"
        "void rt_drain(void) {\n")
    src = _sub(src, "#include <stdlib.h>\n", "#include <stdlib.h>\n#include <stdio.h>\n")
    # The queue has room for one writer. During a race's draw list that is the graphics worker (gpu_geometry.py rr_gw_*), so the
    # game thread lets it finish before it writes, waits or takes the context itself. Two at once spoil a record, or one of them
    # sleeps through its wake-up, and the game stands still for good (28 Dec 2026: twice in some 75 rides with 100 riders).
    src = _sub(src, "static inline uint64_t align_up(uint64_t n) {\n", "extern void rr_gw_sync(const char *why);   /* RR (render_fast.py): one writer at a time */\nstatic inline uint64_t align_up(uint64_t n) {\n")
    for at in ("    if (!rt_running() || R.pending || op == OP_PAD) return NULL;\n", "void rt_frame_end(void) {\n    if (!rt_running()) return;\n",
               "void rt_drain(void) {\n    if (!rt_running() || R.held) return;\n", "void rt_acquire(const char *reason) {\n    if (!rt_running() || R.held) return;\n",
               "void rt_release(void) {\n    if (!rt_running() || !R.held) return;\n", "void rt_stop(void) {\n    if (!rt_running()) return;\n"):
        if at.startswith("    "): src = _sub(src, at, "    if (!rt_running() || op == OP_PAD) return NULL;\n    rr_gw_sync(\"a draw command\");\n    if (R.pending) return NULL;\n")
        else: src = _sub(src, at, at + '    rr_gw_sync("%s");\n' % at.split('(')[0].split()[-1])
    if src.count("&R.wpos") != 10:
        raise RuntimeError(f'render_fast: the ring position is used somewhere new ({src.count("&R.wpos")}); review publish()')
    return src

if __name__ == '__main__':
    import sys
    open(sys.argv[2], 'w').write(extend(open(sys.argv[1]).read()))
