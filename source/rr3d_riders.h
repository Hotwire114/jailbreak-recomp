/* Road Rash 3D gang riders as Rider look outfits, read from the player's own
 * Road Rash 3D (USA) disc (launcher.ini [rr3d] disc) and converted in memory
 * into the layout Road Rash: Jailbreak's race loader and renderer use for its
 * own riders. Nothing from Road Rash 3D is stored in, or shipped with, this
 * project: only readers for its formats. Included once, by owner_assets.c,
 * after disc_reader.h. Independently authored; LGPL-2.1-or-later.
 *
 * What the files hold (RR3D-IMPORT.md, 16 Dec 2026):
 *  - /DATA/<GANG><letter>.MRO: a LECT block (24-byte header, 0x2018 bytes in
 *    all) holding a 256x64 4-bit sheet, then the rider's own RMD3 model.
 *  - /DATA/<GANG><letter>.PAL: 256 colours, read as 16 palettes of 16: each
 *    face picks its palette with face word B (+6), 0-15.
 *  - The models have Jailbreak's 17/17/12/4 parts per LOD, and the joint
 *    vertices Jailbreak's part table (race overlay 0x800CC790) reads give the
 *    same positions, so the game's own skeleton and animations drive them.
 *  - Their DOD3 header is shorter (no +0x28/+0x2C/+0x30 lists: the part tree
 *    starts at +0x28), and Jailbreak draws riders from an 8-bit 128x60 sheet
 *    through a 128-colour palette slot, with face word B = 0.
 * The conversion (rr3d_convert):
 *  - Sheet: each 8-bit texel is the left texel of its 4-bit pair, in the
 *    colour its face's palette gives it (u halved: 256 -> 128 texels, the
 *    texel budget of Jailbreak's own riders); v fits in 60 rows. Colours: the
 *    texels' colours merged (Ward) down to 127, index 0 kept empty. The
 *    sheets leave notches between the faces that no face covers, but a face's
 *    edge still samples them: rr3d_spread gives them their nearest texel's
 *    colour, so no see-through texel is left (owner, 18 Dec: gaps).
 *  - Model: each DOD3 rebuilt with Jailbreak's 0x34-byte header and flags;
 *    LOD 0-1 get per-vertex normals (+0x28 normals, +0x30 index per vertex,
 *    -(e1 x e2) of each face as Jailbreak's own rider normals), +0x2C none.
 *    DPD3 faces: u halved, B = 0. BBD3 kept. Ids become RR3D_MODEL_ID.
 *  - The result is one block with relocations: the race code (rr3d_race.h)
 *    copies it into mod memory and adds the base address to each listed word,
 *    as the race loader (RASHCDI 0x8005CC4C DOD3, 0x8005CD60 DPD3) turns
 *    offsets into pointers, and fills a model table slot the same way. */
#include <math.h>
#include <stdatomic.h>
#define RR3D_EXE_SHA "e3809b91721117fd5e7b160b07a4d5684b515b262225e85087ab32281933f15e"
static const char*const rr3d_files[RR_RR3D_LOOKS]={"CAFEA","CAFEB","CAFEC","DESAB","DESAC","DESAD","DEWLA","DEWLB","DEWLC","TECHA","TECHC","TECHD"};
static wchar_t rr3d_disc[1024];static int rr3d_valid=-1;   /* -1 not checked */
typedef struct {unsigned char tex[128*60];uint16_t pal[128];signed char partmap[128*60];uint16_t use[5][128];unsigned char skin[5][128];unsigned char*model;unsigned size,lod_array,lods,nrelocs;uint32_t*relocs;int state;} Rr3dSlot;   /* state: 0 not tried, 1 ready, -1 failed */
static Rr3dSlot rr3d_slots[RR_RR3D_LOOKS];
static int rr3d_open(const wchar_t*path,Disc*d,Entry*root){
 Entry e;unsigned char*b=NULL;char hash[65];int ok=0;
 if(!path||!path[0]||!open_disc(path,d,root))return 0;
 if(find_file(d,*root,"/SLUS_005.24",&e)){b=read_entry(d,e);ok=b&&e.size>=2048&&!memcmp(b,"PS-X EXE",8)&&sha256(b,e.size,hash)&&!strcmp(hash,RR3D_EXE_SHA);}
 free(b);if(!ok&&d->fp){fclose(d->fp);d->fp=NULL;}return ok;}
