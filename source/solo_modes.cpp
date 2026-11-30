// Solo modes: Championship and Wanted (owner, 22 Nov 2026). LGPL-2.1-or-later. Original author code.
//
// One row under Time Trial on the Solo page, More Modes, opens a sub-menu on the same page
// (Championship / Wanted), and each mode has its own page: the game's Time Trial page, headed
// CHAMPIONSHIP: / WANTED:, with Rank and Course held for the mode and the Race row's help saying where
// the series stands. All of it is the game's own pages, rows, fonts and help box (owner, 23 Nov: the
// screens must "look native to the game, not have its own separately built menus"). Every race is
// still the game's own Time Trial race, started from that page: this file picks the course, rank
// and Race Options for each round and keeps score between races.
//
//  Championship: six rounds, two courses at each rank (Grunt, Lieutenant, Captain, in that
//  order), with opponents on and the same field every round: the Random riders picks
//  (rider_enhancements.cpp) are drawn from one seed for the whole series, so the fifteen rivals
//  keep their names and looks. Points for the top ten (15 12 10 8 6 5 4 3 2 1), places from each
//  rider's race record (+0x27, +0x28 the finish time).
//  Wanted (endless, 23-24 Nov 2026): cops on, traffic on, and the fifteen opponents ride as police
//  (look and "Officer" names, rider_enhancements.cpp police_apply), starting behind Player 1
//  (rider_enhancements.cpp wanted_grid). The game rides his bike off the line for the first seconds
//  (the opening, Five-O's auto-drive start), then hands it over, and the police chase him along the
//  roads he takes (police_drive). There is no finish line: the race overlay's per-player "done"
//  check (0x800B9574, a watched PC in fast_timing.py; v0 = Player 1's done bit, a0 = the race
//  record) counts a rider as done when the record's +0x28 is set (crossed the line) or its status
//  +0x27 is 248 or more (out: 0xFE busted, 0xFF wrecked). solo_observe clears the bit unless the
//  rider is out, so the run goes on through the streamed world until a bust or wreck ends it.
//  Knocked off with a police rider stopped beside him is a bust (police_bust). The heat rises with
//  time on the run (heat 1-5, one step a minute): the police bikes get faster, the riders tougher
//  and more of them are kept on him; the game's own Time Trial clock stays up all run and the heat
//  shows under it (hud_enter / hud_leave). The longest run is kept in launcher.ini [solo]
//  wanted_best_seconds.
//
// The Solo page's rows and the sub-menu: see "the Solo page rows" below. The block (0x801FA800) lies
// above the race heap (ends near 0x801FA000) and below Jail Break's YOU table (0x801FB440); Race
// Options' Random riders row uses 0x801FA000-0x801FA4C8.
//
// The Time Trial page (0x80099118): the rank list descriptor 0x80087098 (+3 the index 0-2) with the frontend rank 0x800D80DC (0/2/4); the course list
// descriptor 0x80086FF8 (+3 the index: 0-8 the stock courses, race 56 + index, three per rank;
// 9-14 the beta courses) with the race id 0x800D80E0; Race Options' Opponents / Traffic / Cops
// descriptors 0x800884B0 / B8 / C0 (+3: 0 On, 1 Off) with the frontend flags 0x800D80E1-E3
// (1 On). All are held every host frame while a series shows the page, as the online setup
// holds the multiplayer rows (netplay_session.cpp setup_tick).
//
// Results: while racing (race config *(0x8005B2F8) flag 1) each rider's seat (+0xAC), place and
// finish time (its race record, actor +0x43C: +0x27 the place, 0-based, or 0xFE busted / 0xFF
// wrecked; +0x28 the finish time once over the line) are kept; Player 1's place stops at the line.
// When the results show (flag 6) the round is scored. A race left from the pause menu without
// a results screen scores nothing, and the round is run again.
#include <array>
#include <atomic>
#include <cstdint>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <windows.h>
#include "cpu_state.h"
#include "rider_enhancements.h"
#include "solo_modes.h"
#include "mod_plugins.h"
#include "pc_services.h"

extern "C" uint8_t*memory_get_ram_ptr(void);
namespace rrpc{bool netplay();const wchar_t*settings_file();}

