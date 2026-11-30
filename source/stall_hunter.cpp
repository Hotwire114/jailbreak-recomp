// Stall hunter and frame-time overlay. LGPL-2.1-or-later. Original author code.
//
// Once per VBlank (stall_hunter.py hooks main.cpp after the present body) rr_stall_tick gets
// the time and the runtime's running totals: offline pacer waits, the render thread's queue
// waits (backpressure + ring full: the graphics side is behind) and sync time (acquire: the
// game thread took the GL context back, e.g. to read VRAM), the render thread's busy time and
// the audio underruns. Their differences give each frame's breakdown:
//   game work  = frame time - pacer wait - queue wait - sync time
// A frame is a stall when it takes over 1.5 frame budgets (and 4 ms over); unpaced frames
// (fast loading, movie skip, fast forward) never count. Every stall is written to runtime.log
// with its breakdown, whether a race was running, and the rare events of that frame: game
// counters (psx_mod_counter_add) that changed in it after 2 s without changing, which names what
// the game was doing (a palette upload, a voice clip, a texture swap...). At most 10 lines per
// 10 s, then a count; a summary each minute with stalls.
//
// The overlay ([system] performance in launcher.ini; in-game Options > Game settings > System >
// Performance): 1 = two lines (FPS, frame time, worst, stalls), 2 = the same
// plus a frame-time graph of the last 160 frames (up to three budgets tall) (green, amber over the budget, red stalls,
// grey unpaced; the white line is the budget). A panel at the window's top left, in the game's
// HD font (hd_font_data.h), drawn here and shown by gpu_presentation.py's swap hook
// (rr_perf_overlay, the render thread) from three buffers.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <vector>
#include <SDL3/SDL.h>
#include "mod_plugins.h"
#include "hd_draw.h"

extern "C" {
extern uint64_t g_rr_walk_ticks;   // dma_fast.py: host time of the GPU draw-list walks (races, fast timing)
int psx_mod_counters_snapshot(const char**names,uint64_t*counts,uint64_t*last_frames,int cap,uint64_t*overflow);
uint8_t*memory_get_ram_ptr(void);
}

