"""Stall hunter hook (source/stall_hunter.cpp): main.cpp recipe.

main.cpp: once per VBlank, right after the present body (which holds the offline pacer wait and
the hand-over of the frame to the render thread), rr_stall_tick gets the time and the running
totals the runtime already keeps: the pacer's waits (g_frame_report_wait_ticks), the render
thread's queue waits and sync time (rt_get_stats), its busy time, and the audio underruns. The
stall hunter turns their differences into one frame's breakdown. Called from race_timing.py's
extend_main, so the offline and the online game both have it. The overlay is drawn by
gpu_presentation.py's swap hook (rr_perf_overlay), not by the runtime's message layer, which
the game build leaves out.
"""

def _sub(src, old, new):
    if src.count(old) != 1:
        raise RuntimeError(f'stall_hunter: expected one match for {old[:70]!r}, found {src.count(old)}')
    return src.replace(old, new)

def extend_main(src):
    src = _sub(src,
        "static void sdl_vblank_present(void) {\n",
        "extern \"C\" void rr_stall_tick(uint64_t now, uint64_t freq, uint64_t pacer_ticks, uint64_t queue_ns,\n"
        "                              uint64_t sync_ns, uint64_t render_busy_ns, uint64_t underruns,\n"
        "                              double period_ms, int unpaced, unsigned long long frame);\n"
        "static void sdl_vblank_present(void) {\n")
    src = _sub(src,
        "    NetplayVblankEpilogue ep = sdl_vblank_present_body();\n",
        "    NetplayVblankEpilogue ep = sdl_vblank_present_body();\n"
        "    {   /* RR stall hunter (stall_hunter.py): one frame's times */\n"
        "        extern uint64_t s_frame_count;\n"
        "        RtStats rr_rs; rt_get_stats(&rr_rs);\n"
        "        double rr_fill = 0, rr_target = 0, rr_corr = 0; uint64_t rr_under = 0, rr_drops = 0; int rr_legacy = 0, rr_rate = 0;\n"
        "        psx_audio_out_stats(&rr_fill, &rr_target, &rr_under, &rr_drops, &rr_corr, &rr_legacy, &rr_rate);\n"
        "        rr_stall_tick(SDL_GetPerformanceCounter(), SDL_GetPerformanceFrequency(), g_frame_report_wait_ticks,\n"
        "                      rr_rs.backpressure_ns + rr_rs.ring_full_ns, rr_rs.acquire_ns, rr_rs.render_busy_ns,\n"
        "                      rr_under, g_frame_period_ms, ep.skip_pace ? 1 : 0, (unsigned long long)s_frame_count);\n"
        "    }\n")
    return src
