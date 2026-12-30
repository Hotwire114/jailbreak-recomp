// Achievements reported to RecompLauncher (recomp_launcher.cpp). LGPL-2.1-or-later.
// Every call does nothing unless RecompLauncher started the game (RL_SESSION).
#pragma once
namespace rrpc {
void rl_start();                              // once, before the others
bool rl_on();
void rl_stop();                               // as the game closes
void rl_frame();                              // every video frame: the number messages carry
void rl_event(const char* name, bool earlier); // earned just now, or already had
void rl_save_loaded();
void rl_casual(const char* reason);           // later unlocks can't be Ranked
}
