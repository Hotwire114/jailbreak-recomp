// Route test (owner, 22 Nov 2026): can the route a race follows be changed while racing? Test only:
// off unless the game starts with RR_ROUTE_TEST=1. LGPL-2.1-or-later. Original author code.
//
// A race's route is a small list the race loader parses from ROADGRF into the route header
// 0x800D6170 (TRACK-MODDING.md 3.1): +0x12 junction count, +0x14 start record, +0x18 finish
// record, +0x24 the junction array, 120 bytes each. Read live (race 56, 22 Nov): a junction is
// {node, distance to finish <<12, param <<12, exit count, ?, 4 x exit {road, direction, ?, the
// road's two nodes (hi<<16 | lo)}, 4 x road to take, 4 x node it leads to}; only the first
// "take" / "next node" pair is filled (slot 0).
//
// In a race a panel at the top right lists the junctions with the road each one takes. J picks a
// junction, K steps its road through the junction's other exits (writing the road to take and the
// node at that road's far end). Whether the game then streams and lets the bike ride that road is
// what this is for.
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <SDL3/SDL.h>
#include "mod_plugins.h"
#include "hd_draw.h"
#include "cpu_state.h"

extern "C" uint8_t*memory_get_ram_ptr(void);
namespace {
using namespace rr_hd_draw;
constexpr uint32_t RH=0x800D6170,CFG=0x8005B2F8,JREC=120;
bool enabled(){static int on=-1;if(on<0){const char*e=std::getenv("RR_ROUTE_TEST");on=e&&e[0]=='1';}return on;}
bool range(uint32_t a,uint32_t n){return (a>>21)==0x400u&&(a&0x1fffff)+n<=0x200000u;}
uint32_t word(uint32_t a){uint32_t v=0;if(range(a,4))std::memcpy(&v,memory_get_ram_ptr()+(a&0x1fffff),4);return v;}
int32_t sword(uint32_t a){return (int32_t)word(a);}
bool racing(){const uint32_t c=word(CFG);return range(c,0x44)&&(memory_get_ram_ptr()[c&0x1fffff]==1||memory_get_ram_ptr()[c&0x1fffff]==3);}
struct Junction{int node,dist,exits;int road[4],dir[4],a[4],b[4];int take,next;uint32_t at;};
int njunctions(){const int n=(int)(word(RH+0x10)>>16);return n>=0&&n<=32?n:0;}
bool junction(int j,Junction&J){
    const uint32_t arr=word(RH+0x24);if(!range(arr,JREC*(uint32_t)(j+1)))return false;const uint32_t at=arr+JREC*(uint32_t)j;
    J.at=at;J.node=sword(at);J.dist=sword(at+4)>>12;J.exits=sword(at+12);
    for(int k=0;k<4;k++){const uint32_t e=at+20+16*(uint32_t)k;J.road[k]=sword(e);J.dir[k]=sword(e+4);const uint32_t p=word(e+12);J.a[k]=(int)(p&0xffff);J.b[k]=(int)(p>>16);}
    J.take=sword(at+84);J.next=sword(at+100);return J.node>=0&&J.node<64;
}
int selected=0;
// No finish line: F (or RR_NO_FINISH=1). The race overlay's finish check 0x800B95AC (a watched PC,
// fast_timing.py) ends the race when s3's player block +0x228 has bit 3 (crossed the line) or the
// end timer (v1, from 0x8005B230) reaches 0x8005B228: both are cleared just before it runs.
bool no_finish=false;
void step_road(){
    Junction J;if(!junction(selected,J))return;
    int cur=-1;for(int k=0;k<4;k++)if(J.road[k]==J.take)cur=k;
    // The road the route arrives on (the start's road, or the previous junction's) is never offered.
    Junction P;const int arrival=selected==0?sword(word(RH+0x14)):(junction(selected-1,P)?P.take:-1);
    for(int t=1;t<=4;t++){const int k=(cur+t+4)%4;if(J.road[k]<0||k==cur||J.road[k]==arrival)continue;
        // Not back down the road it arrived on: the one whose far node is the previous junction / start.
        const int far=J.a[k]==J.node?J.b[k]:J.a[k];
        psx_mod_write_word(J.at+84,(uint32_t)J.road[k]);psx_mod_write_word(J.at+100,(uint32_t)far);
        std::printf("rr-route: junction %d (node %d) now takes road %d to node %d\n",selected+1,J.node,J.road[k],far);std::fflush(stdout);
        psx_mod_counter_add("rr.route.switched",1);return;}
}
std::array<Image,3> panels;std::atomic<int> front{-1};int drawn=-1;std::atomic<int> win_w{1920},win_h{1080};uint64_t last=0;
void draw(){
    if(!enabled()||!racing()){front.store(-1);return;}
    const uint64_t now=SDL_GetTicks();if(now-last<200&&front.load()>=0)return;last=now;
    const double k=std::clamp(win_h.load()/1080.0,0.5,3.0);const int n=njunctions();
    const int i=(drawn+1)%3;Image&im=panels[i];im.clear((int)(780*k),(int)((120+44*std::max(n,1))*k),0xff081230u);
    fill(im,0,0,im.w,(int)(3*k),0xffe0a020u);
    char line[160];const uint32_t c=word(CFG);
    std::snprintf(line,sizeof line,"ROUTE TEST   race %d   J junction  K road  F finish",range(c,0x44)?memory_get_ram_ptr()[(c+0x40)&0x1fffff]:0);
    text(im,BOLD,line,16*k,14*k,17*k,0xffe0a020u);double y=48*k;
    const uint32_t st=word(RH+0x14),fi=word(RH+0x18);
    if(range(st,16)){std::snprintf(line,sizeof line,"Start: road %d at %d m, towards node %d",sword(st),sword(st+4)>>16,sword(st+12));text(im,REGULAR,line,16*k,y,15*k,0xffd8e0f0u);}y+=28*k;
    for(int j=0;j<n;j++){Junction J;if(!junction(j,J))continue;
        std::string ex;for(int q=0;q<4;q++)if(J.road[q]>=0){ex+=ex.empty()?"":", ";ex+=std::to_string(J.road[q]);}
        std::snprintf(line,sizeof line,"%s %d  node %d (%d m to go): road %d to node %d   [exits %s]",j==selected?">":" ",j+1,J.node,J.dist,J.take,J.next,ex.c_str());
        text(im,j==selected?BOLD:REGULAR,line,16*k,y,15*k,j==selected?0xffffffffu:0xffb8c4e0u);y+=30*k;}
    if(range(fi,16)){if(no_finish)std::snprintf(line,sizeof line,"Finish: OFF (F to put it back)");else std::snprintf(line,sizeof line,"Finish: road %d at %d m   (F: finish off)",sword(fi),sword(fi+4)>>16);text(im,REGULAR,line,16*k,y,15*k,no_finish?0xffff8060u:0xffd8e0f0u);}
    drawn=i;front.store(i);
}
}
namespace rrpc {
void route_test_tick(){static int env=-1;if(env<0){const char*e=std::getenv("RR_NO_FINISH");env=e&&e[0]=='1';if(env)no_finish=true;}draw();}
void route_test_observe(uint32_t pc,CPUState*c){
    if(!no_finish||!c||!enabled())return;
    // 0x800B9574: the race overlay ORs each human's "done" bit (v0) into the mask that ends the race once
    // everyone is done. Done = race record (a0) +0x28 set (crossed the line) or status +0x27 >= 248 (out:
    // busted / wrecked). Only the finish half is held, so a bust still ends the race.
    if(pc==0x800B9574u){
        const uint32_t rec=c->gpr[4];if(!range(rec,0x30)||c->gpr[2]==0)return;
        const uint8_t status=memory_get_ram_ptr()[(rec+0x27)&0x1fffff];
        static bool told_line=false,told_out=false;
        if(status<248){c->gpr[2]=0;psx_mod_counter_add("rr.route.finish_held",1);
            if(!told_line){told_line=true;std::printf("rr-route: finish line crossed, race kept going\n");std::fflush(stdout);}}
        else if(!told_out){told_out=true;std::printf("rr-route: rider out (status %u), race ends\n",status);std::fflush(stdout);}
    }
}
bool route_test_event(const SDL_Event&e){
    if(!enabled()||!racing()||e.type!=SDL_EVENT_KEY_DOWN||e.key.repeat)return false;
    if(e.key.key==SDLK_J){const int n=njunctions();if(n)selected=(selected+1)%n;last=0;return true;}
    if(e.key.key==SDLK_K){step_road();last=0;return true;}
    if(e.key.key==SDLK_F){no_finish=!no_finish;std::printf(no_finish?"rr-route: finish off""\n":"rr-route: finish on""\n");std::fflush(stdout);last=0;return true;}
    return false;
}
int route_test_overlay(int ww,int wh,const uint32_t**pixels,int*w,int*h,int*x,int*y,int*dw,int*dh){
    if(wh>0){win_w.store(ww);win_h.store(wh);}
    const int k=front.load();if(k<0||ww<=0||wh<=0)return 0;const Image&im=panels[k];if(im.px.empty())return 0;
    *pixels=im.px.data();*w=im.w;*h=im.h;*dw=im.w;*dh=im.h;*x=std::max(0,ww-im.w-wh/60);*y=wh/5;return 1;
}
}
