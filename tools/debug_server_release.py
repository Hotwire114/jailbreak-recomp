"""Recipe: debug_server.c with the TCP debug server off in the public release.

debug_server_release.py <framework runtime/src/debug_server.c> <output .c>

The framework's debug tools stay compiled in (the PC adapters hook their
observation points), but a public build (RR_PUBLIC_RELEASE) never opens the
localhost debug port: debug_server_init returns where it would when the port
is already in use, the path a second game instance takes, so the game runs
exactly as it does then.

Builds with the port (tests, speed-profile training): the "quit" command leaves the
way a player's quit does (an SDL quit event: the main loop's shutdown_runtime stops
audio and the render thread, then exits). The framework's handler called exit()
from the debug server with those threads still running, which sometimes crashed
during exit (signal 11, 3 of 9 training runs, 6 Dec 2026) and cut the speed
profile being written short.
The debug port also shuts its sockets down before joining its thread (Linux quit
waited 8 s otherwise).
Independently authored; LGPL-2.1-or-later."""
import pathlib, sys

ANCHOR = '    s_listen = socket(AF_INET, SOCK_STREAM, 0);\n'
GUARD = ('#ifdef RR_PUBLIC_RELEASE\n'
         '    /* Public release: no debug port (tools/debug_server_release.py). */\n'
         '    fprintf(stdout, "psxrecomp: debug server off in this release\\n");\n'
         '    return;\n'
         '#endif\n')
QUIT = ('    psx_crash_trace_set_exit_origin("tcp_quit");\n'
        '    debug_server_shutdown();\n'
        '    exit(0);\n')
QUIT_NEW = ('    psx_crash_trace_set_exit_origin("tcp_quit");\n'
            '#if defined(PSX_SDL3)\n'
            '    /* RR (tools/debug_server_release.py): quit the way a player does, through\n'
            '     * the main loop (shutdown_runtime, then exit), not exit() from here with\n'
            '     * the render and audio threads still running. */\n'
            '    { SDL_Event e; memset(&e, 0, sizeof e); e.type = SDL_EVENT_QUIT;\n'
            '      if (SDL_PushEvent(&e)) return; }\n'
            '#endif\n'
            '    debug_server_shutdown();\n'
            '    exit(0);\n')
INCLUDE = '#include "debug_server.h"\n'
INCLUDE_NEW = INCLUDE + '#if defined(PSX_SDL3)\n#include <SDL3/SDL_events.h>\n#endif\n'
# Every compiled function entry (debug_server_log_call_entry) runs sreg_trace_record,
# which read two guest words (the kernel's current-thread pointer and the thread)
# before checking whether the function is one of its six focus addresses (another
# game's; never a Road Rash function). The reads have no effect and both checks only
# return, so checking the address first is exact and skips the reads (6 Dec 2026).
SREG = ('    CPUState *cpu = debug_cpu_ptr;\n'
        '    if (!cpu) return;\n'
        '\n'
        '    uint32_t tcb_ptr_addr = trace_read_word(cpu, 0x00000108u);\n')
SREG_NEW = ('    CPUState *cpu = debug_cpu_ptr;\n'
            '    if (!cpu) return;\n'
            '    if (!sreg_trace_focus_func(func_addr)) return;   /* RR: before the reads */\n'
            '\n'
            '    uint32_t tcb_ptr_addr = trace_read_word(cpu, 0x00000108u);\n')

# Builds with the port, Linux: closing the listening socket does not wake a thread blocked in
# accept() there (on Windows it does), so shutdown waited for the I/O thread until the 8 s exit
# watchdog (race_timing.py) ended the process: every quit took 8 s (6 Dec 2026, a backtrace of
# the main thread in SDL_WaitThread under debug_server_shutdown). shutdown() wakes both accept()
# and a recv() on a connected client.
STOP = ('    s_io_running = 0;\n'
        '    if (s_listen != SOCK_INVALID) {\n'
        '        sock_close(s_listen);\n')
STOP_NEW = ('    s_io_running = 0;\n'
            '#ifndef _WIN32\n'
            '    if (s_listen != SOCK_INVALID) shutdown(s_listen, SHUT_RDWR);   /* RR: wake accept() */\n'
            '    if (s_client != SOCK_INVALID) shutdown(s_client, SHUT_RDWR);   /* RR: and recv() */\n'
            '#endif\n'
            '    if (s_listen != SOCK_INVALID) {\n'
            '        sock_close(s_listen);\n')

def extend(source):
    for old in (ANCHOR, QUIT, INCLUDE, SREG, STOP):
        if source.count(old) != 1:
            raise ValueError('debug_server.c changed: review ' + repr(old[:40]))
    source = source.replace(QUIT, QUIT_NEW).replace(INCLUDE, INCLUDE_NEW).replace(SREG, SREG_NEW)
    source = source.replace(STOP, STOP_NEW)
    return source.replace(ANCHOR, GUARD + ANCHOR)

if __name__ == '__main__':
    src, out = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2])
    text = extend(src.read_text(encoding='utf-8', errors='surrogateescape'))
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(text, encoding='utf-8', errors='surrogateescape')
