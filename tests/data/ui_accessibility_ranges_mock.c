#include <stdint.h>
#include <stddef.h>
#include <string.h>
typedef struct {int32_t kind,code;uint64_t key;double x,y,width,height,scale,seconds;const unsigned char *text;size_t text_len;int32_t flags,selection_anchor,selection_focus;} Event;
typedef int32_t (*Callback)(void *,const Event *);
static int frames,semantics,redraws;
uint32_t vr_ui_abi_version(void){return 5;}
static int draw(Callback f,void *ctx,Event *e){e->kind=1;e->code=0;e->key=0;e->flags=0;e->text=NULL;e->text_len=0;return f(ctx,e);}
int32_t vr_ui_run(Callback f,void *ctx,const unsigned char *title,size_t n,int32_t w,int32_t h,int64_t (*next)(void *)){
    (void)title;(void)n;(void)w;(void)h;(void)next;Event e={0,0,0,0,0,240,120,1,0,NULL,0,0,0,0};
    if(f(ctx,&e)!=1||draw(f,ctx,&e)!=0)return -1;
    e.kind=15;e.key=77;e.text=(const unsigned char *)"stale";e.text_len=5;e.selection_anchor=1;e.selection_focus=2;if(f(ctx,&e)!=0)return -1;
    e.kind=15;e.key=77;e.text=(const unsigned char *)"a😀b";e.text_len=strlen((const char *)e.text);e.selection_anchor=1;e.selection_focus=2;if(f(ctx,&e)!=1||draw(f,ctx,&e)!=0)return -1;
    e.kind=15;e.key=77;e.text=(const unsigned char *)"a😀b";e.text_len=strlen((const char *)e.text);e.selection_anchor=1;e.selection_focus=99;if(f(ctx,&e)!=0)return -1;
    e.kind=15;e.key=77;e.flags=16;e.selection_focus=2;if(f(ctx,&e)!=0)return -1;e.flags=0;
    e.kind=16;e.key=77;e.text=(const unsigned char *)"X";e.text_len=1;if(f(ctx,&e)!=1||draw(f,ctx,&e)!=0)return -1;
    return frames==3&&semantics==3&&redraws>=2?0:-1;
}
int32_t vr_ui_clear(uint32_t c){(void)c;return 1;}
int32_t vr_ui_rect(double x,double y,double w,double h,double r,uint32_t c){(void)x;(void)y;(void)w;(void)h;(void)r;(void)c;return 1;}
int32_t vr_ui_text(const unsigned char *v,size_t n,double x,double y,double w,double s,uint32_t c){(void)v;(void)n;(void)x;(void)y;(void)w;(void)s;(void)c;return 1;}
double vr_ui_measure_text(const unsigned char *v,size_t n,double w,double s,uint32_t c){(void)v;(void)n;(void)w;(void)c;return s;}
int32_t vr_ui_semantics_active(void){return 1;}
int32_t vr_ui_semantic_text(uint64_t k,const unsigned char *v,size_t n,double x,double y,double w,double h){(void)k;(void)v;(void)n;(void)x;(void)y;(void)w;(void)h;return 1;}
int32_t vr_ui_button(uint64_t k,const unsigned char *v,size_t n,double x,double y,double w,double h){(void)k;(void)v;(void)n;(void)x;(void)y;(void)w;(void)h;return 1;}
int32_t vr_ui_button_focused(uint64_t key){return key==77;}
int32_t vr_ui_request_redraw(void){redraws++;return 1;}
int32_t vr_ui_input_layout(uint64_t key,double x,double y,double w,double size,uint32_t color){(void)x;(void)y;(void)w;(void)size;(void)color;return key==77;}
int32_t vr_ui_caret(const unsigned char *v,size_t n,double w,double size,uint32_t color,int32_t start,int32_t end,int32_t trailing,double *out){(void)v;(void)n;(void)w;(void)size;(void)color;(void)start;(void)end;(void)trailing;out[0]=10;out[1]=0;out[2]=16;return 1;}
int32_t vr_ui_selection(const unsigned char *v,size_t n,double x,double y,double w,double size,uint32_t color,uint32_t selection_color,int32_t start,int32_t end){(void)v;(void)n;(void)x;(void)y;(void)w;(void)size;(void)color;(void)selection_color;return start==1&&end==3;}
int32_t vr_ui_input(uint64_t key,const unsigned char *label,size_t label_len,const unsigned char *value,size_t value_len,double x,double y,double width,double height,double cx,double cy,double ch){
    (void)x;(void)y;(void)width;(void)height;(void)cx;(void)cy;(void)ch;
    const char *expected=frames<2?"a😀b":"aXb";frames++;
    return key==77&&label_len==4&&!memcmp(label,"Name",4)&&value_len==strlen(expected)&&!memcmp(value,expected,value_len);
}
int32_t vr_ui_accessible_input(uint64_t key,const unsigned char *value,size_t n,const int32_t *bounds,size_t count,int32_t anchor,int32_t focus){
    const char *expected=semantics<2?"a😀b":"aXb";static const int32_t first[]={0,1,3,4},second[]={0,1,2,3};
    if(key!=77||n!=strlen(expected)||memcmp(value,expected,n)||count!=4||memcmp(bounds,semantics<2?first:second,sizeof(first)))return 0;
    if(anchor!=(semantics==0?4:semantics==1?1:2)||focus!=(semantics==0?4:semantics==1?3:2))return 0;
    semantics++;return 1;
}