int rr_rr3d_check(const wchar_t*path){Disc d={0};Entry root;int ok=rr3d_open(path,&d,&root);
 if(ok){for(int i=0;i<RR_RR3D_LOOKS&&ok;i++){char n[32];Entry e;snprintf(n,sizeof n,"/DATA/%s.MRO",rr3d_files[i]);ok=find_file(&d,root,n,&e);snprintf(n,sizeof n,"/DATA/%s.PAL",rr3d_files[i]);ok=ok&&find_file(&d,root,n,&e);}}
 if(d.fp)fclose(d.fp);return ok;}
void rr_rr3d_use(const wchar_t*path){
 if(path&&!wcscmp(path,rr3d_disc)&&rr3d_valid>=0)return;
 for(int i=0;i<RR_RR3D_LOOKS;i++){free(rr3d_slots[i].model);free(rr3d_slots[i].relocs);memset(rr3d_slots+i,0,sizeof rr3d_slots[i]);}
 rr3d_disc[0]=0;if(path&&wcslen(path)<1024)wcscpy(rr3d_disc,path);rr3d_valid=rr3d_disc[0]?rr_rr3d_check(rr3d_disc):0;}
int rr_rr3d_available(void){return rr3d_valid>0;}

/* ---- Sheet ---- */
static void rr3d_tri_owner(signed char*own,const int u[3],const int v[3],int pal){
 int x0=u[0],x1=u[0],y0=v[0],y1=v[0];for(int k=1;k<3;k++){if(u[k]<x0)x0=u[k];if(u[k]>x1)x1=u[k];if(v[k]<y0)y0=v[k];if(v[k]>y1)y1=v[k];}
 long d=(long)(v[1]-v[2])*(u[0]-u[2])+(long)(u[2]-u[1])*(v[0]-v[2]);
 for(int y=y0;y<=y1&&y<64;y++)for(int x=x0;x<=x1&&x<256;x++){
  if(x<0||y<0)continue;int in=0;
  if(d){double px=x+.5,py=y+.5,a=((v[1]-v[2])*(px-u[2])+(u[2]-u[1])*(py-v[2]))/(double)d,b=((v[2]-v[0])*(px-u[2])+(u[0]-u[2])*(py-v[2]))/(double)d;in=a>=-.02&&b>=-.02&&1-a-b>=-.02;}
  if(in||(x==u[0]&&y==v[0])||(x==u[1]&&y==v[1])||(x==u[2]&&y==v[2]))if(own[y*256+x]<0)own[y*256+x]=(signed char)pal;}
}
/* The part colour map: sheet texels (128x60) of one face, marked with its part colour row. */
static void rr3d_tri_mark(signed char*map,const int u[3],const int v[3],int cat){
 int x0=u[0],x1=u[0],y0=v[0],y1=v[0];for(int k=1;k<3;k++){if(u[k]<x0)x0=u[k];if(u[k]>x1)x1=u[k];if(v[k]<y0)y0=v[k];if(v[k]>y1)y1=v[k];}
 long d=(long)(v[1]-v[2])*(u[0]-u[2])+(long)(u[2]-u[1])*(v[0]-v[2]);
 for(int y=y0;y<=y1&&y<60;y++)for(int x=x0;x<=x1&&x<128;x++){
  if(x<0||y<0)continue;int in=0;
  if(d){double px=x+.5,py=y+.5,a=((v[1]-v[2])*(px-u[2])+(u[2]-u[1])*(py-v[2]))/(double)d,b=((v[2]-v[0])*(px-u[2])+(u[0]-u[2])*(py-v[2]))/(double)d;in=a>=-.02&&b>=-.02&&1-a-b>=-.02;}
  if(in&&map[y*128+x]<0)map[y*128+x]=(signed char)cat;}
}
/* Which part colour row (0 jacket, 1 trousers, 2 gloves, 3 boots, 4 helmet) each of the 17 parts of
 * LOD 0-1 takes: the row Jailbreak's own riders (159, 150) give the same skeleton part, from where its
 * faces lie on their sheet (rider_enhancements.cpp parts::part_of; the skeleton is shared). */
static const signed char rr3d_cat[17]={1,0,0,0,4,0,0,2,0,0,2,1,1,3,1,1,3};
/* The same for the far LODs (2-3: 12 and 4 parts), whose faces use their own small pictures on the
 * right of the sheet (all 12 sheets are laid out alike): by where the texel lies. -1: not one of them. */
