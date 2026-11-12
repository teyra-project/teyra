#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <time.h>
typedef struct {int32_t kind,code;uint64_t key;double x,y,width,height,scale,seconds;const unsigned char *text;size_t text_len;int32_t flags,selection_anchor,selection_focus;} Event;
typedef int32_t (*Callback)(void *,const Event *);
static int frames,redraws;
uint32_t vr_ui_abi_version(void){return 5;}
int32_t vr_ui_run(Callback f,void *ctx,const unsigned char *title,size_t n,int32_t width,int32_t height,int64_t (*next)(void *)){
    (void)title;(void)n;(void)width;(void)height;Event e={0,0,0,0,0,240,120,1,0,0,0,0,0,0};
    if(f(ctx,&e)!=1)return -1;e.kind=1;if(f(ctx,&e)!=0)return -1;redraws=0;
    for(int i=0;i<100;i++){
        e.kind=12;if(f(ctx,&e)<0)return -1;
        if(redraws){e.kind=1;if(f(ctx,&e)!=0)return -1;return frames==2?0:-1;}
        int64_t wait=next(ctx);if(wait<0)return -1;
        if(wait>0){struct timespec delay={(time_t)(wait/1000000000),(long)(wait%1000000000)};nanosleep(&delay,NULL);}
    }
    return -1;
}
int32_t vr_ui_clear(uint32_t c){(void)c;return 1;}
int32_t vr_ui_rect(double x,double y,double w,double h,double r,uint32_t c){(void)x;(void)y;(void)w;(void)h;(void)r;(void)c;return 1;}
int32_t vr_ui_text(const unsigned char *v,size_t n,double x,double y,double w,double s,uint32_t c){(void)v;(void)n;(void)x;(void)y;(void)w;(void)s;(void)c;return 1;}
double vr_ui_measure_text(const unsigned char *v,size_t n,double w,double s,uint32_t c){(void)v;(void)n;(void)w;(void)c;return s;}
int32_t vr_ui_semantics_active(void){return 1;}
int32_t vr_ui_semantic_text(uint64_t k,const unsigned char *v,size_t n,double x,double y,double w,double h){(void)k;(void)v;(void)n;(void)x;(void)y;(void)w;(void)h;return 1;}
int32_t vr_ui_button(uint64_t k,const unsigned char *v,size_t n,double x,double y,double w,double h){(void)k;(void)v;(void)n;(void)x;(void)y;(void)w;(void)h;return 1;}
int32_t vr_ui_accessible_input(uint64_t key,const unsigned char *value,size_t n,const int32_t *bounds,size_t count,int32_t anchor,int32_t focus){
    (void)value;(void)n;(void)anchor;(void)focus;return key==77&&bounds&&count>0;
}
int32_t vr_ui_input_layout(uint64_t key,double x,double y,double width,double size,uint32_t color){
    (void)x;(void)y;(void)width;(void)size;(void)color;return key==77;
}
int32_t vr_ui_button_focused(uint64_t key){(void)key;return 0;}
int32_t vr_ui_request_redraw(void){redraws++;return 1;}
int32_t vr_ui_input(uint64_t key,const unsigned char *label,size_t label_len,const unsigned char *value,size_t value_len,double x,double y,double width,double height,double cx,double cy,double ch){
    (void)x;(void)y;(void)width;(void)height;(void)cx;(void)cy;(void)ch;
    const char *expected=frames++==0?"before":"external";
    return key==77&&label_len==4&&memcmp(label,"Name",4)==0&&value_len==strlen(expected)&&memcmp(value,expected,value_len)==0;
}
