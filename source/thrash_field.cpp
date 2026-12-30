// Thrash's big races (owner, 28 Dec 2026): up to 100 riders, all of them real and on the road at once.
// LGPL-2.1-or-later. Original author code.
//
// The PS1 game has room for 16 racers and 2 cops. What held it there, and what a big race has instead:
//  Memory: the riders, their bikes, race records, animations, meshes and the polygon buffer are in the 6 MB the port adds
//   to the PS1's 2 (0x80340000 up; the road pool and the roadside lists are below it).
//  Numbers: 5 bits for the place in a table. Riders past the first 31 have wide numbers (rr_num), and the generated code
//   that takes a number apart knows both (wide_riders.py).
//  Sets: 32-bit words with a bit a rider. The riders past them are kept here (rr_set_*, rr_seat_*, rr_mark).
//  Collisions: 0x800A4774 and its three helpers, played by our own code (rr_big_fn): the PS1's has 128 grid entries of one
//   byte. The same rules in the same order; what happens when two touch is still the game's own code.
// Making them: the race loader (0x80067B08) asks the heap for the rider table (ra 0x80067D84) and the bike table (ra
//  0x80067DB4), makes the grid with 0x80065A94, then runs 0x800138E8 once per rider (ra 0x80068234). Before the first
//  0x800138E8 the extra riders are made by the same 0x80065A94. Each has a race record of his own, so the records the
//  other modes keep are not touched.
// Nothing here runs in any other race: g_rr_big is 0.
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>
#include "cpu_state.h"
#include "mod_plugins.h"
#include "thrash_field.h"
#include <cmath>
extern "C" uint8_t*memory_get_ram_ptr(void);
extern "C" int psx_ram_8mb_active(void);
extern "C" void __real_func_800138E8(CPUState*);
namespace rrpc{bool netplay();bool thrash_race();}
extern "C" {   // what the patched game code reads (wide_riders.py)
int g_rr_big=0;                 // a big race is loaded
uint32_t g_rr_att=31;           // which bit of a player's 16 "who is after me" bits a rider has
uint32_t g_rr_row=0;            // the wide riders' contact rows, as an index into the game's own at 0x800CCF70
uint32_t g_rr_more=0;           // riders past the disc's 18
}
namespace {
constexpr uint32_t RIDERS=0x8005B3A0,BIKES=0x8005B3A4,COUNT=0x8005B1F8,RACERS=0x8005B1FC,CAPS=0x8005B2B8;
constexpr uint32_t CFG=0x8005B2F8,RECS=0x800D5758,SLOT_OF=0x800D38B0,SEAT_OF=0x800D38C8,GANG=0x8006B8A0,ACTIVE=0x8005B298,FAR=0x8005B270;
constexpr uint32_t RS=1096,BS=628,CS=72,ROWS=0x800CCF70;
constexpr uint32_t kHigh=0x80340000u,kRingAt=0x80400000u,kTop=0x80800000u,kPolygons=(kTop-kRingAt)/60u;
constexpr int kStockRacers=16,kStockGrid=18,kMost=100,kNewNames=74;
uint8_t*ram(uint32_t a){return memory_get_ram_ptr()+(a&0x7fffffu);}      // only with the 8 MB map on
uint32_t word(uint32_t a){uint32_t v;std::memcpy(&v,ram(a),4);return v;}
int32_t sword(uint32_t a){return (int32_t)word(a);}
uint16_t half(uint32_t a){uint16_t v;std::memcpy(&v,ram(a),2);return v;}
uint8_t byte_at(uint32_t a){return *ram(a);}
void put(uint32_t a,uint32_t v){std::memcpy(ram(a),&v,4);}
void put_half(uint32_t a,uint16_t v){std::memcpy(ram(a),&v,2);}
uint32_t gcall(CPUState*c,uint32_t fn,uint32_t ret,uint32_t a0=0,uint32_t a1=0,uint32_t a2=0,uint32_t a3=0){return psx_mod_call_guest_uncharged(c,fn,ret,a0,a1,a2,a3,0,nullptr);}
bool trace(){static int t=-1;if(t<0)t=std::getenv("RR_FIELD_LOG")?1:0;return t!=0;}

struct Spot{int32_t idx,side,dist;};
struct Field{
    bool asked=false,on=false;
    int racers=0,grid_n=0,places=0;
    uint32_t riders=0,bikes=0,cards=0,slots=0,rows=0,extra=0,names=0,grid_at=0,next=kHigh;
    uint8_t look[128]{};   // the added riders' clothes (name_all)
    uint8_t line[128]{};   // the line each rider keeps to: 1 + his column on the grid (rr_line)
    uint32_t lined[128]{}; // the race clock when he last asked for it
    Spot grid[24];
} F;
uint32_t take(uint32_t n){const uint32_t at=F.next;if(at+n>kRingAt)return 0;F.next=(at+n+15u)&~15u;std::memset(ram(at),0,n);return at;}

// ---- Numbers and sets ----
constexpr uint32_t wide(uint32_t n){return n>>14&~(n>>15)&1u;}
constexpr uint32_t kind_of(uint32_t n){return wide(n)?n>>5&1u:n>>5;}
constexpr uint32_t seat_of(uint32_t n){return wide(n)?(n>>1&0x60u|(n&31u))-1u:n&31u;}
using Set=std::array<uint32_t,4>;
Set sets[6];                                              // wide_riders.py E: which is which
std::unordered_map<uint32_t,Set>marks;                    // road piece -> who came round this way, seats 16 up
bool has(const Set&s,uint32_t i){return i<128&&s[i>>5]>>(i&31)&1u;}
void add(Set&s,uint32_t i,bool on=true){if(i<128){if(on)s[i>>5]|=1u<<(i&31);else s[i>>5]&=~(1u<<(i&31));}}
}
extern "C" {
uint32_t rr_num(uint32_t seat){if(!g_rr_big||seat<31||seat>126)return seat;const uint32_t s=seat+1;return 0x4000u|s>>5<<6|(s&31u);}
uint32_t rr_slot(uint32_t n,uint32_t base){const uint32_t s=seat_of(n);return g_rr_big&&(wide(n)||n<32)&&s>=18?F.slots+s+(base-SLOT_OF):n+base;}
void rr_sets_clear(uint32_t first){if(!g_rr_big)return;for(uint32_t i=first;i<(first==2?5u:first+1u);i++)sets[i]={};}
uint32_t rr_set_add(uint32_t set,uint32_t v,uint32_t n){if(!wide(n))return v<<(n&31u);add(sets[set],seat_of(n));return 0;}
uint32_t rr_set_has(uint32_t set,uint32_t v,uint32_t n){return wide(n)?has(sets[set],seat_of(n)):(uint32_t)((int32_t)v>>(n&31u));}
uint32_t rr_seat_add(uint32_t set,uint32_t v,uint32_t seat){if(seat<32||!g_rr_big)return v<<(seat&31u);add(sets[set],seat);return 0;}
uint32_t rr_seat_has(uint32_t set,uint32_t seat){return seat>=32&&g_rr_big&&has(sets[set],seat);}
uint32_t rr_mark(uint32_t cell,uint32_t v,uint32_t seat,uint32_t on){
    if(!g_rr_big||seat<16)return v<<(seat&31u);
    if(cell&&v)add(marks[cell],seat,on!=0);return 0;}
uint32_t rr_mark_test(uint32_t v,uint32_t n,uint32_t rider){
    const uint32_t s=seat_of(n);if(!g_rr_big||s<16)return (uint32_t)((int32_t)v>>(n&31u));
    const auto m=marks.find(word(rider+428));return m!=marks.end()&&has(m->second,s);}
}

