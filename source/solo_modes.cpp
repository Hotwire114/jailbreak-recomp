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
#include "ram_range.h"
#include "thrash_field.h"
#include <chrono>
#include <array>
#include <atomic>
#include <cstdint>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <mutex>
#include <vector>
#include <windows.h>
#include "disc_reader.h"
#include <SDL3/SDL.h>
#include "course_names.h"
#include "cpu_state.h"
#include "rider_enhancements.h"
#include "solo_modes.h"
#include "demo_courses.h"
#include "mouse_menus.h"
extern "C" uint64_t s_frame_count;   // the framework's game frame number (Big Game's presses, bg_pad)
#include "mod_plugins.h"
#include "pc_services.h"
#include "owner_assets.h"
extern "C" int rr_ui_in_race(void);

extern "C" uint8_t*memory_get_ram_ptr(void);
namespace rrpc{bool netplay();const wchar_t*settings_file();}
extern "C" {const uint8_t*spu_get_ram(void);int spu_register_sample_bank(uint32_t bank,const void*adpcm,uint32_t bytes);
    int spu_private_voice_play(unsigned slot,uint32_t bank,const uint16_t regs[8],unsigned mode);void spu_private_voice_stop(uint32_t mask);}   // the runtime's sound chip (spu.c)

namespace {
constexpr uint32_t PAGE_PTR=0x8009C5C8,SOLO_PAGE=0x800990C8,SOLO_STOCK=0x8008A8D4,TABLE=0x801FA800,REC=120;
// Big Game (owner, 16 Dec 2026: Road Rash 3D's career in Jailbreak; BIG-GAME-PLAN.md): its own row under
// Brawl on the Solo page (owner, 16 Dec: "on its own row under Brawl").
constexpr bool kBigGameShown=true;   // a second row, under Thrash (27 Dec); false: Big Game can be the one extra row (kRowMode)
constexpr unsigned STOCK_RECS=10,RECS=kBigGameShown?12:11,ROW_MORE=10,ROW_BIG=11;
constexpr uint32_t TT_PAGE=0x80099118,COURSE_DESC=0x80086FF8,RANK_DESC=0x80087098,OPTIONS=0x800884B0,FE=0x800D80D8;
constexpr uint32_t CFG=0x8005B2F8,RIDERS=0x8005B3A0,STRINGS=0x8005AC8C+0x8B8;

uint8_t*ram(){return memory_get_ram_ptr();}
bool range(uint32_t a,uint32_t n){return a>=0x80000000u&&a<RR_RAM_TOP&&(a&RR_RAM_MASK)+n<=RR_RAM_SIZE;}
uint32_t word(uint32_t a){uint32_t v=0;if(range(a,4))std::memcpy(&v,ram()+(a&RR_RAM_MASK),4);return v;}
uint16_t half(uint32_t a){uint16_t v=0;if(range(a,2))std::memcpy(&v,ram()+(a&RR_RAM_MASK),2);return v;}
uint8_t byte_at(uint32_t a){return range(a,1)?ram()[a&RR_RAM_MASK]:0;}
bool frontend(){return word(0x80069D98)==0x25058C84u;}
const char*guest_text(uint32_t a){return range(a,1)?(const char*)ram()+(a&RR_RAM_MASK):"";}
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
enum Mode{NONE=0,CHAMP=1,WANTED=2,BRAWL=3,BIGGAME=4,THRASH=5};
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
    // Brawl: the game's own takedown count at the race's first frame (-1 before it), knock-offs this
    // race, and the last race's result for the page.
    int ko_base=-1,ko=0;bool last_brawl=false,last_fin=false;int last_ko=0,last_score=0,last_bplace=0;   // + new_best above
    // Thrash: the last race's result for the page (last_fin, last_bplace, new_best, busted and wrecked above).
    bool last_thrash=false;
} S;
int pending=NONE;uint64_t pending_at=0;   // chosen on the Solo page, starts on the Time Trial page
int last_mode=NONE;                   // the mode last played (the sub-menu lights it)
const int kPoints[10]={15,12,10,8,6,5,4,3,2,1};
uint64_t rng_state=1;uint64_t rng(){rng_state^=rng_state<<13;rng_state^=rng_state>>7;rng_state^=rng_state<<17;return rng_state;}

int setting(const wchar_t*key,int def){const wchar_t*f=rrpc::settings_file();return f&&*f?(int)GetPrivateProfileIntW(L"solo",key,def,f):def;}
void save_setting(const wchar_t*key,int v){const wchar_t*f=rrpc::settings_file();if(!f||!*f)return;wchar_t t[24];std::swprintf(t,24,L"%d",v);WritePrivateProfileStringW(L"solo",key,t,f);}

// ---- Big Game: the career (owner, 16 Dec 2026; BIG-GAME-PLAN.md) ----
// Road Rash 3D's Big Game rules and money, read from its own program and front-end data (FEDATA.ENG
// +0xB7D8 onward, the shop / results code at 0x8003E4EC, 0x8003E8E4, 0x80046354-0x80046494): race for cash,
// top 3 qualifies a course, every course of a level qualified moves you up; a wreck costs 12% of your bike's
// price, a bust a fine that grows with each one; can't pay, game over. Bikes are bought whole, with a
// trade-in of 61% of the price less 2% per wreck. Jailbreak's twelve solo bikes, paired with Road Rash 3D's
// classes by line (Sport A = Racer, the same names), take the price of their match. Every race is the
// game's own Time Trial race (Grunt, Lieutenant, Captain courses, then the six beta courses at Captain).
const char*ordinal(int n);
// Stats: the game's own Bike row bars (acceleration, durability, top speed, % of the bar) and its Handling word,
// read off the Time Trial page for every bike in the hidden lane (16 Dec 2026).
struct BgBike{int id;const char*name;int price;int accel,durab,top;bool sim;};
// By the Bike row's index: the twelve solo bikes in id order, the sidecars 6-8 left out (netplay_session.cpp).
const BgBike kBgBikes[12]={
    {0,"Desperado",4650,57,63,57,false},{1,"AFW Falcon",12075,71,66,77,false},{2,"Viper",33525,87,83,97,false},     // Cruiser A = Road Rash 3D's Cruiser
    {3,"Omaha Brave",3651,55,66,60,true},{4,"AFW Bandit",10827,70,76,80,true},{5,"Nomad 1100",29976,90,87,100,true},  // Cruiser B = its Rat
    {9,"Firecracker 250LX",3900,53,53,60,false},{10,"Missleblade KB650",15300,67,66,80,false},{11,"Tsunami XR950",35700,86,70,100,false},   // Sport A = its Racer
    {12,"Banshee 250",4299,51,55,61,true},{13,"Impotent 600LS",13299,66,67,82,true},{14,"Vendetta 950GS",31899,83,80,97,true}};             // Sport B = its Sport
constexpr int kBgLevels=4,kBgStartCash=5000,kBgWreckPct=12,kBgTradeBase=39,kBgTradeStep=2;
const int kBgPlacePay[15]={250,225,200,95,80,65,55,45,35,30,25,20,15,10,5};   // by place, x the level's kBgPay (half as much again on levels 1-3 since they have six races, 22 Dec); kBgMult: fines
const int kBgMult[kBgLevels]={6,9,15,17},kBgPay[kBgLevels]={9,14,23,30},kBgFineBase[kBgLevels]={35,45,55,40},kBgFineStep[kBgLevels]={10,15,25,12};
// The Gauntlet: Jail Break's promotion race (race 28, "Beat the clock and survive the Gauntlet"), Big Game's final
// (owner, 16 Dec: "what's the jailbreak's version of the gauntlet, where you have a limited amount of time to get to
// the end"). Level 4's last row, open once the other three are won; win it inside the time to finish Big Game.
constexpr int kBgGauntlet=28,kBgGauntletLimit=170;   // seconds; the game's AI rode it in 146 s (16 Dec lane)
int bg_gauntlet_secs(){static const int s=[]{const char*e=std::getenv("RR_BG_GAUNTLET_SECS");const int v=e?std::atoi(e):0;return v>=10&&v<=600?v:kBgGauntletLimit;}();return s;}   // (test lanes only: a shorter limit)
#define kBgGauntletSecs bg_gauntlet_secs()
// Levels 1-3 race six of the nine courses, drawn anew for every run (owner, 22 Dec; bg_draw), against that level's riders (owner, 20 Dec: Road Rash 3D's levels have eight races each,
// and with three a level a top-three run could not pay for the next level's bike).
constexpr int kBgRaces=6,kBgDrawn=3;
int kBgCourses[kBgLevels][10]={{0,1,2,3,4,5,-1},{0,1,2,3,4,5,-1},{0,1,2,3,4,5,-1},{6,7,8,kBgGauntlet,-1}};   // Time Trial list indexes, then the Gauntlet
// Level 4 (owner, 16 Dec): must-win races on the Captain courses, the longest (not the beta courses, which can end in
// thirty seconds, nor the short Grunt ones a Captain pack would never catch): only 1st qualifies; any other finish
// pays nothing and costs the repair bill (owner: "you pay like a fine or a bill for repairing your bike... and then you
// just get to retry"). Then the Gauntlet final (to come).
// The race mode byte (race config +4) is a set of bits: 1 cop race, 2 pack race (the position counter, the gangs'
// own riders), 4 Time Trial (stopwatch, records, the random field), 0x10 two-player kinds, 0x20 Jail Break's story
// (its races are 0x22). Big Game's races are 2.
constexpr uint8_t kBgRace=2;
constexpr int kBgMustWin=3;   // the level from which only a win qualifies
int bg_count(int level){int n=0;while(n<10&&kBgCourses[level][n]>=0)n++;return n;}
constexpr double kBgCourseY=356;double bg_row_h(int n){return n>6?25:n>4?31:n>3?37:46;}   // the career page's course rows (as drawn and for the mouse)
const char*kBgLevelName[kBgLevels]={"Level 1 (Grunt)","Level 2 (Lieutenant)","Level 3 (Captain)","Level 4 (must win)"};
// weapon: the starting weapon (0-8 by HUD icon, 9 none); owner, 16 Dec: picked at a career's start only, locked from
// its first race ("you pick a crowbar and then that option locks"). Weapons taken in a race are the game's (steal only).
struct Career{int cash=kBgStartCash,level=0,bike=-1,wrecks=0,busts=0,weapon=9;unsigned qual=0;bool won=false,armed=false,finale_seen=false;
    int races=0,wins=0,podiums=0,kos=0,earned=0,fines=0,repairs=0,bikes=0,spent=0,gear=0;
    unsigned arms=0;uint32_t charge=0;int nitros=0;} C;   // the career record (owner, 16 Dec: "check your stats")
struct BgStat{const wchar_t*key;int Career::*field;};
const BgStat kBgStats[]={{L"races",&Career::races},{L"wins",&Career::wins},{L"podiums",&Career::podiums},{L"knockoffs",&Career::kos},{L"earned",&Career::earned},
    {L"fines",&Career::fines},{L"repairs",&Career::repairs},{L"bikes",&Career::bikes},{L"spent",&Career::spent},{L"spent_gear",&Career::gear}};
const char*const kBgWeapon[10]={"Chain","Bat","Billy club","2x4","Nunchucks","Crowbar","Cattle prod","Taser","Mace","None"};
// ---- the weapon shop's goods (owner, 29 Dec 2026: "add the ability to buy weapons, nitro's and also supercharge a randomly
// obtained\\bought weapon ... nitros should be a one time use when purchased ... you bring one into the next race unless you
// buy more") ----
// Arms: the weapons this run has besides the starting one, bought or taken from a rider in a race; until one is stolen it comes to every
// race. Charge: the super hits left on each, 4 bits a weapon as the game keeps them (race record +0x30): a hit with a super
// weapon does triple damage and uses one, and the game's own glow and star show it. The Mace has no place there, so it
// cannot be one. Nitros: the bought ones left, spent after the bike's own (0, 4 or 8 by its rank), as the game counts them.
// Damage, reach and speed are the game's own attack table (0x8005AD4C): the hardest single hit (of 127), the longest reach
// (of 15) and how soon the first hit lands (2-7 frames). A knock-off in one hit is what a super hit usually is.
constexpr int kBgNitro=9,kBgNitroPrice=250,kBgNitroMax=8,kBgSuperPrice=400,kBgSuperHits=3,kBgSuperMax=9;
struct BgArm{int price,stat[3];};
const BgArm kBgArm[9]={{700,{85,67,100}},{400,{69,67,86}},{550,{85,53,86}},{550,{85,53,86}},{1500,{100,87,71}},{400,{69,67,86}},{1300,{94,100,29}},{1300,{94,100,29}},{1000,{94,67,43}}};
const int kBgGear[10]={kBgNitro,5,1,3,2,0,8,6,7,4};   // the page's order: nitros, then the weapons by price
unsigned bg_arms(){return C.arms|(C.weapon<9?1u<<C.weapon:0u);}
int bg_hits(uint32_t charge,int w){return w<8?(int)(charge>>(4*w)&15):0;}
// What the button does for one of them: buy it, or supercharge a weapon that is yours.
struct BgDeal{int price;const char*button;bool can;};
int bg_free_nitros(int bike){if(bike<0)return 0;const int id=kBgBikes[std::min(bike,11)].id;return 4*((id<6?id:id-9)%3);}   // the bikes' own nitros for each race, by rank (their files' +0x1BD: 0, 4, 8)
BgDeal bg_deal(int w,unsigned arms,uint32_t charge,int nitros,int cash,int bike){
    // Without a bike the cash is for one: a run that spent it here could never race.
    auto pay=[&](int price,const char*word){return bike<0?BgDeal{price,"NO BIKE YET",false}:BgDeal{price,cash>=price?word:"NOT ENOUGH CASH",cash>=price};};
    if(w==kBgNitro)return nitros+bg_free_nitros(bike)>=kBgNitroMax?BgDeal{0,nitros?"YOU HAVE 8":"YOUR BIKE HAS 8",false}:pay(kBgNitroPrice,"BUY ONE");
    if(!(arms>>w&1))return pay(kBgArm[w].price,"PAY CASH");
    if(w==8)return {0,"YOURS",false};
    return bg_hits(charge,w)+kBgSuperHits>kBgSuperMax?BgDeal{0,"FULLY CHARGED",false}:pay(kBgSuperPrice,"SUPERCHARGE");}
// The race's own count of them, read every frame while it runs; settled when it is scored. Restarted, a race gives them again.
// had, bought, began: the super hits, bought nitros and weapons it began with. They are read from the game's memory (Player 1's
// block +0x10, +0x14, +0x0C),
// so a race that quick resume brings back has its own, and only what a race used is taken from the career.
struct BgRun{bool on=false;unsigned arms=0;uint32_t charge=0;int nitros=0;uint32_t had=0;int bought=0;unsigned began=0,owned=0;} bg_run;   // owned: what a rider can steal for good
// The page: the bike shown on the Bike row (the shop) and the course picked from the level's.
int bg_view=0,bg_pick=0,bg_gear=0;char bg_msg[320]="";int bg_best[10];   // best place (1-15) on each course of the level, 0 none
uint8_t bg_mask_saved[24];uint32_t bg_mask_list=0;int bg_mask_n=0;bool bg_snap=false;
int bg_get(const wchar_t*k,int d){const wchar_t*f=rrpc::settings_file();return f&&*f?(int)GetPrivateProfileIntW(L"biggame",k,d,f):d;}
void bg_put(const wchar_t*k,int v){const wchar_t*f=rrpc::settings_file();if(!f||!*f)return;wchar_t t[24];std::swprintf(t,24,L"%d",v);WritePrivateProfileStringW(L"biggame",k,t,f);}
void bg_save(){bg_put(L"started",1);bg_put(L"cash",C.cash);bg_put(L"level",C.level);bg_put(L"bike",C.bike);bg_put(L"wrecks",C.wrecks);
    bg_put(L"busts",C.busts);bg_put(L"qualified",(int)C.qual);bg_put(L"won",C.won?1:0);bg_put(L"weapon",C.weapon);bg_put(L"weapon_locked",C.armed?1:0);bg_put(L"finale_seen",C.finale_seen?1:0);
    bg_put(L"arms",(int)C.arms);bg_put(L"super0",(int)(C.charge&0xFFFF));bg_put(L"super1",(int)(C.charge>>16));bg_put(L"nitros",C.nitros);
    for(const auto&t:kBgStats)bg_put(t.key,C.*t.field);
    for(int i=0;i<10;i++){wchar_t k[8];std::swprintf(k,8,L"best%d",i);bg_put(k,bg_best[i]);}}
// A run's courses for levels 1-3: a bit for each course, kept with the run ([biggame] courses0-2).
void bg_draw_use(int level,unsigned bits){int n=0;for(int c=0;c<9&&n<kBgRaces;c++)if(bits>>c&1)kBgCourses[level][n++]=c;kBgCourses[level][n]=-1;
    wchar_t k[12];std::swprintf(k,12,L"courses%d",level);bg_put(k,(int)bits);}
unsigned bg_draw(unsigned keep){static uint64_t x=(uint64_t)std::chrono::high_resolution_clock::now().time_since_epoch().count()|1;
    unsigned bits=keep&511;while(__builtin_popcount(bits)<kBgRaces){x^=x<<13;x^=x>>7;x^=x<<17;bits|=1u<<((x>>20)%9);}return bits;}
void bg_draw_load(){for(int L=0;L<kBgDrawn;L++){wchar_t k[12];std::swprintf(k,12,L"courses%d",L);unsigned bits=(unsigned)bg_get(k,0)&511;
    if(__builtin_popcount(bits)==kBgRaces){bg_draw_use(L,bits);continue;}
    // A run from before the draw: the courses won on its level stay won (five at most, so there is one left to race).
    unsigned won=0;if(L==C.level)for(int c=0,n=0;c<9&&n<kBgRaces-1;c++)if(C.qual>>c&1){won|=1u<<c;n++;}
    bits=bg_draw(won);bg_draw_use(L,bits);
    if(L==C.level){int best[10]{};unsigned qual=0;for(int i=0;i<kBgRaces;i++){const int c=kBgCourses[L][i];best[i]=bg_best[c];if(won>>c&1)qual|=1u<<i;}std::memcpy(bg_best,best,sizeof best);C.qual=qual;bg_save();}}}
// Over the limit with this bike's own: those are paid back.
int bg_nitros_back(){const int over=std::clamp(C.nitros+bg_free_nitros(C.bike)-kBgNitroMax,0,C.nitros);
    C.nitros-=over;C.cash+=over*kBgNitroPrice;C.gear=std::max(0,C.gear-over*kBgNitroPrice);return over;}
void bg_new(){for(int L=0;L<kBgDrawn;L++)bg_draw_use(L,bg_draw(0));C=Career{};std::memset(bg_best,0,sizeof bg_best);bg_save();}
// The welcome screen ("Welcome to" / "Big Game" lettering on black) is OFF (owner, 17 Dec: "just scrap that black screen");
// its code is kept: set kWelcomeShown true to bring it back.
constexpr bool kWelcomeShown=false;
bool bg_intro_due=false;   // the welcome plays once each time Big Game is opened, not after every race (owner, 16 Dec)
void bg_open(){
    bg_intro_due=kWelcomeShown;
    if(!bg_get(L"started",0))bg_new();
    else{C.cash=bg_get(L"cash",kBgStartCash);C.level=std::clamp(bg_get(L"level",0),0,kBgLevels-1);C.bike=bg_get(L"bike",-1);if(C.bike<-1||C.bike>11)C.bike=-1;
        C.wrecks=std::max(0,bg_get(L"wrecks",0));C.busts=std::max(0,bg_get(L"busts",0));C.qual=(unsigned)bg_get(L"qualified",0);C.won=bg_get(L"won",0)!=0;C.weapon=std::clamp(bg_get(L"weapon",9),0,9);C.armed=bg_get(L"weapon_locked",0)!=0;C.finale_seen=bg_get(L"finale_seen",0)!=0;
        C.arms=(unsigned)bg_get(L"arms",0)&0x1FF;C.nitros=std::clamp(bg_get(L"nitros",0),0,kBgNitroMax);C.charge=0;
        for(int w=0;w<8;w++)C.charge|=(uint32_t)std::min(bg_get(w<4?L"super0":L"super1",0)>>(4*(w&3))&15,kBgSuperMax)<<(4*w);
        for(const auto&t:kBgStats)C.*t.field=std::max(0,bg_get(t.key,0));
        for(int i=0;i<10;i++){wchar_t k[8];std::swprintf(k,8,L"best%d",i);bg_best[i]=std::clamp(bg_get(k,0),0,15);}bg_draw_load();if(bg_nitros_back())bg_save();}
    bg_view=C.bike>=0?C.bike:0;bg_snap=true;bg_pick=0;while(bg_pick<bg_count(C.level)-1&&(C.qual>>bg_pick&1))bg_pick++;bg_msg[0]=0;
}
int bg_trade_in(){if(C.bike<0)return 0;const int pct=std::max(0,100-kBgTradeBase-C.wrecks*kBgTradeStep);return kBgBikes[C.bike].price*pct/100;}
int bg_rank(){return std::min(C.level,2);}
// The Gauntlet has no Time Trial entry: the menu shows the level's first course (Captain's list holds only
// Captain courses) and the race takes the Gauntlet's id while it loads, as demo_courses.cpp does.
int bg_course();int bg_shown_course(){const int c=bg_course();return c<9?c:kBgCourses[C.level][0];}
bool bg_gauntlet_open(){const int L=C.level;for(int k=0;k<bg_count(L);k++)if(kBgCourses[L][k]!=kBgGauntlet&&!(C.qual>>k&1))return false;return true;}
int bg_course(){return kBgCourses[C.level][std::clamp(bg_pick,0,bg_count(C.level)-1)];}
// Cash as $12,345.
const char*money(int v){static char b[4][24];static int k;char*o=b[k++&3];char t[16];std::snprintf(t,sizeof t,"%d",v<0?-v:v);
    const int n=(int)std::strlen(t);int j=0;if(v<0)o[j++]='-';o[j++]='$';for(int i=0;i<n;i++){o[j++]=t[i];if((n-1-i)%3==0&&i<n-1)o[j++]=',';}o[j]=0;return o;}

// ---- Big Game's own screens (owner, 16 Dec 2026: design B, "the career as a police case file") ----
// The owner: "I do like the designs on B... make sure that like the text aligns with what Jailbreak uses",
// "make sure it's actually clean and that all the graphics and everything look really good quality", "none of the
// text is like too squashed together", "stats that work for these bikes", "the bike pictures are also aligned
// correctly". So: every word is drawn in Jailbreak's own two fonts (the player's disc, /DATA/FE/BTN_FONT.PFN and
// HDR_FONT.PFN), at the window's own resolution; the bike photo is a window onto the game's own picture slot, where
// the Time Trial page turns the real 3D bike, so it is the game's picture, aligned by the game. The page itself
// stays the game's: a small menu driver moves its cursor with the game's own button presses (Rank, Bike, Race),
// so the bike shown, the rank and the race start are all the game's own doing. Layout in a 960 x 720 design space.
struct BgFont{struct G{uint16_t code;uint8_t w,h;uint16_t x,y;uint8_t adv;int8_t ox,oy;};std::vector<G>g;unsigned aw=0,ah=0,cap=9;std::vector<uint8_t>a;
    const G*find(unsigned c)const{for(const auto&x:g)if(x.code==c)return &x;return nullptr;}};
BgFont bg_font[2];   // 0 the buttons' font, 1 the headers'
std::atomic<int> bg_fonts_state{0};   // 0 not tried, 1 loaded, 2 unavailable
void bg_load_font(Disc*d,Entry root,const char*p,BgFont&f){Entry e;if(!find_file(d,root,p,&e))return;unsigned char*b=read_entry(d,e);if(!b)return;
    if(e.size>=1104&&!std::memcmp(b,"FNTP",4)){const unsigned n=le16(b+10),o=le32(b+28);
        if(n<=96&&32+n*11<=e.size&&o<=e.size-16&&b[o]==0x40){const unsigned w=le16(b+o+4),h=le16(b+o+6);
            if(w&&h&&w<=512&&h<=512&&(size_t)w*h/2<=e.size-o-16){f.aw=w;f.ah=h;f.a.resize((size_t)w*h);
                for(size_t i=0;i<f.a.size();i++)f.a[i]=(uint8_t)(((b[o+16+i/2]>>(i%2*4))&15)*17);
                for(unsigned i=0;i<n;i++){const unsigned char*q=b+32+i*11;f.g.push_back({le16(q),q[2],q[3],le16(q+4),le16(q+6),q[8],(int8_t)q[9],(int8_t)q[10]});if(le16(q)=='H')f.cap=q[3];}}}}
    std::free(b);}
std::wstring bg_disc_path(){wchar_t path[32768];if(!GetModuleFileNameW(nullptr,path,32768))return L"";wchar_t*s=wcsrchr(path,L'\\');const bool fw=!s;if(!s)s=wcsrchr(path,L'/');if(!s)return L"";
    wcscpy(s+1,fw?L"../game-disc.bin":L"..\\game-disc.bin");return path;}   // the install's own disc image, beside the runtime folder
void bg_load_backdrop(Disc*d,Entry root);
void bg_load_fonts(){int z=0;if(!bg_fonts_state.compare_exchange_strong(z,2))return;const std::wstring p=bg_disc_path();if(p.empty())return;
    Disc d{};Entry root{};if(open_disc(p.c_str(),&d,&root)){bg_load_font(&d,root,"/DATA/FE/BTN_FONT.PFN",bg_font[0]);bg_load_font(&d,root,"/DATA/FE/HDR_FONT.PFN",bg_font[1]);bg_load_backdrop(&d,root);}
    if(d.fp)std::fclose(d.fp);
    if(!bg_font[0].a.empty()){if(bg_font[1].a.empty())bg_font[1]=bg_font[0];bg_fonts_state=1;psx_mod_counter_add("rr.solo.big_fonts",1);}}
// The game's course names (FESTRING.LOC through course_names.h), read once.
std::string bg_course_name(int course){static std::string names[9];static bool tried[9];if(course==kBgGauntlet)return "The Gauntlet";if(course<0||course>8)return "";
    if(!tried[course]){tried[course]=true;char t[64];if(rr_course_name(bg_disc_path().c_str(),56+course,1,t,sizeof t))names[course]=t;}
    return names[course].empty()?"Course "+std::to_string(course+1):names[course];}

