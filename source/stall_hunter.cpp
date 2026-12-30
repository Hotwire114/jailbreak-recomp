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
#include "ram_range.h"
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
#include "showroom.h"
#include "render_thread.h"
#ifndef RR_PUBLIC_RELEASE   // the low-end lane's thread CPU clock
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <time.h>
#endif
#endif
#ifdef __ANDROID__
#include <EGL/egl.h>
#include <android/native_window.h>
#include <dlfcn.h>
#include <sys/resource.h>
#include <unistd.h>
#endif
#include "mod_plugins.h"
#include "hd_draw.h"

/* The debug server's forensic display ring (debug_server.c disp_ring_capture) is on by default
 * and copies the displayed picture and all of VRAM back from the GPU every frame. Each copy
 * waits for the GPU to finish: ~2 full stalls a frame, the phone lag on the Fold 6 (15 Dec) and
 * a cost on PCs too. Players don't need it; a developer can still set PSX_DISPLAY_RING=1.
 * The ring reads the variable on its first frame, after static initialisation. */
[[maybe_unused]] static const int rr_display_ring_default = [] {
    if (!std::getenv("PSX_DISPLAY_RING")) {
#ifdef _WIN32
        _putenv_s("PSX_DISPLAY_RING", "0");
#else
        setenv("PSX_DISPLAY_RING", "0", 0);
#endif
    }
    // The same for the small copy of every shown picture (present_image_ring.c; tests set it to 1).
    if (!std::getenv("PSX_PRESENT_IMAGE_RING")) {
#ifdef _WIN32
        _putenv_s("PSX_PRESENT_IMAGE_RING", "0");
#else
        setenv("PSX_PRESENT_IMAGE_RING", "0", 0);
#endif
    }
    return 0;
}();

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
    auto*r=memory_get_ram_ptr();if(!r)return false;uint32_t p;std::memcpy(&p,r+(0x8005B2F8&RR_RAM_MASK),4);
    if((p&0xffe00000u)!=0x80000000u)return false;uint32_t flag;std::memcpy(&flag,r+(p&RR_RAM_MASK),4);return flag==1||flag==3;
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
    const int k=(panel_drawn+1)%3;Image&im=panels[k];
    // Background, bar and the two text lines are rasterised only when the text, its colour, the
    // mode or the scale change (the text changes 4 times a second; the graph redraws 20 times a
    // second). The graph below is drawn over its own background, so the panel is pixel-identical.
    // Before (6 Dec 2026): about 1.7% of the emulation thread with the graph shown, in bursts.
    static Image text_cache;static char cache_key[256]={0};
    char key[256];std::snprintf(key,sizeof key,"%d|%a|%d|%s|%s",mode,s,stalls?1:0,line_a,line_b);
    if(std::strcmp(key,cache_key)!=0){
        Image&tc=text_cache;tc.w=(int)(640*s);tc.h=(int)((mode==2?160:74)*s);tc.px.assign((size_t)tc.w*tc.h,0xff081230u);
        fill(tc,0,0,tc.w,(int)(3*s),0xffe0a020u);
        text(tc,REGULAR,line_a,14*s,14*s,20*s,0xffffffffu);
        text(tc,REGULAR,line_b,14*s,46*s,14*s,stalls?0xffffb0a0u:0xffb8c4e0u);
        std::memcpy(cache_key,key,sizeof key);
    }
    im.w=text_cache.w;im.h=text_cache.h;im.px.assign(text_cache.px.begin(),text_cache.px.end());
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

