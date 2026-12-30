/* Independently authored presentation extensions, LGPL-2.1-or-later.
 * Native font functions and all glyphs are compiled/read from the owner's
 * game. This source contains addresses/interfaces, not game instructions.
 * Options are read beside the local executable. Original has no options file.
 */
#include "ram_range.h"
#include "thrash_field.h"
#include "cpu_state.h"
#include <algorithm>
#include <utility>
#include "mod_plugins.h"
#include "rider_enhancements.h"
#include "solo_modes.h"
#include "route_test.h"
#include "native_ui.h"
#include "taunt_voices.h"
#include "controls_screen.h"
#include "owner_assets.h"
#include "netplay_session.h"
#include "game_editor.h"
#include "demo_courses.h"
#include "jailbreak_you.h"
#include "showroom.h"
#include "pc_services.h"
#include <windows.h>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <cstdio>
#include <cwchar>
#include <cmath>
extern "C" void __real_func_8002CDC8(CPUState*);
extern "C" void __real_debug_server_cyc_observe(uint32_t);
extern "C" CPUState* debug_cpu_ptr;
namespace rrpc{void match_solo_observe(uint32_t pc,CPUState*c);void roadside_observe(uint32_t pc,CPUState*c);void lists_observe(uint32_t pc,CPUState*c);}   // pc_services.cpp
extern "C" uint8_t* memory_get_ram_ptr(void);
static rrpc::RiderOptions options;static bool initialized;
static wchar_t options_path[32768],launcher_path[32768];
struct FontSpan {uint32_t sp,start,arena;int x,y;};
static FontSpan spans[16];
// [riders] keys of the game-only look kinds (owner_assets.h RR_LOOK_JACKET..), with the seat after.
static const wchar_t*rr_look_key(int k){static const wchar_t*keys[]={L"jacket",L"trousers",L"gloves",L"boots",L"helmet",L"skin",L"jacketpat",L"trouserspat",L"helmetpat",L"barsfor",
    L"lifefull",L"lifemid",L"lifelow",L"lifeflash",L"bikefull",L"bikemid",L"bikelow",L"bikeflash"};
    static_assert(sizeof keys/sizeof*keys==RR_LOOK_ALL-RR_LOOK_KINDS,"one key a kind");return k>=RR_LOOK_KINDS&&k<RR_LOOK_ALL?keys[k-RR_LOOK_KINDS]:L"";}
