#import <Cocoa/Cocoa.h>
#import <dispatch/dispatch.h>
#include <stdio.h>
#include <stdlib.h>
static id find_input(id object,int depth){
 if(!object||depth>8)return nil;
 if([object respondsToSelector:@selector(accessibilityRole)]&&[[object accessibilityRole] isEqualToString:NSAccessibilityTextFieldRole])return object;
 if([object respondsToSelector:@selector(accessibilityChildren)])for(id child in [object accessibilityChildren]){id found=find_input(child,depth+1);if(found)return found;}
 return nil;
}
static void pointer(NSWindow *window){
 NSPoint p=NSMakePoint(20,window.contentView.bounds.size.height-20);
 NSEvent *move=[NSEvent mouseEventWithType:NSEventTypeMouseMoved location:p modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil eventNumber:1 clickCount:0 pressure:0];
 NSEvent *down=[NSEvent mouseEventWithType:NSEventTypeLeftMouseDown location:p modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil eventNumber:2 clickCount:1 pressure:1];
 NSEvent *up=[NSEvent mouseEventWithType:NSEventTypeLeftMouseUp location:p modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil eventNumber:3 clickCount:1 pressure:0];
 [window makeKeyAndOrderFront:nil];[window sendEvent:move];[window sendEvent:down];[window sendEvent:up];
}
static void key(NSWindow *window){
 NSEvent *event=[NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil characters:@"x" charactersIgnoringModifiers:@"x" isARepeat:NO keyCode:7];[window sendEvent:event];
}
static void preedit(NSWindow *window){
 id responder=window.firstResponder;if(![responder respondsToSelector:@selector(setMarkedText:selectedRange:replacementRange:)])exit(2);
 [(id<NSTextInputClient>)responder setMarkedText:@"候" selectedRange:NSMakeRange(1,0) replacementRange:NSMakeRange(NSNotFound,0)];
}
static void commit(NSWindow *window){
 id responder=window.firstResponder;if(![responder respondsToSelector:@selector(insertText:replacementRange:)])exit(3);
 [(id<NSTextInputClient>)responder insertText:@"確" replacementRange:NSMakeRange(NSNotFound,0)];
}
__attribute__((constructor)) static void inject(void){
 dispatch_async(dispatch_get_main_queue(),^{
  __block int attempts=0;
  [NSTimer scheduledTimerWithTimeInterval:0.03 repeats:YES block:^(NSTimer *timer){
   for(NSWindow *window in NSApp.windows)if(find_input(window.contentView,0)){
    [timer invalidate];
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,50*NSEC_PER_MSEC),dispatch_get_main_queue(),^{pointer(window);});
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,150*NSEC_PER_MSEC),dispatch_get_main_queue(),^{key(window);});
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,250*NSEC_PER_MSEC),dispatch_get_main_queue(),^{preedit(window);});
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,350*NSEC_PER_MSEC),dispatch_get_main_queue(),^{commit(window);});
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,700*NSEC_PER_MSEC),dispatch_get_main_queue(),^{[window performClose:nil];});return;
   }
   if(++attempts>400){fprintf(stderr,"INPUT_INJECT_TIMEOUT\n");[timer invalidate];exit(1);}
  }];
 });
}
