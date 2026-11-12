#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <time.h>
#include <errno.h>
typedef struct{int32_t kind,code;uint64_t key;double x,y,width,height,scale,seconds;const unsigned char *text;size_t text_len;int32_t flags,selection_anchor,selection_focus;} Event;
typedef int32_t(*Callback)(void*,const Event*);typedef int64_t(*Next)(void*);
static int draws,redraws,waits;
uint32_t vr_ui_abi_version(void){return 5;}
int32_t vr_ui_input(uint64_t k,const unsigned char *l,size_t nl,const unsigned char *v,size_t nv,double x,double y,double w,double h,double cx,double cy,double ch){(void)k;(void)l;(void)nl;(void)v;(void)nv;(void)x;(void)y;(void)w;(void)h;(void)cx;(void)cy;(void)ch;return 1;}
int32_t vr_ui_request_redraw(void){redraws++;return 1;}
int32_t vr_ui_run(Callback f,void *ctx,const unsigned char *title,size_t n,int32_t w,int32_t h,Next next){
 (void)title;(void)n;(void)w;(void)h;Event event={1,0,0,0,0,200,100,1,0,0,0,0,0,0};
 if(f(ctx,&event)!=0||draws!=1)return -1;event.kind=13;event.key=77;if(f(ctx,&event)!=1)return -1;event.key=78;if(f(ctx,&event)!=1)return -1;
 for(int i=0;i<50;i++){
  event.kind=12;event.key=0;if(f(ctx,&event)<0)return -1;
  if(redraws){redraws=0;event.kind=1;if(f(ctx,&event)!=0)return -1;if(draws>=3)return waits>0?0:-1;}
  int64_t delay=next(ctx);if(delay<0)return -1;if(delay>0){if(delay>1000000000)return -1;struct timespec t={delay/1000000000,delay%1000000000};while(nanosleep(&t,&t)&&errno==EINTR){}waits++;}
 }
 return -1;
}
int32_t vr_ui_clear(uint32_t c){return c==4279244065u;}
int32_t vr_ui_rect(double x,double y,double w,double h,double r,uint32_t c){(void)x;(void)y;(void)w;(void)h;(void)r;(void)c;return 1;}
int32_t vr_ui_text(const unsigned char *v,size_t n,double x,double y,double w,double s,uint32_t c){const char *e=draws==0?"Count: 0":draws==1?"Count: 1":"Count: 3";(void)x;(void)y;(void)w;(void)s;(void)c;if(n==strlen(e)&&memcmp(v,e,n)==0){draws++;return 1;}return n==4||n==5;}
double vr_ui_measure_text(const unsigned char *v,size_t n,double w,double s,uint32_t c){(void)v;(void)n;(void)w;(void)c;return s*2;}
int32_t vr_ui_semantics_active(void){return 0;}
int32_t vr_ui_semantic_text(uint64_t k,const unsigned char *v,size_t n,double x,double y,double w,double h){(void)k;(void)v;(void)n;(void)x;(void)y;(void)w;(void)h;return 1;}
int32_t vr_ui_button_focused(uint64_t k){(void)k;return 0;}
int32_t vr_ui_button(uint64_t k,const unsigned char *v,size_t n,double x,double y,double w,double h){(void)v;(void)n;(void)x;(void)y;(void)w;(void)h;return k==77||k==78;}
