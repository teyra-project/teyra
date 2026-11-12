#include <stdint.h>
#include <stddef.h>
#include <string.h>
typedef struct {int32_t kind,code;uint64_t key;double x,y,width,height,scale,seconds;const unsigned char *text;size_t text_len;int32_t flags,selection_anchor,selection_focus;} Event;
typedef int32_t (*Callback)(void *,const Event *);
static int frames,layouts,hits,selections;
uint32_t vr_ui_abi_version(void){return 5;}
static int draw(Callback f,void *ctx,Event *e){e->kind=1;e->code=0;e->key=0;e->flags=0;return f(ctx,e);}
int32_t vr_ui_run(Callback f,void *ctx,const unsigned char *title,size_t n,int32_t w,int32_t h,int64_t (*next)(void *)){
    (void)title;(void)n;(void)w;(void)h;(void)next;Event e={0,0,0,10,20,240,120,1,0,NULL,0,0,0,0};
    if(f(ctx,&e)!=1||draw(f,ctx,&e)!=0)return -1;
    e.kind=3;e.code=0;e.key=77;e.x=10;if(f(ctx,&e)!=1||draw(f,ctx,&e)!=0)return -1;
    e.kind=2;e.key=77;e.x=20;if(f(ctx,&e)!=1||draw(f,ctx,&e)!=0)return -1;
    e.kind=2;e.key=77;e.x=100;if(f(ctx,&e)!=1||draw(f,ctx,&e)!=0)return -1;
    e.kind=4;e.key=77;e.code=0;if(f(ctx,&e)!=0)return -1;
    e.kind=3;e.key=77;e.code=0;e.x=200;e.flags=1;if(f(ctx,&e)!=1||draw(f,ctx,&e)!=0)return -1;
    e.kind=3;e.key=77;e.code=1;e.x=10;if(f(ctx,&e)!=0)return -1;
    e.kind=2;e.key=77;e.flags=16;e.x=10;if(f(ctx,&e)!=0)return -1;
    return frames==5&&layouts==5&&hits==4&&selections==3?0:-1;
}
int32_t vr_ui_clear(uint32_t c){(void)c;return 1;}
int32_t vr_ui_rect(double x,double y,double w,double h,double r,uint32_t c){(void)x;(void)y;(void)w;(void)h;(void)r;(void)c;return 1;}
int32_t vr_ui_text(const unsigned char *v,size_t n,double x,double y,double w,double s,uint32_t c){(void)v;(void)n;(void)x;(void)y;(void)w;(void)s;(void)c;return 1;}
double vr_ui_measure_text(const unsigned char *v,size_t n,double w,double s,uint32_t c){(void)v;(void)n;(void)w;(void)c;return s;}
int32_t vr_ui_semantics_active(void){return 1;}
int32_t vr_ui_semantic_text(uint64_t k,const unsigned char *v,size_t n,double x,double y,double w,double h){(void)k;(void)v;(void)n;(void)x;(void)y;(void)w;(void)h;return 1;}
int32_t vr_ui_button(uint64_t k,const unsigned char *v,size_t n,double x,double y,double w,double h){(void)k;(void)v;(void)n;(void)x;(void)y;(void)w;(void)h;return 1;}
int32_t vr_ui_button_focused(uint64_t key){return key==77;}
int32_t vr_ui_request_redraw(void){return 1;}
int32_t vr_ui_input(uint64_t key,const unsigned char *label,size_t label_len,const unsigned char *value,size_t value_len,double x,double y,double width,double height,double cx,double cy,double ch){
    (void)label;(void)label_len;(void)value;(void)value_len;(void)x;(void)y;(void)width;(void)height;(void)cx;(void)cy;(void)ch;frames++;return key==77;
}
int32_t vr_ui_accessible_input(uint64_t key,const unsigned char *value,size_t n,const int32_t *bounds,size_t count,int32_t anchor,int32_t focus){
    (void)value;(void)n;(void)anchor;(void)focus;return key==77&&bounds&&count>0;
}
int32_t vr_ui_input_layout(uint64_t key,double x,double y,double width,double size,uint32_t color){
    (void)color;layouts++;return key==77&&x==10&&y==10&&width==220&&size==16;
}
int32_t vr_ui_input_hit(uint64_t key,const unsigned char *value,size_t n,double x,double y){
    const char *expected="a😀b";if(key!=77||n!=strlen(expected)||memcmp(value,expected,n)||y!=20)return -1;
    hits++;return x<=10?0:x<=20?2:x<=100?4:1;
}
int32_t vr_ui_caret(const unsigned char *value,size_t n,double w,double size,uint32_t color,int32_t start,int32_t end,int32_t trailing,double *out){
    (void)value;(void)n;(void)w;(void)size;(void)color;static const int starts[]={3,0,3,3,1},ends[]={4,1,4,4,3},tails[]={1,0,0,1,0};
    if(frames>=5||start!=starts[frames]||end!=ends[frames]||trailing!=tails[frames])return 0;
    out[0]=(trailing?end:start)*10.0;out[1]=0;out[2]=16;return 1;
}
int32_t vr_ui_selection(const unsigned char *value,size_t n,double x,double y,double w,double size,uint32_t color,uint32_t selection_color,int32_t start,int32_t end){
    (void)value;(void)n;(void)x;(void)y;(void)w;(void)size;(void)color;(void)selection_color;
    if(frames<2||frames>4||start!=0||end!=(frames==2?3:frames==3?4:1))return 0;
    selections++;return 1;
}
