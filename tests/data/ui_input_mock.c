#include <stdint.h>
#include <stddef.h>
#include <string.h>
typedef struct {int32_t kind,code;uint64_t key;double x,y,width,height,scale,seconds;const unsigned char *text;size_t text_len;int32_t flags,selection_anchor,selection_focus;} Event;
typedef int32_t (*Callback)(void *,const Event *);
static int frames;
uint32_t vr_ui_abi_version(void){return 5;}
int32_t vr_ui_run(Callback callback,void *context,const unsigned char *title,size_t len,int32_t width,int32_t height,int64_t (*next)(void *)){
    (void)title;(void)len;(void)width;(void)height;(void)next;
    Event event={1,0,0,0,0,240,120,1,0,0,0,0,0,0};
    if(callback(context,&event)!=0)return -1;
    event.kind=6;event.code=37;event.key=77;event.flags=1;if(callback(context,&event)!=0)return -1;
    event.kind=9;event.code=0;event.flags=16;event.text=(const unsigned char *)"候";event.text_len=strlen("候");if(callback(context,&event)!=1)return -1;
    event.kind=1;event.key=0;event.flags=0;event.text=NULL;event.text_len=0;if(callback(context,&event)!=0)return -1;
    event.kind=8;event.key=77;event.text=(const unsigned char *)"確";event.text_len=strlen("確");if(callback(context,&event)!=1)return -1;
    event.kind=1;event.key=0;event.text=NULL;event.text_len=0;if(callback(context,&event)!=2)return -1;
    return frames==3?0:-1;
}
int32_t vr_ui_clear(uint32_t color){(void)color;return 1;}
int32_t vr_ui_rect(double x,double y,double w,double h,double r,uint32_t c){(void)x;(void)y;(void)w;(void)h;(void)r;(void)c;return 1;}
int32_t vr_ui_text(const unsigned char *v,size_t n,double x,double y,double w,double s,uint32_t c){(void)v;(void)n;(void)x;(void)y;(void)w;(void)s;(void)c;return 1;}
double vr_ui_measure_text(const unsigned char *v,size_t n,double w,double s,uint32_t c){(void)v;(void)n;(void)w;(void)c;return s;}
int32_t vr_ui_semantics_active(void){return 1;}
int32_t vr_ui_semantic_text(uint64_t k,const unsigned char *v,size_t n,double x,double y,double w,double h){(void)k;(void)v;(void)n;(void)x;(void)y;(void)w;(void)h;return 1;}
int32_t vr_ui_button(uint64_t k,const unsigned char *v,size_t n,double x,double y,double w,double h){(void)k;(void)v;(void)n;(void)x;(void)y;(void)w;(void)h;return 1;}
int32_t vr_ui_button_focused(uint64_t key){return key==77;}
int32_t vr_ui_request_redraw(void){return 1;}
int32_t vr_ui_input(uint64_t key,const unsigned char *label,size_t label_len,const unsigned char *value,size_t value_len,double x,double y,double width,double height,double cx,double cy,double ch){
    const char *expected=frames==0?"a":frames==1?"a候":"a確";frames++;
    return key==77&&label_len==strlen("编辑")&&memcmp(label,"编辑",label_len)==0&&value_len==strlen(expected)&&memcmp(value,expected,value_len)==0&&x==0&&y==0&&width==100&&height==20&&cx==10&&cy==2&&ch==12;
}
