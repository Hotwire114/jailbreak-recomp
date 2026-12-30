// Thrash's big races (thrash_field.cpp). LGPL-2.1-or-later. Original author code.
#pragma once
#include <cstdint>
struct CPUState;
namespace rrpc {
bool field_alloc(CPUState*);                  // the game's heap call (pc_services.cpp): true, it is served from the extra memory
bool field_owns(uint32_t address);            // that memory: never handed to the game's heap
uint32_t field_ring(uint32_t*polygons);       // the polygon buffer of the race being loaded, 0: the usual one
bool field_on();                              // a race with more riders than the disc's own is running
int field_riders();                           // the riders in its table, the two cops (places 16 and 17) too; 0: the usual race
int field_ai(int place,unsigned players);     // the AI racer at a place of the rider table: his seat, -1 for a player, a cop or nobody (any race)
void field_names(const uint8_t*picked=nullptr,int n=0);   // every extra rider a name of his own; picked: the names Random riders gave the others (rider_enhancements.cpp)
int field_look(int place);                     // an added rider's clothes: 0 none, 1-2 grunt, 3-4 lieutenant, 5-10 captain (Switch, Stacks, Brick, Chops, Kat, Dru)
int thrash_riders();                          // the riders chosen for Thrash's next race (solo_modes.cpp)
}