static bool name_valid(const char*s){
    size_t n=std::strlen(s);if(!n||n>8)return false;bool letter=false;
    for(size_t i=0;i<n;i++){char c=s[i];if(c!=' ')letter=true;
        if(!((c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')||std::strchr(" '-_.",c)))return false;
    }return letter;
}
static void load_options(){
    if(initialized)return;initialized=true;
    wchar_t path[32768];DWORD n=GetModuleFileNameW(nullptr,path,32768);if(!n||n>=32768)return;
    wchar_t*slash=wcsrchr(path,L'\\');if(!slash)return;wcscpy(slash+1,L"rider-options.ini");
    wcscpy(options_path,path);wcscpy(slash+1,L"..\\launcher.ini");GetFullPathNameW(path,32768,launcher_path,nullptr);
    options.menu=GetPrivateProfileIntW(L"pc",L"in_game_menu",0,options_path)!=0;
    // PC keys the launcher lets the player choose (SDL scancode names; empty = none).
    {wchar_t v[24];GetPrivateProfileStringW(L"pc",L"menu_key",L"F6",v,24,options_path);for(int i=0;i<24;i++)options.menu_key[i]=v[i]<128?(char)v[i]:'?';
     GetPrivateProfileStringW(L"pc",L"music_key",L"F7",v,24,options_path);for(int i=0;i<24;i++)options.music_key[i]=v[i]<128?(char)v[i]:'?';}
    if(!options.menu){options.original_rate=GetPrivateProfileIntW(L"original",L"frame_rate",0,options_path);if(options.original_rate<0||options.original_rate>2)options.original_rate=0;
        options.original_quit=GetPrivateProfileIntW(L"original",L"esc_quits",0,options_path)!=0;}
    options.names=GetPrivateProfileIntW(L"riders",L"rename",0,options_path)!=0;
    options.hd=GetPrivateProfileIntW(L"display",L"hd_ui",1,launcher_path)!=0;
    for(int i=0;i<2;i++){wchar_t key[12];swprintf(key,12,L"voice%d",i+1);options.voice[i]=GetPrivateProfileIntW(L"audio",key,0,launcher_path);if(options.voice[i]<0||options.voice[i]>27)options.voice[i]=0;}
    options.large=GetPrivateProfileIntW(L"hud",L"larger_text",0,options_path)!=0;
    options.random_riders=GetPrivateProfileIntW(L"riders",L"random",0,launcher_path)!=0;   // Time Trial's random riders, off by default
    for(int i=0;i<2;i++){const wchar_t*keys[]={L"paint",L"tag",L"outfit",L"colour"};int*values[]={options.paint,options.tag,options.outfit,options.colour};
        for(int k=0;k<RR_LOOK_KINDS;k++){wchar_t key[12];swprintf(key,12,L"%ls%d",keys[k],i+1);int v=GetPrivateProfileIntW(L"riders",key,0,launcher_path);values[k][i]=v>0&&v<rr_look_count(k)?v:0;}
        for(int k=RR_LOOK_KINDS;k<RR_LOOK_ALL;k++){wchar_t key[16];swprintf(key,16,L"%ls%d",rr_look_key(k),i+1);int v=GetPrivateProfileIntW(L"riders",key,0,launcher_path);options.more[k-RR_LOOK_KINDS][i]=rr_look_valid(k,v)?v:0;}
        // Saved before Colours had Custom (17 Dec): part colours over Original become Custom.
        bool parts=false;for(int k=RR_LOOK_JACKET;k<=RR_LOOK_HELMET2;k++)if(options.more[k-RR_LOOK_KINDS][i])parts=true;
        if(parts&&!options.colour[i])for(int v=1;v<rr_look_count(RR_LOOK_COLOUR);v++)if(rr_colour_custom(v)){options.colour[i]=v;break;}}
    for(unsigned i=0;i<2;i++){
        wchar_t text[64],key[8];swprintf(key,8,L"name%u",i+1);
        GetPrivateProfileStringW(L"riders",key,i?L"Player2":L"Player1",text,64,options_path);size_t len=wcslen(text);
        bool ascii=len<=8;for(size_t j=0;ascii&&j<len;j++){if(text[j]>127)ascii=false;options.name[i][j]=(char)text[j];}
        // Blank (the phone app's first settings) or not usable: the default. save_rider_options refuses
        // a name like that, and with it every other change (Rider look's Left / Right, 19 Dec).
        if(!ascii||!name_valid(options.name[i])){std::memset(options.name[i],0,9);std::strcpy(options.name[i],i?"Player2":"Player1");}
    }
    // Online: both seats' names, voices and looks and the host's larger labels,
    // from the session setup both PCs exchanged (netplay_session.cpp).
    if(rrpc::netplay())if(const auto*s=rrpc::net_session()){
        options.names=s->seat[0].rename||s->seat[1].rename;
        for(int i=0;i<2;i++){const auto&seat=s->seat[i];std::memset(options.name[i],0,9);if(seat.rename)std::memcpy(options.name[i],seat.name,9);
            options.voice[i]=seat.voice;options.paint[i]=seat.paint;options.tag[i]=seat.tag;options.outfit[i]=seat.outfit;options.colour[i]=seat.colour;
            for(auto&m:options.more)m[i]=0;for(int k=0;k<RR_LOOK_OUTFIT_COLOURS;k++)options.more[k][i]=seat.part[k];}   // the HUD bars' colours are not exchanged: off online
        if(s->larger_text>=0)options.large=s->larger_text!=0;
    }
    rrpc::native_ui_config(options.menu,options.hd);
#ifdef RR_PRIVATE_EXPERIMENT
    // Private test binaries can compare options without modifying installs.
    options.large=getenv("RR_CLEAR_TEXT")&&*getenv("RR_CLEAR_TEXT")=='1';
    for(unsigned i=0;i<2;i++){const char*p=getenv(i?"RR_RIDER_NAME2":"RR_RIDER_NAME1");if(p&&name_valid(p)){options.names=true;std::strcpy(options.name[i],p);}}
#endif
}
namespace rrpc {
RiderOptions& rider_options(){load_options();return options;}
bool save_rider_options(const RiderOptions&next){
    if(netplay())return false;   // online the session's choices apply; settings change between sessions
    if(!options.menu||!options_path[0]||!launcher_path[0])return false;
    for(unsigned i=0;i<2;i++)if(!name_valid(next.name[i]))return false;
    bool ok=true;const wchar_t*paths[]={options_path,launcher_path};
    for(auto path:paths){
        ok=WritePrivateProfileStringW(L"display",L"hd_ui",next.hd?L"1":L"0",path)&&ok;
        for(int i=0;i<2;i++){wchar_t key[12],value[12];swprintf(key,12,L"voice%d",i+1);swprintf(value,12,L"%d",next.voice[i]);ok=WritePrivateProfileStringW(L"audio",key,value,path)&&ok;}
        ok=WritePrivateProfileStringW(L"hud",L"larger_text",next.large?L"1":L"0",path)&&ok;
        ok=WritePrivateProfileStringW(L"riders",L"rename",next.names?L"1":L"0",path)&&ok;
        ok=WritePrivateProfileStringW(L"riders",L"random",next.random_riders?L"1":L"0",path)&&ok;
        for(int i=0;i<2;i++){const wchar_t*keys[]={L"paint",L"tag",L"outfit",L"colour"};const int*values[]={next.paint,next.tag,next.outfit,next.colour};
            for(int k=0;k<RR_LOOK_KINDS;k++){wchar_t key[12],value[12];swprintf(key,12,L"%ls%d",keys[k],i+1);swprintf(value,12,L"%d",values[k][i]);ok=WritePrivateProfileStringW(L"riders",key,value,path)&&ok;}
            for(int k=RR_LOOK_KINDS;k<RR_LOOK_ALL;k++){wchar_t key[16],value[12];swprintf(key,16,L"%ls%d",rr_look_key(k),i+1);swprintf(value,12,L"%d",next.more[k-RR_LOOK_KINDS][i]);ok=WritePrivateProfileStringW(L"riders",key,value,path)&&ok;}}
        for(unsigned i=0;i<2;i++){wchar_t key[8],text[9]{};swprintf(key,8,L"name%u",i+1);for(unsigned j=0;next.name[i][j];j++)text[j]=next.name[i][j];ok=WritePrivateProfileStringW(L"riders",key,text,path)&&ok;}
        // Flushing a profile cache has no string-copy result to validate.
        WritePrivateProfileStringW(nullptr,nullptr,nullptr,path);
    }if(ok)rrpc::native_ui_config(next.menu,next.hd);return ok;
}
}
static bool range(uint32_t p,uint32_t n){uint32_t o=p&0x1fffffff;
    return (p<RR_RAM_SIZE||(p>=0x80000000u&&p<RR_RAM_TOP)||(p>=0xA0000000u&&p<0xA0000000u+RR_RAM_SIZE))&&n<=RR_RAM_SIZE-o;
}
static uint32_t word(uint32_t p){p&=RR_RAM_MASK;auto*r=memory_get_ram_ptr();return r[p]|(uint32_t)r[p+1]<<8|(uint32_t)r[p+2]<<16|(uint32_t)r[p+3]<<24;}
static int16_t half(uint32_t p){p&=RR_RAM_MASK;auto*r=memory_get_ram_ptr();return (int16_t)(r[p]|(uint16_t)r[p+1]<<8);}
static void put_half(uint32_t p,int v){p&=RR_RAM_MASK;auto*r=memory_get_ram_ptr();r[p]=(uint8_t)v;r[p+1]=(uint8_t)(v>>8);}
static bool race(){uint32_t c=word(0x8005B2F8);return c>=0x80010000u&&range(c,0x40)&&memory_get_ram_ptr()[c&RR_RAM_MASK]==1;}
static uint8_t byte_at(uint32_t p){return memory_get_ram_ptr()[p&RR_RAM_MASK];}
// Custom names wherever a player is named (Custom names on). All text goes
// through 0x8002CDC8 (string pointer in a1); the string-id wrappers 0x8002CD78
// and 0x8002CB08 keep their caller at sp+0x18 / sp+0x2C.
//  Race overlay (RASHCDG, races and their results): the Player 1/2 strings
//  (ids 30/31 race names, 162/163 result rows, 171/172 two-player tables), the
//  names under the health bars (0x80061EE4 / 0x8005FB3C, also while paused) and
//  the player rows of the standings (0x800C5DF0: record+0x26, which for a player
//  is Player n, a Jail Break alias or a Five-O name). They are drawn from the
//  nine-byte Player 1/2 slots, which hold the custom name; actor IDs and
//  profiles stay stock.
//  Frontend (RASHCDF): the profile alias (status page 0x800746CC, menu panel
//  0x80072A3C); the save list (0x80071DEC) keeps the riders' names. The name is
//  written over the drawn string for that call only (lend_name/give_back).
//  Trophy Room: a Time Trial record's name entry starts with the custom name.
static bool race_overlay(){return word(0x800C6E98)==0x24A500A2u&&word(0x800C5F9C)==0x240500A9u;}
static bool frontend_overlay(){return word(0x80069D98)==0x25058C84u;}
static uint32_t text_origin(CPUState*c){
    uint32_t ra=c->gpr[31],sp=c->gpr[29];
    if(ra==0x8002CDB8&&range(sp+0x18,4))return word(sp+0x18);
    if((ra==0x8002CB88||ra==0x8002CC20)&&range(sp+0x2C,4))return word(sp+0x2C);
    return ra;
}
// The seat whose name this draw shows, or -1.
static int named_seat_any(CPUState*c,uint32_t origin,uint32_t table);
// Jail Break: only the YOU rider (jailbreak_you.cpp) is named; every stock
// alias keeps its own name, in races (mode bit 0x20) and on the frontend's
// profile panels (Jail Break campaigns: Continue's Alias line, status page).
static int named_seat(CPUState*c,uint32_t origin,uint32_t table){
    const int seat=named_seat_any(c,origin,table);if(seat<0)return seat;
    uint32_t cfg=word(0x8005B2F8);const bool jail=race_overlay()?range(cfg,8)&&(byte_at(cfg+4)&0x20):true;
    return jail&&rrpc::jail_stock_seat((unsigned)seat)?-1:seat;
}
static int named_seat_any(CPUState*c,uint32_t origin,uint32_t table){
    uint32_t cfg=word(0x8005B2F8),a1=c->gpr[5];unsigned players=range(cfg,0x34)?word(cfg+0x30):0;
    if(race_overlay()){
        if(origin==0x80061EE4)return c->gpr[16]<players?(int)c->gpr[16]:-1;
        if(origin==0x8005FB3C)return byte_at(cfg+6)<players?byte_at(cfg+6):-1;
        if(!range(table,173*4))return -1;
        if(origin==0x800C5FDC){
            // Team modes name the team here (169/170). The caller's s4 (saved by
            // 0x8002CB08 at sp+40) is the rider.
            uint32_t rider=word(c->gpr[29]+40);unsigned seat=range(rider,0x448)?(uint16_t)half(rider+0xAC):99;
            return seat<players&&a1!=word(table+169*4)&&a1!=word(table+170*4)?(int)seat:-1;
        }
        static const unsigned ids[]={30,162,171};
        for(int seat=0;seat<2;seat++)for(unsigned id:ids)if(a1==word(table+(id+seat)*4))return seat;
        return -1;
    }
    // The save list's profile names (0x80071DEC) stay the game's own: in Jail
    // Break each profile is named after the rider chosen for it (Switch, Kat ...),
    // which tells the saves apart; the custom name would make them all alike.
    if(frontend_overlay()&&((origin==0x800746CC&&word(0x80074674)==0x240500DAu)||
                            (origin==0x80072A3C&&word(0x800729FC)==0x0C01CAA0u)))return 0;
    return -1;
}
// Race overlay: the Player 1/2 slot holding the custom name (or, with names
// off, the stock text again where this code wrote a name).
static uint32_t written_at[2];static char written[2][9];
static uint32_t race_name(uint32_t table,int seat){
    uint32_t text=word(table+(30+seat)*4);if(!range(text,9))return 0;
    auto*r=memory_get_ram_ptr()+(text&RR_RAM_MASK);size_t len=std::strlen(options.name[seat]);
    if(std::memcmp(r,options.name[seat],len+1)){std::memset(r,0,9);std::memcpy(r,options.name[seat],len);}
    written_at[seat]=text;std::memcpy(written[seat],r,9);return text;
}
static void stock_names(uint32_t table){
    for(int seat=0;seat<2;seat++){uint32_t text=written_at[seat];
        if(!text||!range(table,32*4)||word(table+(30+seat)*4)!=text||!range(text,9))continue;
        auto*r=memory_get_ram_ptr()+(text&RR_RAM_MASK);
        if(!std::memcmp(r,written[seat],9)){char stock[9]="Player 1";stock[7]=(char)('1'+seat);std::memcpy(r,stock,9);}
        written_at[seat]=0;}
}
// Frontend: the name over the drawn string, the original bytes back once the
// call has returned (after the HD-font pass has read the text).
struct Loan{uint32_t at=0,sp=0;unsigned n=0;uint8_t saved[16];};static Loan loan;
static void give_back(){if(loan.at){std::memcpy(memory_get_ram_ptr()+(loan.at&RR_RAM_MASK),loan.saved,loan.n);loan={};}}
static bool lend_name(CPUState*c,int seat){
    uint32_t at=c->gpr[5];size_t len=std::strlen(options.name[seat]);if(!range(at,16))return false;
    give_back();auto*r=memory_get_ram_ptr()+(at&RR_RAM_MASK);size_t old=0;while(old<15&&r[old])old++;
    loan.at=at;loan.sp=c->gpr[29];loan.n=(unsigned)(old>len?old:len)+1;std::memcpy(loan.saved,r,loan.n);
    std::memset(r,0,loan.n);std::memcpy(r,options.name[seat],len);return true;
}
// Trophy Room name entry (RASHCDF): a Time Trial time that makes the course's
// top eight is named on a keyboard (buffer 0x80088C84, eight characters, '_'
// empty; cursor 0x80088DF0); END stores it in the record (0x80069BF0, spaces
// for '_'). When that keyboard appears untouched it starts with the custom
// name, cursor after it; the player can still change it. The same keyboard on
// the code-entry page (0x80069618) is left alone: this needs the pending record
// (course 0x800D80E0, player 0x800D80EB, time 0x800D81D8 + 36n, beating the
// course's eighth time at 0x80053A88 + 0xB0 * course + 0xA8).
static void record_name_entry(uint32_t origin){
    static uint64_t last,filled_at;static char filled[8];static uint32_t filled_len;
    if(origin!=0x800757C8||word(0x800757C0)!=0x0C00B2C2u||!frontend_overlay())return;   // the keyboard's SPC label
    auto*buffer=memory_get_ram_ptr()+(0x80088C84&RR_RAM_MASK);
    uint64_t now=rrpc::pc_ms();bool fresh=now-last>400;last=now;   // guest clock online
    if(!fresh){
        // The page resets its cursor when it starts; keep it after the name.
        if(filled_len&&now-filled_at<1000&&!word(0x80088DF0)&&!std::memcmp(buffer,filled,8))psx_mod_write_word(0x80088DF0,filled_len);
        return;
    }
    filled_len=0;
    unsigned seat=byte_at(0x800D80EB);int course=(int8_t)byte_at(0x800D80E0)-56;
    if(seat>1||!options.name[seat][0]||course<0||course>8)return;
    uint32_t time=word(0x800D81D8+seat*36);
    if(!time||time>=word(0x80053A88+course*0xB0+0xA8))return;
    if(std::memcmp(buffer,"________",8)||word(0x80088DF0))return;
    size_t len=std::strlen(options.name[seat]);
    for(size_t i=0;i<8;i++)buffer[i]=i<len&&options.name[seat][i]!=' '?options.name[seat][i]:'_';
    std::memcpy(filled,buffer,8);filled_len=(uint32_t)len;filled_at=now;
    psx_mod_write_word(0x80088DF0,filled_len);psx_mod_counter_add("rr.rider.record_name_prefills",1);
}
// Rider look, per seat (Rider look page; owner_assets.c rr_look_*). Nothing
// changes in a cop race (race mode byte *(0x8005B2F8)+4 bit 0: Five-O is 1):
// the cop keeps the game's look and only the name applies, as in taunt_voices.cpp.
//  Paint. An object with +0x24 bit 10 set (bit 11 clear; bit 11 is the game's
//  blink, a shared palette) draws with its own palette, slot k = +0x24 bits
//  12-17, which 0x800251E4 places at CLUT row 511 - k/3, x = x0 + (k % N) * M
//  + 640 (x0 half +0x70, N byte +0x74, M byte +0x76 of 0x80053254 + 0xB0 *
//  (players - 1); 1P and 2P: N 3, M 128). The bike is the rider record itself;
//  its paint entries (paint_mask below) get the preset hue in VRAM (GP0 0xA0).
//  The mapping is idempotent, so a savestate holding a painted palette is not
//  painted twice, and a palette the game uploads again is painted again.
//  Outfit and colours, not in Jail Break (mode bit 0x20; the character the
//  player chose stays): see dress_rider. Both rider models have the same
//  17/17/12/4 parts per LOD.
extern "C" void gpu_write_gp0(uint32_t);
// Our textures and palettes go to the graphics chip only between the game's own uploads (gpu_geometry.py GP0_FREE);
// otherwise the caller leaves everything as it is and does it next frame.
extern "C" int rr_gp0_free(void);
static bool upload_ok(){if(rr_gp0_free())return true;psx_mod_counter_add("rr.look.upload_waits",1);return false;}
extern "C" int gl_renderer_cpu_auth_dual(void);
extern "C" void gl_renderer_restage_vram_after_savestate(void);
// Palette rows and texture pages are only ever uploaded: read from gpu.c's array, no renderer sync (gpu_geometry.py VRAM_PEEK_CPU).
extern "C" uint16_t gpu_vram_peek_cpu(int,int);
static unsigned race_mode(){uint32_t c=word(0x8005B2F8);return range(c,8)?byte_at(c+4):0;}
// A cop race (Five-O 1, Cops & Robbers 17). The game tests mode bit 1, which Jail Break's mode 33
// (Catch Petrovich, Rescue Spaz) has too; those are Jail Break races, so the YOU rider keeps their
// look there (owner, 30 Nov: in them the riders went back to Switch / Chops).
static bool cop_race(unsigned m){return (m&1)&&!(m&0x20);}
static uint32_t seat_record(unsigned seat){
    uint32_t base=word(0x8005B3A0);if(!range(base,16*0x448))return 0;
    for(unsigned i=0;i<16;i++)if((uint16_t)half(base+i*0x448+0xAC)==seat)return base+i*0x448;
    return 0;
}
//  Only the bike's paint changes. A bike palette is a row of colour ramps
//  (light to dark): chrome and tyres, body colours, decals, lights. The bike's
//  own 128x60 texture (texture table *(0x8005B2E4) + 12 * record +0x4A: tpage
//  +8, u +2, v +3; the wheels come from a shared texture) says how much of the
//  bike each entry covers. The paint is the ramp of 12+ entries, mostly
//  coloured (chroma 9+ of 31, saturation 35%+), covering the most of that
//  texture; ramps of 10+ entries of the same hue (within 25 degrees) with 30%+
//  of its coverage join it (two-tone bodywork). Those entries get the preset
//  hue, their saturation and brightness kept; greys, black, white, chrome,
//  decals and lights are left. Checked offline on every bike texture of the
//  disc (BBLEVEL1-3, BBLEVJBD/K, CRUISES1-3, SPORTS1-3): the white police bikes
//  have no such ramp and stay as they are. Ramps start where brightness rises,
//  so the choice is the same on a palette painted before (savestates).
struct Shade{int r,g,b,v,mn;};
static Shade shade(uint16_t c){Shade s{c&31,c>>5&31,c>>10&31,0,0};s.v=s.r>s.g?(s.r>s.b?s.r:s.b):(s.g>s.b?s.g:s.b);s.mn=s.r<s.g?(s.r<s.b?s.r:s.b):(s.g<s.b?s.g:s.b);return s;}
static bool coloured(const Shade&s){return s.v-s.mn>=9&&(s.v-s.mn)*100>=s.v*35;}
static double hue_of(const Shade&s){
    double d=s.v-s.mn,h=s.v==s.r?(s.g-s.b)/d:s.v==s.g?(s.b-s.r)/d+2:(s.r-s.g)/d+4;h*=60;return h<0?h+360:h;}
static double hue_gap(double a,double b){double d=std::fabs(a-b);return d>180?360-d:d;}
static bool paint_mask(const uint16_t*pal,unsigned m,const unsigned*use,bool*mask){
    struct Ramp{unsigned a,b,use,col;double sx,sy;};Ramp ramps[128];unsigned n=0;
    for(unsigned i=0;i<m;i++){
        Shade s=shade(pal[i]);bool start=!n;
        if(n){Shade p=shade(pal[i-1]);start=s.v>p.v+1||((pal[i]&0x7fff)==0)!=((pal[i-1]&0x7fff)==0)||(coloured(s)&&coloured(p)&&hue_gap(hue_of(s),hue_of(p))>45);}
        if(start)ramps[n++]={i,i,0,0,0,0};
        Ramp&r=ramps[n-1];r.b=i;r.use+=use[i];
        if(coloured(s)){double h=hue_of(s)*3.14159265358979/180;r.col+=use[i];r.sx+=std::cos(h)*use[i];r.sy+=std::sin(h)*use[i];}
    }
    int best=-1;for(unsigned i=0;i<n;i++){const Ramp&r=ramps[i];if(r.b-r.a+1>=12&&r.col&&r.col*2>=r.use&&(best<0||r.col>ramps[best].col))best=(int)i;}
    std::memset(mask,0,m);if(best<0)return false;
    auto hue=[](const Ramp&r){double h=std::atan2(r.sy,r.sx)*180/3.14159265358979;return h<0?h+360:h;};double h0=hue(ramps[best]);
    for(unsigned i=0;i<n;i++){const Ramp&r=ramps[i];
        bool join=(int)i==best||(r.b-r.a+1>=10&&r.col*2>=r.use&&r.col*10>=ramps[best].col*3&&hue_gap(hue(r),h0)<=25);
        if(join)for(unsigned j=r.a;j<=r.b;j++)mask[j]=true;}
    return true;
}
// Texels of the bike's own texture per palette index (8-bit texture page).
static bool bike_texels(uint32_t rec,unsigned*use){
    uint32_t table=word(0x8005B2E4);unsigned index=(uint16_t)half(rec+0x4A);uint32_t e=table+index*12;
    if(index>=64||!range(e,12))return false;unsigned tpage=(uint16_t)half(e+8);if((tpage>>7&3)!=1)return false;
    int tx=(int)(tpage&15)*64+byte_at(e+2)/2,ty=(int)(tpage>>4&1)*256+byte_at(e+3);if(tx+64>1024||ty+60>512)return false;
    std::memset(use,0,256*sizeof*use);
    for(int y=0;y<60;y++)for(int x=0;x<64;x++){uint16_t w=gpu_vram_peek_cpu(tx+x,ty+y);use[w&255]++;use[w>>8]++;}
    return true;
}
static uint16_t paint_entry(uint16_t c,int hue){
    Shade s=shade(c);if(s.v<=2||s.v==s.mn)return c;int r,g,b,v=s.v,mn=s.mn;
    int f=hue%60,d=((v-mn)*f+30)/60,t=mn+d,q=v-d;
    switch(hue/60%6){case 0:r=v;g=t;b=mn;break;case 1:r=q;g=v;b=mn;break;case 2:r=mn;g=v;b=t;break;case 3:r=mn;g=q;b=v;break;case 4:r=t;g=mn;b=v;break;default:r=v;g=mn;b=q;}
    return (uint16_t)((c&0x8000)|r|g<<5|b<<10);
}
struct Seen{uint32_t rec;int x,y;unsigned index;uint16_t written[128],original[128];bool mask[128],valid;};static Seen seen[2];
// Paint back to Original (the showroom steps through it): the game's own palette
// again, only while the row still holds what paint_bike wrote.
static void unpaint_bike(uint32_t rec){
    Seen&c=seen[rec==seat_record(0)?0:1];if(!c.valid||c.rec!=rec)return;
    uint16_t now[128];for(unsigned i=0;i<128;i++)now[i]=gpu_vram_peek_cpu(c.x+(int)i,c.y);
    if(!std::memcmp(now,c.original,256)||std::memcmp(now,c.written,256))return;
    if(!upload_ok())return;
    gpu_write_gp0(0xA0000000u);gpu_write_gp0((uint32_t)c.y<<16|(uint32_t)c.x);gpu_write_gp0(1u<<16|128u);
    for(unsigned i=0;i<128;i+=2)gpu_write_gp0(c.original[i]|(uint32_t)c.original[i+1]<<16);
    std::memcpy(c.written,c.original,256);psx_mod_counter_add("rr.look.paint_restores",1);
}
static void paint_bike(uint32_t rec,unsigned players,int hue){
    uint32_t w24=word(rec+0x24),t=0x80053254+0xB0*(players-1);if(!(w24&0x400)||(w24&0x800))return;
    unsigned k=w24>>12&63,n=byte_at(t+0x74),m=byte_at(t+0x76);if(!n||!m||m>128)return;
    int x=half(t+0x70)+(int)(k%n*m)+640,y=511-(int)(k/3);if(x<0||x+(int)m>1024||y<0)return;
    // The paint entries, worked out again whenever the palette is not the one
    // written last (a new race, the game's own upload, a savestate).
    Seen&c=seen[rec==seat_record(0)?0:1];uint16_t now[128],want[128];
    for(unsigned i=0;i<m;i++)now[i]=gpu_vram_peek_cpu(x+(int)i,y);
    unsigned index=(uint16_t)half(rec+0x4A);
    // Another texture on the same palette (the showroom's Kaffe bike): the game's own colours stay the original.
    const bool retex=c.valid&&c.rec==rec&&c.x==x&&c.y==y&&c.index!=index&&!std::memcmp(now,c.written,m*2);
    if(!c.valid||c.rec!=rec||c.x!=x||c.y!=y||c.index!=index||std::memcmp(now,c.written,m*2)){
        static unsigned use[256];uint16_t own[128];std::memcpy(own,retex?c.original:now,m*2);c={rec,x,y,index,{},{},{},false};std::memcpy(c.original,own,m*2);   // the game's own palette
        if(!bike_texels(rec,use)||!paint_mask(c.original,m,use,c.mask)){std::memcpy(c.written,now,m*2);c.valid=true;psx_mod_counter_add("rr.look.paint_none",1);return;}
        c.valid=true;psx_mod_counter_add("rr.look.paint_masks",1);
    }
    bool same=true;
    for(unsigned i=0;i<m;i++){want[i]=c.mask[i]?paint_entry(c.original[i],hue):c.original[i];same=same&&want[i]==now[i];}
    if(!same&&!upload_ok())return;
    std::memcpy(c.written,want,m*2);
    if(same)return;
    gpu_write_gp0(0xA0000000u);gpu_write_gp0((uint32_t)y<<16|(uint32_t)x);gpu_write_gp0(1u<<16|m);
    for(unsigned i=0;i<m;i+=2)gpu_write_gp0(want[i]|(uint32_t)(i+1<m?want[i+1]:0)<<16);
    psx_mod_counter_add("rr.look.paint_writes",1);
    // Online (netplay dual raster) the software VRAM is the authority and the
    // OpenGL picture is presentation only: the upload above reached the
    // authority (identical on both PCs) but the GL picture kept the stock
    // palette. Re-stage CPU VRAM into the GL surface (presentation only; once
    // per palette change).
    if(rrpc::netplay()&&gl_renderer_cpu_auth_dual()){gl_renderer_restage_vram_after_savestate();psx_mod_counter_add("rr.look.paint_restage",1);}
}
// A palette slot's VRAM row (as paint_bike): x, y and width m; false if out of range.
static bool palette_xy(unsigned k,unsigned players,int&x,int&y,unsigned&m){
    uint32_t t=0x80053254+0xB0*(players-1);unsigned n=byte_at(t+0x74);m=byte_at(t+0x76);if(!n||!m||m>128)return false;
    x=half(t+0x70)+(int)(k%n*m)+640;y=511-(int)(k/3);return x>=0&&x+(int)m<=1024&&y>=0;
}
//  Paint schemes (rr_paint_scheme): the bike in one of the game's own bike
//  palettes. Every race uploads the BBLEVEL*.TEX palette bank into slots 0-28,
//  and its six bike palettes (0-3, 13, 27) are the same in every file, so the
//  chosen slot's colours are copied into the player's own bike slot: no AI bike
//  changes, and the showroom's Original puts the bike's own colours back
//  (unpaint_bike). Bike textures share one ramp layout, so a scheme fits every
//  rideable bike (the white police bikes are never the player's).
static void paint_bike_scheme(uint32_t rec,unsigned players,int scheme){
    uint32_t w24=word(rec+0x24);if(!(w24&0x400)||(w24&0x800)||scheme<0||scheme>28)return;
    int x,y,sx,sy;unsigned m,m2;if(!palette_xy(w24>>12&63,players,x,y,m)||!palette_xy((unsigned)scheme,players,sx,sy,m2)||m2!=m)return;
    Seen&c=seen[rec==seat_record(0)?0:1];uint16_t now[128],want[128];
    for(unsigned i=0;i<m;i++){now[i]=gpu_vram_peek_cpu(x+(int)i,y);want[i]=gpu_vram_peek_cpu(sx+(int)i,sy);}
    const unsigned index=(uint16_t)half(rec+0x4A);
    const bool retex=c.valid&&c.rec==rec&&c.x==x&&c.y==y&&c.index!=index&&!std::memcmp(now,c.written,m*2);   // as paint_bike
    if(!c.valid||c.rec!=rec||c.x!=x||c.y!=y||c.index!=index||std::memcmp(now,c.written,m*2)){uint16_t own[128];std::memcpy(own,retex?c.original:now,m*2);c={rec,x,y,index,{},{},{},true};std::memcpy(c.original,own,m*2);}   // the game's own palette
    // What is plain black on the bike stays black (22 Dec: two schemes have a colour there, a square round each exhaust).
    for(unsigned i=0;i<m;i++)if(!shade(c.original[i]).v)want[i]=c.original[i];
    const bool same=!std::memcmp(now,want,m*2);if(!same&&!upload_ok())return;
    std::memcpy(c.written,want,m*2);
    if(same)return;
    gpu_write_gp0(0xA0000000u);gpu_write_gp0((uint32_t)y<<16|(uint32_t)x);gpu_write_gp0(1u<<16|m);
    for(unsigned i=0;i<m;i+=2)gpu_write_gp0(want[i]|(uint32_t)(i+1<m?want[i+1]:0)<<16);
    psx_mod_counter_add("rr.look.scheme_writes",1);
    if(rrpc::netplay()&&gl_renderer_cpu_auth_dual())gl_renderer_restage_vram_after_savestate();
}
//  Outfit (gang and rank, owner_assets.c outfits): the player's rider object
//  (record +0x38) gets that body's model table entry (0x800CE1B0 + 16 * model,
//  id 0x96 DeSades / 0x9F Kaffe Boys; +8 = -1 so the per-view LOD swap
//  0x8001298C loads its mesh next frame), the outfit's texture set (+0x4A) and
//  the build (+0x4C) of an AI rider of that rank, else of that body, when one
//  is in the race. Colours: the chosen palette slot's colours (the outfit's own
//  rank colours by default) are copied into the player's own palette slot, so
//  no AI rider changes; the player's original colours come back with Original.
//  Spaz (outfit set RR_SPAZ_SET, owner_assets.c rr_spaz_look): the Side Car
//  passenger's jumpsuit sheet (LECT 151) is loaded only with the Jail Break
//  texture files. When a race has it, the game's own texture table entry is
//  used. Otherwise the sheet goes from the owner's disc into the fourth slot of
//  texture page 0x9E (x 896, y 436, 64x60 words; empty in every race and menu
//  VRAM dump checked, and written only while it is empty or already holds the
//  sheet) and the unused table entry 19 (id 255) points at it. His own 128
//  colours go into the player's palette slot: his sheet is drawn for them, not
//  for the gangs' palettes, so Colours tints his own colours to the chosen
//  scheme's main colour instead (skin and black kept; a grey scheme greys him).
//  A two-player race fills that slot with traffic: there his sheet goes where the
//  Road Rash 3D riders' do (rr3d_race.h rr3d_spaz).
static const wchar_t*disc_path(){
    static wchar_t path[32768];if(!path[0]){wchar_t exe[32768];DWORD n=GetModuleFileNameW(nullptr,exe,32768);wchar_t*s=n?wcsrchr(exe,L'\\'):nullptr;if(!s)return nullptr;wcscpy(s+1,L"..\\game-disc.bin");GetFullPathNameW(exe,32768,path,nullptr);}
    return path;
}
static int spaz_set(){
    const uint32_t table=word(0x8005B2E4);if(!range(table,34*12))return -1;
    for(unsigned i=0;i<34;i++)if(i!=19&&byte_at(table+i*12)==RR_SPAZ_TEXTURE)return (int)i;
    const unsigned char*tex;const uint16_t*pal;if(!rr_spaz_look(disc_path(),&tex,&pal)){psx_mod_counter_add("rr.look.spaz_no_disc",1);return -1;}
    const uint32_t e=table+19*12,e18=table+18*12;const int X=896,Y=436;
    if(byte_at(e)!=0xFF&&byte_at(e)!=RR_SPAZ_TEXTURE){psx_mod_counter_add("rr.look.spaz_no_entry",1);return -1;}
    bool ours=true,empty=true;
    for(int y=0;y<60&&(ours||empty);y++)for(int x=0;x<64;x++){const uint16_t v=gpu_vram_peek_cpu(X+x,Y+y),want=(uint16_t)(tex[y*128+2*x]|tex[y*128+2*x+1]<<8);if(v!=want)ours=false;if(v)empty=false;}
    if(!ours){
        if(!empty){psx_mod_counter_add("rr.look.spaz_no_room",1);return -1;}
        if(!upload_ok())return -1;
        gpu_write_gp0(0xA0000000u);gpu_write_gp0((uint32_t)Y<<16|(uint32_t)X);gpu_write_gp0(60u<<16|64u);
        for(int i=0;i<128*60;i+=4)gpu_write_gp0((uint32_t)tex[i]|(uint32_t)tex[i+1]<<8|(uint32_t)tex[i+2]<<16|(uint32_t)tex[i+3]<<24);
        psx_mod_counter_add("rr.look.spaz_uploads",1);
        if(rrpc::netplay()&&gl_renderer_cpu_auth_dual())gl_renderer_restage_vram_after_savestate();
    }
    // As the game's entries for page 0x9E: id, slot in page, u, v, 0, VRAM x, tpage, and entry 18's last word.
    const uint8_t want[12]={RR_SPAZ_TEXTURE,3,0,180,0,0,0x80,0x03,0x9E,0x00,byte_at(e18+10),byte_at(e18+11)};
    for(unsigned i=0;i<12;i++)if(byte_at(e+i)!=want[i])psx_mod_write_byte(e+i,want[i]);
    return 19;
}
#include "rr3d_race.h"   // Road Rash 3D riders (Players 1 and 2)
// Big Game: your own bike in a race of another rank (owner, 20 Dec: "it doesn't keep hold of your bought bike and
// just puts you on a LT bike"). A race loads only its own rank's bikes, so a Grunt bike had its own number and was
// drawn as a Lieutenant's. The bike's mesh and sheet come from the player's disc (rr_showroom_bike), the mesh in mod
// memory in a free entry of the model table, the sheet in the fourth slot of texture page 0x9F (x 960, y 436) with
// table entry 20, written only while empty or already ours. One player, never online; AI riders keep theirs.
static uint32_t own_bike_mem;constexpr uint32_t kOwnBikeBuf=0x2000;
extern "C" void own_bike_reserve(void){if(!own_bike_mem&&!rrpc::netplay())own_bike_mem=psx_mod_memory_alloc(2*kOwnBikeBuf,16);}   // two buffers: a new bike goes into the one not being drawn. pc_services.cpp, at memory init
// 1 in place, 0 not now (the picture is being drawn), -1 not possible.
namespace rrpc{int own_bike(int rank,int kind,int sheet){
    constexpr uint32_t ID=RR3D_MODEL_ID+2u,TID=RR3D_TEXTURE_ID+2u;constexpr int X=960,Y=436,ENT=20;
    const uint32_t base=word(0x8005B3A0),table=word(0x8005B2E4);if(!own_bike_mem||netplay()||!range(base,16*0x448)||!range(table,34*12))return -1;
    uint32_t a=0;for(unsigned i=0;i<16&&!a;i++)if(!(uint16_t)half(base+i*0x448+0xAC))a=base+i*0x448;
    if(!a)return -1;const uint32_t now=word(a+0x60);if(now<0x800CE1B0u||now>=0x800CE1B0u+50*16||!range(word(a+4),24))return -1;
    static int shown=-1;const int want=rank*8+kind*2+sheet;
    if(word(now)==ID&&shown==want&&(uint16_t)half(a+0x4A)==ENT)return 1;
    const unsigned char*tex=nullptr,*geo=nullptr;unsigned size=0;
    if(!rr_showroom_bike(disc_path(),rank,kind,sheet,&tex,&geo,&size)||size+48>kOwnBikeBuf||(word(now)!=ID&&(lod_parts(now,0)<5||lod_parts(now,0)==~0u))){psx_mod_counter_add("rr.big.own_bike_no",1);return -1;}
    uint32_t slot=0;for(unsigned i=0;i<50&&!slot;i++)if(word(0x800CE1B0u+16u*i)==ID)slot=0x800CE1B0u+16u*i;
    for(int i=49;i>=0&&!slot;i--)if(!word(0x800CE1B0u+16u*i))slot=0x800CE1B0u+16u*i;
    const uint32_t e=table+ENT*12,e18=table+18*12;if(!slot||(byte_at(e)!=0xFF&&byte_at(e)!=TID)){psx_mod_counter_add("rr.big.own_bike_no",1);return -1;}
    // last: the sheet put there before. A new race clears the table entry but not the picture, and a different bike then
    // found the place taken (21 Dec: the bike could not be changed on a second visit to the showroom).
    static uint8_t last[128*60];static bool have_last=false;bool ours=true,empty=true,mine=have_last;
    for(int y=0;y<60&&mine;y++)for(int x=0;x<64;x++)if(gpu_vram_peek_cpu(X+x,Y+y)!=(uint16_t)(last[y*128+2*x]|last[y*128+2*x+1]<<8)){mine=false;break;}
    for(int y=0;y<60&&(ours||empty);y++)for(int x=0;x<64;x++){const uint16_t v=gpu_vram_peek_cpu(X+x,Y+y),w=(uint16_t)(tex[y*128+2*x]|tex[y*128+2*x+1]<<8);if(v!=w)ours=false;if(v)empty=false;}
    if(!ours){
        if(!empty&&!mine&&byte_at(e)!=TID){psx_mod_counter_add("rr.big.own_bike_no_room",1);return -1;}
        if(!upload_ok())return 0;
        gpu_write_gp0(0xA0000000u);gpu_write_gp0((uint32_t)Y<<16|(uint32_t)X);gpu_write_gp0(60u<<16|64u);
        for(int i=0;i<128*60;i+=4)gpu_write_gp0(le32_at(tex+i));}
    std::memcpy(last,tex,sizeof last);have_last=true;
    const uint8_t ent[12]={(uint8_t)TID,3,0,180,0,0,(uint8_t)X,(uint8_t)(X>>8),0x9F,0x00,byte_at(e18+10),byte_at(e18+11)};
    for(unsigned i=0;i<12;i++)if(byte_at(e+i)!=ent[i])psx_mod_write_byte(e+i,ent[i]);
    // The mesh as the race loader leaves it: the header's and each part's own addresses, then the part list and the one level of detail.
    std::vector<uint8_t> c(geo,geo+size);c.resize((size+3)&~3u);const uint32_t at=own_bike_mem+(word(slot)==ID&&word(slot+8)-own_bike_mem<kOwnBikeBuf?kOwnBikeBuf:0u),list=at+(uint32_t)c.size(),lods=list+20;
    const auto put=[&](unsigned o,uint32_t v){for(int k=0;k<4;k++)c[o+k]=(uint8_t)(v>>8*k);};
    const auto add=[&](unsigned chunk,unsigned o){const uint32_t v=le32_at(geo+chunk+o);if(v)put(chunk+o,v+at+chunk);};
    for(unsigned o:{0x20u,0x24u,0x28u,0x2Cu,0x30u})add(0,o);
    put(0x1C,TID);unsigned p=le32_at(geo+4);for(unsigned g=0;g<5&&p+0x18<=size;g++){add(p,0x14);psx_mod_write_word(list+4*g,at+p);p+=le32_at(geo+p+4);}
    for(unsigned i=0;i<c.size();i+=4)psx_mod_write_word(at+i,le32_at(c.data()+i));
    psx_mod_write_word(lods,at);psx_mod_write_word(lods+4,list);psx_mod_write_word(lods+8,p<size?at+p:0);
    psx_mod_write_word(slot,ID);psx_mod_write_byte(slot+4,1);psx_mod_write_byte(slot+6,1);psx_mod_write_word(slot+8,lods);psx_mod_write_word(slot+12,0);
    psx_mod_write_word(a+0x60,slot);psx_mod_write_half(a+0x4A,ENT);psx_mod_write_byte(a+8,0xFF);   // the game's LOD switch takes it up next frame
    shown=want;psx_mod_counter_add("rr.big.own_bike",1);return 1;
}}
// A scheme's main hue (degrees), from its coloured entries (skin and tan left
// out), weighted by colour strength; -1 when it has
// none (greys).
static int scheme_hue(const uint16_t*pal,unsigned m){
    double w[36]{};bool any=false;
    for(unsigned i=0;i<m;i++){const Shade s=shade(pal[i]);const int ch=s.v-s.mn;if(ch<4)continue;const double h=hue_of(s),sat=(double)ch/s.v;
        if(h>=5&&h<=50&&sat>=.12&&sat<=.62)continue;w[(int)(h/10)%36]+=ch;any=true;}
    if(!any)return -1;int best=0;for(int i=1;i<36;i++)if(w[i]>w[best])best=i;return best*10+5;}
namespace parts{void ramp_paint(const uint16_t*src,uint16_t*out,int first,int n,uint32_t rgb,int ref=0);}
// Outfit sheets that show skin, all in the palette's fourth band (entries 90-119):
// DeSades grunt, lieutenant, captain, police, Spaz. The Kaffe Boys are covered head to foot.
static bool shows_skin(uint32_t rider){const uint16_t set=(uint16_t)half(rider+0x4A);const uint32_t e=word(0x8005B2E4)+12u*set;
    if(set>=64||!range(e,12))return false;const uint8_t id=byte_at(e);return id==1||id==2||id==3||id==56||id==RR_SPAZ_TEXTURE||rr3d_spaz_by(rider);}
static void dress_rider(uint32_t rec,unsigned players,unsigned seat,int outfit,int colour,int skin){
    uint32_t base=word(0x8005B3A0),rider=word(rec+0x38);if(!range(rider,0x64)||!range(base,16*0x448))return;
    uint32_t r24=word(rider+0x24);if(!(r24&0x400)||(r24&0x800))return;
    int model=0,set=0,slot=-1,profile=0;bool dressed=rr_outfit_look(outfit,&model,&set,&slot,&profile)!=0,changed=false;
    const uint16_t*spaz_pal=nullptr;const bool outfit_is_spaz=dressed&&set==RR_SPAZ_SET;
    uint32_t rr3d_desc=0;   // Road Rash 3D rider (rr3d_race.h): its own model, sheet and colours; or Spaz's body copy
    bool ours=false;        // Spaz in the two-player slot
    if(outfit_is_spaz){set=spaz_set();if(set<0){set=rr3d_spaz(rider,players,seat,model,&rr3d_desc);ours=set>=0;}
        if(set<0||!rr_spaz_look(disc_path(),nullptr,&spaz_pal))dressed=false,spaz_pal=nullptr,slot=-1;}
    // A costume (owner, 23 Dec): a sheet of ours with its own colours on the game's body (rr3d_race.h rr3d_costume).
    // Colours and the part rows recolour it through its part map, as they do a Road Rash 3D rider; it has no skin row.
    const int costume=dressed&&set==RR_COSTUME_SET?rr_costume_index(outfit):-1;
    if(dressed&&set==RR_COSTUME_SET){const uint16_t*cp=nullptr;set=costume>=0&&rr_costume_look(costume,nullptr,&cp)?rr3d_costume(rider,players,seat,model,costume,&rr3d_desc):-1;ours=set>=0;
        if(set<0)dressed=false,rr3d_desc=0,slot=-1;else spaz_pal=cp;}
    if(dressed&&set==RR_RR3D_SET){rr3d_desc=rr3d_dress(rider,players,seat,outfit,&set,&spaz_pal);if(!rr3d_desc)dressed=false,spaz_pal=nullptr,slot=-1;}
    else if(!ours)rr3d_leave(seat);
    const bool is3d=rr3d_desc&&!outfit_is_spaz&&costume<0;
    // The rider as the race set it up (model, texture set, build), noted before
    // any outfit: Original puts it back (the showroom steps through Original).
    struct Own{uint32_t rec,rider,desc,build;uint16_t set;bool valid;};static Own own[2];Own&o0=own[seat&1];
    if(!o0.valid||o0.rec!=rec||o0.rider!=rider){o0={rec,rider,word(rider+0x60),word(rider+0x4C),(uint16_t)half(rider+0x4A),true};}
    if(!dressed&&o0.valid){
        if(word(rider+0x60)!=o0.desc){psx_mod_write_word(rider+0x60,o0.desc);psx_mod_write_byte(rider+8,0xFF);changed=true;}
        if((uint16_t)half(rider+0x4A)!=o0.set){psx_mod_write_half(rider+0x4A,o0.set);changed=true;}
        if(word(rider+0x4C)!=o0.build){psx_mod_write_word(rider+0x4C,o0.build);changed=true;}
        if(changed)psx_mod_counter_add("rr.look.outfit_restores",1);
    }
    if(dressed){
        const uint32_t body=0x800CE1B0u+16u*(unsigned)model,desc=rr3d_desc?rr3d_desc:body;const uint8_t id=model==3?0x96:0x9F;
        if(!is3d&&(!range(body,16)||(word(body)&0xFFFF)!=id)){psx_mod_counter_add("rr.look.outfit_no_model",1);return;}
        if(word(rider+0x60)!=desc){psx_mod_write_word(rider+0x60,desc);psx_mod_write_byte(rider+8,0xFF);changed=true;}
        if((uint16_t)half(rider+0x4A)!=(uint16_t)set){psx_mod_write_half(rider+0x4A,(uint16_t)set);changed=true;}
        uint32_t build=is3d?o0.build:0;   // a Road Rash 3D rider keeps the player's build
        for(int pass=0;pass<2&&!build;pass++)for(unsigned i=0;i<16&&!build;i++){uint32_t r=base+i*0x448,p=word(r+0x43C),o=word(r+0x38);
            if((uint16_t)half(r+0xAC)<players||!range(o,0x64)||!range(p,2))continue;
            if(pass?word(o+0x60)==body:byte_at(p+1)==profile)build=word(o+0x4C);}
        if(build&&word(rider+0x4C)!=build){psx_mod_write_word(rider+0x4C,build);changed=true;}
        if(changed)psx_mod_counter_add("rr.look.outfit_writes",1);
    }
    // Colours.
    int chosen=rr_colour_slot(colour);
    if(chosen==RR_BUILTIN_SLOT){   // White and red: the rider textures' own colours, from the disc
        const uint16_t*b=nullptr;if(!spaz_pal&&rr_builtin_colours(disc_path(),&b))spaz_pal=b;chosen=-1;}
    const int source=chosen>=0?chosen:dressed?slot:-1;
    struct Kept{uint32_t rec;int x,y;uint16_t original[128];bool valid;};static Kept kept[2];
    int dx,dy,sx,sy;unsigned m,m2;if(!palette_xy(r24>>12&63,players,dx,dy,m))return;
    if(seat<2)rr3d_preset[seat]=-1;
    Kept&k=kept[seat&1];uint16_t now[128],want[128];for(unsigned i=0;i<m;i++)now[i]=gpu_vram_peek_cpu(dx+(int)i,dy);
    if(!k.valid||k.rec!=rec||k.x!=dx||k.y!=dy){k.rec=rec;k.x=dx;k.y=dy;std::memcpy(k.original,now,m*2);k.valid=true;}   // a new race: its own colours
    if(spaz_pal&&(outfit_is_spaz||rr3d_desc||costume>=0)&&chosen>=0&&palette_xy((unsigned)chosen,players,sx,sy,m2)&&m2==m){   // a Road Rash 3D rider too (rr3d_race.h); a chosen scheme only: the outfit's slot 255 is no palette   // Spaz in a scheme: his own colours tinted
        uint16_t src[128];for(unsigned i=0;i<m;i++)src[i]=gpu_vram_peek_cpu(sx+(int)i,sy);const int h=scheme_hue(src,m);
        // The scheme goes on the clothes only, by part (parts_apply): faces, bare arms and tattoos share the
        // outfit's colours and were painted along (owner, 22 Dec).
        if((is3d||costume>=0)&&m==128&&seat<2){std::memcpy(want,spaz_pal,256);rr3d_preset[seat]=(int)rr3d_scheme_rgb(src);}   // a costume too: its own colours, the scheme through its part map
        else for(unsigned i=0;i<m;i++){const uint16_t c=spaz_pal[i];const Shade s=shade(c);   // his suit's three ramps (0-89) take the hue; skin, hair, black stay
            want[i]=i>=90||s.v<=2?c:h>=0?paint_entry(c,h):(uint16_t)((c&0x8000)|(s.v+s.mn)/2*0x421);}}
    else if(spaz_pal)std::memcpy(want,spaz_pal,m*2);
    else if(source>=0){if(!palette_xy((unsigned)source,players,sx,sy,m2)||m2!=m)return;for(unsigned i=0;i<m;i++)want[i]=gpu_vram_peek_cpu(sx+(int)i,sy);}
    else std::memcpy(want,k.original,m*2);
    // A gang's colours on an outfit with bare skin (21 Dec): the fourth band is cloth in some of them (blue, purple,
    // white skin). Then the outfit's own skin stays.
    if(chosen>=0&&!spaz_pal&&m==128&&shows_skin(rider)){
        const auto bare=[](const uint16_t*p){const Shade q=shade(p[100]);if(!q.v)return false;const double h=hue_of(q),sat=(double)(q.v-q.mn)/q.v;return h>=8&&h<=45&&sat>=.12&&sat<=.75;};
        if(!bare(want)){uint16_t own[128];bool have=dressed&&slot>=0&&palette_xy((unsigned)slot,players,sx,sy,m2)&&m2==m;
            for(unsigned i=0;i<m;i++)own[i]=have?gpu_vram_peek_cpu(sx+(int)i,sy):k.original[i];
            if(bare(own)){std::memcpy(want+90,own+90,60);psx_mod_counter_add("rr.look.skin_kept",1);}}}
    // Colours Custom: the Skin row recolours the skin band, its shading kept (the part rows go on top: parts_apply).
    if(rr_colour_custom(colour)&&m==128&&!is3d&&costume<0){const int rgb=rr_part_rgb(skin);if(rgb>=0&&shows_skin(rider)){parts::ramp_paint(want,want,90,30,(uint32_t)rgb);psx_mod_counter_add("rr.look.skin",1);}}
    if(!std::memcmp(now,want,m*2))return;
    if(!upload_ok())return;
    gpu_write_gp0(0xA0000000u);gpu_write_gp0((uint32_t)dy<<16|(uint32_t)dx);gpu_write_gp0(1u<<16|m);
    for(unsigned i=0;i<m;i+=2)gpu_write_gp0(want[i]|(uint32_t)(i+1<m?want[i+1]:0)<<16);
    psx_mod_counter_add("rr.look.colour_writes",1);
    if(rrpc::netplay()&&gl_renderer_cpu_auth_dual())gl_renderer_restage_vram_after_savestate();
}
// A few times a second while racing, from the host's event poll (rider_menu.cpp
// SDL_PollEvent hook, as pc_tick): the emulation thread, between guest blocks.
// The two-player HUD draws no text, so the text routine is no tick there.
// Online the host poll's timing differs between the PCs: look_guest_tick runs
// it from the emulated VBlank instead (netplay_session.cpp, every 12th).
static void look_apply();
// No blue flash on the players (owner, 5 Nov): in races with two or more human
// players the game blinks the human riders and bikes solid blue through the
// shared-palette bit (+0x24 bit 11, see Paint above), seen 4-25 frames in 60;
// AI riders never get it. Cleared every VBlank (native_ui.cpp
// __wrap_gpu_vblank_tick: a guest-defined point, so online PCs do the same).
void rrpc::unblink_players(){
    const uint32_t cfg=word(0x8005B2F8);if(!range(cfg,0x40)||memory_get_ram_ptr()[cfg&RR_RAM_MASK]!=1)return;   // racing
    if(memory_get_ram_ptr()[0x0D5D68]<2)return;   // human players (as pc_services.cpp race_results)
    for(unsigned seat=0;seat<2;seat++){const uint32_t rec=seat_record(seat);if(!rec)continue;
        const uint32_t obj=word(rec+0x38),b=word(rec+0x24);if(b&0x800)psx_mod_write_word(rec+0x24,b&~0x800u);
        if(range(obj,0x28)){const uint32_t o=word(obj+0x24);if(o&0x800)psx_mod_write_word(obj+0x24,o&~0x800u);}}
}
// The game can set the bit again between that VBlank and the draw, so it is
// also cleared as each human's bike / rider reaches the object draw 0x80067AC4
// (object in a0; see Draw distance in pc_services.cpp).
static void unblink_draw(uint32_t pc){
    if(pc!=0x80067AC4u||!debug_cpu_ptr)return;const uint32_t obj=debug_cpu_ptr->gpr[4];if(!range(obj,0x28))return;
    const uint32_t f=word(obj+0x24);if(!(f&0x800)||memory_get_ram_ptr()[0x0D5D68]<2)return;
    for(unsigned seat=0;seat<2;seat++){const uint32_t rec=seat_record(seat);if(rec&&(obj==rec||obj==word(rec+0x38))){psx_mod_write_word(obj+0x24,f&~0x800u);psx_mod_counter_add("rr.rider.unblinked",1);return;}}
}
static void random_page();
static void captains_apply(unsigned players);   // Everyone's a captain (cheat)
static void police_apply(unsigned players);     // Wanted: the AI riders as police
static void police_bikes(uint32_t base,unsigned players);   // Wanted: on the police bike
static uint64_t series_seed;   // Championship: one Random riders field for the series (solo_modes.cpp)
void rrpc::look_tick(){
    if(rrpc::netplay())return;
    load_options();
    random_page();   // every host frame: the Race Options row follows the page at once
    static uint64_t last;uint64_t now=GetTickCount64();if(now-last<200)return;last=now;
    look_apply();
}
void rrpc::look_guest_tick(){load_options();look_apply();}
// Rider colours of our own: the renderer's bank (tools/gpu_presentation.py own_colours), reached as the slots past the game's 48
// (tools/wide_riders.py). 0-5 Jail Break's six characters, 6 Spaz. The game's own slots are shared with traffic and people.
extern "C" void rr_own_colours(int,const uint16_t*);extern "C" int rr_own_colours_ready(void);
constexpr int kOwnColours=48,kOwnSpaz=6;
static void random_riders_apply(unsigned players);static void field_dress(unsigned players);
static void parts_apply(uint32_t rec,unsigned players,unsigned seat,unsigned o);   // part colours (end of file)
// Riders and bikes sorted by true depth (gpu_geometry.py RIDER_DEPTH, pc_services.cpp far_observe).
// RR_RIDER_DEPTH=0: the PS1's own order.
extern "C" void gl_renderer_set_pgxp_depth(int);
static void rider_depth_tick(){static const bool on=[]{const char*e=std::getenv("RR_RIDER_DEPTH");const bool v=!(e&&e[0]=='0');if(v)gl_renderer_set_pgxp_depth(1);return v;}();(void)on;}
static void look_apply(){
    rider_depth_tick();
    if(!race())return;uint32_t cfg=word(0x8005B2F8);unsigned players=word(cfg+0x30),mode=race_mode();
    if(players<1||players>2||cop_race(mode))return;
    if((mode==4||(mode==2&&rrpc::thrash_race()))&&(options.random_riders||series_seed)&&!rrpc::wanted_police()&&!rrpc::netplay()&&rrpc::showroom_seat()<0)random_riders_apply(players);   // never in Wanted (owner, 24 Nov)
    else if(mode==2&&rrpc::field_riders()&&!rrpc::netplay()&&rrpc::showroom_seat()<0)field_dress(players);   // Thrash's big races: the added riders' ranks
    if(rrpc::showroom_seat()<0)captains_apply(players);   // Everyone's a captain (cheat): after the random field's dressing
    if(mode==4&&rrpc::wanted_police())police_apply(players);   // Wanted (solo_modes.cpp): every AI rider is police
    // The showroom (showroom.cpp) is a one-player race: its rider wears the look
    // of the seat whose row is selected, and steps back to Original too.
    const int shown=rrpc::showroom_seat();
    for(unsigned seat=0;seat<players;seat++){uint32_t rec=seat_record(seat);if(!rec)continue;const unsigned o=shown>=0&&seat==0?(unsigned)shown:seat;
        // Jail Break: the stock aliases as the game has them; the YOU rider wears the Rider look.
        if((mode&0x20)&&rrpc::jail_stock_seat(seat))continue;
        int hue=rr_paint_hue(options.paint[o]),scheme=rr_paint_scheme(options.paint[o]);if(hue>=0)paint_bike(rec,players,hue);else if(scheme>=0)paint_bike_scheme(rec,players,scheme);else if(shown>=0)unpaint_bike(rec);
        dress_rider(rec,players,seat,options.outfit[o],options.colour[o],options.more[RR_LOOK_SKIN-RR_LOOK_KINDS][o]);
        parts_apply(rec,players,seat,o);}
}
// Random riders (owner, 19 Nov; NEXT-TASKS.md 9): an Off / On row on Time Trials >
// Race Options, under Opponents / Traffic / Cops, kept in [riders] random (off by
// default). On, every AI rider of a Time Trial gets a random name (the game's own
// rider names, string ids 34-65, none twice), a random outfit (a Rider look
// outfit) in random colours (the Rider look's Colours choices, or the outfit's
// own; Spaz keeps his, kOwnSpaz) and a random bike paint (the bike's own or one of the game's six
// bike palettes), new for each race. AI riders share palette slots, so they are
// pointed at the game's palettes rather than given copies; the hue paints need a
// palette of their own and stay the player's. Not in the showroom, not online.
//  The page (frontend page struct 0x8009912C: +4 the lit record, +8 the record
//  count, +0x10 the table; stock 0x8008D034, 8 records of 120 bytes: 2/4/6 the
//  arrowed rows (+20 string 68 / 69 / 70, label y +38), 3/5/7 their values (x
//  202, y at +18; +24 the menu list's index)) uses a 10-record copy at
//  0x801FA000 (empty in menus) while it is shown: record 8 a copy of the Cops row
//  20 lower, record 9 its value. The game's own cursor reaches and lights it;
//  its text is ours (random_text) and Player 1's Left / Right on it switch the
//  option (random_pad), so the copied Cops list never changes from it.
namespace {
constexpr uint32_t RO_PAGE=0x8009912C,RO_STOCK=0x8008D034,RO_TABLE=0x801FA000,RO_REC=120,RO_TEXT=RO_TABLE+10*RO_REC,RO_END=RO_TEXT+24;
constexpr unsigned RO_STOCK_RECS=8,RO_RECS=10,RO_ROW=8;
unsigned ro_less=0;   // 2 in Thrash: no Opponents row and value (its page has Riders), the others two records earlier and 10 higher
bool ro_ours;uint8_t ro_written[RO_END-RO_TABLE];
bool ro_on_page(){return word(0x8009C5C8)==RO_PAGE&&word(RO_PAGE+0x10)==RO_TABLE&&(uint16_t)half(RO_PAGE+8)==RO_RECS-ro_less;}
bool ro_stock_ok(){return word(RO_PAGE+0x10)==RO_STOCK&&(uint16_t)half(RO_PAGE+8)==RO_STOCK_RECS&&(uint16_t)half(RO_STOCK+2*RO_REC+20)==68&&(uint16_t)half(RO_STOCK+6*RO_REC+20)==70&&
    (uint16_t)half(RO_STOCK+6*RO_REC+8)==0x0D&&(uint16_t)half(RO_STOCK+7*RO_REC+8)==0x10&&(uint16_t)half(RO_STOCK+7*RO_REC+18)==70;}
}
static void random_page(){
    if(rrpc::netplay())return;
    auto*ram=memory_get_ram_ptr();uint8_t*block=ram+(RO_TABLE&RR_RAM_MASK);
    // The block is the top of the race heap (ends near 0x801FA000, PROGRESS-0.15-
    // game-text-editor.md): after a race it holds that race's leftovers, which
    // the frontend never uses (zero in the menus until a race has run). Owner,
    // 19 Nov: the row was gone after a race (rr.random.no_room).
    static bool raced=false;if(!frontend_overlay())raced=true;
    if(word(0x8009C5C8)==RO_PAGE){
        // The frontend reloaded the page (stock table again) while ours was up.
        if(ro_ours&&word(RO_PAGE+0x10)==RO_STOCK&&(uint16_t)half(RO_PAGE+8)==RO_STOCK_RECS){ro_ours=false;psx_mod_counter_add("rr.random.page_reloaded",1);}
        // The page still on our table with our row in it while this side has let go of it (owner,
        // 22 Nov: after a race the row "still appears but now you can't switch it on"): taken
        // back as it is, so Left / Right switch it again.
        if(!ro_ours&&word(RO_PAGE+0x10)==RO_TABLE&&((uint16_t)half(RO_PAGE+8)|2u)==RO_RECS&&!std::memcmp(block+10*RO_REC,"Random riders",14)){
            ro_less=RO_RECS-(uint16_t)half(RO_PAGE+8);std::memcpy(ro_written,block,sizeof ro_written);ro_ours=true;psx_mod_counter_add("rr.random.taken_back",1);return;}
        if(ro_ours||!ro_stock_ok())return;
        // Our own last copy still in the block (its text tail): free to take again.
        const bool mine=ro_written[10*RO_REC]&&!std::memcmp(block+10*RO_REC,ro_written+10*RO_REC,sizeof ro_written-10*RO_REC);
        bool empty=true;for(unsigned i=0;i<sizeof ro_written&&empty&&!mine;i++)empty=!block[i];
        if(!empty&&!raced){psx_mod_counter_add("rr.random.no_room",1);return;}   // never over anything else
        if(!empty)psx_mod_counter_add("rr.random.race_leftovers",1);
        raced=false;
        uint8_t*t=ro_written;const uint8_t*s=ram+(RO_STOCK&RR_RAM_MASK);std::memset(t,0,sizeof ro_written);std::memcpy(t,s,RO_STOCK_RECS*RO_REC);
        uint8_t*bar=t+8*RO_REC,*val=t+9*RO_REC;std::memcpy(bar,s+6*RO_REC,RO_REC);std::memcpy(val,s+7*RO_REC,RO_REC);
        auto add=[](uint8_t*r,unsigned off,int d){int16_t v;std::memcpy(&v,r+off,2);v=(int16_t)(v+d);std::memcpy(r+off,&v,2);};
        for(unsigned off:{38u,50u,62u,86u})add(bar,off,20);   // label, bar, both arrows
        std::memcpy(bar+40,"BTNN",4);add(val,18,20);
        std::memcpy(t+10*RO_REC,"Random riders\0On\0Off",21);
        ro_less=rrpc::thrash_race()?2:0;
        if(ro_less){std::memmove(t+2*RO_REC,t+4*RO_REC,6*RO_REC);std::memset(t+8*RO_REC,0,2*RO_REC);
            for(unsigned rec=2;rec<8;rec++)for(unsigned off:{38u,50u,62u,86u}){if(rec&1){add(t+rec*RO_REC,18,-10);break;}add(t+rec*RO_REC,off,-10);}
            const unsigned lit=(uint16_t)half(RO_PAGE+4),now=lit==6?4:2;for(unsigned rec=2;rec<8;rec+=2)std::memcpy(t+rec*RO_REC+40,rec==now?"BTNH":"BTNN",4);if(now!=lit)psx_mod_write_half(RO_PAGE+4,(uint16_t)now);}
        for(unsigned i=0;i<sizeof ro_written;i++)psx_mod_write_byte(RO_TABLE+i,t[i]);
        psx_mod_write_word(RO_PAGE+0x10,RO_TABLE);psx_mod_write_half(RO_PAGE+8,(uint16_t)(RO_RECS-ro_less));ro_ours=true;psx_mod_counter_add("rr.random.row_in",1);
        return;
    }
    if(!ro_ours)return;ro_ours=false;
    // The page left (or another overlay loaded): the stock table back while the
    // page struct still holds ours, with the rows' lit state; then the block
    // cleared while it is still what was written (the stock records and text).
    if(ro_less&&word(RO_PAGE+0x10)==RO_TABLE&&(uint16_t)half(RO_PAGE+8)==RO_RECS-ro_less){
        const unsigned lit=(uint16_t)half(RO_PAGE+4),now=lit==2?4:6;for(unsigned rec=2;rec<8;rec+=2)for(unsigned i=0;i<4;i++)psx_mod_write_byte(RO_STOCK+rec*RO_REC+40+i,(uint8_t)(rec==now?"BTNH":"BTNN")[i]);
        psx_mod_write_half(RO_PAGE+4,(uint16_t)now);psx_mod_write_word(RO_PAGE+0x10,RO_STOCK);psx_mod_write_half(RO_PAGE+8,RO_STOCK_RECS);
    }else if(word(RO_PAGE+0x10)==RO_TABLE&&(uint16_t)half(RO_PAGE+8)==RO_RECS){
        for(unsigned rec=2;rec<8;rec+=2)for(unsigned i=0;i<4;i++)psx_mod_write_byte(RO_STOCK+rec*RO_REC+40+i,block[rec*RO_REC+40+i]);
        if((uint16_t)half(RO_PAGE+4)==RO_ROW)psx_mod_write_half(RO_PAGE+4,6);
        psx_mod_write_word(RO_PAGE+0x10,RO_STOCK);psx_mod_write_half(RO_PAGE+8,RO_STOCK_RECS);
    }
    if(!std::memcmp(block+10*RO_REC,ro_written+10*RO_REC,sizeof ro_written-10*RO_REC))for(unsigned i=0;i<sizeof ro_written;i++)psx_mod_write_byte(RO_TABLE+i,0);
}
void rrpc::random_text(CPUState*c){
    if(!c||!ro_ours||!ro_on_page())return;
    // The row's label (x 37) and value (x 202) at y 90 are the copied Cops row's
    // texts: "Cops" and its "On" / "Off". The page's other menu (Race, Rank,
    // Bike ...) also draws a row there, so the text itself is checked too.
    const int x=(int16_t)c->gpr[6],y=(int16_t)c->gpr[7]+(ro_less?10:0);
    if(y<84||y>100||!range(c->gpr[5],8))return;
    const char*s=(const char*)memory_get_ram_ptr()+(c->gpr[5]&RR_RAM_MASK);
    if(x<150&&!std::strcmp(s,"Cops"))c->gpr[5]=RO_TEXT;
    else if(x>=150&&(!std::strcmp(s,"On")||!std::strcmp(s,"Off")))c->gpr[5]=options.random_riders?RO_TEXT+14:RO_TEXT+17;
}
uint16_t rrpc::random_pad(uint16_t buttons){
    static uint16_t last=0xffff,mask=0;const uint16_t pressed=(uint16_t)(last&~buttons);last=buttons;
    constexpr uint16_t LEFT=1<<7,RIGHT=1<<5;
    if(ro_ours&&ro_on_page()&&(uint16_t)half(RO_PAGE+4)==RO_ROW-ro_less&&(pressed&(LEFT|RIGHT))){
        auto next=options;next.random_riders=!next.random_riders;if(rrpc::save_rider_options(next))options.random_riders=next.random_riders;
        mask|=(uint16_t)(pressed&(LEFT|RIGHT));psx_mod_counter_add("rr.random.switched",1);}
    mask&=(uint16_t)~buttons;   // held from the game until released
    return (uint16_t)(buttons|mask);
}
// The picks, new for each race (the race clock starts again from 0).
struct RandomPick{uint8_t name,outfit;int8_t scheme,colour;};static RandomPick picks[128];
static int field_or_16(){const int n=rrpc::field_riders();return n?n:16;}   // Thrash's big races (thrash_field.cpp)
// Championship (solo_modes.cpp): one seed for the whole series, so every round has the same field.
static void make_picks(uint64_t seed);static void random_dress(unsigned players,uint32_t base);
void rrpc::random_series(uint64_t seed){series_seed=seed;if(seed)make_picks(seed);}
int rrpc::random_seat_name(unsigned seat){return seat<128?picks[seat].name:0;}
static bool random_active(){return (options.random_riders||series_seed)&&!rrpc::wanted_police()&&!rrpc::netplay()&&rrpc::showroom_seat()<0&&(race_mode()==4||(race_mode()==2&&rrpc::thrash_race()));}
static void random_riders_apply(unsigned players){
    const uint32_t base=word(0x8005B3A0),cfg=word(0x8005B2F8);if(!range(base,16*0x448)||!range(cfg,0x40))return;
    static uint32_t last_clock=~0u;const uint32_t clock=word(cfg+0xC);
    if(last_clock==~0u||clock<last_clock){make_picks(series_seed?series_seed:(GetTickCount64()+1)*0x9E3779B97F4A7C15ull^base);psx_mod_counter_add("rr.random.races",1);}
    last_clock=clock;
    random_dress(players,base);
}
static void make_picks(uint64_t seed){
    {   static uint64_t rng;rng=seed|1;auto next=[]{rng^=rng<<13;rng^=rng>>7;rng^=rng<<17;return rng;};
        uint8_t names[32];for(unsigned i=0;i<32;i++)names[i]=(uint8_t)(34+i);
        for(unsigned i=31;i>0;i--){unsigned j=(unsigned)(next()%(i+1));uint8_t s=names[i];names[i]=names[j];names[j]=s;}
        static const int8_t schemes[]={-1,0,1,2,3,13,27};const int outfits=rr_look_count(RR_LOOK_OUTFIT);
        // Colours: the Rider look's Colours choices (the outfit's own rank colours,
        // the gang and police palettes, schemes 1-15), slot 28 left out: it holds
        // Spaz's colours in these races.
        int8_t colours[32];unsigned ncol=0;colours[ncol++]=-1;
        for(int v=1;v<rr_look_count(RR_LOOK_COLOUR)&&ncol<32;v++){const int s=rr_colour_slot(v);if(s>=0&&s<28)colours[ncol++]=(int8_t)s;}
        for(unsigned i=0;i<128;i++){uint8_t o;do o=(uint8_t)(1+next()%(unsigned)(outfits-1));while(rr_rr3d_index(o)>=0||rr_costume_index(o)>=0);   // Road Rash 3D riders and costumes: the players' only (rr3d_race.h)
            picks[i]={names[i&31],o,schemes[next()%7],colours[next()%ncol]};}
        uint8_t given[16];for(int i=0;i<16;i++)given[i]=picks[i].name;rrpc::field_names(given,16);   // the riders past them: none of these names again
    }
}
static void random_dress(unsigned players,uint32_t base){
    const unsigned char*spaz_tex=nullptr;const uint16_t*spaz_pal=nullptr;rr_spaz_look(disc_path(),&spaz_tex,&spaz_pal);
    for(int i=0,n=field_or_16();i<n;i++){
        const uint32_t rec=base+(uint32_t)i*0x448;const int seat=rrpc::field_ai(i,players);if(seat<0)continue;
        const RandomPick&p=picks[seat];
        // Bike: one of the game's bike palettes (the slot the bike draws through).
        const uint32_t b24=word(rec+0x24);
        if(p.scheme>=0&&(b24&0x400)&&(b24>>12&63)!=(unsigned)p.scheme)psx_mod_write_word(rec+0x24,(b24&~0x3F000u)|(uint32_t)p.scheme<<12);
        // Rider: the outfit's body and texture set, in the picked colours (Spaz: his own).
        const uint32_t rider=word(rec+0x38);if(!range(rider,0x64))continue;const uint32_t r24=word(rider+0x24);if(!(r24&0x400))continue;
        int model=0,set=0,slot=-1,profile=0;if(!rr_outfit_look(p.outfit,&model,&set,&slot,&profile)||set==RR_RR3D_SET||set==RR_COSTUME_SET)continue;
        if(set==RR_SPAZ_SET){set=spaz_set();slot=kOwnColours+kOwnSpaz;if(set<0||!spaz_pal)continue;rr_own_colours(kOwnSpaz,spaz_pal);if(!rr_own_colours_ready())continue;}
        else if(p.colour>=0)slot=p.colour;
        const uint32_t desc=0x800CE1B0u+16u*(unsigned)model;if(!range(desc,16)||(word(desc)&0xFFFF)!=(model==3?0x96u:0x9Fu))continue;
        bool changed=false;
        if(word(rider+0x60)!=desc){psx_mod_write_word(rider+0x60,desc);psx_mod_write_byte(rider+8,0xFF);changed=true;}
        if((uint16_t)half(rider+0x4A)!=(uint16_t)set){psx_mod_write_half(rider+0x4A,(uint16_t)set);changed=true;}
        if(slot>=0&&slot<64&&(r24>>12&63)!=(unsigned)slot){psx_mod_write_word(rider+0x24,(r24&~0x3F000u)|(uint32_t)slot<<12);changed=true;}
        if(changed)psx_mod_counter_add("rr.random.dressed",1);
    }
}
// The riders Thrash adds to a race, with Random riders off (thrash_field.cpp field_look; owner, 28 Dec 2026): copies of the
// first fifteen, dressed by rank as those are: a lieutenant's or a grunt's outfit in the gang's two sets of colours for it
// (the disc's lead riders wear the first, the rest the second). Jail Break's own six wear their gang's Captain outfit in
// their Jail Break colours (rr_alias_colours, from the player's disc), which the renderer holds itself (kOwnColours).
static void field_dress(unsigned players){
    static const uint8_t kOutfit[2][3]={{4,2,5},{3,1,6}},kColour[2][4]={{8,9,8,10},{4,5,4,6}};   // grunt, lieutenant, captain; look 1-4
    const uint32_t base=word(0x8005B3A0);if(!range(base,16*0x448))return;
    for(int k=0;k<6;k++){const uint16_t*pal=nullptr;if(rr_alias_colours(disc_path(),k,&pal))rr_own_colours(k,pal);}
    const bool ready=rr_own_colours_ready()&&rr_alias_colours(disc_path(),0,nullptr);   // drawn with from the frame after
    for(int i=0,n=rrpc::field_riders();i<n;i++){
        const int look=rrpc::field_look(i);if(!look)continue;
        const uint32_t rider=word(base+(uint32_t)i*0x448+0x38);if(!range(rider,0x64))continue;const uint32_t r24=word(rider+0x24);if(!(r24&0x400))continue;
        const uint32_t desc=word(rider+0x60);const int gang=desc==0x800CE1B0u+16u*3?0:desc==0x800CE1B0u+16u*4?1:-1;if(gang<0)continue;
        int model=0,set=0,slot=-1,profile=0;if(!rr_outfit_look(kOutfit[gang][look>4?2:(look-1)>>1],&model,&set,&slot,&profile))continue;
        if(look<=4)slot=kColour[gang][look-1];
        else if(ready)slot=kOwnColours+look-5;
        bool changed=false;
        if((uint16_t)half(rider+0x4A)!=(uint16_t)set){psx_mod_write_half(rider+0x4A,(uint16_t)set);changed=true;}
        if((r24>>12&63)!=(unsigned)slot){psx_mod_write_word(rider+0x24,(r24&~0x3F000u)|(uint32_t)slot<<12);changed=true;}
        if(changed)psx_mod_counter_add("rr.field.dressed",1);
    }
}
// Everyone's a captain (cheat, owner 22 Nov): every AI rider wears their gang's Captain texture
// set (DeSades / Kaffe, by the rider's body model) in their own palette slot, so their colours
// stay theirs; Spaz, police and anyone already a captain keep theirs. Not in Five-O. Names get "Cp "
// (captain_name). The look only: physics and AI are untouched.
namespace rrpc{int cheat_count();const char*cheat_name(int);bool cheat_on(int);}
static bool captains_on(){
    static int index=-2;if(index==-2){index=-1;for(int i=0;i<rrpc::cheat_count();i++)if(!std::strcmp(rrpc::cheat_name(i),"Everyone's a captain"))index=i;}
    return index>=0&&rrpc::cheat_on(index)&&!rrpc::netplay();
}
static void captains_apply(unsigned players){
    if(!captains_on()||cop_race(race_mode()))return;
    static int cap_set[2]={-1,-1},cap_model[2]={-1,-1};
    if(cap_set[0]<0)for(int v=1;v<rr_look_count(RR_LOOK_OUTFIT);v++){const char*n=rr_look_name(RR_LOOK_OUTFIT,v);if(!n)continue;
        const int g=!std::strcmp(n,"DeSades Captain")?0:!std::strcmp(n,"Kaffe Captain")?1:-1;int model=0,set=0,slot=-1,profile=0;
        if(g>=0&&rr_outfit_look(v,&model,&set,&slot,&profile)){cap_set[g]=set;cap_model[g]=model;}}
    if(cap_set[0]<0||cap_set[1]<0)return;
    const uint32_t base=word(0x8005B3A0);if(!range(base,16*0x448))return;const int spaz=spaz_set();
    for(int i=0,n=field_or_16();i<n;i++){
        const uint32_t rec=base+(uint32_t)i*0x448;const int seat=rrpc::field_ai(i,players);if(seat<0)continue;
        const uint32_t rider=word(rec+0x38);if(!range(rider,0x64))continue;if(!(word(rider+0x24)&0x400))continue;
        const uint32_t desc=word(rider+0x60);int model=-1;for(int m=0;m<8;m++)if(desc==0x800CE1B0u+16u*(unsigned)m)model=m;
        const int set=(uint16_t)half(rider+0x4A);if(model<0||set==spaz||set==14)continue;   // 14: the police set
        const int g=model==cap_model[0]?0:model==cap_model[1]?1:-1;if(g<0||set==cap_set[g])continue;
        psx_mod_write_half(rider+0x4A,(uint16_t)cap_set[g]);psx_mod_counter_add("rr.captains.dressed",1);
    }
}
// Wanted (solo_modes.cpp): every AI rider wears the Police outfit (owner_assets.c: body model 3,
// texture set 14, palette slot 12), the build of a rider already on that body. Names get
// "Officer " (captain_name). The look only; the bust rule and their strength are solo_modes.cpp's.
static void police_apply(unsigned players){
    static int p_model=-1,p_set=-1,p_slot=-1;
    if(p_set<0)for(int v=1;v<rr_look_count(RR_LOOK_OUTFIT);v++){const char*n=rr_look_name(RR_LOOK_OUTFIT,v);if(!n||std::strcmp(n,"Police"))continue;
        int model=0,set=0,slot=-1,profile=0;if(rr_outfit_look(v,&model,&set,&slot,&profile)){p_model=model;p_set=set;p_slot=slot;}}
    if(p_set<0)return;
    const uint32_t base=word(0x8005B3A0);if(!range(base,16*0x448))return;
    const uint32_t desc=0x800CE1B0u+16u*(unsigned)p_model;if(!range(desc,16)||(word(desc)&0xFFFF)!=(p_model==3?0x96u:0x9Fu))return;
    uint32_t build=0;for(unsigned i=0;i<16&&!build;i++){const uint32_t o=word(base+i*0x448+0x38);if(range(o,0x64)&&word(o+0x60)==desc)build=word(o+0x4C);}
    for(unsigned i=0;i<16;i++){
        const uint32_t rec=base+i*0x448;const unsigned seat=(uint16_t)half(rec+0xAC);if(seat<players||seat>=16)continue;
        const uint32_t rider=word(rec+0x38);if(!range(rider,0x64))continue;const uint32_t r24=word(rider+0x24);if(!(r24&0x400))continue;
        bool changed=false;
        if(word(rider+0x60)!=desc){psx_mod_write_word(rider+0x60,desc);psx_mod_write_byte(rider+8,0xFF);changed=true;}
        if((uint16_t)half(rider+0x4A)!=(uint16_t)p_set){psx_mod_write_half(rider+0x4A,(uint16_t)p_set);changed=true;}
        if(build&&word(rider+0x4C)!=build){psx_mod_write_word(rider+0x4C,build);changed=true;}
        if(p_slot>=0&&p_slot<64&&(r24>>12&63)!=(unsigned)p_slot){psx_mod_write_word(rider+0x24,(r24&~0x3F000u)|(uint32_t)p_slot<<12);changed=true;}
        if(changed)psx_mod_counter_add("rr.police.dressed",1);
    }
    police_bikes(base,players);
}
// The police bike (owner, 24 Nov: "The other officers are not on cop bikes"). The game's own cops
// (seats 16 / 17) ride model 2 of the model table 0x800CE1B0 (id 0x76) in texture set 7, palette
// slot 13. Each AI rider's bike (the actor itself: +0x60 the model, +0x4A the texture set, +0x24
// bits 12-17 the palette slot, +8 the level of detail shown) takes the values of a cop's bike in
// this race, and +8 = 0xFF has the game's own LOD switch (0x8001298C) load the new mesh next frame.
// That switch copies the mesh's part list (+0x18 the count) into the object's part buffer (+4),
// which the object builder (0x8002FDEC) sized for its first model's most detailed mesh (parts x 24
// bytes): so the bike is swapped only when no level of the police bike has more parts than that.
static uint32_t lod_parts(uint32_t desc,unsigned lod){
    const uint32_t t=word(desc+8);if(!range(t,12*(lod+1)))return ~0u;const uint32_t m=word(t+12*lod);
    return range(m,0x1C)?(uint16_t)half(m+0x18):~0u;
}
static bool model_entry(uint32_t d){return d>=0x800CE1B0u&&d<0x800CE1B0u+16u*16u&&!((d-0x800CE1B0u)%16u)&&range(d,16);}
static void police_bikes(uint32_t base,unsigned players){
    if(!range(base,18*0x448))return;
    uint32_t cop=0;
    for(unsigned i=0;i<18&&!cop;i++){const uint32_t a=base+i*0x448;const unsigned seat=(uint16_t)half(a+0xAC);
        if((seat==16||seat==17)&&model_entry(word(a+0x60))&&(word(word(a+0x60))&0xFFFF)==0x76u)cop=a;}
    if(!cop)return;   // no game cop in this race: nothing to copy
    const uint32_t cdesc=word(cop+0x60);const uint16_t cset=(uint16_t)half(cop+0x4A);const uint32_t cslot=word(cop+0x24)&0x3F000u;
    const unsigned clods=memory_get_ram_ptr()[(cdesc+4)&RR_RAM_MASK];
    uint32_t cparts=0;for(unsigned l=0;l<clods&&l<8;l++)cparts=std::max(cparts,lod_parts(cdesc,l));
    for(unsigned i=0;i<16;i++){
        const uint32_t a=base+i*0x448;const unsigned seat=(uint16_t)half(a+0xAC);if(seat<players||seat>=16)continue;
        const uint32_t own=word(a+0x60);if(!model_entry(own)||!range(word(a+4),24))continue;
        bool changed=false;
        if(own!=cdesc){
            const uint32_t room=lod_parts(own,0);
            if(cparts==~0u||room==~0u||cparts>room){static bool told=false;if(!told){told=true;std::printf("rr-police: bike not swapped (police bike %u parts, room %u)\n",cparts,room);std::fflush(stdout);}
                psx_mod_counter_add("rr.police.bike_no_room",1);continue;}
            psx_mod_write_word(a+0x60,cdesc);psx_mod_write_byte(a+8,0xFF);changed=true;}
        if((uint16_t)half(a+0x4A)!=cset){psx_mod_write_half(a+0x4A,cset);changed=true;}
        const uint32_t w=word(a+0x24);if((w&0x3F000u)!=cslot){psx_mod_write_word(a+0x24,(w&~0x3F000u)|cslot);changed=true;}
        if(changed)psx_mod_counter_add("rr.police.bike",1);
    }
}
// "Cp " in front of an AI rider's name where the race names it (the same two draws as
// random_name), in a 24-byte slot per seat at 0x801FB000 (above the race heap, below the frontend's
// YOU table, which is unused in races).
static void captain_name(CPUState*c,uint32_t origin){
    const bool police=rrpc::wanted_police()&&race_mode()==4;
    if((!captains_on()&&!police)||cop_race(race_mode())||!range(c->gpr[5],1))return;
    const uint32_t cfg=word(0x8005B2F8);const unsigned players=range(cfg,0x34)?word(cfg+0x30):1;unsigned seat=99;
    // Under the health bars the player's name is drawn from 0x80061EE4 and the nearest opponent's
    // (right-hand panel) from 0x80061F50, with no rider index: one-player races only. Results rows by seat.
    if(origin==0x80061F50){if(players!=1)return;seat=1;}
    else if(origin==0x800C5FDC){const uint32_t rider=word(c->gpr[29]+40);if(range(rider,0x448))seat=(uint16_t)half(rider+0xAC);}
    if(seat<players||seat>=16)return;
    char name[24];unsigned n=0;for(;n<19&&range(c->gpr[5]+n,1)&&byte_at(c->gpr[5]+n);n++)name[n]=(char)byte_at(c->gpr[5]+n);name[n]=0;
    if(!n||!std::strncmp(name,"Cp ",3)||!std::strncmp(name,"Officer ",8))return;
    const char*bare=std::strncmp(name,"Lt ",3)?name:name+3;   // a lieutenant is promoted
    char out[24];std::snprintf(out,sizeof out,police?"Officer %s":"Cp %s",bare);
    const uint32_t slot=0x801FB000u+24u*(origin==0x80061F50?0u:seat);   // slot 0: the opponent panel
    for(unsigned k=0;k<sizeof out;k++){const uint8_t b=(uint8_t)(k<=std::strlen(out)?out[k]:0);if(byte_at(slot+k)!=b)psx_mod_write_byte(slot+k,b);}
    c->gpr[5]=slot;psx_mod_counter_add("rr.captains.name_draws",1);
}
// A random rider's name where the race names an AI rider: the opponent's name
// under the health bars (0x80061EE4, rider index in s0) and the standings rows
// (0x800C5FDC, rider at the caller's sp+40).
static bool random_name(CPUState*c,uint32_t origin,uint32_t table){
    if(!random_active()||!range(table,128*4))return false;
    const uint32_t cfg=word(0x8005B2F8);const unsigned players=range(cfg,0x34)?word(cfg+0x30):1;unsigned seat=99;
    if(origin==0x80061EE4)seat=c->gpr[16];
    else if(origin==0x800C5FDC){const uint32_t rider=word(c->gpr[29]+40);if(range(rider,0x448))seat=(uint16_t)half(rider+0xAC);}
    if(seat<players||seat>=16)return false;
    const uint32_t text=word(table+4u*picks[seat].name);if(!range(text,4))return false;
    c->gpr[5]=text;psx_mod_counter_add("rr.random.name_draws",1);return true;
}
// The screen a text draw belongs to, for the in-game editor's Game text page
// (game_editor.cpp); nullptr in a cop race (Five-O keeps the game's words).
static const char* text_screen(){
    if(frontend_overlay())return "Menus";
    if(!race_overlay())return "Other";
    if(cop_race(race_mode()))return nullptr;
    uint32_t cfg=word(0x8005B2F8);unsigned flag=range(cfg,4)?byte_at(cfg):0;
    return flag==1?"Race":flag==6?"Results":"Race screens";
}
// A label's width as 0x8002D0D8 measures it: per character the signed advance
// (+8) of its 11-byte glyph entry (font 0x800D8078 + 24 * font: +8 table indexed
// by character - 32, else searched; entry count at *(+4)+10).
static int text_width(uint32_t font,uint32_t text){
    if(font==0xffffffffu||font>63||!range(text,1))return 0;
    uint32_t f=0x800D8078+font*24,glyphs=word(f+8),count=range(word(f+4),12)?(uint16_t)half(word(f+4)+10):0;int w=0;
    for(unsigned i=0;i<64&&range(text+i,1)&&byte_at(text+i);i++){unsigned ch=byte_at(text+i);uint32_t e=glyphs+(ch-32)*11;
        if(ch<32||!range(e,11)||byte_at(e)!=ch){e=0;for(unsigned k=0;k<count&&k<256;k++)if(range(glyphs+k*11,11)&&byte_at(glyphs+k*11)==ch){e=glyphs+k*11;break;}}
        if(e)w+=(int8_t)byte_at(e+8);}
    return (int16_t)w;
}
extern "C" void __wrap_func_8002CDC8(CPUState*c){
    // Native CPS dispatch also re-enters this symbol at continuation PCs.
    // Menu/font arguments are valid only at the real function entry.
    if(c->pc&&c->pc!=0x8002CDC8){__real_func_8002CDC8(c);rrpc::native_ui_return(c);if(loan.at&&loan.sp==c->gpr[29])give_back();rrpc::game_text_return(c->gpr[29]);return;}
    load_options();
    rrpc::controls_text(c->gpr[5]);   // the pause menu / "X : Continue" is up (controls_screen.cpp)
    // "Press START To Continue." etc. name the player's key / button (controls_screen.cpp).
    // Not online: the text is guest RAM and each PC has its own keys.
    if(!rrpc::netplay())rrpc::controls_prompt_text(c->gpr[5]);
    // Time Trial's demo courses: the page's summary names the selected one.
    rrpc::demo_text(c);
    rrpc::jail_text(c);   // Jail Break: the YOU entry's panel and Weapon row
    rrpc::random_text(c);   // Time Trials > Race Options: the Random riders row
    rrpc::solo_text(c);   // Solo: the Championship and Wanted rows (solo_modes.cpp)
    const uint32_t game_string=c->gpr[5];   // the PC menu may point a1 at its own text
    if(rrpc::rider_menu_font(c))return;
    uint32_t origin=text_origin(c),table=word(c->gpr[28]+0x8b8);bool named=false;
    if(race_overlay()&&random_name(c,origin,table))named=true;   // Time Trial's random riders
    if(race_overlay())captain_name(c,origin);   // Everyone's a captain (cheat)
    // The showroom: the name under the bars moves right with them, and is the shown player's.
    if(const int dx=race_overlay()&&origin==0x80061EE4&&c->gpr[16]==0?rrpc::showroom_name_dx():0){
        const int s=std::max(0,rrpc::showroom_seat());c->gpr[6]=(uint32_t)(int32_t)(int16_t)((int16_t)c->gpr[6]+dx);named=true;
        const uint32_t text=options.names&&options.name[s][0]?race_name(table,s):range(table,173*4)?word(table+(30+s)*4):0;if(range(text,9))c->gpr[5]=text;
    }else if(options.names){
        int seat=named_seat(c,origin,table);
        if(seat>=0&&seat<2&&options.name[seat][0]){named=true;
            // 0x8002CB08 right-aligns (mode 1) or centres (mode 2, results rows)
            // with the stock name's width before this call (mode at its sp+0x44):
            // move x by the width difference so the custom name sits the same way.
            unsigned mode=c->gpr[31]==0x8002CC20&&range(c->gpr[29]+0x44,4)?word(c->gpr[29]+0x44):0;
            int before=mode==1||mode==2?text_width(c->gpr[4],c->gpr[5]):0;
            if(race_overlay()){uint32_t text=race_name(table,seat);if(text){c->gpr[5]=text;psx_mod_counter_add("rr.rider.name_draws",1);}}
            else if(lend_name(c,seat))psx_mod_counter_add("rr.rider.frontend_name_draws",1);
            if(mode==1||mode==2){int after=text_width(c->gpr[4],c->gpr[5]),dx=mode==2?(before>>1)-(after>>1):before-after;
                c->gpr[6]=(uint32_t)(int32_t)(int16_t)((int16_t)c->gpr[6]+dx);}
        }
        record_name_entry(origin);
    }else if(race_overlay()&&(written_at[0]||written_at[1]))stock_names(table);
    // The owner's words for the game's own text (F2 editor, Game text page);
    // custom names stay as they are.
    if(!named&&c->gpr[5]==game_string)rrpc::game_text_draw(c,text_screen());
    rrpc::native_ui_font(c);
    __real_func_8002CDC8(c);
    rrpc::native_ui_return(c);
    // As for the lent name: only once the call has really returned (sp back at
    // its entry value); a call that continues natively returns its copy later.
    if(loan.at&&loan.sp==c->gpr[29])give_back();
    rrpc::game_text_return(c->gpr[29]);
}
static void enlarge_race_text(uint32_t pc);
static void tag_colour(uint32_t pc);
static void bar_colours(uint32_t pc);   // HUD bar colours (end of file)
static void parts_draw(uint32_t pc);    // part colours at the rider's draw (end of file)
// Fair starts (owner, 5 Nov): in races with two or more human players everyone
// starts in a random place, as in Mario Kart, instead of the humans side by
// side behind the whole pack. The race loader 0x80069834 copies the race's
// grid record (STARTDFA.BIN, 292 bytes: 18, 16, then 18 x {rider, lateral,
// longitudinal}, 16.16; the AI at 230..6 ahead, the players' slots 16 / 17 at
// -10) out of the loaded file. It is reached through a jump table and is not a
// watched PC, so every VBlank while a race loads (native_ui.cpp
// __wrap_gpu_vblank_tick, a guest-defined point: online PCs do the same) the
// copy is looked for (the only matching record without a neighbour 292 bytes
// either side, unlike the file) and its 18 positions shuffled once. The seed is
// the game's VBlank count.
static uint32_t grid_done;   // this load's shuffle seed (0: not loading)
// A record: N entries (18 in STARTDFA, 16 in the two-player STARTDFB.BIN, where
// the players start at 0 with the AI 48..224 ahead), the first Player 1's (16),
// rider numbers distinct within 1-18.
static int grid_record(const uint8_t*r,uint32_t a){
    if(a+292>0x200000)return 0;uint32_t n,first;std::memcpy(&n,r+a,4);std::memcpy(&first,r+a+4,4);if((n!=16&&n!=18)||first!=16)return 0;
    unsigned seen=0;for(uint32_t e=0;e<n;e++){uint32_t idx;std::memcpy(&idx,r+a+4+12*e,4);if(idx<1||idx>18||(seen>>idx&1))return 0;seen|=1u<<idx;}
    return (int)n;
}
// The game copies the record more than once while loading (online the copy the race used was
// taken after a one-off shuffle), so every record in RAM, the loaded file's too, is arranged
// the same way: positions sorted back to the file's order (front first), then one permutation
// fixed for this load. Doing it again changes nothing, so any copy, whenever it is taken, holds it.
static void fair_grid(uint32_t seed0){
    auto*r=memory_get_ram_ptr();if(r[0x0D5D68]<2)return;   // human players this race (as pc_services.cpp)
    int changed=0;
    for(uint32_t a=0x10000;a+292<=0x200000;a+=4){
        const int n=grid_record(r,a);if(!n)continue;
        struct Slot{int32_t lat,lon;};Slot pos[18],now[18];for(int e=0;e<n;e++){std::memcpy(&pos[e],r+a+8+12*e,8);now[e]=pos[e];}
        std::sort(pos,pos+n,[](const Slot&x,const Slot&y){return x.lon!=y.lon?x.lon>y.lon:x.lat<y.lat;});
        uint32_t seed=seed0;
        for(int e=n-1;e>0;e--){seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;const int k=(int)(seed%(uint32_t)(e+1));std::swap(pos[e],pos[k]);}
        if(std::memcmp(pos,now,sizeof(Slot)*n)){changed++;for(int e=0;e<n;e++){psx_mod_write_word(0x80000000u+a+8+12*e,(uint32_t)pos[e].lat);psx_mod_write_word(0x80000000u+a+12+12*e,(uint32_t)pos[e].lon);}}
        a+=288;
    }
    if(changed)psx_mod_counter_add("rr.grid.shuffled",changed);
}
// Wanted (owner, 23 Nov: "you driving away from a loaf of police"; it had started "like a normal
// race", Player 1 behind the pack as Time Trial has him): Player 1 (rider 16) goes to the front, between
// the two lanes and four and a half rows ahead of the AI (the police), so the whole pack is behind him.
// Every copy of the record is arranged the same way (as fair_grid); doing it again changes nothing.
static void wanted_grid(){
    if(!rrpc::wanted_police()||race_mode()!=4)return;auto*r=memory_get_ram_ptr();if(r[0x0D5D68]!=1)return;
    int changed=0;
    for(uint32_t a=0x10000;a+292<=0x200000;a+=4){
        const int n=grid_record(r,a);if(!n)continue;
        int p1=-1;int32_t front=INT32_MIN;int64_t lats=0;int ai=0;
        for(int e=0;e<n;e++){int32_t idx,lat,lon;std::memcpy(&idx,r+a+4+12*e,4);std::memcpy(&lat,r+a+8+12*e,4);std::memcpy(&lon,r+a+12+12*e,4);
            if(idx==16)p1=e;else if(idx>=1&&idx<=15){front=std::max(front,lon);lats+=lat;ai++;}}
        if(p1>=0&&ai){const int32_t lon=front+(72<<16),lat=(int32_t)(lats/ai);int32_t now[2];std::memcpy(now,r+a+8+12*p1,8);
            if(now[0]!=lat||now[1]!=lon){psx_mod_write_word(0x80000000u+a+8+12*p1,(uint32_t)lat);psx_mod_write_word(0x80000000u+a+12+12*p1,(uint32_t)lon);changed++;}}
        a+=288;
    }
    if(changed)psx_mod_counter_add("rr.grid.wanted",changed);
}
void rrpc::grid_tick(){
    const uint32_t cfg=word(0x8005B2F8);if(!range(cfg,0x40))return;const uint8_t state=memory_get_ram_ptr()[cfg&RR_RAM_MASK];
    if(state!=3){grid_done=0;return;}             // not loading: the next load is a new race
    if(!grid_done){uint32_t v;std::memcpy(&v,memory_get_ram_ptr()+(0x8005B46C&RR_RAM_MASK),4);grid_done=v*2654435761u^0x9E3779B9u;if(!grid_done)grid_done=1;}   // this load's seed
    wanted_grid();
    fair_grid(grid_done);
}
extern "C" int rr_mesh_observe(uint32_t pc,CPUState*c);   // mesh_fast.h: the game's two mesh loops, native
extern "C" void __wrap_debug_server_cyc_observe(uint32_t pc){
    if(rr_mesh_observe(pc,debug_cpu_ptr))return;
    __real_debug_server_cyc_observe(pc);
    unblink_draw(pc);
    rrpc::rider_menu_observe(pc);
    rrpc::showroom_observe(pc);
    if((pc==0x80067AC4u||pc==0x80068438u)&&debug_cpu_ptr)rrpc::draw_observe(pc,debug_cpu_ptr->gpr[4],debug_cpu_ptr->gpr[5]);   // teleported riders
    if(pc==0x8007B484u&&debug_cpu_ptr)debug_cpu_ptr->gpr[6]=rrpc::steady_lean(debug_cpu_ptr->gpr[18],debug_cpu_ptr->gpr[6]);
    if(pc==0x8007B818u)rrpc::steady_size();
    rrpc::voice_observe(pc);
    rrpc::demo_observe(pc);
    if(pc==0x800131DCu)rrpc::roadside_observe(pc,debug_cpu_ptr);   // draw distance: roadside pieces
    rrpc::lists_observe(pc,debug_cpu_ptr);   // roadside lists in the extra memory
    rrpc::match_solo_observe(pc,debug_cpu_ptr);   // two players drawn as one is
    rrpc::solo_observe(pc,debug_cpu_ptr);         // Wanted: no finish line
    rrpc::route_test_observe(pc,debug_cpu_ptr);   // RR_ROUTE_TEST=1 only: no finish line
    // Enlarge first: the widescreen HUD tag guards the label's final vertices.
    enlarge_race_text(pc);
    tag_colour(pc);
    bar_colours(pc);
    parts_draw(pc);
    rrpc::native_ui_observe(pc);
    // A lent frontend name goes back after the HD-font pass read the label.
    if((pc==0x8002D058||pc==0x8002D078)&&loan.at&&debug_cpu_ptr&&debug_cpu_ptr->gpr[29]+0x58==loan.sp)give_back();
    if((pc==0x8002D058||pc==0x8002D078)&&debug_cpu_ptr)rrpc::game_text_return(debug_cpu_ptr->gpr[29]+0x58);
}
static void enlarge_race_text(uint32_t pc){
    if(pc!=0x8002CDC8&&pc!=0x8002D058&&pc!=0x8002D078)return;
    load_options();CPUState*c=debug_cpu_ptr;if(!options.large||!c||!race()||rrpc::rider_menu_drawing())return;
    if(pc==0x8002CDC8){
        uint32_t arena=word(0x8005B470);if(!range(arena,0x110))return;
        FontSpan*slot=nullptr;for(auto&span:spans)if(span.sp==c->gpr[29]){slot=&span;break;}
        if(!slot)for(auto&span:spans)if(!span.sp){slot=&span;break;}
        if(slot){*slot={c->gpr[29],word(arena+0x10c),arena,(int16_t)c->gpr[6],(int16_t)c->gpr[7]};psx_mod_counter_add("rr.text.captures",1);}
        return;
    }
    FontSpan span{};for(auto&item:spans)if(item.sp==c->gpr[29]+0x58){span=item;item.sp=0;break;}
    if(!span.sp||!range(span.arena,0x110))return;
    uint32_t start=span.start,end=pc==0x8002D058?start+c->gpr[21]*40:word(span.arena+0x10c);
    if(end<start||end-start>40*64||(end-start)%40||!range(start,end-start))return;
    auto*r=memory_get_ram_ptr();bool fits=true;
    // A label that wrapped the primitive ring was written from its base (arena+0xF0).
    auto glyphs=[&](uint32_t s,uint32_t n){if(!range(s,n))return false;for(uint32_t p=s;p<s+n;p+=40)if((r[(p+7)&RR_RAM_MASK]&0xfcu)!=0x2cu)return false;return true;};
    if(end>start&&!glyphs(start,end-start)){uint32_t base=word(span.arena+0xF0)&RR_RAM_MASK,n=end-start;if(glyphs(base,n)){start=base;end=base+n;}}
    for(uint32_t p=start;p<end;p+=40){
        if((r[(p+7)&RR_RAM_MASK]&0xfcu)!=0x2cu){fits=false;break;}
        for(unsigned i=0;i<4;i++){int x=span.x+(half(p+8+i*8)-span.x)*5/4,y=span.y+(half(p+10+i*8)-span.y)*5/4;if(x<0||x>=384||y<0||y>=240)fits=false;}
    }
    // Keep an entire label at its original size if enlargement would clip.
    if(!fits)return;
    for(uint32_t p=start;p<end;p+=40){
        for(unsigned i=0;i<4;i++){put_half(p+8+i*8,span.x+(half(p+8+i*8)-span.x)*5/4);put_half(p+10+i*8,span.y+(half(p+10+i*8)-span.y)*5/4);}
        psx_mod_counter_add("rr.text.scaled_glyphs",1);
    }
}
// Name tag colour: the player's race name (under the health bars, 0x80061EE4 /
// 0x8005FB3C, any name setting) is tinted once its glyph packets are written,
// as for large labels above; the glyphs are modulated quads (0x2C-0x2F), so the
// preset replaces their vertex colour (+4..+6) at the label's own brightness.
// Not in a cop race (see look_tick).
struct TagSpan{uint32_t sp,start,arena,rgb;bool show;};static TagSpan tag_spans[4];
static void tag_colour(uint32_t pc){
    if(pc!=0x8002CDC8&&pc!=0x8002D058&&pc!=0x8002D078)return;
    CPUState*c=debug_cpu_ptr;if(!c)return;
    if(pc==0x8002CDC8){
        load_options();if(!race_overlay()||rrpc::rider_menu_drawing()||cop_race(race_mode()))return;
        uint32_t origin=text_origin(c);if(origin!=0x80061EE4&&origin!=0x8005FB3C)return;
        int seat=named_seat(c,origin,word(c->gpr[28]+0x8b8));const bool show=seat==0&&origin==0x80061EE4&&rrpc::showroom_name_dx();if(show)seat=std::max(0,rrpc::showroom_seat());uint32_t rgb=seat==0||seat==1?rr_tag_rgb(options.tag[seat]):0,arena=word(0x8005B470);
        if((!rgb&&!show)||!range(arena,0x110))return;
        TagSpan*slot=nullptr;for(auto&s:tag_spans)if(s.sp==c->gpr[29]){slot=&s;break;}
        if(!slot)for(auto&s:tag_spans)if(!s.sp){slot=&s;break;}
        if(slot)*slot={c->gpr[29],word(arena+0x10c),arena,rgb,show};
        return;
    }
    TagSpan span{};for(auto&s:tag_spans)if(s.sp&&s.sp==c->gpr[29]+0x58){span=s;s.sp=0;break;}
    if(!span.sp||!range(span.arena,0x110))return;
    uint32_t start=span.start,end=pc==0x8002D058?start+c->gpr[21]*40:word(span.arena+0x10c);
    if(end<start||end-start>40*64||(end-start)%40||!range(start,end-start))return;
    auto*r=memory_get_ram_ptr();
    auto glyphs=[&](uint32_t s,uint32_t n){if(!range(s,n))return false;for(uint32_t p=s;p<s+n;p+=40)if((r[(p+7)&RR_RAM_MASK]&0xfcu)!=0x2cu)return false;return true;};
    if(end>start&&!glyphs(start,end-start)){uint32_t base=word(span.arena+0xF0)&RR_RAM_MASK,n=end-start;if(!glyphs(base,n))return;start=base;end=base+n;}
    if(span.show)rrpc::showroom_name_at(start,end);   // the showroom lets these letters through
    if(span.rgb)for(uint32_t p=start;p<end;p+=40){uint8_t*q=r+((p+4)&RR_RAM_MASK);unsigned top=q[0]>q[1]?(q[0]>q[2]?q[0]:q[2]):(q[1]>q[2]?q[1]:q[2]);
        q[0]=(uint8_t)((span.rgb>>16&255)*top/255);q[1]=(uint8_t)((span.rgb>>8&255)*top/255);q[2]=(uint8_t)((span.rgb&255)*top/255);
        psx_mod_counter_add("rr.look.tag_glyphs",1);}
}
// HUD bar colours (owner, 16 Dec: a colour for each of the bar's states, the
// game's own by default; for the player only, or for everyone on the HUD). The
// race overlay colours each bar by its level (0x80060EE0 and on): 97 and up
// full (green), 65-96 middle (yellow), 33-64 low (red), below 33 the same red
// flashing (its width 0 every other beat, with the game's warning). It reads
// the colour from the table at 0x800CC698 (r, g, b: red, yellow, green), entry
// v1, in the block (sll v1,v1,2; then the table) at the player's panel
// 0x80061158 (health, level in s2), 0x8006127C (bike, s3), 0x80060F8C (a third
// bar, s0; not drawn in a Time Trial) and the opponent's panel 0x800618FC
// (health, s1), 0x80061A34 (bike, s1), 0x80061BF8 (third, s0); seen in a race,
// 16 Dec. Watched PCs are block starts. At each, the entry
// about to be read gets that bar's colour for its state (the
// level tells low from flashing), so the game's own thresholds, flashing and
// warning stay; the game's own colour goes back for every bar not chosen. The
// HUD's player is the view's (0x800C8CD4, a0). Online nothing is exchanged:
// the game's own colours.
namespace bars {
int view=0;
struct Read{uint32_t pc;int level,bar;bool player;};
const Read reads[]={{0x80061158u,18,0,true},{0x8006127Cu,19,1,true},{0x80060F8Cu,16,-1,true},
                    {0x800618FCu,17,0,false},{0x80061A34u,17,1,false},{0x80061BF8u,16,-1,false}};
}
// A fade (rr_bar_fade) cannot be a flat box's one colour: the table gets a
// marker (R 1, G 3, B 0x40 + slot) and gpu.c draws a box of that colour as the
// slot's fade (gpu_geometry.py bar_fades). One slot per read and state, so a
// slot only changes when its choice does.
extern "C" void rr_bar_fade_set(int slot,uint32_t left,uint32_t right);
static void bar_colours(uint32_t pc){
    CPUState*c=debug_cpu_ptr;if(!c)return;
    if(pc==0x800C8CD4u){bars::view=c->gpr[4]<2?(int)c->gpr[4]:0;return;}
    const bars::Read*rd=nullptr;for(const auto&r:bars::reads)if(r.pc==pc){rd=&r;break;}
    if(!rd||word(pc)!=0x00031880u||word(pc+4)!=0x3C02800Du||word(pc+8)!=0x2442C698u)return;   // sll v1,v1,2; the table 0x800CC698
    const uint32_t idx=c->gpr[3];if(idx>2||!range(0x800CC698,12))return;
    int state=idx==2?RR_BAR_FULL:idx==1?RR_BAR_MID:(int32_t)c->gpr[rd->level]<33?RR_BAR_FLASH:RR_BAR_LOW;
    load_options();int seat=bars::view;
    if(const int pick=rd->player&&rd->bar>=0&&seat==0?rrpc::showroom_bar_state(rd->bar):-1;pick>=0){   // the showroom: the state being picked, at its length (the box's width field, level / 4), for the player shown
        static const uint8_t len[RR_BAR_STATES]={31,20,12,5};state=pick;const uint32_t box=c->gpr[16];
        if(range(box+0x1C,2))put_half(box+0x1C,pick==RR_BAR_FLASH&&SDL_GetTicks()/250%2?0:len[pick]);
        rrpc::showroom_bar_hook(rd->bar,c->gpr[21],box);seat=std::max(0,rrpc::showroom_seat());}
    int v=0;if(rd->bar>=0&&!rrpc::netplay()&&(rd->player||options.more[RR_LOOK_BARS_FOR-RR_LOOK_KINDS][seat]))v=options.more[RR_LOOK_BAR(rd->bar,state)-RR_LOOK_KINDS][seat];
    uint32_t rgb=rr_bar_rgb(v,state),fl,fr;const uint32_t e=0x800CC698u+4u*idx;
    if(rr_bar_fade(v,&fl,&fr)){const int slot=(int)(rd-bars::reads)*RR_BAR_STATES+state;rr_bar_fade_set(slot,fl,fr);rgb=0x010340u+(uint32_t)slot;}
    const uint8_t want[3]={(uint8_t)(rgb>>16),(uint8_t)(rgb>>8),(uint8_t)rgb};
    for(int k=0;k<3;k++)if(byte_at(e+k)!=want[k]){psx_mod_write_byte(e+k,want[k]);if(v)psx_mod_counter_add("rr.look.bar_writes",1);}
}
// Part colours (owner, 16 Dec: "change their rider's colours by part"). A rider
// palette is not split by part: one colour ramp serves the jacket, the arms,
// the trousers and the helmet alike (checked on all seven outfit textures,
// work/private/claude/looks/partmap.txt). The texture is: every model part
// has its own area of the 128x60 outfit sheet (rider models 150 and 159, LOD 0):
//   u < 84: the torso, v < 43 chest and belly (jacket), v >= 43 hips (trousers);
//   u >= 84, v < 13: hands (u < 96, gloves) and arms (jacket);
//   u >= 84, v 13-26: feet (u < 97) and lower legs (u < 110), one boot up to the knee on every sheet (owner, 22 Dec;
//     not Spaz's jumpsuit), then upper legs (trousers);
//   u >= 84, v >= 27: the head (helmet, cap or hair).
// So each part with a colour gets its own copy of the rider's palette (as the
// race has it: outfit and Colours already applied) with the part's material
// ramp recoloured (ramp_paint below),
// in VRAM the race leaves empty: the strip under the second frame buffer,
// x 0-383, y 496-511 (empty in race dumps; written only while empty or holding
// what was written last). Seat s, part p: x = 128 * (p % 3), y = 511 - 2s - p/3.
// The game writes the rider's polygons (GT3/GT4, the rider's palette) into the
// primitive ring (*(0x8005B470) + 0x10C, as the race text) between the view
// draw and its HUD (parts_draw); each polygon of a coloured part is pointed at
// that part's palette by its texture position.
namespace parts {
struct Row{uint16_t px[128];bool valid,sent;};Row rows[2][RR_LOOK_PARTS];   // sent: px is what was last written there, in use or not
struct Seat{uint32_t rider;uint16_t clut;bool any;};Seat seats[2];
struct Draw{uint32_t start;};Draw draw{0};
void xy(int seat,int p,int&x,int&y){x=128*(p%3);y=511-2*seat-p/3;}
// The game's rider palettes are five shade ramps, light to dark: entries 0-29,
// 30-59, 60-89, 90-119 and 120-126 (127 black). Each ramp is one material of the
// outfit sheet (jacket, straps, trousers, skin, a helmet's stripe...), and the
// game's colour schemes give each ramp a colour (BBLEVEL1.TEX PBNK slots 4-12, 16
// Dec). A part colour does the same: only the part's material, worked out from
// each outfit sheet by texture id (the ramp each part's area is mostly drawn in,
// skin left out; bit r = ramp r): jacket, trousers, gloves, boots, helmet.
// Faces, skin, goggles, visors, hair (but Spaz's) and the other ramps stay.
// (The DeSades lieutenant and captain: only the hair on top of the mask or helmet, owner, 21 and 22 Dec; its goggles share the hair's ramp, so
// parts_draw also goes by its place on the sheet, the dome at u 84-98, v 36 on.)
// (The police helmet: its dome and rim, two ramps; sunglasses stay dark.)
// trim: the part's pattern, a second material with its own row (jacket, trousers, helmet; owner, 22 Dec: Lt Tasha's
// purple and orange). A part's colour leaves it alone.
// ref (21 Dec): how bright (0-31) the part's own area of the sheet is, a little over its middle: the shade that takes
// the colour. The DeSades' leathers are drawn in the darkest end of their ramp (3 of 31), so against the ramp's middle
// every trousers colour came out black. 0: the ramp's middle.
struct Mat{uint8_t lect,part[RR_LOOK_PARTS],trim[RR_LOOK_PARTS],ref[RR_LOOK_PARTS];};
const Mat mats[]={{52,{4,4,1,1,4},{2,2,0,0,2},{0,0,4,3,0}},{51,{5,1,1,1,5},{2,2,0,0,2},{16,12,4,3,16}},{4,{8,1,9,9,4},{6,4,0,0,10},{23,14,6,6,24}},   // Kaffe Capt, Lt, grunt
                  {3,{4,1,1,1,4},{2,2,0,0,0},{15,6,6,4,13}},{2,{2,1,1,1,4},{1,4,0,0,0},{17,5,5,4,18}},{1,{1,4,1,1,1},{2,1,0,0,0},{12,8,5,4,10}},     // DeSades Capt, Lt, grunt (the straps: the rest is skin)
                  {56,{1,2,1,1,4},{16,4,0,0,16},{7,0,7,3,20}},{RR_SPAZ_TEXTURE,{7,7,0,1,0},{0,0,0,0,0},{0,0,0,0,0}}};   // police; Spaz (suit; bare hands; his hair's colours are in his face too: never changed, owner, 22 Dec)
const Mat mat_other={0,{1,4,1,1,1},{0,0,0,0,0},{0,0,0,0,0}};
// A ramp in colour rgb, keeping its shading: its middle entry (the 11th; a short
// ramp's 4th) takes the colour, each other entry the colour at its own brightness
// against the middle one; past full brightness it goes toward white.
void ramp_paint(const uint16_t*src,uint16_t*out,int first,int n,uint32_t rgb,int ref){   // ref: that brightness takes the colour instead; lighter entries keep the ramp's own steps
    const double R=(rgb>>16&255)/255.0,G=(rgb>>8&255)/255.0,B=(rgb&255)/255.0;const int mid=std::max(1,shade(src[first+(n>=30?10:3)]).v);
    for(int i=first;i<first+n;i++){const uint16_t c=src[i];if(!(c&0x7fff)){out[i]=c;continue;}
        const int v=shade(c).v;const double k=ref>0&&ref<mid?(v<=ref?v/(double)ref:1+(v-ref)/(double)mid):v/(double)mid;double r=R*k,g=G*k,b=B*k;const double top=std::max({r,g,b});
        if(top>1){const double w=std::min(1.0,(top-1)*.5);r=r/top*(1-w)+w;g=g/top*(1-w)+w;b=b/top*(1-w)+w;}
        auto q=[](double x){return std::clamp((int)(x*31+.5),0,31);};
        out[i]=(uint16_t)((c&0x8000)|q(r)|q(g)<<5|q(b)<<10);if(!(out[i]&0x7fff))out[i]|=0x0400;}   // never 0: transparent on the PS1
}
int part_of(int cu,int cv,bool spaz){
    if(cu<84)return cv>=43?1:0;
    if(cv>=27)return 4;
    if(cv<13)return cu<96?2:0;
    return cu<(spaz?97:110)?3:1;
}
}
static void parts_apply(uint32_t rec,unsigned players,unsigned seat,unsigned o){
    using namespace parts;if(seat>1||o>1)return;Seat&st=seats[seat];st.any=false;
    const uint32_t rider=word(rec+0x38);if(!range(rider,0x64))return;
    const uint32_t r24=word(rider+0x24);if(!(r24&0x400)||(r24&0x800))return;
    int x,y;unsigned m;if(!palette_xy(r24>>12&63,players,x,y,m)||m!=128)return;
    bool any=false;if(rr_colour_custom(options.colour[o]))for(int k=RR_LOOK_JACKET;k<=RR_LOOK_HELMET2;k++)if(k!=RR_LOOK_SKIN&&options.more[k-RR_LOOK_KINDS][o])any=true;   // only with Colours: Custom
    const int r3=rr3d_worn_by(rider),preset=r3?rr3d_preset[seat]:-1;   // r3: a Road Rash 3D rider (1 + whose): its own part map and colours (rr3d_race.h)
    if(!any&&preset<0)return;
    uint16_t src[128];for(unsigned i=0;i<128;i++)src[i]=gpu_vram_peek_cpu(x+(int)i,y);
    st.rider=rider;st.clut=(uint16_t)(y<<6|x>>4);
    const Mat*mat=&mat_other;const uint32_t tex=word(0x8005B2E4)+12u*(uint16_t)half(rider+0x4A);
    if((uint16_t)half(rider+0x4A)<64&&range(tex,12)){const uint8_t id=rr3d_spaz_by(rider)?(uint8_t)RR_SPAZ_TEXTURE:byte_at(tex);for(const Mat&mt:mats)if(id==mt.lect)mat=&mt;}
    static const int trim_kind[RR_LOOK_PARTS]={RR_LOOK_JACKET2,RR_LOOK_TROUSERS2,-1,-1,RR_LOOK_HELMET2};bool wrote=false;
    for(int p=0;p<RR_LOOK_PARTS;p++){Row&row=rows[seat][p];const int trim=preset>=0||trim_kind[p]<0?-1:rr_part_rgb(options.more[trim_kind[p]-RR_LOOK_KINDS][o]);
        const int rgb=preset>=0?(p==4&&rr3d_open_face(rr_rr3d_index(options.outfit[o]))?-1:preset):rr_part_rgb(options.more[RR_LOOK_JACKET-RR_LOOK_KINDS+p][o]);
        if((rgb<0&&trim<0)||(!r3&&!(rgb>=0&&mat->part[p])&&!(trim>=0&&mat->trim[p]))){row.valid=false;continue;}
        int px,py;xy((int)seat,p,px,py);uint16_t now[128],want[128];bool empty=true;
        for(unsigned i=0;i<128;i++){now[i]=gpu_vram_peek_cpu(px+(int)i,py);if(now[i])empty=false;want[i]=src[i];}
        if(r3){if(!rr3d_part_paint(r3-1,p,src,want,rgb,preset>=0,trim)){row.valid=false;continue;}}
        else for(int r=0;r<5;r++){if(rgb>=0&&mat->part[p]>>r&1)ramp_paint(src,want,30*r,r<4?30:7,(uint32_t)rgb,mat->ref[p]);
            else if(trim>=0&&mat->trim[p]>>r&1)ramp_paint(src,want,30*r,r<4?30:7,(uint32_t)trim,0);}
        // Between races the graphics card's copy of these rows can be cleared while the one read here still holds
        // them (21 Dec: no head and no boots in a second race), so they are sent again every couple of seconds.
        static uint64_t sent[2][RR_LOOK_PARTS];const uint64_t t=rrpc::pc_ms();const bool same=!std::memcmp(now,want,256);   // online the game's own clock: the same on every PC
        if(same&&t-sent[seat][p]<2000){std::memcpy(row.px,want,256);row.valid=row.sent=true;st.any=true;continue;}
        // Ours too after a time as Original (21 Dec: a part put back to Original could never be coloured again).
        if(!empty&&!same&&!(row.sent&&!std::memcmp(now,row.px,256))){row.valid=false;psx_mod_counter_add("rr.look.parts_no_room",1);continue;}
        if(!upload_ok()){if(same){row.valid=true;st.any=true;}continue;}
        sent[seat][p]=t;gpu_write_gp0(0xA0000000u);gpu_write_gp0((uint32_t)py<<16|(uint32_t)px);gpu_write_gp0(1u<<16|128u);
        for(unsigned i=0;i<128;i+=2)gpu_write_gp0(want[i]|(uint32_t)want[i+1]<<16);
        std::memcpy(row.px,want,256);row.valid=row.sent=true;st.any=true;wrote=true;psx_mod_counter_add("rr.look.parts_palettes",1);
    }
    if(wrote&&rrpc::netplay()&&gl_renderer_cpu_auth_dual())gl_renderer_restage_vram_after_savestate();   // as paint_bike
}
// The riders are drawn after the view's own draw (0x800C8B24 queues them; 0x80035958
// draws the queue) into the primitive ring, and the view goes to the GPU with
// DrawOTag 0x80048DB4 (two passes: 0x80035C78, 0x80035E04), before its HUD
// (0x800C8CD4). A player's rider palette slot is that rider's alone, so every
// polygon of the view on it is that rider's: at each DrawOTag each polygon written
// since the last is pointed at its part's palette.
extern "C" uint32_t rr_ring_top(void);   // pc_services.cpp
static void parts_draw(uint32_t pc){
    using namespace parts;if((pc!=0x800C8B24u&&pc!=0x80048DB4u&&pc!=0x800C8CD4u)||!debug_cpu_ptr)return;
    if(pc==0x800C8CD4u){draw.start=0;return;}
    const uint32_t arena=word(0x8005B470);if(!range(arena,0x110))return;
    if(pc==0x800C8B24u){draw.start=race()&&(seats[0].any||seats[1].any)?word(arena+0x10c)&RR_RAM_MASK:0;return;}
    const uint32_t start=draw.start,end=word(arena+0x10c)&RR_RAM_MASK;draw.start=start?end:0;   // the next DrawOTag of the view goes on from here
    if(!start||!race()||cop_race(race_mode()))return;
    uint16_t cluts[2][RR_LOOK_PARTS]{},mine[2]{};int u0[2]{},v0[2]{};bool any=false,hair[2]{},spaz[2]{};int r3[2]{},vs[2]{1,1};   // vs: Spaz's sheet at half height
    for(int s=0;s<2;s++){const Seat&st=seats[s];if(!st.any||!range(st.rider,0x64)||(uint16_t)half(st.rider+0x4A)>=64)continue;
        const uint32_t e=word(0x8005B2E4)+12u*(uint16_t)half(st.rider+0x4A);if(!range(e,12))continue;
        u0[s]=byte_at(e+2);v0[s]=byte_at(e+3);r3[s]=rr3d_worn_by(st.rider);hair[s]=!r3[s]&&(byte_at(e)==2||byte_at(e)==3);spaz[s]=byte_at(e)==RR_SPAZ_TEXTURE;if(const int z=rr3d_spaz_by(st.rider)){spaz[s]=true;vs[s]=rr3d_half[z-1]?2:1;}
        for(int p=0;p<RR_LOOK_PARTS;p++){int x,y;xy(s,p,x,y);
            if(rows[s][p].valid&&gpu_vram_peek_cpu(x+1,y)==rows[s][p].px[1]&&gpu_vram_peek_cpu(x+64,y)==rows[s][p].px[64]){cluts[s][p]=(uint16_t)(y<<6|x>>4);mine[s]=st.clut;any=true;}}}
    if(!any)return;
    auto*r=memory_get_ram_ptr();int n=0;
    auto walk=[&](uint32_t a,uint32_t end){
        // Each packet: a tag (length in its top byte), then commands: the rider's are a
        // texture window (E2), the polygon, and one more setting.
        while(a+4<=end&&a+4<=RR_RAM_SIZE){
            const unsigned len=r[a+3];if(!len||len>32||a+4+4*len>RR_RAM_SIZE)break;
            for(uint32_t w=a+4,stop=a+4+4*len;w+4<=stop;){
                const unsigned code=r[w+3];
                if(code>=0xE0||!code){w+=4;continue;}   // settings, no-ops
                const bool gour=(code&0xF4)==0x34,flat=(code&0xF4)==0x24,quad=code&8;
                if(!gour&&!flat)break;
                const unsigned words=gour?(quad?12:9):(quad?9:7);if(w+4*words>stop)break;
                uint16_t clut;std::memcpy(&clut,r+w+10,2);
                for(int s=0;s<2;s++)if(mine[s]&&clut==mine[s]){
                    const unsigned corners=quad?4:3,stride=gour?12:8;int cu=0,cv=0;
                    for(unsigned k=0;k<corners;k++){const uint32_t q=w+8+k*stride;cu+=r[q]-u0[s];cv+=r[q+1]-v0[s];}
                    int p=r3[s]?rr3d_part_at(r3[s]-1,cu/(int)corners,cv/(int)corners):part_of(cu/(int)corners,vs[s]*cv/(int)corners,spaz[s]);
                    if(p==4&&hair[s]&&(cu/(int)corners>=99||cv/(int)corners<36))p=-1;
                    if(p>=0&&cluts[s][p]){std::memcpy(r+w+10,&cluts[s][p],2);n++;}
                    break;}
                w+=4*words;
            }
            a+=4+4*len;
        }
    };
    if(end>=start)walk(start,end);
    else{const uint32_t top=rr_ring_top();walk(start,top?(top-1)&RR_RAM_MASK:0);walk(word(arena+0xF0)&RR_RAM_MASK,end);}   // the ring wrapped: to its top, then from its base
    if(n)psx_mod_counter_add("rr.look.parts_polys",n);
}
