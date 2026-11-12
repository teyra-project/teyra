#import <Cocoa/Cocoa.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef struct {int32_t kind,code;uint64_t key;double x,y,width,height,scale,seconds;const unsigned char *text;size_t text_len;int32_t flags,selection_anchor,selection_focus;} Event;
extern int32_t vr_ui_run(int32_t(*)(void *,const Event *),void *,const unsigned char *,size_t,int32_t,int32_t,int64_t(*)(void *));
static int64_t next_wake(void *context){(void)context;return -1;}
extern int32_t vr_ui_clear(uint32_t);
extern int32_t vr_ui_text(const unsigned char *,size_t,double,double,double,double,uint32_t);
extern int32_t vr_ui_semantics_active(void);
extern int32_t vr_ui_semantic_text(uint64_t,const unsigned char *,size_t,double,double,double,double);
static int found(id object, int depth) {
    if (!object || depth > 8) return 0;
    if ([object respondsToSelector:@selector(accessibilityValue)]) {
        id value = [object accessibilityValue];
        if ([value isKindOfClass:[NSString class]] && [value isEqualToString:@"Привет 😀"]) return 1;
    }
    if ([object respondsToSelector:@selector(accessibilityChildren)]) {
        for (id child in [object accessibilityChildren]) if (found(child, depth+1)) return 1;
    }
    return 0;
}
static int32_t on_event(void *opaque,const Event *event) {
    int *frames=opaque;
    if (event->kind!=1) return 0;
    *frames+=1;
    const char *text="Привет 😀";size_t len=strlen(text);
    if (!vr_ui_clear(0xff101521) || !vr_ui_text((const unsigned char *)text,len,20,20,200,20,0xffffffff)) return -1;
    if (!vr_ui_semantic_text(11,(const unsigned char *)text,len,20,20,200,28)) return -1;
    NSWindow *window=[NSApp.windows firstObject];
    NSView *view=window.contentView;
    if (found(view,0)) {printf("APPKIT_ACCESSIBILITY_OK frames=%d active=%d\n",*frames,vr_ui_semantics_active());return 2;}
    if (*frames>=40) {fprintf(stderr,"APPKIT_ACCESSIBILITY_MISSING frames=%d active=%d\n",*frames,vr_ui_semantics_active());return -1;}
    return 1;
}
int main(void) {
    @autoreleasepool {
        int frames=0;const char *title="Veyra accessibility probe";
        int32_t status=vr_ui_run(on_event,&frames,(const unsigned char *)title,strlen(title),320,200,next_wake);
        return status==0?0:1;
    }
}