#ifndef RR_PUBLIC_RELEASE
// ---- Low-end PC lane (private builds only; owner 6 Dec: "stable on a low end pc") ----
// RR_CPU_SLOW=x (e.g. 2.5) makes this PC behave like one whose CPU is x times slower:
// after each VBlank the emulation thread spins (x-1) times the game work it just did, and at
// each swap the render thread spins (x-1) times the CPU time it used since the last swap (thread
// CPU time: its waits on the GPU driver are not CPU work, and scaling its wall-clock busy time,
// as this did before 6 Dec, made a slow CPU look GPU-bound too). Spins are taken out of the
// next frame's measurement, so they never feed back. RR_CPU_SLOW=1 only measures.
// In races, once a second: "rr-lowend:" frames shown (60 = full speed), frames over 1.2 budgets,
// the worst frame, average / worst game work (spin included), waiting for graphics, graphics
// sync, render thread busy (spin included), the renderer's GPU time per frame (frame_perf ring:
// scene draws and present, GL timer queries), Player 1's position (actor *0x8005B3A0 +0x0C/+0x14)
// and "cpu work": the emulation thread's own CPU time per frame less the slow-PC spin (thread
// CPU clock: a lane that is descheduled or shares a core is not charged for it, so A/B runs
// side by side compare better than with the wall-clock game time). RR_LOWEND_ALL=1 reports
// outside races and in unpaced frames too (the attract demo plays the same every run: frame N
// matches frame N; with debug-port turbo there is no pacing, presentation or spin to subtract).
// RR_AB_DC=1 (speed tests): direct calls (direct_calls.py) switch on and off each reported second,
// "ab dc=" says which, so one run compares the two on the same scenes and the same machine load.
extern "C" int gl_renderer_perf_aggregate(int wide_filter,double out[18]);
extern "C" int g_rr_dc_on;
namespace {
double low_slow=-1,last_spin_ms=0,game_raw=0;
struct { uint64_t start=0;int frames=0,over=0;double worst=0,game=0,game_max=0,queue=0,sync=0,busy=0,cpu=0; } le;
double thread_cpu_ms();
double cpu_prev=-1;int lowend_all=-1,ab_dc=-1;
void spin_ms(double ms){if(ms<=0)return;if(ms>250)ms=250;const uint64_t f=SDL_GetPerformanceFrequency(),t=SDL_GetPerformanceCounter()+(uint64_t)(ms*1e-3*(double)f);while(SDL_GetPerformanceCounter()<t){}}
double slow_factor(){if(low_slow<0){const char*e=std::getenv("RR_CPU_SLOW");low_slow=e?std::atof(e):0;if(!(low_slow>=1&&low_slow<=8))low_slow=0;}return low_slow;}
void low_end_tick(double dt,double wait,double queue,double sync,double busy,double budget,int unpaced,unsigned long long frame,uint64_t now_ms){
    if(!slow_factor())return;
    double game=dt-wait-queue-sync;if(game<0)game=0;
    game_raw=std::max(0.0,game-last_spin_ms);
    const double cpu_now=thread_cpu_ms(),cpu=cpu_prev<0?0:std::max(0.0,cpu_now-cpu_prev-last_spin_ms);cpu_prev=cpu_now;
    if(lowend_all<0){const char*e=std::getenv("RR_LOWEND_ALL");lowend_all=e&&*e=='1';}
    if(!lowend_all&&(unpaced||!racing())){le.start=0;return;}   // RR_LOWEND_ALL: unpaced frames too (debug-port turbo)
    le.frames++;if(dt>budget*1.2)le.over++;if(dt>le.worst)le.worst=dt;le.game+=game;if(game>le.game_max)le.game_max=game;le.cpu+=cpu;
    le.queue+=queue;le.sync+=sync;le.busy+=busy;
    if(!le.start)le.start=now_ms;
    if(now_ms-le.start<1000)return;
    double g[18]={0};const int n=gl_renderer_perf_aggregate(-1,g);
    int32_t x=0,z=0;auto*r=memory_get_ram_ptr();uint32_t a;std::memcpy(&a,r+(0x8005B3A0&RR_RAM_MASK),4);
    if((a&0xffe00000u)==0x80000000u){std::memcpy(&x,r+((a+0x0C)&RR_RAM_MASK),4);std::memcpy(&z,r+((a+0x14)&RR_RAM_MASK),4);}
    const double k=1.0/le.frames;
    std::fprintf(stdout,"rr-lowend: frame %llu: %d frames, %d over budget, worst %.1f ms; cpu x%.1f: game avg %.1f max %.1f, waiting for graphics %.1f, sync %.1f, render busy %.1f ms; gpu scene %.2f max %.2f, present %.2f max %.2f ms (%d) prims %.0f; P1 at %d,%d; cpu work %.2f ms; draw list %.2f ms; ab dc=%d\n",
        frame,le.frames,le.over,le.worst,low_slow,le.game*k,le.game_max,le.queue*k,le.sync*k,le.busy*k,g[5],g[6],g[7],g[8],n,g[9],(int)x,(int)z,le.cpu*k,shown_walk,g_rr_dc_on);
    if(ab_dc<0){const char*e=std::getenv("RR_AB_DC");ab_dc=e&&*e=='1';}
    if(ab_dc)g_rr_dc_on=!g_rr_dc_on;
    std::fflush(stdout);
    le.start=now_ms;le.frames=le.over=0;le.worst=le.game=le.game_max=le.queue=le.sync=le.busy=le.cpu=0;
}
// The game thread presents some pictures itself (rt_slow_spin then runs on it): the two spins fed each other, 250 ms a frame (28 Dec).
thread_local bool game_thread=false;
void low_end_spin(int unpaced){
    game_thread=true;
    if(!slow_factor()||low_slow<=1.0||unpaced){last_spin_ms=0;return;}
    const double ms=(low_slow-1.0)*game_raw;last_spin_ms=std::min(ms,250.0);spin_ms(last_spin_ms);
}
double thread_cpu_ms(){   // this thread's CPU time (user + kernel)
#ifdef _WIN32
    FILETIME c,e,k,u;if(!GetThreadTimes(GetCurrentThread(),&c,&e,&k,&u))return 0;   // 100 ns units, ~15.6 ms ticks
    return (double)((((uint64_t)k.dwHighDateTime<<32)|k.dwLowDateTime)+(((uint64_t)u.dwHighDateTime<<32)|u.dwLowDateTime))*1e-4;
#else
    timespec ts;clock_gettime(CLOCK_THREAD_CPUTIME_ID,&ts);return (double)ts.tv_sec*1e3+(double)ts.tv_nsec*1e-6;
#endif
}
// Render thread, at each swap: (x-1) times its CPU time since the last swap, less the last spin
// (subtracted, not re-read, so a coarse thread clock cannot feed the spin back into itself).
void rt_slow_spin(){
    if(game_thread)return;
    static double prev=-1,spun=0;
    if(!slow_factor()||low_slow<=1.0){prev=-1;return;}
    const double now=thread_cpu_ms();
    if(prev>=0){const double work=std::max(0.0,now-prev-spun);spun=std::min((low_slow-1.0)*work,250.0);spin_ms(spun);}
    prev=now;
}
}
#endif

