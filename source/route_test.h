// Route test (route_test.cpp): test only, RR_ROUTE_TEST=1. LGPL-2.1-or-later. Original author code.
#pragma once
#include <cstdint>
#include <SDL3/SDL.h>
struct CPUState;
namespace rrpc {
void route_test_tick();
void route_test_observe(uint32_t pc,CPUState*c);   // watched PC 0x800B95AC: the finish check
bool route_test_event(const SDL_Event&e);
int route_test_overlay(int ww,int wh,const uint32_t**pixels,int*w,int*h,int*x,int*y,int*dw,int*dh);
}