static int rr3d_far_cat(int x,int y){
 if(x>=40&&x<54&&y<21)return 4;                     /* helmet */
 if(x>=82&&x<90&&y>=38)return 4;                    /* its top */
 if(x>=96&&x<105&&y<23)return 1;                    /* leg */
 if(x>=105&&x<113&&y<23)return 0;                   /* upper arm */
 if(x>=113&&x<123&&y<23)return y<13?0:2;            /* lower arm, hand */
 if(x>=96&&x<113&&y>=23)return y<43?0:1;            /* torso front and back, hips */
 if(x>=113&&x<123&&y>=23)return y<50?1:3;           /* lower leg, boot */
 return -1;}
/* Texels of real skin, which the colour rows leave alone. Going by colour alone also caught pink
 * highlights, dark yellow, brown and grey-brown cloth, which then stayed as patches (owner, 18 Dec).
 * So: only where each look has bare skin. Bits: the sheet's own palettes of the jacket and glove
 * rows (2 upper arm, 5 lower arm, 3 neck, 0 chest, 1 back) with skin in them; trousers and boots
 * never; in the helmet row only the face in its opening. */
static const unsigned short rr3d_skin_pals[RR_RR3D_LOOKS]={8,8,8,0x2D,0x2F,0x2C,0x2D,8,0x2C,8,8,8};
static int rr3d_skin_colour(unsigned c){   /* warm, moderately saturated, shaded ones too (a face in shadow) */
 int r=c&31,g=c>>5&31,b=c>>10&31,v=r>g?r:g,mn=r<g?r:g;if(b>v)v=b;if(b<mn)mn=b;int ch=v-mn;if(v<5||ch<2||r<v)return 0;
 double h=60.0*(g-b)/ch,s=(double)ch/v;return h>=4&&h<=48&&s>=.15&&s<=.72;}
/* Each texel of v still -1 (map: every one without a value) takes a neighbour's value, nearest first;
 * into: only texels with into[t] set, all when NULL. */
static void rr3d_spread(signed short*v,const unsigned char*into){
 static signed short was[128*60];
 for(int go=1,pass=0;go&&pass<128;pass++){go=0;memcpy(was,v,sizeof was);
  for(int y=0;y<60;y++)for(int x=0;x<128;x++){int t=y*128+x;if(was[t]>=0||(into&&!into[t]))continue;
   static const signed char dx[8]={-1,1,0,0,-1,1,-1,1},dy[8]={0,0,-1,1,-1,-1,1,1};
   for(int k=0;k<8;k++){int a=x+dx[k],b=y+dy[k];if(a<0||b<0||a>=128||b>=60||was[b*128+a]<0)continue;v[t]=was[b*128+a];go=1;break;}}}
}
/* 127 colours at most from the texels' colours (Ward merging of RGB555 colours). */
static void rr3d_palette(const uint16_t*cols,unsigned n_texels,uint16_t*pal,unsigned char*index_of_texel){
 uint16_t uniq[256];unsigned cnt[256],n=0,map[256];double r[256],g[256],b[256],w[256];
 for(unsigned i=0;i<n_texels;i++){unsigned k=0;while(k<n&&uniq[k]!=cols[i])k++;if(k==n){if(n==256)k=255;else{uniq[n]=cols[i];cnt[n]=0;n++;}}cnt[k]++;index_of_texel[i]=(unsigned char)k;}
 for(unsigned i=0;i<n;i++){r[i]=uniq[i]&31;g[i]=uniq[i]>>5&31;b[i]=uniq[i]>>10&31;w[i]=cnt[i];map[i]=i;}
 unsigned live=n;int alive[256];for(unsigned i=0;i<n;i++)alive[i]=1;
 while(live>127){double best=-1;unsigned bi=0,bj=0;
  for(unsigned i=0;i<n;i++)if(alive[i])for(unsigned j=i+1;j<n;j++)if(alive[j]){double dr=r[i]-r[j],dg=g[i]-g[j],db=b[i]-b[j],c=w[i]*w[j]/(w[i]+w[j])*(dr*dr+dg*dg+db*db);if(best<0||c<best){best=c;bi=i;bj=j;}}
  double t=w[bi]+w[bj];r[bi]=(r[bi]*w[bi]+r[bj]*w[bj])/t;g[bi]=(g[bi]*w[bi]+g[bj]*w[bj])/t;b[bi]=(b[bi]*w[bi]+b[bj]*w[bj])/t;w[bi]=t;alive[bj]=0;live--;
  for(unsigned k=0;k<n;k++)if(map[k]==bj)map[k]=bi;}
 unsigned slot[256],next=1;memset(pal,0,128*2);
 for(unsigned i=0;i<n;i++)if(alive[i]){unsigned R=(unsigned)(r[i]+.5),G=(unsigned)(g[i]+.5),B=(unsigned)(b[i]+.5);uint16_t c=(uint16_t)(R|G<<5|B<<10);if(!c)c=0x0421;   /* 0 would be see-through */
  pal[next]=c;slot[i]=next++;}
 for(unsigned i=0;i<n_texels;i++)index_of_texel[i]=(unsigned char)slot[map[index_of_texel[i]]];
}

