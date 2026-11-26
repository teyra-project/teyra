#import <Cocoa/Cocoa.h>
#include <stdint.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
typedef struct {int32_t kind,code;uint64_t key;double x,y,width,height,scale,seconds;const unsigned char *text;size_t text_len;int32_t flags,selection_anchor,selection_focus;} Event;
extern int32_t vr_ui_run(int32_t(*)(void *,const Event *),void *,const unsigned char *,size_t,int32_t,int32_t,int64_t(*)(void *));
static int64_t next_wake(void *context){(void)context;return -1;}
extern int32_t vr_ui_clear(uint32_t);
extern int32_t vr_ui_rect(double,double,double,double,double,uint32_t);
extern int32_t vr_ui_text(const unsigned char *,size_t,double,double,double,double,uint32_t);
extern int32_t vr_ui_button(uint64_t,const unsigned char *,size_t,double,double,double,double);
extern int32_t vr_ui_semantics_active(void);
typedef struct {int frames;int action_requested;int activated;int keys_posted;int mouse_posted;} Model;
static id find_button(id object,int depth) {
    if (!object || depth>8) return nil;
    if ([object respondsToSelector:@selector(accessibilityRole)] &&
        [object respondsToSelector:@selector(accessibilityTitle)] &&
        [[object accessibilityRole] isEqualToString:NSAccessibilityButtonRole] &&
        [[object accessibilityTitle] isEqualToString:@"Нажми 😀"]) return object;
    if ([object respondsToSelector:@selector(accessibilityChildren)])
        for(id child in [object accessibilityChildren]) {id match=find_button(child,depth+1);if(match)return match;}
    return nil;
}
static int32_t on_event(void *opaque,const Event *event) {
    Model *model=opaque;
    if(event->kind==2||event->kind==3||event->kind==4)fprintf(stderr,"POINTER kind=%d x=%.1f y=%.1f scale=%.1f\n",event->kind,event->x,event->y,event->scale);
    if(event->kind==13){if(event->key!=42)return -1;model->activated++;return 1;}
    if(event->kind!=1)return 0;
    model->frames++;const char *label="Нажми 😀";size_t len=strlen(label);
    if(!vr_ui_clear(0xff101521)||!vr_ui_rect(20,20,180,48,8,0xff6a5ff0)||
       !vr_ui_text((const unsigned char *)label,len,30,30,160,18,0xffffffff)||
       !vr_ui_button(42,(const unsigned char *)label,len,20,20,180,48))return -1;
    if(model->activated>=3){printf("APPKIT_BUTTON_ACTION_OK frames=%d key=42 accessibility-keyboard-mouse\n",model->frames);return 2;}
    if(model->activated==1&&!model->keys_posted){
        model->keys_posted=1;NSWindow *window=[NSApp.windows firstObject];
        [window makeKeyAndOrderFront:nil];
        NSEvent *tab=[NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil characters:@"\t" charactersIgnoringModifiers:@"\t" isARepeat:NO keyCode:48];
        NSEvent *enter=[NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil characters:@"\r" charactersIgnoringModifiers:@"\r" isARepeat:NO keyCode:36];
        [NSApp postEvent:tab atStart:NO];[NSApp postEvent:enter atStart:NO];
    }
    if(model->activated==2&&!model->mouse_posted){
        model->mouse_posted=1;NSWindow *window=[NSApp.windows firstObject];
        NSPoint point=NSMakePoint(40,window.contentView.bounds.size.height-40);
        NSEvent *move=[NSEvent mouseEventWithType:NSEventTypeMouseMoved location:point modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil eventNumber:1 clickCount:0 pressure:0];
        NSEvent *down=[NSEvent mouseEventWithType:NSEventTypeLeftMouseDown location:point modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil eventNumber:2 clickCount:1 pressure:1];
        NSEvent *up=[NSEvent mouseEventWithType:NSEventTypeLeftMouseUp location:point modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil eventNumber:3 clickCount:1 pressure:0];
        [window sendEvent:move];[window sendEvent:down];[window sendEvent:up];
    }
    id button=find_button([NSApp.windows firstObject].contentView,0);
    if(button&&!model->action_requested){
        NSWindow *window=[NSApp.windows firstObject];NSView *view=window.contentView;
        NSRect local=NSMakeRect(20,view.isFlipped?20:view.bounds.size.height-68,180,48);
        NSRect expected=[window convertRectToScreen:[view convertRect:local toView:nil]];
        NSRect actual=[button accessibilityFrame];
        if(fabs(actual.origin.x-expected.origin.x)>1||fabs(actual.origin.y-expected.origin.y)>1||fabs(actual.size.width-expected.size.width)>1||fabs(actual.size.height-expected.size.height)>1){
            fprintf(stderr,"ACCESSIBILITY_BOUNDS_MISMATCH actual=(%.1f,%.1f,%.1f,%.1f) expected=(%.1f,%.1f,%.1f,%.1f) scale=%.1f\n",actual.origin.x,actual.origin.y,actual.size.width,actual.size.height,expected.origin.x,expected.origin.y,expected.size.width,expected.size.height,window.backingScaleFactor);return -1;
        }
        model->action_requested=1;
        if(![button accessibilityPerformPress]){fprintf(stderr,"ACCESSIBILITY_PRESS_FAILED\n");return -1;}
    }
    if(model->frames>=40){fprintf(stderr,"APPKIT_BUTTON_ACTION_MISSING frames=%d active=%d request=%d activated=%d\n",model->frames,vr_ui_semantics_active(),model->action_requested,model->activated);return -1;}
    return 1;
}
int main(void){@autoreleasepool{Model model={0};const char *title="Teyra button probe";return vr_ui_run(on_event,&model,(const unsigned char *)title,strlen(title),320,200,next_wake)==0?0:1;}}