namespace {
constexpr int kGraph=160,kCounters=512,kQuiet=120,kWarmup=180;
int mode=0,shown_mode=-1;
float hist[kGraph];uint8_t hist_flag[kGraph];int head=0,filled=0;
uint64_t prev_now=0,prev_pacer=0,prev_queue=0,prev_sync=0,prev_busy=0,prev_under=0,ticks=0;
const char*cname[kCounters];uint64_t ccount[kCounters];uint32_t cquiet[kCounters];int cn=0;
// This second's frames and the last whole second's results (the overlay's numbers).
uint64_t sec_start=0;int sec_frames=0;double sec_sum=0,sec_worst=0,sec_walk=0;int shown_fps=0;double shown_avg=0,shown_worst=0,shown_walk=0;
uint64_t prev_walk=0;
uint64_t stalls=0;double last_stall_ms=0;const char*last_cause="";uint64_t last_text=0;
// Log limits and the minute summary.
uint64_t log_window=0;int log_lines=0,log_dropped=0;
uint64_t min_start=0;int min_stalls=0,min_cause[3]={0,0,0};double min_worst=0;

bool racing(){
    auto*r=memory_get_ram_ptr();if(!r)return false;uint32_t p;std::memcpy(&p,r+(0x8005B2F8&0x1fffff),4);
    if((p&0xffe00000u)!=0x80000000u)return false;uint32_t flag;std::memcpy(&flag,r+(p&0x1fffff),4);return flag==1||flag==3;
}
// Counters that changed this frame after kQuiet quiet frames; ours (rr.stall.*) and the
// per-frame ones never qualify.
int rare_events(char*out,size_t cap,int max_names){
    static const char*names[kCounters];static uint64_t counts[kCounters],last[kCounters];uint64_t overflow=0;
    int n=psx_mod_counters_snapshot(names,counts,last,kCounters,&overflow);if(n>kCounters)n=kCounters;
    int found=0;size_t used=0;if(cap)out[0]=0;
    for(int i=0;i<n;i++){
        if(i>=cn){cname[i]=names[i];ccount[i]=counts[i];cquiet[i]=0;cn=i+1;continue;}   // new counters keep their order
        if(cname[i]!=names[i]&&std::strcmp(cname[i],names[i])){cname[i]=names[i];ccount[i]=counts[i];cquiet[i]=0;continue;}
        const bool changed=counts[i]!=ccount[i];ccount[i]=counts[i];
        if(changed){
            if(cquiet[i]>=kQuiet&&std::strncmp(names[i],"rr.stall.",9)&&found<max_names&&used+2<cap){
                int w=std::snprintf(out+used,cap-used,"%s%s",found?", ":"",names[i]);if(w>0)used=std::min(cap-1,used+(size_t)w);found++;}
            cquiet[i]=0;
        }else if(cquiet[i]<0xFFFFFFFFu)cquiet[i]++;
    }
    return found;
}
void log_line(uint64_t now_ms,const char*text){
    if(now_ms-log_window>=10000){if(log_dropped)std::fprintf(stdout,"rr-stall: %d more stall(s) not listed in the last 10 s\n",log_dropped);log_window=now_ms;log_lines=log_dropped=0;}
    if(log_lines<10){std::fputs(text,stdout);log_lines++;}else log_dropped++;
    std::fflush(stdout);
}
// ---- the panel (hd_draw.h) ----
using namespace rr_hd_draw;
std::array<Image,3> panels;std::atomic<int> panel_front{-1};int panel_drawn=-1;
std::atomic<int> window_h{1080};   // the render thread's last window height (rr_perf_overlay)
uint64_t last_draw=0;char line_a[96],line_b[96];
void push_graph(double ms,double budget,uint8_t flag){hist[head]=(float)ms;hist_flag[head]=flag;head=(head+1)%kGraph;if(filled<kGraph)filled++;(void)budget;}
void show_text(uint64_t now_ms,double budget){
    if(mode==0){panel_front.store(-1);shown_mode=0;return;}
    if(shown_mode!=mode||now_ms-last_text>=250){
        last_text=now_ms;
        // In races the draw list's share of the frame (the walk of the GPU display list).
        if(shown_walk>=0.05)std::snprintf(line_a,sizeof line_a,"%d FPS   %.1f ms   worst %.1f   draw list %.1f",shown_fps,shown_avg,shown_worst,shown_walk);
        else std::snprintf(line_a,sizeof line_a,"%d FPS    %.1f ms    worst %.1f ms",shown_fps,shown_avg,shown_worst);
        if(stalls)std::snprintf(line_b,sizeof line_b,"Stalls %llu    last %.0f ms: %s",(unsigned long long)stalls,last_stall_ms,last_cause);
        else std::snprintf(line_b,sizeof line_b,"Stalls 0");
    }
    // Text only: 4 times a second; with the graph: 20 times a second.
    if(shown_mode==mode&&now_ms-last_draw<(mode==2?50u:250u))return;
    shown_mode=mode;last_draw=now_ms;
    const double s=std::clamp(window_h.load()/1080.0,0.5,3.0);
    const int k=(panel_drawn+1)%3;Image&im=panels[k];im.w=(int)(640*s);im.h=(int)((mode==2?160:74)*s);im.px.assign((size_t)im.w*im.h,0xff081230u);
    fill(im,0,0,im.w,(int)(3*s),0xffe0a020u);
    text(im,REGULAR,line_a,14*s,14*s,20*s,0xffffffffu);
    text(im,REGULAR,line_b,14*s,46*s,14*s,stalls?0xffffb0a0u:0xffb8c4e0u);
    if(mode==2){
        const int gx=(int)(14*s),gy=(int)(76*s),gw=im.w-2*gx,gh=(int)(72*s),n=filled;
        fill(im,gx,gy,gx+gw,gy+gh,0xff040818u);
        const double bw=(double)gw/kGraph;
        for(int i=0;i<n;i++){const int j=(head-n+i+kGraph)%kGraph;double v=hist[j]/(3.0*budget);v=std::clamp(v,0.0,1.0);
            const uint32_t c=hist_flag[j]==2?0xffff4040u:hist_flag[j]==1?0xffffc040u:hist_flag[j]==3?0xff707070u:0xff50d060u;
            const int x0=gx+(int)((kGraph-n+i)*bw),x1=std::max(x0+1,gx+(int)((kGraph-n+i+1)*bw)-1);fill(im,x0,gy+gh-(int)(v*gh),x1,gy+gh,c);}
        fill(im,gx,gy+gh-gh/3-std::max(1,(int)s),gx+gw,gy+gh-gh/3,0xffd0d8f0u);   // the frame budget (a third of the height)
    }
    panel_drawn=k;panel_front.store(k);
}
}

extern "C" void rr_stall_set_mode(int m){mode=m<0||m>2?0:m;}
// The render thread (gpu_presentation.py swap hook): the panel at the window's top left.
extern "C" int rr_perf_overlay(int ww,int wh,const uint32_t**pixels,int*w,int*h,int*x,int*y,int*dw,int*dh){
    if(wh>0)window_h.store(wh);
    const int k=panel_front.load();if(k<0||ww<=0||wh<=0)return 0;const Image&im=panels[k];if(im.px.empty())return 0;
    *pixels=im.px.data();*w=im.w;*h=im.h;*x=*y=std::max(8,wh/90);*dw=im.w;*dh=im.h;return 1;
}
extern "C" int rr_stall_mode(void){return mode;}

