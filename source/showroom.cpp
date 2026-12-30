/* Rider look showroom. LGPL-2.1-or-later. Independently authored; no game
 * code or data is included, only the addresses and values the game uses.
 *
 * Profile > Rider look on the main menu opens the game itself as a
 * showroom: a Time Trial is started with the game's own menus (Solo > Time
 * Trials > Race, selections written as the game's cursor), the player's bike
 * stands on the start line (no input reaches the game), the race draws the
 * player's real rider and bike, and the look rows apply live through
 * rider_enhancements.cpp (look_apply, a few times a second). Back leaves the way
 * a player would: the game's pause menu, Quit, Yes, the results screen, back
 * to the main menu, where the PC menu opens again on Profile.
 *
 * The race overlay (RASHCDG, checked by its instructions):
 *  - 0x80067AC4 draws each rider, bike and car, before the view itself.
 *  - 0x800C8B24 draws one view (a0 = view) through the view's camera, whose
 *    pointer is at 0x8005AEC0 + 4 * view: +0x10 position << 10, +0x1C position,
 *    +0x5C rotation (3 x 3 s16, Q12; rows right, down (scaled by the vertical
 *    aspect, about 0.83), forward; view = R * (world - position)). The game
 *    copies it for its draws (0x800CCE08, 0x800D8868 + 0x70 * k, ...), so the
 *    circling camera is written at every race frame's start (0x8001CD5C) and
 *    kept: the parked race has nothing else to use the chase camera for.
 *  - 0x800C8CD4 draws a view's HUD when the byte 0x800D8060 + view is set:
 *    cleared at its entry, so the showroom has no speedometer or timers.
 * The side panel and the loading cover are host images (rr_ui_preview). */
