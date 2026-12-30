/* Built-in PC graphics, local achievements and optional presence.
 * LGPL-2.1-or-later. No original game code or assets. */
#include "ram_range.h"
#include "thrash_field.h"
#include "pc_services.h"
#include "cpu_state.h"
struct CPUState;extern "C" CPUState* debug_cpu_ptr;
extern "C" int psx_ram_8mb_active(void);
extern "C" int psx_netplay_active(void);
#include "model_detail.h"
#include "gfx_options.h"
#include "discord_presence.h"
#include "custom_music.h"
#include "taunt_voices.h"
#include "mod_assets.h"
#include "rider_enhancements.h"
#include "native_ui.h"
#include "cheat_codes.h"
#include "mod_plugins.h"
#include "gpu_gl_renderer.h"
#include "gpu_render.h"
#include "gpu.h"
#include "pgxp.h"
#include "achievements.h"
#include "recomp_launcher.h"
#include "memcard.h"
#include "game_icon.h"
#include "netplay_session.h"
#include "showroom.h"
#include "solo_modes.h"
#include "quick_resume.h"
#include <algorithm>
#include <SDL3/SDL.h>
#include <windows.h>
// A char string in a wide format: "%hs" on Windows; glibc takes "%s" (ISO C).
#ifdef _WIN32
// Laptops with two GPUs (NVIDIA Optimus, AMD switchable graphics) run a program on the built-in
// graphics unless it asks for the fast one; the drivers look for these two exports in the exe.
// Without them an RTX laptop could draw the game on its integrated chip (a player, 2 Dec: an RTX 3070
// laptop falling to the 20s on the docks).
extern "C" {
__declspec(dllexport) unsigned long NvOptimusEnablement=1;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance=1;
}
#define RR_WFMT_CHARS L"%hs"
#else
#define RR_WFMT_CHARS L"%s"
#endif
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
extern "C" uint8_t*memory_get_ram_ptr(void);
extern "C" void rr_stall_set_mode(int mode);   // stall_hunter.cpp
#include <cwchar>
#include <ctime>
extern "C" void gte_geometry_correction_set(int);
extern "C" int psx_debug_display_aspect(int,int,int);
extern "C" void psx_ws_set_native_wide(int);
extern "C" void gpu_texture_correction_set(int);
extern "C" void rr_fast_set_mode(int);
extern "C" void rr_fps120_set(int);
extern "C" void gr_set_texture_filter(int);
extern "C" void gl_renderer_rr_post_set(int,int,int,int);   // gpu_presentation.py post_effects
extern "C" void gl_renderer_rr_post_time(int);
extern "C" void rr_hdr_set(int);   // hdr_output.cpp
extern "C" void gl_renderer_rr_shadow_set(int);   // gpu_presentation.py shadow_smoothing
extern "C" void rr_sky_hd_set(int);   // native_ui.cpp: the new sky paintings
// Launcher Display > Movies: Widescreen ([display] fmv_wide). Read once, on the
// first call, from the render thread's movie present (gpu_presentation.py);
// a function-local static is initialised thread-safely.
extern "C" int rr_fmv_wide(void){
    static const int on=[]{wchar_t path[32768],ini[32768];DWORD n=GetModuleFileNameW(nullptr,path,32768);if(!n||n>=32768)return 0;
        auto*slash=std::wcsrchr(path,L'\\');if(!slash)return 0;std::wcscpy(slash+1,L"..\\launcher.ini");GetFullPathNameW(path,32768,ini,nullptr);
        return GetPrivateProfileIntW(L"display",L"fmv_wide",0,ini)!=0?1:0;}();
    return on;
}
// Texture correction Full: the generated game code's PGXP value-tracking hooks
// test this before each call (fast_timing.py PGXP_GATED). Off and On leave it 0.
extern "C" int g_rr_pgxp_full=0;
// Full needs the split vertex-path copies (RR_PGXP_SPLIT build); otherwise Off and
// On only, and a saved Full reads as On.
#ifdef RR_PGXP_SPLIT
static constexpr int tc_steps=rr_tc_steps;
#else
static constexpr int tc_steps=2;
#endif
namespace rrpc{bool gameplay_active();}   // gameplay_editor.cpp
namespace {
rrpc::GraphicsOptions options; bool loaded,applied,dirty; wchar_t settings[32768],achievements[32768];char app_id[24];
// Achievements (achievements.h): race_ms counts the first 5 minutes (Road
// regular), total_ms all active race time; finishes, wins and modes as saved.
uint64_t last_tick,last_flush,race_ms,total_ms,unlock[RR_ACH_COUNT];int finishes,wins,modes;
bool write_int(const wchar_t*section,const wchar_t*key,int value,const wchar_t*path){wchar_t text[32];std::swprintf(text,32,L"%d",value);return WritePrivateProfileStringW(section,key,text,path)!=0;}
void flush(){
    if(!loaded||!dirty)return;bool ok=write_int(L"progress",L"active_race_ms",(int)race_ms,achievements);
    ok=write_int(L"progress",L"race_seconds",(int)(total_ms/1000),achievements)&&ok;ok=write_int(L"progress",L"finishes",finishes,achievements)&&ok;
    ok=write_int(L"progress",L"wins",wins,achievements)&&ok;ok=write_int(L"progress",L"modes",modes,achievements)&&ok;
    for(int i=0;i<RR_ACH_COUNT;i++){wchar_t key[16],value[32];std::swprintf(key,16,L"unlock%d",i);std::swprintf(value,32,L"%llu",(unsigned long long)unlock[i]);ok=WritePrivateProfileStringW(L"achievements",key,value,achievements)&&ok;}
    WritePrivateProfileStringW(nullptr,nullptr,nullptr,achievements);if(ok)dirty=false;
}
void career_last();
void shutdown(){career_last();flush();rrpc::presence_stop();rrpc::rl_stop();}
// RecompLauncher (recomp_launcher.cpp): what it was told this run, 1 as earned before, 2 as earned now.
uint8_t told[RR_ACH_COUNT];
void tell(int id,bool now){if(told[id]>=(now?2:1))return;told[id]=now?2:1;rrpc::rl_event(rr_achievements[id].event,!now);}
void load(){
    if(loaded)return;wchar_t path[32768];DWORD n=GetModuleFileNameW(nullptr,path,32768);if(!n||n>=32768)return;
    auto*slash=std::wcsrchr(path,L'\\');if(!slash)return;std::wcscpy(slash+1,L"..\\launcher.ini");GetFullPathNameW(path,32768,settings,nullptr);
    std::wcscpy(slash+1,L"..\\achievements.ini");GetFullPathNameW(path,32768,achievements,nullptr);
    options.resolution=GetPrivateProfileIntW(L"display",L"resolution",1,settings);if(options.resolution<0||options.resolution>4)options.resolution=1;
    options.aspect=GetPrivateProfileIntW(L"display",L"aspect",0,settings);if(options.aspect<0||options.aspect>2)options.aspect=0;
    options.filter=GetPrivateProfileIntW(L"display",L"filter",0,settings);if(options.filter<0||options.filter>=rr_filter_steps)options.filter=0;   // Sharp, Smooth, xBR
    options.fullscreen=GetPrivateProfileIntW(L"display",L"fullscreen",0,settings)!=0;
    options.discord=GetPrivateProfileIntW(L"discord",L"enabled",0,settings)!=0;
    options.performance=GetPrivateProfileIntW(L"system",L"performance",0,settings);if(options.performance<0||options.performance>2)options.performance=0;
    rr_stall_set_mode(options.performance);
    // Native 60 FPS races (real frames from the game, not interpolation). New key:
    // the old smooth_motion setting meant frame generation and defaulted Off.
    // 0 Original, 1 60 FPS, 2 120 FPS (older builds read 2 as 60).
    options.motion=GetPrivateProfileIntW(L"display",L"native_60fps",1,settings);if(options.motion<0||options.motion>2)options.motion=1;
    options.detail=GetPrivateProfileIntW(L"display",L"model_detail",0,settings);if(options.detail<0||options.detail>=rr_detail_steps)options.detail=0;
    // Renderer options (gfx_options.h); out-of-range values mean the original.
    auto step=[](const wchar_t*key,int steps){int v=GetPrivateProfileIntW(L"display",key,0,settings);return v>=0&&v<steps?v:0;};
    options.texture_correction=rr_tc_load(step(L"texture_correction",rr_tc_steps));if(options.texture_correction>=tc_steps)options.texture_correction=0;   // Precise vertices: 0 Off, 2 On (Full); the old On (1) reads as Off
    options.aa=step(L"antialiasing",rr_aa_steps);options.scanlines=step(L"scanlines",rr_scanline_steps);options.draw=step(L"draw_distance",rr_draw_steps);
    for(int e=0;e<rr_post_effects;e++){wchar_t key[16];std::swprintf(key,16,RR_WFMT_CHARS,rr_post_key(e));options.post[e]=step(key,rr_post_steps);}
    options.shadow=step(L"shadow",rr_shadow_steps);options.hdr=step(L"hdr",rr_hdr_steps);
    rr_sky_hd_set(GetPrivateProfileIntW(L"display",L"new_skies",1,settings)!=0);   // [display] new_skies=0: the game's own clouds (no menu row yet)
    // Online: the host's settings that change game state (netplay_session.cpp);
    // texture correction (GTE geometry correction) off on both PCs.
    if(rrpc::netplay()){if(const auto*s=rrpc::net_session()){if(s->motion>=0)options.motion=s->motion;if(s->aspect>=0)options.aspect=s->aspect;if(s->draw>=0&&s->draw<rr_draw_steps)options.draw=s->draw;}
        if(options.motion==2)options.motion=1;options.texture_correction=0;}
    wchar_t id[64];GetPrivateProfileStringW(L"discord",L"application_id",L"",id,64,settings);
    size_t len=std::wcslen(id);bool valid=len>=17&&len<=20;for(size_t i=0;i<len;i++)if(id[i]<L'0'||id[i]>L'9')valid=false;
    if(valid)for(size_t i=0;i<len;i++)app_id[i]=(char)id[i];
    race_ms=GetPrivateProfileIntW(L"progress",L"active_race_ms",0,achievements);if(race_ms>300000)race_ms=300000;
    total_ms=(uint64_t)(unsigned)GetPrivateProfileIntW(L"progress",L"race_seconds",0,achievements)*1000;if(total_ms<race_ms)total_ms=race_ms;
    finishes=GetPrivateProfileIntW(L"progress",L"finishes",0,achievements);wins=GetPrivateProfileIntW(L"progress",L"wins",0,achievements);
    modes=GetPrivateProfileIntW(L"progress",L"modes",0,achievements);
    for(int i=0;i<RR_ACH_COUNT;i++){wchar_t key[16],value[32];std::swprintf(key,16,L"unlock%d",i);GetPrivateProfileStringW(L"achievements",key,L"0",value,32,achievements);unlock[i]=std::wcstoull(value,nullptr,10);}
    loaded=true;std::atexit(shutdown);
}
SDL_Window*window(){int count=0;auto**windows=SDL_GetWindows(&count);auto*w=count==1?windows[0]:nullptr;SDL_free(windows);return w;}
// The project icon on the game window (title bar, taskbar, Alt+Tab) instead of
// the default one: big and small images from game_icon.h, sized for the DPI.
#ifndef _WIN32
// Linux: the desktop entry gives the icon (SDL needs a decoded image; game_icon.h holds PNG data).
void set_window_icon(SDL_Window*){}
#else
void set_window_icon(SDL_Window*w){
    HWND h=w?(HWND)SDL_GetPointerProperty(SDL_GetWindowProperties(w),SDL_PROP_WINDOW_WIN32_HWND_POINTER,nullptr):nullptr;if(!h)return;
    // The smallest image at least `want` pixels wide, else the largest.
    auto make=[](int want)->HICON{const rr_icon::Image*best=nullptr;
        for(const auto&i:rr_icon::images)if(i.size>=want&&(!best||i.size<best->size))best=&i;
        if(!best)for(const auto&i:rr_icon::images)if(!best||i.size>best->size)best=&i;
        return best?CreateIconFromResourceEx((PBYTE)best->data,(DWORD)best->bytes,TRUE,0x00030000,want,want,LR_DEFAULTCOLOR):nullptr;};
    HICON big=make(GetSystemMetrics(SM_CXICON)),small=make(GetSystemMetrics(SM_CXSMICON));
    if(big)SendMessageW(h,WM_SETICON,ICON_BIG,(LPARAM)big);if(small)SendMessageW(h,WM_SETICON,ICON_SMALL,(LPARAM)small);
    if(big||small)psx_mod_counter_add("rr.window.icon",1);
}
#endif
bool apply_aspect(int aspect){const int nums[]={4,16,21},dens[]={3,9,9};psx_ws_set_native_wide(0);gpu_ws_set_nw_hud_corners(0);gpu_ws_set_full_2d(1);gpu_ws_set_nw_backdrop(0);if(!psx_debug_display_aspect(nums[aspect],dens[aspect],0))return false;if(auto*w=window()){int width,height;SDL_GetWindowSize(w,&width,&height);if(!options.fullscreen)SDL_SetWindowSize(w,width,width*dens[aspect]/nums[aspect]);}return true;}
// Nothing unlocks while a cheat is on (cheats_runtime.h) or a Gameplay value of
// the F2 editor is not 100% (gameplay_editor.cpp).
// Earned again, one from a single feat is told to RecompLauncher once a run as earned now (one it knew only as earned before can
// so become Ranked). now: false for what was found done already: totals and saved careers.
void award(int id,bool now=true){
    if(id<0||id>=RR_ACH_COUNT||(unlock[id]&&(!now||told[id]==2))||rrpc::cheats_active()||rrpc::gameplay_active())return;
    tell(id,now);if(unlock[id])return;
    unlock[id]=(uint64_t)std::time(nullptr);dirty=true;flush();psx_mod_counter_add("rr.achievement.unlocked",1);}
// A total: told as earned now only when it is reached now.
void award_total(int id,bool now){if(!unlock[id])award(id,now);}
void award_counts(bool now){
    if(finishes>=1)award_total(RR_A_FINISH1,now);if(finishes>=10)award_total(RR_A_FINISH10,now);if(finishes>=50)award_total(RR_A_FINISH50,now);
    if(wins>=1)award_total(RR_A_WIN1,now);if(wins>=3)award_total(RR_A_WIN3,now);if(wins>=10)award_total(RR_A_WIN10,now);
    if(rr_mode_count(modes)>=4)award_total(RR_A_ALL_MODES,now);
}
// Race results. The race flag *(0x8005B2F8) is 1 while racing and 6 on the
// results screen; a finish is a results screen after racing. Mode (0x800D5D38
// +4: bit 0x20 Jail Break, else 1 Five-O, 4 Time Trial, 8 / 24 Side Car, 16
// Skull-to-Skull, 17 Cops & Robbers), human players (+0x30) and Player 1's
// place (Player 1's race record, actor *0x8005B3A0 +0x43C, +0x27: his place,
// 0-based, while under 248) are the last values seen while racing; the place
// stops at the line (record +0x28, the finish time, set): after it the riders
// still racing ride past the coasting bike (owner, 23 Nov: a Championship round
// read 12th; the old read, 0x800D5C47, was another rider's record).
// Race feats (owner, 3 Dec 2026), checked every frame while racing (flag 1), Player 1 = rider
// *0x8005B3A0 (actor), its bike +0x354, its record +0x43C (solo_modes.cpp has the same reads):
//  * a KO: the game's takedown count 0x800D81F1 goes up;
//  * a steal: a new bit in the record's carried weapons +0x2C (one bit per weapon 0-8), after
//    the race's first 2 s (the race fills the record as it starts); all nine = The Collector.
//    Not in Wanted (its rewards give weapons);
//  * attacking: Player 1 (actor or bike) as the attacker in a new entry of the game's hit table
//    0x800CD548 (4 x {attacker, victim, clock}; every hit is noted there for the knock-off count);
//  * falling off: Player 1's bike state +0x25C reaching 3 (down) before 600 ticks of the race
//    clock (cfg +0x10, 60 a second);
//  * the race's rank: the frontend rank 0x800D80DC (0/2/4: Grunt, Lieutenant, Captain).
// Nice Guys Finish First is decided with the result (race_results).
bool feat_attacked;int feat_rank;
extern "C" int psx_netplay_local_slot(void);
void race_feats(){
    auto*r=memory_get_ram_ptr();
    auto ok=[](uint32_t a,uint32_t n){return a>=0x80000000u&&a<RR_RAM_TOP&&(a&RR_RAM_MASK)+n<=RR_RAM_SIZE-0x1000u;};
    auto w32=[&](uint32_t a){uint32_t v;std::memcpy(&v,r+(a&RR_RAM_MASK),4);return v;};
    static bool on;static uint8_t kos;static uint16_t weapons;static uint32_t hits[12];
    const uint32_t cfg=w32(0x8005B2F8);if(!ok(cfg,0x44)||(rrpc::netplay()&&psx_netplay_local_slot()!=0)){on=false;return;}   // online the first rider is the host
    if(r[cfg&RR_RAM_MASK]!=1){on=false;return;}
    const uint32_t p1=w32(0x8005B3A0);if(!ok(p1,0x448))return;
    const uint32_t bike=w32(p1+0x354),rec=w32(p1+0x43C),clock=w32(cfg+0x10);
    const bool wanted=rrpc::wanted_police();
    uint16_t carried=ok(rec,0x30)?(uint16_t)(r[(rec+0x2C)&RR_RAM_MASK]|r[(rec+0x2D)&RR_RAM_MASK]<<8)&0x1FF:0;
    static uint32_t last;const bool fresh=clock<last||clock<60;last=clock;
    if(!on){static int loads;const bool slot=loads!=rrpc::quick_loads();loads=rrpc::quick_loads();   // from quick resume: what he did before is not known, so not without an attack
        on=true;if(slot&&clock>=60)feat_attacked=true;else if(fresh)feat_attacked=false;feat_rank=r[0x0D80DC];kos=r[0x0D81F1];weapons=carried;
        std::memcpy(hits,r+(0x800CD548&RR_RAM_MASK),sizeof hits);return;}
    {const uint8_t ko=r[0x0D81F1],d=(uint8_t)(ko-kos);kos=ko;if(d>0&&d<8)award(RR_A_FIRST_KO);}
    if(ok(rec,0x30)){
        if(clock>=120&&!wanted&&(carried&~weapons))award(RR_A_STEAL);
        if(clock>=120&&!wanted&&carried==0x1FF)award(RR_A_COLLECTOR);
        weapons=carried;}
    {uint32_t now_[12];std::memcpy(now_,r+(0x800CD548&RR_RAM_MASK),sizeof now_);
     for(int e=0;e<4;e++){const uint32_t*n=now_+3*e,*o=hits+3*e;
         if((n[0]!=o[0]||n[1]!=o[1]||n[2]!=o[2])&&(n[0]==p1||(bike&&n[0]==bike))){feat_attacked=true;psx_mod_counter_add("rr.achievement.attack_seen",1);}}
     std::memcpy(hits,now_,sizeof hits);}
    if(ok(bike,0x260)&&w32(bike+0x25C)==3&&clock<600)award(RR_A_FLYING_START);
}
void race_results(){
    auto*r=memory_get_ram_ptr();uint32_t p;std::memcpy(&p,r+(0x8005B2F8&RR_RAM_MASK),4);if((p&0xffe00000)!=0x80000000)return;
    static bool raced;static int mode,players,place;static uint32_t mine;const int flag=r[p&RR_RAM_MASK];   // mine: his race record, Player 1's unless he joined online
    if(flag==1){if(!raced){place=0;mine=0x800D5758;}raced=true;mode=r[0x0D5D3C];players=r[0x0D5D68];
        uint32_t base,rec,crossed;std::memcpy(&base,r+(0x8005B3A0&RR_RAM_MASK),4);
        if(rrpc::netplay()){const int s=psx_netplay_local_slot();if(s>0)base+=0x448u*(uint32_t)(s<2?s:2+2*(s-2));}
        if(base>=0x80000000u&&base<RR_RAM_TOP-0x1000u){std::memcpy(&rec,r+((base+0x43C)&RR_RAM_MASK),4);
            if(rec>=0x80000000u&&rec<RR_RAM_TOP-0x1000u){std::memcpy(&crossed,r+((rec+0x28)&RR_RAM_MASK),4);
                const int pl=r[(rec+0x27)&RR_RAM_MASK];if(!crossed&&pl<248)place=pl;if(rrpc::netplay())mine=rec;}}
        return;}
    if(flag!=6||!raced)return;raced=false;
    // Player 1's race record (0x800D5758) +0x27: 0xFF wrecked, 0xFE busted
    // (race_end.py); those results screens are not a finish.
    const int status=r[(mine+0x27)&RR_RAM_MASK];if(status==0xFF||status==0xFE){psx_mod_counter_add("rr.achievement.out",1);return;}
    if(rrpc::cheats_active()||rrpc::gameplay_active())return;
    const int m=mode&~2,bit=mode&0x20?RR_MODE_JAILBREAK:m==1?RR_MODE_FIVEO:m==4?RR_MODE_TRIAL:m==8||m==24?RR_MODE_SIDECAR:m==16?RR_MODE_SKULL:m==17?RR_MODE_COPS:0;
    finishes++;modes|=bit;dirty=true;psx_mod_counter_add("rr.achievement.finish",1);award(RR_A_FINISH1);
    if(players==1&&bit!=RR_MODE_TRIAL&&place<=2){award(RR_A_PODIUM);if(place==0){wins++;psx_mod_counter_add("rr.achievement.win",1);award(RR_A_WIN1);}}
    if(players==1&&bit==RR_MODE_JAILBREAK&&place==0&&feat_rank>=4&&!feat_attacked)award(RR_A_NICE_GUYS);
    if(bit==RR_MODE_JAILBREAK)award(RR_A_JAILBREAK);if(bit==RR_MODE_FIVEO)award(RR_A_FIVEO);if(bit==RR_MODE_SIDECAR)award(RR_A_SIDECAR);
    if(bit==RR_MODE_TRIAL)award(RR_A_TRIAL);if(bit==RR_MODE_SKULL)award(RR_A_SKULL);if(bit==RR_MODE_COPS)award(RR_A_COPS);
    if(players==2)award(RR_A_TWO_PLAYER);
    award_counts(true);flush();
}
// The career being played (0x800D80D8, a saved profile's bytes from +0xDC): a rank or the ninth qualification reached now, not
// one that came with a loaded career (whose bytes are then a card's). career_check awards it once it is saved.
bool career_rose[RR_ACH_COUNT];
void career_watch(){
    static uint32_t mode;static int rank,count,loads;const uint8_t*now=memory_get_ram_ptr()+0xD80D8;
    if(rrpc::quick_busy())return;   // looked at once it is through
    uint32_t m;std::memcpy(&m,now,4);const int k=now[4]<6?now[4]/2:0,n=now[0x11];
    if(loads!=rrpc::quick_loads()){loads=rrpc::quick_loads();mode=m;rank=k;count=n;std::memset(career_rose,0,sizeof career_rose);return;}   // quick resume: that race's career, nothing reached now, and what waited for its save is undone
    if(m==mode&&k==rank&&n==count)return;
    const bool up=m==mode&&(k>rank||(k==rank&&n>count));const int was=rank;mode=m;rank=k;count=n;
    if(m!=32&&m!=1)return;
    static uint8_t card[MEMCARD_SIZE];
    for(int c=0;c<2;c++){if(!memcard_is_present(c)||memcard_export_raw(c,card)!=0)continue;
        for(int f=1;f<16;f++)for(int p=0;p<10;p++)if(!std::memcmp(card+f*8192+0x834+p*0x1E4+0xDC,now,0x20)){rrpc::rl_save_loaded();return;}}   // loaded from a card
    if(!up||(k==was&&(m!=32||n!=9)))return;
    if(m==32){if(k>was)career_rose[k==1?RR_A_LIEUTENANT:RR_A_CAPTAIN]=true;if(n==9)career_rose[RR_A_ALL_QUALIFIED]=true;}
    else if(k>was){career_rose[k==1?RR_A_METER_MAID:RR_A_PATROLMAN]=true;if(k==2)career_rose[RR_A_SERGEANT]=true;}
    psx_mod_counter_add("rr.achievement.career_rose",1);
}
// Career ranks from the saves on both memory cards (the live card images):
// BASLUS-01053ROADRASH, 10 profiles of 0x1E4 bytes from block offset 0x834
// (PROGRESS-0.15-saves.md): +0 0 = used, +0xDC mode (32 Jail Break, 1 Five-O),
// +0xE0 rank (0-1 / 2-3 / 4-5), +0xED qualifications, +0x1DC/+0x1E0 the
// game's checks over bytes 0..475 (only intact profiles count). Reached in this run: career_rose; the rest is from earlier.
void career_check(){
    const auto rose=[&](int id){if(career_rose[id])award(id);else award_total(id,false);};
    static uint8_t card[MEMCARD_SIZE];
    for(int c=0;c<2;c++){
        if(!memcard_is_present(c)||memcard_export_raw(c,card)!=0||card[0]!='M'||card[1]!='C')continue;
        for(int f=1;f<16;f++){const uint8_t*d=card+f*128;uint32_t state;std::memcpy(&state,d,4);if(state!=0x51||std::memcmp(d+10,"BASLUS-01053",12))continue;
            const uint8_t*block=card+f*8192;
            for(int k=0;k<10;k++){const uint8_t*s=block+0x834+k*0x1E4;uint32_t used,mode,c1,c2,s1=0,s2=0;std::memcpy(&used,s,4);if(used)continue;
                for(uint32_t i=0;i<0x1DC;i++){s1+=s[i]+i*(uint32_t)(k+2);s2=((s[i]^s2)<<1)+i*(uint32_t)(k+1);}
                std::memcpy(&c1,s+0x1DC,4);std::memcpy(&c2,s+0x1E0,4);if(c1!=s1||c2!=s2)continue;
                std::memcpy(&mode,s+0xDC,4);const int rank=s[0xE0]<6?s[0xE0]/2:0;
                if(mode==32){if(rank>=1)rose(RR_A_LIEUTENANT);if(rank>=2)rose(RR_A_CAPTAIN);if(s[0xED]>=9)rose(RR_A_ALL_QUALIFIED);}
                if(mode==1&&rank>=2)rose(RR_A_SERGEANT);
                // Five-O ranks: Meter Maid, Patrolman, Sergeant; a rank's beats all cleared = the next rank.
                if(mode==1&&rank>=1)rose(RR_A_METER_MAID);if(mode==1&&rank>=2)rose(RR_A_PATROLMAN);
            }
        }
    }
}
void career_last(){for(int i=0;i<RR_ACH_COUNT;i++)if(career_rose[i]&&told[i]!=2){career_check();return;}}   // the game closes: a promotion saved in the last second
// Frame rate option. 60 FPS: the game's own race loop runs every VBlank (fast CPU
// timing during races, psx_cycles.c recipe). 120 FPS: races also get a 120 Hz
// VBlank (race_timing.py), real frames at the original speed. Original: PS1 CPU
// timing. The old reprojection "Smooth" frame generation is no longer used.
bool apply_motion(int rate){gl_renderer_set_frame_generation(false);rr_fast_set_mode(rate?1:0);rr_fps120_set(rate==2);return true;}
// Render resolution with supersampling (gfx_options.h): the internal scale that
// draws Render resolution x 1, 2 or 4 lines. The surface is reserved at start-up
// (__wrap_gl_renderer_init_context); the renderer clamps a larger request to it.
bool apply_render(int resolution,int aa){if(!gl_renderer_step_internal_scale_now(rr_render_scale(resolution,aa)))return false;psx_mod_set_internal_resolution((uint32_t)rr_render_target(resolution,aa));return true;}
// FXAA (post-process pass) and scanlines: renderer state, applied at the next present.
void apply_post_aa(int aa){gl_renderer_set_post_aa(rr_aa_post(aa));}
void apply_scanlines(int s){gl_renderer_set_scanlines(s?1:0,s?rr_scanline_strength(s):.5f);}
// Texture filter: Sharp / Smooth through the mod setter; xBR (renderer mode 3,
// which the mod setter does not accept) straight to the renderer.
void apply_filter(int f){if(rr_filter_mode(f)==3)gr_set_texture_filter(3);else psx_mod_set_texture_filter(rr_filter_mode(f));}
// Texture correction (gfx_options.h rr_tc_*). On: the framework's base tier, the
// GTE's sub-pixel projections matched to GP0 vertices by screen position where
// that is unambiguous. Full: also the PGXP hooks in the generated code, which
// carry each projection through registers and RAM into the packet, with the
// framework's hook-flavour defaults (no position cache, no tolerance clamp)
// and exact projections for near geometry. Visual only: guest state, NCLIP
// culling and timing are unchanged.
void apply_correction(int c){
    const bool on=c>0,full=c==2;
    if((g_rr_pgxp_full!=0)!=full)pgxp_invalidate_all();   // shadows the other step did or did not track
    g_rr_pgxp_full=full;
    pgxp_set_tolerance(full?-1.0f:0.5f);pgxp_set_position_fallback(!full);pgxp_set_preserve_projection(full);
    // Memory tier (cpu mode off): the hooked copies only carry the hooks it reads (fast_timing.py
    // rr_pgxp_alu_kept); measured as precise as cpu mode on (99.8% of triangles), 6 Dec 2026.
    pgxp_set_enabled(on);pgxp_set_cpu_mode(0);gte_geometry_correction_set(on);gpu_texture_correction_set(on);
}
// Post effects (gpu_presentation.py post_effects): renderer state, next present.
void apply_post(){gl_renderer_rr_post_set(options.post[0],options.post[1],options.post[2],options.post[3]);gl_renderer_rr_shadow_set(options.shadow);rr_hdr_set(options.hdr);}
// Loading speed. The emulated drive reads at the PS1's 2x speed (~300 KB/s,
// with seek delays), so every load took as long as on the console.
// Fast loading: during sustained non-XA disc loads the emulator runs unpaced;
// every guest VBlank, CD deadline and interrupt still happens in order, so
// the game sees the same machine, only sooner (framework host pacing).
// Disc speed divides the emulated sector delay (guest-visible timing; XA
// audio and FMV stay authentic). Test overrides: RR_LOAD_ACCEL (0 = uncapped,
// 1 = authentic) and RR_DISC_SPEED (1 = authentic, N = N x, 0 = instant).
// The framework's mod setters for these are read once at start-up, before the
// PC layer runs, so the switches are set directly: g_turbo_loads_enabled (host
// pacing during loads, uncapped) and the CD operating divisor. pc_tick first
// runs after the game's entry point, when the BIOS boot (always 1x) is done.
}
extern "C" int g_turbo_loads_enabled;
extern "C" void cdrom_set_speed(int divisor);
extern "C" void cdrom_set_game_speed(int divisor);
extern "C" void cdrom_set_instant_rate(int per_frame);
namespace {
bool load_accel;
void apply_loading(){
    // Default: 4x drive ([system] fast_loading=1, launcher Options > System).
    // Measured on all nine Time Trial courses: race loads drop from ~4.4 s to
    // ~0.5 s and races then run normally; 4x already reaches the game's own
    // floor, 16x still works, 32x and above break the game's loader.
    long accel=0,disc=GetPrivateProfileIntW(L"system",L"fast_loading",1,settings)?4:1;
    if(rrpc::netplay())if(const auto*s=rrpc::net_session();s&&s->fast_loading>=0)disc=s->fast_loading?4:1;   // the host's
    if(const char*e=std::getenv("RR_LOAD_ACCEL"))accel=std::strtol(e,nullptr,10);
    if(const char*e=std::getenv("RR_DISC_SPEED"))disc=std::strtol(e,nullptr,10);
    if(disc<0||disc>1024)disc=1;
    load_accel=accel!=0;
    if(disc!=1){if(!disc)cdrom_set_instant_rate(32);cdrom_set_game_speed((int)disc);cdrom_set_speed((int)disc);}
}
// Intro movies ([system] skip_intro, launcher Options > System, default on).
// The start-up movies (EA logo, Road Rash intro) end on Start / Cross. From
// power-on until the main menu first appears (frontend context 0x800990B4,
// page 1), pad 1 taps Start + Cross (100 ms on, 150 ms off) while a movie is
// actually streaming: an MDEC frame decoded within the last 300 ms with XA
// audio playing. The title screen is no movie, so nothing is pressed there or
// in any menu; story cutscenes and the idle attract loop always play. (The
// framework's own auto-skip holds Start from its frame loop, but the host pad
// poll replaced that press in the same frame, so the movies never ended.)
}
extern "C" uint32_t mdec_get_decode_count(void);
extern "C" int cdrom_xa_stream_active(void);
namespace {
int intro_state=-1;   // -1 unset, 1 skipping, 0 done
// A savestate boot (Quick resume RR_QUICK_RESUME, developer PSX_LOAD_SLOT) skips
// the movies and the main menu: no skip then, or race MDEC frames got Start taps.
void intro_init(){if(intro_state<0){load();intro_state=loaded&&GetPrivateProfileIntW(L"system",L"skip_intro",1,settings)&&!std::getenv("RR_QUICK_RESUME")&&!std::getenv("PSX_LOAD_SLOT")?1:0;}}
void intro_skip(uint32_t ctx,uint32_t page){
    intro_init();
    if(intro_state==1&&ctx==0x800990B4u&&page==1){intro_state=0;psx_mod_counter_add("rr.intro.reached_menu",1);}
}
}
namespace rrpc {
uint16_t intro_skip_filter(uint16_t buttons){
    intro_init();
    if(intro_state!=1)return buttons;
    // Off for good once the main menu is up (checked here: the pad poll runs
    // from power-on, before pc_tick does).
    auto*r=memory_get_ram_ptr();uint32_t ctx=0,page=0;std::memcpy(&ctx,r+(0x8009c5c8&RR_RAM_MASK),4);std::memcpy(&page,r+(0x8009c5b8&RR_RAM_MASK),4);
    if(ctx==0x800990B4u&&page==1){intro_state=0;psx_mod_counter_add("rr.intro.reached_menu",1);return buttons;}
    // Never in a race or on its results (race flag 1 / 6).
    uint32_t race=0;std::memcpy(&race,r+(0x8005b2f8&RR_RAM_MASK),4);
    if(race>=0x80010000u&&race<0x801fff00u&&(r[race&RR_RAM_MASK]==1||r[race&RR_RAM_MASK]==6)){intro_state=0;return buttons;}
    // A movie: the MDEC decoder producing frames steadily (3+ decodes within
    // 500 ms; these movies carry no XA stream). A single still never qualifies.
    static uint32_t last_count;static uint64_t stamps[3];static int n;
    const uint64_t now=SDL_GetTicks();const uint32_t c=mdec_get_decode_count();
    if(c!=last_count){last_count=c;stamps[n++%3]=now;}
    const bool movie=n>=3&&now-stamps[(n)%3]<500&&now-stamps[(n+2)%3]<200;
    if(movie&&now%250<100){psx_mod_counter_add("rr.intro.skip_press",1);return (uint16_t)(buttons&~((1u<<3)|(1u<<14)));}
    return buttons;
}
}
namespace {
// Host pacing may only run while the game sits in its loading state (race
// flag 3, not paused). The game streams track data during races too, and an
// unrestricted turbo ran the race itself at ~2.4x.
void gate_load_accel(bool paused){
    if(!load_accel)return;
    auto*r=memory_get_ram_ptr();uint32_t ctx=0;std::memcpy(&ctx,r+(0x8005B2F8&RR_RAM_MASK),4);
    int flag=ctx>=0x80010000u&&ctx<0x80200000u?r[ctx&RR_RAM_MASK]:-1;
    g_turbo_loads_enabled=flag==3&&!paused;
}
// Model detail ([display] model_detail). Riders, bikes and the other race
// models carry 3-4 versions in RAM, all loaded for every rider, and the
// per-view selector 0x800667C4 picks one each frame by comparing the camera
// distance (object +0x2C per view) with an {up, down} threshold table in the
// executable's data (object +0x64): scenery 0x80054160 (3 levels), bikes
// 0x80054178, riders 0x80054198, roadside objects 0x800541B8 (3 levels). Stock opponents drop below full
// detail a short way ahead of the player (bikes past 512, riders past 384;
// the player's own bike sits ~260 from the chase camera), and per view, so
// split screen too. Scaling every finite threshold moves the switch points
// out and keeps the game's hysteresis; the end markers stay. pc_tick keeps
// the tables at the chosen scale, so a loaded savestate is corrected too.
// Values not written by this code (another revision, a mod) are left alone.
// Only the bike and rider tables are scaled. The other two belong to scenery
// and roadside objects whose full-detail models are streamed in with the
// road and are not resident at long range: forcing them drew giant garbage
// meshes (a huge dark shape over the road, the stadium sign missing).
constexpr uint32_t lod_tables=0x80054178;constexpr int lod_words=16;
const int32_t lod_stock[lod_words]={512,-2147483647,768,448,960,704,2147483647,832,     // bikes
    384,-2147483647,768,256,1280,640,2147483647,1088};                                  // riders
void lod_scaled(int percent,int32_t*out){for(int i=0;i<lod_words;i++){int32_t v=lod_stock[i];out[i]=v==2147483647||v==-2147483647?v:(int32_t)((int64_t)v*percent/100);}}
// Two players: the camera sits further back (about 360-400 from the player's own rider; solo about 250),
// so at the stock distances nobody's own rider ever got the full model. Scaled to the same view as solo.
extern "C" int rr_full_models_late(void);
constexpr int kTwoPlayerLod=175,kFullLod=400;
int lod_percent(){static int env=[]{const char*e=std::getenv("RR_LOD_SCALE");int p=e?std::atoi(e):0;return p>=100&&p<=10000?p:0;}();
    // Online: the host's switch distance (its tuning.ini steps may differ from ours).
    int p=env?env:rrpc::model_detail_percent(options.detail);
    if(rrpc::netplay()){if(const auto*s=rrpc::net_session();s&&s->lod_percent>=100)p=s->lod_percent;}
    return rrpc::two_player_match()?p*kTwoPlayerLod/100:p;}
// From the recommended step up riders and bikes keep the full model far past the setting's own distance (owner,
// 21 Dec: "Other riders should be in their full model at a distance if a person has set it"). far_draw below makes
// that possible past 2,048; not online, where every PC must run the same frame. A PC that cannot hold the frame
// rate with them (stall_hunter.cpp) gets the setting's own distance for that race.
// 26 Dec (a player's 28 FPS on 1.3.0): "far" was 100 times the stock distance, as far as anything is drawn, and the
// riders past 16 times it, a dozen lines tall and less, cost more game work than everything nearer (hidden Windows
// rides, 1080p: 4.8 ms at 4x, 5.2 at 16x, 6.2 at 32x, 6.6 without a limit). Now the full model reaches as far as a
// rider is still about 15 lines tall at the Render resolution (16 times stock at 1080p), and past that the game
// draws its own far model, as it always did. NOT its two models in between: those are only made to be drawn near
// (the first try scaled the whole table to 16 times and a rider past 6,144 hung in the sky). The level choice
// (race code 0x800667C4) walks the table in one call (up while a level's far limit is under the distance, down
// while the distance is under a level's near limit), so the same limit in levels 0-2 goes from the full model
// straight to the far one and back.
// RR_LOD_FAR / RR_LOD_FAR_RIDER=percent (tests): the reach of bikes / riders, in percent of the riders' stock 384.
bool lod_far(int*bike,int*rider){
    static const bool scaled=[]{const char*e=std::getenv("RR_LOD_SCALE");const int p=e?std::atoi(e):0;return p>=100&&p<=10000;}();
    const int p=rrpc::model_detail_percent(options.detail);
    if(scaled||rrpc::netplay()||p<kFullLod)return false;
    static const int eb=[]{const char*e=std::getenv("RR_LOD_FAR");const int v=e?std::atoi(e):0;return v>=100&&v<=10000?v:0;}();
    static const int er=[]{const char*e=std::getenv("RR_LOD_FAR_RIDER");const int v=e?std::atoi(e):0;return v>=100&&v<=10000?v:0;}();
    // A PC that cannot hold the frame rate (stall_hunter.cpp) keeps the setting's own distance for that race, with the
    // same table shape: the scaled stock table would put the in-between models past 4,096 from 4x up.
    // Riders let go of the full model a tenth nearer than their bikes and take it back a tenth later, so a full
    // rider never sits on a far-model bike: that one hangs in the sky (seen with RR_LOD_FAR=400
    // RR_LOD_FAR_RIDER=10000); a far-model rider on a full bike draws right (the other way round, no difference).
    int reach=rr_full_models_late()?p:std::max(p,eb?eb:std::min(10000,1600*rr_render_lines(options.resolution)/1080)),r=er?er:reach*9/10;
    if(rrpc::two_player_match()){reach=reach*kTwoPlayerLod/100;r=r*kTwoPlayerLod/100;}
    *bike=reach;*rider=r;return true;}
void lod_far_table(int bike,int rider,int32_t*out){
    const int pc[2]={bike,rider};
    for(int k=0;k<2;k++){const int32_t d=(int32_t)((int64_t)384*pc[k]/100);
        const int32_t t[8]={d,-2147483647,d,d,d,d,2147483647,d-d/8};std::memcpy(out+8*k,t,sizeof t);}
}
bool more_detail(){const int p=lod_percent();return p>(rrpc::two_player_match()?kTwoPlayerLod:100);}
void apply_detail(){
    static int last=-1;static int32_t target[lod_words],wrote[lod_words];static bool have=false;
    int bike=0,rider=0;const bool reach=lod_far(&bike,&rider);const int p=reach?-(bike*10001+rider):lod_percent();
    if(p!=last){if(reach)lod_far_table(bike,rider,target);else lod_scaled(p,target);last=p;}
    auto*r=memory_get_ram_ptr()+(lod_tables&RR_RAM_MASK);int32_t now[lod_words];std::memcpy(now,r,sizeof now);
    if(!std::memcmp(now,target,sizeof now))return;
    // Only overwrite tables that hold stock values, a scale written here (any menu step, e.g. from a savestate
    // made with another setting) or a far table (what was written last, or its shape: levels 0-2 with one limit).
    // Percent of the scale they hold, from the rider level-0 threshold.
    const bool ours=(have&&!std::memcmp(now,wrote,sizeof now))||(now[9]==-2147483647&&now[10]==now[8]&&now[12]==now[8]&&now[1]==-2147483647&&now[2]==now[0]&&now[4]==now[0]);
    if(!ours){int held=(int)((int64_t)now[8]*100/lod_stock[8]);int32_t check[lod_words];lod_scaled(held,check);
        if(std::memcmp(now,check,sizeof now))lod_scaled(held+1,check);   // the division rounded down (262%)
        if(std::memcmp(now,check,sizeof now)){psx_mod_counter_add("rr.lod.foreign",1);return;}}
    std::memcpy(r,target,sizeof target);std::memcpy(wrote,target,sizeof wrote);have=true;psx_mod_counter_add("rr.lod.applied",1);
}
// Draw distance ([display] draw_distance). The race overlay's object draw
// 0x80067AC4 (object, view) skips an object whose camera distance (object
// +0x2C per view, as level of detail uses) is beyond its type's cull distance:
// table 0x800CC6A4 (lui 0x800D at 0x80067B64, addiu -0x395C at 0x80067CC8;
// the only reader), indexed by (mesh +0x0E & 0x78) >> 3. Stock: 7680 for
// types 0-2, 4 and 5, 12480 for type 3, 6400 for type 6 (32000 further when
// object +8 is 0). From the object census: type 1 riders, 2 bikes, 3 traffic
// (single-model vehicles, no level-of-detail table), 4 roadside objects. Only
// riders, bikes and traffic are scaled at first; types 0, 4, 5 since 26 Nov and 6 (roadside pieces the game
// keeps ready out to 14,400: half of all pop-in at 3x, measured 19 Dec) since; their models stream in
// with the road (see level of detail). The table is race-overlay data (zeros
// in the menus), so it is only written while it holds the stock values or a
// step written here. RR_DRAW_SCALE=<percent> overrides the setting for tests.
// Riders and bikes (types 1, 2) stop at kRiderCullMax. The game puts a rider who
// fell far behind back on the road ahead of the player, out of sight at the stock
// cull (measured 19 Nov: one moved 147,745 and landed 18,504 ahead); at 3x
// (23,040) that rider popped up in front of you. 18,000 also stays clear of the
// frozen riders (~21,600, hide_frozen below). Traffic keeps the full scale.
constexpr uint32_t cull_table=0x800CC6A4;constexpr int cull_words=7;constexpr int32_t kRiderCullMax=18000;
const int32_t cull_stock[cull_words]={7680,7680,7680,12480,7680,7680,6400};
// Scenery and roadside objects (types 0, 4, 5) follow the same step (26 Nov): their models within
// twice the stock cull are already streamed in with the stock pool (measured: the same ~1,500 far
// scenery objects offered in 25 s with a 32- or 64-slot pool), and the cull only decides whether the
// draw skips them; their level of detail (0x80054160 / 0x800541B8, left alone: full detail is not
// resident far out) is unchanged, so far scenery keeps its low-detail models. RR_SCENERY_STOCK=1 (tests)
// keeps them at the stock cull.
bool scenery_stock(){static const bool s=[]{const char*e=std::getenv("RR_SCENERY_STOCK");return e&&e[0]=='1';}();return s;}
void cull_scaled(int percent,int32_t*out){for(int i=0;i<cull_words;i++){
    out[i]=(i>=1&&i<=3)||((i==0||i==4||i==5||i==6)&&!scenery_stock())?cull_stock[i]*percent/100:cull_stock[i];
    if((i==1||i==2)&&out[i]>kRiderCullMax)out[i]=kRiderCullMax;}}
int draw_percent(){static int env=[]{const char*e=std::getenv("RR_DRAW_SCALE");int p=e?std::atoi(e):0;return p>=100&&p<=1000?p:0;}();
    return env?env:rr_draw_percent(options.draw);}
// Frozen riders. The game stops updating a rider and its bike once they are
// far from the camera (about 21,600 away): their camera distance (+0x2C per
// view) and pose stay as they were. The stock cull distance hides them long
// before that, but a larger one (3x: 23,040) drew them with their old
// placement: copies of riders floating over the track, replaying their last
// moves. A rider or bike past kFrozenMin whose distance has not changed for
// kFrozenFrames game frames gets a far distance (kFar, a value the game's
// own data holds), so the draw skips it as it always did; the game writes the
// real distance again as soon as it updates the object. Frozen ones measured
// 21,650-21,900 (16 Nov); only past kFrozenMin, and only after a long still
// spell, so a live rider holding a steady gap (8 frames is 67 ms at 120 FPS)
// is never hidden: 1.2.3 used the stock cull and 8 frames, and riders could
// blink off their bikes and back. Bikes are the race
// actors (*0x8005B3A0, 0x448 apart); riders are 0x274 apart, Player 1's last,
// each AI rider hanging off its bike (+0x38) while riding.
constexpr uint32_t kActors=0x8005B3A0,kFrameCounter=0x8005AC8C+0x7E0;
constexpr uint32_t kActorStride=0x448,kRiderStride=0x274;constexpr int kMostRiders=128,kFrozenFrames=30;constexpr int32_t kFar=0x10000,kFrozenMin=21000;
uint32_t ram_word(uint32_t a){uint32_t v;std::memcpy(&v,memory_get_ram_ptr()+(a&RR_RAM_MASK),4);return v;}
bool ram_ptr(uint32_t a){return a>=0x80010000u&&a<RR_RAM_TOP-0x1000u&&!(a&3);}
int race_riders(){const int n=rrpc::field_riders();return n>1?std::min(n-1,kMostRiders):16;}   // one more (a cop) is in the table after them
// A model's flag half (+0x0E): type in bits 3-6, unit shift in bits 12-15. Road Rash 3D riders' models are in mod memory (0x9F000000); -1 for neither.
int mesh_flags(uint32_t mesh){
    if(ram_ptr(mesh)){uint16_t f;std::memcpy(&f,memory_get_ram_ptr()+((mesh+0x0E)&RR_RAM_MASK),2);return f;}
    if(!(mesh&3)&&mesh>=0x9F000000u&&mesh<0x9F100000u&&debug_cpu_ptr)return (int)(debug_cpu_ptr->read_word(mesh+0x0C)>>16);
    return -1;
}
int object_type(uint32_t object){const int f=mesh_flags(ram_word(object));return f<0?-1:(f&0x78)>>3;}
void hide_frozen(){
    struct Seen{uint32_t object=0;int32_t d[2]{};uint32_t since[2]{};};
    static Seen seen[2*kMostRiders+1];
    const uint32_t frame=ram_word(kFrameCounter),actors=ram_word(kActors);
    const int kRaceRiders=race_riders();if(!ram_ptr(actors)||!ram_ptr(actors+kActorStride*(kRaceRiders+1)))return;
    uint32_t objects[2*kMostRiders+1]{};int n=0;
    for(int i=0;i<=kRaceRiders;i++){const uint32_t a=actors+kActorStride*i;if(object_type(a)==2)objects[n++]=a;}
    // The rider array, from an AI rider still on its bike (actor i >= 1 carries rider i-1).
    uint32_t riders=0;
    for(int i=1;i<kRaceRiders&&!riders;i++){const uint32_t kid=ram_word(actors+kActorStride*i+0x38);if(ram_ptr(kid)&&object_type(kid)==1&&kid>=kRiderStride*(i-1))riders=kid-kRiderStride*(i-1);}
    if(riders&&ram_ptr(riders+kRiderStride*kRaceRiders))
        for(int i=0;i<kRaceRiders;i++){const uint32_t o=riders+kRiderStride*i;if(object_type(o)==1)objects[n++]=o;}
    for(int k=0;k<n;k++){
        Seen&s=seen[k];if(s.object!=objects[k])s=Seen{objects[k]};
        for(int v=0;v<2;v++){
            const uint32_t at=objects[k]+0x2C+4*v;const int32_t d=(int32_t)ram_word(at);
            if(d!=s.d[v]||s.since[v]==0){s.d[v]=d;s.since[v]=frame?frame:1;continue;}
            if(d<kFrozenMin||d>=kFar||frame-s.since[v]<(uint32_t)kFrozenFrames)continue;
            psx_mod_write_word(at,(uint32_t)kFar);s.d[v]=kFar;s.since[v]=frame?frame:1;psx_mod_counter_add("rr.draw.frozen_hidden",1);
        }
    }
}
// Teleported riders (owner, 19 Nov: knocked-off riders still popped up in front
// at 2x and 3x). The game puts a rider who fell far behind back on the road ahead
// of the player, rider and bike together: out of sight at the stock cull, but
// it can land well inside a larger draw distance (one landed 18,504 ahead).
// A bike whose position (+0x0C x, +0x14 z) jumps more than kTeleport between two
// game frames, and the rider on it (+0x38), are drawn as the original game drew
// them: not past the stock cull, until they come that close or leave the view
// (past this draw distance), so they come into sight the way any rider does.
// Offline only (the draw-time writes stay out of a shared online game). Bikes only:
// a rider's own position changes meaning as it falls off and gets back on.
// The draw skips an object the way the showroom hides the other riders
// (showroom.cpp): +0x34 0 and +0xB0 -1 for that call only, put back at the
// draw's return block 0x80068438 or the next draw.
constexpr int32_t kTeleport=4000;
struct Leap{uint32_t frame=0;int32_t x=0,z=0;bool held=false;};
Leap leaps[kMostRiders];
uint32_t leap_hidden,leap_words[2];
void leap_unhide(){if(!leap_hidden)return;uint8_t*r=memory_get_ram_ptr();std::memcpy(r+((leap_hidden+0x34)&RR_RAM_MASK),&leap_words[0],4);std::memcpy(r+((leap_hidden+0xB0)&RR_RAM_MASK),&leap_words[1],4);leap_hidden=0;}
void leap_draw(uint32_t object,uint32_t view){
    leap_unhide();
    if(view>1||draw_percent()<=100||!ram_ptr(object)||rrpc::showroom_seat()>=0||rrpc::netplay())return;   // not online: draw-time RAM writes stay off the shared game
    const int type=object_type(object);if(type!=1&&type!=2)return;
    const int kRaceRiders=race_riders();const uint32_t actors=ram_word(kActors),cfg=ram_word(0x8005B2F8);if(!ram_ptr(actors)||!ram_ptr(actors+kActorStride*kRaceRiders)||!ram_ptr(cfg))return;
    const uint32_t players=ram_word(cfg+0x30);if(players<1||players>2)return;
    int i=-1;   // the bike: the object itself, or the one carrying this rider
    for(int k=0;k<kRaceRiders&&i<0;k++){const uint32_t a=actors+kActorStride*k;if(a==object||(type==1&&ram_word(a+0x38)==object))i=k;}
    if(i<0)return;const uint32_t bike=actors+kActorStride*i;
    uint16_t seat;std::memcpy(&seat,memory_get_ram_ptr()+((bike+0xAC)&RR_RAM_MASK),2);if(seat<players)return;   // the players' own
    Leap&l=leaps[i];
    // Measured at the frame's first draw of the bike or its rider, whichever comes first.
    {const uint32_t frame=ram_word(kFrameCounter);const int32_t x=(int32_t)ram_word(bike+0x0C),z=(int32_t)ram_word(bike+0x14);
        if(frame!=l.frame){
            const int64_t dx=(int64_t)x-l.x,dz=(int64_t)z-l.z;
            if(l.frame&&frame-l.frame<=2&&dx*dx+dz*dz>(int64_t)kTeleport*kTeleport){l.held=true;psx_mod_counter_add("rr.draw.leap_held",1);}
            l.frame=frame;l.x=x;l.z=z;}}
    if(!l.held)return;
    // Released once it is inside the stock cull in a view, or past this draw distance in all.
    const int32_t near_cull=cull_stock[type],far_cull=(int32_t)ram_word(cull_table+4*type);
    const int32_t d0=(int32_t)ram_word(bike+0x2C),d1=players>1?(int32_t)ram_word(bike+0x30):far_cull;
    if(d0<near_cull||(players>1&&d1<near_cull)||(d0>=far_cull&&d1>=far_cull)){l.held=false;return;}
    if((int32_t)ram_word(object+0x2C+4*view)<near_cull)return;
    uint8_t*r=memory_get_ram_ptr();leap_hidden=object;std::memcpy(&leap_words[0],r+((object+0x34)&RR_RAM_MASK),4);std::memcpy(&leap_words[1],r+((object+0xB0)&RR_RAM_MASK),4);
    const uint32_t zero=0,none=0xffffffffu;std::memcpy(r+((object+0x34)&RR_RAM_MASK),&zero,4);std::memcpy(r+((object+0xB0)&RR_RAM_MASK),&none,4);
}
// Steady bikes and riders (owner, 19 Dec: the bike jitters). The draw 0x80067AC4 turns an object's place
// into a place in front of the camera (+0x50) after dropping the low 10 bits of it (0x800681A0: +0xB8, x1024)
// and then shifts it up by the mesh's unit shift, so bikes were drawn on a grid of 16 units: several pixels
// at 1440p, and at 60 FPS that changes 60 times a second. The rider is hung on the bike's cut-off place
// (0x80066E24), so it shook along. The same sum without the cut, at the draw's return block, for what is
// drawn only: nothing in the race reads it back. Only where the game's own value agrees within the cut.
// Offline only for now (draw-time RAM writes stay off the shared online game). RR_NO_STEADY=1 (tests): off.
uint32_t steady_object,steady_view;
void steady_draw(){
    const uint32_t o=steady_object,view=steady_view;steady_object=0;
    static const bool off=[]{const char*e=std::getenv("RR_NO_STEADY");return e&&e[0]=='1';}();
    if(off||!ram_ptr(o)||view>1||rrpc::netplay())return;
    uint8_t*r=memory_get_ram_ptr();if(!(r[(o+9)&RR_RAM_MASK]&(1u<<view)))return;   // not in view: not placed this time
    const uint32_t mesh=ram_word(o),cam=ram_word(0x8005AEC0u+4*view);const int f=mesh_flags(mesh);if(f<0||!ram_ptr(cam))return;
    const int shift=f>>12;if(shift>10)return;bool wraps=false;
    const int state=(int8_t)r[(o+0x48)&RR_RAM_MASK];int64_t p[3];   // the place, x1024 of the coarse unit
    if(state==1){   // carried: the rider on a bike
        const int kRaceRiders=race_riders();const uint32_t actors=ram_word(kActors);if(!ram_ptr(actors)||!ram_ptr(actors+kActorStride*kRaceRiders))return;
        uint32_t bike=0;for(int k=0;k<kRaceRiders&&!bike;k++)if(ram_word(actors+kActorStride*k+0x38)==o)bike=actors+kActorStride*k;
        if(!bike)return;
        for(int i=0;i<3;i++){const int64_t cut=(int64_t)(int32_t)ram_word(bike+0xB8+4*i)-((int64_t)(int32_t)ram_word(bike+0x0C+4*i)<<10);
            if(cut<-1024||cut>2048)return;
            p[i]=((int64_t)(int32_t)ram_word(o+0x0C+4*i)<<(10-shift))+cut;}
    }else if(state==3)return;
    else for(int i=0;i<3;i++)p[i]=(int32_t)ram_word(o+0xB8+4*i);
    int16_t m[9];std::memcpy(m,r+((cam+0x5C)&RR_RAM_MASK),sizeof m);int64_t d[3];for(int i=0;i<3;i++)d[i]=p[i]-(int32_t)ram_word(cam+0x10+4*i);
    // A rider on a bike: the game's sum is 16 bits of the fine unit and wraps past 2,048 away, where only ours is right.
    if(state==1)for(int i=0;i<3;i++){const int64_t w=d[i]>>(10-shift);if(w>32000||w<-32000)wraps=true;}
    int32_t to[3];const int64_t limit=(int64_t)3<<shift;
    for(int i=0;i<3;i++){const int down=22-shift;const int64_t v=m[3*i]*d[0]+m[3*i+1]*d[1]+m[3*i+2]*d[2];to[i]=(int32_t)((v+((int64_t)1<<(down-1)))>>down);
        const int64_t off_by=(int64_t)to[i]-(int32_t)ram_word(o+0x50+4*i);if(!wraps&&(off_by>limit||off_by<-limit)){psx_mod_counter_add("rr.draw.steady_skipped",1);return;}}
    std::memcpy(r+((o+0x50)&RR_RAM_MASK),to,sizeof to);psx_mod_counter_add("rr.draw.steady",1);
}
// Traffic is created 180 x 64 = 11,520 ahead (its settings word 0x800D872C) and everything else by the road at
// about 12,400: the game has no road further out. Tried 220 (19 Dec): almost no cars came at all. Leave it.
// Roadside pieces exist only near a player (owner, 20 Dec: "things are popping in like distant builds"). Exe
// 0x80013110 works out how far a placement is, in units of 64, and the game makes it (0x8009C5BC) inside 200
// and lets it go (0x8003A190) past 230 for kinds 4 and 5, inside 80 and past 100 for kind 6 (the word 0x8005AD58).
// Farther with Draw distance: that word x the setting, and the measured distance shortened at the test
// (0x800131DC: t1 the kind, t0 letting go, v1 the distance). Kinds 4 and 5 share 8,344 bytes and 18 places
// (0x800D1814 free; places in use: top index +1 of 0x800CD6C8 and 0x800CE598), kind 6 has 24 places: far pieces
// only while there is room to spare, so one never keeps a near one out. Offline only; Original: the game's own.
constexpr uint32_t kFarKind6=0x8005AD58,kFarFree=0x800D1814;constexpr uint32_t kKind6Stock=0x500000;
uint32_t far_word=0;int far_units=0;bool far_tight=false;   // what we wrote; how far kinds 4 and 5 are made now (0: as the game)
// With the lists in the extra memory (big_lists below) each kind has 32 places and room for all of them.
// Traffic (21 Dec): the game makes a car 0x800D872C metres ahead (180), every 0x800D871C seconds, and drops it at once
// when the road there is not loaded yet, trying again the next frame: that is why 220 alone gave no cars. With the
// bigger road pool there is road further out. While a car is due, the distance starts at the far one and comes down
// 20 a try (the game's timer moves at each) to the game's own, so a car is made as far out as there is road. It is let go 60 past the far one.
constexpr uint32_t kCarAhead=0x800D872C,kCarEvery=0x800D871C,kCarTimer=0x8005B210;
int far_cars=0;uint32_t car_word=0;bool big_lists_on();
void far_traffic(bool on,int p){
    const uint32_t now=ram_word(kCarAhead);
    if(now!=180&&now!=car_word){far_cars=0;return;}   // not a race's settings
    uint32_t want=180;far_cars=0;
    if(on){far_cars=std::min(180*p/100,380);static uint32_t tried=0;const uint32_t t=ram_word(kCarTimer);
        want=(int32_t)t<=(int32_t)(ram_word(kCarEvery)<<16)||now<=180?(uint32_t)far_cars:t!=tried?std::max(now-20,180u):now;tried=t;}
    if(now!=want)psx_mod_write_word(kCarAhead,want);
    car_word=want;
}
int places_used(uint32_t desc){const int top=(int32_t)ram_word(desc+8);return top<0||top>63?0:top+1;}
void far_tick(){
    static const bool off=[]{const char*e=std::getenv("RR_ROADSIDE_STOCK");return e&&e[0]=='1';}();
    const uint32_t now=ram_word(kFarKind6);const int p=draw_percent();
    const bool big=big_lists_on();far_traffic(big&&!off&&p>100,p);
    if(now!=kKind6Stock&&now!=far_word){far_units=0;return;}
    uint32_t want=kKind6Stock;far_units=0;far_tight=false;
    if(big&&!off&&p>100&&ram_word(0x80013110)==0x00804821u){
        const int used6=places_used(0x800CD6A8),far6=std::min(80*p/100,240),used=std::max(places_used(0x800CD6C8),places_used(0x800CE598)),most=std::min(200*p/100,400);
        want=(uint32_t)(used6>=22?std::min(far6,100):used6>=18?std::min(far6,150):far6)<<16;
        far_units=used<=23?most:used<=26?std::min(most,260):200;far_tight=used>=29;}
    else if(!off&&p>100&&!rrpc::netplay()&&ram_word(0x80013110)==0x00804821u){
        const int used6=places_used(0x800CD6A8),far6=std::min(80*p/100,240);
        want=(uint32_t)(used6>=22?std::min(far6,100):used6>=18?std::min(far6,150):far6)<<16;
        const int room=(int)ram_word(kFarFree),used=places_used(0x800CD6C8)+places_used(0x800CE598),most=std::min(std::max(120*p/100,200),320);
        if(room>=0&&room<=8344){far_units=room>=2400&&used<=12?most:room>=1500&&used<=14?std::min(most,250):200;far_tight=room<700||used>=17;}}
    if(now!=want){psx_mod_write_word(kFarKind6,want);psx_mod_counter_add("rr.draw.roadside_range",1);}
    far_word=want;
}
void apply_draw(){
    far_tick();
    static int last=-1;static int32_t target[cull_words];int p=draw_percent();if(p!=last){cull_scaled(p,target);last=p;}
    auto*r=memory_get_ram_ptr()+(cull_table&RR_RAM_MASK);int32_t now[cull_words];std::memcpy(now,r,sizeof now);
    if(!std::memcmp(now,target,sizeof now)){if(p>100)hide_frozen();return;}
    // Stock values or another menu step (e.g. a savestate made with another setting).
    bool ours=!std::memcmp(now,cull_stock,sizeof now);for(int s=0;s<rr_draw_steps&&!ours;s++){int32_t check[cull_words];cull_scaled(rr_draw_percent(s),check);ours=!std::memcmp(now,check,sizeof now);}
    if(!ours)return;   // not the race overlay's table (menus, another revision, a mod)
    std::memcpy(r,target,sizeof target);psx_mod_counter_add("rr.draw.applied",1);
}
}
namespace rrpc {
int model_detail_percent(int step){return rr_detail_percent[step>=0&&step<rr_detail_steps?step:0];}
// Cars keep their full model as far as traffic exists (20 Dec: "cars still morph when getting closer"). Stock:
// a squarer model from 1,792 ahead and the squarest from 5,760. Every level of a race's cars is in RAM for the
// whole race. Two traps, both seen on screen: the game's own code also uses the model a car has (with the full
// one it threw bikes into the air), and the full model is stored 16 times finer, so past 4,096 its depth runs
// out of the GTE's 16 bits and the car hangs in the sky. So the game chooses, places and culls the car as it
// always did; only between the start and the end of the drawing (exe 0x80035958 / 0x80035E30) does it have the
// full model, with its view matrix (+0x88) divided by the 16. The car keeps its own mesh header, filled with the
// full model's lists but not its scale (top 4 bits of +12, the drawing's depth order) nor its radius (+16).
namespace {
struct CarDraw{uint32_t object,view,mesh,parts;uint32_t list[8];uint16_t turn[9];int n;bool on;};
CarDraw cars_out[16];int cars_out_n=0;
struct CarHead{uint32_t at,was[13];};CarHead heads_out[16];int heads_out_n=0;   // 52 bytes; cars of a kind share it
uint8_t ram_byte(uint32_t a){return memory_get_ram_ptr()[a&RR_RAM_MASK];}
void car_placed(uint32_t o,uint32_t view){
    if(view>1||!ram_ptr(o)||object_type(o)!=3||!ram_byte(o+8)||!(ram_byte(o+9)>>view&1)||!more_detail())return;   // already full, or not in view
    int k=0;while(k<cars_out_n&&!(cars_out[k].object==o&&cars_out[k].view==view))k++;
    if(k==16)return;
    if(k==cars_out_n)cars_out_n++;
    cars_out[k].object=o;cars_out[k].view=view;cars_out[k].on=false;
}
void cars_full(uint32_t view){
    for(int k=0;k<cars_out_n;k++){CarDraw&c=cars_out[k];const uint32_t o=c.object;
        if(c.view!=view||c.on||!ram_byte(o+8)||object_type(o)!=3)continue;
        const uint32_t desc=ram_word(o+0x60),mesh=ram_word(o),parts=ram_word(o+4);
        if(!ram_ptr(desc)||!ram_ptr(mesh)||!ram_ptr(parts)||ram_byte(desc+6)!=1)continue;   // all its models are in RAM
        const uint32_t levels=ram_word(desc+8);if(!ram_ptr(levels))continue;
        const uint32_t best=ram_word(levels),lists=ram_word(levels+4);if(!ram_ptr(best)||!ram_ptr(lists))continue;
        const uint32_t n=ram_word(mesh+0x18)&0xffff;
        const int fine=(int)(ram_word(best+12)>>28)-(int)(ram_word(mesh+12)>>28);   // 4: sixteen times finer
        if(!n||n>8||(ram_word(best+0x18)&0xffff)!=n||fine<0||fine>6)continue;
        int h=0;while(h<heads_out_n&&heads_out[h].at!=mesh)h++;
        if(h==heads_out_n&&best!=mesh){CarHead&m=heads_out[heads_out_n++];m.at=mesh;
            for(uint32_t i=0;i<13;i++){m.was[i]=ram_word(mesh+4*i);const uint32_t w=ram_word(best+4*i);
                psx_mod_write_word(mesh+4*i,i==4?m.was[i]:i==3?(w&0x0FFFFFFFu)|(m.was[i]&0xF0000000u):w);}}
        c.mesh=mesh;c.parts=parts;c.n=(int)n;c.on=true;
        for(uint32_t i=0;i<n;i++){c.list[i]=ram_word(parts+24*i);psx_mod_write_word(parts+24*i,ram_word(lists+4*i));}
        std::memcpy(c.turn,memory_get_ram_ptr()+((o+0x88)&RR_RAM_MASK),sizeof c.turn);
        for(int i=0;i<9;i++)psx_mod_write_half(o+0x88+2*(uint32_t)i,(uint16_t)(((int16_t)c.turn[i]+((1<<fine)>>1))>>fine));
        psx_mod_counter_add("rr.lod.cars",1);}
}
void cars_restore(uint32_t view){
    int keep=0;
    for(int k=0;k<cars_out_n;k++){CarDraw&c=cars_out[k];
        if(c.view!=view){cars_out[keep++]=c;continue;}
        if(!c.on)continue;
        for(int i=0;i<c.n;i++)psx_mod_write_word(c.parts+24*(uint32_t)i,c.list[i]);
        for(int i=0;i<9;i++)psx_mod_write_half(c.object+0x88+2*(uint32_t)i,c.turn[i]);}
    cars_out_n=keep;
    while(heads_out_n){const CarHead&m=heads_out[--heads_out_n];for(uint32_t i=0;i<13;i++)psx_mod_write_word(m.at+4*i,m.was[i]);}
}
}
// Riders, bikes and what they carry (21 Dec). Their full models are stored 16 times finer than the far ones, so
// past 4,096 the depth of one runs out of the GTE's 16 bits. The game draws an object with 0x80068468 (a0; each
// rider from its bike's call, each weapon from its rider's): from its start to its end (0x80068CF8, or the call
// for what it carries) a far one has its view matrix (+0x88) and place (+0x50) divided by 2, 4, 8 or 16, and
// from 0x80068C6C (its polygons) a copy of its mesh header with that much less unit shift, which is what the
// drawing order goes by. What it carries hangs on the matrix and joints already divided. Effects hung on it
// (+0x49: dust, sparks) are left out that far away. Never online.
// The same calls tell the depth test (gpu_geometry.py RIDER_DEPTH) which polygons in the ring are a rider's or a
// bike's, and in which unit their depth is, so every rider is sorted against every bike. That part writes nothing.
extern "C" uint32_t psx_mod_memory_alloc(uint32_t size,uint32_t align);extern "C" void rr_depth_range(uint32_t from,uint32_t to,int up);extern "C" void rr_depth_frame(void);
extern "C" uint32_t rr_ring_top(void);   // the end of the polygon ring (__wrap_func_8001447C)
namespace {
struct FarDraw{uint32_t object=0,start=0,mesh=0;int shift=0,cut=0;uint16_t turn[9];uint32_t at[3];bool placed=false;}far_now;
int far_cuts[8],far_depth=0;uint32_t far_head=0;
struct FarFx{uint32_t at;uint8_t was;};FarFx far_fx[48];int far_fx_n=0;
uint32_t ring_end(){const uint32_t arena=ram_word(0x8005B470);return ram_ptr(arena)?ram_word(arena+0x10C):0;}
void far_close(){
    FarDraw&f=far_now;if(!f.object)return;
    // The ring goes back to its start when it is full, now and then in the middle of a rider: then both ends are marked
    // (22 Dec: those riders lost their sorting for a frame, a flicker).
    {const uint32_t end=ring_end();const int up=4-(f.shift-f.cut);
        if(end>=f.start)rr_depth_range(f.start,end,up);
        else if(const uint32_t top=rr_ring_top()){rr_depth_range(f.start,top,up);rr_depth_range(ram_word(ram_word(0x8005B470)+0xF0),end,up);}}
    if(f.cut){const uint32_t o=f.object;if(f.mesh)psx_mod_write_word(o,f.mesh);
        for(int i=0;i<9;i++)psx_mod_write_half(o+0x88+2*(uint32_t)i,f.turn[i]);
        for(int i=0;i<3;i++)psx_mod_write_word(o+0x50+4*(uint32_t)i,f.at[i]);}
    f.object=0;
}
void far_open(uint32_t o){
    const int parent=far_depth>0&&far_depth<=8?far_cuts[far_depth-1]:0;if(far_depth<8)far_cuts[far_depth]=0;
    if(!ram_ptr(o))return;const int fl=mesh_flags(ram_word(o));if(fl<0)return;
    const int type=(fl&0x78)>>3;if(type!=1&&type!=2&&type!=5)return;
    FarDraw&f=far_now;f.object=o;f.start=ring_end();f.shift=fl>>12;f.cut=0;f.mesh=0;
    if(rrpc::netplay()||!far_head||f.shift>4)return;
    const bool carried=(int8_t)ram_byte(o+0x48)==1,joint=carried&&type==5;   // a weapon: its place is a joint of the rider, already divided
    if(carried)f.cut=std::min(parent,f.shift);
    else{int32_t most=0;for(int i=0;i<3;i++){const int32_t v=(int32_t)ram_word(o+0x50+4*(uint32_t)i);most=std::max(most,v<0?-v:v);}
        while(f.cut<f.shift&&(most>>f.cut)>28000)f.cut++;}
    const int turn=carried?f.cut-parent:f.cut;   // how much of the division its matrix still needs
    if(!f.cut&&!turn)return;
    std::memcpy(f.turn,memory_get_ram_ptr()+((o+0x88)&RR_RAM_MASK),sizeof f.turn);for(int i=0;i<3;i++)f.at[i]=ram_word(o+0x50+4*(uint32_t)i);
    if(turn)for(int i=0;i<9;i++){const int v=(int16_t)f.turn[i];psx_mod_write_half(o+0x88+2*(uint32_t)i,(uint16_t)(turn>0?(v+((1<<turn)>>1))>>turn:v*(1<<-turn)));}
    if(!joint)for(int i=0;i<3;i++)psx_mod_write_word(o+0x50+4*(uint32_t)i,(uint32_t)((int32_t)f.at[i]>>f.cut));
    if(far_depth<8)far_cuts[far_depth]=f.cut;
    if(!f.cut){f.cut=0;return;}
    if(ram_byte(o+0x49)!=0xFF&&far_fx_n<48){far_fx[far_fx_n++]={o+0x49,ram_byte(o+0x49)};psx_mod_write_byte(o+0x49,0xFF);}
    psx_mod_counter_add("rr.lod.far_full",1);
}
void far_header(uint32_t o){
    FarDraw&f=far_now;if(f.object!=o||!f.cut||f.mesh||!debug_cpu_ptr)return;
    f.mesh=ram_word(o);
    for(uint32_t i=0;i<16;i++){uint32_t w=debug_cpu_ptr->read_word(f.mesh+4*i);if(i==3)w=(w&0x0FFFFFFFu)|(uint32_t)(f.shift-f.cut)<<28;psx_mod_write_word(far_head+4*i,w);}
    psx_mod_write_word(o,far_head);
}
}
void far_observe(uint32_t pc,CPUState*c){
    if(!c)return;
    // Only while the race's own code is there: the menus load theirs over it, and 0x80068468 is then the routine that
    // draws each menu item (22 Dec: the boxes behind the rows and the button icons were gone).
    if(ram_word(0x80068468u)!=0x27BDFF78u||ram_word(0x80068CF8u)!=0x8FBF0084u){far_now.object=0;far_depth=0;rr_depth_frame();return;}
    if(pc==0x80068468u){far_close();far_open(c->gpr[4]);far_depth++;}
    else if(pc==0x80068C6Cu)far_header(c->gpr[17]);   // s1: the object
    else if(pc==0x80068CF8u){far_close();if(far_depth>0)far_depth--;}
    else if(pc==0x80035958u){far_now.object=0;far_depth=0;if(c->gpr[4]==0)rr_depth_frame();}
    else if(pc==0x80035E30u)while(far_fx_n)--far_fx_n,psx_mod_write_byte(far_fx[far_fx_n].at,far_fx[far_fx_n].was);
}
void far_reserve(){if(!far_head&&!netplay())far_head=psx_mod_memory_alloc(64,16);}
// The object draw 0x80067AC4 (a0 object, a1 view) and its return block (rider_enhancements.cpp observer).
void roadside_observe(uint32_t pc,CPUState*c){
    if(pc!=0x800131DCu||!c)return;
    const uint32_t d=c->gpr[3];if(d<200||d>100000)return;
    if(c->gpr[9]==3){if(far_cars){const uint32_t stock=c->gpr[8]?230u:200u,ours=(uint32_t)far_cars+(c->gpr[8]?60u:30u);c->gpr[3]=d*stock/ours;if(d>=stock&&c->gpr[3]<stock)psx_mod_counter_add(c->gpr[8]?"rr.draw.far_cars":"rr.draw.far_cars_made",1);}return;}   // a new car is asked the making distance
    if(!far_units||(c->gpr[9]!=4&&c->gpr[9]!=5))return;
    if(c->gpr[8]){const int most=big_lists_on()?std::min(200*draw_percent()/100,400):std::min(std::max(120*draw_percent()/100,200),320);const uint32_t keep=far_tight?230u:(uint32_t)most+30u;c->gpr[3]=d*230u/keep;if(d>=230&&c->gpr[3]<230)psx_mod_counter_add("rr.draw.far_kept",1);}
    else{c->gpr[3]=d*200u/(uint32_t)far_units;if(c->gpr[3]<200)psx_mod_counter_add("rr.draw.far_made",1);}
}
void draw_observe(uint32_t pc,uint32_t a0,uint32_t a1){
    if(pc!=0x80067AC4u&&pc!=0x80068438u)return;
    if(pc==0x80068438u||ram_word(0x80067AC4)!=0x27BDFF88u||ram_word(0x80068438)!=0x8FBF0074u){if(pc==0x80068438u&&steady_object){const uint32_t o=steady_object;steady_draw();car_placed(o,steady_view);}leap_unhide();return;}
    steady_object=a0;steady_view=a1;
    // RR_WORLD_PROBE=1 (tests): scenery / roadside objects (types 0, 4, 5) offered for drawing past the stock cull.
    {static const bool probe=[]{const char*e=std::getenv("RR_WORLD_PROBE");return e&&e[0]=='1';}();
     if(probe&&a1==0&&ram_ptr(a0)){const int t=object_type(a0);if(t==0||t==4||t==5){const int32_t d=(int32_t)ram_word(a0+0x2C);
         if(d>7680&&d<=15360)psx_mod_counter_add("rr.world.scenery_7680_15360",1);else if(d<=7680)psx_mod_counter_add("rr.world.scenery_near",1);}}}
    leap_draw(a0,a1);
}
// The lean the bike and its rider are drawn with (0x8007B484, a2; bike in s2). The game runs every other
// rider's through a smoother (0x8007B3E0: +0x288 = half of itself and half of the lean less the road's tilt
// +0x29C) and skips it for the players' own seats, whose lean (+0x28C) trembles from frame to frame: at about
// 20 frames a second it passed, at 60 the rider buzzes (owner, 19 Dec). The same smoother for them, with the
// game's own three rates. The lean the bike steers with (+0x28C) is untouched. Offline only, as steady_draw.
uint32_t steady_lean(uint32_t actor,uint32_t lean){
    static const bool off=[]{const char*e=std::getenv("RR_NO_STEADY");return e&&e[0]=='1';}();
    if(off||rrpc::netplay()||!ram_ptr(actor)||ram_word(0x8005B220))return lean;   // the demo rides already went through it
    const uint32_t cfg=ram_word(0x8005B2F8);if(!ram_ptr(cfg))return lean;
    uint16_t seat;int16_t slow;const uint8_t*r=memory_get_ram_ptr();std::memcpy(&seat,r+((actor+0xAC)&RR_RAM_MASK),2);std::memcpy(&slow,r+((actor+0x3B0)&RR_RAM_MASK),2);
    if(seat>=ram_word(cfg+0x30))return lean;
    const int64_t keep=options.motion==2?8:options.motion==1?4:2;   // half a frame at the original rate is a quarter at 60, an eighth at 120
    const int64_t tilt=(int32_t)ram_word(actor+0x29C),was=(int32_t)ram_word(actor+0x288),now=(int32_t)lean-tilt;
    const int64_t next=(ram_word(actor+0x238)&0x7FF)?(was+3*now)/4:(!ram_word(actor+0x294)&&slow)?(3*was+now)/4:((keep-1)*was+now)/keep;
    psx_mod_write_word(actor+0x288,(uint32_t)(int32_t)next);psx_mod_counter_add("rr.draw.steady_lean",1);return (uint32_t)(int32_t)(next+tilt);
}
// The end of the same routine (0x8007B818): the three directions of the players' bikes (+0x1B0, what bike and
// rider are drawn with) are meant to be 4096 long, but the game lets them creep up by 0.7% and snaps them back
// every few frames, so bike and rider swell and shrink by a few pixels. Brought to their length each frame.
void steady_size(){
    static const bool off=[]{const char*e=std::getenv("RR_NO_STEADY");return e&&e[0]=='1';}();
    const uint32_t cfg=ram_word(0x8005B2F8),actors=ram_word(kActors);if(off||rrpc::netplay()||!ram_ptr(cfg)||!ram_ptr(actors)||ram_word(0x8005B220))return;
    const uint32_t players=ram_word(cfg+0x30);if(players<1||players>2)return;
    for(uint32_t i=0;i<players;i++){
        uint8_t*at=memory_get_ram_ptr()+((actors+kActorStride*i+0x1B0)&RR_RAM_MASK);int16_t m[9];std::memcpy(m,at,sizeof m);bool good=true;
        for(int k=0;k<3&&good;k++){const double l=std::sqrt((double)m[3*k]*m[3*k]+(double)m[3*k+1]*m[3*k+1]+(double)m[3*k+2]*m[3*k+2]);
            if(l<3900.0||l>4300.0)good=false;else for(int j=0;j<3;j++)m[3*k+j]=(int16_t)std::lround(m[3*k+j]*4096.0/l);}
        if(good){std::memcpy(at,m,sizeof m);psx_mod_counter_add("rr.draw.steady_size",1);}
    }
}
GraphicsOptions& graphics_options(){load();return options;}
}   // namespace rrpc
// Phones: stall_hunter.cpp's frame-rate guard. One step down (120 -> 60 -> Original), saved like
// the Options > Display change it stands for; -1 when already at Original.
// The resolution one step down, not under 720p (the next is the original 240 lines); kept in the settings. -1 = already there.
extern "C" int rr_phone_resolution_step_down(void){
    using namespace rrpc;load();int next=-1;
    for(int r=0;r<5;r++)if(rr_render_lines(r)<rr_render_lines(options.resolution)&&rr_render_lines(r)>=720&&(next<0||rr_render_lines(r)>rr_render_lines(next)))next=r;
    if(next<0||!apply_render(next,options.aa))return -1;
    write_int(L"display",L"resolution",next,settings);options.resolution=next;return next;
}
// Precise vertices off (about a sixth of the game thread), before the frame rate is touched. 1 when it was on.
extern "C" int rr_phone_correction_off(void){
    using namespace rrpc;load();if(options.texture_correction<=0||netplay())return 0;
    write_int(L"display",L"texture_correction",0,settings);options.texture_correction=0;apply_correction(0);return 1;
}
extern "C" int rr_phone_rate_step_down(void){
    using namespace rrpc;load();if(options.motion<=0||netplay())return -1;   // online the frame rate is the session's
    const int next=options.motion-1;if(!apply_motion(next))return -1;
    write_int(L"display",L"native_60fps",next,settings);options.motion=next;return next;
}
namespace rrpc {
bool change_graphics(int item,int dir){
    load();auto cycle=[dir](int v,int n){return (v+(dir<0?n-1:1))%n;};
    // Online these are the session's (texture correction, aspect, frame rate, draw distance).
    if(rrpc::netplay()&&(item==3||item==4||item==5||item==8))return false;
    if(item==0){int next=cycle(options.resolution,5);
        if(!apply_render(next,options.aa))return false;
        if(!write_int(L"display",L"resolution",next,settings)){apply_render(options.resolution,options.aa);return false;}
        options.resolution=next;
    }else if(item==6){int next=cycle(options.aa,rr_aa_steps);
        if(!apply_render(options.resolution,next))return false;
        if(!write_int(L"display",L"antialiasing",next,settings)){apply_render(options.resolution,options.aa);return false;}
        apply_post_aa(next);options.aa=next;
    }else if(item==7){int next=cycle(options.scanlines,rr_scanline_steps);if(!write_int(L"display",L"scanlines",next,settings))return false;apply_scanlines(next);options.scanlines=next;
    }else if(item==8){int next=cycle(options.draw,rr_draw_steps);if(!write_int(L"display",L"draw_distance",next,settings))return false;options.draw=next;   // apply_draw, next VBlank
    }else if(item==14){int next=cycle(options.hdr,rr_hdr_steps);if(!write_int(L"display",L"hdr",next,settings))return false;options.hdr=next;rr_hdr_set(next);
    }else if(item==13){int next=cycle(options.shadow,rr_shadow_steps);if(!write_int(L"display",L"shadow",next,settings))return false;options.shadow=next;apply_post();
    }else if(item>=9&&item<9+rr_post_effects){const int e=item-9;int next=cycle(options.post[e],rr_post_steps);wchar_t key[16];std::swprintf(key,16,RR_WFMT_CHARS,rr_post_key(e));
        if(!write_int(L"display",key,next,settings))return false;options.post[e]=next;apply_post();
    }else if(item==1){int next=cycle(options.filter,rr_filter_steps);if(!write_int(L"display",L"filter",next,settings))return false;options.filter=next;apply_filter(next);
    }else if(item==2){auto*w=window();if(!w||!SDL_SetWindowFullscreen(w,!options.fullscreen))return false;
        int next=!options.fullscreen;if(!write_int(L"display",L"fullscreen",next,settings)){SDL_SetWindowFullscreen(w,options.fullscreen);return false;}options.fullscreen=next;
    }else if(item==3){int next=rr_tc_step(options.texture_correction);if(next>=tc_steps)return false;if(!write_int(L"display",L"texture_correction",next,settings))return false;
        options.texture_correction=next;apply_correction(next);
    }else if(item==4){int next=(options.aspect+1)%3;if(!apply_aspect(next))return false;if(!write_int(L"display",L"aspect",next,settings)){apply_aspect(options.aspect);return false;}options.aspect=next;
    }else if(item==5){int next=(options.motion+1)%3;if(!apply_motion(next))return false;if(!write_int(L"display",L"native_60fps",next,settings)){apply_motion(options.motion);return false;}options.motion=next;}else return false;
    psx_mod_counter_add("rr.graphics.changed",1);return true;
}
// The toolkit's watchdog ends the program when 4 seconds pass without a frame (starvation_ring.c). It is a developer's
// tool: a PC put to sleep, or one kept busy by something else, closed the game (28 Dec). Off unless a test sets a time.
namespace {const bool no_watchdog=[]{if(!std::getenv("PSX_STARVATION_TIMEOUT_US")){
#ifdef _WIN32
    _putenv_s("PSX_STARVATION_TIMEOUT_US","0");
#else
    setenv("PSX_STARVATION_TIMEOUT_US","0",0);
#endif
    }return true;}();}
// Test-only stress hook (RR_TEST_PILEUP set): when rr_pileup.trigger appears
// beside the runtime, copy rider 0's position/orientation onto riders 1..15 so
// the whole pack piles into the same wall at once. Inert without the
// environment flag. pc_tick runs at the VBlank, which can interrupt the game
// half way through updating the riders, so the copy waits for a VBlank taken in
// the game's own wait-for-VBlank loop (0x8001C408..0x8001C428), between frames.
// The pack is laid out like a real bunch: four abreast (150 units apart; the
// race start has pairs 150-500 apart) in rows 200 apart, 300-900 units AHEAD
// of the player along the road (the AI riders' direction of travel; short
// enough to stay on the road through a curve). The old layout (+-80 / 0..180, and only the
// coarse position moved; the precise copies stayed on the player) stacked all
// 16 riders on the camera: one render pass then wrapped the game's whole
// ~120 KB primitive ring (allocator 0x80021C98) and overwrote the background
// list queued for the VBlank callback (0x8001B808), corrupting the display list
// under fast timing (GP0 unknown-command fatals, 2-5 s GPUSTAT stalls).
extern "C" uint32_t psx_compiled_irq_resume_pc(void);
static void test_pileup(bool racing){
    static int on=-1;static wchar_t trigger[32768];
    if(on<0){on=std::getenv("RR_TEST_PILEUP")!=nullptr;if(on){DWORD n=GetModuleFileNameW(nullptr,trigger,32768);auto*s=n?std::wcsrchr(trigger,L'\\'):nullptr;if(s)std::wcscpy(s+1,L"rr_pileup.trigger");else on=0;}}
    if(!on||!racing)return;
    auto*r=memory_get_ram_ptr();uint32_t base=0;std::memcpy(&base,r+(0x8005B3A0&RR_RAM_MASK),4);
    if(base<0x80010000u||base+16*0x448>0x80200000u)return;
    uint8_t*me=r+(base&RR_RAM_MASK);
    // Track direction: the AI riders' mean motion (coarse x/z) per VBlank, kept
    // from the last VBlank the pack was moving. The player itself is steering
    // into a wall, so its own motion is not along the road.
    static int32_t px[16],pz[16];static bool have;static double hx,hz=1.0;
    {double sx=0,sz=0;int n=0;
     for(int i=1;i<16;i++){int32_t x,z;std::memcpy(&x,me+i*0x448+0x0C,4);std::memcpy(&z,me+i*0x448+0x14,4);
         double dx=x-px[i],dz=z-pz[i];if(have&&dx*dx+dz*dz<2000.0*2000.0){sx+=dx;sz+=dz;n++;}px[i]=x;pz[i]=z;}
     double len=std::sqrt(sx*sx+sz*sz);if(n>=4&&len>5.0*n){hx=sx/len;hz=sz/len;}have=true;}
    if(GetFileAttributesW(trigger)==INVALID_FILE_ATTRIBUTES)return;
    uint32_t pc=psx_compiled_irq_resume_pc();if(pc<0x8001C408u||pc>=0x8001C428u)return;   // not between frames yet
    DeleteFileW(trigger);
    static const int blocks[][2]={{0x0C,0x18},{0xB8,0x124},{0x1B0,0x1C8},{0x1D4,0x1E0},{0x1F8,0x204},{0x310,0x31C},{0x32C,0x334},{0x370,0x37C}};
    // Per-rider world positions in the copied blocks: x,y,z triples, precise (x1024) except 0x0C.
    static const int precise[]={0xB8,0xC4,0xD0,0xDC,0xE8,0xF4,0x1D4,0x1F8,0x310};
    auto shift=[](uint8_t*p,int32_t dx,int32_t dz){int32_t x,z;std::memcpy(&x,p,4);std::memcpy(&z,p+8,4);x+=dx;z+=dz;std::memcpy(p,&x,4);std::memcpy(p+8,&z,4);};
    for(int i=1;i<16;i++){uint8_t*a=me+i*0x448;
        for(auto&b:blocks)std::memcpy(a+b[0],me+b[0],b[1]-b[0]);
        double fwd=300.0+200.0*((i-1)/4),side=150.0*((i-1)%4-1.5);
        int32_t dx=(int32_t)(hx*fwd-hz*side),dz=(int32_t)(hz*fwd+hx*side);
        shift(a+0x0C,dx,dz);for(int o:precise)shift(a+o,dx*1024,dz*1024);}
    psx_mod_counter_add("rr.test.pileup",1);
}
// Test-only display hook (RR_TEST_GFX set): rr_gfx.trigger beside the runtime
// holds commands, run at the next VBlank and then deleted: "<row> <dir>" steps
// a Display row through change_graphics (the in-game menu's own path), "depth
// <0|1>" switches the renderer's PGXP depth buffer. Inert without the flag.
static void test_gfx(){
    static int on=-1;static wchar_t trigger[32768];
    if(on<0){on=std::getenv("RR_TEST_GFX")!=nullptr;if(on){DWORD n=GetModuleFileNameW(nullptr,trigger,32768);auto*s=n?std::wcsrchr(trigger,L'\\'):nullptr;if(s)std::wcscpy(s+1,L"rr_gfx.trigger");else on=0;}}
    if(!on)return;
    FILE*f=_wfopen(trigger,L"rb");if(!f)return;
    char line[64];while(std::fgets(line,sizeof line,f)){int a=0,b=1;
        if(std::sscanf(line,"depth %d",&a)==1)gl_renderer_set_pgxp_depth(a);
        else if(std::sscanf(line,"posttime %d",&a)==1)gl_renderer_rr_post_time(a);   // post-effect pass timing (runtime.log)
        else if(std::sscanf(line,"%d %d",&a,&b)>=1&&!change_graphics(a,b))psx_mod_counter_add("rr.test.gfx_failed",1);
        psx_mod_counter_add("rr.test.gfx",1);}
    std::fclose(f);DeleteFileW(trigger);
}
// Hybrid CPUs (Intel 12th gen and later): keep the game thread on performance
// cores and out of EcoQoS. Windows otherwise moves it to efficiency cores,
// especially when the window is not focused: a 16-rider pile-up then drops to
// ~43 Hz instead of holding 60. The process opts out of execution-speed
// throttling and this (game) thread selects the CPU sets of the highest
// efficiency class. A no-op when all cores share one class. RR_CPU_SETS=0 (or
// RR_PERF=0, the A/B switch for all 0.15 pile-up work) skips it.
// Entry points are looked up at run time (Windows 10+; older headers lack them).
static void prefer_performance_cores(){
    static bool done;if(done)return;done=true;
    static const char*const opt_out[]={"RR_CPU_SETS","RR_PERF"};
    for(const char*name:opt_out)if(auto*e=std::getenv(name);e&&e[0]=='0')return;
    HMODULE k=GetModuleHandleW(L"kernel32.dll");if(!k)return;
    struct Throttle{ULONG version,mask,state;}speed{1,1,0};   // *_POWER_THROTTLING_EXECUTION_SPEED, not throttled
    using SetInfo=BOOL(WINAPI*)(HANDLE,int,void*,DWORD);
    if(auto f=(SetInfo)(void*)GetProcAddress(k,"SetProcessInformation"))f(GetCurrentProcess(),4/*ProcessPowerThrottling*/,&speed,sizeof speed);
    if(auto f=(SetInfo)(void*)GetProcAddress(k,"SetThreadInformation"))f(GetCurrentThread(),3/*ThreadPowerThrottling*/,&speed,sizeof speed);
    using GetSets=BOOL(WINAPI*)(void*,ULONG,ULONG*,HANDLE,ULONG);using SelectSets=BOOL(WINAPI*)(HANDLE,const ULONG*,ULONG);
    auto get=(GetSets)(void*)GetProcAddress(k,"GetSystemCpuSetInformation");auto select=(SelectSets)(void*)GetProcAddress(k,"SetThreadSelectedCpuSets");
    if(!get||!select)return;
    static unsigned char info[64*1024];ULONG len=0;if(!get(info,sizeof info,&len,GetCurrentProcess(),0))return;
    // SYSTEM_CPU_SET_INFORMATION: Size, Type, then CpuSet {Id, Group, LogicalProcessorIndex, CoreIndex,
    // LastLevelCacheIndex, NumaNodeIndex, EfficiencyClass, ...}.
    // Only cores the process may run on (a user-set affinity wins): selecting
    // sets outside it made Windows schedule the thread badly (-7% on E-cores).
    DWORD_PTR allowed=0,system=0;if(!GetProcessAffinityMask(GetCurrentProcess(),&allowed,&system))return;
    ULONG ids[256];int n=0;unsigned char top=0,low=255;
    for(int pass=0;pass<2;pass++)for(ULONG off=0;off+20<=len;){
        ULONG size,type,id;std::memcpy(&size,info+off,4);std::memcpy(&type,info+off+4,4);std::memcpy(&id,info+off+8,4);
        if(size<20)break;
        unsigned short group;std::memcpy(&group,info+off+12,2);unsigned char lp=info[off+14],eff=info[off+18];
        bool usable=group==0&&lp<sizeof(DWORD_PTR)*8&&(allowed>>lp&1);
        if(type==0/*CpuSetInformation*/){if(pass==0){if(eff>top)top=eff;if(eff<low)low=eff;}else if(eff==top&&usable&&n<256)ids[n++]=id;}
        off+=size;
    }
    if(top!=low&&n>0&&select(GetCurrentThread(),ids,(ULONG)n))psx_mod_counter_add("rr.cpu.performance_cores",n);
}
void hud_edit_scene(bool paused);   // hud_editor.cpp: the centre of the HUD is the pause menu now
void gameplay_tick(bool racing,bool paused);   // gameplay_editor.cpp: the F2 editor's Gameplay values
void pc_tick(bool racing,bool paused){
    prefer_performance_cores();
    load();if(!loaded)return;
    // Online the game-state writes below run from the emulated VBlank instead
    // (pc_guest_start / pc_guest_tick, netplay_session.cpp); cheats are off.
    const bool online=netplay();
    {static bool loading_set;if(!loading_set&&!online){loading_set=true;apply_loading();}}
    gate_load_accel(paused);
    load();if(!loaded)return;auto now=SDL_GetTicks();
    test_pileup(racing&&!paused);
    test_gfx();
    if(!online){apply_detail();apply_draw();cheats_tick(racing);gameplay_tick(racing,paused);}
    auto*r=memory_get_ram_ptr();uint32_t ctx=0,page=0;std::memcpy(&ctx,r+(0x8009c5c8&RR_RAM_MASK),4);std::memcpy(&page,r+(0x8009c5b8&RR_RAM_MASK),4);
    intro_skip(ctx,page);
    // The pause menu sets the race flag to 3 (as loading does) but the race
    // frame and its HUD stay on screen behind it: keep the race HUD layout.
    native_ui_scene(racing||paused,page==1&&ctx>=0x80099000&&ctx<=0x80099500,options.aspect);
    hud_edit_scene(paused);
    voice_tick();
    mods_tick(racing);   // texture / sound / model packs (mod_assets.cpp)
    music_tick(racing,paused);
    GlScaleInfo info{};
    if(!applied&&window()&&gl_renderer_scale_info(&info)){
        set_window_icon(window());
        apply_render(options.resolution,options.aa);
        // game.toml carries the same values; set here too so both always agree.
        if(options.aa)apply_post_aa(options.aa);if(options.scanlines)apply_scanlines(options.scanlines);
        apply_filter(options.filter);apply_post();
        apply_correction(options.texture_correction);
        if(!online){apply_aspect(options.aspect);apply_motion(options.motion);}   // online: pc_guest_start
        if(options.fullscreen)SDL_SetWindowFullscreen(window(),true);
        if(options.discord&&app_id[0])presence_start(app_id);applied=true;
        // One line in runtime.log: the display settings this run started with (player reports, test lanes).
        std::printf("rr-display: resolution %d, anti-aliasing %d, filter %d, precise vertices %d, draw distance %d, model detail %d, effects %d/%d/%d/%d, shadow %d, scanlines %d, frame rate %d, hdr %d\n",
            options.resolution,options.aa,options.filter,options.texture_correction,options.draw,options.detail,
            options.post[0],options.post[1],options.post[2],options.post[3],options.shadow,options.scanlines,options.motion,options.hdr);std::fflush(stdout);
    }
    if(last_tick&&racing&&!paused&&!cheats_active()&&!gameplay_active()){auto delta=now-last_tick;if(delta<=250){race_ms+=delta;if(race_ms>300000)race_ms=300000;total_ms+=delta;dirty=true;}}
    last_tick=now;
    if(racing){award(RR_A_FIRST_RIDE);if(race_ms>=300000)award_total(RR_A_REGULAR,true);if(total_ms>=3600000)award_total(RR_A_HOUR1,true);if(total_ms>=18000000)award_total(RR_A_HOUR5,true);
        if(!paused&&options.motion==2)award(RR_A_FPS120);if(!paused&&options.aspect!=0)award(RR_A_WIDE);}
    // RecompLauncher (recomp_launcher.cpp): what is unlocked already, and any cheat, the game's own cheat screen included.
    {static bool began,casual;if(!began){began=true;rl_start();for(int i=0;i<RR_ACH_COUNT;i++)if(unlock[i])tell(i,false);}
     if(rl_on()&&!casual){uint32_t typed;std::memcpy(&typed,r+(RC_UNLOCK_WORD&RR_RAM_MASK),4);if(typed||cheats_active()||gameplay_active()){casual=true;rl_casual("cheats");}}}
    career_watch();race_feats();race_results();
    {static bool counted;if(!counted){counted=true;award_counts(false);}}   // earlier progress, also after an update
    if(now-last_flush>=15000){if(!racing)career_check();flush();last_flush=now;}
    // A promotion waits for its save: looked for every second, so one saved just before the game is closed counts as earned now.
    else if(!racing){static uint64_t looked;bool due=false;for(int i=0;i<RR_ACH_COUNT;i++)due|=career_rose[i]&&told[i]!=2;if(due&&now-looked>=1000){looked=now;career_check();}}
    presence_context(racing?(paused?2:1):0);
}
// Reserve live scale capacity once, before context creation. The backend owns
// allocation limits, VRAM resampling and GL-thread synchronization. Original
// never enters this branch. No guest clock, timing or machine state is changed.
extern "C" int __real_gl_renderer_init_context(SDL_Window*);
extern "C" int __wrap_gl_renderer_init_context(SDL_Window*w){
    // Scale 9 (4K) covers every Render resolution step; supersampling chosen
    // before the start reserves what it draws, up to 3840 lines (the renderer
    // still clamps to the GPU's size and memory limits). Supersampling picked
    // later in game is limited to the surface reserved here.
    if(rrpc::rider_options().menu){auto&o=rrpc::graphics_options();int s=rr_render_scale(o.resolution,o.aa);
#ifndef __ANDROID__
        if(s<9)s=9;
#endif   // phones: only the chosen resolution (a 4K reserve is ~160 MB of a phone GPU's memory)
        
        if(const char*e=std::getenv("RR_ALLOC_SCALE")){int v=std::atoi(e);if(v>=1&&v<=rr_ss_max_scale)s=v;}
        gr_set_scale(s);gl_renderer_set_dynamic_resolution(1);}
    return __real_gl_renderer_init_context(w);
}
// Online: first-frame settings once the game's VBlank handler runs, and the
// level-of-detail / draw-distance tables five times a second, from the
// emulated VBlank (netplay_session.cpp net_guest_tick), so both PCs write
// them on the same guest frame.
void pc_guest_start(){load();apply_loading();apply_motion(options.motion);apply_aspect(options.aspect);}
void pc_guest_tick(){load();apply_detail();apply_draw();}
void personal_touch(){load();award(RR_A_NAME);}
int achievement_count(){return RR_ACH_COUNT;}
const char* achievement_name(int i){
    if(i<0||i>=RR_ACH_COUNT)return "";if(!rr_achievements[i].points)return rr_achievements[i].name;
    static char named[RR_ACH_COUNT][40];if(!named[i][0])std::snprintf(named[i],sizeof named[i],"%s (%d)",rr_achievements[i].name,rr_achievements[i].points);return named[i];}
const char* achievement_description(int i){return i>=0&&i<RR_ACH_COUNT?rr_achievements[i].help:"";}
bool achievement_unlocked(int i){load();return i>=0&&i<RR_ACH_COUNT&&unlock[i]!=0;}
int achievements_unlocked(){load();int n=0;for(int i=0;i<RR_ACH_COUNT;i++)n+=unlock[i]!=0;return n;}
void achievement_progress(int i,char*out,int cap){
    load();out[0]=0;if(i<0||i>=RR_ACH_COUNT)return;const auto&a=rr_achievements[i];
    if(i==RR_A_REGULAR)std::snprintf(out,cap,"Riding: %u/300 sec",(unsigned)(race_ms/1000));
    else if(a.progress==RR_P_FINISHES)std::snprintf(out,cap,"Finished: %d/%d",finishes<a.goal?finishes:a.goal,a.goal);
    else if(a.progress==RR_P_WINS)std::snprintf(out,cap,"Wins: %d/%d",wins<a.goal?wins:a.goal,a.goal);
    else if(a.progress==RR_P_MODES)std::snprintf(out,cap,"Modes: %d/%d",rr_mode_count(modes),a.goal);
    else if(a.progress==RR_P_HOURS){unsigned m=(unsigned)(total_ms/60000),g=(unsigned)a.goal*60;std::snprintf(out,cap,"Riding: %u/%u min",m<g?m:g,g);}
}
// Locks every achievement and clears all progress (the PC menu's Reset, the
// launcher's own reset writes the same file while the game is closed). The
// file is first copied to achievements.ini.bak.
bool reset_achievements(){
    load();if(!loaded)return false;wchar_t backup[32768];std::swprintf(backup,32768,L"%ls.bak",achievements);CopyFileW(achievements,backup,FALSE);
    race_ms=total_ms=0;finishes=wins=modes=0;for(auto&u:unlock)u=0;for(auto&t:told)t=0;for(auto&c:career_rose)c=false;dirty=true;flush();psx_mod_counter_add("rr.achievement.reset",1);return !dirty;
}
unsigned racing_seconds(){load();return (unsigned)(race_ms/1000);}
bool discord_configured(){load();return app_id[0]!=0;}
const char* discord_status(){load();return !app_id[0]?"Needs application ID":presence_status();}
const wchar_t* settings_file(){load();return settings;}
bool cycle_performance(){load();int next=(options.performance+1)%3;if(!write_int(L"system",L"performance",next,settings))return false;options.performance=next;rr_stall_set_mode(next);return true;}
bool toggle_discord(){load();if(!app_id[0])return false;bool next=!options.discord;if(!write_int(L"discord",L"enabled",next,settings))return false;
    if(next&&!presence_start(app_id)){write_int(L"discord",L"enabled",0,settings);return false;}if(!next)presence_stop();options.discord=next;return true;}
}