extern "C" void rr_stall_tick(uint64_t now,uint64_t freq,uint64_t pacer,uint64_t queue_ns,uint64_t sync_ns,uint64_t busy_ns,
                              uint64_t underruns,double period_ms,int unpaced,unsigned long long frame){
    if(!freq)return;
    static int test_stall=-1;if(test_stall<0){const char*e=std::getenv("RR_TEST_STALL_MS");test_stall=e?std::atoi(e):0;if(test_stall<0||test_stall>2000)test_stall=0;}
    if(!prev_now){prev_now=now;prev_pacer=pacer;prev_queue=queue_ns;prev_sync=sync_ns;prev_busy=busy_ns;prev_under=underruns;return;}
    const double dt=(double)(now-prev_now)*1000.0/(double)freq,wait=(double)(pacer-prev_pacer)*1000.0/(double)freq;
    const double queue=(double)(queue_ns-prev_queue)*1e-6,sync=(double)(sync_ns-prev_sync)*1e-6,busy=(double)(busy_ns-prev_busy)*1e-6;
    const uint64_t under=underruns>=prev_under?underruns-prev_under:0;
    const double walk=(double)(g_rr_walk_ticks-prev_walk)*1000.0/(double)freq;prev_walk=g_rr_walk_ticks;
    prev_now=now;prev_pacer=pacer;prev_queue=queue_ns;prev_sync=sync_ns;prev_busy=busy_ns;prev_under=underruns;ticks++;
    const double budget=period_ms>1.0&&period_ms<100.0?period_ms:1000.0/60.0;
    char events[200];rare_events(events,sizeof events,4);
    const uint64_t now_ms=SDL_GetTicks();
    if(!sec_start)sec_start=min_start=log_window=now_ms;
    sec_frames++;sec_sum+=dt;sec_walk+=walk;if(dt>sec_worst)sec_worst=dt;
    if(now_ms-sec_start>=1000){shown_fps=(int)(sec_frames*1000.0/(double)(now_ms-sec_start)+0.5);shown_avg=sec_sum/sec_frames;shown_worst=sec_worst;shown_walk=sec_walk/sec_frames;
        sec_start=now_ms;sec_frames=0;sec_sum=sec_worst=sec_walk=0;}
    uint8_t flag=unpaced?3:0;
    // Long gaps (a host menu, the window dragged, the PC asleep) are pauses, not stalls.
    const bool stall=!unpaced&&ticks>kWarmup&&dt>std::max(budget*1.5,budget+4.0)&&dt<2000.0;
    if(!unpaced&&!stall&&dt>budget*1.15)flag=1;
    if(stall){
        flag=2;stalls++;min_stalls++;if(dt>min_worst)min_worst=dt;psx_mod_counter_add("rr.stall.count",1);
        double game=dt-wait-queue-sync;if(game<0)game=0;
        static const char*causes[]={"game work","waiting for graphics","graphics sync"};
        const double parts[3]={game,queue,sync};int c=0;for(int i=1;i<3;i++)if(parts[i]>parts[c])c=i;
        min_cause[c]++;last_cause=causes[c];last_stall_ms=dt;
        char text[512];
        std::snprintf(text,sizeof text,"rr-stall: frame %llu took %.1f ms (budget %.1f) %s: %s. game %.1f, graphics queue %.1f, graphics sync %.1f, render thread busy %.1f, pacer %.1f, draw list %.1f ms%s%s%s\n",
            frame,dt,budget,racing()?"in a race":"outside races",causes[c],game,queue,sync,busy,wait,walk,under?", audio ran dry":"",events[0]?"; rare events: ":"",events);
        log_line(now_ms,text);
    }
    if(now_ms-min_start>=60000){
        if(min_stalls){char text[256];std::snprintf(text,sizeof text,"rr-stall: last minute: %d stall(s), worst %.1f ms; game work %d, waiting for graphics %d, graphics sync %d\n",
            min_stalls,min_worst,min_cause[0],min_cause[1],min_cause[2]);std::fputs(text,stdout);std::fflush(stdout);}
        min_start=now_ms;min_stalls=0;min_worst=0;min_cause[0]=min_cause[1]=min_cause[2]=0;
    }
    push_graph(dt,budget,flag);
    show_text(now_ms,budget);
    // Test only (RR_TEST_STALL_MS): one game-side stall of that length every 300 frames.
    if(test_stall&&ticks%300==0)SDL_Delay((uint32_t)test_stall);
}
