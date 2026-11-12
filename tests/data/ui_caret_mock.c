#include <stdint.h>
#include <stddef.h>
#include <string.h>
typedef struct {int32_t kind,code;uint64_t key;double x,y,width,height,scale,seconds;const unsigned char *text;size_t text_len;int32_t flags,selection_anchor,selection_focus;} Event;
typedef int32_t (*Callback)(void *,const Event *);
static int frames,caret_draws,selection_draws;static double caret_x;
uint32_t vr_ui_abi_version(void){return 5;}
static int draw(Callback f,void *ctx,Event *e){e->kind=1;e->code=0;e->key=0;e->flags=0;e->text=NULL;e->text_len=0;return f(ctx,e);}
int32_t vr_ui_run(Callback f,void *ctx,const unsigned char *title,size_t n,int32_t width,int32_t height,int64_t (*next)(void *)){
    (void)title;(void)n;(void)width;(void)height;(void)next;Event e={0,0,0,0,0,240,120,1,0,NULL,0,0,0,0};
    if(f(ctx,&e)!=1||draw(f,ctx,&e)!=0)return -1;
    e.kind=6;e.key=77;e.code=37;if(f(ctx,&e)!=1||draw(f,ctx,&e)!=0)return -1;
    e.kind=6;e.key=77;e.code=37;if(f(ctx,&e)!=1||draw(f,ctx,&e)!=0)return -1;
    e.kind=6;e.key=77;e.code=37;e.flags=1;if(f(ctx,&e)!=1||draw(f,ctx,&e)!=0)return -1;
    e.kind=9;e.key=77;e.flags=16;e.text=(const unsigned char *)"e\xcc\x81";e.text_len=3;if(f(ctx,&e)!=1||draw(f,ctx,&e)!=0)return -1;
    e.kind=8;e.key=77;e.text=(const unsigned char *)"X";e.text_len=1;if(f(ctx,&e)!=1||draw(f,ctx,&e)!=0)return -1;
    e.kind=6;e.key=77;e.code=36;if(f(ctx,&e)!=1||draw(f,ctx,&e)!=0)return -1;
    e.kind=6;e.key=77;e.code=46;if(f(ctx,&e)!=1||draw(f,ctx,&e)!=0)return -1;
    e.kind=6;e.key=77;e.code=35;if(f(ctx,&e)!=1||draw(f,ctx,&e)!=0)return -1;
    e.kind=6;e.key=77;e.code=36;e.flags=1;if(f(ctx,&e)!=1||draw(f,ctx,&e)!=0)return -1;
    e.kind=6;e.key=77;e.code=46;if(f(ctx,&e)!=1||draw(f,ctx,&e)!=0)return -1;
    return frames==11&&caret_draws==11&&selection_draws==2?0:-1;
}
int32_t vr_ui_clear(uint32_t c){(void)c;return 1;}
int32_t vr_ui_rect(double x,double y,double w,double h,double r,uint32_t c){(void)y;(void)h;(void)c;if(w==1&&r==0){caret_draws++;caret_x=x;}return 1;}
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
int32_t vr_ui_button_focused(uint64_t key){return key==77;}
int32_t vr_ui_request_redraw(void){return 1;}
int32_t vr_ui_selection(const unsigned char *value,size_t n,double x,double y,double width,double size,uint32_t color,uint32_t selection_color,int32_t start,int32_t end){
    (void)x;(void)y;(void)width;(void)size;(void)color;(void)selection_color;
    const char *expected=frames==3?"a😀b":"😀b";
    if((frames!=3&&frames!=9)||n!=strlen(expected)||memcmp(value,expected,n)||start!=0||end!=(frames==3?1:3))return 0;
    selection_draws++;return 1;
}
int32_t vr_ui_caret(const unsigned char *value,size_t n,double width,double size,uint32_t color,int32_t start,int32_t end,int32_t trailing,double *out){
    (void)width;(void)size;(void)color;
    const char *expected=frames<4?"a😀b":frames==4?"e\xcc\x81😀b":frames<=6?"X😀b":frames<=9?"😀b":"";
    static const int starts[]={3,3,1,0,2,1,0,0,2,0,0}, ends[]={4,4,3,1,4,3,1,2,3,2,0}, tails[]={1,0,0,0,0,0,0,0,1,0,0};
    if(frames>=11||n!=strlen(expected)||memcmp(value,expected,n)||start!=starts[frames]||end!=ends[frames]||trailing!=tails[frames])return 0;
    out[0]=(trailing?end:start)*10.0;out[1]=0;out[2]=16;return 1;
}
int32_t vr_ui_input(uint64_t key,const unsigned char *label,size_t label_len,const unsigned char *value,size_t value_len,double x,double y,double width,double height,double cx,double cy,double ch){
    (void)value;(void)value_len;(void)x;(void)y;(void)width;(void)height;frames++;
    return key==77&&label_len==4&&!memcmp(label,"Name",4)&&caret_draws==frames&&caret_x==cx&&cy==10&&ch==16;
}