extern "C" SDL_Window*SDLCALL __real_SDL_CreateWindow(const char*,int,int,SDL_WindowFlags);
extern "C" SDL_Window*SDLCALL __wrap_SDL_CreateWindow(const char*title,int width,int height,SDL_WindowFlags flags){
 if(rrpc::rider_options().menu){int a=rrpc::graphics_options().aspect;const unsigned n[]={4,16,21},d[]={3,9,9};psx_mod_set_fixed_display_aspect(n[a],d[a]);height=width*d[a]/n[a];}
 return __real_SDL_CreateWindow(title,width,height,flags);
}
// ---- More road loaded ahead (owner, 25 Nov: draw distance and detail at their best "without a loss in
// performance ... we wouldn't be limiting ourselves to ps1 limitations") ----
// The game streams the world (STREAM*.STR, 16 KB blocks) into a pool of 16 KB slots and reads the road
// ahead until the pool is full: the pool's size is the only limit on how far ahead the road is loaded
// (work/private/claude/streaming-research/static.md, live.md). The pool manager is a static struct
// (*0x8005ACBC = 0x800CE5B8): +0xA38 the pool's base, +0xA58 the slot count, 36-byte slot records from
// +0x2C (room for 64), and per race (RASHCDI 0x8005D410) the ranges: one player 0-29 (+0xA40 / +0xA44)
// with the music streamer on 30-31 (+0xA50 / +0xA54), two players 0-15 and 16-31 (+0xA48 / +0xA4C).
// The pool (32 slots, 512 KB) is taken once, at boot, from the game's heap (RASHCDI 0x8005D368, malloc
// 0x8001447C); a race has about 11 KB of that heap free.
// On by default since 21 Dec (owner: "fix the memory limit. I dont want to be emulating that anymore");
// [display] road_ahead=0 (or RR_ROAD_AHEAD=0) is the PS1's memory. Offline: the runtime's 8 MB main RAM is switched on at
// boot (as the PS1 dev kits had; retail is 2 MB mirrored), the pool's allocation is served at
// 0x80200000 above the retail 2 MB (64 slots, 1 MB: the game's own heap keeps the 512 KB it no longer
// gives the pool), and at each race's start the game's 32-slot ranges become 64: one player 0-61 with
// the music on 62-63, two players 0-31 and 32-63. The new slots' records are made as the game's own
// builder (RASHCDI 0x8005D38C) makes them. Online never (both PCs must match).
namespace {
constexpr uint32_t kList=0x80300000u,kListEnd=kList+0xA000u;   // the roadside lists, below
constexpr uint32_t kRingStock=2000,kRingBig=7000;   // __wrap_func_8001447C
constexpr uint32_t kPoolMgrPtr=0x8005ACBC,kBigPool=0x80200000u,kPoolCallRet=0x8005D370u;constexpr int kBigSlots=64;
int road_ahead_setting(){
    static const int on=[]{const char*e=std::getenv("RR_ROAD_AHEAD");if(e)return e[0]=='1'?1:0;
        wchar_t path[32768],ini[32768];DWORD n=GetModuleFileNameW(nullptr,path,32768);if(!n||n>=32768)return 0;
        auto*slash=std::wcsrchr(path,L'\\');if(!slash)return 0;std::wcscpy(slash+1,L"..\\launcher.ini");GetFullPathNameW(path,32768,ini,nullptr);
        return GetPrivateProfileIntW(L"display",L"road_ahead",1,ini)==1?1:0;}();
    return on;
}
uint32_t mem_word(uint32_t a){uint32_t v=0;const uint32_t o=a&0x7fffff;if(psx_ram_8mb_active()||o<0x200000)std::memcpy(&v,memory_get_ram_ptr()+o,4);return v;}
bool big_lists_on(){return psx_ram_8mb_active()&&mem_word(0x800CD6D4)==kList;}
}
// ---- Two players drawn as one player is (owner, 18 Dec: split screen "one for one" with solo) ----
// The PS1 game drew less with two players, to hold its frame rate. Four places, all in the drawing code:
//  - scenery detail (exe 0x80035680): the far detail layers stop at 4800 instead of 9600 (s4);
//  - riders and bikes 129-767 from the camera (race code 0x80067DEC): the solo branch turns on the real
//    shadow (flag 0x80, the mesh's list at +0x2C) for the object and what is attached to it (the rider on the
//    bike), and counts them in +9 bits 4-5; the two-player branch (0x80067EA0) only flags the object: a flat blob;
//  - the shadow itself (exe 0x80025E88): the real one for one player, a flat blob for two (fast_timing.py
//    match_solo makes that test ask rr_two_player_match);
//  - model levels: the camera is further back (lod_percent above).
// Online is the same two-player race: every build does this, with no setting, so all PCs stay in step.
// RR_TWO_PLAYER_STOCK=1 (tests, offline) keeps the PS1's two-player drawing.
namespace rrpc {
bool two_player_match(){
    static const bool stock=[]{const char*e=std::getenv("RR_TWO_PLAYER_STOCK");return e&&e[0]=='1';}();
    if(stock&&!psx_netplay_active())return false;
    const uint32_t cfg=mem_word(0x8005B2F8);return cfg>=0x80010000u&&cfg<0x801FFFC0u&&mem_word(cfg+0x30)==2;
}
extern "C" int rr_two_player_match(void){return two_player_match()?1:0;}
// World detail tried and left alone (20 Dec): the road sections' detailed layer (flags at +52 of 0x800D87EC, 4 bits a
// piece) is drawn within 9,600 of the 12,400 the road has. Raising the limits in exe 0x80035680 hung far cars in the
// air (the game reads the flags too); setting them for the drawing only took the walls off far houses. No gain seen.
void match_solo_observe(uint32_t pc,CPUState*c){
    static uint32_t pending=0;
    if(pc==0x80068468u||pc==0x80068C6Cu||pc==0x80068CF8u||pc==0x80035958u||pc==0x80035E30u)far_observe(pc,c);
    if(pc!=0x800356D4u&&pc!=0x80035958u&&pc!=0x80035E30u&&pc!=0x80067EA0u&&pc!=0x80067EC0u)return;
    if(!c)return;
    if(pc==0x80035958u){if(c->gpr[4]<2)cars_full(c->gpr[4]);return;}   // a0: the view
    if(pc==0x80035E30u){cars_restore(c->gpr[20]);return;}   // s4: the view just drawn
    if(pc==0x800356D4u){if(c->gpr[20]==4800&&two_player_match())c->gpr[20]=9600;
        return;}
    const uint32_t obj=c->gpr[19];
    if(pc==0x80067EA0u){pending=c->gpr[23]!=3&&two_player_match()?obj:0;return;}   // type 3: the same branch in solo
    if(!pending)return;
    const bool ours=pending==obj;pending=0;if(!ours)return;
    const auto ok=[](uint32_t p){return !(p&3)&&((p>=0x80010000u&&p<RR_RAM_TOP)||(p>=0x9F000000u&&p<0x9F100000u));};   // 0x9F: the 3D riders' models
    const auto has=[&](uint32_t o){const uint32_t mesh=mem_word(o);return ok(mesh)&&(mesh>=0x9F000000u?c->read_word(mesh+0x2C):mem_word(mesh+0x2C))!=0;};
    uint32_t flags=mem_word(obj+0x24)&~0x80u,n=0;
    if(has(obj)){flags|=0x80u;n=1;}
    psx_mod_write_word(obj+0x24,flags);
    for(uint32_t i=0;i<2;i++){const uint32_t part=mem_word(obj+0x38+8*i);
        if(ok(part)&&mem_word(part+0x64)&&has(part)){psx_mod_write_word(part+0x24,mem_word(part+0x24)|0x80u);n++;}}
    psx_mod_write_byte(obj+9,(uint8_t)(((mem_word(obj+8)>>8)&0xCFu)|(n<<4)));
}
}
extern "C" void __real_psx_ram_apply_size_request(void);
extern "C" void rr3d_reserve_memory(void);extern "C" void own_bike_reserve(void);
extern "C" void __wrap_psx_ram_apply_size_request(void){
    rrpc::far_reserve();own_bike_reserve();   // Big Game: your own bike in another rank's race (rider_enhancements.cpp)
    rr3d_reserve_memory();   // Road Rash 3D riders (rr3d_race.h; online only when every PC has them)
    if(road_ahead_setting()&&!psx_netplay_active()){psx_mod_set_main_ram_8mb(1);std::printf("rr-world: 8 MB main RAM (more road loaded ahead)\n");std::fflush(stdout);}
    __real_psx_ram_apply_size_request();
}
// The game's malloc: the pool's one allocation (from RASHCDI 0x8005D368) is served above 2 MB.
extern "C" void __real_func_8001447C(CPUState*);
// The buffer a frame's polygons are written into: one from start-up to exit, 60 x 2,000 bytes (0x8001C0EC). When it is
// full the game waits for the GPU, and with every rider's full model that halved its own frame rate (56 to 35 a second),
// so a race gets one of 7,000. Only a race: the menus need the heap (22 Dec: with the big one there all the time their
// boxes and button pictures no longer fitted). Taken when the race makes its road pool, handed back when that is let go;
// the stock one stays allocated. Set up as 0x8001C0F4 does: base, next free, the GPU's place, the last polygon's place.
constexpr uint32_t kArenaPtr=0x8005B470u;
static uint32_t ring_big=0,ring_stock=0,ring_count=kRingBig;
// The end of the ring in use (its last place at 0x8001C0F4 is one polygon, 60 bytes, before it).
extern "C" uint32_t rr_ring_top(void){
    const uint32_t arena=mem_word(kArenaPtr);if((arena&0xFFE00000u)!=0x80000000u)return 0;
    const uint32_t base=mem_word(arena+0xF0);return base?base+60u*(base==ring_big?ring_count:kRingStock):0;
}
// Whether the frame just built may be drawn straight from the ring (dma_fast.py rr_ref_nodes) while the game builds the next:
// only when the ring holds three times what is still to be drawn, so the next one cannot reach it. Asked at each draw list.
extern "C" int rr_gw_busy(void);extern "C" void rr_gw_drain(void);
extern "C" int rr_ring_ref(uint32_t*lo,uint32_t*hi){
    static uint32_t base0=0,end0=0,flight=0;static const bool off=[]{const char*e=std::getenv("RR_LIST_REF");return e&&*e=='0';}();
    const uint32_t arena=mem_word(kArenaPtr);if(off||(arena&0xFFE00000u)!=0x80000000u){base0=0;return 0;}
    const uint32_t base=mem_word(arena+0xF0)&0xFFFFFFu,size=rr_ring_top()-mem_word(arena+0xF0),end=mem_word(arena+0x10C)&0xFFFFFFu;
    if(!base||size<60u||end<base||end>base+size){base0=0;return 0;}
    const uint32_t used=(end+size-end0)%size;const bool same=base==base0;base0=base;end0=end;
    if(!same||used*3u>size)return 0;
    if(!rr_gw_busy())flight=0;
    flight+=used;if(flight*3u>size){rr_gw_drain();flight=used;}
    *lo=base;*hi=base+size;return 1;
}
static void ring_use(uint32_t base,uint32_t count){
    const uint32_t arena=mem_word(kArenaPtr),at=base&0xFFFFFFu,last=(base+count*60u-60u)&0xFFFFFFu;
    psx_mod_write_word(arena+0xF0,base);psx_mod_write_word(arena+0x10C,at);
    psx_mod_write_word(0x800D75B0u,at);psx_mod_write_word(0x800D75B4u,at);
    psx_mod_write_word(0x8005B4DCu,last);psx_mod_write_word(0x8005B4D0u,last);
}
extern "C" void __wrap_func_8001447C(CPUState*c){
    const bool fresh=!c->pc||c->pc==0x8001447Cu;
    if(fresh&&rrpc::field_alloc(c))return;   // Thrash's big races (thrash_field.cpp)
    if(fresh&&c->gpr[31]==kPoolCallRet&&psx_ram_8mb_active()&&c->gpr[4]<=(uint32_t)kBigSlots<<14){
        // The race's polygon buffer comes from the heap room the pool gave up.
        uint32_t many=0;
        if(const uint32_t at=ring_big?0:rrpc::field_ring(&many)){ring_count=many;ring_big=at;ring_stock=mem_word(mem_word(kArenaPtr)+0xF0);ring_use(at,many);psx_mod_counter_add("rr.draw.ring_field",1);}
        else if(!ring_big&&!psx_netplay_active()){const uint32_t ret=c->gpr[31];c->gpr[4]=kRingBig*60u;__real_func_8001447C(c);
            if(c->pc==ret&&c->gpr[2]){ring_count=kRingBig;ring_big=c->gpr[2];ring_stock=mem_word(mem_word(kArenaPtr)+0xF0);ring_use(ring_big,kRingBig);psx_mod_counter_add("rr.draw.ring_big",1);}
            else psx_mod_counter_add("rr.draw.ring_stock",1);
            c->gpr[31]=ret;}
        c->gpr[2]=kBigPool;c->pc=c->gpr[31];psx_mod_counter_add("rr.world.pool_high",1);
        std::printf("rr-world: stream pool at 0x%08X (%u slots of 16 KB)\n",kBigPool,(unsigned)kBigSlots);std::fflush(stdout);return;}
    __real_func_8001447C(c);
}
// The game's free: our pool is never handed to its heap.
extern "C" void __real_func_800144B8(CPUState*);
extern "C" void __wrap_func_800144B8(CPUState*c){
    if((!c->pc||c->pc==0x800144B8u)&&c->gpr[4]>=kBigPool&&c->gpr[4]<kBigPool+((uint32_t)kBigSlots<<14)){
        if(ring_big){const uint32_t big=ring_big,ret=c->gpr[31];ring_big=0;ring_use(ring_stock,kRingStock);if(!rrpc::field_owns(big)){c->gpr[4]=big;__real_func_800144B8(c);c->gpr[31]=ret;}psx_mod_counter_add("rr.draw.ring_back",1);}
        c->pc=c->gpr[31];return;}
    if((!c->pc||c->pc==0x800144B8u)&&((c->gpr[4]&0xFFF00000u)==0x9F000000u||rrpc::field_owns(c->gpr[4]))){c->pc=c->gpr[31];return;}   // mod memory (rr3d_race.h): never the game's heap
    __real_func_800144B8(c);
}
// ---- Roadside lists out of the PS1's memory (21 Dec) ----
// The game keeps big roadside pieces (kinds 4 and 5) back to back in one 8,344 byte block with 18 handles, and small
// ones (kind 6) in 24 places on its heap. Its numbers (kind << 5 | place) have room for 32 of each, and the last two
// (0x1E, 0x1F) mean other things in places, so 30 are used. The lists are used
// through their descriptors (+0 in use, +4 first free, +8 top one, base at +12 / +28) and the walk table at 0x800CE4D0
// {base, stride, count, top}, so an empty list can be moved: into the 8 MB map, above the road pool. It is done when the
// game asks for a place (0x8008CDF4 a0 = kind; 0x800A2630 / 0x800A2448 make a kind 4 / 5), before the first piece.
// The room word 0x800D1814 becomes "is there a place"; each piece gets its own handle (+4), at the end of the making
// (0x800A27B4 / 0x800A25B8, a1), and the 18-handle table's first-free word stays 0. The handles start a multiple of 24
// from the old table: the game divides by 24 when one is let go, and never stores what comes out (it is above 0).
namespace {
constexpr uint32_t kList5=kList+0x6000u,kHandles=kList+0x10000u+((0x800D1664u-(kList+0x10000u))%24u);
constexpr uint32_t kSize4=0x254,kSize5=0x1C4,kTop5=kList5+31u*kSize5;
bool list_empty(uint32_t desc){return !mem_word(desc)&&!mem_word(desc+4)&&(int32_t)mem_word(desc+8)<0;}
void list_clear(uint32_t at,uint32_t n){for(uint32_t i=0;i<n;i+=4)psx_mod_write_word(at+i,0);}
void lists_move(){
    if(mem_word(0x800CD6D4)==0x800D1818u&&mem_word(0x800CE5A4)==0x800D36ECu&&mem_word(0x800CE510)==0x800D1818u&&mem_word(0x800CE520)==0x800D36ECu&&list_empty(0x800CD6C8)&&list_empty(0x800CE598)){
        list_clear(kList,32*kSize4);list_clear(kList5,32*kSize5);list_clear(kHandles,64*24);
        psx_mod_write_word(0x800CD6D4,kList);psx_mod_write_word(0x800CE510,kList);psx_mod_write_word(0x800CE5A4,kTop5);psx_mod_write_word(0x800CE520,kTop5);
        psx_mod_counter_add("rr.world.lists_big",1);}
    // The small ones (kind 6) stay in their 24 places: the game also chains them by place through a second table
    // (0x800D5CF8, 24 entries on its heap), and a 25th place wrote past it: a race hung in 0x8008DE6C (21 Dec).
}
}
namespace rrpc {
void lists_observe(uint32_t pc,CPUState*c){
    if(pc!=0x8008CDF4u&&pc!=0x800A2630u&&pc!=0x800A2448u&&pc!=0x800A27B4u&&pc!=0x800A25B8u)return;
    if(!c||!psx_ram_8mb_active())return;
    static const bool off=[]{const char*e=std::getenv("RR_LISTS_STOCK");return e&&e[0]=='1';}();
    if(pc==0x800A27B4u||pc==0x800A25B8u){const uint32_t o=c->gpr[5];
        if(!big_lists_on()||o<kList||o>=kListEnd)return;
        const uint32_t place=mem_word(o+0xAC)&0x1Fu;psx_mod_write_word(o+4,kHandles+24u*(place+(pc==0x800A25B8u?32u:0u)));return;}
    const uint32_t kind=pc==0x8008CDF4u?c->gpr[4]:pc==0x800A2630u?4u:5u;if(kind<4||kind>5)return;
    if(!off)lists_move();
    if(!big_lists_on())return;
    psx_mod_write_word(0x800D1660,0);
    psx_mod_write_word(0x800D1814,(int32_t)mem_word((kind==4?0x800CD6C8u:0x800CE598u)+8)<29?0x4000u:0u);
}
// Every VBlank: a race's fresh 32-slot ranges become 64 (only with the pool at kBigPool).
void big_world_tick(){
    if(!psx_ram_8mb_active())return;
    const uint32_t m=mem_word(kPoolMgrPtr);if(m<0x80010000u||m>=0x801FF000u)return;
    if(mem_word(m+0xA38)!=kBigPool||mem_word(m+0xA58)!=32)return;
    const uint32_t a40=mem_word(m+0xA40),a44=mem_word(m+0xA44),a48=mem_word(m+0xA48),a4c=mem_word(m+0xA4C),a50=mem_word(m+0xA50),a54=mem_word(m+0xA54);
    const bool one=a40==0&&a44==29&&a50==30&&a54==31,two=a40==0&&a44==15&&a48==16&&a4c==31&&a50==0&&a54==0;
    if(!one&&!two)return;
    for(int i=32;i<kBigSlots;i++){const uint32_t e=m+0x2C+36u*(uint32_t)i;
        psx_mod_write_word(e,0);psx_mod_write_word(e+4,(uint32_t)i);psx_mod_write_word(e+0x0C,kBigPool+((uint32_t)i<<14));
        psx_mod_write_word(e+0x10,0);psx_mod_write_word(e+0x14,0);psx_mod_write_word(e+0x18,0);psx_mod_write_word(e+0x20,0);}
    if(one){psx_mod_write_word(m+0xA44,kBigSlots-3);psx_mod_write_word(m+0xA50,kBigSlots-2);psx_mod_write_word(m+0xA54,kBigSlots-1);}
    else{psx_mod_write_word(m+0xA44,kBigSlots/2-1);psx_mod_write_word(m+0xA48,kBigSlots/2);psx_mod_write_word(m+0xA4C,kBigSlots-1);}
    psx_mod_write_word(m+0xA58,kBigSlots);psx_mod_counter_add(one?"rr.world.pool_64_1p":"rr.world.pool_64_2p",1);
}
}
// Cheats (GameShark codes, unlock flags); cheats_tick runs from pc_tick.
#include "cheats_runtime.h"
