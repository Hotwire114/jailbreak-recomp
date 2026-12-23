#pragma once
#include <cstdint>
union SDL_Event;
namespace rrpc {
// Rider look showroom (showroom.cpp): Profile > Rider look on the main
// menu starts a quiet Time Trial, where the game itself draws the player's
// rider and bike while the camera circles them and a side panel changes the look.
bool showroom_begin();                 // false: not possible now (the menu page opens instead)
bool showroom_active();
bool menu_key_held();   // an arrow, Enter, Esc or Backspace is down on the keyboard
bool showroom_volume(uint32_t addr,uint32_t value);   // behind the loading cover: a main volume write is kept (taunt_voices.cpp spu_write)
int showroom_seat();                   // the seat whose look the showroom rider wears; -1 when not showing
bool showroom_pad(int slot,uint16_t real,uint16_t&out);   // true: the game gets out instead
bool showroom_event(const SDL_Event&); // true: the key belonged to the showroom
void showroom_observe(uint32_t pc);
int showroom_overlay(int ww,int wh,const uint32_t**pixels,int*w,int*h,int*x,int*y,int*dw,int*dh);
// rider_enhancements.cpp bar_colours, at each of the player's bar colour reads: the game's own bars shown.
int showroom_bar_state(int bar);
int showroom_name_dx();
void showroom_name_at(uint32_t start,uint32_t end);
void showroom_bar_hook(int bar,uint32_t block,uint32_t box);
// rider_menu.cpp: the PC menu closed with the game's own menu tables back, and
// opened again on Profile with Rider look selected.
void rider_menu_leave();
bool rider_menu_open_look();
bool race_pause_menu();
bool photo_start();                    // Pause options > Photo mode: false when not possible here
bool photo_active();                   // photo mode: the paused race through a free camera, no HUD
}