// A window-sized picture, 0xAARRGGBB, straight alpha.
struct Cv{int w=0,h=0;double s=1,ox=0,oy=0,grain=0;std::vector<uint32_t>px;
    double X(double x)const{return ox+x*s;}double Y(double y)const{return oy+y*s;}
    void put(int x,int y,uint32_t c,double a){if(x<0||y<0||x>=w||y>=h)return;a*=((c>>24)&255)/255.0;
        if(grain>0){uint32_t hh=(uint32_t)x*374761393u+(uint32_t)y*668265263u;hh=(hh^(hh>>13))*1274126177u;hh^=hh>>16;   // stamp ink: patchy, never solid
            const uint32_t blot=((uint32_t)(x/3)*2246822519u+(uint32_t)(y/3)*3266489917u)>>27;a*=1-grain*((hh&255)/255.0*0.55+(blot<5?0.45:0));}
        if(a<=0)return;if(a>1)a=1;uint32_t&d=px[(size_t)y*w+x];
        const double da=((d>>24)&255)/255.0,oa=a+da*(1-a);if(oa<=0){d=0;return;}
        auto ch=[&](int sh){return (((c>>sh)&255)*a+((d>>sh)&255)*da*(1-a))/oa;};
        d=(uint32_t)(oa*255+.5)<<24|(uint32_t)(ch(16)+.5)<<16|(uint32_t)(ch(8)+.5)<<8|(uint32_t)(ch(0)+.5);}
    // A rectangle in design units, its edges anti-aliased.
    void rect(double x,double y,double rw,double rh,uint32_t c){const double x0=X(x),y0=Y(y),x1=X(x+rw),y1=Y(y+rh);
        for(int py=std::max(0,(int)std::floor(y0));py<std::min(h,(int)std::ceil(y1));py++){const double cy=std::min(y1,py+1.0)-std::max(y0,(double)py);
            for(int qx=std::max(0,(int)std::floor(x0));qx<std::min(w,(int)std::ceil(x1));qx++){const double cx=std::min(x1,qx+1.0)-std::max(x0,(double)qx);put(qx,py,c,cx*cy);}}}
    // The game's highlight: its copper bar, light on the left to dark on the right (the Time Trial page's lit row).
    void copper(double x,double y,double rw,double rh){const int n=48;for(int i=0;i<n;i++){const double t=i/(n-1.0);
        auto ch=[&](int a,int b){return (uint32_t)(a+(b-a)*t+.5);};rect(x+rw*i/n,y,rw/n+.6,rh,0xFF000000u|ch(193,122)<<16|ch(129,38)<<8|ch(91,16));}}
    void frame(double x,double y,double rw,double rh,double t,uint32_t c){rect(x,y,rw,t,c);rect(x,y+rh-t,rw,t,c);rect(x,y+t,t,rh-2*t,c);rect(x+rw-t,y+t,t,rh-2*t,c);}
    void dashed(double x,double y,double rw,double rh,double t,uint32_t c){const double dsh=6,gap=4;
        for(double k=0;k<rw;k+=dsh+gap){const double l=std::min(dsh,rw-k);rect(x+k,y,l,t,c);rect(x+k,y+rh-t,l,t,c);}
        for(double k=0;k<rh;k+=dsh+gap){const double l=std::min(dsh,rh-k);rect(x,y+k,t,l,c);rect(x+rw-t,y+k,t,l,c);}}
    // Window pixels made see-through: the game's own picture shows there.
    void hole(int x,int y,int hw,int hh){for(int py=std::max(0,y);py<std::min(h,y+hh);py++)for(int qx=std::max(0,x);qx<std::min(w,x+hw);qx++)px[(size_t)py*w+qx]=0;}
    // A rotated outline box (the stamps), centre cx,cy, design units.
    void box_rot(double cx,double cy,double bw,double bh,double t,double deg,uint32_t c){const double r=deg*3.14159265358979/180,cs=std::cos(r),sn=std::sin(r);
        const double ext=(std::fabs(bw*cs)+std::fabs(bh*sn))/2+2,eyt=(std::fabs(bw*sn)+std::fabs(bh*cs))/2+2;
        for(int py=(int)std::floor(Y(cy-eyt));py<=(int)std::ceil(Y(cy+eyt));py++)for(int qx=(int)std::floor(X(cx-ext));qx<=(int)std::ceil(X(cx+ext));qx++){
            const double dx=(qx+.5-X(cx))/s,dy=(py+.5-Y(cy))/s,lx=dx*cs+dy*sn,ly=-dx*sn+dy*cs;
            const double ox2=std::max(std::fabs(lx)-bw/2,std::fabs(ly)-bh/2),in2=std::max(std::fabs(lx)-(bw/2-t),std::fabs(ly)-(bh/2-t));
            const double px1=1/s,cov=std::clamp(.5-ox2/px1,0.0,1.0)*std::clamp(.5+in2/px1,0.0,1.0);put(qx,py,c,cov);}}
    // A picture (0xAARRGGBB), covering the box, centred.
    void image(const uint32_t*p,unsigned iw,unsigned ih,double x,double y,double bw,double bh){if(!p||!iw||!ih)return;
        const double x0=X(x),y0=Y(y),x1=X(x+bw),y1=Y(y+bh),sc=std::max((x1-x0)/iw,(y1-y0)/ih),cx=(iw-(x1-x0)/sc)/2,cy=(ih-(y1-y0)/sc)/2;
        for(int py=std::max(0,(int)y0);py<std::min(h,(int)y1);py++)for(int qx=std::max(0,(int)x0);qx<std::min(w,(int)x1);qx++){
            const double u=std::clamp(cx+(qx+.5-x0)/sc-.5,0.0,iw-1.0),v=std::clamp(cy+(py+.5-y0)/sc-.5,0.0,ih-1.0);const unsigned u0=(unsigned)u,v0=(unsigned)v,u1=std::min(u0+1,iw-1),v1=std::min(v0+1,ih-1);
            const double fu=u-u0,fv=v-v0;uint32_t o=0xFF000000u;for(int sh=0;sh<24;sh+=8){auto at=[&](unsigned a,unsigned b){return (double)((p[(size_t)b*iw+a]>>sh)&255);};
                const double val=(at(u0,v0)*(1-fu)+at(u1,v0)*fu)*(1-fv)+(at(u0,v1)*(1-fu)+at(u1,v1)*fu)*fv;o|=(uint32_t)(val+.5)<<sh;}
            put(qx,py,o,1);}}
};
// The game's letters are drawn for its 512 x 240 picture, whose dots are 0.625 as wide as they are tall on a 4:3 screen;
// at square dots they came out 1.6 times too wide (owner, 18 Dec: "less stretched"). A little wider than the original.
constexpr double kTextWide=0.70;
// Text in the game's font: cap = capital height in design units; spacing = extra letter space (design units).
// align 0 left, 1 centre, 2 right of x; y = the top of the capitals. Returns the width in design units.
double bg_text_width(int f,const std::string&t,double cap,double spacing){const BgFont&F=bg_font[f];if(F.g.empty())return 0;const double k=cap/F.cap;double wd=0;
    for(size_t i=0;i<t.size();i++){const auto*g=F.find((unsigned char)t[i]);if(!g)g=F.find('?');if(g)wd+=g->adv*k*kTextWide+(i+1<t.size()?spacing:0);}return wd;}
double bg_text(Cv&cv,int f,const std::string&t,double x,double y,double cap,uint32_t c,int align=0,double spacing=0,double deg=0){
    const BgFont&F=bg_font[f];if(F.g.empty()||F.a.empty())return 0;const double k=cap/F.cap,wd=bg_text_width(f,t,cap,spacing);
    double pen=align==1?x-wd/2:align==2?x-wd:x;
    const double r=deg*3.14159265358979/180,cs=std::cos(r),sn=std::sin(r),rx=align==1?x:pen,ry=y+cap/2;   // rotation about the line's middle
    const double kp=k*cv.s,sharp=std::max(1.0,kp*1.15);   // enlarged glyphs get edges about a screen pixel wide
    for(size_t i=0;i<t.size();i++){const auto*g=F.find((unsigned char)t[i]);if(!g)g=F.find('?');if(!g)continue;
        if(t[i]!=' '&&g->w&&g->h){const double gx=pen+g->ox*k*kTextWide,gy=y+g->oy*k,gw=g->w*k*kTextWide,gh=g->h*k;
            // bounding box of the (rotated) glyph in pixels
            double bx0=1e9,by0=1e9,bx1=-1e9,by1=-1e9;for(int cnr=0;cnr<4;cnr++){const double lx=gx+(cnr&1?gw:0)-rx,ly=gy+(cnr&2?gh:0)-ry,wx=rx+lx*cs-ly*sn,wy=ry+lx*sn+ly*cs;
                bx0=std::min(bx0,cv.X(wx));bx1=std::max(bx1,cv.X(wx));by0=std::min(by0,cv.Y(wy));by1=std::max(by1,cv.Y(wy));}
            for(int py=(int)std::floor(by0)-1;py<=(int)std::ceil(by1)+1;py++)for(int qx=(int)std::floor(bx0)-1;qx<=(int)std::ceil(bx1)+1;qx++){
                const double dx=(qx+.5-cv.ox)/cv.s-rx,dy=(py+.5-cv.oy)/cv.s-ry,lx=dx*cs+dy*sn+rx,ly=-dx*sn+dy*cs+ry;   // design point before rotation
                const double u=(lx-gx)/(k*kTextWide)-.5,v=(ly-gy)/k-.5;if(u<-1||v<-1||u>g->w||v>g->h)continue;
                auto at=[&](int a,int b)->double{if(a<0||b<0||a>=g->w||b>=g->h)return 0;return F.a[(size_t)(g->y+b)*F.aw+g->x+a];};
                const int u0=(int)std::floor(u),v0=(int)std::floor(v);const double fu=u-u0,fv=v-v0;
                auto cr=[](double t,double*w){const double t2=t*t,t3=t2*t;w[0]=(-t3+2*t2-t)/2;w[1]=(3*t3-5*t2+2)/2;w[2]=(-3*t3+4*t2+t)/2;w[3]=(t3-t2)/2;};
                double wu[4],wv[4];cr(fu,wu);cr(fv,wv);double a=0;
                for(int j=0;j<4;j++){double r=0;for(int i=0;i<4;i++)r+=wu[i]*at(u0-1+i,v0-1+j);a+=wv[j]*r;}a=std::clamp(a/255,0.0,1.0);
                a=std::clamp((a-.5)*sharp+.5,0.0,1.0);if(a>0)cv.put(qx,py,c,a);}}
        pen+=g->adv*k*kTextWide+spacing;}
    return wd;}
// One line made to fit: the capitals shrink (never below 70%) until the words fit wmax.
double bg_text_fit(Cv&cv,int f,const std::string&t,double x,double y,double cap,double wmax,uint32_t c,int align=0,double spacing=0){
    const double w=bg_text_width(f,t,cap,spacing);const double k=w>wmax&&w>0?std::max(0.7,wmax/w):1.0;
    return bg_text(cv,f,t,x,y+cap*(1-k)/2,cap*k,c,align,spacing*k);}
// Words wrapped to a width; returns the lines' count.
int bg_wrap(Cv&cv,int f,const std::string&t,double x,double y,double wmax,double cap,double line,uint32_t c,bool draw=true){
    std::string cur,word;int n=0;auto flush=[&](){if(!cur.empty()){if(draw)bg_text(cv,f,cur,x,y+n*line,cap,c);n++;cur.clear();}};
    for(size_t i=0;i<=t.size();i++){if(i==t.size()||t[i]==' '){if(!word.empty()){const std::string tryl=cur.empty()?word:cur+" "+word;
                if(!cur.empty()&&bg_text_width(f,tryl,cap,0)>wmax){flush();cur=word;}else cur=tryl;word.clear();}}else word+=t[i];}
    flush();return n;}
// The same in a box hmax high: smaller when there are more lines than it holds.
void bg_wrap_box(Cv&cv,int f,const std::string&t,double x,double y,double wmax,double hmax,double cap,double line,uint32_t c){
    double k=1;while(k>0.72&&bg_wrap(cv,f,t,x,y,wmax,cap*k,line*k,c,false)*line*k-(line-cap)*k>hmax)k-=0.07;
    bg_wrap(cv,f,t,x,y,wmax,cap*k,line*k,c);}

// The screens' state: set by the game thread, drawn by the render thread from a copy.
enum BgScreen{BG_OFF=0,BG_CAREER=1,BG_SHOP=2,BG_RECORD=3,BG_FINALE=4,BG_INTRO=5,BG_GEAR=6};
struct BgView{int hold=0,hit=0,gear=0,nitros=0,spent_gear=0;unsigned arms=0;uint32_t charge=0;bool gauntlet_open;int photo=0,shown_bike=-1,ask=0,races=0,wins=0,podiums=0,kos=0,earned=0,fines=0,repairs=0,bikes=0,spent=0;char name[12]={};int screen=BG_OFF,cash=0,level=0,bike=-1,wrecks=0,busts=0,pick=0,focus=0,sel=0,weapon=9;unsigned qual=0;bool won=false,armed=false;int best[10]={};char msg[320]={};
    bool operator==(const BgView&o)const{return std::memcmp(this,&o,sizeof o)==0;}};
std::mutex bg_view_lock;BgView bg_shown;
int bg_screen=BG_OFF,bg_focus=0,bg_sel=0;
int bg_photo_ok=0;   // the game's page under ours shows the bike, not its stopwatch (owner, 21 Dec)
int bg_ask=0;   // "Start over?" (owner, 21 Dec: "an option to reset a big game run"): 0 not asked, 1 No lit, 2 Yes lit
constexpr int kBgRows=7,kBgRowY=88,kBgRowP=36,kBgRowH=32;constexpr double kBgYes=150,kBgNo=76,kBgAskW=66;   // the page's menu; Yes / No from its right edge
// The shop's order: by price.
std::array<int,12> bg_order(){std::array<int,12>o;for(int i=0;i<12;i++)o[i]=i;std::sort(o.begin(),o.end(),[](int a,int b){return kBgBikes[a].price<kBgBikes[b].price;});return o;}
void bg_publish(){BgView v;std::memset(&v,0,sizeof v);v.gauntlet_open=C.level==kBgLevels-1&&bg_gauntlet_open();v.screen=bg_screen;v.ask=bg_ask;v.photo=bg_photo_ok;v.shown_bike=bg_screen==BG_SHOP?bg_order()[std::clamp(bg_sel,0,11)]:C.bike;v.cash=C.cash;v.level=C.level;v.bike=C.bike;v.wrecks=C.wrecks;v.busts=C.busts;v.pick=bg_pick;v.focus=bg_focus;v.sel=bg_sel;
    v.qual=C.qual;v.won=C.won;v.weapon=C.weapon;v.armed=C.armed;
    v.gear=bg_gear;
    // The game swings a cattle prod, a taser or a mace only with Up held (0x800C2468, 0x800C2414): with the second attack, the
    // mace with the first. Their buttons are the ones of the player's own set-up (0x800526A4, 15 words each: 13, 10 and 9).
    {const int w=kBgGear[std::clamp(bg_gear,0,9)],set=byte_at(0x800D81E0);const uint32_t t=0x800526A4u+60u*(uint32_t)(set<5?set:0);
        if(w>=6&&w<=8&&word(t+52)<19){v.hold=0x100+(int)word(t+52);v.hit=0x100+(int)word(t+(w==8?36:40));}}
    v.arms=bg_arms();v.charge=C.charge;v.nitros=C.nitros;v.spent_gear=C.gear;
    v.races=C.races;v.wins=C.wins;v.podiums=C.podiums;v.kos=C.kos;v.earned=C.earned;v.fines=C.fines;v.repairs=C.repairs;v.bikes=C.bikes;v.spent=C.spent;
    std::snprintf(v.name,sizeof v.name,"%s",rrpc::rider_options().name[0][0]?rrpc::rider_options().name[0]:"Player 1");for(int i=0;i<10;i++)v.best[i]=bg_best[i];std::snprintf(v.msg,sizeof v.msg,"%s",bg_msg);std::lock_guard<std::mutex>g(bg_view_lock);bg_shown=v;}

const char*kBgRankName[3]={"Grunt","Lieutenant","Captain"};
// The game's own menu palette (owner, 16 Dec: "it has to follow the same theme"): white and yellow words on blue.
constexpr uint32_t K_DESK=0xFF0D1838,K_FOLDER=0xFFD8BF86,K_TAB=0xFFCFB377,K_PAPER=0xFFFFFFFF,K_INK=0xFFF2F4FA,K_MUTED=0xFFA9B8DE,K_RED=0xFFFF7A5C,
    K_HI=0xFF2C5AC0,K_RULE=0xFF3B5BA8,K_NEWS=0xFFECE6D6,K_HINT=0xFFD7A6F0,K_BROWN=0xFFF4D23C,K_SHADOW=0xFF0A1229,K_WHITE=0xFFFFFFFF,K_BARBG=0xFF0E2458,
    K_EDGE=0xFF86A6E8,K_YEL=0xFFF4D23C,K_SILVER=0xFFC9CED8;
// The game's picture slot in window pixels (exactly as native_ui.cpp rr_ui_preview places it).
extern "C" int rr_ui_aspect(void);
void bg_slot(int ww,int wh,int&x,int&y,int&dw,int&dh){const int asp=rr_ui_aspect();const double ratio=asp==2?21.0/9:asp==1?16.0/9:4.0/3;
    int vw=ww,vh=(int)(ww/ratio);if(vh>wh){vh=wh;vw=(int)(wh*ratio);}const int ox=(ww-vw)/2,oy=(wh-vh)/2;
    x=ox+vw*230/512;y=oy+vh*111/240;dw=vw*256/512;dh=vh*112/240;if(asp!=0){const int nw=(int)(dw*(asp==2?4.0/7.0:0.75));x+=(dw-nw)/2;dw=nw;}}
// The photo: a white print around the game's picture, a strip of tape, the caption; the picture itself see-through.
std::string bg_photo_wait;   // set while drawing: the bike whose picture is on its way
bool bg_no_photo=false;   // set while drawing: no bike to show (the game's page still turns its own stand-in)
void bg_bar(Cv&cv,double x,double y,double w,double h);
bool bg_game_bar(Cv&cv,double x,double y,double w,double h,bool lit);
void bg_lit(Cv&cv,double x,double y,double w,double h){if(bg_game_bar(cv,x,y,w,h,true))return;cv.rect(x,y,w,h,0xFFF0C9A0);cv.rect(x+3,y+3,w-6,h-6,0xFF3A1606);cv.copper(x+4,y+4,w-8,h-8);}   // the lit box: the copper, framed as the others
constexpr double kPhotoDown=16;   // design units: the photo sits this far under the game's slot (owner: room under the bike panel)
void bg_photo(Cv&cv,int ww,int wh,const std::string&caption){int sx,sy,sw,sh;bg_slot(ww,wh,sx,sy,sw,sh);
    const double x=(sx-cv.ox)/cv.s,y=(sy-cv.oy)/cv.s+kPhotoDown,w=sw/cv.s,h=sh/cv.s;
    // An even white border; the bike's name on the strip of tape holding it (keeps the photo clear of the bottom edge).
    cv.rect(x-5,y-5,w+10,h+10,K_EDGE);cv.rect(x-1,y-1,w+2,h+2,0xFF000000);
    cv.rect(x,y,w,h,0xFF10131C);   // under the photo (the game's picture is copied over it each present)
    if(bg_no_photo){cv.rect(x,y,w,h,0xFF2A2F3A);bg_text(cv,1,"NO BIKE YET",x+w/2,y+h/2-22,18,0xFF8C93A3,1,1.5);bg_text(cv,0,"Buy one in the Bike Shop",x+w/2,y+h/2+8,12,0xFF8C93A3,1);}
    else if(!bg_photo_wait.empty())bg_text_fit(cv,1,bg_photo_wait,x+w/2-bg_text_width(1,bg_photo_wait.c_str(),18,0)/2,y+h/2-9,18,w,0xFF8C93A3);
    (void)caption;   // no tag above the photo: each page names the bike already (owner, 16 Dec: it was jammed against the buttons)
}
// The layout follows the window: 720 design units tall, as wide as the window (960 at 4:3, 1280 at 16:9,
// 1680 at 21:9). The right-hand column lines up with the game's picture slot wherever the game puts it
// (4:3 or widescreen); the paper on the left takes the room beside it, never wider than reads well.
// A rubber stamp: thick outer ring, thin inner ring, bold letters, patchy ink, a little tilt.
void bg_stamp(Cv&cv,const char*word,double cx,double cy,double cap,double deg,uint32_t ink=0xE6B3261E){
    (void)deg;(void)ink;const double tw=bg_text_width(1,word,cap,cap*0.12),bw=tw+cap*1.4,bh=cap*1.9;   // now a yellow tag, as the menus' words
    cv.frame(cx-bw/2,cy-bh/2,bw,bh,std::max(1.0,cap*0.14),0xFFF4D23Cu);bg_text(cv,1,word,cx,cy-cap/2,cap,0xFFF4D23Cu,1,cap*0.12);}
struct BgLayout{double W=960,RX=431,RW=480,P=58,PW=352;} bgl;
// The game's menu backdrop: /DATA/FE/BGRND2.STR on the owner's disc, four 256x128 MDEC stills (2 x 2), read with
// the fonts and decoded once; stretched over the window as the game's own menus are.
std::vector<uint32_t> bg_back;int bg_back_w=0,bg_back_h=0;
extern "C" int rr_mdec_decode(const unsigned char*data,size_t size,unsigned*w,unsigned*h,uint32_t**pixels);
void bg_load_backdrop(Disc*d,Entry root){Entry e;if(!find_file(d,root,"/DATA/FE/BGRND2.STR",&e))return;unsigned char*b=read_entry(d,e);if(!b)return;
    std::vector<std::vector<uint32_t>>tiles;unsigned tw=0,th=0;size_t i=0;
    while(i+16<=e.size&&!std::memcmp(b+i,"MDEC",4)&&tiles.size()<4){const size_t sz=(size_t)b[i+4]<<24|(size_t)b[i+5]<<16|(size_t)b[i+6]<<8|b[i+7];if(sz<16||i+sz>e.size)break;
        unsigned w=0,h=0;uint32_t*px=nullptr;if(rr_mdec_decode(b+i,sz,&w,&h,&px)&&px){if(tiles.empty()){tw=w;th=h;}if(w==tw&&h==th)tiles.emplace_back(px,px+(size_t)w*h);std::free(px);}i+=sz;}
    std::free(b);
    if(tiles.size()==4&&tw&&th){bg_back_w=(int)tw*2;bg_back_h=(int)th*2;bg_back.assign((size_t)bg_back_w*bg_back_h,0);
        for(int t=0;t<4;t++)for(unsigned y=0;y<th;y++)for(unsigned x=0;x<tw;x++)bg_back[(size_t)((t/2)*th+y)*bg_back_w+(t%2)*tw+x]=tiles[t][(size_t)y*tw+x]|0xFF000000u;
        while(bg_back_h>16){const uint32_t*r=&bg_back[(size_t)(bg_back_h-1)*bg_back_w];int lit=0;for(int x=0;x<bg_back_w;x++)lit+=((r[x]&255)>40);
            if(lit>bg_back_w/4)break;bg_back_h--;}   // the game shows 240 of its 256 rows: drop the blank ones under them
        psx_mod_counter_add("rr.solo.big_backdrop",1);}}
void bg_backdrop(Cv&cv){
    if(bg_back.empty()){for(int y=0;y<cv.h;y++){const double u=(double)y/std::max(1,cv.h-1);const uint32_t c=0xFF000000u|(uint32_t)(30-22*u)<<16|(uint32_t)(64-44*u)<<8|(uint32_t)(150-100*u);std::fill_n(&cv.px[(size_t)y*cv.w],cv.w,c);}return;}
    for(int y=0;y<cv.h;y++){const double fy=std::clamp((y+0.5)*bg_back_h/cv.h-0.5,0.0,bg_back_h-1.001);const int iy=(int)fy;const double ty=fy-iy;uint32_t*d=&cv.px[(size_t)y*cv.w];
        for(int x=0;x<cv.w;x++){const double fx=std::clamp((x+0.5)*bg_back_w/cv.w-0.5,0.0,bg_back_w-1.001);const int ix=(int)fx;const double tx=fx-ix;
            const uint32_t*q=&bg_back[(size_t)iy*bg_back_w+ix];uint32_t o=0xFF000000u;
            for(int sh=0;sh<24;sh+=8){const double v=(((q[0]>>sh)&255)*(1-tx)+((q[1]>>sh)&255)*tx)*(1-ty)+(((q[bg_back_w]>>sh)&255)*(1-tx)+((q[bg_back_w+1]>>sh)&255)*tx)*ty;o|=(uint32_t)v<<sh;}
            d[x]=o;}}}
// A panel, as the menus' picture box: the backdrop darkened behind a light-blue edge.
void bg_panel(Cv&cv,double x,double y,double w,double h){
    const int x0=std::max(0,(int)cv.X(x)),x1=std::min(cv.w,(int)cv.X(x+w)),y0=std::max(0,(int)cv.Y(y)),y1=std::min(cv.h,(int)cv.Y(y+h));
    const double cx=(x0+x1)/2.0,cy=(y0+y1)/2.0,hx=std::max(1.0,(x1-x0)/2.0),hy=std::max(1.0,(y1-y0)/2.0);
    for(int py=y0;py<y1;py++)for(int px=x0;px<x1;px++){uint32_t&c=cv.px[(size_t)py*cv.w+px];
        const double ex=std::abs(px-cx)/hx,ey=std::abs(py-cy)/hy,rim=std::max(0.0,std::max(ex,ey)-0.8)*2.2;   // darker toward the edge
        const uint32_t hsh=((uint32_t)(px*7+(int)cv.ox)*73856093u)^((uint32_t)py*19349663u);const double grain=((hsh>>11)%21)-10.0;   // fixed grain, no flicker
        const double f=0.375*(1-0.45*rim);auto ch=[&](int sh,double add){return (uint32_t)std::clamp((((c>>sh)&255)*f+add+grain*0.6),0.0,255.0)<<sh;};
        c=0xFF000000u|ch(16,0)|ch(8,0)|ch(0,12);}
    // A worn edge: the light-blue frame with chips knocked out of it, the same every frame.
    auto worn=[&](double ax,double ay,double len,bool horiz){double p=0;uint32_t st=(uint32_t)(ax*131+ay*977+len);
        while(p<len){st=st*1103515245u+12345u;const double run=10+(st>>16)%60;st=st*1103515245u+12345u;const double gap=(st>>16)%5==0?2+(st>>20)%5:0;
            const double e=std::min(len,p+run);if(horiz)cv.rect(ax+p,ay,e-p,2,K_EDGE);else cv.rect(ax,ay+p,2,e-p,K_EDGE);p=e+gap;}};
    worn(x,y,w,true);worn(x,y+h-2,w,true);worn(x,y,h,false);worn(x+w-2,y,h,false);
    // Rivets at the corners: a dark socket, a silver head, a highlight.
    for(int i=0;i<4;i++){const double rx=i%2?x+w-11:x+11,ry=i/2?y+h-11:y+11;
        for(int dy=-4;dy<=4;dy++){const double half=std::sqrt(std::max(0.0,16.0-dy*dy));cv.rect(rx-half-0.5,ry+dy-0.5,2*half+1,1,0xFF0A1028);}
        for(int dy=-3;dy<=3;dy++){const double half=std::sqrt(std::max(0.0,9.0-dy*dy));const uint32_t g=(uint32_t)(200-dy*18);cv.rect(rx-half,ry+dy,2*half,1,0xFF000000u|g<<16|g<<8|std::min(255u,g+20));}
        cv.rect(rx-1.5,ry-2,1.5,1.5,0xFFFFFFFF);}}
// A menu bar, as the game's buttons: light edge, blue bevel bands.
// The game's own menu bars (owner, 17 Dec: "make sure that the buttons look like the main menu ones ... stretch them,
// but make sure that they look right"): /DATA/FE/FEMISC.PSH BTNN / BTNH (owner_assets RR_ART_BAR / _BAR_LIT, 160x15
// plus a shade column), as showroom.cpp draws them: the outer frame and the inner bevel kept as lines one game pixel
// thick at this scale, only the textured fill stretched, the game's drop shadow under it. Cached by size.
void bg_blit(std::vector<uint32_t>&d,int dw,const RrArt*a,int sx,int sy,int sw,int sh,int X,int Y,int W,int H){
    const int dh=(int)(d.size()/dw);if(W<=0||H<=0)return;
    for(int y=std::max(0,Y);y<std::min(dh,Y+H);y++){const double v=std::clamp(sy+(y-Y+.5)*sh/H-.5,(double)sy,sy+sh-1.0);const int v0=(int)v,v1=std::min(v0+1,sy+sh-1);const double fv=v-v0;
        for(int x=std::max(0,X);x<std::min(dw,X+W);x++){const double u=std::clamp(sx+(x-X+.5)*sw/W-.5,(double)sx,sx+sw-1.0);const int u0=(int)u,u1=std::min(u0+1,sx+sw-1);const double fu=u-u0;
            const uint32_t*p=a->pixels;const uint32_t c00=p[(size_t)v0*a->w+u0],c01=p[(size_t)v0*a->w+u1],c10=p[(size_t)v1*a->w+u0],c11=p[(size_t)v1*a->w+u1];uint32_t o=0xff000000u;
            for(int k=0;k<24;k+=8){const double t=(c00>>k&255)*(1-fu)+(c01>>k&255)*fu,b=(c10>>k&255)*(1-fu)+(c11>>k&255)*fu;o|=(uint32_t)std::lround(t*(1-fv)+b*fv)<<k;}
            d[(size_t)y*dw+x]=o;}}}
bool bg_game_bar(Cv&cv,double x,double y,double w,double h,bool lit){
    const RrArt*a=rr_art_get(lit?RR_ART_BAR_LIT:RR_ART_BAR);if(!a||!a->pixels||a->w<164||a->h<16)return false;
    const int X=(int)std::lround(cv.X(x)),Y=(int)std::lround(cv.Y(y)),W=(int)std::lround(w*cv.s),H=(int)std::lround(h*cv.s);if(W<12||H<8)return false;
    const int o=std::max(1,(int)std::lround(cv.s*2.2)),i=o,e=o+i,sh=std::max(2,(int)std::lround(cv.s*5));
    struct C{int w=0,h=0,o=0;bool lit=false;std::vector<uint32_t>px;};static C cache[10];static int next;C*hit=nullptr;
    for(auto&c:cache)if(c.w==W&&c.h==H&&c.o==o&&c.lit==lit&&!c.px.empty())hit=&c;
    if(!hit){C&c=cache[next++%10];c.w=W;c.h=H;c.o=o;c.lit=lit;auto&b=c.px;b.assign((size_t)W*H,0xff000000u);
        bg_blit(b,W,a,2,2,156,11,e,e,W-2*e,H-2*e);
        bg_blit(b,W,a,1,1,158,1,o,o,W-2*o,i);bg_blit(b,W,a,1,13,158,1,o,H-o-i,W-2*o,i);bg_blit(b,W,a,1,1,1,13,o,o,i,H-2*o);bg_blit(b,W,a,158,1,1,13,W-o-i,o,i,H-2*o);
        bg_blit(b,W,a,0,0,160,1,0,0,W,o);bg_blit(b,W,a,0,14,160,1,0,H-o,W,o);bg_blit(b,W,a,0,0,1,15,0,0,o,H);bg_blit(b,W,a,159,0,1,15,W-o,0,o,H);hit=&c;}
    const uint32_t shade=0xff000000u|a->pixels[(size_t)15*a->w+160];
    for(int py=Y+sh;py<Y+H+sh;py++)for(int px=X+sh;px<X+W+sh;px++)if(px>=X+W||py>=Y+H)cv.put(px,py,shade,0.55);
    for(int py=std::max(0,Y);py<std::min(cv.h,Y+H);py++)for(int px=std::max(0,X);px<std::min(cv.w,X+W);px++)cv.px[(size_t)py*cv.w+px]=hit->px[(size_t)(py-Y)*W+(px-X)];
    return true;}