namespace {
constexpr uint32_t PAGE_PTR=0x8009C5C8,SOLO_PAGE=0x800990C8,SOLO_STOCK=0x8008A8D4,TABLE=0x801FA800,REC=120;
constexpr unsigned STOCK_RECS=10,RECS=11,ROW_MORE=10;
constexpr uint32_t TT_PAGE=0x80099118,COURSE_DESC=0x80086FF8,RANK_DESC=0x80087098,OPTIONS=0x800884B0,FE=0x800D80D8;
constexpr uint32_t CFG=0x8005B2F8,RIDERS=0x8005B3A0,STRINGS=0x8005AC8C+0x8B8;

uint8_t*ram(){return memory_get_ram_ptr();}
bool range(uint32_t a,uint32_t n){return a>=0x80000000u&&(a&0x1fffff)+n<=0x200000u&&(a>>21)==0x400u;}
uint32_t word(uint32_t a){uint32_t v=0;if(range(a,4))std::memcpy(&v,ram()+(a&0x1fffff),4);return v;}
uint16_t half(uint32_t a){uint16_t v=0;if(range(a,2))std::memcpy(&v,ram()+(a&0x1fffff),2);return v;}
uint8_t byte_at(uint32_t a){return range(a,1)?ram()[a&0x1fffff]:0;}
bool frontend(){return word(0x80069D98)==0x25058C84u;}
const char*guest_text(uint32_t a){return range(a,1)?(const char*)ram()+(a&0x1fffff):"";}
const char*game_string(int id){const uint32_t t=word(STRINGS);if(!range(t,4u*(unsigned)id+4))return "";return guest_text(word(t+4u*(unsigned)id));}
// Tests only (RR_CODE_WATCH=file of address/word pairs): reports the first change to any game code
// word after a race starts, with the step it happened in, to find what overwrites code (27 Nov crashes).
struct CodeWatch{std::vector<uint32_t> a,w;std::vector<uint8_t> live;bool tried=false,armed=false;int reports=0;
    void load(){tried=true;const char*e=std::getenv("RR_CODE_WATCH");if(!e)return;FILE*f=std::fopen(e,"rb");if(!f)return;
        uint32_t p[2];while(std::fread(p,4,2,f)==2){a.push_back(p[0]);w.push_back(p[1]);}std::fclose(f);live.assign(a.size(),0);
        std::printf("rr-codewatch: %zu words loaded\n",a.size());std::fflush(stdout);}
    void arm(){size_t n=0;for(size_t i=0;i<a.size();i++){live[i]=word(a[i])==w[i];n+=live[i];}armed=true;
        std::printf("rr-codewatch: armed, %zu words match\n",n);std::fflush(stdout);}
    void check(const char*tag,bool racing){if(!tried)load();if(a.empty())return;if(!racing){armed=false;return;}if(!armed){arm();return;}
        for(size_t i=0;i<a.size();i++)if(live[i]&&word(a[i])!=w[i]){live[i]=0;if(reports<40){reports++;
            std::printf("rr-codewatch: code 0x%08X changed 0x%08X -> 0x%08X in step '%s' (tick %llu)\n",a[i],w[i],word(a[i]),tag,(unsigned long long)GetTickCount64());std::fflush(stdout);}}}
} code_watch;

// ---- the series ----
enum Mode{NONE=0,CHAMP=1,WANTED=2};
constexpr int kRounds=6;
struct Series{
    int mode=NONE,round=0;bool over=false;uint64_t seed=0;
    int course[kRounds]{};            // Championship: course index per round
    int points[16]{};                 // by seat; seat 0 is Player 1
    int last_place=0,last_points=0;bool last_valid=false;
    int level=1,wanted_course=0;double wanted_time=0;bool busted=false,wrecked=false,escaped=false,new_best=false;
    int rank=1;                       // Wanted: the Time Trial page's Rank row (0 Grunt = Hard, 1 Lieutenant = Medium, 2 Captain = Easy)
    int down=0,rewards=0;             // Wanted: police knocked off this run, rewards given
    std::string names[16];            // the rivals' names, read in races (the race string table)
} S;
int pending=NONE;uint64_t pending_at=0;   // chosen on the Solo page, starts on the Time Trial page
int last_mode=NONE;                   // the mode last played (the sub-menu lights it)
const int kPoints[10]={15,12,10,8,6,5,4,3,2,1};
uint64_t rng_state=1;uint64_t rng(){rng_state^=rng_state<<13;rng_state^=rng_state>>7;rng_state^=rng_state<<17;return rng_state;}

int setting(const wchar_t*key,int def){const wchar_t*f=rrpc::settings_file();return f&&*f?(int)GetPrivateProfileIntW(L"solo",key,def,f):def;}
void save_setting(const wchar_t*key,int v){const wchar_t*f=rrpc::settings_file();if(!f||!*f)return;wchar_t t[24];std::swprintf(t,24,L"%d",v);WritePrivateProfileStringW(L"solo",key,t,f);}

void start(int mode){
    S=Series{};S.mode=mode;S.seed=(GetTickCount64()|1)*0x9E3779B97F4A7C15ull;rng_state=S.seed|1;
    if(mode==CHAMP){for(int r=0;r<3;r++){int a=(int)(rng()%3),b=(a+1+(int)(rng()%2))%3;S.course[2*r]=3*r+std::min(a,b);S.course[2*r+1]=3*r+std::max(a,b);}
        rrpc::random_series(S.seed);}
    else{S.level=1;S.wanted_course=(int)(rng()%3);if(const char*e=std::getenv("RR_WANTED_COURSE"))S.wanted_course=std::clamp(std::atoi(e),0,2);rrpc::random_series(0);   // RR_WANTED_COURSE: tests
        if((word(RANK_DESC)&0xFF)==3)S.rank=std::clamp((int)byte_at(RANK_DESC+3),0,2);}   // the page's Rank row (the difficulty)
    psx_mod_counter_add(mode==CHAMP?"rr.solo.champ_start":"rr.solo.wanted_start",1);
}
void tt_restore();void tt_words_off();
void stop(){if(S.mode)psx_mod_counter_add("rr.solo.stop",1);S=Series{};rrpc::random_series(0);tt_restore();tt_words_off();}
int rank_of_round(){return S.mode==CHAMP?S.round/2:S.mode==WANTED?std::clamp(S.rank,0,2):0;}
// Wanted's difficulty (owner, 24 Nov: "Easy you get the captain bikes and cops are less aggressive,
// medium you get the LT bikes and bikes have normal agression, and hard you get the grunt bikes and
// they are quite aggressive earlier on"). The Time Trial page's own Rank row picks it (shown as
// Difficulty in Wanted, wanted_page), so the Bike row offers that rank's bikes as the game has it.
struct Tune{const char*name;int pack,heat_from,heat_step;double engine,health;int cool,cool_rand;uint64_t bust_hold,place_gap;};
const Tune kTune[3]={   // by difficulty: 0 Easy (Captain), 1 Medium (Lieutenant), 2 Hard (Grunt)
    {"Easy",  2,1,75,0.06,0.10,48,48,1600,1600},
    {"Medium",3,1,60,0.08,0.15,24,24,1200,1100},
    {"Hard",  4,2,45,0.10,0.20,12,16, 900, 700}};
int difficulty(){return 2-std::clamp(S.rank,0,2);}
const Tune&tune(){return kTune[difficulty()];}
constexpr int kHeatMax=5,kRewardEvery=3;   // heat 1-5, a step every heat_step seconds on the run; a reward every 3 police down
int heat(){return std::min(kHeatMax,tune().heat_from+(int)S.wanted_time/tune().heat_step);}
int course_of_round(){return S.mode==CHAMP?S.course[std::min(S.round,kRounds-1)]:3*rank_of_round()+S.wanted_course;}
std::string seat_name(unsigned seat){
    if(seat==0){const auto&o=rrpc::rider_options();return o.names&&o.name[0][0]?std::string(o.name[0]):std::string("You");}
    return seat<16&&!S.names[seat].empty()?S.names[seat]:"Rider "+std::to_string(seat);
}

// ---- the Solo page rows (owner, 23 Nov: the modes' screens must "look native to the game, not
// have its own separately built menus") ----
// The Solo page (page struct 0x800990C8: +4 the lit record, +8 the record count, +0x10 the table;
// stock table 0x8008A8D4, 10 records of 120 bytes: 2/3/4 Jail Break / Five-O / Time Trial, type 12
// action rows, +18 the action (5/6/7), +20 the label's string id, +38 label y, +50 bar y; record 5
// the help box (x +16, y +18), which shows the lit row's label id + 1) uses a copy at 0x801FA800
// while it is shown, in one of two layouts:
//  - the page: the stock records and a More Modes row, a copy of the Time Trial row 20 lower, the
//    help box 6 lower to clear it;
//  - the More Modes sub-menu (Cross on More Modes): Championship and Wanted in Jail Break's and
//    Five-O's places, the stock rows out, the help box 40 higher; heading MORE MODES:
//    (menu_titles.cpp, in the game's title lettering). Triangle / Circle go back to the page.
// Our rows are copies of the Time Trial row (action 7 opens the Time Trial page, which each mode
// uses for its races) with label ids 68 / 70 ("Opponents" / "Cops", drawn only on Race Options):
// while this page shows, those ids and the next ones (their help) point at our words in guest RAM
// (0x801FB180-0x801FB43F, free in the frontend), so the game draws, wraps and lights them itself.
// Championship is parked (owner, 24 Nov: "park for now, so you can remove it but keep all the code
// needed to add it back in"; Wanted first): with kChampionship false the Solo page's extra row is
// Wanted itself (Cross opens the Time Trial page as WANTED:) and the sub-menu is never built. Set it
// true to bring back More Modes -> Championship / Wanted; all of Championship's code is still here.
constexpr bool kChampionship=false;
// Wanted is hidden too (owner, 30 Nov: "Hide Wanted first", after a crash): false keeps the Solo page
// stock, so no mode can start; all of Wanted's code stays. Set it true to bring the row back.
constexpr bool kWantedShown=false;
constexpr unsigned SUB_RECS=9;
constexpr uint32_t L_MORE=0x801FB180,H_MORE=0x801FB190,L_CHAMP=0x801FB200,H_CHAMP=0x801FB210,
    L_WANTED=0x801FB280,H_WANTED=0x801FB290,INFO=0x801FB300,INFO_END=0x801FB440;
constexpr uint16_t LABEL_A=68,LABEL_B=70,RACE_HELP=60;   // RACE_HELP: the Time Trial page's Race row help
// Wanted's page words (Difficulty for Rank, wanted_page): 0x801FAE00-0x801FAEF0, free in the frontend
// past the Solo page's block (0x801FA800-0x801FAD38); cleared when Wanted stops.
constexpr uint32_t D_WORDS=0x801FAE00,D_END=0x801FAEF0,D_HARD=D_WORDS,D_MEDIUM=D_WORDS+16,D_EASY=D_WORDS+32,
    D_HARD_UP=D_WORDS+48,D_MEDIUM_UP=D_WORDS+64,D_EASY_UP=D_WORDS+80,D_LABEL=D_WORDS+96,D_INFO=D_WORDS+112,D_HELP=D_WORDS+128;
constexpr uint16_t RANK_LABEL=35,RANK_INFO=24;   // the Time Trial page's Rank row (help: 36) and the info panel's "Rank:"
bool ours=false,sub=false,sub_want=false,light_mode_row=false;uint8_t written[RECS*REC+16];
const char kMarker[]="RR-SOLO-ROWS";   // after the records: our block
bool stock_ok(){return word(SOLO_PAGE+0x10)==SOLO_STOCK&&half(SOLO_PAGE+8)==STOCK_RECS&&half(SOLO_STOCK+4*REC+8)==12&&half(SOLO_STOCK+4*REC+18)==7&&half(SOLO_STOCK+4*REC+20)==47&&half(SOLO_STOCK+2*REC+20)==43&&half(SOLO_STOCK+5*REC+8)==16;}
bool on_ours(){return word(PAGE_PTR)==SOLO_PAGE&&word(SOLO_PAGE+0x10)==TABLE&&half(SOLO_PAGE+8)==(sub?SUB_RECS:RECS);}
const char*const kModeHelp[2]={
    "Six races at three ranks against the same fifteen riders. Points for the top ten; most points wins.",
    "Police on your tail and no finish line. Ride anywhere, stay on the bike. The longer you last, the hotter."};
const char kMoreHelp[]="Two more ways to ride: a six-race Championship, or Wanted, an endless run from the police.";
// Guest text: written only when it differs.
void put_text(uint32_t at,const char*t,uint32_t cap){
    const size_t n=std::min<size_t>(std::strlen(t),cap-1);
    for(size_t i=0;i<=n;i++){const uint8_t b=i<n?(uint8_t)t[i]:0;if(byte_at(at+(uint32_t)i)!=b)psx_mod_write_byte(at+(uint32_t)i,b);}
}
// A string id pointed at our words while wanted, its own pointer back after (only if it is still ours:
// the race loads its own table in the same place).
struct StrOver{uint16_t sid;uint32_t orig=0,text=0;bool on=false;};
StrOver over[8]={{LABEL_A},{(uint16_t)(LABEL_A+1)},{LABEL_B},{(uint16_t)(LABEL_B+1)},{RACE_HELP},{RANK_LABEL},{(uint16_t)(RANK_LABEL+1)},{RANK_INFO}};
void str_over(StrOver&o,uint32_t text){   // text 0: not wanted
    const uint32_t t=word(STRINGS);if(!range(t,4u*o.sid+4)){o.on=false;return;}
    const uint32_t a=t+4u*o.sid,now=word(a);
    const bool mine=(now>=L_MORE&&now<INFO_END)||(now>=D_WORDS&&now<D_END);   // one of our words (a table that kept them)
    if(text){if((!o.on||(now!=o.text&&now!=text))&&!mine)o.orig=now;o.on=true;o.text=text;if(now!=text)psx_mod_write_word(a,text);}
    else if(o.on||mine){if(mine&&o.orig&&!((o.orig>=L_MORE&&o.orig<INFO_END)||(o.orig>=D_WORDS&&o.orig<D_END)))psx_mod_write_word(a,o.orig);o.on=false;}
}
bool rows_raced=false;   // a race has run since the rows were last put in (its leftovers may be in the block)
void build(bool submenu){
    uint8_t*t=written;const uint8_t*s=ram()+(SOLO_STOCK&0x1fffff);std::memset(t,0,sizeof written);
    auto put16=[](uint8_t*r,unsigned off,int v){const int16_t x=(int16_t)v;std::memcpy(r+off,&x,2);};
    auto get16=[](const uint8_t*r,unsigned off){int16_t x;std::memcpy(&x,r+off,2);return (int)x;};
    auto row=[&](uint8_t*r,const uint8_t*place,uint16_t label){std::memcpy(r,s+4*REC,REC);
        put16(r,38,get16(place,38));put16(r,50,get16(place,50));put16(r,20,label);std::memcpy(r+40,"BTNN",4);put16(r,10,0);};
    unsigned n;
    if(!submenu){std::memcpy(t,s,STOCK_RECS*REC);
        uint8_t r10[REC];std::memcpy(r10,s+4*REC,REC);put16(r10,38,get16(r10,38)+20);put16(r10,50,get16(r10,50)+20);
        row(t+ROW_MORE*REC,r10,LABEL_A);put16(t+5*REC,18,get16(s+5*REC,18)+6);n=RECS;}
    else{std::memcpy(t,s,2*REC);row(t+2*REC,s+2*REC,LABEL_A);row(t+3*REC,s+3*REC,LABEL_B);
        std::memcpy(t+4*REC,s+5*REC,5*REC);put16(t+4*REC,18,get16(s+5*REC,18)-40);n=SUB_RECS;}
    std::memcpy(t+RECS*REC,kMarker,sizeof kMarker);
    for(unsigned i=0;i<sizeof written;i++)if(byte_at(TABLE+i)!=t[i])psx_mod_write_byte(TABLE+i,t[i]);
    // The lit row: the mode's row when back from its page, else the row the game had lit.
    const uint16_t had=half(SOLO_PAGE+4);
    psx_mod_write_half(SOLO_PAGE+4,(uint16_t)(submenu?(S.mode==WANTED||last_mode==WANTED?3:2):(light_mode_row||had>=STOCK_RECS?ROW_MORE:had)));
    light_mode_row=false;
    psx_mod_write_word(SOLO_PAGE+0x10,TABLE);psx_mod_write_half(SOLO_PAGE+8,(uint16_t)n);
    ours=true;sub=submenu;psx_mod_counter_add(submenu?"rr.solo.submenu":"rr.solo.rows_in",1);
}
void solo_page(){
    uint8_t*block=ram()+(TABLE&0x1fffff);
    if(word(PAGE_PTR)==SOLO_PAGE){
        if(S.mode&&!pending){last_mode=S.mode;stop();sub_want=kChampionship;light_mode_row=true;}   // back from a mode's page: its sub-menu (or the Wanted row lit)
        if(ours&&word(SOLO_PAGE+0x10)==SOLO_STOCK){ours=false;psx_mod_counter_add("rr.solo.page_reloaded",1);}
        if(ours){if(sub!=sub_want)build(sub_want);}
        else if(stock_ok()){
            // The block is above the race heap's end (near 0x801FA000) but a race can leave data in it
            // (owner, 22 Nov: the rows were gone after a race, rr.solo.no_room): taken when empty, ours,
            // or after a race, as the Random riders row does (rider_enhancements.cpp random_page).
            const bool mine=!std::memcmp(block+RECS*REC,kMarker,sizeof kMarker);
            bool empty=true;for(unsigned i=0;i<sizeof written&&empty&&!mine;i++)empty=!block[i];
            if(!empty&&!mine&&!rows_raced){psx_mod_counter_add("rr.solo.no_room",1);return;}
            if(!empty&&!mine)psx_mod_counter_add("rr.solo.race_leftovers",1);
            rows_raced=false;build(sub_want);
        }
        if(ours){
            put_text(L_WANTED,"Wanted",16);put_text(H_WANTED,kModeHelp[1],112);
            if(kChampionship){
                put_text(L_MORE,"More Modes",16);put_text(H_MORE,kMoreHelp,112);
                put_text(L_CHAMP,"Championship",16);put_text(H_CHAMP,kModeHelp[0],112);
                str_over(over[0],sub?L_CHAMP:L_MORE);str_over(over[1],sub?H_CHAMP:H_MORE);
                str_over(over[2],sub?L_WANTED:0);str_over(over[3],sub?H_WANTED:0);
            }else{str_over(over[0],L_WANTED);str_over(over[1],H_WANTED);str_over(over[2],0);str_over(over[3],0);}
        }
        return;
    }
    for(int k=0;k<4;k++)str_over(over[k],0);
    if(!ours)return;ours=false;
    // The page left: the stock table back (our rows' lit state on the Time Trial row), then the
    // block cleared while it still holds what was written.
    if(word(SOLO_PAGE+0x10)==TABLE){
        if(!sub)for(unsigned rec=2;rec<5;rec++)for(unsigned i=0;i<4;i++)psx_mod_write_byte(SOLO_STOCK+rec*REC+40+i,block[rec*REC+40+i]);
        const uint16_t lit=half(SOLO_PAGE+4);if(sub||lit>=ROW_MORE)psx_mod_write_half(SOLO_PAGE+4,4);
        psx_mod_write_word(SOLO_PAGE+0x10,SOLO_STOCK);psx_mod_write_half(SOLO_PAGE+8,STOCK_RECS);
    }
    if(!std::memcmp(block+RECS*REC,kMarker,sizeof kMarker))for(unsigned i=0;i<sizeof written;i++)psx_mod_write_byte(TABLE+i,0);
}

// ---- holding the Time Trial page ----
// The player's own Time Trial choices the modes hold (course, Race Options) are kept when a mode
// starts and put back when it stops (owner, 24 Nov: nothing of a mode may "seep into other modes"):
// the descriptors' indexes (+3) and the frontend bytes the race reads. The rank is the player's own
// choice on the page (Wanted's difficulty) and stays as he left it, as the Bike row does.
struct TtSaved{bool on=false;uint8_t rank,fe_rank,course,fe_course,opt[3],fe_opt[3];} tt_saved;
bool tt_lists(){return (word(RANK_DESC)&0xFF)==3&&(word(COURSE_DESC)&0xFF)==15;}
void tt_save(){
    tt_saved=TtSaved{};if(!tt_lists())return;
    tt_saved.rank=byte_at(RANK_DESC+3);tt_saved.fe_rank=byte_at(FE+4);tt_saved.course=byte_at(COURSE_DESC+3);tt_saved.fe_course=byte_at(FE+8);
    for(int i=0;i<3;i++){tt_saved.opt[i]=byte_at(OPTIONS+8*i+3);tt_saved.fe_opt[i]=byte_at(FE+9+i);}
    tt_saved.on=true;
}
void tt_restore(){
    if(!tt_saved.on)return;tt_saved.on=false;if(!frontend()||!tt_lists())return;
    // The course list follows the rank: the saved course if the rank is still the saved one, else the
    // rank's first course, as the game itself does when the rank changes.
    const uint8_t rank=byte_at(RANK_DESC+3),course=rank==tt_saved.rank?tt_saved.course:(uint8_t)(3*rank);
    psx_mod_write_byte(COURSE_DESC+3,course);psx_mod_write_byte(FE+8,rank==tt_saved.rank?tt_saved.fe_course:(uint8_t)(56+course));
    for(int i=0;i<3;i++){const uint32_t d=OPTIONS+8*i;if((word(d)&0xFFFFFF)!=(0x000702u|(uint32_t)(0x0B+i)<<16))continue;
        psx_mod_write_byte(d+3,tt_saved.opt[i]);psx_mod_write_byte(FE+9+i,tt_saved.fe_opt[i]);}
    psx_mod_counter_add("rr.solo.tt_restored",1);
}
void hold_tt_page(){
    if(!S.mode||S.over||word(PAGE_PTR)!=TT_PAGE)return;
    if(!tt_lists())return;   // not the lists this was written for
    if(S.mode==WANTED){const int r=byte_at(RANK_DESC+3);if(r>=0&&r<=2&&r!=S.rank){S.rank=r;psx_mod_counter_add("rr.solo.wanted_difficulty",1);}}
    const int rank=rank_of_round(),course=course_of_round();
    if(S.mode==CHAMP){psx_mod_write_byte(RANK_DESC+3,(uint8_t)rank);psx_mod_write_byte(FE+4,(uint8_t)(rank*2));}
    psx_mod_write_byte(COURSE_DESC+3,(uint8_t)course);psx_mod_write_byte(FE+8,(uint8_t)(56+course));
    const bool want[3]={true,true,S.mode==WANTED};   // Opponents (Wanted: they ride as police), Traffic, Cops
    for(int i=0;i<3;i++){const uint32_t d=OPTIONS+8*i;if((word(d)&0xFFFFFF)!=(0x000702u|(uint32_t)(0x0B+i)<<16))continue;
        if(i>=1&&S.mode==CHAMP)continue;   // Championship: traffic and cops as the player set them
        psx_mod_write_byte(d+3,want[i]?0:1);psx_mod_write_byte(FE+9+i,want[i]?1:0);}
}

// ---- results ----
// Each rider's race record (actor +0x43C) holds its place in the race at +0x27 (0-based; 248 and up
// when out: 0xFE busted, 0xFF wrecked) and its finish time at +0x28 once over the line.
struct Seen{uint16_t seat;bool fin;uint32_t time;int place;};Seen seen[16];int nseen=0,p1_place=0;uint8_t p1_status=0;uint32_t race_clock=0;bool raced=false;
// ---- Wanted: the police field ----
// Every AI rider is a police rider (dressed and named in rider_enhancements.cpp, police_apply).
// The game's own cops bust a rider who is off the bike, but its racers can't, so the bust is ours:
// Player 1 off the bike (vehicle +0x25C 3 crashed / 4 on foot) with a police rider still riding
// (+0x25C under 2) within kBustRange (world position +0xB8 / +0xBC / +0xC0, >> 12; the start grid's
// rows are 250 apart; the chase stops them beside him, police_drive) for tune().bust_hold ms
// -> status 0xFE, the game's own busted ending (and bit 27, the AI hold the game's bust sets).
// The heat makes them stronger: each AI bike block (actor +0x22C, shared, inside LEVEL<n>.PH) has
// its engine curve (+0x3C..+0xAC, 29 words) scaled by 1 + 0.08 per heat step, times a rubber band
// that keeps the pack on you (they start 15 rows ahead of Player 1), looked at once a second: most
// of them ahead (place 8+) 0.55 while the nearest is over 800 away, 0.85 closer; Player 1 leading
// 1.45 with the nearest over kBandFar behind, 1.15 over 600; else 1. (A test bot holding
// accelerate fell 2000 behind at 0.8 in ten seconds.) Each AI rider's
// health (record +0x0D max, +0x0F current) by 1 + 0.15 per step; the originals are put back when
// the race ends.
bool opening();   // the opening (below)
// The bust range is in world units >> 12 (512: 32 position units, about two grid rows).
constexpr int kBustRange=512,kBandFar=1200;
// A block is written only while it still holds exactly what was last written to it (its saved curve
// times its factor): a block the game has loaded again, or memory no longer a bike block, is never
// written (25 Nov: a hidden run froze with the game's draw packets all over RAM; this scaling had
// covered the game's two cops too and kept old addresses, the likeliest writer).
struct Block{uint32_t at;uint32_t curve[29];double f;};std::vector<Block> blocks;int scaled_heat=0;double applied=0;
struct Health{uint32_t rec;uint8_t max,cur;};std::vector<Health> healths;
bool block_holds(const Block&b){for(int j=0;j<29;j++)if(word(b.at+0x3C+4u*j)!=(uint32_t)(int32_t)((int32_t)b.curve[j]*b.f))return false;return true;}
void police_restore(){
    for(const auto&b:blocks)if(range(b.at+0x3C,29*4)&&b.f!=1.0&&block_holds(b))for(int i=0;i<29;i++)psx_mod_write_word(b.at+0x3C+4u*i,b.curve[i]);
    blocks.clear();healths.clear();scaled_heat=0;applied=0;
}
int32_t pos12(uint32_t a,unsigned k){return (int32_t)word(a+0xB8+4u*k)>>12;}
// The nearest AI rider still riding (vehicle +0x25C 1, not out) to Player 1, in world units >> 12.
int64_t nearest_police(bool riding_only){
    const uint32_t base=word(RIDERS);int64_t best=-1;if(!range(base,16*0x448))return -1;
    for(unsigned i=1;i<16;i++){const uint32_t a=base+i*0x448;const uint32_t av=word(a+0x354),ar=word(a+0x43C);
        if(!range(av,0x260)||!range(ar,0x30)||byte_at(ar+0x27)>=248||(riding_only&&word(av+0x25C)>=2))continue;
        int64_t d=0;for(unsigned k=0;k<3;k++){const int64_t e=pos12(a,k)-pos12(base,k);d+=e*e;}
        if(best<0||d<best)best=d;}
    return best;   // squared
}
void police_scale(){
    const int hv=heat();
    const uint32_t base=word(RIDERS);if(!range(base,18*0x448))return;
    static double band=1.0;static uint64_t next=0;const uint64_t now=GetTickCount64();   // looked at once a second
    if(scaled_heat==0)band=1.0,next=0;
    if(now>=next){next=now+1000;const int64_t near2=nearest_police(false);
        const int64_t n=near2<0?0:(int64_t)std::sqrt((double)near2);
        // The police start behind Player 1 (wanted_grid) and chase him: a little faster than his
        // bike while closing in, more the further back the nearest is, so they keep coming.
        band=n>kBandFar?1.7:n>600?1.4:n>120?1.15:1.0;
        if(opening())band=0.8;}   // the opening: he gets away first (24 Nov: caught 3 s after the hand-over)
    const double f=(1.0+tune().engine*(hv-1))*band;
    // The police riders' bike blocks this frame (seats 1-15 only: never Player 1's, never the game's cops').
    uint32_t now_b[16];int nb=0;const uint32_t p1b=word(base+0x22C);
    for(unsigned i=1;i<16;i++){const uint32_t a=base+i*0x448;const unsigned seat=(uint16_t)half(a+0xAC);if(seat<1||seat>=16)continue;
        const uint32_t b=word(a+0x22C);if(!range(b,0xB0)||b==p1b)continue;bool dup=false;for(int k=0;k<nb;k++)dup|=now_b[k]==b;if(!dup)now_b[nb++]=b;}
    // Blocks no longer ridden by police are dropped unwritten; new ones are taken as they are.
    blocks.erase(std::remove_if(blocks.begin(),blocks.end(),[&](const Block&k){for(int j=0;j<nb;j++)if(now_b[j]==k.at)return false;return true;}),blocks.end());
    for(int j=0;j<nb;j++){bool known=false;for(const auto&k:blocks)known|=k.at==now_b[j];
        if(!known){Block k{now_b[j],{},1.0};for(int w=0;w<29;w++)k.curve[w]=word(now_b[j]+0x3C+4u*w);blocks.push_back(k);}}
    for(auto&k:blocks){if(k.f==f)continue;
        if(!block_holds(k)){for(int w=0;w<29;w++)k.curve[w]=word(k.at+0x3C+4u*w);k.f=1.0;psx_mod_counter_add("rr.solo.wanted_block_reloaded",1);if(f==1.0)continue;}
        for(int w=0;w<29;w++)psx_mod_write_word(k.at+0x3C+4u*w,(uint32_t)(int32_t)((int32_t)k.curve[w]*f));k.f=f;}
    if(hv==scaled_heat&&f==applied)return;
    applied=f;if(hv==scaled_heat){psx_mod_counter_add("rr.solo.wanted_band",1);return;}
    // Health: raised by the step's share of the original (riders keep any damage taken).
    const double g=1.0+tune().health*(hv-1),gp=1.0+tune().health*(std::max(scaled_heat,1)-1);
    for(unsigned i=1;i<16;i++){const uint32_t rec=word(base+i*0x448+0x43C);if(!range(rec,0x30))continue;
        Health*h=nullptr;for(auto&x:healths)if(x.rec==rec)h=&x;
        if(!h){healths.push_back({rec,byte_at(rec+0x0D),byte_at(rec+0x0F)});h=&healths.back();}
        const int mx=std::min(127,(int)(h->max*g)),add=(int)(h->max*g)-(int)(h->max*gp);
        psx_mod_write_byte(rec+0x0D,(uint8_t)mx);if(byte_at(rec+0x0F)>0)psx_mod_write_byte(rec+0x0F,(uint8_t)std::clamp((int)byte_at(rec+0x0F)+add,1,mx));}
    scaled_heat=hv;psx_mod_counter_add("rr.solo.wanted_heat_up",1);
}
uint64_t bust_since=0;   // cleared whenever the race is not running (race_tick): a pause never counts
void police_bust(){
    uint64_t&since=bust_since;const uint32_t base=word(RIDERS);if(!range(base,18*0x448)){since=0;return;}
    const uint32_t v=word(base+0x354),rec=word(base+0x43C);if(!range(v,0x260)||!range(rec,0x30)){since=0;return;}
    const uint32_t state=word(v+0x25C);if(state<3||byte_at(rec+0x27)>=248){since=0;return;}
    const int64_t d2=nearest_police(true);const bool near_=d2>=0&&d2<=(int64_t)kBustRange*kBustRange;
    const uint64_t now=GetTickCount64();if(!near_){since=0;return;}if(!since){since=now;return;}
    if(now-since<tune().bust_hold)return;
    psx_mod_write_byte(rec+0x27,0xFE);psx_mod_write_word(base+0x230,word(base+0x230)|0x08000000u);since=0;
    psx_mod_counter_add("rr.solo.wanted_police_bust",1);
}
// ---- Wanted: the chase (owner, 23 Nov: "The police are not chasing you like they should and are
// instead just following the race route") ----
// The game's racers follow the race's route (the junction list at 0x800D6170), so once Player 1
// leaves it they ride on without him. After the opening the police are ridden here instead, the way
// rider_takeover.cpp rides AI riders for online players: bit 27 (AI driver) of each police rider's
// control word +0x230 cleared and accelerate / brake / left / right written right after the game's
// input handler (0x8001CB3C), so the game's own bike physics drive them as they drive a human. Each
// follows Player 1's trail (his position +0x1F8 / +0x200, 16.16, every kCrumb), so the police take
// the roads he took, junctions and all; near him they steer at him and attack with the game's own
// combat code (0x800C2348's choice, started through 0x800BCA68, as rider_takeover.cpp). Crashed or
// off the bike: the AI's own recovery puts them back on, then the chase takes over again. Police
// that get ahead of him roll off the throttle along his heading until he catches up. They are
// kept active near him (the game switches riders off far from the camera, 0x80039F68).
constexpr uint32_t AI=0x08000000u;constexpr int kTrail=4096;constexpr int32_t kCrumb=4<<16;
struct Crumb{int32_t x,z;};Crumb trail[kTrail];int64_t trail_n=0;   // crumbs laid (index mod kTrail)
struct Cop{bool taken=false,recovering=false,pack=false,place=false,seen=false,pacing=false,following=false;int64_t idx=-1;double heading=0,prev_heading=0;int steer=0,cool=0,stuck=0;uint64_t placed=0,down_since=0;int32_t prev_ts[16]{};int32_t lx=0,lz=0;};Cop cops[16];
uint64_t last_placed=0;bool chase_started=false;
int32_t s32(uint32_t a){return (int32_t)word(a);}
uint32_t rider_at(unsigned i){const uint32_t b=word(RIDERS);return range(b,(i+1)*0x448)?b+i*0x448:0;}
// Back to the game's own driver: bit 27 on, and the buttons the chase held let go.
void cop_release(unsigned i){Cop&k=cops[i];const uint32_t r=rider_at(i);
    if(k.taken&&r){const uint32_t w=word(r+0x230),want=(w&~(0x3u|0x60u|0x300u|0x80u))|AI;if(w!=want)psx_mod_write_word(r+0x230,want);}k.taken=false;}
bool race_hud_code();
// Released only while the race (and its actors) are still there: the frontend calls the input handler too.
// Roads off the race route (28 Nov): the game's driver only rides the route, and a rider it drives on
// another road is put back on the route by the game (a jump of hundreds). Seen once, the road is
// marked and the chase steers its riders there instead.
std::array<bool,65536> off_route{};
void chase_reset(){off_route.fill(false);const bool live=race_hud_code();for(unsigned i=0;i<16;i++){if(live)cop_release(i);cops[i]=Cop{};}trail_n=0;chase_started=false;last_placed=0;}
// The pack (owner, 24 Nov: the police "try to ram you at the beginning but then lose where you are
// and start driving off road"; 23 Nov: "horrible lag" with every police bike round him): the police
// this chase rides, tune().pack + the heat of them (at most 10). The rest are the game's own racers
// (bit 27 kept), riding the course as the game rides them. A pack rider is never handed back to the
// game while it rides: one the game switches off, moves (its catch-up jumps riders thousands of
// units), or that drops out of sight behind (kFar) is put back on his trail behind him (place_behind,
// one at a time, tune().place_gap apart). Crashed or on foot it is the game's until it rides again
// (the game's own recovery), then the chase's. When the pack is short, the nearest game racer joins it.
constexpr double kFar=350,kNear=400,kJoin=220;
constexpr uint64_t kHoldEnd=6000;   // the start: every police rider on the brake until then (the countdown is about 3 s)
int pack_size(){return std::min(10,tune().pack+heat());}
uint64_t race_ms();
constexpr uint64_t kOpening=9500;constexpr int32_t kOpenSpeed=1700000;   // the opening (opening_tick)
// Which way Left / Right turn the heading in these coordinates is learned while they ride: each frame
// a ridden bike at speed adds (its last button: Right +1, Left -1) x (its heading change); the sum's
// sign is the sign, once it is clear.
int steer_sign=-1;double steer_corr=-20;   // -1: what the first runs learned (24 Nov)
int chase_sign(){return steer_sign;}
bool auto_p1(){static int a=-1;if(a<0){const char*e=std::getenv("RR_CHASE_AUTOP1");a=e&&e[0]=='1';}return a;}   // tests: the AI rides Player 1 all run

constexpr double kPi=3.14159265358979323846;
double wrap_pi(double a){while(a>kPi)a-=2*kPi;while(a<-kPi)a+=2*kPi;return a;}
// The attack: rider_takeover.cpp attack() for a police rider, Player 1 the target (seat 0).
constexpr int SLOT_UP=2,SLOT_DOWN=3,SLOT_L1=8,SLOT_R1=10,SLOT_R2=11;
const struct {int slot,bit;} COMBAT[]={{SLOT_UP,4},{SLOT_DOWN,6},{SLOT_L1,10},{SLOT_R1,11},{SLOT_R2,9}};
uint32_t gcall(CPUState*c,uint32_t fn,uint32_t ret,uint32_t a0,uint32_t a1,uint32_t a2){return psx_mod_call_guest_uncharged(c,fn,ret,a0,a1,a2,0,0,nullptr);}
void list_target(uint32_t rec,uint32_t t){
    const uint32_t l=half(rec+0x40);for(uint32_t k=l;k;k>>=5)if((k&0x1F)==t+1)return;
    psx_mod_write_half(rec+0x40,(uint16_t)(((l<<5)|(t+1))&0x7FFF));}
int decide(bool r2,bool r1,bool l1,bool up,bool down,int w){
    if(r2)return down?77:up?75:71;
    if(r1&&down)return w==9?38:(w==1||w==5)?148:(w>=6&&w<=8)?-1:0;
    if(r1&&up)return (w==0||w==2||w==3||w==8)?148:(w==6||w==7)?-1:0;
    if(l1&&up)return (w==4||w==6||w==7)?148:w==8?-1:0;
    if(r1)return w==9?32:(w>=6&&w<=8)?-1:142;
    if(l1)return w==9?36:(w>=6&&w<=8)?-1:146;
    return 0;
}
void cop_attack(CPUState*c,Cop&k,uint32_t r,uint32_t v,uint32_t rec,uint32_t cfg,uint16_t pad){
    const uint32_t sp=c->gpr[29],REC=sp-0xE0,ENT=sp-0x10,clock=word(cfg+0x0C);
    c->gpr[29]=sp-0x100;   // the callee frames go below the record
    for(uint32_t o=0;o<0xC0;o+=4)psx_mod_write_word(REC+o,0);
    psx_mod_write_word(REC,clock);psx_mod_write_word(REC+0xB4,1);psx_mod_write_word(REC+0xB8,0x800526A4u);
    const uint16_t lo=(uint16_t)(~pad&0xFF),hi=(uint16_t)((~pad>>8)&0xFF);psx_mod_write_word(REC+4,(uint32_t)(hi|(lo<<8)));
    bool press[16]{},held[16]{};
    for(const auto&b:COMBAT){
        const bool h=!(pad&(1u<<b.bit));int32_t&p=k.prev_ts[b.slot];int32_t ts;uint8_t tap=0;
        if(h){if(p>0)ts=p;else{ts=(int32_t)clock-1;tap=1;press[b.slot]=true;}}
        else ts=p>0?-(int32_t)((clock-(uint32_t)p)>1?clock-(uint32_t)p:1):0;
        held[b.slot]=h;p=ts>0?ts:0;
        psx_mod_write_word(REC+0x14+8*b.slot,(uint32_t)ts);psx_mod_write_byte(REC+0x1A+8*b.slot,tap);}
    const uint32_t top=r+0x3B4+8*(uint32_t)(int32_t)(int8_t)byte_at(r+0x3B2);
    if(half(top)==16){if(half(top+2)<16)list_target(rec,half(top+2));
        gcall(c,0x800C258C,0x8001D380,REC,r,0);code_watch.check("cop follow-up (0x800C258C)",true);}   // during an attack: follow-up combos
    else if(press[SLOT_R2]||press[SLOT_R1]||press[SLOT_L1]){
        const int code=decide(press[SLOT_R2],press[SLOT_R1],press[SLOT_L1],held[SLOT_UP],held[SLOT_DOWN],(int)byte_at(rec+0x2E));
        if(code>0&&!word(rec+0x28)&&byte_at(rec+0x27)<248){
            psx_mod_write_byte(rec+0x3C,(uint8_t)code);
            const uint32_t t=0;list_target(rec,t);   // Player 1
            if(!(half(top)==16&&half(top+2)==t)){psx_mod_write_half(ENT,16);psx_mod_write_half(ENT+2,(uint16_t)t);psx_mod_write_word(ENT+4,0);
                gcall(c,0x800BCA68,0x800C2020,ENT,2,r);code_watch.check("cop attack (0x800BCA68)",true);}
            psx_mod_write_byte(v+0x23D,0);psx_mod_counter_add("rr.chase.attacks",1);}
    }
    c->gpr[29]=sp;
}
bool chase_on(){
    if(S.mode!=WANTED||S.over||rrpc::netplay())return false;
    const uint32_t cfg=word(CFG);return range(cfg,0x44)&&byte_at(cfg)==1&&byte_at(cfg+4)==4&&word(cfg+0x30)==1;
}
bool opening();
// Catch-up: the game moves its own racers up when they fall far behind; the chase does the same for
// the police, so the pack stays on him. While fewer police than the heat calls for (2 + 2 x heat: 4 at
// heat 1, 12 at heat 5) are riding within 400 of Player 1, the furthest one over 350 away (out of
// sight behind) is put on his trail about 120 behind him, at most one every 1.5 s: his position, heading and
// motion blocks copied onto it and moved to that point (as the pile-up test does, pc_services.cpp
// test_pileup: coarse +0x0C x/z, the precise x/z triples x1024), at his speed.
void place_behind(uint32_t r,uint32_t p1,const Crumb&m){
    static const int blocks[][2]={{0x0C,0x18},{0xB8,0x124},{0x1B0,0x1E0},{0x1F8,0x204},{0x310,0x31C},{0x32C,0x334},{0x370,0x37C}};
    static const int precise[]={0xB8,0xC4,0xD0,0xDC,0xE8,0xF4,0x1D4,0x1F8,0x310};
    const int32_t dx=m.x-s32(p1+0x1F8),dz=m.z-s32(p1+0x200);
    for(const auto&b:blocks)for(int o=b[0];o<b[1];o+=4)psx_mod_write_word(r+(uint32_t)o,word(p1+(uint32_t)o));
    psx_mod_write_word(r+0x0C,(uint32_t)(s32(p1+0x0C)+dx/1024));psx_mod_write_word(r+0x14,(uint32_t)(s32(p1+0x14)+dz/1024));
    for(int o:precise){psx_mod_write_word(r+(uint32_t)o,(uint32_t)(s32(p1+(uint32_t)o)+dx));psx_mod_write_word(r+(uint32_t)o+8,(uint32_t)(s32(p1+(uint32_t)o+8)+dz));}
    psx_mod_write_word(r+0x240,word(p1+0x240));
}
double dist_to(uint32_t r,int32_t px,int32_t pz){const double dx=(s32(r+0x1F8)-px)/65536.0,dz=(s32(r+0x200)-pz)/65536.0;return std::sqrt(dx*dx+dz*dz);}
// A rider with real road data (28 Nov): the last grid places (riders 13-15 in a Medium run) can have none,
// road +0x168 0x900 / 0x25000900 and junk road pointers from the start. The chase never uses those.
// 29 Nov: and never switched back on by hand. A rider the game switches off (+0x140 = 0, far from him)
// has its road data blanked (+0x168 0x1FF40007 within 10 s); one switched on again by the chase ran on
// junk road pointers: the likely cause of the 27 Nov crashes (game code overwritten about 18 s in).
bool rider_sane(uint32_t r){return r&&word(r+0x168)<0x100u&&half(r+0x140)!=0&&half(word(r+0x354)+0x140)!=0;}
bool cop_riding(unsigned i){const uint32_t r=rider_at(i),v=word(r+0x354),rec=word(r+0x43C);
    return rider_sane(r)&&range(v,0x260)&&range(rec,0x48)&&byte_at(rec+0x27)<248&&word(v+0x25C)<2;}
// The pack kept full and on him: the game racer nearest him joins when it is short, and the pack
// rider furthest out of place (switched off, moved, or out of sight behind) goes back on his trail.
void catch_up(uint32_t p1,int32_t px,int32_t pz){
    const uint64_t now=GetTickCount64();if(now-last_placed<tune().place_gap||trail_n<80||word(word(p1+0x354)+0x25C)>=2)return;
    int in_pack=0;for(unsigned i=1;i<16;i++)in_pack+=cops[i].pack;
    if(in_pack<pack_size()){int best=-1;double bd=0;
        for(unsigned i=1;i<16;i++){if(cops[i].pack||!cop_riding(i))continue;const double d=dist_to(rider_at(i),px,pz);if(best<0||d<bd){bd=d;best=(int)i;}}
        if(best>0){Cop&k=cops[best];k.pack=true;k.place=bd>kNear;k.idx=-1;k.cool=std::max(k.cool,120);
            psx_mod_counter_add("rr.chase.joined",1);if(!k.place){last_placed=now;return;}}}
    int far_i=-1;double far_d=-1;
    for(unsigned i=1;i<16;i++){const Cop&k=cops[i];if(!k.pack||!k.place||!cop_riding(i))continue;const double d=dist_to(rider_at(i),px,pz);if(d>far_d){far_d=d;far_i=(int)i;}}
    if(far_i<0)return;
    const int64_t at=trail_n-1-30;if(at<std::max<int64_t>(0,trail_n-kTrail))return;   // about 120 behind him
    const uint32_t r=rider_at((unsigned)far_i);Cop&k=cops[far_i];
    place_behind(r,p1,trail[at%kTrail]);
    k.heading=std::atan2((double)s32(p1+0x1D0),(double)s32(p1+0x1C8));k.prev_heading=k.heading;k.steer=0;k.idx=at;k.placed=now;k.recovering=false;k.place=false;
    k.lx=s32(r+0x1F8);k.lz=s32(r+0x200);last_placed=now;
    psx_mod_counter_add("rr.chase.placed",1);code_watch.check("place behind",true);
}
// After the game's input handler, every frame.
void police_drive(CPUState*c){
    code_watch.check("game frame",chase_on());
    if(!chase_on()){
        // Paused (flag 3) in Wanted: the chase is kept as it is (owner's run goes on after the pause).
        const uint32_t cf=word(CFG);
        if(S.mode==WANTED&&!S.over&&!rrpc::netplay()&&range(cf,0x44)&&byte_at(cf)==3&&byte_at(cf+4)==4&&word(cf+0x30)==1)return;
        bool any=trail_n>0;for(const auto&k:cops)any|=k.taken;if(any)chase_reset();return;}
    const uint32_t p1=rider_at(0),cfg=word(CFG);if(!p1||!rider_at(17))return;
    const int32_t px=s32(p1+0x1F8),pz=s32(p1+0x200);
    {const Crumb&l=trail[(trail_n-1+kTrail)%kTrail];
     if(!trail_n||std::abs(px-l.x)+std::abs(pz-l.z)>=kCrumb){trail[trail_n%kTrail]={px,pz};trail_n++;}}
    const uint32_t p1rec=word(p1+0x43C);
    if(trail_n==1){std::array<std::pair<double,unsigned>,15> by{};
        for(unsigned i=1;i<16;i++){const uint32_t r=rider_at(i);const double dx=(s32(r+0x1F8)-px)/65536.0,dz=(s32(r+0x200)-pz)/65536.0;by[i-1]={rider_sane(r)?dx*dx+dz*dz:1e30,i};}
        std::sort(by.begin(),by.end());for(int n=0;n<15;n++)cops[by[n].second].pack=n<pack_size()&&by[n].first<1e29;
}
    // The start (owner, 24 Nov: "the auto drives you into the other officers"): every police rider
    // on the brake until kHoldEnd, so the game rides him off the line away from them (the opening).
    if(race_ms()<kHoldEnd){for(unsigned i=1;i<16;i++){const uint32_t r=rider_at(i);if(!r)continue;
        const uint32_t w=word(r+0x230),want=(w&~(AI|0x3u|0x300u|0x80u))|0x40u;if(w!=want)psx_mod_write_word(r+0x230,want);cops[i].taken=true;}
        return;}
    if(!chase_started){chase_started=true;   // the pack goes after him (no attacks for 3-5 s); the rest are the game's racers
        for(unsigned i=1;i<16;i++){Cop&k=cops[i];k.cool=180+(int)(rng()%120);}psx_mod_counter_add("rr.chase.released",1);}
    // Player 1 is never AI-driven after the opening while he is in.
    if(!opening()&&range(p1rec,0x30)&&byte_at(p1rec+0x27)<248){const uint32_t w=word(p1+0x230);
        if(auto_p1()){if(!(w&AI))psx_mod_write_word(p1+0x230,w|AI);}else if(w&AI)psx_mod_write_word(p1+0x230,w&~AI);}
    const double p1h=std::atan2((double)s32(p1+0x1D0),(double)s32(p1+0x1C8));
    const int64_t oldest=std::max<int64_t>(0,trail_n-kTrail);
    // 29 Nov: the game's driver fights whoever is beside it, so with every police rider on him at once he
    // was knocked off seconds after the hand-over (Hard, 20 s runs). Only the nearest few ride up beside
    // him (Easy 1, Medium 2, Hard 3; none for 3 s after the opening); the rest hold just behind.
    double close[16];for(unsigned i=1;i<16;i++){const uint32_t r=rider_at(i);close[i]=cops[i].pack&&r?dist_to(r,px,pz):1e9;}
    const int beside=race_ms()<kOpening+3000?0:difficulty()+1;
    for(unsigned i=1;i<16;i++){
        Cop&k=cops[i];const uint32_t r=rider_at(i),v=word(r+0x354),rec=word(r+0x43C);
        if(!r||!range(v,0x260)||!range(rec,0x48))continue;
        if(!rider_sane(r)){if(k.pack){k.pack=false;psx_mod_counter_add("rr.chase.insane_dropped",1);}if(k.taken)cop_release(i);continue;}   // no road data: left to the game
        {const int32_t x0=s32(r+0x1F8),z0=s32(r+0x200);   // moved by the game (not by place_behind, which sets lx / lz)
         const bool jumped=k.seen&&(std::fabs((double)x0-k.lx)+std::fabs((double)z0-k.lz))/65536.0>600;k.lx=x0;k.lz=z0;k.seen=true;
         if(jumped&&(k.following||k.pacing)&&!off_route[half(p1+0x168)]){off_route[half(p1+0x168)]=true;psx_mod_counter_add("rr.chase.off_route_road",1);
             if(std::getenv("RR_CHASE_TRACE")){std::printf("rr-chase: road %u is off the route\n",(unsigned)half(p1+0x168));std::fflush(stdout);}}
         // Not in the pack (owner, 26 Nov: the police "are following a route"): parked on the brake where
         // they are, out of his way, never riding the race's route. One he comes near joins the chase once
         // he is off the grid (trail_n > 150, about 600 on: the grid riders stay parked).
         if(!k.pack){
             if(trail_n>150&&cop_riding(i)&&dist_to(r,px,pz)<kJoin){k.pack=true;k.place=false;k.idx=-1;k.cool=std::max(k.cool,120);psx_mod_counter_add("rr.chase.joined_near",1);}
             else{const uint32_t w=word(r+0x230),want=(w&~(AI|0x3u|0x300u|0x80u))|0x40u;if(w!=want)psx_mod_write_word(r+0x230,want);k.taken=true;continue;}}
         if(byte_at(rec+0x27)>=248){k.pack=false;if(k.taken)cop_release(i);continue;}            // out of the race
         if(word(v+0x25C)>=2){if(!k.down_since&&k.following)psx_mod_counter_add("rr.chase.follow_crash",1);if(k.taken)cop_release(i);k.idx=-1;k.stuck=0;                     // crashed / on foot: the game's recovery
             // Down and gone (switched off, or far away) for 4 s: out of the pack, a riding one joins (catch_up).
             const uint64_t now=GetTickCount64();if(!k.down_since)k.down_since=now;
             if(now-k.down_since>4000&&(!half(r+0x140)||dist_to(r,px,pz)>kFar)){k.pack=false;k.place=false;k.down_since=0;psx_mod_counter_add("rr.chase.left_pack",1);}
             continue;}
         k.down_since=0;
         if(jumped||dist_to(r,px,pz)>kFar){                   // back on his trail (catch_up)
             if(!k.place)psx_mod_counter_add(jumped?"rr.chase.moved":"rr.chase.dropped",1);k.place=true;k.idx=-1;continue;}}
        const uint32_t cw=word(r+0x230);const int32_t spd=(int32_t)word(r+0x240);
        if(k.taken&&!(cw&~AI)&&spd==0){cop_release(i);k.recovering=true;k.idx=-1;psx_mod_counter_add("rr.chase.recover",1);continue;}
        if(k.recovering){if(spd<200000)continue;k.recovering=false;}
        if(k.taken&&spd<150000){if(++k.stuck>120){cop_release(i);k.recovering=true;k.stuck=0;k.idx=-1;psx_mod_counter_add("rr.chase.unstuck",1);continue;}}else k.stuck=0;
        const int32_t x=s32(r+0x1F8),z=s32(r+0x200);
        const double dpx=(double)(px-x)/65536.0,dpz=(double)(pz-z)/65536.0,dp=std::sqrt(dpx*dpx+dpz*dpz);
        {const double vx=s32(r+0x1C8),vz=s32(r+0x1D0);if(std::fabs(vx)+std::fabs(vz)>8192)k.heading=std::atan2(vz,vx);}
        // Past him on his road (owner, 26 Nov: "They shouldn't turn around they should just slow down to
        // where you are if they pass.. Only time they should try to turn round is if they go down the wrong
        // route"): ahead of him, on the road he is on (+0x168, the road the rider is on) and going his way,
        // the game rides it along its road (bit 27), held to under his speed until he is back level. On
        // another road (he turned off, or it did) it turns back for him as before (his trail).
        {const uint32_t p1st=word(word(p1+0x354)+0x25C);
         const double ahead_=-(dpx*std::cos(p1h)+dpz*std::sin(p1h)),along=std::cos(wrap_pi(k.heading-p1h));
         const bool same=half(r+0x168)==half(p1+0x168)&&!off_route[half(p1+0x168)];
         if(p1st<3&&same&&along>0.5&&ahead_>(k.pacing?2.0:6.0)&&dp<kFar){
             if(!k.pacing){k.pacing=true;psx_mod_counter_add("rr.chase.pace",1);}
             if(k.taken)cop_release(i);
             {const uint32_t w=word(r+0x230);if(!(w&AI))psx_mod_write_word(r+0x230,w|AI);}
             const int32_t p1spd=(int32_t)word(p1+0x240),cap=(int32_t)(p1spd*(ahead_>12?0.8:0.92));   // back level with him, then the chase (and its attacks) again
             if(spd>cap)psx_mod_write_word(r+0x240,(uint32_t)std::max<int32_t>(0,cap));
             k.steer=0;k.prev_heading=k.heading;k.idx=-1;k.stuck=0;continue;}
         if(k.pacing){k.pacing=false;k.idx=-1;}
         // Behind him on his road (owner, 27 Nov: "the cops are still not following you correctly"): the
         // hand steering along his trail lost him at speed. Here the game's own driver rides it along the
         // road (it never leaves the road), given speed to close the gap (up to a quarter over his when
         // far back); the hand steering takes over within 25 of him (to ride alongside and attack) and
         // wherever he left the road it is on (his trail, as before).
         // 28 Nov (owner: "only one cop is following and he drove into a wall"): every police rider on his
         // road and not past him is ridden by the game's own driver, close or far (it keeps to the road and
         // fights whoever is beside it, him included); the hand steering only where he left their road
         // or he is down (the bust). Speed is added only when well back, a little at a time.
         if(p1st<3&&same&&along>0.3&&dp<kFar){
             if(!k.following){k.following=true;psx_mod_counter_add("rr.chase.follow",1);}
             if(k.taken)cop_release(i);
             {const uint32_t w=word(r+0x230);if(!(w&AI))psx_mod_write_word(r+0x230,w|AI);}
             const int32_t p1spd=(int32_t)word(p1+0x240),want=(int32_t)(p1spd*(dp>150?1.2:1.1));
             if(-ahead_>60&&spd>300000&&spd<want)psx_mod_write_word(r+0x240,(uint32_t)std::min<int32_t>(want,spd+spd/50+8000));
             {int nearer=0;for(unsigned j=1;j<16;j++)nearer+=j!=i&&close[j]<dp;
              if(nearer>=beside&&-ahead_<15&&spd>p1spd*0.95)psx_mod_write_word(r+0x240,(uint32_t)std::max<int32_t>(0,(int32_t)(p1spd*0.95)));}
             k.steer=0;k.prev_heading=k.heading;k.idx=-1;k.stuck=0;continue;}
         if(k.following){k.following=false;k.idx=-1;}}
        if(k.taken&&k.steer&&spd>1200000){steer_corr+=k.steer*std::clamp(wrap_pi(k.heading-k.prev_heading),-0.15,0.15);
            steer_corr=std::clamp(steer_corr,-40.0,40.0);const int want=steer_corr<-4.0?-1:steer_corr>4.0?1:steer_sign;
            if(want!=steer_sign){steer_sign=want;std::printf("rr-chase: steering sign now %d\n",steer_sign);std::fflush(stdout);psx_mod_counter_add("rr.chase.sign_flip",1);}}
        k.prev_heading=k.heading;
        // Where it is on the trail: the nearest crumb near the last one found.
        {int64_t lo=k.idx<0?std::max(oldest,trail_n-1024):std::max(oldest,k.idx-16),hi=k.idx<0?trail_n:std::min(trail_n,k.idx+96);
         int64_t best=-1;double bd=0;for(int64_t j=lo;j<hi;j++){const Crumb&m=trail[j%kTrail];const double ex=(double)(m.x-x),ez=(double)(m.z-z),d=ex*ex+ez*ez;if(best<0||d<bd){bd=d;best=j;}}
         k.idx=best;}
        double tx,tz;bool accel=true,brake=false;
        const uint32_t p1state=word(word(p1+0x354)+0x25C);
        // Ahead of Player 1 (in front of him along his heading): off the throttle, along his heading.
        const double ahead=-(dpx*std::cos(p1h)+dpz*std::sin(p1h));
        if(p1state>=3&&dp<90){tx=px/65536.0;tz=pz/65536.0;accel=dp>30||(dp>8&&spd<900000);brake=dp<14&&spd>300000;}
        else if(ahead>6&&dp<80){tx=x/65536.0+std::cos(p1h)*20;tz=z/65536.0+std::sin(p1h)*20;accel=false;}
        else if(dp<14||k.idx<0||k.idx+3>=trail_n){tx=px/65536.0+std::cos(p1h)*2;tz=pz/65536.0+std::sin(p1h)*2;}   // at him
        else{const int64_t t=std::min(trail_n-1,k.idx+3+(int64_t)(spd/1500000));const Crumb&m=trail[t%kTrail];tx=m.x/65536.0;tz=m.z/65536.0;}
        const double ang=wrap_pi(std::atan2(tz-z/65536.0,tx-x/65536.0)-k.heading)*chase_sign();
        static unsigned tick=0;tick++;
        const bool small=std::fabs(ang)<0.25,on=!small||((tick+i)&1);
        const bool right=on&&ang>0.07,left=on&&ang<-0.07;
        // The button as pressed (Right +1, Left -1), for the sign check above.
        k.steer=right?1:left?-1:0;
        if(std::fabs(ang)>2.2&&spd>1500000&&p1state<3)brake=true,accel=false;
        if(!k.taken){psx_mod_counter_add("rr.chase.taken",1);}
        k.taken=true;
        uint32_t w=cw&~AI,set=0,clr=0;
        if((int32_t)word(v+0x25C)<2){
            if(accel){if(!(w&0x2))set|=0x3;}else clr|=0x3;
            if(brake){if(!(w&0x40))set|=0x60;}else clr|=0x60;
            if(left){if(!(w&0x100))set|=0x100|0x80;}else if(w&0x100){set|=0x80;clr|=0x100;}
            if(right){if(!(w&0x200))set|=0x200|0x80;}else if(w&0x200){set|=0x80;clr|=0x200;}
            if(!(set&0x80))clr|=0x80;
            if(!accel&&(w&0x1))clr|=0x1;if(!brake&&(w&0x20))clr|=0x20;
            if(accel&&(w&0x2))clr|=0x1;if(brake&&(w&0x40))clr|=0x20;
        }
        psx_mod_write_word(r+0x230,(w&~clr)|set);
        // Alongside him: a punch or kick on his side, every so often.
        uint16_t pad=0xFFFF;if(k.cool>0)k.cool--;
        if(dp<4.5&&k.cool==0&&byte_at(p1rec+0x27)<248&&(int32_t)word(v+0x25C)<2){
            const double side=wrap_pi(std::atan2(dpz,dpx)-k.heading)*chase_sign();
            pad=(uint16_t)~(1u<<(side>0?11:10));k.cool=tune().cool+(int)(rng()%(unsigned)tune().cool_rand);}
        // The combat code only when there is something for it: a button this frame, one still held from
        // the last, or an attack under way (its follow-ups). Otherwise nothing is written (lag, 24 Nov).
        bool live=pad!=0xFFFF||half(r+0x3B4+8*(uint32_t)(int32_t)(int8_t)byte_at(r+0x3B2))==16;
        for(const auto&b:COMBAT)live|=k.prev_ts[b.slot]>0;
        if(live&&(int32_t)word(v+0x25C)<2)cop_attack(c,k,r,v,rec,cfg,pad);
    }
    code_watch.check("chase steering",true);
    catch_up(p1,px,pz);
    static uint64_t last_log=0;const uint64_t now=GetTickCount64();
    if(std::getenv("RR_CHASE_TRACE")&&now-last_log>2000){last_log=now;int n=0;double sum=0;
        int pack=0,out=0,pacing=0,follow=0,same=0;for(unsigned i=1;i<16;i++){const uint32_t r=rider_at(i);pack+=cops[i].pack;out+=cops[i].place;pacing+=cops[i].pacing;follow+=cops[i].following;same+=cops[i].pack&&half(r+0x168)==half(p1+0x168);if(!cops[i].taken||!cops[i].pack)continue;n++;const double dx=(s32(r+0x1F8)-px)/65536.0,dz=(s32(r+0x200)-pz)/65536.0;sum+=std::sqrt(dx*dx+dz*dz);}
        std::printf("rr-chase: trail %lld, ridden %d of pack %d (to place %d), mean distance %.0f, steer sign %d (%.1f), heat %d, down %d, pacing %d, following %d, same road %d (his road %u)\n",(long long)trail_n,n,pack,out,n?sum/n:0.0,steer_sign,steer_corr,heat(),S.down,pacing,follow,same,(unsigned)half(p1+0x168));
        if(std::getenv("RR_CHASE_TRACE")[0]=='2')for(unsigned i=1;i<16;i++){const Cop&k=cops[i];if(!k.pack)continue;const uint32_t r=rider_at(i),v=word(r+0x354),rec=word(r+0x43C);
            std::printf("  cop %u: place %d taken %d follow %d pace %d dist %.0f state %u on %u road %u out %u riding %d\n",i,k.place,k.taken,k.following,k.pacing,dist_to(r,px,pz),range(v,0x260)?word(v+0x25C):99u,(unsigned)half(r+0x140),(unsigned)half(r+0x168),range(rec,0x30)?byte_at(rec+0x27):0u,cop_riding(i));}
        std::fflush(stdout);}
}
// The rider activity range (0x80039F68, a0 = rider+0xAC): the chasing police within kKeepOn of
// him stay on. Not further: riders kept on far off, on roads no longer loaded, stalled the game
// (24 Nov: frames of 25-38 ms, then a freeze). The waiting ones are left to be switched off.
constexpr double kKeepOn=1200;
bool police_keep(uint32_t a0){
    if(!chase_on())return false;
    const uint32_t p1=rider_at(0);if(!p1)return false;
    for(unsigned i=1;i<16;i++){const uint32_t r=rider_at(i);if(r+0xAC!=a0)continue;if(!cops[i].pack)return false;
        const double dx=(s32(r+0x1F8)-s32(p1+0x1F8))/65536.0,dz=(s32(r+0x200)-s32(p1+0x200))/65536.0;return dx*dx+dz*dz<kKeepOn*kKeepOn;}
    return false;
}
// ---- Wanted in the race HUD (owner, 24 Nov: "The hud needs to look much clearer for the mode") ----
// The race HUD (0x8005E848, a watched PC at its entry) draws, per human, the Time Trial clock
// (0x80063530, the run's time, top centre) and the route sign (0x8005FE58): both read Player 1's
// route-progress block (0x800D6198, 224 bytes per human) +0x8C, which the route code sets when he
// should be shown the way (approaching a turn, off the route): the sign shows and the clock is hidden
// while it is above 0. In Wanted it is cleared at the HUD's entry, so no sign shows and the clock stays
// up all run; only for a moment after a knock-off (the game writes 1 there for its knock-off skull,
// 0x800BF51C) is it left alone. The clock also hides once the record's finish time (+0x28) is set:
// held at 0 for the HUD and put back after it (a safety net: Wanted has no finish line, finish_off).
// Then, after the HUD (the empty 0x8002CA5C the frame calls next, wrapped), the mode's lines go in in
// the game's own race font through its own text draw (0x8002CDC8, as the riders' names under the
// health bars: font *0x8005AD2C, the view's OT entry *0x8005B590): the heat under the clock, the
// police knocked off and the next reward at the top right, and a message line for rewards and heat.
constexpr uint32_t ROUTE_P1=0x800D6198,HUD_TEXT=0x801FB200;   // 0x801FB180-0x801FB440: free in races (4 lines of 32)
uint32_t hud_rec=0,hud_finish=0;
bool hud_wanted(){if(S.mode!=WANTED||S.over||rrpc::netplay())return false;const uint32_t cfg=word(CFG);
    return range(cfg,0x44)&&(byte_at(cfg)==1||byte_at(cfg)==3)&&byte_at(cfg+4)==4&&word(cfg+0x30)==1;}
bool race_hud_code(){return word(0x8005E848)==0x3C028006u&&word(0x8005E850)==0x27BDFFA8u&&word(0x8005FE58)==0x27BDFFE0u;}
uint64_t skull_until=0;                    // a knock-off: the game's skull may show until then
char msg[40]="";uint64_t msg_until=0;bool sound_due=false;
void say(const char*t){std::snprintf(msg,sizeof msg,"%s",t);msg_until=GetTickCount64()+2600;}
void hud_enter(){
    hud_rec=0;if(!hud_wanted()||!race_hud_code())return;
    // A knock-off (the game's takedown count, 0x800D81F1, up this frame): its skull may show for a moment.
    {static uint8_t prev=0;static bool have=false;const uint8_t ko=byte_at(0x800D81F1);
     if(have&&ko!=prev&&(uint8_t)(ko-prev)<8)skull_until=GetTickCount64()+1500;prev=ko;have=true;}
    const uint32_t sign=word(ROUTE_P1+0x8C);
    if(sign&&!(sign==1&&GetTickCount64()<skull_until))psx_mod_write_word(ROUTE_P1+0x8C,0);
    const uint32_t p1=rider_at(0),rec=p1?word(p1+0x43C):0;
    if(range(rec,0x30)&&word(rec+0x28)&&byte_at(rec+0x27)<248){hud_rec=rec;hud_finish=word(rec+0x28);psx_mod_write_word(rec+0x28,0);}
}
int16_t race_text_width(uint32_t font,const char*s){
    const uint32_t f=0x800D8078+font*24,glyphs=word(f+8);const unsigned count=range(word(f+4),12)?half(word(f+4)+10):0;int w=0;
    for(;*s;s++){const unsigned ch=(uint8_t)*s;uint32_t e=glyphs+(ch-32)*11;
        if(ch<32||!range(e,11)||byte_at(e)!=ch){e=0;for(unsigned k=0;k<count&&k<256;k++)if(range(glyphs+k*11,11)&&byte_at(glyphs+k*11)==ch){e=glyphs+k*11;break;}}
        if(e)w+=(int8_t)byte_at(e+8);}
    return (int16_t)w;
}
// One line in the race font: align 0 left at x, 1 centred on x, 2 right-aligned to x.
void hud_line(CPUState*c,uint32_t font,uint32_t ot,unsigned slot,const char*t,int x,int y,int align,uint32_t colour){
    const uint32_t at=HUD_TEXT+32u*slot;put_text(at,t,32);   // the frontend writes its own words here too
    const int w=race_text_width(font,t);if(align==1)x-=w/2;else if(align==2)x-=w;
    const uint32_t sp=c->gpr[29];c->gpr[29]=sp-0x100;const uint32_t f=c->gpr[29];
    psx_mod_write_word(f+16,ot);psx_mod_write_word(f+20,colour);
    psx_mod_call_guest_uncharged(c,0x8002CDC8,c->gpr[31],font,at,(uint32_t)x,(uint32_t)y,0,nullptr);
    c->gpr[29]=sp;
}
bool opening();bool opening_auto();
constexpr uint32_t kGrey=0x00808080u,kRed=0x00303090u,kGold=0x002090A0u;   // the race font's colours: 0x00BBGGRR
// Time Trial's second clock (the course record, top right: Player 1's HUD prims *0x8005ACEC, 36 bytes
// a slot, slots 60-66, textured sprites with +8 their xy and +24 the xy they were made with) and its
// checkpoint splits (slots 67-80, under the clocks, where the heat is) mean nothing in Wanted: moved
// off the screen after the HUD each frame, and put back (from +24) as the race ends, while the race's
// HUD is still there. The run's clock (slots 53-59) is the game's and stays. The right column takes
// the record clock's place, its right edge (x 346 + 12) and the clock row (y 22).
constexpr uint32_t HUD_BUF=0x8005ACEC;constexpr unsigned kHideFrom=60,kHideTo=80;constexpr uint16_t kOffX=0xFC00;   // x -1024
uint32_t hid_buf=0;
bool tt_sprite(uint32_t slot){return (byte_at(slot+7)&0xFC)==0x64;}
void hide_tt_clock(){
    const uint32_t buf=word(HUD_BUF);if(!range(buf,36*(kHideTo+1)))return;
    for(unsigned n=kHideFrom;n<=kHideTo;n++){const uint32_t sl=buf+36*n;if(!tt_sprite(sl))continue;const uint32_t xy=word(sl+8);
        if((xy&0xFFFF)!=kOffX)psx_mod_write_word(sl+8,(xy&0xFFFF0000u)|kOffX);}
    hid_buf=buf;
}
void show_tt_clock(){
    if(!hid_buf)return;const uint32_t buf=hid_buf;hid_buf=0;
    if(!race_hud_code()||word(HUD_BUF)!=buf||!range(buf,36*(kHideTo+1)))return;   // the race's HUD gone: nothing of ours left in it
    for(unsigned n=kHideFrom;n<=kHideTo;n++){const uint32_t sl=buf+36*n;if(!tt_sprite(sl))continue;const uint32_t xy=word(sl+8);
        if((xy&0xFFFF)==kOffX)psx_mod_write_word(sl+8,(xy&0xFFFF0000u)|(word(sl+24)&0xFFFF));}
    psx_mod_counter_add("rr.solo.wanted_tt_clock_back",1);
}
constexpr int kHudX=366,kHudY=22;   // "Auto"'s right edge (Five-O's) and the clock's row
int hud_x(){return kHudX;}
int hud_y(){return kHudY;}
void hud_leave(CPUState*c){
    if(hud_rec){psx_mod_write_word(hud_rec+0x28,hud_finish);hud_rec=0;}
    if(!hud_wanted()||!race_hud_code()||!c)return;
    const uint32_t font=word(0x8005AD2C),ot=word(0x8005B590);if(font>8||!range(ot,4))return;
    hide_tt_clock();
    // 29 Nov (owner: "Clean up the hud for wanted as it currently takes up too much screen space"): one
    // short centred line under the run's clock ("Get away!" in the opening, then the heat and the police
    // knocked off), a message under it for a moment (a reward, the heat going up), and "Auto" top right
    // where Five-O shows it while the game rides his bike.
    char line[32];const int hv=heat();
    if(opening())hud_line(c,font,ot,0,"Get away!",196,hud_y()+20,1,kGold);
    else{std::snprintf(line,sizeof line,"Heat %d  Down %d",hv,S.down);hud_line(c,font,ot,0,line,196,hud_y()+20,1,hv>=4?kRed:kGrey);}
    if(opening_auto())hud_line(c,font,ot,2,"Auto",hud_x(),hud_y(),2,kGrey);
    if(msg[0]&&GetTickCount64()<msg_until)hud_line(c,font,ot,3,msg,196,hud_y()+34,1,kGold);
    // The reward's sound: the game's own steal sound (0x80017BA0(x, z, 97, 0), as the steal code plays it).
    if(sound_due){sound_due=false;const uint32_t p1=rider_at(0);
        if(p1){const uint32_t sp=c->gpr[29];c->gpr[29]=sp-0x100;
            psx_mod_call_guest_uncharged(c,0x80017BA0,c->gpr[31],word(p1+0xB8),word(p1+0xC0),97,0,0,nullptr);c->gpr[29]=sp;
            psx_mod_counter_add("rr.solo.wanted_reward_sound",1);}}
    psx_mod_counter_add("rr.solo.wanted_hud",1);
}
// ---- Wanted: no finish line (owner, 24 Nov: "When you cross the line you still complete the race
// but it hangs and you can't drive anymore") ----
// The race overlay's per-rider finish test (0x800B9958, only while the record's +0x28 is 0) asks
// whether the rider is on the finish record's road (*0x800D6188: +0 the road, +4 the distance, +8
// the side) on its far side: a side test, not a crossing, so once over the line a rider is finished
// again every frame, and every frame after that 0x800B9794 gives the rider to the AI driver (bit 27),
// which is the hang. In Wanted, while racing, the finish road is a road no rider is ever on, so no
// one finishes (no bit 27, no finish time, no place frozen); the road is put back as the race ends
// (results, quit) or Wanted stops, and only while it still holds ours. Time Trial's own time limit
// (the overlay ends a human's race past 108000 on cfg+0x10, status 0xFA) still ends a run: Wanted
// counts it as getting away.
constexpr uint32_t FINISH_PTR=0x800D6188,kNoRoad=0x7FFFFFFFu;uint32_t fin_at=0,fin_road=0;
void finish_off(int flag){
    if(flag==1&&hud_wanted()){const uint32_t f=word(FINISH_PTR);if(!range(f,0x1C))return;const uint32_t road=word(f);
        if(road!=kNoRoad){if(fin_at&&fin_at!=f&&word(fin_at)==kNoRoad)psx_mod_write_word(fin_at,fin_road);
            fin_at=f;fin_road=road;psx_mod_write_word(f,kNoRoad);
            std::printf("rr-wanted: no finish line (finish road %d)\n",(int)road);std::fflush(stdout);psx_mod_counter_add("rr.solo.wanted_no_finish",1);}
        return;}
    if(flag==3&&fin_at&&hud_wanted())return;   // paused: kept
    if(fin_at){if(word(fin_at)==kNoRoad)psx_mod_write_word(fin_at,fin_road);fin_at=0;psx_mod_counter_add("rr.solo.wanted_finish_back",1);}
}
// ---- Wanted: police knocked off, and the rewards (owner, 24 Nov: "when you knock x amount of cops
// off you gain a random weapon and then at each increment after that ... Maybe sometimes it isn't a
// weapon but you are given 2 nitros") ----
// The game keeps its own count: the stat counter 0x800BFE58 adds Player 1's takedowns (kind 1) to
// the byte 0x800D81F1 when a rider he hit crashes within 240 ticks (0x800BF51C, the knock-off table
// 0x800CD548: 4 x {attacker, victim, clock}); every opponent in Wanted is police. As a check, a police
// rider going down (+0x25C to 3) with Player 1 its attacker in that table counts too: the larger
// count is the one shown. Every kRewardEvery: a weapon he does not carry yet, at random (his record's
// carried weapons +0x2C, one bit per weapon 0-8: Triangle switches to it, as Jail Break's), or, about
// a third of the time and always once he carries all nine, 2 nitros (the race's nitros granted
// 0x800D81EC, used actor +0x350: the game's own nitro icons show them). Feedback: the game's steal
// sound and a line in the race font. The race copies the carried weapons into the Jail Break list as
// it ends (frontend 0x8007BC20), so Player 1's weapons list and nitros (his race block 0x800D81D8
// +0x0C..+0x10, +0x14) are kept at the run's start and written back in the frontend after it (nothing
// reaches Jail Break or other modes; the block's race time is the game's and never touched).
constexpr uint32_t P1_BLOCK=0x800D81D8,P1_TAKEDOWNS=0x800D81F1,KO_TABLE=0x800CD548,P1_NITROS=0x800D81EC;
const char*const kWeapon[9]={"Chain","Bat","Billy club","2x4","Nunchucks","Crowbar","Cattle prod","Taser","Mace"};
struct Run{bool on=false;uint8_t ko_last=0,st[16]{};int native=0,seen=0,shown_heat=0;} run;
struct Kept{uint8_t saved[0x24]{};bool saved_on=false;uint64_t restore_until=0;} kept;   // once per Wanted session
void rewards_check(){
    const uint32_t p1=rider_at(0),rec=p1?word(p1+0x43C):0;if(!range(rec,0x30))return;
    while(S.down>=(S.rewards+1)*kRewardEvery){S.rewards++;
        const uint16_t have=half(rec+0x2C);int free_[9],nf=0;for(int w=0;w<9;w++)if(!(have&(1u<<w)))free_[nf++]=w;
        char t[40];
        if(nf>0&&rng()%100>=33){const int w=free_[rng()%(unsigned)nf];psx_mod_write_half(rec+0x2C,(uint16_t)(have|(1u<<w)));
            std::snprintf(t,sizeof t,"New weapon: %s",kWeapon[w]);psx_mod_counter_add("rr.solo.wanted_weapon",1);}
        else{const unsigned used=byte_at(p1+0x350),n=byte_at(P1_NITROS);const unsigned want=std::min(n+2,used+6);
            if(want>n)psx_mod_write_byte(P1_NITROS,(uint8_t)want);std::snprintf(t,sizeof t,"Nitros +2");psx_mod_counter_add("rr.solo.wanted_nitros",1);}
        say(t);sound_due=true;
        std::printf("rr-wanted: reward %d at %d down: %s\n",S.rewards,S.down,t);std::fflush(stdout);}
}
void run_tick(){   // Wanted, racing, after the opening's first frame
    const uint32_t base=word(RIDERS),cfg=word(CFG);if(!range(base,16*0x448)||!range(cfg,0x44))return;
    const uint8_t ko=byte_at(P1_TAKEDOWNS);
    if(!run.on){run=Run{};run.on=true;run.ko_last=ko;
        if(!kept.saved_on){std::memcpy(kept.saved,ram()+(P1_BLOCK&0x1fffff),sizeof kept.saved);kept.saved_on=true;kept.restore_until=0;}
        for(unsigned i=1;i<16;i++){const uint32_t v=word(base+i*0x448+0x354);run.st[i]=range(v,0x260)?(uint8_t)std::min<uint32_t>(word(v+0x25C),255):0;}
        run.shown_heat=heat();}
    {const uint8_t d=(uint8_t)(ko-run.ko_last);run.ko_last=ko;if(d>0&&d<8){run.native+=d;psx_mod_counter_add("rr.solo.wanted_down_native",d);}}
    const uint32_t clock=word(cfg+0x10),p1=base,p1v=word(base+0x354);
    for(unsigned i=1;i<16;i++){const uint32_t r=base+i*0x448,v=word(r+0x354);if(!range(v,0x260))continue;
        const uint8_t st=(uint8_t)std::min<uint32_t>(word(v+0x25C),255);
        if(st==3&&run.st[i]<2)for(int e=0;e<4;e++){const uint32_t ent=KO_TABLE+12u*e,att=word(ent),vic=word(ent+4),t=word(ent+8);
            if((att==p1||att==p1v)&&(vic==r||vic==v)&&clock-t<240){run.seen++;psx_mod_counter_add("rr.solo.wanted_down_seen",1);break;}}
        run.st[i]=st;}
    const int down=std::max(run.native,run.seen);
    if(down>S.down){S.down=down;skull_until=GetTickCount64()+1500;rewards_check();}
    const int hv=heat();if(hv>run.shown_heat){run.shown_heat=hv;char t[24];std::snprintf(t,sizeof t,"Heat %d!",hv);if(GetTickCount64()>=msg_until)say(t);}
}
// After the run, in the frontend: Player 1's weapons list and nitros back as they were.
void run_restore(){
    if(!kept.saved_on||!frontend())return;const uint64_t now=GetTickCount64();
    if(!kept.restore_until)kept.restore_until=now+3000;   // the frontend copies the race's weapons into it as it starts
    // Only what the rewards change: the weapons list (+0x0C..+0x10, from the record's +0x2C..+0x30)
    // and the nitros (+0x14). The race's time (+0) decides the Trophy Room's record: never touched.
    static const unsigned kBytes[]={0x0C,0x0D,0x0E,0x0F,0x10,0x14};
    for(unsigned i:kBytes)if(byte_at(P1_BLOCK+i)!=kept.saved[i])psx_mod_write_byte(P1_BLOCK+i,kept.saved[i]);
    if(now>=kept.restore_until){kept.saved_on=false;kept.restore_until=0;psx_mod_counter_add("rr.solo.wanted_block_restored",1);}
}
// The opening (Five-O's auto-drive start, owner 24 Nov: "Look at Five-O mode and how it does the auto
// drive at the start"): for kOpening ms from the first racing frame (the countdown is about 3 s of it)
// Player 1's control word +0x230 holds bit 27, the AI driver, so the game rides the bike off the line;
// then it is handed back. The police are held on the brake until kHoldEnd (police_drive), so he gets
// away first. If he is not at the front of the grid (police ahead of him), there is no auto-drive.
// 28 Nov: Five-O hands back at 9.5 s (measured); owner: "the auto does not go on long enough".
uint64_t race_start=0;bool opening_held=false,opening_skip=false;
uint64_t race_run_ms=0,race_last=0;   // racing time this race (not while paused), race_tick
uint64_t race_ms(){return race_start?race_run_ms:0;}
bool opening(){return race_start&&!opening_skip&&race_ms()<kOpening;}
bool opening_auto(){return opening_held;}
// Player 1 to the front (owner, 24 Nov: "you are still behind everyone"; Time Trial grids him behind
// the whole field and the grid record the race uses is copied before wanted_grid can reach it): at the
// first racing frame he is put kLead ahead of the police rider at the front, along the line from him
// to it (the road's way at the start), with that rider's motion blocks (place_behind), standing.
// 26 Nov (owner: "on some courses you start in the air"): moved kLead ahead with the front rider's
// height, P1 hung in the air where the road climbs. Now the two swap places: each takes the other's
// position, heading and motion blocks (and road state +0x150-0x1AF), so both stand on real grid spots.
void swap_spots(uint32_t a,uint32_t b){
    static const int blocks[][2]={{0x0C,0x18},{0xB8,0x124},{0x150,0x1B0},{0x1B0,0x1E0},{0x1F8,0x204},{0x310,0x31C},{0x32C,0x334},{0x370,0x37C}};
    for(const auto&k:blocks)for(int o=k[0];o<k[1];o+=4){const uint32_t x=word(a+(uint32_t)o),y=word(b+(uint32_t)o);if(x!=y){psx_mod_write_word(a+(uint32_t)o,y);psx_mod_write_word(b+(uint32_t)o,x);}}
    psx_mod_write_word(a+0x240,0);psx_mod_write_word(b+0x240,0);
}
bool p1_to_front(uint32_t base){
    const uint32_t rec=word(base+0x43C);if(!range(rec,0x30))return false;const uint8_t mine=byte_at(rec+0x27);
    int best=-1;uint8_t bp=255;
    // The front-most rider on the grid near him (29 Nov: on some courses the race's leader starts 4725
    // up the road, so the swap gave up and he started last with no auto-drive).
    for(unsigned i=1;i<16;i++){const uint32_t r=base+i*0x448,rr=word(r+0x43C);if(!range(rr,0x30)||!rider_sane(r))continue;const uint8_t pl=byte_at(rr+0x27);
        const double gx=(s32(r+0x1F8)-s32(base+0x1F8))/65536.0,gz=(s32(r+0x200)-s32(base+0x200))/65536.0;if(gx*gx+gz*gz>2000.0*2000.0)continue;
        if(pl<bp){bp=pl;best=(int)i;}}
    if(best<0||mine<bp)return mine<bp;   // already in front
    const uint32_t front=base+(uint32_t)best*0x448;
    const double dx=(s32(front+0x1F8)-s32(base+0x1F8))/65536.0,dz=(s32(front+0x200)-s32(base+0x200))/65536.0,len=std::sqrt(dx*dx+dz*dz);
    if(len>2000){std::printf("rr-wanted: front rider %d (place %u, mine %u) is %.0f away: no swap\n",best,bp,mine,len);std::fflush(stdout);return false;}
    swap_spots(base,front);
    psx_mod_counter_add("rr.solo.wanted_to_front",1);return true;
}
void opening_tick(int flag){
    const uint32_t base=word(RIDERS);if(!range(base,16*0x448))return;
    if(flag==1&&!race_start){race_start=GetTickCount64();race_run_ms=0;race_last=0;
        S.wanted_time=0;S.down=0;S.rewards=0;S.busted=S.wrecked=S.escaped=S.new_best=false;msg[0]=0;msg_until=0;sound_due=false;
        const uint32_t rec=word(base+0x43C);const int place=range(rec,0x30)?byte_at(rec+0x27):-1;
        const bool front=p1_to_front(base);opening_skip=!front;
        std::printf("rr-wanted: start on %s, grid place %d, %s, auto-drive %s\n",tune().name,place,front?"at the front":"NOT at the front",opening_skip?"off":"on");std::fflush(stdout);}
    const bool want=flag==1&&opening();
    const uint32_t cw=word(base+0x230);
    // 27 Nov (owner: "The auto drive on medium shoots you off fast and you nearly hit a tree"): the
    // game rode his bike flat out; it is held to kOpenSpeed (a calm roll off the line, about two thirds
    // of a fast bike's top speed) and handed back 2 s after the countdown, not 3.5.
    if(want&&opening_held&&(int32_t)word(base+0x240)>kOpenSpeed)psx_mod_write_word(base+0x240,(uint32_t)kOpenSpeed);
    if(want&&!(cw&0x08000000u)){psx_mod_write_word(base+0x230,cw|0x08000000u);if(!opening_held)psx_mod_counter_add("rr.solo.wanted_opening",1);opening_held=true;}
    else if(!want&&opening_held){opening_held=false;if(byte_at(word(base+0x43C)+0x27)<248)psx_mod_write_word(base+0x230,cw&~0x08000000u);}
}
void race_tick(){
    const uint32_t cfg=word(CFG);if(!range(cfg,0x44))return;const int flag=byte_at(cfg);
    if(flag!=1&&flag!=3&&!blocks.empty())police_restore();
    if(flag!=1&&flag!=3)race_start=0,opening_held=false,opening_skip=false,run.on=false;
    {const uint64_t now=GetTickCount64();if(flag==1){if(race_last)race_run_ms+=std::min<uint64_t>(now-race_last,100);race_last=now;}else race_last=0;}
    if(flag!=1)bust_since=0;
    // A race that is not Wanted's while Wanted is on (a quick load, two players, online): Wanted ends.
    if(S.mode==WANTED&&!S.over&&flag==1&&(byte_at(cfg+4)!=4||word(cfg+0x30)!=1||rrpc::netplay())){
        S.over=true;kept.saved_on=false;psx_mod_counter_add("rr.solo.wanted_left",1);}
    // Quit from the pause menu (the race ends without results; a Restart is flag 5): the run is over.
    if(S.mode==WANTED&&!S.over&&raced&&flag!=1&&flag!=3&&flag!=5&&flag!=6){raced=false;S.over=true;
        std::printf("rr-wanted: run quit after %d s\n",(int)S.wanted_time);std::fflush(stdout);psx_mod_counter_add("rr.solo.wanted_quit",1);}
    finish_off(flag);
    if(flag!=1&&flag!=3)show_tt_clock();
    if(S.mode==WANTED&&!S.over&&(flag==1||flag==3)&&byte_at(cfg+4)==4&&word(cfg+0x30)==1&&!rrpc::netplay()){
        code_watch.check("before race tick",chase_on());opening_tick(flag);if(flag==1){police_scale();if(!opening())police_bust();run_tick();}code_watch.check("race tick",chase_on());}
    if(flag==1||flag==3){
        if(!S.mode||S.over)return;
        const uint32_t base=word(RIDERS);if(!range(base,16*0x448))return;
        nseen=0;for(unsigned i=0;i<16;i++){const uint32_t r=base+i*0x448,rec=word(r+0x43C);if(!range(rec,0x30))continue;
            const uint8_t pl=byte_at(rec+0x27);const uint32_t t=word(rec+0x28);Seen&s=seen[nseen++];s.seat=half(r+0xAC);s.fin=t!=0;s.time=t;
            if(!s.fin)s.place=pl<248?pl:99;}
        // Player 1's place stops at the line (owner, 23 Nov: a round read "12th": the old read was
        // another rider's record, and after the line the others pass the coasting bike).
        {const uint32_t rec=word(base+0x43C);if(range(rec,0x30)){if(!word(rec+0x28)&&byte_at(rec+0x27)<248)p1_place=byte_at(rec+0x27);p1_status=byte_at(rec+0x27);}}
        race_clock=word(cfg+0xC);raced=true;
        // Wanted: time on the run, host time while racing (not while paused).
        if(S.mode==WANTED){static uint64_t last=0;const uint64_t now=GetTickCount64();
            if(flag==1&&last&&now-last<500)S.wanted_time+=(now-last)/1000.0;last=now;}
        // Rider names live in the race's string table: kept while racing for the standings.
        if(S.mode==CHAMP)for(unsigned seat=1;seat<16;seat++)if(S.names[seat].empty()){const int id=rrpc::random_seat_name(seat);const char*t=id>0?game_string(id):"";if(t[0]&&std::strlen(t)<24)S.names[seat]=t;}
        return;}
    if(flag!=6||!raced)return;raced=false;
    if(!S.mode||S.over)return;
    if(byte_at(cfg+4)!=4){psx_mod_counter_add("rr.solo.not_time_trial",1);return;}
    if(S.mode==CHAMP){
        // The order: Player 1 at his place; the AI riders over the line by finish time, then the rest
        // by their place when the race ended (riders out last).
        std::array<int,16>order{};int n=0;
        std::array<Seen,16>ai{};int na=0;for(int i=0;i<nseen;i++)if(seen[i].seat>0&&seen[i].seat<16)ai[na++]=seen[i];
        std::sort(ai.begin(),ai.begin()+na,[](const Seen&a,const Seen&b){return a.fin!=b.fin?a.fin:a.fin?a.time<b.time:a.place<b.place;});
        // His place among the fifteen (the place byte counts the game's two cops too): the riders over
        // the line before him, or still racing ahead of his last place when he was not over it.
        Seen me{};for(int i=0;i<nseen;i++)if(seen[i].seat==0)me=seen[i];
        int place=0;for(int i=0;i<na;i++){const Seen&a=ai[i];place+=a.fin?(!me.fin||a.time<me.time):(!me.fin&&a.place<p1_place);}
        for(int i=0;i<na;i++){if(n==place)order[n++]=0;order[n++]=ai[i].seat;}if(place>=na)order[n++]=0;
        for(int i=0;i<n&&i<10;i++)S.points[order[i]]+=kPoints[i];
        S.last_place=place+1;S.last_points=place<10?kPoints[place]:0;S.last_valid=true;
        S.round++;
        if(S.round>=kRounds){S.over=true;
            int best=0;for(int s=1;s<16;s++)if(S.points[s]>S.points[best])best=s;
            if(best==0){save_setting(L"championships_won",setting(L"championships_won",0)+1);psx_mod_counter_add("rr.solo.champ_won",1);}}
        psx_mod_counter_add("rr.solo.champ_round",1);
    }else{
        // Endless: any end is the end of the run (busted, wrecked, Time Trial's time limit, or quit from
        // the pause menu). The longest run is kept per difficulty.
        S.busted=p1_status==0xFE;S.wrecked=p1_status==0xFF;S.escaped=p1_status==0xFA;S.over=true;
        const wchar_t*key=difficulty()==0?L"wanted_best_easy":difficulty()==1?L"wanted_best_medium":L"wanted_best_hard";
        if((int)S.wanted_time>setting(key,0)){save_setting(key,(int)S.wanted_time);S.new_best=true;}
        std::printf("rr-wanted: run over after %d s on %s: %s, %d down, %d rewards\n",(int)S.wanted_time,tune().name,S.busted?"busted":S.wrecked?"wrecked":S.escaped?"got away":"gave up",S.down,S.rewards);std::fflush(stdout);
        psx_mod_counter_add("rr.solo.wanted_over",1);
    }
}

// ---- the mode's page: the game's Time Trial page (owner, 23 Nov: native, not our panels) ----
// Headed CHAMPIONSHIP: / WANTED: (menu_titles.cpp), Rank and Course held and locked (hold_tt_page,
// solo_pad). The Race row's help (string 60, in the help box under the rows) says where the
// series stands: written here and pointed at while a mode is on, the game's own pointer back after.
const char*ordinal(int n){static char b[8];const int t=n%100;std::snprintf(b,sizeof b,"%d%s",n,(t>=11&&t<=13)?"th":n%10==1?"st":n%10==2?"nd":n%10==3?"rd":"th");return b;}
// Four short lines fit the help box above the button prompts (about 22 letters each).
void series_info(char*out,size_t cap){
    if(S.mode==CHAMP){
        int best=0;for(int k=1;k<16;k++)if(S.points[k]>S.points[best])best=k;
        int mine=1;for(int k=1;k<16;k++)if(S.points[k]>S.points[0])mine++;
        char me[8];std::snprintf(me,sizeof me,"%s",ordinal(mine));
        if(S.over){
            if(best==0)std::snprintf(out,cap,"Champion on %d points! Race to start a new championship.",S.points[0]);
            else std::snprintf(out,cap,"%s wins on %d. You: %s, %d pts. Race for a new one.",seat_name((unsigned)best).c_str(),S.points[best],me,S.points[0]);
            return;}
        if(!S.last_valid){std::snprintf(out,cap,"Round 1 of %d. The same fifteen riders all six races; points for the top ten.",kRounds);return;}
        char last[8];std::snprintf(last,sizeof last,"%s",ordinal(S.last_place));
        if(best==0)std::snprintf(out,cap,"Round %d of %d. Last race %s. You lead on %d pts.",S.round+1,kRounds,last,S.points[0]);
        else std::snprintf(out,cap,"Round %d of %d. Last race %s. You: %s, %d pts. Leader: %s, %d.",S.round+1,kRounds,last,me,S.points[0],seat_name((unsigned)best).c_str(),S.points[best]);
        return;}
    const int b=setting(difficulty()==0?L"wanted_best_easy":difficulty()==1?L"wanted_best_medium":L"wanted_best_hard",0);
    char best[40]="";if(b)std::snprintf(best,sizeof best," Longest on %s: %d:%02d.",tune().name,b/60,b%60);
    if(S.over)std::snprintf(out,cap,"%s after %d:%02d, %d cops down.%s Race to go again.",S.busted?"Busted":S.wrecked?"Wrecked":S.escaped?"Got away":"Gave up",(int)S.wanted_time/60,(int)S.wanted_time%60,S.down,S.new_best?" New longest run!":"");
    else std::snprintf(out,cap,"No finish line. Every %d cops you knock off earns a weapon or nitros.%s",kRewardEvery,best);
}
// Wanted's page (owner, 24 Nov): no Race Options row ("you can turn on random riders, cops off etc
// which you should not be able to do in wanted"), and the Rank row is the difficulty ("Easy you get the
// captain bikes ... medium you get the LT bikes ... hard you get the grunt bikes"). The Time Trial
// page's table (0x8008C4F4, 24 records of 120 bytes; record 7 Race Options: type 12, action 20,
// label 66; the last, 23, the stopwatch picture) has records 7 and 23 swapped and its count one less
// while Wanted's page shows, so the row is neither drawn nor reached; swapped back (only while the
// bytes are still ours) when the page goes. The Rank row's label (35) and help (36) and the info
// panel's "Rank:" (24) point at our words, and the rank names are drawn as Hard / Medium / Easy
// (solo_text): the row still sets the game's own rank, so the Bike row offers that rank's bikes.
constexpr uint32_t TT_TABLE=0x8008C4F4;constexpr unsigned TT_RECS=24,TT_RO=7,TT_LAST=23;
bool tt_cut=false;uint8_t tt_ro[REC],tt_pic[REC];
bool tt_ro_row(uint32_t r){return half(r+8)==12&&half(r+18)==20&&half(r+20)==66;}
void tt_swap(const uint8_t*to_ro,const uint8_t*to_last){
    const uint32_t ro=TT_TABLE+TT_RO*REC,last=TT_TABLE+TT_LAST*REC;
    for(unsigned i=0;i<REC;i++){if(byte_at(ro+i)!=to_ro[i])psx_mod_write_byte(ro+i,to_ro[i]);if(byte_at(last+i)!=to_last[i])psx_mod_write_byte(last+i,to_last[i]);}
}
// The Course row too (owner, 26 Nov: "It should also not show you the course tab in the menu since it
// looks like you can change the course"): record 5 (Course, label y 110) swapped with record 22 (a
// picture) and the count one less again; Trophy Room (record 6) takes Course's height so no gap shows.
constexpr unsigned TT_COURSE=5,TT_TROPHY=6,TT_PIC=22;
bool tt_course_cut=false;uint8_t tt_course[REC],tt_pic2[REC],tt_trophy[REC],tt_trophy_new[REC];
bool tt_course_row(uint32_t co,uint32_t tr){return half(co+38)==110&&half(tr+38)==130;}
unsigned tt_count(){return TT_RECS-1-(tt_course_cut?1:0);}
void put_rec(uint32_t at,const uint8_t*b){for(unsigned i=0;i<REC;i++)if(byte_at(at+i)!=b[i])psx_mod_write_byte(at+i,b[i]);}
bool rec_is(uint32_t at,const uint8_t*b){return !std::memcmp(ram()+(at&0x1fffff),b,REC);}
void tt_rows(bool want){
    const uint32_t ro=TT_TABLE+TT_RO*REC,last=TT_TABLE+TT_LAST*REC;
    const uint32_t co=TT_TABLE+TT_COURSE*REC,tr=TT_TABLE+TT_TROPHY*REC,pic=TT_TABLE+TT_PIC*REC;
    const bool here=word(PAGE_PTR)==TT_PAGE&&word(TT_PAGE+0x10)==TT_TABLE;
    if(want&&!tt_cut&&here&&half(TT_PAGE+8)==TT_RECS&&tt_ro_row(ro)){
        std::memcpy(tt_ro,ram()+(ro&0x1fffff),REC);std::memcpy(tt_pic,ram()+(last&0x1fffff),REC);
        tt_swap(tt_pic,tt_ro);tt_cut=true;
        if(tt_course_row(co,tr)){
            std::memcpy(tt_course,ram()+(co&0x1fffff),REC);std::memcpy(tt_pic2,ram()+(pic&0x1fffff),REC);std::memcpy(tt_trophy,ram()+(tr&0x1fffff),REC);
            std::memcpy(tt_trophy_new,tt_trophy,REC);std::memcpy(tt_trophy_new+38,tt_course+38,2);std::memcpy(tt_trophy_new+50,tt_course+50,2);
            put_rec(co,tt_pic2);put_rec(pic,tt_course);put_rec(tr,tt_trophy_new);tt_course_cut=true;psx_mod_counter_add("rr.solo.wanted_no_course",1);}
        psx_mod_write_half(TT_PAGE+8,(uint16_t)tt_count());
        {const unsigned lit=half(TT_PAGE+4);if(lit==TT_RO||lit==TT_COURSE)psx_mod_write_half(TT_PAGE+4,2);}
        psx_mod_counter_add("rr.solo.wanted_no_options",1);return;}
    if(!tt_cut)return;
    const bool still=rec_is(last,tt_ro)&&rec_is(ro,tt_pic);
    const bool still_c=tt_course_cut&&rec_is(pic,tt_course)&&rec_is(co,tt_pic2)&&rec_is(tr,tt_trophy_new);
    if(want&&here&&still&&half(TT_PAGE+8)!=tt_count())psx_mod_write_half(TT_PAGE+8,(uint16_t)tt_count());   // the page put its count back
    if(!want){
        if(frontend()&&still_c){put_rec(co,tt_course);put_rec(pic,tt_pic2);put_rec(tr,tt_trophy);}
        const unsigned cut=tt_count();tt_cut=false;tt_course_cut=false;
        if(frontend()&&still){tt_swap(tt_ro,tt_pic);if(word(TT_PAGE+0x10)==TT_TABLE&&half(TT_PAGE+8)==cut)psx_mod_write_half(TT_PAGE+8,TT_RECS);
            psx_mod_counter_add("rr.solo.wanted_options_back",1);}}
}
const char kDiffHelp[]="Easy: Captain bikes, calmer police. Medium: Lieutenant bikes. Hard: Grunt bikes, fierce police.";
void tt_words_off(){
    for(int k=5;k<8;k++)str_over(over[k],0);
    if(frontend())for(uint32_t a=D_WORDS;a<D_END;a++)if(byte_at(a))psx_mod_write_byte(a,0);
}
void tt_page_text(){
    const bool want=frontend()&&word(PAGE_PTR)==TT_PAGE&&S.mode;
    if(want){char t[INFO_END-INFO];series_info(t,sizeof t);put_text(INFO,t,INFO_END-INFO);}
    str_over(over[4],want?INFO:0);
    const bool wanted=want&&S.mode==WANTED&&!rrpc::netplay();
    if(wanted){put_text(D_HARD,"Hard",16);put_text(D_MEDIUM,"Medium",16);put_text(D_EASY,"Easy",16);
        put_text(D_HARD_UP,"HARD",16);put_text(D_MEDIUM_UP,"MEDIUM",16);put_text(D_EASY_UP,"EASY",16);
        put_text(D_LABEL,"Difficulty",16);put_text(D_INFO,"Difficulty:",16);put_text(D_HELP,kDiffHelp,112);}
    if(frontend()){str_over(over[5],wanted?D_LABEL:0);str_over(over[6],wanted?D_HELP:0);str_over(over[7],wanted?D_INFO:0);}
    tt_rows(wanted);
}
}
namespace rrpc {
// Once per host frame (rider_menu.cpp, with look_tick).
void solo_tick(){
    if(rrpc::netplay())return;
    if(frontend()){if(kWantedShown)solo_page();
        const uint32_t page=word(PAGE_PTR);
        if(page==TT_PAGE&&pending){tt_save();start(pending);pending=NONE;}
        else if(page!=SOLO_PAGE&&page!=TT_PAGE&&pending)pending=NONE;
        else if(pending&&page==SOLO_PAGE&&(!on_ours()||half(SOLO_PAGE+4)!=ROW_MORE||GetTickCount64()-pending_at>1500))pending=NONE;   // the press came to nothing
        hold_tt_page();}
    else{rows_raced=true;for(auto&o:over)o.on=false;}   // a race: its own string table (the block may hold its leftovers)
    if(frontend())run_restore();
    tt_page_text();
    race_tick();
}
// The heading for a page of ours (menu_titles.cpp), or null.
const char*solo_title(){
    if(!frontend())return nullptr;const uint32_t page=word(PAGE_PTR);
    if(page==SOLO_PAGE&&ours&&sub)return "MORE MODES:";
    if(page==TT_PAGE&&S.mode)return S.mode==CHAMP?"CHAMPIONSHIP:":"WANTED:";
    return nullptr;
}
// Player 1's pad. Solo page: Cross on More Modes opens the sub-menu (the game does not see it);
// Triangle / Circle there go back; Cross on Championship / Wanted is the game's own (the Time Trial
// page opens) and starts the mode there. A mode's page: Left / Right do nothing on Rank and Course,
// and Race after a finished series starts a new one.
uint16_t solo_pad(uint16_t buttons){
    static uint16_t last=0xffff,mask=0;const uint16_t pressed=(uint16_t)(last&~buttons);last=buttons;
    mask&=(uint16_t)~buttons;   // a button we used stays from the game until it is released
    constexpr uint16_t CROSS=1<<14,START=1<<3,TRIANGLE=1<<12,CIRCLE=1<<13,LEFT=1<<7,RIGHT=1<<5;
    if(!frontend())return buttons;
    uint16_t lock=0;
    if(on_ours()){const unsigned lit=half(SOLO_PAGE+4);
        if(!sub&&lit==ROW_MORE&&(pressed&(CROSS|START))&&!kChampionship){pending=WANTED;pending_at=GetTickCount64();psx_mod_counter_add("rr.solo.picked",1);}   // the game's own Cross opens the Time Trial page
        else if(!sub&&lit==ROW_MORE&&(pressed&(CROSS|START))){sub_want=true;mask|=CROSS|START;psx_mod_counter_add("rr.solo.chosen",1);}
        else if(sub&&(pressed&(TRIANGLE|CIRCLE))){sub_want=false;mask|=TRIANGLE|CIRCLE;}
        else if(sub&&(pressed&(CROSS|START))&&(lit==2||lit==3)){pending=lit==2?CHAMP:WANTED;psx_mod_counter_add("rr.solo.picked",1);}}
    else if(word(PAGE_PTR)==TT_PAGE&&S.mode){const unsigned lit=half(TT_PAGE+4);
        if((lit==3&&S.mode==CHAMP)||lit==5)lock=LEFT|RIGHT;   // Rank (Championship), Course: the series' own; Wanted's Rank is its difficulty
        if(S.over&&lit==2&&(pressed&(CROSS|START))){const int m=S.mode;start(m);}}
    return (uint16_t)(buttons|mask|lock);   // buttons are active low: set bits read as released
}
// The text draw (__wrap_func_8002CDC8): the Time Trial page's course name, kept for the series.
bool same_word(const char*a,const char*b){for(;*a&&*b;a++,b++)if(((*a|0x20)&0xFF)!=(*b|0x20))return false;return !*a&&!*b;}
void solo_text(CPUState*c){
    // Wanted's page: the rank names as the difficulty (tt_page_text).
    if(c&&S.mode==WANTED&&frontend()&&word(PAGE_PTR)==TT_PAGE&&!rrpc::netplay()){const char*t=guest_text(c->gpr[5]);
        static const char*const kRank[3]={"grunt","lieutenant","captain"};static const uint32_t kTo[3]={D_HARD,D_MEDIUM,D_EASY},kToUp[3]={D_HARD_UP,D_MEDIUM_UP,D_EASY_UP};
        if(t[0]&&std::strlen(t)<16)for(int k=0;k<3;k++)if(same_word(t,kRank[k])&&byte_at(kTo[k])){c->gpr[5]=(t[1]>='A'&&t[1]<='Z')?kToUp[k]:kTo[k];psx_mod_counter_add("rr.solo.wanted_rank_word",1);break;}}
}
// Wanted is running: the AI riders ride as police (rider_enhancements.cpp police_apply / names).
bool wanted_police(){return S.mode==WANTED&&!S.over;}
// Watched PC 0x800B9574 (rider_enhancements.cpp): Wanted has no finish line. v0 is Player 1's
// "done" bit as the race overlay is about to OR it in; a0 the race record. Done while not out
// (status +0x27 under 248) means the line was crossed: cleared, so the run goes on.
void solo_observe(uint32_t pc,CPUState*c){
    if(pc==0x8005E848u){hud_enter();return;}
    if(pc!=0x800B9574u||!c||!hud_wanted()||c->gpr[2]==0)return;
    const uint32_t rec=c->gpr[4];if(!range(rec,0x30)||rec!=word(word(RIDERS)+0x43C))return;   // Player 1's record only
    if(byte_at(rec+0x27)>=248)return;
    c->gpr[2]=0;psx_mod_counter_add("rr.solo.wanted_line_passed",1);
}
// The render thread (native_ui.cpp rr_ui_preview): nothing of ours is drawn over the game now.
int solo_overlay(int,int,const uint32_t**,int*,int*,int*,int*,int*,int*){return 0;}
}
namespace rrpc {
void police_drive(CPUState*c){::police_drive(c);}            // after the input handler (0x8001CB3C)
bool police_keep(uint32_t a0){return ::police_keep(a0);}    // the activity range (0x80039F68)
}
// After the race HUD the frame calls the empty 0x8002CA5C: the Wanted line goes in there.
extern "C" void __real_func_8002CA5C(CPUState*);
extern "C" void __wrap_func_8002CA5C(CPUState*c){
    if(!c->pc||c->pc==0x8002CA5Cu){hud_leave(c);code_watch.check("hud",chase_on());}   // a fresh call (not a continuation)
    __real_func_8002CA5C(c);
}
// The race HUD's view flags (0x8003C590, a0 the rider; the HUD calls it once per human at 0x8005E9FC):
// 0x01 wrong way (the U-turn sign: 0x8005FB4C state 4), 0x10 / 0x40 a turn ahead (states 3 / 1), 0x02
// off the route; the run's clock (0x80063530) hides on them too. Wanted has no route (owner, 26 Nov:
// "You are still being directed on where to go. The time disappears when you go the wrong way"):
// cleared for Player 1 while the run is on.
extern "C" void __real_func_8003C590(CPUState*);
namespace {struct ViewCall{uint32_t ra,sp,a0;bool on;} view_call;}
extern "C" void __wrap_func_8003C590(CPUState*c){
    if(!c->pc||c->pc==0x8003C590u)view_call={c->gpr[31],c->gpr[29],c->gpr[4],true};
    __real_func_8003C590(c);
    if(view_call.on&&c->pc==view_call.ra&&c->gpr[29]==view_call.sp){view_call.on=false;
        if((c->gpr[2]&0x53u)&&hud_wanted()&&view_call.a0==rider_at(0)){c->gpr[2]&=~0x53u;psx_mod_counter_add("rr.solo.wanted_no_sign",1);}}
}
#ifndef RR_TAKEOVER_LINKED
// The offline game: the input handler and the activity range are wrapped here (the online build's
// rider_takeover.cpp wraps them and calls the same two).
extern "C" void __real_func_8001CB3C(CPUState*);
extern "C" void __real_func_80039F68(CPUState*);
namespace {struct Call{uint32_t ra,sp;bool on;} handler_call,range_call;uint32_t range_a0;}
extern "C" void __wrap_func_8001CB3C(CPUState*c){
    if(!c->pc||c->pc==0x8001CB3Cu)handler_call={c->gpr[31],c->gpr[29],true};
    __real_func_8001CB3C(c);
    if(handler_call.on&&c->pc==handler_call.ra&&c->gpr[29]==handler_call.sp){handler_call.on=false;rrpc::police_drive(c);}
}
extern "C" void __wrap_func_80039F68(CPUState*c){
    if(!c->pc||c->pc==0x80039F68u){range_call={c->gpr[31],c->gpr[29],true};range_a0=c->gpr[4];}
    __real_func_80039F68(c);
    if(range_call.on&&c->pc==range_call.ra&&c->gpr[29]==range_call.sp){range_call.on=false;if(rrpc::police_keep(range_a0))c->gpr[2]=1;}
}
#endif

