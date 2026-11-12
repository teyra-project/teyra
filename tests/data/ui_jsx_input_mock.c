#include <stdint.h>
#include <stddef.h>
#include <string.h>
typedef struct {int32_t kind,code;uint64_t key;double x,y,width,height,scale,seconds;const unsigned char *text;size_t text_len;int32_t flags,selection_anchor,selection_focus;} Event;
typedef int32_t (*Callback)(void *,const Event *);
static int frames,caret_draws;
static double caret_x,caret_y,caret_height;
uint32_t vr_ui_abi_version(void){return 5;}
static int draw(Callback f,void *ctx,Event *event){event->kind=1;event->code=0;event->key=0;event->flags=0;event->text=NULL;event->text_len=0;return f(ctx,event);}
int32_t vr_ui_run(Callback f,void *ctx,const unsigned char *title,size_t n,int32_t width,int32_t height,int64_t (*next)(void *)){
    (void)title;(void)n;(void)width;(void)height;(void)next;
    Event e={0,0,0,0,0,240,120,1,0,0,0,0,0,0};if(f(ctx,&e)!=1||draw(f,ctx,&e)!=0)return -1;
    e.kind=6;e.code=37;e.key=77;e.flags=1;if(f(ctx,&e)!=1)return -1;
    e.kind=9;e.code=0;e.flags=16;e.text=(const unsigned char *)"候";e.text_len=strlen("候");if(f(ctx,&e)!=1||draw(f,ctx,&e)!=0)return -1;
    e.kind=8;e.key=77;e.text=(const unsigned char *)"確";e.text_len=strlen("確");if(f(ctx,&e)!=1||draw(f,ctx,&e)!=0)return -1;
    e.kind=6;e.code=8;e.key=77;if(f(ctx,&e)!=1||draw(f,ctx,&e)!=0)return -1;
    e.kind=8;e.code=0;e.key=77;e.text=(const unsigned char *)"x";e.text_len=1;if(f(ctx,&e)!=1||draw(f,ctx,&e)!=0)return -1;
    return frames==5&&caret_draws==5?0:-1;
}
int32_t vr_ui_clear(uint32_t color){(void)color;return 1;}
int32_t vr_ui_rect(double x,double y,double w,double h,double r,uint32_t c){(void)c;if(w==1&&r==0){caret_draws++;caret_x=x;caret_y=y;caret_height=h;}return 1;}
int32_t vr_ui_text(const unsigned char *v,size_t n,double x,double y,double w,double s,uint32_t c){(void)v;(void)n;(void)x;(void)y;(void)w;(void)s;(void)c;return 1;}
double vr_ui_measure_text(const unsigned char *v,size_t n,double w,double s,uint32_t c){(void)v;(void)n;(void)w;(void)c;return s;}
int32_t vr_ui_semantics_active(void){return 1;}
int32_t vr_ui_semantic_text(uint64_t k,const unsigned char *v,size_t n,double x,double y,double w,double h){(void)k;(void)v;(void)n;(void)x;(void)y;(void)w;(void)h;return 1;}
int32_t vr_ui_button(uint64_t k,const unsigned char *v,size_t n,double x,double y,double w,double h){(void)k;(void)v;(void)n;(void)x;(void)y;(void)w;(void)h;return 1;}
int32_t vr_ui_caret(const unsigned char *value,size_t n,double width,double size,uint32_t color,int32_t start,int32_t end,int32_t trailing,double *out){
    (void)value;(void)n;(void)width;(void)size;(void)color;
    if(start<0||end<start||!out)return 0;out[0]=(trailing?end:start)*10.0;out[1]=0;out[2]=16;return 1;
}
int32_t vr_ui_accessible_input(uint64_t key,const unsigned char *value,size_t n,const int32_t *bounds,size_t count,int32_t anchor,int32_t focus){
    (void)value;(void)n;(void)anchor;(void)focus;return key==77&&bounds&&count>0;
}
int32_t vr_ui_input_layout(uint64_t key,double x,double y,double width,double size,uint32_t color){
    (void)x;(void)y;(void)width;(void)size;(void)color;return key==77;
}
int32_t vr_ui_button_focused(uint64_t key){return key==77;}
int32_t vr_ui_request_redraw(void){return 1;}
int32_t vr_ui_input(uint64_t key,const unsigned char *label,size_t label_len,const unsigned char *value,size_t value_len,double x,double y,double width,double height,double cx,double cy,double ch){
    const char *expected=frames==0?"ab":frames==1?"a候":frames==2?"a確":frames==3?"a":"ax";double expected_x=frames==3?20:30;frames++;
    return key==77&&label_len==4&&memcmp(label,"Name",4)==0&&value_len==strlen(expected)&&memcmp(value,expected,value_len)==0&&x==0&&y==0&&width==240&&height==36&&cx==expected_x&&cy==10&&ch==16&&caret_draws==frames&&caret_x==cx&&caret_y==cy&&caret_height==ch;
}