void bg_bar(Cv&cv,double x,double y,double w,double h){if(bg_game_bar(cv,x,y,w,h,false))return;cv.rect(x,y,w,h,K_EDGE);cv.rect(x+3,y+3,w-6,h-6,0xFF081436);x+=1;y+=1;w-=2;h-=2;
    const int n=24;const double bh=(h-5)/n;   // one smooth fade, light at the top, as the game's buttons (owner: the banded fill read as a texture)
    for(int b=0;b<n;b++){const double t=b/(n-1.0);cv.rect(x+3,y+3+b*bh,w-6,bh+0.6,0xFF000000u|(uint32_t)(48-18*t)<<16|(uint32_t)(94-36*t)<<8|(uint32_t)(200-72*t));}}
// The page's header, as "MAIN MENU:": silver header font with a drop shadow.
}   // namespace
namespace rrpc{
// The game's own menu move sound, for rows the game does not move itself (owner, 16 Dec: "it actually makes a sound
// when you move"). The menus key it from the frontend's bank in sound RAM at 0x1010 with pitch 0x78D, volume 0x1BEE,
// ADSR 0x80FF / 0x1FC0 (read from the game's own writes); here the same sample, copied out of sound RAM when it
// changes, on a private voice (slot 1, bank 13: never one of the game's 24 channels; slot 0 / banks 14-31 are the
// voice previews and taunt lines). Frontend only; nothing when the sample is not there.
void menu_move_sound(){
    if(!frontend())return;
    const uint8_t*ram=spu_get_ram();if(!ram)return;
    constexpr uint32_t at=0x1010,most=0x4000;uint32_t n=0;
    while(n<most&&!(ram[at+n+1]&1))n+=16;if(n>=most)return;n+=16;
    bool blank=true;for(uint32_t i=0;i<n&&blank;i++)if(ram[at+i]&&((i&15)>1))blank=false;if(blank)return;
    static std::vector<uint8_t> bank;static uint32_t have=0;uint32_t h=2166136261u;for(uint32_t i=0;i<n;i++)h=(h^ram[at+i])*16777619u;
    if(h!=have){bank.assign(16,0);bank.insert(bank.end(),ram+at,ram+at+n);if(!spu_register_sample_bank(13,bank.data(),(uint32_t)bank.size()))return;have=h;}
    const uint16_t regs[8]={0x1BEE,0x1BEE,0x78D,16>>3,0x80FF,0x1FC0,0,16>>3};
    spu_private_voice_stop(2u);if(spu_private_voice_play(1,13,regs,0))psx_mod_counter_add("rr.solo.menu_sound",1);
}
}
namespace {
// The hint line: each button as the icon of Player 1's last-used device (Xbox, PlayStation or the key), then a plain
// word, right-aligned at xr (owner, 16 Dec: "the icons for whatever you've got plugged in"). button: the game's list
// (5 Circle, 7 Cross), -1 left/right, -2 up/down; a word in place of the icon until the pads are set up.
extern "C" int rr_prompt_icon(int button,uint32_t*out,int w,int h);
extern "C" unsigned rr_prompt_serial(void);
struct BgHint{int button;const char*word,*fallback;};
// A line in the middle of xc: each item's button as it is in a race (0: none), then its word.
void bg_keys(Cv&cv,double xc,double y,double cap,double wmax,uint32_t c,std::initializer_list<BgHint> items){
    const int hp=std::max(8,(int)std::lround(cap*1.7*cv.s)),wp=hp*5;struct Part{std::vector<uint32_t> px;int iw=0;double w=0;};std::vector<Part> ps;double all=0;const double gap=5;
    for(const BgHint&b:items){Part p;if(b.button){p.px.resize((size_t)wp*hp);p.iw=std::max(0,rr_prompt_icon(b.button,p.px.data(),wp,hp));}
        p.w=(p.iw?p.iw/cv.s+gap:0)+(*b.word?bg_text_width(0,b.word,cap,0)+gap:0);all+=p.w;ps.push_back(std::move(p));}
    double x=xc-(all-gap)/2;if(all>wmax)x=xc-wmax/2;size_t i=0;
    for(const BgHint&b:items){const Part&p=ps[i++];double at=x;
        if(p.iw){const int px0=(int)cv.X(at),py0=(int)cv.Y(y+cap/2)-hp/2;
            for(int r=0;r<hp;r++)for(int q=0;q<p.iw;q++){const int px=px0+q,py=py0+r;if(px<0||py<0||px>=cv.w||py>=cv.h)continue;const uint32_t s2=p.px[(size_t)r*wp+q],a=s2>>24;if(!a)continue;
                uint32_t&d=cv.px[(size_t)py*cv.w+px];uint32_t o=0xFF000000u;for(int sh=0;sh<24;sh+=8)o|=(uint32_t)std::min(255u,((s2>>sh)&255)+((d>>sh)&255)*(255-a)/255)<<sh;d=o;}
            at+=p.iw/cv.s+gap;}
        if(*b.word)bg_text(cv,0,b.word,at,y,cap,c);x+=p.w;}}
void bg_hint(Cv&cv,double xr,double y,std::initializer_list<BgHint> items){
    const int hp=std::max(8,(int)std::lround(17*cv.s)),wp=hp*4;std::vector<uint32_t> icon((size_t)wp*hp);double x=xr;
    std::vector<BgHint> v(items);
    for(int i=(int)v.size()-1;i>=0;i--){const BgHint&b=v[i];
        const double tw=bg_text_width(0,b.word,10,0.5);x-=tw;bg_text(cv,0,b.word,x,y,10,K_HINT,0,0.5);
        const int iw=rr_prompt_icon(b.button,icon.data(),wp,hp);
        if(iw<=0){const double fw=bg_text_width(0,b.fallback,10,0.5)+6;x-=fw;bg_text(cv,0,b.fallback,x,y,10,K_HINT,0,0.5);}
        else{x-=iw/cv.s+6;const int px0=(int)cv.X(x),py0=(int)cv.Y(y+5)-hp/2;
            for(int r=0;r<hp;r++){const int py=py0+r;if(py<0||py>=cv.h)continue;
                for(int c=0;c<iw;c++){const int px=px0+c;if(px<0||px>=cv.w)continue;const uint32_t s2=icon[(size_t)r*wp+c],a=s2>>24;if(!a)continue;
                    uint32_t&d=cv.px[(size_t)py*cv.w+px];uint32_t o=0xFF000000u;
                    for(int sh=0;sh<24;sh+=8)o|=(uint32_t)std::min(255u,((s2>>sh)&255)+((d>>sh)&255)*(255-a)/255)<<sh;d=o;}}}
        x-=22;}}
// The page's header in the HD title font, as the menus' "MAIN MENU:" with the HD font on (owner, 16 Dec): native_ui.cpp
// rr_banner_build sets the words (Roboto Flex Black, blue-grey fade, soft shadow) in a 336x32 banner; it measures the
// lettering's rows and span from a picture, so it is handed a plain box: rows 5-27, as wide as the words want.
extern "C" int rr_banner_build(const uint16_t*vram,int x,int y,int w,int h,const char*text,uint8_t*out,int S);
void bg_header(Cv&cv,const char*t,double x,double y,double cap){
    constexpr int BW=336,BH=32,S=4;
    struct H{std::string t;std::vector<uint8_t> px;bool ok=false;};static H hs[4];static int next=0;H*h=nullptr;
    for(auto&q:hs)if(q.t==t&&q.ok)h=&q;
    if(!h){H&q=hs[next++%4];q.t=t;q.px.assign((size_t)BW*S*BH*S*4,0);std::vector<uint16_t> box((size_t)1024*BH,0);
        auto build=[&](int right){std::fill(box.begin(),box.end(),0);for(int r=5;r<27;r++)for(int c=4;c<right;c++)box[(size_t)r*1024+c]=31;
            std::fill(q.px.begin(),q.px.end(),0);return rr_banner_build(box.data(),0,0,BW,BH,t,q.px.data(),S)!=0;};
        if(build(BW-4)){   // full width gives the widest letters (1.25 x); measure them, then ask for a natural width
            int lit=0;for(int c=BW*S-1;c>=0&&!lit;c--)for(int r=0;r<BH*S;r++)if(q.px[((size_t)r*BW*S+c)*4+3]>200){lit=c/S;break;}
            const int want=4+(int)((lit-4)*1.05/1.25);q.ok=want>12&&build(std::min(BW-4,want));}
        if(q.ok)h=&q;}
    if(!h){bg_text(cv,1,t,x+cap*0.08,y+cap*0.08,cap,0xFF0A1636u,0,1.0);bg_text(cv,1,t,x,y,cap,K_SILVER,0,1.0);return;}
    const double k=1.95,top=6;   // design units per banner texel (the game's own is 3); clear of the panels at 88
    const int W=BW*S,Hh=BH*S;
    const int x0=std::max(0,(int)cv.X(x-4*k)),x1=std::min(cv.w,(int)cv.X(x-4*k+BW*k)),y0=std::max(0,(int)cv.Y(top)),y1=std::min(cv.h,(int)cv.Y(top+BH*k));
    for(int py=y0;py<y1;py++){const double fy=std::clamp(((py+0.5-cv.oy)/cv.s-top)/k*S-0.5,0.0,Hh-1.001);const int iy=(int)fy;const double ty=fy-iy;
        for(int px=x0;px<x1;px++){const double fx=std::clamp(((px+0.5-cv.ox)/cv.s-(x-4*k))/k*S-0.5,0.0,W-1.001);const int ix=(int)fx;const double tx=fx-ix;
            const uint8_t*q=&h->px[((size_t)iy*W+ix)*4];const size_t rs=(size_t)W*4;const double wq[4]={(1-tx)*(1-ty),tx*(1-ty),(1-tx)*ty,tx*ty};const uint8_t*c4[4]={q,q+4,q+rs,q+rs+4};
            double a=0,c[3]={0,0,0};for(int i=0;i<4;i++){a+=wq[i]*c4[i][3];for(int j=0;j<3;j++)c[j]+=wq[i]*c4[i][j];}   // premultiplied
            if(a<1)continue;a/=255;uint32_t&d=cv.px[(size_t)py*cv.w+px];
            d=0xFF000000u|(uint32_t)std::min(255.0,((d>>16)&255)*(1-a)+c[0])<<16|(uint32_t)std::min(255.0,((d>>8)&255)*(1-a)+c[1])<<8|(uint32_t)std::min(255.0,(d&255)*(1-a)+c[2]);}}}
void bg_layout(const Cv&cv,int ww,int wh){int sx,sy,sw,sh;bg_slot(ww,wh,sx,sy,sw,sh);
    bgl.W=(ww-2*cv.ox)/cv.s;bgl.RX=(sx-cv.ox)/cv.s;bgl.RW=sw/cv.s;
    const double avail=bgl.RX-21-58;bgl.PW=std::clamp(avail,300.0,520.0);bgl.P=58+std::max(0.0,(avail-bgl.PW)/2);}
void bg_draw_career(Cv&cv,const BgView&v,int ww,int wh){
    const int L=std::clamp(v.level,0,kBgLevels-1),n=bg_count(L);const bool must=L>=kBgMustWin;
    const double W=bgl.W,RX=bgl.RX,RW=bgl.RW,P=bgl.P,PW=bgl.PW,PR=P+PW;
    bg_backdrop(cv);bg_header(cv,"BIG GAME:",P,24,40);
    bg_hint(cv,RX+RW,40,{{7,"Select","Cross:"},{5,"Back","Circle:"}});
    // The rap sheet
    bg_panel(cv,P,88,PW,602);
    bg_text(cv,1,"RAP SHEET",P+22,110,24,K_YEL,0,1);
    const char*lab[5]={"LEVEL","RANK","CASH","PRIORS","RIDES"};char val[5][64];
    std::snprintf(val[0],64,"%d of %d%s",L+1,kBgLevels,must?", must win":"");std::snprintf(val[1],64,"%s",kBgRankName[std::min(L,2)]);std::snprintf(val[2],64,"%s",money(v.cash));
    std::snprintf(val[3],64,"%d bust%s, %d wreck%s",v.busts,v.busts==1?"":"s",v.wrecks,v.wrecks==1?"":"s");std::snprintf(val[4],64,"%s",v.bike>=0?kBgBikes[v.bike].name:"Nothing yet");
    for(int i=0;i<5;i++){bg_text(cv,0,lab[i],P+22,154+i*32,10,K_MUTED,0,1);bg_text_fit(cv,0,val[i],P+118,152+i*32,13,PW-140,K_INK);}
    cv.rect(P+22,320,PW-44,2,K_INK);
    bg_text(cv,0,"COURSES",P+22,334,12,K_INK,0,1.5);   // plain words (owner, 16 Dec)bg_text(cv,0,must?"Only a win counts here.":"A top three finish qualifies.",P+22,354,10,K_MUTED);
    const double rh=bg_row_h(n);const bool tight=rh<30;   // four rows (level 4, with the Gauntlet) sit closer; nine closer still
    for(int i=0;i<n;i++){const double ry=kBgCourseY+i*rh,mid=ry+(rh-2)/2;const bool sel=i==v.pick,q=(v.qual>>i&1)!=0;
        if(sel)bg_lit(cv,P+12,ry,PW-22,rh-2);cv.rect(P+22,ry+rh-2,PW-44,1,K_RULE);
        const double ss=tight?9:12,qw=bg_text_width(1,"QUALIFIED",ss,1.44)+ss*2.1;   // the stamp's width (bg_stamp)
        bg_text_fit(cv,0,bg_course_name(kBgCourses[L][i]),P+24,mid-(tight?6:6.5),tight?12:13,q?PW-qw-60:PW*0.54,K_INK);
        char r[40];if(v.best[i])std::snprintf(r,sizeof r,"Best: %s",ordinal(v.best[i]));else std::snprintf(r,sizeof r,"Not raced yet");
        if(q)bg_stamp(cv,"QUALIFIED",PR-24-qw/2,mid,ss,tight?0:i%2?3:-4);   // in place of the sightings note
        else bg_text(cv,0,r,PR-22,mid-(tight?5:5.5),tight?10:11,sel?K_INK:K_MUTED,2);}
    double note_end;if(tight){bg_text(cv,0,"Top three on every course moves you up.",PR-22,337,10,K_MUTED,2);note_end=kBgCourseY+n*rh;}else{const double ny=kBgCourseY+n*rh+11;note_end=ny+20*bg_wrap(cv,0,must?(v.gauntlet_open?"Win the Gauntlet in under 2:50.":"Win all three to face the Gauntlet."):"Qualify on all six to move up a level.",P+22,ny,PW-52,11,20,K_MUTED);}
    if(v.msg[0]){const double ly=std::max(586.0,note_end+24);   // under the note and the costs line
        cv.rect(P+22,ly,PW-44,1,K_RULE);bg_text(cv,0,"LATEST",P+22,ly+12,10,K_RED,0,1.5);bg_wrap_box(cv,0,v.msg,P+22,ly+27,PW-52,682-(ly+27),12,18,K_INK);}
    // The menu, in line with the photo
    const char*items[kBgRows]={"RACE","STARTING WEAPON","CAREER RECORD","BIKE SHOP","WEAPON SHOP","SAVE AND LEAVE",v.ask?"START OVER?":"START OVER"};
    for(int i=0;i<kBgRows;i++){const double by=kBgRowY+i*kBgRowP;const bool f=i==v.focus;if(f)bg_lit(cv,RX,by,RW,kBgRowH);else bg_bar(cv,RX,by,RW,kBgRowH);
        if(i==1&&RW<440)items[1]="WEAPON";   // a narrow column
        bg_text(cv,1,items[i],RX+20,by+8,16,f?K_WHITE:K_YEL,0,1);const double room=RW-18-20-bg_text_width(1,items[i],16,1)-8;   // for the words on its right
        if(i==6&&v.ask)for(int k=0;k<2;k++){const bool on=v.ask==(k?1:2);const double ax=RX+RW-(k?kBgNo:kBgYes);
            if(on)cv.rect(ax,by+4,kBgAskW,kBgRowH-8,K_WHITE);bg_text(cv,1,k?"NO":"YES",ax+kBgAskW/2,by+9,14,on?0xFF0D1838u:K_WHITE,1,1);}
        else if(i==6)bg_text(cv,0,"Wipes this run",RX+RW-18,by+11,10,f?K_WHITE:K_MUTED,2);
        if(i==4){char t[64];const int n=__builtin_popcount(v.arms),nit=v.nitros+bg_free_nitros(v.bike);int sup=0;   // nitros: in the next race, the bike's own too
            for(int w=0;w<8;w++)sup+=bg_hits(v.charge,w)>0;
            if(sup)std::snprintf(t,sizeof t,"%d weapon%s (%d super), %d nitro%s",n,n==1?"":"s",sup,nit,nit==1?"":"s");
            else std::snprintf(t,sizeof t,"%d weapon%s, %d nitro%s",n,n==1?"":"s",nit,nit==1?"":"s");
            bg_text_fit(cv,0,t,RX+RW-18,by+3.5,12,room,f?K_WHITE:K_INK,2);if(room>=150)bg_text_fit(cv,0,"Weapons, nitros, supercharging",RX+RW-18,by+19,9.5,room,f?K_WHITE:K_MUTED,2);}
        if(i==1){char w[48];if(f&&!v.armed)std::snprintf(w,sizeof w,"< %s >",kBgWeapon[v.weapon]);else std::snprintf(w,sizeof w,"%s",kBgWeapon[v.weapon]);
            bg_text_fit(cv,0,w,RX+RW-18,by+3.5,12,room,f?K_WHITE:K_INK,2);
            bg_text_fit(cv,0,v.armed?"Locked for this career":"Locks at your first race",RX+RW-18,by+19,9.5,room,f?K_WHITE:K_MUTED,2);}
        if(i==0){const int c=kBgCourses[L][std::clamp(v.pick,0,n-1)];char t[96],pay[96];std::snprintf(t,sizeof t,"%s%s%s",f?"< ":"",bg_course_name(c).c_str(),f?" >":"");
            // What a finish pays (owner, 16 Dec: "more clear on like what you get for finishing first, second, third"):
            // the top three, which qualify; from level 4 only a win counts, so only the win's pay.
            if(must)std::snprintf(pay,sizeof pay,"Win pays %s",money(kBgPlacePay[0]*kBgPay[L]));
            else{char a[16],b[16],d[16];std::snprintf(a,16,"%s",money(kBgPlacePay[0]*kBgPay[L]));std::snprintf(b,16,"%s",money(kBgPlacePay[1]*kBgPay[L]));
                std::snprintf(d,16,"%s",money(kBgPlacePay[2]*kBgPay[L]));std::snprintf(pay,sizeof pay,"1st %s   2nd %s   3rd %s",a,b,d);}
            bg_text_fit(cv,0,t,RX+RW-18,by+3.5,11,RW-200,f?K_PAPER:K_INK,2);
            bg_text_fit(cv,0,pay,RX+RW-18,by+18.5,10,RW-200,f?K_PAPER:K_MUTED,2);}}
    {char t[128];const int fine=kBgMult[L]*(kBgFineBase[L]+(v.busts+1)*kBgFineStep[L]),rep=v.bike>=0?kBgBikes[v.bike].price*kBgWreckPct/100:0;
        std::snprintf(t,sizeof t,"Busted: fine %s.  Wrecked: repairs %s.",money(fine),money(rep));bg_text_fit(cv,0,t,P+22,note_end+6,10.5,PW-44,K_BROWN);}
    bg_photo(cv,ww,wh,v.bike>=0?kBgBikes[v.bike].name:"No bike yet: visit the shop");
}
// The shop's stat bars as drawn, sliding toward the selected bike's values: stepped once per present (bg_overlay),
// redrawn while any still moves.
double bg_bar_shown[3]={0,0,0};double bg_bar_want[3]={-1,-1,-1};
bool bg_bar_step(double dt){bool moving=false;for(int i=0;i<3;i++){if(bg_bar_want[i]<0)continue;const double d=bg_bar_want[i]-bg_bar_shown[i];
    if(std::fabs(d)<0.3){bg_bar_shown[i]=bg_bar_want[i];continue;}bg_bar_shown[i]+=d*std::min(1.0,dt*9.0);moving=true;}return moving;}
// The three bars alone: while they slide only these are redrawn, not the page (owner, 20 Dec: Rash Trader lagged).
void bg_draw_bars(Cv&cv,const BgView&v){
    const auto ord=bg_order();const bool gear=v.screen==BG_GEAR;const int sel=gear?v.bike:ord[std::clamp(v.sel,0,11)];const double CL=bgl.RX+22,CWL=(bgl.RW-44)*0.5;   // a weapon has no mark for yours
    const int yv[3]={v.bike>=0?kBgBikes[v.bike].accel:-1,v.bike>=0?kBgBikes[v.bike].durab:-1,v.bike>=0?kBgBikes[v.bike].top:-1};
    for(int i=0;i<3;i++){if(bg_bar_want[i]<0)continue;
        const double f=std::clamp(bg_bar_shown[i],0.0,100.0)/100.0,bx=CL,by=164+i*38+17,bw=CWL,bh=13;
        cv.rect(bx-1.5,by-1.5,bw+3,bh+3,0xFF000000u);cv.rect(bx,by,bw,bh,0xFF484C68u);cv.rect(bx,by,bw,1.5,0xFF34374Bu);
        cv.rect(bx,by,bw*f,bh,0xFF480828u);cv.rect(bx,by,bw*f,1.5,0xFF34061Du);
        if(yv[i]>=0&&sel!=v.bike)cv.rect(bx+bw*yv[i]/100.0-1,by-4,2,bh+8,K_WHITE);}
}
void bg_draw_shop(Cv&cv,const BgView&v,int ww,int wh){
    const auto ord=bg_order();const int sel=ord[std::clamp(v.sel,0,11)];const BgBike&b=kBgBikes[sel];
    const double W=bgl.W,RX=bgl.RX,RW=bgl.RW,GW=RX-24-62,CW=(GW-12)/2;
    const int trade=v.bike>=0?kBgBikes[v.bike].price*std::max(0,100-kBgTradeBase-v.wrecks*kBgTradeStep)/100:0,after=sel==v.bike?v.cash:v.cash+trade-b.price;   // your own bike: nothing to pay
    bg_backdrop(cv);
    bg_hint(cv,RX+RW,22,{{-1,"Browse","Arrows:"},{7,"Buy","Cross:"},{5,"Back","Circle:"}});
    bg_header(cv,"RASH TRADER:",62,24,40);
    {char t[48];std::snprintf(t,sizeof t,"Your cash: %s",money(v.cash));bg_text(cv,0,t,RX+RW,48,14,K_YEL,2);}
    
    for(int k=0;k<12;k++){const int i=ord[k];const BgBike&a=kBgBikes[i];const double ax=62+(k%2)*(CW+12),ay=88+(k/2)*92;   // tops level with the bike panel (88)
        const bool here=k==v.sel,own=i==v.bike,reach=v.cash+trade>=a.price||own;
        if(here)bg_lit(cv,ax,ay,CW,80);else if(reach)bg_bar(cv,ax,ay,CW,80);else{bg_panel(cv,ax,ay,CW,80);cv.frame(ax,ay,CW,80,2,K_RULE);}
        const uint32_t tc=here?K_WHITE:reach?K_YEL:K_MUTED;
        bg_text_fit(cv,0,a.name,ax+14,ay+12,12,CW-24,tc);
        char cls[40];std::snprintf(cls,sizeof cls,"%s  %s",a.id<6?"Cruiser":"Sport",a.sim?"Simulation":"Arcade");bg_text_fit(cv,0,cls,ax+14,ay+33,9.5,CW-24,here?K_WHITE:K_MUTED);
        bg_text(cv,0,money(a.price),ax+14,ay+52,12.5,tc);
        if(own)bg_stamp(cv,"YOURS",ax+CW-14-(bg_text_width(1,"YOURS",9,1.08)+18.9)/2,ay+58,9,-8);}   // the stamp: sized from its word, inside the ad}
    if(v.msg[0])bg_wrap_box(cv,0,v.msg,62,644,GW-5,64,12,22,K_RED);
    // The bike, in one panel above the photo (owner, 16 Dec: "too much going on"): the name and its kind, a rule, then
    // two columns on the same margins: the game's own stats against yours, and the price with the button under it.
    bg_panel(cv,RX,88,RW,228);
    bg_text_fit(cv,1,b.name,RX+22,102,20,RW-44,K_YEL,0,0.8);
    {char k[80];const int nit=bg_free_nitros(sel);std::snprintf(k,sizeof k,nit?"%s, %s handling, %d nitros every race":"%s, %s handling, no nitros",b.id<6?"Cruiser":"Sport bike",b.sim?"simulation":"arcade",nit);bg_text_fit(cv,0,k,RX+22,130,10,RW-44,K_MUTED);}
    cv.rect(RX+22,150,RW-44,2,K_INK);
    const double CL=RX+22,CWL=(RW-44)*0.5,CR=CL+CWL+26,CWR=RX+RW-22-CR;
    const char*sl[3]={"Acceleration:","Durability:","Top Speed:"};const int sv[3]={b.accel,b.durab,b.top};
    for(int i=0;i<3;i++){if(bg_bar_want[i]<0)bg_bar_shown[i]=sv[i];bg_bar_want[i]=sv[i];}
    // The bars as Jail Break's bike pick draws them (owner, 16 Dec): a black edge, a slate track, the dark red fill,
    // its top line a shade darker; they slide to the new bike's values (bg_bar_anim, render thread).
    for(int i=0;i<3;i++)bg_text(cv,0,sl[i],CL,164+i*38,10.5,K_YEL);
    bg_draw_bars(cv,v);
    if(v.bike>=0&&sel!=v.bike){cv.rect(CL,283,2,11,K_WHITE);bg_text(cv,0,"your bike",CL+8,282,9.5,K_MUTED);}
    const char*pl[3]={"Asking","Trade-in","Cash left"};char pv[3][24];std::snprintf(pv[0],24,"%s",money(b.price));std::snprintf(pv[1],24,"%s",sel==v.bike?"-":v.bike>=0?money(trade):"none");
    std::snprintf(pv[2],24,"%s",money(after));
    for(int i=0;i<3;i++){bg_text(cv,0,pl[i],CR,164+i*24,11,K_MUTED);bg_text(cv,0,pv[i],CR+CWR,164+i*24,11.5,i==2&&after<0?K_RED:K_INK,2);}
    const bool own=sel==v.bike,can=!own&&after>=0;
    if(can)bg_lit(cv,CR,252,CWR,42);else bg_bar(cv,CR,252,CWR,42);bg_text_fit(cv,1,own?"YOUR BIKE":can?"PAY CASH":"NOT ENOUGH CASH",CR+CWR/2,266,13,CWR-20,own?K_YEL:can?K_WHITE:K_MUTED,1,1);
    bg_photo(cv,ww,wh,b.name);
}
// One of the menus' own pictures (owner_assets.h, with alpha), whole, in the middle of a box of design units; round: the soft
// glow behind a super weapon. The menus are 512 dots wide, so a dot is 0.625 as wide as it is tall.
bool bg_art(Cv&cv,int kind,double x,double y,double bw,double bh,double op=1,bool round=false){
    const RrArt*a=rr_art_get(kind);if(!a||!a->pixels||!a->w||!a->h)return false;
    const int iw=(int)a->w,ih=(int)a->h;const double aw=iw*0.625,k=std::min(bw/aw,bh/ih),W=aw*k*cv.s,H=ih*k*cv.s,x0=cv.X(x+(bw-aw*k)/2),y0=cv.Y(y+(bh-ih*k)/2);if(W<2||H<2)return false;
    // Small: sharp (Catmull-Rom). Enlarged: a smoother curve, and the outline made crisp again, so its steps do not show.
    const double grow=W/iw,edge=std::clamp(grow*.28,1.0,4.0);const bool big=grow>=3&&!round;
    auto curve=[](double B,double K,double t,double*w){for(int i=0;i<4;i++){const double d=std::fabs(t+1-i);
        w[i]=d<1?((12-9*B-6*K)*d*d*d+(-18+12*B+6*K)*d*d+(6-2*B))/6:d<2?((-B-6*K)*d*d*d+(6*B+30*K)*d*d+(-12*B-48*K)*d+(8*B+24*K))/6:0;}};
    for(int py=std::max(0,(int)std::floor(y0));py<std::min(cv.h,(int)std::ceil(y0+H));py++){const double v=(py+.5-y0)*ih/H-.5;const int v0=(int)std::floor(v);double wv[4],sv[4];curve(big?.7:0,big?.15:.5,v-v0,wv);curve(1,0,v-v0,sv);
        for(int qx=std::max(0,(int)std::floor(x0));qx<std::min(cv.w,(int)std::ceil(x0+W));qx++){const double u=(qx+.5-x0)*iw/W-.5;const int u0=(int)std::floor(u);double wu[4],su[4];curve(big?.7:0,big?.15:.5,u-u0,wu);if(big)curve(1,0,u-u0,su);
            double A=0,out=0,C3[3]={0,0,0};
            for(int j=0;j<4;j++)for(int i=0;i<4;i++){int p=u0-1+i,q=v0-1+j;if(round){p=std::clamp(p,0,iw-1);q=std::clamp(q,0,ih-1);}else if(p<0||q<0||p>=iw||q>=ih)continue;
                const uint32_t c=a->pixels[(size_t)q*iw+p];const double w=wu[i]*wv[j]*(c>>24)/255.0;A+=w;if(big)out+=su[i]*sv[j]*(c>>24)/255.0;C3[0]+=w*(c>>16&255);C3[1]+=w*(c>>8&255);C3[2]+=w*(c&255);}
            if(A<0.004)continue;double o=(big?std::clamp((out-.5)*edge+.5,0.0,1.0):std::min(1.0,A))*op;
            if(round){const double r=std::hypot((qx+.5-x0)/W*2-1,(py+.5-y0)/H*2-1),f=std::clamp((1-r)/.45,0.0,1.0);o*=f*f*(3-2*f);}
            auto ch=[&](int n){return (uint32_t)std::clamp(C3[n]/A,0.0,255.0);};
            cv.put(qx,py,0xFF000000u|ch(0)<<16|ch(1)<<8|ch(2),o);}}
    return true;}
void bg_weapon_pic(Cv&cv,int w,bool super,double x,double y,double bw,double bh){
    if(super)bg_art(cv,RR_ART_HALO,x,y,bw,bh,0.85,true);
    if(!bg_art(cv,RR_ART_WEAPON+w,x,y,bw,bh))bg_text_fit(cv,1,kBgWeapon[w],x+bw/2,y+bh/2-7,14,bw,K_MUTED,1);}
// The nitro: the race display's red N, and its lights under it: the ones you have, of the most you can.
// cx, cy: the first one's middle; step: to the next (design units).
void bg_lights(Cv&cv,double x,double y,double step,int have,int total){
    const double R=step*.4*cv.s;
    for(int i=0;i<total;i++){const double cx=cv.X(x+i*step),cy=cv.Y(y);
        for(int py=(int)(cy-R-4);py<=(int)(cy+R+4);py++)for(int qx=(int)(cx-R-4);qx<=(int)(cx+R+4);qx++){const double dx=qx+.5-cx,dy=py+.5-cy,d=std::hypot(dx,dy);
            cv.put(qx,py,0xFF050810u,std::clamp(R+2.7-d,0.0,1.0));cv.put(qx,py,i<have?0xFFAB0008u:0xFF162242u,std::clamp(R+.5-d,0.0,1.0));
            if(i<have){cv.put(qx,py,0xFFD61028u,std::clamp((R*.8-std::hypot(dx+R*.15,dy+R*.15))/(R*.5),0.0,1.0));cv.put(qx,py,0xFFE04A5Au,std::clamp((R*.35-std::hypot(dx+R*.35,dy+R*.38))/(R*.3),0.0,1.0));}}}}
void bg_nitro_pic(Cv&cv,double x,double y,double bw,double bh,int have,int total){
    const double w=std::min(bw,bh*0.9),h=w/0.9;x+=(bw-w)/2;y+=(bh-h)/2;using Pt=std::pair<double,double>;
    auto poly=[&](std::initializer_list<Pt> s,double off,uint32_t c){std::vector<Pt>q;double ax=1e9,ay=1e9,bx=-1e9,by=-1e9;
        for(auto&p:s){q.push_back({cv.X(x+(p.first+off)*w),cv.Y(y+(p.second+off)*h)});ax=std::min(ax,q.back().first);bx=std::max(bx,q.back().first);ay=std::min(ay,q.back().second);by=std::max(by,q.back().second);}
        for(int py=(int)ay-1;py<=(int)by+1;py++)for(int qx=(int)ax-1;qx<=(int)bx+1;qx++){double cov=1;
            for(size_t i=0;i<q.size();i++){const Pt&a=q[i],&b=q[(i+1)%q.size()];const double ex=b.first-a.first,ey=b.second-a.second;cov=std::min(cov,std::clamp(.5-((qx+.5-a.first)*ey-(py+.5-a.second)*ex)/std::hypot(ex,ey),0.0,1.0));}
            if(cov>0)cv.put(qx,py,c,cov);}};
    const double l=.16,r=.84,t=.06,b=total?.70:.94,g=.19;
    for(int k=0;k<2;k++){const double off=k?0:.018;const uint32_t c=k?0xFFBD0018u:0xFF050810u;poly({{l,t},{l+g,t},{r,b},{r-g,b}},off,c);poly({{l,t},{l+g,t},{l+g,b},{l,b}},off,c);poly({{r-g,t},{r,t},{r,b},{r-g,b}},off,c);}
    if(!total)return;const double step=std::min(.19,.96/total);bg_lights(cv,x+w*(.5-(total-1)/2.0*step),y+h*.87,step*w,have,total);}
// The weapon shop, laid out as the bike shop: the goods on the left, the one picked on the right with its picture under it.
constexpr double kGearP=110,kGearH=98;
void bg_draw_gear(Cv&cv,const BgView&v,int ww,int wh){
    const double RX=bgl.RX,RW=bgl.RW,GW=RX-24-62,CW=(GW-12)/2;const int sel=kBgGear[std::clamp(v.gear,0,9)];
    bg_backdrop(cv);
    bg_hint(cv,RX+RW,22,{{-1,"Browse","Arrows:"},{7,"Buy","Cross:"},{5,"Back","Circle:"}});
    bg_header(cv,"WEAPON SHOP:",62,24,40);
    {char t[48];std::snprintf(t,sizeof t,"Your cash: %s",money(v.cash));bg_text(cv,0,t,RX+RW,48,14,K_YEL,2);}
    const int free_=bg_free_nitros(v.bike),room=kBgNitroMax-free_;   // the bike's own nitros, there in every race, and how many can be bought
    for(int k=0;k<10;k++){const int w=kBgGear[k];const double ax=62+(k%2)*(CW+12),ay=88+(k/2)*kGearP,pw=std::min(78.0,CW*0.36),tw=CW-pw-30;
        const bool here=k==v.gear,nitro=w==kBgNitro,own=!nitro&&(v.arms>>w&1);const int hits=nitro?0:bg_hits(v.charge,w),price=nitro?kBgNitroPrice:kBgArm[w].price;const bool full=nitro&&!room,reach=own||(v.cash>=price&&!full);
        if(here)bg_lit(cv,ax,ay,CW,kGearH);else if(reach)bg_bar(cv,ax,ay,CW,kGearH);else{bg_panel(cv,ax,ay,CW,kGearH);cv.frame(ax,ay,CW,kGearH,2,K_RULE);}
        const uint32_t tc=here?K_WHITE:reach?K_YEL:K_MUTED,sc=here?K_WHITE:K_MUTED;char t[32];
        if(nitro)bg_nitro_pic(cv,ax+CW-pw-10,ay+14,pw,kGearH-28,0,0);else bg_weapon_pic(cv,w,hits>0,ax+CW-pw-10,ay+10,pw,kGearH-20);
        bg_text_fit(cv,0,nitro?"Nitro":kBgWeapon[w],ax+16,ay+17,12.5,tw,tc);
        if(own){bg_stamp(cv,"YOURS",ax+16+(bg_text_width(1,"YOURS",9,1.08)+18.9)/2,ay+50,9,0);
            if(hits){std::snprintf(t,sizeof t,"%d super hit%s",hits,hits==1?"":"s");bg_text_fit(cv,0,t,ax+16,ay+72,10,tw,sc);}}
        else if(full)bg_text_fit(cv,0,"Your bike has 8",ax+16,ay+46,10.5,tw,sc);
        else{bg_text(cv,0,money(price),ax+16,ay+44,12.5,tc);
            if(nitro){std::snprintf(t,sizeof t,"Next race: %d of 8",v.nitros+free_);bg_text_fit(cv,0,t,ax+16,ay+72,10,tw,sc);}}}
    if(v.msg[0])bg_wrap_box(cv,0,v.msg,62,648,GW-5,60,12,22,K_RED);
    const bool nitro=sel==kBgNitro,own=!nitro&&(v.arms>>sel&1),start=!nitro&&sel==v.weapon;const int hits=nitro?0:bg_hits(v.charge,sel);const BgDeal d=bg_deal(sel,v.arms,v.charge,v.nitros,v.cash,v.bike);
    bg_panel(cv,RX,88,RW,228);
    bg_text_fit(cv,1,nitro?"Nitro":kBgWeapon[sel],RX+22,102,20,RW-44,K_YEL,0,0.8);
    bg_text_fit(cv,0,nitro?!room?"Your bike brings all it can take to every race.":"One use each. Any you don't use come to your next race.":!own?"Comes to every race until a rider steals it.":sel==8?start?"Yours in every race. This one can't be supercharged.":"Yours until a rider steals it. This one can't be supercharged.":
        hits?"A super weapon: each super hit does triple damage.":start?"Yours in every race. Supercharge it for triple damage.":"Yours until a rider steals it. Supercharge it for triple damage.",RX+22,130,10,RW-44,K_MUTED);
    cv.rect(RX+22,150,RW-44,2,K_INK);
    const double CL=RX+22,CWL=(RW-44)*0.5,CR=CL+CWL+26,CWR=RX+RW-22-CR;
    if(nitro){for(double&w:bg_bar_want)w=-1;
        const char*how="To use one, hold Down and tap accelerate twice. On an analog stick, flick accelerate twice. On the keyboard, press the Nitro key.";
        char t[120];if(!room)std::snprintf(t,sizeof t,"A race takes 8 at most, and your bike brings 8 of its own every time, so you can't buy any.");
        else if(free_)std::snprintf(t,sizeof t,"A race takes 8 at most. Your bike brings %d of its own every time, so you can buy up to %d.",free_,room);
        else std::snprintf(t,sizeof t,"A race takes 8 at most. Lieutenant bikes bring 4 of their own every time, Captain bikes 8.");
        double q=1;while(q>0.72&&(bg_wrap(cv,0,how,CL,164,CWL,10*q,17*q,K_INK,false)+bg_wrap(cv,0,t,CL,164,CWL,10*q,17*q,K_MUTED,false))*17*q+8>146)q-=0.07;
        const int n=bg_wrap(cv,0,how,CL,164,CWL,10*q,17*q,K_INK);bg_wrap(cv,0,t,CL,164+n*17*q+8,CWL,10*q,17*q,K_MUTED);}
    else{const char*sl[3]={"Damage:","Reach:","Speed:"};const int*sv=kBgArm[sel].stat;
        for(int i=0;i<3;i++){if(bg_bar_want[i]<0)bg_bar_shown[i]=sv[i];bg_bar_want[i]=sv[i];bg_text(cv,0,sl[i],CL,164+i*38,10.5,K_YEL);}
        bg_draw_bars(cv,v);}
    const char*pl[5]={nitro?"Price each":own?"Supercharge":"Price",nitro?"Bought":own?"Super hits":"Your cash","Cash left","From your bike","Next race"};char pv[5][24];
    std::snprintf(pv[0],24,"%s",(own&&!d.price)||(nitro&&!room)?"-":money(nitro?kBgNitroPrice:own?kBgSuperPrice:d.price));
    if(nitro)std::snprintf(pv[1],24,room?"%d of %d":"-",v.nitros,room);else if(own&&d.price)std::snprintf(pv[1],24,"%d + %d",hits,kBgSuperHits);else if(own)std::snprintf(pv[1],24,sel==8?"-":"%d",hits);else std::snprintf(pv[1],24,"%s",money(v.cash));
    std::snprintf(pv[2],24,"%s",d.price?money(v.cash-d.price):"-");
    std::snprintf(pv[3],24,"%d",free_);std::snprintf(pv[4],24,"%d of %d",free_+v.nitros,kBgNitroMax);static const int kRows[2][5]={{0,1,2,-1,-1},{0,3,1,4,2}};
    for(int k=0,at=0;k<5;k++)if(const int i=kRows[nitro&&v.bike>=0][k];i>=0&&(pv[i][0]!='-'||pv[i][1])){const double py=nitro?162+17.5*at++:164+24*at++;bg_text_fit(cv,0,pl[i],CR,py,11,CWR-bg_text_width(0,pv[i],11.5,0)-6,K_MUTED);bg_text(cv,0,pv[i],CR+CWR,py,11.5,i==2&&d.price>v.cash?K_RED:K_INK,2);}
    if(d.can)bg_lit(cv,CR,252,CWR,42);else bg_bar(cv,CR,252,CWR,42);bg_text_fit(cv,1,d.button,CR+CWR/2,266,13,CWR-20,d.can?K_WHITE:d.price?K_MUTED:K_YEL,1,1);
    // Its picture, where the other pages have the bike's.
    int sx,sy,sw,sh;bg_slot(ww,wh,sx,sy,sw,sh);const double x=(sx-cv.ox)/cv.s,y=(sy-cv.oy)/cv.s+kPhotoDown,w=sw/cv.s,h=sh/cv.s;
    cv.rect(x-5,y-5,w+10,h+10,K_EDGE);cv.rect(x-1,y-1,w+2,h+2,0xFF000000);cv.rect(x,y,w,h,0xFF10131C);
    if(nitro)bg_nitro_pic(cv,x+20,y+20,w-40,h-40,v.nitros+free_,kBgNitroMax);
    else{const double top=v.hold?46:20;bg_weapon_pic(cv,sel,hits>0,x+20,y+top,w-40,h-top-(hits?50:20));
        if(v.hold)bg_keys(cv,x+w/2,y+18,11.5,w-16,K_INK,{{0,"To use it, hold",""},{v.hold,"and press",""},{v.hit,"",""}});
        if(hits){char t[48];std::snprintf(t,sizeof t,"%d super hit%s left",hits,hits==1?"":"s");bg_text(cv,0,t,x+w/2,y+h-34,13,K_YEL,1);}}
}
void bg_draw_record(Cv&cv,const BgView&v,int ww,int wh);
void bg_draw_record(Cv&cv,const BgView&v,int ww,int wh){
    const double W=bgl.W,RX=bgl.RX,RW=bgl.RW,P=bgl.P,PW=bgl.PW,PR=P+PW;const int L=std::clamp(v.level,0,kBgLevels-1);
    bg_backdrop(cv);bg_header(cv,"BIG GAME:",P,24,40);
    bg_hint(cv,RX+RW,40,{{5,"Back","Circle:"}});
    bg_panel(cv,P,88,PW,602);
    bg_text(cv,1,"CAREER RECORD",P+22,110,24,K_YEL,0,1);
    char t[16][48];const char*lab[12]={"STARTING WEAPON","RACES","WINS","PODIUMS","KNOCK-OFFS","EARNED","FINES PAID","REPAIRS PAID","BIKES BOUGHT","SPENT ON BIKES","SPENT ON WEAPONS","BUSTS / WRECKS"};
    std::snprintf(t[0],48,"%s",kBgWeapon[v.weapon]);std::snprintf(t[1],48,"%d",v.races);std::snprintf(t[2],48,"%d",v.wins);std::snprintf(t[3],48,"%d",v.podiums);
    std::snprintf(t[4],48,"%d",v.kos);std::snprintf(t[5],48,"%s",money(v.earned));std::snprintf(t[6],48,"%s",money(v.fines));std::snprintf(t[7],48,"%s",money(v.repairs));
    std::snprintf(t[8],48,"%d",v.bikes);std::snprintf(t[9],48,"%s",money(v.spent));std::snprintf(t[10],48,"%s",money(v.spent_gear));std::snprintf(t[11],48,"%d / %d",v.busts,v.wrecks);
    for(int i=0;i<12;i++){const double ry=164+i*34+(i?14:0);
        if(i==0){bg_bar(cv,P+12,ry-11,PW-24,38);bg_text(cv,0,lab[0],P+24,ry+2,10,K_YEL,0,1);bg_text(cv,0,t[0],PR-24,ry,13,K_INK,2);
            if(v.armed)bg_stamp(cv,"LOCKED",P+PW*0.6,ry+7,9,0);
            continue;}
        bg_text(cv,0,lab[i],P+22,ry+2,10,K_MUTED,0,1);bg_text(cv,0,t[i],PR-22,ry,13,K_INK,2);cv.rect(P+22,ry+24,PW-44,1,K_RULE);}
    bg_wrap(cv,0,v.armed?"Your starting weapon is set for this career. Buy more in the Weapon Shop, or take one from a rider and finish the race to keep it.":"Pick it on the Big Game page: it locks when your first race starts.",P+22,604,PW-44,10.5,19,K_MUTED);
    // The card on the right: who, where, riding what
    // The rider's card: the name, a rule, then the rap sheet's label / value rows on the same margins (owner, 16 Dec:
    // "the margins are correct, and it just aligns").
    bg_panel(cv,RX,88,RW,212);
    bg_text_fit(cv,1,v.name,RX+22,106,26,RW-44-(v.won?150:0),K_YEL,0,1);
    if(v.won)bg_stamp(cv,"TOP OF THE GAME",RX+RW-22-75,120,9,0);
    cv.rect(RX+22,148,RW-44,2,K_INK);
    {const char*cl[4]={"RANK","LEVEL","RIDES","CASH"};char cvv[4][64];std::snprintf(cvv[0],64,"%s",kBgRankName[std::min(L,2)]);std::snprintf(cvv[1],64,"%d of %d",L+1,kBgLevels);
     std::snprintf(cvv[2],64,"%s",v.bike>=0?kBgBikes[v.bike].name:"Nothing yet");std::snprintf(cvv[3],64,"%s",money(v.cash));
     for(int i=0;i<4;i++){bg_text(cv,0,cl[i],RX+22,166+i*32,10,K_MUTED,0,1);bg_text_fit(cv,0,cvv[i],RX+118,164+i*32,13,RW-140,K_INK);}}
    bg_photo(cv,ww,wh,v.bike>=0?kBgBikes[v.bike].name:"No bike yet");
}
void fin_title(int k,std::vector<uint8_t>&dst,int ww,int wh,int cy,double th,int cxp,double wmax);
// The finale's last page, built from the game's own menu parts (owner, 16 Dec: copy Jail Break, not a new look):
// the brushed-blue backdrop, a silver header with a shadow ("CHAMPION:", as "MAIN MENU:"), blue bevelled bars with
// the yellow button font, a line of white text, the hint in the menus' lilac, and a bordered panel on the right.
void bg_draw_finale(Cv&cv,const BgView&v,int ww,int wh){
    auto hsh=[](uint32_t x){x^=x>>16;x*=0x7feb352du;x^=x>>15;x*=0x846ca68bu;x^=x>>16;return (x&1023)/1023.0;};
    for(int y=0;y<cv.h;y++){uint32_t*d=&cv.px[(size_t)y*cv.w];
        for(int x=0;x<cv.w;x++){const double u=(double)x/std::max(1,cv.w-1),w=(double)y/std::max(1,cv.h-1),g=std::clamp(1.0-0.55*(u*0.6+w*0.4),0.0,1.0);
            const double f=1.0;(void)hsh;   // plain gradient until the game's own backdrop is read from the disc (owner: the drawn streaks looked fake)
            d[x]=0xFF000000u|(uint32_t)std::min(255.0,(6+24*g)*f)<<16|(uint32_t)std::min(255.0,(14+44*g)*f)<<8|(uint32_t)std::min(255.0,(40+84*g)*f);}}
    const double W=bgl.W,L=50;constexpr uint32_t SILVER=0xFFC9CED8u,SHADOW=0xFF0A1636u,YEL=0xFFF4D23Cu,LILAC=0xFFD7A6F0u,EDGE=0xFF86A6E8u,EDGE2=0xFF0E2458u;
    bg_text(cv,1,"CHAMPION:",L+4,40+4,54,SHADOW,0,1.0);bg_text(cv,1,"CHAMPION:",L,40,54,SILVER,0,1.0);
    char val[6][64];const char*lab[6]={"Races","Wins","Knock-offs","Cash earned","Bikes bought","Bike"};
    std::snprintf(val[0],64,"%d",v.races);std::snprintf(val[1],64,"%d",v.wins);std::snprintf(val[2],64,"%d",v.kos);
    std::snprintf(val[3],64,"%s",money(v.earned));std::snprintf(val[4],64,"%d",v.bikes);std::snprintf(val[5],64,"%s",v.bike>=0?kBgBikes[v.bike].name:"-");
    const double bw=470;
    for(int i=0;i<6;i++){const double y=140+i*54;
        cv.rect(L,y,bw,44,EDGE);cv.rect(L+2,y+2,bw-2,42,EDGE2);
        for(int b=0;b<4;b++)cv.rect(L+3,y+3+b*10,bw-6,b<3?10:8,0xFF000000u|(uint32_t)(0x2C-b*5)<<16|(uint32_t)(0x5A-b*9)<<8|(uint32_t)(0xC4-b*16));
        bg_text(cv,0,lab[i],L+26,y+12,21,YEL,0);
        bg_text(cv,0,val[i],L+bw-22-bg_text_width(0,val[i],21,0),y+12,21,K_WHITE,0);}
    bg_text(cv,0,v.name,L,140+6*54+22,22,K_WHITE,0);
    bg_text(cv,0,"The Big Game is yours.",L,140+6*54+54,22,K_WHITE,0);
    bg_text(cv,0,"X : Main Menu",L,650,20,LILAC,0);
    {const double px0=W-50-440,py0=150,pw=440,ph=320;   // the right-hand panel, as the menu's picture box
        cv.rect(px0-4,py0-4,pw+8,ph+8,EDGE);cv.rect(px0,py0,pw,ph,0xFF0B1D4Cu);
        std::vector<uint8_t>m((size_t)cv.w*cv.h,0);fin_title(1,m,cv.w,cv.h,(int)cv.Y(py0+ph/2),160*cv.s,(int)cv.X(px0+pw/2),(pw-30)*cv.s);
        for(size_t q=0;q<m.size();q++)if(m[q]){const double a=m[q]/255.0;uint32_t&c=cv.px[q];uint32_t o=0xFF000000u;
            for(int sh=0;sh<24;sh+=8){const double cc=(c>>sh)&255;o|=(uint32_t)(cc+(255-cc)*a)<<sh;}c=o;}}
}
// The game's picture slot, read back from the composed frame (render thread, before the overlay is drawn),
// as controls_screen.cpp reads its column. The overlay is drawn opaque, so the photo is this copy.
using BgReadPixels=void(APIENTRY*)(int,int,int,int,unsigned,unsigned,void*);using BgGetIntegerv=void(APIENTRY*)(unsigned,int*);
using BgBindFramebuffer=void(APIENTRY*)(unsigned,unsigned);using BgBindBuffer=void(APIENTRY*)(unsigned,unsigned);
using BgReadBuffer=void(APIENTRY*)(unsigned);using BgPixelStorei=void(APIENTRY*)(unsigned,int);
extern "C" unsigned rr_window_fbo(void);   // gpu_presentation.py: the window's picture, 0 unless HDR is on
bool bg_capture(int x,int y,int w,int h,int wh,std::vector<uint32_t>&out){
    static BgReadPixels read_pixels;static BgGetIntegerv get;static BgBindFramebuffer bind_fb;static BgBindBuffer bind_buf;static BgReadBuffer read_buffer;static BgPixelStorei store;
    if(!read_pixels){read_pixels=(BgReadPixels)SDL_GL_GetProcAddress("glReadPixels");get=(BgGetIntegerv)SDL_GL_GetProcAddress("glGetIntegerv");
        bind_fb=(BgBindFramebuffer)SDL_GL_GetProcAddress("glBindFramebuffer");bind_buf=(BgBindBuffer)SDL_GL_GetProcAddress("glBindBuffer");
        read_buffer=(BgReadBuffer)SDL_GL_GetProcAddress("glReadBuffer");store=(BgPixelStorei)SDL_GL_GetProcAddress("glPixelStorei");}
    if(!read_pixels||!get||!bind_fb||!bind_buf||!read_buffer||!store||w<=0||h<=0)return false;
    enum:unsigned{READ_FB=0x8CA8,READ_FB_BINDING=0x8CAA,PACK_BUFFER=0x88EB,PACK_BUFFER_BINDING=0x88ED,READ_BUF=0x0C02,BACK=0x0405,PACK_ALIGN=0x0D05,PACK_ROW=0x0D02,RGBA=0x1908,UBYTE=0x1401};
    int fb=0,buf=0,rb=0,align=4,row=0;get(READ_FB_BINDING,&fb);get(PACK_BUFFER_BINDING,&buf);get(PACK_ALIGN,&align);get(PACK_ROW,&row);
    const unsigned win=rr_window_fbo();bind_fb(READ_FB,win);get(READ_BUF,&rb);bind_buf(PACK_BUFFER,0);store(PACK_ALIGN,4);store(PACK_ROW,0);read_buffer(win?0x8CE0u:BACK);
    out.resize((size_t)w*h);read_pixels(x,wh-y-h,w,h,RGBA,UBYTE,out.data());   // RGBA: the one format GLES (Android) must read
    for(auto&p:out)p=(p&0xFF00FF00u)|((p&0xFFu)<<16)|((p>>16)&0xFFu);   // bytes R,G,B,A -> 0xAARRGGBB
    read_buffer((unsigned)rb);store(PACK_ALIGN,align);store(PACK_ROW,row);bind_buf(PACK_BUFFER,(unsigned)buf);bind_fb(READ_FB,(unsigned)fb);
    return true;}
// The render thread: the whole window, redrawn only when something changed.
// The finale, after Jail Break's own ending (owner, 16 Dec: "in the style of like when you finish jailbreak mode...
// make sure the animations are completely the same"; the ending as the owner pointed to it, 4:59-5:04 of a
// playthrough): black, "Congratulations!" streaks in from the left in white hand lettering (about 0.3 s), holds with a
// faint shimmer (1.6 s) and smears off to the right; the second line the same, held 2.2 s. Then the case file's last
// page fades in. Each line is drawn once into a layer; each frame smears it sideways (a running box sum).
std::atomic<uint64_t> bg_fin_t0{0};
// The titles (ending and welcome) are hand-lettered art (ChatGPT, 16-17 Dec), kept as brightness masks: tools/big_game_titles.py.
#include "big_game_titles.h"
void fin_title(int k,std::vector<uint8_t>&dst,int ww,int wh,int cy,double th,int cxp,double wmax){
    static const struct{const uint8_t*r;size_t n;int w,h;}T[4]={{k_congrats,sizeof k_congrats,k_congrats_w,k_congrats_h},
        {k_complete,sizeof k_complete,k_complete_w,k_complete_h},{k_welcome,sizeof k_welcome,k_welcome_w,k_welcome_h},{k_biggame,sizeof k_biggame,k_biggame_w,k_biggame_h}};
    const uint8_t*r=T[k].r;const size_t rn=T[k].n;const int mw=T[k].w,mh=T[k].h;
    std::vector<uint8_t>m;m.reserve((size_t)mw*mh);for(size_t i=0;i+1<rn;i+=2)m.insert(m.end(),r[i],r[i+1]);m.resize((size_t)mw*mh,0);
    double sc=th/mh;const double wm=wmax>0?wmax:ww*0.92;if(mw*sc>wm)sc=wm/mw;
    const int dw=(int)(mw*sc),dh=(int)(mh*sc),x0=(cxp<0?ww/2:cxp)-dw/2,y0=cy-dh/2;
    for(int y=0;y<dh;y++){const int yy=y0+y;if(yy<0||yy>=wh)continue;const double fy=std::clamp((y+0.5)/sc-0.5,0.0,mh-1.001);const int iy=(int)fy;const double ty=fy-iy;
        for(int x=0;x<dw;x++){const int xx=x0+x;if(xx<0||xx>=ww)continue;const double fx=std::clamp((x+0.5)/sc-0.5,0.0,mw-1.001);const int ix=(int)fx;const double tx=fx-ix;
            const uint8_t*p=&m[(size_t)iy*mw+ix];const double v=(p[0]*(1-tx)+p[1]*tx)*(1-ty)+(p[mw]*(1-tx)+p[mw+1]*tx)*ty;
            dst[(size_t)yy*ww+xx]=(uint8_t)std::min(255.0,v*0.95);}}}
constexpr double kFinCard=5.6;   // seconds: after the second title, back to the main menu (the card is off)
struct FinLine{const char*t;double in,hold,out;};
const FinLine kFinLines[2]={{"Congratulations!",0.0,0.35,1.95},{"Big Game Complete",2.3,2.6,4.8}};
const FinLine kIntroLines[2]={{"Welcome to",0.0,0.35,1.55},{"Big Game",1.85,2.2,3.7}};
constexpr double kIntroEnd=4.1;   // seconds: then the Big Game page
int bg_finale(Cv&cv,const BgView&v,int ww,int wh){
    const bool intro=v.screen==BG_INTRO;const FinLine*lines=intro?kIntroLines:kFinLines;
    static std::vector<uint8_t>layers[2][2];static int lws[2],lhs[2];static int band0=0,bandh=0;static Cv card;static BgView cv_for;
    std::vector<uint8_t>*layer=layers[intro];int&lw=lws[intro];int&lh=lhs[intro];
    band0=std::max(0,(int)cv.Y(300));bandh=std::min(wh-band0,(int)(110*cv.s));
    if(ww!=lw||wh!=lh||layer[0].empty()){lw=ww;lh=wh;
        for(int k=0;k<2;k++){layer[k].assign((size_t)ww*wh,0);
            fin_title(intro?2+k:k,layer[k],ww,wh,(int)cv.Y(355),(intro?118:100)*cv.s,-1,0);}
        card.px.clear();}
    if(false&&(card.px.empty()||!(cv_for==v))){cv_for=v;card=cv;card.px.assign((size_t)ww*wh,0xFF000000u);bg_draw_finale(card,v,ww,wh);}
    const double t=(GetTickCount64()-bg_fin_t0.load())/1000.0;
    std::fill(cv.px.begin(),cv.px.end(),0xFF000000u);
    for(int k=0;k<2;k++){const FinLine&L=lines[k];if(t<L.in||t>L.out+0.3)continue;
        double dx=0,smear=1,bright=1;int jy=0;
        if(t<L.hold){const double u=(t-L.in)/(L.hold-L.in);dx=-(1-u)*ww*0.45;smear=1+(1-u)*ww*0.55;bright=0.35+0.65*u;}
        else if(t>L.out){const double u=(t-L.out)/0.3;dx=u*ww*0.45;smear=1+u*ww*0.6;bright=1-0.75*u;}
        else{bright=0.92+0.08*std::sin(t*31.0)*std::sin(t*7.3);   // while it holds: a shimmer, and the shake (owner, 16 Dec)
            const uint32_t st=(uint32_t)(t*20)*2654435761u+(uint32_t)k*40503u;const double px=std::max(1.0,cv.s*2.5);
            dx=((int)((st>>8)%5)-2)*px;jy=(int)(((int)((st>>16)%5)-2)*px);}
        const int sw=std::max(1,(int)smear),ix=(int)dx;const double gain=bright/sw;
        for(int y=band0;y<band0+bandh;y++){const int sy=std::clamp(y-jy,0,wh-1);const uint8_t*src=&layer[k][(size_t)sy*ww];uint32_t*d=&cv.px[(size_t)y*ww];int sum=0;
            for(int x=-sw;x<ww;x++){const int a=x-ix,b=x-ix-sw;if(a>=0&&a<ww)sum+=src[a];if(b>=0&&b<ww)sum-=src[b];   // the sum of src over [x-ix-sw+1, x-ix]
                if(x<0)continue;const int l=std::min(255,(int)(sum*gain));if(l>(int)(d[x]&0xFF))d[x]=0xFF000000u|(uint32_t)l*0x010101u;}}}
    if(false&&t>=kFinCard){const double a=std::min(1.0,(t-kFinCard)/0.6);if(a>=1)cv.px=card.px;   // the card is off (owner, 16 Dec)
        else for(size_t i=0;i<cv.px.size();i++){const uint32_t c=card.px[i],d=cv.px[i];uint32_t o=0xFF000000u;
            for(int sh=0;sh<24;sh+=8){const double cc=(c>>sh)&255,dd=(d>>sh)&255;o|=(uint32_t)(dd+(cc-dd)*a)<<sh;}cv.px[i]=o;}}
    return 1;
}
// Big Game's rows for the mouse: where the page was last drawn (render thread), under bg_view_lock.
struct BgMouse{int ww=0,wh=0;double s=1,ox=0,oy=0,RX=0,RW=0,P=0,PW=0;} bg_mouse;
int bg_overlay(int ww,int wh,const uint32_t**pixels,int*w,int*h,int*x,int*y,int*dw,int*dh){
    BgView v;{std::lock_guard<std::mutex>g(bg_view_lock);v=bg_shown;}
    if(v.screen==BG_OFF||ww<=0||wh<=0||bg_fonts_state.load()!=1)return 0;
    static Cv cv;static BgView last;static int lw,lh;
    if(v.screen==BG_FINALE||v.screen==BG_INTRO){if(cv.w!=ww||cv.h!=wh||cv.px.size()!=(size_t)ww*wh){cv.w=ww;cv.h=wh;cv.px.assign((size_t)ww*wh,0xFF000000u);}
        if(ww*3>=wh*4){cv.s=wh/720.0;cv.ox=0;cv.oy=0;}else{cv.s=ww/960.0;cv.ox=0;cv.oy=(wh-720*cv.s)/2;}
        bg_layout(cv,ww,wh);if(!bg_fin_t0.load())bg_fin_t0=GetTickCount64();bg_finale(cv,v,ww,wh);last=BgView{};
        *pixels=cv.px.data();*w=ww;*h=wh;*x=0;*y=0;*dw=ww;*dh=wh;return 1;}
    static unsigned icons_for=0;const unsigned icons_now=rr_prompt_serial();
    static uint64_t anim_t=0;const uint64_t tnow=GetTickCount64();const double dt=anim_t?std::min(0.1,(tnow-anim_t)/1000.0):0;anim_t=tnow;
    bool anim=false;if(v.screen==BG_SHOP||v.screen==BG_GEAR)anim=bg_bar_step(dt);else for(double&w:bg_bar_want)w=-1;
    if(!(v==last)||ww!=lw||wh!=lh||cv.px.empty()||icons_now!=icons_for){last=v;lw=ww;lh=wh;icons_for=icons_now;
        cv.w=ww;cv.h=wh;cv.px.assign((size_t)ww*wh,K_DESK);
        // 720 units tall when the window is 4:3 or wider (the design widens with it); 960 wide when it is narrower.
        if(ww*3>=wh*4){cv.s=wh/720.0;cv.ox=0;cv.oy=0;}else{cv.s=ww/960.0;cv.ox=0;cv.oy=(wh-720*cv.s)/2;}
        bg_layout(cv,ww,wh);
        {std::lock_guard<std::mutex>g(bg_view_lock);bg_mouse={ww,wh,cv.s,cv.ox,cv.oy,bgl.RX,bgl.RW,bgl.P,bgl.PW};}
        bg_no_photo=v.screen!=BG_SHOP&&v.bike<0;bg_photo_wait=v.photo||v.shown_bike<0?"":kBgBikes[v.shown_bike].name;
        if(v.screen==BG_CAREER)bg_draw_career(cv,v,ww,wh);else if(v.screen==BG_RECORD)bg_draw_record(cv,v,ww,wh);else if(v.screen==BG_FINALE)bg_draw_finale(cv,v,ww,wh);else if(v.screen==BG_GEAR)bg_draw_gear(cv,v,ww,wh);else bg_draw_shop(cv,v,ww,wh);
        psx_mod_counter_add("rr.solo.big_drawn",1);}
    else if(anim)bg_draw_bars(cv,v);
    // The photo: this present's own picture slot (the turntable bike), rows flipped from GL's bottom-up order.
    {int sx,sy,sw,sh;bg_slot(ww,wh,sx,sy,sw,sh);sx=std::max(0,sx);sy=std::max(0,sy);sw=std::min(sw,ww-sx);sh=std::min(sh,wh-sy);static std::vector<uint32_t>grab;
        static int grab_bike=-1,grab_w=0;bool have=false;   // while the page shows something else, the last picture of the same bike stays
        if(last.screen!=BG_FINALE&&last.screen!=BG_GEAR&&!bg_no_photo&&sw>0&&sh>0){if(v.photo){have=bg_capture(sx,sy,sw,sh,wh,grab);if(have){grab_bike=v.shown_bike;grab_w=sw;}}
            else have=grab_bike==v.shown_bike&&grab_w==sw&&grab.size()>=(size_t)sw*sh;}
        if(have)for(int r=0,down=(int)std::lround(kPhotoDown*cv.s);r<sh&&sy+down+r<wh;r++){uint32_t*d=&cv.px[(size_t)(sy+down+r)*ww+sx];const uint32_t*src=&grab[(size_t)(sh-1-r)*sw];for(int c=0;c<sw;c++)d[c]=src[c]|0xFF000000u;}}
    *pixels=cv.px.data();*w=ww;*h=wh;*x=0;*y=0;*dw=ww;*dh=wh;return 1;}

void start(int mode){
    S=Series{};S.mode=mode;S.seed=(GetTickCount64()|1)*0x9E3779B97F4A7C15ull;rng_state=S.seed|1;
    if(mode==CHAMP){for(int r=0;r<3;r++){int a=(int)(rng()%3),b=(a+1+(int)(rng()%2))%3;S.course[2*r]=3*r+std::min(a,b);S.course[2*r+1]=3*r+std::max(a,b);}
        rrpc::random_series(S.seed);}
    else if(mode==BRAWL||mode==BIGGAME||mode==THRASH){rrpc::random_series(0);if(mode==BIGGAME)bg_open();}
    else{S.level=1;S.wanted_course=(int)(rng()%3);if(const char*e=std::getenv("RR_WANTED_COURSE"))S.wanted_course=std::clamp(std::atoi(e),0,2);rrpc::random_series(0);   // RR_WANTED_COURSE: tests
        if((word(RANK_DESC)&0xFF)==3)S.rank=std::clamp((int)byte_at(RANK_DESC+3),0,2);}   // the page's Rank row (the difficulty)
    psx_mod_counter_add(mode==CHAMP?"rr.solo.champ_start":mode==BRAWL?"rr.solo.brawl_start":mode==BIGGAME?"rr.solo.big_start":mode==THRASH?"rr.solo.thrash_start":"rr.solo.wanted_start",1);
}
void tt_restore();void tt_words_off();
void bg_masks(bool open);
void stop(){bg_masks(false);if(S.mode)psx_mod_counter_add("rr.solo.stop",1);S=Series{};rrpc::random_series(0);tt_restore();tt_words_off();}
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
// Brawl (owner, 15 Dec: "Brawl does sound like a good idea ... everything looks pristine ... a true
// expansion of the main game ... they race correctly"): the Solo page's extra row is Brawl while Wanted
// is hidden. A Brawl race is the game's own Time Trial race to the line with the riders racing as the
// game rides them (nothing of the chase): the score is the game's own takedown count (0x800D81F1,
// Player 1's knock-offs, the byte Wanted counts) times kKoPoints plus a bonus for his place over the
// line, the best per course kept in launcher.ini [solo] brawl_best_<race id>. Rank (the bikes) and
// Course are the player's; Race Options is hidden (opponents, traffic and cops on). A race never has
// more than 16 riders (BRAWL-PLAN.md: the race records end where the race config starts).
// Brawl HIDDEN (owner, 16 Dec ~14:14: "hide Brawl for now, since big game seems to have taken priority"): its code is kept.
constexpr bool kBrawlShown=false;
// Thrash (owner, 27 Dec: "a solo thrash mode ... like time trial but allows you to have an actual race like the
// jailbreak mode instead of being timed"): one race against the game's fifteen riders, no clock, no career. It is the
// game's plain pack race (kBgRace, as Big Game's): the position on screen, the gang riders, results with places.
// Rank, Bike, Course and Race Options (traffic, cops, Random riders) are the player's; Opponents is always On. Its
// choices are its own (thrash_own) and Time Trial's go back when it is left; the best place per course is kept in
// launcher.ini [solo] thrash_best_<race id>.
constexpr bool kThrashShown=true;
constexpr int kRowMode=kWantedShown?WANTED:kBrawlShown?BRAWL:kThrashShown?THRASH:BIGGAME;   // the mode the Solo page's extra row starts
static_assert(kBigGameShown==(kRowMode!=BIGGAME),"Big Game needs exactly one row");
bool pack_mode(){return S.mode==BIGGAME||S.mode==THRASH;}   // raced as the game's plain pack race (kBgRace)
constexpr int kKoPoints=100,kPlaceBonus=20;         // bonus: kPoints[place] x kPlaceBonus (1st 300 ... 10th 20)
constexpr unsigned SUB_RECS=9;
constexpr uint32_t L_MORE=0x801FB180,H_MORE=0x801FB190,L_CHAMP=0x801FB200,H_CHAMP=0x801FB210,
    L_WANTED=0x801FB280,H_WANTED=0x801FB290,INFO=0x801FB300,INFO_END=0x801FB440;
constexpr uint16_t LABEL_A=68,LABEL_B=70,RACE_HELP=60;   // RACE_HELP: the Time Trial page's Race row help
// Wanted's page words (Difficulty for Rank, wanted_page): 0x801FAE00-0x801FAF30, free in the frontend
// past the Solo page's block (0x801FA800-0x801FAD38); cleared when Wanted stops.
constexpr uint32_t D_WORDS=0x801FAE00,D_END=0x801FAF30,D_HARD=D_WORDS,D_MEDIUM=D_WORDS+16,D_EASY=D_WORDS+32,
    D_HARD_UP=D_WORDS+48,D_MEDIUM_UP=D_WORDS+64,D_EASY_UP=D_WORDS+80,D_LABEL=D_WORDS+96,D_INFO=D_WORDS+112,D_HELP=D_WORDS+128,
    T_WEAPON=D_WORDS+240,T_WEAPON_NOW=T_WEAPON+16,T_RIDERS=T_WEAPON+32,T_RIDERS_NOW=T_WEAPON+48;   // Thrash: two more lines beside its rows (thrash_info)
constexpr uint16_t TROPHY_LABEL=64;   // the Trophy Room row and its help (65): Riders and Weapon in Thrash
constexpr uint16_t RANK_LABEL=35,RANK_INFO=24;   // the Time Trial page's Rank row (help: 36) and the info panel's "Rank:"
bool ours=false,sub=false,sub_want=false,light_mode_row=false;uint8_t written[RECS*REC+16];
const char kMarker[]="RR-SOLO-ROWS";   // after the records: our block
bool stock_ok(){return word(SOLO_PAGE+0x10)==SOLO_STOCK&&half(SOLO_PAGE+8)==STOCK_RECS&&half(SOLO_STOCK+4*REC+8)==12&&half(SOLO_STOCK+4*REC+18)==7&&half(SOLO_STOCK+4*REC+20)==47&&half(SOLO_STOCK+2*REC+20)==43&&half(SOLO_STOCK+5*REC+8)==16;}
bool on_ours(){return word(PAGE_PTR)==SOLO_PAGE&&word(SOLO_PAGE+0x10)==TABLE&&half(SOLO_PAGE+8)==(sub?SUB_RECS:RECS);}
const char*const kModeHelp[2]={
    "Six races at three ranks against the same fifteen riders. Points for the top ten; most points wins.",
    "Police on your tail and no finish line. Ride anywhere, stay on the bike. The longer you last, the hotter."};
const char kBigHelp[]="Race for cash and buy better bikes. Top three qualifies a course; qualify them all to move up.";
const char kBrawlHelp[]="Knock riders off on the way to the line. Points for every knock-off, and a bonus for your place.";
const char kThrashHelp[]="One race against the whole pack. No clock and no career: first over the line wins.";
const char kMoreHelp[]="Two more ways to ride: a six-race Championship, or Wanted, an endless run from the police.";
// Guest text: written only when it differs.
void put_text(uint32_t at,const char*t,uint32_t cap){
    const size_t n=std::min<size_t>(std::strlen(t),cap-1);
    for(size_t i=0;i<=n;i++){const uint8_t b=i<n?(uint8_t)t[i]:0;if(byte_at(at+(uint32_t)i)!=b)psx_mod_write_byte(at+(uint32_t)i,b);}
}
// A string id pointed at our words while wanted, its own pointer back after (only if it is still ours:
// the race loads its own table in the same place).
struct StrOver{uint16_t sid;uint32_t orig=0,text=0;bool on=false;};
StrOver over[14]={{LABEL_A},{(uint16_t)(LABEL_A+1)},{LABEL_B},{(uint16_t)(LABEL_B+1)},{RACE_HELP},{RANK_LABEL},{(uint16_t)(RANK_LABEL+1)},{RANK_INFO},{0},{44},{46},{67},{TROPHY_LABEL},{(uint16_t)(TROPHY_LABEL+1)}};   // [8] Big Game: the Bike row's help (its id read from the page); [9] [10] Jail Break's and Five-O's help on the Solo page; [11] Thrash: the Race Options row's help; [12] [13] Thrash: its Riders and Weapon rows
void str_over(StrOver&o,uint32_t text){   // text 0: not wanted
    if(!o.sid){o.on=false;return;}
    const uint32_t t=word(STRINGS);if(!range(t,4u*o.sid+4)){o.on=false;return;}
    const uint32_t a=t+4u*o.sid,now=word(a);
    const bool mine=(now>=L_MORE&&now<INFO_END)||(now>=D_WORDS&&now<D_END);   // one of our words (a table that kept them)
    if(text){if((!o.on||(now!=o.text&&now!=text))&&!mine)o.orig=now;o.on=true;o.text=text;if(now!=text)psx_mod_write_word(a,text);}
    else if(o.on||mine){if(mine&&o.orig&&!((o.orig>=L_MORE&&o.orig<INFO_END)||(o.orig>=D_WORDS&&o.orig<D_END)))psx_mod_write_word(a,o.orig);o.on=false;}
}
// Five rows leave the help box five lines; Jail Break's help is seven and ran over the button prompts. While the
// rows show, a help text that is too long ends at its last whole sentence that fits (the game's own words).
void short_help(StrOver&o,uint32_t buf){
    constexpr size_t kFit=105;const uint32_t t=word(STRINGS);if(!range(t,4u*o.sid+4))return;
    const uint32_t src=o.on?o.orig:word(t+4u*o.sid);if(!range(src,256)||(src>=L_MORE&&src<INFO_END))return;
    const char*s=guest_text(src);const size_t n=strnlen(s,256);if(n<=kFit||n>=256)return;
    size_t cut=0;for(size_t i=0;i<kFit;i++)if((s[i]=='.'||s[i]=='!'||s[i]=='?')&&s[i+1]==' ')cut=i+1;
    if(cut<20)return;char b[112];std::memcpy(b,s,cut);b[cut]=0;put_text(buf,b,sizeof b);str_over(o,buf);
}
bool rows_raced=false;   // a race has run since the rows were last put in (its leftovers may be in the block)
void build(bool submenu){
    uint8_t*t=written;const uint8_t*s=ram()+(SOLO_STOCK&RR_RAM_MASK);std::memset(t,0,sizeof written);
    auto put16=[](uint8_t*r,unsigned off,int v){const int16_t x=(int16_t)v;std::memcpy(r+off,&x,2);};
    auto get16=[](const uint8_t*r,unsigned off){int16_t x;std::memcpy(&x,r+off,2);return (int)x;};
    auto row=[&](uint8_t*r,const uint8_t*place,uint16_t label){std::memcpy(r,s+4*REC,REC);
        put16(r,38,get16(place,38));put16(r,50,get16(place,50));put16(r,20,label);std::memcpy(r+40,"BTNN",4);put16(r,10,0);};
    unsigned n;
    if(!submenu){std::memcpy(t,s,STOCK_RECS*REC);
        uint8_t r10[REC];std::memcpy(r10,s+4*REC,REC);put16(r10,38,get16(r10,38)+20);put16(r10,50,get16(r10,50)+20);
        row(t+ROW_MORE*REC,r10,LABEL_A);put16(t+5*REC,18,get16(s+5*REC,18)+6);
        if(kBigGameShown){uint8_t r11[REC];std::memcpy(r11,s+4*REC,REC);put16(r11,38,get16(r11,38)+40);put16(r11,50,get16(r11,50)+40);
            row(t+ROW_BIG*REC,r11,LABEL_B);put16(t+5*REC,18,get16(s+5*REC,18)+26);}
        n=RECS;}
    else{std::memcpy(t,s,2*REC);row(t+2*REC,s+2*REC,LABEL_A);row(t+3*REC,s+3*REC,LABEL_B);
        std::memcpy(t+4*REC,s+5*REC,5*REC);put16(t+4*REC,18,get16(s+5*REC,18)-40);n=SUB_RECS;}
    std::memcpy(t+RECS*REC,kMarker,sizeof kMarker);
    for(unsigned i=0;i<sizeof written;i++)if(byte_at(TABLE+i)!=t[i])psx_mod_write_byte(TABLE+i,t[i]);
    // The lit row: the mode's row when back from its page, else the row the game had lit.
    const uint16_t had=half(SOLO_PAGE+4);
    psx_mod_write_half(SOLO_PAGE+4,(uint16_t)(submenu?(S.mode==WANTED||last_mode==WANTED?3:2):(light_mode_row?(kBigGameShown&&last_mode==BIGGAME?ROW_BIG:ROW_MORE):had>=STOCK_RECS?ROW_MORE:had)));
    light_mode_row=false;
    psx_mod_write_word(SOLO_PAGE+0x10,TABLE);psx_mod_write_half(SOLO_PAGE+8,(uint16_t)n);
    ours=true;sub=submenu;psx_mod_counter_add(submenu?"rr.solo.submenu":"rr.solo.rows_in",1);
}
// The Solo page's picture for Big Game (owner, 17 Dec: "it uses the time trial image ... head to head one"): our
// rows are copies of the Time Trial row, so the game shows its stopwatch for them; while the Big Game row is lit the
// picture slot shows the disc's head-to-head still (/DATA/FE/MODEH2H.STR, owner_assets RR_ART_SKULLS) instead.
// Thrash shows a gang (ALIAS, RR_ART_GANG) on its row and on its own page's rows but Bike and Course, where Time Trial has the stopwatch.
bool th_info_row(unsigned lit);
std::atomic<int> solo_pic{0};   // 0 the game's own, 1 head to head, 2 a gang
void solo_page(){
    struct Pub{int v=0;~Pub(){solo_pic.store(v);}}pub;
    if(S.mode==THRASH&&word(PAGE_PTR)==TT_PAGE&&th_info_row(half(TT_PAGE+4)))pub.v=2;
    uint8_t*block=ram()+(TABLE&RR_RAM_MASK);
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
            if(!sub){const unsigned lit=half(SOLO_PAGE+4);if((kBigGameShown||kRowMode==BIGGAME)&&lit==(kBigGameShown?ROW_BIG:ROW_MORE))pub.v=1;else if(kRowMode==THRASH&&lit==ROW_MORE)pub.v=2;}
            if(kRowMode==BIGGAME&&!kChampionship){put_text(L_WANTED,"Big Game (Beta)",16);put_text(H_WANTED,kBigHelp,112);}
            else if(kRowMode==BRAWL&&!kChampionship){put_text(L_WANTED,"Brawl",16);put_text(H_WANTED,kBrawlHelp,112);}
            else if(kRowMode==THRASH&&!kChampionship){put_text(L_WANTED,"Thrash",16);put_text(H_WANTED,kThrashHelp,112);}
            else{put_text(L_WANTED,"Wanted",16);put_text(H_WANTED,kModeHelp[1],112);}
            if(kChampionship){
                put_text(L_MORE,"More Modes",16);put_text(H_MORE,kMoreHelp,112);
                put_text(L_CHAMP,"Championship",16);put_text(H_CHAMP,kModeHelp[0],112);
                str_over(over[0],sub?L_CHAMP:L_MORE);str_over(over[1],sub?H_CHAMP:H_MORE);
                str_over(over[2],sub?L_WANTED:0);str_over(over[3],sub?H_WANTED:0);
            }else{str_over(over[0],L_WANTED);str_over(over[1],H_WANTED);
                if(kBigGameShown){put_text(L_CHAMP,"Big Game (Beta)",16);put_text(H_CHAMP,kBigHelp,112);str_over(over[2],L_CHAMP);str_over(over[3],H_CHAMP);}
                else{str_over(over[2],0);str_over(over[3],0);}
                if(kBigGameShown){short_help(over[9],H_MORE);short_help(over[10],INFO);}}   // both free on this page (More Modes parked; INFO is the modes' page's)
        }
        return;
    }
    for(int k=0;k<4;k++)str_over(over[k],0);
    str_over(over[9],0);str_over(over[10],0);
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
// Big Game holds the rank and the bike too, so both go back with the rest (19 Dec).
struct TtSaved{bool on=false,all=false;uint8_t rank,fe_rank,course,fe_course,opt[3],fe_opt[3],bike_row,bike;} tt_saved;
bool tt_lists(){return (word(RANK_DESC)&0xFF)==3&&(word(COURSE_DESC)&0xFF)==15;}
constexpr uint32_t BIKE_ROW=0x80086D33,P1_BIKE=0x800D81D8+7;   // the Time Trial page's Bike row index (0-11; the page sets the bike from it as it opens), the race's bike id
// Big Game's shop is the game's own Bike row: its list (descriptor 0x800880B8: +0 the count, +3 the index,
// +4 the list; 12-byte entries {4, bike id, flags, rank mask, ...}, as the Course list, demo_courses.cpp) offers
// a rank's four bikes; while Big Game's page shows, every entry's rank mask is opened (0x3F, as the demo
// courses), so Left / Right steps all twelve with the game's own picture, stats, name and help; put back after.
constexpr uint32_t BIKE_DESC=0x800880B8;
void bg_masks(bool open){
    if(open){if(bg_mask_list)return;const uint32_t list=word(BIKE_DESC+4);const int n=byte_at(BIKE_DESC);
        if(n<4||n>24||!range(list,12u*n))return;
        for(int i=0;i<n;i++){bg_mask_saved[i]=byte_at(list+12*i+3);if(byte_at(list+12*i+3)!=0x3F)psx_mod_write_byte(list+12*i+3,0x3F);}
        bg_mask_list=list;bg_mask_n=n;psx_mod_counter_add("rr.solo.big_shop_open",1);return;}
    if(!bg_mask_list)return;
    if(frontend()&&word(BIKE_DESC+4)==bg_mask_list)for(int i=0;i<bg_mask_n;i++)if(byte_at(bg_mask_list+12*i+3)==0x3F)psx_mod_write_byte(bg_mask_list+12*i+3,bg_mask_saved[i]);
    bg_mask_list=0;psx_mod_counter_add("rr.solo.big_shop_back",1);
}
void tt_save(){
    tt_saved=TtSaved{};if(!tt_lists())return;
    tt_saved.rank=byte_at(RANK_DESC+3);tt_saved.fe_rank=byte_at(FE+4);tt_saved.course=byte_at(COURSE_DESC+3);tt_saved.fe_course=byte_at(FE+8);
    for(int i=0;i<3;i++){tt_saved.opt[i]=byte_at(OPTIONS+8*i+3);tt_saved.fe_opt[i]=byte_at(FE+9+i);}
    tt_saved.bike_row=byte_at(BIKE_ROW);tt_saved.bike=byte_at(P1_BIKE);
    tt_saved.on=true;
}
uint32_t rec_block=0;   // the Time Trial record block held during a mode's race (records_hold), 0 none
void tt_restore(){
    if(!tt_saved.on)return;tt_saved.on=false;if(!frontend()||!tt_lists())return;
    if(!rec_block)rrpc::demo_forget();
    if(tt_saved.all){psx_mod_write_byte(RANK_DESC+3,tt_saved.rank);psx_mod_write_byte(FE+4,tt_saved.fe_rank);psx_mod_write_byte(BIKE_ROW,tt_saved.bike_row);psx_mod_write_byte(P1_BIKE,tt_saved.bike);}
    // The course list follows the rank: the saved course if the rank is still the saved one, else the
    // rank's first course, as the game itself does when the rank changes.
    const uint8_t rank=byte_at(RANK_DESC+3),course=rank==tt_saved.rank?tt_saved.course:(uint8_t)(3*rank);
    psx_mod_write_byte(COURSE_DESC+3,course);psx_mod_write_byte(FE+8,rank==tt_saved.rank?tt_saved.fe_course:(uint8_t)(56+course));
    for(int i=0;i<3;i++){const uint32_t d=OPTIONS+8*i;if((word(d)&0xFFFFFF)!=(0x000702u|(uint32_t)(0x0B+i)<<16))continue;
        psx_mod_write_byte(d+3,tt_saved.opt[i]);psx_mod_write_byte(FE+9+i,tt_saved.fe_opt[i]);}
    psx_mod_counter_add("rr.solo.tt_restored",1);
}
// Thrash's own choices (rank, bike, course, traffic, cops), kept while the game runs: put on its page as it opens and
// noted while it shows, so neither mode changes the other's. The first time it opens on Time Trial's rank, bike and
// course, with traffic and cops on.
constexpr uint32_t OPTIONS_PAGE=0x8009912C;   // the page's Race Options list: record 2 is the Opponents row
constexpr uint32_t HELP_PAGE=0x80099488;      // Help (Menu Controls): it draws over the page too
bool over_page(){const uint32_t p=word(PAGE_PTR);return p==OPTIONS_PAGE||p==HELP_PAGE;}
struct ThrashOwn{bool on=false;uint8_t rank,fe_rank,course,fe_course,bike_row,bike,opt[3],fe_opt[3];} thrash_own;
bool option_ok(int i){return (word(OPTIONS+8*i)&0xFFFFFF)==(0x000702u|(uint32_t)(0x0B+i)<<16);}
// How many ride (the page's Riders row; owner, 28 Dec: "an option in the menu like weapon"), kept in launcher.ini [solo]
// thrash_riders. More than the disc's 16 need the extra memory (thrash_field.cpp).
constexpr int kFields[]={16,24,32,48,64,100},kFieldCount=6;
int field_at=-1;
int field_pick(){
    if(field_at<0){const int n=setting(L"thrash_riders",16);field_at=0;for(int i=0;i<kFieldCount;i++)if(kFields[i]==n)field_at=i;}
    return field_at;
}
void field_step(int by){
    field_at=(field_pick()+(by<0?kFieldCount-1:1))%kFieldCount;save_setting(L"thrash_riders",kFields[field_at]);rrpc::menu_move_sound();psx_mod_counter_add("rr.solo.thrash_riders_set",1);
}
// The starting weapon (owner, 28 Dec: "its own row"), kept in launcher.ini [solo] thrash_weapon: 0-8 by HUD icon, 9 none.
// Until one is picked it is what the rider's gang gives: a Kaffe rider the billy club (the metal bar), a DeSade nothing.
// The one picked takes the place of the gang's, as in Big Game (race_tick).
int weapon_at=-2;
int weapon_now(){
    if(weapon_at<-1){const int n=setting(L"thrash_weapon",-1);weapon_at=n>=0&&n<=9?n:-1;}
    if(weapon_at>=0)return weapon_at;
    const int bike=byte_at(P1_BIKE);return bike>=9&&bike<18?2:9;
}
void weapon_step(int by){weapon_at=(weapon_now()+(by<0?9:1))%10;save_setting(L"thrash_weapon",weapon_at);rrpc::menu_move_sound();psx_mod_counter_add("rr.solo.thrash_weapon_set",1);}
// The best place on a course, for each number of riders on its own (16: the key it always had).
void best_key(wchar_t(&key)[32],int race){const int n=rrpc::thrash_riders();if(n==16)std::swprintf(key,32,L"thrash_best_%d",race);else std::swprintf(key,32,L"thrash_best_%d_of_%d",race,n);}
void thrash_put(){
    if(!tt_lists())return;auto put=[](uint32_t a,uint8_t v){if(byte_at(a)!=v)psx_mod_write_byte(a,v);};
    if(thrash_own.on){const ThrashOwn&t=thrash_own;put(RANK_DESC+3,t.rank);put(FE+4,t.fe_rank);put(COURSE_DESC+3,t.course);put(FE+8,t.fe_course);put(BIKE_ROW,t.bike_row);put(P1_BIKE,t.bike);}
    for(int i=0;i<3;i++)if(option_ok(i)){put(OPTIONS+8*i+3,thrash_own.on?thrash_own.opt[i]:0);put(FE+9+i,thrash_own.on?thrash_own.fe_opt[i]:1);}
}
void thrash_hold(){   // its page or Race Options: opponents on, the rest noted
    if(!tt_lists())return;
    if(option_ok(0)){if(byte_at(OPTIONS+3)!=0)psx_mod_write_byte(OPTIONS+3,0);if(byte_at(FE+9)!=1)psx_mod_write_byte(FE+9,1);}
    ThrashOwn&t=thrash_own;t.on=true;t.rank=byte_at(RANK_DESC+3);t.fe_rank=byte_at(FE+4);t.course=byte_at(COURSE_DESC+3);t.fe_course=byte_at(FE+8);
    t.bike_row=byte_at(BIKE_ROW);t.bike=byte_at(P1_BIKE);for(int i=0;i<3;i++){t.opt[i]=byte_at(OPTIONS+8*i+3);t.fe_opt[i]=byte_at(FE+9+i);}
}
void hold_tt_page(){
    if(S.mode==THRASH){if(word(PAGE_PTR)==TT_PAGE||word(PAGE_PTR)==OPTIONS_PAGE)thrash_hold();return;}
    if(!S.mode||S.over||word(PAGE_PTR)!=TT_PAGE)return;
    if(!tt_lists())return;   // not the lists this was written for
    if(S.mode==WANTED){const int r=byte_at(RANK_DESC+3);if(r>=0&&r<=2&&r!=S.rank){S.rank=r;psx_mod_counter_add("rr.solo.wanted_difficulty",1);}}
    if(S.mode==BIGGAME){   // Rank = the level's, Course = the level's pick, Bike = the one shown; opponents, traffic, cops on
        const int course=bg_course();   // Rank and Bike: the menu driver's, with the game's own presses (bg_pad)
        // The beta courses (9-14) carry White Knuckle's id; demo_courses.cpp sets their own when the race is set up.
        const int shown=bg_shown_course();if(byte_at(COURSE_DESC+3)!=shown)psx_mod_write_byte(COURSE_DESC+3,(uint8_t)shown);
        {const uint8_t id=(uint8_t)(56+shown);if(byte_at(FE+8)!=id)psx_mod_write_byte(FE+8,id);}
        for(int i=0;i<3;i++){const uint32_t d=OPTIONS+8*i;if((word(d)&0xFFFFFF)!=(0x000702u|(uint32_t)(0x0B+i)<<16))continue;
            if(byte_at(d+3)!=0)psx_mod_write_byte(d+3,0);if(byte_at(FE+9+i)!=1)psx_mod_write_byte(FE+9+i,1);}
        return;}
    if(S.mode==BRAWL){   // Rank and Course are the player's; opponents, traffic and cops on (Race Options hidden)
        for(int i=0;i<3;i++){const uint32_t d=OPTIONS+8*i;if((word(d)&0xFFFFFF)!=(0x000702u|(uint32_t)(0x0B+i)<<16))continue;
            if(byte_at(d+3)!=0)psx_mod_write_byte(d+3,0);if(byte_at(FE+9+i)!=1)psx_mod_write_byte(FE+9+i,1);}
        return;}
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
struct Seen{uint16_t seat;bool fin;uint32_t time;int place;};Seen seen[128];int nseen=0,p1_place=0;uint8_t p1_status=0;uint32_t race_clock=0;bool raced=false;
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
// Brawl's race (one player, Time Trial, racing or paused): its line in the HUD.
bool hud_brawl(){if(S.mode!=BRAWL||S.over||rrpc::netplay())return false;const uint32_t cfg=word(CFG);
    return range(cfg,0x44)&&(byte_at(cfg)==1||byte_at(cfg)==3)&&byte_at(cfg+4)==4&&word(cfg+0x30)==1;}
// Big Game's Gauntlet, racing: its clock on the HUD.
int bg_course();extern bool bg_out_of_time;extern uint64_t bg_gt_ms;
bool hud_gauntlet(){if(S.mode!=BIGGAME||rrpc::netplay()||bg_course()!=kBgGauntlet)return false;const uint32_t cfg=word(CFG);
    return range(cfg,0x44)&&(byte_at(cfg)==1||byte_at(cfg)==3)&&byte_at(cfg+0x40)==kBgGauntlet;}
// Brawl's results (flag 6, the race scored): its line in the game's results box.
bool hud_brawl_results(){if(S.mode!=BRAWL||!S.last_brawl||rrpc::netplay())return false;const uint32_t cfg=word(CFG);
    return range(cfg,0x44)&&byte_at(cfg)==6&&byte_at(cfg+4)==4&&word(cfg+0x30)==1;}
uint64_t skull_until=0;                   // a knock-off: the game's skull may show until then
char msg[40]="";uint64_t msg_until=0;bool sound_due=false;
void say(const char*t){std::snprintf(msg,sizeof msg,"%s",t);msg_until=GetTickCount64()+2600;}
// Big Game's Gauntlet counts down in the centre the way Jail Break's does (owner, 16 Dec: "the gauntlet in the
// jailbreak mode just has a timer that ticks down in the middle"). The race HUD's clock (0x80063530, called from
// 0x8005EDB8) counts down when the race mode (cfg+4) is 0x24, the Gauntlet mission's (Time Trial + mission), or
// 0x2C, showing the limit *0x8005ACC8 (1/300 s; race init sets it from cfg+8 seconds x 300) less the race time
// cfg+0x10, held at 0. Only while the HUD draws, the mode reads 0x24 and the limit is ours; both go back after it,
// so everything else in the race stays Big Game's Time Trial.
constexpr uint32_t GT_LIMIT=0x8005ACC8;uint32_t gt_cfg=0,gt_limit=0;uint8_t gt_mode=0;
bool hud_gauntlet();
constexpr uint32_t kGrey=0x00808080u,kRed=0x00303090u,kGold=0x002090A0u;   // the race font's colours: 0x00BBGGRR
void gt_flip_on(){gt_cfg=0;if(!hud_gauntlet()||!race_hud_code())return;const uint32_t cfg=word(CFG);if(byte_at(cfg+4)!=kBgRace)return;
    gt_cfg=cfg;gt_mode=kBgRace;gt_limit=word(GT_LIMIT);psx_mod_write_byte(cfg+4,0x24);psx_mod_write_word(GT_LIMIT,(uint32_t)kBgGauntletSecs*300u);}
// Out of time, the game's own way: past the limit, the race overlay ends a rider's race with status (record +0x27)
// 0xFA, out of time (0x800B9AB0-0x800B9AB8; the Gauntlet mission (mode 0x24) and Time Trial's own 30:00 limit).
// Big Game counts it as a wreck (repairs).
extern bool bg_wreck_due;
void gt_wreck(CPUState*c){
    (void)c;if(!bg_wreck_due||!hud_gauntlet())return;bg_wreck_due=false;
    const uint32_t p1=rider_at(0),rec=p1?word(p1+0x43C):0;if(!range(rec,0x30)||byte_at(rec+0x27)>=248)return;
    psx_mod_write_byte(rec+0x27,0xFA);psx_mod_counter_add("rr.solo.big_gauntlet_time_out",1);
}
void gt_flip_off(){if(!gt_cfg)return;if(byte_at(gt_cfg+4)==0x24)psx_mod_write_byte(gt_cfg+4,gt_mode);psx_mod_write_word(GT_LIMIT,gt_limit);gt_cfg=0;}
constexpr uint32_t P1_BLOCK=0x800D81D8,P1_TAKEDOWNS=0x800D81F1,KO_TABLE=0x800CD548,P1_NITROS=0x800D81EC;
// The race's nitro lights are the game's own (0x80062368): the bike's own nitros go dark from the left, as they are back in the next
// race; the bought ones drop off the right end.
void hud_enter(){
    gt_flip_on();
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
    gt_flip_off();gt_wreck(c);
    if(hud_rec){psx_mod_write_word(hud_rec+0x28,hud_finish);hud_rec=0;}
    if(hud_brawl()&&race_hud_code()&&c){
        // Brawl: the course record clock and its splits (top right) mean nothing here and make way for
        // the knock-offs, right-aligned in the race font top right; gold for a moment
        // after each one. The game's own race clock, place, route signs and finish stay as they are.
        const uint32_t font=word(0x8005AD2C),ot=word(0x8005B590);if(font>8||!range(ot,4))return;
        hide_tt_clock();
        static int shown=0;static uint64_t flash_until=0;const uint64_t now=GetTickCount64();
        if(S.ko!=shown){if(S.ko>shown)flash_until=now+1500;shown=S.ko;}
        char line[32];std::snprintf(line,sizeof line,"Knock-offs %d",S.ko);
        // Right edge x 336 (the game's own top-right box, Donut Patrol's distance, ends there; the record
        // clock's 358 is past the edge of a Time Trial screen); y 46 (the hidden splits' row: the font draws
        // above its y) puts it level with the nitro box.
        hud_line(c,font,ot,0,line,336,46,2,now<flash_until?kGold:kGrey);
        psx_mod_counter_add("rr.solo.brawl_hud",1);
        return;}
    if(hud_gauntlet()&&race_hud_code()&&c){   // the Gauntlet: the centre clock counts down (gt_flip_on); no record clock
        hide_tt_clock();psx_mod_counter_add("rr.solo.big_gauntlet_hud",1);return;}
    if(hud_brawl_results()&&race_hud_code()&&c){
        // The results box (the game's: RACE RESULTS, the best time, Player 1's row): the knock-offs and
        // points under Player 1's row, gold for a new best.
        const uint32_t font=word(0x8005AD2C),ot=word(0x8005B590);if(font>8||!range(ot,4))return;
        char line[32];std::snprintf(line,sizeof line,"Knock-offs %d   %d points",S.last_ko,S.last_score);
        hud_line(c,font,ot,0,line,176,101,1,S.new_best?kGold:kGrey);
        if(S.new_best)hud_line(c,font,ot,1,"New best!",176,119,1,kGold);
        psx_mod_counter_add("rr.solo.brawl_results",1);
        return;}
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
        if(!kept.saved_on){std::memcpy(kept.saved,ram()+(P1_BLOCK&RR_RAM_MASK),sizeof kept.saved);kept.saved_on=true;kept.restore_until=0;}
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
    static const unsigned kBytes[]={0x0C,0x0D,0x0E,0x0F,0x10,0x11,0x12,0x13,0x14};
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
// Brawl keeps out of Time Trial's records (no seepage, owner 24 Nov): the Trophy Room's table
// (0x80053A88, one block of 0xB0 bytes a course from race 56: four best-split words, then eight rows of
// 20 bytes, a 12-byte name, +12 the time in 1/300 s, +16 the bike and options). At a Brawl race's first
// frame the course's block is copied; while it races and its results show, the eighth time is 1 (no
// time beats it, so no New Record and no name), and back on the mode's page the block is put back as it was.
constexpr uint32_t TT_RECORDS=0x80053A88,TT_BLOCK=0xB0;constexpr unsigned TT_ROWS=8;
uint8_t rec_copy[TT_BLOCK];   // held while rec_block (above tt_restore) is set
bool records_block_ok(uint32_t b){
    if(!range(b,TT_BLOCK))return false;uint32_t last=0;
    for(unsigned r=0;r<TT_ROWS;r++){const uint32_t row=b+16+20*r,t=word(row+12);const char*n=guest_text(row);
        if(!n[0]||(uint8_t)n[0]<32||t<last||t>0x200000)return false;last=t;}
    return true;
}
void records_hold(int race){
    if(!rec_block){if(race<56||race>70)return;const uint32_t b=TT_RECORDS+(uint32_t)(race-56)*TT_BLOCK;
        if(!records_block_ok(b)){psx_mod_counter_add("rr.solo.brawl_records_unknown",1);return;}
        std::memcpy(rec_copy,ram()+(b&RR_RAM_MASK),TT_BLOCK);rec_block=b;psx_mod_counter_add("rr.solo.brawl_records_held",1);}
    const uint32_t t=rec_block+16+20*(TT_ROWS-1)+12;if(word(t)!=1)psx_mod_write_word(t,1);
}
// The menus ask again as they come back (the name page): kept until the mode's page is back, or 20 s.
void records_back(){
    if(!rec_block)return;static uint64_t since=0;const uint64_t now=GetTickCount64();
    if(word(PAGE_PTR)!=TT_PAGE){if(!since)since=now;if(now-since<20000)return;}
    since=0;
    for(unsigned i=0;i<TT_BLOCK;i++)if(byte_at(rec_block+i)!=rec_copy[i])psx_mod_write_byte(rec_block+i,rec_copy[i]);
    rec_block=0;psx_mod_counter_add("rr.solo.brawl_records_back",1);
}
// Player 1's place among the fifteen riders (the place byte counts the game's two cops too): the riders over the line
// before him, or still ahead of his last place when he was not over it. 0 is first.
int place_of(const Seen&me){
    int place=0;for(int i=0;i<nseen;i++){const Seen&a=seen[i];if(a.seat==0||(a.seat>=16&&!rrpc::field_riders()))continue;
        place+=a.fin?(!me.fin||a.time<me.time):(!me.fin&&a.place<p1_place);}
    return place;
}
bool loaded_race=false;   // quick resume brought a race of this mode back
int bg_ko_base=-1,slot_kos=0,slot_races=-1;uint64_t bg_gt_ms=0;bool bg_gt_fresh=false,bg_out_of_time=false,bg_wreck_due=false;
void race_tick(){
    const uint32_t cfg=word(CFG);if(!range(cfg,0x44))return;const int flag=byte_at(cfg);
    {static bool given=false;static uint32_t clock=0;const uint32_t t=word(cfg+0x10);
        static bool slot=false;   // back from quick resume: it goes on with what it had
        if(loaded_race){loaded_race=false;given=false;slot=true;}
        if(flag!=1&&flag!=3&&flag!=4)given=slot=false;else if(t<clock)given=false;clock=t;   // (4: the disc is late, the race goes on after it)
         // the race clock went back: started again from the pause menu (21 Dec: no chain then)
        if(flag!=1&&flag!=3){}
        else if(S.mode==THRASH&&!given&&flag==1&&!rrpc::netplay()){const uint32_t p1=rider_at(0),rec=p1?word(p1+0x43C):0;
            if(range(rec,0x30)&&slot){given=true;slot=false;}   // the weapons he had then stay his
            else if(range(rec,0x30)){given=true;const int w=weapon_now();const uint16_t have=half(rec+0x2C),want=(uint16_t)((have&~0x1FFu)|(w<9?1u<<w:0u));   // only the weapon on its row
                if(want!=have)psx_mod_write_half(rec+0x2C,want);psx_mod_counter_add("rr.solo.thrash_weapon",1);std::printf("rr-thrash: starts with %s (carried %03X, now %03X)\n",kBgWeapon[w],have,want);std::fflush(stdout);}}
        else if(S.mode==BIGGAME&&!given&&(flag==1||slot)&&!rrpc::netplay()){const uint32_t p1=rider_at(0),rec=p1?word(p1+0x43C):0;
            if(range(rec,0x30)){given=true;bg_ko_base=(uint8_t)(byte_at(P1_TAKEDOWNS)-(slot?slot_kos:0));bg_gt_ms=0;bg_gt_fresh=slot;bg_out_of_time=false;bg_wreck_due=false;
                // Only the run's own weapons (none: fists), in place of the one his gang gives (19 Dec), with their super hits;
                // and the bought nitros over the bike's own. The race reads his nitros at +0x350, its display the block's too,
                // which goes back as it was in the menus (run_restore), so none reach another mode.
                if(slot){slot=false;   // quick resume, in the middle of a race: it goes on with what it had then
                    if(!kept.saved_on){std::memcpy(kept.saved,ram()+(P1_BLOCK&RR_RAM_MASK),sizeof kept.saved);std::memset(kept.saved+0x0C,0,9);kept.saved_on=true;}kept.restore_until=0;
                    // A weapon stolen before the save counts once: not when that race was scored since (he may have bought it again).
                    // The All weapons cheat writes FFFF over the block's weapons: what he carries now then.
                    const unsigned now=half(rec+0x2C)&0x1FFu,block=half(P1_BLOCK+0x0C);
                    bg_run=BgRun{true,now,word(rec+0x30),(int8_t)byte_at(p1+0x350),word(P1_BLOCK+0x10),byte_at(P1_NITROS),block&0x1FFu,block>0x1FFu||slot_races!=C.races?now:block};
                    std::printf("rr-big: goes on with %03X, super %08X, nitros %d\n",bg_run.arms,bg_run.charge,bg_run.nitros);std::fflush(stdout);}
                else{const uint16_t have=half(rec+0x2C),want=(uint16_t)((have&~0x1FFu)|bg_arms());if(want!=have)psx_mod_write_half(rec+0x2C,want);psx_mod_counter_add("rr.solo.big_weapon",1);
                    uint32_t ch=0;for(int w=0;w<8;w++)if(bg_arms()>>w&1)ch|=C.charge&15u<<(4*w);psx_mod_write_word(rec+0x30,ch);
                    const int hand=byte_at(rec+0x2E);if(hand<9)psx_mod_write_byte(rec+0x2F,(uint8_t)bg_hits(ch,hand));
                    if(!kept.saved_on){std::memcpy(kept.saved,ram()+(P1_BLOCK&RR_RAM_MASK),sizeof kept.saved);kept.saved_on=true;}kept.restore_until=0;
                    const uint32_t bk=word(p1+0x22C);const int own=range(bk,0x1C0)?std::min<int>(byte_at(bk+0x1BD),16):0,nit=std::clamp(kBgNitroMax-own,0,C.nitros);   // eight at most, the bike's own first
                    psx_mod_write_byte(P1_NITROS,(uint8_t)nit);psx_mod_write_word(P1_BLOCK+0x10,ch);psx_mod_write_half(P1_BLOCK+0x0C,(uint16_t)bg_arms());psx_mod_write_byte(p1+0x350,(uint8_t)(own+nit));
                    bg_run=BgRun{true,bg_arms(),ch,own+nit,ch,nit,bg_arms(),bg_arms()};
                    std::printf("rr-big: carries %03X, super %08X, nitros %d and the bike's %d\n",bg_arms(),ch,nit,own);std::fflush(stdout);}
                if(!C.armed){C.armed=true;bg_save();}}}
        else if(S.mode==BIGGAME&&given&&bg_run.on&&!rrpc::netplay()){const uint32_t p1=rider_at(0),rec=p1?word(p1+0x43C):0;
            if(range(rec,0x34)&&!word(rec+0x28)&&byte_at(rec+0x27)<0xF8){   // until he is over the line or out: the game rides on for him then
                const unsigned a=half(rec+0x2C)&0x1FF;uint32_t h=word(rec+0x30);
                // A grab clears the weapon's four bits; for the Mace (8) the game's shift wraps to the Chain's (0x800C023C): put back.
                if(((a^bg_run.arms)&0x100)&&(a&bg_run.arms&1)&&!(h&15)&&(bg_run.charge&15)){h|=bg_run.charge&15;psx_mod_write_word(rec+0x30,h);
                    if(byte_at(rec+0x2E)==0)psx_mod_write_byte(rec+0x2F,(uint8_t)(h&15));psx_mod_counter_add("rr.solo.big_chain_kept",1);}
                bg_run.arms=a;bg_run.charge=h;bg_run.nitros=(int8_t)byte_at(p1+0x350);bg_run.had=word(P1_BLOCK+0x10);bg_run.bought=byte_at(P1_NITROS);bg_run.began=half(P1_BLOCK+0x0C)&0x1FFu;}}
        if(S.mode==BIGGAME&&(flag==1||flag==3||flag==6)&&!rrpc::netplay()){records_hold(56+bg_shown_course());   // no Time Trial records from Big Game
            // The Gauntlet's time is the race clock (300 a second), as shown; until the start it can still hold the last race's.
            if(flag==1&&given){const uint32_t clock=word(cfg+0x10);if(clock<1500)bg_gt_fresh=true;if(bg_gt_fresh)bg_gt_ms=clock*10ull/3;}
            if(bg_course()==kBgGauntlet&&byte_at(word(CFG)+0x40)==kBgGauntlet&&flag==1&&!bg_out_of_time&&bg_gt_ms>=kBgGauntletSecs*1000ull){bg_out_of_time=true;psx_mod_counter_add("rr.solo.big_gauntlet_time_up",1);
                // Out of time: you're wrecked on the spot (owner, 16 Dec: "if you run out of time, you should just stop and it
                // should just like wreck you"): done at the HUD's end, where the game can be called (gt_wreck).
                bg_wreck_due=true;}}}
    // Thrash: nothing reaches Time Trial's records (the beta courses use White Knuckle's, demo_courses.cpp) or, through
    // the weapons he picks up, another mode (run_restore puts them back in the menus).
    if(S.mode==THRASH&&(flag==1||flag==3||flag==6)&&byte_at(cfg+4)==kBgRace&&!rrpc::netplay()){const int id=byte_at(cfg+0x40);records_hold(id>=56&&id<65?id:56);
        if(flag==1&&!kept.saved_on){std::memcpy(kept.saved,ram()+(P1_BLOCK&RR_RAM_MASK),sizeof kept.saved);kept.saved_on=true;kept.restore_until=0;}}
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
        const int field=rrpc::field_riders();
        nseen=0;for(int i=0;i<(field?field:16);i++){const uint32_t r=base+(uint32_t)i*0x448,rec=word(r+0x43C);if((field&&(i==16||i==17))||!range(rec,0x30))continue;
            const uint8_t pl=byte_at(rec+0x27);const uint32_t t=word(rec+0x28);Seen&s=seen[nseen++];s.seat=half(r+0xAC);s.fin=t!=0;s.time=t;
            if(!s.fin)s.place=pl<248?pl:99;}
        // Player 1's place stops at the line (owner, 23 Nov: a round read "12th": the old read was
        // another rider's record, and after the line the others pass the coasting bike).
        {const uint32_t rec=word(base+0x43C);if(range(rec,0x30)){if(!word(rec+0x28)&&byte_at(rec+0x27)<248)p1_place=byte_at(rec+0x27);p1_status=byte_at(rec+0x27);}}
        race_clock=word(cfg+0xC);raced=true;
        // Brawl: knock-offs this race, from the game's own takedown count (taken at the first racing frame).
        if(S.mode==BRAWL&&byte_at(cfg+4)==4&&word(cfg+0x30)==1){const uint8_t t=byte_at(P1_TAKEDOWNS);records_hold(byte_at(cfg+0x40));
            if(S.ko_base<0){if(flag==1){S.ko_base=t;S.ko=0;psx_mod_counter_add("rr.solo.brawl_race",1);}}
            else{const int k=(uint8_t)(t-(uint8_t)S.ko_base);if(k>S.ko&&k<64){S.ko=k;psx_mod_counter_add("rr.solo.brawl_ko",1);}}}
        // Wanted: time on the run, host time while racing (not while paused).
        if(S.mode==WANTED){static uint64_t last=0;const uint64_t now=GetTickCount64();
            if(flag==1&&last&&now-last<500)S.wanted_time+=(now-last)/1000.0;last=now;}
        // Rider names live in the race's string table: kept while racing for the standings.
        if(S.mode==CHAMP)for(unsigned seat=1;seat<16;seat++)if(S.names[seat].empty()){const int id=rrpc::random_seat_name(seat);const char*t=id>0?game_string(id):"";if(t[0]&&std::strlen(t)<24)S.names[seat]=t;}
        return;}
    if(flag!=1&&flag!=3&&flag!=6)S.ko_base=-1;   // quit or restarted: the next race counts afresh
    if(flag==6&&rec_block)records_hold(0);
    if(flag!=6||!raced)return;raced=false;
    if(!S.mode||S.over)return;
    if(byte_at(cfg+4)!=(pack_mode()?kBgRace:4)){psx_mod_counter_add("rr.solo.not_our_race",1);return;}
    if(S.mode==BIGGAME){
        Seen me{};bool have=false;for(int i=0;i<nseen;i++)if(seen[i].seat==0){me=seen[i];have=true;}
        const int place=place_of(me);
        const int L=std::clamp(C.level,0,kBgLevels-1),slot=std::clamp(bg_pick,0,bg_count(L)-1);
        const bool busted=p1_status==0xFE,wrecked=p1_status==0xFF,fin=have&&me.fin&&!busted&&!wrecked;
        const int kos=bg_ko_base>=0?std::clamp((int)(uint8_t)(byte_at(P1_TAKEDOWNS)-(uint8_t)bg_ko_base),0,63):0;bg_ko_base=-1;
        int delta=0;
        if(wrecked){delta=-(kBgBikes[std::max(C.bike,0)].price*kBgWreckPct/100);C.wrecks++;
            std::snprintf(bg_msg,sizeof bg_msg,"Wrecked! Repairs cost %s.",money(-delta));}
        else if(busted){C.busts++;delta=-(kBgMult[L]*(kBgFineBase[L]+C.busts*kBgFineStep[L]));
            std::snprintf(bg_msg,sizeof bg_msg,"Busted! The fine is %s.",money(-delta));}
        else if(bg_course()==kBgGauntlet&&(bg_out_of_time||(fin&&place>0))){delta=-(kBgBikes[std::max(C.bike,0)].price*kBgWreckPct/100);if(bg_out_of_time)C.wrecks++;
            std::snprintf(bg_msg,sizeof bg_msg,"%s Repairs cost %s. Try the Gauntlet again.",bg_out_of_time?"Out of time!":"Only a win gets you through.",money(-delta));}
        else if(fin&&L>=kBgMustWin&&place>0){delta=-(kBgBikes[std::max(C.bike,0)].price*kBgWreckPct/100);
            std::snprintf(bg_msg,sizeof bg_msg,"%s place: only a win counts here. Repairs cost %s.",ordinal(place+1),money(-delta));}
        else if(fin){delta=kBgPlacePay[std::min(place,14)]*kBgPay[L];
            const bool q=L>=kBgMustWin?place==0:place<3,newq=q&&!(C.qual>>slot&1);if(q)C.qual|=1u<<slot;
            std::snprintf(bg_msg,sizeof bg_msg,"%s place: you win %s.%s",ordinal(place+1),money(delta),newq?" Qualified!":q?"":" Top three to qualify.");}
        else std::snprintf(bg_msg,sizeof bg_msg,"No finish, no pay.");
        // The weapons he took are his if he finished (or he could take one, quit for nothing and do it again), the super hits and
        // nitros he used are gone. One that a rider took off him is gone too (owner, 30 Dec: "you should have to buy it again"),
        // finished or not; only the starting weapon is back for the next race, without its super hits. The game clears a carried
        // weapon in one place only, the grab of the one in his hand (0x800C00E0), so one missing here was stolen.
        if(bg_run.on){bg_run.on=false;char t[80]="";const unsigned had=bg_arms(),got=fin?bg_run.arms&~had&~bg_run.began:0,
                stolen=bg_run.owned&~bg_run.arms&C.arms&~(C.weapon<9?1u<<C.weapon:0u);C.arms&=~stolen;
            auto add=[&](){std::strncat(bg_msg,t,sizeof bg_msg-std::strlen(bg_msg)-1);};
            if(got){if(got&(got-1))std::snprintf(t,sizeof t," You keep the %d weapons you took.",__builtin_popcount(got));else std::snprintf(t,sizeof t," You keep the %s you took.",kBgWeapon[__builtin_ctz(got)]);add();C.arms|=got;psx_mod_counter_add("rr.solo.big_took",1);}
            if(stolen){const int a=__builtin_ctz(stolen);const unsigned rest=stolen&(stolen-1);
                if(!rest)std::snprintf(t,sizeof t," Your %s %s stolen.",kBgWeapon[a],a==4?"were":"was");
                else if(!(rest&(rest-1)))std::snprintf(t,sizeof t," Your %s and %s were stolen.",kBgWeapon[a],kBgWeapon[__builtin_ctz(rest)]);
                else std::snprintf(t,sizeof t," %d of your weapons were stolen.",__builtin_popcount(stolen));
                add();psx_mod_counter_add("rr.solo.big_stolen",1);}
            uint32_t left=0;int lost=-1;for(int w=0;w<8;w++){if(!(((had|got)&~stolen)>>w&1))continue;const bool is=bg_run.arms>>w&1;const int mine=bg_hits(C.charge,w),began=bg_hits(bg_run.had,w);
                left|=(uint32_t)std::clamp(mine-began+(is?bg_hits(bg_run.charge,w):0),0,kBgSuperMax)<<(4*w);if(began&&mine&&!is)lost=w;}   // (only the starting weapon can be)
            if(lost>=0){std::snprintf(t,sizeof t," You get your starting weapon back, but not its super hits.");add();}
            C.charge=left;const int n=C.nitros-std::clamp(bg_run.bought-std::max(0,bg_run.nitros),0,C.nitros);
            if(n!=C.nitros){std::snprintf(t,sizeof t,n==1?" 1 bought nitro left.":n?" %d bought nitros left.":" No bought nitros left.",n);add();}C.nitros=n;
            std::printf("rr-big: after it: carries %03X, super %08X, nitros %d\n",bg_arms(),C.charge,C.nitros);std::fflush(stdout);}
        C.cash+=delta;
        C.races++;C.kos+=kos;if(delta>0)C.earned+=delta;if(busted)C.fines-=delta;else if(delta<0)C.repairs-=delta;if(fin&&place==0)C.wins++;if(fin&&place<3)C.podiums++;
        if(fin&&(!bg_best[slot]||place+1<bg_best[slot]))bg_best[slot]=place+1;
        bool all=true;for(int k=0;k<bg_count(L);k++)all&=(C.qual>>k&1)!=0;
        if(C.cash<0){bg_new();bg_view=0;bg_pick=0;   // game over: a new career, $5,000 and no bike
            std::snprintf(bg_msg,sizeof bg_msg,"You are out of money! Game over. A new start with %s.",money(kBgStartCash));psx_mod_counter_add("rr.solo.big_broke",1);}
        else{if(all&&fin){if(L+1<kBgLevels){C.level=L+1;C.qual=0;bg_pick=0;std::memset(bg_best,0,sizeof bg_best);std::strncat(bg_msg," Move to the next level!",sizeof bg_msg-std::strlen(bg_msg)-1);psx_mod_counter_add("rr.solo.big_level",1);}
                else if(!C.won){C.won=true;C.finale_seen=false;std::strncat(bg_msg," You beat the Gauntlet!",sizeof bg_msg-std::strlen(bg_msg)-1);psx_mod_counter_add("rr.solo.big_top",1);}}
            else if(fin&&(C.qual>>slot&1))while(bg_pick<bg_count(C.level)-1&&(C.qual>>bg_pick&1))bg_pick++;
            bg_save();}
        std::printf("rr-big: level %d course %d: %s place %d, %+d -> cash %d, level %d, qualified 0x%X\n",L+1,bg_course(),fin?"finished":busted?"busted":wrecked?"wrecked":"out",place+1,delta,C.cash,C.level+1,C.qual);std::fflush(stdout);
        psx_mod_counter_add("rr.solo.big_scored",1);
        return;}
    if(S.mode==THRASH){
        Seen me{};bool have=false;for(int i=0;i<nseen;i++)if(seen[i].seat==0){me=seen[i];have=true;}
        const int place=place_of(me)+1;
        S.busted=p1_status==0xFE;S.wrecked=p1_status==0xFF;S.last_fin=have&&me.fin&&p1_status<248;S.last_bplace=place;S.last_thrash=true;S.new_best=false;
        wchar_t key[32];best_key(key,(int)byte_at(cfg+0x40));
        if(S.last_fin){const int b=setting(key,0);if(!b||place<b){save_setting(key,place);S.new_best=true;}}
        std::printf("rr-thrash: race %d over: %s, place %d%s\n",(int)byte_at(cfg+0x40),S.last_fin?"finished":S.busted?"busted":S.wrecked?"wrecked":"out",place,S.new_best?" (new best)":"");std::fflush(stdout);
        psx_mod_counter_add("rr.solo.thrash_scored",1);
        return;}
    if(S.mode==BRAWL){
        // His place among the fifteen riders (the place byte counts the game's two cops too), as
        // Championship works it out: riders over the line before him, or ahead of his last place.
        Seen me{};bool have=false;for(int i=0;i<nseen;i++)if(seen[i].seat==0){me=seen[i];have=true;}
        const int place=place_of(me);
        const bool fin=have&&me.fin&&p1_status<248;
        const int bonus=fin&&place<10?kPoints[place]*kPlaceBonus:0;
        S.last_ko=S.ko;S.last_score=S.ko*kKoPoints+bonus;S.last_bplace=place+1;S.last_fin=fin;S.last_brawl=true;S.new_best=false;
        wchar_t key[32];std::swprintf(key,32,L"brawl_best_%d",(int)byte_at(cfg+0x40));
        if(S.last_score>setting(key,0)){save_setting(key,S.last_score);S.new_best=true;}
        std::printf("rr-brawl: race %d over: %d knock-offs, %s %d, %d points%s\n",(int)byte_at(cfg+0x40),S.ko,fin?"finished":"out, place",place+1,S.last_score,S.new_best?" (new best)":"");std::fflush(stdout);
        S.ko_base=-1;S.ko=0;psx_mod_counter_add("rr.solo.brawl_scored",1);
        return;}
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
    if(S.mode==BIGGAME){
        int q=0;for(int k=0;k<bg_count(C.level);k++)q+=(C.qual>>k&1);
        if(C.bike<0){std::snprintf(out,cap,"%s Cash %s. Buy a bike first: pick one on the Bike row and press X.",bg_msg,money(C.cash));return;}
        std::snprintf(out,cap,"%s %s: %d of %d qualified. Cash %s. Riding the %s.",bg_msg,kBgLevelName[C.level],q,bg_count(C.level),money(C.cash),kBgBikes[C.bike].name);
        return;}
    if(S.mode==THRASH){
        const int shown=byte_at(COURSE_DESC+3);wchar_t key[32];best_key(key,shown<9?56+shown:23+shown);const int b=setting(key,0);
        char best[32]="";if(b)std::snprintf(best,sizeof best," Best here: %s.",ordinal(b));
        if(!S.last_thrash)std::snprintf(out,cap,"First over the line wins.%s",best);
        else if(S.last_fin&&S.new_best)std::snprintf(out,cap,"Last race: %s. Your best yet on that course!",ordinal(S.last_bplace));
        else if(S.last_fin){char l[8];std::snprintf(l,sizeof l,"%s",ordinal(S.last_bplace));std::snprintf(out,cap,"Last race: %s.%s",l,best);}
        else std::snprintf(out,cap,"Last race: %s.%s",S.busted?"busted":S.wrecked?"wrecked":"not finished",best);
        return;}
    if(S.mode==BRAWL){
        wchar_t key[32];std::swprintf(key,32,L"brawl_best_%d",(int)byte_at(FE+8));const int b=setting(key,0);
        char best[32]="";if(b)std::snprintf(best,sizeof best," Best here: %d.",b);
        if(S.last_brawl)std::snprintf(out,cap,"Last race: %d knock-off%s, %s. %d points.%s%s",S.last_ko,S.last_ko==1?"":"s",
            S.last_fin?ordinal(S.last_bplace):"out",S.last_score,S.new_best?" New best!":"",S.new_best?"":best);
        else std::snprintf(out,cap,"%d points a knock-off, and a bonus for your place at the line.%s",kKoPoints,best);
        return;}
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
bool rec_is(uint32_t at,const uint8_t*b){return !std::memcmp(ram()+(at&RR_RAM_MASK),b,REC);}
void tt_rows(bool want,bool course=true){
    const uint32_t ro=TT_TABLE+TT_RO*REC,last=TT_TABLE+TT_LAST*REC;
    const uint32_t co=TT_TABLE+TT_COURSE*REC,tr=TT_TABLE+TT_TROPHY*REC,pic=TT_TABLE+TT_PIC*REC;
    const bool here=word(PAGE_PTR)==TT_PAGE&&word(TT_PAGE+0x10)==TT_TABLE;
    if(want&&!tt_cut&&here&&half(TT_PAGE+8)==TT_RECS&&tt_ro_row(ro)){
        std::memcpy(tt_ro,ram()+(ro&RR_RAM_MASK),REC);std::memcpy(tt_pic,ram()+(last&RR_RAM_MASK),REC);
        tt_swap(tt_pic,tt_ro);tt_cut=true;
        if(course&&tt_course_row(co,tr)){
            std::memcpy(tt_course,ram()+(co&RR_RAM_MASK),REC);std::memcpy(tt_pic2,ram()+(pic&RR_RAM_MASK),REC);std::memcpy(tt_trophy,ram()+(tr&RR_RAM_MASK),REC);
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
// Thrash's page has two rows of its own, Riders and Weapon (owner, 28 Dec), between Course and Race Options, and no Trophy Room
// (those are Time Trial's times, and Thrash has no clock): seven rows, 18 apart instead of 20 (closer, a bar's shadow covers the next one's top edge) and 3 higher. Records 6 and 7 become copies of
// the Rank row (3: arrows, and Rank, Course and Bike beside it) with the Trophy Room's two string ids, which say Riders and
// Weapon here (over[12], over[13]); Race Options moves to record 21, a line of text Thrash has no use for. It stays so under
// Race Options and Help, which draw over this page. The lit states (+40) are the game's own: kept both ways.
constexpr unsigned TH_FIRST=2,TH_RANK=3,TH_RIDERS=6,TH_WEAPON=7,TH_OPTIONS=21,TH_STEP=18,TH_UP=3;
bool th_info_row(unsigned lit){return lit==TH_FIRST||lit==TH_RANK||lit==TH_RIDERS||lit==TH_WEAPON||lit==TH_OPTIONS;}   // Rank, Course and Bike beside them, and the gang's picture
bool th_row=false;uint8_t th_was[6*REC],th_was_text[REC];   // records 2-7 and 21, as the game has them
void thrash_rows(bool want){
    const auto rec=[](unsigned i){return TT_TABLE+i*REC;};const auto lit_is=[](unsigned i,bool on){std::memcpy(ram()+((TT_TABLE+i*REC+40)&RR_RAM_MASK),on?"BTNH":"BTNN",4);};
    const bool here=frontend()&&word(TT_PAGE+0x10)==TT_TABLE,still=here&&half(rec(TH_RIDERS)+8)==13&&half(rec(TH_RIDERS)+20)==TROPHY_LABEL;
    const unsigned lit=half(TT_PAGE+4);
    if(want&&!still){th_row=false;if(!here||half(TT_PAGE+8)!=TT_RECS)return;
        for(unsigned i=0;i<6;i++)if(half(rec(TH_FIRST+i)+38)!=(int)(50+20*i)||half(rec(TH_FIRST+i)+8)!=(i>=1&&i<=3?13:12))return;   // not the page this was written for
        if(half(rec(TH_RIDERS)+20)!=TROPHY_LABEL||!tt_ro_row(rec(TT_RO))||half(rec(TH_OPTIONS)+8)!=16||half(rec(TH_OPTIONS)+24)!=60)return;
        std::memcpy(th_was,ram()+(rec(TH_FIRST)&RR_RAM_MASK),sizeof th_was);std::memcpy(th_was_text,ram()+(rec(TH_OPTIONS)&RR_RAM_MASK),REC);
        for(unsigned i=0;i<7;i++){
            const unsigned from=i<4?i:i<6?TH_RANK-TH_FIRST:TT_RO-TH_FIRST,to=i<6?TH_FIRST+i:TH_OPTIONS;uint8_t w[REC];std::memcpy(w,th_was+from*REC,REC);
            const int by=(int)(TH_STEP*i)-(int)TH_UP-20*(int)from;for(unsigned off:{38u,50u,62u,86u}){if(off>50&&(i==0||i==6))break;   // label and bar; both arrows
                int16_t v;std::memcpy(&v,w+off,2);v=(int16_t)(v+by);std::memcpy(w+off,&v,2);}
            if(i==4||i==5){const uint16_t id=(uint16_t)(TROPHY_LABEL+i-4);std::memcpy(w+20,&id,2);}
            put_rec(rec(to),w);}
        const unsigned now=lit==TT_RO?TH_OPTIONS:lit;if(now!=lit)psx_mod_write_half(TT_PAGE+4,(uint16_t)now);
        for(unsigned i:{2u,3u,4u,5u,6u,7u,TH_OPTIONS})lit_is(i,i==now);
        th_row=true;psx_mod_counter_add("rr.solo.thrash_rows",1);return;}
    if(want||!th_row)return;
    th_row=false;if(!still)return;
    put_rec(rec(TH_OPTIONS),th_was_text);for(unsigned i=0;i<6;i++)put_rec(rec(TH_FIRST+i),th_was+i*REC);
    const unsigned now=lit==TH_OPTIONS?TT_RO:lit;if(now!=lit)psx_mod_write_half(TT_PAGE+4,(uint16_t)now);
    for(unsigned i=2;i<8;i++)lit_is(i,i==now);
    psx_mod_counter_add("rr.solo.thrash_rows_back",1);
}
const char kDiffHelp[]="Easy: Captain bikes, calmer police. Medium: Lieutenant bikes. Hard: Grunt bikes, fierce police.";
void tt_words_off(){
    for(int k=5;k<9;k++)str_over(over[k],0);
    for(int k=11;k<14;k++)str_over(over[k],0);
    if(frontend())for(uint32_t a=D_WORDS;a<D_END;a++)if(byte_at(a))psx_mod_write_byte(a,0);
}
void tt_page_text(){
    const bool want=frontend()&&word(PAGE_PTR)==TT_PAGE&&S.mode;
    if(want){char t[INFO_END-INFO];series_info(t,sizeof t);if(S.mode==BIGGAME&&bg_screen!=BG_OFF)std::strcpy(t," ");put_text(INFO,t,INFO_END-INFO);}
    str_over(over[4],want?INFO:0);
    const bool wanted=want&&S.mode==WANTED&&!rrpc::netplay();
    if(wanted){put_text(D_HARD,"Hard",16);put_text(D_MEDIUM,"Medium",16);put_text(D_EASY,"Easy",16);
        put_text(D_HARD_UP,"HARD",16);put_text(D_MEDIUM_UP,"MEDIUM",16);put_text(D_EASY_UP,"EASY",16);
        put_text(D_LABEL,"Difficulty",16);put_text(D_INFO,"Difficulty:",16);put_text(D_HELP,kDiffHelp,112);}
    if(frontend()){str_over(over[5],wanted?D_LABEL:0);str_over(over[6],wanted?D_HELP:0);str_over(over[7],wanted?D_INFO:0);}
    const bool brawl=want&&(S.mode==BRAWL||S.mode==BIGGAME)&&!rrpc::netplay();
    // Big Game's shop: the Bike row's help says the price, the cash and the trade-in (Wanted's words, free here).
    const bool shop=want&&S.mode==BIGGAME&&!rrpc::netplay()&&frontend();
    if(shop){char t[D_END-D_WORDS];const BgBike&b=kBgBikes[std::clamp(bg_view,0,11)];
        if(bg_view==C.bike)std::snprintf(t,sizeof t,"Your bike: the %s. Trade-in %s. Cash %s.",b.name,money(bg_trade_in()),money(C.cash));
        else std::snprintf(t,sizeof t,"%s: %s. Cash + trade-in %s. Press X to buy.%s",b.name,money(b.price),money(C.cash+bg_trade_in()),
            C.cash+bg_trade_in()<b.price?" Not enough cash!":"");
        if(bg_screen!=BG_OFF)std::strcpy(t," ");
        put_text(D_WORDS,t,D_END-D_WORDS);
        const uint16_t sid=(uint16_t)(1006+3*b.id);if(over[8].sid!=sid){str_over(over[8],0);over[8].sid=sid;}}
    if(frontend())str_over(over[8],shop?D_WORDS:0);
    tt_rows(wanted||brawl,wanted);
    const bool thrash=want&&S.mode==THRASH&&!rrpc::netplay();
    if(thrash){put_text(D_HELP,"Set traffic, cops and random riders.",112);put_text(D_LABEL,"Riders",16);put_text(D_INFO,"Weapon",16);}
    if(frontend()){str_over(over[11],thrash?D_HELP:0);   // the game's says "or go it alone"
        const bool under=S.mode==THRASH&&!rrpc::netplay()&&over_page();   // the page stays in the picture under Race Options and Help
        str_over(over[12],thrash||under?D_LABEL:0);str_over(over[13],thrash||under?D_INFO:0);
        if(thrash||under){char n[16];std::snprintf(n,sizeof n,"%d",rrpc::thrash_riders());
            put_text(T_WEAPON,"Weapon:",16);put_text(T_WEAPON_NOW,kBgWeapon[weapon_now()],16);put_text(T_RIDERS,"Riders:",16);put_text(T_RIDERS_NOW,n,16);}}
    thrash_rows(S.mode==THRASH&&!rrpc::netplay()&&frontend()&&(word(PAGE_PTR)==TT_PAGE||over_page()));
}
}
namespace rrpc {
// Once per host frame (rider_menu.cpp, with look_tick).
void bg_hide();
bool bg_starting();
int own_bike(int rank,int kind,int sheet);
// The race config's own copy of the bike (+0x48), made as the menus end: the race loader takes the rider's kind and models from it
// (0x80065FEC), and a race holds only its rank's, so it is the level's bike of the owned one's kind; the bike's own numbers (speed,
// weight, nitros: /DATA/CRUISEB3.PH and so on) are read from the owned one's file (solo_observe, 0x8006611C) and it is drawn as
// itself (own_bike). Before (30 Dec) a race ran on a stock bike of the level's rank, at times of the other kind.
void bg_race_bike(uint32_t cfg,bool loading){
    const int id=kBgBikes[C.bike].id;const uint32_t like=(uint32_t)(id-(id%3)+bg_rank());
    if(!loading||!range(cfg,0x4C)||word(cfg+0x48)>=18||word(cfg+0x48)==like)return;
    psx_mod_write_word(cfg+0x48,like);psx_mod_counter_add("rr.solo.big_race_bike",1);}
void solo_tick(){
    if(rrpc::netplay())return;
    if(frontend()){if(kWantedShown||kBrawlShown||kThrashShown||kRowMode==BIGGAME)solo_page();
        const uint32_t page=word(PAGE_PTR);
        if(page==TT_PAGE&&pending){tt_save();rrpc::demo_forget();   // a beta course raced in Time Trial before this: its records out of the slot, and not picked here
            tt_saved.all=pending==BIGGAME||pending==THRASH;start(pending);if(pending==THRASH)thrash_put();pending=NONE;}
        else if(page!=SOLO_PAGE&&page!=TT_PAGE&&pending)pending=NONE;
        else if(pending&&page==SOLO_PAGE&&(!on_ours()||half(SOLO_PAGE+4)<ROW_MORE||GetTickCount64()-pending_at>1500))pending=NONE;   // the press came to nothing
        hold_tt_page();
        if(page!=TT_PAGE)bg_masks(false);}
    else{rows_raced=true;for(auto&o:over)o.on=false;bg_hide();solo_pic.store(0);}   // a race: its own string table (the block may hold its leftovers)
    static bool bg_ran=false;if(frontend())bg_ran=false;
    // Big Game: the bike you own is the one raced (the game sets the rank's own again while the race loads).
    if(S.mode==BIGGAME&&C.bike>=0&&!frontend()){const uint32_t cfg=word(CFG);const int f=range(cfg,4)?byte_at(cfg):0;
        // The loading race reads 3 too (measured 20 Dec: 3 from the menu to the grid, so the level's rank bike was raced
        // from level 2 on); only once it has run (1) is 3 left alone.
        if(f==1)bg_ran=true;
        // Drawn as itself too: a race holds only its rank's bikes (rider_enhancements.cpp).
        const int id=kBgBikes[C.bike].id,kind=id>=9?1:0,in_kind=id-9*kind;
        if((f==1||f==3)&&word(cfg+0x30)==1&&in_kind%3!=bg_rank())own_bike(in_kind%3,kind,in_kind/3);
        if(f!=1&&f!=6&&(f!=3||!bg_ran)&&byte_at(P1_BIKE)!=kBgBikes[C.bike].id){psx_mod_write_byte(P1_BIKE,(uint8_t)kBgBikes[C.bike].id);psx_mod_counter_add("rr.solo.big_bike_held",1);}
        bg_race_bike(cfg,f!=1&&f!=6&&(f!=3||!bg_ran));}
    else if(S.mode==BIGGAME&&C.bike>=0)bg_race_bike(word(CFG),bg_starting());
    // Big Game is a race of its own kind (owner, 19 Dec: "this is its own mode so can't take from time trial"):
    // the game's plain pack race, kBgRace, set while the race loads in place of the Time Trial bit the page sends.
    // Thrash is the same kind of race (27 Dec).
    if(pack_mode()&&!frontend()){const uint32_t cfg=word(CFG);const int f=range(cfg,0x44)?byte_at(cfg):-1;
        if(f>=0&&f!=1&&f!=6&&byte_at(cfg+4)==4&&word(cfg+0x30)==1){psx_mod_write_byte(cfg+4,kBgRace);psx_mod_counter_add("rr.solo.big_race_kind",1);}}
    // Back in the menus it reads Time Trial again, as the page sent it, with Time Trial's "no time" (99999999) as
    // Player 1's time: a Big Game race is never a course record (its 0 for a wreck opened the Trophy Room).
    else if(pack_mode()&&frontend()){const uint32_t cfg=word(CFG);if(range(cfg,0x44)&&byte_at(cfg+4)==kBgRace){psx_mod_write_byte(cfg+4,4);psx_mod_write_word(0x800D81D8,99999999u);psx_mod_counter_add("rr.solo.big_race_kind_back",1);}}
    // The Gauntlet: its id replaces the shown course's once the frontend has copied that into the race config
    // (polled every frame, frontend or not, as demo_courses.cpp does).
    if(S.mode==BIGGAME&&C.bike>=0&&bg_course()==kBgGauntlet){const uint32_t cfg=word(CFG);
        if(range(cfg,0x44)&&word(cfg+0x40)==(uint32_t)(56+bg_shown_course())){psx_mod_write_word(cfg+0x40,(uint32_t)kBgGauntlet);psx_mod_counter_add("rr.solo.big_gauntlet_set",1);}}
    if(frontend()){run_restore();records_back();}
    tt_page_text();
    race_tick();
}
// The heading for a page of ours (menu_titles.cpp), or null.
const char*solo_title(){
    if(!frontend())return nullptr;const uint32_t page=word(PAGE_PTR);
    if(page==SOLO_PAGE&&ours&&sub)return "MORE MODES:";
    if(page==TT_PAGE&&S.mode)return S.mode==CHAMP?"CHAMPIONSHIP:":S.mode==BRAWL?"BRAWL:":S.mode==BIGGAME?"BIG GAME:":S.mode==THRASH?"THRASH:":"WANTED:";
    return nullptr;
}
// Player 1's pad. Solo page: Cross on More Modes opens the sub-menu (the game does not see it);
// Triangle / Circle there go back; Cross on Championship / Wanted is the game's own (the Time Trial
// page opens) and starts the mode there. A mode's page: Left / Right do nothing on Rank and Course,
// and Race after a finished series starts a new one.
// Big Game's screens take the pad on the Time Trial page. The game's page underneath is driven with its own
// presses: its cursor, Rank (Right steps it), Bike (Right steps the rank's four) and Race, so the 3D bike in the
// photo, the rank and the race start are the game's own doing.
bool bg_to_main=false;   // the finale: on to the main menu once the Solo page is back
// Its presses are timed in game frames, not pad reads: the pad is read twice a frame (low-latency input) and these pages
// look at it every 4th frame, so a press of 3 reads could be missed, and repeating every 64 reads it was missed every
// time: backing out froze on this page (owner, 18 Dec). Held kBgHold frames, or until the page answers; kBgGap released.
constexpr int kBgHold=10,kBgGap=8;
// One press a change (21 Dec: up to eleven were made, a third of a second each): the list's place is set next to the
// one wanted and the game steps onto it itself, so its picture, stats and the race's choice are still its own doing.
uint16_t bg_step_to(uint32_t desc,int target){constexpr uint16_t LEFT=1<<7,RIGHT=1<<5;
    const int n=byte_at(desc);if(target<0||target>=n||n<2)return RIGHT;
    const int beside=target?target-1:1;if(byte_at(desc+3)!=beside)psx_mod_write_byte(desc+3,(uint8_t)beside);return target?RIGHT:LEFT;}
int bg_bike_place(int id){const uint32_t list=word(BIKE_DESC+4);const int n=byte_at(BIKE_DESC);if(n<4||n>24||!range(list,12u*n))return -1;
    for(int i=0;i<n;i++)if(byte_at(list+12*i+1)==id)return i;return -1;}
struct BgDrive{int photo_wait=20,hold=0,wait=0,tries=0,race=0,last_want=-2,was=0;uint64_t frame=0,race_at=0;uint16_t btn=0;bool leave=false,gone=false;} bgd;
// The race is loading: Big Game's page goes (called with the frontend gone, every frame).
void bg_hide(){if(!bg_screen)return;bg_screen=BG_OFF;bgd=BgDrive{};bg_msg[0]=0;bg_publish();psx_mod_counter_add("rr.solo.big_page_gone",1);}
int bg_rank_of(int id){return id<6?id%3:(id-9)%3;}
bool bg_starting(){return bgd.race==2&&GetTickCount64()-bgd.race_at<15000;}
void bg_gear_buy(int w){
    static uint64_t bought_at=0;const uint64_t now=GetTickCount64();const bool nitro=w==kBgNitro,own=!nitro&&(bg_arms()>>w&1);
    if(own&&now-bought_at<700)return;   // a second tap on Buy does not supercharge it too
    const BgDeal d=bg_deal(w,bg_arms(),C.charge,C.nitros,C.cash,C.bike);
    if(!d.can){
        if(d.price&&C.bike<0)std::snprintf(bg_msg,sizeof bg_msg,"Buy a bike first: the Bike Shop has twelve.");
        else if(d.price)std::snprintf(bg_msg,sizeof bg_msg,"Not enough cash for %s%s.",nitro?"a nitro":own?"a supercharge":"the ",nitro||own?"":kBgWeapon[w]);
        else std::snprintf(bg_msg,sizeof bg_msg,nitro?C.nitros?"That's 8 for your next race, the most it takes.":"Your bike brings 8 to every race already, the most it takes.":w==8?"The Mace can't be supercharged.":"That's fully charged. Use some of its super hits first.");
        psx_mod_counter_add("rr.solo.big_gear_no",1);return;}
    C.cash-=d.price;C.gear+=d.price;
    if(nitro){C.nitros++;const int own_=bg_free_nitros(C.bike);if(own_)std::snprintf(bg_msg,sizeof bg_msg,"Sold! %d in your next race: %d bought and your bike's %d.",C.nitros+own_,C.nitros,own_);
        else std::snprintf(bg_msg,sizeof bg_msg,"Sold! You have %d nitro%s for your next race.",C.nitros,C.nitros==1?"":"s");}
    else if(!own){C.arms|=1u<<w;bought_at=now;std::snprintf(bg_msg,sizeof bg_msg,"Sold! You carry the %s now.",kBgWeapon[w]);}
    else{C.charge+=(uint32_t)kBgSuperHits<<(4*w);if(w==C.weapon)C.armed=true;   // the starting weapon stays the one it is on
        std::snprintf(bg_msg,sizeof bg_msg,"Supercharged! The next %d hits with the %s do triple damage.",bg_hits(C.charge,w),kBgWeapon[w]);}
    bg_save();psx_mod_counter_add("rr.solo.big_gear_bought",1);}
uint16_t bg_pad(uint16_t buttons,uint16_t pressed){
    constexpr uint16_t CROSS=1<<14,START=1<<3,CIRCLE=1<<13,TRIANGLE=1<<12,LEFT=1<<7,RIGHT=1<<5,UP=1<<4,DOWN=1<<6;
    if(bg_fonts_state.load()==0)bg_load_fonts();
    if(bg_fonts_state.load()!=1)return buttons;
    if(bg_screen==BG_OFF){bg_screen=C.won&&!C.finale_seen?BG_FINALE:bg_intro_due?BG_INTRO:BG_CAREER;bg_intro_due=false;bg_focus=0;bg_ask=0;bgd=BgDrive{};if(bg_screen==BG_INTRO)bg_fin_t0=0;}
    // Leaving: the game's Back (Triangle; Circle does nothing on its pages) is held and pressed again until the page goes
    // (the screen stays up till then: closing it at once reopened it and cut the press short).
    const bool tick=bgd.frame!=s_frame_count;bgd.frame=s_frame_count;   // once a game frame
    if(bgd.gone){uint16_t out=0xFFFF;if(bgd.hold>0){out&=(uint16_t)~bgd.btn;if(tick)bgd.hold--;}else if(bgd.wait>0){if(tick)bgd.wait--;}else{bgd.btn=TRIANGLE;bgd.hold=kBgHold;bgd.wait=kBgGap;psx_mod_counter_add("rr.solo.big_leave_again",1);}return out;}
    const auto ord=bg_order();
    const int was_focus=bg_focus,was_pick=bg_pick,was_sel=bg_sel,was_gear=bg_gear,was_weapon=C.weapon,was_screen=bg_screen;
    if(!bgd.race&&!bgd.leave){
        if(bg_screen==BG_CAREER&&bg_ask){   // Start over? No is lit first, and anything but Yes keeps the run
            if(pressed&(LEFT|RIGHT)){bg_ask=3-bg_ask;rrpc::menu_move_sound();}
            else if((pressed&(CROSS|START))&&bg_ask==2){bg_new();bg_ask=0;bg_focus=0;bg_pick=0;bg_view=0;bgd.tries=0;std::snprintf(bg_msg,sizeof bg_msg,"New run. You have %s: the Bike Shop is the place to start.",money(C.cash));psx_mod_counter_add("rr.solo.big_reset",1);}
            else if(pressed&(CROSS|START|CIRCLE|TRIANGLE|UP|DOWN)){bg_ask=0;std::snprintf(bg_msg,sizeof bg_msg,"Nothing changed. Your run is still here.");}}
        else if(bg_screen==BG_CAREER){const int n=bg_count(C.level);
            if(pressed&UP)bg_focus=(bg_focus+kBgRows-1)%kBgRows;if(pressed&DOWN)bg_focus=(bg_focus+1)%kBgRows;   // race, weapon, record, bike shop, weapon shop, leave, start over
            if(bg_focus==0&&(pressed&RIGHT))bg_pick=(bg_pick+1)%n;if(bg_focus==0&&(pressed&LEFT))bg_pick=(bg_pick+n-1)%n;
            if(bg_focus==1&&(pressed&(LEFT|RIGHT|CROSS))){if(!C.armed){C.weapon=(C.weapon+((pressed&LEFT)?9:1))%10;bg_save();psx_mod_counter_add("rr.solo.big_weapon_pick",1);}}
            if(pressed&(CROSS|START)){
                if(bg_focus==0&&bg_course()==kBgGauntlet&&!bg_gauntlet_open())std::snprintf(bg_msg,sizeof bg_msg,"Win the other three courses to open the Gauntlet.");
                // A course you have qualified on is not raced again (owner, 20 Dec: replays could be farmed for cash).
                else if(bg_focus==0&&(C.qual>>bg_pick&1))std::snprintf(bg_msg,sizeof bg_msg,"You've qualified on this course already. Pick one you haven't.");
                else if(bg_focus==0){if(C.bike<0)std::snprintf(bg_msg,sizeof bg_msg,"Buy a bike first: the Bike Shop has twelve.");else{bgd.race=1;psx_mod_counter_add("rr.solo.big_race",1);}}
                else if(bg_focus==1){}
                else if(bg_focus==2){bg_screen=BG_RECORD;psx_mod_counter_add("rr.solo.big_record",1);}
                else if(bg_focus==3){bg_screen=BG_SHOP;bg_msg[0]=0;bg_sel=0;for(int k=0;k<12;k++)if(ord[k]==C.bike)bg_sel=k;}
                else if(bg_focus==4){bg_screen=BG_GEAR;bg_msg[0]=0;bg_gear=0;psx_mod_counter_add("rr.solo.big_gear",1);}
                else if(bg_focus==6){bg_ask=1;std::snprintf(bg_msg,sizeof bg_msg,"Start over? This wipes your cash, bike, weapons and wins.");}
                else bgd.leave=true;}
            else if(pressed&(CIRCLE|TRIANGLE))bgd.leave=true;}
        else if(bg_screen==BG_INTRO){   // the welcome: two titles on black, then the Big Game page; any button skips it
            const uint64_t ft=bg_fin_t0.load(),now=GetTickCount64();
            if(ft&&((pressed&(CROSS|START|CIRCLE|TRIANGLE))||now-ft>=(uint64_t)(kIntroEnd*1000))){bg_screen=BG_CAREER;bg_fin_t0=0;psx_mod_counter_add("rr.solo.big_intro_done",1);}}
        else if(bg_screen==BG_FINALE){   // the finale (owner, 16 Dec): the two titles on black, then straight back to the
            const uint64_t ft=bg_fin_t0.load(),now=GetTickCount64();   // main menu; Cross/Start/Circle skip it
            if(!C.finale_seen&&ft&&((pressed&(CROSS|START|CIRCLE))||now-ft>=(uint64_t)(kFinCard*1000))){
                C.finale_seen=true;bg_fin_t0=now-600000;bg_save();bgd.leave=true;bg_to_main=true;psx_mod_counter_add("rr.solo.big_finale_done",1);}}
        else if(bg_screen==BG_RECORD){
            if(pressed&(CROSS|START|CIRCLE|TRIANGLE))bg_screen=BG_CAREER;}
        else if(bg_screen==BG_GEAR){
            if(pressed&UP)bg_gear=(bg_gear+8)%10;if(pressed&DOWN)bg_gear=(bg_gear+2)%10;
            if((pressed&LEFT)&&bg_gear%2)bg_gear--;if((pressed&RIGHT)&&!(bg_gear%2))bg_gear++;
            if(pressed&(CROSS|START))bg_gear_buy(kBgGear[bg_gear]);
            else if(pressed&(CIRCLE|TRIANGLE))bg_screen=BG_CAREER;}
        else{
            if(pressed&UP)bg_sel=(bg_sel+10)%12;if(pressed&DOWN)bg_sel=(bg_sel+2)%12;
            if((pressed&LEFT)&&bg_sel%2)bg_sel--;if((pressed&RIGHT)&&!(bg_sel%2))bg_sel++;
            if(pressed&(CROSS|START)){const int i=ord[bg_sel];
                if(i==C.bike)std::snprintf(bg_msg,sizeof bg_msg,"That's already your bike.");
                else{const int cost=kBgBikes[i].price-bg_trade_in();
                    if(C.cash>=cost){C.cash-=cost;C.bike=i;C.wrecks=0;C.bikes++;C.spent+=std::max(0,cost);bg_save();const int over=bg_nitros_back();std::snprintf(bg_msg,sizeof bg_msg,"Sold! The %s is yours.",kBgBikes[i].name);psx_mod_counter_add("rr.solo.big_bought",1);
                        if(over){char t[120];std::snprintf(t,sizeof t," It brings %d nitros of its own, so %d of yours %s sold back for %s.",bg_free_nitros(i),over,over==1?"is":"are",money(over*kBgNitroPrice));std::strncat(bg_msg,t,sizeof bg_msg-std::strlen(bg_msg)-1);bg_save();}}
                    else{std::snprintf(bg_msg,sizeof bg_msg,"Not enough cash for the %s.",kBgBikes[i].name);psx_mod_counter_add("rr.solo.big_short",1);}}}
            else if(pressed&(CIRCLE|TRIANGLE))bg_screen=BG_CAREER;}}
    if(was_screen==bg_screen&&bg_screen!=BG_INTRO&&(bg_focus!=was_focus||bg_pick!=was_pick||bg_sel!=was_sel||bg_gear!=was_gear||C.weapon!=was_weapon))rrpc::menu_move_sound();
    // What the game's page should show: the bike in the photo (its rank first), or for the race the level's rank.
    const int lit=half(TT_PAGE+4),rank=byte_at(RANK_DESC+3),cur=byte_at(P1_BIKE);
    int want_bike=bg_screen==BG_SHOP?kBgBikes[ord[bg_sel]].id:C.bike>=0?kBgBikes[C.bike].id:-1;
    const int want_rank=bgd.race||want_bike<0?bg_rank():bg_rank_of(want_bike);   // the page shows a bike at its own rank only
    if(bgd.race)want_bike=-1;
    if(want_bike!=bgd.last_want){bgd.last_want=want_bike;bgd.tries=0;}
    int row=4;uint16_t act=0;
    if(bgd.leave){row=lit;act=TRIANGLE;}
    else if(rank!=want_rank){row=3;act=RIGHT;}
    else if(want_bike>=0&&(cur!=want_bike||lit!=4)&&bgd.tries<8){row=4;act=RIGHT;}
    else if(bgd.race){row=2;act=CROSS;}
    // The bike's row, lit for a moment (its picture replaces the stopwatch): then the photo is a bike.
    if(lit!=4||rank!=want_rank||bgd.race||bgd.leave)bgd.photo_wait=20;else if(bgd.photo_wait>0&&tick)bgd.photo_wait--;
    bg_photo_ok=bgd.photo_wait==0;
    uint16_t out=0xFFFF;
    const int seen=lit|rank<<8|cur<<16;
    if(bgd.hold>0&&bgd.btn!=CROSS&&seen!=bgd.was)bgd.hold=0;   // the page has answered: one step a press
    if(bgd.hold>0){out&=(uint16_t)~bgd.btn;if(tick)bgd.hold--;}
    else if(bgd.wait>0){if(tick)bgd.wait--;}
    else if(act){if(lit!=row)psx_mod_write_half(TT_PAGE+4,(uint16_t)row);   // the page's own cursor, as the showroom sets it
        if(act==RIGHT&&row==3)act=bg_step_to(RANK_DESC,want_rank);else if(act==RIGHT&&row==4){bgd.tries++;const int at=bg_bike_place(want_bike);if(at>=0&&at<byte_at(BIKE_DESC))act=bg_step_to(BIKE_DESC,at);}
        if(act==CROSS)psx_mod_write_byte(P1_BIKE,(uint8_t)kBgBikes[std::max(C.bike,0)].id);   // the race: your own bike, whatever its rank
        bgd.btn=act;bgd.hold=kBgHold;bgd.wait=act==RIGHT||act==LEFT?kBgGap:30;bgd.was=seen;if(act==CROSS||act==TRIANGLE){if(act==CROSS){bgd.race_at=GetTickCount64();std::snprintf(bg_msg,sizeof bg_msg,"On your way to the start line...");}bgd.race=bgd.race?2:0;if(act==TRIANGLE){bgd.leave=false;bgd.gone=true;bgd.wait=kBgGap;}}}
    bg_publish();
    return out;
}
// The mouse on Big Game's page (mouse_menus.cpp). Ids: 0-4 the menu's rows, 20+ the courses; in the shop 0-11 the
// bikes, 12 the button. While it loads or leaves there are no rows, and the game's own hidden page never gets the mouse
// (owner, 18 Dec: "the options go down like down is being held": it stepped toward a hidden row).
bool solo_mouse_rows(MouseRows&m){
    if(!frontend()||rrpc::netplay()||word(PAGE_PTR)!=TT_PAGE||(S.mode!=BIGGAME&&pending!=BIGGAME)||bg_fonts_state.load()==2)return false;
    BgMouse b;{std::lock_guard<std::mutex>g(bg_view_lock);b=bg_mouse;}
    m.count=0;m.current=-1;m.centred=false;m.pw=std::max(1,b.ww);m.ph=std::max(1,b.wh);
    if(bg_screen==BG_OFF||bgd.race||bgd.leave||bgd.gone){m.current=-2;return true;}   // a second click is dropped: it would open Big Game again, or start the race
    if(!b.ww)return true;
    auto add=[&](double x,double y,double w,double h,int id){if(m.count<16)m.row[m.count++]={(int)(b.ox+x*b.s),(int)(b.oy+y*b.s),(int)(w*b.s),(int)(h*b.s),id};};
    if(bg_screen==BG_CAREER){m.current=bg_focus;for(int i=0;i<(bg_ask?6:kBgRows);i++)add(b.RX,kBgRowY+i*kBgRowP,b.RW,kBgRowH,i);   // as bg_draw_career
        if(bg_ask){m.count=0;m.current=bg_ask==2?40:41;const double y=kBgRowY+6*kBgRowP;add(b.RX+b.RW-kBgYes,y,kBgAskW,kBgRowH,40);add(b.RX+b.RW-kBgNo,y,kBgAskW,kBgRowH,41);return true;}
        const int n=bg_count(C.level);const double rh=bg_row_h(n);for(int i=0;i<n;i++)add(b.P+12,kBgCourseY+i*rh,b.PW-22,rh-2,20+i);}
    else if(bg_screen==BG_GEAR){m.current=bg_gear;const double CW=(b.RX-24-62-12)/2,CR=b.RX+22+(b.RW-44)*0.5+26;   // as bg_draw_gear
        for(int k=0;k<10;k++)add(62+(k%2)*(CW+12),88+(k/2)*kGearP,CW,kGearH,k);add(CR,252,b.RX+b.RW-22-CR,42,12);}
    else if(bg_screen==BG_SHOP){m.current=bg_sel;const double CW=(b.RX-24-62-12)/2,CWL=(b.RW-44)*0.5,CR=b.RX+22+CWL+26;   // as bg_draw_shop
        for(int k=0;k<12;k++)add(62+(k%2)*(CW+12),88+(k/2)*92,CW,80,k);add(CR,252,b.RX+b.RW-22-CR,42,12);}
    return true;
}
bool solo_mouse(int id,bool click){
    if(bg_screen==BG_CAREER&&(bg_ask||id>=40)){if(!bg_ask||id<40)return false;const int a=id==40?2:1;if(a!=bg_ask){bg_ask=a;rrpc::menu_move_sound();bg_publish();}return click;}
    if(bg_screen==BG_CAREER){const int f=id<20?id:0;
        if(id>=20&&!click)return false;
        if(f!=bg_focus||(id>=20&&id-20!=bg_pick)){bg_focus=f;if(id>=20)bg_pick=id-20;rrpc::menu_move_sound();bg_publish();}
        return click&&id<20;}
    if((bg_screen==BG_SHOP||bg_screen==BG_GEAR)&&click){int&at=bg_screen==BG_GEAR?bg_gear:bg_sel;if(id==12)return true;if(id!=at){at=id;rrpc::menu_move_sound();bg_publish();}}   // a bike is shown; only the button buys
    return false;
}
uint16_t solo_pad(uint16_t buttons){
    static uint16_t last=0xffff,mask=0;const uint16_t pressed=(uint16_t)(last&~buttons);last=buttons;
    mask&=(uint16_t)~buttons;   // a button we used stays from the game until it is released
    constexpr uint16_t CROSS=1<<14,START=1<<3,TRIANGLE=1<<12,CIRCLE=1<<13,LEFT=1<<7,RIGHT=1<<5;
    // RR_BIG_LOG=1 (tests only): each new press on the Time Trial page, with what Big Game knows then, to big-game-input.log.
    {static int on=-1,lines=0;if(on<0){const char*e=std::getenv("RR_BIG_LOG");on=e&&e[0]=='1';}
        if(on&&pressed&&lines<400&&word(PAGE_PTR)==TT_PAGE){if(FILE*f=std::fopen("big-game-input.log","a")){lines++;
            std::fprintf(f,"t=%llu pressed=%04x buttons=%04x mode=%d fonts=%d screen=%d focus=%d frontend=%d to_main=%d\n",(unsigned long long)GetTickCount64(),pressed,buttons,S.mode,bg_fonts_state.load(),bg_screen,bg_focus,(int)frontend(),(int)bg_to_main);std::fclose(f);}}}
    // Once Race is pressed the page stays up until the loading screen (owner, 20 Dec: the Time Trial page showed for a while).
    if(bg_screen&&!(bg_starting()&&frontend()&&S.mode==BIGGAME)&&(!frontend()||word(PAGE_PTR)!=TT_PAGE||S.mode!=BIGGAME)){bg_screen=BG_OFF;bgd=BgDrive{};bg_publish();}
    if(!frontend())return buttons;
    if(bg_to_main){static uint64_t since=0;const uint64_t now=GetTickCount64();const uint16_t b=(uint16_t)(buttons|CROSS|START);   // no Cross or Start until the main menu (a second tap would start Big Game again)
        if(word(PAGE_PTR)==SOLO_PAGE){if(!since)since=now;const uint64_t el=now-since;   // the game's own Back, once the page has settled
            if(el>=400&&el<520)return (uint16_t)(b&~TRIANGLE);if(el>4000){since=0;bg_to_main=false;}return b;}
        if(word(PAGE_PTR)!=TT_PAGE){since=0;bg_to_main=false;}}
    uint16_t lock=0;
    if(on_ours()){const unsigned lit=half(SOLO_PAGE+4);
        if(!sub&&kBigGameShown&&lit==ROW_BIG&&(pressed&(CROSS|START))){pending=BIGGAME;pending_at=GetTickCount64();psx_mod_counter_add("rr.solo.picked",1);}
        else if(!sub&&lit==ROW_MORE&&(pressed&(CROSS|START))&&!kChampionship){pending=kRowMode;pending_at=GetTickCount64();psx_mod_counter_add("rr.solo.picked",1);}   // the game's own Cross opens the Time Trial page
        else if(!sub&&lit==ROW_MORE&&(pressed&(CROSS|START))){sub_want=true;mask|=CROSS|START;psx_mod_counter_add("rr.solo.chosen",1);}
        else if(sub&&(pressed&(TRIANGLE|CIRCLE))){sub_want=false;mask|=TRIANGLE|CIRCLE;}
        else if(sub&&(pressed&(CROSS|START))&&(lit==2||lit==3)){pending=lit==2?CHAMP:WANTED;psx_mod_counter_add("rr.solo.picked",1);}}
    else if(word(PAGE_PTR)==TT_PAGE&&S.mode){const unsigned lit=half(TT_PAGE+4);
        // A button held on a Big Game page stays from the game until it is released: Save and Leave's Cross was still down
        // when the Solo page came up (a few frames later) and went straight back in, to a dead Time Trial page (owner, 16 Dec).
        if(S.mode==BIGGAME&&!rrpc::netplay()&&bg_fonts_state.load()!=2){mask|=(uint16_t)(~buttons&(CROSS|START|CIRCLE|TRIANGLE));return bg_pad(buttons,pressed);}
        if((lit==3&&S.mode==CHAMP)||(lit==5&&S.mode!=BRAWL&&S.mode!=THRASH))lock=LEFT|RIGHT;   // Rank (Championship), Course: the series' own; Wanted's Rank is its difficulty
        if(S.mode==THRASH&&(lit==TH_RIDERS||lit==TH_WEAPON)&&!rrpc::netplay()&&th_row){lock=LEFT|RIGHT|CROSS;   // ours (copies of the Rank row)
            if(pressed&(LEFT|RIGHT|CROSS))(lit==TH_RIDERS?field_step:weapon_step)(pressed&LEFT?-1:1);}
        if(S.over&&lit==2&&(pressed&(CROSS|START))){const int m=S.mode;start(m);}}
    return (uint16_t)(buttons|mask|lock);   // buttons are active low: set bits read as released
}
// Thrash's page says its weapon and its riders under Rank, Course and Bike, in the same words' place and look: the game's
// three lines sit a little closer, and the two of ours are drawn by the same call (0x8002CDC8) as the last one comes.
void thrash_info(CPUState*c){
    static bool inside=false;if(inside||S.mode!=THRASH||rrpc::netplay()||!frontend()||(word(PAGE_PTR)!=TT_PAGE&&!over_page()))return;
    if(!th_info_row(half(TT_PAGE+4)))return;   // the rows with those lines beside them
    const int x=(int16_t)c->gpr[6],y=(int16_t)c->gpr[7];if((x!=235&&x!=330)||(y!=46&&y!=60&&y!=74)||!byte_at(T_WEAPON))return;
    constexpr int kTop=42,kLine=13;c->gpr[7]=(uint32_t)(kTop+(y-46)/14*kLine);
    if(x!=330||y!=74)return;
    inside=true;const uint32_t text[2][2]={{T_WEAPON,T_WEAPON_NOW},{T_RIDERS,T_RIDERS_NOW}};
    for(int i=0;i<2;i++)for(int k=0;k<2;k++)psx_mod_call_guest_uncharged(c,0x8002CDC8u,c->gpr[31],c->gpr[4],text[i][k],k?330:235,(uint32_t)(kTop+(3+i)*kLine),0,nullptr);
    inside=false;
}
// The text draw (__wrap_func_8002CDC8): the Time Trial page's course name, kept for the series.
bool same_word(const char*a,const char*b){for(;*a&&*b;a++,b++)if(((*a|0x20)&0xFF)!=(*b|0x20))return false;return !*a&&!*b;}
void solo_text(CPUState*c){
    if(c)thrash_info(c);
    // Wanted's page: the rank names as the difficulty (tt_page_text).
    if(c&&S.mode==WANTED&&frontend()&&word(PAGE_PTR)==TT_PAGE&&!rrpc::netplay()){const char*t=guest_text(c->gpr[5]);
        static const char*const kRank[3]={"grunt","lieutenant","captain"};static const uint32_t kTo[3]={D_HARD,D_MEDIUM,D_EASY},kToUp[3]={D_HARD_UP,D_MEDIUM_UP,D_EASY_UP};
        if(t[0]&&std::strlen(t)<16)for(int k=0;k<3;k++)if(same_word(t,kRank[k])&&byte_at(kTo[k])){c->gpr[5]=(t[1]>='A'&&t[1]<='Z')?kToUp[k]:kTo[k];psx_mod_counter_add("rr.solo.wanted_rank_word",1);break;}}
}
// Wanted is running: the AI riders ride as police (rider_enhancements.cpp police_apply / names).
bool wanted_police(){return S.mode==WANTED&&!S.over;}
// A Thrash race: Race Options' Random riders works in it as in Time Trial (rider_enhancements.cpp).
bool thrash_race(){return S.mode==THRASH;}
// Quick resume (quick_resume.cpp): not in Time Trial, and a slot is only for the mode it was saved in (Big Game: the level too),
// so nothing one mode gives or counts reaches another.
bool time_trial(){const uint32_t cfg=word(CFG);return !S.mode&&range(cfg,0x44)&&byte_at(cfg+4)==4;}
int solo_mode(){return S.mode==BIGGAME?S.mode+10*(1+C.level):S.mode;}
void solo_loaded(int kos,int races){slot_kos=kos;slot_races=races;loaded_race=true;}
int solo_races(){return S.mode==BIGGAME?C.races:0;}
int solo_bike(){return S.mode==BIGGAME?C.bike:-1;}
int solo_kos(){return S.mode==BIGGAME&&bg_ko_base>=0?(uint8_t)(byte_at(P1_TAKEDOWNS)-bg_ko_base):0;}
// The riders of Thrash's next race (thrash_field.cpp).
int thrash_riders(){static const int test=[]{const char*e=std::getenv("RR_RIDERS");return e?std::atoi(e):0;}();return test?test:kFields[field_pick()];}
// Watched PC 0x800B9574 (rider_enhancements.cpp): Wanted has no finish line. v0 is Player 1's
// "done" bit as the race overlay is about to OR it in; a0 the race record. Done while not out
// (status +0x27 under 248) means the line was crossed: cleared, so the run goes on.
void solo_observe(uint32_t pc,CPUState*c){
    if(pc==0x8005E848u){hud_enter();return;}
    // The race loader is about to name the file with a bike's numbers (a1: the bike's id, s6 bit 0: Player 1): Big Game's owned bike.
    if(pc==0x8006611Cu){if(c&&S.mode==BIGGAME&&C.bike>=0&&!rrpc::netplay()&&(c->gpr[22]&1)&&c->gpr[5]<18){c->gpr[5]=(uint32_t)kBgBikes[C.bike].id;psx_mod_counter_add("rr.solo.big_own_numbers",1);}return;}
    if(pc!=0x800B9574u||!c||!hud_wanted()||c->gpr[2]==0)return;
    const uint32_t rec=c->gpr[4];if(!range(rec,0x30)||rec!=word(word(RIDERS)+0x43C))return;   // Player 1's record only
    if(byte_at(rec+0x27)>=248)return;
    c->gpr[2]=0;psx_mod_counter_add("rr.solo.wanted_line_passed",1);
}
// The render thread (native_ui.cpp rr_ui_preview): nothing of ours is drawn over the game now.
int solo_overlay(int ww,int wh,const uint32_t**pixels,int*w,int*h,int*x,int*y,int*dw,int*dh){
    if(bg_overlay(ww,wh,pixels,w,h,x,y,dw,dh))return 1;
    const int which=solo_pic.load();if(!which||rr_ui_in_race()||ww<=0||wh<=0)return 0;
    // The still, filling the slot at twice its size, centred (as native_ui.cpp load_art fills it).
    static std::vector<uint32_t>pics[2];std::vector<uint32_t>&pic=pics[which==2];
    if(pic.empty()){const RrArt*a=rr_art_get(which==2?RR_ART_GANG:RR_ART_SKULLS);if(!a||!a->pixels||a->w<16||a->h<16)return 0;pic.resize(512*224);
        const double sc=std::max(512.0/a->w,224.0/a->h),ox=(a->w-512/sc)/2,oy=(a->h-224/sc)/2;
        for(int yy=0;yy<224;yy++)for(int xx=0;xx<512;xx++){const unsigned sx=std::min(a->w-1,(unsigned)(ox+(xx+0.5)/sc)),sy=std::min(a->h-1,(unsigned)(oy+(yy+0.5)/sc));
            pic[(size_t)yy*512+xx]=0xFF000000u|a->pixels[(size_t)sy*a->w+sx];}}
    *pixels=pic.data();*w=512;*h=224;bg_slot(ww,wh,*x,*y,*dw,*dh);return 1;}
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
