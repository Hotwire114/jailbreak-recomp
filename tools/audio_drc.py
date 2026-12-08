"""recomp_audio_drc.h recipe: more stretch room when the music buffer runs low (no stutter).

The host audio bridge keeps ~180 ms of game audio queued and nudges the playback speed to hold
that level, but by at most 0.5%. When the game runs a little behind real time for minutes (busy
races, Wanted: runs of 25-36 ms frames, owner's log 29 Nov 2026), the game makes audio slower than
the sound card plays it; 0.5% cannot cover the gap, the buffer drains and then runs dry ("audio ran
dry" in rr-stall lines), heard as music stutter "after a while".

Below 60% of the target fill (~108 ms) the stretch limit goes up to 2% and the controller may
move faster (4 points/s instead of 0.75), so a low buffer refills with a brief, slight pitch drop
instead of gaps. At or above that level everything is exactly as before (0.5%, 0.75 points/s).

The output is written next to the generated main.cpp (race_pacing.cpp), which includes it with
quotes, so it is found before the runtime's own copy. Only main.cpp includes this header.
"""

def _sub(src, old, new):
    if src.count(old) != 1:
        raise RuntimeError(f'audio_drc: expected one match for {old[:70]!r}, found {src.count(old)}')
    return src.replace(old, new)

def extend(src):
    src = _sub(src,
        '''    if (target_corr >  c->max_correction) target_corr =  c->max_correction;
    if (target_corr < -c->max_correction) target_corr = -c->max_correction;''',
        '''    /* Low buffer: up to 2% stretch, faster slew (audio_drc.py). */
    int rr_low = b->primed && fill_ms < c->target_ms * 0.6;
    double rr_lo_lim = rr_low ? 0.02 : c->max_correction;
    if (target_corr >  c->max_correction) target_corr =  c->max_correction;
    if (target_corr < -rr_lo_lim) target_corr = -rr_lo_lim;''')
    src = _sub(src,
        '''    double slew = (c->slew_pp_per_s / 100.0) * (dt_ms / 1000.0);''',
        '''    double slew = ((rr_low ? 4.0 : c->slew_pp_per_s) / 100.0) * (dt_ms / 1000.0);''')
    return src

if __name__ == '__main__':
    import sys
    open(sys.argv[2], 'w', newline='\n').write(extend(open(sys.argv[1]).read()))
