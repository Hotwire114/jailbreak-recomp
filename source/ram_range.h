// The game's memory from our side: 2 MB, or 8 MB in offline games ([display] road_ahead, pc_services.cpp). 28 Dec 2026.
// Riders and the polygon buffer of Thrash's big races are above 2 MB (thrash_field.cpp). LGPL-2.1-or-later.
#pragma once
#include <cstdint>
extern "C" uint32_t g_psx_ram_mask;              // psx_memory.h: the size less one
#define RR_RAM_MASK g_psx_ram_mask
#define RR_RAM_SIZE (g_psx_ram_mask+1u)
#define RR_RAM_TOP (0x80000000u+RR_RAM_SIZE)