/* ---- Model ---- */
typedef struct {unsigned char*b;unsigned n,cap;uint32_t*rel;unsigned nr,rcap;} Rr3dOut;
static int rr3d_put(Rr3dOut*o,const void*p,unsigned n){if(o->n+n>o->cap){unsigned c=o->cap?o->cap*2:65536;while(c<o->n+n)c*=2;unsigned char*q=realloc(o->b,c);if(!q)return 0;o->b=q;o->cap=c;}if(p)memcpy(o->b+o->n,p,n);else memset(o->b+o->n,0,n);o->n+=n;return 1;}
static void rr3d_w32(Rr3dOut*o,unsigned at,uint32_t v){o->b[at]=(unsigned char)v;o->b[at+1]=(unsigned char)(v>>8);o->b[at+2]=(unsigned char)(v>>16);o->b[at+3]=(unsigned char)(v>>24);}
static int rr3d_ptr(Rr3dOut*o,unsigned at,uint32_t target){   /* a word that becomes base + target */
 if(o->nr==o->rcap){unsigned c=o->rcap?o->rcap*2:256;uint32_t*q=realloc(o->rel,c*4);if(!q)return 0;o->rel=q;o->rcap=c;}o->rel[o->nr++]=at;rr3d_w32(o,at,target);return 1;}
