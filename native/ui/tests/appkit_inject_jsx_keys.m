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
 NSPoint p=NSMakePoint(250,window.contentView.bounds.size.height-20);
 NSEvent *move=[NSEvent mouseEventWithType:NSEventTypeMouseMoved location:p modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil eventNumber:1 clickCount:0 pressure:0];
 NSEvent *down=[NSEvent mouseEventWithType:NSEventTypeLeftMouseDown location:p modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil eventNumber:2 clickCount:1 pressure:1];
 NSEvent *up=[NSEvent mouseEventWithType:NSEventTypeLeftMouseUp location:p modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil eventNumber:3 clickCount:1 pressure:0];
 [window makeKeyAndOrderFront:nil];[window sendEvent:move];[window sendEvent:down];[window sendEvent:up];
}
static void select_last(NSWindow *window){
 NSEvent *shift=[NSEvent keyEventWithType:NSEventTypeFlagsChanged location:NSZeroPoint modifierFlags:NSEventModifierFlagShift timestamp:0 windowNumber:window.windowNumber context:nil characters:@"" charactersIgnoringModifiers:@"" isARepeat:NO keyCode:56];
 unichar left=NSLeftArrowFunctionKey;NSString *arrow=[NSString stringWithCharacters:&left length:1];
 NSEvent *move=[NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint modifierFlags:NSEventModifierFlagShift timestamp:0 windowNumber:window.windowNumber context:nil characters:arrow charactersIgnoringModifiers:arrow isARepeat:NO keyCode:123];
 NSEvent *unshift=[NSEvent keyEventWithType:NSEventTypeFlagsChanged location:NSZeroPoint modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil characters:@"" charactersIgnoringModifiers:@"" isARepeat:NO keyCode:56];
 [window sendEvent:shift];[window sendEvent:move];[window sendEvent:unshift];
}
static void named(NSWindow *window,unichar character,unsigned short code){
 NSString *text=[NSString stringWithCharacters:&character length:1];
 NSEvent *event=[NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil characters:text charactersIgnoringModifiers:text isARepeat:NO keyCode:code];
 [window sendEvent:event];
}
__attribute__((constructor)) static void inject(void){
 dispatch_async(dispatch_get_main_queue(),^{
  __block int attempts=0;
  [NSTimer scheduledTimerWithTimeInterval:0.03 repeats:YES block:^(NSTimer *timer){
   for(NSWindow *window in NSApp.windows)if(find_input(window.contentView,0)){
    [timer invalidate];
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,50*NSEC_PER_MSEC),dispatch_get_main_queue(),^{pointer(window);});
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,150*NSEC_PER_MSEC),dispatch_get_main_queue(),^{select_last(window);});
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,250*NSEC_PER_MSEC),dispatch_get_main_queue(),^{named(window,NSDeleteFunctionKey,117);});
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,350*NSEC_PER_MSEC),dispatch_get_main_queue(),^{named(window,NSHomeFunctionKey,115);});
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,450*NSEC_PER_MSEC),dispatch_get_main_queue(),^{named(window,NSDeleteFunctionKey,117);});
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,550*NSEC_PER_MSEC),dispatch_get_main_queue(),^{named(window,NSEndFunctionKey,119);});
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,700*NSEC_PER_MSEC),dispatch_get_main_queue(),^{select_last(window);});
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,1200*NSEC_PER_MSEC),dispatch_get_main_queue(),^{[window performClose:nil];});return;
   }
   if(++attempts>400){fprintf(stderr,"INPUT_INJECT_TIMEOUT\n");[timer invalidate];exit(1);}
  }];
 });
}
