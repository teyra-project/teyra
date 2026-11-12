#import <Cocoa/Cocoa.h>
#import <dispatch/dispatch.h>
#include <stdio.h>
#include <stdlib.h>
static id find(id object,int depth,NSString *role,NSString *title){
 if(!object||depth>12)return nil;
 if([object respondsToSelector:@selector(accessibilityRole)]&&[[object accessibilityRole] isEqualToString:role]){
  if(!title)return object;
  if([object respondsToSelector:@selector(accessibilityTitle)]&&[[object accessibilityTitle] isEqualToString:title])return object;
 }
 if([object respondsToSelector:@selector(accessibilityChildren)])for(id child in [object accessibilityChildren]){id found=find(child,depth+1,role,title);if(found)return found;}
 return nil;
}
static void after(int ms,dispatch_block_t block){dispatch_after(dispatch_time(DISPATCH_TIME_NOW,(int64_t)ms*NSEC_PER_MSEC),dispatch_get_main_queue(),block);}
static NSRect frame_in(NSWindow *window,id element){return [window convertRectFromScreen:[element accessibilityFrame]];}
static void move(NSWindow *window,NSPoint p){
 [window sendEvent:[NSEvent mouseEventWithType:NSEventTypeMouseMoved location:p modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil eventNumber:1 clickCount:0 pressure:0]];
}
static void click(NSWindow *window,NSPoint p){
 move(window,p);
 [window sendEvent:[NSEvent mouseEventWithType:NSEventTypeLeftMouseDown location:p modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil eventNumber:2 clickCount:1 pressure:1]];
 [window sendEvent:[NSEvent mouseEventWithType:NSEventTypeLeftMouseUp location:p modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil eventNumber:3 clickCount:1 pressure:0]];
}
// A synthetic wheel event is delivered to the content view directly: NSWindow
// drops a CGEvent-based scroll event that is not attached to a window.
static void wheel(NSWindow *window,NSPoint p,int32_t delta){
 move(window,p);
 NSPoint screen=[window convertPointToScreen:p];
 CGEventRef event=CGEventCreateScrollWheelEvent(NULL,kCGScrollEventUnitPixel,1,delta);
 CGEventSetLocation(event,CGPointMake(screen.x,NSScreen.screens[0].frame.size.height-screen.y));
 NSEvent *scroll=[NSEvent eventWithCGEvent:event];CFRelease(event);[window.contentView scrollWheel:scroll];
}
static void fail(const char *message){fprintf(stderr,"CONTROLS_INJECT_%s\n",message);exit(3);}
__attribute__((constructor)) static void inject(void){
 dispatch_async(dispatch_get_main_queue(),^{
  __block int attempts=0;
  [NSTimer scheduledTimerWithTimeInterval:0.03 repeats:YES block:^(NSTimer *timer){
   for(NSWindow *window in NSApp.windows){
    if(!find(window.contentView,0,NSAccessibilityButtonRole,@"Флажок"))continue;
    [timer invalidate];[window makeKeyAndOrderFront:nil];
    after(100,^{
     if(![find(window.contentView,0,NSAccessibilityButtonRole,@"Флажок") accessibilityPerformPress])fail("CHECKBOX");
     if(![find(window.contentView,0,NSAccessibilityButtonRole,@"Переключатель") accessibilityPerformPress])fail("TOGGLE");
    });
    after(300,^{
     id first=find(window.contentView,0,NSAccessibilityButtonRole,@"Элемент 0");if(!first)fail("FIRST_ITEM");
     NSRect r=frame_in(window,first);wheel(window,NSMakePoint(NSMidX(r),NSMidY(r)),-5000);
    });
    after(650,^{
     id item=find(window.contentView,0,NSAccessibilityButtonRole,@"Элемент 39");if(!item)fail("ITEM_39");
     NSRect r=frame_in(window,item);click(window,NSMakePoint(NSMidX(r),NSMidY(r)));
    });
    after(850,^{
     id canvas=find(window.contentView,0,NSAccessibilityTextFieldRole,nil);if(!canvas)fail("CANVAS");
     NSRect r=frame_in(window,canvas);click(window,NSMakePoint(NSMinX(r)+10.5,NSMaxY(r)-10.5));
    });
    after(1050,^{
     id responder=window.firstResponder;
     if(![responder respondsToSelector:@selector(setMarkedText:selectedRange:replacementRange:)]||![responder respondsToSelector:@selector(insertText:replacementRange:)])fail("RESPONDER");
     [(id<NSTextInputClient>)responder setMarkedText:@"при" selectedRange:NSMakeRange(3,0) replacementRange:NSMakeRange(NSNotFound,0)];
     [(id<NSTextInputClient>)responder insertText:@"привет" replacementRange:NSMakeRange(NSNotFound,0)];
    });
    after(1350,^{[window performClose:nil];});
    return;
   }
   if(++attempts>400){[timer invalidate];fail("TIMEOUT");}
  }];
 });
}