static int rr3d_align(Rr3dOut*o){return o->n%4?rr3d_put(o,NULL,4-o->n%4):1;}
static int rr3d_convert(const unsigned char*mro,unsigned size,const unsigned char*palfile,int look,Rr3dSlot*s){
 if(size<0x2018+16||memcmp(mro,"LECT",4)||le32(mro+4)!=0x2018||memcmp(mro+0x2018,"RMD3",4))return 0;
 const unsigned char*sheet=mro+24,*m=mro+0x2018;unsigned msize=size-0x2018,lods=m[12];if(lods<1||lods>4)return 0;
 memset(s->partmap,-1,sizeof s->partmap);memset(s->use,0,sizeof s->use);memset(s->skin,0,sizeof s->skin);
 Rr3dOut o={0};unsigned lod_dod[4],lod_dpd[4][24],lod_bbd[4],lod_parts[4];
 signed char*own=malloc(256*64);if(!own)return 0;memset(own,-1,256*64);
 unsigned p=16;int ok=1;
 for(unsigned L=0;L<lods&&ok;L++){
  if(p+0x28>msize||memcmp(m+p,"DOD3",4)){ok=0;break;}
  const unsigned char*d=m+p;unsigned dsize=le32(d+4),parts=le16(d+0x18),tree=le32(d+0x20),vl=le32(d+0x24);
  if(dsize<0x28||dsize>msize-p||parts<1||parts>24||tree<0x28||vl<tree||vl+4>dsize){ok=0;break;}
  unsigned nv=le32(d+vl);if(!nv||nv>1024||vl+4+nv*8>dsize){ok=0;break;}
  /* Faces of this LOD first (their vertices give the normals). */
  unsigned q=p+dsize;const unsigned char*dp[24];
  for(unsigned g=0;g<parts;g++){if(q+0x18>msize||memcmp(m+q,"DPD3",4)){ok=0;break;}unsigned z=le32(m+q+4),fl=le32(m+q+0x14);if(z<0x18||z>msize-q||fl+4>z||fl+4+le32(m+q+fl)*20>z||le32(m+q+0x10)+le16(m+q+0x0E)>nv){ok=0;break;}dp[g]=m+q;q+=z;}
  if(!ok)break;
  int lists=L<2;   /* Jailbreak's rider LODs 0-1 carry normals, 2-3 none */
  double(*acc)[3]=calloc(nv,sizeof*acc);if(!acc){ok=0;break;}
  for(unsigned g=0;g<parts;g++){const unsigned char*f0=dp[g]+le32(dp[g]+0x14);unsigned nf=le32(f0);
   for(unsigned k=0;k<nf;k++){const unsigned char*f=f0+4+20*k;unsigned A=le16(f+2),c=(A>>11&7)==4?4:3,idx[4];int pal=le16(f+6)&15;
    for(unsigned j=0;j<4;j++)idx[j]=le16(f+12+2*j);
    int uu[4]={f[0],f[4],f[8],f[10]},vv[4]={f[1],f[5],f[9],f[11]};
    {int a[3]={uu[0],uu[1],uu[2]},b[3]={vv[0],vv[1],vv[2]};rr3d_tri_owner(own,a,b,pal);}
    if(c==4){int a[3]={uu[0],uu[2],uu[3]},b[3]={vv[0],vv[2],vv[3]};rr3d_tri_owner(own,a,b,pal);}
    for(unsigned t=0;t<c-2;t++){unsigned i0=idx[0],i1=idx[t+1],i2=idx[t+2];if(i0>=nv||i1>=nv||i2>=nv)continue;
     const unsigned char*V=d+vl+4;double a0[3],a1[3],a2[3];for(int e=0;e<3;e++){a0[e]=(short)le16(V+8*i0+2*e);a1[e]=(short)le16(V+8*i1+2*e);a2[e]=(short)le16(V+8*i2+2*e);}
     double e1[3]={a1[0]-a0[0],a1[1]-a0[1],a1[2]-a0[2]},e2[3]={a2[0]-a0[0],a2[1]-a0[1],a2[2]-a0[2]};
     double n[3]={e2[1]*e1[2]-e2[2]*e1[1],e2[2]*e1[0]-e2[0]*e1[2],e2[0]*e1[1]-e2[1]*e1[0]};   /* -(e1 x e2) */
     for(int e=0;e<3;e++){acc[i0][e]+=n[e];acc[i1][e]+=n[e];acc[i2][e]+=n[e];}}}}
  /* DOD3 in Jailbreak's layout. */
  unsigned at=o.n;lod_dod[L]=at;lod_parts[L]=parts;unsigned tl=vl-tree;
  ok=rr3d_put(&o,d,0x20)&&rr3d_put(&o,NULL,0x14);if(!ok){free(acc);break;}
  rr3d_w32(&o,at+8,RR3D_MODEL_ID);rr3d_w32(&o,at+0x0C,L<2?0x40080600u:0x00080600u);rr3d_w32(&o,at+0x1C,RR3D_TEXTURE_ID);
  ok=rr3d_ptr(&o,at+0x20,o.n)&&rr3d_put(&o,d+tree,tl)&&rr3d_align(&o)&&rr3d_ptr(&o,at+0x24,o.n)&&rr3d_put(&o,d+vl,4+nv*8);
  if(ok&&lists){
   unsigned nl=o.n;ok=rr3d_ptr(&o,at+0x28,nl)&&rr3d_put(&o,NULL,4+nv*8);
   if(ok){rr3d_w32(&o,nl,nv);for(unsigned i=0;i<nv;i++){double*n=acc[i],len=sqrt(n[0]*n[0]+n[1]*n[1]+n[2]*n[2]);short x=0,y=-4096,z=0;
     if(len>0){x=(short)lround(n[0]/len*4096);y=(short)lround(n[1]/len*4096);z=(short)lround(n[2]/len*4096);}
     unsigned char*w=o.b+nl+4+8*i;w[0]=(unsigned char)x;w[1]=(unsigned char)((unsigned short)x>>8);w[2]=(unsigned char)y;w[3]=(unsigned char)((unsigned short)y>>8);w[4]=(unsigned char)z;w[5]=(unsigned char)((unsigned short)z>>8);}}
   unsigned il=o.n;ok=ok&&rr3d_ptr(&o,at+0x30,il)&&rr3d_put(&o,NULL,4+nv*2)&&rr3d_align(&o);
   if(ok){rr3d_w32(&o,il,nv);for(unsigned i=0;i<nv;i++){o.b[il+4+2*i]=(unsigned char)i;o.b[il+5+2*i]=(unsigned char)(i>>8);}}}
  free(acc);if(!ok)break;
  rr3d_w32(&o,at+4,o.n-at);
  /* DPD3 parts: faces with u halved and B = 0, as Jailbreak's riders store them. */
  for(unsigned g=0;g<parts&&ok;g++){unsigned z=le32(dp[g]+4),fl=le32(dp[g]+0x14),pa=o.n;lod_dpd[L][g]=pa;
   ok=rr3d_put(&o,dp[g],z)&&rr3d_align(&o);if(!ok)break;rr3d_w32(&o,pa+8,RR3D_MODEL_ID);ok=rr3d_ptr(&o,pa+0x14,pa+fl);
   unsigned nf=le32(o.b+pa+fl);for(unsigned k=0;k<nf;k++){unsigned char*f=o.b+pa+fl+4+20*k;f[0]>>=1;f[4]>>=1;f[8]>>=1;f[10]>>=1;f[6]=f[7]=0;
    if(L<2&&parts==17){int uu[4]={f[0],f[4],f[8],f[10]},vv[4]={f[1],f[5],f[9],f[11]},quad=(le16(f+2)>>11&7)==4;   /* the part colour map, from LOD 0 then 1 */
     {int a[3]={uu[0],uu[1],uu[2]},b[3]={vv[0],vv[1],vv[2]};rr3d_tri_mark(s->partmap,a,b,rr3d_cat[g]);}
     if(quad){int a[3]={uu[0],uu[2],uu[3]},b[3]={vv[0],vv[2],vv[3]};rr3d_tri_mark(s->partmap,a,b,rr3d_cat[g]);}}}}
  if(!ok)break;
  if(q+8<=msize&&!memcmp(m+q,"BBD3",4)){unsigned z=le32(m+q+4);if(z<8||z>msize-q){ok=0;break;}lod_bbd[L]=o.n;ok=rr3d_put(&o,m+q,z)&&rr3d_align(&o);if(ok&&z>=12)rr3d_w32(&o,lod_bbd[L]+8,RR3D_MODEL_ID);q+=z;}
  else lod_bbd[L]=~0u;
  p=q;}
 /* The pointer arrays the loader allocates: per LOD {DOD3, DPD3 array, BBD3}. */
 unsigned arrays[4]={0};
 for(unsigned L=0;L<lods&&ok;L++){arrays[L]=o.n;ok=rr3d_put(&o,NULL,4*lod_parts[L]);for(unsigned g=0;g<lod_parts[L]&&ok;g++)ok=rr3d_ptr(&o,arrays[L]+4*g,lod_dpd[L][g]);}
 if(ok){s->lod_array=o.n;ok=rr3d_put(&o,NULL,12*lods);
  for(unsigned L=0;L<lods&&ok;L++){unsigned e=s->lod_array+12*L;ok=rr3d_ptr(&o,e,lod_dod[L])&&rr3d_ptr(&o,e+4,arrays[L])&&(lod_bbd[L]==~0u||rr3d_ptr(&o,e+8,lod_bbd[L]));}}
 /* The sheet: 8-bit 128x60, the left texel of each 4-bit pair (or the right one where only it is drawn). */
 if(ok){uint16_t pal16[256];for(int i=0;i<256;i++)pal16[i]=(uint16_t)le16(palfile+2*i);
  static uint16_t cols[128*60];static unsigned char ix[128*60];unsigned at[128*60],n=0;
  memset(s->tex,0,sizeof s->tex);
  for(int y=0;y<60;y++)for(int x=0;x<128;x++){int u=2*x,o2=own[y*256+u];if(o2<0){u++;o2=own[y*256+u];}if(o2<0)continue;
   unsigned byte=sheet[y*128+u/2],nib=u&1?byte>>4:byte&15;uint16_t c=pal16[o2*16+nib]&0x7fff;cols[n]=c;at[n++]=(unsigned)(y*128+x);}
  rr3d_palette(cols,n,s->pal,ix);for(unsigned i=0;i<n;i++)s->tex[at[i]]=ix[i];
  static signed short near_[128*60];static unsigned char blank[128*60];static unsigned skin[5][128];memset(skin,0,sizeof skin);
  memset(blank,1,sizeof blank);for(unsigned i=0;i<n;i++)blank[at[i]]=0;
  for(unsigned t=0;t<128*60;t++)if(s->partmap[t]<0&&!blank[t])s->partmap[t]=(signed char)rr3d_far_cat((int)t%128,(int)t/128);
  /* Bare arms (faces of the jacket and glove rows that are mostly skin) belong to no row: part 5. They share
   * their browns with leather vests, so a row's colour streaked them (Dewleys, owner's look check 18 Dec). */
  static unsigned char flesh[128*60],drawn[128*60];static signed char arm[128*60];memset(flesh,0,sizeof flesh);memset(drawn,0,sizeof drawn);memset(arm,-1,sizeof arm);
  for(unsigned i=0;i<n;i++){unsigned t=at[i];int o2=own[(t/128)*256+2*(t%128)];if(o2<0)o2=own[(t/128)*256+2*(t%128)+1];drawn[t]=1;
   flesh[t]=look>=0&&look<RR_RR3D_LOOKS&&((rr3d_skin_pals[look]&~8u)>>(o2==12?2:o2==13?5:o2)&1)&&rr3d_skin_colour(cols[i]);}
  for(unsigned L=0;L<lods&&L<2;L++)if(lod_parts[L]==17)for(unsigned g=0;g<17;g++){if(rr3d_cat[g]!=0&&rr3d_cat[g]!=2)continue;
   unsigned pa=lod_dpd[L][g],fl=le32(o.b+pa+0x14),nf=le32(o.b+fl);
   for(unsigned k=0;k<nf;k++){const unsigned char*f=o.b+fl+4+20*k;int uu[4]={f[0],f[4],f[8],f[10]},vv[4]={f[1],f[5],f[9],f[11]},quad=(le16(f+2)>>11&7)==4;
    static signed char face[128*60];memset(face,-1,sizeof face);
    {int a[3]={uu[0],uu[1],uu[2]},b[3]={vv[0],vv[1],vv[2]};rr3d_tri_mark(face,a,b,1);}
    if(quad){int a[3]={uu[0],uu[2],uu[3]},b[3]={vv[0],vv[2],vv[3]};rr3d_tri_mark(face,a,b,1);}
    unsigned all=0,skinny=0;for(unsigned t=0;t<128*60;t++)if(face[t]>0&&drawn[t]){all++;skinny+=flesh[t];}
    if(all&&skinny*2>all)for(unsigned t=0;t<128*60;t++)if(face[t]>0)arm[t]=5;}}
  static unsigned on_arm[128],anywhere[128];memset(on_arm,0,sizeof on_arm);memset(anywhere,0,sizeof anywhere);
  for(unsigned i=0;i<n;i++){unsigned t=at[i],e=s->tex[t]&127;anywhere[e]++;if(arm[t]==5){on_arm[e]++;s->partmap[t]=5;}}
  for(unsigned i=0;i<n;i++){unsigned t=at[i];int x=(int)t%128,y=(int)t/128,c=s->partmap[t],o2=own[y*256+2*x];if(o2<0)o2=own[y*256+2*x+1];   /* each part's colours, by texel count, and which of them are skin */
   unsigned e=s->tex[t]&127;if(c<0||c>4||!e)continue;if(s->use[c][e]<0xFFFF)s->use[c][e]++;
   int bare=c==4?o2==4&&x>=64&&x<80&&y>=36:(c==0||c==2)&&look>=0&&look<RR_RR3D_LOOKS&&(rr3d_skin_pals[look]>>(o2==12?2:o2==13?5:o2)&1);   /* 12, 13: the far LODs' arms */
   if(bare&&rr3d_skin_colour(cols[i]))skin[c][e]++;}
  for(int c=0;c<5;c++)for(int e=0;e<128;e++)s->skin[c][e]=(unsigned char)((skin[c][e]*2>s->use[c][e]?1:0)|(on_arm[e]*8>anywhere[e]?2:0));   /* 2: worn by a bare arm too, so a scheme's tint leaves it */
  for(unsigned t=0;t<128*60;t++)near_[t]=blank[t]?-1:s->tex[t];
  rr3d_spread(near_,NULL);for(unsigned t=0;t<128*60;t++)s->tex[t]=(unsigned char)near_[t];
  for(unsigned t=0;t<128*60;t++)near_[t]=s->partmap[t];
  rr3d_spread(near_,blank);for(unsigned t=0;t<128*60;t++)s->partmap[t]=(signed char)near_[t];}
 free(own);
 if(!ok){free(o.b);free(o.rel);return 0;}
 s->model=o.b;s->size=o.n;s->relocs=o.rel;s->nrelocs=o.nr;s->lods=lods;return 1;
}
/* The converted model's most detailed LOD for the look previews (rider_model.h rm_render); the
 * block's pointers are still offsets into it. */
