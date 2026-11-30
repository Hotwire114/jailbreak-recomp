/* HD lettering and panels for host-drawn overlays (stall_hunter.cpp, solo_modes.cpp): the
 * Roboto Flex outlines of hd_font_data.h filled with even-odd spans at four sub-rows a pixel,
 * the same drawing showroom.cpp uses. Images are opaque ARGB, shown by gl_draw_osd_image.
 * LGPL-2.1-or-later. Original author code. */
#ifndef RR_HD_DRAW_H
#define RR_HD_DRAW_H
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>
#include "hd_font_data.h"
namespace rr_hd_draw {
struct Image{int w=0,h=0;std::vector<uint32_t>px;void clear(int nw,int nh,uint32_t c){w=nw;h=nh;px.assign((size_t)w*h,c);}};
enum{REGULAR=0,BOLD=1,BLACK=2};
static inline double cap_units(int style){static double cache[RR_HD_STYLES];if(cache[style])return cache[style];
    const int16_t*d=rr_hd_data+rr_hd_index[style]['H'-RR_HD_FIRST];int nc=*d++,top=0;for(int c=0;c<nc;c++){int np=*d++;for(int i=0;i<np;i++,d+=2)top=std::min<int>(top,d[1]);}
    return cache[style]=top<0?-top:700;}
static inline double text_width(int style,const char*s,double cap){double sc=cap/cap_units(style),w=0;for(;*s;s++){int c=(unsigned char)*s;if(c>=32&&c<=RR_HD_LAST)w+=rr_hd_advance[style][c-32]*sc;}return w;}
static inline uint32_t mix(uint32_t d,uint32_t s,unsigned a){if(a>=255)return 0xff000000u|(s&0xffffff);uint32_t o=0xff000000u;for(int k=0;k<24;k+=8){unsigned x=(d>>k&255)*(255-a)+(s>>k&255)*a;o|=((x+127)/255)<<k;}return o;}
// One line, cap top at y.
static inline void text(Image&im,int style,const char*s,double x,double top,double cap,uint32_t rgb){
    struct Edge{float x0,y0,x1,y1;};std::vector<Edge>e;double sc=cap/cap_units(style),pen=x,base=top+cap,ylo=1e9,yhi=-1e9,xlo=1e9,xhi=-1e9;
    for(;*s;s++){int c=(unsigned char)*s;
        if(c>=RR_HD_FIRST&&c<=RR_HD_LAST){const int16_t*d=rr_hd_data+rr_hd_index[style][c-RR_HD_FIRST];int nc=*d++;
            for(int k=0;k<nc;k++){int np=*d++;for(int j=0;j<np;j++){const int16_t*a=d+j*2,*b=j+1<np?a+2:d;
                Edge q{(float)(pen+a[0]*sc),(float)(base+a[1]*sc),(float)(pen+b[0]*sc),(float)(base+b[1]*sc)};e.push_back(q);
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
                if(ia==ib){cov[ia]+=.25f*(b-a);continue;}cov[ia]+=.25f*(ia+1-a);for(int q=ia+1;q<ib;q++)cov[q]+=.25f;if(ib<X1-X0)cov[ib]+=.25f*(b-ib);}}
        uint32_t*out=im.px.data()+(size_t)y*im.w+X0;for(int i=0;i<X1-X0;i++){float v=cov[i];if(v<=0)continue;out[i]=mix(out[i],rgb,v>=1?255:(unsigned)(v*255+.5f));}}
}
static inline void fill(Image&im,int x0,int y0,int x1,int y1,uint32_t c){
    x0=std::max(0,x0);y0=std::max(0,y0);x1=std::min(im.w,x1);y1=std::min(im.h,y1);
    for(int y=y0;y<y1;y++)for(int x=x0;x<x1;x++)im.px[(size_t)y*im.w+x]=c;
}
static inline void gradient(Image&im,int x0,int y0,int x1,int y1,uint32_t top,uint32_t bottom){
    x0=std::max(0,x0);y0=std::max(0,y0);x1=std::min(im.w,x1);y1=std::min(im.h,y1);
    for(int y=y0;y<y1;y++){unsigned t=(unsigned)((y-y0)*255/std::max(1,y1-y0-1));uint32_t c=mix(top,bottom,t);for(int x=x0;x<x1;x++)im.px[(size_t)y*im.w+x]=c;}
}
}
#endif