#include "ram_range.h"
#include "showroom.h"
#include "rider_enhancements.h"
#include "netplay_session.h"
#include "demo_courses.h"
#include "cpu_state.h"
#include "mod_plugins.h"
#include "hd_font_data.h"
#include "owner_assets.h"
#include "controls_screen.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
extern "C" uint8_t* memory_get_ram_ptr(void);
extern "C" CPUState* debug_cpu_ptr;
extern "C" void gpu_write_gp0(uint32_t);
extern "C" int rr_gp0_free(void);
extern "C" int rr_look_count(int kind);
extern "C" const char* rr_look_name(int kind,int value);
extern "C" uint32_t rr_tag_rgb(int value);
extern "C" int rr_prompt_icon(int button,uint32_t*out,int w,int h);   // controls_screen.cpp: Player 1's button icons
extern "C" unsigned rr_prompt_serial(void);
extern "C" int rr_ui_aspect(void);   // native_ui.cpp: 0 4:3, 1 16:9, 2 21:9
namespace rrpc{int own_bike(int rank,int kind,int sheet);}   // rider_enhancements.cpp
using rrpc::own_bike;
namespace {
using rrpc::RiderOptions;using rrpc::rider_options;using rrpc::save_rider_options;
const double kPi=3.14159265358979323846;
uint32_t word(uint32_t p){uint32_t v;std::memcpy(&v,memory_get_ram_ptr()+(p&RR_RAM_MASK),4);return v;}
uint8_t byte_at(uint32_t p){return memory_get_ram_ptr()[p&RR_RAM_MASK];}
bool ram(uint32_t p,uint32_t n){return p>=0x80000000u&&p<RR_RAM_TOP&&n<=RR_RAM_TOP-p;}
bool racing(){uint32_t c=word(0x8005B2F8);return c>=0x80010000u&&ram(c,0x40)&&byte_at(c)==1;}
bool root_menu(){return word(0x8009C5C8)==0x800990B4u&&word(0x8009C5B8)==1&&word(0x8009C5BC)==3;}
bool frontend(){return word(0x80069D98)==0x25058C84u;}
bool race_overlay(){return word(0x800C6E98)==0x24A500A2u&&word(0x800C5F9C)==0x240500A9u&&word(0x800C8B24)==0x27BDFFD0u&&word(0x800C8CD4)==0x27BDFFE8u;}
uint32_t player_record(){uint32_t base=word(0x8005B3A0);if(!ram(base,16*0x448))return 0;for(unsigned i=0;i<16;i++)if((word(base+i*0x448+0xAC)&0xffff)==0)return base+i*0x448;return 0;}

// PS1 pad bits (active low).
enum:uint16_t{SELECT=1<<0,R2=1<<9,START=1<<3,UP=1<<4,RIGHT=1<<5,DOWN=1<<6,LEFT=1<<7,L1=1<<10,R1=1<<11,TRIANGLE=1<<12,CIRCLE=1<<13,CROSS=1<<14,SQUARE=1<<15};
int key_turn;uint64_t last_turn;bool key_q,key_e;   // Q / E held: turn the camera
uint64_t mouse_at;bool mouse_shown;                // the pointer, shown while the mouse moves in the showroom
// Time Trials > Race Options rows Opponents, Traffic, Cops: menu list descriptors
// {count 2, action 7, handler 0x0B / 0x0C / 0x0D, selected: 0 On, 1 Off}
// (frontend overlay data). The showroom turns each one Off with the game's own
// Right press, and back On afterwards, so the player's choice stays theirs.
// Cross leaves the page keeping the choices; Triangle throws them away.
const uint32_t OPTIONS=0x800884B0;uint32_t tt_menu;int opt_row,turned_off;
bool options_ready(){for(int i=0;i<3;i++)if((word(OPTIONS+8*i)&0xFFFFFF)!=(0x000702u|(uint32_t)(0x0B+i)<<16))return false;return true;}
bool option_on(int i){return options_ready()&&byte_at(OPTIONS+8*i+3)==0;}
// One look at the Race Options page (cursor at menu + 4: rows 2-4): the cursor
// is brought to opt_row with Down, then Right until the row reads what is wanted
// (off: every row Off, noting those turned; else: the turned rows On again);
// a press the menu misses is simply made again. 1 when all three rows are done.
int options_step(uint32_t menu,uint64_t now,bool off);
enum Phase{OFF,TO_RACE,LIVE,LEAVING};
Phase phase=OFF;int step;uint64_t step_at,press_until,phase_at,last_poll;uint32_t menu_at_step;
uint16_t last_real=0xffff;uint64_t last_key;
int row;double yaw,yaw_base;bool yaw_set;
std::atomic<int> shown{-1};
int bike_view;uint32_t bike_own;uint16_t bike_own_set;   // the bike shown (set_bike_view): 0 the own, else 1 + its place in kShowBikes; the own model and texture set
std::string bike_caption();

// One press: the button down for 120 ms, from now.
uint16_t pressing;
void press(uint16_t b,uint64_t now){pressing=b;press_until=now+130;}
// The page's own cursor is not readable in step with the presses, so the row
// under it is found by what a Right press changes: a row that ends up wrong
// gets Right again, then Down moves on (Up instead once Down stops moving).
// off: every row Off (turned_off: the rows that were On); else those On again.
int opt_sub,opt_last=-1,opt_dir=1,opt_same;uint8_t opt_before[3];
bool option_target(int i,bool off){return off?false:(turned_off>>i&1)!=0;}   // On wanted?
int options_step(uint32_t,uint64_t now,bool off){
    if(!options_ready())return 0;
    bool done=true;for(int i=0;i<3;i++)if(option_on(i)!=option_target(i,off))done=false;
    if(opt_sub==0){
        if(done){opt_sub=0;opt_last=-1;opt_same=0;return 1;}
        for(int i=0;i<3;i++)opt_before[i]=byte_at(OPTIONS+8*i+3);press(RIGHT,now);opt_sub=1;step_at=now+500;return 0;}
    int c=-1;for(int i=0;i<3;i++)if(byte_at(OPTIONS+8*i+3)!=opt_before[i])c=i;
    if(c<0){opt_sub=0;step_at=now+200;return 0;}   // the press was missed: again
    if(off&&opt_before[c]==0&&!(turned_off>>c&1)){turned_off|=1<<c;psx_mod_counter_add(c==0?"rr.showroom.opponents_off":c==1?"rr.showroom.traffic_off":"rr.showroom.cops_off",1);}
    if(option_on(c)!=option_target(c,off)){for(int i=0;i<3;i++)opt_before[i]=byte_at(OPTIONS+8*i+3);press(RIGHT,now);step_at=now+500;return 0;}
    if(done){opt_sub=0;opt_last=-1;opt_same=0;return 1;}
    if(c==opt_last&&++opt_same>=2){opt_dir=-opt_dir;opt_same=0;}else if(c!=opt_last)opt_same=0;
    opt_last=c;press(opt_dir>0?DOWN:UP,now);opt_sub=0;step_at=now+500;return 0;
}
uint16_t script_out(uint64_t now){return now<press_until?(uint16_t)~pressing:0xffff;}

// ---- look rows ----
// One player's look at a time, on two pages: row 0 chooses the player (pseat),
// row 1 the page, then the page's settings: the look (bike paint, name tag,
// outfit, colours) and the race HUD's bars (who they are for, then each bar's
// four states). Colours is a preset, or Custom (owner, 17 Dec: "it should be an
// option, preset or custom"): the outfit's own colours, with a row for each part
// and the skin under it on the same page.
struct Page{const char*title;int n;int kinds[9];};
const Page pages[]={{"LOOK",4,{RR_LOOK_PAINT,RR_LOOK_TAG,RR_LOOK_OUTFIT,RR_LOOK_COLOUR}},
    {"HUD BARS",9,{RR_LOOK_BARS_FOR,RR_LOOK_LIFE_FULL,RR_LOOK_LIFE_MID,RR_LOOK_LIFE_LOW,RR_LOOK_LIFE_FLASH,RR_LOOK_BIKE_FULL,RR_LOOK_BIKE_MID,RR_LOOK_BIKE_LOW,RR_LOOK_BIKE_FLASH}}};
const int PAGES=(int)(sizeof pages/sizeof*pages);
const char*kind_names[RR_LOOK_ALL]={"Bike paint","Name tag","Outfit","Colours","Jacket","Trousers","Gloves","Boots","Helmet","Skin","Jacket pattern","Trousers pattern","Helmet pattern","Colours for",
    "Health: full","Health: middle","Health: low","Health: flashing","Bike: full","Bike: middle","Bike: low","Bike: flashing"};
int pseat,page;
int seat_of(int){return pseat;}
bool custom_rows(){return page==0&&rr_colour_custom(rider_options().colour[pseat]);}   // the part rows under Colours
const int part_rows[]={RR_LOOK_JACKET,RR_LOOK_JACKET2,RR_LOOK_TROUSERS,RR_LOOK_TROUSERS2,RR_LOOK_GLOVES,RR_LOOK_BOOTS,RR_LOOK_HELMET,RR_LOOK_HELMET2,RR_LOOK_SKIN};
int look_rows(){return 2+pages[page].n+(custom_rows()?(int)(sizeof part_rows/sizeof*part_rows):0);}
// The Look page's last row is Random look (owner, 23 Dec): a new outfit, colour set and bike paint.
int dice_row(){return page==0?look_rows():-1;}
int nrows(){return look_rows()+(page==0?1:0);}
int kind_of(int row){if(row<2||row>=look_rows())return -1;const int i=row-2;return i<pages[page].n?pages[page].kinds[i]:part_rows[i-pages[page].n];}
bool part_kind(int k){return k>=RR_LOOK_JACKET&&k<=RR_LOOK_HELMET2;}
int&look_value(RiderOptions&o,int k,int s){return k==RR_LOOK_PAINT?o.paint[s]:k==RR_LOOK_TAG?o.tag[s]:k==RR_LOOK_OUTFIT?o.outfit[s]:k==RR_LOOK_COLOUR?o.colour[s]:o.more[k-RR_LOOK_KINDS][s];}
void leave(uint64_t now,int from);
void change(int d){
    if(row==0){pseat^=1;return;}
    if(row==1){page=(page+d+PAGES)%PAGES;return;}
    RiderOptions next=rider_options();
    if(row==dice_row()){static uint64_t x=SDL_GetPerformanceCounter()|1;   // each choice stepped on a random number of times, so what the list skips stays skipped
        for(const int k:{RR_LOOK_OUTFIT,RR_LOOK_COLOUR,RR_LOOK_PAINT}){int&v=look_value(next,k,pseat);x^=x<<13;x^=x>>7;x^=x<<17;
            for(int n=1+(int)((x>>24)%29);n>0;n--)v=rr_look_step(k,v,1);
            for(int n=0;n<4&&k==RR_LOOK_COLOUR&&rr_colour_custom(v);n++)v=rr_look_step(k,v,1);}
        if(save_rider_options(next)){rider_options()=next;psx_mod_counter_add("rr.showroom.rolls",1);row=dice_row();}return;}   // leaving Custom takes the part rows away: stay on this row
    const int k=kind_of(row);if(k<0)return;int&v=look_value(next,k,pseat);v=rr_look_step(k,v,d);
    if(save_rider_options(next)){rider_options()=next;psx_mod_counter_add("rr.showroom.changes",1);}}

// ---- host images: HD lettering (Roboto Flex outlines, hd_font_data.h) ----
struct Image{int w=0,h=0;std::vector<uint32_t>px;};
enum{REGULAR=0,BLACK=2};
double cap_units(int style){static double cache[RR_HD_STYLES];if(cache[style])return cache[style];
    const int16_t*d=rr_hd_data+rr_hd_index[style]['H'-RR_HD_FIRST];int nc=*d++,top=0;for(int c=0;c<nc;c++){int np=*d++;for(int i=0;i<np;i++,d+=2)top=std::min<int>(top,d[1]);}
    return cache[style]=top<0?-top:700;}
double text_width(int style,const char*s,double cap){double sc=cap/cap_units(style),w=0;for(;*s;s++){int c=(unsigned char)*s;if(c>=32&&c<=RR_HD_LAST)w+=rr_hd_advance[style][c-32]*sc;}return w;}
uint32_t mix(uint32_t d,uint32_t s,unsigned a){if(a>=255)return 0xff000000u|(s&0xffffff);uint32_t o=0xff000000u;for(int k=0;k<24;k+=8){unsigned x=(d>>k&255)*(255-a)+(s>>k&255)*a;o|=((x+127)/255)<<k;}return o;}
// One line, cap top at y, filled with even-odd spans at four sub-rows per pixel.
void text(Image&im,int style,const char*s,double x,double top,double cap,uint32_t rgb,double slant=0,uint32_t rgb2=0){
    struct Edge{float x0,y0,x1,y1;};std::vector<Edge>e;double sc=cap/cap_units(style),pen=x,base=top+cap,ylo=1e9,yhi=-1e9,xlo=1e9,xhi=-1e9;
    for(;*s;s++){int c=(unsigned char)*s;
        if(c>=RR_HD_FIRST&&c<=RR_HD_LAST){const int16_t*d=rr_hd_data+rr_hd_index[style][c-RR_HD_FIRST];int nc=*d++;
            for(int k=0;k<nc;k++){int np=*d++;for(int j=0;j<np;j++){const int16_t*a=d+j*2,*b=j+1<np?a+2:d;
                Edge q{(float)(pen+a[0]*sc-a[1]*sc*slant),(float)(base+a[1]*sc),(float)(pen+b[0]*sc-b[1]*sc*slant),(float)(base+b[1]*sc)};e.push_back(q);
                ylo=std::min<double>(ylo,q.y0);yhi=std::max<double>(yhi,q.y0);xlo=std::min<double>(xlo,q.x0);xhi=std::max<double>(xhi,q.x0);}d+=np*2;}}
        if(c>=32&&c<=RR_HD_LAST)pen+=rr_hd_advance[style][c-32]*sc;}
    if(e.empty())return;
    const int X0=std::max(0,(int)std::floor(xlo)),X1=std::min(im.w,(int)std::ceil(xhi)+1),Y0=std::max(0,(int)std::floor(ylo)),Y1=std::min(im.h,(int)std::ceil(yhi)+1);if(X1<=X0)return;
    std::vector<float>cov(X1-X0),xs;
    for(int y=Y0;y<Y1;y++){std::fill(cov.begin(),cov.end(),0.f);
        for(int k=0;k<4;k++){float yc=y+(k+.5f)*.25f;xs.clear();
            for(auto&q:e)if((q.y0<=yc)!=(q.y1<=yc))xs.push_back(q.x0+(yc-q.y0)/(q.y1-q.y0)*(q.x1-q.x0)-X0);
            std::sort(xs.begin(),xs.end());
            for(size_t i=0;i+1<xs.size();i+=2){float a=std::max(0.f,xs[i]),b=std::min((float)(X1-X0),xs[i+1]);if(b<=a)continue;int ia=(int)a,ib=(int)b;
                if(ia==ib){cov[ia]+=.25f*(b-a);continue;}cov[ia]+=.25f*(ia+1-a);for(int p=ia+1;p<ib;p++)cov[p]+=.25f;if(ib<X1-X0)cov[ib]+=.25f*(b-ib);}}
        const uint32_t c=rgb2?mix(rgb,rgb2,(unsigned)std::clamp((y-top)/cap*255,0.0,255.0)):rgb;
        uint32_t*out=im.px.data()+(size_t)y*im.w+X0;for(int i=0;i<X1-X0;i++){float v=cov[i];if(v<=0)continue;out[i]=mix(out[i],c,v>=1?255:(unsigned)(v*255+.5f));}}
}
void fill(Image&im,int x0,int y0,int x1,int y1,uint32_t top,uint32_t bottom){
    x0=std::max(0,x0);y0=std::max(0,y0);x1=std::min(im.w,x1);y1=std::min(im.h,y1);
    for(int y=y0;y<y1;y++){unsigned t=(unsigned)((y-y0)*255/std::max(1,y1-y0-1));uint32_t c=mix(top,bottom,t);for(int x=x0;x<x1;x++)im.px[(size_t)y*im.w+x]=c;}
}
const int PW=640,PH=1080,PW_W=PW,LIST_Y0=282,LIST_Y1=852,LIST_Y0_W=LIST_Y0;
int row_h(){return nrows()-2>13?40:nrows()-2>10?43:52;}   // the list with every part row fits above the help
// ---- colour wheel ----
// Select on a colour row (a part or a bar state) opens a wheel in place of the
// list: hue round it, strength out from the centre, brightness on the bar beside
// it. Pad: Left/Right hue, Up/Down strength, L1/R1 brightness (held, it keeps
// going); keys: arrows, Q/E; mouse: click or drag. The colour shows at once (in
// memory); Select keeps it (saved, "Custom"), Back puts the row back.
bool wheel_on,wheel_changed;int wheel_kind,wheel_before;double wh_h,wh_s=1,wh_v=1;int mouse_drag;   // 1 wheel, 2 bar
const int WCX=256,WCY=LIST_Y0_W+250,WR=196,BX0=PW_W-120,BX1=PW_W-78,BY0=WCY-WR,BY1=WCY+WR;
const int KEEP_X0=40,KEEP_X1=306,CANCEL_X0=326,CANCEL_X1=PW_W-40,BTN_Y0=LIST_Y0_W+514,BTN_Y1=LIST_Y0_W+562;
uint32_t hsv_rgb(double h,double s,double v){
    h=std::fmod(std::fmod(h,360)+360,360)/60;const int i=(int)h;const double f=h-i,p=v*(1-s),q=v*(1-s*f),t=v*(1-s*(1-f));double r,g,b;
    switch(i){case 0:r=v;g=t;b=p;break;case 1:r=q;g=v;b=p;break;case 2:r=p;g=v;b=t;break;case 3:r=p;g=q;b=v;break;case 4:r=t;g=p;b=v;break;default:r=v;g=p;b=q;}
    auto c=[](double x){return (uint32_t)std::clamp((int)(x*255+.5),0,255);};return c(r)<<16|c(g)<<8|c(b);}
void rgb_hsv(uint32_t c,double&h,double&s,double&v){
    const double r=(c>>16&255)/255.0,g=(c>>8&255)/255.0,b=(c&255)/255.0,mx=std::max({r,g,b}),mn=std::min({r,g,b}),d=mx-mn;
    v=mx;s=mx>0?d/mx:0;if(d<=0)return;   // a grey keeps the hue it had
    h=mx==r?60*std::fmod((g-b)/d+6,6):mx==g?60*((b-r)/d+2):60*((r-g)/d+4);}
// The colour a row shows: a bar state's (the game's own for Original), a part's
// (light grey for Original: the outfit's own varies).
uint32_t row_rgb(int kd,int v){if(kd>=RR_LOOK_LIFE_FULL)return rr_bar_rgb(v,(kd-RR_LOOK_LIFE_FULL)%RR_BAR_STATES);const int c=rr_part_rgb(v);return c<0?0xB0B0B0u:(uint32_t)c;}
void wheel_set(){wh_s=std::clamp(wh_s,0.0,1.0);wh_v=std::clamp(wh_v,0.0,1.0);wh_h=std::fmod(wh_h+360,360);
    look_value(rider_options(),wheel_kind,pseat)=RR_LOOK_CUSTOM|(int)hsv_rgb(wh_h,wh_s,wh_v);wheel_changed=true;}
bool wheel_open(){const int kd=kind_of(row);if(kd<0||!rr_look_is_colour(kd))return false;
    wheel_kind=kd;wheel_before=look_value(rider_options(),kd,pseat);rgb_hsv(row_rgb(kd,wheel_before),wh_h,wh_s,wh_v);wheel_on=true;wheel_changed=false;mouse_drag=0;
    psx_mod_counter_add("rr.showroom.wheel_opened",1);return true;}
void wheel_close(bool keep){
    if(!wheel_on)return;wheel_on=false;mouse_drag=0;
    if(!keep){look_value(rider_options(),wheel_kind,pseat)=wheel_before;return;}
    if(wheel_changed&&save_rider_options(rider_options()))psx_mod_counter_add("rr.showroom.changes",1);}
// A point on the panel (its pixels): on the wheel (hue, strength) or the bar.
void wheel_point(double x,double y){
    if(mouse_drag==1){const double dx=x-WCX,dy=y-WCY;wh_h=std::atan2(-dy,dx)*180/3.14159265358979;wh_s=std::min(1.0,std::sqrt(dx*dx+dy*dy)/WR);wheel_set();}
    else if(mouse_drag==2){wh_v=1-(y-BY0)/(double)(BY1-BY0);wheel_set();}}
// Three buffers: the render thread reads the front one while the next is drawn.
std::array<Image,3> panels;std::atomic<int> panel_front{-1};int panel_drawn=-1;uint64_t panel_key=~0ull;
std::array<Image,2> covers;std::atomic<int> cover_front{-1};

void draw_cover(int k,const char*line1,const char*line2){
    Image&im=covers[k];im.w=960;im.h=540;im.px.assign((size_t)im.w*im.h,0xff000000u);fill(im,0,0,im.w,im.h,0xff0a1430u,0xff03060fu);
    double w1=text_width(BLACK,line1,34);text(im,BLACK,line1,(im.w-w1)/2,236,34,0xffffffffu);
    double w2=text_width(REGULAR,line2,17);text(im,REGULAR,line2,(im.w-w2)/2,296,17,0xffb8c4e0u);
}
// ---- the panel: the showroom's own look (navy, gold, the lit row orange), in
// pages, with motion: the lit row's highlight glides to it, the tabs' underlines
// slide, a page slides in and fades up, a changed value slides in from its side
// and the wheel rises in. Each motion is an ease-out over ~0.2 s; the panel is
// drawn again each poll only while one runs.
struct Ease{double from=0,to=0;uint64_t t0=0;int ms=180;
    void go(double v,uint64_t now,int d=180){from=at(now);to=v;t0=now;ms=d;}
    void set(double v){from=to=v;t0=0;}
    double k(uint64_t now)const{if(!t0||now>=t0+(uint64_t)ms)return 1;const double t=(double)(now-t0)/ms;return 1-(1-t)*(1-t)*(1-t);}
    double at(uint64_t now)const{return from+(to-from)*k(now);}
    bool busy(uint64_t now)const{return t0&&now<t0+(uint64_t)ms;}};
Ease hl_y,tab_x,page_x,page_in,val_in,wheel_in;int val_dir,page_dir;
struct Drawn{int row=-1,page=-1,pseat=-1,value=0;bool wheel=false;}drawn;
const uint32_t BG_TOP=0xff101c44u,BG_BOTTOM=0xff050a1cu,GOLD=0xffe0a020u,ROW_TOP=0xff1c2c66u,ROW_BOTTOM=0xff101c48u,LIT_TOP=0xffd06a1cu,LIT_BOTTOM=0xff8a3a10u;
uint32_t swatch_rgb(int kd,int v,bool&show){show=false;
    if(kd>=RR_LOOK_LIFE_FULL){show=true;return rr_bar_rgb(v,(kd-RR_LOOK_LIFE_FULL)%RR_BAR_STATES);}
    if(part_kind(kd)){const int c=rr_part_rgb(v);show=c>=0;return (uint32_t)std::max(c,0);}
    return 0;}
// ---- the game's own menu art (owner_assets.c, decoded from the owner's disc):
// the frontend backdrop (BGRND2) and the 164x18 bars, plain (BTNN) and lit
// (BTNH), so the panel looks like the game's menus (owner, 16 Dec: "it just looks
// really basic"). Without the art: the old gradients.
const RrArt*game_art(int k){const RrArt*a=rr_art_get(k);return a&&a->pixels&&a->w>=16&&a->h>=8?a:nullptr;}
// A source rectangle of the art onto a destination one, bilinear, sampling only inside the source rectangle.
void blit(Image&im,const RrArt*a,int sx,int sy,int sw,int sh,int X,int Y,int W,int H){
    if(W<=0||H<=0)return;
    for(int y=std::max(0,Y);y<std::min(im.h,Y+H);y++){const double v=std::clamp(sy+(y-Y+.5)*sh/H-.5,(double)sy,sy+sh-1.0);const int v0=(int)v,v1=std::min(v0+1,sy+sh-1);const double fv=v-v0;
        for(int x=std::max(0,X);x<std::min(im.w,X+W);x++){const double u=std::clamp(sx+(x-X+.5)*sw/W-.5,(double)sx,sx+sw-1.0);const int u0=(int)u,u1=std::min(u0+1,sx+sw-1);const double fu=u-u0;
            const uint32_t*p=a->pixels;const uint32_t c00=p[(size_t)v0*a->w+u0],c01=p[(size_t)v0*a->w+u1],c10=p[(size_t)v1*a->w+u0],c11=p[(size_t)v1*a->w+u1];uint32_t o=0xff000000u;
            for(int k=0;k<24;k+=8){const double t=(c00>>k&255)*(1-fu)+(c01>>k&255)*fu,b=(c10>>k&255)*(1-fu)+(c11>>k&255)*fu;o|=(uint32_t)std::lround(t*(1-fv)+b*fv)<<k;}
            im.px[(size_t)y*im.w+x]=o;}}}
// The backdrop covering the panel, darkened a little behind the text; drawn once, then copied.
void backdrop(Image&im){
    static Image cache;const RrArt*a=game_art(RR_ART_BACKGROUND);
    if(!a){fill(im,0,0,PW,PH,BG_TOP,BG_BOTTOM);return;}
    if(cache.w!=PW||cache.h!=PH){cache.w=PW;cache.h=PH;cache.px.assign((size_t)PW*PH,0xff000000u);
        const double k=std::max((double)PW/a->w,(double)PH/a->h);const int sw=(int)std::lround(PW/k),sh=(int)std::lround(PH/k);
        blit(cache,a,0,std::max(0,((int)a->h-sh)/2),std::min(sw,(int)a->w),std::min(sh,(int)a->h),0,0,PW,PH);   // its left part: the relief lettering
        for(int y=0;y<PH;y++){const unsigned d=(unsigned)(70+60.0*y/PH);for(int x=0;x<PW;x++){uint32_t&p=cache.px[(size_t)y*PW+x];p=mix(p,0xff02060eu,d);}}}
    std::copy(cache.px.begin(),cache.px.end(),im.px.begin());}
// One bar as the game draws its menu rows: the outer frame and inner bevel kept as
// thin lines, the textured fill enlarged; its drop shadow first. Cached by size.
void bar(Image&im,int X,int Y,int W,int H,bool lit){
    const RrArt*a=game_art(lit?RR_ART_BAR_LIT:RR_ART_BAR);
    if(!a||a->w<164||a->h<16){fill(im,X,Y,X+W,Y+H,lit?LIT_TOP:ROW_TOP,lit?LIT_BOTTOM:ROW_BOTTOM);return;}
    struct C{int w=0,h=0;bool lit=false;Image px;};static C cache[6];static int next;C*hit=nullptr;
    for(auto&c:cache)if(c.w==W&&c.h==H&&c.lit==lit)hit=&c;
    if(!hit){C&c=cache[next++%6];c.w=W;c.h=H;c.lit=lit;Image&b=c.px;b.w=W;b.h=H;b.px.assign((size_t)W*H,0xff000000u);const int o=2,i=2,e=o+i;
        blit(b,a,2,2,156,11,e,e,W-2*e,H-2*e);
        blit(b,a,1,1,158,1,o,o,W-2*o,i);blit(b,a,1,13,158,1,o,H-o-i,W-2*o,i);blit(b,a,1,1,1,13,o,o,i,H-2*o);blit(b,a,158,1,1,13,W-o-i,o,i,H-2*o);
        blit(b,a,0,0,160,1,0,0,W,o);blit(b,a,0,14,160,1,0,H-o,W,o);blit(b,a,0,0,1,15,0,0,o,H);blit(b,a,159,0,1,15,W-o,0,o,H);hit=&c;}
    const uint32_t shade=0xff000000u|a->pixels[(size_t)15*a->w+160];
    for(int y=std::max(0,Y+5);y<std::min(im.h,Y+H+5);y++)for(int x=std::max(0,X+5);x<std::min(im.w,X+W+5);x++){uint32_t&p=im.px[(size_t)y*im.w+x];p=mix(p,shade,140);}
    for(int y=std::max(0,Y);y<std::min(im.h,Y+H);y++)for(int x=std::max(0,X);x<std::min(im.w,X+W);x++)im.px[(size_t)y*im.w+x]=hit->px.px[(size_t)(y-Y)*W+(x-X)];}
// The prompt line: each button as Player 1's own icon (controls_screen.cpp: Xbox, PlayStation or the key),
// then a word. Buttons are the game's list (6 Triangle, 7 Cross, 8 L1, 10 R1, 11 R2), -1 left/right,
// -2 up/down; the button's name in words while no pads are set up.
struct Hint{int b1,b2;const char*word;};
void hints(Image&im,int x,int y,std::initializer_list<Hint> items){
    const int ih=30,iw=ih*4;std::vector<uint32_t> icon((size_t)iw*ih);
    auto one=[&](int b){std::fill(icon.begin(),icon.end(),0u);const int w=rr_prompt_icon(b,icon.data(),iw,ih);
        if(w<=0){const std::string n=b==-1?"Left/Right":b==-2?"Up/Down":rrpc::controls_button_name(b);text(im,REGULAR,n.c_str(),x,y+8,15,GOLD);x+=(int)text_width(REGULAR,n.c_str(),15)+4;return;}
        for(int r=0;r<ih;r++){const int py=y+r;if(py<0||py>=im.h)continue;for(int c=0;c<w;c++){const int px=x+c;if(px<0||px>=im.w)continue;const uint32_t s=icon[(size_t)r*iw+c],al=s>>24;if(!al)continue;
            uint32_t&d=im.px[(size_t)py*im.w+px];uint32_t o=0xff000000u;for(int k=0;k<24;k+=8)o|=std::min(255u,((s>>k)&255)+((d>>k)&255)*(255-al)/255)<<k;d=o;}}
        x+=w+4;};
    for(const Hint&h:items){one(h.b1);if(h.b2!=99){text(im,REGULAR,"/",x,y+8,15,GOLD);x+=(int)text_width(REGULAR,"/",15)+4;one(h.b2);}
        x+=4;text(im,REGULAR,h.word,x,y+8,15,0xffffffffu);x+=(int)text_width(REGULAR,h.word,15)+26;}}
void swatch(Image&im,int x1,int y,uint32_t c,int kd=-1,int v=0){fill(im,x1-46,y,x1,y+18,0xff000000u,0xff000000u);fill(im,x1-45,y+1,x1-1,y+17,0xff000000u|c,0xff000000u|c);
    uint32_t l,r;if(kd>=RR_LOOK_LIFE_FULL&&rr_bar_fade(v,&l,&r))for(int x=x1-45;x<x1-1;x++){const uint32_t m=mix(0xff000000u|l,0xff000000u|r,(unsigned)(255*(x-x1+45)/43));fill(im,x,y+1,x+1,y+17,m,m);}}
void arrow(Image&im,int x,int y,int dir,uint32_t c){for(int i=0;i<8;i++){const int h=8-i;const int xx=dir>0?x+i:x-i;fill(im,xx,y-h,xx+1,y+h,c,c);}}
// Copies a strip drawn on the panel's own background into it, shifted dx and faded in by a (0-1).
void blend(Image&im,const Image&st,int y0,int dx,double a){
    const unsigned al=(unsigned)std::clamp(a*255,0.0,255.0);
    for(int y=0;y<st.h;y++){uint32_t*d=im.px.data()+(size_t)(y0+y)*PW;const uint32_t*s=st.px.data()+(size_t)y*PW;
        for(int x=0;x<PW-4;x++){const int sx=x-dx;if(sx<0||sx>=PW-4)continue;d[x]=al>=255?s[sx]:mix(d[x],s[sx],al);}}}
void draw_wheel(Image&im){
    text(im,BLACK,"COLOUR WHEEL",48,LIST_Y0+2,14,GOLD);text(im,REGULAR,kind_names[wheel_kind],52+text_width(BLACK,"COLOUR WHEEL",14)+14,LIST_Y0,17,0xffffffffu);
    for(int y=-WR-2;y<=WR+2;y++)for(int x=-WR-2;x<=WR+2;x++){const double d=std::sqrt((double)x*x+(double)y*y),a=std::clamp(WR+.5-d,0.0,1.0);if(a<=0)continue;
        uint32_t&px=im.px[(size_t)(WCY+y)*PW+WCX+x];px=mix(px,hsv_rgb(std::atan2(-(double)y,(double)x)*180/3.14159265358979,std::min(1.0,d/WR),wh_v),(unsigned)(a*255));}
    fill(im,BX0-2,BY0-2,BX1+2,BY1+2,0xff3a50a0u,0xff3a50a0u);
    for(int y=BY0;y<BY1;y++){const uint32_t c=0xff000000u|hsv_rgb(wh_h,wh_s,1-(y-BY0)/(double)(BY1-BY0));fill(im,BX0,y,BX1,y+1,c,c);}
    auto ring=[&](double cx,double cy){for(int y=-14;y<=14;y++)for(int x=-14;x<=14;x++){const double d=std::sqrt((double)x*x+(double)y*y);const int X=(int)cx+x,Y=(int)cy+y;
        if(X<0||X>=PW||Y<0||Y>=PH)continue;if(std::fabs(d-11)<2)im.px[(size_t)Y*PW+X]=0xffffffffu;else if(std::fabs(d-8.5)<1)im.px[(size_t)Y*PW+X]=0xff000000u;}};
    const double a=wh_h*3.14159265358979/180;ring(WCX+std::cos(a)*wh_s*WR,WCY-std::sin(a)*wh_s*WR);
    const int vy=BY0+(int)((1-wh_v)*(BY1-BY0));arrow(im,BX0-4,vy,-1,0xffffffffu);arrow(im,BX1+4,vy,1,0xffffffffu);
    const uint32_t c=hsv_rgb(wh_h,wh_s,wh_v);bar(im,40,LIST_Y0+456,PW-88,44,false);fill(im,52,LIST_Y0+464,132,LIST_Y0+492,0xff000000u|c,0xff000000u|c);
    char hex[40];std::snprintf(hex,sizeof hex,"Custom   #%06X",c);text(im,REGULAR,hex,150,LIST_Y0+468,18,0xffffffffu);
    bar(im,KEEP_X0,BTN_Y0,KEEP_X1-KEEP_X0,BTN_Y1-BTN_Y0,true);bar(im,CANCEL_X0,BTN_Y0,CANCEL_X1-CANCEL_X0,BTN_Y1-BTN_Y0,false);
    double w=text_width(BLACK,"KEEP",17);text(im,BLACK,"KEEP",(KEEP_X0+KEEP_X1-w)/2,BTN_Y0+15,17,0xffffffffu);
    w=text_width(BLACK,"CANCEL",17);text(im,BLACK,"CANCEL",(CANCEL_X0+CANCEL_X1-w)/2,BTN_Y0+15,17,0xffe8c070u);
}
void draw_panel(){
    const uint64_t now=SDL_GetTicks();RiderOptions o=rider_options();
    // What changed since the last drawing starts its motion.
    const int kr=kind_of(row),vr=kr>=0?look_value(o,kr,pseat):0;
    if(drawn.row<0){hl_y.set(row>=2?LIST_Y0+(row-2)*row_h():LIST_Y0);tab_x.set(pseat);page_x.set(page);page_in.set(1);val_in.set(1);wheel_in.set(1);}
    else{
        if(row!=drawn.row&&row>=2){if(drawn.row<2||page!=drawn.page)hl_y.set(LIST_Y0+(row-2)*row_h());else hl_y.go(LIST_Y0+(row-2)*row_h(),now,140);}
        if(pseat!=drawn.pseat){tab_x.go(pseat,now,200);page_in.from=0;page_in.to=1;page_in.t0=now;page_in.ms=220;page_dir=pseat>drawn.pseat?1:-1;}
        if(page!=drawn.page){page_x.go(page,now,200);page_in.from=0;page_in.to=1;page_in.t0=now;page_in.ms=220;page_dir=(page-drawn.page+PAGES)%PAGES==1?1:-1;hl_y.set(LIST_Y0+std::max(0,row-2)*row_h());}
        if(row==drawn.row&&page==drawn.page&&pseat==drawn.pseat&&vr!=drawn.value&&!wheel_on){val_in.from=0;val_in.to=1;val_in.t0=now;val_in.ms=160;val_dir=rr_look_step(kr,drawn.value,1)==vr?1:-1;}
        if(wheel_on!=drawn.wheel){wheel_in.from=0;wheel_in.to=1;wheel_in.t0=now;wheel_in.ms=wheel_on?220:180;}}
    drawn={row,page,pseat,vr,wheel_on};
    const bool moving=hl_y.busy(now)||tab_x.busy(now)||page_x.busy(now)||page_in.busy(now)||val_in.busy(now)||wheel_in.busy(now);
    uint64_t key=(((uint64_t)row*2+(uint64_t)pseat)*16+(uint64_t)bike_view)*4+(uint64_t)page;
    for(int k=0;k<RR_LOOK_ALL;k++)key=key*61+(uint64_t)look_value(o,k,pseat);
    if(wheel_on)key=key*1000003+(uint64_t)(wh_h*4)*1000000+(uint64_t)(wh_s*500)*1000+(uint64_t)(wh_v*500)+1;
    key=key*7+rr_prompt_serial();   // Player 1's device changed: other button icons
    if(moving)key=key*31+now;   // each poll while something moves
    if(key==panel_key&&panel_front.load()>=0)return;panel_key=key;
    const int k=(panel_drawn+1)%3;Image&im=panels[k];im.w=PW;im.h=PH;im.px.assign((size_t)PW*PH,0xff000000u);
    backdrop(im);fill(im,PW-4,0,PW,PH,GOLD,GOLD);
    // The heading as the game's page titles ("MAIN MENU:"): silver lettering on a dark shadow.
    text(im,BLACK,"RIDER LOOK:",50,80,46,0xff02060eu);text(im,BLACK,"RIDER LOOK:",46,76,46,0xfff4f7fcu,0,0xff8494b4u);
    // The player, then the page: tabs, the lit one's underline sliding between them.
    auto tabs=[&](int y,int h,int n,int on,bool sel,const Ease&line,const char*const*names,double cap){
        const int w=(PW-88)/n;for(int t=0;t<n;t++){const int x0=40+t*w+(t?4:0),x1=40+(t+1)*w-(t<n-1?4:0);const bool lit=t==on;
            bar(im,x0,y,x1-x0,h,lit&&sel);   // the game's bars: lit (orange) when the row is selected
            const double tw=text_width(BLACK,names[t],cap);text(im,BLACK,names[t],(x0+x1-tw)/2,y+(h-cap)/2-1,cap,lit?0xffffffffu:0xffe8c070u);}
        const double lx=40+line.at(now)*w;fill(im,(int)lx+(line.at(now)>0?4:0),y+h-4,(int)(lx+w)-4,y+h,GOLD,GOLD);};
    {const char*const pl[]={"PLAYER 1","PLAYER 2"};tabs(158,48,2,pseat,row==0,tab_x,pl,18);}
    {const char*pg[PAGES];for(int i=0;i<PAGES;i++)pg[i]=pages[i].title;tabs(216,40,PAGES,page,row==1,page_x,pg,14);}
    // The page (or the wheel), drawn on the panel's background and copied in with its motion.
    const int box=LIST_Y1-LIST_Y0;Image st;st.w=PW;st.h=PH-LIST_Y0;st.px.assign(im.px.begin()+(size_t)LIST_Y0*PW,im.px.end());
    if(wheel_on){Image full=im;draw_wheel(full);std::copy(full.px.begin()+(size_t)LIST_Y0*PW,full.px.begin()+(size_t)LIST_Y1*PW,st.px.begin());}
    else{
        const int hy=(int)std::lround(hl_y.at(now))-LIST_Y0;
        for(int r=2;r<nrows();r++){const int ry=(r-2)*row_h();bar(st,40,ry,PW-88,row_h()-8,false);}
        if(row>=2)bar(st,40,hy,PW-88,row_h()-8,true);
        for(int r=2;r<nrows();r++){
            const int ry=(r-2)*row_h(),lift=(52-row_h())/2;const bool sel=r==row;
            if(r==dice_row()){const int dx=62,dy=ry+7-lift,pip[5][2]={{5,5},{17,5},{11,11},{5,17},{17,17}};   // a little dice, showing five
                fill(st,dx+1,dy,dx+25,dy+26,0xffffffffu,0xffd0d8e8u);fill(st,dx,dy+1,dx+26,dy+25,0xffffffffu,0xffd0d8e8u);
                for(const auto&p:pip)fill(st,dx+p[0],dy+p[1],dx+p[0]+4,dy+p[1]+4,0xff182848u,0xff182848u);
                text(st,REGULAR,"Random look",dx+38,ry+11-lift,17,sel?0xffffe0b0u:0xffe8c070u);
                const char*go="Roll";const double w=text_width(REGULAR,go,18);text(st,REGULAR,go,PW-100-w,11+ry-lift,18,sel?0xffffffffu:0xff90a0c0u);continue;}
            const int kd=kind_of(r),v=look_value(o,kd,pseat);const char*name=rr_look_name(kd,v);if(!name)name="?";
            text(st,REGULAR,kind_names[kd],62+(part_kind(kd)?26:0),ry+11-lift,17,sel?0xffffe0b0u:0xffe8c070u);   // the part rows: under Colours, set in
            const double vin=sel?val_in.at(now):1;const int slide=sel?(int)((1-vin)*24)*val_dir:0;
            const int vx1=PW-(sel?100:72)+slide;const double w=text_width(REGULAR,name,18);
            uint32_t trgb=0;if(kd==RR_LOOK_TAG)trgb=rr_tag_rgb(v);
            Image vt;vt.w=PW;vt.h=row_h();vt.px.assign(st.px.begin()+(size_t)ry*PW,st.px.begin()+(size_t)(ry+row_h())*PW);   // the value, faded in when it changes
            if(trgb){text(vt,REGULAR,name,vx1-w+2,13-lift,18,0xff000000u);text(vt,REGULAR,name,vx1-w,11-lift,18,0xff000000u|trgb);}else text(vt,REGULAR,name,vx1-w,11-lift,18,0xffffffffu);
            bool show;const uint32_t c=swatch_rgb(kd,v,show);if(show)swatch(vt,vx1-(int)w-14,12-lift,c,kd,v);
            for(size_t i=0;i<vt.px.size();i++)st.px[(size_t)ry*PW+i]=vin>=1?vt.px[i]:mix(st.px[(size_t)ry*PW+i],vt.px[i],(unsigned)(vin*255));
            if(sel){arrow(st,PW-88,ry+20-lift,1,0xffffffffu);arrow(st,vx1-(int)w-(show?64:0)-14,ry+20-lift,-1,0xffffffffu);}}}
    {const double a=wheel_on?wheel_in.k(now):std::min(page_in.k(now),wheel_in.k(now));const int dx=wheel_on?0:(int)((1-a)*48)*page_dir,dy=wheel_on?(int)((1-a)*24):0;
        Image part=st;part.h=box;part.px.resize((size_t)PW*box);blend(im,part,LIST_Y0+dy,dx,a);}
    // Help for the lit row, then the prompts with Player 1's own buttons.
    const char*l1[RR_LOOK_ALL]={"Your bike's colour.","Your name's colour under the HUD bars.","Gang and rank, police or Spaz.","A ready-made set, or Custom: colour each part.",
        "The jacket's main material.","The trousers' main material.","Gloves.","Boots, up to the knee.","Helmet, cap or bandana. DeSades: the hair. Not Spaz.","Skin. Kaffe riders are covered, no skin shows.",
        "The jacket's pattern: its second colour.","The trousers' pattern: their second colour.","The helmet's pattern: its second colour.",
        "Your bars only, or every rider's bars.","Health bar, 97 and over.","Health bar, 65 to 96.","Health bar, 33 to 64.","Health bar under 33: it flashes.",
        "Bike bar, 97 and over.","Bike bar, 65 to 96.","Bike bar, 33 to 64.","Bike bar under 33: it flashes."};
    const char*h1=wheel_on?"Pick a colour: it shows on your rider now.":row==0?"Whose look to change.":row==1?"Look, parts or HUD bars.":row==dice_row()?"A new outfit, colour set and bike paint.":l1[kr];
    const char*h2=wheel_on?"Keep saves it as Custom.":row<2?"":row==dice_row()?"Select: roll again.":kr<RR_LOOK_KINDS?"Every race but Five-O. Jail Break: pick YOU.":   // Jail Break: the YOU alias wears it (jailbreak_you.cpp); stock aliases keep theirs
        rr_look_is_colour(kr)?(kr>=RR_LOOK_LIFE_FULL?"Original: the game's own colour. Select: wheel.":kr==RR_LOOK_SKIN?"Select: colour wheel.":"Select: colour wheel. Not every outfit has a pattern."):"Not in Five-O races.";
    fill(im,48,LIST_Y1+16,PW-48,LIST_Y1+18,0xff3a50a0u,0xff3a50a0u);
    text(im,REGULAR,h1,48,LIST_Y1+34,16,0xffd8e0f0u);text(im,REGULAR,h2,48,LIST_Y1+62,15,0xffa8b4d0u);
    // The prompts with Player 1's own buttons, as icons (owner, 16 Dec: "the controller icons and not just the X or the A").
    if(wheel_on){hints(im,48,PH-98,{{-1,99,"colour"},{-2,99,"strength"}});hints(im,48,PH-58,{{8,10,"brightness"},{7,99,"keep"},{6,99,"cancel"}});}
    else{hints(im,48,PH-98,{{-1,99,"change"},{7,99,"select"},{6,99,"back"}});hints(im,48,PH-58,{{8,10,"turn"},{11,99,"next bike"}});
        const std::string cap=bike_caption();text(im,REGULAR,cap.c_str(),48,PH-138,16,0xffd8e0f0u);}
    static const char*dump=std::getenv("RR_SHOWROOM_DUMP");   // dev: each panel drawn (the first 400), half size, as DIR/panel_N_MS.ppm
    if(dump){static int n;if(n<400){char f[512];std::snprintf(f,sizeof f,"%s/panel_%04d_%llu.ppm",dump,n++,(unsigned long long)now);
        if(FILE*fp=std::fopen(f,"wb")){std::fprintf(fp,"P6 %d %d 255\n",PW/2,PH/2);for(int y=0;y<PH;y+=2)for(int x=0;x<PW;x+=2){const uint32_t c=im.px[(size_t)y*PW+x];
            const unsigned char rgb[3]={(unsigned char)(c>>16),(unsigned char)(c>>8),(unsigned char)c};std::fwrite(rgb,1,3,fp);}std::fclose(fp);}}}
    panel_drawn=k;panel_front.store(k);
}
// ---- camera ----
uint8_t saved_cam[0x70];
struct Tune{double radius=260,height=-110,aim=-95,pan=14,speed=10;};
Tune tune(){static Tune t;static bool read;if(!read){read=true;const char*e=std::getenv("RR_SHOWROOM_CAM");if(e)std::sscanf(e,"%lf,%lf,%lf,%lf,%lf",&t.radius,&t.height,&t.aim,&t.pan,&t.speed);}return t;}
void put16(uint8_t*p,int v){int16_t h=(int16_t)std::clamp(v,-32768,32767);std::memcpy(p,&h,2);}
void camera_in(uint32_t view){
    if(view!=0)return;const uint32_t cam=word(0x8005AEC0);const uint32_t rec=player_record();if(!ram(cam,0x70)||!rec)return;
    uint8_t*r=memory_get_ram_ptr();std::memcpy(saved_cam,r+(cam&RR_RAM_MASK),0x70);
    int16_t m[9];std::memcpy(m,saved_cam+0x5C,18);
    const double down_scale=[&]{double l=std::sqrt((double)m[3]*m[3]+(double)m[4]*m[4]+(double)m[5]*m[5])/4096;return l>.5&&l<1.2?l:.833;}();
    if(!yaw_set){yaw_base=std::atan2((double)m[6],(double)m[8])*180/kPi+180-35;yaw_set=true;}   // first view: the bike's front three-quarter
    const Tune t=tune();const double a=(yaw_base+yaw)*kPi/180;
    int32_t b[3];std::memcpy(b,r+((rec+0xC)&RR_RAM_MASK),12);
    const double T[3]={(double)b[0],b[1]+t.aim,(double)b[2]},C[3]={b[0]+t.radius*std::sin(a),b[1]+t.height,b[2]+t.radius*std::cos(a)};
    double f[3]={T[0]-C[0],T[1]-C[1],T[2]-C[2]};auto unit=[](double*v){double n=std::sqrt(v[0]*v[0]+v[1]*v[1]+v[2]*v[2]);if(n>0)for(int i=0;i<3;i++)v[i]/=n;};unit(f);
    // Turned a little to the left of the bike, so it stands in the picture's
    // right part, clear of the panel.
    const double p=t.pan*kPi/180,fx=f[0]*std::cos(p)-f[2]*std::sin(p),fz=f[0]*std::sin(p)+f[2]*std::cos(p);f[0]=fx;f[2]=fz;unit(f);
    double rt[3]={f[2],0,-f[0]};unit(rt);const double dn[3]={f[1]*rt[2]-f[2]*rt[1],f[2]*rt[0]-f[0]*rt[2],f[0]*rt[1]-f[1]*rt[0]};
    uint8_t*c=r+(cam&RR_RAM_MASK);
    for(int i=0;i<3;i++){int32_t v=(int32_t)std::lround(C[i]);std::memcpy(c+0x1C+4*i,&v,4);int32_t fine=v*1024;std::memcpy(c+0x10+4*i,&fine,4);}
    for(int i=0;i<3;i++){put16(c+0x5C+2*i,(int)std::lround(rt[i]*4096));put16(c+0x62+2*i,(int)std::lround(dn[i]*4096*down_scale));put16(c+0x68+2*i,(int)std::lround(f[i]*4096));}
    // The sky turns by +0x7C, the heading atan2(x, z) of the forward row in 4096ths of a turn (0x800650D0).
    put16(c+0x7C,(int)std::lround(std::atan2(f[0],f[2])*4096/(2*kPi))&0xFFF);
    psx_mod_counter_add("rr.showroom.camera",1);
}

// ---- photo mode (owner, 19 Nov) ----
// While the game's own pause menu is up in a one-player race (offline, not the
// showroom), Pause options > Photo mode (rider_menu.cpp) or P turns the paused race into a photo: no HUD and no pause
// menu (the showroom's HUD switch), and a free camera that circles the player's
// bike in the game's own camera (as the showroom's; the race stays paused).
// D-pad / arrow keys move it round and up / down, L1 / R1 (or Q / E, Page Up /
// Page Down) bring it closer / further. Triangle, Circle, Cross, Start, Select, Esc,
// Backspace or P go back to the pause menu, with the game's camera as it was.
// A one-line hint shows for the first four seconds. Pads reach the game not at
// all while it is on.
bool photo;double ph_yaw,ph_height,ph_radius;uint8_t ph_saved[0x80];bool ph_have;uint64_t ph_since,ph_poll;uint16_t ph_last=0xffff,ph_mask;   // ph_mask: buttons held as photo mode closed, kept from the game until let go
bool ph_k[6];   // held keys: left right up down near far
const double PH_AIM=-95;
Image hint;std::atomic<int> hint_ready{0};
int players(){const uint32_t c=word(0x8005B2F8);return ram(c,0x34)?(int)word(c+0x30):0;}
bool photo_possible(){return phase==OFF&&!rrpc::netplay()&&race_overlay()&&players()==1&&rrpc::race_pause_menu()&&player_record();}
void photo_begin(){
    const uint32_t cam=word(0x8005AEC0),rec=player_record();if(!ram(cam,0x80)||!rec)return;
    uint8_t*r=memory_get_ram_ptr();std::memcpy(ph_saved,r+(cam&RR_RAM_MASK),0x80);ph_have=true;
    int32_t b[3],c[3];std::memcpy(b,r+((rec+0xC)&RR_RAM_MASK),12);std::memcpy(c,ph_saved+0x1C,12);
    // From where the game's camera is now, so the picture starts as it was.
    const double dx=c[0]-b[0],dz=c[2]-b[2];ph_yaw=std::atan2(dx,dz);ph_radius=std::clamp(std::sqrt(dx*dx+dz*dz),120.0,3000.0);ph_height=std::clamp((double)(c[1]-b[1]),-1500.0,-20.0);
    photo=true;ph_since=ph_poll=SDL_GetTicks();for(bool&k:ph_k)k=false;   // ph_last stays: the Cross that chose Photo mode is still held
    if(!hint_ready.load()){hint.w=1400;hint.h=48;hint.px.assign((size_t)hint.w*hint.h,0);fill(hint,0,0,hint.w,hint.h,0xff101c44u,0xff050a1cu);
        const char*l="PHOTO MODE    D-pad / arrows: move    L1 / R1 or Q / E: zoom    Triangle / Esc: back";
        text(hint,REGULAR,l,(hint.w-text_width(REGULAR,l,20))/2,14,20,0xffffffffu);hint_ready.store(1);}
    psx_mod_counter_add("rr.photo.opened",1);
}
// restore false: the race is gone (or online), so the saved camera has no home.
void photo_end(bool restore=true){
    if(restore&&photo&&ph_have){const uint32_t cam=word(0x8005AEC0);if(ram(cam,0x80))std::memcpy(memory_get_ram_ptr()+(cam&RR_RAM_MASK),ph_saved,0x80);}
    photo=false;ph_have=false;
}
void photo_camera(uint32_t view){
    if(view!=0||!photo)return;const uint32_t cam=word(0x8005AEC0),rec=player_record();if(!ram(cam,0x80)||!rec)return;
    uint8_t*r=memory_get_ram_ptr();int32_t b[3];std::memcpy(b,r+((rec+0xC)&RR_RAM_MASK),12);
    int16_t m[9];std::memcpy(m,ph_saved+0x5C,18);
    const double down_scale=[&]{double l=std::sqrt((double)m[3]*m[3]+(double)m[4]*m[4]+(double)m[5]*m[5])/4096;return l>.5&&l<1.2?l:.833;}();
    const double T[3]={(double)b[0],b[1]+PH_AIM,(double)b[2]},C[3]={b[0]+ph_radius*std::sin(ph_yaw),b[1]+ph_height,b[2]+ph_radius*std::cos(ph_yaw)};
    double f[3]={T[0]-C[0],T[1]-C[1],T[2]-C[2]};auto unit=[](double*v){double n=std::sqrt(v[0]*v[0]+v[1]*v[1]+v[2]*v[2]);if(n>0)for(int i=0;i<3;i++)v[i]/=n;};unit(f);
    double rt[3]={f[2],0,-f[0]};unit(rt);const double dn[3]={f[1]*rt[2]-f[2]*rt[1],f[2]*rt[0]-f[0]*rt[2],f[0]*rt[1]-f[1]*rt[0]};
    uint8_t*c=r+(cam&RR_RAM_MASK);
    for(int i=0;i<3;i++){int32_t v=(int32_t)std::lround(C[i]);std::memcpy(c+0x1C+4*i,&v,4);int32_t fine=v*1024;std::memcpy(c+0x10+4*i,&fine,4);}
    for(int i=0;i<3;i++){put16(c+0x5C+2*i,(int)std::lround(rt[i]*4096));put16(c+0x62+2*i,(int)std::lround(dn[i]*4096*down_scale));put16(c+0x68+2*i,(int)std::lround(f[i]*4096));}
    put16(c+0x7C,(int)std::lround(std::atan2(f[0],f[2])*4096/(2*kPi))&0xFFF);
    psx_mod_counter_add("rr.photo.camera",1);
}
// One pad poll: held directions move the camera (pad and keys together count once).
void photo_move(uint16_t real,uint64_t now){
    const double dt=std::min<double>(100.0,(double)(now-ph_poll))/1000.0;ph_poll=now;
    auto dir=[](int pad,int key){return std::clamp(pad+key,-1,1);};
    const int x=dir(((real&RIGHT)?0:1)-((real&LEFT)?0:1),(ph_k[1]?1:0)-(ph_k[0]?1:0));
    const int y=dir(((real&UP)?0:1)-((real&DOWN)?0:1),(ph_k[2]?1:0)-(ph_k[3]?1:0));
    const int z=dir(((real&R1)?0:1)-((real&L1)?0:1),(ph_k[5]?1:0)-(ph_k[4]?1:0));
    ph_yaw+=x*1.4*dt;ph_height=std::clamp(ph_height-y*450*dt,-1500.0,-20.0);ph_radius=std::clamp(ph_radius*std::pow(1.9,z*dt),120.0,3000.0);
}
// Every bike (owner, 19 Nov: the Kaffe bike too; 21 Dec: "let people see the other bikes", captains' and
// lieutenants'): R2 or K shows the next one: the player's own, then the game's twelve and the police bike. A race
// holds only its own rank's bikes, and each rank's are different models, so the one shown is read from the
// player's disc and put in the race as Big Game's own bike is (own_bike, rider_enhancements.cpp); leaving loads
// everything again.
// Only the showroom's bike changes (the record's +0x60, its texture set +0x4A, and +8 = 0xFF for the game to
// take the mesh up); the bike the player races is never touched. The paint stays the player's.
struct ShowBike{int id;const char*name,*who;int rank,kind,sheet;};
const ShowBike kShowBikes[13]={{0,"Desperado","DeSades grunt",0,0,0},{3,"Omaha Brave","DeSades grunt",0,0,1},{9,"Firecracker 250LX","Kaffe grunt",0,1,0},{12,"Banshee 250","Kaffe grunt",0,1,1},
    {1,"AFW Falcon","DeSades lieutenant",1,0,0},{4,"AFW Bandit","DeSades lieutenant",1,0,1},{10,"Missleblade KB650","Kaffe lieutenant",1,1,0},{13,"Impotent 600LS","Kaffe lieutenant",1,1,1},
    {2,"Viper","DeSades captain",2,0,0},{5,"Nomad 1100","DeSades captain",2,0,1},{11,"Tsunami XR950","Kaffe captain",2,1,0},{14,"Vendetta 950GS","Kaffe captain",2,1,1},{-1,"Police bike","police",2,2,0}};
uint16_t half_at(uint32_t p){uint16_t v;std::memcpy(&v,memory_get_ram_ptr()+(p&RR_RAM_MASK),2);return v;}
int own_show_bike(){const int id=byte_at(0x800D81DF);for(int i=0;i<13;i++)if(kShowBikes[i].id==id)return i;return -1;}
std::string bike_caption(){const int i=bike_view?bike_view-1:own_show_bike();if(i<0)return "Your bike";return std::string(kShowBikes[i].name)+" ("+kShowBikes[i].who+(bike_view?")":", yours)");}
int bike_retry=-1;   // the picture was being drawn: tried again next poll
void set_bike_view(int v){
    const uint32_t rec=player_record();if(!rec)return;
    if(!bike_own){bike_own=word(rec+0x60);bike_own_set=half_at(rec+0x4A);}
    if(v>0&&v-1==own_show_bike())v++;   // the player's own is shown first
    if(v>13)v=0;
    bike_retry=-1;
    if(v){const ShowBike&b=kShowBikes[v-1];const int r=own_bike(b.rank,b.kind,b.sheet);if(!r){bike_retry=v;return;}if(r<0)v=0;}   // no disc or no room: the own bike
    if(!v){psx_mod_write_word(rec+0x60,bike_own);psx_mod_write_half(rec+0x4A,bike_own_set);psx_mod_write_byte(rec+8,0xFF);}
    bike_view=v;panel_key=~0ull;psx_mod_counter_add(v?"rr.showroom.other_bike":"rr.showroom.own_bike",1);
}
// The game's own health and bike bars and the rider's name under them (owner, 17 Dec: "We need the
// actual health hud to show up not one built in code"; 18 Dec: the name too; the showroom stays empty
// of riders). The player's status HUD is one block of chained packets (filled by 0x8005E848, the bars
// by 0x80060C10: their boxes take x, y, w, h from the packet's +0x18..+0x1E each frame; the name by
// 0x80061E50). The game slides it off the screen after 5 seconds or so without news, and 0x80063408
// keeps it up for a seat whose flag at 0x8005AD18 is set, then clears the flag: so the showroom sets
// the flag every frame, as a change of health does. (Until 18 Dec the hidden bars were linked back into
// the draw list here: at first twice, a loop the GPU walked to its limit, 1-5 frames a second.)
// gpu_geometry.py: rr_showroom_hud_keep lets these packets through the showroom's no-HUD rule.
constexpr uint32_t HUD_NEWS=0x8005AD18;
constexpr uint32_t ST_OFF[6]={0x288,0x2AC,0x2D0,0x2F4,0x318,0x33C};   // health icon, box, bar; bike icon, box, bar
// The race draws them bottom left, under the showroom's panel: they move right by BAR_DX (the
// icon and box in their packets, the bar by its x field, copied into its packet after the read;
// the name by the x its text call is given).
constexpr int BAR_DX=256;
std::atomic<uint32_t> keep_lo{0},keep_hi{0};uint32_t kept_block;
std::atomic<uint64_t> name_keep[2];unsigned name_next;   // the last two names' letters (start << 32 | end): they are new packets each frame
bool status_ok(uint32_t b){
    if(!ram(b,0x360)||(word(b)>>24)!=2||(word(b+4)>>24)!=0xE1)return false;
    for(int i=0;i<6;i++){const uint32_t at=b+ST_OFF[i],op=word(at+4)>>24;
        if(i<5&&(word(at)&0xFFFFFF)!=((b+ST_OFF[i+1])&0xFFFFFF))return false;   // chained in this order
        if((op&0xFC)!=(i%3==0?0x64u:0x60u))return false;}   // icon a sprite, box and bar flat boxes
    return true;}
void bars_move(uint32_t b,int bar,int dx){   // dx>0: right, once; dx<0: back
    for(int i=bar*3;i<bar*3+3;i++){const uint32_t at=b+ST_OFF[i]+(i%3==2?0x18:8);const uint32_t v=word(at);const int x=(int16_t)(v&0xFFFF);
        if(dx>0?x<BAR_DX:x>=BAR_DX)psx_mod_write_word(at,(v&0xFFFF0000u)|(uint16_t)(x+dx));}}
void bars_release(){
    const uint32_t b=kept_block;keep_lo.store(0);keep_hi.store(0);for(auto&k:name_keep)k.store(0);kept_block=0;
    if(b&&status_ok(b)){bars_move(b,0,-BAR_DX);bars_move(b,1,-BAR_DX);}}
// from 1: in the race (the pause menu first); 6: the race is already over.
void leave(uint64_t now,int from){bars_release();wheel_close(true);if(mouse_shown){SDL_HideCursor();mouse_shown=false;}if(bike_view)set_bike_view(0);bike_own=0;phase=LEAVING;step=from;step_at=now;phase_at=now;shown.store(-1);
    draw_cover(1,"BACK TO THE MENU","Your rider look is saved.");cover_front.store(1);}
}
// gpu_geometry.py HUD_EDIT (GPU side): the race's 2D overlay is moved off screen, but for the bars above.
extern "C" int rr_showroom_hud_keep(uint32_t a){const uint32_t lo=keep_lo.load(),hi=keep_hi.load();a&=RR_RAM_MASK;if(lo&&a>=lo&&a<hi)return 1;
    for(auto&k:name_keep){const uint64_t v=k.load();if(v&&a>=(uint32_t)(v>>32)&&a<(uint32_t)v)return 1;}return 0;}
