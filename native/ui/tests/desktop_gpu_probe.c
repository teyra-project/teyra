// Exercise the exact SDL3 service ABI on an actual renderer, including
// premultiplied alpha, clip restoration, capture, reset and CPU fallback.
// Link with SDL3 and the desktop UI library. Pass a frame count to benchmark.
// Example on a machine with SDL3 development headers and the Teyra UI library
// cc desktop_gpu_probe.c -I/path/include -L/path/lib -lSDL3 -lteyra_ui_native -o probe
// TEYRA_UI_GPU=trace ./probe
// TEYRA_UI_GPU=trace ./probe 120
// TEYRA_UI_GPU=off ./probe 120
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <stdint.h>
#ifdef _WIN32
#include <windows.h>
#endif
typedef struct {
    int32_t kind, code;
    uint64_t key;
    double x, y, width, height, scale, seconds;
} Event;
extern int vr_ui_run(int(*)(void*,const Event*),void*,const char*,size_t,int,int,int64_t(*)(void*));
extern int vr_ui_clear(uint32_t);
extern int vr_ui_rect(double,double,double,double,double,uint32_t);
extern int vr_ui_line(double,double,double,double,double,uint32_t);
extern int vr_ui_linear_gradient(double,double,double,double,double,const double*,const double*,uint64_t,
    double,double,double,double);
extern int vr_ui_clip_push(double,double,double,double);
extern int vr_ui_clip_pop(void);
extern int vr_ui_text(const char*,size_t,double,double,double,double,uint32_t);
extern double vr_ui_measure_text(const char*,size_t,double,double,uint32_t);
extern uint64_t ui_image_create(const uint8_t*,uint64_t,uint64_t,uint64_t);
extern int ui_image_release(uint64_t);
extern int ui_image_draw(uint64_t,double,double,double,double);
extern uint64_t ui_transition_capture_begin(double,double,double,double);
extern int ui_transition_capture_end(uint64_t);
extern int ui_transition_snapshot_release(uint64_t);
extern int ui_transition_draw(uint64_t,int,uint64_t,int,double,double,double,double,
    double,double,double,double,double,double,double);
extern int ui_backdrop_blur(double,double,double,double,double);

static int frames, target, failed;
static uint64_t image, snapshot;
static double wall;
static double cpu;
static double process_seconds(void) {
#ifdef _WIN32
    // The Windows CRT clock measures elapsed time, including waits for VSYNC.
    FILETIME created, exited, kernel, user;
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) return -1;
    ULARGE_INTEGER k, u;
    k.LowPart = kernel.dwLowDateTime;
    k.HighPart = kernel.dwHighDateTime;
    u.LowPart = user.dwLowDateTime;
    u.HighPart = user.dwHighDateTime;
    return (double)(k.QuadPart + u.QuadPart) * 1e-7;
#else
    return (double)clock() / CLOCKS_PER_SEC;
#endif
}
#define CHECK(expr) do { if (!(expr)) { fprintf(stderr,"failed %s:%d %s (%s)\n",__FILE__,__LINE__,#expr,SDL_GetError()); failed=1; return -1; } } while(0)

static int pixel(SDL_Surface *s, double scale, int x, int y, int r, int g, int b) {
    Uint8 actual[4]={0};
    if (!SDL_ReadSurfacePixel(s,(int)(x*scale),(int)(y*scale),actual,actual+1,actual+2,actual+3)) return 0;
    if (abs(actual[0]-r)<=3 && abs(actual[1]-g)<=3 && abs(actual[2]-b)<=3) return 1;
    fprintf(stderr,"pixel %d,%d expected %d %d %d got %u %u %u\n",x,y,r,g,b,actual[0],actual[1],actual[2]);
    return 0;
}

#include "desktop_blur_check.h"

