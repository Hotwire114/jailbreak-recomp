// HDR (30 Dec 2026, owner: "Can you add HDR as an option for this?"). OpenGL has no dependable way to an HDR screen on
// Windows, so with [display] hdr on and the window on a screen that is showing HDR, the finished frame leaves through a
// DXGI swap chain on the same window instead of the driver's own swap. The renderer (gpu_presentation.py hdr_output)
// draws the frame into a 16-bit float picture in place of the window's, and converts it into a texture both sides see
// (WGL_NV_DX_interop2: NVIDIA, AMD and Intel drivers have it). The values shown are linear, 1.0 = 80 nits (scRGB).
// A window that has shown a DXGI picture can't go back to the driver's swap, so once open this stays open for the run;
// with HDR switched off again, in the menu or in Windows, it shows the ordinary picture.
#include <SDL3/SDL.h>
#include "hdr_screen.h"
#ifdef _WIN32
#include <d3d11_4.h>
#include <dxgi1_6.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
extern "C" void psx_mod_counter_add(const char*,uint64_t);
namespace {
std::atomic<bool> live{false};                   // frames go out here: the screen is watched even with the setting off
std::atomic<int> want{0},screen{-1};             // the setting; the screen the window is on (hdr_screen.h), -1 not asked yet
std::atomic<float> white{80.f},peak{0.f};        // of that screen, in nits
std::atomic<void*> hwnd{nullptr};std::atomic<uint64_t> asked{0};
bool failed=false;
// RR_HDR_TEST=peak,white (tests only): the screen counts as an HDR one with these values, whatever it is.
bool test_screen(float&p,float&w){static float tp=0,tw=0;static const bool on=[]{const char*s=std::getenv("RR_HDR_TEST");return s&&std::sscanf(s,"%f,%f",&tp,&tw)==2;}();p=tp;w=tw;return on;}
// The screen is looked at every two seconds, on a thread of its own: it changes under a running game (another screen, HDR
// switched in Windows, its brightness slider), and asking takes a millisecond or more.
DWORD WINAPI watch(void*){
    IDXGIFactory1*f=nullptr;HMONITOR seen=nullptr;float top=0;auto*make=(HRESULT(WINAPI*)(REFIID,void**))nullptr;
    if(HMODULE m=LoadLibraryExW(L"dxgi.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32))make=(HRESULT(WINAPI*)(REFIID,void**))(void*)GetProcAddress(m,"CreateDXGIFactory1");
    for(;;Sleep(screen.load()<0?50:2000)){
        HWND h=(HWND)hwnd.load();if(!h||(!want.load()&&!live.load()&&GetTickCount64()-asked.load()>5000))continue;
        float p=0,w=0;if(test_screen(p,w)){peak=p;white=w;screen=RR_HDR_ON;continue;}
        const RrHdrScreen s=rr_hdr_screen_of(h);const HMONITOR m=MonitorFromWindow(h,MONITOR_DEFAULTTONEAREST);
        if(s.state==RR_HDR_ON&&make&&(!f||!f->IsCurrent()||m!=seen)){
            if(f){f->Release();f=nullptr;}top=0;seen=m;
            if(SUCCEEDED(make(__uuidof(IDXGIFactory1),(void**)&f))){IDXGIAdapter1*a;IDXGIOutput*o;
                for(UINT i=0;f->EnumAdapters1(i,&a)==S_OK;i++){for(UINT j=0;a->EnumOutputs(j,&o)==S_OK;j++){IDXGIOutput6*o6=nullptr;DXGI_OUTPUT_DESC1 d;
                        if(SUCCEEDED(o->QueryInterface(__uuidof(IDXGIOutput6),(void**)&o6))){if(SUCCEEDED(o6->GetDesc1(&d))&&d.Monitor==m)top=d.MaxLuminance;o6->Release();}o->Release();}a->Release();}
            }else f=nullptr;
        }
        white=s.white;peak=top;screen=s.state;
    }
}
// Ordinary white is as bright as Windows shows other programs' (its SDR brightness slider); the room above it is what the screen has left.
float top_nits(){const float t=peak.load();return t>=200&&t<=10000?t:600;}   // not told: a common HDR screen
float white_nits(){return std::clamp(white.load(),80.f,std::min(top_nits(),480.f));}
void start_watch(SDL_Window*w){
    if(!hwnd.load()&&w)hwnd=SDL_GetPointerProperty(SDL_GetWindowProperties(w),SDL_PROP_WINDOW_WIN32_HWND_POINTER,nullptr);
    static std::atomic<bool> started{false};if(!started.exchange(true))if(HANDLE t=CreateThread(nullptr,0,watch,nullptr,0,nullptr))CloseHandle(t);
}
// The DXGI side; the drawing thread's alone.
using Open=HANDLE(WINAPI*)(void*);using Close=BOOL(WINAPI*)(HANDLE);using Register=HANDLE(WINAPI*)(HANDLE,void*,unsigned,unsigned,unsigned);
using Unregister=BOOL(WINAPI*)(HANDLE,HANDLE);using Lock=BOOL(WINAPI*)(HANDLE,int,HANDLE*);
using GenTextures=void(APIENTRY*)(int,unsigned*);using DeleteTextures=void(APIENTRY*)(int,const unsigned*);using GetBytes=void(APIENTRY*)(unsigned,unsigned char*);
Open gl_open;Close gl_close;Register gl_register;Unregister gl_unregister;Lock gl_lock,gl_unlock;GenTextures gen_textures;DeleteTextures delete_textures;
ID3D11Device*dev;ID3D11DeviceContext*ctx;IDXGISwapChain3*chain;ID3D11Texture2D*picture;HANDLE link,shared;unsigned name;int width,height;bool tearing,locked;
constexpr UINT BUFFERS=3;
template<class T>void drop(T*&p){if(p){p->Release();p=nullptr;}}
UINT chain_flags(){return tearing?(UINT)DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING:0u;}
void drop_picture(){
    if(shared){if(locked)gl_unlock(link,1,&shared);gl_unregister(link,shared);shared=nullptr;}locked=false;
    if(name){delete_textures(1,&name);name=0;}drop(picture);width=height=0;
}
void drop_all(){drop_picture();if(link){gl_close(link);link=nullptr;}drop(chain);if(ctx){ctx->ClearState();ctx->Flush();}drop(ctx);drop(dev);}
bool make_picture(int w,int h){
    drop_picture();D3D11_TEXTURE2D_DESC d{};d.Width=(UINT)w;d.Height=(UINT)h;d.MipLevels=d.ArraySize=1;d.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;d.SampleDesc.Count=1;
    d.Usage=D3D11_USAGE_DEFAULT;d.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;d.MiscFlags=D3D11_RESOURCE_MISC_SHARED;
    if(FAILED(dev->CreateTexture2D(&d,nullptr,&picture)))return false;
    gen_textures(1,&name);shared=gl_register(link,picture,name,0x0DE1/*GL_TEXTURE_2D*/,2/*WGL_ACCESS_WRITE_DISCARD_NV*/);
    if(!shared){drop_picture();return false;}
    width=w;height=h;return true;
}
bool open_on(IDXGIFactory2*f,IDXGIAdapter1*a,HWND h,int w,int hh,HRESULT(WINAPI*make)(IDXGIAdapter*,D3D_DRIVER_TYPE,HMODULE,UINT,const D3D_FEATURE_LEVEL*,UINT,UINT,ID3D11Device**,D3D_FEATURE_LEVEL*,ID3D11DeviceContext**)){
    const D3D_FEATURE_LEVEL levels[]={D3D_FEATURE_LEVEL_11_0};
    if(FAILED(make(a,D3D_DRIVER_TYPE_UNKNOWN,nullptr,0,levels,1,D3D11_SDK_VERSION,&dev,nullptr,&ctx)))return false;
    link=gl_open(dev);if(!link||!make_picture(w,hh)){drop_all();return false;}
    DXGI_SWAP_CHAIN_DESC1 d{};d.Width=(UINT)w;d.Height=(UINT)hh;d.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;d.SampleDesc.Count=1;d.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;d.BufferCount=BUFFERS;
    d.Scaling=DXGI_SCALING_STRETCH;d.SwapEffect=DXGI_SWAP_EFFECT_FLIP_DISCARD;d.AlphaMode=DXGI_ALPHA_MODE_IGNORE;d.Flags=chain_flags();
    IDXGISwapChain1*one=nullptr;UINT ok=0;
    if(FAILED(f->CreateSwapChainForHwnd(dev,h,&d,nullptr,nullptr,&one))){drop_all();return false;}
    f->MakeWindowAssociation(h,DXGI_MWA_NO_WINDOW_CHANGES|DXGI_MWA_NO_ALT_ENTER);
    const bool three=SUCCEEDED(one->QueryInterface(__uuidof(IDXGISwapChain3),(void**)&chain));one->Release();
    if(!three||FAILED(chain->CheckColorSpaceSupport(DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709,&ok))||!(ok&DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT)
        ||FAILED(chain->SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709))){drop_all();return false;}
    IDXGIDevice1*d1=nullptr;if(SUCCEEDED(dev->QueryInterface(__uuidof(IDXGIDevice1),(void**)&d1))){d1->SetMaximumFrameLatency(2);d1->Release();}
    return true;
}
bool open(HWND h,int w,int hh){
    auto gl=[](const char*n){return (void*)SDL_GL_GetProcAddress(n);};
    gl_open=(Open)gl("wglDXOpenDeviceNV");gl_close=(Close)gl("wglDXCloseDeviceNV");gl_register=(Register)gl("wglDXRegisterObjectNV");gl_unregister=(Unregister)gl("wglDXUnregisterObjectNV");
    gl_lock=(Lock)gl("wglDXLockObjectsNV");gl_unlock=(Lock)gl("wglDXUnlockObjectsNV");gen_textures=(GenTextures)gl("glGenTextures");delete_textures=(DeleteTextures)gl("glDeleteTextures");
    if(!gl_open||!gl_close||!gl_register||!gl_unregister||!gl_lock||!gl_unlock||!gen_textures||!delete_textures){std::printf("rr-hdr: the graphics driver has no WGL_NV_DX_interop2\n");return false;}
    HMODULE dx=LoadLibraryExW(L"dxgi.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32),d11=LoadLibraryExW(L"d3d11.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);if(!dx||!d11)return false;
    auto*factory=(HRESULT(WINAPI*)(UINT,REFIID,void**))(void*)GetProcAddress(dx,"CreateDXGIFactory2");auto*device=(PFN_D3D11_CREATE_DEVICE)(void*)GetProcAddress(d11,"D3D11CreateDevice");
    IDXGIFactory2*f=nullptr;if(!factory||!device||FAILED(factory(0,__uuidof(IDXGIFactory2),(void**)&f)))return false;
    IDXGIFactory5*f5=nullptr;BOOL t=FALSE;if(SUCCEEDED(f->QueryInterface(__uuidof(IDXGIFactory5),(void**)&f5))){if(FAILED(f5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING,&t,sizeof t)))t=FALSE;f5->Release();}tearing=t!=FALSE;
    // The graphics card the game draws on first (its LUID, GL_EXT_memory_object_win32), then any other that can share with it.
    unsigned char luid[8]={0};if(auto*bytes=(GetBytes)gl("glGetUnsignedBytevEXT"))bytes(0x9599/*GL_DEVICE_LUID_EXT*/,luid);
    std::vector<IDXGIAdapter1*>cards;IDXGIAdapter1*a;
    for(UINT i=0;f->EnumAdapters1(i,&a)==S_OK;i++){DXGI_ADAPTER_DESC1 d;if(FAILED(a->GetDesc1(&d))||(d.Flags&DXGI_ADAPTER_FLAG_SOFTWARE)){a->Release();continue;}
        if(!std::memcmp(&d.AdapterLuid,luid,8))cards.insert(cards.begin(),a);else cards.push_back(a);}
    bool ok=false;for(auto*c:cards){if(!ok&&open_on(f,c,h,w,hh,device)){ok=true;DXGI_ADAPTER_DESC1 d;c->GetDesc1(&d);std::printf("rr-hdr: on, %ls, %dx%d, screen white %.0f, brightest %.0f\n",d.Description,w,hh,(double)white.load(),(double)peak.load());}c->Release();}
    f->Release();if(!ok)std::printf("rr-hdr: no graphics card can show it\n");std::fflush(stdout);return ok;
}
// RR_HDR_DUMP=file (tests only): the picture as it is shown, once a second: two ints (width, height), then half floats RGBA.
void dump(){
    static const char*path=std::getenv("RR_HDR_DUMP");static uint64_t last=0;if(!path||GetTickCount64()-last<1000)return;last=GetTickCount64();
    D3D11_TEXTURE2D_DESC d;picture->GetDesc(&d);d.Usage=D3D11_USAGE_STAGING;d.BindFlags=0;d.MiscFlags=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;ID3D11Texture2D*s=nullptr;if(FAILED(dev->CreateTexture2D(&d,nullptr,&s)))return;
    ctx->CopyResource(s,picture);D3D11_MAPPED_SUBRESOURCE m;
    if(SUCCEEDED(ctx->Map(s,0,D3D11_MAP_READ,0,&m))){char tmp[600];std::snprintf(tmp,sizeof tmp,"%s.tmp",path);
        if(FILE*f=std::fopen(tmp,"wb")){int n[2]={(int)d.Width,(int)d.Height};std::fwrite(n,4,2,f);for(UINT y=0;y<d.Height;y++)std::fwrite((char*)m.pData+(size_t)y*m.RowPitch,8,d.Width,f);std::fclose(f);std::remove(path);std::rename(tmp,path);}
        ctx->Unmap(s,0);}
    s->Release();
}
}
extern "C" {
void rr_hdr_set(int mode){want=mode;}
// The screen, for the menus: hdr_screen.h's states (an answer takes a moment the first time: "on" until then).
int rr_hdr_screen(void){asked=GetTickCount64();int n=0;auto**w=SDL_GetWindows(&n);start_watch(n==1?w[0]:nullptr);SDL_free(w);
    const int s=screen.load();return failed?RR_HDR_FAILED:s<0?RR_HDR_ON:s==RR_HDR_ON&&top_nits()<white_nits()*1.25f?RR_HDR_TIGHT:s;}
// After every shown frame, with the drawing context current: 1 when frames go out here.
int rr_hdr_open(SDL_Window*w){
    // once: this window has shown a DXGI picture and can show no other, so it is opened again whatever the setting and the screen say.
    static bool once=false;static uint64_t again=0;
    if(chain){if(dev->GetDeviceRemovedReason()==S_OK)return 1;std::printf("rr-hdr: the graphics device was lost\n");std::fflush(stdout);drop_all();}
    if(once){if(GetTickCount64()<again)return 0;}else{if(!want.load(std::memory_order_relaxed)||failed)return 0;start_watch(w);if(screen.load()!=RR_HDR_ON)return 0;}
    int ww=0,wh=0;if(!SDL_GetWindowSizeInPixels(w,&ww,&wh)||ww<1||wh<1)return 0;
    if(!open((HWND)hwnd.load(),ww,wh)){again=GetTickCount64()+1000;if(once)return 0;failed=true;psx_mod_counter_add("rr.hdr.failed",1);return 0;}
    once=true;live=true;psx_mod_counter_add("rr.hdr.opened",1);return 1;
}
// v: showing HDR (else the ordinary picture), ordinary white in scRGB, how far above it the screen goes, and how much of that the brightest parts of a race get.
void rr_hdr_levels(float*v){
    const int m=want.load(std::memory_order_relaxed);v[0]=screen.load()==RR_HDR_ON?1.f:0.f;v[1]=v[2]=1.f;v[3]=0;if(v[0]==0)return;
    const float w=white_nits();v[1]=w/80;v[2]=std::clamp(top_nits()/w,1.f,8.f);v[3]=m==2?v[2]-1:m==1?(v[2]-1)*.5f:0;
}
unsigned rr_hdr_lock(int w,int h){
    if(!chain||w<1||h<1)return 0;
    if(w!=width||h!=height){drop_picture();ctx->ClearState();ctx->Flush();if(FAILED(chain->ResizeBuffers(BUFFERS,(UINT)w,(UINT)h,DXGI_FORMAT_UNKNOWN,chain_flags()))||!make_picture(w,h))return 0;psx_mod_counter_add("rr.hdr.resized",1);}
    if(!gl_lock(link,1,&shared))return 0;
    locked=true;return name;
}
int rr_hdr_show(int interval){
    if(!locked||!gl_unlock(link,1,&shared))return 0;
    locked=false;ID3D11Texture2D*back=nullptr;if(FAILED(chain->GetBuffer(0,__uuidof(ID3D11Texture2D),(void**)&back)))return 0;
    ctx->CopyResource(back,picture);back->Release();dump();
    return SUCCEEDED(chain->Present(interval?1u:0u,!interval&&tearing?(UINT)DXGI_PRESENT_ALLOW_TEARING:0u));
}
void rr_hdr_close(void){drop_all();}   // before the drawing context goes
}
#else
extern "C" {
void rr_hdr_set(int){}
int rr_hdr_screen(void){return RR_HDR_NONE;}
int rr_hdr_open(SDL_Window*){return 0;}
void rr_hdr_levels(float*v){v[0]=v[3]=0;v[1]=v[2]=1;}
unsigned rr_hdr_lock(int,int){return 0;}
int rr_hdr_show(int){return 0;}
void rr_hdr_close(void){}
}
#endif
