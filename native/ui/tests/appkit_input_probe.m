#import <Cocoa/Cocoa.h>
#import <dispatch/dispatch.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct {int32_t kind,code;uint64_t key;double x,y,width,height,scale,seconds;const unsigned char *text;size_t text_len;int32_t flags,selection_anchor,selection_focus;} Event;
extern int32_t vr_ui_run(int32_t(*)(void *,const Event *),void *,const unsigned char *,size_t,int32_t,int32_t,int64_t(*)(void *));
extern int32_t vr_ui_clear(uint32_t);
extern int32_t vr_ui_rect(double,double,double,double,double,uint32_t);
extern int32_t vr_ui_text(const unsigned char *,size_t,double,double,double,double,uint32_t);
extern int32_t vr_ui_input(uint64_t,const unsigned char *,size_t,const unsigned char *,size_t,double,double,double,double,double,double,double);
static int64_t next_wake(void *context){(void)context;return -1;}
typedef struct {int frames,scheduled,found,mouse,key,text,preedit,commit,activated;} Model;
static id find_input(id object,int depth){
    if(!object||depth>8)return nil;
    if([object respondsToSelector:@selector(accessibilityRole)]&&[[object accessibilityRole] isEqualToString:NSAccessibilityTextFieldRole])return object;
    if([object respondsToSelector:@selector(accessibilityChildren)])for(id child in [object accessibilityChildren]){id found=find_input(child,depth+1);if(found)return found;}
    return nil;
}
static void send_pointer(NSWindow *window){
    NSPoint point=NSMakePoint(40,window.contentView.bounds.size.height-40);
    NSEvent *move=[NSEvent mouseEventWithType:NSEventTypeMouseMoved location:point modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil eventNumber:1 clickCount:0 pressure:0];
    NSEvent *down=[NSEvent mouseEventWithType:NSEventTypeLeftMouseDown location:point modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil eventNumber:2 clickCount:1 pressure:1];
    NSEvent *up=[NSEvent mouseEventWithType:NSEventTypeLeftMouseUp location:point modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil eventNumber:3 clickCount:1 pressure:0];
    [window makeKeyAndOrderFront:nil];[window sendEvent:move];[window sendEvent:down];[window sendEvent:up];
}
static void send_keys(NSWindow *window){
    NSEvent *typed=[NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil characters:@"x" charactersIgnoringModifiers:@"x" isARepeat:NO keyCode:7];
    NSEvent *shift=[NSEvent keyEventWithType:NSEventTypeFlagsChanged location:NSZeroPoint modifierFlags:NSEventModifierFlagShift timestamp:0 windowNumber:window.windowNumber context:nil characters:@"" charactersIgnoringModifiers:@"" isARepeat:NO keyCode:56];
    unichar left=NSLeftArrowFunctionKey;NSString *arrow=[NSString stringWithCharacters:&left length:1];
    NSEvent *move=[NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint modifierFlags:NSEventModifierFlagShift timestamp:0 windowNumber:window.windowNumber context:nil characters:arrow charactersIgnoringModifiers:arrow isARepeat:NO keyCode:123];
    NSEvent *unshift=[NSEvent keyEventWithType:NSEventTypeFlagsChanged location:NSZeroPoint modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil characters:@"" charactersIgnoringModifiers:@"" isARepeat:NO keyCode:56];
    [window sendEvent:typed];[window sendEvent:shift];[window sendEvent:move];[window sendEvent:unshift];
}
static void send_preedit(NSWindow *window){
    id responder=window.firstResponder;
    if(![responder respondsToSelector:@selector(setMarkedText:selectedRange:replacementRange:)]){fprintf(stderr,"IME_RESPONDER_UNAVAILABLE\n");exit(2);}
    [(id<NSTextInputClient>)responder setMarkedText:@"候" selectedRange:NSMakeRange(1,0) replacementRange:NSMakeRange(NSNotFound,0)];
}
static void send_commit(NSWindow *window){
    id responder=window.firstResponder;
    if(![responder respondsToSelector:@selector(insertText:replacementRange:)]){fprintf(stderr,"IME_COMMIT_UNAVAILABLE\n");exit(3);}
    [(id<NSTextInputClient>)responder insertText:@"確" replacementRange:NSMakeRange(NSNotFound,0)];
}
static int equal_text(const Event *event,const char *text){size_t length=strlen(text);return event->text_len==length&&event->text&&memcmp(event->text,text,length)==0;}
static int32_t on_event(void *opaque,const Event *event){
    Model *model=opaque;
    if(event->kind==3&&event->key==77)model->mouse++;
    if(event->kind==13&&event->key==77)model->activated++;
    if(event->kind==6&&event->code==37&&event->key==77&&(event->flags&1))model->key++;
    if(event->kind==8&&event->key==77&&equal_text(event,"x"))model->text++;
    if(event->kind==9&&event->key==77&&(event->flags&16)&&equal_text(event,"候"))model->preedit++;
    if(event->kind==8&&event->key==77&&equal_text(event,"確"))model->commit++;
    if(event->kind!=1)return 0;
    model->frames++;const char *label="Name",*value="a";
    if(!vr_ui_clear(0xff101521)||!vr_ui_rect(20,20,180,48,5,0xff333333)||
       !vr_ui_text((const unsigned char *)value,strlen(value),30,30,160,18,0xffffffff)||
       !vr_ui_input(77,(const unsigned char *)label,strlen(label),(const unsigned char *)value,strlen(value),20,20,180,48,30,30,18))return -1;
    NSWindow *window=[NSApp.windows firstObject];id input=find_input(window.contentView,0);
    if(input){
        model->found=1;
        if([input respondsToSelector:@selector(accessibilityValue)]&&![[input accessibilityValue] isEqualToString:@"a"]){fprintf(stderr,"INPUT_ACCESSIBILITY_VALUE_MISMATCH\n");return -1;}
    }
    if(model->found&&!model->scheduled){
        model->scheduled=1;
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW,50*NSEC_PER_MSEC),dispatch_get_main_queue(),^{send_pointer(window);});
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW,150*NSEC_PER_MSEC),dispatch_get_main_queue(),^{send_keys(window);});
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW,250*NSEC_PER_MSEC),dispatch_get_main_queue(),^{send_preedit(window);});
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW,350*NSEC_PER_MSEC),dispatch_get_main_queue(),^{send_commit(window);});
    }
    if(model->found&&model->mouse&&model->key&&model->text&&model->preedit&&model->commit&&!model->activated){
        printf("APPKIT_INPUT_IME_OK focus=77 text=1 shift=1 preedit=1 commit=1 accessibility=1\n");return 2;
    }
    if(model->frames>250){fprintf(stderr,"INPUT_PROBE_MISSING frames=%d found=%d mouse=%d key=%d text=%d preedit=%d commit=%d activate=%d\n",model->frames,model->found,model->mouse,model->key,model->text,model->preedit,model->commit,model->activated);return -1;}
    return 1;
}
int main(void){@autoreleasepool{Model model={0};const char *title="Veyra input probe";return vr_ui_run(on_event,&model,(const unsigned char *)title,strlen(title),320,200,next_wake)==0?0:1;}}
