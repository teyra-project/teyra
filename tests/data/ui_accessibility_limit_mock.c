#include <stdint.h>
#include <stddef.h>
#include <string.h>
typedef struct {int32_t kind,code;uint64_t key;double x,y,width,height,scale,seconds;const unsigned char *text;size_t text_len;int32_t flags,selection_anchor,selection_focus;} Event;
typedef int32_t (*Callback)(void *,const Event *);
static int inputs,ranges;
uint32_t vr_ui_abi_version(void){return 5;}
int32_t vr_ui_run(Callback f,void *ctx,const unsigned char *title,size_t n,int32_t w,int32_t h,int64_t (*next)(void *)){
    (void)title;(void)n;(void)w;(void)h;(void)next;Event e={0,0,0,0,0,240,120,1,0,NULL,0,0,0,0};
    if(f(ctx,&e)!=1)return -1;e.kind=1;if(f(ctx,&e)!=0)return -1;return inputs==2&&ranges==1?0:-1;
}
int32_t vr_ui_clear(uint32_t c){(void)c;return 1;}
int32_t vr_ui_rect(double x,double y,double w,double h,double r,uint32_t c){(void)x;(void)y;(void)w;(void)h;(void)r;(void)c;return 1;}
int32_t vr_ui_text(const unsigned char *v,size_t n,double x,double y,double w,double size,uint32_t c){(void)v;(void)n;(void)x;(void)y;(void)w;(void)size;(void)c;return 1;}
double vr_ui_measure_text(const unsigned char *v,size_t n,double w,double size,uint32_t c){(void)v;(void)n;(void)w;(void)c;return size;}
int32_t vr_ui_semantics_active(void){return 1;}
int32_t vr_ui_semantic_text(uint64_t k,const unsigned char *v,size_t n,double x,double y,double w,double h){(void)k;(void)v;(void)n;(void)x;(void)y;(void)w;(void)h;return 1;}
int32_t vr_ui_button(uint64_t k,const unsigned char *v,size_t n,double x,double y,double w,double h){(void)k;(void)v;(void)n;(void)x;(void)y;(void)w;(void)h;return 1;}
int32_t vr_ui_button_focused(uint64_t key){(void)key;return 0;}
int32_t vr_ui_request_redraw(void){return 1;}
int32_t vr_ui_input_layout(uint64_t key,double x,double y,double w,double size,uint32_t color){(void)x;(void)y;(void)w;(void)size;(void)color;return key==77||key==78;}
int32_t vr_ui_input(uint64_t key,const unsigned char *label,size_t label_len,const unsigned char *value,size_t value_len,double x,double y,double width,double height,double cx,double cy,double ch){
    (void)label;(void)label_len;(void)x;(void)y;(void)width;(void)height;(void)cx;(void)cy;(void)ch;inputs++;
    if(key==77)return value_len==65536&&value[0]=='a'&&value[value_len-1]=='a';
    if(key==78)return value_len==131073&&value[0]=='a';return 0;
}
int32_t vr_ui_accessible_input(uint64_t key,const unsigned char *value,size_t n,const int32_t *bounds,size_t count,int32_t anchor,int32_t focus){
    (void)value;ranges++;return key==78&&n==131073&&count==32770&&bounds[0]==0&&bounds[1]==1&&bounds[count-1]==65537&&anchor==65537&&focus==65537;
}