// ---- The collision step ----
namespace {
constexpr int kCells=24,kKinds=7;
struct Thing{uint32_t at,num;int n=0;int16_t cell[4];uint32_t stamp=0;};
struct Entry{uint8_t kind,idx;int16_t next;};
struct Desc{uint32_t base,stride;int count,last;};
Thing things[kKinds][128];
Entry pool[4096];int pool_n=0;int16_t head[kCells*kCells];
int32_t org_x=0,org_z=0;uint32_t stamp=0;
uint64_t pairs_seen=0,pairs_hit=0;
Desc desc(int k){const uint32_t d=0x800CE4D0u+16u*(uint32_t)k,cp=word(d+8),lp=word(d+12);return {word(d),word(d+4),cp?sword(cp):0,lp?sword(lp):-1};}
int32_t near_of(int32_t dx,int32_t dz){const int32_t a=std::abs(dx),b=std::abs(dz);return a+b-(std::min(a,b)>>1);}   // the game's quick distance
int cell_at(int32_t x,int32_t z){const int cx=((int32_t)((uint32_t)x-(uint32_t)org_x)>>21)+11,cz=((int32_t)((uint32_t)z-(uint32_t)org_z)>>21)+11;return (unsigned)cx<kCells&&(unsigned)cz<kCells?cz*kCells+cx:-1;}
uint32_t place(int k,uint32_t o){return k==6?o+12:o+184;}
void insert(Thing&t,int k,int i,uint32_t p){
    const int c=t.n<4?cell_at(sword(p),sword(p+8)):-1;if(c<0)return;
    const int h=head[c];if(h>=0&&pool[h].kind==k&&pool[h].idx==i)return;
    if(pool_n>=(int)(sizeof pool/sizeof*pool))return;
    pool[pool_n]={(uint8_t)k,(uint8_t)i,(int16_t)h};head[c]=(int16_t)pool_n++;t.cell[t.n++]=(int16_t)c;
}
void fill_grid(){
    const uint32_t p1=word(0x8005B38C);org_x=(int32_t)(word(p1+184)+0xF0000u);org_z=(int32_t)(word(p1+192)+0xF0000u);
    put(0x800CCF98,(uint32_t)org_x);put(0x800CCFA0,(uint32_t)org_z);
    pool_n=0;std::fill(std::begin(head),std::end(head),(int16_t)-1);
    for(int k=kKinds-1;k>=0;k--){
        for(Thing&t:things[k])t.n=0,t.at=0;
        const Desc d=desc(k);if(!d.count)continue;
        for(int i=0;i<=d.last&&i<128;i++){
            const uint32_t o=d.base+d.stride*(uint32_t)i;Thing&t=things[k][i];
            if(k==6){
                t.num=half(o);if(!t.num||!half(o+148))continue;t.at=o;
                if(word(o+8)==1)insert(t,k,i,o+12);else for(uint32_t q=0;q<4;q++)insert(t,k,i,o+24+12*q);
                continue;}
            if(k==1&&word(o+604)<2)continue;
            t.num=half(o+172);if(!half(o+320)||(k&&!t.num))continue;t.at=o;
            if(!k){put(o+568,(word(o+568)&~0x2000000u)|(word(o+616)||word(o+676)?0x1000000u:0u));put(o+552,0);}
            for(uint32_t q=0;q<4;q++)insert(t,k,i,o+196+12*q);}
    }
}
// Everything after a thing in the cells of its corners: what was put in before it, so each pair comes once.
struct Other{int kind,idx;};
void others(int k,int i,std::vector<Other>&out){
    out.clear();const Thing&t=things[k][i];stamp++;
    for(int q=0;q<t.n;q++){
        int e=head[t.cell[q]];while(e>=0&&!(pool[e].kind==k&&pool[e].idx==i))e=pool[e].next;
        for(e=e<0?e:pool[e].next;e>=0;e=pool[e].next){Thing&o=things[pool[e].kind][pool[e].idx];if(o.stamp==stamp)continue;o.stamp=stamp;out.push_back({pool[e].kind,pool[e].idx});}}
    std::sort(out.begin(),out.end(),[](const Other&a,const Other&b){return a.kind!=b.kind?a.kind<b.kind:a.idx<b.idx;});
}
bool crashed(uint32_t r){return (word(r+568)&0x1E0u)&&((word(r+568)&0x200000u)||std::abs(sword(r+652))>0xB2B8);}
struct Guest{   // calls from here, with room for a fifth and sixth argument
    CPUState*c;uint32_t sp;
    explicit Guest(CPUState*p):c(p),sp(p->gpr[29]){c->gpr[29]=sp-96;}
    ~Guest(){c->gpr[29]=sp;}
    uint32_t operator()(uint32_t fn,uint32_t a0=0,uint32_t a1=0,uint32_t a2=0,uint32_t a3=0){return gcall(c,fn,0x800A5CF4u,a0,a1,a2,a3);}
};
// In a pack of 100 one fallen rider brought down the next until most of the field lay on the road: the AI riders ride on past
// him and his bike. A player still has to steer round them.
bool rides_by(uint32_t r){return half(r+172)>=word(word(CFG)+48)&&!crashed(r);}
void collide(CPUState*c,uint32_t mode){
    put(0x800CCE38,mode);fill_grid();if(!pool_n)return;
    put(0x800CCF68,0);std::memset(ram(0x800CCE48),0,288);
    for(uint32_t at:{ROWS,F.rows,F.rows+16,F.rows+32,F.rows+48}){put(at,word(at+8));put(at+4,word(at+12));put(at+8,at==ROWS?1u:0u);put(at+12,0);}
    put(0x800CCF80,0);put(0x800CCF90,0);put(0x800CCF88,0);put(0x800CCF8C,0);sets[0]=sets[1]={};
    Guest g(c);std::vector<Other>near;near.reserve(256);
    const auto touch=[&](uint32_t s,int k,const Other&o,int32_t limit){
        const uint32_t p=place(k,s),q=place(o.kind,things[o.kind][o.idx].at);pairs_seen++;
        return near_of(sword(p)-sword(q),sword(p+8)-sword(q+8))<limit;};
    // Riders and riders.
    {const Desc d=desc(0);const int32_t limit=sword(0x800CCA8C);
    for(int i=0;d.count&&i<=d.last&&i<128;i++){
        const uint32_t s=d.base+d.stride*(uint32_t)i;if(!half(s+320))continue;
        others(0,i,near);
        for(const Other&n:near){if(n.kind)break;if(!touch(s,0,n,limit))continue;pairs_hit++;
            const uint32_t o=things[0][n.idx].at;const bool cs=crashed(s),co=crashed(o);
            if((cs&&rides_by(o))||(co&&rides_by(s)))continue;
            if((cs&&!co)||!half(word(s+852)+544))g(0x800B09C4u,o,s+172);
            else if((co&&!cs)||!half(word(o+852)+544))g(0x800B09C4u,s,o+172);
            else g(0x800AB7A0u,s,o,0);}}}
    // Everything else.
    for(int k=0;k<5;k++){
        const Desc d=desc(k);if(!d.count)continue;const int32_t reach=sword(0x800CCA8Cu+4u*(uint32_t)k);
        for(int i=0;i<=d.last&&i<128;i++){
            const uint32_t s=d.base+d.stride*(uint32_t)i;
            if(!half(s+320)||(k&&!half(s+172))||(k==1&&word(s+604)<2))continue;
            const bool turned=(word(s+388)&1u)||(word(s+372)&&(int16_t)half(s+392)!=4);
            const int32_t limit=reach+(turned?0xA0000:0);
            others(k,i,near);
            for(const Other&n:near){
                if(!k&&!n.kind)continue;
                const uint32_t o=things[n.kind][n.idx].at;if(!touch(s,k,n,limit))continue;pairs_hit++;
                const auto solid=[&](uint32_t w,uint32_t h){return sword(o+w)>0x10000&&sword(o+h)>0x10000;};
                switch(k){
                case 0:
                    if(n.kind==1&&rides_by(s))break;
                    if(n.kind<=2){if((uint32_t)(half(o+544)-60)>=4u)g(0x800AD04Cu,s,o);}
                    else if(n.kind==3)g(0x800AC5BCu,s,o);
                    else if(n.kind==4)g((half(word(o)+14)&2u)==0||(word(o+592)&0x1A06u)?0x800B09C4u:0x800AE794u,s,o+172);
                    else if(n.kind==5)g(solid(304,308)?0x800B0D8Cu:0x800B09C4u,s,o+172);
                    else g(word(o+8)?0x800AE794u:solid(132,136)?0x800B0D8Cu:0x800B09C4u,s,o);
                    break;
                case 1:case 2:
                    if(!n.kind)break;
                    if(n.kind<=2)g(0x800B2AF8u,s,o);else if(n.kind==3)g(0x800B2844u,s,o);else g(0x800B2B00u,s,n.kind==6?o:o+172);
                    break;
                case 3:if(n.kind==3)g(0x800B2D44u,s,o);else if(n.kind==4)g(0x800B2D88u,s,o);break;
                case 4:if(word(s+480)){if(n.kind==5)g(0x800B2E64u,s,o+172);else if(n.kind==6)g(0x800B2E64u,s,o);}break;
                }}
            if(!k){
                const auto down=[](uint32_t r){return (word(r+568)&0x600u)?1u:0u;};
                const uint32_t r=g(0x800B3AD0u,s,down(s)),p=word(s+856);
                if(p&&((r&1u)!=((r&2u)>>1)||(!r&&(word(s+388)>>20&0xFu))))g(0x800B3AD0u,p,down(p));
                if((word(s+568)&0x600u)&&!(word(s+564)&0x800000u)){g(0x800B1978u,s);continue;}
                if(!(word(s+564)&0x400000u)||(word(s+568)&0xFu))continue;
                if(!g(0x80083F30u,s,s+172,s+820,4))continue;
                g(0x80017BA0u,word(s+184),word(s+192),(word(s+564)&0xEu)?17:3,0);
                if(half(s+172)<word(word(CFG)+48)&&word(word(s+852)+604)<2&&!word(0x8005B220)){put(c->gpr[29]+16,1);g(0x800B658Cu,s,0,word(s+480),0x165A1C);}
            }else if(k<3){
                g(0x800B3AD0u,s,word(s+552)>>30&1u);
                if((word(s+552)&0xC0000000u)==0x40000000u&&(int32_t)g(0x8002E698u,s+522,s+450)>0)g(0x800B208Cu,s);
            }else if(k==4&&word(s+480)){
                g(0x800B3AD0u,s,word(s+592)>>1&1u);
                if((word(s+592)&3u)==2&&(int32_t)g(0x8002E698u,s+522,s+450)>0){
                    const uint32_t v=c->gpr[29]+24;for(uint32_t q=0;q<6;q+=2)put_half(v+q,(uint16_t)(0-half(s+522+q)));
                    g(0x800B3344u,s,s+504,v,1);}
            }}
        if(!k&&word(0x800CCF68))g(0x800A77B0u);
    }
}
uint32_t number_at(int k,uint32_t o){return k<2?o+172:o+word(0x800CCA60u+4u*(uint32_t)k);}   // the number; the position is 12 and 20 after it
double closing(uint32_t s,uint32_t car){   // how fast a rider gets nearer to a car (a car faces along +0x1BC, a rider goes along +0x210)
    double same=0;for(uint32_t k=0;k<3;k++)same+=(int16_t)half(s+528+2*k)/4096.0*(int16_t)half(car+444+2*k)/4096.0;
    return std::max((sword(s+480)-sword(car+480)*same)/65536,1.0);}
// 0x8008AE94: the numbers of everything of some kinds within reach of a point, as many as asked for. The PS1's list is full when
// it is full, riders first: in a pack, the 16 things a rider steers around (0x800BD4D4) were all riders, and he never saw the car
// ahead (one car took 60 of 100 off their bikes, one after another). With too much in reach, the cars (kind 3) and then the nearest;
// and he heeds only the most pressing thing, the bike in front, so with a car in his way the bikes are left out for him.
// A rider on his line is taken past a car by the line (past_cars), so he hears of one only when it is about a second away.
void around(CPUState*c){
    const uint32_t out=c->gpr[4],np=c->gpr[5],at=c->gpr[6],kinds=word(c->gpr[29]+16),not_n=half(c->gpr[29]+20);const int32_t r=(int32_t)c->gpr[7];
    const uint32_t most=word(np);const int32_t x=sword(at),z=sword(at+8),half_r=r+(int32_t)((uint32_t)r+((uint32_t)r>>31))/2;
    // The nearest `most`, nearest first, ties in the order they were found; all of them in that order if they are no more than that.
    struct Near{int32_t d;uint16_t num;};static std::vector<Near>found;static std::vector<uint16_t>cars;found.clear();cars.clear();bool many=false;
    const auto by=[](const Near&a,const Near&b){return a.d<b.d;};
    const auto cell=[](int32_t v,int32_t o){return ((int32_t)((uint32_t)v-(uint32_t)o)>>21)+11;};
    const int x0=std::max(cell(x-half_r,org_x),0),x1=std::min(cell(x+half_r,org_x),23),z0=std::max(cell(z-half_r,org_z),0),z1=std::min(cell(z+half_r,org_z),23);
    const uint32_t me=kinds==0x49u?at-0xB8u:0u;bool car=false;   // the rider who looks where to steer
    const bool lined=me&&F.lined[seat_of(half(me+172))&127]+60>word(word(CFG)+16);
    const auto along=[&](uint32_t axis,uint32_t q){double v=0;for(uint32_t i=0;i<3;i++)v+=(int16_t)half(me+axis+2*i)/4096.0*((double)sword(q+12+4*i)-sword(me+0x1F8+4*i));return v/65536.0;};
    stamp++;
    for(int cz=z0;cz<=z1;cz++)for(int cx=x0;cx<=x1;cx++)for(int e=head[cz*kCells+cx];e>=0;e=pool[e].next){
        const int k=pool[e].kind;Thing&t=things[k][pool[e].idx];if(!(kinds>>k&1u)||t.stamp==stamp)continue;t.stamp=stamp;
        const uint32_t q=number_at(k,t.at);const int32_t d=near_of(sword(q+12)-x,sword(q+20)-z);if(half(q)==not_n||r<d)continue;
        const double ahead=me&&k==3?along(0x210,q):0;if(lined&&ahead>std::max(closing(me,t.at)*1.2,8.0))continue;
        const bool in_way=ahead>0&&std::abs(along(0x204,q))<2.5;car|=in_way;
        if(car){if(in_way)cars.push_back((uint16_t)half(q));continue;}
        const Near a{k==3?-1:d,(uint16_t)half(q)};
        if(found.size()<most){found.push_back(a);continue;}
        if(!many){many=true;std::stable_sort(found.begin(),found.end(),by);}
        if(!found.empty()&&a.d<found.back().d){found.pop_back();found.insert(std::upper_bound(found.begin(),found.end(),a,by),a);}}
    const uint32_t n=std::min((uint32_t)(car?cars.size():found.size()),most);for(uint32_t i=0;i<n;i++)put_half(out+2*i,car?cars[i]:found[i].num);
    put(np,n);
}
// 0x8008B428: the nearest one, looked for in growing squares.
uint32_t nearest(uint32_t from,uint32_t kinds){
    const uint32_t me=half(from);const int32_t x=sword(from+12),z=sword(from+20);int32_t best=0x7fff0000;uint32_t won=224;
    const auto cell=[](int32_t v,int32_t o){return ((int32_t)((uint32_t)v-(uint32_t)o)>>21)+11;};
    int cx=cell(x,org_x),cz=cell(z,org_z);stamp++;
    for(int size=1;won==224;size+=2,cx--,cz--){
        const auto in=[](int v){return (unsigned)v<kCells;};if(!in(cx)&&!in(cz)&&!in(cx+size)&&!in(cz+size))break;
        for(int i=std::max(cz,0);i<std::min(cz+size,kCells);i++)for(int j=std::max(cx,0);j<std::min(cx+size,kCells);j++)for(int e=head[i*kCells+j];e>=0;e=pool[e].next){
            const int k=pool[e].kind;Thing&t=things[k][pool[e].idx];if(!(kinds>>k&1u)||t.stamp==stamp)continue;t.stamp=stamp;
            const uint32_t q=number_at(k,t.at);if(half(q)==me||(k==1&&word(t.at+604)!=4))continue;
            const int32_t d=near_of(sword(q+12)-x,sword(q+20)-z);if(d<best){best=d;won=half(q);}}}
    return won;
}
// 0x800A7AB4: a knock goes on to the riders who touch this one.
uint32_t contact(uint32_t n){const uint32_t at=wide(n)?F.rows+(n>>6&3u)*16u+(n>>4&1u)*4u:ROWS+(n>>4)*4u;return word(at)>>((n&15u)*2)&3u;}
void pass_on(CPUState*c,uint32_t s,uint32_t a1,uint32_t not_n){
    const uint32_t me=half(s+172),mine=contact(me);if(!mine)return;Guest g(c);
    for(uint32_t i=0;(int32_t)i<sword(COUNT);i++){
        const uint32_t n=rr_num(i);if(n==me||n==(not_n&0xffffu)||!(contact(n)&mine))continue;
        const uint32_t o=word(RIDERS)+RS*i;if(n<me?g(0x800AB7A0u,s,o,1):g(0x800AB7A0u,o,s,1))g(0x800A8DF0u,o,a1,1);}
}
}
extern "C" void rr_big_fn(CPUState*c,uint32_t fn){
    const uint32_t ra=c->gpr[31];
    if(fn==0x800A4774u)collide(c,c->gpr[4]);
    else if(fn==0x8008AE94u)around(c);
    else if(fn==0x8008B428u)c->gpr[2]=nearest(c->gpr[4],c->gpr[5]);
    else if(fn==0x800A7AB4u)pass_on(c,c->gpr[4],c->gpr[5],c->gpr[6]);
    c->pc=ra;
}