static int rr3d_rm_model(const RrRr3dLook*L,RmModel*m){
 const unsigned char*b=L->model;unsigned n=L->size;memset(m,0,sizeof*m);if(L->lod_array+12>n)return 0;
 unsigned dod=le32(b+L->lod_array),arr=le32(b+L->lod_array+4);if(dod+0x34>n)return 0;
 unsigned np=le16(b+dod+0x18),vl=le32(b+dod+0x24),nl=le32(b+dod+0x28),il=le32(b+dod+0x30);
 if(np<1||np>RM_PARTS||vl+4>n||arr+4*np>n)return 0;m->nv=le32(b+vl);if(m->nv>1024||vl+4+m->nv*8>n)return 0;m->verts=b+vl+4;m->np=np;
 if(nl&&nl+4<=n){m->nn=le32(b+nl);if(m->nn<=1024&&nl+4+m->nn*8<=n)m->normals=b+nl+4;else m->nn=0;}
 if(il&&il+4<=n){m->nvn=le32(b+il);if(m->nvn==m->nv&&il+4+m->nvn*2<=n)m->vnorm=b+il+4;else m->nvn=0;}
 for(unsigned g=0;g<np;g++){unsigned q=le32(b+arr+4*g);if(q+0x18>n)return 0;unsigned fl=le32(b+q+0x14);if(fl+4>n)return 0;unsigned nf=le32(b+fl);if(nf>512||fl+4+nf*20>n)return 0;
  m->part[g].count=le16(b+q+0x0E);m->part[g].first=le32(b+q+0x10);m->part[g].nf=nf;m->part[g].faces=b+fl+4;if(m->part[g].first+m->part[g].count>m->nv)return 0;}
 return 1;}
