// Solo modes: Championship and Wanted (solo_modes.cpp). LGPL-2.1-or-later. Original author code.
#pragma once
#include <cstdint>
struct CPUState;
namespace rrpc {
void solo_tick();                      // once per host frame (rider_menu.cpp)
uint16_t solo_pad(uint16_t buttons);   // Player 1's pad
void solo_text(CPUState*);             // the text draw hook (rider_enhancements.cpp)
void solo_observe(uint32_t pc,CPUState*c);   // watched PC 0x800B9574: Wanted has no finish line
int solo_overlay(int ww,int wh,const uint32_t**pixels,int*w,int*h,int*x,int*y,int*dw,int*dh);   // native_ui.cpp
// Random riders (rider_enhancements.cpp): one field for a whole series (seed), 0 = new each race;
// a seat's name (string id, 0 if none yet).
void random_series(uint64_t seed);
bool time_trial();      // the race is a Time Trial: no quick resume in it
int solo_mode();        // what a quick resume slot is for: the mode, and Big Game's level in tens (0: none of these modes)
void solo_loaded(int kos,int races);   // a slot of this mode was loaded; the knock-offs it had so far, and solo_races() when it was saved
int solo_races();       // Big Game: the races scored so far
int solo_bike();        // Big Game's bike, -1 in other modes
int solo_kos();         // Big Game: the knock-offs in this race
bool thrash_race();     // Thrash chosen: Race Options' Random riders works in its race too
bool wanted_police();   // Wanted running: AI riders are police (look and names)
const char*solo_title();   // menu_titles.cpp: the heading for a page of ours (MORE MODES: ...), or null
void police_drive(CPUState*);    // Wanted: the chase, right after the game's input handler (0x8001CB3C)
bool police_keep(uint32_t a0);   // Wanted: a chasing police rider stays active (0x80039F68, a0 = rider+0xAC)
int random_seat_name(unsigned seat);
}