// ---- No mod writes into the game's code (owner, 27 Nov: "it crashed for one while I was playing") ----
// The crash: the game's own multiply at 0x8001FC90 ran in the backup interpreter (its page counted as
// changed) and the next jump went to address 0. Game code (0x80010000 up to the last function,
// 0x8004E5F8 + its size) is never data, so a mod write there is a bad pointer: it is dropped and the
// first few are logged (address and value) so the writer can be found. The exe's data after the
// code (0x8004F000 on: race settings, rider tables, HUD buffers) is written as before.
namespace {
constexpr uint32_t kCodeLo=0x00010000u,kCodeHi=0x0004F000u;
bool code_addr(uint32_t a){const uint32_t p=a&0x1FFFFFFFu;return p>=kCodeLo&&p<kCodeHi;}
void code_write_blocked(uint32_t a,uint32_t v,int n){
    static int logged=0;psx_mod_counter_add("rr.code_write_blocked",1);
    if(logged<12){logged++;std::printf("rr-guard: dropped a %d-byte mod write to game code 0x%08X (value 0x%08X)\n",n,a,v);std::fflush(stdout);}}
}
extern "C" void __real_psx_mod_write_word(uint32_t,uint32_t);
extern "C" void __real_psx_mod_write_half(uint32_t,uint16_t);
extern "C" void __real_psx_mod_write_byte(uint32_t,uint8_t);
extern "C" void __wrap_psx_mod_write_word(uint32_t a,uint32_t v){if(code_addr(a)){code_write_blocked(a,v,4);return;}__real_psx_mod_write_word(a,v);}
extern "C" void __wrap_psx_mod_write_half(uint32_t a,uint16_t v){if(code_addr(a)){code_write_blocked(a,v,2);return;}__real_psx_mod_write_half(a,v);}
extern "C" void __wrap_psx_mod_write_byte(uint32_t a,uint8_t v){if(code_addr(a)){code_write_blocked(a,v,1);return;}__real_psx_mod_write_byte(a,v);}