static int draw(void *ctx,const Event *e) {
    (void)ctx;
    if(e->kind!=1) return 0;
    if(frames==0) {
        const uint8_t rgba[]={128,0,0,128};
        image=ui_image_create(rgba,4,1,1);
        CHECK(image);
        snapshot=ui_transition_capture_begin(12,12,30,30);
        CHECK(snapshot);
        CHECK(vr_ui_rect(12,12,30,30,0,0xff00ff00));
        CHECK(ui_transition_capture_end(snapshot));
    }
    if(frames==4) { wall=e->seconds; cpu=process_seconds(); CHECK(cpu >= 0); }
    CHECK(vr_ui_clear(0xff0000ff));
    CHECK(vr_ui_clip_push(20,0,80,90));
    CHECK(vr_ui_rect(0,0,180,80,8,0xffff0000));
    CHECK(vr_ui_clip_pop());
    CHECK(vr_ui_rect(40,40,40,40,0,0x8000ff00));
    CHECK(ui_image_draw(image,110,5,80,80)==1);
    CHECK(ui_transition_draw(snapshot,0,snapshot,0,210,0,80,80,220,0,60,80,0,0,0.5));
    CHECK(vr_ui_rect(300,3,40,40,0,0xff000000));
    for (int i=0;i<24;++i) {
        const double y=100+i*32-(frames%28);
        CHECK(vr_ui_rect(0,y,970,31,6,0xff202028));
        char label[64];
        int n=snprintf(label,sizeof label,"Teyra · строка %02d · مرحبا",i);
        CHECK(vr_ui_measure_text(label,n,400,16,0xffffffff)>0);
        CHECK(vr_ui_text(label,n,20,y+4,400,16,0xffffffff));
        CHECK(ui_image_draw(image,900,y,28,28)==1);
    }
    if(!target){
        CHECK(ui_transition_draw(snapshot,0,snapshot,0,630,0,80,80,630,0,80,80,35,0.0,1.0));
        CHECK(vr_ui_rect(720,0,260,260,48,0xffff00ff));
        const double colors[]={1,0,0,1, 0,1,0,1};
        const double stops[]={0,1};
        CHECK(vr_ui_linear_gradient(400,2,100,40,3,colors,stops,2,0,0,1,0));
        CHECK(vr_ui_line(340,30,390,30,6,0xffffffff));
        CHECK(vr_ui_clip_push(540,0,100,100));
        CHECK(vr_ui_clip_push(545,5,30,30));
        CHECK(vr_ui_rect(500,0,160,50,0,0xff00ff00));
        CHECK(vr_ui_clip_pop());
        CHECK(vr_ui_clip_pop());
        int count=0;
        SDL_Window **all=SDL_GetWindows(&count);
        CHECK(count>0);
        SDL_Window *win=all[0];
        SDL_free(all);
        SDL_Renderer *renderer=SDL_GetRenderer(win);
        CHECK(renderer && strcmp(SDL_GetRendererName(renderer),"software"));
        SDL_Surface *s=SDL_RenderReadPixels(renderer,NULL);
        CHECK(s);
        CHECK(pixel(s,e->scale,10,30,0,0,255));
        CHECK(pixel(s,e->scale,30,30,255,0,0));
        CHECK(pixel(s,e->scale,60,60,127,128,0));
        CHECK(pixel(s,e->scale,150,40,128,0,127));
        CHECK(pixel(s,e->scale,215,20,0,0,255));
        CHECK(pixel(s,e->scale,240,20,0,128,127));
        CHECK(pixel(s,e->scale,310,20,0,0,0));
        CHECK(pixel(s,e->scale,365,30,255,255,255));
        CHECK(pixel(s,e->scale,425,20,190,65,0));
        CHECK(pixel(s,e->scale,550,20,0,255,0));
        CHECK(pixel(s,e->scale,580,20,0,0,255));
        CHECK(pixel(s,e->scale,634,4,0,0,255));
        CHECK(pixel(s,e->scale,670,30,0,255,0));
        CHECK(pixel(s,e->scale,722,2,0,0,255));
        CHECK(pixel(s,e->scale,810,45,255,0,255));
        // Pango ink must have reached the GPU even after a texture reset.
        int ink=0;
        for(int y=104-frames;y<128-frames;++y) for(int x=22;x<160;++x) {
            Uint8 r=0,g=0,b=0,a=0;
            CHECK(SDL_ReadSurfacePixel(s,(int)(x*e->scale),(int)(y*e->scale),&r,&g,&b,&a));
            if (r>130 && g>130 && b>130) ++ink;
        }
        CHECK(ink>25);
        SDL_DestroySurface(s);
        if(frames==1) {
            SDL_Event event={0};
            event.type=SDL_EVENT_RENDER_DEVICE_RESET;
            event.render.windowID=SDL_GetWindowID(win);
            CHECK(SDL_PushEvent(&event));
        }
        if(frames==3) { CHECK(check_box_filter(renderer,e->scale)==0); }
    }
    ++frames;
    if(frames==(target?target+5:6)) {
        if (target) {
            const double now = process_seconds();
            CHECK(now >= cpu);
            printf("%d frames, wall %.3f ms/frame, cpu %.3f ms/frame\n",
                target, (e->seconds-wall)*1000/target, 1000.0*(now-cpu)/target);
        }
        CHECK(ui_image_release(image));
        CHECK(ui_image_draw(image,0,0,1,1)==-1);
        CHECK(ui_transition_snapshot_release(snapshot));
        return 2;
    }
    return 1;
}
static int64_t wake(void *ctx) { (void)ctx; return -1; }
int main(int argc,char **argv) {
    if(argc>1) { target=atoi(argv[1]); if(target<1||target>100000) return 2; }
    int result=vr_ui_run(draw,NULL,"SDK probe",9,980,880,wake);
    if(result || failed || frames!=(target?target+5:6)) return 1;
    puts("OK");
    return 0;
}