// ---- Making the field (the race loader) ----
namespace {
bool wanted(){return rrpc::thrash_riders()>kStockRacers&&rrpc::thrash_race()&&!rrpc::netplay()&&psx_ram_8mb_active();}
void reset(){F=Field();g_rr_big=0;g_rr_att=31;g_rr_row=0;g_rr_more=0;for(Set&s:sets)s={};marks.clear();pool_n=0;std::fill(std::begin(head),std::end(head),(int16_t)-1);}
std::vector<Spot>starts(){std::vector<Spot>v;for(int e=0;e<F.grid_n;e++)if(F.grid[e].idx>=1&&F.grid[e].idx<=15)v.push_back(F.grid[e]);std::sort(v.begin(),v.end(),[](const Spot&a,const Spot&b){return a.dist<b.dist;});return v;}
// The k-th place of the grid, from Player 1's end. The disc's fifteen stand 16 units apart over 224, left and right in turn. More
// riders share the same stretch, but never closer than 2.5 to the next one along: four columns in the riders' own lane, eight over
// both lanes past 32 riders, each beside a column far from the last. The next bike in a column is then 20 or more ahead (owner,
// 28 Dec: "spread out enough"; 8 ahead and 0.7 beside, as first made, had 18 of 100 off their bikes in 15 s).
int columns(){return F.racers>32?8:4;}
int column(int k){static const int kFour[4]={0,2,1,3},kEight[8]={0,4,2,6,1,5,3,7};return columns()==8?kEight[k%8]:kFour[k%4];}
Spot start(const std::vector<Spot>&s,int k){
    const int n=columns(),c=column(k);const double step=std::max(224.0/(F.racers-2),2.5),side=n==8?-4.6+9.2*c/7:-4.6+4.2*c/3;
    Spot q;q.idx=1+k%15;q.side=(int32_t)(side*65536);q.dist=s[0].dist+(int32_t)(k*step*65536);return q;
}
// How far beside the course's racing line the riders of a column keep (rr_line). The disc has two lines, 0 and 2.
double line_of(int c){return columns()==8?-0.4+4.0*c/7:-0.2+1.0*c;}
}
namespace rrpc {
bool field_on(){return F.on;}
int field_riders(){return F.on?(int)word(COUNT):0;}
int field_ai(int i,unsigned players){
    const int n=F.on?(int)word(COUNT):kStockRacers;if(i<0||i>=n||i==16||i==17)return -1;
    uint32_t base;uint16_t num;std::memcpy(&base,memory_get_ram_ptr()+(RIDERS&0x1fffffu),4);std::memcpy(&num,memory_get_ram_ptr()+((base+RS*(uint32_t)i+172)&(F.on?0x7fffffu:0x1fffffu)),2);
    const uint32_t seat=seat_of(num);return seat<players||(!F.on&&num>=16)?-1:(int)seat;}
bool field_owns(uint32_t a){return a>=kHigh&&a<kTop&&psx_ram_8mb_active();}
uint32_t field_ring(uint32_t*n){if(!wanted())return 0;*n=kPolygons;return kRingAt;}
// The heap call (pc_services.cpp, __wrap_func_8001447C); true: done, from the extra memory.
bool field_alloc(CPUState*c){
    const uint32_t ra=c->gpr[31],ask=c->gpr[4];
    if(trace()){static int n=0;if(n++<4000)std::printf("rr-heap: %u for 0x%08X\n",ask,ra);}
    const auto give=[&](uint32_t at){c->gpr[2]=at;c->pc=ra;return true;};
    if(ra==0x80067D84u){
        reset();const int n=(int)c->gpr[21];const uint32_t at=c->gpr[20];
        if(!wanted()||word(word(CFG)+48)!=1||ask!=RS*(uint32_t)n||n!=kStockGrid||at<0x80010000u||at+12u*(uint32_t)n>0x80200000u){if(trace()&&wanted())std::printf("rr-field: not made: %d in the grid, %u bytes, list 0x%08X, players %u\n",n,ask,at,word(word(CFG)+48));return false;}
        F.racers=std::min(thrash_riders(),kMost);F.grid_n=n;F.grid_at=at;F.places=n+F.racers-kStockRacers+1;
        for(int e=0;e<n;e++)F.grid[e]={sword(at+12*e),sword(at+12*e+4),sword(at+12*e+8)};
        const auto s=starts();if(s.size()!=15){reset();return false;}
        for(size_t k=0;k<s.size();k++)for(int e=0;e<n;e++)if(F.grid[e].idx==s[k].idx){const Spot q=start(s,(int)k);put(at+12*e+4,(uint32_t)q.side);put(at+12*e+8,(uint32_t)q.dist);}   // put back in field_make
        if(trace())for(int e=0;e<n;e++)std::printf("rr-field: grid %d idx %d side %.2f dist %.2f\n",e,F.grid[e].idx,F.grid[e].side/65536.0,F.grid[e].dist/65536.0);
        F.riders=take(RS*(uint32_t)F.places);F.bikes=take(BS*(uint32_t)F.places);F.cards=take(CS*(uint32_t)F.places);F.slots=take(128);F.rows=take(64);F.extra=take(256);F.names=take(1024+16*kNewNames);
        F.asked=true;return give(F.riders);}
    if(!F.asked&&!F.on)return false;
    if(ra==0x80067DB4u)return give(F.bikes);
    if(ra==0x8005D1D4u||ra==0x8005D1ECu)if(const uint32_t at=take(ask))return give(at);   // the riders' animations
    return false;
}
}
namespace {
// One rider more, with the game's own 0x80065A94 (as the loader calls it), at the next free place; his record is ours.
uint32_t make_one(CPUState*c,int look,const Spot&at,uint32_t used){
    const uint32_t sp=c->gpr[29],spot=sp+40,bits=sp+2304,seat=word(COUNT),n=rr_num(seat);
    uint8_t recs[CS*20],slots[48],a,b;
    std::memcpy(recs,ram(RECS),sizeof recs);std::memcpy(slots,ram(SLOT_OF),sizeof slots);a=byte_at(GANG+n);b=byte_at(GANG+n+32);
    put(spot,(uint32_t)at.side);put(spot+4,(uint32_t)at.dist);put(spot+8,0);put(bits,used);put(sp+16,0);
    const uint32_t r=gcall(c,0x80065A94u,0x80068164u,spot,sp+256,(uint32_t)look,bits);
    const bool ok=r==F.riders+RS*seat&&half(r+0xAC)==n&&half(word(r+852)+0xAC)==n+32;
    if(ok){const uint32_t rec=word(r+0x43C),mine=F.cards+CS*seat;*ram(F.slots+seat)=(uint8_t)((rec-RECS)/CS);std::memcpy(ram(mine),ram(rec),CS);put(r+0x43C,mine);}
    std::memcpy(ram(RECS),recs,sizeof recs);std::memcpy(ram(SLOT_OF),slots,sizeof slots);*ram(GANG+n)=a;*ram(GANG+n+32)=b;
    return ok?r:0;
}
// ---- A name each (owner, 28 Dec 2026: "the main cast of riders keep their name and then after that they use names we
// add in") ----
// A rider's name is a number (record +38) into the race's text list *(0x8005B544). The main cast keep theirs. The others
// get Jail Break's own characters first (three a gang, as on its Alias row), then the rest of the disc's rider names (34-65:
// DeSades and Kaffe Boys by turns of eight), then new ones in the style of their gang: rough cruiser names, and short, quick
// ones like Kat, Dru, Trix and Sin. The new ones are entries 182-255 of a copy of the list in the extra memory.
constexpr uint32_t TEXTS=0x8005B544u;constexpr int kFirstNew=182,kAliases=3;
const char*const kNames[2][kNewNames/2]={
    {"Switch","Stacks","Brick","Hacksaw","Havoc","Roadkill","Hatchet","Diesel","Reaper","Gristle","Sledge","Bonesaw","Rhino","Buckshot","Fang","Anvil","Lugnut","Razor","Stitch","Ratchet",
     "Bruiser","Sludge","Grim","Tank","Shank","Axle","Mad Dog","Cinder","Spike","Gasket","Torch","Rusty","Wrench","Badger","Sprocket","Slag","Mudflap"},
    {"Chops","Kat","Dru","Jett","Nadia","Kenji","Vex","Gunther","Roxy","Dash","Suki","Dieter","Jinx","Blitz","Zara","Kiko","Slick","Anya","Nix","Klaus",
     "Turbo","Mika","Rio","Apex","Lola","Yuri","Drift","Lex","Neon","Milo","Ziggy","Flash","Redline","Ace","Chicane","Zip","Bolt"}};
std::string bare(uint32_t text){   // without the rank, in small letters
    std::string t;for(int i=0;i<20&&byte_at(text+i);i++)t+=(char)std::tolower(byte_at(text+i));
    for(const char*r:{"cp ","lt ","gr "})if(!t.compare(0,3,r))return t.substr(3);return t;}
void name_all(const uint8_t*picked,int n){
    const uint32_t list=word(TEXTS);if(!F.names||(list&0xffe00000u)!=0x80000000u&&list!=F.names)return;
    if(list!=F.names){   // the copy, once a race
        if(bare(word(list+4*34))!="draco"||bare(word(list+4*65))!="sin"){std::printf("rr-field: not the text list this was written for\n");std::fflush(stdout);return;}
        std::memcpy(ram(F.names),ram(list),4*kFirstNew);
        for(int i=0;i<kNewNames;i++){const uint32_t at=F.names+1024u+16u*(uint32_t)i;std::memset(ram(at),0,16);std::strncpy((char*)ram(at),kNames[i/(kNewNames/2)][i%(kNewNames/2)],15);put(F.names+4u*(uint32_t)(kFirstNew+i),at);}
        put(TEXTS,F.names);}
    std::set<std::string>taken;const auto text=[](int id){return word(F.names+4u*(uint32_t)id);};
    const int all=(int)word(COUNT);
    for(int i=0;i<all&&i<kStockGrid;i++)taken.insert(bare(text(picked&&i>=1&&i<n&&i<16?picked[i]:byte_at(word(F.riders+RS*(uint32_t)i+0x43C)+38))));
    std::vector<int>pool[2];
    const auto fresh=[&](int g,int k){const int id=kFirstNew+g*(kNewNames/2)+k;if(!taken.count(bare(text(id))))pool[g].push_back(id);};
    for(int g=0;g<2;g++)for(int k=0;k<kAliases;k++)fresh(g,k);
    for(int id=34;id<66;id++)if(!taken.count(bare(text(id)))){pool[(id-34)>>3&1].push_back(id);taken.insert(bare(text(id)));}
    for(int g=0;g<2;g++)for(int k=kAliases;k<kNewNames/2;k++)fresh(g,k);
    size_t at[2]{};int turn[2]{};
    for(int i=kStockGrid;i<all;i++){
        const uint32_t rec=word(F.riders+RS*(uint32_t)i+0x43C);int g=(byte_at(rec+1)&15)==1;if(at[g]>=pool[g].size())g^=1;
        if(at[g]<pool[g].size())*ram(rec+38)=(uint8_t)pool[g][at[g]++];
        // Clothes by rank (owner, 28 Dec: Jail Break's own as captains, "a mix of gr, lt skins" for the rest): field_dress wears them.
        const int gang=(byte_at(rec+1)&15)==1,k=byte_at(rec+38)-kFirstNew-gang*(kNewNames/2);static const uint8_t kTurn[4]={4,1,3,2};
        F.look[i]=k>=0&&k<kAliases?(uint8_t)(5+gang*kAliases+k):kTurn[turn[gang]++&3];}
    if(trace()){for(int i=0;i<all;i++){const uint32_t rec=word(F.riders+RS*(uint32_t)i+0x43C);std::printf("rr-name: %d gang %d who %d %s\n",i,byte_at(rec+1)&15,byte_at(rec+1)>>4,(const char*)ram(text(byte_at(rec+38))));}std::fflush(stdout);}
}
void field_make(CPUState*c){
    F.asked=false;
    for(int e=0;e<F.grid_n;e++){put(F.grid_at+12*e+4,(uint32_t)F.grid[e].side);put(F.grid_at+12*e+8,(uint32_t)F.grid[e].dist);}
    if(word(RIDERS)!=F.riders||word(BIKES)!=F.bikes||(int)word(COUNT)!=F.grid_n){std::printf("rr-field: the loader made %u riders, not %d\n",word(COUNT),F.grid_n);std::fflush(stdout);reset();return;}
    const int all=F.places-1;const uint8_t cap=(uint8_t)F.places;*ram(CAPS)=cap;*ram(CAPS+2)=cap;
    g_rr_big=1;g_rr_att=15;g_rr_row=(F.rows-ROWS)/4;g_rr_more=(uint32_t)(all-kStockGrid);
    const uint32_t bits=c->gpr[29]+2304,bits_was=word(bits);const uint8_t me=byte_at(word(F.riders+0x43C)+1);
    const uint32_t used=1u<<((me>>4)+10*(me&15));      // the one look that is taken: Player 1's
    const auto s=starts();
    for(size_t k=0;k<s.size();k++)F.line[s[k].idx]=(uint8_t)(1+column((int)k));
    for(int k=(int)s.size();(int)word(COUNT)<all;k++){
        const uint32_t seat=word(COUNT),r=make_one(c,1+k%15,start(s,k),used);
        if(!r){std::printf("rr-field: rider %u was not made\n",seat);std::fflush(stdout);put(COUNT,seat);break;}
        const uint32_t list=half(r+0x140)?ACTIVE:FAR,node=r+0x440,tail=word(list+4);
        put(tail,node);put(node+4,tail);put(list+4,node);put(node,list);
        put(RACERS,word(RACERS)+1);F.line[seat]=(uint8_t)(1+column(k));
    }
    put(bits,bits_was);F.racers=(int)word(RACERS);F.on=true;g_rr_more=word(COUNT)-kStockGrid;
    name_all(nullptr,0);
    psx_mod_counter_add("rr.field.races",1);
    std::printf("rr-field: %d racers, %u riders, %u KB used\n",F.racers,word(COUNT),(F.next-kHigh)/1024);std::fflush(stdout);
}
// ---- The race counter ("12/16"): the PS1's draws a 1 or nothing before each last digit ----
// One digit: glyph 0-9 of a table (16 bytes: +2 w, +3 h, +4 its texture) into a 36-byte sprite, as 0x800606F8 does.
void digit(uint32_t prim,uint32_t glyph){
    if(byte_at(prim+32))return;const uint32_t size=(uint32_t)byte_at(glyph+3)<<16|byte_at(glyph+2);
    put(prim+8,word(prim+24));put(prim+12,word(glyph+4));put(prim+16,size);put(prim+28,size);
}
// A number: its tens sprite and the one after it. From 100 on a first digit of ours goes in front (F.extra, 36 bytes a
// sprite) and the total's three move right by a digit, so it does not run into the "/".
void number(uint32_t tens,int n,uint32_t glyphs,uint32_t first,bool right){
    if(n>=10)digit(tens,glyphs+16u*(uint32_t)(n/10%10));digit(tens+36,glyphs+16u*(uint32_t)(n%10));
    if(n<100)return;
    const int step=(int16_t)half(tens+36+24)-(int16_t)half(tens+24);
    std::memcpy(ram(first),ram(tens),36);digit(first,glyphs+16u*(uint32_t)(n/100));
    if(right){for(uint32_t s:{tens,tens+36})put_half(s+8,(uint16_t)(half(s+24)+step));}else put_half(first+8,(uint16_t)(half(tens+24)-step));
}
int counted=0;                    // Player 1's place as shown
}
// 0x80060A58: the digits are written (s1 the sprites, s2 the rider, s3 the place last written).
extern "C" void rr_count_write(CPUState*c){
    if(!F.on||c->gpr[18]!=F.riders)return;
    const uint32_t s1=c->gpr[17],rec=word(F.riders+0x43C);
    if(!word(rec+40)&&byte_at(rec+39)<247)counted=(int)gcall(c,0x800138E8u,0x800607D0u,F.riders,0);
    const int p=std::clamp(counted,1,F.racers);
    number(s1+1620,p,0x800D4620u,F.extra,false);number(s1+1728,F.racers,0x800D4710u,F.extra+36,true);
    put(c->gpr[19],(uint32_t)(p>=10?10+p%10:p));counted=p;
}
// 0x80060BE4: they are linked into the picture (s4 the list). The first digits follow.
extern "C" void rr_count_link(CPUState*c){
    if(!F.on||c->gpr[18]!=F.riders)return;
    const uint32_t s1=c->gpr[17],list=c->gpr[20];
    const auto link=[&](uint32_t s){if(byte_at(s+32))return;put(s,(word(s1+1764)&0xFF000000u)|(word(list)&0xFFFFFFu));put(list,s&0xFFFFFFu);};
    if(counted>=100)link(F.extra);if(F.racers>=100)link(F.extra+36);
}
// ---- A line for everyone ----
// A rider with nobody to fight steers for a point ahead on the course's racing line (+0x370) plus an offset (+0x37C).
// 0x800BA7F4 sets that offset: none for riders with an odd number, 2 units towards the middle of the road for the others. So a
// hundred riders shared two lines, and ran into each other within two seconds of the start. In a big race everyone gets an
// offset, and its size is his own: that of the column he starts in, so nobody has to cross over.
//
// The line also goes round cars. The disc's riders ride for a car until it is close and then dodge, which works for a few: in a
// pack the ones beside him are in the way, and one car stopped in the riders' lane had 41 of 100 off their bikes. So from five
// seconds before he reaches a car a rider's line runs past it, on the side he is on already; the columns move over together and
// keep their order. Cars met at about the same time count as one. No way past on the road: his line stays, and he dodges.
// Places are across the road (+0x158), in the road's own direction.
namespace {
constexpr double kPast=2.6,kEase=1.7,kEdge=5.6,kSoon=5,kTogether=1.5;   // from a car's middle; where the shift fades out; the road's edge; seconds
double past_cars(uint32_t s,double x){
    struct Car{double t,at;}cars[32];int n=0;const Desc d=desc(3);const double speed=sword(s+480)/65536.0;
    for(int i=0;i<=d.last&&n<32;i++){
        const uint32_t o=d.base+d.stride*(uint32_t)i;if(!(int16_t)half(o+320))continue;
        const uint32_t q=number_at(3,o);double ahead=0,same=0;
        for(uint32_t k=0;k<3;k++){const double f=(int16_t)half(s+528+2*k)/4096.0;ahead+=f*((double)sword(q+12+4*k)-sword(s+504+4*k))/65536;same+=f*(int16_t)half(o+444+2*k)/4096.0;}
        const double dx=((double)sword(q+12)-sword(s+504))/65536,dz=((double)sword(q+20)-sword(s+512))/65536,far=std::sqrt(dx*dx+dz*dz);
        if(ahead<-6||std::abs(same)<.7)continue;   // behind him, or on another road
        const double t=ahead<10?0:far/std::max(speed-sword(o+480)/65536.0*same,1.0);if(t<kSoon)cars[n++]={t,sword(o+344)/65536.0};}
    std::sort(cars,cars+n,[](const Car&a,const Car&b){return a.t<b.t;});
    for(int i=0;i<n;){
        int e=i;while(e<n&&cars[e].t<=cars[i].t+kTogether)e++;
        double lo=0,hi=-1;std::sort(cars+i,cars+e,[](const Car&a,const Car&b){return a.at<b.at;});
        for(int k=i;k<e;k++){   // the stretch of road these cars take up around his line
            if(hi<lo||cars[k].at-kPast>hi){if(hi>=lo&&x<hi+kEase)break;lo=cars[k].at-kPast;}
            hi=cars[k].at+kPast;}
        const double mid=(lo+hi)/2,h=(hi-lo)/2,off=std::abs(x-mid);
        if(off<h+kEase){
            const double is=sword(s+344)/65536.0;   // where he is: once clearly to one side of them he stays there
            bool left=(std::abs(is-mid)>1?is:x)<mid;if(left?lo<-kEdge:hi>kEdge){if(left?hi>kEdge:lo<-kEdge)return x;left=!left;}
            const double y=h+off*kEase/(h+kEase);return std::clamp(left?mid-y:mid+y,std::min(-kEdge,x),std::max(kEdge,x));}
        i=e;std::sort(cars+i,cars+n,[](const Car&a,const Car&b){return a.t<b.t;});}
    return x;
}
}
extern "C" void rr_line_ask(CPUState*c){if(F.on&&F.line[seat_of(half(c->gpr[17]+172))&127])c->gpr[4]=1;}   // 0x800BA858: a0 odd, an offset
extern "C" void rr_line(CPUState*c){   // 0x800BA9C8: the offset is made, on the stack
    const uint32_t s=c->gpr[17];if(!F.on)return;const int k=F.line[seat_of(half(s+172))&127];const int32_t v=sword(c->gpr[29]+24);
    if(!k||std::abs(v)!=0x20000)return;
    F.lined[seat_of(half(s+172))&127]=word(word(CFG)+16)+1;
    // The offset is along the racing line's own sideways direction (+0x368), which may point against the road's (its +2, +6).
    const uint32_t road=word(s+340);
    const double way=(int)(int16_t)half(road+2)*(int16_t)half(s+872)+(int)(int16_t)half(road+6)*(int16_t)half(s+876)<0?-1:1;
    const double line=(int16_t)half(s+878)/2048.0,x=line+way*(v<0?-1:1)*line_of(k-1);   // where the racing line (+0x36E) and his own run
    put(c->gpr[29]+24,(uint32_t)(int32_t)(way*(past_cars(s,x)-line)*65536));
}
extern "C" void __wrap_func_800138E8(CPUState*c){
    if(F.asked&&(!c->pc||c->pc==0x800138E8u)&&c->gpr[31]==0x80068234u&&!c->gpr[19])field_make(c);
    __real_func_800138E8(c);
}
namespace rrpc{void field_names(const uint8_t*picked,int n){if(F.on)name_all(picked,n);}
int field_look(int seat){return F.on&&seat>=kStockGrid&&seat<128?F.look[seat]:0;}}