static atomic_flag rr3d_lock=ATOMIC_FLAG_INIT;   /* the launcher / PC menu previews and the race convert from different threads */
int rr_rr3d_look(int look,RrRr3dLook*out){
 if(look<0||look>=RR_RR3D_LOOKS||!rr_rr3d_available())return 0;Rr3dSlot*s=rr3d_slots+look;
 while(atomic_flag_test_and_set(&rr3d_lock)){}
 if(!s->state){s->state=-1;Disc d={0};Entry root,e;
  if(rr3d_open(rr3d_disc,&d,&root)){char n[32];unsigned char*mro=NULL,*pal=NULL;unsigned ms=0;
   snprintf(n,sizeof n,"/DATA/%s.MRO",rr3d_files[look]);if(find_file(&d,root,n,&e)&&e.size<=256*1024){mro=read_entry(&d,e);ms=e.size;}
   snprintf(n,sizeof n,"/DATA/%s.PAL",rr3d_files[look]);if(find_file(&d,root,n,&e)&&e.size==512)pal=read_entry(&d,e);
   if(mro&&pal&&rr3d_convert(mro,ms,pal,look,s))s->state=1;free(mro);free(pal);}
  if(d.fp)fclose(d.fp);}
 atomic_flag_clear(&rr3d_lock);
 if(s->state!=1)return 0;
 if(out){out->partmap=s->partmap;out->use=(const uint16_t(*)[128])s->use;out->skin=(const unsigned char(*)[128])s->skin;out->tex=s->tex;out->pal=s->pal;out->model=s->model;out->size=s->size;out->relocs=s->relocs;out->nrelocs=s->nrelocs;out->lod_array=s->lod_array;out->lods=s->lods;}
 return 1;
}
/* Online (netplay_session.cpp): 16 hex digits over every converted rider that
 * reaches the game (sheet, colours, model), so two PCs show these riders only
 * when theirs are byte for byte the same; "" without the disc. The first call
 * converts all 12. */