extern "C" void rr_stall_set_mode(int m){mode=m<0||m>2?0:m;}
#ifdef __ANDROID__
static void phone_render_thread();
#endif
// The render thread (gpu_presentation.py swap hook): the panel at the window's top left.
extern "C" int rr_perf_overlay(int ww,int wh,const uint32_t**pixels,int*w,int*h,int*x,int*y,int*dw,int*dh){
#ifndef RR_PUBLIC_RELEASE
    rt_slow_spin();
#endif
#ifdef __ANDROID__
    phone_render_thread();
#endif
    if(wh>0)window_h.store(wh);
    const int k=panel_front.load();if(k<0||ww<=0||wh<=0)return 0;
    const Image&im=panels[k];if(im.px.empty())return 0;
    *pixels=im.px.data();*w=im.w;*h=im.h;*x=*y=std::max(8,wh/90);*dw=im.w;*dh=im.h;return 1;
}
extern "C" int rr_stall_mode(void){return mode;}

#ifdef __ANDROID__
// Phones (PROGRESS-android.md, 19 Dec): a steady frame rate instead of a high one that comes and goes.
// 1. The two threads that make a frame run at display priority, and Android is told each frame how long they
//    had and took (performance hints, Android 13+), so it keeps them on fast enough cores.
// 2. The screen is asked for a refresh rate that matches the game's (Android 11+).
// 3. The guard: the game runs one frame per shown frame, so a phone too slow for the chosen rate plays in slow
//    motion. It looks at 4 s at a time, after 3 s of racing. Over a third of the frames late, or over 15% twice
//    running, steps one setting down and keeps it (Options > Display puts it back): the resolution while the
//    graphics are what's late (down to 720p), else the frame rate (120 -> 60 -> Original).
extern "C" int rr_phone_rate_step_down(void);         // pc_services.cpp
extern "C" int rr_phone_correction_off(void);      // pc_services.cpp
extern "C" int rr_phone_resolution_step_down(void);   // pc_services.cpp: the new step, -1 = already low
static std::atomic<int> phone_render_tid{0},phone_hz{60};
struct PhoneHints {
    void*manager=nullptr;void*session=nullptr;int tid=0;int64_t target=0;bool tried=false;
    int(*update)(void*,int64_t)=nullptr;int(*report)(void*,int64_t)=nullptr;void*(*create)(void*,const int32_t*,size_t,int64_t)=nullptr;void(*close)(void*)=nullptr;
};
static void phone_frame_hint(double dt,double pacer_wait,double budget,int unpaced){
    static PhoneHints h;static int self=0;
    const int tid=phone_render_tid.load();if(!tid)return;
    if(!self){self=(int)gettid();setpriority(PRIO_PROCESS,self,-8);}
    const int64_t target=(int64_t)(budget*1e6);
    if(!h.tried){h.tried=true;
        if(void*lib=dlopen("libandroid.so",RTLD_NOW)){
            auto get=(void*(*)(void))dlsym(lib,"APerformanceHint_getManager");
            h.create=(void*(*)(void*,const int32_t*,size_t,int64_t))dlsym(lib,"APerformanceHint_createSession");
            h.update=(int(*)(void*,int64_t))dlsym(lib,"APerformanceHint_updateTargetWorkDuration");
            h.report=(int(*)(void*,int64_t))dlsym(lib,"APerformanceHint_reportActualWorkDuration");
            h.close=(void(*)(void*))dlsym(lib,"APerformanceHint_closeSession");
            if(get&&h.create&&h.update&&h.report&&h.close)h.manager=get();
        }
    }
    if(!h.manager)return;
    if(h.tid!=tid){if(h.session)h.close(h.session);const int32_t ids[2]={self,tid};h.session=h.create(h.manager,ids,2,target);h.tid=tid;h.target=target;
        std::printf("rr-phone: performance hints %s, %.1f ms a frame\n",h.session?"on":"refused",budget);std::fflush(stdout);}
    if(!h.session)return;
    if(h.target!=target&&!h.update(h.session,target))h.target=target;
    const double work=dt-pacer_wait;
    if(!unpaced&&work>0.1&&work<500.0)h.report(h.session,(int64_t)(work*1e6));
}
// The render thread, just before each swap: its EGL surface keeps the window alive here.
static void phone_render_thread(){
    static thread_local bool first=true;static EGLSurface done=EGL_NO_SURFACE;static int done_hz=0;
    static int(*set_rate)(ANativeWindow*,float,int8_t)=nullptr;
    if(first){first=false;const int tid=(int)gettid();setpriority(PRIO_PROCESS,tid,-8);phone_render_tid.store(tid);
        if(void*lib=dlopen("libandroid.so",RTLD_NOW))set_rate=(int(*)(ANativeWindow*,float,int8_t))dlsym(lib,"ANativeWindow_setFrameRate");}
    const int hz=phone_hz.load();const EGLSurface now=eglGetCurrentSurface(EGL_DRAW);
    if(!set_rate||now==EGL_NO_SURFACE||(now==done&&hz==done_hz))return;
    int n=0;SDL_Window**all=SDL_GetWindows(&n);
    if(all&&n>0)if(auto*w=(ANativeWindow*)SDL_GetPointerProperty(SDL_GetWindowProperties(all[0]),SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER,nullptr)){
        const int r=set_rate(w,(float)hz,1);   // 1 = fixed source: the rate the picture is made at
        std::printf("rr-phone: asked the screen for %d Hz (%s)\n",hz,r?"refused":"ok");std::fflush(stdout);}
    SDL_free(all);done=now;done_hz=hz;
}
static void phone_rate_guard(double dt,double budget,double graphics,int unpaced,uint64_t now_ms){
    static uint64_t race_since=0,win_start=0;static int frames=0,late=0,strikes=0;static double over=0,waited=0;
    phone_hz.store(budget>12.0?60:120);
    auto clear=[&](uint64_t from){win_start=from;frames=late=0;over=waited=0;};
    if(unpaced||!racing()){race_since=0;strikes=0;return;}
    if(!race_since){race_since=now_ms;clear(now_ms+3000);return;}
    if(now_ms<win_start)return;
    frames++;if(dt>budget*1.2){late++;over+=dt-budget;waited+=graphics;}
    if(now_ms-win_start<4000)return;
    strikes=frames>=20&&late*100>frames*15?strikes+1:0;
    if(frames>=20&&(late*3>frames||strikes>=2)){
        strikes=0;int to=-1;
        if(waited*2>over&&(to=rr_phone_resolution_step_down())>=0)
            std::printf("rr-phone: %d of %d race frames over %.1f ms, the graphics late; resolution lowered to step %d\n",late,frames,budget,to);
        else if(waited*2<=over&&rr_phone_correction_off())
            std::printf("rr-phone: %d of %d race frames over %.1f ms, the game late; Precise vertices off\n",late,frames,budget);
        else if((to=rr_phone_rate_step_down())>=0)
            std::printf("rr-phone: %d of %d race frames over %.1f ms; frame rate lowered to %s\n",late,frames,budget,to==2?"120 FPS":to==1?"60 FPS":"Original");
        std::fflush(stdout);clear(now_ms+1000);return;   // a second to settle
    }
    clear(now_ms);
}
#endif
// Full rider and bike models at every distance (pc_services.cpp lod_percent) cost about 4 ms a frame on a desktop. When
// the game's own work keeps more than a tenth of two seconds' frames late, that race goes on with the setting's distance.
static bool models_late=false;
extern "C" int rr_full_models_late(void){return models_late;}
static void models_guard(double dt,double budget,double game,int unpaced,uint64_t now_ms){
    static uint64_t from=0;static int frames=0,late=0;
    if(!racing()){models_late=false;from=0;return;}
    if(unpaced||models_late)return;
    if(!from){from=now_ms+3000;frames=late=0;return;}   // the start of a race loads
    if(now_ms<from)return;
    frames++;if(dt>budget*1.2&&dt<500.0&&game>budget*0.9)late++;
    if(now_ms-from<2000)return;
    if(frames>=20&&late*10>frames){models_late=true;psx_mod_counter_add("rr.lod.late",1);
        std::printf("rr-lod: %d of %d race frames late; full models at the setting's own distance for this race\n",late,frames);std::fflush(stdout);}
    from=now_ms;frames=late=0;
}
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
        RtAcquireEvent why{},ev[8];   // the longest wait of this frame
        if(sync>0.5){double left=sync;const int n=rt_acquire_events(ev,8);for(int i=0;i<n&&left>0.05;i++){left-=ev[i].wait_ns*1e-6;if(ev[i].wait_ns>why.wait_ns)why=ev[i];}}
        std::snprintf(text,sizeof text,"rr-stall: frame %llu took %.1f ms (budget %.1f) %s: %s%s%s. game %.1f, graphics queue %.1f, graphics sync %.1f, render thread busy %.1f, pacer %.1f, draw list %.1f ms%s%s%s\n",
            frame,dt,budget,racing()?"in a race":"outside races",causes[c],why.reason?", ":"",why.reason?why.reason:"",game,queue,sync,busy,wait,walk,under?", audio ran dry":"",events[0]?"; rare events: ":"",events);
        log_line(now_ms,text);
    }
    if(now_ms-min_start>=60000){
        if(min_stalls){char text[256];std::snprintf(text,sizeof text,"rr-stall: last minute: %d stall(s), worst %.1f ms; game work %d, waiting for graphics %d, graphics sync %d\n",
            min_stalls,min_worst,min_cause[0],min_cause[1],min_cause[2]);std::fputs(text,stdout);std::fflush(stdout);}
        min_start=now_ms;min_stalls=0;min_worst=0;min_cause[0]=min_cause[1]=min_cause[2]=0;
    }
