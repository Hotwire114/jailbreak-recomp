// Road Rash 3D riders in a race (Players 1 and 2; online only when every PC
// has the same ones: netplay_session.cpp net_rr3d). Included once, by
// rider_enhancements.cpp, after spaz_set; the conversion is rr3d_riders.h
// (owner_assets.c), the findings RR3D-IMPORT.md. Independently authored;
// LGPL-2.1-or-later.
//
// The game's own path for a rider's model: the rider object's +0x60 points at
// an entry of the race model table 0x800CE1B0 (50 x 16 bytes: +0 id, +4 LOD
// count, +6 complete, +8 LOD array), and +8 = 0xFF has the LOD switch
// (0x8001298C) load it next frame. The race loader (RASHCDI 0x8005CB9C RMD3,
// 0x8005CC4C DOD3, 0x8005CD60 DPD3) fills a free entry from the disc; here a
// free entry is filled the same way, with the converted model in mod memory
// (Expansion 1, 0x9F000000; reserved at boot, only when launcher.ini [rr3d]
// disc is set, and online only when the session shows these riders, so every PC
// has the same layout and savestate layouts stay fixed for a run).
// Two buffers per player: a new look goes into the one the rider is not drawn from.
// Each player has their own model table entry (id RR3D_MODEL_ID + seat) and
// texture id (RR3D_TEXTURE_ID + seat, written into their copy's DOD3 +0x1C).
// The race's unload (0x8005BF2C) frees each entry's arrays with the game's
// free 0x800144B8; pc_services.cpp skips pointers in mod memory.
// Where the sheet goes (Rr3dPlace): in a one-player race where Spaz's does
// (texture page 0x9E slot 3, table entry 19, rider_enhancements.cpp spaz_set).
// A two-player race fills that with traffic (entries 3-20 in Skull-to-Skull, 18 Dec)
// and leaves one slot of video memory, page 0x9F slot 3, and entries 21-25: both
// players share that slot. One player in these looks, or both in the same one,
// has the whole sheet; two different looks get half its height each (every other
// row, and the model copy's v halved). Written only while empty or already ours.
// Spaz has the same trouble in a two-player race, so his sheet shares that slot
// too (rr3d_spaz): whole on the game's own body, or at half height on a copy of
// that body when the other player is in a Road Rash 3D look.
// The 128 colours go into the player's palette slot, so no AI rider changes.
#include <initializer_list>
#include <vector>
#include "mod_memory.h"   // psx_mod_memory_alloc
static uint32_t lod_parts(uint32_t desc,unsigned lod);   // police bikes, below
static constexpr uint32_t kRr3dBuf=128u*1024u;
static uint32_t rr3d_mem[2][2];static int rr3d_buf_look[2][2]={{-1,-1},{-1,-1}};static bool rr3d_fresh;   // [seat][buffer] look + 256 when at half height; a look was just copied in
static int rr3d_entry[2]={-1,-1};static bool rr3d_half[2];   // each player's texture table entry; their sheet at half height
static void rr3d_use_own(void){   // this PC's disc (launcher.ini [rr3d] disc)
    static bool done;if(done)return;done=true;
    wchar_t path[32768],ini[32768],disc[1024];DWORD n=GetModuleFileNameW(nullptr,path,32768);if(!n||n>=32768)return;
    wchar_t*slash=wcsrchr(path,L'\\');if(!slash)return;wcscpy(slash+1,L"..\\launcher.ini");GetFullPathNameW(path,32768,ini,nullptr);
    GetPrivateProfileStringW(L"rr3d",L"disc",L"",disc,1024,ini);if(!disc[0])return;
    rr_rr3d_use(disc);
}
extern "C" const char*rr3d_own_signature(void){rr3d_use_own();return rr_rr3d_signature();}   // netplay_session.cpp
extern "C" void rr3d_reserve_memory(void){   // pc_services.cpp, at memory init
    static bool done;if(done||!rrpc::net_rr3d())return;done=true;
    rr3d_use_own();if(!rr_rr3d_available()){std::printf("rr-look: no valid Road Rash 3D disc, its riders stay hidden\n");std::fflush(stdout);return;}
    for(int s=0;s<2;s++)for(int b=0;b<2;b++)rr3d_mem[s][b]=psx_mod_memory_alloc(kRr3dBuf,16);
    std::printf("rr-look: Road Rash 3D riders ready (%s)\n",rr3d_mem[1][1]?"memory reserved, both players":rr3d_mem[0][1]?"memory reserved, Player 1":"no memory");std::fflush(stdout);
}
static uint32_t le32_at(const unsigned char*p){return p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
// The model table entry holding the look, filled (and the model copied) when needed; 0 when not possible.
static uint32_t rr3d_model(unsigned seat,int look,bool half,const RrRr3dLook&L,uint32_t own_desc){
    if(half)look+=256;
    uint32_t*mem=rr3d_mem[seat];int*buf_look=rr3d_buf_look[seat];const uint32_t id=RR3D_MODEL_ID+seat;
    if(!mem[1]){psx_mod_counter_add("rr.look.rr3d_no_memory",1);return 0;}
    if(L.size>kRr3dBuf){psx_mod_counter_add("rr.look.rr3d_too_big",1);return 0;}
    // The object's part buffer was sized for its first model's most detailed mesh (see police_bikes).
    const uint32_t room=lod_parts(own_desc,0);
    for(unsigned l=0;l<L.lods;l++){const uint32_t dod=le32_at(L.model+L.lod_array+12*l);
        if(dod+0x1A>L.size||(unsigned)(L.model[dod+0x18]|L.model[dod+0x19]<<8)>room){psx_mod_counter_add("rr.look.rr3d_parts",1);return 0;}}
    uint32_t slot=0;
    for(unsigned i=0;i<50&&!slot;i++)if(word(0x800CE1B0u+16u*i)==id)slot=0x800CE1B0u+16u*i;
    for(int i=49;i>=0&&!slot;i--)if(!word(0x800CE1B0u+16u*i))slot=0x800CE1B0u+16u*i;
    if(!slot){psx_mod_counter_add("rr.look.rr3d_no_slot",1);return 0;}
    const uint32_t lods=word(slot+8);
    for(int b=0;b<2;b++)if(buf_look[b]==look&&lods==mem[b]+L.lod_array&&word(slot)==id)return slot;   // in place
    // Copy into the buffer the rider is not drawn from, adding the base to each listed word (as the loader does).
    const int b=lods>=mem[0]&&lods<mem[0]+kRr3dBuf?1:0;const uint32_t base=mem[b];
    unsigned char*copy=(unsigned char*)std::malloc(L.size+4);if(!copy)return 0;std::memcpy(copy,L.model,L.size);std::memset(copy+L.size,0,4);
    for(unsigned l=0;l<L.lods;l++){const uint32_t dod=le32_at(L.model+L.lod_array+12*l);if(dod+0x20<=L.size){const uint32_t t=RR3D_TEXTURE_ID+seat;copy[dod+0x1C]=(uint8_t)t;copy[dod+0x1D]=(uint8_t)(t>>8);copy[dod+0x1E]=0;copy[dod+0x1F]=0;}}   // this player's texture id
    if(half)for(unsigned l=0;l<L.lods;l++){   // 20-byte faces, v at +1, +5, +9, +11 (rr3d_riders.h)
        const uint32_t dod=le32_at(L.model+L.lod_array+12*l),arr=le32_at(L.model+L.lod_array+12*l+4);if(dod+0x1A>L.size)continue;
        for(unsigned g=0,n=L.model[dod+0x18]|L.model[dod+0x19]<<8;g<n&&arr+4*g+4<=L.size;g++){const uint32_t q=le32_at(L.model+arr+4*g);if(q+0x18>L.size)continue;
            const uint32_t fl=le32_at(L.model+q+0x14);if(fl+4>L.size)continue;const uint32_t nf=le32_at(L.model+fl);if(nf>512||fl+4+nf*20>L.size)continue;
            for(uint32_t k=0;k<nf;k++)for(unsigned v:{1u,5u,9u,11u})copy[fl+4+20*k+v]=(uint8_t)(L.model[fl+4+20*k+v]>>1);}}
    for(unsigned i=0;i<L.nrelocs;i++){const uint32_t at=L.relocs[i];if(at+4>L.size)continue;const uint32_t v=le32_at(copy+at)+base;copy[at]=(uint8_t)v;copy[at+1]=(uint8_t)(v>>8);copy[at+2]=(uint8_t)(v>>16);copy[at+3]=(uint8_t)(v>>24);}
    for(unsigned i=0;i<L.size;i+=4)psx_mod_write_word(base+i,le32_at(copy+i));
    std::free(copy);buf_look[b]=look;buf_look[b^1]=buf_look[b^1]==look?-1:buf_look[b^1];
    psx_mod_write_word(slot,id);psx_mod_write_byte(slot+4,(uint8_t)L.lods);psx_mod_write_byte(slot+6,1);psx_mod_write_word(slot+8,base+L.lod_array);
    psx_mod_counter_add("rr.look.rr3d_loads",1);rr3d_fresh=true;
    return slot;
}
// Where this player's sheet goes (top of file).
struct Rr3dPlace{unsigned ent;int x,slot,row,rows;uint8_t page;};
static Rr3dPlace rr3d_place(unsigned players,unsigned seat,bool half){
    if(players==1)return {19,896,3,0,60,0x9E};
    return {21+seat,960,3,half&&seat?30:0,half?30:60,0x9F};}
static bool rr3d_id(uint8_t id){return id==(uint8_t)RR3D_TEXTURE_ID||id==(uint8_t)(RR3D_TEXTURE_ID+1);}
// One of our table entries (but not `except`) points at this slot of video memory.
static bool rr3d_slot_ours(uint32_t table,uint8_t page,int slot,unsigned except){
    for(unsigned i=19;i<=25;i++)if(i!=except&&rr3d_id(byte_at(table+i*12))&&byte_at(table+i*12+8)==page&&byte_at(table+i*12+1)==slot)return true;return false;}
// The sheet and its table entry in place; the entry index, -1 when there is no room.
static int rr3d_texture(const unsigned char*tex,unsigned players,unsigned seat,bool half){
    const uint32_t table=word(0x8005B2E4);if(!range(table,34*12))return -1;
    const Rr3dPlace P=rr3d_place(players,seat,half);const uint8_t tid=(uint8_t)(RR3D_TEXTURE_ID+seat);
    const uint32_t e=table+P.ent*12,e18=table+18*12;const int X=P.x,Y=256+60*P.slot+P.row;const uint8_t id=byte_at(e);
    const bool spaz=players==1&&id==RR_SPAZ_TEXTURE;   // one human player: entry 19 can only be theirs, so Spaz's sheet may be replaced
    if(id!=0xFF&&id!=tid&&!spaz){psx_mod_counter_add("rr.look.rr3d_no_entry",1);return -1;}
    uint8_t sheet[128*60];const size_t size=128u*(unsigned)P.rows;
    if(!half)std::memcpy(sheet,tex,size);
    else for(int y=0;y<30;y++)for(int x=0;x<128;x++){const uint8_t a=tex[256*y+x];sheet[128*y+x]=a?a:tex[256*y+128+x];}   // 0: no face uses that texel
    bool ours=true,empty=true;
    for(int y=0;y<P.rows&&(ours||empty);y++)for(int x=0;x<64;x++){const uint16_t v=gpu_vram_peek_cpu(X+x,Y+y),want=(uint16_t)(sheet[y*128+2*x]|sheet[y*128+2*x+1]<<8);if(v!=want)ours=false;if(v)empty=false;}
    if(!ours){
        if(!empty&&!spaz&&!rr3d_slot_ours(table,P.page,P.slot,~0u)){psx_mod_counter_add("rr.look.rr3d_no_room",1);return -1;}
        if(!upload_ok())return -1;
        gpu_write_gp0(0xA0000000u);gpu_write_gp0((uint32_t)Y<<16|(uint32_t)X);gpu_write_gp0((uint32_t)P.rows<<16|64u);
        for(size_t i=0;i<size;i+=4)gpu_write_gp0((uint32_t)sheet[i]|(uint32_t)sheet[i+1]<<8|(uint32_t)sheet[i+2]<<16|(uint32_t)sheet[i+3]<<24);
        psx_mod_counter_add("rr.look.rr3d_uploads",1);
        if(rrpc::netplay()&&gl_renderer_cpu_auth_dual())gl_renderer_restage_vram_after_savestate();   // as spaz_set
    }
    const uint8_t want[12]={tid,(uint8_t)P.slot,0,(uint8_t)(60*P.slot+P.row),0,0,(uint8_t)X,(uint8_t)(X>>8),P.page,0x00,byte_at(e18+10),byte_at(e18+11)};
    for(unsigned i=0;i<12;i++)if(byte_at(e+i)!=want[i])psx_mod_write_byte(e+i,want[i]);
    return (int)P.ent;
}
// The colour rows (owner, 16 Dec 14:11: "change the colors of the 3D models"). Its palette is the
// look's own 127 colours, not Jailbreak's five shade ramps, so:
//  - Colours (the gang / police schemes): its main hue becomes the scheme's (rr3d_scheme).
//  - Jacket, Trousers, Gloves, Boots, Helmet: parts_apply / parts_draw (end of file) give each row its
//    own palette copy, painted where that row's texels use it (rr3d_part_paint), and point each
//    polygon at its row's copy by where it lies on the sheet (the look's part map, rr3d_riders.h).
// Skin and near-black stay in both.
static uint32_t rr3d_rider[2];static bool rr3d_is_spaz[2],rr3d_is_costume[2];static RrRr3dLook rr3d_worn[2];   // each player's rider while in a Road Rash 3D look
// 1 + the seat whose Road Rash 3D look the rider wears, else 0.
static int rr3d_worn_by(uint32_t rider){for(int s=0;s<2;s++)if(rider&&rider==rr3d_rider[s]&&rr3d_worn[s].partmap&&(uint16_t)half(rider+0x4A)==rr3d_entry[s])return s+1;return 0;}
// The same for Spaz on a sheet of ours (rr3d_spaz): his id is not in the table then.
// The same for a costume (rr3d_costume): our sheet on the game's own body. It has a part map, so rr3d_worn_by is true for it too.
static int rr3d_costume_by(uint32_t rider){for(int s=0;s<2;s++)if(rider&&rider==rr3d_rider[s]&&rr3d_is_costume[s]&&(uint16_t)half(rider+0x4A)==rr3d_entry[s])return s+1;return 0;}
static int rr3d_spaz_by(uint32_t rider){for(int s=0;s<2;s++)if(rider&&rider==rr3d_rider[s]&&rr3d_is_spaz[s]&&(uint16_t)half(rider+0x4A)==rr3d_entry[s])return s+1;return 0;}
// Skin by where it is on the sheet (rr3d_riders.h rr3d_skin_pals): colour i of row p's palette copy;
// for the whole palette (a scheme's tint): when most of the texels drawn in it are skin.
static bool rr3d_skin(int w,int p,int i){return w>=0&&w<2&&rr3d_worn[w].skin&&(rr3d_worn[w].skin[p][i]&1);}
static bool rr3d_skin_all(int w,int i){if(w<0||w>1||!rr3d_worn[w].skin)return false;if(rr3d_worn[w].skin[0][i]&2)return true;unsigned bare=0,all=0;
    for(int p=0;p<RR_LOOK_PARTS;p++){const unsigned n=rr3d_worn[w].use[p][i];all+=n;if(rr3d_worn[w].skin[p][i]&1)bare+=n;}return bare*2>all;}
static int rr3d_part_at(int w,int u,int v){if(w>=0&&w<2&&rr3d_half[w])v*=2;const int p=w>=0&&w<2&&u>=0&&v>=0&&u<128&&v<60?rr3d_worn[w].partmap[v*128+u]:-1;return p<RR_LOOK_PARTS?p:-1;}   // 5: a bare arm, in no row
// The chosen colour goes where the outfit has colour (owner, 18 Dec: "patterns are not hidden by a colour
// fill", then "those colours still don't look right": black jackets were flooded): a piece's coloured panels
// take it, a second colour of the same piece is its pattern, with a row of its own (owner, 22 Dec),
// and its black, grey and white cloth stays. Only a piece with next to no colour (black trousers, a white
// helmet) is painted over its main cloth, dark or light. By texel count over the row's colours; skin is left out.
static double rr3d_ramp(double x,double a,double b){return std::clamp((x-a)/(b-a),0.0,1.0);}
static bool rr3d_hued(const Shade&s){return s.v>=5&&s.v-s.mn>=3&&(s.v-s.mn)*10>=s.v*3;}
static bool rr3d_kept(int w,int p,int i,const Shade&s){return p<0?rr3d_skin_all(w,i):rr3d_skin(w,p,i)||(p==4&&s.v<=2);}   // skin; a visor's black
// How coloured a colour is, 0-1 (in between at a panel's edge, so no hard specks; near-black cloth: 0).
static double rr3d_tint(const Shade&s){const double ch=s.v-s.mn;return s.v?rr3d_ramp(ch,1,3)*(s.v<5?1:rr3d_ramp(ch/s.v,.18,.34)):0;}
struct Rr3dMain{bool tint=false,dark=false;double hue=0;int mid=1,mid2=1;};   // tint: the piece has colour, mostly hue; else its cloth is dark or light. mid, mid2: the middle brightness of the main and the second colour
static int rr3d_middle(const unsigned*hist){unsigned all=0,acc=0;for(int v=0;v<32;v++)all+=hist[v];for(int v=0;v<32;v++){acc+=hist[v];if(all&&acc*2>=all)return std::max(1,v);}return 1;}
static bool rr3d_main(int w,int p,const uint16_t*src,Rr3dMain&M){   // p < 0: the whole outfit
    if(w<0||w>1||!rr3d_worn[w].use)return false;unsigned n[128]{};double bin[36]{},hued=0,dark=0,light=0;
    for(int i=1;i<128;i++){const Shade s=shade(src[i]);if(!src[i]||rr3d_kept(w,p,i,s))continue;
        for(int q=0;q<RR_LOOK_PARTS;q++)if(p<0||q==p)n[i]+=rr3d_worn[w].use[q][i];
        if(rr3d_hued(s)){bin[(int)(hue_of(s)/10)%36]+=n[i];hued+=n[i];}else(s.v<12?dark:light)+=n[i];}
    const double all=hued+dark+light;if(all<=0)return false;
    M.tint=hued>=.12*all;M.dark=dark>=light;double top=0;
    for(int h=0;h<36;h++){const double sum=2*bin[h]+bin[(h+1)%36]+bin[(h+35)%36];if(sum>top){top=sum;M.hue=h*10+5;}}
    unsigned h1[32]{},h2[32]{};
    for(int i=1;i<128;i++)if(n[i]){const Shade s=shade(src[i]);const bool c=rr3d_hued(s);
        if(M.tint){if(c)(hue_gap(hue_of(s),M.hue)<=25?h1:h2)[s.v]+=n[i];}else if(!c&&(s.v<12)==M.dark)h1[s.v]+=n[i];}
    M.mid=rr3d_middle(h1);M.mid2=rr3d_middle(h2);return true;}
static uint16_t rr3d_blend(uint16_t c,double r,double g,double b,double k){   // r, g, b 0-1
    auto q=[&](int was,double x){return std::clamp((int)(was*(1-k)+x*31*k+.5),0,31);};const Shade s=shade(c);
    const uint16_t o=(uint16_t)((c&0x8000)|q(s.r,r)|q(s.g,g)<<5|q(s.b,b)<<10);return o&0x7fff?o:(uint16_t)(o|0x0400);}
// Row p in colour rgb: its own palette copy (drawn only by the row's polygons), each shade at its
// brightness against the middle one, so folds and shadows stay.
static bool rr3d_part_paint(int w,int p,const uint16_t*src,uint16_t*out,int rgb,bool soft,int trim){   // rgb, trim: the main colour and the pattern's, -1 as they are; soft (a scheme): dark cloth stays rather dark
    Rr3dMain M;if(p<0||p>4||!rr3d_main(w,p,src,M))return false;
    const double tone=soft?std::clamp(M.mid/14.0,.5,1.0):1;
    bool bare=false;for(int i=1;i<128;i++)if(p<0?rr3d_skin_all(w,i):rr3d_skin(w,p,i))bare=true;
    for(int i=1;i<128;i++){const Shade s=shade(src[i]);if(!src[i]||rr3d_kept(w,p,i,s))continue;double k,part;int to=rgb;
        if(M.tint){part=rr3d_tint(s);if(part<=0)continue;
            const double hue=hue_of(s),second=rr3d_ramp(hue_gap(hue,M.hue),18,32);
            if(bare&&second>0&&hue>=4&&hue<=48)continue;   // skin in shadow, hair
            if(trim>=0&&second>.5){to=trim;part*=second;k=std::pow((double)s.v/M.mid2,.9);}else{part*=1-second;k=std::pow((double)s.v/M.mid,.9);}
            if(to<0||part<=0)continue;}
        else{if(to<0)continue;const double ch=s.v-s.mn,grey=s.v<7?1-rr3d_ramp(ch,2,4):1-rr3d_ramp(ch/s.v,.3,.5),hi=std::max(9,M.mid*2),floor=M.dark?3:0;
            part=grey*(M.dark?1-rr3d_ramp(s.v,hi,hi*1.6):rr3d_ramp(s.v,M.mid*.35,M.mid*.55));if(part<=0)continue;
            k=std::pow((s.v+floor)/(M.mid+floor),.8)*(M.dark?.8:1);}
        k=std::min(k,1.35)*tone;const double R=(to>>16&255)/255.0,G=(to>>8&255)/255.0,B=(to&255)/255.0;double r=R*k,g=G*k,b=B*k;const double top=std::max({r,g,b});
        if(top>1){const double x=std::min(1.0,(top-1)*.6);r=r/top*(1-x)+x;g=g/top*(1-x)+x;b=b/top*(1-x)+x;}
        out[i]=rr3d_blend(src[i],r,g,b,part);}
    return true;
}
// A scheme (Colours) on a Road Rash 3D outfit: painted as the part rows are, in the scheme's strongest cloth
// colour (21 Dec: only the outfit's main hue was turned before, so black, white and grey outfits did not
// change at all and others barely). Skin, a second colour's contrast and the shading stay.
static uint32_t rr3d_scheme_rgb(const uint16_t*scheme){
    int best=0;double top=-1;
    // Two filler shades sit in most rider palettes, unused by that rider (a teal grey and a lime): never the scheme's colour.
    const auto filler=[](uint16_t c){c&=0x7FFF;return c==0x3E0B||c==0x2FB4;};
    for(int r=0;r<4;r++){if(r&&filler(scheme[30*r+10]))continue;const Shade s=shade(scheme[30*r+10]);const double ch=s.v-s.mn,h=hue_of(s),sat=s.v?ch/s.v:0;
        const bool skin=r==3&&h>=8&&h<=45&&sat>=.12&&sat<=.75;const double score=skin?-.5:ch*2+s.v*.25;if(score>top){top=score;best=r;}}
    const Shade s=shade(scheme[30*best+10]);const double k=s.v?std::max(1.0,18.0/s.v):1;   // dark leathers: bright enough to tell apart
    const auto q=[&](int v){return (uint32_t)std::min(255.0,v*k*255/31);};
    return q(s.r)<<16|q(s.g)<<8|q(s.b);
}
static int rr3d_preset[2]={-1,-1};   // each player's scheme colour for parts_apply, or -1
// DeSades 3D B, C, D and Dewleys 3D A, C show their face: a scheme leaves their heads alone.
static bool rr3d_open_face(int look){return look>=0&&(0x178>>look&1);}
// What a player puts in the two-player slot: their look, kRr3dSpaz, or -1 (nothing).
static constexpr int kRr3dSpaz=100,kRr3dCostume=200;
static int rr3d_needs(unsigned seat){
    if((race_mode()&0x20)&&rrpc::jail_stock_seat(seat))return -1;
    const int outfit=options.outfit[seat],look=rr_rr3d_index(outfit);if(look>=0)return rrpc::net_rr3d()&&rr_rr3d_available()?look:-1;
    int model=0,set=0,slot=0,profile=0;if(!rr_outfit_look(outfit,&model,&set,&slot,&profile))return -1;
    if(set==RR_COSTUME_SET)return rr_costume_index(outfit)>=0?kRr3dCostume+rr_costume_index(outfit):-1;
    if(set!=RR_SPAZ_SET)return -1;
    const uint32_t table=word(0x8005B2E4);if(!range(table,34*12))return -1;
    for(unsigned i=0;i<34;i++)if(byte_at(table+i*12)==RR_SPAZ_TEXTURE)return -1;   // the race has his sheet elsewhere
    return kRr3dSpaz;}
// The other player needs the slot for something else: each takes half of it.
static bool rr3d_shares(unsigned players,unsigned seat,int mine){if(players<2)return false;const int other=rr3d_needs(seat^1);return other>=0&&other!=mine;}
// The game's body model at table entry desc as a block rr3d_model can copy: each LOD's DOD3 and DPD3
// chunks (their own pointers lie inside them) and BBD3. Taken once per place it is loaded at.
static bool rr3d_body(uint32_t desc,RrRr3dLook&L){
    static std::vector<unsigned char> b;static std::vector<uint32_t> rel;static uint32_t from[3];static unsigned lods,lod_array;
    if(!range(desc,16))return false;const uint32_t arr=word(desc+8);const unsigned n=byte_at(desc+4);if(n<1||n>4||!range(arr,12*n))return false;
    const uint32_t key[3]={desc,arr,word(arr)};
    if(b.empty()||std::memcmp(key,from,sizeof key)){
        b.clear();rel.clear();bool ok=true;
        auto put32=[&](uint32_t at,uint32_t v){for(int k=0;k<4;k++)b[at+k]=(unsigned char)(v>>8*k);};
        auto chunk=[&](uint32_t a,std::initializer_list<unsigned> ptrs)->uint32_t{
            if(!range(a,0x18)){ok=false;return 0;}const uint32_t z=word(a+4);if(z<8||z>0x10000||!range(a,z)){ok=false;return 0;}
            const uint32_t at=(uint32_t)b.size();b.resize(at+((z+3)&~3u));for(uint32_t i=0;i<z;i++)b[at+i]=byte_at(a+i);
            for(unsigned o:ptrs){if(o+4>z){ok=false;return 0;}const uint32_t v=word(a+o);if(!v)continue;if(v<a||v>=a+z){ok=false;return 0;}put32(at+o,at+(v-a));rel.push_back(at+o);}
            return at;};
        b.resize(12*n);
        for(unsigned l=0;l<n&&ok;l++){
            const uint32_t dod=word(arr+12*l),dpd=word(arr+12*l+4),bbd=word(arr+12*l+8);if(!range(dod,0x34)){ok=false;break;}
            const unsigned parts=(uint16_t)half(dod+0x18);if(parts<1||parts>24||!range(dpd,4*parts)){ok=false;break;}
            put32(12*l,chunk(dod,{0x20,0x24,0x28,0x30}));rel.push_back(12*l);
            const uint32_t pa=(uint32_t)b.size();b.resize(pa+4*parts);put32(12*l+4,pa);rel.push_back(12*l+4);
            for(unsigned g=0;g<parts&&ok;g++){const uint32_t at=chunk(word(dpd+4*g),{0x14});if(ok){put32(pa+4*g,at);rel.push_back(pa+4*g);}}
            if(ok&&bbd){const uint32_t at=chunk(bbd,{});if(ok){put32(12*l+8,at);rel.push_back(12*l+8);}}}
        if(!ok){b.clear();psx_mod_counter_add("rr.look.spaz_body_unread",1);return false;}
        std::memcpy(from,key,sizeof key);lods=n;lod_array=0;}
    L={};L.model=b.data();L.size=(unsigned)b.size();L.relocs=rel.data();L.nrelocs=(unsigned)rel.size();L.lod_array=lod_array;L.lods=lods;return true;
}
// Spaz in a two-player race with no place of the game's for his sheet: the texture table entry, or -1.
// *desc is his body's copy when he has half the slot, else 0 (the game's own body).
static int rr3d_spaz(uint32_t rider,unsigned players,unsigned seat,int model,uint32_t*desc){
    *desc=0;const unsigned char*tex;if(players!=2||seat>1||!rr_spaz_look(disc_path(),&tex,nullptr))return -1;
    const bool half=rr3d_shares(players,seat,kRr3dSpaz);const uint32_t body=0x800CE1B0u+16u*(unsigned)model;
    RrRr3dLook L;if(half&&!rr3d_body(body,L))return -1;
    const int s=rr3d_texture(tex,players,seat,half);if(s<0)return -1;
    if(half){rr3d_fresh=false;*desc=rr3d_model(seat,kRr3dSpaz+model,true,L,word(rider+0x60));if(!*desc)return -1;
        if(rr3d_fresh&&word(rider+0x60)==*desc)psx_mod_write_byte(rider+8,0xFF);}
    rr3d_is_spaz[seat]=true;rr3d_is_costume[seat]=false;rr3d_rider[seat]=rider;rr3d_worn[seat]={};rr3d_entry[seat]=s;rr3d_half[seat]=half;
    psx_mod_counter_add(half?"rr.look.spaz_shared_half":"rr.look.spaz_shared",1);return s;
}
// A costume (outfit set RR_COSTUME_SET, owner_assets.c): a sheet of ours on the game's own body, in the place a Road
// Rash 3D rider's sheet takes, with one player or two. The texture table entry, or -1. *desc as rr3d_spaz.
static int rr3d_costume(uint32_t rider,unsigned players,unsigned seat,int model,int index,uint32_t*desc){
    *desc=0;const unsigned char*tex;if(seat>1||!rr_costume_look(index,&tex,nullptr))return -1;
    const bool half=rr3d_shares(players,seat,kRr3dCostume+index);const uint32_t body=0x800CE1B0u+16u*(unsigned)model;
    RrRr3dLook L;if(half&&!rr3d_body(body,L))return -1;
    const int s=rr3d_texture(tex,players,seat,half);if(s<0)return -1;
    if(half){rr3d_fresh=false;*desc=rr3d_model(seat,kRr3dCostume+8*index+model,true,L,word(rider+0x60));if(!*desc)return -1;
        if(rr3d_fresh&&word(rider+0x60)==*desc)psx_mod_write_byte(rider+8,0xFF);}
    RrRr3dLook C{};rr_costume_parts(index,&C);   // its part map and colour use: the colour rows paint it as they do a Road Rash 3D look
    rr3d_is_spaz[seat]=false;rr3d_is_costume[seat]=true;rr3d_rider[seat]=rider;rr3d_worn[seat]=C;rr3d_entry[seat]=s;rr3d_half[seat]=half;
    psx_mod_counter_add(half?"rr.look.costume_half":"rr.look.costume",1);return s;
}
// dress_rider, outfit set RR_RR3D_SET: the model table entry (0 = not dressed); *set and *pal for the rest of dress_rider.
static uint32_t rr3d_dress(uint32_t rider,unsigned players,unsigned seat,int outfit,int*set,const uint16_t**pal){
    if(seat>1||!rrpc::net_rr3d()){psx_mod_counter_add("rr.look.rr3d_not_here",1);return 0;}
    const int look=rr_rr3d_index(outfit);RrRr3dLook L;
    if(look<0||!rr_rr3d_look(look,&L)){psx_mod_counter_add("rr.look.rr3d_no_disc",1);return 0;}
    const bool half=rr3d_shares(players,seat,look);
    const int s=rr3d_texture(L.tex,players,seat,half);if(s<0)return 0;
    rr3d_fresh=false;const uint32_t desc=rr3d_model(seat,look,half,L,word(rider+0x60));if(!desc)return 0;
    // Every look uses the same table entry, so +0x60 may not change: the game's LOD switch is asked
    // for the new model each time one is copied in (the rider's part list points into the old copy).
    if(rr3d_fresh&&word(rider+0x60)==desc)psx_mod_write_byte(rider+8,0xFF);
    rr3d_is_spaz[seat]=false;rr3d_is_costume[seat]=false;rr3d_rider[seat]=rider;rr3d_worn[seat]=L;rr3d_entry[seat]=s;rr3d_half[seat]=half;if(half)psx_mod_counter_add("rr.look.rr3d_half",1);if(seat)psx_mod_counter_add("rr.look.rr3d_p2",1);
    *set=s;*pal=L.pal;return desc;
}
// A player not in a look of ours (Road Rash 3D, Spaz in a two-player race): their entry is given back, and the sheet's place once the
// other player does not use it (empty again, so Spaz can).
static void rr3d_leave(unsigned seat){
    if(seat>1)return;rr3d_rider[seat]=0;rr3d_is_spaz[seat]=false;rr3d_is_costume[seat]=false;
    const uint32_t table=word(0x8005B2E4);if(!range(table,34*12))return;
    unsigned ent=19;while(ent<=25&&byte_at(table+ent*12)!=(uint8_t)(RR3D_TEXTURE_ID+seat))ent++;if(ent>25)return;
    if(!upload_ok())return;   // the sheet is emptied below
    const uint32_t e=table+ent*12;const uint8_t page=byte_at(e+8),slot=byte_at(e+1);psx_mod_write_byte(e,0xFF);
    if(page!=0x9E&&page!=0x9F)return;
    if(!rr3d_slot_ours(table,page,slot,~0u)){   // empty again: sent as a picture, since a fill (GP0 0x02) reaches only the graphics card's copy, not the one the checks above read (18 Dec: no 3D rider or Spaz came back after leaving one)
        gpu_write_gp0(0xA0000000u);gpu_write_gp0((256u+60u*(slot&3u))<<16|(page==0x9E?896u:960u));gpu_write_gp0(60u<<16|64u);for(int i=0;i<60*32;i++)gpu_write_gp0(0);}
    psx_mod_counter_add("rr.look.rr3d_leaves",1);
    if(rrpc::netplay()&&gl_renderer_cpu_auth_dual())gl_renderer_restage_vram_after_savestate();
}
