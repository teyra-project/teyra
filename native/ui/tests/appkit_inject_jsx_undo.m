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
static void text_key(NSWindow *window){
 NSEvent *event=[NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil characters:@"x" charactersIgnoringModifiers:@"x" isARepeat:NO keyCode:7];
 [window sendEvent:event];
}
static void shortcut(NSWindow *window,BOOL shift){
 NSEventModifierFlags flags=NSEventModifierFlagCommand|(shift?NSEventModifierFlagShift:0);
 NSEvent *modifier=[NSEvent keyEventWithType:NSEventTypeFlagsChanged location:NSZeroPoint modifierFlags:flags timestamp:0 windowNumber:window.windowNumber context:nil characters:@"" charactersIgnoringModifiers:@"" isARepeat:NO keyCode:55];
 NSEvent *event=[NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint modifierFlags:flags timestamp:0 windowNumber:window.windowNumber context:nil characters:(shift?@"Z":@"z") charactersIgnoringModifiers:(shift?@"Z":@"z") isARepeat:NO keyCode:6];
 NSEvent *release=[NSEvent keyEventWithType:NSEventTypeFlagsChanged location:NSZeroPoint modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil characters:@"" charactersIgnoringModifiers:@"" isARepeat:NO keyCode:55];
 [window sendEvent:modifier];[window sendEvent:event];[window sendEvent:release];
}
static BOOL focused(id input){
 return input&&(![input respondsToSelector:@selector(isAccessibilityFocused)]||[(id<NSAccessibility>)input isAccessibilityFocused]);
}
__attribute__((constructor)) static void inject(void){
 dispatch_async(dispatch_get_main_queue(),^{
  __block int attempts=0,stage=0;
  [NSTimer scheduledTimerWithTimeInterval:0.05 repeats:YES block:^(NSTimer *timer){
   for(NSWindow *window in NSApp.windows){
    id input=find_input(window.contentView,0);
    if(!input)continue;
    id value=[input accessibilityValue];
    if(stage==0){pointer(window);stage=1;}
    else if(stage==1&&focused(input)){text_key(window);stage=2;}
    else if(stage==2&&[value isEqualToString:@"a😀bx"]){shortcut(window,NO);stage=3;}
    else if(stage==3&&[value isEqualToString:@"a😀b"]){shortcut(window,YES);stage=4;}
    else if(stage==4&&[value isEqualToString:@"a😀bx"]){[timer invalidate];[window performClose:nil];return;}
   }
   if(++attempts>240){fprintf(stderr,"UNDO_INJECT_TIMEOUT stage=%d\n",stage);[timer invalidate];exit(1);}
  }];
 });
}