extern "C" uint32_t spu_read(uint32_t);extern "C" void __real_spu_write(uint32_t,uint32_t);
extern "C" int rr_showroom_hud_off(void){return phase==LIVE||photo;}
namespace rrpc {
bool showroom_active(){return phase!=OFF;}
bool menu_key_held();bool is_menu_key(SDL_Keycode k);
bool photo_active(){return photo;}
bool photo_start(){if(!photo_possible())return false;photo_begin();return photo;}
// Behind the cover the game is silent: its main volume reads 0 and goes back when the cover does. Sounds still
// start (19 Dec: their starts used to be dropped, the menu music's one start with them, so the menus stayed
// silent after the showroom until the next race).
static bool vol_held=false;static uint32_t vol_keep[2]{};
static bool showroom_mute(){return phase==TO_RACE||phase==LEAVING;}
bool showroom_volume(uint32_t addr,uint32_t value){if(!vol_held)return false;vol_keep[addr==0x1f801d82]=value;return true;}
static void volume_tick(){
    const bool mute=showroom_mute();if(mute==vol_held)return;
    if(mute){for(int i=0;i<2;i++){vol_keep[i]=spu_read(0x1f801d80+2*i);__real_spu_write(0x1f801d80+2*i,0);}psx_mod_counter_add("rr.showroom.muted",1);}
    else for(int i=0;i<2;i++)__real_spu_write(0x1f801d80+2*i,vol_keep[i]);
    vol_held=mute;
}
int showroom_seat(){return shown.load();}
bool showroom_begin(){
    if(phase!=OFF||netplay()||!rider_options().menu||!root_menu())return false;
    // The stage: a demo course (demo_courses.cpp), Meadows unless RR_SHOWROOM_STAGE says.
    const char*s=std::getenv("RR_SHOWROOM_STAGE");demo_showroom(s?std::clamp(std::atoi(s),0,5):0);
    rider_menu_leave();phase=TO_RACE;step=0;turned_off=0;tt_menu=0;phase_at=SDL_GetTicks();step_at=phase_at+150;press_until=0;yaw=0;yaw_set=false;row=0;pseat=0;page=0;drawn=Drawn{};bike_view=0;bike_own=0;
    draw_cover(0,"OPENING THE SHOWROOM","Loading your rider and bike...");cover_front.store(0);psx_mod_counter_add("rr.showroom.opened",1);return true;
}
bool showroom_pad(int slot,uint16_t real,uint16_t&out){
    if(slot==0)volume_tick();
    if(phase==OFF){
        const uint64_t now=SDL_GetTicks();
        if(photo&&(netplay()||!race_overlay()||!rrpc::race_pause_menu())){photo_end(!netplay()&&race_overlay());psx_mod_counter_add("rr.photo.race_left",1);}
        if(!photo){
            if(slot!=0)return false;ph_last=real;ph_mask&=(uint16_t)~real;if(!ph_mask)return false;
            out=(uint16_t)(real|ph_mask);return true;}
        out=0xffff;if(slot!=0)return true;
        const uint16_t pressed=(uint16_t)(ph_last&~real);ph_last=real;
        // Not in the first 250 ms: the key that chose Photo mode (Enter is Start) can
        // reach the pad only after photo_start, and would close it at once.
        if((pressed&(TRIANGLE|CIRCLE|START|SELECT|CROSS))&&now-ph_since>=250){
            psx_mod_counter_add(pressed&TRIANGLE?"rr.photo.closed_triangle":pressed&CIRCLE?"rr.photo.closed_circle":pressed&START?"rr.photo.closed_start":pressed&SELECT?"rr.photo.closed_select":"rr.photo.closed_cross",1);
            if(now-ph_since<300)psx_mod_counter_add("rr.photo.closed_early",1);
            ph_mask=(uint16_t)~real;photo_end();psx_mod_counter_add("rr.photo.closed",1);return true;}
        photo_move(real,now);return true;
    }
    out=0xffff;if(slot!=0)return true;   // pad 2 stays out of it
    const uint64_t now=SDL_GetTicks();const uint16_t pressed=(uint16_t)(last_real&~real);last_real=real;
    if(phase==TO_RACE){
        // Solo, Time Trials, Race: each menu's cursor (menu + 4) set, then Cross.
        const uint32_t menu=word(0x8009C5C8);
        if(now>=step_at&&now>=press_until){
            if(step==0&&root_menu()){psx_mod_write_half(0x800990B8,2);press(CROSS,now);menu_at_step=menu;step=1;step_at=now+300;}
            else if(step==1&&frontend()&&menu!=menu_at_step&&ram(menu,8)){psx_mod_write_half(menu+4,4);press(CROSS,now);menu_at_step=menu;step=2;step_at=now+300;}
            // Time Trials: Race Options first, every one of Opponents / Traffic / Cops Off.
            else if(step==2&&frontend()&&menu!=menu_at_step&&ram(menu,8)){tt_menu=menu;psx_mod_write_half(menu+4,7);step=3;step_at=now+400;}
            else if(step==3){press(CROSS,now);menu_at_step=menu;step=4;step_at=now+300;}
            else if(step==4&&menu!=menu_at_step&&options_ready()){opt_row=0;turned_off=0;opt_sub=0;opt_last=-1;opt_same=0;opt_dir=1;step=5;step_at=now+500;}
            else if(step==5){const int r=options_step(menu,now,true);if(r>0){press(CROSS,now);step=7;step_at=now+500;}}
            else if(step==7&&menu==tt_menu){psx_mod_write_half(menu+4,2);step=8;step_at=now+400;}
            else if(step==8){press(CROSS,now);step=9;step_at=now+800;}
            else if(step==9&&!racing()){press(CROSS,now);step_at=now+700;}   // loading screens
        }
        if(step==9&&racing()){phase=LIVE;phase_at=now;press_until=0;shown.store(seat_of(row));cover_front.store(-1);panel_key=~0ull;draw_panel();psx_mod_counter_add("rr.showroom.live",1);}
        else if(now-phase_at>90000){phase=OFF;demo_showroom(-1);cover_front.store(-1);psx_mod_counter_add("rr.showroom.gave_up",1);}
        out=script_out(now);return true;
    }
    if(phase==LIVE){
        if(!racing()){leave(now,6);return true;}
        // The race clock (race config +0x0C, +0x10, +0x14) runs on in the showroom, and the game ends the race at its
        // time limit, taking the showroom with it (owner, 20 Dec: "goes back to the menu on its own"; measured: closed
        // at 371 s with the bike standing still). Held back 0x10000 at a time, all three together.
        {const uint32_t c=word(0x8005B2F8);if(ram(c,0x18)){const uint32_t a=word(c+0x0C),b=word(c+0x10),d=word(c+0x14);
            if(a>=0x11000&&b>=0x11000&&d>=0x11000&&a<0x1000000&&b<0x1000000&&d<0x1000000){psx_mod_write_word(c+0x0C,a-0x10000);psx_mod_write_word(c+0x10,b-0x10000);
                psx_mod_write_word(c+0x14,d-0x10000);psx_mod_counter_add("rr.showroom.clock_held",1);}}}
        // Turning: L1 / R1 (or Q / E) turn the camera; it stays where it is left
        // (owner, 17 Dec: no turning by itself).
        const int turn=wheel_on?0:((real&L1)?0:-1)+((real&R1)?0:1)+key_turn;if(turn)last_turn=now;
        const double dt=now-last_poll<200?(double)(now-last_poll):0;last_poll=now;
        if(mouse_shown&&now-mouse_at>3000){SDL_HideCursor();mouse_shown=false;}
        if(wheel_on){   // held: hue 120 degrees, strength and brightness 0.8 a second; a tap moves a little
            auto held=[&](uint16_t b){return !(real&b);};auto axis=[&](uint16_t up,uint16_t down){return (held(up)?1:0)-(held(down)?1:0)+((pressed&up)?1:0)-((pressed&down)?1:0);};
            const int ah=axis(RIGHT,LEFT),as=axis(UP,DOWN),av=axis(R1,L1);
            if(ah||as||av){wh_h+=ah*(dt*.12+((pressed&(LEFT|RIGHT))?2:0));wh_s+=as*(dt*.0008+((pressed&(UP|DOWN))?.02:0));wh_v+=av*(dt*.0008+((pressed&(L1|R1))?.02:0));wheel_set();}
            if(pressed&CROSS)wheel_close(true);else if(pressed&(TRIANGLE|CIRCLE))wheel_close(false);
            shown.store(seat_of(row));draw_panel();return true;
        }
        yaw+=dt*turn*70.0/1000.0;
        // The pad's copy of a key is left out while the key is held or was just let go: at 80 ms after the press alone, a
        // slow frame made it a second step (owner, 21 Dec: up and down skip rows). R2 has no key of its own here.
        if(pressed&R2)set_bike_view(bike_view+1);else if(bike_retry>=0)set_bike_view(bike_retry);
        if(now-last_key>250&&!menu_key_held()){
            if(pressed&UP){row=(row+nrows()-1)%nrows();}if(pressed&DOWN){row=(row+1)%nrows();}
            if(pressed&LEFT)change(-1);if(pressed&RIGHT)change(1);if((pressed&CROSS)&&!wheel_open())change(1);
            if(pressed&(TRIANGLE|CIRCLE)){leave(now,1);return true;}
        }
        shown.store(seat_of(row));draw_panel();return true;
    }
    // Leaving: the game's pause menu, QUIT, YES, the results screen (MENU), then
    // Triangle back up to the main menu, where the PC menu opens again.
    if(phase==LEAVING){
        static const uint16_t quit[]={START,DOWN,CROSS,LEFT,CROSS};static const int gap[]={900,500,900,500,2500};
        if(now>=step_at&&now>=press_until){
            const uint32_t menu=word(0x8009C5C8);
            if(step>=1&&step<=5){press(quit[step-1],now);step_at=now+gap[step-1];step++;}
            else if(!frontend()){press(START,now);step_at=now+900;}          // results: Press MENU
            // Back on Time Trials: the Race Options the showroom turned Off, On again.
            else if(turned_off&&step<20&&menu==tt_menu){psx_mod_write_half(menu+4,7);step=20;step_at=now+400;}
            else if(step==20){press(CROSS,now);menu_at_step=menu;step=21;step_at=now+300;}
            else if(step==21&&menu!=menu_at_step&&options_ready()){opt_row=0;opt_sub=0;opt_last=-1;opt_same=0;opt_dir=1;step=22;step_at=now+500;}
            else if(step==22){if(options_step(menu,now,false)>0){press(CROSS,now);turned_off=0;step=24;step_at=now+500;}}
            else if(step>=20&&step<24){}   // waiting for the page
            else if(!root_menu()){press(TRIANGLE,now);step_at=now+900;}      // Time Trials, Solo
            else if(rider_menu_open_look()||now-phase_at>120000){phase=OFF;demo_showroom(-1);cover_front.store(-1);psx_mod_counter_add("rr.showroom.closed",1);}
        }
        out=script_out(now);return true;
    }
    return false;
}
bool is_menu_key(SDL_Keycode k){return k==SDLK_UP||k==SDLK_DOWN||k==SDLK_LEFT||k==SDLK_RIGHT||k==SDLK_RETURN||k==SDLK_KP_ENTER||k==SDLK_ESCAPE||k==SDLK_BACKSPACE;}
bool menu_key_held(){int n=0;const bool*s=SDL_GetKeyboardState(&n);if(!s)return false;
    for(int k:{SDL_SCANCODE_UP,SDL_SCANCODE_DOWN,SDL_SCANCODE_LEFT,SDL_SCANCODE_RIGHT,SDL_SCANCODE_RETURN,SDL_SCANCODE_KP_ENTER,SDL_SCANCODE_ESCAPE,SDL_SCANCODE_BACKSPACE})if(k<n&&s[k])return true;return false;}
bool showroom_event(const SDL_Event&e){
    if(phase==OFF){
        if(e.type!=SDL_EVENT_KEY_DOWN&&e.type!=SDL_EVENT_KEY_UP)return false;
        const bool down=e.type==SDL_EVENT_KEY_DOWN;const auto k=e.key.key;
        if(!photo){if(down&&!e.key.repeat&&k==SDLK_P&&photo_possible()){photo_begin();return true;}return false;}
        const int i=k==SDLK_LEFT?0:k==SDLK_RIGHT?1:k==SDLK_UP?2:k==SDLK_DOWN?3:(k==SDLK_Q||k==SDLK_PAGEUP)?4:(k==SDLK_E||k==SDLK_PAGEDOWN)?5:-1;
        if(i>=0)ph_k[i]=down;
        else if(down&&!e.key.repeat&&(k==SDLK_ESCAPE||k==SDLK_BACKSPACE||k==SDLK_P)){photo_end();psx_mod_counter_add("rr.photo.closed_key",1);psx_mod_counter_add("rr.photo.closed",1);}
        return true;   // the keys belong to photo mode while it is on
    }
    if(e.type==SDL_EVENT_KEY_DOWN||e.type==SDL_EVENT_KEY_UP){const bool down=e.type==SDL_EVENT_KEY_DOWN;
        if(e.key.key==SDLK_Q)key_q=down;else if(e.key.key==SDLK_E)key_e=down;key_turn=(key_e?1:0)-(key_q?1:0);
        if(down&&(e.key.key==SDLK_Q||e.key.key==SDLK_E))last_key=SDL_GetTicks();}   // Q / E only turn here: in some layouts one is also Circle or Triangle, which leaves
    if(phase==LIVE&&(e.type==SDL_EVENT_MOUSE_MOTION||e.type==SDL_EVENT_MOUSE_BUTTON_DOWN||e.type==SDL_EVENT_MOUSE_BUTTON_UP||e.type==SDL_EVENT_MOUSE_WHEEL)){
        // The panel fills the window's height from its left edge: its pixels are the
        // window's scaled by PH / height.
        if(e.type==SDL_EVENT_MOUSE_WHEEL){if(!wheel_on&&e.wheel.y!=0){row=(row+(e.wheel.y>0?nrows()-1:1))%nrows();shown.store(seat_of(row));}return true;}
        const bool motion=e.type==SDL_EVENT_MOUSE_MOTION;SDL_Window*w=SDL_GetWindowFromID(motion?e.motion.windowID:e.button.windowID);int ww=0,wh=0;
        if(!w||!SDL_GetWindowSize(w,&ww,&wh)||wh<1)return true;
        const double x=(motion?e.motion.x:e.button.x)*(double)PH/wh,y=(motion?e.motion.y:e.button.y)*(double)PH/wh;
        mouse_at=SDL_GetTicks();if(!mouse_shown){SDL_ShowCursor();mouse_shown=true;}
        if(e.type==SDL_EVENT_MOUSE_BUTTON_UP){mouse_drag=0;return true;}
        if(motion){if(wheel_on&&mouse_drag)wheel_point(x,y);return true;}
        if(e.button.button==SDL_BUTTON_RIGHT){if(wheel_on)wheel_close(false);return true;}
        if(e.button.button!=SDL_BUTTON_LEFT)return true;
        if(wheel_on){
            const double dx=x-WCX,dy=y-WCY;
            if(dx*dx+dy*dy<=(WR+12.0)*(WR+12)){mouse_drag=1;wheel_point(x,y);}
            else if(x>=BX0-12&&x<BX1+12&&y>=BY0-8&&y<BY1+8){mouse_drag=2;wheel_point(x,std::clamp(y,(double)BY0,(double)BY1));}
            else if(y>=BTN_Y0&&y<BTN_Y1&&x>=KEEP_X0&&x<KEEP_X1)wheel_close(true);
            else if(y>=BTN_Y0&&y<BTN_Y1&&x>=CANCEL_X0&&x<CANCEL_X1)wheel_close(false);
            return true;}
        if(x<40||x>=PW-40)return true;
        if(y>=158&&y<206){row=0;pseat=x<PW/2?0:1;shown.store(seat_of(row));return true;}
        if(y>=216&&y<256){row=1;page=std::clamp((int)((x-40)*PAGES/(PW-88)),0,PAGES-1);return true;}
        for(int r=2;r<nrows();r++){const int ry=LIST_Y0+(r-2)*row_h();if(y<ry||y>=ry+row_h()-8||x>=PW-48)continue;
            if(r==row){if(!wheel_open())change(x<PW/2?-1:1);}else row=r;
            shown.store(seat_of(row));break;}
        return true;}
    if(e.type==SDL_EVENT_KEY_UP)return true;
    if(e.type!=SDL_EVENT_KEY_DOWN)return false;
    if(phase==LIVE&&wheel_on){
        const auto k=e.key.key;last_key=SDL_GetTicks();
        if(k==SDLK_LEFT||k==SDLK_RIGHT){wh_h+=k==SDLK_RIGHT?4:-4;wheel_set();}else if(k==SDLK_UP||k==SDLK_DOWN){wh_s+=k==SDLK_UP?.04:-.04;wheel_set();}
        else if(k==SDLK_Q||k==SDLK_E){wh_v+=k==SDLK_E?.04:-.04;wheel_set();}
        else if(!e.key.repeat&&(k==SDLK_RETURN||k==SDLK_KP_ENTER))wheel_close(true);else if(!e.key.repeat&&(k==SDLK_ESCAPE||k==SDLK_BACKSPACE))wheel_close(false);
        return true;}
    if(phase==LIVE&&!e.key.repeat){
        const auto k=e.key.key;if(is_menu_key(k))last_key=SDL_GetTicks();   // others reach the panel as the pad's buttons
        if(k==SDLK_UP)row=(row+nrows()-1)%nrows();else if(k==SDLK_DOWN)row=(row+1)%nrows();else if(k==SDLK_LEFT)change(-1);else if(k==SDLK_RIGHT)change(1);
        else if((k==SDLK_RETURN||k==SDLK_KP_ENTER)&&!wheel_open())change(1);
        else if(k==SDLK_ESCAPE||k==SDLK_BACKSPACE){leave(SDL_GetTicks(),1);return true;}
        else if(k==SDLK_K)set_bike_view(bike_view+1);
        shown.store(seat_of(row));
    }
    return true;
}
// The other riders: their bikes (the 16 race records) and riders (record +0x38).
// The object draw 0x80067AC4 (a0 = object) draws nothing for an object whose
// +0x34 is 0 and +0xB0 is -1: so for the call only, and put back at its return
// block 0x80068438.
uint32_t hidden;uint32_t hidden_words[2];
bool other_rider(uint32_t obj){
    const uint32_t base=word(0x8005B3A0),me=player_record();if(!ram(base,16*0x448)||!me||obj==me||obj==word(me+0x38))return false;
    if(obj>=base&&obj<base+16*0x448&&(obj-base)%0x448==0)return true;
    for(unsigned i=0;i<16;i++){const uint32_t r=base+i*0x448;if(r!=me&&word(r+0x38)==obj)return true;}
    return false;
}
void unhide(){if(!hidden)return;uint8_t*r=memory_get_ram_ptr();std::memcpy(r+((hidden+0x34)&RR_RAM_MASK),&hidden_words[0],4);std::memcpy(r+((hidden+0xB0)&RR_RAM_MASK),&hidden_words[1],4);hidden=0;}
// The state a bar shows: the one whose row is being picked (owner, 18 Dec: "the hud shows each health
// state when you are selecting each"), else full. RR_BAR_*.
int showroom_bar_state(int bar){
    if(phase!=LIVE)return -1;const int k=kind_of(row);
    for(int s=0;s<RR_BAR_STATES;s++)if(k==RR_LOOK_BAR(bar,s))return s;
    return RR_BAR_FULL;}
// The name under the bars: how far right it moves (0: not in the showroom), and where its letters are.
int showroom_name_dx(){return phase==LIVE?BAR_DX:0;}
void showroom_name_at(uint32_t start,uint32_t end){if(phase==LIVE)name_keep[name_next++&1].store((uint64_t)(start&RR_RAM_MASK)<<32|(end&RR_RAM_MASK));}
void showroom_bar_hook(int bar,uint32_t block,uint32_t box){
    if(phase!=LIVE||bar<0||bar>1||box!=block+ST_OFF[bar*3+2]||!status_ok(block))return;
    bars_move(block,bar,BAR_DX);
    if(bar!=1)return;
    if(kept_block!=block){bars_release();bars_move(block,0,BAR_DX);bars_move(block,1,BAR_DX);kept_block=block;
        keep_lo.store((block+ST_OFF[0])&RR_RAM_MASK);keep_hi.store((block+ST_OFF[5]+16)&RR_RAM_MASK);}
}
void showroom_observe(uint32_t pc){
    if(pc!=0x8001CD5C&&pc!=0x80067AC4&&pc!=0x80068438&&pc!=0x800C8B24&&pc!=0x800C8CD4)return;
    if(pc==0x800C8CD4&&phase==LIVE&&race_overlay()&&ram(HUD_NEWS,4)&&!word(HUD_NEWS))psx_mod_write_word(HUD_NEWS,1);   // the status HUD stays up
    if(pc==0x80068438){unhide();return;}
    if(photo&&debug_cpu_ptr&&race_overlay()){
        if(pc==0x8001CD5C||(pc==0x80067AC4&&word(0x80067AC4)==0x27BDFF88u))photo_camera(0);
        else if(pc==0x800C8B24){if(debug_cpu_ptr->gpr[4]<=3)photo_camera(debug_cpu_ptr->gpr[4]);}
        else if(pc==0x800C8CD4&&debug_cpu_ptr->gpr[4]<=3)psx_mod_write_byte(0x800D8060+debug_cpu_ptr->gpr[4],0);
        return;}
    if(phase!=LIVE||!debug_cpu_ptr||!race_overlay())return;
    // The race frame starts at 0x8001CD5C: the showroom camera is in place
    // before the game copies it for its draws (road, riders, scenery), and again
    // before the riders (0x80067AC4) and the view, in case the race moved it.
    if(pc==0x8001CD5C){camera_in(0);return;}
    if(pc==0x80067AC4){if(word(0x80067AC4)!=0x27BDFF88u||word(0x80068438)!=0x8FBF0074u)return;camera_in(0);
        unhide();const uint32_t obj=debug_cpu_ptr->gpr[4];
        static const bool hide=[]{const char*e=std::getenv("RR_SHOWROOM_HIDE");return !e||e[0]!='0';}();   // dev: 0 keeps the other riders drawn
        if(hide&&ram(obj,0xB4)&&other_rider(obj)){uint8_t*r=memory_get_ram_ptr();hidden=obj;std::memcpy(&hidden_words[0],r+((obj+0x34)&RR_RAM_MASK),4);std::memcpy(&hidden_words[1],r+((obj+0xB0)&RR_RAM_MASK),4);
            const uint32_t z=0,none=0xffffffffu;std::memcpy(r+((obj+0x34)&RR_RAM_MASK),&z,4);std::memcpy(r+((obj+0xB0)&RR_RAM_MASK),&none,4);}
        return;}
    const uint32_t view=debug_cpu_ptr->gpr[4];if(view>3)return;
    if(pc==0x800C8B24)camera_in(view);
    else psx_mod_write_byte(0x800D8060+view,0);
}
int showroom_overlay(int ww,int wh,const uint32_t**pixels,int*w,int*h,int*x,int*y,int*dw,int*dh){
    if(photo&&ww>0&&wh>0&&hint_ready.load()&&SDL_GetTicks()-ph_since<4000){
        // The hint, across the bottom, for the first four seconds only.
        *pixels=hint.px.data();*w=hint.w;*h=hint.h;*dw=ww*7/10;*dh=*dw*hint.h/hint.w;*x=(ww-*dw)/2;*y=wh-*dh-wh/24;return 1;}
    if(phase==OFF||ww<=0||wh<=0)return 0;
    const int c=cover_front.load();
    if(c>=0){const Image&im=covers[c];*pixels=im.px.data();*w=im.w;*h=im.h;*x=0;*y=0;*dw=ww;*dh=wh;return 1;}
    const int p=panel_front.load();if(phase!=LIVE||p<0)return 0;
    const Image&im=panels[p];*pixels=im.px.data();*w=im.w;*h=im.h;*x=0;*y=0;*dh=wh;*dw=wh*PW/PH;return 1;
}
}