const char*rr_rr3d_signature(void){
 static char sig[17];static wchar_t of[1024];
 if(!rr_rr3d_available())return "";if(sig[0]&&!wcscmp(of,rr3d_disc))return sig;
 sig[0]=0;size_t n=0;unsigned char*all=NULL;
 for(int i=0;i<RR_RR3D_LOOKS;i++){RrRr3dLook L;if(!rr_rr3d_look(i,&L)){free(all);return "";}
  unsigned head[4]={L.size,L.nrelocs,L.lod_array,L.lods};size_t add=sizeof head+128*60+256+L.size+(size_t)L.nrelocs*4;
  unsigned char*more=realloc(all,n+add);if(!more){free(all);return "";}all=more;
  memcpy(all+n,head,sizeof head);n+=sizeof head;memcpy(all+n,L.tex,128*60);n+=128*60;memcpy(all+n,L.pal,256);n+=256;
  memcpy(all+n,L.model,L.size);n+=L.size;memcpy(all+n,L.relocs,(size_t)L.nrelocs*4);n+=(size_t)L.nrelocs*4;}
 char hash[65];if(sha256(all,(unsigned)n,hash)){memcpy(sig,hash,16);sig[16]=0;wcscpy(of,rr3d_disc);}
 free(all);return sig;}