#ifndef RR_PUBLIC_RELEASE
    low_end_tick(dt,wait,queue,sync,busy,budget,unpaced,frame,now_ms);
#endif
    models_guard(dt,budget,std::max(0.0,dt-wait-queue-sync),unpaced,now_ms);
    push_graph(dt,budget,flag);
    show_text(now_ms,budget);
#ifdef __ANDROID__
    phone_frame_hint(dt,wait,budget,unpaced);
    phone_rate_guard(dt,budget,queue+sync,unpaced,now_ms);
#endif
    // Test only (RR_TEST_STALL_MS): one game-side stall of that length every 300 frames.
    if(test_stall&&ticks%300==0)SDL_Delay((uint32_t)test_stall);
#ifndef RR_PUBLIC_RELEASE
    low_end_spin(unpaced);
#endif
}

// RR_PATH_TRACE=<file> (tests): Player 1's rider, his bike block and the camera, whole, once a VBlank while racing.
extern "C" uint8_t* memory_get_ram_ptr(void);
extern "C" void rr_path_trace(void){
    static FILE*f=nullptr;static bool asked=false;if(!asked){asked=true;if(const char*e=std::getenv("RR_PATH_TRACE"))f=std::fopen(e,"wb");}
    if(!f)return;auto*r=memory_get_ram_ptr();if(!r)return;
    auto w=[&](uint32_t a){uint32_t v;std::memcpy(&v,r+(a&0x1ffffc),4);return v;};
    const uint32_t cfg=w(0x8005B2F8);if((cfg>>21)!=(0x80000000u>>21)||r[cfg&RR_RAM_MASK]!=1)return;
    const uint32_t a=w(0x8005B3A0),v=w(a+0x354);if((a>>21)!=(0x80000000u>>21)||(v>>21)!=(0x80000000u>>21))return;
    const uint32_t head[4]={w(0x8005B46C),w(cfg+0xC),w(0x8005B470),(uint32_t)(SDL_GetTicksNS()/1000)};
    std::fwrite(head,4,4,f);std::fwrite(r+(a&RR_RAM_MASK),1,0x448,f);std::fwrite(r+(v&RR_RAM_MASK),1,0x260,f);std::fwrite(r+0xCD898,1,0x46C,f);std::fwrite(r+(w(0x8005AEC0)&RR_RAM_MASK),1,0x80,f);
}
